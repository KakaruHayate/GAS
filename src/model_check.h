// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace gas {

struct ModelCheckItem {
    std::string name;
    bool ok = false;
    std::string detail;
};

// Existence/format/load checks for the model bundle used by the native M1.2
// commands. AstraF0 is optional for the user-F0 production path and is included
// only when check_astraf0 is true. This is an integrity smoke check, not a
// checksum/provenance audit.
std::vector<ModelCheckItem> check_models(const std::filesystem::path& models_dir,
                                         const std::filesystem::path& dit,
                                         const std::filesystem::path& pcnsf,
                                         const std::filesystem::path& astraf0,
                                         const std::filesystem::path& tifa,
                                         bool check_astraf0 = true);

bool models_ok(const std::vector<ModelCheckItem>& checks);

} // namespace gas
