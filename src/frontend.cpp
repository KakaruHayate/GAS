// SPDX-License-Identifier: MPL-2.0
// Implements the Mandarin Score subset of SoulX-Singer's DataProcessor.
#include "frontend.h"
#include "release.h"
#include "resample.h"
#include <dr_wav.h>
#include <pocketfft_hdronly.h>
#include <json.h> // parser from the pinned tifa.cpp source tree

#include <algorithm>
#include <cmath>
#include <complex>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace gas {
namespace {
namespace json = tifa_ggml::internal::json;
namespace fs = std::filesystem;
using std::runtime_error;
constexpr int fft = 1920, hop = 480, spectrum = fft / 2 + 1, pad = (fft - hop) / 2;

json::Value parse_file(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw runtime_error("Cannot read " + path.filename().string());
    std::string text(std::istreambuf_iterator<char>{file}, {});
    if (text.starts_with("\xef\xbb\xbf")) text.erase(0, 3);
    return json::parse(text);
}

Floats read_constants(const fs::path& path, size_t n) {
    std::ifstream file(path, std::ios::binary);
    Floats data(n);
    if (!file.read(reinterpret_cast<char*>(data.data()), n * sizeof(float)) || file.peek() != EOF)
        throw runtime_error("Invalid Mel constants");
    require_finite(data, "Mel constants");
    return data;
}

struct Note {
    std::string symbol;
    double duration = 0;
    int pitch = 0, type = 0;
};

std::vector<Note> read_notes(const fs::path& path) {
    auto root = parse_file(path);
    if (root.is_array() && root.arr.size() != 1) throw runtime_error("Expected one phrase per file");
    const auto& obj = root.is_array() ? root.arr[0] : root;
    auto field = [&](const char* name) {
        auto v = obj.find(name);
        if (!v || !v->is_string()) throw runtime_error(std::string("Missing Score field ") + name);
        return std::istringstream(v->str);
    };
    auto symbols = field("phoneme"), durations = field("duration");
    auto pitches = field("note_pitch"), types = field("note_type");
    std::vector<Note> notes;
    Note n;
    while (symbols >> n.symbol) {
        if (!(durations >> n.duration) || !(pitches >> n.pitch) || !(types >> n.type) ||
            !std::isfinite(n.duration) || n.duration <= 0 || n.pitch < 0 || n.pitch > 255 ||
            n.type < 0 || n.type > 255)
            throw runtime_error("Invalid Score note " + std::to_string(notes.size() + 1));
        if (n.symbol == "<AP>") n.symbol = "<SP>";
        if (n.symbol == "<SP>") {
            n.type = 1;
            if (!notes.empty() && notes.back().symbol == n.symbol && notes.back().pitch == n.pitch) {
                notes.back().duration += n.duration;
                continue;
            }
        }
        if (n.symbol.starts_with("en_")) throw runtime_error("English expansion is not implemented");
        notes.push_back(n);
    }
    std::string extra;
    if (notes.empty() || durations >> extra || pitches >> extra || types >> extra)
        throw runtime_error("Score field lengths disagree");
    return notes;
}
} // namespace

Frontend::Frontend(const fs::path& models)
    : basis_(read_constants(models / "mel_basis.f32", bins * spectrum)),
      window_(read_constants(models / "hann_window.f32", fft)) {
    auto phones = parse_file(models / "phone_set.json");
    for (const auto& s : phones.arr) {
        if (!s.is_string() || !vocab_.emplace(s.str, int64_t(vocab_.size())).second)
            throw runtime_error("Invalid vocabulary entry");
    }
    const bool extended = fs::is_regular_file(models / "gas-mandarin.onnx");
    if (vocab_.empty() || (extended ? vocab_.size() != mandarin_vocabulary : vocab_.size() > 3000))
        throw runtime_error("Invalid or unpaired Score vocabulary");
    for (size_t i = 0; i < phones.arr.size(); ++i) {
        const auto& value = phones.arr[i].str;
        const bool family = value.starts_with("zh_") && value.ends_with('~');
        if (family != (extended && i >= stock_vocabulary))
            throw runtime_error("Invalid Mandarin family vocabulary");
    }
}

