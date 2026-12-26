#include "scene/board_model.hpp"

#include "raymath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace mb {

namespace {
constexpr float kTop = 0.12f; // Upper side of the board
constexpr float kNameWidth = 3.3f; // Room for the printed name of the board
constexpr Color kSteel{168, 168, 166, 255}, kGold{214, 178, 104, 255}, kChip{22, 22, 23, 255}, kSocket{30, 30, 31, 255};
constexpr Color kSolder{196, 196, 194, 255}, kCopper{206, 132, 88, 255};

struct Dice { // The same board on every start
    uint32_t state;
    explicit Dice(uint32_t seed) : state(seed * 2654435761u + 1u) {}
    float next() { // 0..1
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return static_cast<float>(state & 0xFFFFFFu) / 16777216.0f;
    }
    float in(float a, float b) { return a + (b - a) * next(); }
};

Rectangle around(float x, float z, float w, float d) { return {x - w * 0.5f, z - d * 0.5f, w, d}; }

bool overlaps(const std::vector<Rectangle>& all, Rectangle r) {
    return std::any_of(all.begin(), all.end(), [&](const Rectangle& a) {
        return a.x < r.x + r.width && r.x < a.x + a.width && a.y < r.y + r.height && r.y < a.y + a.height;
    });
}

// Surface mounted part with a soldered end on both sides
void small_part(Sink& s, float x, float z, float len, float wid, float h, Color body, bool along_x) {
    const Vector3 size = along_x ? Vector3{len, h, wid} : Vector3{wid, h, len};
    const Vector3 end = along_x ? Vector3{len * 0.24f, h * 1.04f, wid * 1.04f} : Vector3{wid * 1.04f, h * 1.04f, len * 0.24f};
    const float shift = len * 0.39f;
    s.box({x, kTop + h * 0.5f, z}, size, body, finish::epoxy, 0.0f);
    for (float side : {-shift, shift}) s.box({x + (along_x ? side : 0.0f), kTop + h * 0.52f, z + (along_x ? 0.0f : side)}, end, kSolder, finish::satin_metal, 0.0f);
}

void capacitor(Sink& s, float x, float z, bool along_x, float size = 1.0f) {
    small_part(s, x, z, 0.085f * size, 0.045f * size, 0.040f * size, {150, 118, 86, 255}, along_x);
}
void resistor(Sink& s, float x, float z, bool along_x, float size = 1.0f) {
    small_part(s, x, z, 0.085f * size, 0.045f * size, 0.020f * size, {26, 26, 28, 255}, along_x);
}

// Chip with legs on two or four sides
void chip(Sink& s, float x, float z, float w, float d, float h, int legs, bool four_sides) {
    const float pitch_z = d * 0.88f / static_cast<float>(legs);
    for (int i = 0; i < legs; ++i) {
        const float at = (static_cast<float>(i) + 0.5f) / static_cast<float>(legs) - 0.5f;
        s.box({x, kTop + 0.012f, z + at * d * 0.92f}, {w + 0.09f, 0.022f, pitch_z * 0.5f}, kSolder, finish::satin_metal, 0.0f);
        if (four_sides) s.box({x + at * w * 0.92f, kTop + 0.012f, z}, {w * 0.88f / static_cast<float>(legs) * 0.5f, 0.022f, d + 0.09f}, kSolder, finish::satin_metal, 0.0f);
    }
    s.box({x, kTop + 0.012f + h * 0.5f, z}, {w, h, d}, kChip, finish::epoxy, 0.014f);
    s.cylinder({x - w * 0.36f, kTop + 0.012f + h, z - d * 0.36f}, 0.018f, 0.018f, 0.002f, 8, {60, 60, 62, 255}, finish::epoxy);
}

void screw(Sink& s, float x, float y, float z, float r) {
    s.cylinder({x, y, z}, r, r * 0.92f, r * 0.35f, 18, kSteel, finish::metal, r * 0.12f);
    s.box({x, y + r * 0.355f, z}, {r * 1.1f, 0.004f, r * 0.20f}, {40, 40, 40, 255}, finish::rubber, 0.0f);
    s.box({x, y + r * 0.355f, z}, {r * 0.20f, 0.004f, r * 1.1f}, {40, 40, 40, 255}, finish::rubber, 0.0f);
}

// Grid of openings of a plug, seen from above
void pin_grid(Sink& s, Vector3 top, float dx, float dz, int nx, int nz) {
    for (int i = 0; i < nx; ++i) {
        for (int k = 0; k < nz; ++k) {
            const Vector3 p{top.x + (static_cast<float>(i) - static_cast<float>(nx - 1) * 0.5f) * dx, top.y, top.z + (static_cast<float>(k) - static_cast<float>(nz - 1) * 0.5f) * dz};
            s.box({p.x, p.y + 0.002f, p.z}, {dx * 0.74f, 0.006f, dz * 0.74f}, {8, 8, 8, 255}, finish::rubber, 0.0f);
            s.box({p.x, p.y + 0.004f, p.z}, {dx * 0.24f, 0.008f, dz * 0.24f}, kGold, finish::metal, 0.0f);
        }
    }
}

struct Chip { // Capacitor or resistor without legs
    float x, z;
    bool cap, along_x;
};

// Small parts between the first socket and its power supply
std::vector<Chip> socket_strips() {
    std::vector<Chip> out;
    for (int i = 0; i < 26; ++i) {
        const float t = -1.30f + static_cast<float>(i) * 0.104f;
        if (i % 5 != 4) out.push_back({-1.6f - 1.47f, -1.6f + t, true, true});
        if (i % 7 != 3) out.push_back({-1.6f + t, -1.6f + 1.46f, true, false});
        if (i % 6 != 2) out.push_back({-1.6f + 1.45f, -1.6f + t, false, true});
    }
    return out;
}

std::array<Vector2, 3> fan_headers(const BoardPlan& plan) {
    const float back = -4.18f - plan.back();
    return {Vector2{0.55f, back}, Vector2{4.55f, back}, Vector2{5.75f, 4.35f + plan.front()}};
}
constexpr std::array<float, 6> kPinHeaders{-3.2f, -2.2f, -1.2f, 0.4f, 1.7f, 2.9f}; // Along the front edge
float pin_header_z(const BoardPlan& plan) { return 4.78f + plan.front(); }

// Frame, lever and the parts around one processor
void socket_area(Sink& s, const BoardPlan& plan) {
    const float x = -1.6f, z = -1.6f;
    for (const Chip& c : socket_strips()) (c.cap ? capacitor : resistor)(s, c.x, c.z, c.along_x, 1.0f);
    if (plan.laptop) { // Soldered: only a frame to press the cooler on
        for (float sx : {-1.0f, 1.0f}) {
            for (float sz : {-1.0f, 1.0f}) {
                s.cylinder({x + sx * 1.30f, kTop, z + sz * 1.30f}, 0.11f, 0.11f, 0.20f, 16, kSteel, finish::metal, 0.02f);
            }
        }
        return;
    }
    // Load plate: four steel bars, a lever at the side
    const Color plate{150, 150, 149, 255};
    for (float side : {-1.0f, 1.0f}) {
        s.box({x, 0.345f, z + side * 1.255f}, {2.70f, 0.035f, 0.17f}, plate, finish::satin_metal, 0.012f);
        s.box({x + side * 1.255f, 0.345f, z}, {0.17f, 0.035f, 2.36f}, plate, finish::satin_metal, 0.012f);
    }
    s.pipe({{x + 1.44f, 0.28f, z - 1.22f}, {x + 1.44f, 0.30f, z + 1.05f}, {x + 1.58f, 0.32f, z + 1.28f}}, 0.028f, 10, kSteel, finish::metal);
    s.box({x, 0.355f, z - 1.36f}, {0.62f, 0.06f, 0.14f}, plate, finish::satin_metal, 0.012f);
    for (float sx : {-1.0f, 1.0f}) {
        for (float sz : {-1.0f, 1.0f}) screw(s, x + sx * 1.255f, 0.362f, z + sz * 1.255f, 0.075f);
    }
    // Holes for the cooler
    for (float sx : {-1.0f, 1.0f}) {
        for (float sz : {-1.0f, 1.0f}) s.ring({x + sx * 1.50f, kTop, z + sz * 1.52f}, 0.055f, 0.10f, 0.012f, 18, kGold, finish::metal);
    }
}

void desktop_parts(Sink& s, const BoardPlan& plan) {
    // Ports at the back edge: metal cans behind a cover
    struct Port {
        float z, w, h;
        Color color;
    };
    for (const Port& p : {Port{-3.55f, 0.40f, 0.46f, {24, 24, 25, 255}}, Port{-2.95f, 0.62f, 0.62f, {176, 176, 174, 255}}, Port{-2.20f, 0.62f, 0.62f, {176, 176, 174, 255}},
                          Port{-1.40f, 0.66f, 0.66f, {176, 176, 174, 255}}, Port{-0.62f, 0.66f, 0.52f, {176, 176, 174, 255}}, Port{0.12f, 0.50f, 0.66f, {28, 28, 29, 255}}}) {
        s.box({-4.98f, kTop + p.h * 0.5f, p.z}, {0.72f, p.h, p.w}, p.color, finish::satin_metal, 0.014f);
        s.box({-5.345f, kTop + p.h * 0.52f, p.z}, {0.012f, p.h * 0.66f, p.w * 0.78f}, {10, 10, 11, 255}, finish::rubber, 0.0f);
    }
    s.box({-4.90f, 0.80f, -1.62f}, {0.74f, 0.10f, 4.42f}, {42, 43, 46, 255}, finish::painted, 0.035f); // Cover on top of them
    s.box({-4.55f, 0.52f, -1.62f}, {0.06f, 0.50f, 4.42f}, {42, 43, 46, 255}, finish::painted, 0.02f);
    for (int i = 0; i < 5; ++i) s.box({-4.90f, 0.852f, -2.9f + 0.16f * static_cast<float>(i)}, {0.52f, 0.006f, 0.05f}, {16, 16, 17, 255}, finish::rubber, 0.0f);

    // 24 pin power plug and the SATA ports
    s.box({5.55f, 0.29f, -1.2f}, {0.46f, 0.34f, 2.26f}, {34, 34, 35, 255}, finish::plastic, 0.02f);
    pin_grid(s, {5.55f, 0.46f, -1.2f}, 0.185f, 0.178f, 2, 12);
    s.box({5.30f, 0.34f, -1.2f}, {0.07f, 0.20f, 0.42f}, {34, 34, 35, 255}, finish::plastic, 0.012f);
    for (int i = 0; i < 4; ++i) {
        const float z = 1.55f + 0.48f * static_cast<float>(i);
        s.box({5.45f, 0.235f, z}, {0.55f, 0.21f, 0.34f}, {30, 30, 31, 255}, finish::plastic, 0.016f);
        s.box({5.728f, 0.24f, z}, {0.008f, 0.13f, 0.27f}, {6, 6, 6, 255}, finish::rubber, 0.0f);
        s.box({5.734f, 0.225f, z - 0.01f}, {0.008f, 0.03f, 0.21f}, kGold, finish::metal, 0.0f);
    }

    // Small expansion slot: a groove with contacts
    s.box({-1.6f, 0.19f, 4.15f}, {2.4f, 0.15f, 0.22f}, {38, 38, 40, 255}, finish::plastic, 0.016f);
    s.box({-1.6f, 0.267f, 4.15f}, {2.30f, 0.004f, 0.055f}, {5, 5, 5, 255}, finish::rubber, 0.0f);
    for (int i = 0; i < 36; ++i) s.box({-2.70f + 0.063f * static_cast<float>(i), 0.268f, 4.15f}, {0.018f, 0.005f, 0.052f}, kGold, finish::metal, 0.0f);

    // Sound: chip and its capacitors stand on an island of their own
    for (int i = 0; i < 4; ++i) {
        const float z = 3.55f + 0.25f * static_cast<float>(i);
        s.cylinder({-3.92f, kTop, z}, 0.085f, 0.085f, 0.24f, 20, {198, 164, 88, 255}, finish::painted, 0.014f);
        s.cylinder({-3.92f, kTop + 0.241f, z}, 0.066f, 0.066f, 0.004f, 20, {206, 205, 200, 255}, finish::satin_metal);
        capacitor(s, -3.70f, z, true);
    }

    // Headers along the front edge and plugs for fans
    const float front = pin_header_z(plan);
    for (float x : kPinHeaders) {
        s.box({x, 0.17f, front}, {0.62f, 0.10f, 0.18f}, kSocket, finish::plastic, 0.01f);
        for (int i = 0; i < 5; ++i) {
            for (float dz : {-0.04f, 0.04f}) s.box({x - 0.24f + 0.12f * static_cast<float>(i), 0.27f, front + dz}, {0.022f, 0.14f, 0.022f}, kGold, finish::metal, 0.0f);
        }
    }
    for (const auto& [x, z] : fan_headers(plan)) {
        s.box({x, 0.18f, z}, {0.42f, 0.12f, 0.16f}, {196, 195, 190, 255}, finish::plastic, 0.01f);
        s.box({x, 0.26f, z - 0.07f}, {0.24f, 0.20f, 0.03f}, {196, 195, 190, 255}, finish::plastic, 0.008f);
        for (int i = 0; i < 4; ++i) s.box({x - 0.15f + 0.10f * static_cast<float>(i), 0.28f, z + 0.01f}, {0.022f, 0.18f, 0.022f}, kGold, finish::metal, 0.0f);
    }

    // Two digit display for start codes
    s.box({4.65f, 0.23f, 3.85f}, {0.66f, 0.19f, 0.40f}, {24, 24, 25, 255}, finish::plastic, 0.012f);

    // Screws that hold the board
    for (float x : {-5.0f, 0.95f, 5.80f}) {
        for (float z : {-4.12f - plan.back(), 0.95f, 4.72f + plan.front()}) {
            if (x < -4.0f && z > 0.0f && z < 2.0f) continue;
            s.ring({x, kTop, z}, 0.09f, 0.165f, 0.008f, 24, kSolder, finish::satin_metal);
            screw(s, x, kTop + 0.004f, z, 0.115f);
        }
    }
}

void laptop_parts(Sink& s, const BoardPlan& plan) {
    const float front = plan.front(), back = plan.back();
    // Case with a raised rim
    const Color shell{72, 74, 77, 255};
    const float w = 14.0f, d = 13.1f + front + back, cz = 0.4f + (front - back) * 0.5f;
    s.box({0.4f, -0.13f, cz}, {w, 0.10f, d}, shell, finish::satin_metal, 0.02f);
    for (float side : {-1.0f, 1.0f}) {
        s.box({0.4f + side * (w * 0.5f - 0.07f), 0.03f, cz}, {0.14f, 0.34f, d}, shell, finish::satin_metal, 0.03f);
        s.box({0.4f, 0.03f, cz + side * (d * 0.5f - 0.07f)}, {w, 0.34f, 0.14f}, shell, finish::satin_metal, 0.03f);
    }
    // Board with a cut-out for every fan
    const Rectangle area = board_area(plan);
    const Color board{20, 34, 40, 255};
    s.box({0.4f, 0.03f, 0.175f + (front - back) * 0.5f}, {13.2f, 0.18f, 8.55f + front + back}, board, finish::pcb, 0.0f);
    const float right = plan.second_fan() ? 3.9f : 7.0f;
    s.box({(right - 3.1f) * 0.5f, 0.03f, -4.65f - back}, {right + 3.1f, 0.18f, 1.10f}, board, finish::pcb, 0.0f);

    struct Port {
        float x, z, w, h;
    };
    for (const auto& [x, z, pw, h] : {Port{-6.22f, -2.4f, 0.55f, 0.20f}, Port{-6.22f, -1.4f, 0.85f, 0.26f}, Port{-6.22f, -0.3f, 0.50f, 0.15f}, Port{-6.22f, 0.7f, 0.50f, 0.15f},
                                      Port{7.02f, -2.2f, 0.75f, 0.26f}, Port{7.02f, -1.1f, 0.75f, 0.26f}, Port{7.02f, -0.2f, 0.36f, 0.24f}}) {
        s.box({x, 0.12f + h * 0.5f, z}, {0.62f, h, pw}, {182, 182, 180, 255}, finish::metal, 0.016f);
        const float inner = x < 0.0f ? 0.312f : -0.312f;
        s.box({x - inner, 0.12f + h * 0.5f, z}, {0.012f, h * 0.62f, pw * 0.82f}, {10, 10, 10, 255}, finish::rubber, 0.0f);
        for (float dz : {-0.32f, 0.32f}) s.box({x + inner * 0.7f, 0.12f + h + 0.002f, z + dz * pw}, {0.16f, 0.004f, 0.05f}, {90, 90, 89, 255}, finish::satin_metal, 0.0f);
    }

    // Battery cells under black foil. Their number is symbolic.
    const float bw = plan.battery_width(), bx = plan.battery_x(), bz = plan.battery_z();
    s.box({bx, 0.04f, bz}, {bw, 0.24f, 1.86f}, {24, 24, 25, 255}, finish::plastic, 0.03f);
    const int cells = bw > 8.0f ? 4 : 3;
    const float pitch = (bw - 0.3f) / static_cast<float>(cells);
    for (int i = 0; i < cells; ++i) {
        const float x = bx - bw * 0.5f + 0.15f + pitch * (static_cast<float>(i) + 0.5f);
        s.box({x, 0.19f, bz + 0.06f}, {pitch - 0.12f, 0.10f, 1.52f}, {38, 39, 42, 255}, finish::epoxy, 0.045f);
        s.box({x, 0.2415f, bz + 0.32f}, {pitch * 0.55f, 0.003f, 0.62f}, {196, 196, 192, 255}, finish::label, 0.0f);
        for (int l = 0; l < 4; ++l) s.box({x - pitch * 0.05f * static_cast<float>(l % 2), 0.2450f, bz + 0.12f + 0.12f * static_cast<float>(l)}, {pitch * (l == 0 ? 0.30f : 0.42f), 0.002f, 0.025f}, {60, 60, 60, 255}, finish::label, 0.0f);
    }
    s.box({bx, 0.20f, bz - 1.10f}, {0.80f, 0.14f, 0.36f}, {206, 204, 197, 255}, finish::plastic, 0.02f);
    for (int i = 0; i < 5; ++i) {
        const float x = bx - 0.28f + 0.14f * static_cast<float>(i);
        const Color wire = i < 2 ? Color{170, 42, 34, 255} : i > 2 ? Color{20, 20, 20, 255} : Color{206, 160, 60, 255};
        s.pipe({{x, 0.22f, bz - 0.98f}, {x, 0.27f, bz - 0.84f}, {x, 0.20f, bz - 0.70f}}, 0.030f, 8, wire, finish::plastic);
    }

    // Wireless card with its two antenna cables
    s.box({5.90f, 0.20f, 1.10f}, {0.95f, 0.05f, 1.20f}, {18, 52, 46, 255}, finish::epoxy, 0.01f);
    s.box({5.90f, 0.27f, 1.22f}, {0.74f, 0.09f, 0.72f}, {176, 176, 174, 255}, finish::brushed, 0.012f);
    s.box({5.90f, 0.317f, 1.26f}, {0.56f, 0.003f, 0.46f}, {214, 213, 208, 255}, finish::label, 0.0f);
    for (float dx : {-0.22f, 0.22f}) {
        s.ring({5.90f + dx, 0.225f, 0.64f}, 0.022f, 0.055f, 0.05f, 16, kGold, finish::metal);
        s.pipe({{5.90f + dx, 0.29f, 0.64f}, {5.94f + dx, 0.30f, 0.40f}, {6.42f + dx * 0.4f, 0.24f, 0.10f}, {6.42f + dx * 0.4f, 0.24f, -4.0f}, {6.30f + dx * 0.4f, 0.24f, -5.7f}},
               0.026f, 8, dx < 0.0f ? Color{18, 18, 18, 255} : Color{186, 185, 180, 255}, finish::plastic);
    }
    chip(s, 5.90f, 2.75f, 0.48f, 0.48f, 0.09f, 10, true); // Controller for keys, battery and fans

    // Screws, also for the frames of the fans
    for (float x : {-5.85f, 0.95f, 6.70f}) {
        for (float z : {-3.75f - back, 4.10f + front}) screw(s, x, kTop, z, 0.10f);
    }
    (void)area;
}
} // namespace

