// The von Neumann bottleneck on the board: one core, its caches, the single path and the RAM.
// Blocks are enlarged and schematic. The requests come from MemoryPathSim, not from a measurement.
#include "scene/motherboard_scene.hpp"

#include "raymath.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace mb {

namespace {

constexpr Vector3 kDie{-1.6f, 0.46f, -1.6f};
constexpr float kPathY = 0.34f;      // Above the traces and the empty memory sockets
constexpr float kPathStartX = -0.42f; // Edge of the processor package
constexpr float kLaneZ = 0.30f;      // Instructions run on the far side, data on the near side

constexpr Color kInstruction{106, 192, 231, 255};
constexpr Color kData{233, 180, 98, 255};
constexpr Color kFrame{44, 44, 42, 255};
constexpr Color kBusy{226, 112, 84, 255};

struct Block {
    float x, z, w, d, h;
};
constexpr Block kCore{-0.80f, 0.0f, 0.44f, 1.30f, 0.20f};
constexpr Block kL1i{-0.33f, -kLaneZ, 0.26f, 0.46f, 0.15f};
constexpr Block kL1d{-0.33f, kLaneZ, 0.26f, 0.46f, 0.15f};
constexpr Block kL2{0.06f, 0.0f, 0.28f, 1.30f, 0.14f};
constexpr Block kL3{0.48f, 0.0f, 0.34f, 1.72f, 0.13f};
constexpr Block kImc{0.90f, 0.0f, 0.26f, 0.60f, 0.15f};

Vector3 top(const Block& b, float lane, float lift) {
    return {kDie.x + b.x, kDie.y + b.h + lift, kDie.z + lane};
}

Vector3 along(const Vector3* points, int count, float t) {
    float total = 0.0f;
    for (int i = 1; i < count; ++i) total += Vector3Distance(points[i - 1], points[i]);
    float left = std::clamp(t, 0.0f, 1.0f) * total;
    for (int i = 1; i < count; ++i) {
        const float len = Vector3Distance(points[i - 1], points[i]);
        if (left <= len && len > 0.0f) return Vector3Lerp(points[i - 1], points[i], left / len);
        left -= len;
    }
    return points[count - 1];
}

} // namespace

void MotherboardScene::focus_memory_path() {
    selected_ = ComponentId::MemoryPath;
    lifecycle_.camera_follow = false;
    // Frame from the left edge of the processor to the memory stick, wherever that is
    const float left = kDie.x - 1.35f, right = memory_path_end_x_ + 0.45f;
    desired_target_ = {(left + right) * 0.5f, 0.45f, -1.50f};
    const float narrow = view_area_.width > 0.0f ? view_area_.height / view_area_.width : 1.0f;
    desired_distance_ = 1.55f * (right - left) * std::clamp(narrow, 1.0f, 2.0f);
    desired_yaw_ = 0.0f;
    desired_pitch_ = 0.98f;
    memory_path_.restart();
}

// The first stick that is there; the path ends at it
float MotherboardScene::memory_path_end_x(const RamState& ram) const {
    for (size_t s = 0; s < ram.slots.size(); ++s) {
        if (ram.slots[s].populated && dimm_place(static_cast<int>(s)).socket == active_socket_) return dimm_slot_x(static_cast<int>(s)) - 0.10f;
    }
    return dimm_slot_x(0) - 0.10f;
}

Vector3 MotherboardScene::memory_request_pos(const MemRequest& r, bool instruction, float end_x) const {
    using P = MemRequest::Phase;
    const float lane = instruction ? -kLaneZ : kLaneZ;
    const float lift = 0.11f;
    const Vector3 gate{kPathStartX, kPathY + 0.10f, kDie.z};
    const Vector3 far_end{end_x - 0.10f, kPathY + 0.10f, kDie.z};

    // From the core through every cache up to the one that answers; RAM requests go on to the controller
    Vector3 way[7];
    int n = 0;
    way[n++] = top(kCore, lane, lift);
    way[n++] = top(instruction ? kL1i : kL1d, lane, lift);
    if (r.level != MemLevel::L1) way[n++] = top(kL2, lane, lift);
    if (memory_path_.has_l3 && (r.level == MemLevel::L3 || r.level == MemLevel::Ram)) way[n++] = top(kL3, lane, lift);
    if (r.level == MemLevel::Ram) way[n++] = top(kImc, lane * 0.55f, lift);

    switch (r.phase) {
        case P::Search:  return along(way, n, r.t);
        case P::Queue:   return way[n - 1];
        case P::Bus: {
            const Vector3 out[3] = {way[n - 1], gate, far_end};
            return along(out, 3, r.t);
        }
        case P::Ram:     return far_end;
        case P::BusBack: {
            const Vector3 back[3] = {far_end, gate, way[n - 1]};
            return along(back, 3, r.t);
        }
        case P::Return:  return along(way, n, 1.0f - r.t);
        default:         return way[0];
    }
}

