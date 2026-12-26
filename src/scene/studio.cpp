#include "scene/studio.hpp"

#include "raymath.h"
#include "rlgl.h"

#include <algorithm>
#include <cmath>

namespace mb {

namespace {
constexpr Vector3 kToLamp{-0.46f, 0.80f, -0.34f}; // Behind and to the left, so shadows fall towards the viewer
constexpr float kLampDistance = 40.0f;
constexpr float kEyeAbove = 12.0f; // Height of the camera that looks straight down
constexpr int kShadowSlot = 13, kHeightSlot = 14, kBoardSlot = 15; // Far from the slots raylib uses itself

constexpr const char* kVertex = R"(
#version 330
in vec3 vertexPosition;
in vec2 vertexTexCoord;
in vec3 vertexNormal;
in vec4 vertexColor;

uniform mat4 mvp;

out vec3 fragPosition;
out vec3 fragNormal;
out vec4 fragColor;
flat out vec2 fragFinish;

void main() {
    // Vertices arrive in world space, the batch has moved them already
    fragPosition = vertexPosition;
    fragNormal = vertexNormal;
    fragColor = vertexColor;
    fragFinish = vertexTexCoord;
    gl_Position = mvp * vec4(vertexPosition, 1.0);
}
)";

constexpr const char* kDepthFragment = R"(
#version 330
in vec3 fragPosition;
in vec3 fragNormal;
in vec4 fragColor;
flat in vec2 fragFinish;
out vec4 finalColor;

void main() {
    if (fragFinish.x > 5.5 && fragFinish.x < 7.5) discard; // Light throws no shadow
    // A part that fades away loses its shadow point by point, not at once. Glass throws none.
    float grain = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    if ((fragColor.a - 0.2) / 0.75 < grain + 0.001) discard;
    finalColor = vec4(1.0);
}
)";

constexpr const char* kFragment = R"(
#version 330
in vec3 fragPosition;
in vec3 fragNormal;
in vec4 fragColor;
flat in vec2 fragFinish;

uniform vec4 colDiffuse;
uniform vec3 uViewPos;
uniform vec3 uToLamp;
uniform mat4 uShadowClip;
uniform mat4 uHeightClip;
uniform float uHeightEye;
uniform float uHeightDepth;
uniform vec4 uBoardArea;
uniform vec4 uBackground;
uniform vec3 uStage;
uniform int uSamples; // Fewer on a slow graphics chip
uniform sampler2D uShadowMap;
uniform sampler2D uHeightMap;
uniform sampler2D uBoardMap;

out vec4 finalColor;

const float PI = 3.14159265;

// Evenly spread points on a disk
vec2 disk(int i, int n, float turn) {
    float r = sqrt((float(i) + 0.5) / float(n));
    float a = float(i) * 2.399963 + turn;
    return vec2(cos(a), sin(a)) * r;
}

float grain(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }

// Soft near the part that throws the shadow, softer far from it
float lamp_visible(vec3 p, vec3 n, float turn) {
    vec4 c = uShadowClip * vec4(p + n * 0.022, 1.0);
    vec3 s = c.xyz * 0.5 + 0.5;
    if (s.x <= 0.0 || s.x >= 1.0 || s.y <= 0.0 || s.y >= 1.0) return 1.0;
    float unit = 0.5 / uStage.z; // One unit of the scene in the map
    float bias = 0.00002;
    float gap = 0.0, hits = 0.0;
    int looks = min(uSamples, 8);
    for (int i = 0; i < looks; ++i) {
        float d = texture(uShadowMap, s.xy + disk(i, looks, turn) * 0.16 * unit).r;
        if (d < s.z - bias) { gap += s.z - d; hits += 1.0; }
    }
    if (hits < 0.5) return 1.0;
    float width = clamp(gap / hits * 1000.0 * 0.11, 0.012, 0.20) * unit;
    float lit = 0.0;
    for (int i = 0; i < uSamples; ++i) {
        lit += texture(uShadowMap, s.xy + disk(i, uSamples, turn) * width).r < s.z - bias ? 0.0 : 1.0;
    }
    return lit / float(uSamples);
}

