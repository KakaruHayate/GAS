// SPDX-License-Identifier: MPL-2.0
#include "verified_prediction.h"
#include <limits>

int main() {
    using gas::verified_prediction;
    int calls = 0;
    auto stable = verified_prediction("stable", 2, [&](auto& v) { ++calls; v[0] = 1; });
    if (calls != 2 || stable[0] != 1) return 1;
    calls = 0;
    auto recovered = verified_prediction("transient", 2, [&](auto& v) {
        v[1] = ++calls == 1 ? std::nextafter(1.f, 2.f) : 1.f;
    });
    if (calls != 3 || recovered[1] != 1) return 2;
    calls = 0;
    auto signed_zero = verified_prediction("bitwise", 1, [&](auto& v) {
        v[0] = ++calls == 2 ? 0.f : -0.f;
    });
    if (calls != 3 || !std::signbit(signed_zero[0])) return 3;
    calls = 0;
    try {
        verified_prediction("unstable", 1, [&](auto& v) { v[0] = float(++calls); });
        return 4;
    } catch (const std::runtime_error&) {
        if (calls != 8) return 5;
    }
    try {
        verified_prediction("nonfinite", 1, [](auto& v) { v[0] = std::numeric_limits<float>::infinity(); });
        return 6;
    } catch (const std::runtime_error&) {}
    std::puts("prediction_check=PASS");
}
