// Inside of the GPU: the die with its memory, and one compute unit (SM, CU or Xe-core).
// What is drawn comes from GpuSpec (detected card), where it is drawn from build_gpu_layout().
// Live readings exist per card, per exe and per engine type, never per unit, so every unit shows
// the same level.
#include "scene/motherboard_scene.hpp"

#include "raymath.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace mb {

namespace {

constexpr float kOpenY = 1.24f;   // Lifted above it
constexpr float kPlateZ = -0.09f;

constexpr Color kExeColor{237, 132, 114, 255};
constexpr Color kCardColor{140, 84, 73, 255};
constexpr Color kFrame{44, 44, 42, 255};

Color block_color(GpuBlock id) {
    switch (id) {
        case GpuBlock::PcieHost:      return {89, 162, 151, 255};
        case GpuBlock::Amp:           return {199, 169, 107, 255};
        case GpuBlock::GigaThread:    return {206, 152, 104, 255};
        case GpuBlock::Raster:        return {80, 159, 166, 255};
        case GpuBlock::Rop:           return {159, 137, 208, 255};
        case GpuBlock::L2:            return {123, 136, 197, 255};
        case GpuBlock::L3:            return {152, 118, 178, 255};
        case GpuBlock::MemController: return {92, 166, 203, 255};
        case GpuBlock::Vram:          return {52, 52, 50, 255};
        case GpuBlock::Nvenc:
        case GpuBlock::Nvdec:
        case GpuBlock::Jpeg:
        case GpuBlock::Ofa:           return {85, 171, 144, 255};
        case GpuBlock::Copy:          return {104, 150, 136, 255};
        case GpuBlock::Scheduler:     return {206, 152, 104, 255};
        case GpuBlock::RegisterFile:  return {80, 159, 166, 255};
        case GpuBlock::Cuda:          return {214, 122, 106, 255};
        case GpuBlock::Tensor:        return {159, 137, 208, 255};
        case GpuBlock::LoadStore:     return {92, 166, 203, 255};
        case GpuBlock::Sfu:           return {197, 136, 123, 255};
        case GpuBlock::L1:            return {85, 171, 144, 255};
        case GpuBlock::Texture:       return {123, 136, 197, 255};
        case GpuBlock::RtCore:        return {199, 169, 107, 255};
        default:                      return {60, 59, 57, 255};
    }
}

// The light in the scene is strong; large areas need a quieter tone than labels and packets
Color surface(GpuBlock id) {
    const Color c = block_color(id);
    return id == GpuBlock::Vram ? c : ColorBrightness(c, -0.42f);
}

float ratio(const Metric& pct) { return pct.valid ? std::clamp(pct.value / 100.0f, 0.0f, 1.0f) : 0.0f; }

} // namespace

Vector3 MotherboardScene::gpu_die_center() const {
    return {-1.2f, kOpenY, 2.4f + shown_card_offset().z};
}

void MotherboardScene::focus_gpu_sm(int sm_idx) {
    selected_ = ComponentId::GpuSm;
    selected_gpu_sm_ = std::clamp(sm_idx, 0, gpu_spec_.units - 1);
    selected_gpu_block_ = GpuBlock::None;
    desired_target_ = {-1.2f, kOpenY, 2.24f};
    desired_distance_ = 4.4f;
    desired_yaw_ = 0.0f;
    desired_pitch_ = 1.22f;
}

bool MotherboardScene::gpu_unit_has(GpuBlock block) const {
    for (const GpuBox& b : gpu_layout_.unit) {
        if (b.id == block) return true;
    }
    return false;
}

