// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstddef>
#include <span>
#include <vector>

namespace gas {

// Legacy hifisampler/pc-nsf fine front-end: 44.1 kHz, n_fft=win=2048,
// hop=128, 128 Slaney Mel bins, natural log(clip=1e-9). Output layout is
// frame-major [frames][128].
class FineMel {
    std::vector<float> basis_;
    std::vector<float> window_;
public:
    FineMel();
    size_t frame_count(size_t samples) const;
    std::vector<float> log_mel(std::span<const float> audio44) const;
};

// AstraF0 centers a frame at sample zero and uses its own Mel scale limits.
std::vector<float> astraf0_log_mel(std::span<const float> audio16);

} // namespace gas