void Frontend::expand(const fs::path& path, Tokens& tokens) const {
    const auto notes = read_notes(path);
    auto push = [&](const std::string& symbol, int pitch, int type) {
        auto it = vocab_.find(symbol);
        if (it == vocab_.end()) throw runtime_error("Unknown phoneme " + symbol);
        tokens.phoneme.push_back(it->second);
        tokens.pitch.push_back(pitch);
        tokens.type.push_back(type);
    };
    // The two segments each begin with PAD. Frame indices address the joined token stream.
    push("<PAD>", 0, 1);
    std::vector<int> bounds;
    double seconds = 0;
    for (const auto& note : notes) {
        const double start = seconds * 24000 / hop;
        if (start > max_frames) throw runtime_error("Score too long");
        bounds.push_back(int(std::nearbyint(start)));
        seconds += note.duration;
    }
    const double length = seconds * 24000 / hop;
    if (length < 1 || length >= max_frames + 1. || tokens.mel2note.size() + size_t(length) > max_frames)
        throw runtime_error("Invalid total Score duration");
    bounds.push_back(int(length));
    for (size_t j = 0; j < notes.size(); ++j) {
        const auto& note = notes[j];
        const int count = bounds[j+1] - bounds[j];
        if (count < 2) throw runtime_error("Too few frames for BOW/EOW at note " + std::to_string(j+1));
        auto id = int64_t(tokens.phoneme.size());
        push("<BOW>", note.pitch, note.type);
        push(note.symbol, note.pitch, note.type);
        push("<EOW>", note.pitch, note.type);
        tokens.mel2note.push_back(id);
        tokens.mel2note.insert(tokens.mel2note.end(), count - 2, id + 1);
        tokens.mel2note.push_back(id + 2);
    }
}

Floats Frontend::analyze(const fs::path& path, int frames) const {
    const int length = frames * hop;
    if (length <= pad) throw runtime_error("Prompt too short for reflection");
    drwav wav{};
    if (!drwav_init_file_w(&wav, path.c_str(), nullptr)) throw runtime_error("Cannot read prompt WAV");
    std::unique_ptr<drwav, decltype(&drwav_uninit)> close(&wav, drwav_uninit);
    if (wav.sampleRate != 24000 || wav.channels != 1 || wav.totalPCMFrameCount < unsigned(length))
        throw runtime_error("Expected mono 24 kHz WAV covering the entire prompt");
    Floats samples(length);
    if (drwav_read_pcm_frames_f32(&wav, length, samples.data()) != unsigned(length))
        throw runtime_error("Short prompt read");
    return analyze(samples, frames);
}

Floats Frontend::analyze(Samples samples, int frames) const {
    const int length = frames * hop;
    if (length <= pad || samples.size() != size_t(length)) throw runtime_error("Invalid prompt sample count");
    require_finite(samples, "prompt audio");

    Floats windowed(size_t(frames) * fft);
    for (int i = 0; i < frames; ++i) {
        for (int j = 0; j < fft; ++j) {
            int index = std::abs(i * hop + j - pad);
            if (index >= length) index = 2 * length - 2 - index;
            windowed[i * fft + j] = samples[index] * window_[j];
        }
    }
    using Complex = std::complex<float>;
    std::vector<Complex> freq(size_t(frames) * spectrum);
    pocketfft::r2c({fft, size_t(frames)}, {sizeof(float), sizeof(float) * fft},
                   {sizeof(Complex), sizeof(Complex) * spectrum}, pocketfft::shape_t{0},
                   pocketfft::FORWARD, windowed.data(), freq.data(), 1.f);
    Floats mel(size_t(frames) * bins);
    for (int i = 0; i < frames; ++i) {
        float magnitude[spectrum];
        for (int k = 0; k < spectrum; ++k)
            magnitude[k] = std::sqrt(std::norm(freq[i * spectrum + k]) + 1.e-9f);
        for (int j = 0; j < bins; ++j) {
            float value = 0;
            for (int k = 0; k < spectrum; ++k) value += magnitude[k] * basis_[j * spectrum + k];
            mel[i * bins + j] = (std::log(std::max(value, 1.e-5f)) + 4.92f) / std::sqrt(8.14f);
        }
    }
    require_finite(mel, "reference Mel");
    return mel;
}

