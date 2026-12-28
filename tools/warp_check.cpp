// SPDX-License-Identifier: MPL-2.0
// Small native harness for the pure C/V anchor planner. It is a development
// check, not the public GAS CLI.
#include "warp.h"

#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    try {
        if (argc != 6) {
            std::cerr << "usage: gas_warp_check GROUPS.tsv SOURCE_SECONDS TARGET_SECONDS ALPHA OUT.json\n";
            return 2;
        }
        const std::string groups_path = argv[1];
        const double source_total = std::stod(argv[2]);
        const double target_total = std::stod(argv[3]);
        const double alpha = std::stod(argv[4]);
        const std::string out_path = argv[5];
        std::ifstream in(groups_path);
        if (!in) throw std::runtime_error("Cannot read groups TSV");
        std::vector<gas::WarpGroup> groups;
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream fields(line);
            gas::WarpGroup group;
            if (!(fields >> group.consonant >> group.vowel >> group.beat))
                throw std::runtime_error("Expected C V B on each groups line");
            std::getline(fields, group.phones);
            const size_t first = group.phones.find_first_not_of(" \t");
            group.phones = first == std::string::npos ? std::string{} : group.phones.substr(first);
            groups.push_back(group);
        }
        const auto plan = gas::plan_local_warp(groups, source_total, target_total, alpha);
        std::ofstream out(out_path);
        if (!out) throw std::runtime_error("Cannot write plan JSON");
        out << std::setprecision(17);
        out << "{\n  \"D\": [";
        for (size_t i = 0; i < plan.output.size(); ++i) out << (i ? ", " : "") << plan.output[i];
        out << "],\n  \"S\": [";
        for (size_t i = 0; i < plan.source.size(); ++i) out << (i ? ", " : "") << plan.source[i];
        out << "],\n  \"monotone_D\": " << (gas::monotone(plan.output) ? "true" : "false")
            << ",\n  \"monotone_S\": " << (gas::monotone(plan.source) ? "true" : "false")
            << ",\n  \"warnings\": [";
        for (size_t i = 0; i < plan.warnings.size(); ++i)
            out << (i ? ", " : "") << '"' << plan.warnings[i] << '"';
        out << "],\n  \"rows\": [\n";
        for (size_t i = 0; i < plan.rows.size(); ++i) {
            const auto& row = plan.rows[i];
            out << "    {\"group\": " << i + 1 << ", \"C\": " << row.consonant << ", \"V\": " << row.vowel
                << ", \"beat\": " << row.beat << ", \"source_consonant\": " << row.source_consonant
                << ", \"target_consonant\": " << row.target_consonant << ", \"Cf\": " << row.output_consonant
                << ", \"consonant_anchor\": " << (row.consonant_anchor ? "true" : "false")
                << ", \"vowel_anchor\": " << (row.vowel_anchor ? "true" : "false")
                << ", \"repeat_risk\": " << (row.repeat_risk ? "true" : "false")
                << ", \"skipped\": " << (row.skipped ? "true" : "false") << "}"
                << (i + 1 == plan.rows.size() ? "\n" : ",\n");
        }
        out << "  ]\n}\n";
        out.close();
        for (double t : {0.0, 0.98, 1.18, 2.76, 4.06, 5.52})
            std::cout << "W(" << t << ")=" << gas::map_time(plan, t) << '\n';
        std::cout << "D_anchors=" << plan.output.size() << " S_anchors=" << plan.source.size()
                  << " monotone=" << gas::monotone(plan.output) << "/" << gas::monotone(plan.source)
                  << " warnings=" << plan.warnings.size() << '\n';
        for (const auto& warning : plan.warnings) std::cout << "warning: " << warning << '\n';
        return gas::monotone(plan.output) && gas::monotone(plan.source) ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "gas_warp_check: " << e.what() << '\n';
        return 1;
    }
}
