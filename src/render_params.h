// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <string>
#include <string_view>

namespace gas {

// Shared render-setting contract for the CLI and the WPF settings editor.
// v1 keeps the existing user setting name `steps` (MeanFlow 1/2/4/8, default4).
// Overrides are single-invocation only; persisting them is a separate action.
inline constexpr int render_settings_version = 1;

struct RenderParams {
    int steps = 4;
    double warp_alpha = 1.0;
    double astraf0_threshold = 0.06;
};

// Returns false and fills error for unknown keys, bad syntax or out-of-range
// values; on failure `params` is left unchanged.
bool apply_render_override(RenderParams& params, std::string_view key, std::string_view value,
                           std::string& error);
std::string render_params_json(const RenderParams& params);

// Loads the WPF-compatible version-1 settings.ini from
// %GAS_SETTINGS_FILE% if set, otherwise %APPDATA%/GAS/settings.ini.
// A missing file yields defaults; an invalid/unsupported file throws.
RenderParams load_render_settings();

} // namespace gas
