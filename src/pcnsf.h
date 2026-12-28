// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "dit.h"
#include <span>
#include <vector>
#include <onnxruntime_cxx_api.h>

namespace gas {

// Native wrapper for the pinned 44.1 kHz pc-nsf-hifigan ONNX. Input Mel is
// frame-major [frames][128] at the 44100/512 grid; f0 has one value per frame.
class PcNsf {
    Ort::Env env_{ORT_LOGGING_LEVEL_ERROR, "GAS-pc-nsf"};
    Ort::Session session_{nullptr};
public:
    explicit PcNsf(const std::filesystem::path& model);
    Floats synthesize(std::span<const float> mel_frames_major, size_t frames,
                      std::span<const float> f0);
};

} // namespace gas