Phrase Frontend::prepare(const fs::path& dir) const {
    Phrase result;
    expand(dir / "prompt.json", result.tokens);
    const auto p = result.tokens.mel2note.size();
    expand(dir / "target.json", result.tokens);
    result.target_frames = result.tokens.mel2note.size() - p;
    result.prompt = analyze(dir / "prompt.wav", int(p));
    return result;
}

Phrase Frontend::prepare(const HostScorePlan& plan) const {
    if (plan.target_frames < 2 || plan.target_frames > max_frames)
        throw runtime_error("Host Score target frame count outside model limits");
    Phrase result;
    auto find = [&](const std::string& symbol, const HostScoreSegment* segment = nullptr) -> int64_t {
        const auto it = vocab_.find(symbol);
        if (it != vocab_.end()) {
            if (symbol.ends_with('~') && (!segment ||
                (segment->score_token_source != "oto+tone-mean" &&
                 segment->score_token_source != "phoneme-override+tone-mean" &&
                 segment->score_token_source != "cvvcex-vowel-proxy" &&
                 segment->score_token_source != "cvvcex-rl-reference" &&
                 !segment->recorded_glide() &&
                 !(segment->type == 3 && segment->score_token_source == "extends-parent"))))
                throw runtime_error("Unverified Mandarin tone family " + symbol);
            return it->second;
        }
        auto message = "Host Score phoneme not in model vocabulary: " + symbol;
        if (!segment) throw runtime_error(message);
        bool missing_tone = false;
        if (!segment->untoned_candidate.empty()) {
            const auto prefix = "zh_" + segment->untoned_candidate;
            for (char tone = '1'; tone <= '5'; ++tone)
                missing_tone |= vocab_.contains(prefix + tone);
        }
        throw HostScoreError(plan, segment->note_index, segment->beat_tick,
            missing_tone ? "missing-tone" : "vocabulary",
            message + " at note " + std::to_string(segment->note_index));
    };
    auto append = [&](const std::string& symbol, int pitch, int type, int frames,
                      const HostScoreSegment* segment = nullptr) {
        if (frames < 2) throw runtime_error("Host Score segment needs at least two mel frames: " + symbol);
        if (pitch < 0 || pitch > 255 || type < 1 || type > 3)
            throw runtime_error("Host Score segment has invalid pitch or note type");
        const auto id = int64_t(result.tokens.phoneme.size());
        result.tokens.phoneme.push_back(find("<BOW>"));
        result.tokens.pitch.push_back(pitch);
        result.tokens.type.push_back(type);
        result.tokens.phoneme.push_back(find(symbol, segment));
        result.tokens.pitch.push_back(pitch);
        result.tokens.type.push_back(type);
        result.tokens.phoneme.push_back(find("<EOW>"));
        result.tokens.pitch.push_back(pitch);
        result.tokens.type.push_back(type);
        result.tokens.mel2note.push_back(id);
        result.tokens.mel2note.insert(result.tokens.mel2note.end(), size_t(frames - 2), id + 1);
        result.tokens.mel2note.push_back(id + 2);
    };
    result.tokens.phoneme.push_back(find("<PAD>"));
    result.tokens.pitch.push_back(0);
    result.tokens.type.push_back(1);

    int cursor = 0;
    for (const auto& segment : plan.segments) {
        if (segment.start_frame < cursor || segment.end_frame < segment.start_frame)
            throw runtime_error("Host Score segment frame range overlaps or reverses");
        if (segment.start_frame > cursor) {
            append("<SP>", 0, 1, segment.start_frame - cursor);
            cursor = segment.start_frame;
        }
        try {
            append(segment.phoneme, segment.pitch, segment.type, segment.end_frame - segment.start_frame, &segment);
        } catch (const HostScoreError&) {
            throw;
        } catch (const runtime_error& e) {
            throw runtime_error(std::string(e.what()) + " at note " + std::to_string(segment.note_index));
        }
        cursor = segment.end_frame;
    }
    if (cursor < plan.target_frames) append("<SP>", 0, 1, plan.target_frames - cursor);
    if (cursor > plan.target_frames) throw runtime_error("Host Score segments exceed target frames");
    result.target_frames = plan.target_frames;
    return result;
}

