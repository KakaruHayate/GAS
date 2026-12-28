// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "device.h"
#include "dit.h"
#include <onnxruntime_cxx_api.h>

namespace gas {
// The stock graph has 3000 rows, but only the first 2820 have assigned IDs.
// An extended bundle binds its 402 additional rows to the exact phone set.
constexpr size_t stock_vocabulary = 2820, mandarin_vocabulary = 3222;
size_t validate_condition_vocabulary(const std::filesystem::path& models, Ort::Session& session);

struct Tokens {
    std::vector<int64_t> phoneme, pitch, type, mel2note;
};

class Score {
    Ort::Env env_{ORT_LOGGING_LEVEL_ERROR, "GAS"};
    Ort::Session cond_{nullptr}, vocos_{nullptr};
    size_t text_rows_ = 0;
public:
    Score(const std::filesystem::path& models, const Model& dit, int adapter, Mode mode);
    Floats encode(const Tokens& tokens, size_t frames);
    Floats decode(Samples mel);
};
} // namespace gas
