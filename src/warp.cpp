// SPDX-License-Identifier: MPL-2.0
#include "warp.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace gas {
namespace {
constexpr double eps = 1e-6;

void note(WarpPlan& plan, WarpRow& row, std::string warning) {
    plan.warnings.push_back("group " + std::to_string(plan.rows.size() + 1) + ": " + warning);
    if (row.warning.empty()) row.warning = std::move(warning);
}

double power(std::span<const float> samples) {
    double sum = 0.;
    for (double x : samples) sum += x * x;
    return sum / samples.size();
}
} // namespace

// An affricate at a phrase edge can be labelled from time zero, including
// the closure. Only omit a quiet lead-in ending in a noise floor, never
// the high-frequency burst itself. Keep at least one analysis bin ahead
// of the burst and require an energetic vowel immediately after it.
bool quiet_before_burst(std::span<const float> draft, double prefix, double vowel) {
    if (!(prefix > .010 && prefix <= .040 && vowel - prefix >= .030 &&
          vowel <= .200 && vowel + .020 <= double(draft.size()) / 24000.)) return false;
    const auto cut = size_t(std::llround(prefix * 24000.));
    const auto end = size_t(std::llround(vowel * 24000.));
    for (float x : draft.first(cut)) if (!(std::abs(x) < .032f)) return false;
    if (power(draft.first(cut)) > 1.e-4 || power(draft.subspan(cut-120, 360)) > 1.e-5 ||
        power(draft.subspan(end, 480)) < 1.e-3) return false;
    for (size_t i = cut + 240; i + 240 <= end; i += 120) {
        const auto frame = draft.subspan(i, 240);
        const double p = power(frame);
        double diff = 0.;
        for (size_t j = 1; j < frame.size(); ++j) {
            const double v = frame[j] - frame[j-1];
            diff += v * v;
        }
        if (p > 1.e-4 && diff / frame.size() > p) return true;
    }
    return false;
}

// Find an actual rearticulation, independent of the note pitch. Search
// centred 20 ms RMS windows every 5 ms, including the vowel marker. A flat
// or fading sustain, a tiny rise, or a minimum at a search edge is ambiguous.
std::optional<double> vowel_attack_lead(std::span<const float> draft, double vowel) {
    if (!(vowel >= .190 && vowel + .090 <= double(draft.size()) / 24000.)) return {};
    const auto v = size_t(std::llround(vowel * 24000.));
    auto level = [&](size_t center) { return power(draft.subspan(center-240, 480)); };
    size_t low = v;
    for (size_t t = v - 120; t >= v - 2400; t -= 120)
        if (level(t) < level(low)) low = t;
    if (v-low < 480 || v-low > 1920) return {};
    double before = 0., after = 0.;
    for (size_t t = 0; t <= 1920; t += 120) {
        before = std::max(before, level(low-t));
        after = std::max(after, level(v+t));
    }
    const double minimum = level(low);
    if (before < 1.e-4 || after < 1.e-4 || before < 2*minimum || after < 4*minimum) return {};
    return double(v-low) / 24000.;
}

