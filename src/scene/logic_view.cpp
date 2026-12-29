#include "scene/motherboard_scene.hpp"

#include "raymath.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

// The views below the core: ALU, full adder, registers, flip-flop and MMU. The circuit itself is in
// core/digital_logic.hpp, the kinds of memory access in core/mmu.hpp; this file only shows and picks them.
namespace mb {

namespace {
constexpr Vector3 kCpuDieCenter{-1.6f, 0.46f, -1.6f}; // Same place as the core in motherboard_scene.cpp

BoundingBox make_box(Vector3 center, Vector3 size) {
    const Vector3 half = Vector3Scale(size, 0.5f);
    return {Vector3Subtract(center, half), Vector3Add(center, half)};
}

// Edge-triggered D flip-flop as two latches in a row. The number of an item is its place in this list.
enum FfItem { kFfD, kFfClk, kFfNotD, kFfM1, kFfM2, kFfM3, kFfM4, kFfNotClk, kFfS1, kFfS2, kFfS3, kFfS4, kFfQ, kFfQn, kFfItems };
struct FfSpec {
    enum Shape { Pad, Not, Nand } shape;
    float x, z; // From the center of the die
    const char* label;
    Color color;
};
constexpr FfSpec kFf[kFfItems] = {
    {FfSpec::Pad, -0.92f, -0.46f, "D", {106, 197, 231, 255}},
    {FfSpec::Pad, -0.92f, 0.70f, "CLK", {228, 196, 113, 255}},
    {FfSpec::Not, -0.66f, 0.16f, "NOT", {199, 137, 163, 255}},
    {FfSpec::Nand, -0.38f, -0.46f, "NAND1", {159, 137, 208, 255}},
    {FfSpec::Nand, -0.38f, 0.16f, "NAND2", {159, 137, 208, 255}},
    {FfSpec::Nand, -0.04f, -0.46f, "NAND3", {99, 172, 208, 255}},
    {FfSpec::Nand, -0.04f, 0.16f, "NAND4", {99, 172, 208, 255}},
    {FfSpec::Not, -0.66f, 0.70f, "NOT (CLK)", {228, 196, 113, 255}},
    {FfSpec::Nand, 0.30f, -0.46f, "NAND5", {159, 137, 208, 255}},
    {FfSpec::Nand, 0.30f, 0.16f, "NAND6", {159, 137, 208, 255}},
    {FfSpec::Nand, 0.63f, -0.46f, "NAND7", {100, 195, 166, 255}},
    {FfSpec::Nand, 0.63f, 0.16f, "NAND8", {219, 154, 110, 255}},
    {FfSpec::Pad, 0.92f, -0.46f, "Q", {100, 195, 166, 255}},
    {FfSpec::Pad, 0.92f, 0.16f, "Q'", {219, 154, 110, 255}},
};

// Output of every item
std::array<bool, kFfItems> ff_levels(const DigitalLogicSim& sim) {
    const bool d = sim.ff_d(), clk = sim.clk_high, m = sim.ff_master(), q = sim.ff_q();
    return {d, clk, !d, !(d && !clk), !(!d && !clk), m, !m, !clk, !(m && clk), !(!m && clk), q, !q, q, !q};
}
} // namespace

void MotherboardScene::select_mmu_process(int proc_idx, const SystemSnapshot& snap) {
    if (!snap.ram.processes.empty()) {
        int idx = std::clamp(proc_idx, 0, static_cast<int>(snap.ram.processes.size()) - 1);
        const auto& p = snap.ram.processes[static_cast<size_t>(idx)];
        mmu_.process_index = idx;
        mmu_.process_name = p.name;
        mmu_.pid = p.pid;
        mmu_.ram_block_idx = std::max(0, p.block_start);
        uint64_t seed = static_cast<uint64_t>(p.pid) * 2654435761ULL + static_cast<uint64_t>(idx + 1) * 0x13579ULL;
        mmu_.cr3_phys = 0x0000000100000000ULL | ((seed & 0xFFFFFULL) << 12);
        mmu_.virtual_addr = 0x00007FF600000000ULL | ((seed & 0x7FFFFFFFULL) << 4) | 0x8B0ULL;
        uint64_t blk_mb = (p.block_start >= 0 && static_cast<size_t>(p.block_start) < snap.ram.blocks.size())
            ? snap.ram.blocks[static_cast<size_t>(p.block_start)].phys_offset_mb
            : static_cast<uint64_t>(idx + 1) * 512ULL;
        mmu_.phys_frame = (blk_mb * 256ULL) + ((seed >> 8) & 0xFFULL);
    }
    decode_mmu_address(mmu_);
}

void MotherboardScene::trigger_mmu_scenario(MmuScenario sc, const SystemSnapshot& snap) {
    mmu_.scenario = sc;
    mmu_.anim_progress = 0.0f;
    mmu_.virtual_addr = (mmu_.virtual_addr + 0x0000000000203000ULL) & 0x00007FFFFFFFFFFFULL;
    if (mmu_.process_index >= 0 && static_cast<size_t>(mmu_.process_index) < snap.ram.processes.size()) {
        mmu_.phys_frame += 17ULL;
    }
    decode_mmu_address(mmu_);
}

void MotherboardScene::focus_mmu_internals(const SystemSnapshot& snap) {
    selected_ = ComponentId::MmuInternals;
    selected_logic_item_ = -1;
    mmu_.selected_node = -1;
    desired_target_ = {-1.6f, 0.46f, -1.6f};
    desired_distance_ = 3.55f;
    desired_yaw_ = 0.0f;
    desired_pitch_ = 1.22f;
    int pick = (highlighted_process_ >= 0) ? highlighted_process_ : mmu_.process_index;
    select_mmu_process(pick, snap);
}

void MotherboardScene::focus_alu_internals() {
    selected_ = ComponentId::AluInternals;
    selected_logic_item_ = -1;
    desired_target_ = {-1.6f, 0.46f, -1.6f};
    desired_distance_ = 3.45f;
    desired_yaw_ = 0.0f;
    desired_pitch_ = 1.22f;
    logic_.evaluate();
}

void MotherboardScene::focus_register_internals() {
    selected_ = ComponentId::RegisterInternals;
    selected_logic_item_ = -1;
    desired_target_ = {-1.6f, 0.46f, -1.6f};
    desired_distance_ = 3.45f;
    desired_yaw_ = 0.0f;
    desired_pitch_ = 1.22f;
    logic_.evaluate();
}

void MotherboardScene::focus_full_adder(int bit_idx) {
    selected_ = ComponentId::FullAdderGates;
    selected_logic_item_ = -1;
    logic_.inspected_bit = std::clamp(bit_idx, 0, 3);
    desired_target_ = {-1.6f, 0.46f, -1.6f};
    desired_distance_ = 3.25f;
    desired_yaw_ = 0.0f;
    desired_pitch_ = 1.26f;
    logic_.evaluate();
}

void MotherboardScene::focus_flip_flop(int reg_idx, int bit_idx) {
    selected_ = ComponentId::FlipFlopGates;
    selected_logic_item_ = -1;
    logic_.inspect(reg_idx, bit_idx);
    desired_target_ = {-1.6f, 0.46f, -1.6f};
    desired_distance_ = 3.35f;
    desired_yaw_ = 0.0f;
    desired_pitch_ = 1.26f;
}

// Returns true when one of these views is open: nothing behind it can be picked then
bool MotherboardScene::pick_logic(const Ray& ray) {
    // 0. Level 4 picking: ALL blocks inside ALU (FA0..FA3 -> Level 5, plus LOGIC, SHL, MUX)
    if (selected_ == ComponentId::AluInternals && alu_open_ > 0.5f) {
        const Vector3 c = kCpuDieCenter;
        for (int k = 0; k < 4; ++k) {
            float fx = c.x - 0.80f + k * 0.30f;
            RayCollision hit = GetRayCollisionBox(ray, make_box({fx, c.y + 0.10f, c.z - 0.14f}, {0.24f, 0.22f, 0.34f}));
            if (hit.hit) {
                hovered_logic_item_ = k;
                hovered_ = ComponentId::AluInternals;
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    focus_full_adder(k);
                }
                return true;
            }
        }
        struct AluBox { int id; BoundingBox box; };
        const AluBox extras[3] = {
            {4, make_box({c.x + 0.42f, c.y + 0.10f, c.z - 0.14f}, {0.36f, 0.22f, 0.36f})}, // LOGIC
            {5, make_box({c.x + 0.84f, c.y + 0.10f, c.z - 0.14f}, {0.36f, 0.22f, 0.36f})}, // SHL
            {6, make_box({c.x,         c.y + 0.10f, c.z + 0.34f}, {1.40f, 0.20f, 0.26f})}, // MUX
        };
        for (const auto& eb : extras) {
            if (GetRayCollisionBox(ray, eb.box).hit) {
                hovered_logic_item_ = eb.id;
                hovered_ = ComponentId::AluInternals;
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    selected_logic_item_ = (selected_logic_item_ == eb.id) ? -1 : eb.id;
                }
                return true;
            }
        }
        return true; // Stay inside ALU view; never fall through to outer motherboard CPU box!
    }

    // 0. Level 4 picking: 32 D-Flip-Flop bit cells inside Register File -> Level 5 FlipFlopGates
    if (selected_ == ComponentId::RegisterInternals && reg_open_ > 0.5f) {
        for (int r = 0; r < 4; ++r) {
            for (int b = 0; b < 8; ++b) {
                int bit = 7 - b; // MSB on left
                float bx = kCpuDieCenter.x - 0.72f + b * 0.21f;
                float bz = kCpuDieCenter.z - 0.62f + r * 0.42f;
                RayCollision hit = GetRayCollisionBox(ray, make_box({bx, kCpuDieCenter.y + 0.08f, bz}, {0.17f, 0.18f, 0.24f}));
                if (hit.hit) {
                    hovered_logic_item_ = r * 8 + bit;
                    hovered_ = ComponentId::RegisterInternals;
                    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                        focus_flip_flop(r, bit);
                    }
                    return true;
                }
            }
        }
        return true; // Stay inside Register File view
    }

    // 0. Level 5A picking: EVERY gate & pin inside FullAdderGates (0=A, 1=B, 2=Cin, 3=XOR1, 4=AND1, 5=XOR2, 6=AND2, 7=OR1)
    if (selected_ == ComponentId::FullAdderGates && fa_open_ > 0.5f) {
        const Vector3 c = kCpuDieCenter;
        struct GateBox { int id; BoundingBox box; };
        const GateBox gboxes[8] = {
            {0, make_box({c.x - 0.82f, c.y + 0.08f, c.z - 0.55f}, {0.26f, 0.18f, 0.26f})}, // A
            {1, make_box({c.x - 0.82f, c.y + 0.08f, c.z + 0.00f}, {0.26f, 0.18f, 0.26f})}, // B
            {2, make_box({c.x - 0.82f, c.y + 0.08f, c.z + 0.55f}, {0.26f, 0.18f, 0.26f})}, // Cin
            {3, make_box({c.x - 0.22f, c.y + 0.10f, c.z - 0.34f}, {0.38f, 0.22f, 0.32f})}, // XOR1
            {4, make_box({c.x - 0.22f, c.y + 0.10f, c.z + 0.34f}, {0.38f, 0.22f, 0.32f})}, // AND1
            {5, make_box({c.x + 0.38f, c.y + 0.10f, c.z - 0.42f}, {0.38f, 0.22f, 0.30f})}, // XOR2
            {6, make_box({c.x + 0.30f, c.y + 0.10f, c.z + 0.04f}, {0.34f, 0.20f, 0.28f})}, // AND2
            {7, make_box({c.x + 0.72f, c.y + 0.10f, c.z + 0.42f}, {0.38f, 0.22f, 0.30f})}, // OR1
        };
        for (const auto& gb : gboxes) {
            if (GetRayCollisionBox(ray, gb.box).hit) {
                hovered_logic_item_ = gb.id;
                hovered_ = ComponentId::FullAdderGates;
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    selected_logic_item_ = gb.id;
                    int bit = std::clamp(logic_.inspected_bit, 0, 3);
                    if (gb.id == 0) { // Direct 3D toggle of Input A!
                        logic_.input_a ^= static_cast<uint8_t>(1u << bit);
                        logic_.manual_mode = true;
                        logic_.evaluate();
                    } else if (gb.id == 1) { // Direct 3D toggle of Input B!
                        logic_.input_b ^= static_cast<uint8_t>(1u << bit);
                        logic_.manual_mode = true;
                        logic_.evaluate();
                    } else if (gb.id == 2) { // Carry-in by hand, also against the chain
                        logic_.toggle_carry_in(bit);
                        logic_.evaluate();
                    }
                }
                return true;
            }
        }
        return true;
    }

    // Every gate and pin of the flip-flop
    if (selected_ == ComponentId::FlipFlopGates && ff_open_ > 0.5f) {
        for (int i = 0; i < kFfItems; ++i) {
            const Vector3 at{kCpuDieCenter.x + kFf[i].x, kCpuDieCenter.y + 0.09f, kCpuDieCenter.z + kFf[i].z};
            if (!GetRayCollisionBox(ray, make_box(at, {0.25f, 0.20f, 0.25f})).hit) continue;
            hovered_logic_item_ = i;
            hovered_ = ComponentId::FlipFlopGates;
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                selected_logic_item_ = i;
                if (i == kFfD) logic_.toggle_d();
                if (i == kFfClk) logic_.toggle_clock();
            }
            return true;
        }
        return true;
    }

    // 0. Level 4C picking: 8 clickable nodes inside MmuInternals (0=VA, 1=TLB, 2=PML4, 3=PDPT, 4=PD, 5=PT, 6=PHYS_RAM, 7=SSD_SWAP)
    if (selected_ == ComponentId::MmuInternals && mmu_open_ > 0.5f) {
        const Vector3 c = kCpuDieCenter;
        struct MmuBox { int id; BoundingBox box; };
        const MmuBox mboxes[8] = {
            {0, make_box({c.x - 0.66f, c.y + 0.09f, c.z - 0.62f}, {0.54f, 0.20f, 0.34f})}, // VA (48-bit)
            {1, make_box({c.x + 0.28f, c.y + 0.10f, c.z - 0.62f}, {0.90f, 0.22f, 0.34f})}, // TLB Cache
            {2, make_box({c.x - 0.72f, c.y + 0.09f, c.z - 0.02f}, {0.38f, 0.20f, 0.34f})}, // PML4
            {3, make_box({c.x - 0.24f, c.y + 0.09f, c.z - 0.02f}, {0.38f, 0.20f, 0.34f})}, // PDPT
            {4, make_box({c.x + 0.24f, c.y + 0.09f, c.z - 0.02f}, {0.38f, 0.20f, 0.34f})}, // PD
            {5, make_box({c.x + 0.72f, c.y + 0.09f, c.z - 0.02f}, {0.38f, 0.20f, 0.34f})}, // PT (PTE)
            {6, make_box({c.x + 0.48f, c.y + 0.10f, c.z + 0.62f}, {0.82f, 0.22f, 0.36f})}, // PHYS RAM FRAME
            {7, make_box({c.x - 0.48f, c.y + 0.10f, c.z + 0.62f}, {0.82f, 0.22f, 0.36f})}, // NVMe SSD / SWAP
        };
        for (const auto& mb : mboxes) {
            if (GetRayCollisionBox(ray, mb.box).hit) {
                hovered_logic_item_ = mb.id;
                hovered_ = ComponentId::MmuInternals;
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    selected_logic_item_ = mb.id;
                    mmu_.selected_node = mb.id;
                }
                return true;
            }
        }
        return true; // Never fall through to CPU cores when clicking empty die space
    }
    return false;
}

