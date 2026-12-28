// SPDX-License-Identifier: MPL-2.0
#include "model.h"

#include <algorithm>
#include <cstdio>
#include <share.h>
#include <system_error>
#include <stdexcept>
#include <vector>

namespace gas {
using std::runtime_error;

ggml_tensor* Model::weight(const std::string& suffix) const {
    auto t = ggml_get_tensor(context_.get(), ("dit." + suffix).c_str());
    if (!t) throw runtime_error("Missing DiT weight " + suffix);
    return t;
}

Model::Model(const std::filesystem::path& path, ggml_backend_t backend) {
    FILE* raw = _wfsopen(path.c_str(), L"rb", _SH_DENYWR);
    if (!raw) throw std::system_error(errno, std::generic_category(), "Cannot open DiT GGUF");
    std::unique_ptr<FILE, decltype(&fclose)> file(raw, fclose);
    ggml_context* ctx = nullptr;
    gguf_context_ptr meta(gguf_init_from_file_ptr(raw, {true, &ctx}));
    context_.reset(ctx);
    if (!meta || !ctx) throw runtime_error("Invalid GGUF");
    const auto gg = meta.get();
    auto key = [gg](const char* name, gguf_type type) {
        const auto id = gguf_find_key(gg, name);
        if (id < 0 || gguf_get_kv_type(gg, id) != type) throw runtime_error(std::string("Invalid key ") + name);
        return id;
    };
    auto field = [&](const char* name, uint32_t expected) {
        if (gguf_get_val_u32(gg, key(name, GGUF_TYPE_UINT32)) != expected)
            throw runtime_error(std::string("Incompatible GGUF field ") + name);
    };
    if (std::string(gguf_get_val_str(gg, key("general.architecture", GGUF_TYPE_STRING))) != "gas-dit")
        throw runtime_error("Expected a DiT-only GAS GGUF");
    const auto version = gguf_get_val_u32(gg, key("gas-dit.version", GGUF_TYPE_UINT32));
    if (version != 1 && version != 2) throw runtime_error("Unsupported GAS DiT version");
    meanflow_ = version == 2;
    // Version 2 adds the bias-free interval.weight to the original tensors.
    const int64_t expected_tensors = 18 + 8 * depth + (meanflow_ ? 1 : 0);
    if (gguf_get_n_tensors(gg) != expected_tensors)
        throw runtime_error("Unexpected GAS DiT tensor count " + std::to_string(gguf_get_n_tensors(gg))
                            + " (expected " + std::to_string(expected_tensors) + ")");
    field("gas-dit.version", version);
    field("gas-dit.layers", depth);
    field("gas-dit.heads", heads);
    field("gas-dit.intermediate", ffn);
    field("gas-dit.hidden", hidden);
    field("gas-dit.cond_dim", hidden);
    field("gas-dit.mel_dim", bins);
    checkpoint_ = gguf_get_val_str(gg, key(checkpoint_key, GGUF_TYPE_STRING));
    if (checkpoint_.size() != 64 || checkpoint_.find_first_not_of("0123456789abcdef") != std::string::npos)
        throw runtime_error("Invalid checkpoint digest");

    auto check = [&](const std::string& name, int in, int out = 1) {
        const auto t = weight(name);
        if (t->type != GGML_TYPE_F32 || t->ne[0] != in || t->ne[1] != out || t->ne[2] != 1 || t->ne[3] != 1)
            throw runtime_error("Wrong DiT shape or type for " + name);
    };
    auto matrix = [&](const std::string& name, int in, int out) {
        const auto t = weight(name);
        const bool type = t->type == GGML_TYPE_F32 || t->type == GGML_TYPE_F16
                       || t->type == GGML_TYPE_Q8_0;
        if (!type || t->ne[0] != in || t->ne[1] != out || t->ne[2] != 1 || t->ne[3] != 1)
            throw runtime_error("Wrong matrix shape or type for " + name);
    };
    auto linear = [&](const std::string& name, int in, int out) {
        matrix(name + ".weight", in, out);
        check(name + ".bias", out);
    };
    for (std::string name : {"diff_step_mlp", "cond_mlp", "mel_mlp", "mel_out_mlp"}) {
        linear(name + ".0", name == "mel_mlp" ? bins : hidden, ffn);
        linear(name + ".2", ffn, name == "mel_out_mlp" ? bins : hidden);
    }
    linear("norm.to_weight", hidden, hidden);
    if (meanflow_) check("interval.weight", hidden, hidden);
    for (int i = 0; i < depth; ++i) {
        auto p = "layers." + std::to_string(i) + ".";
        matrix(p + "self_attn.qkv_proj.weight", hidden, 3 * hidden);
        matrix(p + "self_attn.o_proj.weight", hidden, hidden);
        matrix(p + "mlp.gate_up_proj.weight", hidden, 2 * ffn);
        matrix(p + "mlp.down_proj.weight", ffn, hidden);
        linear(p + "input_layernorm.to_weight", hidden, hidden);
        linear(p + "post_attention_layernorm.to_weight", hidden, hidden);
    }
    const auto size = std::filesystem::file_size(path);
    const auto start = gguf_get_data_offset(gg);
    for (int64_t i = 0; i < gguf_get_n_tensors(gg); ++i) {
        const auto offset = gguf_get_tensor_offset(gg, i);
        if (size < start || offset > size - start || gguf_get_tensor_size(gg, i) > size - start - offset)
            throw runtime_error("Truncated DiT GGUF");
    }
    buffer_.reset(ggml_backend_alloc_ctx_tensors(ctx, backend));
    if (!buffer_) throw runtime_error("Cannot allocate DiT weights");
    ggml_backend_buffer_set_usage(buffer_.get(), GGML_BACKEND_BUFFER_USAGE_WEIGHTS);
    std::vector<unsigned char> chunk(8 << 20);
    for (int64_t i = 0; i < gguf_get_n_tensors(gg); ++i) {
        auto t = ggml_get_tensor(ctx, gguf_get_tensor_name(gg, i));
        if (_fseeki64(raw, start + gguf_get_tensor_offset(gg, i), SEEK_SET))
            throw runtime_error("Cannot seek to DiT weight");
        for (size_t pos = 0; pos < ggml_nbytes(t); pos += chunk.size()) {
            auto n = std::min(chunk.size(), ggml_nbytes(t) - pos);
            if (fread(chunk.data(), 1, n, raw) != n) throw runtime_error("Short read in DiT weight");
            ggml_backend_tensor_set(t, chunk.data(), pos, n);
        }
    }
}
} // namespace gas
