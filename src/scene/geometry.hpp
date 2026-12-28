#pragma once

#include "raylib.h"

#include <initializer_list>
#include <vector>

namespace mb {

// What a surface is made of. The shader reads it from the texture coordinates, which nothing else in the
// 3D scene uses, so every shape can be drawn in one batch whatever it is made of.
struct Finish {
    float code = 0.0f;  // Kind * 2 + metalness, see the fragment shader in studio.cpp
    float rough = 0.0f; // Roughness, or the strength of a light
};

namespace finish {
inline constexpr Finish data{0.0f, 0.0f};        // Bars and blocks that stand for a value: their color must stay readable
inline constexpr Finish plastic{2.0f, 0.48f};    // Connectors, slots
inline constexpr Finish epoxy{2.0f, 0.34f};      // Chip packages
inline constexpr Finish label{2.0f, 0.62f};
inline constexpr Finish rubber{2.0f, 0.85f};
inline constexpr Finish metal{3.0f, 0.30f};      // Machined or plated
inline constexpr Finish satin_metal{3.0f, 0.44f};
inline constexpr Finish painted{2.55f, 0.42f};   // Anodized or coated heatsinks
inline constexpr Finish brushed{9.0f, 0.34f};
inline constexpr Finish pcb{4.0f, 0.40f};        // Takes copper and print from the board texture
inline constexpr Finish light{6.0f, 1.0f};       // Shines by itself
inline constexpr Finish desk{10.0f, 0.55f};
} // namespace finish

// Takes triangles, either for this frame or into a mesh that is kept
class Sink {
public:
    virtual ~Sink() = default;
    virtual void begin(Color color, Finish finish) = 0;
    virtual void vertex(Vector3 p, Vector3 n) = 0;
    virtual void end() {}

    void tri(Vector3 a, Vector3 b, Vector3 c, Vector3 na, Vector3 nb, Vector3 nc); // Turned so that it faces its normal
    void tri(Vector3 a, Vector3 b, Vector3 c, Vector3 n) { tri(a, b, c, n, n, n); }
    void quad(Vector3 a, Vector3 b, Vector3 c, Vector3 d, Vector3 n) {
        tri(a, b, c, n);
        tri(a, c, d, n);
    }

    // Box standing on nothing visible: no underside. The upper edges are cut, so they catch the light.
    void box(Vector3 center, Vector3 size, Color color, Finish finish, float bevel = -1.0f);
    void cylinder(Vector3 base, float r_bottom, float r_top, float height, int sides, Color color, Finish finish, float bevel = 0.0f);
    void tube(Vector3 a, Vector3 b, float radius, int sides, Color color, Finish finish);
    void ball(Vector3 center, float radius, Color color, Finish finish);
    // Bent pipe or cable with round corners
    void pipe(const std::vector<Vector3>& way, float radius, int sides, Color color, Finish finish);
    void ring(Vector3 base, float inner, float outer, float height, int sides, Color color, Finish finish);
};

// Everything drawn at once while this exists is that much more transparent
class Opacity {
public:
    explicit Opacity(float share) : before_(now_) { now_ *= share; }
    ~Opacity() { now_ = before_; }
    Opacity(const Opacity&) = delete;
    Opacity& operator=(const Opacity&) = delete;
    static float now() { return now_; }

private:
    static inline float now_ = 1.0f;
    float before_;
};

Sink& now(); // Draws at once, moved by the current rlgl matrix

class MeshSink final : public Sink {
public:
    void begin(Color color, Finish finish) override {
        color_ = color;
        finish_ = finish;
    }
    void vertex(Vector3 p, Vector3 n) override;
    void move_to(Vector3 offset) { offset_ = offset; } // Everything after this is moved
    Mesh upload() const; // Needs a window
    size_t vertex_count() const { return points_.size() / 3; }
    const std::vector<float>& points() const { return points_; }

private:
    std::vector<float> points_, normals_, finishes_;
    std::vector<unsigned char> colors_;
    Vector3 offset_{};
    Color color_{};
    Finish finish_{};
};

// Drop-in for DrawCube() with cut edges, for blocks that stand for a value
void draw_block(Vector3 center, float w, float h, float d, Color color);
// raylib's own cylinder has no normals and cannot be lit
void draw_round(Vector3 base, float r_top, float r_bottom, float height, int sides, Color color);

} // namespace mb