void MotherboardScene::draw_gate_and_or_nand(Vector3 pos, float h, float scale, Color body, bool is_nand, bool hi) {
    // Classic IEEE D-shaped AND / NAND gate extruded in 3D (flat left, semicircular right nose)
    float s = scale;
    draw_block({pos.x - 0.07f * s, pos.y + h * 0.5f, pos.z}, 0.18f * s, h, 0.28f * s, body);
    draw_round({pos.x + 0.02f * s, pos.y, pos.z}, 0.14f * s, 0.14f * s, h, 24, body);
    if (hi) {
        DrawCubeWires({pos.x - 0.07f * s, pos.y + h * 0.5f, pos.z}, 0.19f * s, h + 0.01f, 0.29f * s, WHITE);
        DrawCylinderWires({pos.x + 0.02f * s, pos.y, pos.z}, 0.145f * s, 0.145f * s, h + 0.01f, 18, WHITE);
    }
    if (is_nand) {
        // Iconic 3D inversion bubble sphere at the output tip!
        Color bub = hi ? WHITE : Color{232, 240, 252, body.a};
        now().ball({pos.x + 0.195f * s, pos.y + h * 0.5f, pos.z}, 0.044f * s, bub, finish::data);
    }
}

void MotherboardScene::draw_gate_not(Vector3 pos, float h, float scale, Color body, bool hi) {
    // Classic IEEE right-pointing triangle Inverter + 3D inversion bubble sphere
    float s = scale;
    for (int i = 0; i < 6; ++i) {
        float t = static_cast<float>(i) / 5.0f;
        float x = pos.x - 0.11f * s + t * 0.20f * s;
        float w = (0.24f * (1.0f - t) + 0.03f) * s;
        draw_block({x, pos.y + h * 0.5f, pos.z}, 0.042f * s, h, w, body);
    }
    if (hi) {
        DrawCubeWires({pos.x - 0.01f * s, pos.y + h * 0.5f, pos.z}, 0.25f * s, h + 0.01f, 0.25f * s, WHITE);
    }
    Color bub = hi ? WHITE : Color{232, 240, 252, body.a};
    now().ball({pos.x + 0.135f * s, pos.y + h * 0.5f, pos.z}, 0.042f * s, bub, finish::data);
}

