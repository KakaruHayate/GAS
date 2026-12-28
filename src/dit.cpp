// SPDX-License-Identifier: MPL-2.0
// Score forward pass adapted from Kakaru's Mureka-Sampler src/svs/dit.cpp.
#include "dit.h"
#include "verified_prediction.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <string_view>

namespace gas {
using std::runtime_error;

void require_finite(Samples values, const char* name) {
    if (values.empty() || !std::all_of(values.begin(), values.end(), [](float x) { return std::isfinite(x); }))
        throw runtime_error(std::string("Empty or non-finite ") + name);
}

namespace {
using Tensor = ggml_tensor*;

struct Graph {
    ggml_backend_t backend;
    const Model& model;
    ggml_context_ptr context;
    ggml_gallocr_ptr arena;
    ggml_context* c = nullptr;
    ggml_cgraph* graph = nullptr;

    Graph(ggml_backend_t b, const Model& m, size_t nodes)
        : backend(b), model(m),
          context(ggml_init({ggml_graph_overhead_custom(nodes, false) + nodes * ggml_tensor_overhead(),
                             nullptr, true})),
          arena(ggml_gallocr_new(ggml_backend_get_default_buffer_type(b))), c(context.get()) {
        if (!c || !arena) throw runtime_error("Cannot create GGML graph");
        graph = ggml_new_graph_custom(c, nodes, false);
    }
    Tensor input(int width, int n, ggml_type type = GGML_TYPE_F32) {
        auto t = ggml_new_tensor_2d(c, type, width, n);
        ggml_set_input(t);
        return t;
    }
    void allocate(Tensor output) {
        ggml_set_output(output);
        ggml_build_forward_expand(graph, output);
        for (int i = 0; i < ggml_graph_n_nodes(graph); ++i) {
            auto node = ggml_graph_node(graph, i);
            if (!ggml_backend_supports_op(backend, node))
                throw runtime_error(std::string("Unsupported GGML op ") + ggml_op_desc(node));
        }
        if (!ggml_gallocr_alloc_graph(arena.get(), graph)) throw runtime_error("DiT arena allocation failed");
    }
    void compute() {
        if (ggml_backend_graph_compute(backend, graph) != GGML_STATUS_SUCCESS)
            throw runtime_error("DiT graph execution failed");
    }
    Tensor project(const std::string& name, Tensor x, bool bias = true) {
        auto y = ggml_mul_mat(c, model.weight(name + ".weight"), x);
        ggml_mul_mat_set_prec(y, GGML_PREC_F32);
        return bias ? ggml_add(c, y, model.weight(name + ".bias")) : y;
    }
    Tensor mlp(const std::string& name, Tensor x) {
        return project(name + ".2", ggml_silu(c, project(name + ".0", x)));
    }
    Tensor attention(const std::string& layer, Tensor x, Tensor pos, int n) {
        auto qkv = project(layer + "qkv_proj", x, false);
        auto part = [&](int i) {
            auto rows = ggml_view_2d(c, qkv, hidden, n, qkv->nb[1], i * hidden * sizeof(float));
            // Compact before RoPE. The stock Vulkan backend must not see a strided QKV slice.
            return ggml_reshape_3d(c, ggml_cont(c, rows), head_dim, heads, n);
        };
        auto rotate = [&](Tensor a) {
            auto r = ggml_rope(c, a, pos, head_dim, GGML_ROPE_TYPE_NEOX);
            return ggml_cont(c, ggml_permute(c, r, 0, 2, 1, 3));
        };
        auto q = rotate(part(0));
        auto k = rotate(part(1));
        auto v = ggml_cont(c, ggml_permute(c, part(2), 1, 2, 0, 3));
        auto logits = ggml_mul_mat(c, k, q);
        ggml_mul_mat_set_prec(logits, GGML_PREC_F32);
        auto probs = ggml_soft_max_ext(c, logits, nullptr, 1.f / std::sqrt(float(head_dim)), 0.f);
        auto attended = ggml_mul_mat(c, v, probs);
        ggml_mul_mat_set_prec(attended, GGML_PREC_F32);
        auto y = ggml_cont_2d(c, ggml_permute(c, attended, 0, 2, 1, 3), hidden, n);
        return project(layer + "o_proj", y, false);
    }
};

struct Branch : Graph {
    Tensor mel = nullptr, time = nullptr, interval = nullptr, condition = nullptr, positions = nullptr;
    Tensor flow = nullptr;
    bool verify;
    std::vector<Tensor> boundaries;
    ggml_context_ptr slice_context;
    ggml_cgraph* slice = nullptr;

