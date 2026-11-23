#include "scene/motherboard_scene.hpp"

#include "raymath.h"

#include <algorithm>
#include <cmath>

namespace mb {

namespace {
BoundingBox make_box(Vector3 center, Vector3 size) {
    Vector3 half{size.x * 0.5f, size.y * 0.5f, size.z * 0.5f};
    return BoundingBox{
        Vector3{center.x - half.x, center.y - half.y, center.z - half.z},
        Vector3{center.x + half.x, center.y + half.y, center.z + half.z}
    };
}
} // namespace

MotherboardScene::MotherboardScene() {
    camera_.up = Vector3{0.0f, 1.0f, 0.0f};
    camera_.fovy = 42.0f;
    camera_.projection = CAMERA_PERSPECTIVE;
    camera_.target = desired_target_;
    camera_.position = Vector3{9.0f, 9.5f, 9.5f};

    pick_boxes_ = {
        {ComponentId::Cpu,     make_box({-1.6f, 0.45f, -1.6f}, {2.7f, 0.7f, 2.7f})},
        {ComponentId::Ram,     make_box({ 2.4f, 0.90f, -1.6f}, {2.6f, 1.6f, 4.4f})},
        {ComponentId::Gpu,     make_box({-1.2f, 0.70f,  2.4f}, {6.6f, 1.1f, 2.0f})},
        {ComponentId::Ssd,     make_box({-1.2f, 0.35f,  0.55f}, {3.6f, 0.4f, 1.0f})},
        {ComponentId::Chipset, make_box({ 3.3f, 0.45f,  2.4f}, {2.2f, 0.7f, 2.2f})},
    };

    focus_component(ComponentId::Motherboard);
}

void MotherboardScene::focus_component(ComponentId id) {
    selected_ = id;
    switch (id) {
        case ComponentId::Cpu:
            desired_target_ = {-1.6f, 0.45f, -1.6f};
            desired_distance_ = 5.2f;
            break;
        case ComponentId::Ram:
            desired_target_ = {2.4f, 1.1f, -1.6f};
            desired_distance_ = 6.2f;
            break;
        case ComponentId::Gpu:
            desired_target_ = {-1.2f, 0.65f, 2.4f};
            desired_distance_ = 6.8f;
            break;
        case ComponentId::Ssd:
            desired_target_ = {-1.2f, 0.35f, 0.55f};
            desired_distance_ = 4.6f;
            break;
        case ComponentId::Chipset:
            desired_target_ = {3.3f, 0.45f, 2.4f};
            desired_distance_ = 5.2f;
            break;
        case ComponentId::Motherboard:
        default:
            selected_ = ComponentId::Motherboard;
            desired_target_ = {0.4f, 0.25f, 0.2f};
            desired_distance_ = 14.5f;
            break;
    }
}

void MotherboardScene::update(float dt, const SystemSnapshot& /*snap*/, bool ui_wants_mouse, bool ui_wants_keyboard) {
    anim_time_ += dt;
    update_camera(dt, ui_wants_mouse, ui_wants_keyboard);
    update_picking(ui_wants_mouse);
}

void MotherboardScene::update_camera(float dt, bool ui_wants_mouse, bool ui_wants_keyboard) {
    if (!ui_wants_keyboard) {
        if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_ZERO)) focus_component(ComponentId::Motherboard);
        if (IsKeyPressed(KEY_ONE))   focus_component(ComponentId::Cpu);
        if (IsKeyPressed(KEY_TWO))   focus_component(ComponentId::Ram);
        if (IsKeyPressed(KEY_THREE)) focus_component(ComponentId::Gpu);
        if (IsKeyPressed(KEY_FOUR))  focus_component(ComponentId::Ssd);
        if (IsKeyPressed(KEY_FIVE))  focus_component(ComponentId::Chipset);
    }

    if (!ui_wants_mouse) {
        if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) {
            Vector2 delta = GetMouseDelta();
            orbit_yaw_ -= delta.x * 0.006f;
            orbit_pitch_ = std::clamp(orbit_pitch_ + delta.y * 0.006f, 0.22f, 1.45f);
        }
        float wheel = GetMouseWheelMove();
        if (std::abs(wheel) > 0.001f) {
            desired_distance_ = std::clamp(desired_distance_ - wheel * 0.9f, 3.0f, 22.0f);
        }
    }

    float smooth = 1.0f - std::exp(-7.5f * dt);
    camera_.target = Vector3Lerp(camera_.target, desired_target_, smooth);
    orbit_distance_ = Lerp(orbit_distance_, desired_distance_, smooth);

    Vector3 desired_pos{
        camera_.target.x + orbit_distance_ * std::cos(orbit_pitch_) * std::sin(orbit_yaw_),
        camera_.target.y + orbit_distance_ * std::sin(orbit_pitch_),
        camera_.target.z + orbit_distance_ * std::cos(orbit_pitch_) * std::cos(orbit_yaw_)
    };
    camera_.position = Vector3Lerp(camera_.position, desired_pos, smooth);
}

