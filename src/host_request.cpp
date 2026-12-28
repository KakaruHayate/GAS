// SPDX-License-Identifier: MPL-2.0
#include "host_request.h"

#include <json.h>

#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace gas {
namespace {
namespace json = tifa_ggml::internal::json;

const json::Value& need(const json::Value& obj, const char* key) {
    const auto* v = obj.find(key);
    if (!v) throw std::runtime_error(std::string("Host request missing ") + key);
    return *v;
}
double number(const json::Value& obj, const char* key) {
    const auto& v = need(obj, key);
    if (!v.is_number() || !std::isfinite(v.number)) throw std::runtime_error(std::string("Host request invalid number ") + key);
    return v.number;
}
std::string text(const json::Value& obj, const char* key) {
    const auto& v = need(obj, key);
    if (!v.is_string()) throw std::runtime_error(std::string("Host request invalid string ") + key);
    return v.str;
}
std::string optional_text(const json::Value& obj, const char* key) {
    const auto* v = obj.find(key);
    if (!v) return {};
    if (!v->is_string()) throw std::runtime_error(std::string("Host request invalid string ") + key);
    return v->str;
}
bool boolean(const json::Value& obj, const char* key) {
    const auto& v = need(obj, key);
    if (!v.is_bool()) throw std::runtime_error(std::string("Host request invalid bool ") + key);
    return v.boolean;
}
std::vector<float> floats(const json::Value& obj, const char* key) {
    const auto& v = need(obj, key);
    if (!v.is_array()) throw std::runtime_error(std::string("Host request invalid array ") + key);
    std::vector<float> out;
    out.reserve(v.arr.size());
    for (const auto& x : v.arr) {
        if (!x.is_number() || !std::isfinite(x.number)) throw std::runtime_error(std::string("Host request invalid curve ") + key);
        out.push_back(float(x.number));
    }
    return out;
}
} // namespace

