// SPDX-License-Identifier: MPL-2.0
#include "aerosep.h"
#include "reflect.h"
#include "resample.h"
#include <onnxruntime_cxx_api.h>
#include <pocketfft_hdronly.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numbers>
#include <stdexcept>

namespace gas {
namespace {
constexpr size_t fft = 2048, hop = 480, win = 1920, bins = fft / 2;
using Complex = std::complex<float>;

// The release ONNX expects the raw complex STFT, omitting only Nyquist.
// Pad the time dimension to a multiple of four before either downsampling.
std::vector<float> infer_chunk(Ort::Session& session, std::span<const float> x,
                               std::span<const float> f0) {
    const size_t frames = 1 + x.size() / hop;
    const size_t padded = (frames + 3) / 4 * 4;
    std::vector<float> hz(padded), re(bins * padded), im(bins * padded);
    std::copy(f0.begin(), f0.end(), hz.begin());
    std::array<float, fft> window{}, time{};
    std::array<Complex, bins+1> freq{};
    for (size_t j = 0; j < win; ++j)
        window[(fft-win)/2+j] = float(0.5 - 0.5 * std::cos(2 * std::numbers::pi * double(j) / win));
    for (size_t t = 0; t < frames; ++t) {
        for (size_t j = 0; j < fft; ++j)
            time[j] = window[j] * x[reflect_index(int64_t(t * hop + j) - int64_t(bins), x.size())];
        pocketfft::r2c({fft}, {sizeof(float)}, {sizeof(Complex)}, 0, pocketfft::FORWARD,
                       time.data(), freq.data(), 1.f);
        for (size_t k = 0; k < bins; ++k) {
            re[k*padded+t] = freq[k].real();
            im[k*padded+t] = freq[k].imag();
        }
    }

    const auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const std::vector<int64_t> shape{1, bins, int64_t(padded)};
    const int64_t pitch_shape[]{1, int64_t(padded)};
    std::array<Ort::Value, 3> inputs{
        Ort::Value::CreateTensor<float>(mem, re.data(), re.size(), shape.data(), 3),
        Ort::Value::CreateTensor<float>(mem, im.data(), im.size(), shape.data(), 3),
        Ort::Value::CreateTensor<float>(mem, hz.data(), hz.size(), pitch_shape, 2)};
    const char* names[]{"spec_re", "spec_im", "f0_100hz"};
    const char* outputs[]{"mask_re", "mask_im"};
    auto result = session.Run(Ort::RunOptions{}, names, inputs.data(), inputs.size(), outputs, 2);
    for (auto& v : result) {
        const auto info = v.GetTensorTypeAndShapeInfo();
        if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || info.GetShape() != shape)
            throw std::runtime_error("Unexpected AeroSep mask");
    }
    const auto* mr = result[0].GetTensorData<float>();
    const auto* mi = result[1].GetTensorData<float>();
    std::vector<float> harmonic(x.size()), norm(x.size());
    for (size_t t = 0; t < frames; ++t) {
        for (size_t k = 0; k < bins; ++k) {
            const auto i = k*padded+t;
            freq[k] = Complex(re[i], im[i]) * Complex(mr[i], mi[i]);
        }
        freq[bins] = {};
        freq[0].imag(0);
        pocketfft::c2r({fft}, {sizeof(Complex)}, {sizeof(float)}, 0, pocketfft::BACKWARD,
                       freq.data(), time.data(), 1.f / fft);
        for (size_t j = 0; j < fft; ++j) {
            const auto pos = t*hop+j;
            if (pos < bins || pos-bins >= x.size()) continue;
            harmonic[pos-bins] += time[j] * window[j];
            norm[pos-bins] += window[j] * window[j];
        }
    }
    for (size_t i = 0; i < x.size(); ++i) {
        if (!(norm[i] > 0)) throw std::runtime_error("Invalid AeroSep overlap");
        harmonic[i] /= norm[i];
        if (!std::isfinite(harmonic[i])) throw std::runtime_error("Invalid AeroSep prediction");
    }
    return harmonic;
}

std::vector<float> infer(const std::filesystem::path& model, std::span<const float> x,
                         std::span<const float> f0) {
    Ort::Env env(ORT_LOGGING_LEVEL_ERROR, "GAS-AeroSep");
    Ort::SessionOptions options;
    options.SetIntraOpNumThreads(4);
    Ort::Session session(env, model.c_str(), options);
    // v1.0 inference defaults: four seconds, with a quarter-second linear
    // crossfade. Each chunk starts on the original 100 Hz frame grid.
    constexpr size_t chunk = 4 * 48000, overlap = 48000 / 4, step = chunk - overlap;
    static_assert(step % hop == 0 && step >= overlap);
    if (x.size() <= chunk) return infer_chunk(session, x, f0);
    std::vector<float> harmonic(x.size());
    for (size_t start = 0; ; start += step) {
        const auto count = std::min(chunk, x.size() - start);
        const auto guide = f0.empty() ? f0 : f0.subspan(start / hop, 1 + count / hop);
        const auto part = infer_chunk(session, x.subspan(start, count), guide);
        const size_t blend = start ? overlap : 0;
        for (size_t i = 0; i < blend; ++i) {
            const float w = float(i) / float(overlap - 1);
            harmonic[start+i] = (1.f - w) * harmonic[start+i] + w * part[i];
        }
        std::copy(part.begin() + blend, part.end(), harmonic.begin() + start + blend);
        if (start + count == x.size()) break;
    }
    return harmonic;
}
} // namespace

Separation separate_aerosep(const std::filesystem::path& model, std::span<const float> audio,
                            int rate, std::span<const float> f0, PitchGrid grid) {
    if (audio.empty() || (rate != 16000 && rate != 24000 && rate != 44100 && rate != 48000))
        throw std::runtime_error("Expected mono 16, 24, 44.1 or 48 kHz AeroSep input");
    for (float x : audio)
        if (!std::isfinite(x)) throw std::runtime_error("Non-finite AeroSep input");
    for (float v : f0)
        if (!std::isfinite(v) || v < 0) throw std::runtime_error("Invalid AeroSep F0");
    const auto x = resample_audio(audio, rate, 48000);
    const auto frames = 1 + x.size() / hop;
    if (grid == PitchGrid::astraf0_16k) {
        // The independently rounded-up 16 kHz length can add exactly one
        // endpoint. Keep common frame times unchanged, including UVs.
        const auto n16 = (audio.size() * 16000 + rate - 1) / rate;
        if (f0.size() != 1 + n16 / 160 || f0.size() < frames || f0.size() > frames + 1)
            throw std::runtime_error("AstraF0 frame count does not match this recording");
        f0 = f0.first(frames);
    } else if (!f0.empty() && f0.size() != frames) {
        throw std::runtime_error("AeroSep requires one F0 per 48 kHz STFT frame");
    }
    auto harmonic = resample_audio(infer(model, x, f0), 48000, rate);
    if (harmonic.size() < audio.size()) throw std::runtime_error("Short AeroSep reconstruction");
    harmonic.resize(audio.size());
    std::vector<float> noise(audio.size());
    for (size_t i = 0; i < audio.size(); ++i) {
        noise[i] = audio[i] - harmonic[i];
        if (!std::isfinite(noise[i])) throw std::runtime_error("Invalid AeroSep residual");
    }
    return {std::move(harmonic), std::move(noise)};
}
} // namespace gas