void MotherboardScene::update_picking(bool ui_wants_mouse) {
    hovered_ = ComponentId::None;
    if (ui_wants_mouse) return;

    Ray ray = GetScreenToWorldRay(GetMousePosition(), camera_);
    float best_dist = 1e9f;
    ComponentId best_id = ComponentId::None;

    for (const auto& item : pick_boxes_) {
        RayCollision hit = GetRayCollisionBox(ray, item.box);
        if (hit.hit && hit.distance < best_dist) {
            best_dist = hit.distance;
            best_id = item.id;
        }
    }

    hovered_ = best_id;
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && best_id != ComponentId::None) {
        focus_component(best_id);
    }
}

Color MotherboardScene::heat_color(float temp_c, float min_t, float max_t) {
    float t = std::clamp((temp_c - min_t) / std::max(1.0f, max_t - min_t), 0.0f, 1.0f);
    unsigned char r = static_cast<unsigned char>(35 + t * 215);
    unsigned char g = static_cast<unsigned char>(190 - std::abs(t - 0.45f) * 210);
    unsigned char b = static_cast<unsigned char>(210 - t * 185);
    return Color{r, g, b, 255};
}

Color MotherboardScene::ram_block_color(RamBlockKind kind, float pulse) {
    switch (kind) {
        case RamBlockKind::Kernel:      return Color{168, 85, 247, 255};   // Purple
        case RamBlockKind::Application: return Color{56, 189, 248, 255};   // Sky Cyan
        case RamBlockKind::PageCache:   return Color{52, 211, 153, 255};   // Emerald
        case RamBlockKind::HotFault: {
            unsigned char g = static_cast<unsigned char>(140 + 105 * pulse);
            return Color{255, g, 45, 255};                                 // Pulsing Amber/Orange
        }
        case RamBlockKind::Free:
        default:                        return Color{38, 48, 66, 210};     // Dark Slate
    }
}

void MotherboardScene::draw_data_packets(Vector3 start, Vector3 end, float speed, int count, Color color) const {
    DrawLine3D(start, end, ColorAlpha(color, 0.35f));
    for (int i = 0; i < count; ++i) {
        float phase = std::fmod(anim_time_ * speed + static_cast<float>(i) / static_cast<float>(count), 1.0f);
        Vector3 pos = Vector3Lerp(start, end, phase);
        DrawSphere(pos, 0.075f, color);
    }
}

