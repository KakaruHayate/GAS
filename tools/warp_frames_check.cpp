// SPDX-License-Identifier: MPL-2.0
// Development check for continuous frame-feature transport through W.
#include "warp.h"

#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>

int main(int argc, char** argv) {
    try {
        if (argc != 12) {
            std::cerr << "usage: gas_warp_frames_check GROUPS.tsv SOURCE_SECONDS TARGET_SECONDS ALPHA "
                         "SRC.f32 CHANNELS SRC_FRAMES SRC_RATE OUT_FRAMES OUT_RATE OUT.f32\n";
            return 2;
        }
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
        const auto plan = gas::plan_local_warp(groups, std::stod(argv[2]), std::stod(argv[3]), std::stod(argv[4]));
        const size_t channels = std::stoull(argv[6]), src_frames = std::stoull(argv[7]);
        const size_t out_frames = std::stoull(argv[9]);
        std::ifstream src(argv[5], std::ios::binary);
        if (!src) throw std::runtime_error("Cannot read source features");
        std::vector<float> values(channels * src_frames);
        src.read(reinterpret_cast<char*>(values.data()), std::streamsize(values.size() * sizeof(float)));
        if (!src || src.peek() != std::char_traits<char>::eof()) throw std::runtime_error("Bad source feature size");
        const auto out = gas::warp_frames_linear(values, channels, src_frames, std::stod(argv[8]), plan,
                                                 out_frames, std::stod(argv[10]));
        std::ofstream dst(argv[11], std::ios::binary);
        dst.write(reinterpret_cast<const char*>(out.data()), std::streamsize(out.size() * sizeof(float)));
        if (!dst) throw std::runtime_error("Cannot write output features");
        float lo = out.front(), hi = out.front();
        double sum = 0.0;
        bool finite = true;
        for (float x : out) {
            lo = std::min(lo, x); hi = std::max(hi, x); sum += x; finite &= std::isfinite(x);
        }
        std::cout << "in_frames=" << src_frames << " channels=" << channels << " out_frames=" << out_frames
                  << " out_values=" << out.size() << " finite=" << finite << " min=" << lo << " max=" << hi
                  << " mean=" << sum / out.size() << '\n';
        return finite ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "gas_warp_frames_check: " << e.what() << '\n';
        return 1;
    }
}