bool BoardModelInput::same_as(const BoardModelInput& o) const {
    if (name != o.name || plan != o.plan || dimms.size() != o.dimms.size() || drives.size() != o.drives.size()) return false;
    for (size_t i = 0; i < dimms.size(); ++i) {
        if (dimms[i].x != o.dimms[i].x || dimms[i].socket != o.dimms[i].socket || dimms[i].flat != o.dimms[i].flat) return false;
    }
    for (size_t i = 0; i < drives.size(); ++i) {
        if (drives[i].m2 != o.drives[i].m2 || drives[i].pos.x != o.drives[i].pos.x || drives[i].pos.z != o.drives[i].pos.z) return false;
    }
    return true;
}

Rectangle board_area(const BoardPlan& plan) {
    if (plan.laptop) return {-6.2f, -5.2f - plan.back(), 13.2f, 9.65f + plan.front() + plan.back()};
    return {-5.3f, -4.4f - plan.back(), 11.4f, 9.4f + plan.front() + plan.back()};
}

std::vector<Rectangle> board_keep_out(const BoardModelInput& in) {
    const BoardPlan& plan = in.plan;
    std::vector<Rectangle> out;
    for (int k = 0; k < plan.sockets; ++k) {
        const float dz = plan.socket_offset(k).z;
        out.push_back(around(-1.6f, -1.6f + dz, 3.15f, 3.15f));  // Processor
        out.push_back(around(-3.78f, -1.6f + dz, 1.35f, 3.20f)); // Its power supply
        out.push_back(around(-1.6f, -3.45f + dz, 2.80f, 0.80f));
        out.push_back(around(0.62f, -1.6f + dz, 1.70f, 1.55f));  // Lanes to the memory
        if (!plan.laptop) out.push_back(around(-3.95f, -4.08f + dz, 1.15f, 0.56f));
        if (k > 0) out.push_back(around(0.1f, -4.2f + dz + 5.1f, 0.95f, 3.2f)); // Link between two processors
    }
    for (const DimmPlace& p : in.dimms) {
        if (p.socket < 0) continue;
        const float dz = plan.socket_offset(p.socket).z;
        out.push_back(p.flat ? Rectangle{p.x - 0.22f, -3.75f + dz, 1.35f, 4.30f} : around(p.x, -1.6f + dz, 0.50f, 4.45f));
    }
    if (in.dimms.empty()) out.push_back(around(1.55f, -1.6f, 0.5f, 4.4f));
    for (int c = 0; c < std::max(1, static_cast<int>(plan.cards.size())); ++c) {
        const float dz = plan.card_offset(c).z;
        if (!plan.laptop) out.push_back({-4.5f, 1.45f + dz, 6.6f, 1.95f});
        else if (!plan.cards.empty()) out.push_back({-3.45f, 1.40f + dz, 4.5f, 2.0f});
    }
    out.push_back(around(-1.4f, 0.55f, 3.6f, 1.05f)); // Lanes to the slots
    for (const DriveSpot& d : in.drives) {
        if (d.m2) out.push_back(around(d.pos.x, d.pos.z, 3.70f, 1.0f));
    }
    out.push_back(plan.laptop ? around(3.3f, 2.4f, 1.9f, 1.7f) : around(3.3f, 2.4f, 2.2f, 2.2f));
    out.push_back(around(1.25f, 2.75f, 0.92f, 0.92f));  // Coin cell
    out.push_back(around(2.02f, 2.75f, 0.52f, 0.42f));  // Firmware
    out.push_back(around(-4.45f, 3.92f, 0.72f, 0.72f)); // Sound
    if (plan.laptop) {
        out.push_back({5.2f, 0.3f, 1.8f, 1.6f});
        out.push_back(around(5.9f, 2.75f, 0.8f, 0.8f));
        out.push_back({6.1f, -5.8f - plan.back(), 1.0f, 6.6f + plan.back()});
        out.push_back({-6.7f, -3.0f, 0.95f, 4.2f});
        out.push_back(around(plan.battery_x(), plan.battery_z() - 1.2f, 1.2f, 0.9f));
    } else {
        out.push_back({-5.4f, -3.95f, 0.95f, 4.55f});           // Ports
        out.push_back(around(5.50f, -1.2f, 0.75f, 2.5f));       // Power
        out.push_back({5.1f, 1.25f, 1.1f, 2.1f});               // SATA
        out.push_back(around(-1.6f, 4.15f, 2.6f, 0.36f));       // Small slot
        out.push_back(around(-3.85f, 3.92f, 0.5f, 1.2f));       // Sound capacitors
        out.push_back(around(4.65f, 3.85f, 0.85f, 0.6f));       // Start codes
        out.push_back({-3.7f, 4.60f + plan.front(), 7.2f, 0.4f}); // Headers
        for (float x : {-5.0f, 0.95f, 5.80f}) {
            for (float z : {-4.12f - plan.back(), 0.95f, 4.72f + plan.front()}) out.push_back(around(x, z, 0.44f, 0.44f));
        }
        for (float x : {0.55f, 4.55f}) out.push_back(around(x, -4.18f - plan.back(), 0.6f, 0.36f));
        out.push_back(around(5.75f, 4.35f + plan.front(), 0.6f, 0.36f));
        if (!in.name.empty()) out.push_back({0.10f, 4.14f + plan.front(), kNameWidth + 0.1f, 0.42f});
    }
    return out;
}