void MotherboardScene::draw_pcb_and_traces(const SystemSnapshot& snap) const {
    // Ground reference grid
    DrawGrid(24, 1.0f);

    // Main Motherboard PCB
    DrawCube({0.4f, 0.0f, 0.3f}, 11.4f, 0.24f, 9.4f, Color{18, 30, 38, 255});
    DrawCubeWires({0.4f, 0.0f, 0.3f}, 11.4f, 0.24f, 9.4f, Color{48, 92, 110, 255});

    // Rear I/O Shroud (left edge)
    DrawCube({-4.95f, 0.45f, -1.6f}, 0.7f, 0.85f, 4.4f, Color{34, 42, 54, 255});
    DrawCubeWires({-4.95f, 0.45f, -1.6f}, 0.7f, 0.85f, 4.4f, Color{70, 90, 110, 255});

    // Animated PCB Bus Traces
    float ram_speed = 0.45f + std::min(2.0f, snap.ram.bandwidth_gbps / 25.0f);
    float gpu_speed = 0.35f + (snap.gpu.usage_pct / 100.0f) * 1.8f;
    float ssd_speed = 0.30f + std::min(2.2f, (snap.ssd.read_mb_s + snap.ssd.write_mb_s) / 900.0f);
    float pch_speed = 0.30f + snap.chipset.pcie_bus_activity * 1.5f;

    // CPU <-> RAM bus (multiple parallel lanes)
    for (int lane = -1; lane <= 1; ++lane) {
        float z = -1.6f + lane * 0.45f;
        draw_data_packets({-0.25f, 0.16f, z}, {1.35f, 0.16f, z}, ram_speed, 3, Color{56, 189, 248, 255});
    }

    // CPU <-> NVMe M.2 bus
    draw_data_packets({-1.6f, 0.16f, -0.25f}, {-1.6f, 0.16f, 0.15f}, ssd_speed, 2, Color{52, 211, 153, 255});
    draw_data_packets({-1.2f, 0.16f, -0.25f}, {-1.2f, 0.16f, 0.15f}, ssd_speed * 0.85f, 2, Color{251, 146, 60, 255});

    // CPU <-> GPU PCIe x16 bus
    draw_data_packets({-2.2f, 0.16f, -0.25f}, {-2.2f, 0.16f, 1.5f}, gpu_speed, 4, Color{192, 132, 252, 255});
    draw_data_packets({-0.6f, 0.16f, -0.25f}, {-0.6f, 0.16f, 1.5f}, gpu_speed, 4, Color{192, 132, 252, 255});

    // CPU <-> Chipset DMI bus
    draw_data_packets({-0.25f, 0.16f, -0.5f}, {2.4f, 0.16f, 1.6f}, pch_speed, 3, Color{250, 204, 21, 255});
}

void MotherboardScene::draw_cpu(const SystemSnapshot& snap) const {
    const Vector3 center{-1.6f, 0.24f, -1.6f};
    const bool focused = (selected_ == ComponentId::Cpu);
    const bool hover = (hovered_ == ComponentId::Cpu);

    // Socket retention frame
    DrawCube(center, 2.75f, 0.18f, 2.75f, Color{42, 48, 58, 255});
    DrawCubeWires(center, 2.75f, 0.18f, 2.75f, hover || focused ? SKYBLUE : Color{95, 110, 128, 255});

    // Silicon substrate
    DrawCube({center.x, center.y + 0.12f, center.z}, 2.35f, 0.10f, 2.35f, Color{18, 72, 62, 255});

    // Drill-down: show live per-core die bars
    const size_t n = snap.cpu.cores.size();
    const int cols = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(n))));
    const int rows = static_cast<int>(std::ceil(static_cast<double>(n) / std::max(1, cols)));
    const float cell_w = 1.9f / std::max(1, cols);
    const float cell_d = 1.9f / std::max(1, rows);

    for (size_t i = 0; i < n; ++i) {
        int r = static_cast<int>(i) / cols;
        int c = static_cast<int>(i) % cols;
        const auto& core = snap.cpu.cores[i];
        float usage_norm = std::clamp(core.usage_pct / 100.0f, 0.05f, 1.0f);
        float bar_h = focused ? (0.14f + usage_norm * 0.65f) : (0.10f + usage_norm * 0.18f);

        float x = center.x - 0.95f + (c + 0.5f) * cell_w;
        float z = center.z - 0.95f + (r + 0.5f) * cell_d;
        Color col = heat_color(core.temp_c, 38.0f, 88.0f);

        DrawCube({x, center.y + 0.18f + bar_h * 0.5f, z}, cell_w * 0.78f, bar_h, cell_d * 0.78f, col);
        DrawCubeWires({x, center.y + 0.18f + bar_h * 0.5f, z}, cell_w * 0.78f, bar_h, cell_d * 0.78f, Color{20, 28, 36, 255});
    }

    // Translucent IHS cover when not focused, lifted wireframe when focused
    if (!focused) {
        Color ihs = ColorAlpha(heat_color(snap.cpu.package_temp_c, 40.0f, 90.0f), 0.35f);
        DrawCube({center.x, center.y + 0.32f, center.z}, 2.15f, 0.22f, 2.15f, ihs);
        DrawCubeWires({center.x, center.y + 0.32f, center.z}, 2.15f, 0.22f, 2.15f, LIGHTGRAY);
    } else {
        DrawCubeWires({center.x, center.y + 0.85f, center.z}, 2.25f, 0.08f, 2.25f, ColorAlpha(SKYBLUE, 0.55f));
    }
}

