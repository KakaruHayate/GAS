// SPDX-License-Identifier: MPL-2.0
#include "align.h"
#include "audio_io.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace gas {
namespace {
using namespace tifa_ggml;

bool special(const std::string& phone) {
    return phone.empty() || phone == "SP" || phone == "AP" || phone == "EP" || phone == "GS";
}

struct InputPhone {
    size_t index;
    std::string label;
};

struct Token {
    size_t index;
    std::string label;
    int32_t group = 0;
    int32_t source_group = 0;
};

std::vector<InputPhone> read_phones(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("Cannot read phone sequence");
    std::vector<InputPhone> phones;
    std::string phone;
    size_t index = 0;
    while (file >> phone) phones.push_back({index++, phone});
    if (phones.empty()) throw std::runtime_error("No alignable phones");
    return phones;
}

std::vector<int32_t> read_groups(const std::filesystem::path& path, size_t expected) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("Cannot read phone groups");
    std::vector<int32_t> groups;
    int32_t group = 0;
    while (file >> group) {
        if (group < 0) throw std::runtime_error("Negative phone group");
        groups.push_back(group);
    }
    if (!file.eof() || groups.size() != expected)
        throw std::runtime_error("Phone group count does not match phone count");
    return groups;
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
                if (c < 0x20) {
                    out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << int(c)
                        << std::dec << std::setfill(' ');
                } else {
                    out << char(c);
                }
        }
    }
    return out.str() + '"';
}

std::string join_phones(const std::vector<std::string>& labels) {
    std::string joined;
    for (const auto& label : labels) {
        if (!joined.empty()) joined += ' ';
        joined += label;
    }
    return joined;
}
} // namespace