namespace {
struct Filling {
    ComponentId id = ComponentId::None; // None: only a row of chips
    float x = 0.0f, z = 0.0f, w = 0.0f, d = 0.0f, h = 0.0f;
    bool four_sides = false;
    std::vector<Chip> chips{}; // The row, or what stands around the part
};

// Fills what is left free: rows of small parts around larger ones, like on a real board
std::vector<Filling> place_filling(const BoardModelInput& in) {
    const Rectangle area = board_area(in.plan);
    std::vector<Filling> out;
    std::vector<Rectangle> taken = board_keep_out(in);
    Dice dice(20251226u);
    const int tries = static_cast<int>(area.width * area.height * 9.0f);
    int chips_left = static_cast<int>(area.width * area.height / 7.0f);
    for (int i = 0; i < tries; ++i) {
        const float x = area.x + 0.15f + dice.next() * (area.width - 0.3f), z = area.y + 0.15f + dice.next() * (area.height - 0.3f);
        const float pick = dice.next();
        const bool along = dice.next() < 0.5f;
        auto free_place = [&](Rectangle r) {
            if (r.x < area.x || r.y < area.y || r.x + r.width > area.x + area.width || r.y + r.height > area.y + area.height || overlaps(taken, r)) return false;
            taken.push_back(r);
            return true;
        };
        if (chips_left > 0 && pick < 0.22f) {
            const float w = dice.in(0.16f, 0.38f), d = w * dice.in(0.8f, 1.3f);
            if (!free_place(around(x, z, w + 0.34f, d + 0.34f))) continue;
            --chips_left;
            Filling f{ComponentId::SmallChip, x, z, w, d, dice.in(0.05f, 0.08f)};
            f.four_sides = dice.next() < 0.4f;
            for (int c = 0; c < 4; ++c) {
                f.chips.push_back({x + (c < 2 ? -1.0f : 1.0f) * (w * 0.5f + 0.12f), z + (static_cast<float>(c % 2) - 0.5f) * d * 0.7f, c % 2 == 0, false});
            }
            out.push_back(std::move(f));
        } else if (pick < 0.30f) {
            const float w = dice.in(0.18f, 0.26f);
            if (free_place(around(x, z, w + 0.10f, w + 0.10f))) out.push_back({ComponentId::PowerCoil, x, z, w, w, w * 0.48f});
        } else if (pick < 0.36f && !in.plan.laptop) {
            if (free_place(around(x, z, 0.32f, 0.32f))) out.push_back({ComponentId::CanCapacitor, x, z, 0.23f, 0.23f, 0.24f});
        } else {
            const int count = 2 + static_cast<int>(dice.next() * 5.0f);
            const float step = 0.085f;
            const float len = step * static_cast<float>(count);
            const Rectangle r = along ? around(x, z, len + 0.08f, 0.18f) : around(x, z, 0.18f, len + 0.08f);
            if (!free_place(r)) continue;
            const bool caps = dice.next() < 0.6f;
            Filling f;
            for (int c = 0; c < count; ++c) {
                const float at = (static_cast<float>(c) - static_cast<float>(count - 1) * 0.5f) * step;
                f.chips.push_back({along ? x + at : x, along ? z : z + at, caps, !along});
            }
            out.push_back(std::move(f));
        }
    }
    return out;
}
} // namespace

