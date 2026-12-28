// The parts of the computer as they look from outside: power supply, memory slots, graphics cards, drives,
// chipset, fans, and the light that runs along the copper between them. Shapes follow common hardware;
// what is colored or moves follows the readings.
#include "scene/motherboard_scene.hpp"

#include "core/brands.hpp"
#include "raymath.h"
#include "rlgl.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace mb {

namespace {
constexpr Color kPlasticBlack{32, 32, 33, 255};
constexpr Color kAnodized{50, 52, 56, 255};
constexpr Color kGold{214, 178, 104, 255};
constexpr Color kSteel{172, 172, 170, 255};
constexpr Color kChip{24, 24, 25, 255};
constexpr Color kSelect{106, 192, 231, 255};

// Outline of a part under the mouse or a chosen one. Nothing else gets lines, real parts have none.
void outline(Vector3 center, Vector3 size, bool on, Color color = kSelect) {
    if (on) DrawCubeWires(center, size.x + 0.02f, size.y + 0.02f, size.z + 0.02f, ColorAlpha(color, Opacity::now() * static_cast<float>(color.a) / 255.0f));
}

float log_share(float mb_s) { return std::log1p(std::max(0.0f, mb_s)) / std::log1p(7000.0f); }
} // namespace

// ---------------------------------------------------------------------------------------------- Motion

void MotherboardScene::update_board_motion(float dt, float flow_dt, const SystemSnapshot& snap) {
    // Samples arrive a few times a second. What they drive is eased and its phase is summed up, so a new
    // sample changes the pace but never makes anything jump.
    auto run = [&](BoardFlow& f, float activity, ValueSource source = ValueSource::Measured) {
        JourneyChannel next;
        next.source = source;
        next.activity = activity < 0.002f ? 0.0f : std::clamp(activity, 0.02f, 1.0f);
        ease_channel(next, f.channel, dt);
        f.channel = next;
        f.phase = std::fmod(f.phase + flow_dt * next.speed * 0.8f, 1.0f);
    };
    // No system tells the traffic of the memory bus and the chipset link: both are worked out from the load
    const bool live = !missing_text(snap);
    const ValueSource measured = live ? ValueSource::Measured : ValueSource::Missing;
    const ValueSource estimated = live ? ValueSource::Estimated : ValueSource::Missing;
    run(ram_flow_, std::sqrt(std::max(0.0f, snap.ram.bandwidth_gbps) / 60.0f), estimated);
    run(read_flow_, log_share(snap.ssd.read_mb_s), measured);
    run(write_flow_, log_share(snap.ssd.write_mb_s), measured);
    run(chipset_flow_, snap.chipset.pcie_bus_activity, estimated);
    card_motion_.resize(plan_.cards.size());
    for (size_t slot = 0; slot < plan_.cards.size(); ++slot) {
        CardMotion& m = card_motion_[slot];
        const GpuState& gpu = snap.gpus[static_cast<size_t>(plan_.cards[slot])];
        run(m.flow, std::sqrt(std::clamp(gpu.usage_pct / 100.0f, 0.0f, 1.0f)));
        // The card's own fan reading when there is one: a card that has stopped its fans shows them standing
        const float want = gpu.has_fan_rpm ? static_cast<float>(gpu.fan_rpm) / 2600.0f
                         : gpu.has_fan_pct ? gpu.fan_pct / 100.0f
                                           : 0.25f + 0.5f * gpu.usage_pct / 100.0f;
        m.fan_speed = Lerp(m.fan_speed, std::clamp(want, 0.0f, 1.2f), 1.0f - std::exp(-0.9f * dt)); // A fan is heavy
        m.fan_angle = std::fmod(m.fan_angle + flow_dt * 900.0f * m.fan_speed, 360.0f);
    }
    case_fan_speed_ = Lerp(case_fan_speed_, std::clamp(static_cast<float>(snap.chipset.fan_cpu_rpm) / 4000.0f, 0.0f, 1.2f), 1.0f - std::exp(-0.9f * dt));
    case_fan_angle_ = std::fmod(case_fan_angle_ + flow_dt * 700.0f * case_fan_speed_, 360.0f);

    core_bars_.resize(snap.cpu.cores.size());
    const float k = 1.0f - std::exp(-9.0f * dt);
    for (size_t i = 0; i < core_bars_.size(); ++i) {
        const CpuCoreMetrics& c = snap.cpu.cores[i];
        core_bars_[i].kernel = Lerp(core_bars_[i].kernel, c.kernel_pct, k);
        core_bars_[i].user = Lerp(core_bars_[i].user, c.user_pct, k);
        core_bars_[i].irq = Lerp(core_bars_[i].irq, c.irq_pct, k);
    }
    // A drive's light flickers with its traffic and is dark without any
    drive_led_.resize(snap.ssd.drives.size());
    for (size_t i = 0; i < drive_led_.size(); ++i) {
        const float busy = log_share(snap.ssd.drives[i].read_mb_s + snap.ssd.drives[i].write_mb_s);
        const float beat = std::sin(anim_time_ * (9.0f + 14.0f * busy) + static_cast<float>(i) * 2.1f) + std::sin(anim_time_ * 23.0f + static_cast<float>(i));
        drive_led_[i] = busy < 0.01f ? 0.0f : std::clamp(0.45f + busy * 0.5f + 0.4f * beat, 0.05f, 1.0f);
    }
}

// Memory sticks, drives: what has to make room before something inside can be shown
void MotherboardScene::update_opening(float dt, const SystemSnapshot& snap) {
    auto move = [dt](float& value, bool on) {
        value = std::clamp(value + (on ? dt : -dt) / kStepIn, 0.0f, 1.0f);
        return value == (on ? 1.0f : 0.0f);
    };
    const int depth = ram_depth(selected_);
    const int wanted = depth >= 0 ? shown_slot_ : -1;
    if (ram_cells_.shown() == 0 || ram_cells_.empty()) posed_stick_ = wanted; // The sticks stay as they are while cells are on screen
    bool ready = posed_stick_ == wanted;
    ram_xray_active_ = false;
    for (size_t s = 0; s < stick_aside_.size(); ++s) {
        const DimmPlace place = dimm_place(static_cast<int>(s));
        const int index = static_cast<int>(s);
        bool aside = false;
        if (posed_stick_ >= 0 && s < snap.ram.slots.size() && snap.ram.slots[s].populated && place.socket == dimm_place(posed_stick_).socket) {
            aside = place.flat ? index == posed_stick_ : index > posed_stick_;
        }
        ready = move(stick_aside_[s], aside) && ready;
        if (!place.flat && stick_aside_[s] > 0.08f) ram_xray_active_ = true;
    }
    // The stick leaves together with the map on it, and is back only after the inside of its chip has gone
    const bool chip_seen = ram_cells_.shown() >= kSlotViews && !ram_cells_.empty();
    if (depth > 0) stick_gone_ = std::min(1.0f, stick_gone_ + dt / kStepAside);
    else if (!chip_seen) stick_gone_ = std::max(0.0f, stick_gone_ - dt / kStepIn);
    ready = ready && stick_gone_ == (depth > 0 ? 1.0f : 0.0f);
    const bool same_stick = wanted >= 0 && ram_cells_.shown() % kSlotViews == wanted + 1;
    stick_bare_ = std::clamp(stick_bare_ + (same_stick ? dt / kStepIn : -dt / kStepAside), 0.0f, 1.0f);
    ram_cells_.update(dt, wanted < 0 ? 0 : ram_view(wanted, depth), !ready);
    ram_open_ = ram_cells_.shown() > 0 && ram_cells_.shown() < kSlotViews ? ram_cells_.of(ram_cells_.shown()) : 0.0f;

    drive_covers_.resize(snap.ssd.drives.size());
    for (size_t i = 0; i < drive_covers_.size(); ++i) {
        drive_covers_[i].update(dt, static_cast<int>(i) == selected_ssd_index_ ? std::max(0, ssd_depth(selected_)) : 0);
    }

    drive_open_.resize(snap.ssd.drives.size(), 0.0f);
    for (size_t i = 0; i < drive_open_.size(); ++i) move(drive_open_[i], selected_ == ComponentId::Ssd && static_cast<int>(i) == selected_ssd_index_);
}

