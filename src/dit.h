// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "model.h"
#include <span>
#include <vector>

namespace gas {
using Floats = std::vector<float>;
using Samples = std::span<const float>;

struct Request {
    Samples prompt;
    Samples noise;
    Samples condition;
    Samples positive_mask;
    Samples negative_mask;
    float positive_time;
    float negative_time;
};

struct Result {
    Floats positive_flow, negative_flow, mel;
    size_t arena_bytes = 0;
    int full_steps = 0;
};

void require_finite(Samples values, const char* name);
void integrate(std::span<float> latent, Samples positive, Samples negative, float cfg, float dt);
Result sample(const Model& model, ggml_backend_t backend, const Request& input,
              int steps, float cfg, bool first_only);
} // namespace gas
