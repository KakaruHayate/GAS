// SPDX-License-Identifier: MPL-2.0
#include "render_params.h"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace gas {
namespace {
bool parse_int(std::string_view text, int& value) {
    if (text.empty()) return false;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto result = std::from_chars(begin, end, value);
    return result.ec == std::errc{} && result.ptr == end;
}
bool parse_double(std::string_view text, double& value) {
    if (text.empty()) return false;
    const std::string copy(text);
    char* end = nullptr;
    value = std::strtod(copy.c_str(), &end);
    return end == copy.c_str() + copy.size() && std::isfinite(value);
}
} // namespace

bool apply_render_override(RenderParams& params, std::string_view key, std::string_view value,
                           std::string& error) {
    RenderParams next = params;
    if (key == "steps") {
        int steps = 0;
        if (!parse_int(value, steps) || (steps != 1 && steps != 2 && steps != 4 && steps != 8)) {
            error = "steps must be one of 1, 2, 4, 8 (MeanFlow)";
            return false;
        }
        next.steps = steps;
    } else if (key == "warp_alpha") {
        double alpha = 0.0;
        if (!parse_double(value, alpha) || !(alpha > 0.0 && alpha <= 2.0)) {
            error = "warp_alpha must be finite in (0, 2]";
            return false;
        }
        next.warp_alpha = alpha;
    } else if (key == "astraf0_threshold") {
        double threshold = 0.0;
        if (!parse_double(value, threshold) || threshold < 0.0 || threshold > 1.0) {
            error = "astraf0_threshold must be finite in [0, 1]";
            return false;
        }
        next.astraf0_threshold = threshold;
    } else {
        error = "unknown setting '" + std::string(key) + "'";
        return false;
    }
    params = next;
    return true;
}

std::string render_params_json(const RenderParams& params) {
    std::ostringstream out;
    out << std::setprecision(12);
    out << "{\"config_version\": " << render_settings_version
        << ", \"steps\": " << params.steps
        << ", \"warp_alpha\": " << params.warp_alpha
        << ", \"astraf0_threshold\": " << params.astraf0_threshold
        << ", \"scope\": \"single-invocation\"}";
    return out.str();
}

RenderParams load_render_settings() {
    RenderParams params;
    std::filesystem::path path;
    char* env_value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&env_value, &length, "GAS_SETTINGS_FILE") == 0 && env_value) path = env_value;
    else if (_dupenv_s(&env_value, &length, "APPDATA") == 0 && env_value)
        path = std::filesystem::path(env_value) / "GAS" / "settings.ini";
    std::free(env_value);
    if (path.empty() || !std::filesystem::exists(path)) return params;
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot read GAS settings file");
    bool version_seen = false;
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t begin = 0;
        while (begin < line.size() && (line[begin] == ' ' || line[begin] == '\t')) ++begin;
        line.erase(0, begin);
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) throw std::runtime_error("Invalid GAS settings line");
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == "version") {
            int version = 0;
            if (!parse_int(value, version) || version != render_settings_version)
                throw std::runtime_error("Unsupported GAS settings version");
            version_seen = true;
        } else if (key == "rmvpe_threshold") {
            // Retired v1 field. Its scale is unrelated to AstraF0 confidence.
            double legacy;
            if (!parse_double(value, legacy) || legacy < 0 || legacy > 1)
                throw std::runtime_error("Invalid legacy rmvpe_threshold");
        } else {
            std::string error;
            if (!apply_render_override(params, key, value, error)) throw std::runtime_error(error);
        }
    }
    if (!version_seen) throw std::runtime_error("GAS settings missing version");
    return params;
}

} // namespace gas
