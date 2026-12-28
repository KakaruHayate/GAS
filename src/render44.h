// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstddef>
#include <filesystem>

namespace gas {

struct Render44Options {
    std::filesystem::path draft24;
    std::filesystem::path groups_tsv;
    double source_seconds = 0.0;
    double target_seconds = 0.0;
    std::filesystem::path f0_raw;
    std::filesystem::path pcnsf_model;
    std::filesystem::path output_dir;
    double warp_alpha = 1.0;
    // Production renders fail when the warp planner had to skip or compress
    // an anchor. Historical diagnostics may opt into the degraded path.
    bool allow_degraded = false;
    // The host places PCM at quantized absolute boundaries. Other callers
    // round the duration to the nearest sample before counting frames.
    size_t target_samples = 0;
};

struct Render44Result {
    size_t draft_samples = 0;
    size_t x44_samples = 0;
    size_t fine_frames = 0;
    size_t out_frames = 0;
    size_t raw_samples = 0;
    size_t crop_samples = 0;
    size_t warnings = 0;
};

// Fully native phrase render path used by M1.2:
// 24 kHz raw PCM -> 44.1 kHz rational polyphase resample -> fine log-Mel ->
// local C/V WarpPlan -> native pc-nsf ONNX -> absolute target-sample crop.
Render44Result render44(const Render44Options& options);

struct Render44AstraF0Options : Render44Options {
    std::filesystem::path astraf0_model;
    double astraf0_threshold = 0.06;
};

// Same renderer, but derives the source-domain F0/UV from the draft audio
// using native AstraF0, transports it through the same WarpPlan (discrete UV),
// and feeds the resulting target-grid F0 to pc-nsf.
Render44Result render44_astraf0(const Render44AstraF0Options& options);

} // namespace gas
