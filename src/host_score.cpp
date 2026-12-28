// SPDX-License-Identifier: MPL-2.0
#include "host_score.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace gas {
namespace {
constexpr int frame_rate = 50;

bool rest_phone(const std::string& phoneme) {
    return phoneme.empty() || phoneme == "SP" || phoneme == "AP" || phoneme == "EP" || phoneme == "GS";
}

bool pitch_suffix(std::string_view value) {
    return (value.size() == 2 || (value.size() == 3 && value[1] == '#')) &&
        value.front() >= 'A' && value.front() <= 'G' && value.back() >= '0' && value.back() <= '9';
}

// Lianyu's CVVCEX+ Voice table is case sensitive. Even e.g. "Ian"
// with a matching bracketed hint is a performance between CV and VC.
bool glide_sample(const HostPhone& p) {
    if (!p.is_nucleus || p.oto_alias != p.phoneme) return false;
    const auto slash = p.oto_file.find_last_of("/\\");
    if (slash == std::string::npos || !p.oto_file.ends_with(".wav")) return false;
    const std::string_view dir(p.oto_file.data(), slash);
    const auto pitch = dir.substr(0, dir.size() > 1 && dir[1] == '#' ? 3 : 2);
    if (!pitch_suffix(pitch) || !p.phoneme.ends_with(pitch)) return false;
    const auto bank = dir.substr(pitch.size());
    if (bank != " Voice" && bank != "_Voice_new" && bank != "Soft Voice" &&
        bank != "Falsetto Voice") return false;
    static const std::unordered_set<std::string> table{
        "Aa", "aA", "Aai", "aaI", "aAi", "Aan", "aaN", "aAn", "Aang", "aaNG", "aAng",
        "Aao", "aaO", "aAo", "Ee", "eE", "E7", "7E", "Eei", "eeI", "eEi", "Een", "eeN",
        "eEn", "Eeng", "eeNG", "eEng", "Eong", "eoNG", "eOng", "Eer", "Ii", "iI", "I0",
        "0I", "Ia", "iA", "Ian", "iaN", "iAn", "Iang", "iaNG", "Iao", "iaO", "Ie", "iE",
        "Iin", "iiN", "iIn", "Iing", "iiNG", "iIng", "Iong", "ioNG", "Iou", "ioU", "Ir",
        "iR", "Oong", "ooNG", "oOng", "Oou", "ooU", "oOu", "Uu", "uU", "Ua", "uA", "Uai",
        "uaI", "Uan", "uaN", "Uang", "uaNG", "Uei", "ueI", "Uen", "ueN", "Uo", "uO",
        "Vv", "vV", "Van", "vaN", "vAn", "Ve", "vE", "Vvn", "vvN", "vVn"};
    const auto stem = p.phoneme.substr(0, p.phoneme.size() - pitch.size());
    return table.contains(stem) && ((p.oto_phonetic == stem && p.oto_suffix == pitch) ||
        (p.oto_phonetic == p.phoneme && p.oto_suffix.empty()));
}

// The CVVCEX+ manual places a slide between a CV and its outgoing VC.
// Match only audited Voice recordings. The following vowel tail corroborates
// a transition even when a hand-edited CV differs from the original lyric.
bool glide_recording(const HostNote& n, const HostPhone& p, const HostPhone& next) {
    const bool return_o = n.lyric == "ou" && p.is_overridden && p.oto_phonetic == "uO" &&
        p.raw_phoneme.starts_with("o ou") && pitch_suffix(p.raw_phoneme.substr(4));
    const std::string key = return_o ? "uO" : n.lyric;
    if (!glide_sample(p) || n.extends >= 0 || !n.score_token.empty() || !n.score_token_error.empty() ||
        n.score_language != "ZH" || !n.position_tick || p.raw_position_tick != n.position_tick ||
        !p.oto_pitch || p.oto_preutter_ms <= 0 || p.leading_ms < 0 ||
        !p.phoneme.starts_with(key) || !pitch_suffix(p.phoneme.substr(key.size())) ||
        (!return_o && (!p.raw_phoneme.starts_with(key) || !pitch_suffix(p.raw_phoneme.substr(key.size())))) ||
        next.note_index == p.note_index || p.end_tick != next.position_tick ||
        std::abs(p.end_ms - next.position_ms) > 1.e-6) return false;
    struct Entry { std::string_view file, tails; };
    static const std::unordered_map<std::string_view, Entry> table{
        {"Aa", {"ka_a_ka_a.wav", "a"}}, {"Aai", {"kai_i_kai_ai.wav", "ai"}},
        {"Aang", {"tang_ng_tang_ang.wav", "ang"}}, {"Aao", {"shao_o_shao_ao.wav", "ao"}},
        {"Ee", {"ke_e_ke_e.wav", "e"}}, {"E7", {"k7_7_k7_7.wav", "7"}},
        {"Een", {"nen_n_nen_en.wav", "en"}}, {"Ii", {"ji_i_ji_i.wav", "i ing"}},
        {"Ian", {"xian_n_xian_en0.wav", "en0"}}, {"iaN", {"xian_n_xian_en0.wav", "en0"}},
        {"Ie", {"qie_e0_qie_e0.wav", "e0"}}, {"Iin", {"lin_n_lin_in.wav", "in"}},
        {"Iing", {"ting_ng_ting_ing.wav", "ing"}}, {"Iou", {"xiu_u_xiu_ou.wav", "ou"}},
        {"Ir", {"zhi_ir_zhi_ir.wav", "ir"}}, {"Oou", {"tou_u_tou_ou.wav", "ou"}},
        {"ooNG", {"kong_ng_kong_ong.wav", "ong"}}, {"Uu", {"ku_u_ku_u.wav", "u"}},
        {"uU", {"ku_u_ku_u.wav", "u"}}, {"Uang", {"guang_ng_guang_ang.wav", "ang"}},
        {"Uei", {"tui_i_tui_ei.wav", "ei i"}}, {"Uo", {"kuo_o_kuo_o.wav", "o"}},
        {"Ve", {"nue_{_nue_{.wav", "{"}}, {"Vv", {"lv_v_lv_v.wav", "v"}},
        {"uO", {"kuo_o_kuo_o.wav", "o"}}, {"eOng", {"_feng_@ng.wav", "@+UN"}},
    };
    const auto it = table.find(key);
    if (it == table.end() || p.oto_file.substr(p.oto_file.find_last_of("/\\") + 1) != it->second.file ||
        next.oto_alias != next.phoneme || next.oto_file.empty()) return false;
    // Two separately selected phases. The second phase is validated
    // independently against its own outgoing VC on the next iteration.
    if (n.lyric == "Uu" && glide_sample(next) && next.phoneme.starts_with("uU") &&
        pitch_suffix(next.phoneme.substr(2)) && next.oto_file == p.oto_file &&
        next.oto_offset_ms > p.oto_offset_ms) return true;
    if (key == "Uo" && glide_sample(next) && next.oto_phonetic == "uO" && next.is_overridden &&
        next.raw_phoneme.starts_with("o ou") && next.oto_file.ends_with("kuo_o_kuo_o.wav")) return true;
    if (key == "eOng" && glide_sample(next) && next.phoneme == p.phoneme &&
        next.oto_file == p.oto_file && next.oto_offset_ms == p.oto_offset_ms) return true;
    // A direct VV may start the following note without a separate VC.
    if (n.lyric == "Aa" && next.is_nucleus && next.oto_phonetic == "a_L") return true;
    const auto space = next.phoneme.find(' ');
    if (!space || space == std::string::npos) return false;
    std::istringstream tails{std::string(it->second.tails)};
    for (std::string tail; tails >> tail;)
        if (next.phoneme.substr(0, space) == tail) return true;
    return false;
}

// Some writers put the incoming VC on a separate note before a "- CV".
// Keep the host phone and its owner intact. Join only a verified transition
// between a selected slide and the matching next nucleus, with no extra attack.
bool separate_vc(const HostNote& owner, const HostPhone& vc, const HostPhone& cv,
                 const HostNote& next, const HostScoreSegment& slide) {
    if (!slide.recorded_glide() || owner.extends >= 0 || next.extends >= 0 ||
        owner.score_language != "ZH" || next.score_language != "ZH" ||
        !owner.score_token.empty() || !owner.score_token_error.empty() || !owner.recording_kind.empty() ||
        !next.score_token.starts_with("zh_") || !next.score_token_error.empty() ||
        !vc.is_nucleus || !cv.is_nucleus || !owner.position_tick || !next.position_tick ||
        vc.raw_position_tick != owner.position_tick || cv.raw_position_tick != next.position_tick ||
        vc.note_index == cv.note_index || vc.oto_alias != vc.phoneme || cv.oto_alias != cv.phoneme ||
        !vc.oto_pitch || !cv.oto_pitch || vc.oto_preutter_ms <= 0 || cv.oto_preutter_ms <= 0 ||
        slide.end_tick != vc.position_tick || vc.end_tick != cv.position_tick ||
        std::abs(slide.end_ms - vc.position_ms) > 1.e-6 || std::abs(vc.end_ms - cv.position_ms) > 1.e-6 ||
        !pitch_suffix(vc.oto_suffix) || vc.oto_phonetic + vc.oto_suffix != vc.phoneme ||
        !pitch_suffix(cv.oto_suffix) || cv.oto_phonetic + cv.oto_suffix != cv.phoneme) return false;
    struct Pair { std::string_view slide, vc, file, cv; };
    static const Pair pairs[] = {
        {"ooNG", "ong z", " Mass/_gong_ze_qie_can_dong.wav", "zai"},
        {"uU", "u hw", " Regular/_hu_hu_hu.wav", "huan"},
        {"iaN", "en0 bw", " Mass/_gen_bo_xian_bo.wav", "bu"},
        {"Aang", "ang y", " Regular/_yang_yang_yang.wav", "yi"},
    };
    auto file = vc.oto_file;
    std::replace(file.begin(), file.end(), '\\', '/');
    for (const auto& pair : pairs) {
        if (vc.oto_phonetic != pair.vc || file != vc.oto_suffix + std::string(pair.file) ||
            !slide.host_phoneme.starts_with(pair.slide) ||
            !pitch_suffix(slide.host_phoneme.substr(pair.slide.size()))) continue;
        const std::string syllable(pair.cv);
        const auto prefix = "zh_" + syllable;
        const bool edit = owner.lyric == "H" && vc.is_overridden && vc.raw_phoneme.starts_with("ang H") &&
            pitch_suffix(vc.raw_phoneme.substr(5)) && pair.vc == "ang y";
        return (edit || (owner.lyric == pair.vc && !vc.is_overridden && vc.raw_phoneme == vc.phoneme)) &&
            cv.raw_phoneme.starts_with("- " + syllable) && pitch_suffix(cv.raw_phoneme.substr(2 + syllable.size())) &&
            (cv.oto_phonetic == syllable || cv.oto_phonetic == "- " + syllable) &&
            next.score_token.starts_with(prefix) && next.score_token.size() == prefix.size() + 1;
    }
    return false;
}

std::string location(const HostRequest& request, const HostPhone& phone) {
    return "'" + phone.phoneme + "' at note " + std::to_string(phone.note_index) +
        " (tick " + std::to_string(request.position_tick + phone.position_tick) + ")";
}

// An RL contains the pitched end of a vowel *before* the raw OTO marker.
// Identifying it from the selected recording also protects unmarked phones
// and direct lyrics, even if the note carries an ordinary Score token.
bool long_ending(const HostPhone& p) {
    if (p.oto_alias != p.phoneme || p.oto_alias.find(" RL") == std::string::npos) return false;
    const auto slash = p.oto_file.find_last_of("/\\");
    if (slash == std::string::npos) return false;
    const std::string_view dir(p.oto_file.data(), slash);
    const auto pitch = dir.substr(0, dir.size() > 1 && dir[1] == '#' ? 3 : 2);
    if (!pitch_suffix(pitch) || !p.oto_alias.ends_with(pitch)) return false;
    const auto bank = dir.substr(pitch.size());
    if (bank != " Regular" && bank != "_Regular_new" &&
        bank != "Soft Regular" && bank != "Falsetto Regular") return false;
    const std::string_view stem(p.oto_alias.data(), p.oto_alias.size() - pitch.size());
    if (!stem.ends_with(" RL") || !((p.oto_suffix == pitch && p.oto_phonetic == stem) ||
        (p.oto_suffix.empty() && p.oto_phonetic == p.oto_alias))) return false;
    static const std::unordered_set<std::string_view> finals{
        "a", "ai", "an", "ang", "ao", "e", "7", "e0", "ei", "en", "en0", "@+UN", "{n",
        "{", "eng", "i", "in", "ing", "i0", "ir", "o", "ong", "ou", "u", "v", "vn"};
    if (!finals.contains(stem.substr(0, stem.size() - 3))) return false;
    const auto file = p.oto_file.substr(slash + 1);
    const auto end = file.find('_', 1);
    if (!file.starts_with('_') || end == std::string::npos || end == 1) return false;
    const auto unit = file.substr(0, end);
    return file == unit + unit + unit + ".wav";
}

bool paired_release_edit(const HostPhone* previous, const HostPhone& phone, std::string_view final) {
    if (!previous || !previous->is_nucleus || !previous->is_overridden ||
        previous->end_tick != phone.position_tick || previous->oto_alias != previous->phoneme ||
        previous->note_index == phone.note_index) return false;
    const auto rest = phone.raw_phoneme.find(" R");
    if (rest == std::string::npos || !pitch_suffix(phone.raw_phoneme.substr(rest + 2))) return false;
    auto has_final = [](std::string_view alias, std::string_view ending) {
        if (ending.empty() || std::string_view("aeiou").find(ending.front()) == std::string_view::npos ||
            ending.find_first_not_of("abcdefghijklmnopqrstuvwxyz") != std::string_view::npos) return false;
        alias.remove_prefix(alias.find_last_of(' ') + 1);
        for (const size_t len : {3, 2}) {
            if (alias.size() > len && pitch_suffix(alias.substr(alias.size() - len))) {
                alias.remove_suffix(len);
                break;
            }
        }
        if (alias.ends_with("_L")) alias.remove_suffix(2);
        if (!alias.ends_with(ending)) return false;
        alias.remove_suffix(ending.size());
        static const std::unordered_set<std::string_view> initials{
            "", "b", "p", "m", "f", "d", "t", "n", "l", "g", "k", "h", "j", "q", "x",
            "r", "z", "c", "s", "w", "y", "zh", "ch", "sh"};
        return initials.contains(alias);
    };
    const auto old = phone.raw_phoneme.substr(0, rest);
    if (!has_final(previous->raw_phoneme, old)) return false;
    if (has_final(previous->oto_phonetic, final)) return true;
    const auto take = phone.oto_file.substr(phone.oto_file.find_last_of("/\\") + 1);
    const auto split = take.find('_', 1);
    return previous->oto_phonetic.ends_with("_L") && has_final(previous->oto_phonetic, old) &&
        phone.oto_phonetic == std::string(final) + " HL" && split != std::string::npos &&
        has_final(take.substr(1, split - 1), final);
}

bool release_alias(const HostNote& note, const HostPhone& phone, const HostPhone* previous) {
    const auto slash = phone.oto_file.find_last_of("/\\");
    if (slash == std::string::npos) return false;
    const auto dir = phone.oto_file.substr(0, slash);
    const bool embedded = phone.oto_suffix.empty();
    const auto pitch = embedded ? dir.substr(0, dir.size() > 1 && dir[1] == '#' ? 3 : 2) : phone.oto_suffix;
    if (!pitch_suffix(pitch) || !phone.oto_alias.ends_with(pitch) || phone.oto_alias != phone.phoneme ||
        (embedded ? dir != pitch + "Soft Regular" && dir != pitch + "Falsetto Regular"
                  : dir != pitch + " Regular" && dir != pitch + "_Regular_new"))
        return false;
    const auto stem = phone.oto_alias.substr(0, phone.oto_alias.size() - pitch.size());
    if (phone.oto_phonetic != (embedded ? phone.oto_alias : stem)) return false;
    const bool adjustable = note.recording_kind == "cvvcex-h";
    const std::string symbol = adjustable ? "H" : "HL";
    const auto split = stem.find(' ');
    if (!split || split == std::string::npos || stem.substr(split + 1) != symbol) return false;
    const auto raw = stem.substr(0, split) + " R";
    const bool from_rest = note.lyric == "R" && phone.is_overridden && !phone.is_nucleus &&
        ((phone.raw_phoneme.starts_with(raw) && pitch_suffix(phone.raw_phoneme.substr(raw.size()))) ||
         paired_release_edit(previous, phone, stem.substr(0, split)));
    const bool direct = note.lyric == symbol && phone.is_nucleus &&
        (phone.is_overridden ? phone.raw_phoneme.starts_with(stem) &&
            pitch_suffix(phone.raw_phoneme.substr(stem.size())) : phone.raw_phoneme == phone.phoneme);
    const bool literal = note.lyric == "@+UN R" && phone.is_nucleus && phone.is_overridden &&
        phone.raw_phoneme == note.lyric + pitch && stem == "@+UN HL" && previous &&
        previous->oto_phonetic == "eOng" && glide_sample(*previous);
    if (!from_rest && !direct && !literal) return false;
    const auto& path = phone.oto_file;
    const auto file = path.substr(slash + 1);
    const auto end = file.find('_', 1);
    if (!file.starts_with('_') || end == std::string::npos || end == 1) return false;
    const auto unit = file.substr(0, end);
    return file == unit + unit + unit + (adjustable ? unit : "") + "_H.wav";
}

bool ending_take(const HostNote& n, const HostPhone& p, const HostPhone& previous) {
    if (n.lyric != "R" || !p.is_overridden || p.is_nucleus || !p.oto_pitch ||
        p.oto_alias != p.phoneme || previous.oto_alias != previous.phoneme || !previous.is_nucleus)
        return false;
    struct Take { std::string_view role, raw, name, file, before; };
    static const Take takes[]{
        {"cvvcex-rl", "ou R", "ou RL", "_Regular_new/_cou_cou_cou.wav", "feng"},
        {"cvvcex-rl", "e R", "e RL", " Regular/_she_she_she.wav", "h7_L"},
        {"cvvcex-r", "{n R", "{n R", "Soft Regular/_yuan_yuan_yuan_yuan.wav", "juan"},
        {"cvvcex-coda", "e0 R", "e0 h-e0", " Mass/_qie_hei_xian_hei.wav", "Ie"},
        {"cvvcex-coda", "- R", "ang h-E", " Mass/_jun_dia_die_tang_heng.wav", "a ang"},
        {"cvvcex-coda", "en0 R", "en0 bw", " Mass/_gen_bo_xian_bo.wav", "jian_L"},
    };
    auto file = p.oto_file;
    std::replace(file.begin(), file.end(), '\\', '/');
    for (const auto& t : takes) {
        if (n.recording_kind != t.role || !p.phoneme.starts_with(t.name) ||
            !p.raw_phoneme.starts_with(t.raw) || previous.oto_phonetic != t.before) continue;
        const auto pitch = p.phoneme.substr(t.name.size());
        if (!pitch_suffix(pitch) || file != pitch + std::string(t.file) ||
            (t.raw == "- R" ? p.raw_phoneme != t.raw : !pitch_suffix(p.raw_phoneme.substr(t.raw.size()))))
            continue;
        if (t.role == "cvvcex-rl" && (!long_ending(p) || !previous.is_overridden ||
            p.position_ms - p.leading_ms < previous.position_ms - 1.e-6)) return false;
        return t.role == "cvvcex-r" ? p.oto_suffix.empty() && p.oto_phonetic == p.phoneme :
            p.oto_suffix == pitch && p.oto_phonetic == t.name;
    }
    return false;
}

bool vowel_proxy(const HostNote& n, const HostPhone& p) {
    if (!p.is_nucleus || !p.is_overridden || p.oto_alias != p.phoneme || n.score_language != "ZH" ||
        !pitch_suffix(p.oto_suffix) || p.oto_phonetic + p.oto_suffix != p.phoneme ||
        !n.position_tick || !p.oto_pitch || p.oto_preutter_ms <= 0 || n.extends >= 0 ||
        p.raw_position_tick != n.position_tick) return false;
    auto file = p.oto_file;
    std::replace(file.begin(), file.end(), '\\', '/');
    auto matches = [&](const std::string& original, const std::string& name, const std::string& path,
                       const std::string& token) {
        return p.raw_phoneme.starts_with(original) && pitch_suffix(p.raw_phoneme.substr(original.size())) &&
            p.oto_phonetic == name && file == p.oto_suffix + path && n.score_token == token;
    };
    return (n.lyric == "v" && matches("ir v", "ir v", "_Mass_new/_ci_v_ri_v.wav", "zh_yu~")) ||
        (n.lyric == "合" && matches("he", "h7_L", " Regular/_h7_h7_h7_h7_H.wav", "zh_he~")) ||
        (n.lyric == "的" && matches("de", "z7", " Regular/_z7_z7_z7.wav", "zh_ze~"));
}

int rounded_frame(double milliseconds) {
    if (!std::isfinite(milliseconds)) throw std::runtime_error("Host Score has non-finite time");
    const double frames = milliseconds * frame_rate / 1000.0;
    if (frames < double(std::numeric_limits<int>::min()) || frames > double(std::numeric_limits<int>::max()))
        throw std::runtime_error("Host Score time is out of frame range");
    return int(std::llround(frames));
}

std::string json_string(const std::string& text) {
    std::ostringstream out;
    out << '"';
    for (const unsigned char c : text) {
        switch (c) {
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            default:
                if (c < 0x20) out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << int(c)
                                  << std::dec << std::setfill(' ');
                else out << char(c);
        }
    }
    return out.str() + '"';
}

template<class T>
void json_array(std::ostringstream& out, const std::vector<T>& values) {
    out << '[';
    for (size_t i = 0; i < values.size(); ++i) {
        if (i) out << ',';
        out << values[i];
    }
    out << ']';
}
} // namespace

