#include "scene/geometry.hpp"

#include "raymath.h"
#include "rlgl.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mb {

namespace {
class ImmediateSink final : public Sink {
public:
    void begin(Color color, Finish finish) override {
        rlBegin(RL_TRIANGLES);
        rlColor4ub(color.r, color.g, color.b, static_cast<unsigned char>(static_cast<float>(color.a) * Opacity::now()));
        rlTexCoord2f(finish.code, finish.rough);
    }
    void vertex(Vector3 p, Vector3 n) override {
        rlNormal3f(n.x, n.y, n.z);
        rlVertex3f(p.x, p.y, p.z);
    }
    void end() override {
        rlEnd();
        rlTexCoord2f(0.0f, 0.0f); // Plain raylib shapes that follow are values
    }
};
} // namespace

Sink& now() {
    static ImmediateSink sink;
    return sink;
}

void Sink::tri(Vector3 a, Vector3 b, Vector3 c, Vector3 na, Vector3 nb, Vector3 nc) {
    const Vector3 face = Vector3CrossProduct(Vector3Subtract(b, a), Vector3Subtract(c, a));
    vertex(a, na);
    if (Vector3DotProduct(face, Vector3Add(na, Vector3Add(nb, nc))) >= 0.0f) {
        vertex(b, nb);
        vertex(c, nc);
    } else {
        vertex(c, nc);
        vertex(b, nb);
    }
}

void Sink::box(Vector3 c, Vector3 size, Color color, Finish finish, float bevel) {
    const float x = size.x * 0.5f, y = size.y * 0.5f, z = size.z * 0.5f;
    const float thin = std::min({size.x, size.y * 2.0f, size.z});
    const float b = std::min(bevel < 0.0f ? 0.022f : bevel, thin * 0.24f);
    begin(color, finish);
    const float top = c.y + y, side = top - b, low = c.y - y;
    const Vector3 lo[4] = {{c.x - x, low, c.z - z}, {c.x + x, low, c.z - z}, {c.x + x, low, c.z + z}, {c.x - x, low, c.z + z}};
    Vector3 hi[4], in[4];
    for (int i = 0; i < 4; ++i) {
        hi[i] = {lo[i].x, side, lo[i].z};
        in[i] = {lo[i].x + (i == 0 || i == 3 ? b : -b), top, lo[i].z + (i < 2 ? b : -b)};
    }
    static constexpr Vector3 kOut[4] = {{0, 0, -1}, {1, 0, 0}, {0, 0, 1}, {-1, 0, 0}};
    for (int i = 0; i < 4; ++i) {
        const int j = (i + 1) % 4;
        quad(lo[i], lo[j], hi[j], hi[i], kOut[i]);
        if (b > 0.0001f) quad(hi[i], hi[j], in[j], in[i], {kOut[i].x * 0.7071f, 0.7071f, kOut[i].z * 0.7071f});
    }
    quad(in[0], in[1], in[2], in[3], {0.0f, 1.0f, 0.0f});
    end();
}

void Sink::cylinder(Vector3 base, float r_bottom, float r_top, float height, int sides, Color color, Finish finish, float bevel) {
    begin(color, finish);
    const float b = std::min({bevel, r_top * 0.5f, height * 0.5f});
    const float slope = (r_bottom - r_top) / std::max(0.0001f, height);
    const Vector3 mid{base.x, base.y + height, base.z};
    auto at = [&](float a, float r, float y) { return Vector3{base.x + std::cos(a) * r, base.y + y, base.z + std::sin(a) * r}; };
    auto out = [&](float a, float up) { return Vector3Normalize({std::cos(a), up, std::sin(a)}); };
    for (int i = 0; i < sides; ++i) {
        const float a0 = 2.0f * PI * static_cast<float>(i) / static_cast<float>(sides);
        const float a1 = 2.0f * PI * static_cast<float>(i + 1) / static_cast<float>(sides);
        const Vector3 n0 = out(a0, slope), n1 = out(a1, slope);
        const Vector3 p0 = at(a0, r_bottom, 0.0f), p1 = at(a1, r_bottom, 0.0f), q0 = at(a0, r_top, height - b), q1 = at(a1, r_top, height - b);
        tri(p0, p1, q1, n0, n1, n1);
        tri(p0, q1, q0, n0, n1, n0);
        const Vector3 t0 = at(a0, r_top - b, height), t1 = at(a1, r_top - b, height);
        if (b > 0.0001f) {
            const Vector3 m0 = out(a0, 1.0f), m1 = out(a1, 1.0f);
            tri(q0, q1, t1, m0, m1, m1);
            tri(q0, t1, t0, m0, m1, m0);
        }
        tri(mid, t0, t1, {0.0f, 1.0f, 0.0f});
    }
    end();
}

