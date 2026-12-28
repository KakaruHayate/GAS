// SPDX-License-Identifier: MPL-2.0
#include "host_render.h"

#include "align.h"
#include "dit.h"
#include "frontend.h"
#include "host_request.h"
#include "host_score.h"
#include "model.h"
#include "pcnsf.h"
#include "render44.h"
#include "score.h"
#include "warp.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <random>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace gas {
namespace {
namespace fs = std::filesystem;

template<class T>
void write_binary(const fs::path& path, std::span<const T> values) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("Cannot write " + path.filename().string());
    out.write(reinterpret_cast<const char*>(values.data()), std::streamsize(values.size() * sizeof(T)));
    if (!out) throw std::runtime_error("Short write to " + path.filename().string());
}

template<class T>
void write_binary(const fs::path& path, const std::vector<T>& values) {
    write_binary(path, std::span<const T>(values.data(), values.size()));
}

std::vector<float> read_f32(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto bytes = in.tellg();
    if (!in || bytes <= 0 || size_t(bytes) % sizeof(float))
        throw std::runtime_error("Missing or invalid " + path.filename().string());
    in.seekg(0);
    std::vector<float> values(size_t(bytes) / sizeof(float));
    if (!in.read(reinterpret_cast<char*>(values.data()), bytes)) throw std::runtime_error("Short f32 read");
    return values;
}

std::string json_string(std::string_view text) {
    std::ostringstream out;
    out << '"';
    for (const unsigned char c : text) {
        switch (c) {
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            default: out << char(c); break;
        }
    }
    return out.str() + '"';
}

struct AlignmentSpan {
    double onset = 0.0;
    double offset = 0.0;
    bool present = false;
};

std::vector<AlignmentSpan> read_alignment(const fs::path& path, size_t count) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot read TIFA alignment");
    std::vector<AlignmentSpan> spans(count);
    size_t index = 0;
    std::string label;
    AlignmentSpan span;
    while (in >> index >> label >> span.onset >> span.offset) {
        if (index >= count || spans[index].present || span.onset < 0 || span.offset < span.onset)
            throw std::runtime_error("Invalid TIFA alignment span at token " + std::to_string(index));
        spans[index] = span;
        spans[index].present = true;
    }
    if (!in.eof()) throw std::runtime_error("Invalid TIFA alignment row");
    return spans;
}

const std::vector<std::string> initials{
    "zh", "ch", "sh", "b", "p", "m", "f", "d", "t", "n", "l", "g", "k", "h",
    "j", "q", "x", "r", "z", "c", "s", "y", "w"
};

std::pair<std::string, std::string> split_pinyin(const std::string& token) {
    if (!token.starts_with("zh_") || token.size() < 5)
        throw std::runtime_error("Host TIFA only supports Mandarin Score tokens: " + token);
    std::string syllable = token.substr(3);
    // '~' is the explicit GAS family embedding. It has the same segmental
    // spelling as its TONE3 members and contributes no pitch information.
    if (syllable.back() != '~' && (syllable.back() < '1' || syllable.back() > '5'))
        throw std::runtime_error("Mandarin Score token has no TONE3 digit: " + token);
    syllable.pop_back();
    std::string initial;
    for (const auto& candidate : initials) {
        if (syllable.starts_with(candidate)) {
            initial = candidate;
            break;
        }
    }
    std::string final = syllable.substr(initial.size());
    if (final.empty()) {
        final = initial;
        initial.clear();
    }
    // Restore the medial omitted in orthographic y/w syllables (e.g. you,
    // yan, wang). The Score token and the selected recording stay unchanged.
    if (final.starts_with("u:")) final.replace(0, 2, "v");
    if ((initial == "j" || initial == "q" || initial == "x" || initial == "y") &&
        final.starts_with('u')) final.front() = 'v';
    if (initial == "y") {
        if (final == "ou") final = "iu";
        else if (!final.starts_with('i') && !final.starts_with('v')) final = "i" + final;
    } else if (initial == "w") {
        if (final == "ei") final = "ui";
        else if (final == "en") final = "un";
        else if (!final.starts_with('u')) final = "u" + final;
    }
    // TIFA keeps the apical vowels distinct from the spelling used by pinyin.
    if (initial == "z" || initial == "c" || initial == "s") {
        if (final == "i") final = "i0";
    } else if (initial == "zh" || initial == "ch" || initial == "sh" || initial == "r") {
        if (final == "i") final = "ir";
    }
    return {initial, final};
}

struct GroupInput {
    size_t first_phone = 0;
    size_t vowel_phone = 0;
    int note_index = -1;
    std::string score_token;
    double position_ms = 0.0;
    double beat_ms = 0.0;
    std::string phones;
    std::vector<int> continuations;
    double preutter_delta_ms = 0;
    std::optional<double> paired_preutter_ms;
    std::optional<double> consonant_ms;
    bool omitted_glide = false;
    double reattack_lead = 0;
};