std::vector<SmallPart> board_small_parts(const BoardModelInput& in) {
    std::vector<SmallPart> out;
    auto add = [&](ComponentId id, float x, float z, float w, float d, float h) { out.push_back({id, {x, kTop + h * 0.5f, z}, {w, h, d}}); };
    auto add_chip = [&](const Chip& c, float dz) {
        add(c.cap ? ComponentId::ChipCapacitor : ComponentId::ChipResistor, c.x, c.z + dz, c.along_x ? 0.085f : 0.045f, c.along_x ? 0.045f : 0.085f, c.cap ? 0.040f : 0.020f);
    };
    for (const Filling& f : place_filling(in)) {
        if (f.id != ComponentId::None) add(f.id, f.x, f.z, f.w, f.d, f.h);
        for (const Chip& c : f.chips) add_chip(c, 0.0f);
    }
    for (int k = 0; k < in.plan.sockets; ++k) {
        for (const Chip& c : socket_strips()) add_chip(c, in.plan.socket_offset(k).z);
    }
    if (!in.plan.laptop) {
        for (const Vector2& p : fan_headers(in.plan)) add(ComponentId::FanHeader, p.x, p.y, 0.42f, 0.18f, 0.27f);
        for (float x : kPinHeaders) add(ComponentId::PinHeader, x, pin_header_z(in.plan), 0.62f, 0.18f, 0.22f);
    }
    return out;
}

