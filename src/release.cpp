// SPDX-License-Identifier: MPL-2.0
#include "release.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace gas {
namespace {
constexpr size_t hop = 441, window = 2 * hop;

struct Frame {
    double power;
    double periodicity;
};

// Normalized, mean-removed autocorrelation, 100..668 Hz. This is a
// conservative cut detector for known release recordings, not a pitch track.
Frame measure(std::span<const float> samples) {
    const double mean = std::accumulate(samples.begin(), samples.end(), 0.) / window;
    std::array<double, window> x;
    double energy = 0;
    for (size_t i = 0; i < window; ++i) {
        x[i] = samples[i] - mean;
        energy += x[i] * x[i];
    }
    double best = 0, left = energy, right = energy;
    for (size_t lag = 1; lag <= hop; ++lag) {
        left -= x[window - lag] * x[window - lag];
        right -= x[lag - 1] * x[lag - 1];
        if (lag < 66 || left <= 0 || right <= 0) continue;
        double dot = 0;
        for (size_t i = lag; i < window; ++i) dot += x[i] * x[i - lag];
        best = std::max(best, dot / std::sqrt(left * right));
    }
    return {energy / window, best};
}
} // namespace

// A closure or RL can decay straight to silence without H-like aspiration.
// Require a pitched lead-in and a nonperiodic suffix. Never copy the vowel
// into the user's output pitch lane.
size_t ending_start(std::span<const float> clip, double oto_preutter_ms) {
    if (!(oto_preutter_ms > 0 && oto_preutter_ms * 44.1 < clip.size()))
        throw std::runtime_error("Invalid ending preutterance");
    const auto marker = size_t(std::llround(oto_preutter_ms * 44.1));
    if (marker < window || marker >= clip.size() || clip.size() - marker > 2 * 44100)
        throw std::runtime_error("Invalid ending marker");
    auto pitched = [](const Frame& f) { return f.power > 6.31e-6 && f.periodicity > .88; };
    size_t total = 0, voiced = 0;
    for (size_t end = marker; end >= window; end -= hop) {
        ++total;
        voiced += pitched(measure(clip.subspan(end-window,window)));
    }
    if (voiced * 2 < total) throw std::runtime_error("Missing voiced ending lead-in");
    size_t cut = marker;
    for (size_t at = marker; at + window <= clip.size(); at += hop)
        if (pitched(measure(clip.subspan(at,window)))) cut = at + window;
    if (cut > marker + 16 * hop || cut + window > clip.size())
        throw std::runtime_error("No reliable unpitched ending");
    return cut;
}

size_t release_start(std::span<const float> clip, double oto_preutter_ms) {
    const double pre = oto_preutter_ms * 44100 / 1000;
    if (!(pre > 0 && pre < double(clip.size())))
        throw std::runtime_error("Invalid OTO preutterance for release");
    const auto marker = size_t(std::llround(pre));
    if (clip.size() - marker > 2 * 44100)
        throw std::runtime_error("Unexpectedly long release recording");
    // The raw OTO marker is a lower bound. Even after it there can be
    // tens of ms of the preceding vowel. Require consecutive noisy windows
    // above the background floor and reject a later sustained voiced attack.
    size_t cut = 0;
    bool noisy = false, voiced = false;
    for (size_t at = marker; at + window <= clip.size(); at += hop) {
        const auto f = measure(clip.subspan(at, window));
        if (!cut) {
            if (at > marker + 16 * hop) break;
            const bool candidate = f.power > 4.e-8 && f.periodicity < 0.60;
            if (candidate && noisy) cut = at - hop;
            noisy = candidate;
        } else {
            const bool pitched = f.power > 6.31e-6 && f.periodicity > 0.88;
            if (pitched && voiced) throw std::runtime_error("Voiced audio after release cut");
            voiced = pitched;
        }
    }
    if (!cut) throw std::runtime_error("No reliable unvoiced release after OTO preutterance");
    return cut;
}

std::vector<float> fit_release(std::span<const float> noise, size_t samples, bool adjustable) {
    if (!adjustable || samples == noise.size()) {
        // HL keeps the recorded speed. Never play beyond the host layout.
        const auto used = noise.first(std::min(samples, noise.size()));
        return {used.begin(), used.end()};
    }
    // Fit only the noise of H. Overlap-add 20 ms grains, with the first
    // and last grain aligned to both ends. No pitch resampling or loop.
    if (samples < window + hop || noise.size() < window + hop ||
        samples * 4 < noise.size() || samples > 3 * noise.size())
        throw std::runtime_error("Short release outside supported duration ratio");
    const size_t steps = (samples - window) / hop;
    std::vector<float> result(samples);
    size_t previous_end = 0;
    for (size_t i = 0; i <= steps; ++i) {
        const size_t src = (noise.size() - window) * i / steps;
        const size_t dst = (samples - window) * i / steps;
        const size_t overlap = previous_end - dst;
        for (size_t j = 0; j < window; ++j) {
            const double weight = j < overlap ? double(j) / double(overlap) : 1.;
            result[dst + j] = float((1. - weight) * result[dst + j] + weight * noise[src + j]);
        }
        previous_end = dst + window;
    }
    return result;
}
} // namespace gas