// Mirrors .local/m1/warp/plan.py. This was first checked on the phrase-2
// grouped MeanFlow TIFA reading; the conservative fallback branches are kept
// explicit so failures stay visible in diagnostics rather than in a malformed
// time map.
WarpPlan plan_local_warp(std::span<const WarpGroup> groups, double source_total,
                         double target_total, double alpha) {
    if (!std::isfinite(source_total) || !std::isfinite(target_total) || source_total <= 0.0
        || target_total <= 0.0)
        throw std::invalid_argument("Warp totals must be positive finite seconds");
    if (!std::isfinite(alpha) || alpha <= 0.0)
        throw std::invalid_argument("Warp alpha must be positive and finite");
    WarpPlan plan;
    plan.alpha = alpha;
    plan.source_total = source_total;
    plan.target_total = target_total;
    plan.output.push_back(0.0);
    plan.source.push_back(0.0);
    std::string previous_phones;
    for (const auto& group : groups) {
        if (!std::isfinite(group.consonant) || !std::isfinite(group.vowel) || !std::isfinite(group.beat))
            throw std::invalid_argument("Non-finite warp group time");
        WarpRow row;
        row.consonant = group.consonant;
        row.vowel = group.vowel;
        row.beat = group.beat;
        if (group.quiet_prefix != 0.) {
            const double start = group.consonant + group.quiet_prefix;
            if (!group.padded_onset || !plan.rows.empty() || !group.has_vowel ||
                group.target_c || group.paired_preutter_ms || group.shortened_oto_ms ||
                group.preutter_delta_ms != 0 || alpha != 1. || group.beat < .030 ||
                !(group.quiet_prefix > .010 && group.quiet_prefix <= .040) ||
                std::abs(group.beat - group.consonant) > eps ||
                std::abs(group.vowel - start - group.beat) > eps ||
                group.vowel >= source_total - eps || group.beat >= target_total - eps)
                throw std::invalid_argument("Invalid initial closure");
            plan.source.front() = start;
            plan.output.push_back(group.beat);
            plan.source.push_back(group.vowel);
            row.consonant_anchor = row.vowel_anchor = row.starts_at_layout_edge = true;
            row.source_consonant = row.target_consonant = group.beat;
            previous_phones = group.phones;
            plan.rows.push_back(std::move(row));
            continue;
        }
        if (group.shortened_oto_ms) {
            const double recorded = *group.shortened_oto_ms / 1000.;
            // The entire raw attack is present, bounded by the actual
            // recording (+ one alignment bin). Only padding precedes it.
            // Reserve at least one full output hop before the vowel.
            if (!plan.rows.empty() || !group.has_vowel || group.target_c || group.padded_onset ||
                group.paired_preutter_ms || group.preutter_delta_ms != 0 || alpha != 1. ||
                !std::isfinite(recorded) || group.beat < 512. / 44100. ||
                std::abs(group.consonant - group.beat) > eps || recorded <= group.beat ||
                group.vowel - group.consonant <= group.beat ||
                group.vowel - group.consonant > recorded + .010 + eps ||
                group.vowel >= source_total - eps || group.beat >= target_total - eps)
                throw std::invalid_argument("Invalid shortened initial OTO window");
            plan.source.front() = group.consonant;
            plan.output.push_back(group.beat);
            plan.source.push_back(group.vowel);
            row.consonant_anchor = row.vowel_anchor = row.starts_at_layout_edge = true;
            row.source_consonant = group.vowel - group.consonant;
            row.target_consonant = group.beat;
            previous_phones = group.phones;
            plan.rows.push_back(std::move(row));
            continue;
        }
        if (group.target_c) {
            const double onset = *group.target_c;
            const bool at_origin = plan.rows.empty() && onset == 0 && group.consonant == 0;
            if (!group.has_vowel || !std::isfinite(onset) || group.padded_onset ||
                group.paired_preutter_ms || group.preutter_delta_ms != 0 ||
                group.vowel - group.consonant <= 1e-4 || group.beat - onset <= eps ||
                group.beat >= target_total - eps || group.vowel >= source_total - eps ||
                (!at_origin && (onset <= plan.output.back() + eps || group.consonant <= plan.source.back() + eps)))
                throw std::invalid_argument("Invalid independent C/V anchors at group " +
                                            std::to_string(plan.rows.size() + 1));
        }
        if (!group.has_vowel) {
            row.skipped = true;
            note(plan, row, "no_vowel_span: skip_anchor");
            plan.rows.push_back(std::move(row));
            continue;
        }
        double C = group.consonant;
        const double V = group.vowel;
        const double B = group.beat;
        if (C > V + eps) {
            C = V;
            note(plan, row, "C_after_V: clamp_C_to_V");
        }
        const double lc = V - C;
        if (!group.phones.empty() && group.phones == previous_phones && lc < 0.02) {
            row.repeat_risk = true;
            note(plan, row, "repeat_risk: repeated_phone_signature_tiny_onset_span");
        }
        if (!group.phones.empty()) previous_phones = group.phones;
        if (group.target_c) {
            // A supplied C replaces the duration rule. Never compress, shift
            // or drop either host boundary to make a conflict fit.
            const double onset = *group.target_c;
            if (onset != 0.) {
                plan.output.push_back(onset);
                plan.source.push_back(C);
            }
            plan.output.push_back(B);
            plan.source.push_back(V);
            row.consonant_anchor = row.vowel_anchor = true;
            row.source_consonant = lc;
            row.target_consonant = B - onset;
            row.output_consonant = onset;
            plan.rows.push_back(std::move(row));
            continue;
        }
        double target_lc = group.paired_preutter_ms ? *group.paired_preutter_ms / 1000.
                                                    : alpha * lc + group.preutter_delta_ms / 1000.;
        if ((group.paired_preutter_ms || group.preutter_delta_ms != 0) &&
            (!std::isfinite(target_lc) || lc <= 1e-4 || target_lc <= eps))
            throw std::invalid_argument("Invalid manual preutterance for consonant at group " +
                                        std::to_string(plan.rows.size() + 1));
        double cf = B - target_lc;
        row.source_consonant = lc;
        row.target_consonant = target_lc;
        bool skipped_cons = false;
        // The initial (0,0) only represents padding if the host explicitly
        // marked it. With a grid-sized onset discrepancy, use the entire
        // available preutterance for C..V. Drop no part of the real draft.
        // Never apply this to internal conflicts or manual timing.
        constexpr double hop = 480. / 48000.; // one TIFA frame
        if (plan.rows.empty() && group.padded_onset && B >= hop && std::abs(C - B) <= eps &&
            alpha == 1. && !group.paired_preutter_ms && group.preutter_delta_ms == 0 &&
            lc > 1e-4 && cf <= eps && cf >= -hop - eps) {
            plan.source.front() = C;
            row.consonant_anchor = row.starts_at_layout_edge = true;
            target_lc = B;
            cf = 0;
        } else if (lc > 1e-4) {
            if (cf <= plan.output.back() + eps || C <= plan.source.back() + eps) {
                const double available = B - plan.output.back();
                if (C > plan.source.back() + eps && available > 2 * eps) {
                    // Keep a real vowel nucleus: when the requested consonant
                    // does not fit, compress it to at most 80% of the room
                    // between the previous output anchor and this beat.
                    target_lc = std::min(target_lc, std::max(0.0, available * 0.8));
                    cf = B - target_lc;
                    note(plan, row, "short_consonant_conflict: compress_consonant");
                } else {
                    note(plan, row, "unreliable_consonant_anchor: skip_consonant_anchor");
                    skipped_cons = true;
                }
            }
            if (!skipped_cons && cf > plan.output.back() + eps && C > plan.source.back() + eps
                && cf < B - eps) {
                plan.output.push_back(cf);
                plan.source.push_back(C);
                row.consonant_anchor = true;
            }
        }
        row.target_consonant = skipped_cons ? 0.0 : target_lc;
        row.output_consonant = row.consonant_anchor ? cf : 0.0;
        if (B > plan.output.back() + eps && V > plan.source.back() + eps) {
            plan.output.push_back(B);
            plan.source.push_back(V);
            row.vowel_anchor = true;
        } else {
            note(plan, row, "beat_anchor_nonmonotone: skip_beat_anchor");
        }
        plan.rows.push_back(std::move(row));
    }
    if (target_total > plan.output.back() + eps && source_total > plan.source.back() + eps) {
        plan.output.push_back(target_total);
        plan.source.push_back(source_total);
    } else {
        plan.warnings.push_back("tail_anchor_nonmonotone: D_last=" + std::to_string(plan.output.back()) +
                                " S_last=" + std::to_string(plan.source.back()));
    }
    return plan;
}

