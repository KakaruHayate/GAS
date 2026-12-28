// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstddef>
#include <span>
#include <vector>

namespace gas {

// Rational polyphase resampling, Kaiser beta=5. Output length is
// ceil(input.size() * output_rate / input_rate), with time zero preserved.
std::vector<float> resample_audio(std::span<const float> input, int input_rate, int output_rate);

} // namespace gas
