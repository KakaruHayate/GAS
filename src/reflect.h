// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace gas {
// Centered STFT reflection without repeating the edge sample. Nonempty
// signals shorter than a half-window can cross either boundary many times.
inline size_t reflect_index(int64_t index, size_t length) {
    if (length == 1) return 0;
    const auto period = 2 * (int64_t(length) - 1);
    index = std::abs(index) % period;
    return size_t(std::min(index, period - index));
}
} // namespace gas