void build_board_mesh(const BoardModelInput& in, Sink& s, const std::function<void(Vector3)>& move_to) {
    const BoardPlan& plan = in.plan;
    const Rectangle area = board_area(plan);
    const float floor = plan.laptop ? -0.185f : -0.42f;
    if (plan.laptop) {
        laptop_parts(s, plan);
    } else {
        s.box({area.x + area.width * 0.5f, 0.0f, area.y + area.height * 0.5f}, {area.width, 0.24f, area.height}, {24, 25, 28, 255}, finish::pcb, 0.0f);
        desktop_parts(s, plan);
        for (float x : {-5.0f, 5.80f}) { // Feet
            for (float z : {area.y + 0.3f, area.y + area.height - 0.3f}) s.cylinder({x, floor, z}, 0.13f, 0.13f, 0.32f, 12, kGold, finish::satin_metal);
        }
    }
    for (int k = 0; k < plan.sockets; ++k) {
        move_to(plan.socket_offset(k));
        socket_area(s, plan);
    }
    move_to({});

    // Battery holder, firmware chip, sound chip
    s.ring({1.25f, kTop, 2.75f}, 0.375f, 0.43f, 0.07f, 32, {24, 24, 25, 255}, finish::plastic);
    s.cylinder({1.25f, 0.14f, 2.75f}, 0.36f, 0.36f, 0.09f, 36, {206, 206, 203, 255}, finish::brushed, 0.018f);
    s.cylinder({1.25f, 0.231f, 2.75f}, 0.29f, 0.29f, 0.003f, 36, {188, 188, 186, 255}, finish::brushed);
    s.box({1.25f, 0.245f, 2.36f}, {0.14f, 0.05f, 0.20f}, kSteel, finish::metal, 0.012f);
    chip(s, 2.02f, 2.75f, 0.30f, 0.26f, 0.09f, 4, false);
    chip(s, -4.45f, 3.92f, 0.44f, 0.44f, 0.09f, 10, true);

    for (const Filling& f : place_filling(in)) {
        switch (f.id) {
            case ComponentId::SmallChip:
                chip(s, f.x, f.z, f.w, f.d, f.h, std::max(3, static_cast<int>(f.d / 0.055f)), f.four_sides);
                break;
            case ComponentId::PowerCoil:
                s.box({f.x, kTop + f.h * 0.5f, f.z}, {f.w, f.h, f.d}, {58, 58, 60, 255}, finish::rubber, 0.022f);
                break;
            case ComponentId::CanCapacitor:
                s.box({f.x, kTop + 0.012f, f.z}, {f.w, 0.024f, f.d}, {20, 20, 21, 255}, finish::plastic, 0.0f);
                s.cylinder({f.x, kTop + 0.02f, f.z}, 0.10f, 0.10f, 0.22f, 20, {190, 190, 188, 255}, finish::metal, 0.016f);
                s.box({f.x - 0.055f, kTop + 0.242f, f.z}, {0.05f, 0.003f, 0.13f}, {30, 30, 60, 255}, finish::label, 0.0f);
                break;
            default: break;
        }
        for (const Chip& c : f.chips) (c.cap ? capacitor : resistor)(s, c.x, c.z, c.along_x, 1.0f);
    }

    // Last, so that the board hides most of it before its light is computed
    s.begin({40, 40, 41, 255}, finish::desk); // What everything lies on
    s.quad({-60.0f, floor, -60.0f}, {60.0f, floor, -60.0f}, {60.0f, floor, 60.0f}, {-60.0f, floor, 60.0f}, {0.0f, 1.0f, 0.0f});
    s.end();
}

