// SPDX-License-Identifier: MPL-2.0
// Development check for source-domain F0/UV transport and final-axis direct F0.
#include "warp.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace {
void write_f32(const std::string& path, const std::vector<float>& values) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(values.data()), std::streamsize(values.size() * sizeof(float)));
    if (!out) throw std::runtime_error("Cannot write " + path);
}
void write_u8(const std::string& path, const std::vector<unsigned char>& values) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(values.data()), std::streamsize(values.size()));
    if (!out) throw std::runtime_error("Cannot write " + path);
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 5) {
            std::cerr << "usage: gas_warp_f0_check GROUPS.tsv SOURCE_SECONDS TARGET_SECONDS OUTDIR\n";
            return 2;
        }
        const std::string dir = argv[4];
        const double source_total = std::stod(argv[2]), target_total = std::stod(argv[3]);
        std::ifstream in(argv[1]);
        std::vector<gas::WarpGroup> groups;
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream fields(line);
            gas::WarpGroup group;
            if (!(fields >> group.consonant >> group.vowel >> group.beat))
                throw std::runtime_error("Expected C V B");
            std::getline(fields, group.phones);
            const size_t first = group.phones.find_first_not_of(" \t");
            group.phones = first == std::string::npos ? std::string{} : group.phones.substr(first);
            groups.push_back(group);
        }
        const auto plan = gas::plan_local_warp(groups, source_total, target_total, 1.0);
        constexpr double source_rate = 50.0, out_rate = 44100.0 / 512.0;
        const size_t out_frames = size_t(std::ceil(target_total * 44100.0 / 512.0));
        const size_t source_frames = size_t(std::llround(source_total * source_rate));
        std::vector<float> source(source_frames, 0.f);
        std::vector<unsigned char> uv(source_frames, 1);
        for (size_t k = 0; k < source_frames; ++k) {
            const double t = double(k) / source_rate;
            if (k >= 115 && k < 120) {
                uv[k] = 0; // deliberate source-domain UV gap
                continue;
            }
            source[k] = float(220.0 + 30.0 * t + 12.0 * std::sin(2.0 * std::numbers::pi * 5.0 * t));
        }
        const auto legacy = gas::warp_f0_legacy_linear(source, source_rate, plan, out_frames, out_rate);
        const auto safe = gas::warp_f0_uv_safe(source, uv, source_rate, plan, out_frames, out_rate);
        write_f32(dir + "/legacy_f0.f32", legacy);
        write_f32(dir + "/safe_f0.f32", safe.hz);
        write_u8(dir + "/safe_uv.u8", safe.voiced);

        constexpr double final_rate = 100.0;
        const size_t final_frames = size_t(std::llround(target_total * final_rate)) + 1;
        std::vector<float> final_hz(final_frames, 0.f);
        std::vector<unsigned char> final_uv(final_frames, 1);
        for (size_t k = 0; k < final_frames; ++k) {
            const double t = double(k) / final_rate;
            final_hz[k] = float(220.0 + 40.0 * (t - 2.5)
                                + 18.0 * std::sin(2.0 * std::numbers::pi * 6.0 * t)
                                      * std::exp(-std::pow((t - 3.0) / 1.0, 2.0)));
        }
        const auto final_out = gas::sample_final_f0(final_hz, final_uv, final_rate, out_frames, out_rate);
        write_f32(dir + "/final_f0.f32", final_out.hz);
        write_u8(dir + "/final_uv.u8", final_out.voiced);
        std::ofstream meta(dir + "/meta.txt");
        meta << "out_frames " << out_frames << "\nout_rate " << out_rate << "\nsource_frames " << source_frames
             << "\nsource_rate " << source_rate << "\nsource_uv_gap_frames 115 120\n"
             << "final_frames " << final_frames << "\nfinal_rate " << final_rate << "\n";
        std::cout << "out_frames=" << out_frames << " source_frames=" << source_frames
                  << " legacy_nonzero=" << std::count_if(legacy.begin(), legacy.end(), [](float x) { return x > 0; })
                  << " safe_voiced=" << std::count(safe.voiced.begin(), safe.voiced.end(), 1)
                  << " final_voiced=" << std::count(final_out.voiced.begin(), final_out.voiced.end(), 1) << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "gas_warp_f0_check: " << e.what() << '\n';
        return 1;
    }
}