void MotherboardScene::rebuild_board(const SystemSnapshot& snap) {
    BoardModelInput in{plan_, dimm_places_, drive_spots_, short_board_name(snap.board_name)};
    if (board_built_ && in.same_as(board_input_)) return;
    board_built_ = true;
    board_input_ = in;
    small_parts_ = board_small_parts(in);
    hovered_instance_ = -1;
    if (is_small_part(selected_)) focus_component(selected_); // The one that was chosen may be gone
    if (!resources_ready_) return;
    if (board_mesh_.vertexCount > 0) UnloadMesh(board_mesh_);
    if (board_texture_.id != 0) UnloadTexture(board_texture_);

    MeshSink sink;
    build_board_mesh(in, sink, [&](Vector3 offset) { sink.move_to(offset); });
    board_mesh_ = sink.upload();
    Image picture = paint_board(in, has_print_font_ ? print_font_ : GetFontDefault());
    board_texture_ = LoadTextureFromImage(picture);
    UnloadImage(picture);
    GenTextureMipmaps(&board_texture_);
    SetTextureFilter(board_texture_, TEXTURE_FILTER_ANISOTROPIC_8X);
    SetTextureWrap(board_texture_, TEXTURE_WRAP_CLAMP);
    studio_.set_board_texture(board_texture_, board_area(plan_));

    const float back = plan_.back(), front = plan_.front() + 2.6f;
    const Vector3 middle{0.4f, 0.0f, (front - back) * 0.5f + 0.2f};
    studio_.set_stage(middle, std::hypot(7.2f, 5.0f + (front + back) * 0.5f), 2.0f);
}

void MotherboardScene::glow(Vector3 at, float radius, Color color) const {
    if (!casting_) studio_.glow(Vector3Transform(at, rlGetMatrixTransform()), radius, ColorAlpha(color, Opacity::now() * static_cast<float>(color.a) / 255.0f));
}

void MotherboardScene::print_on(Vector3 at, Vector3 right, Vector3 down, float size, const char* text, Color color, bool centered) const {
    color.a = static_cast<unsigned char>(static_cast<float>(color.a) * Opacity::now());
    if (casting_ || color.a < 8) return;
    const Matrix m = rlGetMatrixTransform();
    const Vector3 zero = Vector3Transform({}, m);
    prints_.push_back({Vector3Transform(at, m), Vector3Subtract(Vector3Transform(right, m), zero), Vector3Subtract(Vector3Transform(down, m), zero), size, text, color, centered});
}

void MotherboardScene::fade(float alpha, std::function<void()> draw) const {
    if (alpha < 0.004f) return;
    if (casting_ || alpha > 0.996f) draw();
    else fading_.push_back({rlGetMatrixTransform(), std::move(draw)});
}

void MotherboardScene::draw_fading() const {
    for (const Fading& f : fading_) {
        rlPushMatrix();
        rlMultMatrixf(MatrixToFloat(f.place));
        // First only how far away it is, then the colors of what is nearest
        rlDrawRenderBatchActive();
        rlColorMask(false, false, false, false);
        casting_ = true; // Its texts and glows once are enough
        f.draw();
        rlDrawRenderBatchActive();
        rlColorMask(true, true, true, true);
        casting_ = false;
        f.draw();
        rlDrawRenderBatchActive();
        rlPopMatrix();
    }
    fading_.clear();
}

// Text that lies on a part. Runs after everything solid is drawn.
void MotherboardScene::print_fit(Vector3 at, Vector3 right, Vector3 down, float size, float width, const std::string& text, Color color) const {
    if (text.empty()) return;
    const float wide = MeasureTextEx(has_print_font_ ? print_font_ : GetFontDefault(), text.c_str(), 100.0f, 4.0f).x / 100.0f;
    print_on(at, right, down, std::min(size, width / std::max(0.1f, wide)), text.c_str(), color);
}

void MotherboardScene::draw_prints() const {
    const Font font = has_print_font_ ? print_font_ : GetFontDefault();
    rlDrawRenderBatchActive();
    rlDisableDepthMask();
    rlDisableBackfaceCulling();
    for (const Print& p : prints_) {
        const float k = p.size / static_cast<float>(font.baseSize);
        float x = p.centered ? -MeasureTextEx(font, p.text.c_str(), static_cast<float>(font.baseSize), 0.0f).x * k * 0.5f : 0.0f;
        rlSetTexture(font.texture.id);
        rlBegin(RL_QUADS);
        rlColor4ub(p.color.r, p.color.g, p.color.b, p.color.a);
        const float tw = static_cast<float>(font.texture.width), th = static_cast<float>(font.texture.height);
        for (const char* c = p.text.c_str(); *c;) {
            int bytes = 1;
            const int i = GetGlyphIndex(font, GetCodepointNext(c, &bytes));
            c += bytes;
            const Rectangle r = font.recs[i];
            const float gx = x + static_cast<float>(font.glyphs[i].offsetX) * k, gy = static_cast<float>(font.glyphs[i].offsetY) * k - p.size * 0.5f;
            auto corner = [&](float u, float v) {
                rlTexCoord2f((r.x + r.width * u) / tw, (r.y + r.height * v) / th);
                const Vector3 at = Vector3Add(p.at, Vector3Add(Vector3Scale(p.right, gx + r.width * u * k), Vector3Scale(p.down, gy + r.height * v * k)));
                rlVertex3f(at.x, at.y, at.z);
            };
            corner(0.0f, 0.0f);
            corner(0.0f, 1.0f);
            corner(1.0f, 1.0f);
            corner(1.0f, 0.0f);
            const int advance = font.glyphs[i].advanceX;
            x += (advance > 0 ? static_cast<float>(advance) : r.width) * k;
        }
        rlEnd();
        rlSetTexture(0);
    }
    rlDrawRenderBatchActive();
    rlEnableBackfaceCulling();
    rlEnableDepthMask();
    rlTexCoord2f(0.0f, 0.0f);
    prints_.clear();
}

// Example traffic inside an explained circuit, at a fixed pace
void MotherboardScene::draw_data_packets(Vector3 start, Vector3 end, float speed, int count, Color color, float radius) const {
    DrawLine3D(start, end, ColorAlpha(color, 0.38f));
    for (int i = 0; i < count; ++i) {
        const float phase = std::fmod(anim_time_ * speed + static_cast<float>(i) / static_cast<float>(count), 1.0f);
        const Vector3 pos = Vector3Lerp(start, end, phase);
        DrawSphere(pos, radius, color);
        glow(pos, radius * 2.6f, ColorAlpha(color, 0.35f));
    }
}

void MotherboardScene::draw_flow_packets(Vector3 start, Vector3 end, float phase, const JourneyChannel& ch,
                                         Color color, float radius) const {
    DrawLine3D(start, end, ColorAlpha(color, Lerp(0.10f, 0.30f, std::min(1.0f, ch.packets)) * static_cast<float>(color.a) / 255.0f));
    const Vector3 way = Vector3Subtract(end, start);
    for (int i = 0; static_cast<float>(i) < ch.packets; ++i) {
        const FlowPacket p = flow_packet(ch, phase, i);
        if (p.scale > 0.05f) draw_packet(Vector3Lerp(start, end, p.at), ch, color, radius * p.scale, way, p.at * Vector3Length(way));
    }
}

// A pulse of light that runs along its conductor with a fading tail
void MotherboardScene::draw_packet(Vector3 pos, const JourneyChannel& ch, Color color, float radius, Vector3 way, float behind) const {
    const float opacity = static_cast<float>(color.a) / 255.0f;
    if (ch.source == ValueSource::Estimated || (ch.known() && ch.approximate)) {
        DrawSphereWires(pos, radius, 5, 6, color); // Estimated rate, or a measured one on a guessed route
    } else if (ch.known()) {
        const Vector3 dir = Vector3Normalize(way);
        const float tail = std::min(behind, radius * 6.5f);
        constexpr int kSteps = 4;
        for (int i = 0; i < kSteps && tail > radius; ++i) {
            const float a = static_cast<float>(i) / kSteps, b = static_cast<float>(i + 1) / kSteps;
            DrawCylinderEx(Vector3Subtract(pos, Vector3Scale(dir, tail * a)), Vector3Subtract(pos, Vector3Scale(dir, tail * b)),
                           radius * 0.42f * (1.0f - a * 0.8f), radius * 0.42f * (1.0f - b * 0.8f), 6, ColorAlpha(color, opacity * (0.75f - 0.65f * a)));
        }
        DrawSphereEx(pos, radius * 0.50f, 6, 8, ColorAlpha(ColorLerp(color, WHITE, 0.55f), opacity));
        glow(pos, radius * 3.4f, ColorAlpha(color, 0.50f * opacity));
    } else {
        // Not measured: hollow grey packets, never mistaken for real traffic
        DrawCubeWires(pos, radius * 1.7f, radius * 1.7f, radius * 1.7f, ColorAlpha(kUnmeasuredColor, opacity));
    }
}