void MotherboardScene::draw_gate_or_or_xor(Vector3 pos, float h, float scale, Color body, bool is_xor, bool hi) {
    // Classic IEEE tapered curved-shield OR / XOR gate pointing right (+X)
    float s = scale;
    for (int i = 0; i < 6; ++i) {
        float t = static_cast<float>(i) / 5.0f;
        float x = pos.x - 0.12f * s + t * 0.28f * s;
        float w = (0.28f * std::sqrt(std::max(0.05f, 1.0f - t * t * 0.92f))) * s;
        draw_block({x, pos.y + h * 0.5f, pos.z}, 0.058f * s, h, w, body);
    }
    if (is_xor) {
        // Detached curved input bar on the left side (distinguishes XOR from OR)
        Color bar_col = hi ? WHITE : Color{215, 226, 245, body.a};
        draw_block({pos.x - 0.185f * s, pos.y + h * 0.5f, pos.z}, 0.032f * s, h * 0.92f, 0.27f * s, bar_col);
    }
    if (hi) {
        DrawCubeWires({pos.x + 0.01f * s, pos.y + h * 0.5f, pos.z}, 0.36f * s, h + 0.01f, 0.29f * s, WHITE);
    }
}

void MotherboardScene::draw_alu_internals(float alpha) const {
    const float a = alpha;
    const Vector3 c = kCpuDieCenter;

    auto bit_col = [&](bool high) {
        return ColorAlpha(high ? Color{106, 197, 231, 255} : Color{58, 57, 55, 255}, a);
    };

    // Row 1 (Top): Input A[3:0] (left) & Input B[3:0] (right) 4-bit latches
    for (int k = 0; k < 4; ++k) {
        int bit = 3 - k;
        bool va = ((logic_.input_a >> bit) & 1u) != 0;
        bool vb = ((logic_.input_b >> bit) & 1u) != 0;
        float ax = c.x - 0.84f + k * 0.21f;
        float bx = c.x + 0.16f + k * 0.21f;
        draw_block({ax, c.y + 0.06f * a, c.z - 0.74f}, 0.17f, 0.12f * a, 0.24f, bit_col(va));
        draw_block({bx, c.y + 0.06f * a, c.z - 0.74f}, 0.17f, 0.12f * a, 0.24f, bit_col(vb));
    }

    // Row 2 (Middle): 4x Clickable Full Adders (FA0..FA3) | Logic Unit | Barrel Shifter
    for (int k = 0; k < 4; ++k) {
        float fx = c.x - 0.80f + k * 0.30f;
        bool sum_hi = ((logic_.fa_sums >> k) & 1u) != 0;
        bool hi = (hovered_logic_item_ == k);
        Color fc = ColorAlpha(sum_hi ? Color{99, 172, 208, 255} : Color{86, 85, 82, 255}, a);
        draw_block({fx, c.y + 0.08f * a, c.z - 0.14f}, 0.24f, 0.16f * a, 0.34f, fc);
        DrawCubeWires({fx, c.y + 0.08f * a, c.z - 0.14f}, 0.25f, 0.17f * a, 0.35f, hi ? WHITE : ColorAlpha(SKYBLUE, 0.5f * a));
    }

    bool logic_active = (logic_.op == AluOp::And || logic_.op == AluOp::Or || logic_.op == AluOp::Xor);
    bool shift_active = (logic_.op == AluOp::Shl);
    draw_block({c.x + 0.42f, c.y + 0.075f * a, c.z - 0.14f}, 0.34f, 0.15f * a, 0.34f,
             ColorAlpha(logic_active ? Color{159, 137, 208, 255} : Color{68, 67, 65, 255}, a));
    draw_block({c.x + 0.84f, c.y + 0.075f * a, c.z - 0.14f}, 0.34f, 0.15f * a, 0.34f,
             ColorAlpha(shift_active ? Color{94, 173, 151, 255} : Color{38, 56, 54, 255}, a));

    // Row 3: Output Multiplexer (MUX)
    draw_block({c.x, c.y + 0.07f * a, c.z + 0.34f}, 1.38f, 0.14f * a, 0.24f, ColorAlpha(Color{199, 165, 107, 255}, a));

    // Row 4 (Bottom): Output Result[3:0] (left) & Status Flags [ZF, CF, SF, OF] (right)
    for (int k = 0; k < 4; ++k) {
        int bit = 3 - k;
        bool vr = ((logic_.result >> bit) & 1u) != 0;
        float rx = c.x - 0.84f + k * 0.21f;
        draw_block({rx, c.y + 0.065f * a, c.z + 0.78f}, 0.17f, 0.13f * a, 0.22f,
                 ColorAlpha(vr ? Color{100, 195, 166, 255} : Color{54, 53, 52, 255}, a));
    }
    const bool flags[4] = {logic_.flag_zero, logic_.flag_carry, logic_.flag_sign, logic_.flag_overflow};
    for (int f = 0; f < 4; ++f) {
        float fx = c.x + 0.16f + f * 0.21f;
        draw_block({fx, c.y + 0.06f * a, c.z + 0.78f}, 0.17f, 0.12f * a, 0.22f,
                 ColorAlpha(flags[f] ? Color{219, 154, 110, 255} : Color{52, 51, 50, 255}, a));
    }
}

