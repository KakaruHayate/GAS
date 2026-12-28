// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace gas {

// Native reader for the M2 OpenUtau host request snapshot.
struct HostFlag {
    std::string name, abbr;
    std::optional<int> value;
};

struct HostPhone {
    std::string phoneme;
    bool is_nucleus = false;
    bool is_overridden = false;
    std::string oto_file;
    std::string oto_alias, oto_phonetic, oto_suffix, raw_phoneme;
    std::optional<int> oto_pitch;
    double oto_offset_ms = 0, oto_cutoff_ms = 0, oto_preutter_ms = 0;
    int note_index = -1;
    std::optional<int64_t> raw_position_tick;
    int64_t position_tick = 0, end_tick = 0, duration_tick = 0, leading_tick = 0;
    double position_ms = 0, end_ms = 0, duration_ms = 0, leading_ms = 0;
    double tempo = 0, adjusted_tempo = 0;
    double preutter_ms = 0, overlap_ms = 0, dur_correction_ms = 0;
    double applied_preutter_delta_ms = 0;
    double volume = 1;
    std::string resampler;
    bool direct = false;
    std::vector<HostFlag> flags;
};

struct HostNote {
    std::string lyric;
    int tone = 0, tuning = 0;
    double adjusted_tone = 0;
    int note_index = -1, extends = -1;
    std::optional<int64_t> position_tick;
    double position_ms = 0, end_ms = 0;
    // Optional language/model token. Empty keeps compatibility with legacy
    // diagnostic dumps, where the Classic alias is the only spelling.
    std::string score_token;
    std::string score_token_source;
    std::string score_token_error;
    std::string recording_kind;
    std::string score_language;
};

struct HostRequest {
    int schema_version = 0;
    std::string kind, phrase_hash, wavtool, score_language;
    bool is_prerender = false;
    bool recording_sequence = false;
    int track_no = 0;
    int64_t position_tick = 0, end_tick = 0, duration_tick = 0, leading_tick = 0;
    double position_ms = 0, end_ms = 0, duration_ms = 0, leading_ms = 0;
    int pitch_interval_ticks = 0;
    std::vector<float> pitches, dynamics;
    std::vector<double> pitch_times_ms;
    std::vector<HostNote> notes;
    std::vector<HostPhone> phones;
};

HostRequest read_host_request(const std::filesystem::path& path);
std::string host_request_summary(const HostRequest& request);

} // namespace gas