void MotherboardScene::draw_bus_traces(const SystemSnapshot& snap) const {
    const bool gpu_hi  = (selected_ == ComponentId::BusPcieGpu  || hovered_ == ComponentId::BusPcieGpu);
    const bool nvme_hi = (selected_ == ComponentId::BusPcieNvme || hovered_ == ComponentId::BusPcieNvme);
    const bool dmi_hi  = (selected_ == ComponentId::BusDmi      || hovered_ == ComponentId::BusDmi);

    // While an exe is traced or two are compared, moving packets show those only, not system-wide traffic.
    // The explained memory path has its own requests and nothing else may move next to them.
    const bool quiet = lifecycle_.active || comparing_ || selected_ == ComponentId::MemoryPath;
    auto stream = [&](Vector3 from, Vector3 to, const BoardFlow& f, float shift, Color color, float radius) {
        JourneyChannel ch = f.channel;
        if (quiet) ch.packets = 0.0f;
        draw_flow_packets(from, to, std::fmod(f.phase + shift, 1.0f), ch, color, radius);
    };
    auto lane = [](Vector3 center, Vector3 size, Color color, bool hi) {
        DrawCube(center, size.x, size.y, size.z, ColorAlpha(color, hi ? 0.85f : 0.20f));
    };
    const float y = 0.128f, py = 0.155f;

    // 1. Memory bus, four of its lanes. Neighbours run in opposite directions: reading and writing.
    for (int s = 0; s < plan_.sockets; ++s) { // Every processor has its own memory
        const Moved at_socket(plan_.socket_offset(s));
        const bool ddr_hi = (selected_ == ComponentId::BusDdr && s == active_socket_) || (hovered_ == ComponentId::BusDdr && s == hovered_socket_);
        const Color ddr_col = ddr_hi ? WHITE : Color{106, 192, 231, 255};
        for (int l = 0; l < 4; ++l) {
            const float z = -2.12f + static_cast<float>(l) * 0.35f;
            lane({0.55f, y, z}, {1.62f, 0.012f, ddr_hi ? 0.07f : 0.030f}, ddr_col, ddr_hi);
            const Vector3 cpu{-0.25f, py, z}, ram{1.35f, py, z};
            stream(l % 2 == 0 ? ram : cpu, l % 2 == 0 ? cpu : ram, ram_flow_, 0.23f * static_cast<float>(l), ddr_col, 0.055f);
        }
    }
    draw_socket_link();

    // 2. First M.2 drive: reads towards the processor, writes away from it
    if (part_present(ComponentId::BusPcieNvme, snap)) {
        const Color nvme_r = nvme_hi ? WHITE : Color{93, 196, 158, 255}, nvme_w = nvme_hi ? WHITE : Color{233, 165, 109, 255};
        lane({-1.60f, y, -0.05f}, {nvme_hi ? 0.09f : 0.035f, 0.012f, 0.42f}, nvme_r, nvme_hi);
        lane({-1.20f, y, -0.05f}, {nvme_hi ? 0.09f : 0.035f, 0.012f, 0.42f}, nvme_w, nvme_hi);
        stream({-1.60f, py, 0.18f}, {-1.60f, py, -0.25f}, read_flow_, 0.0f, nvme_r, 0.050f);
        stream({-1.20f, py, -0.25f}, {-1.20f, py, 0.18f}, write_flow_, 0.0f, nvme_w, 0.050f);
    }

    // 3. Graphics cards
    if (part_present(ComponentId::BusPcieGpu, snap)) {
        const Color gpu_col = gpu_hi ? WHITE : Color{232, 129, 111, 255};
        int l = 0;
        for (float gx : {-2.25f, -1.95f, -0.85f, -0.55f}) {
            lane({gx, y, 1.25f}, {gpu_hi ? 0.08f : 0.032f, 0.012f, 0.60f}, gpu_col, gpu_hi);
            if (!card_motion_.empty()) stream({gx, py, -0.25f}, {gx, py, 1.55f}, card_motion_[0].flow, 0.27f * static_cast<float>(l++), gpu_col, 0.052f);
        }
        // Further cards: under the parts in between, as the real traces inside the board
        for (int slot = 1; slot < static_cast<int>(card_motion_.size()); ++slot) {
            const float end = 1.55f + plan_.card_offset(slot).z;
            const float shift = 0.16f * static_cast<float>(slot - 1);
            for (float gx : {-2.45f - shift, -0.35f + shift}) {
                lane({gx, y, (end - 0.25f) * 0.5f}, {0.032f, 0.012f, end + 0.25f}, gpu_col, gpu_hi);
                BoardFlow f = card_motion_[static_cast<size_t>(slot)].flow;
                stream({gx, py, -0.25f}, {gx, py, end}, f, 0.0f, gpu_col, 0.050f);
            }
        }
    }

    // 4. Chipset, both directions
    const Color dmi_col = dmi_hi ? WHITE : Color{218, 185, 110, 255};
    stream({-0.25f, py, -0.50f}, {2.40f, py, 1.60f}, chipset_flow_, 0.0f, dmi_col, 0.050f);
    stream({2.58f, py, 1.42f}, {-0.05f, py, -0.68f}, chipset_flow_, 0.4f, dmi_col, 0.050f);
}

// Link between neighbouring processors (UPI, Infinity Fabric). Its traffic is not measured, so nothing moves on it.
void MotherboardScene::draw_socket_link() const {
    for (int s = 0; s + 1 < plan_.sockets; ++s) {
        const Moved at_socket(plan_.socket_offset(s));
        for (int lane = 0; lane < 3; ++lane) {
            const float x = 0.02f + 0.16f * static_cast<float>(lane);
            const float near_z = -2.85f + 0.16f * static_cast<float>(lane), far_z = -5.42f - 0.16f * static_cast<float>(lane);
            const Color col = ColorAlpha(Color{199, 169, 109, 255}, 0.65f);
            DrawCube({(x - 0.25f) * 0.5f, 0.135f, near_z}, x + 0.25f, 0.025f, 0.05f, col);
            DrawCube({x, 0.135f, (near_z + far_z) * 0.5f}, 0.05f, 0.025f, near_z - far_z, col);
            DrawCube({(x - 0.25f) * 0.5f, 0.135f, far_z}, x + 0.25f, 0.025f, 0.05f, col);
        }
    }
}

// ---------------------------------------------------------------------------------------------- Board