void MotherboardScene::draw_register_internals(float alpha) const {
    const float a = alpha;
    const Vector3 c = kCpuDieCenter;

    // Shared Clock Distribution Spine on left edge
    draw_block({c.x - 0.96f, c.y + 0.04f * a, c.z}, 0.08f, 0.08f * a, 1.72f,
             ColorAlpha(logic_.clk_high ? Color{228, 196, 113, 255} : Color{72, 62, 42, 255}, a));

    // 4 Registers (RAX, RBX, RIP, RSP) x 8 D-Flip-Flop Bit Cells = 32 individually clickable Flip-Flops!
    for (int r = 0; r < 4; ++r) {
        for (int b = 0; b < 8; ++b) {
            int bit = 7 - b;
            bool val = ((logic_.regs[r] >> bit) & 1u) != 0;
            bool hi = (hovered_logic_item_ == r * 8 + bit);
            float bx = c.x - 0.72f + b * 0.21f;
            float bz = c.z - 0.62f + r * 0.42f;
            float h = (val ? 0.15f : 0.07f) * a + (hi ? 0.04f : 0.0f);
            Color col = ColorAlpha(val ? Color{103, 188, 223, 255} : Color{56, 55, 53, 255}, a);
            draw_block({bx, c.y + h * 0.5f, bz}, 0.16f, h, 0.24f, col);
            if (hi) {
                DrawCubeWires({bx, c.y + h * 0.5f, bz}, 0.18f, h + 0.01f, 0.26f, WHITE);
            }
        }
    }
}