HostScoreError::HostScoreError(const HostScorePlan& plan, int note_index, int64_t phone_tick,
                               const std::string& code, const std::string& message)
    : std::runtime_error(message) {
    std::ostringstream out;
    out << "{\"schemaVersion\":1,\"kind\":\"gas.host.error\",\"phraseHash\":" << json_string(plan.phrase_hash)
        << ",\"trackNo\":" << plan.track_no << ",\"code\":" << json_string(code)
        << ",\"noteIndex\":" << note_index << ",\"absoluteTick\":" << plan.position_tick + phone_tick << '}';
    diagnostic = out.str();
}

// SampleSlot truncates both absolute boundaries toward zero, even before tick 0.
int64_t host_sample_at(double milliseconds) {
    const double value = milliseconds * 44100.0 / 1000.0;
    if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<int32_t>::max())
        throw std::runtime_error("Host time outside SampleSlot range");
    return int64_t(value);
}

std::string recorded_window_json(const HostScorePlan::RecordedWindow& event) {
    std::ostringstream out;
    out << "{\"phoneIndex\": " << event.phone_index << ", \"noteIndex\": " << event.note_index
        << ", \"startSample\": " << event.start_sample << ", \"endSample\": " << event.end_sample;
    if (event.kind != "cvvcex-breath") out << ", \"kind\": " << json_string(event.kind);
    out << '}';
    return out.str();
}