// Still parts are in the kept mesh; here is what turns, shines or can be chosen
void MotherboardScene::draw_board_parts(const SystemSnapshot& snap) const {
    auto lit = [&](ComponentId id, int instance = -1) {
        return (hovered_ == id && (instance < 0 || hovered_instance_ == instance)) ||
               (selected_ == id && (instance < 0 || selected_instance_ == instance || selected_instance_ < 0));
    };
    outline({1.25f, 0.18f, 2.75f}, {0.80f, 0.14f, 0.80f}, lit(ComponentId::CmosBattery));
    outline({-4.45f, 0.18f, 3.92f}, {0.54f, 0.13f, 0.54f}, lit(ComponentId::AudioCodec));
    outline({2.02f, 0.18f, 2.75f}, {0.40f, 0.12f, 0.28f}, lit(ComponentId::BiosRom));
    if (!snap.audio_chip.empty()) { // Maker above, number below, as on the real chip
        const size_t gap = snap.audio_chip.find(' ');
        print_fit({-4.45f, 0.226f, 3.88f}, {1, 0, 0}, {0, 0, 1}, 0.10f, 0.38f, snap.audio_chip.substr(0, gap), {158, 158, 156, 255});
        if (gap != std::string::npos) print_fit({-4.45f, 0.226f, 3.99f}, {1, 0, 0}, {0, 0, 1}, 0.10f, 0.38f, snap.audio_chip.substr(gap + 1), {158, 158, 156, 255});
    }
    print_on({1.25f, 0.236f, 2.70f}, {1, 0, 0}, {0, 0, 1}, 0.14f, "CR2032", {74, 74, 72, 255});
    print_on({1.25f, 0.236f, 2.88f}, {1, 0, 0}, {0, 0, 1}, 0.12f, "+ 3V", {74, 74, 72, 255});

    auto mark = [&](ComponentId id, int index, Color color) {
        if (!is_small_part(id) || index < 0 || static_cast<size_t>(index) >= small_parts_.size()) return;
        const SmallPart& p = small_parts_[static_cast<size_t>(index)];
        outline(p.center, Vector3AddValue(p.size, 0.02f), true, color);
    };
    mark(selected_, selected_instance_, {238, 236, 229, 255});
    if (hovered_ != selected_ || hovered_instance_ != selected_instance_) mark(hovered_, hovered_instance_, {238, 236, 229, 190});

    if (plan_.laptop) {
        draw_laptop_fans();
        print_fit({5.90f, 0.321f, 1.26f}, {1, 0, 0}, {0, 0, 1}, 0.13f, 0.52f, short_maker(snap.wlan_chip.substr(0, snap.wlan_chip.find_first_of(" ("))), {48, 48, 48, 255});
        for (const PickBox& p : pick_boxes_) {
            if (p.id != ComponentId::RearIo || p.instance_index < 1) continue;
            const bool hi = (hovered_ == p.id && hovered_instance_ == p.instance_index) || (selected_ == p.id && (selected_instance_ == p.instance_index || selected_instance_ < 1));
            outline(Vector3Scale(Vector3Add(p.box.min, p.box.max), 0.5f), Vector3Subtract(p.box.max, p.box.min), hi);
        }
        outline({plan_.battery_x(), 0.08f, plan_.battery_z()}, {plan_.battery_width(), 0.32f, 1.86f}, lit(ComponentId::Battery));
        outline({5.90f, 0.24f, 1.10f}, {0.97f, 0.20f, 1.22f}, lit(ComponentId::WlanCard));
        outline({5.90f, 0.18f, 2.75f}, {0.58f, 0.13f, 0.58f}, lit(ComponentId::EmbeddedController));
        return;
    }

    outline({-4.92f, 0.49f, -1.62f}, {0.84f, 0.76f, 4.44f}, lit(ComponentId::RearIo));
    outline({5.55f, 0.30f, -1.2f}, {0.48f, 0.36f, 2.28f}, lit(ComponentId::PowerAtx24));
    outline({-1.6f, 0.19f, 4.15f}, {2.4f, 0.17f, 0.24f}, lit(ComponentId::PcieSlot));
    for (int s = 0; s < 4; ++s) outline({5.45f, 0.24f, 1.55f + static_cast<float>(s) * 0.48f}, {0.57f, 0.22f, 0.36f}, lit(ComponentId::SataPort, s));
    for (int a = 0; a < 4; ++a) outline({-3.92f, 0.25f, 3.55f + static_cast<float>(a) * 0.25f}, {0.18f, 0.26f, 0.18f}, lit(ComponentId::AudioCapacitor, a), WHITE);

    // Start code display: seven bars per digit. "--" because the code cannot be read.
    outline({4.65f, 0.24f, 3.85f}, {0.68f, 0.22f, 0.42f}, lit(ComponentId::PostDebugLed));
    now().box({4.65f, 0.330f, 3.85f}, {0.54f, 0.012f, 0.30f}, {20, 8, 6, 255}, finish::epoxy, 0.0f);
    for (float side : {-0.13f, 0.13f}) {
        for (float z : {-0.10f, 0.0f, 0.10f}) {
            const bool on = z == 0.0f;
            now().box({4.65f + side, 0.338f, 3.85f + z}, {0.12f, 0.006f, 0.022f}, on ? Color{255, 120, 76, 255} : Color{52, 20, 15, 255}, on ? finish::light : finish::epoxy, 0.0f);
        }
        for (float x : {-0.07f, 0.07f}) {
            for (float z : {-0.05f, 0.05f}) now().box({4.65f + side + x, 0.338f, 3.85f + z}, {0.022f, 0.006f, 0.075f}, {52, 20, 15, 255}, finish::epoxy, 0.0f);
        }
        glow({4.65f + side, 0.36f, 3.85f}, 0.14f, {255, 96, 52, 120});
    }
}

// Fans and their fins at the back edge
void MotherboardScene::draw_laptop_fans() const {
    for (int f = 0; f < (plan_.second_fan() ? 2 : 1); ++f) {
        const Vector3 c{f == 0 ? -4.5f : 5.3f, 0.0f, -5.12f - plan_.back()};
        const bool hi = (hovered_ == ComponentId::CoolingFan && hovered_instance_ == f) ||
                        (selected_ == ComponentId::CoolingFan && (selected_instance_ == f || selected_instance_ < 1));
        Sink& s = now();
        s.box({c.x, 0.00f, c.z}, {2.25f, 0.12f, 1.66f}, kPlasticBlack, finish::plastic, 0.02f);
        // Housing with a round opening
        s.ring({c.x, 0.06f, c.z}, 0.74f, 0.83f, 0.16f, 40, {46, 47, 50, 255}, finish::painted);
        for (float side : {-1.0f, 1.0f}) s.box({c.x + side * 0.97f, 0.12f, c.z}, {0.30f, 0.16f, 1.62f}, {46, 47, 50, 255}, finish::painted, 0.02f);
        s.cylinder({c.x, 0.06f, c.z}, 0.73f, 0.73f, 0.01f, 32, {10, 10, 10, 255}, finish::rubber);
        rlPushMatrix();
        rlTranslatef(c.x, 0.15f, c.z);
        rlRotatef(-(case_fan_angle_ + 40.0f * static_cast<float>(f)), 0.0f, 1.0f, 0.0f);
        constexpr int kBlades = 29;
        for (int b = 0; b < kBlades; ++b) {
            rlRotatef(360.0f / kBlades, 0.0f, 1.0f, 0.0f);
            draw_fan_blade(0.22f, 0.70f, 0.05f, 0.10f, 0.022f, {66, 67, 70, 255}, false);
        }
        rlPopMatrix();
        s.cylinder({c.x, 0.08f, c.z}, 0.25f, 0.24f, 0.15f, 28, {40, 41, 44, 255}, finish::plastic, 0.02f);
        s.cylinder({c.x, 0.231f, c.z}, 0.15f, 0.15f, 0.003f, 24, {176, 175, 170, 255}, finish::label);
        for (int i = 0; i < 34; ++i) s.box({c.x - 1.06f + 0.064f * static_cast<float>(i), 0.08f, c.z - 0.88f}, {0.018f, 0.28f, 0.28f}, {198, 130, 88, 255}, finish::metal, 0.0f);
        outline({c.x, 0.08f, c.z}, {2.27f, 0.32f, 1.68f}, hi);
    }
}

// One curved blade from the hub outwards. Lies in the x-z plane (radial fan) or stands in the x-y plane (axial fan).
void MotherboardScene::draw_fan_blade(float inner, float outer, float sweep, float width, float thickness, Color color, bool axial) {
    constexpr int kParts = 4;
    Sink& s = now();
    s.begin(color, finish::plastic);
    for (int i = 0; i < kParts; ++i) {
        const float a = static_cast<float>(i) / kParts, b = static_cast<float>(i + 1) / kParts;
        const float ra = Lerp(inner, outer, a), rb = Lerp(inner, outer, b);
        const float oa = sweep * a * a * 2.0f, ob = sweep * b * b * 2.0f;
        if (axial) { // Twisted plate: its front edge lies deeper than its back edge
            const float wa = width * (0.70f + 0.45f * a), wb = width * (0.70f + 0.45f * b);
            const Vector3 p0{ra, oa, thickness}, p1{rb, ob, thickness}, q0{ra, oa + wa, -thickness}, q1{rb, ob + wb, -thickness};
            const Vector3 n = Vector3Normalize({0.05f, 2.0f * thickness, width});
            s.tri(p0, p1, q1, n);
            s.tri(p0, q1, q0, n);
        } else {
            const float h = width * 0.5f;
            const Vector3 p0{ra, 0.0f, oa}, p1{rb, 0.0f, ob};
            const Vector3 side = Vector3Normalize({-(ob - oa), 0.0f, rb - ra});
            for (float d : {-1.0f, 1.0f}) {
                const Vector3 n = Vector3Scale(side, d), o = Vector3Scale(n, thickness * 0.5f);
                s.quad({p0.x + o.x, -h, p0.z + o.z}, {p1.x + o.x, -h, p1.z + o.z}, {p1.x + o.x, h, p1.z + o.z}, {p0.x + o.x, h, p0.z + o.z}, n);
            }
            const Vector3 o = Vector3Scale(side, thickness * 0.5f);
            s.quad({p0.x - o.x, h, p0.z - o.z}, {p1.x - o.x, h, p1.z - o.z}, {p1.x + o.x, h, p1.z + o.z}, {p0.x + o.x, h, p0.z + o.z}, {0.0f, 1.0f, 0.0f});
        }
    }
    s.end();
}

