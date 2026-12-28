// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

struct astraf0_model;

namespace gas {

struct AstraF0Result {
    std::vector<float> f0, confidence;
    std::vector<unsigned char> uv; // 1 where the decoded Hz value is zero
};

// Source-domain analysis only. Host pitch never passes through this estimator.
class AstraF0 {
    struct Free { void operator()(astraf0_model*) const; };
    std::unique_ptr<astraf0_model, Free> model_;
public:
    explicit AstraF0(const std::filesystem::path& model);
    AstraF0Result infer(std::span<const float> waveform16k, float threshold);
};

} // namespace gas