void MotherboardScene::update_gpu(float dt, float flow_dt, const SystemSnapshot& snap) {
    if (shown_gpu_ != snap.gpu_index) { // Another card: it opens from the start and has flows of its own
        if (shown_gpu_ >= 0 && static_cast<size_t>(shown_gpu_) < gpu_covers_.size()) gpu_covers_[static_cast<size_t>(shown_gpu_)].drop_inside();
        shown_gpu_ = snap.gpu_index;
        gpu_flows_ = {};
        selected_gpu_block_ = GpuBlock::None;
    }
    if (!(gpu_spec_ == snap.gpu.spec)) {
        gpu_spec_ = snap.gpu.spec;
        gpu_layout_ = build_gpu_layout(gpu_spec_);
        selected_gpu_sm_ = std::clamp(selected_gpu_sm_, 0, std::max(0, gpu_spec_.units - 1));
        selected_gpu_block_ = GpuBlock::None;
        if (!gpu_spec_.exists() && selected_ == ComponentId::GpuSm) focus_component(ComponentId::Gpu);
    }
    const bool in_sm = selected_ == ComponentId::GpuSm;
    const bool open = gpu_spec_.exists() && (selected_ == ComponentId::Gpu || in_sm);
    const int first_card = plan_.cards.empty() ? -1 : plan_.cards.front();
    gpu_covers_.resize(snap.gpus.size());
    for (size_t i = 0; i < gpu_covers_.size(); ++i) {
        const int index = static_cast<int>(i);
        const bool in_the_way = gpu_spec_.integrated() && index == first_card; // An integrated GPU opens above the first slot
        gpu_covers_[i].update(dt, !open ? kCard : index == shown_gpu_ ? (in_sm ? kGpuUnit : kGpuDie) : in_the_way ? kStoodAside : kCard);
    }
    const bool known = shown_gpu_ >= 0 && static_cast<size_t>(shown_gpu_) < gpu_covers_.size();
    gpu_die_open_ = known ? gpu_covers_[static_cast<size_t>(shown_gpu_)].of(kGpuDie) : 0.0f;
    gpu_sm_open_ = known ? gpu_covers_[static_cast<size_t>(shown_gpu_)].of(kGpuUnit) : 0.0f;

    const GpuLive live = make_gpu_live(snap, process_usage_);
    const ValueSource src = live.has_exe ? live.exe_source : live.card_source;
    GpuFlows now;
    now.work = gpu_channel(live.sm(), src);
    now.encode = gpu_channel(live.enc(), src);
    now.decode = gpu_channel(live.dec(), src);
    now.copy = gpu_channel(live.copy(), src);
    now.memory = gpu_channel(live.card_mem, live.card_source);
    now.pcie_rx = gpu_pcie_channel(live.card_rx, live.card_source);
    now.pcie_tx = gpu_pcie_channel(live.card_tx, live.card_source);
    if (live.exe_pending) {
        for (JourneyChannel* ch : {&now.work, &now.encode, &now.decode, &now.copy}) ch->source = ValueSource::Pending;
    }

    // Samples arrive about once a second: ease them and integrate the phase, so nothing jumps
    const float ease = 1.0f - std::exp(-5.0f * dt);
    auto advance = [&](JourneyChannel& next, const JourneyChannel& prev, float& phase) {
        ease_channel(next, prev, dt);
        phase = std::fmod(phase + flow_dt * 0.6f * next.speed, 1.0f);
    };
    advance(now.work, gpu_flows_.work, now.work_phase = gpu_flows_.work_phase);
    advance(now.encode, gpu_flows_.encode, now.encode_phase = gpu_flows_.encode_phase);
    advance(now.decode, gpu_flows_.decode, now.decode_phase = gpu_flows_.decode_phase);
    advance(now.copy, gpu_flows_.copy, now.copy_phase = gpu_flows_.copy_phase);
    advance(now.memory, gpu_flows_.memory, now.memory_phase = gpu_flows_.memory_phase);
    advance(now.pcie_rx, gpu_flows_.pcie_rx, now.rx_phase = gpu_flows_.rx_phase);
    advance(now.pcie_tx, gpu_flows_.pcie_tx, now.tx_phase = gpu_flows_.tx_phase);

    now.sm_card = Lerp(gpu_flows_.sm_card, ratio(live.card_sm), ease);
    now.sm_exe = Lerp(gpu_flows_.sm_exe, live.has_exe ? ratio(live.exe_sm) : 0.0f, ease);
    gpu_has_vram_reading_ = live.card_vram.valid;
    const float total = std::max(1.0f, live.vram_total);
    now.vram_card = Lerp(gpu_flows_.vram_card, live.card_vram.valid ? live.card_vram.value / total : 0.0f, ease);
    now.vram_exe = Lerp(gpu_flows_.vram_exe,
                        live.has_exe && live.exe_vram.valid ? live.exe_vram.value / total : 0.0f, ease);
    gpu_flows_ = now;
}

