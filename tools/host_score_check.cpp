// SPDX-License-Identifier: MPL-2.0
// Development harness for the host-request -> Score plan boundary.
#include "host_request.h"
#include "host_score.h"

#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
    try {
        if (argc != 5) {
            std::cerr << "usage: gas_host_score_check REQUEST.json SEGMENTS FRAMES PITCH_POINTS\n";
            return 2;
        }
        const auto plan = gas::build_host_score_plan(gas::read_host_request(argv[1]));
        const auto segments = std::stoull(argv[2]);
        const auto frames = std::stoull(argv[3]);
        const auto pitch_points = std::stoull(argv[4]);
        if (plan.segments.size() != segments || plan.target_frames != frames ||
            plan.pitches_by_tick.size() != pitch_points ||
            plan.dynamics_by_tick.size() != pitch_points)
            throw std::runtime_error("host Score plan fixture dimensions do not match");
        if (plan.segments.empty() || plan.segments.front().start_frame != 0 ||
            plan.segments.back().end_frame != plan.target_frames)
            throw std::runtime_error("host Score plan does not cover the target frame axis");
        for (size_t i = 1; i < plan.segments.size(); ++i) {
            if (plan.segments[i].start_frame < plan.segments[i - 1].end_frame)
                throw std::runtime_error("host Score plan segments overlap");
        }
        std::cout << "host_score_check=PASS segments=" << plan.segments.size()
                  << " target_frames=" << plan.target_frames
                  << " pitch_points=" << plan.pitches_by_tick.size()
                  << " dynamics_points=" << plan.dynamics_by_tick.size() << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "gas_host_score_check: " << e.what() << '\n';
        return 1;
    }
}