void align_draft(const std::filesystem::path& draft, const std::filesystem::path& phone_file,
                 const std::filesystem::path& model_file, const std::filesystem::path& output,
                 const char* backend, const std::filesystem::path& diagnostics,
                 const std::filesystem::path& group_file) {
    _putenv_s("TIFA_GGML_BACKEND", backend);
    _putenv_s("TIFA_GGML_THREADS", "12");
    tifa_ggml::Model model = tifa_ggml::Model::load(model_file.string());
    const auto audio = tifa_ggml::internal::load_audio_file(draft.string());
    const auto input_phones = read_phones(phone_file);
    const auto input_groups = group_file.empty() ? std::vector<int32_t>{}
                                                 : read_groups(group_file, input_phones.size());

    std::vector<Token> tokens;
    std::vector<InputPhone> stopped;
    int32_t next_group = 0, previous_source = 0;
    for (size_t i = 0; i < input_phones.size(); ++i) {
        const auto& entry = input_phones[i];
        const auto& stop = model.config().stop_symbols;
        if (std::find(stop.begin(), stop.end(), entry.label) != stop.end()) {
            stopped.push_back(entry);
            continue;
        }
        const int32_t source = input_groups.empty() ? int32_t(i + 1) : input_groups[i];
        if (source > 0 && previous_source > 0 && source < previous_source)
            throw std::runtime_error("Phone groups are not non-decreasing");
        // Treat 0 as a standalone token (AP/other global symbols). Positive
        // group labels describe one pronunciation group spanning one or more
        // TIFA phones.
        const bool reuse = source > 0 && !tokens.empty()
                        && tokens.back().source_group == source && tokens.back().index + 1 == i;
        const int32_t canonical = reuse ? tokens.back().group : ++next_group;
        tokens.push_back({entry.index, entry.label, canonical, source});
        if (source > 0) previous_source = source;
    }
    if (tokens.empty()) throw std::runtime_error("No alignable tokens after stop filtering");

    // Model::align() currently overwrites AlignRequest.groups with one group
    // per phone. Use the token-level API directly so pronunciation groups
    // reach TIFA's grouped decoder unchanged.
    AlignTokenRequest request;
    const std::vector<std::string> languages{"zh"};
    for (const auto& token : tokens) {
        const int id = model.resolve_symbol(token.label, languages);
        if (id < 0) throw std::runtime_error("TIFA phone not in vocabulary: " + token.label);
        request.tokens.push_back(id);
        request.labels.push_back(token.label);
        request.words.push_back(1);
        request.groups.push_back(token.group);
    }
    request.word_texts.push_back("");
    request.group_scripts.assign(next_group, "");
    request.language = "zh";
    request.skip_handling = "omit";
    request.skip_penalty = model.config().skip_penalty;
    request.score_unit = "none";
    const auto result = model.align_tokens(audio.samples.data(), audio.samples.size(), audio.sample_rate, request);
    if (result.spans.size() != tokens.size())
        throw std::runtime_error("TIFA phone count mismatch: got " + std::to_string(result.spans.size()) +
                                 " for " + std::to_string(tokens.size()) + " tokens");
    if (result.groups.size() != tokens.size())
        throw std::runtime_error("TIFA group count mismatch");

    if (!output.parent_path().empty()) std::filesystem::create_directories(output.parent_path());
    std::ofstream out(output, std::ios::binary);
    if (!out) throw std::runtime_error("Cannot write TIFA alignment");
    out << std::fixed << std::setprecision(6);
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (result.groups[i] != tokens[i].group) throw std::runtime_error("TIFA group mapping mismatch");
        if (special(tokens[i].label)) continue;
        out << tokens[i].index << '\t' << tokens[i].label << '\t'
            << result.spans[i].onset << '\t' << result.spans[i].offset << '\n';
    }
    if (!out) throw std::runtime_error("Short TIFA alignment write");
    out.close();

    if (!diagnostics.empty()) {
        const auto& features = model.config().features;
        std::vector<std::vector<std::string>> group_phones(next_group + 1);
        std::vector<float> group_onset(next_group + 1, 0.f), group_offset(next_group + 1, 0.f);
        std::vector<int32_t> group_source(next_group + 1, 0);
        std::vector<size_t> zero_width;
        bool monotone = true;
        for (size_t i = 0; i < tokens.size(); ++i) {
            const auto& span = result.spans[i];
            const auto group = size_t(tokens[i].group);
            if (group_phones[group].empty()) {
                group_onset[group] = span.onset;
                group_source[group] = tokens[i].source_group;
            }
            group_phones[group].push_back(tokens[i].label);
            group_offset[group] = span.offset;
            if (!(span.offset > span.onset)) zero_width.push_back(i);
            if (i > 0 && (span.onset < result.spans[i - 1].onset || span.offset < result.spans[i - 1].offset))
                monotone = false;
        }
        if (!diagnostics.parent_path().empty()) std::filesystem::create_directories(diagnostics.parent_path());
        std::ofstream json(diagnostics, std::ios::binary);
        if (!json) throw std::runtime_error("Cannot write TIFA diagnostics");
        json << std::fixed << std::setprecision(9);
        json << "{\n  \"backend\": " << json_string(backend)
             << ",\n  \"audio\": {\"samples\": " << audio.samples.size()
             << ", \"input_sample_rate\": " << audio.sample_rate
             << ", \"seconds\": " << double(audio.samples.size()) / audio.sample_rate
             << ", \"analysis_sample_rate\": " << features.audio_sample_rate
             << ", \"hop_size\": " << features.hop_size
             << ", \"fft_size\": " << features.fft_size
             << ", \"frame_seconds\": " << features.timestep() << "}"
             << ",\n  \"num_frames\": " << result.num_frames
             << ",\n  \"num_tokens\": " << tokens.size()
             << ",\n  \"num_groups\": " << next_group
             << ",\n  \"skip_handling\": " << json_string(request.skip_handling)
             << ",\n  \"skip_penalty\": " << request.skip_penalty
             << ",\n  \"score_unit\": " << json_string(request.score_unit)
             << ",\n  \"metrics\": {\"agreement\": " << result.agreement
             << ", \"confidence\": " << result.confidence
             << ", \"determinacy\": " << result.determinacy
             << ", \"monotonicity\": " << result.monotonicity << "}"
             << ",\n  \"jump_diagnostics\": {\"stop_symbols_filtered\": [";
        for (size_t i = 0; i < stopped.size(); ++i) {
            if (i) json << ", ";
            json << "{\"index\": " << stopped[i].index << ", \"label\": " << json_string(stopped[i].label) << "}";
        }
        json << "], \"zero_width_tokens\": [";
        for (size_t i = 0; i < zero_width.size(); ++i) {
            if (i) json << ", ";
            const auto at = zero_width[i];
            json << "{\"index\": " << tokens[at].index << ", \"label\": " << json_string(tokens[at].label) << "}";
        }
        json << "], \"span_order_monotone\": " << (monotone ? "true" : "false")
             << ", \"cli_omit_policy\": true}"
             << ",\n  \"tokens\": [\n";
        for (size_t i = 0; i < tokens.size(); ++i) {
            if (i) json << ",\n";
            json << "    {\"index\": " << tokens[i].index << ", \"label\": " << json_string(tokens[i].label)
                 << ", \"group\": " << tokens[i].group << ", \"source_group\": " << tokens[i].source_group
                 << ", \"onset\": " << result.spans[i].onset << ", \"offset\": " << result.spans[i].offset
                 << ", \"zero_width\": " << ((result.spans[i].offset > result.spans[i].onset) ? "false" : "true")
                 << "}";
        }
        json << "\n  ],\n  \"groups\": [\n";
        for (int32_t group = 1; group <= next_group; ++group) {
            if (group > 1) json << ",\n";
            json << "    {\"group\": " << group << ", \"source_group\": " << group_source[group]
                 << ", \"phones\": " << json_string(join_phones(group_phones[group]))
                 << ", \"onset\": " << group_onset[group] << ", \"offset\": " << group_offset[group]
                 << ", \"zero_width\": " << ((group_offset[group] > group_onset[group]) ? "false" : "true")
                 << "}";
        }
        json << "\n  ]\n}\n";
        if (!json) throw std::runtime_error("Short TIFA diagnostics write");
    }
}
} // namespace gas