namespace {
// Draws lines with soft edges into the board picture
class Canvas {
public:
    Canvas(const Rectangle& area, Color base) : area_(area) {
        scale_ = std::min(210.0f, 4096.0f / std::max(area.width, area.height));
        w_ = static_cast<int>(area.width * scale_);
        h_ = static_cast<int>(area.height * scale_);
        image_ = GenImageColor(w_, h_, {base.r, base.g, base.b, 60});
        px_ = static_cast<Color*>(image_.data);
    }
    float scale() const { return scale_; }
    Image& image() { return image_; }
    Vector2 at(float x, float z) const { return {(x - area_.x) * scale_, (z - area_.y) * scale_}; }

    void line(Vector2 a, Vector2 b, float width, Color c) { // Board units, alpha of c = copper height
        a = at(a.x, a.y);
        b = at(b.x, b.y);
        const float r = width * 0.5f * scale_;
        const float dx = b.x - a.x, dy = b.y - a.y, len2 = std::max(0.0001f, dx * dx + dy * dy);
        paint(std::min(a.x, b.x) - r, std::min(a.y, b.y) - r, std::max(a.x, b.x) + r, std::max(a.y, b.y) + r, c, [&](float x, float y) {
            const float t = std::clamp(((x - a.x) * dx + (y - a.y) * dy) / len2, 0.0f, 1.0f);
            return r - std::hypot(x - a.x - dx * t, y - a.y - dy * t);
        });
    }
    void path(const std::vector<Vector2>& p, float width, Color c) {
        for (size_t i = 1; i < p.size(); ++i) line(p[i - 1], p[i], width, c);
    }
    void dot(float x, float z, float radius, Color c) { line({x, z}, {x, z}, radius * 2.0f, c); }
    void via(float x, float z, Color copper) {
        dot(x, z, 0.026f, {copper.r, copper.g, copper.b, 235});
        dot(x, z, 0.012f, {8, 8, 9, 40});
    }
    void rect(Rectangle r, Color c) {
        const Vector2 a = at(r.x, r.y), b = at(r.x + r.width, r.y + r.height);
        paint(a.x, a.y, b.x, b.y, c, [&](float x, float y) { return std::min({x - a.x, b.x - x, y - a.y, b.y - y}); });
    }
    void frame(Rectangle r, float width, Color c) {
        path({{r.x, r.y}, {r.x + r.width, r.y}, {r.x + r.width, r.y + r.height}, {r.x, r.y + r.height}, {r.x, r.y}}, width, c);
    }

private:
    template <class Distance>
    void paint(float x0, float y0, float x1, float y1, Color c, Distance inside) {
        const int ax = std::max(0, static_cast<int>(x0) - 1), ay = std::max(0, static_cast<int>(y0) - 1);
        const int bx = std::min(w_ - 1, static_cast<int>(x1) + 1), by = std::min(h_ - 1, static_cast<int>(y1) + 1);
        for (int y = ay; y <= by; ++y) {
            for (int x = ax; x <= bx; ++x) {
                const float k = std::clamp(inside(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f) + 0.5f, 0.0f, 1.0f);
                if (k <= 0.0f) continue;
                Color& p = px_[y * w_ + x];
                auto mix = [k](unsigned char from, unsigned char to) { return static_cast<unsigned char>(std::lround(static_cast<float>(from) + (static_cast<float>(to) - static_cast<float>(from)) * k)); };
                p = {mix(p.r, c.r), mix(p.g, c.g), mix(p.b, c.b), mix(p.a, c.a)};
            }
        }
    }
    Rectangle area_;
    float scale_ = 1.0f;
    int w_ = 0, h_ = 0;
    Image image_{};
    Color* px_ = nullptr;
};
} // namespace