double map_time(const WarpPlan& plan, double output_time) {
    const auto& d = plan.output;
    const auto& s = plan.source;
    if (d.empty() || d.size() != s.size()) throw std::invalid_argument("Invalid warp anchors");
    if (output_time <= d.front()) return s.front();
    if (output_time >= d.back()) return s.back();
    const auto hi = std::upper_bound(d.begin(), d.end(), output_time);
    const size_t b = size_t(hi - d.begin());
    const size_t a = b - 1;
    if (!(d[b] > d[a])) throw std::invalid_argument("Warp anchors are not increasing");
    const double fraction = (output_time - d[a]) / (d[b] - d[a]);
    return s[a] + fraction * (s[b] - s[a]);
}

bool monotone(const std::vector<double>& values) {
    if (values.empty()) return false;
    for (size_t i = 0; i < values.size(); ++i) {
        if (!std::isfinite(values[i])) return false;
        if (i && !(values[i] > values[i - 1])) return false;
    }
    return true;
}

namespace {
double output_center(size_t j, double output_rate) {
    return (double(j) + 0.5) / output_rate;
}

void check_f0_input(std::span<const float> hz, double rate, size_t frames, double output_rate) {
    if (hz.empty()) throw std::invalid_argument("Empty F0 track");
    if (!std::isfinite(rate) || rate <= 0.0 || !std::isfinite(output_rate) || output_rate <= 0.0
        || frames == 0)
        throw std::invalid_argument("Invalid F0 frame rates or count");
    for (float value : hz)
        if (!std::isfinite(value) || value < 0.0f)
            throw std::invalid_argument("Invalid F0 frequency");
}

F0Frames sample_voiced(std::span<const float> hz, std::span<const unsigned char> voiced,
                       double rate, double time) {
    const size_t n = hz.size();
    const double position = time * rate;
    const long nearest = std::clamp<long>(std::lround(position), 0, long(n) - 1);
    F0Frames out;
    out.hz.resize(1, 0.f);
    out.voiced.resize(1, 0);
    if (voiced[size_t(nearest)] == 0) return out;
    const long lower = long(std::floor(position));
    const long upper = lower + 1;
    float value = hz[size_t(nearest)];
    if (lower >= 0 && upper < long(n) && voiced[size_t(lower)] != 0 && voiced[size_t(upper)] != 0) {
        const float fraction = float(position - double(lower));
        value = hz[size_t(lower)] + fraction * (hz[size_t(upper)] - hz[size_t(lower)]);
    }
    out.hz[0] = value;
    out.voiced[0] = 1;
    return out;
}
} // namespace