void MotherboardScene::draw_mmu_internals(float alpha) const {
    const float a = alpha;
    const Vector3 c = kCpuDieCenter;
    const bool is_hit = mmu_.scenario == MmuScenario::TlbHit, is_miss = mmu_.scenario == MmuScenario::TlbMiss;
    const bool fault = is_fault(mmu_.scenario), from_disk = mmu_.scenario == MmuScenario::HardFault;
    const float pulse = 0.5f + 0.5f * std::sin(anim_time_ * 6.0f);

    auto draw_node = [&](int id, Vector3 pos, Vector3 sz, Color col, bool active_glow) {
        bool hi = (hovered_logic_item_ == id || mmu_.selected_node == id);
        float h = (sz.y + (active_glow ? 0.03f * pulse : 0.0f) + (hi ? 0.03f : 0.0f)) * a;
        draw_block({pos.x, c.y + h * 0.5f, pos.z}, sz.x, h, sz.z, ColorAlpha(col, a));
        if (hi || active_glow) {
            DrawCubeWires({pos.x, c.y + h * 0.5f, pos.z}, sz.x + 0.02f, h + 0.01f, sz.z + 0.02f,
                          hi ? WHITE : ColorAlpha(col, 0.85f * a));
        }
    };

    // 0: Virtual Address (48-bit Canonical VA)
    draw_node(0, {c.x - 0.66f, 0.0f, c.z - 0.62f}, {0.52f, 0.15f, 0.32f}, {103, 188, 223, 255}, true);

    // 1: TLB Associative Cache (Green on Hit, Amber/Orange on Miss)
    Color tlb_col = is_hit ? Color{93, 196, 158, 255} : Color{219, 158, 106, 255};
    draw_node(1, {c.x + 0.28f, 0.0f, c.z - 0.62f}, {0.88f, 0.17f, 0.32f}, tlb_col, true);

    // 2..5: 4-Level x86-64 Page Table Walk (PML4 -> PDPT -> PD -> PT)
    const bool walk_active = (is_miss || fault);
    Color walk_dim{62, 61, 59, 255};
    Color walk_on{159, 137, 208, 255};
    draw_node(2, {c.x - 0.72f, 0.0f, c.z - 0.02f}, {0.36f, 0.14f, 0.32f}, walk_active ? walk_on : walk_dim, walk_active);
    draw_node(3, {c.x - 0.24f, 0.0f, c.z - 0.02f}, {0.36f, 0.14f, 0.32f}, walk_active ? walk_on : walk_dim, walk_active);
    draw_node(4, {c.x + 0.24f, 0.0f, c.z - 0.02f}, {0.36f, 0.14f, 0.32f}, walk_active ? walk_on : walk_dim, walk_active);
    Color pt_col = fault ? Color{219, 122, 115, 255} : (is_miss ? Color{97, 186, 173, 255} : walk_dim);
    draw_node(5, {c.x + 0.72f, 0.0f, c.z - 0.02f}, {0.36f, 0.15f, 0.32f}, pt_col, walk_active);

    // 6: Physical RAM Frame (Destination)
    Color ram_col = is_hit ? Color{93, 196, 158, 255} : Color{111, 197, 231, 255};
    draw_node(6, {c.x + 0.48f, 0.0f, c.z + 0.62f}, {0.80f, 0.17f, 0.34f}, ram_col, true);

    // 7: Disk: only a hard fault goes there
    Color ssd_col = from_disk ? Color{225, 144, 108, 255} : Color{56, 55, 53, 255};
    draw_node(7, {c.x - 0.48f, 0.0f, c.z + 0.62f}, {0.80f, 0.16f, 0.34f}, ssd_col, from_disk);
}

void MotherboardScene::draw_full_adder_gates(float alpha) const {
    const float a = alpha;
    const Vector3 c = kCpuDieCenter;

    int bit = std::clamp(logic_.inspected_bit, 0, 3);
    bool in_a = ((logic_.input_a >> bit) & 1u) != 0;
    const uint8_t b_eff = logic_.adder_b();
    bool in_b = ((b_eff >> bit) & 1u) != 0;
    bool cin = logic_.carry_in(bit);

    bool xor1 = in_a ^ in_b;
    bool sum  = xor1 ^ cin;
    bool and1 = in_a && in_b;
    bool and2 = xor1 && cin;
    bool cout = and1 || and2;

    auto gcol = [&](bool high, Color on_c) {
        return ColorAlpha(high ? on_c : Color{68, 67, 65, 255}, a);
    };
    auto draw_pad = [&](int id, Vector3 pos, Color col) {
        bool hi = (hovered_logic_item_ == id || selected_logic_item_ == id);
        float h = (0.12f + (hi ? 0.03f : 0.0f)) * a;
        draw_block({pos.x, c.y + h * 0.5f, pos.z}, 0.22f, h, 0.22f, col);
        if (hi) DrawCubeWires({pos.x, c.y + h * 0.5f, pos.z}, 0.24f, h + 0.01f, 0.24f, WHITE);
    };

    // Input Pads: A (0), B (1), Cin (2)
    draw_pad(0, {c.x - 0.82f, 0.0f, c.z - 0.55f}, gcol(in_a, {106, 197, 231, 255}));
    draw_pad(1, {c.x - 0.82f, 0.0f, c.z + 0.00f}, gcol(in_b, {106, 197, 231, 255}));
    draw_pad(2, {c.x - 0.82f, 0.0f, c.z + 0.55f}, gcol(cin,  {223, 183, 111, 255}));

    // Real 3D Logic Gate Shapes!
    auto is_hi = [&](int id) { return hovered_logic_item_ == id || selected_logic_item_ == id; };
    draw_gate_or_or_xor({c.x - 0.22f, c.y, c.z - 0.34f}, 0.16f * a, 1.05f, gcol(xor1, {159, 137, 208, 255}), true,  is_hi(3)); // XOR1
    draw_gate_and_or_nand({c.x - 0.22f, c.y, c.z + 0.34f}, 0.16f * a, 1.05f, gcol(and1, {94, 173, 151, 255}), false, is_hi(4)); // AND1
    draw_gate_or_or_xor({c.x + 0.38f, c.y, c.z - 0.42f}, 0.16f * a, 1.00f, gcol(sum,  {100, 195, 166, 255}), true,  is_hi(5)); // XOR2 (Sum)
    draw_gate_and_or_nand({c.x + 0.30f, c.y, c.z + 0.04f}, 0.15f * a, 0.96f, gcol(and2, {94, 173, 151, 255}), false, is_hi(6)); // AND2
    draw_gate_or_or_xor({c.x + 0.72f, c.y, c.z + 0.42f}, 0.16f * a, 1.00f, gcol(cout, {219, 154, 110, 255}), false, is_hi(7)); // OR1 (Cout)
}

void MotherboardScene::draw_flip_flop_gates(float alpha) const {
    const auto level = ff_levels(logic_);
    for (int i = 0; i < kFfItems; ++i) {
        const FfSpec& f = kFf[i];
        const Vector3 at{kCpuDieCenter.x + f.x, kCpuDieCenter.y, kCpuDieCenter.z + f.z};
        const bool hi = hovered_logic_item_ == i || selected_logic_item_ == i;
        const Color col = ColorAlpha(level[static_cast<size_t>(i)] ? f.color : Color{68, 67, 65, 255}, alpha);
        if (f.shape == FfSpec::Nand) {
            draw_gate_and_or_nand(at, 0.15f * alpha, 0.72f, col, true, hi);
        } else if (f.shape == FfSpec::Not) {
            draw_gate_not(at, 0.13f * alpha, 0.72f, col, hi);
        } else {
            const float h = (0.12f + (hi ? 0.03f : 0.0f)) * alpha;
            draw_block({at.x, at.y + h * 0.5f, at.z}, 0.18f, h, 0.18f, col);
            if (hi) DrawCubeWires({at.x, at.y + h * 0.5f, at.z}, 0.20f, h + 0.01f, 0.20f, WHITE);
        }
    }
}