static HostScorePlan make_score_plan(const HostRequest& request) {
    if (request.notes.empty()) throw std::runtime_error("Host Score request has no notes");
    if (request.phones.empty()) throw std::runtime_error("Host Score request has no phones");
    if (!(request.duration_ms >= 0) || !(request.end_ms >= request.position_ms))
        throw std::runtime_error("Host Score request has invalid phrase timing");
    if (request.pitch_interval_ticks <= 0) throw std::runtime_error("Host Score request has invalid pitch interval");

    HostScorePlan plan;
    plan.phrase_hash = request.phrase_hash;
    plan.track_no = request.track_no;
    plan.position_ms = request.position_ms;
    plan.end_ms = request.end_ms;
    plan.duration_ms = request.duration_ms;
    plan.leading_ms = request.leading_ms;
    plan.position_tick = request.position_tick;
    plan.end_tick = request.end_tick;
    plan.duration_tick = request.duration_tick;
    plan.leading_tick = request.leading_tick;
    plan.pitch_interval_ticks = request.pitch_interval_ticks;
    plan.pitches_by_tick = request.pitches;
    plan.dynamics_by_tick = request.dynamics;
    plan.pitch_times_ms = request.pitch_times_ms;
    plan.target_frames = rounded_frame(request.duration_ms);

    std::unordered_map<int, size_t> note_rows;
    for (size_t i = 0; i < request.notes.size(); ++i) {
        if (!note_rows.emplace(request.notes[i].note_index, i).second)
            throw std::runtime_error("Host Score notes contain a duplicate note index");
    }
    auto note_at = [&](int note_index) -> const HostNote& {
        const auto it = note_rows.find(note_index);
        if (it == note_rows.end()) throw std::runtime_error("Host Score phone has an unknown note index");
        return request.notes[it->second];
    };

    // OpenUtau usually emits phones only for the head of a "+" group.
    // Split its span at child note starts, never at the internal VC/CV boundary.
    std::unordered_set<int> phone_owners;
    for (const auto& p : request.phones) phone_owners.insert(p.note_index);
    std::unordered_map<int, std::vector<const HostNote*>> extensions;
    for (const auto& n : request.notes) {
        if (n.score_token_source == "cvvcex-rl-reference")
            throw std::runtime_error("Invalid target reference role");
        const bool known = n.recording_kind == "cvvcex-breath" || n.recording_kind == "cvvcex-h" ||
                           n.recording_kind == "cvvcex-hl" || (request.recording_sequence &&
                           (n.recording_kind == "cvvcex-coda" || n.recording_kind == "cvvcex-rl" ||
                            n.recording_kind == "cvvcex-r"));
        if (!n.recording_kind.empty() && (!known ||
            !phone_owners.contains(n.note_index) || n.extends >= 0 || !n.score_token.empty()))
            throw std::runtime_error("Host Score invalid recording role at note " + std::to_string(n.note_index));
        if (n.extends >= 0 && !phone_owners.contains(n.note_index))
            extensions[n.extends].push_back(&n);
    }
    for (auto& [parent, children] : extensions)
        std::sort(children.begin(), children.end(), [](auto a, auto b) { return a->position_ms < b->position_ms; });

    auto is_rest = [&](const HostPhone& p) {
        return rest_phone(p.phoneme) || p.phoneme == "<SP>" || note_at(p.note_index).score_token == "<SP>";
    };
    auto append = [&](HostScoreSegment s, const HostNote& note, double end_ms, int64_t end_tick) {
        if (!note.score_token_error.empty())
            throw HostScoreError(plan, note.note_index, s.beat_tick, "pronunciation",
                "Host Score note " + std::to_string(note.note_index) + ": " + note.score_token_error);
        s.note_index = note.note_index;
        if (s.type != 1) {
            if (!std::isfinite(note.adjusted_tone) || note.adjusted_tone <= -0.5 || note.adjusted_tone >= 255.5)
                throw std::runtime_error("Host Score note pitch is outside [0,255]");
            s.pitch = int(std::llround(note.adjusted_tone));
        }
        s.end_ms = end_ms;
        s.duration_ms = end_ms - s.position_ms;
        s.end_tick = end_tick;
        s.duration_tick = end_tick - s.position_tick;
        s.start_frame = rounded_frame(s.position_ms - request.position_ms);
        s.end_frame = rounded_frame(s.end_ms - request.position_ms);
        if (s.duration_ms <= 0 || s.duration_tick <= 0 || s.end_frame < s.start_frame ||
            s.beat_ms < s.position_ms - 1.e-6 || s.beat_ms >= s.end_ms)
            throw std::runtime_error("Host Score invalid span or beat at note " + std::to_string(s.note_index));
        // BOW and EOW need one frame each. A following VC can leave the
        // written slur just one rounded frame. Only redistribute an internal
        // boundary of this same syllable, never the onset of another phone.
        if (s.type == 3 && s.phone_count == 0 && s.end_frame - s.start_frame == 1 &&
            !plan.segments.empty()) {
            auto& head = plan.segments.back();
            const int boundary = s.start_frame - 1;
            const double adjusted_ms = request.position_ms + boundary * (1000.0 / frame_rate);
            if ((head.type == 2 || head.recorded_glide()) &&
                head.note_index == note.extends && head.phoneme == s.phoneme &&
                head.end_ms == s.position_ms && head.end_frame == s.start_frame &&
                boundary - head.start_frame >= 3 && adjusted_ms > head.beat_ms &&
                s.duration_ms >= 1000.0 / frame_rate &&
                s.position_ms - adjusted_ms <= 1000.0 / frame_rate + 1.e-6) {
                head.end_frame = s.start_frame = boundary;
            }
        }
        plan.segments.push_back(std::move(s));
    };

    auto reject_glide = [&](const HostPhone& phone) {
        throw HostScoreError(plan, phone.note_index, phone.position_tick, "glide",
            "Unsupported CVVCEX+ glide " + location(request, phone) +
            ". A pinyin tone cannot reproduce this transition.");
    };
    const HostPhone* bare_glide = nullptr;
    for (size_t start = 0; start < request.phones.size();) {
        const auto& first = request.phones[start];
        const auto& owner = note_at(first.note_index);
        const bool separate = owner.score_token_source == "cvvcex-vc";
        if (separate && (request.score_language != "ZH" || !start || start + 1 >= request.phones.size() ||
            plan.segments.empty() || extensions.contains(first.note_index) ||
            !separate_vc(owner, first, request.phones[start + 1],
                note_at(request.phones[start + 1].note_index), plan.segments.back())))
            throw HostScoreError(plan, first.note_index, first.position_tick, "timing",
                "Invalid separate VC " + location(request, first));
        const auto& note = separate ? note_at(request.phones[start + 1].note_index) : owner;
        const bool breath = note.recording_kind == "cvvcex-breath";
        const bool release = note.recording_kind == "cvvcex-h" || note.recording_kind == "cvvcex-hl";
        const bool event = request.recording_sequence && !note.recording_kind.empty();
        const bool rest = is_rest(first) || breath || release || event;
        const auto next_is_breath = start + 1 < request.phones.size() &&
            note_at(request.phones[start + 1].note_index).recording_kind == "cvvcex-breath";
        auto reject_ending = [&](const HostPhone& p) {
            if (request.score_language == "ZH" && (note.score_language.empty() || note.score_language == "ZH") &&
                long_ending(p) && !(event && note.recording_kind == "cvvcex-rl"))
                throw HostScoreError(plan, p.note_index, p.position_tick, "long-ending",
                    "Unsupported CVVCEX+ long ending " + location(request, p));
        };
        if (event) {
            const auto* prev = start ? &request.phones[start-1] : nullptr;
            const auto* next = start + 1 < request.phones.size() ? &request.phones[start+1] : nullptr;
            const double left = first.position_ms - (breath ? first.leading_ms : 0.);
            const double right = next ? next->position_ms - next->leading_ms : plan.end_ms;
            const auto lo = host_sample_at(left), hi = host_sample_at(right);
            const auto& events = plan.recorded_events;
            bool valid = request.score_language == "ZH" && note.score_language == "ZH" &&
                !separate && prev && note.position_tick && first.raw_position_tick == note.position_tick &&
                !extensions.contains(note.note_index) && note.score_token_error.empty() &&
                first.oto_alias == first.phoneme && first.oto_preutter_ms > 0 && first.leading_ms >= 0 &&
                first.volume >= 0 && std::abs(first.preutter_ms - first.leading_ms) < 1.e-6 &&
                prev->end_tick == first.position_tick && std::abs(prev->end_ms - first.position_ms) < 1.e-6 &&
                std::abs(first.end_ms - (next ? next->position_ms : plan.end_ms)) < 1.e-6 &&
                hi - lo >= 441 && (events.empty() || events.back().end_sample <= lo) &&
                std::count_if(request.phones.begin(), request.phones.end(),
                    [&](const auto& p){ return p.note_index == note.note_index; }) == 1;
            if (valid && breath) {
                const auto& stem = first.oto_phonetic;
                const auto& pitch = first.oto_suffix;
                auto path = first.oto_file;
                std::replace(path.begin(), path.end(), '\\', '/');
                const auto prefix = pitch + " Breath/_";
                const auto split = path.find("_BRE_");
                valid = first.is_nucleus && !first.is_overridden && first.raw_phoneme == first.phoneme &&
                    stem.starts_with("br") && stem == note.lyric && first.phoneme == stem + pitch &&
                    pitch_suffix(pitch) && path.starts_with(prefix) && split != std::string::npos &&
                    split > prefix.size() && path.substr(split+5) == path.substr(prefix.size(),split-prefix.size()) + ".wav" &&
                    !events.empty() && events.back().phone_index == start-1 && events.back().end_sample == lo &&
                    events.back().kind != "cvvcex-breath" &&
                    (!next || (next->is_nucleus && next->leading_ms >= 512000. / 44100. &&
                     std::abs(next->leading_ms - next->preutter_ms) < 1.e-6 &&
                     note_at(next->note_index).score_token.starts_with("zh_")));
            } else if (valid) {
                valid = plan.segments.back().type != 1 && (!next || next_is_breath) &&
                    (release ? release_alias(note, first, prev) : ending_take(note, first, *prev));
            }
            if (!valid) throw HostScoreError(plan, first.note_index, first.position_tick,
                note.recording_kind == "cvvcex-rl" ? "long-ending" : "rest",
                "Invalid recorded sequence " + location(request, first));
            plan.recorded_events.push_back({start, note.note_index, lo, hi, note.recording_kind});
        }
        if (!event && first.is_overridden && (release || is_rest(first))) {
            const auto label = "'" + first.phoneme + "' at note " + std::to_string(first.note_index);
            if (next_is_breath)
                throw HostScoreError(plan, first.note_index, first.position_tick, "rest-breath",
                    "Recorded breath conflicts with overridden rest " + label);
            reject_ending(first);
            if (!release)
                throw HostScoreError(plan, first.note_index, first.position_tick, "rest",
                    "Unsupported overridden rest " + label);
        }
        if (release && !event) {
            const auto index = std::to_string(note.note_index);
            if (request.score_language != "ZH" || !release_alias(note, first, start ? &request.phones[start-1] : nullptr) ||
                first.oto_preutter_ms <= 0 || first.leading_ms < 0 || first.volume < 0 ||
                std::abs(first.leading_ms - first.preutter_ms) > 1.e-6 ||
                extensions.contains(note.note_index) ||
                std::count_if(request.phones.begin(), request.phones.end(),
                    [&](const auto& p) { return p.note_index == note.note_index; }) != 1)
                throw std::runtime_error("Host Score invalid recorded release at note " + index);
            if (!start || start + 1 != request.phones.size() || plan.segments.back().type == 1 ||
                std::abs(plan.segments.back().end_ms - first.position_ms) > 1.e-6 ||
                std::abs(first.end_ms - request.end_ms) > 1.e-6)
                throw std::runtime_error("Recorded release must follow singing at phrase end at note " + index);
            // Leading contains the previous vowel. Place just the unvoiced
            // suffix on the final, possibly moved, phone boundary.
            plan.recorded_release = HostScorePlan::RecordedWindow{
                start, note.note_index, host_sample_at(first.position_ms),
                host_sample_at(first.end_ms), note.recording_kind};
        }
        if (breath && !event) {
            // Only the host may identify CVVCEX+ recordings. Never infer one
            // from an unknown model token. Leading is already velocity-adjusted.
            const auto index = std::to_string(note.note_index);
            const double onset = first.position_ms - first.leading_ms;
            if (request.score_language != "ZH" || !first.is_nucleus || first.is_overridden ||
                !first.phoneme.starts_with("br") || !note.lyric.starts_with("br") ||
                first.oto_file.empty() || first.leading_ms < 0 || first.volume < 0 ||
                std::abs(first.leading_ms - first.preutter_ms) > 1.e-6 ||
                extensions.contains(note.note_index) ||
                std::count_if(request.phones.begin(), request.phones.end(),
                    [&](const auto& p) { return p.note_index == note.note_index; }) != 1)
                throw std::runtime_error("Host Score invalid recorded breath at note " + index);
            if (start + 1 != request.phones.size() || std::abs(first.end_ms - request.end_ms) > 1.e-6 ||
                (start == 0 && std::abs(onset - (request.position_ms - request.leading_ms)) > 1.e-6) ||
                (start != 0 && (plan.segments.back().type != 1 ||
                                note_at(plan.segments.back().note_index).score_token != "<SP>" ||
                                onset < plan.segments.back().position_ms - 1.e-6)))
                throw std::runtime_error("Recorded breath must be standalone or end after an explicit rest at note " + index);
            plan.recorded_breath = HostScorePlan::RecordedWindow{
                start, note.note_index, host_sample_at(onset), host_sample_at(request.end_ms), note.recording_kind};
        }
        const HostPhone* nucleus = nullptr;
        size_t stop = start;
        while (stop < request.phones.size()) {
            const auto& p = request.phones[stop];
            if (stop > start && (rest || p.note_index != note.note_index || is_rest(p) ||
                p.position_ms > request.phones[stop - 1].end_ms + 1.e-6)) break;
            reject_ending(p);
            if (!(p.end_ms > p.position_ms) || !(p.duration_ms > 0) ||
                std::fabs(p.duration_ms - (p.end_ms - p.position_ms)) > 1.e-3 ||
                p.position_ms < request.position_ms - 1.e-6 || p.end_ms > request.end_ms + 1.e-6)
                throw std::runtime_error("Host Score phone lies outside the phrase or has an invalid span");
            if (stop && p.position_ms + 1.e-6 < request.phones[stop - 1].end_ms)
                throw std::runtime_error("Host Score phones overlap or are not in time order");
            if (!rest && p.is_nucleus && !(separate && stop == start)) {
                if (nucleus) throw std::runtime_error("Host Score multiple nuclei at note " + std::to_string(note.note_index));
                nucleus = &p;
            }
            ++stop;
        }
        const auto& last = request.phones[stop - 1];
        const bool glide = note.score_token_source == "cvvcex-glide";
        const bool proxy = note.score_token_source == "cvvcex-vowel-proxy";
        if ((proxy && (request.score_language != "ZH" || !nucleus || !vowel_proxy(note, *nucleus))) ||
            (!proxy && request.score_language == "ZH" && nucleus && note.score_token.starts_with("zh_") &&
             (nucleus->oto_phonetic == "h7_L" || nucleus->oto_phonetic == "z7" ||
              nucleus->oto_phonetic == "ir v")))
            throw std::runtime_error("Unverified vowel proxy at note " + std::to_string(note.note_index));
        if (glide) {
            if (request.score_language != "ZH" || rest || nucleus != &first || stop != start + 1 ||
                !start || stop == request.phones.size() || plan.segments.empty() ||
                plan.segments.back().type == 1 || !plan.segments.back().phoneme.starts_with("zh_") ||
                plan.segments.back().end_tick != first.position_tick ||
                std::abs(plan.segments.back().end_ms - first.position_ms) > 1.e-6 ||
                (note.lyric == "ou" && (!plan.segments.back().recorded_glide() ||
                 !plan.segments.back().host_phoneme.starts_with("Uo"))) ||
                !glide_recording(note, first, request.phones[stop])) reject_glide(first);
        } else if (request.score_language == "ZH" && nucleus && glide_sample(*nucleus)) {
            if (!note.score_token.empty() || !note.score_token_error.empty()) reject_glide(*nucleus);
            if (!bare_glide) bare_glide = nucleus;
        }
        HostScoreSegment s;
        s.host_phoneme = first.phoneme;
        s.phone_count = int(stop - start);
        s.position_ms = first.position_ms;
        s.position_tick = first.position_tick;
        s.leading_ms = first.leading_ms;
        if (nucleus) {
            s.nucleus_preutter_ms = nucleus->preutter_ms;
            s.nucleus_preutter_edited = nucleus->applied_preutter_delta_ms != 0;
            if (!start && nucleus == &first && first.position_tick == 0 &&
                std::abs(first.position_ms - plan.position_ms) < 1.e-6 &&
                first.raw_position_tick && first.raw_position_tick == note.position_tick &&
                first.oto_alias == first.phoneme && !first.oto_file.empty() &&
                first.oto_preutter_ms > first.preutter_ms &&
                std::abs(first.leading_ms - plan.leading_ms) < 1.e-6 &&
                std::abs(first.preutter_ms - plan.leading_ms) < 1.e-6)
                s.shortened_oto_ms = first.oto_preutter_ms;
            if (nucleus != &first) {
                s.internal_preutter_delta_ms = nucleus->applied_preutter_delta_ms;
                // Envelope edits are retained for diagnostics, independently
                // of the positions of the two lines in PhonemeCanvas.
                s.paired_preutter = s.internal_preutter_delta_ms != 0 && first.applied_preutter_delta_ms != 0;
            }
        }
        s.tempo = first.tempo;
        s.adjusted_tempo = first.adjusted_tempo;
        s.beat_ms = nucleus ? nucleus->position_ms : first.position_ms;
        s.beat_tick = nucleus ? nucleus->position_tick : first.position_tick;
        s.type = rest ? 1 : (note.extends >= 0 || glide ? 3 : 2);
        if (s.type == 2 && nucleus && nucleus != &first &&
            (note.score_language.empty() ? request.score_language : note.score_language) == "ZH") {
            // Chinese CVVC emits [VC, CV, optional ending] on the same note.
            // Identify roles before offsets, but use the final absolute times.
            // A CV followed by an ending has no independent C line.
            if (nucleus != &first + 1 || first.end_tick != nucleus->position_tick ||
                first.position_tick >= nucleus->position_tick || first.position_ms >= nucleus->position_ms ||
                (nucleus->raw_position_tick && note.position_tick &&
                 *nucleus->raw_position_tick != *note.position_tick) ||
                (first.raw_position_tick && nucleus->raw_position_tick &&
                 *first.raw_position_tick >= *nucleus->raw_position_tick))
                throw HostScoreError(plan, note.note_index, first.position_tick, "timing",
                    "Ambiguous VC/CV boundaries at note " + std::to_string(note.note_index));
            s.consonant_ms = first.position_ms;
            if (separate) s.consonant_note_index = first.note_index;
        }
        s.phoneme = rest ? "<SP>" : note.score_token;
        s.score_token_source = rest && note.score_token != "<SP>" ? "rest-phone" : note.score_token_source;
        if (breath || release || event) s.score_token_source = note.recording_kind;
        if (glide) s.phoneme = plan.segments.back().phoneme;
        // In a repeated open vowel, a long take can start before the
        // written end of the preceding same-pitch slide. Let the draft
        // reach the slide's recorded turn without shortening either vowel.
        // Require the turn to fit in the original note. A normal glide
        // into a different syllable, VC or pitch change does not qualify.
        if (glide && note.lyric == "Aa" && plan.segments.back().type == 2 &&
            s.phoneme == "zh_a~" && request.phones[stop].oto_phonetic == "a_L") {
            const auto& next = request.phones[stop];
            const auto& tail = note_at(next.note_index);
            const auto& before = request.phones[start-1];
            if (before.oto_phonetic == "a a" && before.oto_file == next.oto_file &&
                before.oto_alias == before.phoneme && next.oto_alias == next.phoneme &&
                !next.is_overridden && next.is_nucleus && next.raw_position_tick &&
                next.raw_position_tick == tail.position_tick && next.position_tick < *next.raw_position_tick &&
                tail.score_token == s.phoneme && tail.adjusted_tone == note.adjusted_tone &&
                note.adjusted_tone == note_at(before.note_index).adjusted_tone &&
                std::abs(note.end_ms - tail.position_ms) < 1.e-6 &&
                std::abs(note.position_ms - first.position_ms) < 1.e-6 &&
                first.oto_preutter_ms <= note.end_ms - note.position_ms &&
                first.oto_preutter_ms > first.duration_ms && first.duration_ms >= 2000. / frame_rate) {
                const int available = rounded_frame(first.end_ms - plan.position_ms) -
                                      rounded_frame(first.position_ms - plan.position_ms);
                s.extra_draft_frames = std::max(0, rounded_frame(first.oto_preutter_ms) - available);
            }
        }
        if (s.type == 3 && s.phoneme.empty()) {
            const auto& parent = note_at(note.extends);
            s.phoneme = parent.score_token;
            s.score_token_source = "extends-parent";
        }
        if (s.phoneme.empty()) {
            s.phoneme = first.phoneme;
            // A raw alias can also be a special performance. Limit tone advice
            // to plain lyrics corroborated by the selected Mandarin nucleus.
            if (request.score_language == "ZH" && s.type == 2 && nucleus && !nucleus->is_overridden &&
                !note.lyric.empty() && note.lyric.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == std::string::npos &&
                (nucleus->oto_phonetic == note.lyric || nucleus->oto_phonetic == "- " + note.lyric))
                s.untoned_candidate = note.lyric;
        }
        const HostNote* current = &note;
        auto it = extensions.find(note.note_index);
        if (!rest && it != extensions.end()) {
            for (const auto* child : it->second) {
                if (child->position_ms <= first.position_ms || child->position_ms >= last.end_ms) continue;
                if (!child->position_tick)
                    throw std::runtime_error("Host Score extension needs note positionTick");
                append(s, *current, child->position_ms, *child->position_tick);
                current = child;
                s.type = 3;
                s.extra_draft_frames = 0;
                s.consonant_ms.reset();
                s.consonant_note_index.reset();
                s.beat_ms = s.position_ms = child->position_ms;
                s.beat_tick = s.position_tick = *child->position_tick;
                s.score_token_source = "extends-parent";
                s.leading_ms = 0;
                s.nucleus_preutter_ms.reset();
                s.shortened_oto_ms.reset();
                s.nucleus_preutter_edited = false;
                s.internal_preutter_delta_ms = 0;
                s.paired_preutter = false;
                s.phone_count = 0;
                s.host_phoneme.clear();
            }
        }
        append(s, *current, last.end_ms, last.end_tick);
        start = stop;
    }
    if (request.recording_sequence && (plan.recorded_events.empty() ||
        (plan.recorded_events.size() == 1 && plan.recorded_events.front().kind != "cvvcex-rl" &&
         plan.recorded_events.front().kind != "cvvcex-coda")))
        throw std::runtime_error("Incomplete host recording sequence");
    const auto& initial = request.phones.front();
    // A substituted aspirated initial can lose its entire burst if Score
    // has only the CV-to-next-VC gap for both the attack and the vowel.
    // The recording suffix may differ between XSY layers. Use the selected
    // onset spelling and the same edited leading in both, never its pitch.
    if (request.score_language == "ZH" && plan.segments.size() > 1 &&
        plan.segments[0].type == 2 && plan.segments[0].phone_count == 1 &&
        plan.segments[1].consonant_ms == initial.end_ms && initial.is_nucleus &&
        initial.is_overridden && initial.position_tick == 0 && initial.raw_position_tick &&
        initial.oto_phonetic.starts_with("- q") && initial.oto_phonetic.size() > 3 &&
        initial.phoneme.starts_with(initial.oto_phonetic) &&
        initial.oto_alias == initial.oto_phonetic + initial.oto_suffix &&
        pitch_suffix(initial.oto_suffix) && initial.oto_pitch && !initial.oto_file.empty() &&
        initial.applied_preutter_delta_ms == 0 && initial.leading_ms >= 2000. / frame_rate &&
        std::abs(initial.preutter_ms - initial.leading_ms) < 1.e-6 &&
        std::abs(initial.leading_ms - plan.leading_ms) < 1.e-6 &&
        initial.duration_ms >= initial.leading_ms && initial.duration_ms < initial.oto_preutter_ms &&
        initial.duration_ms - initial.leading_ms < 1000. / frame_rate) {
        const auto& note = note_at(initial.note_index);
        const auto suffix = initial.phoneme.substr(initial.oto_phonetic.size());
        const auto syllable = initial.oto_phonetic.substr(2);
        if (pitch_suffix(suffix) && initial.raw_phoneme == "- j" + syllable.substr(1) + suffix &&
            note.score_token.starts_with("zh_" + syllable) && note.score_token.size() == syllable.size() + 4 &&
            note.position_tick == initial.raw_position_tick &&
            initial.oto_preutter_ms <= note.end_ms - note.position_ms &&
            std::abs(plan.segments[1].beat_ms - note.end_ms) < 1.e-6) {
            plan.segments.front().extra_draft_frames = rounded_frame(initial.leading_ms);
        }
    }
    // Replacing an initial "- CV" with a medial CV removes its leading
    // from the available draft duration. When the next VC is dragged into
    // the first note, reserve that preutter in the draft, not the output.
    if (plan.segments.size() > 1 && plan.segments[0].type == 2 &&
        plan.segments[1].consonant_ms && initial.is_nucleus && initial.is_overridden &&
        initial.position_tick == 0 && initial.raw_phoneme == "- " + initial.phoneme &&
        initial.oto_alias == initial.phoneme && initial.oto_preutter_ms > 0 &&
        std::abs(initial.preutter_ms - initial.leading_ms) < 1.e-6 &&
        initial.leading_ms > 0 && initial.duration_ms - initial.leading_ms < 3000. / frame_rate &&
        request.phones.size() > 1 && request.phones[1].raw_position_tick &&
        *request.phones[1].raw_position_tick > request.phones[1].position_tick) {
        plan.segments.front().extra_draft_frames = rounded_frame(initial.leading_ms);
    }
    // After a VC has eaten into a written slur, one frame can remain even
    // though the original note covers several. If both sides are locked by
    // real C/V pairs, insert the missing EOW on the *draft* axis only. Do
    // not move either boundary, lower the two-frame minimum or drop pitch.
    int inserted = 0;
    for (size_t i = 0; i < plan.segments.size(); ++i) {
        auto& s = plan.segments[i];
        s.start_frame += inserted;
        inserted += s.extra_draft_frames;
        s.end_frame += inserted;
        const int missing = 2 - (s.end_frame - s.start_frame);
        if (!i || i + 1 == plan.segments.size() || s.type != 3 || s.phone_count ||
            missing < 1 || missing > 2) continue;
        const auto& parent = plan.segments[i - 1];
        const auto& next = plan.segments[i + 1];
        const auto& slur = note_at(s.note_index);
        if (parent.consonant_ms && next.consonant_ms && parent.note_index == slur.extends &&
            parent.phoneme == s.phoneme && parent.end_frame == s.start_frame &&
            parent.end_tick == s.position_tick && s.end_tick == next.position_tick &&
            s.end_ms == next.position_ms && std::abs(slur.end_ms - next.beat_ms) < 1.e-6 &&
            slur.end_ms - slur.position_ms >= 2000. / frame_rate &&
            parent.end_frame - parent.start_frame >= 3 && next.end_frame - next.start_frame >= 3) {
            s.end_frame += missing;
            inserted += missing;
            s.extra_draft_frames = missing;
        }
    }
    plan.target_frames += inserted;
    if (plan.target_frames < 0) throw std::runtime_error("Host Score target frame count is negative");
    if (!plan.segments.empty() && plan.segments.back().end_frame > plan.target_frames)
        throw std::runtime_error("Host Score phone frames exceed target duration");
    // A bare glide normally has no token. Keep an earlier planning error
    // (e.g. a pronunciation edit) ahead of this vocabulary-stage rejection.
    if (bare_glide) reject_glide(*bare_glide);
    return plan;
}