void Sink::ring(Vector3 base, float inner, float outer, float height, int sides, Color color, Finish finish) {
    begin(color, finish);
    auto at = [&](float a, float r, float y) { return Vector3{base.x + std::cos(a) * r, base.y + y, base.z + std::sin(a) * r}; };
    for (int i = 0; i < sides; ++i) {
        const float a0 = 2.0f * PI * static_cast<float>(i) / static_cast<float>(sides);
        const float a1 = 2.0f * PI * static_cast<float>(i + 1) / static_cast<float>(sides);
        const Vector3 n0{std::cos(a0), 0.0f, std::sin(a0)}, n1{std::cos(a1), 0.0f, std::sin(a1)};
        tri(at(a0, outer, 0), at(a1, outer, 0), at(a1, outer, height), n0, n1, n1);
        tri(at(a0, outer, 0), at(a1, outer, height), at(a0, outer, height), n0, n1, n0);
        const Vector3 m0 = Vector3Negate(n0), m1 = Vector3Negate(n1);
        tri(at(a0, inner, 0), at(a1, inner, 0), at(a1, inner, height), m0, m1, m1);
        tri(at(a0, inner, 0), at(a1, inner, height), at(a0, inner, height), m0, m1, m0);
        quad(at(a0, inner, height), at(a1, inner, height), at(a1, outer, height), at(a0, outer, height), {0.0f, 1.0f, 0.0f});
    }
    end();
}

void Sink::tube(Vector3 a, Vector3 b, float radius, int sides, Color color, Finish finish) {
    const Vector3 axis = Vector3Normalize(Vector3Subtract(b, a));
    const Vector3 u = Vector3Normalize(Vector3CrossProduct(axis, std::abs(axis.y) < 0.9f ? Vector3{0, 1, 0} : Vector3{1, 0, 0}));
    const Vector3 v = Vector3CrossProduct(axis, u);
    begin(color, finish);
    for (int i = 0; i < sides; ++i) {
        const float a0 = 2.0f * PI * static_cast<float>(i) / static_cast<float>(sides);
        const float a1 = 2.0f * PI * static_cast<float>(i + 1) / static_cast<float>(sides);
        const Vector3 n0 = Vector3Add(Vector3Scale(u, std::cos(a0)), Vector3Scale(v, std::sin(a0)));
        const Vector3 n1 = Vector3Add(Vector3Scale(u, std::cos(a1)), Vector3Scale(v, std::sin(a1)));
        const Vector3 r0 = Vector3Scale(n0, radius), r1 = Vector3Scale(n1, radius);
        tri(Vector3Add(a, r0), Vector3Add(a, r1), Vector3Add(b, r1), n0, n1, n1);
        tri(Vector3Add(a, r0), Vector3Add(b, r1), Vector3Add(b, r0), n0, n1, n0);
        tri(a, Vector3Add(a, r0), Vector3Add(a, r1), Vector3Negate(axis));
        tri(b, Vector3Add(b, r0), Vector3Add(b, r1), axis);
    }
    end();
}