// Copper from the chips to the fans. Steps aside as soon as something on the board is opened.
void MotherboardScene::draw_heat_pipes() const {
    if (!plan_.laptop) return;
    const float a = pipes_.of(0);
    const bool hi = hovered_ == ComponentId::CoolingFan || selected_ == ComponentId::CoolingFan;
    const Color copper = ColorAlpha(hi ? Color{246, 176, 128, 255} : Color{212, 138, 94, 255}, a);
    Sink& s = now();
    auto pipe = [&](const std::vector<Vector3>& way) { s.pipe(way, 0.10f, 14, copper, finish::metal); };
    auto plate = [&](Vector3 at, float w, float d) {
        s.box(at, {w, 0.06f, d}, copper, finish::brushed, 0.016f);
        for (float x : {-1.0f, 1.0f}) {
            for (float z : {-1.0f, 1.0f}) s.cylinder({at.x + x * (w * 0.5f - 0.11f), at.y + 0.03f, at.z + z * (d * 0.5f - 0.11f)}, 0.06f, 0.055f, 0.03f, 14, ColorAlpha(kSteel, a), finish::metal, 0.008f);
        }
    };
    const float z = -5.98f - plan_.back(), y = 0.30f;
    plate({-1.6f, 0.65f, -1.6f}, 1.7f, 1.7f);
    for (const float d : {0.0f, 0.26f}) {
        if (plan_.second_fan()) {
            pipe({{-1.75f + d, 0.75f, -1.0f}, {-1.75f + d, 0.75f, -3.7f}, {-1.2f + d, y, -4.45f - d}, {3.6f + d, y, -4.45f - d}, {4.2f + d, y, z}, {6.35f, y, z}});
        } else {
            pipe({{-1.75f + d, 0.75f, -1.0f}, {-1.75f + d, 0.75f, -3.7f}, {-2.9f + d, y, -5.0f}, {-3.45f + d, y, z}, {-5.55f, y, z}});
        }
    }
    if (plan_.second_fan()) {
        plate({-1.2f, 0.34f, 2.4f}, 1.1f, 0.9f);
        for (const float d : {0.0f, 0.26f}) {
            pipe({{-0.8f, 0.44f, 2.25f + d}, {-4.7f - d, 0.44f, 2.25f + d}, {-5.1f - d, 0.44f, 1.8f}, {-5.1f - d, 0.44f, -3.6f}, {-5.75f, y, -4.4f}, {-5.75f, y, z}, {-3.45f, y, z}});
        }
    }
}

// Power supply of one processor
void MotherboardScene::draw_vrm(const SystemSnapshot& snap, int socket) const {
    const ComponentId selected = socket == active_socket_ ? selected_ : ComponentId::None;
    const ComponentId hovered = socket == hovered_socket_ ? hovered_ : ComponentId::None;
    const bool hs_hi = (selected == ComponentId::VrmHeatsink) || (hovered == ComponentId::VrmHeatsink);
    Sink& s = now();
    if (part_present(ComponentId::PowerEps8, snap)) { // 8-pin power connector in the corner
        s.box({-3.95f, 0.29f, -4.08f}, {1.03f, 0.34f, 0.44f}, {34, 34, 35, 255}, finish::plastic, 0.02f);
        for (int i = 0; i < 8; ++i) {
            const Vector3 p{-4.32f + 0.247f * static_cast<float>(i % 4), 0.462f, i < 4 ? -4.18f : -3.98f};
            s.box(p, {0.18f, 0.006f, 0.145f}, {8, 8, 8, 255}, finish::rubber, 0.0f);
            s.box({p.x, p.y + 0.003f, p.z}, {0.05f, 0.006f, 0.045f}, kGold, finish::metal, 0.0f);
        }
        s.box({-3.95f, 0.34f, -3.83f}, {0.34f, 0.18f, 0.06f}, {34, 34, 35, 255}, finish::plastic, 0.012f);
        outline({-3.95f, 0.30f, -4.08f}, {1.05f, 0.36f, 0.46f}, hovered == ComponentId::PowerEps8 || selected == ComponentId::PowerEps8);
    }

    const Color heat = heat_color(snap.chipset.vrm_temp_c, 38.0f, 92.0f);
    const float tall = plan_.laptop ? 0.5f : 1.0f;
    if (plan_.laptop) { // Flat, bare parts
        for (int i = 0; i < 6; ++i) {
            const float z = -2.85f + static_cast<float>(i) * 0.50f;
            s.box({-4.18f, 0.155f, z}, {0.34f, 0.07f, 0.34f}, kChip, finish::epoxy, 0.012f);
            for (int l = 0; l < 4; ++l) {
                for (float side : {-0.19f, 0.19f}) s.box({-4.18f + side, 0.132f, z - 0.12f + 0.08f * static_cast<float>(l)}, {0.06f, 0.02f, 0.04f}, kSteel, finish::satin_metal, 0.0f);
            }
            outline({-4.18f, 0.16f, z}, {0.36f, 0.09f, 0.36f}, hs_hi);
        }
    } else {
        // Extruded heatsink: a foot and fins. Its edge takes the color of the temperature.
        s.box({-4.18f, 0.20f, -1.60f}, {0.44f, 0.16f, 3.05f}, kAnodized, finish::painted, 0.02f);
        for (int i = 0; i < 5; ++i) s.box({-4.36f + 0.09f * static_cast<float>(i), 0.47f, -1.60f}, {0.045f, 0.40f, 3.05f}, kAnodized, finish::painted, 0.012f);
        for (float z : {-2.95f, -1.60f, -0.25f}) s.box({-4.18f, 0.55f, z}, {0.445f, 0.26f, 0.22f}, {38, 39, 42, 255}, finish::painted, 0.02f);
        s.box({-4.18f, 0.683f, -1.60f}, {0.05f, 0.006f, 2.3f}, heat, finish::data, 0.0f);
        outline({-4.18f, 0.41f, -1.60f}, {0.46f, 0.58f, 3.08f}, hs_hi);
    }

    // Coils and capacitors, each can be chosen: 0..5 at the left, 6..10 at the back
    for (int i = 0; i < 11; ++i) {
        const bool left = i < 6;
        const float along = left ? -2.85f + static_cast<float>(i) * 0.50f : -2.72f + static_cast<float>(i - 6) * 0.56f;
        const Vector3 coil = left ? Vector3{-3.66f, 0.0f, along} : Vector3{along, 0.0f, -3.62f};
        const Vector3 cap = left ? Vector3{-3.24f, 0.0f, along} : Vector3{along, 0.0f, -3.22f};
        const float h = 0.28f * tall;
        s.box({coil.x, 0.12f + h * 0.5f, coil.z}, {0.35f, h, 0.35f}, {76, 76, 78, 255}, finish::rubber, 0.035f);
        const Vector3 foot = left ? Vector3{0.10f, 0.03f, 0.41f} : Vector3{0.41f, 0.03f, 0.10f};
        s.box({coil.x, 0.135f, coil.z}, foot, kSteel, finish::satin_metal, 0.0f);
        print_on({coil.x, 0.123f + h, coil.z}, {1, 0, 0}, {0, 0, 1}, 0.15f, "R22", {150, 150, 148, 200});
        outline({coil.x, 0.12f + h * 0.5f, coil.z}, {0.37f, h, 0.37f}, (selected == ComponentId::VrmChokes && selected_instance_ == i) || (hovered == ComponentId::VrmChokes && hovered_instance_ == i), WHITE);

        const float ch = 0.26f * tall;
        s.box({cap.x, 0.13f, cap.z}, {0.235f, 0.024f, 0.235f}, {20, 20, 21, 255}, finish::plastic, 0.0f);
        s.cylinder({cap.x, 0.14f, cap.z}, 0.108f, 0.108f, ch, 24, {192, 192, 190, 255}, finish::metal, 0.016f);
        s.box({cap.x - 0.062f, 0.1415f + ch, cap.z}, {0.05f, 0.003f, 0.13f}, {52, 70, 120, 255}, finish::label, 0.0f);
        outline({cap.x, 0.14f + ch * 0.5f, cap.z}, {0.24f, ch, 0.24f}, (selected == ComponentId::VrmCapacitors && selected_instance_ == i) || (hovered == ComponentId::VrmCapacitors && hovered_instance_ == i), WHITE);
    }
}