void validate_alignment(std::vector<GroupInput>& inputs, const std::vector<AlignmentSpan>& spans) {
    for (auto& input : inputs) {
        const auto& c = spans.at(input.first_phone);
        const auto& v = spans.at(input.vowel_phone);
        const auto note = std::to_string(input.note_index);
        if (!v.present || v.offset <= v.onset)
            throw std::runtime_error("Missing TIFA vowel at note " + note);
        if (!c.present || (input.first_phone != input.vowel_phone && c.offset > v.onset))
            throw std::runtime_error("Invalid TIFA onset at note " + note);
        if (input.consonant_ms && (input.first_phone == input.vowel_phone || c.onset == c.offset))
            throw std::runtime_error("Missing distinct draft C/V spans for host boundaries at note " + note);
        if (c.onset == c.offset) {
            // y/w are orthographic glides. If the model assigns the entire
            // onset to the compound final, the vowel itself is the only anchor.
            if (c.onset != v.onset || !(input.phones.starts_with("y ") || input.phones.starts_with("w ")))
                throw std::runtime_error("Zero-width TIFA consonant at note " + note);
            input.omitted_glide = true;
        }
    }
}

std::vector<GroupInput> write_alignment_inputs(const HostScorePlan& plan, const fs::path& phones_path,
                                               const fs::path& groups_path) {
    std::ofstream phones(phones_path);
    std::ofstream groups(groups_path);
    if (!phones || !groups) throw std::runtime_error("Cannot write TIFA alignment inputs");
    std::vector<GroupInput> result;
    int32_t group_id = 0;
    size_t phone_index = 0;
    bool can_extend = false;
    for (const auto& segment : plan.segments) {
        if (segment.type == 1 || segment.phoneme == "<SP>") {
            phones << "SP\n";
            groups << "0\n";
            ++phone_index;
            can_extend = false;
            continue;
        }
        // A slur has its own pitch and timing in Score but no new attack.
        if (segment.type == 3) {
            if (!can_extend || result.back().score_token != segment.phoneme)
                throw std::runtime_error("Invalid TIFA continuation at note " + std::to_string(segment.note_index));
            result.back().continuations.push_back(segment.note_index);
            continue;
        }
        auto [consonant, vowel] = split_pinyin(segment.phoneme);
        if (segment.score_token_source == "cvvcex-vowel-proxy" && segment.phoneme == "zh_yu~")
            consonant.clear(); // Bare ü after the apical vowel, without a y onset.
        ++group_id;
        const auto first = phone_index;
        if (!consonant.empty()) {
            phones << consonant << ' ';
            groups << group_id << ' ';
            ++phone_index;
        }
        phones << vowel << '\n';
        groups << group_id << '\n';
        result.push_back({first, phone_index, segment.note_index, segment.phoneme,
                          segment.position_ms, segment.beat_ms,
                          consonant.empty() ? vowel : consonant + " " + vowel, {},
                          segment.internal_preutter_delta_ms,
                          segment.paired_preutter ? segment.nucleus_preutter_ms : std::nullopt,
                          segment.consonant_ms});
        ++phone_index;
        can_extend = true;
    }
    if (result.empty()) throw std::runtime_error("Host Score plan has no sung TIFA groups");
    return result;
}

