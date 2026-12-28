// SPDX-License-Identifier: MPL-2.0
#include "fine_mel.h"
#include "reflect.h"

#include <pocketfft_hdronly.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <stdexcept>

namespace gas {
namespace {
constexpr int kMels = 128;
constexpr double kPi = 3.141592653589793238462643383279502884;

template<int kRate, int kNfft>
void init_filters(std::vector<float>& basis_, std::vector<float>& window_, double fmin, double fmax) {
    constexpr int kSpectrum = kNfft / 2 + 1;
    basis_.resize(size_t(kMels) * kSpectrum);
    window_.resize(kNfft);
    for (int i = 0; i < kNfft; ++i)
        window_[i] = float(0.5 - 0.5 * std::cos(2.0 * kPi * double(i) / double(kNfft)));
    // Slaney-normalized filterbank identical to the legacy pure-NumPy frontend.
    constexpr double f_sp = 200.0 / 3.0, min_log_hz = 1000.0;
    constexpr double min_log_mel = min_log_hz / f_sp;
    const double logstep = std::log(6.4) / 27.0;
    const double min_mel = fmin / f_sp; // fmin < 1000
    const double max_mel = min_log_mel + std::log(fmax / min_log_hz) / logstep;
    std::vector<double> mel_f(kMels + 2);
    for (int i = 0; i < kMels + 2; ++i) {
        const double mel = min_mel + (max_mel - min_mel) * double(i) / double(kMels + 1);
        mel_f[i] = mel >= min_log_mel ? min_log_hz * std::exp(logstep * (mel - min_log_mel))
                                     : f_sp * mel;
    }
    for (int m = 0; m < kMels; ++m) {
        const double lower_d = mel_f[m + 1] - mel_f[m];
        const double upper_d = mel_f[m + 2] - mel_f[m + 1];
        const double enorm = 2.0 / (mel_f[m + 2] - mel_f[m]);
        for (int k = 0; k < kSpectrum; ++k) {
            const double f = double(k) * kRate / double(kNfft);
            const double lower = (f - mel_f[m]) / lower_d;
            const double upper = (mel_f[m + 2] - f) / upper_d;
            const double w = std::max(0.0, std::min(lower, upper));
            basis_[size_t(m) * kSpectrum + k] = float(w) * float(enorm);
        }
    }
}

template<int kNfft, int kHop, int pad>
std::vector<float> analyze(std::span<const float> audio, const std::vector<float>& basis_,
                           const std::vector<float>& window_, float epsilon, float floor) {
    constexpr int kSpectrum = kNfft / 2 + 1;
    if (audio.empty() || (2 * pad < kNfft && audio.size() <= pad))
        throw std::runtime_error("Audio too short for reflective Mel padding");
    for (float value : audio)
        if (!std::isfinite(value)) throw std::runtime_error("Non-finite Mel input");
    const size_t frames = (audio.size() + 2 * pad - kNfft) / kHop + 1;
    std::vector<float> padded(audio.size() + 2 * pad);
    for (size_t i = 0; i < padded.size(); ++i) {
        const auto pos = i >= pad && i - pad < audio.size()
            ? i - pad : reflect_index(int64_t(i) - pad, audio.size());
        padded[i] = audio[pos];
    }
    std::vector<float> windowed(frames * kNfft);
    for (size_t t = 0; t < frames; ++t)
        for (int j = 0; j < kNfft; ++j)
            windowed[t * kNfft + j] = padded[t * kHop + j] * window_[j];
    using Complex = std::complex<float>;
    std::vector<Complex> freq(frames * kSpectrum);
    pocketfft::r2c({kNfft, frames}, {sizeof(float), sizeof(float) * kNfft},
                   {sizeof(Complex), sizeof(Complex) * kSpectrum}, pocketfft::shape_t{0},
                   pocketfft::FORWARD, windowed.data(), freq.data(), 1.f);
    std::vector<float> out(frames * kMels);
    std::vector<float> magnitude(kSpectrum);
    for (size_t t = 0; t < frames; ++t) {
        for (int k = 0; k < kSpectrum; ++k)
            magnitude[k] = std::sqrt(std::norm(freq[t * kSpectrum + k]) + epsilon);
        for (int m = 0; m < kMels; ++m) {
            double sum = 0.0;
            const float* basis = basis_.data() + size_t(m) * kSpectrum;
            for (int k = 0; k < kSpectrum; ++k) sum += double(magnitude[k]) * double(basis[k]);
            out[t * kMels + m] = std::log(std::max(float(sum), floor));
        }
    }
    return out;
}

} // namespace

FineMel::FineMel() {
    init_filters<44100, 2048>(basis_, window_, 40., 16000.);
}

size_t FineMel::frame_count(size_t samples) const {
    return samples / 128;
}

std::vector<float> FineMel::log_mel(std::span<const float> audio44) const {
    return analyze<2048, 128, 960>(audio44, basis_, window_, 0.f, 1.e-9f);
}

std::vector<float> astraf0_log_mel(std::span<const float> audio16) {
    std::vector<float> basis, window;
    init_filters<16000, 1024>(basis, window, 20., 8000.);
    return analyze<1024, 160, 512>(audio16, basis, window, 1.e-6f, 1.e-5f);
}

} // namespace gas