// Keep the first failure intact. A long phrase may also contain multiple
// explicitly selected performances which cannot be mixed on the same span.
static std::string recording_conflicts(const HostRequest& request, std::string_view first_error) {
    if (request.score_language != "ZH") return {};
    std::unordered_set<int> breaths;
    std::unordered_set<int> other_language;
    for (const auto& note : request.notes) {
        if (note.recording_kind == "cvvcex-breath") breaths.insert(note.note_index);
        if (!note.score_language.empty() && note.score_language != "ZH") other_language.insert(note.note_index);
    }
    std::ostringstream out;
    const auto& phones = request.phones;
    for (size_t i = 0; i < phones.size(); ++i) {
        const auto& p = phones[i];
        if (!other_language.contains(p.note_index) && long_ending(p)) {
            const auto title = "Unsupported CVVCEX+ long ending " + location(request, p);
            if (title != first_error) out << '\n' << title;
            const auto left = host_sample_at(p.position_ms - p.leading_ms);
            const auto right = host_sample_at(p.position_ms);
            out << "\nRL leading [" << left << ", " << right << ") at 44100 Hz";
            if (i) {
                const auto& prev = phones[i - 1];
                out << " following " << location(request, prev) << ", overlap "
                    << std::max<int64_t>(0, std::min(right, host_sample_at(prev.end_ms)) -
                                            std::max(left, host_sample_at(prev.position_ms))) << " samples";
            }
            out << ". The selected RL ending cannot be rendered as a rest or H/HL.";
        }
        if (!breaths.contains(p.note_index) || i + 1 == phones.size()) continue;
        const auto& next = phones[i + 1];
        const auto start = host_sample_at(p.position_ms - p.leading_ms);
        const auto end = host_sample_at(p.end_ms);
        const auto lead = host_sample_at(next.position_ms - next.leading_ms);
        out << "\nUnsupported internal recorded breath " << location(request, p);
        if (i) out << " after " << (phones[i - 1].is_overridden ? "overridden " : "")
                   << location(request, phones[i - 1]);
        out << ". Window [" << start << ", " << end << "), next preutterance " << location(request, next)
            << " starts at " << lead << ", overlap "
            << std::max<int64_t>(0, std::min(end, host_sample_at(next.position_ms)) - std::max(start, lead))
            << " samples at 44100 Hz.";
    }
    return out.str();
}

