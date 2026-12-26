#include "scene/board_layout.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace mb {

CpuLayout build_cpu_layout(const CpuState& cpu, int socket) {
    CpuLayout out;
    out.threads.resize(cpu.cores.size());

    // Threads of the same physical core share a tile
    std::map<int, std::vector<size_t>> by_core;
    for (size_t i = 0; i < cpu.cores.size(); ++i) {
        const CpuCoreMetrics& c = cpu.cores[i];
        if (c.socket != socket) continue;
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
    std::vector<int> number;
    if (cpu.sockets > 1) { // Only the caches of this processor
        std::set<int> own;
        for (const CpuCoreMetrics& c : cpu.cores) {
            if (c.socket == socket && c.l3 >= 0 && static_cast<size_t>(c.l3) < cpu.l3_domains.size()) own.insert(c.l3);
        }
        number.assign(own.begin(), own.end());
        domains.clear();
        for (int d : number) domains.push_back(cpu.l3_domains[static_cast<size_t>(d)]);
    }
    const uint32_t total = cpu.l3_cache_kb / static_cast<uint32_t>(std::max(1, cpu.sockets));
    if (domains.empty() && total > 0) domains.push_back(total);
    const float pitch = 1.22f / static_cast<float>(std::max<size_t>(1, domains.size()));
    for (size_t i = 0; i < domains.size(); ++i) {
        out.l3.push_back({i < number.size() ? number[i] : static_cast<int>(i), domains[i], -2.53f + (static_cast<float>(i) + 0.5f) * pitch,
                          domains.size() > 1 ? pitch * 0.90f : pitch});
    }
    return out;
}

int BoardPlan::slot_of(int gpu) const {
    const auto it = std::find(cards.begin(), cards.end(), gpu);
    return it == cards.end() ? -1 : static_cast<int>(it - cards.begin());
}

static bool in_laptop_bay(const SsdDriveInfo& d) { return d.kind != DiskKind::Nvme && d.kind != DiskKind::Usb; }

BoardPlan build_board_plan(const SystemSnapshot& snap) {
    BoardPlan plan;
    plan.laptop = snap.form == BoardForm::Laptop;
    if (plan.laptop) {
        for (const SsdDriveInfo& d : snap.ssd.drives) plan.bays += in_laptop_bay(d) && plan.bays < BoardPlan::kMaxLaptopBays ? 1 : 0;
    }
    plan.sockets = std::clamp(snap.cpu.sockets, 1, BoardPlan::kMaxSockets);
    for (size_t i = 0; i < snap.gpus.size(); ++i) {
        if (snap.gpus[i].kind != GpuKind::Discrete) continue;
        if (plan.cards.size() < static_cast<size_t>(BoardPlan::kMaxCards)) {
            plan.cards.push_back(static_cast<int>(i));
            continue;
        }
        ++plan.hidden_cards;
        if (static_cast<int>(i) == snap.gpu_index) plan.cards.back() = static_cast<int>(i); // The chosen card is always there
    }
    return plan;
}

std::vector<DimmPlace> build_dimm_places(const RamState& ram, int drawn_sockets, bool laptop) {
    std::vector<int> count(static_cast<size_t>(std::max(1, drawn_sockets)), 0), next = count;
    auto drawn = [&](const RamSlotInfo& s) { return s.socket >= 0 && s.socket < static_cast<int>(count.size()); };
    for (const RamSlotInfo& s : ram.slots) {
        if (drawn(s)) ++count[static_cast<size_t>(s.socket)];
    }
    std::vector<DimmPlace> out;
    if (laptop) { // Soldered chips and flat modules can be on one board
        const auto modules = std::count_if(ram.slots.begin(), ram.slots.end(), [](const RamSlotInfo& s) { return !s.soldered; });
        const float chips = std::min(0.56f, 2.24f / static_cast<float>(std::max<size_t>(1, ram.slots.size() - static_cast<size_t>(modules))));
        const float space = 5.35f - (modules < static_cast<std::ptrdiff_t>(ram.slots.size()) ? 2.3f : 0.0f);
        const float pitch = std::min(1.45f, space / static_cast<float>(std::max<std::ptrdiff_t>(1, modules)));
        float x = 1.55f;
        for (const bool soldered : {true, false}) {
            for (size_t i = 0; i < ram.slots.size(); ++i) {
                out.resize(ram.slots.size());
                if (ram.slots[i].soldered != soldered) continue;
                out[i].socket = drawn(ram.slots[i]) ? ram.slots[i].socket : -1;
                out[i].x = x;
                out[i].flat = !soldered;
                if (soldered) out[i].width = chips / 0.56f;
                x += soldered ? chips : pitch;
            }
        }
        return out;
    }
    for (const RamSlotInfo& s : ram.slots) {
        DimmPlace p;
        p.socket = drawn(s) ? s.socket : -1;
        if (p.socket >= 0) {
            const size_t at = static_cast<size_t>(p.socket);
            const float pitch = count[at] <= 4 ? 0.56f : std::min(0.56f, 3.55f / static_cast<float>(count[at] - 1)); // Ends before the power connector
            p.x += pitch * static_cast<float>(next[at]++);
            p.width = std::min(1.0f, pitch / 0.28f);
        }
        out.push_back(p);
    }
    return out;
}

std::vector<DriveSpot> build_drive_spots(const SsdState& ssd, const BoardPlan& plan) {
    static constexpr Vector3 kM2[4] = {
        {-1.2f, 0.26f, 0.55f}, // Above the graphics card
        {-1.2f, 0.26f, 3.65f}, // Below it
        { 3.3f, 0.26f, 0.55f},
        { 3.3f, 0.26f, 3.95f},
    };
    static constexpr Vector3 kBay[3] = {{4.0f, 0.10f, 6.05f}, {0.8f, 0.10f, 6.05f}, {-2.4f, 0.10f, 6.05f}};
    std::vector<DriveSpot> out;
    size_t m2 = 0, bay = 0, inside = 0;
    for (size_t i = 0; i < ssd.drives.size(); ++i) {
        if (ssd.drives[i].kind == DiskKind::Nvme) {
            if (m2 < 4) out.push_back({static_cast<int>(i), true, kM2[m2++]});
        } else if (plan.laptop && in_laptop_bay(ssd.drives[i])) {
            if (inside < BoardPlan::kMaxLaptopBays) {
                out.push_back({static_cast<int>(i), false, {5.65f - 2.7f * static_cast<float>(inside++), 0.0f, plan.battery_z()}});
            }
        } else if (bay < 3) {
            out.push_back({static_cast<int>(i), false, kBay[bay++]});
            out.back().pos.z += plan.front() + (plan.laptop ? 1.95f : 0.0f);
        }
    }
    return out;
}

} // namespace mb
