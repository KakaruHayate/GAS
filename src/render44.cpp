// SPDX-License-Identifier: MPL-2.0
#include "render44.h"
#include "fine_mel.h"
#include "frontend.h"
#include "pcnsf.h"
#include "resample.h"
#include "astra_pitch.h"
#include "warp.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace gas {
namespace {
std::vector<float> read_f32(const std::filesystem::path& path, size_t expected = 0) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto bytes = in.tellg();
    if (!in || bytes <= 0 || size_t(bytes) % sizeof(float))
        throw std::runtime_error("Missing or invalid " + path.filename().string());
    const size_t count = size_t(bytes) / sizeof(float);
    if (expected && count != expected)
        throw std::runtime_error("Unexpected sample count in " + path.filename().string());
    in.seekg(0);
    std::vector<float> out(count);
    if (!in.read(reinterpret_cast<char*>(out.data()), bytes)) throw std::runtime_error("Short f32 read");
    return out;
}

void write_f32(const std::filesystem::path& path, std::span<const float> values) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(values.data()),
              std::streamsize(values.size() * sizeof(float)));
    if (!out) throw std::runtime_error("Cannot write " + path.filename().string());
}

std::vector<WarpGroup> read_groups(const std::filesystem::path& path, std::span<const float> draft) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot read groups TSV");
    std::vector<WarpGroup> groups;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream fields(line);
        WarpGroup group;
        if (!(fields >> group.consonant >> group.vowel >> group.beat))
            throw std::runtime_error("Expected C V B on each groups line");
        std::getline(fields, group.phones);
        const size_t first = group.phones.find_first_not_of(" \t");
        group.phones = first == std::string::npos ? std::string{} : group.phones.substr(first);
        // Optional trailing timing column. Preserve the complete signature
        // in legacy rows, including its internal spaces.
        const auto split = group.phones.rfind('\t');
        const auto tail = split == std::string::npos ? std::string{} : group.phones.substr(split + 1);
        if (tail == "paddedOnset") {
            group.padded_onset = true;
            group.phones.resize(split);
        } else if (tail.starts_with("targetC=") || tail.starts_with("deltaMs=") ||
                   tail.starts_with("pairedMs=") || tail.starts_with("shortenedOtoMs=") ||
                   tail.starts_with("quietPrefix=")) {
            const auto text = tail.substr(tail.find('=') + 1);
            size_t consumed = 0;
            const double value = std::stod(text, &consumed);
            if (consumed != text.size() || !std::isfinite(value))
                throw std::runtime_error("Invalid timing in groups TSV");
            if (tail.starts_with("quietPrefix=")) {
                if (!(group.consonant > 0 && group.consonant < double(draft.size()) / 24000.))
                    throw std::runtime_error("Invalid closure origin");
                const auto start = size_t(std::llround(group.consonant * 24000.));
                if (!quiet_before_burst(draft.subspan(start), value, group.vowel - group.consonant) ||
                    !std::all_of(draft.begin(), draft.begin()+start, [](float x) { return x == 0.f; }))
                    throw std::runtime_error("Unverified initial closure");
                group.padded_onset = true;
                group.quiet_prefix = value;
            } else if (tail.starts_with("targetC=")) group.target_c = value;
            else if (tail.starts_with("shortenedOtoMs=")) group.shortened_oto_ms = value;
            else if (tail.starts_with("pairedMs=")) group.paired_preutter_ms = value;
            else group.preutter_delta_ms = value;
            group.phones.resize(split);
        }
        groups.push_back(group);
    }
    if (groups.empty()) throw std::runtime_error("No warp groups");
    return groups;
}

std::string escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '\\' || c == '"') out += '\\';
        if (c == '\n' || c == '\r') out += ' ';
        else out += c;
    }
    return out;
}

bool diagnostic_only_warning(const std::string& warning) {
    return warning.find("repeat_risk:") != std::string::npos;
}

void validate_warp_plan(const WarpPlan& plan, bool allow_degraded) {
    if (allow_degraded) return;
    for (const auto& warning : plan.warnings) {
        if (!diagnostic_only_warning(warning)) {
            throw std::runtime_error("Render44 rejected degraded input: " + warning
                                     + "; use allow_degraded=1 only for diagnostics");
        }
    }
}

size_t crop_samples(const Render44Options& options) {
    const double samples = options.target_seconds * 44100.0;
    if (!std::isfinite(samples) || samples < .5 || samples > 4096 * 512 + 2)
        throw std::runtime_error("Invalid render44 target duration");
    const auto crop = options.target_samples ? options.target_samples : size_t(std::llround(samples));
    if (std::abs(double(crop) - samples) > 2.0 || crop > 4096 * 512)
        throw std::runtime_error("Inconsistent render44 sample boundaries");
    return crop;
}
} // namespace