void Sink::ball(Vector3 c, float radius, Color color, Finish finish) {
    constexpr int kRings = 6, kSides = 10;
    begin(color, finish);
    auto dir = [](int ring, int side) {
        const float t = PI * static_cast<float>(ring) / kRings, a = 2.0f * PI * static_cast<float>(side) / kSides;
        return Vector3{std::sin(t) * std::cos(a), std::cos(t), std::sin(t) * std::sin(a)};
    };
    auto put = [&](Vector3 n) { return Vector3Add(c, Vector3Scale(n, radius)); };
    for (int r = 0; r < kRings; ++r) {
        for (int s = 0; s < kSides; ++s) {
            const Vector3 a = dir(r, s), b = dir(r, s + 1), d = dir(r + 1, s), e = dir(r + 1, s + 1);
            if (r > 0) tri(put(a), put(b), put(e), a, b, e);
            if (r + 1 < kRings) tri(put(a), put(e), put(d), a, e, d);
        }
    }
    end();
}

void Sink::pipe(const std::vector<Vector3>& way, float radius, int sides, Color color, Finish finish) {
    // Cut every corner into a short curve, otherwise the bends look like broken sticks
    std::vector<Vector3> path;
    for (size_t i = 0; i < way.size(); ++i) {
        if (i == 0 || i + 1 == way.size()) {
            path.push_back(way[i]);
            continue;
        }
        const float before = Vector3Distance(way[i - 1], way[i]), after = Vector3Distance(way[i], way[i + 1]);
        const float cut = std::min({radius * 5.0f, before * 0.45f, after * 0.45f});
        const Vector3 from = Vector3Lerp(way[i], way[i - 1], cut / std::max(0.0001f, before));
        const Vector3 to = Vector3Lerp(way[i], way[i + 1], cut / std::max(0.0001f, after));
        for (int k = 0; k <= 5; ++k) {
            const float t = static_cast<float>(k) / 5.0f;
            path.push_back(Vector3Lerp(Vector3Lerp(from, way[i], t), Vector3Lerp(way[i], to, t), t));
        }
    }
    for (size_t i = 1; i < path.size(); ++i) {
        tube(path[i - 1], path[i], radius, sides, color, finish);
        if (i + 1 < path.size()) ball(path[i], radius, color, finish);
    }
}

void MeshSink::vertex(Vector3 p, Vector3 n) {
    points_.insert(points_.end(), {p.x + offset_.x, p.y + offset_.y, p.z + offset_.z});
    normals_.insert(normals_.end(), {n.x, n.y, n.z});
    finishes_.insert(finishes_.end(), {finish_.code, finish_.rough});
    colors_.insert(colors_.end(), {color_.r, color_.g, color_.b, color_.a});
}

Mesh MeshSink::upload() const {
    Mesh mesh{};
    mesh.vertexCount = static_cast<int>(vertex_count());
    mesh.triangleCount = mesh.vertexCount / 3;
    if (mesh.vertexCount == 0) return mesh;
    auto copy = [](const auto& from) {
        const size_t bytes = from.size() * sizeof(from[0]);
        void* to = MemAlloc(static_cast<unsigned int>(bytes));
        std::memcpy(to, from.data(), bytes);
        return to;
    };
    mesh.vertices = static_cast<float*>(copy(points_));
    mesh.normals = static_cast<float*>(copy(normals_));
    mesh.texcoords = static_cast<float*>(copy(finishes_));
    mesh.colors = static_cast<unsigned char*>(copy(colors_));
    UploadMesh(&mesh, false);
    return mesh;
}

void draw_block(Vector3 center, float w, float h, float d, Color color) {
    now().box(center, {w, h, d}, color, finish::data, 0.012f);
}

void draw_round(Vector3 base, float r_top, float r_bottom, float height, int sides, Color color) {
    now().cylinder(base, r_bottom, r_top, height, sides, color, finish::data, std::min(0.012f, height * 0.2f));
}

} // namespace mb
