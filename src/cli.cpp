// SPDX-License-Identifier: MPL-2.0
#include "frontend.h"
#include "align.h"
#include "pcnsf.h"
#include "fine_mel.h"
#include "resample.h"
#include "render44.h"
#include "astra_pitch.h"
#include "aerosep.h"
#include "render_params.h"
#include "model_check.h"
#include "host_request.h"
#include "host_score.h"
#include "host_render.h"
#include <windows.h>
#include <psapi.h>

#include <chrono>
#include <fstream>
#include <iostream>
#include <random>
#include <charconv>
#include <cstdlib>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace gas;
using Clock = std::chrono::steady_clock;

namespace {
template<typename T = float>
std::vector<T> read(const fs::path& file, size_t limit) {
    std::ifstream f(file, std::ios::binary | std::ios::ate);
    const auto bytes = f.tellg();
    if (!f || bytes <= 0 || size_t(bytes) % sizeof(T) || size_t(bytes) > limit * sizeof(T))
        throw std::runtime_error("Missing or invalid " + file.filename().string());
    std::vector<T> values(size_t(bytes) / sizeof(T));
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(values.data()), bytes)) throw std::runtime_error("Short fixture read");
    return values;
}

template<typename T>
void write(const fs::path& file, const std::vector<T>& values) {
    std::ofstream f(file, std::ios::binary);
    f.write(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(T));
    f.close();
    if (!f) throw std::runtime_error("Cannot write " + file.filename().string());
}

double elapsed(Clock::time_point from) {
    return std::chrono::duration<double>(Clock::now() - from).count();
}

void apply_degraded_override(const std::string& key, std::string_view value, bool& allow_degraded) {
    if (key != "allow_degraded") return;
    if (value == "1" || value == "true") {
        allow_degraded = true;
    } else if (value == "0" || value == "false") {
        allow_degraded = false;
    } else {
        throw std::runtime_error("allow_degraded must be 0/1 or false/true");
    }
}

bool is_degraded_key(const std::string& key) {
    return key == "allow_degraded";
}

struct Options {
    int steps = 32;
    float cfg = 3.f;
    bool steps_set = false;
    bool cfg_set = false;
    bool generated = false;
    uint32_t seed = 2026;
    fs::path weights, voicebank;
};

template<class T>
T number(const wchar_t* arg) {
    const auto s = fs::path(arg).string();
    T result{};
    auto end = s.data() + s.size();
    auto [ptr, ec] = std::from_chars(s.data(), end, result);
    if (ec != std::errc{} || ptr != end) throw std::runtime_error("Invalid numeric argument");
    return result;
}

void dump_frontend(const fs::path& output, const Phrase& data) {
    fs::create_directories(output);
    write(output / "prompt_mel.f32", data.prompt);
    write(output / "phoneme.i64", data.tokens.phoneme);
    write(output / "note_pitch.i64", data.tokens.pitch);
    write(output / "note_type.i64", data.tokens.type);
    write(output / "mel2note.i64", data.tokens.mel2note);
}