// Everything on the board stands on it, so a map of heights is enough to find dark gaps
float openness(vec3 p, vec3 n, float turn) {
    vec4 c = uHeightClip * vec4(p, 1.0);
    vec2 uv = c.xy * 0.5 + 0.5;
    float unit = 0.5 / uStage.z;
    vec2 to_map = vec2(1.0, -1.0) * unit;
    uv += n.xz * 0.07 * to_map;
    float shade = 0.0;
    for (int i = 0; i < uSamples; ++i) {
        vec2 o = disk(i, uSamples, turn) * 0.62;
        float h = uHeightEye - texture(uHeightMap, uv + o * to_map).r * uHeightDepth;
        float rise = h - p.y - 0.015;
        float d = length(o) + 0.03;
        shade += clamp(rise / sqrt(rise * rise + d * d), 0.0, 1.0) * (1.0 - smoothstep(0.30, 0.66, d) * 0.55);
    }
    return clamp(1.0 - shade / float(uSamples) * 1.15, 0.0, 1.0);
}

float panel(vec2 q, vec2 center, vec2 half_size, float blur) {
    vec2 d = abs(q - center) - half_size;
    vec2 e = 1.0 - smoothstep(vec2(-blur), vec2(blur), d);
    return e.x * e.y;
}

// The room as polished metal sees it: dark walls, a large lamp above, a narrow one at the side
vec3 room(vec3 d, float rough) {
    vec3 c = mix(vec3(0.030, 0.031, 0.034), vec3(0.120, 0.126, 0.138), smoothstep(-0.25, 0.9, d.y));
    float blur = 0.05 + rough * 1.3;
    if (d.y > 0.02) {
        vec2 q = d.xz / (d.y + 0.12);
        c += vec3(1.00, 0.97, 0.92) * 1.05 * panel(q, vec2(-0.55, -0.62), vec2(0.62, 0.30), blur);
        c += vec3(0.62, 0.76, 1.00) * 0.55 * panel(q, vec2(1.55, 0.35), vec2(0.18, 1.20), blur);
        c += vec3(1.00, 0.86, 0.70) * 0.35 * panel(q, vec2(-0.2, 1.9), vec2(1.1, 0.22), blur);
    }
    return c;
}

vec3 reflected(vec3 f0, float rough, float nv) {
    vec4 r = rough * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    float a = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a + r.zw;
    return f0 * ab.x + ab.y;
}

vec3 shine(vec3 n, vec3 v, vec3 l, vec3 f0, float rough) {
    vec3 h = normalize(l + v);
    float a = rough * rough, a2 = a * a;
    float nh = max(dot(n, h), 0.0), nl = max(dot(n, l), 0.0), nv = max(dot(n, v), 0.001), vh = max(dot(v, h), 0.0);
    float q = nh * nh * (a2 - 1.0) + 1.0;
    float k = (rough + 1.0) * (rough + 1.0) / 8.0;
    float g = 1.0 / ((nl * (1.0 - k) + k) * (nv * (1.0 - k) + k) * 4.0);
    return (f0 + (1.0 - f0) * pow(1.0 - vh, 5.0)) * (a2 / (PI * q * q)) * g;
}

