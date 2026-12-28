// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace gas {

// A transient fault in one activation can spread to every later step.
// Independently recompute from the same input, never integrate an unconfirmed
// vector, and never average or use a numerical tolerance to decide agreement.
template<class Evaluate>
std::vector<float> verified_prediction(const char* stage, size_t count, Evaluate evaluate) {
    constexpr int limit = 8;
    std::vector<std::vector<float>> candidates;
    for (int i = 0; i < limit; ++i) {
        std::vector<float> value(count);
        evaluate(value);
        if (!count || value.size() != count ||
            !std::all_of(value.begin(), value.end(), [](float x) { return std::isfinite(x); }))
            throw std::runtime_error(std::string("Invalid Vulkan result in ") + stage);
        for (const auto& prior : candidates) {
            if (std::memcmp(prior.data(), value.data(), count * sizeof(float)) == 0) {
                if (i > 1)
                    std::fprintf(stderr, "GAS Vulkan %s: exact repeat after %d evaluations\n", stage, i+1);
                return value;
            }
        }
        if (i == 1)
            std::fprintf(stderr, "GAS Vulkan %s: non-reproducible result, rechecking\n", stage);
        candidates.push_back(std::move(value));
    }
    throw std::runtime_error(std::string("No byte-identical Vulkan repeat in ") + stage);
}
} // namespace gas
