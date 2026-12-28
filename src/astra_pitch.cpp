// SPDX-License-Identifier: MPL-2.0
#include "astra_pitch.h"
#include "fine_mel.h"
#include <astraf0.h>

#include <cmath>
#include <fstream>
#include <stdexcept>

namespace gas {
namespace {
void check(astraf0_status status) {
    if (status != ASTRAF0_OK)
        throw std::runtime_error(std::string("libastraf0: ") + astraf0_status_string(status));
}
} // namespace

void AstraF0::Free::operator()(astraf0_model* model) const { astraf0_free(model); }

AstraF0::AstraF0(const std::filesystem::path& model) {
    // Read through filesystem::path so non-ASCII Windows paths work too.
    std::ifstream file(model, std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    if (!file || size <= 0 || size > 64 * 1024 * 1024)
        throw std::runtime_error("Missing or invalid AstraF0 model");
    std::vector<char> bytes(static_cast<size_t>(size));
    file.seekg(0);
    if (!file.read(bytes.data(), size)) throw std::runtime_error("Short AstraF0 model read");
    astraf0_model* raw = nullptr;
    check(astraf0_load_memory(bytes.data(), bytes.size(), &raw));
    model_.reset(raw);
}

AstraF0Result AstraF0::infer(std::span<const float> waveform16k, float threshold) {
    static_assert(ASTRAF0_MEL_BINS == 128);
    const auto mel = astraf0_log_mel(waveform16k);
    const size_t frames = mel.size() / ASTRAF0_MEL_BINS;
    AstraF0Result result;
    result.f0.resize(frames);
    result.confidence.resize(frames);
    result.uv.resize(frames);
    check(astraf0_predict(model_.get(), mel.data(), frames, threshold,
                         result.f0.data(), result.confidence.data()));
    for (size_t i = 0; i < frames; ++i) {
        const auto hz = result.f0[i], c = result.confidence[i];
        if (!std::isfinite(hz) || hz < 0 || !std::isfinite(c) || c < 0 || c > 1 ||
            (hz == 0) != (c <= threshold))
            throw std::runtime_error("Invalid AstraF0 prediction");
        result.uv[i] = hz == 0;
    }
    return result;
}
} // namespace gas