vec3 film(vec3 x) {
    x *= 1.05;
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

void main() {
    vec4 base = fragColor * colDiffuse;
    float kind = floor(fragFinish.x * 0.5 + 0.001);
    float metal = fragFinish.x - kind * 2.0;
    float rough = fragFinish.y;

    if (kind == 3.0) { // Light
        finalColor = vec4(base.rgb * rough, base.a);
        return;
    }
    if (metal > 1.5) metal = 1.0;
    if (kind == 4.0) metal = 1.0;

    vec3 n = normalize(fragNormal);
    vec3 v = normalize(uViewPos - fragPosition);
    float turn = grain(gl_FragCoord.xy) * 6.2831853;
    float open = openness(fragPosition, n, turn);
    float lamp = max(dot(n, uToLamp), 0.0);
    if (lamp > 0.0) lamp *= lamp_visible(fragPosition, n, turn);

    if (kind == 0.0) { // Blocks that stand for a value: the color comes first
        vec3 l2 = normalize(vec3(0.60, 0.50, 0.62));
        float hemi = 0.5 * n.y + 0.5;
        vec3 light = mix(vec3(0.50), vec3(0.58), hemi) * mix(0.70, 1.0, open) + vec3(0.50, 0.49, 0.47) * lamp + vec3(0.34, 0.35, 0.37) * max(dot(n, l2), 0.0) * (1.0 - 0.6 * max(n.y, 0.0));
        vec3 c = base.rgb * light + vec3(0.9) * pow(max(dot(n, normalize(uToLamp + v)), 0.0), 40.0) * 0.12 * step(0.001, lamp);
        finalColor = vec4(c, base.a);
        return;
    }

    vec3 albedo = pow(base.rgb, vec3(2.2));
    if (kind == 2.0 && n.y > 0.5) { // Circuit board: color, and copper height in alpha
        vec2 uv = (fragPosition.xz - uBoardArea.xy) / uBoardArea.zw;
        vec4 t = texture(uBoardMap, uv);
        vec2 px = 1.0 / vec2(textureSize(uBoardMap, 0));
        float dx = texture(uBoardMap, uv + vec2(px.x, 0.0)).a - texture(uBoardMap, uv - vec2(px.x, 0.0)).a;
        float dz = texture(uBoardMap, uv + vec2(0.0, px.y)).a - texture(uBoardMap, uv - vec2(0.0, px.y)).a;
        n = normalize(n - vec3(dx, 0.0, dz) * 0.55);
        albedo = pow(t.rgb, vec3(2.2));
        metal = smoothstep(0.80, 0.92, t.a);
        rough = mix(0.56, 0.34, metal);
    } else if (kind == 4.0) { // Fine lines along x
        float line = fract(sin(floor(fragPosition.z * 260.0) * 91.7) * 4373.0) - 0.5;
        float fade = 1.0 - smoothstep(4.0, 9.0, length(uViewPos - fragPosition));
        rough = clamp(rough + line * 0.16 * fade, 0.12, 1.0);
        n = normalize(n + vec3(0.0, 0.0, line * 0.05 * fade));
    }

    float nv = max(dot(n, v), 0.001);
    vec3 f0 = mix(vec3(0.04), albedo, metal);
    vec3 matte = albedo * (1.0 - metal);

    vec3 fill_dir = normalize(vec3(0.62, 0.42, 0.66));
    float fill = max(dot(n, fill_dir), 0.0);
    vec3 lamp_light = vec3(1.00, 0.965, 0.91) * 2.7 * lamp;
    vec3 c = (matte / PI + min(shine(n, v, uToLamp, f0, max(rough, 0.24)), vec3(1.6)) * mix(1.0, 0.55, metal)) * lamp_light;
    vec3 side = matte / PI;
    if (uSamples > 8 && fill > 0.0) side += shine(n, v, fill_dir, f0, max(rough, 0.3));
    c += side * vec3(0.72, 0.84, 1.0) * 0.85 * fill * mix(0.5, 1.0, open);
    vec3 sky = mix(vec3(0.085, 0.082, 0.080), vec3(0.30, 0.32, 0.36), 0.5 * n.y + 0.5);
    c += matte * sky * open;
    c += room(reflect(-v, n), rough) * reflected(f0, rough, nv) * mix(open * open, 1.0, 0.12);

    vec3 shown = pow(film(c), vec3(1.0 / 2.2));
    if (kind == 5.0) { // Desk: ends in the darkness of the window
        float away = length((fragPosition.xz - uStage.xy) / uStage.z);
        shown = mix(shown, uBackground.rgb, smoothstep(0.70, 1.55, away));
    }
    // Hides the steps of slow gradients
    shown += (grain(gl_FragCoord.yx + 17.0) - 0.5) / 255.0;
    finalColor = vec4(shown, base.a);
}
)";

void set(const Shader& s, const char* name, const void* value, int type) { SetShaderValue(s, GetShaderLocation(s, name), value, type); }

void bind(int slot, unsigned int texture) {
    rlActiveTextureSlot(slot);
    rlEnableTexture(texture);
    rlActiveTextureSlot(0);
}
} // namespace

Studio::~Studio() {
    if (!IsWindowReady()) return;
    for (DepthMap* m : {&shadow_, &height_}) {
        if (m->fbo == 0) continue;
        rlUnloadTexture(m->color);
        rlUnloadFramebuffer(m->fbo); // Takes the depth texture with it
    }
    if (shader_.id != 0) UnloadShader(shader_);
    if (depth_shader_.id != 0) UnloadShader(depth_shader_);
    if (material_.maps) MemFree(material_.maps);
    if (glow_texture_.id != 0) UnloadTexture(glow_texture_);
}

