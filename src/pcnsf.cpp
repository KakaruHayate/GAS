// SPDX-License-Identifier: MPL-2.0
#include "pcnsf.h"

#include <array>
#include <cmath>
#include <stdexcept>

namespace gas {
namespace {
constexpr size_t pc_bins = 128;
constexpr size_t pc_hop = 512;
} // namespace

PcNsf::PcNsf(const std::filesystem::path& model) {
    Ort::SessionOptions options;
    options.SetGraphOptimizationLevel(ORT_ENABLE_ALL);
    // Match the Python CPU reference's default intra-op policy. Callers compare
    // the result with a tolerance, not with a byte-equality assumption.
    options.SetIntraOpNumThreads(0);
    session_ = Ort::Session(env_, model.c_str(), options);
}

Floats PcNsf::synthesize(std::span<const float> mel_frames_major, size_t frames,
                         std::span<const float> f0) {
    if (frames == 0 || frames > 4096) throw std::runtime_error("Invalid pc-nsf frame count");
    if (mel_frames_major.size() != frames * pc_bins || f0.size() != frames)
        throw std::runtime_error("Invalid pc-nsf mel/f0 sizes");
    for (size_t i = 0; i < mel_frames_major.size(); ++i)
        if (!std::isfinite(mel_frames_major[i]))
            throw std::runtime_error("Non-finite pc-nsf mel at value " + std::to_string(i));
    for (size_t i = 0; i < f0.size(); ++i) {
        if (!std::isfinite(f0[i]) || f0[i] < 0.f)
            throw std::runtime_error("Invalid pc-nsf f0 at frame " + std::to_string(i)
                                     + ": expected finite non-negative Hz");
    }
    auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const int64_t mel_shape[] = {1, int64_t(frames), int64_t(pc_bins)};
    const int64_t f0_shape[] = {1, int64_t(frames)};
    auto mel = Ort::Value::CreateTensor<float>(memory, const_cast<float*>(mel_frames_major.data()),
                                               mel_frames_major.size(), mel_shape, 3);
    auto pitch = Ort::Value::CreateTensor<float>(memory, const_cast<float*>(f0.data()), f0.size(), f0_shape, 2);
    const char* input_names[] = {"mel", "f0"};
    const char* output_names[] = {"waveform"};
    std::array<Ort::Value, 2> inputs{std::move(mel), std::move(pitch)};
    auto outputs = session_.Run(Ort::RunOptions{}, input_names, inputs.data(), inputs.size(),
                                output_names, 1);
    const auto info = outputs.front().GetTensorTypeAndShapeInfo();
    const auto shape = info.GetShape();
    if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || shape.size() != 2
        || shape[0] != 1 || shape[1] != int64_t(frames * pc_hop))
        throw std::runtime_error("Unexpected pc-nsf waveform shape");
    const float* data = outputs.front().GetTensorData<float>();
    Floats result(data, data + size_t(shape[1]));
    for (float value : result)
        if (!std::isfinite(value)) throw std::runtime_error("Non-finite pc-nsf waveform");
    return result;
}

} // namespace gas