void MotherboardScene::draw_chipset(const SystemSnapshot& snap) const {
    const Vector3 pch{3.3f, 0.32f, 2.4f};
    const bool hi = (selected_ == ComponentId::Chipset && selected_instance_ == 0) || (hovered_ == ComponentId::Chipset && hovered_instance_ == 0);
    const Color heat = heat_color(snap.chipset.pch_temp_c, 35.0f, 80.0f);
    Sink& s = now();
    if (plan_.laptop) { // A bare chip, there is no room for a heatsink
        s.box({pch.x, 0.16f, pch.z}, {1.7f, 0.08f, 1.5f}, {26, 66, 52, 255}, finish::epoxy, 0.01f);
        for (int i = 0; i < 9; ++i) {
            for (float side : {-1.0f, 1.0f}) s.box({pch.x + side * 0.68f, 0.21f, pch.z - 0.52f + 0.13f * static_cast<float>(i)}, {0.10f, 0.03f, 0.05f}, {150, 118, 86, 255}, finish::epoxy, 0.0f);
        }
        s.box({pch.x, 0.235f, pch.z}, {0.92f, 0.07f, 0.72f}, {88, 92, 104, 255}, finish::metal, 0.006f);
        s.box({pch.x, 0.272f, pch.z + 0.31f}, {0.70f, 0.005f, 0.035f}, heat, finish::data, 0.0f);
        outline({pch.x, 0.20f, pch.z}, {1.72f, 0.16f, 1.52f}, hi, {199, 169, 109, 255});
        return;
    }
    // Flat heatsink with milled grooves around a cover plate
    s.box({pch.x, 0.24f, pch.z}, {2.0f, 0.22f, 2.0f}, kAnodized, finish::painted, 0.03f);
    for (int i = 0; i < 13; ++i) {
        const float at = -0.90f + 0.15f * static_cast<float>(i);
        s.box({pch.x + at, 0.40f, pch.z}, {0.085f, 0.14f, 1.94f}, kAnodized, finish::painted, 0.014f);
    }
    s.box({pch.x, 0.455f, pch.z}, {1.34f, 0.09f, 1.34f}, {66, 68, 73, 255}, finish::brushed, 0.02f);
    s.box({pch.x, 0.502f, pch.z + 0.54f}, {1.06f, 0.006f, 0.045f}, heat, finish::data, 0.0f);
    const std::string name = chipset_from_board(short_board_name(snap.board_name)); // "AMD B650"
    const size_t gap = name.find(' ');
    if (gap == std::string::npos) {
        print_on({pch.x, 0.504f, pch.z - 0.05f}, {1, 0, 0}, {0, 0, 1}, 0.30f, "PCH", {168, 170, 174, 220});
    } else {
        print_on({pch.x, 0.504f, pch.z - 0.24f}, {1, 0, 0}, {0, 0, 1}, 0.24f, name.substr(0, gap).c_str(), {168, 170, 174, 220});
        print_on({pch.x, 0.504f, pch.z + 0.08f}, {1, 0, 0}, {0, 0, 1}, 0.34f, name.substr(gap + 1).c_str(), {168, 170, 174, 220});
    }
    for (float x : {-0.88f, 0.88f}) {
        const float z = x;
        s.cylinder({pch.x + x, 0.47f, pch.z + z}, 0.075f, 0.07f, 0.03f, 16, kSteel, finish::metal, 0.01f);
    }
    outline({pch.x, 0.32f, pch.z}, {2.0f, 0.38f, 2.0f}, hi, {199, 169, 109, 255});
}

// ---------------------------------------------------------------------------------------------- Graphics

void MotherboardScene::draw_gpu(const SystemSnapshot& snap) const {
    fade(gpu_die_open_, [this] { draw_gpu_die(); });
    fade(gpu_sm_open_, [this] { draw_gpu_sm(); });
    // Slots of the graphics cards; the first one stays empty without a card. Laptops solder the GPU to the board.
    for (int slot = 0; slot < std::max(1, static_cast<int>(plan_.cards.size())); ++slot) {
        const Moved at_slot(plan_.card_offset(slot));
        if (snap.form != BoardForm::Laptop) {
            Sink& s = now();
            s.box({-1.6f, 0.195f, 1.65f}, {3.6f, 0.16f, 0.26f}, {40, 40, 42, 255}, finish::plastic, 0.016f);
            for (float side : {-1.0f, 1.0f}) s.box({-1.6f, 0.215f, 1.65f + side * 0.135f}, {3.56f, 0.13f, 0.014f}, kSteel, finish::metal, 0.0f); // Steel around the slot
            s.box({-1.6f, 0.277f, 1.65f}, {3.46f, 0.004f, 0.06f}, {5, 5, 5, 255}, finish::rubber, 0.0f);
            s.box({0.28f, 0.25f, 1.65f}, {0.18f, 0.24f, 0.20f}, {54, 54, 56, 255}, finish::plastic, 0.02f);
        }
        if (static_cast<size_t>(slot) < plan_.cards.size()) fade(card_alpha(slot), [=, this, &snap] { draw_gpu_card(snap, slot); });
    }
}

float MotherboardScene::card_alpha(int slot) const {
    if (slot < 0 || static_cast<size_t>(slot) >= plan_.cards.size()) return 0.0f;
    const auto index = static_cast<size_t>(plan_.cards[static_cast<size_t>(slot)]);
    return index < gpu_covers_.size() ? gpu_covers_[index].of(kCard) : 1.0f;
}