std::vector<WarpGroup> write_warp_groups(const HostRequest& request, const HostScorePlan& plan,
                                         std::vector<GroupInput>& inputs, Samples draft,
                                         const std::vector<AlignmentSpan>& spans, double source_shift,
                                         double target_shift, const fs::path& output) {
    std::ofstream out(output);
    if (!out) throw std::runtime_error("Cannot write local warp groups");
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    std::vector<WarpGroup> result;
    for (auto& input : inputs) {
        if (input.vowel_phone >= spans.size() || !spans[input.first_phone].present ||
            !spans[input.vowel_phone].present)
            throw std::runtime_error("TIFA omitted a required C/V span");
        const double beat = target_shift + (input.beat_ms - plan.position_ms) / 1000.0;
        if (!(beat >= 0.0 && beat < target_shift + plan.duration_ms / 1000.0 + 1.e-6))
            throw std::runtime_error("Host Score beat lies outside phrase duration");
        double consonant = source_shift + spans[input.first_phone].onset;
        const double vowel = source_shift + spans[input.vowel_phone].onset;
        // Identical pure vowels have no consonant token. For a directly
        // selected VV or the long vowel following its Aa slide, measure the
        // beginning of the rise. Do not infer a host VC or change the V.
        // Without a resolved valley the ordinary repeat-risk check applies.
        if (!result.empty() && input.first_phone == input.vowel_phone && input.phones == "a" &&
            result.back().phones == input.phones && input.score_token == "zh_a~" &&
            !input.consonant_ms && spans[input.first_phone-1].present &&
            spans[input.first_phone-1].offset == spans[input.first_phone].onset &&
            vowel-result.back().vowel >= .160 && beat-result.back().beat >= .160) {
            const auto it = std::find_if(request.phones.begin(), request.phones.end(),
                [&](const auto& p) { return p.note_index == input.note_index && p.is_nucleus; });
            if (it != request.phones.end() && it != request.phones.begin() && it->oto_pitch &&
                it->oto_alias == it->phoneme && it->raw_phoneme == it->phoneme && !it->is_overridden &&
                it->oto_phonetic + it->oto_suffix == it->phoneme && it->oto_preutter_ms > 0 &&
                it->oto_file.ends_with("_a_a_a.wav") && (it-1)->end_tick == it->position_tick &&
                ((it->oto_phonetic == "a a" && (it-1)->oto_phonetic == "a a" &&
                  (it-1)->oto_file == it->oto_file && (it-1)->oto_offset_ms == it->oto_offset_ms) ||
                 (it->oto_phonetic == "a_L" && (it-1)->oto_phonetic == "Aa" &&
                  inputs[result.size()-1].continuations == std::vector<int>{(it-1)->note_index}))) {
                auto lead = vowel_attack_lead(draft, spans[input.vowel_phone].onset);
                if (lead && *lead * 1000 <= it->oto_preutter_ms) {
                    input.reattack_lead = *lead;
                    consonant = vowel - *lead;
                }
            }
        }
        // Only a first nucleus on the phrase beat, with the full OTO
        // leading and a raw C at zero, can consume exactly the padded prefix.
        const auto& head = plan.segments.front();
        // A breath ends at the next edited preutterance. The generated
        // attack owns the complete following window, with a single V line.
        const bool after_breath = std::any_of(plan.recorded_events.begin(), plan.recorded_events.end(),
            [&](const auto& event) {
                return event.kind == "cvvcex-breath" && event.end_sample < host_sample_at(input.beat_ms) &&
                    std::any_of(plan.segments.begin(), plan.segments.end(), [&](const auto& s) {
                        return s.note_index == event.note_index && s.end_ms == input.beat_ms;
                    });
            });
        const bool padded = input.first_phone == 0 && spans.front().onset == 0 &&
            head.type == 2 && head.nucleus_preutter_ms && head.beat_tick == 0 &&
            std::abs(*head.nucleus_preutter_ms - plan.leading_ms) < 1.e-6 &&
            !head.nucleus_preutter_edited && !input.paired_preutter_ms && input.preutter_delta_ms == 0;
        out << consonant << '\t' << vowel << '\t' << beat << '\t' << input.phones;
        WarpGroup group{consonant, vowel, beat, true, input.phones};
        if (input.consonant_ms) {
            group.target_c = target_shift + (*input.consonant_ms - plan.position_ms) / 1000.0;
            out << "\ttargetC=" << *group.target_c;
        } else if (after_breath) {
            const auto it = std::find_if(plan.segments.begin(), plan.segments.end(),
                [&](const auto& s) { return s.note_index == input.note_index; });
            if (it == plan.segments.end() || !it->nucleus_preutter_ms || input.first_phone == input.vowel_phone)
                throw std::runtime_error("Unverified post-breath attack");
            group.paired_preutter_ms = it->nucleus_preutter_ms;
            out << "\tpairedMs=" << *group.paired_preutter_ms;
        } else if (input.paired_preutter_ms) {
            group.paired_preutter_ms = input.paired_preutter_ms;
            out << "\tpairedMs=" << *group.paired_preutter_ms;
        } else if (input.preutter_delta_ms != 0) {
            group.preutter_delta_ms = input.preutter_delta_ms;
            out << "\tdeltaMs=" << group.preutter_delta_ms;
        } else if (!input.first_phone && spans.front().onset == 0 && head.type == 2 &&
                   head.shortened_oto_ms && vowel - consonant > beat + 1.e-6 &&
                   (head.nucleus_preutter_edited || vowel - consonant > beat + .010001)) {
            group.shortened_oto_ms = head.shortened_oto_ms;
            out << "\tshortenedOtoMs=" << *group.shortened_oto_ms;
        } else if (padded) {
            group.padded_onset = true;
            const auto& p = request.phones.front();
            const double prefix = vowel - consonant - beat;
            // A replaced long CV has its own complete preutterance. A
            // closure included in TIFA's initial zh is not part of the burst.
            // Bound the omission by the measured quiet interval on the draft.
            if (input.phones.starts_with("zh ") && p.is_overridden && p.is_nucleus &&
                p.oto_alias == p.phoneme && p.oto_pitch && p.oto_phonetic.ends_with("_L") &&
                p.oto_phonetic + p.oto_suffix == p.phoneme && p.raw_position_tick == 0 &&
                p.raw_phoneme == "- " + p.oto_phonetic.substr(0, p.oto_phonetic.size()-2) + p.oto_suffix &&
                std::abs(p.oto_preutter_ms - plan.leading_ms) < 1.e-6 &&
                std::abs(p.leading_ms - plan.leading_ms) < 1.e-6 &&
                quiet_before_burst(draft, prefix, vowel - consonant)) {
                group.quiet_prefix = prefix;
                out << "\tquietPrefix=" << prefix;
            } else out << "\tpaddedOnset";
        }
        out << '\n';
        result.push_back(std::move(group));
    }
    return result;
}

bool is_rest_at_absolute(const HostScorePlan& plan, double absolute) {
    for (const auto& segment : plan.segments) {
        if (absolute >= segment.position_ms - 1.e-6 && absolute < segment.end_ms - 1.e-6)
            return segment.type == 1 || segment.phoneme == "<SP>";
    }
    return true;
}

