// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "frontend.h"
#include <tifa_ggml/model.h>

namespace gas {
void align_draft(const std::filesystem::path& draft, const std::filesystem::path& phones,
                 const std::filesystem::path& gguf, const std::filesystem::path& output,
                 const char* backend, const std::filesystem::path& diagnostics = {},
                 const std::filesystem::path& groups = {});
} // namespace gas
