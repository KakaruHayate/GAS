// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <ggml-cpp.h>

namespace gas {
enum class Mode {automatic, gpu, cpu};
ggml_backend_ptr open_backend(Mode mode, int index);
int match_dxgi(ggml_backend_t backend, Mode mode);
} // namespace gas
