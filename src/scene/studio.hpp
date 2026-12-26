#pragma once

#include "scene/geometry.hpp"

#include "raylib.h"

#include <functional>
#include <vector>

namespace mb {

// Light of the 3D scene: one large lamp behind the board that throws soft shadows, a dim room that metal
// reflects, and darkness in the gaps between parts. Without a working shader the scene is drawn plain.
class Studio {
public:
    ~Studio();
    void init(); // Needs a window
    bool ready() const { return shader_.id != 0; }

    // Space the shadows cover: half the width and the height of everything on the desk
    void set_stage(Vector3 center, float half_size, float top);
    void set_board_texture(Texture2D texture, Rectangle area) { // Area in x and z
        board_texture_ = texture;
        board_area_ = area;
    }
    // Draws the scene from the lamp and from above. Outside of BeginMode3D().
    void trace_shadows(const std::function<void()>& draw_solid);
    void begin_lit(const Camera3D& camera);
    void end_lit();
    void draw_kept(const Mesh& mesh) const; // During trace_shadows() or between begin_lit() and end_lit()

    // Light that spills into the air around something bright. Collected while drawing, shown at the end.
    void glow(Vector3 at, float radius, Color color) const { glows_.push_back({at, radius, color}); }
    void draw_glows(const Camera3D& camera) const;
    void clear_glows() const { glows_.clear(); }

private:
    struct DepthMap {
        unsigned int fbo = 0, depth = 0, color = 0;
        int size = 0;
        Matrix to_clip{};
    };
    struct Glow {
        Vector3 at;
        float radius;
        Color color;
    };
    static DepthMap make_map(int size);
    void watch_speed(); // Switches to simpler light for good when frames stay slow
    void trace(DepthMap& map, const Camera3D& from, const std::function<void()>& draw_solid);

    Shader shader_{}, depth_shader_{};
    Material material_{};
    DepthMap shadow_{}, height_{};
    Texture2D board_texture_{}, glow_texture_{};
    Rectangle board_area_{0.0f, 0.0f, 1.0f, 1.0f};
    Vector3 center_{};
    float half_size_ = 9.0f, top_ = 2.0f;
    bool tracing_ = false, simple_ = false;
    float slow_time_ = 0.0f;
    unsigned frame_ = 0;
    mutable std::vector<Glow> glows_;
};

} // namespace mb