float interpolate_pitch(const HostScorePlan& plan, double absolute_ms) {
    if (absolute_ms <= plan.pitch_times_ms.front()) return plan.pitches_by_tick.front();
    if (absolute_ms >= plan.pitch_times_ms.back()) return plan.pitches_by_tick.back();
    const auto hi = std::upper_bound(plan.pitch_times_ms.begin(), plan.pitch_times_ms.end(), absolute_ms);
    const size_t b = size_t(hi - plan.pitch_times_ms.begin()), a = b - 1;
    const double fraction = (absolute_ms - plan.pitch_times_ms[a]) /
                            (plan.pitch_times_ms[b] - plan.pitch_times_ms[a]);
    if (plan.pitches_by_tick[a] == 0 || plan.pitches_by_tick[b] == 0)
        return plan.pitches_by_tick[fraction < 0.5 ? a : b];
    return float(plan.pitches_by_tick[a] + fraction * (plan.pitches_by_tick[b] - plan.pitches_by_tick[a]));
}

void write_final_f0(const HostScorePlan& plan, size_t output_samples, const fs::path& path) {
    const double rate = 44100.0 / 512.0;
    const size_t frames = (output_samples + 511) / 512;
    std::vector<float> values(frames, 0.f);
    const double output_start_ms = plan.position_ms - plan.leading_ms;
    for (size_t i = 0; i < frames; ++i) {
        const double relative = (double(i) + 0.5) / rate;
        const double absolute_ms = output_start_ms + relative * 1000.0;
        if (is_rest_at_absolute(plan, absolute_ms)) continue;
        const double cents = interpolate_pitch(plan, absolute_ms);
        if (std::isfinite(cents) && cents > 0.0)
            values[i] = float(440.0 * std::pow(2.0, (cents / 100.0 - 69.0) / 12.0));
    }
    require_finite(values, "host final F0");
    write_binary(path, values);
}

struct ReferenceRow {
    std::vector<std::string> fields;
};

std::unordered_map<int, ReferenceRow> read_reference_table(const fs::path& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot read reference.tsv");
    std::unordered_map<int, ReferenceRow> rows;
    std::string line;
    if (!std::getline(in, line)) throw std::runtime_error("Empty reference.tsv");
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::vector<std::string> fields;
        std::string field;
        std::istringstream row(line);
        while (std::getline(row, field, '\t')) fields.push_back(field);
        if (fields.size() < 10) throw std::runtime_error("Malformed reference.tsv row");
        const int key = std::stoi(fields[0]);
        ReferenceRow reference{std::move(fields)};
        rows.emplace(key, std::move(reference));
    }
    return rows;
}

void write_score_map(const HostScorePlan& plan, const std::vector<GroupInput>& inputs,
                     const std::vector<AlignmentSpan>& spans, double source_shift,
                     double target_shift, const WarpPlan& warp,
                     const fs::path& reference_tsv, const fs::path& output) {
    const auto references = read_reference_table(reference_tsv);
    std::ofstream out(output, std::ios::binary);
    if (!out) throw std::runtime_error("Cannot write score map");
    out << "group\tnoteIndex\tscoreToken\tphones\tsourceC_raw_s\tsourceV_raw_s\tsourceC_layout_s\tsourceV_layout_s"
           "\ttargetOnsetAbsMs\ttargetBeatAbsMs\ttargetOnsetLayout_s\ttargetBeatLayout_s"
           "\treferencePhoneIndex\treferenceAlias\treferenceFile\treferenceOffsetMs\treferenceCutoffMs"
           "\treferencePitch\treferencePitchSource\treferenceStartFrame\treferenceEndFrame"
           "\toutputC_s\toutputV_s\tcontinuationNotes\tomittedGlide\tinternalPreutterDeltaMs\n";
    out << std::fixed << std::setprecision(9);
    size_t group = 0;
    for (const auto& input : inputs) {
        const auto& c = spans.at(input.first_phone);
        const auto& v = spans.at(input.vowel_phone);
        if (!c.present || !v.present) throw std::runtime_error("TIFA omitted a score-map span");
        out << (group + 1) << '\t' << input.note_index << '\t' << input.score_token << '\t' << input.phones
            << '\t' << c.onset << '\t' << v.onset
            << '\t' << source_shift + c.onset << '\t' << source_shift + v.onset
            << '\t' << input.position_ms << '\t' << input.beat_ms
            << '\t' << target_shift + (input.position_ms - plan.position_ms) / 1000.0
            << '\t' << target_shift + (input.beat_ms - plan.position_ms) / 1000.0;
        const auto ref = references.find(input.note_index);
        if (ref != references.end()) {
            const auto& f = ref->second.fields;
            for (size_t i = 1; i < f.size(); ++i) out << '\t' << f[i];
        } else {
            out << "\t-1\t\t\t\t\t\t\t\t";
        }
        const auto& row = warp.rows.at(group);
        out << '\t';
        if (row.consonant_anchor) out << row.output_consonant;
        else if ((input.first_phone == input.vowel_phone || input.omitted_glide) && row.vowel_anchor) out << row.beat;
        out << '\t';
        if (row.vowel_anchor) out << row.beat;
        out << '\t';
        for (size_t i = 0; i < input.continuations.size(); ++i)
            out << (i ? "," : "") << input.continuations[i];
        out << '\t' << input.omitted_glide << '\t' << input.preutter_delta_ms << '\n';
        ++group;
    }
}