void MotherboardScene::draw_memory_path_blocks(float alpha) const {
    const float a = alpha;
    auto block = [&](const Block& b, Color col, bool active, bool ghost) {
        const float h = b.h * a;
        const Vector3 pos{kDie.x + b.x, kDie.y + h * 0.5f, kDie.z + b.z};
        if (!ghost) draw_block(pos, b.w, h, b.d, ColorAlpha(col, a));
        DrawCubeWires(pos, b.w + 0.006f, h + 0.006f, b.d + 0.006f,
                      ColorAlpha(active ? WHITE : ghost ? Color{110, 108, 102, 255} : kFrame, ghost ? a * 0.6f : a));
    };
    const MemoryPathSim& sim = memory_path_;
    const bool off = !sim.caches;
    auto answers = [&](const MemRequest& r, MemLevel level) {
        return !off && r.level == level && r.phase == MemRequest::Phase::Return;
    };
    auto either = [&](MemLevel level) { return answers(sim.instruction, level) || answers(sim.data, level); };

    // The core glows while it works and is dull while it waits
    block(kCore, sim.waiting() ? Color{62, 72, 80, 255} : Color{99, 161, 208, 255}, !sim.waiting(), false);
    block(kL1i, {80, 159, 166, 255}, answers(sim.instruction, MemLevel::L1), off);
    block(kL1d, {85, 171, 144, 255}, answers(sim.data, MemLevel::L1), off);
    block(kL2, {123, 136, 197, 255}, either(MemLevel::L2), off);
    if (sim.has_l3) block(kL3, {135, 124, 199, 255}, either(MemLevel::L3), off);
    block(kImc, {92, 166, 203, 255}, sim.path_busy(), false);

    // The one path between processor and memory
    const float end_x = memory_path_end_x_;
    const float mid = (kPathStartX + end_x) * 0.5f, len = end_x - kPathStartX;
    draw_block({mid, kPathY, kDie.z}, len, 0.05f, 0.30f, ColorAlpha(sim.path_busy() ? Color{112, 62, 50, 255} : Color{58, 58, 55, 255}, a));
    for (float side : {-0.17f, 0.17f}) {
        draw_block({mid, kPathY + 0.03f, kDie.z + side}, len, 0.10f, 0.035f, ColorAlpha(sim.path_busy() ? kBusy : Color{132, 130, 124, 255}, a));
    }
}

void MotherboardScene::draw_memory_path_requests() const {
    if (memory_path_open_ < 0.5f) return;
    const float end_x = memory_path_end_x_;
    const float pulse = 0.5f + 0.5f * std::sin(anim_time_ * 7.0f);
    auto draw = [&](const MemRequest& r, bool instruction) {
        if (r.phase == MemRequest::Phase::Done) return;
        const Vector3 pos = memory_request_pos(r, instruction, end_x);
        const Color col = instruction ? kInstruction : kData;
        // A question goes out as a frame, the answer comes back as a solid cube
        if (r.returning()) DrawCube(pos, 0.14f, 0.14f, 0.14f, col);
        else DrawSphere(pos, 0.045f, col);
        DrawCubeWires(pos, 0.15f, 0.15f, 0.15f, r.returning() ? WHITE : col);
        if (r.phase == MemRequest::Phase::Queue) {
            const float s = 0.22f + 0.06f * pulse;
            DrawCubeWires(pos, s, s, s, kBusy);
        }
    };
    draw(memory_path_.instruction, true);
    draw(memory_path_.data, false);
}

void MotherboardScene::draw_memory_path_labels(const SystemSnapshot& snap, const PillFn& pill) const {
    const MemoryPathSim& sim = memory_path_;
    const MemLatency lat = mem_latency(snap.cpu);
    const float end_x = memory_path_end_x_;
    char buf[96];
    auto label = [&](const Block& b, float dz, const char* name, MemLevel level, Color col) {
        if (sim.caches) std::snprintf(buf, sizeof(buf), "%s  %.0f çevrim", name, lat.cycles(level));
        else std::snprintf(buf, sizeof(buf), "%s kapalı", name);
        pill({kDie.x + b.x, kDie.y + b.h, kDie.z + dz}, buf, sim.caches ? col : kUnmeasuredColor, false);
    };
    // Staggered in depth: the blocks are closer together than their names are wide
    pill({kDie.x + kCore.x, kDie.y + kCore.h, kDie.z + 0.86f}, sim.waiting() ? "Çekirdek bekliyor" : "Çekirdek çalışıyor",
         sim.waiting() ? kBusy : Color{100, 195, 166, 255}, !sim.waiting());
    label(kL1i, -0.72f, "L1i", MemLevel::L1, {80, 159, 166, 255});
    label(kL1d, 1.12f, "L1d", MemLevel::L1, {85, 171, 144, 255});
    label(kL2, -1.24f, "L2", MemLevel::L2, {123, 136, 197, 255});
    if (sim.has_l3) label(kL3, 0.98f, "L3", MemLevel::L3, {135, 124, 199, 255});

    pill({kDie.x + kImc.x, kDie.y + kImc.h, kDie.z - 0.56f}, "Denetleyici", {92, 166, 203, 255}, false);
    pill({(kPathStartX + end_x) * 0.5f, kPathY, kDie.z + 0.46f}, sim.path_busy() ? "Ortak yol: dolu" : "Ortak yol: boş",
         sim.path_busy() ? kBusy : Color{132, 130, 124, 255}, false);
    std::snprintf(buf, sizeof(buf), "RAM  ~%.0f çevrim", lat.cycles(MemLevel::Ram));
    pill({end_x + 0.10f, 1.34f, kDie.z - 0.9f}, buf, {152, 133, 208, 255}, false);

    auto queued = [&](const MemRequest& r, bool instruction) {
        if (r.phase != MemRequest::Phase::Queue) return;
        const Vector3 p = memory_request_pos(r, instruction, end_x);
        pill({p.x + 0.1f, p.y + 0.1f, p.z + (instruction ? -0.34f : 0.34f)}, instruction ? "Komut sırada" : "Veri sırada", kBusy, true);
    };
    queued(sim.instruction, true);
    queued(sim.data, false);
}

} // namespace mb
