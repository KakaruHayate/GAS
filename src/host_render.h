// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "device.h"

#include <cstdint>
#include <filesystem>

namespace gas {

struct HostRenderOptions {
    std::filesystem::path request;
    std::filesystem::path models;
    std::filesystem::path voicebank;
    std::filesystem::path tifa_model;
    std::filesystem::path pcnsf_model;
    std::filesystem::path output_dir;
    Mode mode = Mode::automatic;
    int steps = 4;
    float cfg = 0.f;
    uint32_t seed = 2026;
    double warp_alpha = 1.0;
};

struct HostRenderResult {
    size_t draft_samples = 0;
    size_t phrase_samples = 0;
    size_t leading_samples = 0;
    size_t output_samples = 0;
    size_t tifa_groups = 0;
    size_t warp_warnings = 0;
};

HostRenderResult host_render(const HostRenderOptions& options);

} // namespace gas