void write_warp_diagnostics(std::span<const GroupInput> inputs, std::span<const WarpGroup> groups, const WarpPlan& plan,
                            double source_shift, double target_shift, const fs::path& output) {
    std::ofstream out(output, std::ios::binary);
    if (!out) throw std::runtime_error("Cannot write warp diagnostics");
    out << std::setprecision(17) << "{\n"
        << "  \"sourceShiftSeconds\": " << source_shift << ",\n"
        << "  \"targetShiftSeconds\": " << target_shift << ",\n"
        << "  \"sourceSeconds\": " << plan.source_total << ",\n"
        << "  \"targetSeconds\": " << plan.target_total << ",\n"
        << "  \"alpha\": " << plan.alpha << ",\n"
        << "  \"warnings\": [";
    for (size_t i = 0; i < plan.warnings.size(); ++i)
        out << (i ? ", " : "") << json_string(plan.warnings[i]);
    out << "],\n  \"anchors\": [";
    for (size_t i = 0; i < plan.output.size(); ++i)
        out << (i ? ", " : "") << "{\"output\": " << plan.output[i]
            << ", \"source\": " << plan.source[i] << '}';
    out << "],\n  \"groups\": [";
    for (size_t i = 0; i < groups.size(); ++i) {
        const auto& row = plan.rows.at(i);
        if (i) out << ',';
        out << "\n    {\"phones\": " << json_string(groups[i].phones)
            << ", \"sourceC\": " << groups[i].consonant
            << ", \"sourceV\": " << groups[i].vowel
            << ", \"targetBeat\": " << groups[i].beat;
        if (groups[i].target_c) out << ", \"targetC\": " << *groups[i].target_c;
        if (groups[i].shortened_oto_ms) out << ", \"shortenedOtoMs\": " << *groups[i].shortened_oto_ms;
        if (groups[i].quiet_prefix) out << ", \"quietPrefixSeconds\": " << groups[i].quiet_prefix;
        if (inputs[i].reattack_lead) out << ", \"vowelAttackSeconds\": " << inputs[i].reattack_lead;
        out << ", \"internalPreutterDeltaMs\": " << inputs[i].preutter_delta_ms
            << ", \"pairedPreutter\": " << (inputs[i].paired_preutter_ms ? "true" : "false")
            << ", \"outputConsonant\": " << row.output_consonant
            << ", \"consonantAnchor\": " << (row.consonant_anchor ? "true" : "false")
            << ", \"startsAtLayoutEdge\": " << (row.starts_at_layout_edge ? "true" : "false")
            << ", \"vowelAnchor\": " << (row.vowel_anchor ? "true" : "false")
            << ", \"skipped\": " << (row.skipped ? "true" : "false")
            << ", \"repeatRisk\": " << (row.repeat_risk ? "true" : "false")
            << ", \"warning\": " << json_string(row.warning) << '}';
    }
    out << "\n  ]\n}\n";
}

// Zero F0 alone still lets unvoiced synthesis through. Apply a single
// envelope to each run of written rests, only inside the unused interval.
// Protect the next attack and one 20 ms Score frame ahead of its onset.
using SilentWindows = std::vector<std::pair<int64_t, int64_t>>;

void silence_written_rests(Floats& audio, const HostScorePlan& plan, const WarpPlan& warp,
                           SilentWindows& windows) {
    const double origin = plan.position_ms - plan.leading_ms;
    const auto start = host_sample_at(origin);
    const auto& segments = plan.segments;
    size_t group = 0;
    for (size_t i = 0; i < segments.size();) {
        if (!segments[i].written_rest()) {
            if (segments[i].type == 2) ++group;
            ++i;
            continue;
        }
        const auto first = i++;
        while (i < segments.size() && segments[i].written_rest() &&
               std::abs(segments[i].position_ms - segments[i - 1].end_ms) < 1.e-6) ++i;
        // The recorded breath has its own fade and may start inside this rest.
        if (i < segments.size() && segments[i].score_token_source == "cvvcex-breath") continue;
        const bool head = first == 0;
        const bool tail = i == segments.size();
        const auto begin = head ? 0 : host_sample_at(segments[first].position_ms) - start;
        auto end = host_sample_at(segments[i - 1].end_ms) - start;
        if (group < warp.rows.size()) {
            const auto& next = warp.rows[group];
            const double onset = next.consonant_anchor ? next.output_consonant : next.beat;
            end = std::min(end, host_sample_at(origin + 1000. * (onset - 1. / plan.frame_rate)) - start);
        }
        if (begin < 0 || end > int64_t(audio.size())) throw std::runtime_error("Rest outside host layout");
        if (end <= begin) continue;
        // Keep both sides continuous, including when the available gap is short.
        const auto fade = std::min<int64_t>(221, (end - begin) / (head || tail ? 1 : 2));
        const auto down = head ? 0 : fade;
        const auto up = tail ? 0 : fade;
        for (int64_t j = 0; j < down; ++j)
            audio[size_t(begin + j)] *= float(down - j) / float(down);
        std::fill(audio.begin() + begin + down, audio.begin() + end - up, 0.f);
        if (begin + down < end - up)
            windows.emplace_back(start + begin + down, start + end - up);
        for (int64_t j = 0; j < up; ++j)
            audio[size_t(end - up + j)] *= float(j) / float(up);
    }
}