Render44Result render44(const Render44Options& options) {
    if (!std::isfinite(options.source_seconds) || !std::isfinite(options.target_seconds)
        || options.source_seconds <= 0.0 || options.target_seconds <= 0.0)
        throw std::runtime_error("Invalid render44 durations");
    const auto draft = read_f32(options.draft24);
    const double expected_draft = options.source_seconds * 24000.0;
    if (std::fabs(double(draft.size()) - expected_draft) > 1.0)
        throw std::runtime_error("Draft sample count does not match SOURCE_SECONDS");
    const auto crop = crop_samples(options);
    const size_t out_frames = (crop + 511) / 512;
    const auto f0 = read_f32(options.f0_raw, out_frames);
    const auto groups = read_groups(options.groups_tsv, draft);
    const auto plan = plan_local_warp(groups, options.source_seconds, options.target_seconds, options.warp_alpha);
    if (!monotone(plan.output) || !monotone(plan.source))
        throw std::runtime_error("Native render44 produced non-monotone anchors");
    validate_warp_plan(plan, options.allow_degraded);

    const auto x44 = resample_audio(draft, 24000, 44100);
    const FineMel fine_mel;
    const auto fine = fine_mel.log_mel(x44);
    const size_t fine_frames = fine.size() / 128;
    const double fine_rate = 44100.0 / 128.0, out_rate = 44100.0 / 512.0;
    const auto warped = warp_frames_linear(fine, 128, fine_frames, fine_rate, plan, out_frames, out_rate);
    PcNsf vocoder(options.pcnsf_model);
    const auto raw = vocoder.synthesize(warped, out_frames, f0);
    if (!crop || crop > raw.size()) throw std::runtime_error("Invalid render44 crop size");
    const std::vector<float> cropped(raw.begin(), raw.begin() + long(crop));

    std::filesystem::create_directories(options.output_dir);
    write_f32(options.output_dir / "x44.f32", x44);
    write_f32(options.output_dir / "fine_mel.f32", fine);
    write_f32(options.output_dir / "warped_mel.f32", warped);
    write_f32(options.output_dir / "waveform.f32", raw);
    write_f32(options.output_dir / "waveform-crop.f32", cropped);
    write_wav(options.output_dir / "render44.wav", cropped, 44100);
    std::ofstream meta(options.output_dir / "metadata.json");
    meta << "{\n  \"draft_samples\": " << draft.size() << ",\n  \"x44_samples\": " << x44.size()
         << ",\n  \"fine_frames\": " << fine_frames << ",\n  \"warped_frames\": " << out_frames
         << ",\n  \"raw_samples\": " << raw.size() << ",\n  \"crop_samples\": " << crop
         << ",\n  \"target_seconds\": " << options.target_seconds
         << ",\n  \"groups\": " << groups.size() << ",\n  \"warnings\": [";
    for (size_t i = 0; i < plan.warnings.size(); ++i)
        meta << (i ? ", " : "") << '"' << escape(plan.warnings[i]) << '"';
    meta << "],\n  \"source_seconds\": " << options.source_seconds
         << ",\n  \"warp_alpha\": " << options.warp_alpha
         << ",\n  \"allow_degraded\": " << (options.allow_degraded ? "true" : "false") << "\n}\n";
    Render44Result result;
    result.draft_samples = draft.size();
    result.x44_samples = x44.size();
    result.fine_frames = fine_frames;
    result.out_frames = out_frames;
    result.raw_samples = raw.size();
    result.crop_samples = crop;
    result.warnings = plan.warnings.size();
    return result;
}

Render44Result render44_astraf0(const Render44AstraF0Options& options) {
    const size_t out_frames = (crop_samples(options) + 511) / 512;
    const auto draft = read_f32(options.draft24);
    const auto groups = read_groups(options.groups_tsv, draft);
    const auto plan = plan_local_warp(groups, options.source_seconds, options.target_seconds, options.warp_alpha);
    if (!monotone(plan.output) || !monotone(plan.source))
        throw std::runtime_error("Non-monotone anchors in render44_astraf0");
    validate_warp_plan(plan, options.allow_degraded);
    const auto x16 = resample_audio(draft, 24000, 16000);
    AstraF0 extractor(options.astraf0_model);
    const auto source = extractor.infer(x16, float(options.astraf0_threshold));
    const double source_rate = 16000.0 / 160.0;
    const double out_rate = 44100.0 / 512.0;
    std::vector<unsigned char> voiced(source.f0.size());
    for (size_t i = 0; i < voiced.size(); ++i) voiced[i] = source.uv[i] ? 0 : 1;
    const auto target = warp_f0_uv_safe(source.f0, voiced, source_rate, plan, out_frames, out_rate);
    std::filesystem::create_directories(options.output_dir);
    write_f32(options.output_dir / "astraf0_f0_source.f32", source.f0);
    write_f32(options.output_dir / "astraf0_confidence.f32", source.confidence);
    {
        std::ofstream out(options.output_dir / "astraf0_uv_source.u8", std::ios::binary);
        out.write(reinterpret_cast<const char*>(source.uv.data()), std::streamsize(source.uv.size()));
        if (!out) throw std::runtime_error("Cannot write source AstraF0 UV");
    }
    write_f32(options.output_dir / "f0.f32", target.hz);
    {
        std::ofstream out(options.output_dir / "warped_voiced.u8", std::ios::binary);
        out.write(reinterpret_cast<const char*>(target.voiced.data()), std::streamsize(target.voiced.size()));
        if (!out) throw std::runtime_error("Cannot write target voiced mask");
    }
    Render44AstraF0Options base = options;
    base.f0_raw = options.output_dir / "f0.f32";
    const auto result = render44(base);
    std::ofstream meta(options.output_dir / "astraf0_meta.json");
    meta << "{\n  \"astraf0_frames\": " << source.f0.size()
         << ",\n  \"astraf0_source_rate\": " << source_rate
         << ",\n  \"astraf0_unvoiced\": " << std::count(source.uv.begin(), source.uv.end(), (unsigned char)1)
         << ",\n  \"astraf0_source_nonzero_f0\": "
         << std::count_if(source.f0.begin(), source.f0.end(), [](float x) { return x > 0.f; })
         << ",\n  \"out_frames\": " << target.hz.size()
         << ",\n  \"out_voiced\": " << std::count(target.voiced.begin(), target.voiced.end(), (unsigned char)1)
         << ",\n  \"out_nonzero_f0\": "
         << std::count_if(target.hz.begin(), target.hz.end(), [](float x) { return x > 0.f; })
         << ",\n  \"threshold\": " << options.astraf0_threshold
         << ",\n  \"warp_alpha\": " << options.warp_alpha << "\n}\n";
    return result;
}

} // namespace gas