void MotherboardScene::draw_logic_wires() const {
    const Vector3 c = kCpuDieCenter;

    auto wire = [&](Vector3 p1, Vector3 p2, bool high, float alpha) {
        Color col = high ? ColorAlpha(Color{106, 206, 232, 255}, alpha) : ColorAlpha(Color{70, 69, 67, 200}, alpha);
        DrawLine3D(p1, p2, col);
        if (high && alpha > 0.65f) {
            draw_data_packets(p1, p2, 0.85f, 1, ColorAlpha(Color{162, 222, 237, 255}, alpha), 0.022f);
        }
    };

    if (alu_open_ > 0.45f) {
        const float y = c.y + 0.09f * alu_open_;
        for (int k = 0; k < 3; ++k) {
            bool carry = ((logic_.fa_carries >> k) & 1u) != 0;
            float x1 = c.x - 0.80f + k * 0.30f + 0.12f;
            float x2 = c.x - 0.80f + (k + 1) * 0.30f - 0.12f;
            wire({x1, y, c.z - 0.14f}, {x2, y, c.z - 0.14f}, carry, alu_open_);
        }
        wire({c.x - 0.52f, y, c.z - 0.60f}, {c.x - 0.52f, y, c.z - 0.32f}, logic_.input_a != 0, alu_open_);
        wire({c.x + 0.48f, y, c.z - 0.60f}, {c.x + 0.48f, y, c.z - 0.32f}, logic_.input_b != 0, alu_open_);
        wire({c.x - 0.35f, y, c.z + 0.04f}, {c.x - 0.35f, y, c.z + 0.22f}, logic_.op == AluOp::Add || logic_.op == AluOp::Sub, alu_open_);
        wire({c.x + 0.42f, y, c.z + 0.04f}, {c.x + 0.42f, y, c.z + 0.22f}, logic_.op == AluOp::And || logic_.op == AluOp::Or || logic_.op == AluOp::Xor, alu_open_);
        wire({c.x + 0.84f, y, c.z + 0.04f}, {c.x + 0.60f, y, c.z + 0.22f}, logic_.op == AluOp::Shl, alu_open_);
        wire({c.x - 0.52f, y, c.z + 0.46f}, {c.x - 0.52f, y, c.z + 0.66f}, logic_.result != 0, alu_open_);
    }
    if (fa_open_ > 0.45f) {
        const float y = c.y + 0.09f * fa_open_;
        int bit = std::clamp(logic_.inspected_bit, 0, 3);
        bool in_a = ((logic_.input_a >> bit) & 1u) != 0;
        const uint8_t b_eff = logic_.adder_b();
        bool in_b = ((b_eff >> bit) & 1u) != 0;
        bool cin = logic_.carry_in(bit);
        bool xor1 = in_a ^ in_b;
        bool and1 = in_a && in_b;
        bool and2 = xor1 && cin;

        wire({c.x - 0.70f, y, c.z - 0.55f}, {c.x - 0.40f, y, c.z - 0.38f}, in_a, fa_open_);
        wire({c.x - 0.70f, y, c.z + 0.00f}, {c.x - 0.40f, y, c.z - 0.30f}, in_b, fa_open_);
        wire({c.x - 0.70f, y, c.z - 0.55f}, {c.x - 0.40f, y, c.z + 0.30f}, in_a, fa_open_);
        wire({c.x - 0.70f, y, c.z + 0.00f}, {c.x - 0.40f, y, c.z + 0.38f}, in_b, fa_open_);
        wire({c.x - 0.04f, y, c.z - 0.34f}, {c.x + 0.20f, y, c.z - 0.42f}, xor1, fa_open_);
        wire({c.x - 0.04f, y, c.z - 0.34f}, {c.x + 0.14f, y, c.z + 0.04f}, xor1, fa_open_);
        wire({c.x - 0.70f, y, c.z + 0.55f}, {c.x + 0.20f, y, c.z - 0.38f}, cin,  fa_open_);
        wire({c.x - 0.70f, y, c.z + 0.55f}, {c.x + 0.14f, y, c.z + 0.08f}, cin,  fa_open_);
        wire({c.x - 0.04f, y, c.z + 0.34f}, {c.x + 0.54f, y, c.z + 0.42f}, and1, fa_open_);
        wire({c.x + 0.46f, y, c.z + 0.04f}, {c.x + 0.54f, y, c.z + 0.38f}, and2, fa_open_);
    }
    if (ff_open_ > 0.45f) {
        const auto level = ff_levels(logic_);
        const float y = c.y + 0.09f * ff_open_;
        auto at = [&](float x, float z) { return Vector3{c.x + x, y, c.z + z}; };
        // From the output of one item to the upper (-1) or lower (+1) input of another
        auto link = [&](FfItem from, FfItem to, float input) {
            const float out = kFf[from].shape == FfSpec::Pad ? 0.09f : 0.16f, in = kFf[to].shape == FfSpec::Nand ? 0.12f : 0.10f;
            wire(at(kFf[from].x + out, kFf[from].z), at(kFf[to].x - in, kFf[to].z + 0.06f * input), level[from], ff_open_);
        };
        link(kFfD, kFfM1, -1);
        link(kFfD, kFfNotD, 0);
        link(kFfNotD, kFfM2, -1);
        link(kFfClk, kFfNotClk, 0);
        link(kFfNotClk, kFfM1, 1); // The first latch listens while the clock is low ...
        link(kFfNotClk, kFfM2, 1);
        const bool clk = level[kFfClk]; // ... the second one while it is high. This line runs in front of all gates.
        wire(at(-0.92f, 0.79f), at(-0.92f, 0.88f), clk, ff_open_);
        wire(at(-0.92f, 0.88f), at(0.14f, 0.88f), clk, ff_open_);
        wire(at(0.14f, 0.88f), at(0.18f, 0.22f), clk, ff_open_);
        wire(at(0.14f, 0.88f), at(0.18f, -0.40f), clk, ff_open_);
        link(kFfM1, kFfM3, -1);
        link(kFfM2, kFfM4, 1);
        link(kFfM3, kFfM4, -1);
        link(kFfM4, kFfM3, 1);
        link(kFfM3, kFfS1, -1);
        link(kFfM4, kFfS2, -1);
        link(kFfS1, kFfS3, -1);
        link(kFfS2, kFfS4, 1);
        link(kFfS3, kFfS4, -1);
        link(kFfS4, kFfS3, 1);
        link(kFfS3, kFfQ, 0);
        link(kFfS4, kFfQn, 0);
    }
    if (mmu_open_ > 0.45f) {
        const float y = c.y + 0.10f * mmu_open_;
        const bool is_hit = mmu_.scenario == MmuScenario::TlbHit, is_miss = mmu_.scenario == MmuScenario::TlbMiss;
        const bool walk = is_miss || is_fault(mmu_.scenario);

        // VA -> TLB (always active)
        wire({c.x - 0.40f, y, c.z - 0.62f}, {c.x - 0.16f, y, c.z - 0.62f}, true, mmu_open_);

        // Fast-path: TLB Hit -> PHYS RAM directly (bypasses Page Table!)
        if (is_hit) {
            Color hit_c = ColorAlpha(Color{99, 216, 174, 255}, mmu_open_);
            DrawLine3D({c.x + 0.52f, y, c.z - 0.46f}, {c.x + 0.52f, y, c.z + 0.45f}, hit_c);
            draw_data_packets({c.x + 0.52f, y, c.z - 0.46f}, {c.x + 0.52f, y, c.z + 0.45f}, 1.2f, 2, hit_c, 0.028f);
        }

        // Page Table Walk: TLB Miss -> PML4 -> PDPT -> PD -> PT
        wire({c.x - 0.05f, y, c.z - 0.46f}, {c.x - 0.72f, y, c.z - 0.18f}, walk, mmu_open_);
        wire({c.x - 0.54f, y, c.z - 0.02f}, {c.x - 0.42f, y, c.z - 0.02f}, walk, mmu_open_);
        wire({c.x - 0.06f, y, c.z - 0.02f}, {c.x + 0.06f, y, c.z - 0.02f}, walk, mmu_open_);
        wire({c.x + 0.42f, y, c.z - 0.02f}, {c.x + 0.54f, y, c.z - 0.02f}, walk, mmu_open_);

        // PT (P=1) -> PHYS RAM (on TLB Miss)
        wire({c.x + 0.72f, y, c.z + 0.14f}, {c.x + 0.64f, y, c.z + 0.45f}, is_miss, mmu_open_);

        // Soft fault: the OS finds the page in memory, or zeroes a free one, and enters it in the table
        if (mmu_.scenario == MmuScenario::SoftFault) {
            const Color soft = ColorAlpha(Color{228, 196, 113, 255}, mmu_open_);
            draw_data_packets({c.x + 0.72f, y, c.z + 0.14f}, {c.x + 0.64f, y, c.z + 0.45f}, 1.0f, 2, soft, 0.028f);
        }
        // Hard fault: the page comes from a disk first
        if (mmu_.scenario == MmuScenario::HardFault) {
            Color flt_c = ColorAlpha(Color{228, 145, 109, 255}, mmu_open_);
            DrawLine3D({c.x + 0.60f, y, c.z + 0.14f}, {c.x - 0.35f, y, c.z + 0.45f}, flt_c);
            draw_data_packets({c.x + 0.60f, y, c.z + 0.14f}, {c.x - 0.35f, y, c.z + 0.45f}, 1.0f, 2, flt_c, 0.028f);
            DrawLine3D({c.x - 0.08f, y, c.z + 0.62f}, {c.x + 0.08f, y, c.z + 0.62f}, flt_c);
            draw_data_packets({c.x - 0.08f, y, c.z + 0.62f}, {c.x + 0.08f, y, c.z + 0.62f}, 1.1f, 2, ColorAlpha(Color{113, 208, 237, 255}, mmu_open_), 0.028f);
        }
    }
}

