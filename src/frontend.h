// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "host_score.h"
#include "score.h"
#include <unordered_map>

namespace gas {
struct Phrase {
    Tokens tokens;
    Floats prompt;
    size_t target_frames;
};

struct HostPreparation {
    Phrase score;
    Floats recording44; // One unpitched, faded OTO slice on the output grid.
    size_t release_skip = 0; // Source samples discarded after offset, on the 44.1 kHz grid.
    struct Clip { Floats samples; size_t skip; };
    std::vector<Clip> events;
};

class Frontend {
    std::unordered_map<std::string, int64_t> vocab_;
    Floats basis_, window_;
    void expand(const std::filesystem::path& path, Tokens& tokens) const;
    Floats analyze(const std::filesystem::path& wav, int frames) const;
    Floats analyze(Samples samples, int frames) const;
public:
    explicit Frontend(const std::filesystem::path& models);
    Phrase prepare(const std::filesystem::path& directory) const;
    // Converts the already validated host timing plan into the exact token
    // and mel2note arrays accepted by Score::encode. The host phoneme spelling
    // must already be present in the selected model vocabulary.
    Phrase prepare(const HostScorePlan& plan) const;
    HostPreparation prepare_host(const HostRequest& request, const HostScorePlan& plan,
                                 const std::filesystem::path& voicebank,
                                 const std::filesystem::path& diagnostics) const;
};

void write_wav(const std::filesystem::path& path, Samples pcm, unsigned rate);
} // namespace gas
