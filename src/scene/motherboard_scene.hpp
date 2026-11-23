#pragma once

#include "core/types.hpp"
#include "raylib.h"

#include <vector>

namespace mb {

class MotherboardScene {
public:
    MotherboardScene();

    void update(float dt, const SystemSnapshot& snap, bool ui_wants_mouse, bool ui_wants_keyboard);
    void render(const SystemSnapshot& snap) const;

    ComponentId selected() const { return selected_; }
    ComponentId hovered() const { return hovered_; }
    void focus_component(ComponentId id);

private:
    struct PickBox {
        ComponentId id;
        BoundingBox box;
    };

    void update_camera(float dt, bool ui_wants_mouse, bool ui_wants_keyboard);
    void update_picking(bool ui_wants_mouse);
    void draw_pcb_and_traces(const SystemSnapshot& snap) const;
    void draw_cpu(const SystemSnapshot& snap) const;
    void draw_ram(const SystemSnapshot& snap) const;
    void draw_gpu(const SystemSnapshot& snap) const;
    void draw_ssd(const SystemSnapshot& snap) const;
    void draw_chipset_and_vrm(const SystemSnapshot& snap) const;
    void draw_data_packets(Vector3 start, Vector3 end, float speed, int count, Color color) const;

    static Color heat_color(float temp_c, float min_t = 35.0f, float max_t = 85.0f);
    static Color ram_block_color(RamBlockKind kind, float pulse);

    Camera3D camera_{};
    Vector3 desired_target_{0.0f, 0.2f, 0.0f};
    float orbit_yaw_ = 0.55f;
    float orbit_pitch_ = 0.72f;
    float orbit_distance_ = 14.5f;
    float desired_distance_ = 14.5f;

    ComponentId selected_ = ComponentId::Motherboard;
    ComponentId hovered_ = ComponentId::None;
    float anim_time_ = 0.0f;

    std::vector<PickBox> pick_boxes_;
};

} // namespace mb