Floats render_singing(const HostRenderOptions& options, const HostRequest& request,
                      const HostScorePlan& plan, const Phrase& data,
                      size_t output_samples, HostRenderResult& result, double& source_length,
                      SilentWindows& windows) {
    const fs::path prepared = options.output_dir / "prepared";
    const fs::path draft_dir = options.output_dir / "draft";
    const fs::path align_dir = options.output_dir / "align";
    const fs::path render_dir = options.output_dir / "render44";
    fs::create_directories(draft_dir);
    fs::create_directories(align_dir);

    if (options.mode != Mode::cpu) {
        _putenv_s("GGML_VK_DISABLE_COOPMAT2", "1");
        _putenv_s("GGML_VK_DISABLE_COOPMAT", "1");
        _putenv_s("GGML_VK_DISABLE_F16", "1");
    }
    auto backend = open_backend(options.mode, 0);
    fs::path dit = options.models / "dit-f32.gguf";
    const bool vulkan = std::string(ggml_backend_name(backend.get())).starts_with("Vulkan");
    if (vulkan && fs::exists(options.models / "dit-f16.gguf")) dit = options.models / "dit-f16.gguf";
    Model model(dit, backend.get());
    Score score(options.models, model, match_dxgi(backend.get(), options.mode), options.mode);

    Floats positive(data.tokens.mel2note.size(), 1.f);
    Floats negative(data.target_frames, 1.f);
    Floats noise(data.target_frames * bins);
    std::mt19937 rng(options.seed);
    std::normal_distribution<float> normal;
    for (auto& value : noise) value = normal(rng);
    const size_t prompt_frames = data.prompt.size() / bins;
    const Floats condition = score.encode(data.tokens, prompt_frames + data.target_frames);
    const auto sampled = sample(model, backend.get(),
                                {data.prompt, noise, condition, positive, negative,
                                 0.5f / options.steps, 0.5f / options.steps},
                                options.steps, options.cfg, false);
    const Floats audio = score.decode(sampled.mel);
    write_binary(draft_dir / "prompt_mel.f32", data.prompt);
    write_binary(draft_dir / "condition.f32", condition);
    write_binary(draft_dir / "noise.f32", noise);
    write_binary(draft_dir / "positive_flow.f32", sampled.positive_flow);
    write_binary(draft_dir / "mel.f32", sampled.mel);
    write_binary(draft_dir / "pcm.f32", audio);
    write_wav(draft_dir / "draft.wav", audio, 24000);

    auto inputs = write_alignment_inputs(plan, align_dir / "phones.txt", align_dir / "groups.txt");
    align_draft(draft_dir / "draft.wav", align_dir / "phones.txt", options.tifa_model,
                align_dir / "alignment.tsv", vulkan ? "vulkan" : "cpu",
                align_dir / "tifa.json", align_dir / "groups.txt");
    const auto spans = read_alignment(align_dir / "alignment.tsv", inputs.back().vowel_phone + 1);
    validate_alignment(inputs, spans);
    const double leading_seconds = plan.leading_ms / 1000.0;
    const size_t leading_samples24 = size_t(std::llround(leading_seconds * 24000.0));
    std::vector<float> padded_audio(leading_samples24, 0.f);
    padded_audio.insert(padded_audio.end(), audio.begin(), audio.end());
    write_binary(draft_dir / "pcm-padded.f32", padded_audio);
    write_wav(draft_dir / "draft-padded.wav", padded_audio, 24000);
    const double source_seconds = double(padded_audio.size()) / 24000.0;
    const double target_seconds = leading_seconds + plan.duration_ms / 1000.0;
    const auto warp_groups = write_warp_groups(request, plan, inputs, audio, spans, leading_seconds, leading_seconds,
                                               align_dir / "groups.tsv");
    const auto warp_plan = plan_local_warp(warp_groups, source_seconds, target_seconds, options.warp_alpha);
    write_score_map(plan, inputs, spans, leading_seconds, leading_seconds, warp_plan,
                    prepared / "reference.tsv", align_dir / "score-map.tsv");
    write_warp_diagnostics(inputs, warp_groups, warp_plan, leading_seconds, leading_seconds,
                           align_dir / "warp.json");

    Render44Options render_options;
    render_options.draft24 = draft_dir / "pcm-padded.f32";
    render_options.groups_tsv = align_dir / "groups.tsv";
    render_options.source_seconds = source_seconds;
    render_options.target_seconds = target_seconds;
    render_options.target_samples = output_samples;
    render_options.f0_raw = align_dir / "f0.f32";
    render_options.pcnsf_model = options.pcnsf_model;
    render_options.output_dir = render_dir;
    render_options.warp_alpha = options.warp_alpha;
    const auto rendered = render44(render_options);
    result.draft_samples = audio.size();
    result.tifa_groups = inputs.size();
    result.warp_warnings = rendered.warnings;
    source_length = source_seconds;
    auto audio44 = read_f32(render_dir / "waveform-crop.f32");
    if (audio44.size() != output_samples) throw std::runtime_error("Unexpected host crop size");
    if (warp_plan.rows.front().starts_at_layout_edge) {
        // There is no leading silence left to absorb a step at sample zero.
        // Taper the first millisecond without cutting or moving the attack.
        constexpr size_t fade = 44;
        for (size_t i = 0; i < std::min(fade, audio44.size()); ++i)
            audio44[i] *= float(i) / float(fade);
    }
    silence_written_rests(audio44, plan, warp_plan, windows);
    return audio44;
}

