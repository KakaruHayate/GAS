// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "host_request.h"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace gas {

// A deterministic, model-independent Score plan made from the host snapshot.
// Classic aliases remain separate from model tokens. Phone ticks are relative
// to the phrase, milliseconds are absolute, frames start at phrase position.
struct HostScoreSegment {
    // Score token consumed by the model. host_phoneme retains the original
    // Classic alias for diagnostics and alignment reports.
    std::string phoneme;
    std::string host_phoneme;
    std::string score_token_source;
    // Diagnostic only. Never substitute a tone or change the model input.
    std::string untoned_candidate;
    int note_index = -1;
    int phone_count = 0;
    int pitch = 0;
    int type = 0; // 1=rest, 2=new note, 3=slur/continuation
    double position_ms = 0, end_ms = 0, duration_ms = 0;
    int64_t position_tick = 0, end_tick = 0, duration_tick = 0;
    double beat_ms = 0;
    int64_t beat_tick = 0;
    // Only a separate VC before the nucleus supplies an edited C boundary.
    std::optional<double> consonant_ms;
    std::optional<int> consonant_note_index;
    int extra_draft_frames = 0;
    int start_frame = 0, end_frame = 0;
    double tempo = 0, adjusted_tempo = 0, leading_ms = 0;
    std::optional<double> nucleus_preutter_ms;
    bool nucleus_preutter_edited = false;
    std::optional<double> shortened_oto_ms;
    double internal_preutter_delta_ms = 0;
    bool paired_preutter = false;

    bool written_rest() const {
        return type == 1 && phoneme == "<SP>" && score_token_source == "rest-lyric";
    }

    bool recorded_glide() const {
        return type == 3 && score_token_source == "cvvcex-glide";
    }
};

struct HostScorePlan {
    int schema_version = 1;
    std::string kind = "gas.score.plan";
    std::string phrase_hash;
    int track_no = 0;
    double position_ms = 0, end_ms = 0, duration_ms = 0, leading_ms = 0;
    int64_t position_tick = 0, end_tick = 0, duration_tick = 0, leading_tick = 0;
    int pitch_interval_ticks = 0;
    int frame_rate = 50;
    int target_frames = 0;
    std::vector<float> pitches_by_tick, dynamics_by_tick;
    std::vector<double> pitch_times_ms;
    std::vector<HostScoreSegment> segments;
    // Only a single, separately recorded tail is supported. The model sees
    // unvoiced time there, never the alias, an AP request or a second attack.
    struct RecordedWindow {
        size_t phone_index;
        int note_index;
        int64_t start_sample, end_sample;
        std::string kind;
    };
    std::optional<RecordedWindow> recorded_breath, recorded_release;
    std::vector<RecordedWindow> recorded_events;

    bool rests_only() const;
};

// Only the actual failing stage can select the first error. Keep its location
// separate from free-form text, which may contain aliases, newlines and braces.
struct HostScoreError : std::runtime_error {
    HostScoreError(const HostScorePlan& plan, int note_index, int64_t phone_tick,
                   const std::string& code, const std::string& message);
    HostScoreError(const HostScoreError& first, const std::string& details)
        : std::runtime_error(std::string(first.what()) + details), diagnostic(first.diagnostic) {}
    std::string diagnostic;
};

int64_t host_sample_at(double milliseconds);
std::string recorded_window_json(const HostScorePlan::RecordedWindow& event);
HostScorePlan build_host_score_plan(const HostRequest& request);
std::string host_score_plan_json(const HostScorePlan& plan);
std::string host_score_plan_summary(const HostScorePlan& plan);

} // namespace gas