std::vector<float> warp_f0_legacy_linear(std::span<const float> source, double source_rate,
                                         const WarpPlan& plan, size_t output_frames,
                                         double output_rate) {
    check_f0_input(source, source_rate, output_frames, output_rate);
    std::vector<float> out;
    out.reserve(output_frames);
    for (size_t j = 0; j < output_frames; ++j) {
        const double position = map_time(plan, output_center(j, output_rate)) * source_rate;
        const double clamped = std::clamp(position, 0.0, double(source.size() - 1));
        const size_t lower = size_t(std::floor(clamped));
        const size_t upper = std::min(lower + 1, source.size() - 1);
        const double fraction = clamped - double(lower);
        const float value = float(source[lower] + fraction * (source[upper] - source[lower]));
        out.push_back(value < 0.5f ? 0.f : value);
    }
    return out;
}

F0Frames warp_f0_uv_safe(std::span<const float> source, std::span<const unsigned char> voiced,
                         double source_rate, const WarpPlan& plan, size_t output_frames,
                         double output_rate) {
    check_f0_input(source, source_rate, output_frames, output_rate);
    if (voiced.size() != source.size()) throw std::invalid_argument("F0/UV length mismatch");
    F0Frames out;
    out.hz.reserve(output_frames);
    out.voiced.reserve(output_frames);
    for (size_t j = 0; j < output_frames; ++j) {
        const double source_time = map_time(plan, output_center(j, output_rate));
        const auto value = sample_voiced(source, voiced, source_rate, source_time);
        out.hz.push_back(value.hz[0]);
        out.voiced.push_back(value.voiced[0]);
    }
    return out;
}

F0Frames sample_final_f0(std::span<const float> final_f0, std::span<const unsigned char> voiced,
                         double final_rate, size_t output_frames, double output_rate) {
    check_f0_input(final_f0, final_rate, output_frames, output_rate);
    if (voiced.size() != final_f0.size()) throw std::invalid_argument("F0/UV length mismatch");
    F0Frames out;
    out.hz.reserve(output_frames);
    out.voiced.reserve(output_frames);
    for (size_t j = 0; j < output_frames; ++j) {
        const auto value = sample_voiced(final_f0, voiced, final_rate, output_center(j, output_rate));
        out.hz.push_back(value.hz[0]);
        out.voiced.push_back(value.voiced[0]);
    }
    return out;
}

std::vector<float> warp_frames_linear(std::span<const float> source, size_t channels,
                                      size_t source_frames, double source_rate,
                                      const WarpPlan& plan, size_t output_frames,
                                      double output_rate) {
    if (channels == 0 || source_frames == 0 || output_frames == 0)
        throw std::invalid_argument("Warp frame counts and channels must be positive");
    if (!std::isfinite(source_rate) || source_rate <= 0.0 || !std::isfinite(output_rate)
        || output_rate <= 0.0)
        throw std::invalid_argument("Invalid frame rates");
    if (source.size() != channels * source_frames)
        throw std::invalid_argument("Source feature size does not match frames*channels");
    std::vector<float> out(output_frames * channels);
    for (size_t j = 0; j < output_frames; ++j) {
        const double source_time = map_time(plan, output_center(j, output_rate));
        const double position = std::clamp(source_time * source_rate - 0.5, 0.0,
                                           double(source_frames - 1));
        const size_t lower = size_t(std::floor(position));
        const size_t upper = std::min(lower + 1, source_frames - 1);
        const double fraction = position - double(lower);
        const float* a = source.data() + lower * channels;
        const float* b = source.data() + upper * channels;
        float* dst = out.data() + j * channels;
        for (size_t c = 0; c < channels; ++c)
            dst[c] = float(double(a[c]) + fraction * (double(b[c]) - double(a[c])));
    }
    return out;
}
} // namespace gas