void process(const fs::path& input, const fs::path& output, ggml_backend_t backend, const Model& model,
             Score* score, bool saved, const Frontend* frontend, const Options& opt) {
    Phrase data{};
    Floats noise, positive, negative;
    float pt = 0.5f / opt.steps, nt = pt;
    if (frontend) {
        if (opt.voicebank.empty()) {
            data = frontend->prepare(input);
        } else {
            const auto request = read_host_request(input);
            const auto plan = build_host_score_plan(request);
            if (plan.recorded_breath && request.phones.size() == 1)
                throw std::runtime_error("Standalone recorded breath has no model draft; use host-render");
            data = frontend->prepare_host(request, plan, opt.voicebank, output).score;
        }
        positive.assign(data.tokens.mel2note.size(), 1.f);
        negative.assign(data.target_frames, 1.f);
        if (opt.generated) {
            std::mt19937 rng(opt.seed);
            std::normal_distribution<float> normal;
            noise.resize(data.target_frames * bins);
            for (auto& v : noise) v = normal(rng);
        }
    } else {
        data.prompt = read(input / "prompt_mel.f32", bins * max_frames);
        positive = read(input / "positive_mask.f32", max_frames);
        negative = read(input / "negative_mask.f32", max_frames);
        pt = read(input / "positive_time.f32", 1).front();
        nt = read(input / "negative_time.f32", 1).front();
    }
    if (noise.empty()) noise = read(input / "noise.f32", bins * max_frames);
    const auto p = data.prompt.size() / bins, t = noise.size() / bins;
    if (frontend && t != data.target_frames) throw std::runtime_error("Noise does not match Score duration");
    auto before = Clock::now();
    Floats condition;
    if (saved) {
        condition = read(input / "condition.f32", hidden * max_frames);
    } else if (frontend) {
        condition = score->encode(data.tokens, p + t);
    } else {
        Tokens tokens{read<int64_t>(input / "phoneme.i64", max_frames),
                      read<int64_t>(input / "note_pitch.i64", max_frames),
                      read<int64_t>(input / "note_type.i64", max_frames),
                      read<int64_t>(input / "mel2note.i64", max_frames)};
        condition = score->encode(tokens, p + t);
    }
    const auto encode_s = elapsed(before);
    before = Clock::now();
    auto result = sample(model, backend, {data.prompt, noise, condition, positive, negative, pt, nt},
                         opt.steps, opt.cfg, !score);
    const auto dit_s = elapsed(before);
    before = Clock::now();
    auto audio = score ? score->decode(result.mel) : Floats{};
    const auto decode_s = elapsed(before);
    fs::create_directories(output);
    if (frontend) {
        dump_frontend(output, data);
        write(output / "noise.f32", noise);
        write_wav(output / "draft.wav", audio, 24000);
    }
    write(output / "positive_flow.f32", result.positive_flow);
    if (!result.negative_flow.empty()) write(output / "negative_flow.f32", result.negative_flow);
    if (score) {
        write(output / "condition.f32", condition);
        write(output / "mel.f32", result.mel);
        write(output / "pcm.f32", audio);
    }
    PROCESS_MEMORY_COUNTERS memory{};
    GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory));
    std::cout << "prompt=" << p << " target=" << t << " steps=" << opt.steps
              << " variant=" << (model.meanflow() ? "meanflow" : "cfm")
              << " samples=" << audio.size() << " encode_s=" << encode_s
              << " dit_s=" << dit_s << " decode_s=" << decode_s << " arena=" << result.arena_bytes
              << " dit_steps=" << result.full_steps
              << " peak_ws=" << memory.PeakWorkingSetSize << std::endl;
}
} // namespace