void MotherboardScene::draw_ram(const SystemSnapshot& snap) const {
    const bool focused = (selected_ == ComponentId::Ram);
    const bool hover = (hovered_ == ComponentId::Ram);
    const float base_x = 1.55f;
    const float slot_spacing = 0.56f;

    for (size_t s = 0; s < snap.ram.slots.size(); ++s) {
        const auto& slot = snap.ram.slots[s];
        float x = base_x + static_cast<float>(s) * slot_spacing;

        // DIMM slot base
        DrawCube({x, 0.20f, -1.6f}, 0.22f, 0.16f, 4.1f, Color{30, 36, 46, 255});
        DrawCubeWires({x, 0.20f, -1.6f}, 0.22f, 0.16f, 4.1f, hover || focused ? SKYBLUE : Color{65, 78, 96, 255});

        if (slot.populated) {
            // Physical DIMM stick
            DrawCube({x, 0.72f, -1.6f}, 0.16f, 0.92f, 3.85f, Color{24, 34, 48, 255});
            // Top RGB/activity diffuser strip
            float act = std::clamp(static_cast<float>(snap.ram.used_mb) / std::max<float>(1.0f, static_cast<float>(snap.ram.total_mb)), 0.1f, 1.0f);
            Color strip = ColorLerp(Color{56, 189, 248, 255}, Color{168, 85, 247, 255}, act);
            DrawCube({x, 1.22f, -1.6f}, 0.18f, 0.08f, 3.85f, strip);
        }
    }

    // Drill-down: 3D Memory Block Matrix floating above the DIMM array
    if (focused && !snap.ram.blocks.empty()) {
        const int cols = 8;
        const int rows = static_cast<int>(snap.ram.blocks.size()) / cols; // 16 rows
        const float pulse = 0.5f + 0.5f * std::sin(anim_time_ * 10.0f);

        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) {
                size_t idx = static_cast<size_t>(r * cols + c);
                RamBlockKind kind = snap.ram.blocks[idx];
                float bx = 1.35f + c * 0.30f;
                float bz = -3.45f + r * 0.24f;
                float bh = (kind == RamBlockKind::HotFault) ? (0.28f + 0.14f * pulse)
                         : (kind == RamBlockKind::Free ? 0.08f : 0.20f);
                Color col = ram_block_color(kind, pulse);
                DrawCube({bx, 1.55f + bh * 0.5f, bz}, 0.24f, bh, 0.19f, col);
            }
        }
    }
}

void MotherboardScene::draw_gpu(const SystemSnapshot& snap) const {
    const Vector3 center{-1.2f, 0.65f, 2.4f};
    const bool focused = (selected_ == ComponentId::Gpu);
    const bool hover = (hovered_ == ComponentId::Gpu);

    // PCIe x16 Slot
    DrawCube({-1.6f, 0.20f, 1.65f}, 3.6f, 0.18f, 0.28f, Color{40, 48, 60, 255});

    // GPU Shroud
    DrawCube(center, 6.4f, 0.85f, 1.75f, Color{32, 38, 48, 255});
    DrawCubeWires(center, 6.4f, 0.85f, 1.75f, hover || focused ? Color{192, 132, 252, 255} : Color{75, 88, 108, 255});

    // Thermal accent stripe along top
    Color temp_col = heat_color(snap.gpu.temp_c, 36.0f, 84.0f);
    DrawCube({center.x, center.y + 0.45f, center.z - 0.68f}, 5.8f, 0.08f, 0.14f, temp_col);

    // VRAM usage blocks along the top backplate
    const int vram_blocks = 12;
    float vram_ratio = snap.gpu.vram_total_mb > 0
        ? static_cast<float>(snap.gpu.vram_used_mb) / static_cast<float>(snap.gpu.vram_total_mb)
        : 0.0f;
    int active_blocks = static_cast<int>(std::round(vram_ratio * vram_blocks));
    for (int i = 0; i < vram_blocks; ++i) {
        float x = center.x - 2.6f + i * 0.47f;
        bool used = (i < active_blocks);
        float h = (focused && used) ? 0.22f : 0.10f;
        Color col = used ? Color{192, 132, 252, 255} : Color{45, 52, 66, 255};
        DrawCube({x, center.y + 0.45f + h * 0.5f, center.z + 0.15f}, 0.36f, h, 0.55f, col);
    }
}

