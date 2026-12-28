// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <ggml-cpp.h>
#include <filesystem>
#include <string>

namespace gas {
inline constexpr int hidden = 1024, heads = 16, depth = 22, bins = 128, ffn = 4096;
inline constexpr int head_dim = hidden / heads;
inline constexpr int max_frames = 4096;
inline constexpr char checkpoint_key[] = "gas-dit.checkpoint_sha256";

class Model {
    ggml_context_ptr context_;
    ggml_backend_buffer_ptr buffer_;
    std::string checkpoint_;
    bool meanflow_ = false;
public:
    Model(const std::filesystem::path& path, ggml_backend_t backend);
    ggml_tensor* weight(const std::string& suffix) const;
    const std::string& checkpoint() const { return checkpoint_; }
    // Version 2 GGUF: the interval-conditioned MeanFlow estimator. Version 1
    // remains the original CFM estimator used for the frozen legacy fixtures.
    bool meanflow() const { return meanflow_; }
    size_t bytes() const { return ggml_backend_buffer_get_size(buffer_.get()); }
};
} // namespace gas
