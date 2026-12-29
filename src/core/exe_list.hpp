#pragma once

#include "core/types.hpp"

#include <string>
#include <vector>

namespace mb {

// A row may stand for several processes of one exe: "chrome.exe (12x)"
bool is_merged_row(const std::string& name);
std::string plain_exe_name(const std::string& name); // Without that suffix

// All running processes with one name
struct ExeGroup {
    std::string name;
    int count = 0;
    uint64_t rss_mb = 0;     // Sum of what belongs to each alone, where the system tells; else shared pages count more than once
    bool of_windows = false; // Its name is one of Windows' own services and helpers
};
// Largest first, Windows' own ones after all others
std::vector<ExeGroup> group_exes(const RamState& ram);

} // namespace mb