Image paint_board(const BoardModelInput& in, const Font& font) {
    const BoardPlan& plan = in.plan;
    const Rectangle area = board_area(plan);
    const Color mask = plan.laptop ? Color{17, 33, 40, 255} : Color{22, 23, 26, 255};
    const Color trace = plan.laptop ? Color{32, 58, 66, 110} : Color{41, 43, 48, 110};
    const Color pour = plan.laptop ? Color{21, 39, 46, 78} : Color{26, 27, 31, 78};
    const Color pad{198, 164, 96, 240}, print{168, 168, 164, 62};
    Canvas c(area, mask);
    Dice dice(77u);

    // Ground areas, cut by bundles of traces with 45 degree bends
    for (int i = 0; i < static_cast<int>(area.width * area.height / 5.0f); ++i) {
        const float x = area.x + dice.next() * area.width, z = area.y + dice.next() * area.height;
        c.rect(around(x, z, dice.in(0.5f, 2.2f), dice.in(0.4f, 1.6f)), pour);
    }
    const int bundles = static_cast<int>(area.width * area.height * 1.1f);
    for (int i = 0; i < bundles; ++i) {
        const Vector2 from{area.x + dice.next() * area.width, area.y + dice.next() * area.height};
        const bool along = dice.next() < 0.5f;
        const float first = dice.in(0.4f, 2.2f) * (dice.next() < 0.5f ? -1.0f : 1.0f), bend = dice.in(0.15f, 0.8f) * (dice.next() < 0.5f ? -1.0f : 1.0f);
        const float last = dice.in(0.3f, 1.8f) * (first < 0.0f ? -1.0f : 1.0f);
        const float step = std::copysign(std::abs(bend), first);
        const int lanes = 1 + static_cast<int>(dice.next() * 7.0f);
        for (int l = 0; l < lanes; ++l) {
            // Lanes shift along the bend too, so their distance stays the same around the corner
            const float o = 0.042f * static_cast<float>(l), k = o * 0.414f * (first * bend > 0.0f ? -1.0f : 1.0f);
            auto p = [&](float a, float b) { return along ? Vector2{from.x + a, from.y + b} : Vector2{from.x + b, from.y + a}; };
            const std::vector<Vector2> way{p(0.0f, o), p(first + k, o), p(first + step + k, bend + o), p(first + step + last, bend + o)};
            c.path(way, 0.016f, trace);
            if (dice.next() < 0.6f) c.via(way.front().x, way.front().y, trace);
            if (dice.next() < 0.6f) c.via(way.back().x, way.back().y, trace);
        }
    }
    for (int i = 0; i < static_cast<int>(area.width * area.height * 5.0f); ++i) c.via(area.x + dice.next() * area.width, area.y + dice.next() * area.height, trace);

    // The lanes people look at: processor to memory with their length matching, to the slots and to the chipset
    const Color lane = plan.laptop ? Color{44, 78, 88, 135} : Color{54, 57, 65, 135};
    for (int k = 0; k < plan.sockets; ++k) {
        const float dz = plan.socket_offset(k).z;
        c.rect({-0.30f, -2.34f + dz, 1.75f, 1.52f}, mask);
        for (int l = 0; l < 25; ++l) {
            const float z = -2.30f + 0.060f * static_cast<float>(l) + dz;
            std::vector<Vector2> way{{-0.24f, z}, {0.10f, z}};
            if (l % 5 == 2) { // Longer way for the short lanes
                for (int m = 0; m < 9; ++m) {
                    const float x = 0.14f + 0.075f * static_cast<float>(m);
                    way.push_back({x, z + (m % 2 == 0 ? -0.018f : 0.018f)});
                    way.push_back({x + 0.045f, z + (m % 2 == 0 ? -0.018f : 0.018f)});
                }
            }
            way.push_back({1.42f, z});
            c.path(way, 0.017f, lane);
        }
    }
    for (int l = 0; l < 16; ++l) {
        const float x = -2.38f + 0.125f * static_cast<float>(l);
        for (float o : {0.0f, 0.034f}) c.path({{x + o, -0.05f}, {x + o, 1.62f + plan.front()}}, 0.015f, lane);
    }
    for (int l = 0; l < 8; ++l) {
        const float o = 0.055f * static_cast<float>(l);
        c.path({{-0.15f + o, -0.72f + o * 0.4f}, {0.35f + o, -0.22f + o * 0.4f}, {2.0f + o * 0.6f, 1.43f - o}, {2.6f, 1.63f - o * 0.5f}}, 0.016f, lane);
    }

    // Copper that lies open
    for (const DriveSpot& d : in.drives) {
        if (!d.m2) continue;
        for (int i = 0; i < 30; ++i) c.rect(around(d.pos.x - 1.86f, d.pos.z - 0.36f + 0.025f * static_cast<float>(i), 0.10f, 0.014f), pad);
        c.dot(d.pos.x + 1.70f, d.pos.z, 0.10f, pad);
    }
    for (int i = 0; i < 60; ++i) { // Test points
        const float x = area.x + dice.next() * area.width, z = area.y + dice.next() * area.height;
        c.dot(x, z, 0.022f, pad);
    }
    if (!plan.laptop) { // The sound part is separated by a gap in the copper
        c.path({{-3.35f, 5.0f + plan.front()}, {-3.35f, 3.45f}, {-5.3f, 3.45f}}, 0.035f, {120, 98, 52, 60});
    }

    // Print
    auto text = [&](float x, float z, const char* what, float size, bool turned = false) {
        const float px = size * c.scale();
        Image t = ImageTextEx(font, what, px, px * 0.04f, WHITE);
        if (turned) ImageRotateCCW(&t);
        ImageFormat(&t, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
        const Vector2 at = c.at(x, z);
        const Color* from = static_cast<const Color*>(t.data);
        Image& to = c.image();
        Color* out = static_cast<Color*>(to.data);
        for (int y = 0; y < t.height; ++y) {
            for (int i = 0; i < t.width; ++i) {
                const int ox = static_cast<int>(at.x) + i, oy = static_cast<int>(at.y) + y;
                if (ox < 0 || oy < 0 || ox >= to.width || oy >= to.height) continue;
                const float k = static_cast<float>(from[y * t.width + i].a) / 255.0f;
                Color& p = out[oy * to.width + ox];
                p.r = static_cast<unsigned char>(Lerp(p.r, print.r, k));
                p.g = static_cast<unsigned char>(Lerp(p.g, print.g, k));
                p.b = static_cast<unsigned char>(Lerp(p.b, print.b, k));
            }
        }
        UnloadImage(t);
    };
    const float line = 0.016f;
    for (int k = 0; k < plan.sockets; ++k) {
        const float dz = plan.socket_offset(k).z;
        c.frame(around(-1.6f, -1.6f + dz, 3.06f, 3.06f), line, print);
        text(-0.02f, -0.35f + dz, TextFormat("CPU%d", k + 1), 0.20f);
    }
    int number = 0;
    for (const DimmPlace& p : in.dimms) {
        if (p.socket < 0) continue;
        const float dz = plan.socket_offset(p.socket).z;
        ++number;
        if (p.flat) {
            c.frame({p.x - 0.18f, -3.72f + dz, 1.26f, 4.24f}, line, print);
        } else if (p.width >= 0.99f) {
            c.frame(around(p.x, -1.6f + dz, 0.34f, 4.50f), line, print);
            text(p.x - 0.09f, 0.72f + dz, TextFormat("DIMM%d", number), 0.13f, true);
        }
    }
    for (const DriveSpot& d : in.drives) {
        if (!d.m2) continue;
        c.frame(around(d.pos.x, d.pos.z, 3.56f, 0.94f), line, print);
        text(d.pos.x + 1.86f, d.pos.z - 0.10f, "M.2", 0.16f);
    }
    for (int k = 0; k < std::max(1, static_cast<int>(plan.cards.size())) && !plan.laptop; ++k) text(2.10f, 1.46f + plan.card_offset(k).z, "PCIE", 0.14f);
    c.frame(around(3.3f, 2.4f, plan.laptop ? 1.84f : 2.12f, plan.laptop ? 1.64f : 2.12f), line, print);
    text(1.66f, 2.28f, "+", 0.22f);
    text(1.84f, 2.94f, "BIOS", 0.12f);
    text(-4.72f, 4.24f, "AUDIO", 0.12f);
    if (!plan.laptop) {
        text(4.90f, -2.46f, "ATX", 0.14f);
        text(4.70f, 1.32f, "SATA", 0.13f);
        if (!in.name.empty()) { // A long name is printed smaller
            const float wide = MeasureTextEx(font, in.name.c_str(), 100.0f, 4.0f).x / 100.0f; // At size 1
            const float size = std::min(0.32f, kNameWidth / std::max(1.0f, wide));
            text(0.15f, 4.33f - size * 0.5f + plan.front(), in.name.c_str(), size);
        }
    }
    for (const Rectangle& r : board_keep_out(in)) { // Marks at the corners of the larger parts
        if (r.width > 0.6f && r.height > 0.6f) c.path({{r.x + 0.02f, r.y + 0.10f}, {r.x + 0.02f, r.y + 0.02f}, {r.x + 0.10f, r.y + 0.02f}}, line, print);
    }
    return c.image();
}

} // namespace mb