// Returns true when the mouse is over the opened card, so nothing behind it can be picked
bool MotherboardScene::pick_gpu(const Ray& ray) {
    hovered_gpu_block_ = GpuBlock::None;
    hovered_gpu_index_ = -1;
    const bool in_sm = selected_ == ComponentId::GpuSm;
    if ((!in_sm && selected_ != ComponentId::Gpu) || (in_sm ? gpu_sm_open_ : gpu_die_open_) < 0.5f) return false;

    const Vector3 c = gpu_die_center();
    float best = 1e9f;
    for (const GpuBox& b : in_sm ? gpu_layout_.unit : gpu_layout_.die) {
        if (b.off) continue; // Switched off on this card
        const float h = b.size.y + 0.06f;
        const Vector3 p{c.x + b.center.x, c.y + h * 0.5f, c.z + b.center.z};
        const BoundingBox box{{p.x - b.size.x * 0.5f, p.y - h * 0.5f, p.z - b.size.z * 0.5f},
                              {p.x + b.size.x * 0.5f, p.y + h * 0.5f, p.z + b.size.z * 0.5f}};
        const RayCollision hit = GetRayCollisionBox(ray, box);
        if (hit.hit && hit.distance < best) {
            best = hit.distance;
            hovered_gpu_block_ = b.id;
            hovered_gpu_index_ = b.index;
        }
    }
    if (hovered_gpu_block_ != GpuBlock::None) {
        hovered_ = selected_;
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            lifecycle_.camera_follow = false;
            if (hovered_gpu_block_ == GpuBlock::Sm) focus_gpu_sm(hovered_gpu_index_);
            else selected_gpu_block_ = selected_gpu_block_ == hovered_gpu_block_ ? GpuBlock::None : hovered_gpu_block_;
        }
        return true;
    }
    if (in_sm) return true;
    const BoundingBox plate{{c.x - 2.4f, c.y - 0.1f, c.z + kPlateZ - 1.5f}, {c.x + 2.4f, c.y, c.z + kPlateZ + 1.5f}};
    return GetRayCollisionBox(ray, plate).hit;
}

void MotherboardScene::draw_gpu_die() const {
    const float a = gpu_die_open_;
    if (a < 0.02f) return;
    const Vector3 c = gpu_die_center();
    const GpuFlows& f = gpu_flows_;

    draw_block({c.x, c.y - 0.05f, c.z + kPlateZ}, gpu_spec_.integrated() ? 3.72f : 4.80f, 0.06f, 3.00f, ColorAlpha(Color{24, 44, 40, 255}, a));
    draw_block({c.x, c.y - 0.01f, c.z + kPlateZ}, 3.56f, 0.04f, 2.88f, ColorAlpha(Color{30, 30, 29, 255}, a));
    for (const GpuCell& cell : gpu_layout_.clusters) {
        const Vector3 p = cell.center;
        draw_block({c.x + p.x, c.y + 0.015f, c.z + p.z}, cell.width - 0.04f, 0.02f, 0.86f, ColorAlpha(Color{46, 45, 43, 255}, a));
    }

    for (const GpuBox& b : gpu_layout_.die) {
        const bool hi = (hovered_gpu_block_ == b.id && (hovered_gpu_index_ == b.index || b.id != GpuBlock::Sm)) ||
                        (selected_gpu_block_ == b.id);
        const float x = c.x + b.center.x, z = c.z + b.center.z;
        const Color wire = hi ? WHITE : ColorAlpha(kFrame, a);

        if (b.id == GpuBlock::Sm) {
            const bool off = b.off;
            draw_block({x, c.y + 0.04f, z}, b.size.x, 0.05f, b.size.z,
                     ColorAlpha(off ? Color{34, 34, 33, 255} : Color{82, 78, 74, 255}, a));
            if (off) continue;
            // Filled length = measured use. Front part: the selected exe, rest: everything else.
            const float len = b.size.z * 0.92f, front = z + len * 0.5f;
            const float exe_l = len * f.sm_exe, rest_l = len * std::max(0.0f, f.sm_card - f.sm_exe);
            const float top = c.y + 0.075f;
            if (exe_l > 0.002f) {
                draw_block({x, top, front - exe_l * 0.5f}, b.size.x * 0.84f, 0.05f, exe_l, ColorAlpha(kExeColor, a));
            }
            if (rest_l > 0.002f) {
                draw_block({x, top, front - exe_l - rest_l * 0.5f}, b.size.x * 0.84f, 0.05f, rest_l, ColorAlpha(kCardColor, a));
            }
            if (hi) DrawCubeWires({x, c.y + 0.055f, z}, b.size.x + 0.01f, 0.10f, b.size.z + 0.01f, WHITE);
            continue;
        }

        float h = b.size.y;
        if (b.id == GpuBlock::Nvenc) h += 0.20f * f.encode.activity;
        if (b.id == GpuBlock::Nvdec) h += 0.20f * f.decode.activity;
        if (b.id == GpuBlock::Copy) h += 0.20f * f.copy.activity;
        if (b.id == GpuBlock::MemController) h += 0.20f * f.memory.activity;
        h = (h + (hi ? 0.03f : 0.0f)) * a;
        draw_block({x, c.y + h * 0.5f, z}, b.size.x, h, b.size.z, ColorAlpha(surface(b.id), a));
        DrawCubeWires({x, c.y + h * 0.5f, z}, b.size.x + 0.004f, h + 0.004f, b.size.z + 0.004f, wire);

        if (b.id == GpuBlock::Vram) {
            // Addresses are spread over all chips, so every chip gets the same fill level
            const float len = b.size.z * 0.90f;
            const float near_z = z + len * 0.5f;
            const float exe_l = len * std::clamp(f.vram_exe, 0.0f, 1.0f);
            const float rest_l = len * std::clamp(f.vram_card - f.vram_exe, 0.0f, 1.0f - std::min(1.0f, f.vram_exe));
            const float top = c.y + h + 0.01f;
            if (gpu_spec_.slow_vram_mb > 0 && b.index == gpu_spec_.mem_channels() - 1) { // GTX 970: the slow part, no level is known for it alone
                draw_block({x, top, z}, b.size.x * 0.82f, 0.03f, len, ColorAlpha(Color{112, 100, 62, 255}, a));
                continue;
            }
            if (exe_l > 0.002f) {
                draw_block({x, top, near_z - exe_l * 0.5f}, b.size.x * 0.82f, 0.03f, exe_l, ColorAlpha(kExeColor, a));
            }
            if (rest_l > 0.002f) {
                draw_block({x, top, near_z - exe_l - rest_l * 0.5f}, b.size.x * 0.82f, 0.03f, rest_l, ColorAlpha(kCardColor, a));
            }
        }
    }
}