HostScorePlan build_host_score_plan(const HostRequest& request) {
    try {
        return make_score_plan(request);
    } catch (const std::runtime_error& e) {
        std::string details;
        try {
            details = recording_conflicts(request, e.what());
        } catch (const std::runtime_error&) {
            // An invalid sample position must not replace the original error.
        }
        if (details.empty()) throw;
        if (const auto* first = dynamic_cast<const HostScoreError*>(&e))
            throw HostScoreError(*first, details);
        throw std::runtime_error(std::string(e.what()) + details);
    }
}

bool HostScorePlan::rests_only() const {
    return !segments.empty() && !recorded_breath && !recorded_release &&
        std::all_of(segments.begin(), segments.end(), [](const auto& s) { return s.written_rest(); });
}

std::string host_score_plan_summary(const HostScorePlan& plan) {
    std::ostringstream out;
    out << "{\"schemaVersion\": " << plan.schema_version
        << ", \"kind\": " << json_string(plan.kind)
        << ", \"phraseHash\": " << json_string(plan.phrase_hash)
        << ", \"trackNo\": " << plan.track_no
        << ", \"segments\": " << plan.segments.size()
        << ", \"targetFrames\": " << plan.target_frames
        << ", \"pitchPoints\": " << plan.pitches_by_tick.size()
        << ", \"dynamicsPoints\": " << plan.dynamics_by_tick.size() << '}';
    return out.str();
}

