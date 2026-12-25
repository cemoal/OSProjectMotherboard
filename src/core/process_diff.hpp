#pragma once

#include <cstdint>
#include <vector>

namespace mb {

struct ProcessDiff {
    std::vector<uint32_t> closed, opened; // PIDs
};

// Compares two process lists that are maps from PID to an entry. A PID can be reused, so it only stands
// for the same process while same(before, now) holds; otherwise the old one closed and a new one opened.
template <class Map, class Same> ProcessDiff diff_processes(const Map& before, const Map& now, Same same) {
    ProcessDiff d;
    for (const auto& [pid, p] : before) {
        const auto it = now.find(pid);
        if (it == now.end() || !same(p, it->second)) d.closed.push_back(pid);
    }
    for (const auto& [pid, p] : now) {
        const auto it = before.find(pid);
        if (it == before.end() || !same(it->second, p)) d.opened.push_back(pid);
    }
    return d;
}

} // namespace mb
