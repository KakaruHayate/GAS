// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace gas {

// One pronunciation group measured on the source draft. `consonant` is C_i,
// `vowel` is V_i, and `beat` is the target-axis onset B_i, all in seconds.
// A group without a vowel nucleus leaves `has_vowel=false`; no vowel is
// invented for it.
struct WarpGroup {
    double consonant = 0.0;
    double vowel = 0.0;
    double beat = 0.0;
    bool has_vowel = true;
    // Optional TIFA phone signature used only for repeat-risk diagnostics.
    std::string phones;
    // Only the host-applied manual change to an internal CV. The automatic
    // timing, including velocity, is already reflected in Score.
    double preutter_delta_ms = 0.0;
    std::optional<double> paired_preutter_ms;
    // Only the host can certify the first onset follows inserted silence.
    bool padded_onset = false;
    // Edited VC line on the output axis (seconds). When set, the host
    // supplies both boundaries and no duration estimate is needed.
    std::optional<double> target_c;
    // A single, selected CV can have less leading than the recorded OTO.
    // Its only target line is V. This is a source limit, not a second line.
    std::optional<double> shortened_oto_ms;
    // Duration before the actual burst, verified on the 24 kHz draft.
    // The unmodified TIFA C is still stored in consonant.
    double quiet_prefix = 0;
};

bool quiet_before_burst(std::span<const float> draft24, double prefix, double vowel);
std::optional<double> vowel_attack_lead(std::span<const float> draft24, double vowel);

struct WarpRow {
    double consonant = 0.0;
    double vowel = 0.0;
    double beat = 0.0;
    double source_consonant = 0.0;
    double target_consonant = 0.0;
    double output_consonant = 0.0;
    bool consonant_anchor = false;
    bool vowel_anchor = false;
    bool skipped = false;
    bool repeat_risk = false;
    bool starts_at_layout_edge = false;
    std::string warning;
};

// D holds output-axis anchor times, S the corresponding source-axis times.
// map_time() is the piecewise-linear map D -> S from DESIGN section 7.2.
struct WarpPlan {
    std::vector<double> output;
    std::vector<double> source;
    std::vector<WarpRow> rows;
    std::vector<std::string> warnings;
    double alpha = 1.0;
    double source_total = 0.0;
    double target_total = 0.0;
};

WarpPlan plan_local_warp(std::span<const WarpGroup> groups, double source_total,
                         double target_total, double alpha = 1.0);
double map_time(const WarpPlan& plan, double output_time);
bool monotone(const std::vector<double>& values);

struct F0Frames {
    std::vector<float> hz;
    std::vector<unsigned char> voiced;
};

// Reproduces the legacy --warp-f0 behavior: piecewise-linear interpolation of
// the source F0 values (including zeros) at W(t_out). This can smear an old UV
// gap into a new vowel; it is kept for reproducing the old experiment only.
std::vector<float> warp_f0_legacy_linear(std::span<const float> source, double source_rate,
                                         const WarpPlan& plan, size_t output_frames,
                                         double output_rate);

// Source-domain F0/UV transported through W. UV is carried discretely by the
// nearest source frame, never interpolated. A voiced F0 is interpolated only
// when both bracketing source frames are voiced; otherwise the nearest voiced
// value is held, so an old zero cannot create an artificial pitch dip.
F0Frames warp_f0_uv_safe(std::span<const float> source, std::span<const unsigned char> voiced,
                         double source_rate, const WarpPlan& plan, size_t output_frames,
                         double output_rate);

// Final/user F0 is sampled directly at output timestamps. It is deliberately
// NOT passed through map_time(): pitchbend and vibrato must stay at the
// project's output times.
F0Frames sample_final_f0(std::span<const float> final_f0, std::span<const unsigned char> voiced,
                         double final_rate, size_t output_frames, double output_rate);

// Warp continuous frame features (for example fine log-Mel) through W.
// Source layout is frame-major [source_frames][channels]; output is likewise
// [output_frames][channels]. Frame k has time (k+0.5)/source_rate, so the
// linear source position is t_src*source_rate - 0.5, clamped at the ends.
std::vector<float> warp_frames_linear(std::span<const float> source, size_t channels,
                                      size_t source_frames, double source_rate,
                                      const WarpPlan& plan, size_t output_frames,
                                      double output_rate);

} // namespace gas