// Returns true when one of these views is open and has its labels
bool MotherboardScene::draw_logic_labels(const PillFn& pill) const {
    auto draw_pill = [&](Vector3 at, const char* text, Color color, bool hi = false) { pill(at, text, color, hi); };
    // Level 4 & 5 Digital Logic Labels (using independent smooth open states!)
    if (alu_open_ > 0.72f && selected_ == ComponentId::AluInternals) {
        const Vector3 c = kCpuDieCenter;
        draw_pill({c.x - 0.52f, c.y + 0.18f, c.z - 0.74f}, "INPUT A", {106, 197, 231, 255});
        draw_pill({c.x + 0.48f, c.y + 0.18f, c.z - 0.74f}, "INPUT B", {106, 197, 231, 255});
        for (int k = 0; k < 4; ++k) {
            char fn[24];
            std::snprintf(fn, sizeof(fn), logic_.carry_in_forced(k) ? "FA%d (Cin elle)" : "FA%d", k);
            draw_pill({c.x - 0.80f + k * 0.30f, c.y + 0.22f, c.z - 0.14f}, fn, {99, 172, 208, 255}, hovered_logic_item_ == k);
        }
        draw_pill({c.x + 0.42f, c.y + 0.22f, c.z - 0.14f}, "LOGIC", {159, 137, 208, 255}, hovered_logic_item_ == 4 || selected_logic_item_ == 4);
        draw_pill({c.x + 0.84f, c.y + 0.22f, c.z - 0.14f}, "SHL",   {94, 173, 151, 255}, hovered_logic_item_ == 5 || selected_logic_item_ == 5);
        draw_pill({c.x,         c.y + 0.20f, c.z + 0.34f}, "MUX",   {199, 165, 107, 255}, hovered_logic_item_ == 6 || selected_logic_item_ == 6);
        draw_pill({c.x - 0.52f, c.y + 0.18f, c.z + 0.78f}, "RESULT", {100, 195, 166, 255});
        draw_pill({c.x + 0.48f, c.y + 0.18f, c.z + 0.78f}, "ZF CF SF OF", {219, 154, 110, 255});
        return true;
    }
    if (reg_open_ > 0.72f && selected_ == ComponentId::RegisterInternals) {
        const Vector3 c = kCpuDieCenter;
        const char* rnames[4] = {"RAX", "RBX", "RIP", "RSP"};
        draw_pill({c.x - 0.96f, c.y + 0.16f, c.z - 0.94f}, "CLK", {228, 196, 113, 255});
        for (int r = 0; r < 4; ++r) {
            char rb[24];
            std::snprintf(rb, sizeof(rb), "%s 0x%02X", rnames[r], logic_.regs[r]);
            draw_pill({c.x + 0.96f, c.y + 0.18f, c.z - 0.62f + r * 0.42f}, rb, {103, 188, 223, 255});
        }
        return true;
    }
    if (mmu_open_ > 0.72f && selected_ == ComponentId::MmuInternals) {
        const Vector3 c = kCpuDieCenter;
        auto mhi = [&](int id) { return hovered_logic_item_ == id || mmu_.selected_node == id; };
        const char* tlb_txt = (mmu_.scenario == MmuScenario::TlbHit) ? "TLB: HIT" : "TLB: MISS";
        const char* pt_txt  = !mmu_.page_present ? "PT (P=0, #PF)" : "PT (P=1)";
        draw_pill({c.x - 0.66f, c.y + 0.22f, c.z - 0.62f}, "VA (48-bit)",    {103, 188, 223, 255}, mhi(0));
        draw_pill({c.x + 0.28f, c.y + 0.24f, c.z - 0.62f}, tlb_txt,          mmu_.tlb_hit ? Color{93, 196, 158, 255} : Color{219, 158, 106, 255}, mhi(1));
        draw_pill({c.x - 0.72f, c.y + 0.21f, c.z - 0.02f}, "PML4",           {159, 137, 208, 255}, mhi(2));
        draw_pill({c.x - 0.24f, c.y + 0.21f, c.z - 0.02f}, "PDPT",           {159, 137, 208, 255}, mhi(3));
        draw_pill({c.x + 0.24f, c.y + 0.21f, c.z - 0.02f}, "PD",             {159, 137, 208, 255}, mhi(4));
        draw_pill({c.x + 0.72f, c.y + 0.22f, c.z - 0.02f}, pt_txt,           mmu_.page_present ? Color{97, 186, 173, 255} : Color{219, 122, 115, 255}, mhi(5));
        draw_pill({c.x + 0.48f, c.y + 0.24f, c.z + 0.62f}, "PHYS RAM FRAME", {111, 197, 231, 255}, mhi(6));
        draw_pill({c.x - 0.48f, c.y + 0.24f, c.z + 0.62f}, "DISK",{225, 144, 108, 255}, mhi(7));
        return true;
    }
    if (fa_open_ > 0.72f && selected_ == ComponentId::FullAdderGates) {
        const Vector3 c = kCpuDieCenter;
        draw_pill({c.x - 0.82f, c.y + 0.18f, c.z - 0.55f}, "A",          {106, 197, 231, 255}, hovered_logic_item_ == 0 || selected_logic_item_ == 0);
        draw_pill({c.x - 0.82f, c.y + 0.18f, c.z + 0.00f}, "B",          {106, 197, 231, 255}, hovered_logic_item_ == 1 || selected_logic_item_ == 1);
        draw_pill({c.x - 0.82f, c.y + 0.18f, c.z + 0.55f}, logic_.carry_in_forced(std::clamp(logic_.inspected_bit, 0, 3)) ? "Cin (elle)" : "Cin", {223, 183, 111, 255}, hovered_logic_item_ == 2 || selected_logic_item_ == 2);
        draw_pill({c.x - 0.22f, c.y + 0.22f, c.z - 0.34f}, "XOR1",       {159, 137, 208, 255}, hovered_logic_item_ == 3 || selected_logic_item_ == 3);
        draw_pill({c.x - 0.22f, c.y + 0.22f, c.z + 0.34f}, "AND1",       {94, 173, 151, 255}, hovered_logic_item_ == 4 || selected_logic_item_ == 4);
        draw_pill({c.x + 0.38f, c.y + 0.22f, c.z - 0.42f}, "XOR2 (Sum)", {100, 195, 166, 255}, hovered_logic_item_ == 5 || selected_logic_item_ == 5);
        draw_pill({c.x + 0.30f, c.y + 0.22f, c.z + 0.04f}, "AND2",       {94, 173, 151, 255}, hovered_logic_item_ == 6 || selected_logic_item_ == 6);
        draw_pill({c.x + 0.72f, c.y + 0.22f, c.z + 0.42f}, "OR1 (Cout)", {219, 154, 110, 255}, hovered_logic_item_ == 7 || selected_logic_item_ == 7);
        return true;
    }
    if (ff_open_ > 0.72f && selected_ == ComponentId::FlipFlopGates) {
        const Vector3 c = kCpuDieCenter;
        for (int i = 0; i < kFfItems; ++i) {
            draw_pill({c.x + kFf[i].x, c.y + 0.20f, c.z + kFf[i].z}, kFf[i].label, kFf[i].color, hovered_logic_item_ == i || selected_logic_item_ == i);
        }
        const Color open{100, 195, 166, 255}, closed{110, 108, 104, 255};
        draw_pill({c.x - 0.21f, c.y + 0.20f, c.z - 0.80f}, logic_.clk_high ? "1. mandal: kapalı" : "1. mandal: D'yi izliyor", logic_.clk_high ? closed : open);
        draw_pill({c.x + 0.50f, c.y + 0.20f, c.z - 0.80f}, logic_.clk_high ? "2. mandal: 1.'yi izliyor" : "2. mandal: saklıyor", logic_.clk_high ? open : closed);
        return true;
    }
    return false;
}