void MotherboardScene::draw_gpu_card(const SystemSnapshot& snap, int slot) const {
    const Vector3 center{-1.2f, 0.65f, 2.4f};
    const int index = plan_.cards[static_cast<size_t>(slot)];
    const GpuState& gpu = snap.gpus[static_cast<size_t>(index)];
    const bool shown = index == shown_gpu_;
    const bool focused = shown && (selected_ == ComponentId::Gpu);
    const bool hover = (hovered_ == ComponentId::Gpu) && slot == hovered_card_;
    const Color accent{234, 131, 112, 255};
    Sink& s = now();

    const float a = card_alpha(slot);
    auto fade = [a](Color c) { return ColorAlpha(c, a); };
    const Color heat = gpu.has_temp ? heat_color(gpu.temp_c, 36.0f, 84.0f) : Color{108, 107, 103, 255};
    if (snap.form == BoardForm::Laptop) {
        s.box({center.x, 0.165f, center.z}, {2.4f, 0.09f, 1.75f}, fade({26, 66, 52, 255}), finish::epoxy, 0.01f);
        s.box({center.x, 0.25f, center.z}, {1.3f, 0.08f, 1.0f}, fade({88, 92, 104, 255}), finish::metal, 0.006f);
        s.box({center.x, 0.293f, center.z + 0.44f}, {1.1f, 0.005f, 0.04f}, fade(heat), finish::data, 0.0f);
        for (int i = 0; i < 4; ++i) {
            const Vector3 p{center.x + (i < 2 ? -1.75f : 1.75f), 0.18f, center.z + (i % 2 == 0 ? -0.45f : 0.45f)};
            s.box(p, {0.7f, 0.12f, 0.6f}, fade(kChip), finish::epoxy, 0.014f);
            print_on({p.x, 0.243f, p.z}, {1, 0, 0}, {0, 0, 1}, 0.12f, "GDDR", fade({120, 120, 118, 200}));
        }
        outline({center.x, 0.20f, center.z}, {2.42f, 0.22f, 1.77f}, hover || focused, fade(accent));
        return;
    }

    // Circuit board and back plate stand at the back, the cooler hangs in front of them
    const float x0 = center.x, y0 = center.y, back = center.z - 0.875f, front = center.z + 0.875f;
    const Color shroud = fade({44, 45, 48, 255}), dark = fade({30, 31, 33, 255});
    s.box({x0, y0 + 0.01f, back + 0.02f}, {6.36f, 0.86f, 0.045f}, fade({58, 60, 64, 255}), finish::painted, 0.012f);
    s.box({x0, y0 - 0.02f, back + 0.07f}, {6.24f, 0.82f, 0.05f}, fade({18, 20, 23, 255}), finish::epoxy, 0.0f);
    for (int i = 0; i < 58; ++i) s.box({x0 - 2.96f + 0.104f * static_cast<float>(i), y0 - 0.01f, center.z - 0.06f}, {0.022f, 0.74f, 1.36f}, fade({186, 188, 190, 255}), finish::satin_metal, 0.0f);
    for (float z : {-0.40f, 0.0f, 0.36f}) s.tube({x0 - 2.98f, y0 + 0.20f, center.z + z}, {x0 + 3.08f, y0 + 0.20f, center.z + z}, 0.055f, 10, fade({208, 138, 96, 255}), finish::metal);
    // Shroud: frame around the fins, open at the top where the warm air leaves
    s.box({x0, y0, front - 0.10f}, {6.4f, 0.85f, 0.18f}, shroud, finish::painted, 0.035f);
    s.box({x0, y0 + 0.33f, front - 0.29f}, {6.4f, 0.19f, 0.22f}, shroud, finish::painted, 0.03f);
    s.box({x0, y0 + 0.36f, back + 0.20f}, {6.3f, 0.13f, 0.22f}, shroud, finish::painted, 0.02f);
    for (float side : {-1.0f, 1.0f}) s.box({x0 + side * 3.11f, y0, center.z}, {0.18f, 0.85f, 1.72f}, shroud, finish::painted, 0.035f);
    for (float x : {-1.06f, 1.06f}) s.box({x0 + x, y0 + 0.36f, center.z}, {0.16f, 0.12f, 1.40f}, dark, finish::painted, 0.02f);
    // Bracket with its outputs, power plug
    s.box({x0 - 3.24f, y0 + 0.02f, center.z}, {0.035f, 1.02f, 1.70f}, fade(kSteel), finish::brushed, 0.0f);
    for (float z : {-0.55f, -0.15f, 0.25f}) s.box({x0 - 3.262f, y0 - 0.12f, center.z + z}, {0.012f, 0.16f, 0.30f}, fade({10, 10, 10, 255}), finish::rubber, 0.0f);
    s.box({x0 + 1.75f, y0 + 0.47f, back + 0.16f}, {0.40f, 0.10f, 0.15f}, fade({22, 22, 23, 255}), finish::plastic, 0.012f);

    // Three fans in the front face. Their number is symbolic, their pace is the card's fan reading if it has one.
    const float angle = static_cast<size_t>(slot) < card_motion_.size() ? card_motion_[static_cast<size_t>(slot)].fan_angle : 0.0f;
    for (int f = 0; f < 3; ++f) {
        const float fx = x0 + (static_cast<float>(f) - 1.0f) * 2.02f;
        rlPushMatrix(); // Modelled lying down, then turned to face the front
        rlTranslatef(fx, y0, front - 0.008f);
        rlRotatef(90.0f, 1.0f, 0.0f, 0.0f);
        s.cylinder({0.0f, -0.004f, 0.0f}, 0.375f, 0.375f, 0.006f, 40, fade({9, 9, 10, 255}), finish::rubber);
        s.ring({0.0f, -0.002f, 0.0f}, 0.372f, 0.402f, 0.035f, 44, fade({72, 74, 79, 255}), finish::painted);
        rlPopMatrix();
        rlPushMatrix();
        rlTranslatef(fx, y0, front + 0.022f);
        rlRotatef(-(angle + 27.0f * static_cast<float>(f)), 0.0f, 0.0f, 1.0f);
        constexpr int kBlades = 11;
        for (int b = 0; b < kBlades; ++b) {
            rlRotatef(360.0f / kBlades, 0.0f, 0.0f, 1.0f);
            draw_fan_blade(0.10f, 0.355f, 0.05f, 0.125f, 0.014f, fade({84, 86, 91, 255}), true);
        }
        rlRotatef(90.0f, 1.0f, 0.0f, 0.0f);
        s.cylinder({0.0f, -0.01f, 0.0f}, 0.125f, 0.115f, 0.04f, 28, fade({50, 51, 55, 255}), finish::plastic, 0.012f);
        s.cylinder({0.0f, 0.031f, 0.0f}, 0.075f, 0.075f, 0.002f, 24, fade({150, 151, 154, 255}), finish::brushed);
        rlPopMatrix();
    }
    print_fit({x0 - 1.01f, y0 + (gpu.card_maker.empty() ? 0.24f : 0.17f), front + 0.001f}, {1, 0, 0}, {0, -1, 0}, 0.13f, 1.25f, gpu.model, fade({188, 189, 192, 235}));
    print_fit({x0 - 1.01f, y0 + 0.31f, front + 0.001f}, {1, 0, 0}, {0, -1, 0}, 0.13f, 1.25f, gpu.card_maker, fade({188, 189, 192, 235}));

    // Thin line along the upper edge: temperature of the chip
    s.box({x0, y0 + 0.430f, front - 0.075f}, {5.9f, 0.008f, 0.035f}, fade(heat), finish::data, 0.0f);

    // Memory in use: twelve lights on the back edge
    constexpr int kLights = 12;
    const float ratio = gpu.vram_total_mb > 0 ? static_cast<float>(gpu.vram_used_mb) / static_cast<float>(gpu.vram_total_mb) : 0.0f;
    const int used = static_cast<int>(std::round(ratio * kLights));
    const bool traced = shown && lifecycle_.active && lifecycle_.stage == LifecycleStage::GpuPresent && lifecycle_.gpu_vram_bank_target > 0;
    const int traced_banks = std::clamp(lifecycle_.gpu_vram_bank_target, 0, kLights);
    for (int i = 0; i < kLights; ++i) {
        const float x = x0 - 2.6f + static_cast<float>(i) * 0.47f;
        const bool swept = traced && i < traced_banks && stage_progress() >= 0.58f && x <= payload_.pos.x + 0.05f;
        const bool on = swept || i < used;
        const Color color = swept ? Color{255, 156, 134, 255} : on ? Color{232, 122, 102, 255} : Color{54, 54, 55, 255};
        const Vector3 at{x, y0 + 0.430f, back + 0.21f};
        s.box(at, {0.36f, swept ? 0.05f : 0.022f, 0.10f}, fade(color), on ? finish::light : finish::epoxy, 0.0f);
        if (on) glow({x, at.y + 0.02f, at.z}, swept ? 0.42f : 0.26f, fade({232, 110, 88, static_cast<unsigned char>(swept ? 130 : 60)}));
    }
    outline(center, {6.42f, 0.87f, 1.78f}, hover || focused, fade(accent));
}

// ---------------------------------------------------------------------------------------------- Drives

void MotherboardScene::draw_ssd(const SystemSnapshot& snap) const {
    for (const DriveSpot& spot : drive_spots_) {
        const size_t drive = static_cast<size_t>(spot.drive);
        const float outside = drive_alpha(spot.drive);
        fade(outside, [=, this, &snap] {
            const Opacity seen(outside);
            draw_drive(snap, spot);
        });
        const int depth = drive < drive_covers_.size() ? drive_covers_[drive].shown() : 0;
        if (depth == 0) continue;
        constexpr ComponentId views[] = {ComponentId::Ssd, ComponentId::SsdController, ComponentId::SsdNand, ComponentId::SsdBlock, ComponentId::SsdCell};
        const float inside = drive_covers_[drive].of(depth);
        const SsdDriveInfo& drv = snap.ssd.drives[drive];
        const float used = drv.used_known ? drv.used_pct / 100.0f : 0.0f;
        const Moved at_tray(ssd_frame(spot.drive).origin);
        fade(inside, [=, this] { draw_inside(views[depth], inside, used); });
    }
}