void MotherboardScene::draw_gpu_sm() const {
    const float a = gpu_sm_open_;
    if (a < 0.02f) return;
    const Vector3 c = gpu_die_center();
    draw_block({c.x, c.y - 0.02f, c.z - 0.04f}, 2.56f, 0.04f, 2.66f, ColorAlpha(Color{28, 28, 27, 255}, a));
    for (const GpuBox& p : gpu_layout_.unit_plates) {
        draw_block({c.x + p.center.x, c.y + 0.01f, c.z + p.center.z}, p.size.x, p.size.y, p.size.z, ColorAlpha(Color{46, 45, 43, 255}, a));
    }

    for (const GpuBox& b : gpu_layout_.unit) {
        const bool hi = hovered_gpu_block_ == b.id || selected_gpu_block_ == b.id;
        const float x = c.x + b.center.x, z = c.z + b.center.z;
        const float h = (b.size.y + (hi ? 0.03f : 0.0f)) * a;
        const Color col = ColorAlpha(surface(b.id), a);
        const Color wire = hi ? WHITE : ColorAlpha(kFrame, a);
        // Units the hardware really has several of are drawn one by one
        const int cols = b.cols, rows = b.rows;
        const float w = b.size.x / static_cast<float>(cols), d = b.size.z / static_cast<float>(rows);
        for (int r = 0; r < rows; ++r) {
            for (int k = 0; k < cols; ++k) {
                const Vector3 p{x - b.size.x * 0.5f + (static_cast<float>(k) + 0.5f) * w, c.y + 0.02f + h * 0.5f,
                                z - b.size.z * 0.5f + (static_cast<float>(r) + 0.5f) * d};
                const float gap = cols > 1 ? 0.014f : 0.0f;
                draw_block(p, w - gap, h, d - (rows > 1 ? gap : 0.0f), col);
                if (cols == 1) DrawCubeWires(p, w + 0.004f, h + 0.004f, d + 0.004f, wire);
            }
        }
        if (cols > 1 && hi) DrawCubeWires({x, c.y + 0.02f + h * 0.5f, z}, b.size.x, h + 0.01f, b.size.z, WHITE);
    }
}