void MotherboardScene::update_logic(float dt, const SystemSnapshot& snap) {
    // Animate MMU/TLB address translation wave when inside MmuInternals
    if (selected_ == ComponentId::MmuInternals) {
        mmu_.anim_progress += dt * 0.38f;
        if (mmu_.anim_progress >= 1.0f) {
            mmu_.anim_progress = 0.0f;
            if (!mmu_.manual_mode) {
                trigger_mmu_scenario(next_mmu_scenario(++mmu_.cycle, snap.ram.page_faults_per_sec, snap.ram.hard_faults_per_sec), snap);
            }
        }
    }

    // Live mode: one step every 1.6 to 2.4 s, faster the busier the chosen core is
    if (selected_ != ComponentId::AluInternals && selected_ != ComponentId::RegisterInternals &&
        selected_ != ComponentId::FullAdderGates && selected_ != ComponentId::FlipFlopGates) return;
    logic_clk_accum_ += dt;
    if (logic_.manual_mode) {
        if (logic_clk_accum_ > 0.28f && logic_.clk_high && !logic_.clk_held) logic_.set_clock(false); // End of a pulse
        return;
    }
    const size_t core = selected_cpu_core_ >= 0 ? static_cast<size_t>(selected_cpu_core_) : 0;
    const float load = core < snap.cpu.cores.size() ? std::clamp(snap.cpu.cores[core].usage_pct / 100.0f, 0.1f, 1.0f) : 0.3f;
    const float period = 2.40f - load * 0.80f;
    if (logic_clk_accum_ >= period) {
        step_logic();
    } else if (logic_clk_accum_ >= period * 0.45f && logic_.clk_high) {
        logic_.set_clock(false);
    }
}

void MotherboardScene::step_logic() {
    logic_clk_accum_ = 0.0f; // A pulse starts now
    logic_.step_clock();
}

} // namespace mb