    void checkpoint(Tensor result) {
        // Expand in topological order so a block has only immutable inputs:
        // model weights, time embedding, positions, condition and prior state.
        // OUTPUT prevents the allocator from lending that state to a later
        // in-place op which could otherwise destroy it before a retry.
        ggml_set_output(result);
        ggml_build_forward_expand(graph, result);
        boundaries.push_back(result);
    }

    Branch(ggml_backend_t b, const Model& m, Samples cond, int n) : Graph(b, m, 4096),
        verify(m.meanflow() && std::string_view(ggml_backend_name(b)).starts_with("Vulkan")) {
        mel = input(bins, n);
        time = input(hidden, 1);
        condition = input(hidden, n);
        positions = input(n, 1, GGML_TYPE_I32);
        // INPUT reserves storage only until the last consumer within a single
        // run. OUTPUT keeps these two leaves live across subsequent steps.
        ggml_set_output(condition);
        ggml_set_output(positions);
        if (m.meanflow()) interval = input(hidden, 1);

        auto step = mlp("diff_step_mlp", time);
        if (interval) {
            // MeanFlow: diff_step_mlp(emb(t)) + interval(emb(h) - emb(0)).
            auto projected = ggml_mul_mat(c, m.weight("interval.weight"), interval);
            ggml_mul_mat_set_prec(projected, GGML_PREC_F32);
            step = ggml_add(c, step, projected);
        }
        if (verify) {
            slice_context.reset(ggml_init({ggml_graph_overhead_custom(4096, false), nullptr, true}));
            if (!slice_context) throw runtime_error("Cannot create verification graph");
            slice = ggml_new_graph_custom(slice_context.get(), 4096, false);
            checkpoint(step);
        }
        auto norm = [&](const std::string& name, Tensor x) {
            auto scale = project(name + ".to_weight", step);
            return ggml_mul(c, ggml_rms_norm(c, x, 1.e-6f), scale);
        };
        auto h = ggml_add(c, mlp("mel_mlp", mel), condition);
        for (int i = 0; i < depth; ++i) {
            auto p = "layers." + std::to_string(i) + ".";
            auto a = norm(p + "input_layernorm", h);
            h = ggml_add(c, h, attention(p + "self_attn.", a, positions, n));
            auto z = norm(p + "post_attention_layernorm", h);
            auto gu = project(p + "mlp.gate_up_proj", z, false);
            h = ggml_add(c, h, project(p + "mlp.down_proj", ggml_swiglu(c, gu), false));
            if (verify && (i+1) % 4 == 0) checkpoint(h);
        }
        flow = mlp("mel_out_mlp", norm("norm", h));
        allocate(flow);
        if (verify) boundaries.push_back(flow);

        // Both branches own their position ramp, starting at zero. The
        // pre-projection result is immutable across all diffusion steps.
        std::vector<int32_t> pos(n);
        std::iota(pos.begin(), pos.end(), 0);
        ggml_backend_tensor_set(positions, pos.data(), 0, ggml_nbytes(positions));
        Graph prep(b, m, 64);
        auto ci = prep.input(hidden, n);
        auto projected = prep.mlp("cond_mlp", ci);
        prep.allocate(projected);
        auto project_condition = [&] {
            ggml_backend_tensor_set(ci, cond.data(), 0, cond.size_bytes());
            prep.compute();
        };
        if (verify) {
            auto fixed = verified_prediction("condition", cond.size(), [&](Floats& dst) {
                project_condition();
                ggml_backend_tensor_get(projected, dst.data(), 0, cond.size_bytes());
            });
            ggml_backend_tensor_set(condition, fixed.data(), 0, cond.size_bytes());
        } else {
            project_condition();
            ggml_backend_tensor_copy(projected, condition);
        }
    }