Studio::DepthMap Studio::make_map(int size) {
    DepthMap m;
    m.size = size;
    m.fbo = rlLoadFramebuffer();
    if (m.fbo == 0) return m;
    rlEnableFramebuffer(m.fbo);
    m.color = rlLoadTexture(nullptr, size, size, RL_PIXELFORMAT_UNCOMPRESSED_GRAYSCALE, 1); // Not read, some drivers insist on it
    m.depth = rlLoadTextureDepth(size, size, false);
    rlFramebufferAttach(m.fbo, m.color, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
    rlFramebufferAttach(m.fbo, m.depth, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
    const bool complete = rlFramebufferComplete(m.fbo);
    rlDisableFramebuffer();
    if (!complete) {
        rlUnloadTexture(m.color);
        rlUnloadFramebuffer(m.fbo);
        m = {};
    }
    return m;
}

void Studio::init() {
    rlSetClipPlanes(0.1, 1000.0); // The default of 0.01 leaves too few depth steps for labels on parts
    const Image spot = GenImageGradientRadial(64, 64, 0.0f, WHITE, BLACK);
    glow_texture_ = LoadTextureFromImage(spot);
    UnloadImage(spot);
    SetTextureFilter(glow_texture_, TEXTURE_FILTER_BILINEAR);

    material_ = LoadMaterialDefault();
    shader_ = LoadShaderFromMemory(kVertex, kFragment);
    depth_shader_ = LoadShaderFromMemory(kVertex, kDepthFragment);
    shadow_ = make_map(2048);
    height_ = make_map(1024);
    // raylib falls back to its own shader when one does not compile
    if (shader_.id == rlGetShaderIdDefault() || depth_shader_.id == rlGetShaderIdDefault() || shadow_.fbo == 0 || height_.fbo == 0) {
        TraceLog(LOG_WARNING, "SCENE: Lighting is not available, drawing without it");
        shader_ = {};
        depth_shader_ = {};
        return;
    }

    const int slots[3] = {kShadowSlot, kHeightSlot, kBoardSlot};
    set(shader_, "uShadowMap", &slots[0], SHADER_UNIFORM_INT);
    set(shader_, "uHeightMap", &slots[1], SHADER_UNIFORM_INT);
    set(shader_, "uBoardMap", &slots[2], SHADER_UNIFORM_INT);
    const Vector3 lamp = Vector3Normalize(kToLamp);
    set(shader_, "uToLamp", &lamp, SHADER_UNIFORM_VEC3);
    const float background[4] = {17.0f / 255.0f, 17.0f / 255.0f, 16.0f / 255.0f, 1.0f};
    set(shader_, "uBackground", background, SHADER_UNIFORM_VEC4);
}

void Studio::set_stage(Vector3 center, float half_size, float top) {
    center_ = center;
    half_size_ = half_size;
    top_ = top;
}

void Studio::trace(DepthMap& map, const Camera3D& from, const std::function<void()>& draw_solid) {
    RenderTexture2D target{};
    target.id = map.fbo;
    target.texture.width = target.texture.height = map.size;
    BeginTextureMode(target);
    rlClearScreenBuffers();
    BeginMode3D(from);
    map.to_clip = MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection());
    BeginShaderMode(depth_shader_);
    rlTexCoord2f(0.0f, 0.0f);
    draw_solid();
    EndShaderMode();
    EndMode3D();
    EndTextureMode();
}

void Studio::watch_speed() {
    if (simple_ || GetTime() < 3.0 || IsWindowMinimized() || !(IsWindowFocused() || IsWindowHidden())) return;
    const float dt = GetFrameTime();
    if (dt > 0.5f) return; // Loading, not drawing
    slow_time_ = dt > 1.0f / 38.0f ? slow_time_ + dt : std::max(0.0f, slow_time_ - dt * 2.0f);
    if (slow_time_ < 2.0f) return;
    simple_ = true;
    TraceLog(LOG_INFO, "SCENE: Slow graphics, drawing softer shadows less often");
}

void Studio::trace_shadows(const std::function<void()>& draw_solid) {
    if (!ready()) return;
    watch_speed();
    if (simple_ && ++frame_ % 3 != 0) return; // The maps of the last time still fit
    tracing_ = true;
    Camera3D eye{};
    eye.projection = CAMERA_ORTHOGRAPHIC;
    eye.fovy = half_size_ * 2.0f;
    eye.target = center_;
    eye.up = {0.0f, 1.0f, 0.0f};
    eye.position = Vector3Add(center_, Vector3Scale(Vector3Normalize(kToLamp), kLampDistance));
    trace(shadow_, eye, draw_solid);
    eye.position = {center_.x, kEyeAbove, center_.z};
    eye.target = {center_.x, 0.0f, center_.z};
    eye.up = {0.0f, 0.0f, -1.0f};
    trace(height_, eye, draw_solid);
    tracing_ = false;
}

void Studio::begin_lit(const Camera3D& camera) {
    rlTexCoord2f(0.0f, 0.0f);
    if (!ready()) return;
    set(shader_, "uViewPos", &camera.position, SHADER_UNIFORM_VEC3);
    SetShaderValueMatrix(shader_, GetShaderLocation(shader_, "uShadowClip"), shadow_.to_clip);
    SetShaderValueMatrix(shader_, GetShaderLocation(shader_, "uHeightClip"), height_.to_clip);
    const float front = static_cast<float>(rlGetCullDistanceNear()), depth = static_cast<float>(rlGetCullDistanceFar()) - front;
    const float eye = kEyeAbove - front;
    set(shader_, "uHeightEye", &eye, SHADER_UNIFORM_FLOAT);
    set(shader_, "uHeightDepth", &depth, SHADER_UNIFORM_FLOAT);
    const float area[4] = {board_area_.x, board_area_.y, board_area_.width, board_area_.height};
    set(shader_, "uBoardArea", area, SHADER_UNIFORM_VEC4);
    const float stage[3] = {center_.x, center_.z, half_size_};
    set(shader_, "uStage", stage, SHADER_UNIFORM_VEC3);
    const int samples = simple_ ? 4 : 14;
    set(shader_, "uSamples", &samples, SHADER_UNIFORM_INT);
    bind(kShadowSlot, shadow_.depth);
    bind(kHeightSlot, height_.depth);
    bind(kBoardSlot, board_texture_.id != 0 ? board_texture_.id : rlGetTextureIdDefault());
    BeginShaderMode(shader_);
}

void Studio::end_lit() {
    if (ready()) EndShaderMode();
    rlTexCoord2f(0.0f, 0.0f);
}

void Studio::draw_kept(const Mesh& mesh) const {
    if (mesh.vertexCount == 0) return;
    Material m = material_;
    if (!m.maps) return;
    if (ready()) m.shader = tracing_ ? depth_shader_ : shader_; // Else the plain one of raylib
    DrawMesh(mesh, m, MatrixIdentity());
}

void Studio::draw_glows(const Camera3D& camera) const {
    if (glows_.empty()) return;
    const Vector3 fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    const Vector3 right = Vector3Normalize(Vector3CrossProduct(fwd, camera.up));
    const Vector3 up = Vector3CrossProduct(right, fwd);
    rlDrawRenderBatchActive();
    rlDisableDepthMask();
    BeginBlendMode(BLEND_ADDITIVE);
    rlSetTexture(glow_texture_.id);
    rlBegin(RL_QUADS);
    for (const Glow& g : glows_) {
        // A little towards the viewer, so the surface the light lies on does not cut it in half
        const Vector3 at = Vector3Add(g.at, Vector3Scale(fwd, -g.radius * 0.6f));
        const Vector3 r = Vector3Scale(right, g.radius), u = Vector3Scale(up, g.radius);
        auto corner = [&](float s, float t) {
            rlTexCoord2f(s * 0.5f + 0.5f, t * 0.5f + 0.5f);
            rlVertex3f(at.x + r.x * s + u.x * t, at.y + r.y * s + u.y * t, at.z + r.z * s + u.z * t);
        };
        rlColor4ub(g.color.r, g.color.g, g.color.b, g.color.a);
        corner(-1.0f, -1.0f);
        corner(1.0f, -1.0f);
        corner(1.0f, 1.0f);
        corner(-1.0f, 1.0f);
    }
    rlEnd();
    rlSetTexture(0);
    EndBlendMode(); // Draws the batch
    rlEnableDepthMask();
    rlTexCoord2f(0.0f, 0.0f);
}

} // namespace mb