void insert_release(Floats& output, const HostScorePlan::RecordedWindow& event, int64_t start, Samples clip) {
    const auto offset = event.start_sample - start;
    if (offset < 0 || event.end_sample - start != int64_t(output.size()) || clip.empty() ||
        int64_t(clip.size()) > event.end_sample - event.start_sample)
        throw std::runtime_error("Recorded release outside requested sample range");
    // The generated prefix remains byte-identical through the last sung
    // sample. Fade into the already tapered noise from the release boundary.
    const size_t fade = std::min<size_t>(221, clip.size() / 2);
    for (size_t i = 0; i < fade; ++i) {
        auto& y = output[size_t(offset) + i];
        y = y * float(fade - i) / float(fade) + clip[i];
    }
    std::copy(clip.begin() + fade, clip.end(), output.begin() + offset + fade);
    std::fill(output.begin() + offset + clip.size(), output.end(), 0.f);
}

void insert_breath(Floats& output, const HostScorePlan& plan, int64_t start, Samples clip) {
    const auto& event = *plan.recorded_breath;
    const auto offset = event.start_sample - start;
    if (offset < 0 || offset >= int64_t(output.size()) || clip.empty() ||
        clip.size() > output.size() - size_t(offset))
        throw std::runtime_error("Recorded breath outside requested sample range");
    if (event.phone_index != 0) {
        // The preceding explicit rest is the only space in which the host
        // permits us to fade out the generated signal. Never mix two breaths.
        auto first = plan.segments.size() - 2;
        while (first && plan.segments[first - 1].written_rest() &&
               std::abs(plan.segments[first - 1].end_ms - plan.segments[first].position_ms) < 1.e-6) --first;
        const auto rest = host_sample_at(plan.segments.at(first).position_ms) - start;
        if (rest < 0 || rest > offset) throw std::runtime_error("Recorded breath overlaps singing");
        const auto fade = std::min<int64_t>(221, offset - rest);
        for (int64_t j = 0; j < fade; ++j)
            output[size_t(rest + j)] *= float(fade - j) / float(fade);
        std::fill(output.begin() + rest + fade, output.end(), 0.f);
    }
    std::copy(clip.begin(), clip.end(), output.begin() + offset);
}

} // namespace

