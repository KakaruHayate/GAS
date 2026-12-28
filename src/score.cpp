// SPDX-License-Identifier: MPL-2.0
#include "score.h"
#include <dml_provider_factory.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace gas {
namespace {
Ort::Session open_graph(Ort::Env& env, const std::filesystem::path& path, int adapter, Mode mode) {
    auto create = [&](int device) {
        Ort::SessionOptions options;
        options.SetExecutionMode(ORT_SEQUENTIAL).DisableMemPattern().SetIntraOpNumThreads(4);
        if (device >= 0) {
            const OrtDmlApi* api = nullptr;
            Ort::ThrowOnError(Ort::GetApi().GetExecutionProviderApi("DML", ORT_API_VERSION,
                                                                    reinterpret_cast<const void**>(&api)));
            Ort::ThrowOnError(api->SessionOptionsAppendExecutionProvider_DML(options, device));
        }
        Ort::Session session(env, path.c_str(), options);
        std::cout << path.filename().string() << '=' << (device >= 0 ? "DirectML" : "CPU") << '\n';
        return session;
    };
    try {
        return create(adapter);
    } catch (const Ort::Exception& e) {
        if (adapter < 0 || mode != Mode::automatic) throw;
        std::cerr << e.what() << ". Retrying graph on CPU.\n";
        return create(-1);
    }
}

Floats run(Ort::Session& session, const char* const* names, std::span<const Ort::Value> inputs,
           const char* output, const std::vector<int64_t>& shape) {
    auto results = session.Run(Ort::RunOptions{}, names, inputs.data(), inputs.size(), &output, 1);
    const auto info = results.front().GetTensorTypeAndShapeInfo();
    if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || info.GetShape() != shape)
        throw std::runtime_error(std::string("Unexpected ONNX output ") + output);
    const auto* data = results.front().GetTensorData<float>();
    Floats values(data, data + info.GetElementCount());
    require_finite(values, output);
    return values;
}
} // namespace

size_t validate_condition_vocabulary(const std::filesystem::path& models, Ort::Session& session) {
    Ort::AllocatorWithDefaultOptions allocator;
    const auto manifest = session.GetModelMetadata().LookupCustomMetadataMapAllocated("gas.mandarin.v1", allocator);
    const bool predictor = std::filesystem::is_regular_file(models / "gas-mandarin.onnx");
    if (!manifest && !predictor) return 3000;
    if (!manifest || !predictor) throw std::runtime_error("Incomplete GAS Mandarin model bundle");
    std::ifstream file(models / "phone_set.json", std::ios::binary);
    const std::string phones(std::istreambuf_iterator<char>{file}, {});
    if (phones.empty() || phones != manifest.get())
        throw std::runtime_error("Mandarin condition/phone_set mismatch");
    return mandarin_vocabulary;
}

Score::Score(const std::filesystem::path& models, const Model& dit, int adapter, Mode mode) {
    cond_ = open_graph(env_, models / "condition.onnx", adapter, mode);
    text_rows_ = validate_condition_vocabulary(models, cond_);
    Ort::AllocatorWithDefaultOptions allocator;
    const auto sha = cond_.GetModelMetadata().LookupCustomMetadataMapAllocated(checkpoint_key, allocator);
    if (!sha || dit.checkpoint() != sha.get()) throw std::runtime_error("Condition/DiT checkpoint mismatch");
    vocos_ = open_graph(env_, models / "vocos.onnx", adapter, mode);
}

Floats Score::encode(const Tokens& tokens, size_t frames) {
    auto cpu = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const size_t n = tokens.phoneme.size();
    if (!n || !frames || frames > max_frames) throw std::runtime_error("Invalid Score lengths");
    auto tensor = [&](const auto& data, size_t length, int64_t upper) {
        if (data.size() != length || std::any_of(data.begin(), data.end(), [=](auto i) { return i < 0 || i >= upper; }))
            throw std::runtime_error("Invalid token length or embedding index");
        const int64_t shape[] = {1, int64_t(length)};
        // ORT accepts a mutable pointer for externally owned tensor storage, even for inputs.
        return Ort::Value::CreateTensor<int64_t>(cpu, const_cast<int64_t*>(data.data()), length, shape, 2);
    };
    const char* names[] = {"phoneme", "note_pitch", "note_type", "mel2note"};
    std::array inputs{tensor(tokens.phoneme, n, int64_t(text_rows_)), tensor(tokens.pitch, n, 256),
                      tensor(tokens.type, n, 256), tensor(tokens.mel2note, frames, int64_t(n))};
    return run(cond_, names, inputs, "condition", {1, int64_t(frames), hidden});
}

Floats Score::decode(Samples mel) {
    require_finite(mel, "Vocos input");
    const auto frames = mel.size() / bins;
    if (frames * bins != mel.size() || frames > max_frames) throw std::runtime_error("Invalid Vocos length");
    // Vocos' STFT overlap needs at least three mel frames. Short score tails
    // are zero-padded on the right and the decoded waveform is cropped back
    // to the original target duration.
    const size_t padded = std::max<size_t>(frames, 3);
    Floats transposed(bins * padded, 0.f);
    for (size_t f = 0; f < frames; ++f)
        for (int j = 0; j < bins; ++j) transposed[j * padded + f] = mel[f * bins + j];
    const int64_t shape[] = {1, bins, int64_t(padded)};
    auto cpu = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    auto input = Ort::Value::CreateTensor<float>(cpu, transposed.data(), transposed.size(), shape, 3);
    const char* name = "mel";
    auto audio = run(vocos_, &name, {&input, 1}, "audio", {1, 1, int64_t(padded) * 480});
    if (padded != frames) audio.resize(frames * 480);
    return audio;
}
} // namespace gas
