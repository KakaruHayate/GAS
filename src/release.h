// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstddef>
#include <span>
#include <vector>

namespace gas {
// CVVCEX+ H/HL only. Both source and destination are mono at 44.1 kHz.
size_t release_start(std::span<const float> clip, double oto_preutter_ms);
size_t ending_start(std::span<const float> clip, double oto_preutter_ms);
std::vector<float> fit_release(std::span<const float> noise, size_t samples, bool adjustable);
} // namespace gas