namespace {
// The host supplies bank-relative WAV paths. Keep the selected bank read-only
// and never let a request resolve a reference outside that directory.
Floats oto_slice(const fs::path& root, const HostPhone& phone, int output_rate) {
    const fs::path file{std::u8string(phone.oto_file.begin(), phone.oto_file.end())};
    if (file.empty() || file.has_root_path() || file.has_root_directory())
        throw runtime_error("Expected a bank-relative OTO recording");
    const auto path = fs::canonical(root / file);
    const auto relative = path.lexically_relative(root);
    if (relative.empty() || *relative.begin() == ".." || !fs::is_regular_file(path))
        throw runtime_error("Invalid OTO recording path");

    drwav wav{};
    if (!drwav_init_file_w(&wav, path.c_str(), nullptr)) throw runtime_error("Cannot read OTO WAV");
    std::unique_ptr<drwav, decltype(&drwav_uninit)> close(&wav, drwav_uninit);
    if (wav.channels < 1 || wav.channels > 2 || wav.sampleRate < 8000 || wav.sampleRate > 192000)
        throw runtime_error("Unsupported OTO WAV format");
    const double rate = wav.sampleRate;
    const double start = phone.oto_offset_ms * rate / 1000.;
    const double cut = phone.oto_cutoff_ms * rate / 1000.;
    const double end = cut < 0 ? start - cut : double(wav.totalPCMFrameCount) - cut;
    if (!(start >= 0 && start < end && end <= double(wav.totalPCMFrameCount) + 0.5 &&
          end - start <= rate * max_frames / 50. && end < 1.e15))
        throw runtime_error("Invalid OTO offset/cutoff");
    const auto first = std::llround(start);
    const auto count = size_t(std::llround(end) - first);
    if (count == 0 || !drwav_seek_to_pcm_frame(&wav, first)) throw runtime_error("Empty OTO slice");
    Floats pcm(count * wav.channels);
    if (drwav_read_pcm_frames_f32(&wav, count, pcm.data()) != count) throw runtime_error("Short OTO slice");
    if (wav.channels == 2) {
        for (size_t j = 0; j < count; ++j) pcm[j] = 0.5f * (pcm[2*j] + pcm[2*j+1]);
        pcm.resize(count);
    }
    require_finite(pcm, "OTO recording");
    return resample_audio(pcm, int(wav.sampleRate), output_rate);
}

Floats prepare_recording(const fs::path& root, const HostPhone& phone,
                         const HostScorePlan::RecordedWindow& window, size_t& skip) {
    auto clip = oto_slice(root, phone, 44100);
    const auto count = window.end_sample - window.start_sample;
    if (count < 3 || count > 4096 * 512)
        throw runtime_error("Invalid recorded window");
    if (window.kind != "cvvcex-breath") {
        skip = window.kind == "cvvcex-h" || (window.kind == "cvvcex-hl" && window.end_sample == host_sample_at(phone.end_ms))
            ? release_start(clip, phone.oto_preutter_ms) : ending_start(clip, phone.oto_preutter_ms);
        clip = fit_release(Samples(clip).subspan(skip), size_t(count), window.kind == "cvvcex-h");
    } else if (clip.size() > size_t(count)) {
        clip.resize(size_t(count));
    }
    if (clip.size() < 3) throw runtime_error("Recorded slice too short");
    const size_t fade = std::min<size_t>(221, clip.size() / 2);
    for (size_t i = 0; i < clip.size(); ++i) {
        const auto edge = std::min({i, clip.size() - 1 - i, fade});
        clip[i] *= float(phone.volume * double(edge) / double(fade));
    }
    require_finite(clip, "recorded audio");
    return clip;
}
} // namespace

