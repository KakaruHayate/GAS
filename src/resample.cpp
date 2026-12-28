// SPDX-License-Identifier: MPL-2.0
#include "resample.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <stdexcept>

namespace gas {
namespace {
double bessel_i0(double x) {
    double sum = 1.0, term = 1.0;
    const double half = x * 0.5;
    for (int k = 1; k < 64; ++k) {
        term *= (half / k) * (half / k);
        sum += term;
        if (term < 1e-16 * sum) break;
    }
    return sum;
}
double sinc(double x) {
    if (std::fabs(x) < 1e-12) return 1.0;
    constexpr double pi = 3.141592653589793238462643383279502884;
    return std::sin(pi * x) / (pi * x);
}
int64_t floor_div(int64_t a, int64_t b) {
    int64_t q = a / b, r = a % b;
    if (r < 0) --q;
    return q;
}
int64_t ceil_div(int64_t a, int64_t b) { return -floor_div(-a, b); }
} // namespace

// Rational polyphase windowed-sinc resampler matching the legacy offline
// scipy.signal.resample_poly defaults used by the M1.2 prototype:
// Kaiser beta=5, 10*max(up,down) half-width, float32 coefficients scaled by up,
// zero-extension at the edges. Keeping this numerical definition explicit is
// what lets the native output be checked against the existing 24k draft oracle.
std::vector<float> resample_audio(std::span<const float> input, int input_rate, int output_rate) {
    if (input_rate <= 0 || output_rate <= 0) throw std::invalid_argument("Resample rates must be positive");
    for (float x : input)
        if (!std::isfinite(x)) throw std::invalid_argument("Non-finite resample input");
    if (input.empty()) return {};
    if (input_rate == output_rate) return {input.begin(), input.end()};
    const int g = std::gcd(input_rate, output_rate);
    const int up = output_rate / g, down = input_rate / g;
    const int max_rate = std::max(up, down);
    const int half_len = 10 * max_rate;
    const int taps = 2 * half_len + 1;
    const double fc = 1.0 / double(max_rate);
    // scipy.signal.firwin(taps, 1/max_rate, window=('kaiser',5)), float32, *up
    const double beta = 5.0, i0_beta = bessel_i0(beta);
    std::vector<double> window(static_cast<size_t>(taps));
    std::vector<double> coeff_d(static_cast<size_t>(taps));
    double sum = 0.0;
    for (int i = 0; i < taps; ++i) {
        const double d = double(i - half_len);
        const double x = 2.0 * double(i) / double(taps - 1) - 1.0;
        window[size_t(i)] = bessel_i0(beta * std::sqrt(std::max(0.0, 1.0 - x * x))) / i0_beta;
        coeff_d[size_t(i)] = fc * sinc(fc * d) * window[size_t(i)];
        sum += coeff_d[size_t(i)];
    }
    std::vector<float> h(static_cast<size_t>(taps));
    for (int i = 0; i < taps; ++i) h[size_t(i)] = float(coeff_d[size_t(i)] / sum * double(up));
    const int pre_pad = down - half_len % down;
    const int remove = (half_len + pre_pad) / down;
    const uint64_t n_in = input.size();
    const uint64_t n_out64 = (n_in * uint64_t(up) + uint64_t(down) - 1) / uint64_t(down);
    if (n_out64 > size_t(-1)) throw std::runtime_error("Resampled length overflow");
    const size_t n_out = size_t(n_out64);
    int post_pad = 0;
    for (;;) {
        const uint64_t len = uint64_t(taps + pre_pad + post_pad);
        const uint64_t raw = ((len - 1) + (n_in - 1) * uint64_t(up)) / uint64_t(down) + 1;
        if (raw >= n_out64 + uint64_t(remove)) break;
        ++post_pad;
    }
    const int64_t last_h = taps + pre_pad + post_pad - 1;
    std::vector<float> out(n_out, 0.f);
    for (size_t j = 0; j < n_out; ++j) {
        // The 44.1/48 kHz phase index exceeds Windows' 32-bit long after ~5 min.
        const int64_t base = (int64_t(j) + remove) * down;
        const auto lo = std::max<int64_t>(0, ceil_div(base - last_h, up));
        const auto hi = std::min<int64_t>(int64_t(n_in) - 1, floor_div(base - pre_pad, up));
        double acc = 0.0;
        for (int64_t i = lo; i <= hi; ++i) {
            const int64_t k = base - up * i - pre_pad;
            if (k < 0 || k >= taps) continue;
            acc += double(input[size_t(i)]) * double(h[size_t(k)]);
        }
        out[j] = float(acc);
    }
    return out;
}

} // namespace gas
