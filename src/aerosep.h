// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <filesystem>
#include <span>
#include <vector>

namespace gas {
struct Separation {
    std::vector<float> harmonic, noise;
};

enum class PitchGrid { stft48k, astraf0_16k };

// Analyze one mono phrase. Optional Hz values are centered at 0, 10, ... ms.
// astraf0_16k requires extraction on the same recording resampled to 16 kHz.
// Both stems stay on the original sample grid.
Separation separate_aerosep(const std::filesystem::path& model, std::span<const float> audio,
                            int rate, std::span<const float> f0 = {},
                            PitchGrid grid = PitchGrid::stft48k);
} // namespace gas