HostRequest read_host_request(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot read host request");
    std::string source((std::istreambuf_iterator<char>(in)), {});
    const auto root = json::parse(source);
    if (!root.is_object()) throw std::runtime_error("Host request root must be an object");
    HostRequest r;
    r.schema_version = int(number(root, "schemaVersion"));
    r.kind = text(root, "kind");
    if (r.schema_version != 1 || r.kind != "gas.phrase.request")
        throw std::runtime_error("Unsupported gas host request schema/kind");
    r.phrase_hash = text(root, "phraseHash");
    r.score_language = optional_text(root, "scoreLanguage");
    r.is_prerender = boolean(root, "isPreRender");
    if (root.find("recordingSequence")) r.recording_sequence = boolean(root, "recordingSequence");
    r.track_no = int(number(root, "trackNo"));
    r.wavtool = text(root, "wavtool");
    r.position_tick = int64_t(number(root, "positionTick"));
    r.end_tick = int64_t(number(root, "endTick"));
    r.duration_tick = int64_t(number(root, "durationTick"));
    r.leading_tick = int64_t(number(root, "leadingTick"));
    r.position_ms = number(root, "positionMs");
    r.end_ms = number(root, "endMs");
    r.duration_ms = number(root, "durationMs");
    r.leading_ms = number(root, "leadingMs");
    r.pitch_interval_ticks = int(number(root, "pitchIntervalTicks"));
    r.pitches = floats(root, "pitchesByTick");
    r.dynamics = floats(root, "dynamicsByTick");
    if (const auto* times = root.find("pitchTimesMs")) {
        if (!times->is_array() || times->arr.size() != r.pitches.size())
            throw std::runtime_error("Host request pitchTimesMs length differs from pitchesByTick");
        for (const auto& t : times->arr) {
            if (!t.is_number() || !std::isfinite(t.number) ||
                (!r.pitch_times_ms.empty() && t.number <= r.pitch_times_ms.back()))
                throw std::runtime_error("Host request invalid pitchTimesMs");
            r.pitch_times_ms.push_back(t.number);
        }
    }
    for (const auto& n : need(root, "notes").arr) {
        HostNote x;
        x.lyric = text(n, "lyric"); x.tone = int(number(n, "tone")); x.tuning = int(number(n, "tuning"));
        x.adjusted_tone = number(n, "adjustedTone"); x.note_index = int(number(n, "noteIndex"));
        x.extends = int(number(n, "extends")); x.position_ms = number(n, "positionMs"); x.end_ms = number(n, "endMs");
        if (n.find("positionTick")) x.position_tick = int64_t(number(n, "positionTick"));
        x.score_token = optional_text(n, "scoreToken");
        x.score_token_source = optional_text(n, "scoreTokenSource");
        x.score_token_error = optional_text(n, "scoreTokenError");
        x.recording_kind = optional_text(n, "recordingKind");
        x.score_language = optional_text(n, "scoreLanguage");
        r.notes.push_back(std::move(x));
    }
    for (const auto& p : need(root, "phones").arr) {
        HostPhone x;
        x.phoneme = text(p, "phoneme"); x.note_index = int(number(p, "noteIndex"));
        if (p.find("isNucleus")) x.is_nucleus = boolean(p, "isNucleus");
        if (p.find("rawPositionTick")) x.raw_position_tick = int64_t(number(p, "rawPositionTick"));
        if (p.find("isOverridden")) x.is_overridden = boolean(p, "isOverridden");
        x.oto_file = optional_text(p, "otoFile");
        x.raw_phoneme = optional_text(p, "rawPhoneme");
        x.oto_alias = optional_text(p, "otoAlias");
        x.oto_phonetic = optional_text(p, "otoPhonetic");
        x.oto_suffix = optional_text(p, "otoSuffix");
        if (!x.oto_file.empty()) {
            x.oto_offset_ms = number(p, "otoOffsetMs");
            x.oto_cutoff_ms = number(p, "otoCutoffMs");
            if (p.find("otoPreutterMs")) x.oto_preutter_ms = number(p, "otoPreutterMs");
            if (auto* pitch = p.find("otoPitch"); pitch && pitch->is_number()) {
                if (pitch->number < 0 || pitch->number > 127 || std::trunc(pitch->number) != pitch->number)
                    throw std::runtime_error("Host request invalid otoPitch");
                x.oto_pitch = int(pitch->number);
            }
        }
        x.position_tick = int64_t(number(p, "positionTick")); x.end_tick = int64_t(number(p, "endTick"));
        x.duration_tick = int64_t(number(p, "durationTick")); x.leading_tick = int64_t(number(p, "leadingTick"));
        x.position_ms = number(p, "positionMs"); x.end_ms = number(p, "endMs");
        x.duration_ms = number(p, "durationMs"); x.leading_ms = number(p, "leadingMs");
        x.tempo = number(p, "tempo"); x.adjusted_tempo = number(p, "adjustedTempo");
        x.preutter_ms = number(p, "preutterMs"); x.overlap_ms = number(p, "overlapMs");
        if (p.find("appliedPreutterDeltaMs"))
            x.applied_preutter_delta_ms = number(p, "appliedPreutterDeltaMs");
        if (p.find("volume")) x.volume = number(p, "volume");
        x.dur_correction_ms = number(p, "durCorrectionMs"); x.resampler = text(p, "resampler");
        x.direct = boolean(p, "direct");
        for (const auto& f : need(p, "flags").arr) {
            HostFlag g;
            g.name = text(f, "name"); g.abbr = text(f, "abbr");
            const auto* value = f.find("value");
            if (value && value->is_number()) g.value = int(value->number);
            x.flags.push_back(std::move(g));
        }
        r.phones.push_back(std::move(x));
    }
    if (r.phones.empty()) throw std::runtime_error("Host request has no phones");
    if (!(r.end_ms >= r.position_ms) || !(r.end_tick >= r.position_tick))
        throw std::runtime_error("Host request has an invalid phrase extent");
    for (size_t i = 0; i < r.phones.size(); ++i) {
        const auto& p = r.phones[i];
        if (!(p.end_ms > p.position_ms) || !(p.duration_ms > 0) ||
            std::fabs(p.duration_ms - (p.end_ms - p.position_ms)) > 1.e-3)
            throw std::runtime_error("Host request has invalid phone span or duration");
        if (p.resampler != "GAS" || p.direct)
            throw std::runtime_error("Host request conflict: every phone must be non-direct GAS (got " + p.phoneme + ", " +
                                     (p.direct ? "direct" : p.resampler) + ") at phone " +
                                     std::to_string(i) + ", note " + std::to_string(p.note_index));
    }
    return r;
}

std::string host_request_summary(const HostRequest& r) {
    std::ostringstream out;
    out << "{\"schemaVersion\": " << r.schema_version << ", \"phraseHash\": \"" << r.phrase_hash
        << "\", \"trackNo\": " << r.track_no << ", \"notes\": " << r.notes.size() << ", \"phones\": " << r.phones.size()
        << ", \"positionMs\": " << r.position_ms << ", \"endMs\": " << r.end_ms << ", \"leadingMs\": " << r.leading_ms
        << ", \"pitches\": " << r.pitches.size() << ", \"dynamics\": " << r.dynamics.size() << "}";
    return out.str();
}

} // namespace gas