int wmain(int argc, wchar_t** argv) try {
    if (argc >= 2 && std::wstring_view(argv[1]) == L"host-request") {
        if (argc != 3) throw std::runtime_error("gas host-request REQUEST.json");
        const auto request = read_host_request(argv[2]);
        std::cout << host_request_summary(request) << std::endl;
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"host-score") {
        if (argc != 3 && argc != 4) throw std::runtime_error("gas host-score REQUEST.json [PLAN.json]");
        const auto plan = build_host_score_plan(read_host_request(argv[2]));
        if (argc == 4) {
            std::ofstream out(argv[3], std::ios::binary);
            if (!out) throw std::runtime_error("Cannot write host Score plan");
            out << host_score_plan_json(plan);
            if (!out) throw std::runtime_error("Short host Score plan write");
        }
        std::cout << host_score_plan_summary(plan) << std::endl;
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"host-score-encode") {
        if (argc != 4 && argc != 5)
            throw std::runtime_error("gas host-score-encode REQUEST.json MODELS_DIR [OUTDIR]");
        const auto plan = build_host_score_plan(read_host_request(argv[2]));
        Frontend frontend(argv[3]);
        const auto phrase = frontend.prepare(plan);
        if (argc == 5) dump_frontend(argv[4], phrase);
        std::cout << "{\"schemaVersion\": 1, \"kind\": \"gas.score.tokens\", \"segments\": "
                  << plan.segments.size() << ", \"tokens\": " << phrase.tokens.phoneme.size()
                  << ", \"frames\": " << phrase.tokens.mel2note.size() << "}" << std::endl;
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"check-model") {
        if (argc != 8)
            throw std::runtime_error("gas check-model MODELS_DIR DIT.gguf PCNSF.onnx AstraF0.onnx TIFA.gguf AeroSep.onnx");
        auto checks = check_models(argv[2], argv[3], argv[4], argv[5], argv[6]);
        try {
            const auto stems = separate_aerosep(argv[7], std::vector<float>(1920), 48000);
            checks.push_back({"aerosep_onnx", true, "48 kHz mask inference passed"});
        } catch (const std::exception& e) {
            checks.push_back({"aerosep_onnx", false, e.what()});
        }
        for (const auto& check : checks)
            std::cout << (check.ok ? "[ok] " : "[FAIL] ") << check.name << ": " << check.detail << std::endl;
        const bool ok = models_ok(checks);
        std::cout << "check_model=" << (ok ? "PASS" : "FAIL") << " items=" << checks.size() << std::endl;
        return ok ? 0 : 1;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"check-model-core") {
        if (argc != 6)
            throw std::runtime_error("gas check-model-core MODELS_DIR DIT.gguf PCNSF.onnx TIFA.gguf");
        const auto checks = check_models(argv[2], argv[3], argv[4], {}, argv[5], false);
        for (const auto& check : checks)
            std::cout << (check.ok ? "[ok] " : "[FAIL] ") << check.name << ": " << check.detail << std::endl;
        const bool ok = models_ok(checks);
        std::cout << "check_model_core=" << (ok ? "PASS" : "FAIL") << " items=" << checks.size() << std::endl;
        return ok ? 0 : 1;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"render44-batch") {
        if (argc != 4)
            throw std::runtime_error("gas render44-batch PCNSF.onnx MANIFEST.tsv");
        std::ifstream manifest(argv[3]);
        if (!manifest) throw std::runtime_error("Cannot read render44 batch manifest");
        fs::path report_path = fs::path(argv[3]);
        report_path += L".report.csv";
        std::ofstream report(report_path);
        report << "id,draft_samples,x44_samples,fine_frames,out_frames,raw_samples,crop_samples,warnings,wall_s\n";
        std::string line;
        size_t count = 0;
        while (std::getline(manifest, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '#') continue;
            std::vector<std::string> cols;
            size_t start = 0;
            for (;;) {
                const size_t tab = line.find('\t', start);
                cols.push_back(line.substr(start, tab == std::string::npos ? tab : tab - start));
                if (tab == std::string::npos) break;
                start = tab + 1;
            }
            if (cols.size() < 7) throw std::runtime_error("render44 batch needs 7 tab-separated columns");
            Render44Options options;
            options.pcnsf_model = argv[2];
            options.draft24 = cols[1];
            options.groups_tsv = cols[2];
            options.source_seconds = std::stod(cols[3]);
            options.target_seconds = std::stod(cols[4]);
            options.f0_raw = cols[5];
            options.output_dir = cols[6];
            RenderParams params = load_render_settings();
            bool allow_degraded = false;
            for (size_t i = 7; i < cols.size(); ++i) {
                if (cols[i].empty()) continue;
                const size_t eq = cols[i].find('=');
                if (eq == std::string::npos) throw std::runtime_error("Expected key=value in batch override");
                const std::string key = cols[i].substr(0, eq);
                if (is_degraded_key(key)) {
                    apply_degraded_override(key, std::string_view(cols[i]).substr(eq + 1), allow_degraded);
                    continue;
                }
                if (key != "warp_alpha") throw std::runtime_error("Only warp_alpha and allow_degraded are applicable to render44-batch");
                std::string error;
                if (!apply_render_override(params, key, std::string_view(cols[i]).substr(eq + 1), error))
                    throw std::runtime_error(error);
            }
            options.warp_alpha = params.warp_alpha;
            options.allow_degraded = allow_degraded;
            const auto begin = Clock::now();
            const auto result = render44(options);
            const double seconds = std::chrono::duration<double>(Clock::now() - begin).count();
            report << cols[0] << ',' << result.draft_samples << ',' << result.x44_samples << ','
                   << result.fine_frames << ',' << result.out_frames << ',' << result.raw_samples << ','
                   << result.crop_samples << ',' << result.warnings << ',' << seconds << '\n';
            report.flush();
            std::cout << "batch[" << count++ << "] id=" << cols[0] << " crop=" << result.crop_samples
                      << " warnings=" << result.warnings << " wall_s=" << seconds << std::endl;
        }
        if (!count) throw std::runtime_error("Empty render44 batch manifest");
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"render44-astraf0-batch") {
        if (argc != 5)
            throw std::runtime_error("gas render44-astraf0-batch AstraF0.onnx PCNSF.onnx MANIFEST.tsv");
        std::ifstream manifest(argv[4]);
        if (!manifest) throw std::runtime_error("Cannot read AstraF0 batch manifest");
        fs::path report_path = fs::path(argv[4]);
        report_path += L".report.csv";
        std::ofstream report(report_path);
        report << "id,draft_samples,x44_samples,fine_frames,out_frames,raw_samples,crop_samples,warnings,wall_s\n";
        std::string line;
        size_t count = 0;
        while (std::getline(manifest, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '#') continue;
            std::vector<std::string> cols;
            size_t start = 0;
            for (;;) {
                const size_t tab = line.find('\t', start);
                cols.push_back(line.substr(start, tab == std::string::npos ? tab : tab - start));
                if (tab == std::string::npos) break;
                start = tab + 1;
            }
            if (cols.size() < 6) throw std::runtime_error("AstraF0 batch needs 6 tab-separated columns");
            Render44AstraF0Options options;
            options.astraf0_model = argv[2];
            options.pcnsf_model = argv[3];
            options.draft24 = cols[1];
            options.groups_tsv = cols[2];
            options.source_seconds = std::stod(cols[3]);
            options.target_seconds = std::stod(cols[4]);
            options.output_dir = cols[5];
            RenderParams params = load_render_settings();
            bool allow_degraded = false;
            for (size_t i = 6; i < cols.size(); ++i) {
                if (cols[i].empty()) continue;
                const size_t eq = cols[i].find('=');
                if (eq == std::string::npos) throw std::runtime_error("Expected key=value in AstraF0 batch override");
                const std::string key = cols[i].substr(0, eq);
                if (is_degraded_key(key)) {
                    apply_degraded_override(key, std::string_view(cols[i]).substr(eq + 1), allow_degraded);
                    continue;
                }
                if (key == "steps") throw std::runtime_error("steps is not applicable to a pre-rendered draft");
                std::string error;
                if (!apply_render_override(params, key, std::string_view(cols[i]).substr(eq + 1), error))
                    throw std::runtime_error(error);
            }
            options.warp_alpha = params.warp_alpha;
            options.astraf0_threshold = params.astraf0_threshold;
            options.allow_degraded = allow_degraded;
            const auto begin = Clock::now();
            const auto result = render44_astraf0(options);
            const double seconds = std::chrono::duration<double>(Clock::now() - begin).count();
            report << cols[0] << ',' << result.draft_samples << ',' << result.x44_samples << ','
                   << result.fine_frames << ',' << result.out_frames << ',' << result.raw_samples << ','
                   << result.crop_samples << ',' << result.warnings << ',' << seconds << '\n';
            report.flush();
            std::cout << "astraf0-batch[" << count++ << "] id=" << cols[0] << " crop=" << result.crop_samples
                      << " warnings=" << result.warnings << " wall_s=" << seconds << std::endl;
        }
        if (!count) throw std::runtime_error("Empty AstraF0 batch manifest");
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"params") {
        RenderParams params = load_render_settings();
        for (int i = 2; i < argc; ++i) {
            std::string narrow;
            for (const wchar_t c : std::wstring_view(argv[i])) {
                if (c > 127) throw std::runtime_error("Setting override must be ASCII key=value");
                narrow.push_back(char(c));
            }
            const size_t eq = narrow.find('=');
            if (eq == std::string::npos) throw std::runtime_error("Expected key=value setting");
            std::string error;
            if (!apply_render_override(params, std::string_view(narrow).substr(0, eq),
                                       std::string_view(narrow).substr(eq + 1), error))
                throw std::runtime_error(error);
        }
        std::cout << render_params_json(params) << std::endl;
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"render44-astraf0") {
        if (argc < 9)
            throw std::runtime_error("gas render44-astraf0 DRAFT24.f32 GROUPS.tsv SOURCE_SECONDS TARGET_SECONDS AstraF0.onnx PCNSF.onnx OUTDIR [warp_alpha=N] [astraf0_threshold=F] [allow_degraded=1]");
        Render44AstraF0Options options;
        options.draft24 = argv[2];
        options.groups_tsv = argv[3];
        options.source_seconds = std::stod(argv[4]);
        options.target_seconds = std::stod(argv[5]);
        options.astraf0_model = argv[6];
        options.pcnsf_model = argv[7];
        options.output_dir = argv[8];
        RenderParams params = load_render_settings();
        bool allow_degraded = false;
        for (int i = 9; i < argc; ++i) {
            std::string narrow;
            for (const wchar_t c : std::wstring_view(argv[i])) {
                if (c > 127) throw std::runtime_error("Setting override must be ASCII key=value");
                narrow.push_back(char(c));
            }
            const size_t eq = narrow.find('=');
            if (eq == std::string::npos) throw std::runtime_error("Expected key=value setting");
            const std::string key = narrow.substr(0, eq);
            if (is_degraded_key(key)) {
                apply_degraded_override(key, std::string_view(narrow).substr(eq + 1), allow_degraded);
                continue;
            }
            if (key == "steps") throw std::runtime_error("steps is not applicable here: the draft is already rendered");
            std::string error;
            if (!apply_render_override(params, key, std::string_view(narrow).substr(eq + 1), error))
                throw std::runtime_error(error);
        }
        options.warp_alpha = params.warp_alpha;
        options.astraf0_threshold = params.astraf0_threshold;
        options.allow_degraded = allow_degraded;
        const auto start = Clock::now();
        const auto result = render44_astraf0(options);
        const auto elapsed = std::chrono::duration<double>(Clock::now() - start).count();
        std::cout << "render44-astraf0 draft=" << result.draft_samples << " x44=" << result.x44_samples
                  << " fine_frames=" << result.fine_frames << " out_frames=" << result.out_frames
                  << " raw_samples=" << result.raw_samples << " crop_samples=" << result.crop_samples
                  << " warnings=" << result.warnings << " wall_s=" << elapsed << std::endl;
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"aerosep") {
        const bool from_astra = argc == 8 && std::wstring_view(argv[6]) == L"--astraf0";
        if (argc != 6 && argc != 7 && !from_astra)
            throw std::runtime_error("gas aerosep MODEL WAVE.f32 RATE OUTDIR [F0_100HZ.f32 | --astraf0 F0.f32]");
        const auto wave = read<float>(argv[3], size_t(1) << 26);
        const int rate = number<int>(argv[4]);
        const auto hz = argc > 6 ? read<float>(argv[argc-1], size_t(1) << 20) : std::vector<float>{};
        const auto result = separate_aerosep(argv[2], wave, rate, hz,
                                            from_astra ? PitchGrid::astraf0_16k : PitchGrid::stft48k);
        const fs::path output = argv[5];
        fs::create_directories(output);
        write(output / "harmonic.f32", result.harmonic);
        write(output / "noise.f32", result.noise);
        std::cout << "samples=" << wave.size() << " rate=" << rate << " guided=" << !hz.empty() << std::endl;
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"astraf0") {
        if (argc != 6) throw std::runtime_error("gas astraf0 MODEL WAVE16K.f32 THRESHOLD OUTDIR");
        const auto wave = read<float>(argv[3], size_t(1) << 26);
        AstraF0 extractor(argv[2]);
        const auto start = Clock::now();
        RenderParams params;
        std::string error;
        if (!apply_render_override(params, "astraf0_threshold", fs::path(argv[4]).string(), error))
            throw std::runtime_error(error);
        const auto result = extractor.infer(wave, float(params.astraf0_threshold));
        const auto elapsed = std::chrono::duration<double>(Clock::now() - start).count();
        const fs::path output = argv[5];
        fs::create_directories(output);
        write(output / "f0.f32", result.f0);
        write(output / "uv.u8", result.uv);
        write(output / "confidence.f32", result.confidence);
        std::cout << "samples=" << wave.size() << " frames=" << result.f0.size()
                  << " unvoiced=" << std::count(result.uv.begin(), result.uv.end(), (unsigned char)1)
                  << " wall_s=" << elapsed << std::endl;
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"render44") {
        if (argc < 9)
            throw std::runtime_error("gas render44 DRAFT24.f32 GROUPS.tsv SOURCE_SECONDS TARGET_SECONDS F0.f32 PCNSF.onnx OUTDIR [warp_alpha=N] [allow_degraded=1]");
        Render44Options options;
        options.draft24 = argv[2];
        options.groups_tsv = argv[3];
        options.source_seconds = std::stod(argv[4]);
        options.target_seconds = std::stod(argv[5]);
        options.f0_raw = argv[6];
        options.pcnsf_model = argv[7];
        options.output_dir = argv[8];
        RenderParams params = load_render_settings();
        bool allow_degraded = false;
        for (int i = 9; i < argc; ++i) {
            std::string narrow;
            for (const wchar_t c : std::wstring_view(argv[i])) {
                if (c > 127) throw std::runtime_error("Setting override must be ASCII key=value");
                narrow.push_back(char(c));
            }
            const size_t eq = narrow.find('=');
            if (eq == std::string::npos) throw std::runtime_error("Expected key=value setting");
            const std::string key = narrow.substr(0, eq);
            if (is_degraded_key(key)) {
                apply_degraded_override(key, std::string_view(narrow).substr(eq + 1), allow_degraded);
                continue;
            }
            if (key != "warp_alpha") throw std::runtime_error("Only warp_alpha is applicable to render44");
            std::string error;
            if (!apply_render_override(params, key, std::string_view(narrow).substr(eq + 1), error))
                throw std::runtime_error(error);
        }
        options.warp_alpha = params.warp_alpha;
        options.allow_degraded = allow_degraded;
        const auto start = Clock::now();
        const auto result = render44(options);
        const auto elapsed = std::chrono::duration<double>(Clock::now() - start).count();
        std::cout << "render44 draft=" << result.draft_samples << " x44=" << result.x44_samples
                  << " fine_frames=" << result.fine_frames << " out_frames=" << result.out_frames
                  << " raw_samples=" << result.raw_samples << " crop_samples=" << result.crop_samples
                  << " warnings=" << result.warnings << " wall_s=" << elapsed << std::endl;
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"resample") {
        if (argc != 6) throw std::runtime_error("gas resample IN.f32 INPUT_RATE OUTPUT_RATE OUT.f32");
        const auto input = read<float>(argv[2], size_t(1) << 28);
        const auto output = resample_audio(input, std::stoi(argv[3]), std::stoi(argv[4]));
        write(argv[5], output);
        std::cout << "input_samples=" << input.size() << " output_samples=" << output.size() << std::endl;
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"finemel") {
        if (argc != 5) throw std::runtime_error("gas finemel AUDIO_44K.f32 SAMPLES OUT.f32");
        const size_t samples = std::stoull(argv[3]);
        const auto audio = read<float>(argv[2], samples);
        if (audio.size() != samples) throw std::runtime_error("finemel sample count mismatch");
        const FineMel frontend;
        const auto mel = frontend.log_mel(audio);
        write(argv[4], mel);
        std::cout << "samples=" << samples << " frames=" << frontend.frame_count(samples)
                  << " bins=" << 128 << " values=" << mel.size() << std::endl;
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"pcnsf") {
        if (argc != 7 && argc != 8)
            throw std::runtime_error("gas pcnsf MODEL MEL.f32 F0.f32 FRAMES OUTDIR [CROP_SAMPLES]");
        const size_t frames = std::stoull(argv[5]);
        const auto mel = read<float>(argv[3], frames * 128);
        const auto f0 = read<float>(argv[4], frames);
        if (mel.size() != frames * 128 || f0.size() != frames)
            throw std::runtime_error("pc-nsf feature sizes do not match FRAMES");
        const fs::path output = argv[6];
        fs::create_directories(output);
        const auto start = Clock::now();
        PcNsf vocoder(argv[2]);
        const auto audio = vocoder.synthesize(mel, frames, f0);
        const auto elapsed = std::chrono::duration<double>(Clock::now() - start).count();
        write(output / "waveform.f32", audio);
        write_wav(output / "pcnsf.wav", audio, 44100);
        std::cout << "frames=" << frames << " samples=" << audio.size()
                  << " synth_s=" << elapsed << std::endl;
        if (argc == 8) {
            const size_t crop = std::stoull(argv[7]);
            if (crop == 0 || crop > audio.size()) throw std::runtime_error("Invalid pc-nsf crop sample count");
            const Floats cropped(audio.begin(), audio.begin() + crop);
            write(output / "waveform-crop.f32", cropped);
            write_wav(output / "pcnsf-crop.wav", cropped, 44100);
            std::cout << "crop_samples=" << crop << " pad_samples_dropped=" << audio.size() - crop << std::endl;
        }
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"align") {
        if ((argc != 7 && argc != 8 && argc != 9)
            || (std::wstring_view(argv[2]) != L"gpu" && std::wstring_view(argv[2]) != L"cpu"))
            throw std::runtime_error("gas align gpu|cpu DRAFT_WAV PHONES GGUF OUTPUT.tsv [DIAG.json [GROUPS.txt]]");
        align_draft(argv[3], argv[4], argv[5], argv[6],
                    argv[2][0] == L'g' ? "vulkan" : "cpu",
                    argc >= 8 ? std::filesystem::path(argv[7]) : std::filesystem::path{},
                    argc >= 9 ? std::filesystem::path(argv[8]) : std::filesystem::path{});
        return 0;
    }
    if (argc >= 2 && std::wstring_view(argv[1]) == L"host-render") {
        if (argc < 9)
            throw std::runtime_error("gas host-render auto|gpu|cpu MODELS VOICEBANK TIFA.gguf PCNSF.onnx REQUEST.json OUTDIR [--seed N --steps N --cfg F --warp_alpha F]");
        const auto device = std::wstring_view(argv[2]);
        HostRenderOptions options;
        options.mode = device == L"auto" ? Mode::automatic : device == L"gpu" ? Mode::gpu :
                       device == L"cpu" ? Mode::cpu : throw std::runtime_error("Unknown device");
        options.models = argv[3];
        options.voicebank = argv[4];
        options.tifa_model = argv[5];
        options.pcnsf_model = argv[6];
        options.request = argv[7];
        options.output_dir = argv[8];
        auto params = load_render_settings();
        for (int i = 9; i < argc; ) {
            const auto key = std::wstring_view(argv[i]);
            if (i + 1 >= argc) throw std::runtime_error("Missing host-render option value");
            if (key == L"--seed") options.seed = number<uint32_t>(argv[i + 1]);
            else if (key == L"--steps" || key == L"--warp_alpha") {
                std::string error;
                if (!apply_render_override(params, key == L"--steps" ? "steps" : "warp_alpha",
                                           fs::path(argv[i + 1]).string(), error))
                    throw std::runtime_error(error);
            }
            else if (key == L"--cfg") options.cfg = number<float>(argv[i + 1]);
            else throw std::runtime_error("Unknown host-render option");
            i += 2;
        }
        options.steps = params.steps;
        options.warp_alpha = params.warp_alpha;
        const auto result = host_render(options);
        std::cout << "{\"kind\": \"gas.host.render\", \"draftSamples\": " << result.draft_samples
                  << ", \"phraseSamples\": " << result.phrase_samples
                  << ", \"leadingSamples\": " << result.leading_samples
                  << ", \"outputSamples\": " << result.output_samples
                  << ", \"tifaGroups\": " << result.tifa_groups
                  << ", \"warpWarnings\": " << result.warp_warnings << "}" << std::endl;
        return 0;
    }
    if (argc < 4) {
        std::cerr << "gas first|replay|score|prepare|draft auto|gpu|cpu MODELS "
                     "[--steps N --cfg F --seed N --dit FILE] INPUT OUTPUT [INPUT OUTPUT ...]\n";
        return 2;
    }
    const std::wstring name = argv[1], device = argv[2];
    const bool host = name == L"host-draft" || name == L"host-prepare";
    const std::wstring command = host ? name.substr(5) : name;
    if (command != L"first" && command != L"replay" && command != L"score"
        && command != L"prepare" && command != L"draft")
        throw std::runtime_error("Unknown command");
    const Mode mode = device == L"auto" ? Mode::automatic : device == L"gpu" ? Mode::gpu :
                      device == L"cpu" ? Mode::cpu : throw std::runtime_error("Unknown device");
    const fs::path models(argv[3]);
    int first = 4;
    Options opt;
    if (host) {
        if (argc < 7 || !*argv[first])
            throw std::runtime_error("gas host-prepare|host-draft auto|gpu|cpu MODELS VOICEBANK [OPTIONS] REQUEST.json OUTDIR");
        opt.voicebank = argv[first++];
        opt.generated = true;
    }
    while (first < argc && std::wstring_view(argv[first]).starts_with(L"--")) {
        if (command == L"prepare") throw std::runtime_error("Invalid command options");
        const std::wstring key = argv[first];
        // CacheDIT was removed. Keep accepting its opt-out for older scripts,
        // but never enable it.
        if (key == L"--no-cachedit") {
            std::cerr << "--no-cachedit is obsolete; CacheDIT has been removed\n";
            ++first; continue;
        }
        if (key == L"--cachedit") throw std::runtime_error("CacheDIT has been removed");
        if (first + 1 >= argc) throw std::runtime_error("Missing option value");
        if (key == L"--steps") { opt.steps = number<int>(argv[first+1]); opt.steps_set = true; }
        else if (key == L"--cfg") { opt.cfg = number<float>(argv[first+1]); opt.cfg_set = true; }
        else if (key == L"--dit") opt.weights = fs::path(argv[first+1]);
        else if (key == L"--seed") {
            opt.generated = true;
            opt.seed = number<uint32_t>(argv[first+1]);
        } else throw std::runtime_error("Unknown draft option");
        first += 2;
    }
    if (first == argc || (argc - first) % 2 || opt.steps <= 0 || opt.steps > 128 || !std::isfinite(opt.cfg) || opt.cfg < 0)
        throw std::runtime_error("Expected input/output pair, positive steps and finite nonnegative CFG");
    std::unique_ptr<Frontend> frontend;
    if (command == L"draft" || command == L"prepare") frontend = std::make_unique<Frontend>(models);
    if (command == L"prepare") {
        for (int i = first; i < argc; i += 2) {
            Phrase data{};
            if (host) {
                const auto request = read_host_request(argv[i]);
                data = frontend->prepare_host(request, build_host_score_plan(request), opt.voicebank, argv[i+1]).score;
            } else {
                data = frontend->prepare(argv[i]);
            }
            dump_frontend(argv[i+1], data);
            if (host) std::cout << "prompt=" << data.prompt.size() / bins << " target=" << data.target_frames
                                << " tokens=" << data.tokens.phoneme.size() << std::endl;
        }
        return 0;
    }
    // Establish the validation precision before the first GGML Vulkan call.
    // The v0.19 cooperative shaders may narrow F32 operands even with F32 accumulation.
    if (mode != Mode::cpu) {
        _putenv_s("GGML_VK_DISABLE_COOPMAT2", "1");
        _putenv_s("GGML_VK_DISABLE_COOPMAT", "1");
        _putenv_s("GGML_VK_DISABLE_F16", "1");
    }
    auto start = Clock::now();
    auto backend = open_backend(mode, 0);
    fs::path dit = opt.weights;
    if (dit.empty()) {
        const fs::path f32 = models / "dit-f32.gguf", f16 = models / "dit-f16.gguf";
        const bool vulkan = std::string(ggml_backend_name(backend.get())).starts_with("Vulkan");
        // Loxi's recommended MeanFlow GPU precision is selective F16. Keep
        // CPU fallback on the F32 baseline; an explicit --dit always wins.
        dit = vulkan && fs::exists(f16) ? f16 : f32;
    }
    std::cout << "dit_file=" << dit.filename().string() << std::endl;
    Model model(dit, backend.get());
    if (model.meanflow()) {
        // MeanFlow guidance is distilled and evaluated at 4 steps by default.
        if (command == L"draft") {
            auto params = load_render_settings();
            std::string error;
            if (opt.steps_set && !apply_render_override(params, "steps", std::to_string(opt.steps), error))
                throw std::runtime_error(error);
            opt.steps = params.steps;
        } else if (!opt.steps_set) {
            opt.steps = RenderParams{}.steps;
        }
        if (!opt.cfg_set) opt.cfg = 0.f;
    }
    std::unique_ptr<Score> score;
    if (command != L"first")
        score = std::make_unique<Score>(models, model, match_dxgi(backend.get(), mode), mode);
    std::cout << "dit=" << ggml_backend_name(backend.get()) << " weights=" << model.bytes()
              << " load_s=" << elapsed(start) << std::endl;
    for (int i = first; i < argc; i += 2)
        process(argv[i], argv[i+1], backend.get(), model, score.get(),
                command == L"first" || command == L"replay", frontend.get(), opt);
    return 0;
} catch (const HostScoreError& e) {
    if (argc >= 2 && std::wstring_view(argv[1]) == L"host-render")
        std::cout << e.diagnostic << '\n';
    std::cerr << "gas: " << e.what() << '\n';
    return 1;
} catch (const std::exception& e) {
    std::cerr << "gas: " << e.what() << '\n';
    return 1;
}