HostPreparation Frontend::prepare_host(const HostRequest& request, const HostScorePlan& target_plan,
                                       const fs::path& voicebank, const fs::path& diagnostics) const {
    auto target = prepare(target_plan);
    const auto root = fs::canonical(voicebank);
    HostScorePlan reference;
    Floats recording;
    size_t skip = 0;
    const bool release = target_plan.recorded_release.has_value();
    std::vector<HostPreparation::Clip> events;
    for (const auto& event : target_plan.recorded_events) {
        const auto& phone = request.phones.at(event.phone_index);
        try {
            size_t cut = 0;
            auto samples = prepare_recording(root, phone, event, cut);
            events.push_back({std::move(samples), cut});
        } catch (const std::exception& e) {
            throw runtime_error("Recorded sequence at note " + std::to_string(event.note_index) +
                                " (" + phone.phoneme + "): " + e.what());
        }
    }
    if (const auto& event = release ? target_plan.recorded_release : target_plan.recorded_breath) {
        const auto& phone = request.phones.at(event->phone_index);
        try {
            recording = prepare_recording(root, phone, *event, skip);
        } catch (const std::exception& e) {
            throw runtime_error(std::string(release ? "Host recorded release note " : "Host recorded breath note ") +
                                std::to_string(event->note_index) +
                                " (" + phone.phoneme + "): " + e.what());
        }
    }
    Floats pcm;
    std::ostringstream audit;
    audit << std::setprecision(std::numeric_limits<double>::max_digits10);
    audit << "noteIndex\tphoneIndex\talias\tfile\toffsetMs\tcutoffMs\tpitch\tpitchSource\tstartFrame\tendFrame\n";
    for (const auto& s : target_plan.segments) {
        // Unlike a written '+', a CVVCEX+ slide has its own selected OTO.
        // Include it in the prompt as type 3, never as a new syllable.
        // RL's voiced section overlaps the edited vowel. Use this exact
        // recording in the prompt as a continuation, never as raw pitched
        // PCM in the output or as another target onset.
        const bool rl = s.score_token_source == "cvvcex-rl";
        if (s.type != 2 && !s.recorded_glide() && !rl) continue;
        const HostPhone* nucleus = nullptr;
        for (const auto& phone : request.phones) {
            if (phone.note_index == s.note_index && (phone.is_nucleus || rl) &&
                phone.position_tick == s.beat_tick) {
                nucleus = &phone;
                break;
            }
        }
        if (!nucleus)
            throw runtime_error("Missing OTO nucleus at note " + std::to_string(s.note_index));
        Floats clip;
        try {
            clip = oto_slice(root, *nucleus, 24000);
            if (rl) {
                const auto marker = size_t(std::llround(nucleus->oto_preutter_ms * 24));
                if (marker >= clip.size() || reference.segments.empty())
                    throw runtime_error("Invalid RL prompt marker");
                clip.resize(marker);
            }
        } catch (const std::exception& e) {
            throw runtime_error("Host reference note " + std::to_string(s.note_index) + " (" +
                                nucleus->phoneme + "): " + e.what());
        }
        // Preserve the recorded duration to within one hop. No fit to the target note.
        int frames = int(clip.size() / hop);
        if (frames < 2 || frames + reference.target_frames + target_plan.target_frames > max_frames)
            throw runtime_error("Invalid reference length at note " + std::to_string(s.note_index));
        clip.resize(size_t(frames) * hop);
        constexpr size_t fade = 120; // 5 ms at each cut edge.
        for (size_t j = 0; j < fade; ++j) {
            const float gain = float(j) / float(fade);
            clip[j] *= gain;
            clip[clip.size() - 1 - j] *= gain;
        }
        pcm.insert(pcm.end(), clip.begin(), clip.end());
        auto ref = s;
        if (rl) {
            ref.type = 3;
            ref.phoneme = reference.segments.back().phoneme;
            ref.score_token_source = "cvvcex-rl-reference";
        }
        ref.pitch = nucleus->oto_pitch.value_or(s.pitch);
        ref.start_frame = reference.target_frames;
        reference.target_frames += frames;
        ref.end_frame = reference.target_frames;
        reference.segments.push_back(ref);
        // The phone is the user's pronunciation. XSY can select another
        // subbank's actual OTO for this same phone without changing its name.
        const auto& alias = nucleus->oto_alias.empty() ? nucleus->phoneme : nucleus->oto_alias;
        audit << s.note_index << '\t' << (nucleus - request.phones.data()) << '\t' << alias
              << '\t' << nucleus->oto_file << '\t' << nucleus->oto_offset_ms << '\t' << nucleus->oto_cutoff_ms
              << '\t' << ref.pitch << '\t' << (nucleus->oto_pitch ? "oto" : "note-fallback")
              << '\t' << ref.start_frame << '\t' << ref.end_frame << '\n';
    }
    const bool no_singing = target_plan.rests_only() ||
        (request.phones.size() == 1 && target_plan.recorded_breath.has_value());
    if (reference.segments.empty() && !no_singing) throw runtime_error("Host reference has no sung nuclei");
    if (!diagnostics.empty()) {
        fs::create_directories(diagnostics);
        if (!pcm.empty()) write_wav(diagnostics / "prompt.wav", pcm, 24000);
        if (!recording.empty()) write_wav(diagnostics / (release ? "release.wav" : "breath.wav"), recording, 44100);
        for (size_t i = 0; i < events.size(); ++i) {
            const auto base = "recording-" + std::to_string(i);
            write_wav(diagnostics / (base + ".wav"), events[i].samples, 44100);
            std::ofstream info(diagnostics / (base + ".json"));
            if (!(info << "{\"skip\": " << events[i].skip << ", \"samples\": "
                       << events[i].samples.size() << "}\n")) throw runtime_error("Cannot write recording diagnostics");
        }
        if (release) {
            std::ofstream info(diagnostics / "release.json");
            if (!(info << "{\"releaseSkipSamples\": " << skip << ", \"recordedSamples\": "
                       << recording.size() << "}\n")) throw runtime_error("Cannot write release diagnostics");
        }
        std::ofstream table(diagnostics / "reference.tsv", std::ios::binary);
        std::ofstream plan(diagnostics / "plan.json", std::ios::binary);
        if (!(table << audit.str()) || !(plan << host_score_plan_json(target_plan)))
            throw runtime_error("Cannot write host reference diagnostics");
    }
    if (no_singing) return {std::move(target), std::move(recording)};
    auto result = prepare(reference);
    result.prompt = analyze(pcm, reference.target_frames);
    result.target_frames = target.target_frames;
    auto& joined = result.tokens;
    const auto offset = int64_t(joined.phoneme.size());
    for (auto index : target.tokens.mel2note) joined.mel2note.push_back(index + offset);
    joined.phoneme.insert(joined.phoneme.end(), target.tokens.phoneme.begin(), target.tokens.phoneme.end());
    joined.pitch.insert(joined.pitch.end(), target.tokens.pitch.begin(), target.tokens.pitch.end());
    joined.type.insert(joined.type.end(), target.tokens.type.begin(), target.tokens.type.end());
    return {std::move(result), std::move(recording), skip, std::move(events)};
}

void write_wav(const fs::path& path, Samples pcm, unsigned rate) {
    drwav_data_format format{drwav_container_riff, DR_WAVE_FORMAT_IEEE_FLOAT, 1, rate, 32};
    drwav out{};
    if (!drwav_init_file_write_w(&out, path.c_str(), &format, nullptr)) throw runtime_error("Cannot create WAV");
    auto written = drwav_write_pcm_frames(&out, pcm.size(), pcm.data());
    if (drwav_uninit(&out) != DRWAV_SUCCESS || written != pcm.size()) throw runtime_error("Cannot finish WAV");
}
} // namespace gas