void MotherboardScene::draw_drive(const SystemSnapshot& snap, const DriveSpot& spot) const {
    const bool focused = (selected_ == ComponentId::Ssd);
    Sink& s = now();
    const bool hover = hovered_ == ComponentId::Ssd && hovered_instance_ == spot.drive;
    const SsdDriveInfo& drv = snap.ssd.drives[static_cast<size_t>(spot.drive)];
    const Vector3 c = spot.pos;
    const bool is_sel = focused && spot.drive == selected_ssd_index_;
    const float io_norm = std::clamp((drv.read_mb_s + drv.write_mb_s) / 600.0f, 0.04f, 1.0f);
    const float led = static_cast<size_t>(spot.drive) < drive_led_.size() ? drive_led_[static_cast<size_t>(spot.drive)] : 0.0f;
    const bool writing = drv.write_mb_s > drv.read_mb_s + 1.0f;
    const Color level = writing ? Color{216, 164, 110, 255} : Color{88, 190, 174, 255};
    const bool reading = spot.drive == system_drive_ && lifecycle_.active &&
                         lifecycle_.stage == LifecycleStage::DiskRead && !journey_.disk.idle();

    if (!spot.m2) { // SATA, HDD and USB drives sit in front of the board, on a cable
        const bool hdd = drv.kind == DiskKind::Hdd;
        const float h = hdd ? 0.42f : 0.20f;
        const float top = c.y + h;
        if (snap.form != BoardForm::Laptop) { // Rests on a foam block at the height of the board
            constexpr float kDesk = -0.42f;
            s.box({c.x, (kDesk + c.y) * 0.5f, c.z}, {2.24f, c.y - kDesk, 1.10f}, {30, 30, 31, 255}, finish::plastic, 0.02f);
        }
        if (hdd) { // Shown without its lid: disk, arm and the magnet that moves it
            s.box({c.x, c.y + h * 0.42f, c.z}, {2.40f, h * 0.84f, 1.25f}, {116, 117, 119, 255}, finish::satin_metal, 0.02f);
            for (float side : {-1.0f, 1.0f}) {
                s.box({c.x, top - 0.035f, c.z + side * 0.595f}, {2.40f, 0.07f, 0.06f}, {128, 129, 131, 255}, finish::satin_metal, 0.01f);
                s.box({c.x + side * 1.17f, top - 0.035f, c.z}, {0.06f, 0.07f, 1.13f}, {128, 129, 131, 255}, finish::satin_metal, 0.01f);
            }
            const Vector3 disk{c.x - 0.40f, top - 0.055f, c.z - 0.02f};
            s.cylinder(disk, 0.545f, 0.545f, 0.022f, 56, {206, 208, 212, 255}, {3.0f, 0.12f}, 0.004f);
            s.cylinder({disk.x, disk.y + 0.022f, disk.z}, 0.17f, 0.165f, 0.03f, 30, {150, 151, 154, 255}, finish::brushed, 0.008f);
            for (int i = 0; i < 6; ++i) {
                const float t = 2.0f * PI * static_cast<float>(i) / 6.0f + anim_time_ * 9.0f;
                s.cylinder({disk.x + std::cos(t) * 0.11f, disk.y + 0.052f, disk.z + std::sin(t) * 0.11f}, 0.018f, 0.018f, 0.004f, 8, {40, 40, 41, 255}, finish::satin_metal);
            }
            // The arm seeks only while there is traffic
            const float seek = led > 0.0f ? 0.5f + 0.5f * std::sin(anim_time_ * 5.3f) * std::sin(anim_time_ * 1.7f) : 0.0f;
            rlPushMatrix();
            rlTranslatef(c.x + 0.72f, disk.y + 0.045f, c.z + 0.34f);
            rlRotatef(-6.0f - 20.0f * seek, 0.0f, 1.0f, 0.0f);
            s.box({-0.42f, 0.0f, 0.0f}, {0.86f, 0.018f, 0.07f}, {188, 189, 192, 255}, finish::metal, 0.004f);
            s.box({-0.86f, 0.0f, 0.0f}, {0.07f, 0.022f, 0.05f}, {30, 30, 31, 255}, finish::epoxy, 0.0f);
            s.cylinder({0.0f, -0.03f, 0.0f}, 0.10f, 0.10f, 0.07f, 22, {168, 169, 172, 255}, finish::metal, 0.012f);
            s.box({0.18f, -0.005f, 0.0f}, {0.24f, 0.03f, 0.22f}, {198, 128, 84, 255}, finish::metal, 0.01f);
            rlPopMatrix();
        } else {
            s.box({c.x, c.y + h * 0.5f, c.z}, {2.40f, h, 1.25f}, {46, 47, 50, 255}, finish::painted, 0.03f);
            s.box({c.x - 0.10f, top + 0.0015f, c.z - 0.10f}, {1.80f, 0.003f, 0.72f}, {186, 186, 182, 255}, finish::label, 0.0f);
            print_on({c.x - 0.94f, top + 0.005f, c.z - 0.28f}, {1, 0, 0}, {0, 0, 1}, 0.16f, drive_title(drv.model).c_str(), {38, 38, 38, 255}, false);
            for (float x : {-1.08f, 1.08f}) s.cylinder({c.x + x, top, c.z + 0.50f}, 0.04f, 0.038f, 0.008f, 12, kSteel, finish::metal);
        }
        // Strip along the front: its length is the fill level, its height the traffic
        const float fill = drv.used_known ? std::clamp(drv.used_pct / 100.0f, 0.0f, 1.0f) * 2.2f : 0.0f;
        const float strip_h = 0.02f + 0.13f * io_norm + (reading ? 0.05f : 0.0f);
        s.box({c.x, top + 0.004f, c.z + 0.52f}, {2.24f, 0.008f, 0.12f}, {22, 22, 23, 255}, finish::epoxy, 0.0f);
        if (fill > 0.01f) s.box({c.x - 1.1f + fill * 0.5f, top + strip_h * 0.5f, c.z + 0.52f}, {fill, strip_h, 0.09f}, level, finish::data, 0.008f);
        if (drv.kind != DiskKind::Usb && snap.form != BoardForm::Laptop) {
            s.pipe({{c.x + 1.18f, c.y + 0.12f, c.z - 0.35f}, {c.x + 1.55f, c.y + 0.10f, c.z - 0.45f}, {6.30f, 0.10f, c.z - 0.9f}, {6.35f, 0.26f, 3.4f}, {5.75f, 0.24f, 2.99f}}, 0.045f, 8, {128, 34, 30, 255}, finish::plastic);
        }
        outline({c.x, c.y + h * 0.5f, c.z}, {2.42f, h, 1.27f}, is_sel || hover, is_sel ? Color{100, 195, 173, 255} : Color{92, 168, 160, 220});
        return;
    }

    // M.2: gold contacts in the socket at the left, a screw at the right
    s.box({c.x - 1.84f, c.y - 0.03f, c.z}, {0.26f, 0.22f, 0.92f}, {34, 34, 35, 255}, finish::plastic, 0.016f);
    s.box(c, {3.4f, 0.05f, 0.85f}, {20, 24, 30, 255}, finish::epoxy, 0.006f);
    s.cylinder({c.x + 1.70f, 0.12f, c.z}, 0.10f, 0.10f, c.y - 0.095f, 18, kGold, finish::satin_metal);
    s.cylinder({c.x + 1.70f, c.y + 0.025f, c.z}, 0.095f, 0.085f, 0.035f, 18, kSteel, finish::metal, 0.012f);
    const float face = c.y + 0.025f;

    // Controller with a metal lid; its edge shows the temperature of the drive
    s.box({c.x - 1.17f, face + 0.045f, c.z}, {0.60f, 0.09f, 0.62f}, {150, 151, 154, 255}, finish::brushed, 0.012f);
    s.box({c.x - 1.17f, face + 0.0925f, c.z + 0.25f}, {0.50f, 0.005f, 0.035f}, heat_color(snap.ssd.temp_c, 34.0f, 75.0f), finish::data, 0.0f);
    for (int i = 0; i < 6; ++i) s.box({c.x - 0.72f, face + 0.018f, c.z - 0.32f + 0.128f * static_cast<float>(i)}, {0.05f, 0.036f, 0.075f}, {150, 118, 86, 255}, finish::epoxy, 0.0f);

    // Three memory chips. The inlay of each lights up from the fill level on and rises with traffic.
    for (int i = 0; i < 3; ++i) {
        const float x = c.x - 0.25f + static_cast<float>(i) * 0.70f;
        const bool filled = drv.used_known && drv.used_pct >= static_cast<float>(i + 1) * 33.3f - 20.0f;
        s.box({x, face + 0.055f, c.z}, {0.60f, 0.11f, 0.70f}, kChip, finish::epoxy, 0.014f);
        float h = Lerp(0.012f, 0.03f + io_norm * 0.18f, static_cast<size_t>(spot.drive) < drive_open_.size() ? smooth_step(drive_open_[static_cast<size_t>(spot.drive)]) : 0.0f);
        if (reading) h += 0.05f * (1.0f + std::sin(anim_time_ * 8.0f - static_cast<float>(i) * 1.1f));
        const Color inlay = reading ? ColorLerp(level, Color{150, 245, 220, 255}, 0.5f + 0.5f * std::sin(anim_time_ * 9.0f)) : filled ? level : Color{58, 58, 58, 255};
        s.box({x, face + 0.11f + h * 0.5f, c.z + 0.24f}, {0.48f, h, 0.10f}, inlay, finish::data, 0.004f);
        if (reading) glow({x, face + 0.15f, c.z + 0.24f}, 0.35f, {110, 230, 200, 90});
    }
    if (hover && hovered_inside_ == InsidePart::SsdCpu) outline({c.x - 1.17f, face + 0.05f, c.z}, {0.62f, 0.10f, 0.64f}, true, WHITE);
    for (int i = 0; hover && hovered_inside_ == InsidePart::NandPackage && i < 3; ++i) outline({c.x - 0.25f + static_cast<float>(i) * 0.70f, face + 0.06f, c.z}, {0.62f, 0.12f, 0.72f}, true, WHITE);
    const std::string name = drive_title(drv.model).substr(0, 30);
    s.box({c.x + 0.45f, face + 0.1115f, c.z - 0.13f}, {1.90f, 0.003f, 0.36f}, {40, 78, 84, 255}, finish::label, 0.0f);
    print_on({c.x + 0.45f, face + 0.116f, c.z - 0.12f}, {1, 0, 0}, {0, 0, 1}, 0.135f, name.c_str(), {214, 224, 224, 235});
    // Activity light
    const Vector3 lamp{c.x + 1.50f, face + 0.015f, c.z - 0.30f};
    s.box(lamp, {0.07f, 0.03f, 0.05f}, led > 0.0f ? ColorLerp(Color{30, 60, 50, 255}, level, led) : Color{42, 46, 44, 255}, led > 0.0f ? finish::light : finish::epoxy, 0.0f);
    if (led > 0.0f) glow({lamp.x, lamp.y + 0.03f, lamp.z}, 0.20f, ColorAlpha(level, 0.75f * led));
    outline({c.x, c.y + 0.05f, c.z}, {3.42f, 0.20f, 0.88f}, is_sel || hover, is_sel ? Color{100, 195, 173, 255} : Color{92, 168, 160, 220});
}

} // namespace mb