std::string host_score_plan_json(const HostScorePlan& plan) {
    std::ostringstream out;
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    out << "{\n"
        << "  \"schemaVersion\": " << plan.schema_version << ",\n"
        << "  \"kind\": " << json_string(plan.kind) << ",\n"
        << "  \"phraseHash\": " << json_string(plan.phrase_hash) << ",\n"
        << "  \"trackNo\": " << plan.track_no << ",\n"
        << "  \"positionTick\": " << plan.position_tick << ",\n"
        << "  \"endTick\": " << plan.end_tick << ",\n"
        << "  \"durationTick\": " << plan.duration_tick << ",\n"
        << "  \"leadingTick\": " << plan.leading_tick << ",\n"
        << "  \"positionMs\": " << plan.position_ms << ",\n"
        << "  \"endMs\": " << plan.end_ms << ",\n"
        << "  \"durationMs\": " << plan.duration_ms << ",\n"
        << "  \"leadingMs\": " << plan.leading_ms << ",\n"
        << "  \"frameRate\": " << plan.frame_rate << ",\n"
        << "  \"targetFrames\": " << plan.target_frames << ",\n"
        << "  \"pitchIntervalTicks\": " << plan.pitch_interval_ticks << ",\n"
        << "  \"pitchesByTick\": ";
    json_array(out, plan.pitches_by_tick);
    out << ",\n  \"dynamicsByTick\": ";
    json_array(out, plan.dynamics_by_tick);
    out << ",\n  \"pitchTimesMs\": ";
    json_array(out, plan.pitch_times_ms);
    if (plan.recorded_breath)
        out << ",\n  \"recordedBreath\": " << recorded_window_json(*plan.recorded_breath);
    if (plan.recorded_release)
        out << ",\n  \"recordedRelease\": " << recorded_window_json(*plan.recorded_release);
    if (!plan.recorded_events.empty()) {
        out << ",\n  \"recordedEvents\": [";
        for (size_t i=0; i<plan.recorded_events.size(); ++i)
            out << (i ? ", " : "") << recorded_window_json(plan.recorded_events[i]);
        out << ']';
    }
    out << ",\n  \"segments\": [\n";
    for (size_t i = 0; i < plan.segments.size(); ++i) {
        const auto& s = plan.segments[i];
        if (i) out << ",\n";
        out << "    {\"phoneme\": " << json_string(s.phoneme)
            << ", \"hostPhoneme\": " << json_string(s.host_phoneme)
            << ", \"scoreTokenSource\": " << json_string(s.score_token_source)
            << ", \"noteIndex\": " << s.note_index
            << ", \"phoneCount\": " << s.phone_count
            << ", \"pitch\": " << s.pitch
            << ", \"type\": " << s.type
            << ", \"positionTick\": " << s.position_tick
            << ", \"endTick\": " << s.end_tick
            << ", \"durationTick\": " << s.duration_tick
            << ", \"positionMs\": " << s.position_ms
            << ", \"endMs\": " << s.end_ms
            << ", \"durationMs\": " << s.duration_ms
            << ", \"beatTick\": " << s.beat_tick
            << ", \"beatMs\": " << s.beat_ms
            << ", \"startFrame\": " << s.start_frame
            << ", \"endFrame\": " << s.end_frame
            << ", \"startFrameAdjustment\": " << s.start_frame - rounded_frame(s.position_ms - plan.position_ms)
            << ", \"tempo\": " << s.tempo
            << ", \"adjustedTempo\": " << s.adjusted_tempo
            << ", \"leadingMs\": " << s.leading_ms;
        if (s.consonant_ms) out << ", \"consonantMs\": " << *s.consonant_ms;
        if (s.consonant_note_index) out << ", \"consonantNoteIndex\": " << *s.consonant_note_index;
        if (s.extra_draft_frames) out << ", \"extraDraftFrames\": " << s.extra_draft_frames;
        if (s.nucleus_preutter_ms)
            out << ", \"nucleusPreutterMs\": " << *s.nucleus_preutter_ms;
        if (s.internal_preutter_delta_ms != 0)
            out << ", \"internalPreutterDeltaMs\": " << s.internal_preutter_delta_ms;
        if (s.paired_preutter) out << ", \"pairedPreutter\": true";
        out << '}';
    }
    out << "\n  ]\n}\n";
    return out.str();
}

} // namespace gas
