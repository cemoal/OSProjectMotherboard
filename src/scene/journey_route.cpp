// Route of the .exe marker across the board. Every stage starts where the previous one ends, and the way
// goes around or above the parts in between. The stops are real, the exact line between them is schematic.
#include "scene/motherboard_scene.hpp"

#include "raymath.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <tuple>

namespace mb {

namespace {

constexpr Vector3 kImc{-0.80f, 0.72f, -0.96f};      // Memory controller
constexpr Vector3 kPcieRoot{-1.82f, 0.72f, -0.82f}; // PCIe root complex
constexpr float kAboveSticks = 1.52f;
constexpr float kVramLeft = -3.80f; // First VRAM block on the closed graphics card

float ease(float x) {
    const float c = std::clamp(x, 0.0f, 1.0f);
    return c * c * (3.0f - 2.0f * c);
}

// The marker leaves one stop at t0 and reaches the next one at t1; points in between are passed without stopping
struct Leg {
    float t0, t1;
    std::vector<Vector3> points;
};

Vector3 walk(const std::vector<Leg>& legs, float t, std::vector<Vector3>& trail) {
    size_t n = 0;
    while (n + 1 < legs.size() && t >= legs[n].t1) ++n;
    const std::vector<Vector3>& p = legs[n].points;
    float total = 0.0f;
    for (size_t i = 1; i < p.size(); ++i) total += Vector3Distance(p[i - 1], p[i]);
    float left = total * ease((t - legs[n].t0) / (legs[n].t1 - legs[n].t0));
    trail.assign(1, p.front());
    for (size_t i = 1; i < p.size(); ++i) {
        const float len = Vector3Distance(p[i - 1], p[i]);
        if (left <= len) return len > 0.0f ? Vector3Lerp(p[i - 1], p[i], left / len) : p[i];
        left -= len;
        trail.push_back(p[i]);
    }
    return p.back();
}

// Units visited inside the core, as offsets from the die center
std::vector<Vector3> core_route(AppWorkloadProfile profile) {
    const Vector3 l2{0.00f, 0.30f, 0.82f}, l1i{-0.68f, 0.30f, -0.66f}, cu{0.00f, 0.32f, -0.66f};
    const Vector3 alu{-0.66f, 0.36f, -0.10f}, reg{0.00f, 0.32f, -0.10f}, fpu{0.66f, 0.34f, -0.10f};
    const Vector3 mmu{0.48f, 0.30f, 0.42f}, l1d{-0.48f, 0.30f, 0.42f}, apic{0.68f, 0.30f, -0.66f};
    switch (profile) {
        case AppWorkloadProfile::HeavyGpu3D:       return {l2, l1i, cu, fpu, reg, fpu};
        case AppWorkloadProfile::MultiProcBrowser: return {l2, l1i, cu, mmu, alu, l1d};
        case AppWorkloadProfile::CliComputeDaemon: return {l2, l1i, cu, alu, reg, alu};
        default:                                   return {l2, l1i, cu, alu, reg, apic}; // Light GUI: input interrupts
    }
}

Color stage_color(LifecycleStage stage, AppWorkloadProfile profile) {
    switch (stage) {
        case LifecycleStage::DiskRead:    return {109, 223, 192, 255};
        case LifecycleStage::RamAlloc:    return {113, 208, 237, 255};
        case LifecycleStage::CpuSchedule: return {228, 196, 113, 255};
        case LifecycleStage::GpuPresent:  return {237, 132, 114, 255};
        case LifecycleStage::CpuExecute:
            switch (profile) {
                case AppWorkloadProfile::HeavyGpu3D:       return {237, 132, 114, 255};
                case AppWorkloadProfile::MultiProcBrowser: return {219, 161, 143, 255};
                case AppWorkloadProfile::CliComputeDaemon: return {113, 217, 237, 255};
                default:                                   return {122, 199, 176, 255};
            }
        default: return {113, 217, 237, 255};
    }
}

} // namespace

float MotherboardScene::stage_progress() const {
    return std::clamp(lifecycle_.stage_elapsed / std::max(0.1f, lifecycle_.stage_duration), 0.0f, 1.0f);
}

// Part of the stage that happens inside the view opened for it; a stage chosen by hand repeats only this part
std::pair<float, float> MotherboardScene::stage_loop_range(LifecycleStage stage) {
    switch (stage) {
        case LifecycleStage::DiskRead:    return {0.0f, 0.34f};
        case LifecycleStage::RamAlloc:    return {0.46f, 1.0f};
        case LifecycleStage::CpuSchedule: return {0.46f, 1.0f};
        case LifecycleStage::GpuPresent:  return {0.48f, 1.0f};
        default:                          return {0.0f, 1.0f};
    }
}

std::vector<Vector3> MotherboardScene::disk_route() const {
    const DriveSpot* spot = drive_spot(system_drive_);
    const Vector3 p = ssd_position(system_drive_);
    if (spot && !spot->m2 && plan_.front() > 0.0f) { // Around the further graphics cards as well
        return {{p.x - 0.9f, 0.76f, p.z}, {3.3f, 0.76f, p.z - 1.0f}, {3.3f, 0.80f, 4.6f}, {3.3f, 0.80f, 1.25f}, {0.6f, 0.76f, 1.05f}, kPcieRoot};
    }
    if (spot && !spot->m2) { // On a cable: around the board edge to the chipset, then up to the processor
        return {{p.x - 0.9f, 0.76f, p.z}, {p.x, 0.76f, 5.0f}, {3.3f, 0.80f, 4.6f}, {3.3f, 0.80f, 1.25f}, {0.6f, 0.76f, 1.05f}, kPcieRoot};
    }
    const Vector3 ctrl{p.x - 1.05f, p.y + 0.50f, p.z};
    if (p.x > 1.0f) { // Right side: pass between the memory slots and the graphics card
        if (p.z > 1.4f) return {ctrl, {2.25f, 0.80f, 3.6f}, {2.25f, 0.80f, 1.25f}, {0.6f, 0.76f, 1.05f}, kPcieRoot};
        return {ctrl, {1.9f, 0.76f, 1.05f}, {0.6f, 0.76f, 1.05f}, kPcieRoot};
    }
    if (p.z > 1.4f) return {ctrl, {ctrl.x, 1.55f, 3.5f}, {ctrl.x, 1.55f, 1.3f}, kPcieRoot}; // Above the graphics card
    return {ctrl, kPcieRoot};
}

Vector3 MotherboardScene::journey_point(const SystemSnapshot& snap, float t, std::vector<Vector3>& trail) const {
    const float rx = dimm_slot_x(ram_slot_in(snap.ram, kJourneySocket)) + 0.24f; // In front of the face that shows the blocks
    const BoundingBox cb = cpu_core_box(static_cast<size_t>(std::max(0, lifecycle_.target_core)));
    const Vector3 core{(cb.min.x + cb.max.x) * 0.5f, 1.15f, (cb.min.z + cb.max.z) * 0.5f}; // Above the load bars
    const Vector3 l3{-0.80f, 0.80f, -1.92f};
    const Vector3 bus_cpu{0.10f, 0.50f, -1.60f}, bus_ram{0.95f, 0.50f, -1.60f}, rise{1.25f, kAboveSticks, -1.60f};

    // Closed parts show the route as a small copy inside the core's tile; it grows as the core opens
    auto in_core = [&](float u) {
        const std::vector<Vector3> stops = core_route(lifecycle_.profile);
        std::vector<Leg> legs;
        for (size_t i = 0; i + 1 < stops.size(); ++i) {
            const float n = static_cast<float>(stops.size() - 1);
            legs.push_back({static_cast<float>(i) / n, static_cast<float>(i + 1) / n, {stops[i], stops[i + 1]}});
        }
        auto place = [&](Vector3 o) {
            const Vector3 open{-1.6f + o.x, 0.46f + o.y, -1.6f + o.z};
            const Vector3 closed{core.x + o.x * 0.10f, core.y, core.z + o.z * 0.10f};
            return Vector3Lerp(closed, open, active_socket_ == kJourneySocket ? core_open_ : 0.0f);
        };
        const Vector3 at = walk(legs, u, trail);
        for (Vector3& p : trail) p = place(p);
        return place(at);
    };

    switch (lifecycle_.stage) {
        case LifecycleStage::DiskRead: {
            // DMA: drive -> PCIe root -> memory controller, past the cores. The next stage goes on to the RAM.
            const std::vector<Vector3> way = disk_route();
            const Vector3 p = ssd_position(system_drive_);
            const Vector3 store{p.x + 1.15f, way.front().y, p.z};
            return walk({{0.0f, 0.34f, {store, way.front()}}, {0.34f, 0.72f, way}, {0.72f, 1.0f, {kPcieRoot, kImc}}}, t, trail);
        }
        case LifecycleStage::RamAlloc: // Above the other sticks, then along the blocks of this exe
            return walk({{0.0f, 0.46f, {kImc, bus_cpu, bus_ram, rise, {rx, kAboveSticks, ram_span_.x}, {rx, 0.85f, ram_span_.x}}},
                         {0.46f, 1.0f, {{rx, 0.85f, ram_span_.x}, {rx, 0.85f, ram_span_.y}}}}, t, trail);
        case LifecycleStage::CpuSchedule:
            return walk({{0.0f, 0.46f, {{rx, 0.85f, ram_span_.y}, {rx, kAboveSticks, ram_span_.y}, rise, bus_ram, bus_cpu, kImc}},
                         {0.46f, 0.72f, {kImc, l3}},
                         {0.72f, 1.0f, {l3, core}}}, t, trail);
        case LifecycleStage::CpuExecute:
            return in_core(t);
        case LifecycleStage::GpuPresent: {
            const bool igpu = snap.gpu.integrated();
            const Vector3 c = gpu_die_center();
            const float y = c.y + 0.30f;
            float cx = 0.0f, mz = -0.09f;
            if (!gpu_layout_.clusters.empty()) cx = gpu_layout_.clusters[(gpu_layout_.clusters.size() + 1) / 4].center.x;
            if (!gpu_layout_.channels.empty()) mz = gpu_layout_.channels[(gpu_layout_.channels.size() + 1) / 4].second;
            // Opened GPU: host interface -> dispatcher -> one cluster -> L2 -> memory controller -> VRAM
            const Vector3 stops[6] = {{c.x, y, c.z - 1.42f}, {c.x + (gpu_spec_.has_amp ? 0.77f : 0.0f), y, c.z - 1.19f}, {c.x + cx, y, c.z - 0.60f},
                                      {c.x + cx, y, c.z + gpu_layout_.l2_z}, {c.x - 1.67f, y, c.z + mz},
                                      {c.x - (igpu ? 1.67f : 2.08f), y, c.z + mz}};
            const Vector3 lane_end{-1.60f, 0.75f, -0.60f};
            std::vector<Leg> closed, open;
            if (igpu) { // Closed: never leaves the processor
                closed = {{0.0f, 0.48f, {core, l3, kImc, {-0.80f, 0.75f, -0.53f}}}, {0.48f, 1.0f, {{-0.80f, 0.75f, -0.53f}, {-2.40f, 0.75f, -0.53f}}}};
                open = {{0.0f, 0.48f, {core, l3, kImc, {-0.80f, 0.75f, -0.53f}, stops[0]}}};
            } else {
                const float dz = shown_card_offset().z;
                const Vector3 entry{-1.60f, 1.52f, 1.90f + dz}, first{kVramLeft, 1.52f, 2.55f + dz};
                closed = {{0.0f, 0.48f, {core, lane_end, {-1.60f, 1.52f, 1.10f}, entry}},
                          {0.48f, 0.58f, {entry, first}},
                          {0.58f, 1.0f, {first, {gpu_sweep_end_, 1.52f, 2.55f + dz}}}};
                open = {{0.0f, 0.48f, {core, lane_end, {-1.60f, 1.52f, 0.70f}, stops[0]}}};
            }
            for (int i = 0; i < 5; ++i) open.push_back({0.48f + 0.104f * i, 0.48f + 0.104f * (i + 1), {stops[i], stops[i + 1]}});
            std::vector<Vector3> closed_trail;
            const Vector3 a = walk(closed, t, closed_trail);
            const Vector3 b = walk(open, t, trail);
            if (gpu_die_open_ < 0.5f) trail = closed_trail;
            return Vector3Lerp(a, b, gpu_die_open_);
        }
        default:
            trail.clear();
            return payload_.pos;
    }
}

void MotherboardScene::update_payload(float dt, const SystemSnapshot& snap) {
    const float k = 1.0f - std::exp(-6.0f * dt);

    // Columns that hold blocks of this exe. The block count follows its measured RAM.
    float first = 1e9f, last = -1e9f;
    const int proc = lifecycle_.resolved_proc_index;
    for (size_t i = 0; proc >= 0 && i < snap.ram.blocks.size(); ++i) {
        if (snap.ram.blocks[i].process_index != proc) continue;
        const float z = -3.32f + static_cast<float>(i % 16) * 0.228f;
        first = std::min(first, z);
        last = std::max(last, z);
    }
    if (first > last) { // No block of its own: its share of all RAM instead
        first = -3.32f;
        last = first + 3.42f * (journey_.ram.known() ? journey_.ram.activity : 1.0f);
    }
    if (last - first < 0.6f) { // Wide enough to see the marker move
        last = std::min(0.10f, first + 0.6f);
        first = last - 0.6f;
    }
    const float bank = kVramLeft + 0.47f * static_cast<float>(std::clamp(lifecycle_.gpu_vram_bank_target, 3, 12) - 1);

    const bool fresh = payload_.fresh;
    ram_span_ = fresh ? Vector2{first, last} : Vector2Lerp(ram_span_, {first, last}, k);
    gpu_sweep_end_ = fresh ? bank : Lerp(gpu_sweep_end_, bank, k);

    const float t = stage_progress();
    std::vector<Vector3> trail;
    const Vector3 at = journey_point(snap, t, trail);
    // Small differences between the end of one stage and the start of the next are glided over
    if (fresh || payload_.jumped) payload_.carry = {};
    else if (payload_.stage != lifecycle_.stage && lifecycle_.stage != LifecycleStage::Running) payload_.carry = Vector3Subtract(payload_.pos, at);
    payload_.carry = Vector3Scale(payload_.carry, std::exp(-5.0f * dt));
    payload_.pos = Vector3Add(at, payload_.carry);
    payload_.trail = std::move(trail);
    payload_.color = stage_color(lifecycle_.stage, lifecycle_.profile);
    payload_.visible = lifecycle_.stage != LifecycleStage::Running;

    // Appears at the start of the journey and disappears at its end, or at both ends of a repeated part
    float from = -1.0f, to = 2.0f;
    if (lifecycle_.looping) std::tie(from, to) = stage_loop_range(lifecycle_.stage);
    else {
        if (lifecycle_.stage_index == 0) from = 0.0f;
        if (lifecycle_.stage_index + 2 == lifecycle_.stage_count) to = 1.0f;
    }
    payload_.fade = std::min(ease((t - from) / 0.05f), ease((to - t) / 0.05f));

    const bool close_up = (lifecycle_.stage == LifecycleStage::CpuExecute && core_open_ > 0.3f) || selected_ == ComponentId::Gpu;
    const float size = close_up ? 0.13f : 0.24f;
    payload_.size = fresh ? size : Lerp(payload_.size, size, k);

    const Vector3 label = payload_.visible ? Vector3{payload_.pos.x, payload_.pos.y + 0.42f, payload_.pos.z} : Vector3{-1.6f, 1.52f, -1.6f};
    payload_.label = fresh || payload_.jumped ? label : Vector3Lerp(payload_.label, label, 1.0f - std::exp(-12.0f * dt));
    payload_.stage = lifecycle_.stage;
    payload_.fresh = payload_.jumped = false;
}

// The processor lid is open while the marker is under it
bool MotherboardScene::payload_in_cpu() const {
    return lifecycle_.active && payload_.visible && selected_ != ComponentId::Ssd && !is_inside_view(selected_) && payload_.pos.y < 1.3f &&
           std::abs(payload_.pos.x + 1.6f) < 1.9f && std::abs(payload_.pos.z + 1.6f) < 1.7f;
}

} // namespace mb