    // t is the CFM time for the legacy estimator. For MeanFlow it is the
    // left endpoint of the current interval and interval_h is that interval.
    void predict(Samples input_mel, float t, float interval_h, Floats& out) {
        float features[hidden];
        constexpr int half = hidden / 2;
        const float scale = -std::log(10000.f) / (half - 1);
        for (int i = 0; i < half; ++i) {
            float angle = t * std::exp(i * scale);
            features[i] = std::sin(angle);
            features[i + half] = std::cos(angle);
        }
        float delta[hidden];
        if (interval) {
            float end_features[hidden];
            for (int i = 0; i < half; ++i) {
                float angle = interval_h * std::exp(i * scale);
                end_features[i] = std::sin(angle);
                end_features[i + half] = std::cos(angle);
            }
            for (int i = 0; i < half; ++i) {
                // emb(0) is sin(0)=0 followed by cos(0)=1.
                delta[i] = end_features[i];
                delta[i + half] = end_features[i + half] - 1.f;
            }
        }
        if (verify) {
            int node = 0;
            for (size_t i = 0; i < boundaries.size(); ++i) {
                const auto end = boundaries[i];
                ggml_graph_clear(slice);
                for (;;) {
                    if (node == ggml_graph_n_nodes(graph)) throw runtime_error("Missing DiT checkpoint");
                    const auto t = ggml_graph_node(graph, node++);
                    ggml_graph_add_node(slice, t);
                    if (t == end) break;
                }
                auto confirmed = verified_prediction(end == flow ? "flow" : "block",
                    size_t(ggml_nelements(end)), [&](Floats& dst) {
                        // INPUT alone permits reuse after the last reader.
                        if (i == 0) {
                            ggml_backend_tensor_set(time, features, 0, sizeof(features));
                            ggml_backend_tensor_set(interval, delta, 0, sizeof(delta));
                        } else if (i == 1) {
                            ggml_backend_tensor_set(mel, input_mel.data(), 0, input_mel.size_bytes());
                        }
                        if (ggml_backend_graph_compute(backend, slice) != GGML_STATUS_SUCCESS)
                            throw runtime_error("DiT block execution failed");
                        ggml_backend_tensor_get(end, dst.data(), 0, ggml_nbytes(end));
                    });
                // The last run is the one that matched. Its pinned GPU output
                // is already the exact input required by the following block.
                if (end == flow) out = std::move(confirmed);
            }
        } else {
            ggml_backend_tensor_set(time, features, 0, sizeof(features));
            if (interval) ggml_backend_tensor_set(interval, delta, 0, sizeof(delta));
            ggml_backend_tensor_set(mel, input_mel.data(), 0, input_mel.size_bytes());
            compute();
            out.resize(input_mel.size());
            ggml_backend_tensor_get(flow, out.data(), 0, ggml_nbytes(flow));
            require_finite(out, "DiT flow");
        }
    }
};

float sample_std(Samples values) {
    const auto mean = std::accumulate(values.begin(), values.end(), 0.0) / values.size();
    double sum = 0;
    for (double x : values) sum += (x - mean) * (x - mean);
    return static_cast<float>(std::sqrt(sum / (values.size() - 1)));
}
} // namespace

void integrate(std::span<float> latent, Samples positive, Samples negative, float cfg, float dt) {
    if (positive.size() != latent.size() || negative.size() != latent.size() || latent.size() < 2)
        throw runtime_error("Invalid CFM flow sizes");
    Floats guided(latent.size());
    for (size_t i = 0; i < latent.size(); ++i)
        guided[i] = positive[i] + cfg * (positive[i] - negative[i]);
    // One standard deviation across the entire target, excluding the prompt.
    const float ps = sample_std(positive), gs = sample_std(guided);
    if (cfg > 0 && !(gs > 0)) throw runtime_error("Undefined CFG rescaling");
    for (size_t i = 0; i < latent.size(); ++i) {
        const float g = guided[i];
        const float v = cfg > 0 ? 0.75f * (g * ps / gs) + 0.25f * g : positive[i];
        latent[i] += v * dt;
    }
    require_finite(latent, "CFM latent");
}

Result sample(const Model& model, ggml_backend_t backend, const Request& r,
              int steps, float cfg, bool first_only) {
    if (steps <= 0 || !std::isfinite(cfg) || cfg < 0) throw runtime_error("Invalid steps or CFG");
    const size_t p = r.prompt.size() / bins, t = r.noise.size() / bins;
    if (!p || !t || p + t > max_frames || p * bins != r.prompt.size() || t * bins != r.noise.size()
        || r.condition.size() != (p + t) * hidden) throw runtime_error("Invalid Score frame dimensions");
    require_finite(r.prompt, "prompt");
    require_finite(r.noise, "noise");
    require_finite(r.condition, "condition");
    auto full = [](Samples x, size_t length) {
        return x.size() == length && std::all_of(x.begin(), x.end(), [](float m) { return m == 1.f; });
    };
    if (!full(r.positive_mask, p + t) || !full(r.negative_mask, t))
        throw runtime_error("Expected two unpadded all-ones masks");

    Result result;
    Floats x(r.prompt.begin(), r.prompt.end());
    x.insert(x.end(), r.noise.begin(), r.noise.end());
    auto target = std::span<float>(x).subspan(r.prompt.size());

    if (model.meanflow()) {
        // Distilled guidance has no unconditional branch and no CFG.
        if (cfg != 0.f) throw runtime_error("MeanFlow requires cfg=0");
        if (steps != 1 && steps != 2 && steps != 4 && steps != 8)
            throw runtime_error("MeanFlow requires 1, 2, 4 or 8 steps");
        Branch pos(backend, model, r.condition, int(p + t));
        result.arena_bytes = ggml_gallocr_get_buffer_size(pos.arena.get(), 0);
        Floats velocity;
        const float h = 1.f / steps;
        for (int i = 0; i < steps; ++i) {
            // Evaluate at the left endpoint t=i*h and step by h, matching
            // FlowMatchingTransformer.reverse_diffusion's MeanFlow branch.
            pos.predict(x, i * h, h, velocity);
            ++result.full_steps;
            if (i == 0) {
                result.positive_flow = velocity;
                if (first_only) return result;
            }
            for (size_t j = 0; j < target.size(); ++j)
                target[j] += velocity[r.prompt.size() + j] * h;
            require_finite(target, "MeanFlow latent");
        }
        result.mel.assign(target.begin(), target.end());
        return result;
    }

    // Original CFM estimator retained for the frozen legacy fixtures.
    const float dt = 1.f / steps;
    if (r.positive_time != 0.5f * dt || r.negative_time != r.positive_time)
        throw runtime_error("Inconsistent initial CFM times");
    Branch pos(backend, model, r.condition, int(p + t));
    Branch neg(backend, model, Floats(t * hidden, 0.f), int(t));
    result.arena_bytes = ggml_gallocr_get_buffer_size(pos.arena.get(), 0)
                       + ggml_gallocr_get_buffer_size(neg.arena.get(), 0);
    Floats a, b;
    for (int i = 0; i < steps; ++i) {
        const float time = (i + 0.5f) * dt;
        pos.predict(x, time, 0.f, a);
        neg.predict(target, time, 0.f, b);
        ++result.full_steps;
        if (i == 0) {
            result.positive_flow = a;
            result.negative_flow = b;
            if (first_only) return result;
        }
        integrate(target, Samples(a).subspan(r.prompt.size()), b, cfg, dt);
    }
    result.mel.assign(target.begin(), target.end());
    return result;
}
} // namespace gas
