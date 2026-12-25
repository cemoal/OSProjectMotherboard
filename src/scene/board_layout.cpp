#include "scene/board_layout.hpp"

#include <algorithm>
#include <cmath>
#include <map>

namespace mb {

CpuLayout build_cpu_layout(const CpuState& cpu) {
    CpuLayout out;
    out.threads.resize(cpu.cores.size());

    // Threads of the same physical core share a tile
    std::map<int, std::vector<size_t>> by_core;
    for (size_t i = 0; i < cpu.cores.size(); ++i) {
        const CpuCoreMetrics& c = cpu.cores[i];
        by_core[cpu.topology_known && c.core >= 0 ? c.core : static_cast<int>(i)].push_back(i);
    }
    std::vector<std::pair<int, std::vector<size_t>>> cores(by_core.begin(), by_core.end());
    auto order = [&](const std::pair<int, std::vector<size_t>>& e) {
        const CpuCoreMetrics& c = cpu.cores[e.second.front()];
        return std::pair<int, int>(c.l3 < 0 ? 1 << 20 : c.l3, static_cast<int>(c.kind));
    };
    std::stable_sort(cores.begin(), cores.end(), [&](const auto& a, const auto& b) { return order(a) < order(b); });

    const int n = std::max<int>(1, static_cast<int>(cores.size()));
    const int cols = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(n))));
    const int rows = (n + cols - 1) / cols;
    const float w = 1.48f / static_cast<float>(cols), d = 1.50f / static_cast<float>(rows);
    for (size_t k = 0; k < cores.size(); ++k) {
        const auto& threads = cores[k].second;
        const CpuCoreMetrics& first = cpu.cores[threads.front()];
        const CpuTile tile{cores[k].first, first.l3, first.kind,
                           -2.56f + (static_cast<float>(static_cast<int>(k) % cols) + 0.5f) * w,
                           -2.56f + (static_cast<float>(static_cast<int>(k) / cols) + 0.5f) * d, w, d};
        out.tiles.push_back(tile);
        const float part = w * 0.72f / static_cast<float>(threads.size());
        for (size_t t = 0; t < threads.size(); ++t) {
            out.threads[threads[t]] = {tile.x - w * 0.36f + part * (static_cast<float>(t) + 0.5f), tile.z - d * 0.06f,
                                       threads.size() > 1 ? part * 0.92f : part, d * 0.58f};
        }
    }

    std::vector<uint32_t> domains = cpu.l3_domains;
    if (domains.empty() && cpu.l3_cache_kb > 0) domains.push_back(cpu.l3_cache_kb);
    const float pitch = 1.22f / static_cast<float>(std::max<size_t>(1, domains.size()));
    for (size_t i = 0; i < domains.size(); ++i) {
        out.l3.push_back({static_cast<int>(i), domains[i], -2.53f + (static_cast<float>(i) + 0.5f) * pitch,
                          domains.size() > 1 ? pitch * 0.90f : pitch});
    }
    return out;
}

std::vector<DriveSpot> build_drive_spots(const SsdState& ssd) {
    static constexpr Vector3 kM2[4] = {
        {-1.2f, 0.26f, 0.55f}, // Above the graphics card
        {-1.2f, 0.26f, 3.65f}, // Below it
        { 3.3f, 0.26f, 0.55f},
        { 3.3f, 0.26f, 3.95f},
    };
    static constexpr Vector3 kBay[3] = {{4.0f, 0.10f, 6.05f}, {0.8f, 0.10f, 6.05f}, {-2.4f, 0.10f, 6.05f}};
    std::vector<DriveSpot> out;
    size_t m2 = 0, bay = 0;
    for (size_t i = 0; i < ssd.drives.size(); ++i) {
        if (ssd.drives[i].kind == DiskKind::Nvme) {
            if (m2 < 4) out.push_back({static_cast<int>(i), true, kM2[m2++]});
        } else if (bay < 3) {
            out.push_back({static_cast<int>(i), false, kBay[bay++]});
        }
    }
    return out;
}

} // namespace mb