// Packets along a bent line, evenly paced over its whole length
void MotherboardScene::draw_flow_path(const std::vector<Vector3>& points, float phase, const JourneyChannel& ch,
                                      Color color, float radius) const {
    float total = 0.0f;
    for (size_t i = 1; i < points.size(); ++i) total += Vector3Distance(points[i - 1], points[i]);
    for (size_t i = 1; i < points.size(); ++i) {
        DrawLine3D(points[i - 1], points[i], ColorAlpha(color, Lerp(0.15f, 0.38f, std::min(1.0f, ch.packets))));
    }
    for (int k = 0; static_cast<float>(k) < ch.packets; ++k) {
        const FlowPacket packet = flow_packet(ch, phase, k);
        if (packet.scale <= 0.05f) continue;
        float left = total * packet.at;
        for (size_t i = 1; i < points.size(); ++i) {
            const float len = Vector3Distance(points[i - 1], points[i]);
            if (left <= len || i + 1 == points.size()) {
                draw_packet(Vector3Lerp(points[i - 1], points[i], len > 0.0f ? std::min(1.0f, left / len) : 0.0f), ch, color, radius * packet.scale,
                            Vector3Subtract(points[i], points[i - 1]), left);
                break;
            }
            left -= len;
        }
    }
}

// Unlit moving packets between the blocks
void MotherboardScene::draw_gpu_flows() const {
    const Vector3 c = gpu_die_center();
    const GpuFlows& f = gpu_flows_;
    const float y = c.y + 0.20f;
    auto at = [&](float x, float z) { return Vector3{c.x + x, y, c.z + z}; };

    const float a = gpu_die_open_;
    if (a > 0.5f) {
        const float r = 0.026f;
        const Color bus = ColorAlpha(Color{119, 213, 198, 255}, a);
        const Color work = ColorAlpha(Color{245, 170, 150, 255}, a);
        const Color mem = ColorAlpha(Color{128, 196, 232, 255}, a);
        const Color media = ColorAlpha(Color{120, 214, 184, 255}, a);
        draw_flow_packets(at(-0.45f, -2.05f), at(-0.45f, -1.42f), f.rx_phase, f.pcie_rx, bus, r);
        draw_flow_packets(at(0.45f, -1.42f), at(0.45f, -2.05f), f.tx_phase, f.pcie_tx, bus, r);
        const float l2_z = gpu_layout_.l2_z;
        for (const GpuCell& cell : gpu_layout_.clusters) {
            const Vector3 p = cell.center;
            const float raster_z = p.z + cell.outer * 0.36f;
            // Along the gaps between the blocks: the lower row is reached between two columns where
            // both rows line up, otherwise around the left edge
            if (cell.outer < 0.0f) {
                draw_flow_path({at(0.51f, -1.42f), at(0.51f, -1.05f), at(p.x, -1.05f), at(p.x, raster_z)}, f.work_phase, f.work, work, r);
            } else if (gpu_layout_.lower_gap) {
                draw_flow_path({at(0.51f, -1.05f), at(0.51f, 1.29f), at(p.x, 1.29f), at(p.x, raster_z)}, f.work_phase, f.work, work, r);
            } else {
                draw_flow_path({at(-1.53f, -1.05f), at(-1.53f, 1.29f), at(p.x, 1.29f), at(p.x, raster_z)}, f.work_phase, f.work, work, r);
            }
            draw_flow_packets(at(p.x, p.z - cell.outer * 0.36f), at(p.x, l2_z), f.work_phase, f.work, work, r);
        }
        const float mem_x = gpu_spec_.integrated() ? 1.67f : 2.08f;
        for (const auto& [side, z] : gpu_layout_.channels) {
            draw_flow_path({at(side * 1.45f, 0.10f), at(side * 1.55f, 0.10f), at(side * 1.55f, z), at(side * mem_x, z)},
                           f.memory_phase, f.memory, mem, r);
        }
        const GpuCell& m = gpu_layout_.media;
        const float half = m.width * 0.235f, video_z = m.center.z - m.outer * 0.29f;
        draw_flow_packets(at(m.center.x - half, video_z), at(m.center.x - half, l2_z), f.decode_phase, f.decode, media, r);
        draw_flow_packets(at(m.center.x + half, l2_z), at(m.center.x + half, video_z), f.encode_phase, f.encode, media, r);
        // Without a reading there is nothing to show
        if (f.copy.known()) draw_flow_packets(at(m.center.x, m.center.z + 0.29f), at(m.center.x, l2_z), f.copy_phase, f.copy, media, r);
    }

    if (gpu_sm_open_ > 0.5f) {
        const float r = 0.022f;
        const float s = gpu_sm_open_;
        const Color issue = ColorAlpha(Color{231, 178, 124, 255}, s);
        const Color data = ColorAlpha(Color{119, 213, 198, 255}, s);
        auto line = [&](const std::pair<Vector2, Vector2>& p, Color col) {
            draw_flow_packets(at(p.first.x, p.first.y), at(p.second.x, p.second.y), f.work_phase, f.work, col, r);
        };
        for (const auto& p : gpu_layout_.issue_paths) line(p, issue);
        for (const auto& p : gpu_layout_.data_paths) line(p, data);
    }
}

