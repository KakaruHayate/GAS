// SPDX-License-Identifier: MPL-2.0
#include "model_check.h"
#include "frontend.h"
#include "pcnsf.h"
#include "astra_pitch.h"

#include <fstream>
#include <stdexcept>
#include <utility>

namespace gas {
namespace {

std::string read_magic(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    char magic[4]{};
    if (!in.read(magic, 4)) return {};
    return std::string(magic, 4);
}

void check_text(const std::string& name, bool ok, std::string detail, std::vector<ModelCheckItem>& out) {
    out.push_back({name, ok, std::move(detail)});
}

} // namespace

std::vector<ModelCheckItem> check_models(const std::filesystem::path& models_dir,
                                         const std::filesystem::path& dit,
                                         const std::filesystem::path& pcnsf,
                                         const std::filesystem::path& astraf0,
                                         const std::filesystem::path& tifa,
                                         bool check_astraf0) {
    std::vector<ModelCheckItem> out;
    check_text("models_dir", std::filesystem::is_directory(models_dir),
               std::filesystem::is_directory(models_dir) ? "directory exists" : "missing directory", out);
    bool frontend_ok = false;
    try {
        const Frontend frontend(models_dir);
        frontend_ok = true;
    } catch (const std::exception& e) {
        check_text("frontend_assets", false, e.what(), out);
    }
    if (frontend_ok) check_text("frontend_assets", true, "mel_basis/hann_window/phone_set loaded", out);
    for (const char* name : {"condition.onnx", "vocos.onnx"}) {
        const auto path = models_dir / name;
        bool ok = false;
        std::string detail = "missing";
        try {
            Ort::Env env(ORT_LOGGING_LEVEL_ERROR, "GAS-check");
            Ort::SessionOptions options;
            options.SetGraphOptimizationLevel(ORT_ENABLE_ALL);
            Ort::Session session(env, path.c_str(), options);
            if (std::string_view(name) == "condition.onnx") validate_condition_vocabulary(models_dir, session);
            ok = true;
            detail = "ORT session created";
        } catch (const std::exception& e) {
            detail = e.what();
        }
        check_text(name, ok, detail, out);
    }
    {
        bool ok = false;
        std::string detail = "not GGUF";
        try {
            const auto size = std::filesystem::file_size(dit);
            ok = read_magic(dit) == "GGUF" && size > 1024 * 1024;
            detail = "magic+size ok (" + std::to_string(size) + " bytes)";
        } catch (const std::exception& e) { detail = e.what(); }
        check_text("dit_gguf", ok, detail, out);
    }
    {
        bool ok = false;
        std::string detail = "not GGUF";
        try {
            const auto size = std::filesystem::file_size(tifa);
            ok = read_magic(tifa) == "GGUF" && size > 1024 * 1024;
            detail = "magic+size ok (" + std::to_string(size) + " bytes)";
        } catch (const std::exception& e) { detail = e.what(); }
        check_text("tifa_gguf", ok, detail, out);
    }
    {
        bool ok = false;
        std::string detail;
        try {
            PcNsf nsf(pcnsf);
            (void)nsf;
            ok = true;
            detail = "native ORT session created";
        } catch (const std::exception& e) { detail = e.what(); }
        check_text("pc_nsf_onnx", ok, detail, out);
    }
    if (check_astraf0) {
        bool ok = false;
        std::string detail;
        try {
            AstraF0 extractor(astraf0);
            (void)extractor;
            ok = true;
            detail = "libastraf0 model loaded";
        } catch (const std::exception& e) { detail = e.what(); }
        check_text("astraf0_onnx", ok, detail, out);
    }
    return out;
}

bool models_ok(const std::vector<ModelCheckItem>& checks) {
    if (checks.empty()) return false;
    for (const auto& check : checks) if (!check.ok) return false;
    return true;
}

} // namespace gas