void MotherboardScene::draw_ssd(const SystemSnapshot& snap) const {
    const Vector3 center{-1.2f, 0.26f, 0.55f};
    const bool focused = (selected_ == ComponentId::Ssd);
    const bool hover = (hovered_ == ComponentId::Ssd);

    // M.2 PCB
    DrawCube(center, 3.4f, 0.12f, 0.85f, Color{22, 42, 46, 255});
    DrawCubeWires(center, 3.4f, 0.12f, 0.85f, hover || focused ? Color{52, 211, 153, 255} : Color{60, 100, 95, 255});

    // NVMe Controller chip (thermal colored)
    DrawCube({center.x - 1.15f, center.y + 0.10f, center.z}, 0.65f, 0.12f, 0.62f, heat_color(snap.ssd.temp_c, 34.0f, 75.0f));

    // 3 NAND Flash packages showing Read/Write pulse
    float io_norm = std::clamp((snap.ssd.read_mb_s + snap.ssd.write_mb_s) / 1500.0f, 0.05f, 1.0f);
    for (int i = 0; i < 3; ++i) {
        float x = center.x - 0.25f + i * 0.78f;
        float h = focused ? (0.10f + io_norm * 0.24f) : 0.10f;
        Color col = (snap.ssd.write_mb_s > snap.ssd.read_mb_s)
            ? Color{251, 146, 60, 255}
            : Color{52, 211, 153, 255};
        DrawCube({x, center.y + 0.08f + h * 0.5f, center.z}, 0.64f, h, 0.66f, ColorAlpha(col, 0.85f));
    }
}

void MotherboardScene::draw_chipset_and_vrm(const SystemSnapshot& snap) const {
    const Vector3 pch{3.3f, 0.32f, 2.4f};
    const bool focused = (selected_ == ComponentId::Chipset);
    const bool hover = (hovered_ == ComponentId::Chipset);

    // Chipset heatsink
    DrawCube(pch, 2.0f, 0.36f, 2.0f, Color{38, 44, 54, 255});
    DrawCubeWires(pch, 2.0f, 0.36f, 2.0f, hover || focused ? YELLOW : Color{90, 100, 118, 255});
    DrawCube({pch.x, pch.y + 0.20f, pch.z}, 1.3f, 0.06f, 1.3f, heat_color(snap.chipset.pch_temp_c, 35.0f, 80.0f));

    // VRM Power Stages around CPU (left + top)
    Color vrm_col = heat_color(snap.chipset.vrm_temp_c, 38.0f, 92.0f);
    for (int i = 0; i < 6; ++i) {
        DrawCube({-3.65f, 0.32f, -2.85f + i * 0.5f}, 0.42f, 0.32f, 0.36f, vrm_col);
    }
    for (int i = 0; i < 5; ++i) {
        DrawCube({-2.75f + i * 0.56f, 0.32f, -3.55f}, 0.36f, 0.32f, 0.42f, vrm_col);
    }
}

void MotherboardScene::render(const SystemSnapshot& snap) const {
    BeginMode3D(camera_);
    draw_pcb_and_traces(snap);
    draw_cpu(snap);
    draw_ram(snap);
    draw_gpu(snap);
    draw_ssd(snap);
    draw_chipset_and_vrm(snap);
    EndMode3D();
}

} // namespace mb