void MotherboardScene::draw_gpu_labels(const PillFn& pill) const {
    const Vector3 c = gpu_die_center();
    auto lit = [&](GpuBlock b) { return hovered_gpu_block_ == b || selected_gpu_block_ == b; };
    auto put = [&](GpuBlock b, float x, float z, const char* text) {
        pill({c.x + x, c.y + 0.16f, c.z + z}, text, block_color(b), lit(b));
    };

    if (selected_ == ComponentId::GpuSm) {
        if (gpu_sm_open_ < 0.72f) return;
        for (const GpuLabel& l : gpu_layout_.unit_labels) put(l.id, l.x, l.z, l.text.c_str());
        return;
    }
    if (gpu_die_open_ < 0.72f) return;
    const GpuSpec& s = gpu_spec_;
    const GpuTerms& t = gpu_terms(s);
    char text[48];
    put(GpuBlock::PcieHost, 0.0f, -1.42f, gpu_block_name(GpuBlock::PcieHost, s));
    if (s.has_amp) put(GpuBlock::Amp, -0.77f, -1.19f, "AMP");
    put(GpuBlock::GigaThread, s.has_amp ? 0.77f : 0.0f, -1.19f, t.dispatcher);
    const bool room = gpu_layout_.clusters.empty() || gpu_layout_.clusters.front().width > 0.48f;
    for (size_t g = 0; g < gpu_layout_.clusters.size(); ++g) {
        const GpuCell& cell = gpu_layout_.clusters[g];
        if (!room && g % 2 == 1) continue;
        std::snprintf(text, sizeof(text), "%s %zu", t.cluster_short, g + 1);
        put(GpuBlock::Raster, cell.center.x, cell.center.z + cell.outer * 0.40f, text);
    }
    const bool shared_cache = s.integrated() && s.vendor == GpuVendor::Intel; // Intel calls it L3 or L2, depending on the generation
    if (s.l2_kb <= 0) std::snprintf(text, sizeof(text), shared_cache ? "Ortak önbellek" : "L2");
    else std::snprintf(text, sizeof(text), "L2 %.4g MB", static_cast<float>(s.l2_kb) / 1024.0f);
    put(GpuBlock::L2, s.l3_mb > 0 ? -0.80f : 0.0f, gpu_layout_.l2_z, text);
    if (s.l3_mb > 0) {
        std::snprintf(text, sizeof(text), "Infinity Cache %d MB", s.l3_mb);
        put(GpuBlock::L3, 0.70f, 0.18f, text);
    }
    const GpuCell& m = gpu_layout_.media;
    const float half = m.width * 0.235f;
    const float video_z = m.center.z - (s.has_jpeg_ofa ? 0.29f : 0.145f);
    if (m.width < 0.95f && !s.has_jpeg_ofa) { // Narrow cell: the two names go below each other
        put(GpuBlock::Nvdec, m.center.x, video_z - 0.12f, t.decoder);
        put(GpuBlock::Nvenc, m.center.x, video_z + 0.12f, t.encoder);
    } else {
        put(GpuBlock::Nvdec, m.center.x - half, video_z, t.decoder);
        put(GpuBlock::Nvenc, m.center.x + half, video_z, t.encoder);
    }
    if (s.has_jpeg_ofa) {
        put(GpuBlock::Jpeg, m.center.x - half, m.center.z, "JPEG");
        put(GpuBlock::Ofa, m.center.x + half, m.center.z, "OFA");
    }
    put(GpuBlock::Copy, m.center.x, m.center.z + 0.29f, "Kopyalama");
    if (s.integrated()) {
        put(GpuBlock::MemController, -1.67f, -0.09f, "Sistem RAM'i");
    } else {
        if (gpu_has_vram_reading_) std::snprintf(text, sizeof(text), "VRAM %%%.0f", gpu_flows_.vram_card * 100.0f);
        else std::snprintf(text, sizeof(text), "VRAM");
        put(GpuBlock::Vram, -2.08f, -1.36f, text);
        if (s.slow_vram_mb > 0 && !gpu_layout_.channels.empty()) put(GpuBlock::Vram, 2.08f, gpu_layout_.channels.back().second, "0,5 GB yavaş");
    }
}

} // namespace mb