HostRenderResult host_render(const HostRenderOptions& options) {
    if (options.request.empty() || options.models.empty() || options.voicebank.empty() ||
        options.tifa_model.empty() || options.pcnsf_model.empty() || options.output_dir.empty())
        throw std::runtime_error("host-render requires request, models, voicebank, TIFA and PCNSF paths");
    if ((options.steps != 1 && options.steps != 2 && options.steps != 4 && options.steps != 8) ||
        !std::isfinite(options.cfg) || options.cfg < 0.f ||
        !std::isfinite(options.warp_alpha) || options.warp_alpha <= 0.0 || options.warp_alpha > 2.0)
        throw std::runtime_error("Invalid host-render settings");

    fs::create_directories(options.output_dir);
    const auto request = read_host_request(options.request);
    const auto plan = build_host_score_plan(request);
    if (plan.pitch_times_ms.empty() || plan.pitch_times_ms.size() != plan.pitches_by_tick.size())
        throw std::runtime_error("host-render requires pitchTimesMs and pitchesByTick");
    for (const float cents : plan.pitches_by_tick)
        if (!std::isfinite(cents) || cents < 0.f) throw std::runtime_error("Invalid host pitch in cents");
    if (plan.leading_ms < 0 || std::abs(plan.end_ms - plan.position_ms - plan.duration_ms) > 1.e-6)
        throw std::runtime_error("Negative preutterance or inconsistent host duration");
    const auto start = host_sample_at(plan.position_ms - plan.leading_ms);
    const auto position = host_sample_at(plan.position_ms);
    const auto end = host_sample_at(plan.end_ms);
    if (end <= position || end - start > 4096 * 512)
        throw std::runtime_error("Host layout outside pc-nsf frame range");
    const size_t leading = size_t(position - start);
    const size_t phrase_samples = size_t(end - position);
    const size_t output_samples = size_t(end - start);
    const fs::path prepared = options.output_dir / "prepared";
    const fs::path align_dir = options.output_dir / "align";
    fs::create_directories(align_dir);
    Frontend frontend(options.models);
    const auto input = frontend.prepare_host(request, plan, options.voicebank, prepared);
    const auto& data = input.score;
    write_binary(prepared / "prompt_mel.f32", data.prompt);
    write_binary(prepared / "phoneme.i64", data.tokens.phoneme);
    write_binary(prepared / "note_pitch.i64", data.tokens.pitch);
    write_binary(prepared / "note_type.i64", data.tokens.type);
    write_binary(prepared / "mel2note.i64", data.tokens.mel2note);

    HostRenderResult result;
    result.phrase_samples = phrase_samples;
    result.leading_samples = leading;
    result.output_samples = output_samples;
    write_final_f0(plan, output_samples, align_dir / "f0.f32");
    const double target_seconds = (plan.leading_ms + plan.duration_ms) / 1000.0;
    double source_seconds = 0;
    const bool no_singing = plan.rests_only() || (plan.recorded_breath && request.phones.size() == 1);
    SilentWindows windows;
    if (plan.rests_only()) windows.emplace_back(start, end);
    Floats output = no_singing ? Floats(output_samples, 0.f)
        : render_singing(options, request, plan, data, output_samples, result, source_seconds, windows);
    if (output.size() != output_samples)
        throw std::runtime_error("Host render output does not match leading plus phrase layout");
    if (plan.recorded_breath) insert_breath(output, plan, start, input.recording44);
    if (plan.recorded_release) insert_release(output, *plan.recorded_release, start, input.recording44);
    size_t recorded_samples = 0;
    for (size_t i = 0; i < plan.recorded_events.size(); ++i) {
        const auto& event = plan.recorded_events[i];
        const auto& clip = input.events.at(i).samples;
        const auto left = event.start_sample - start, right = event.end_sample - start;
        if (left < 0 || right > int64_t(output.size()) || right-left < int64_t(clip.size()) || clip.empty())
            throw std::runtime_error("Invalid recording placement");
        const size_t fade = std::min<size_t>(221, clip.size()/2);
        // Retain a single fade from singing into the first recording and
        // back into the next attack. Adjacent recordings already have fades.
        if (event.kind != "cvvcex-breath") {
            for (size_t j = 0; j < fade; ++j)
                output[size_t(left)+j] = output[size_t(left)+j] * float(fade-j) / float(fade) + clip[j];
            std::copy(clip.begin()+fade, clip.end(), output.begin()+left+fade);
        } else {
            std::copy(clip.begin(), clip.end(), output.begin()+left);
            const auto up = std::min<size_t>(44, output.size()-size_t(right));
            for (size_t j = 0; j < up; ++j) output[size_t(right)+j] *= float(j) / float(up);
        }
        std::fill(output.begin()+left+clip.size(), output.begin()+right, 0.f);
        recorded_samples += clip.size();
    }
    require_finite(output, "host render output");
    write_binary(options.output_dir / "render.f32", output);
    write_wav(options.output_dir / "render.wav", output, 44100);
    std::ofstream meta(options.output_dir / "host-render.json");
    meta << std::setprecision(17)
         << "{\n  \"schemaVersion\": 1,\n  \"kind\": \"gas.host.render\",\n  \"phraseHash\": "
         << json_string(request.phrase_hash) << ",\n  \"sourceSeconds\": " << source_seconds
         << ",\n  \"steps\": " << options.steps << ",\n  \"warpAlpha\": " << options.warp_alpha
         << ",\n  \"startSample\": " << start << ",\n  \"endSample\": " << end
         << ",\n  \"targetSeconds\": " << target_seconds << ",\n  \"leadingMs\": " << plan.leading_ms
         << ",\n  \"phraseSeconds\": " << plan.duration_ms / 1000.0
         << ",\n  \"draftSamples\": " << result.draft_samples << ",\n  \"phraseSamples\": " << phrase_samples
         << ",\n  \"leadingSamples\": " << leading << ",\n  \"outputSamples\": " << output.size()
         << ",\n  \"tifaGroups\": " << result.tifa_groups << ",\n  \"warpWarnings\": " << result.warp_warnings;
    meta << ",\n  \"timingVersion\": 2";
    if (std::any_of(plan.segments.begin(), plan.segments.end(), [](const auto& s) { return s.written_rest(); })) {
        // Absolute, half-open sample intervals. Exclude the fades, protected
        // attacks and any rest owned by a separately recorded breath.
        meta << ",\n  \"restWindowVersion\": 1,\n  \"silentWindows\": [";
        for (size_t i = 0; i < windows.size(); ++i)
            meta << (i ? ", " : "") << '[' << windows[i].first << ", " << windows[i].second << ']';
        meta << ']';
    }
    if (plan.recorded_breath)
        meta << ",\n  \"recordedBreath\": " << recorded_window_json(*plan.recorded_breath);
    if (plan.recorded_release)
        meta << ",\n  \"recordedRelease\": " << recorded_window_json(*plan.recorded_release)
             << ",\n  \"releaseSkipSamples\": " << input.release_skip;
    if (!input.recording44.empty())
        meta << ",\n  \"recordedSamples\": " << input.recording44.size();
    if (!input.events.empty()) {
        meta << ",\n  \"recordedSamples\": " << recorded_samples << ",\n  \"recordedEvents\": [";
        for (size_t i=0; i<input.events.size(); ++i) {
            auto event = recorded_window_json(plan.recorded_events[i]);
            event.pop_back();
            if (plan.recorded_events[i].kind == "cvvcex-breath") event += ", \"kind\": \"cvvcex-breath\"";
            meta << (i ? ", " : "") << event << ", \"skip\": " << input.events[i].skip
                 << ", \"samples\": " << input.events[i].samples.size() << '}';
        }
        meta << ']';
    }
    meta << "\n}\n";
    if (!meta) throw std::runtime_error("Cannot write host render metadata");
    return result;
}

} // namespace gas
