// Two exes side by side on the board: which parts each of them used. The parts and values are measured,
// the lines between the parts are schematic.
#include "scene/motherboard_scene.hpp"

#include "raymath.h"

#include <algorithm>
#include <cmath>

namespace mb {

namespace {

Color exe_color(size_t i, float alpha = 1.0f) {
    const auto& c = kExeColors[i];
    return ColorAlpha(Color{c[0], c[1], c[2], 255}, alpha);
}

void draw_frame(Vector3 center, Vector3 size, Color color) { // Two boxes, because one line is hard to see
    DrawCubeWires(center, size.x, size.y, size.z, color);
    DrawCubeWires(center, size.x + 0.025f, size.y + 0.025f, size.z + 0.025f, color);
}

void draw_dashes(const std::vector<Vector3>& way, Color color) {
    constexpr float kDash = 0.10f;
    for (size_t i = 1; i < way.size(); ++i) {
        const float len = Vector3Distance(way[i - 1], way[i]);
        for (float at = 0.0f; at < len; at += 2.0f * kDash) {
            DrawCylinderEx(Vector3Lerp(way[i - 1], way[i], at / len), Vector3Lerp(way[i - 1], way[i], std::min(1.0f, (at + kDash) / len)),
                           0.022f, 0.022f, 6, color);
        }
    }
}

void draw_cross(Vector3 at, Color color) {
    constexpr float r = 0.20f;
    DrawCylinderEx({at.x - r, at.y, at.z - r}, {at.x + r, at.y, at.z + r}, 0.026f, 0.026f, 6, color);
    DrawCylinderEx({at.x - r, at.y, at.z + r}, {at.x + r, at.y, at.z - r}, 0.026f, 0.026f, 6, color);
}

} // namespace

void MotherboardScene::set_comparison(const ExeComparison* c) {
    if (c && !comparing_) compared_ = {}; // A new pair starts with resting packets
    comparing_ = c != nullptr;
    if (c) comparison_ = *c;
}

void MotherboardScene::update_comparison(float dt, float flow_dt, const SystemSnapshot& snap) {
    comparison_alpha_ = Lerp(comparison_alpha_, comparing_ && selected_ == ComponentId::Motherboard ? 1.0f : 0.0f, 1.0f - std::exp(-7.0f * dt));
    if (!comparing_) return;
    for (size_t i = 0; i < compared_.size(); ++i) {
        ComparedFlow& f = compared_[i];
        const ProcessUsage& u = comparison_.exe(i).usage;
        const JourneyDrive before = f.drive;
        f.drive = make_journey_drive(u, u.pid, u.name, snap);
        ease_channel(f.drive.cpu, before.cpu, dt);
        ease_channel(f.drive.gpu, before.gpu, dt);
        ease_channel(f.drive.disk, before.disk, dt);
        f.cpu_phase = std::fmod(f.cpu_phase + flow_dt * f.drive.cpu.speed, 1.0f);
        f.gpu_phase = std::fmod(f.gpu_phase + flow_dt * f.drive.gpu.speed, 1.0f);
        f.disk_phase = std::fmod(f.disk_phase + flow_dt * f.drive.disk.speed, 1.0f);
    }
}

void MotherboardScene::draw_compared_way(size_t exe, const std::vector<Vector3>& way, VisitState state, const JourneyChannel& ch,
                                         float phase) const {
    const Color color = exe_color(exe, comparison_alpha_);
    switch (state) {
        case VisitState::NotVisited: // Dashed line that ends in a cross in front of the part
            draw_dashes(way, ColorAlpha(color, 0.80f * comparison_alpha_));
            draw_cross(way.back(), color);
            break;
        case VisitState::Unreadable: // Same hollow grey packets as everywhere else for "not measured"
            draw_flow_path(way, phase, ch, ColorAlpha(kUnmeasuredColor, comparison_alpha_), 0.06f);
            break;
        case VisitState::Pending:
            draw_dashes(way, ColorAlpha(kUnmeasuredColor, 0.45f * comparison_alpha_));
            break;
        default:
            for (size_t i = 1; i < way.size(); ++i) DrawCylinderEx(way[i - 1], way[i], 0.022f, 0.022f, 6, ColorAlpha(color, 0.75f * comparison_alpha_));
            if (ch.known()) draw_flow_path(way, phase, ch, color, 0.075f); // An exe that closed has no traffic
            break;
    }
}

void MotherboardScene::draw_comparison(const SystemSnapshot& snap) const {
    if (!comparing_ || comparison_alpha_ < 0.03f) return;
    const bool lying = !dimm_places_.empty() && dimm_places_.back().flat && stick_aside(dimm_places_.size() - 1) < 0.5f;
    const float last_stick = last_dimm_x(kJourneySocket) + (lying ? 1.0f : 0.0f);
    const bool soldered = !snap.ram.slots.empty() && (snap.ram.slots.front().soldered || lying);
    const DriveSpot* spot = drive_spot(system_drive_);

    for (size_t i = 0; i < compared_.size(); ++i) {
        const ExeComparison::Exe& exe = comparison_.exe(i);
        const ComparedFlow& f = compared_[i];
        const Color color = exe_color(i, comparison_alpha_);
        const float side = i == 0 ? -1.0f : 1.0f;        // The first exe keeps to the left lane, the second to the right
        const float grow = 0.12f * static_cast<float>(i); // Frames of both stay visible around one part
        const VisitState cpu = exe.part(BoardPart::Cpu).state, ram = exe.part(BoardPart::Ram).state;

        // Memory traffic of one exe is not measured: the line says it holds RAM, the pace follows its CPU load
        const float z = -1.60f + 0.42f * side;
        draw_compared_way(i, {{-0.22f, 0.32f, z}, {1.40f, 0.32f, z}}, ram, f.drive.cpu, f.cpu_phase);
        if (cpu == VisitState::Visited || cpu == VisitState::Idle) draw_frame({-1.6f, 0.44f, -1.6f}, {2.92f + grow, 0.66f + grow, 2.92f + grow}, color);
        if (ram == VisitState::Visited) {
            draw_frame({(1.55f + last_stick) * 0.5f, soldered ? 0.20f : 0.78f, -1.6f},
                       {last_stick - 1.55f + 0.42f + grow, (soldered ? 0.26f : 1.30f) + grow, 4.30f + grow}, color);
        }

        if (snap.gpu.exists()) {
            const VisitState gpu = exe.gpu_visit().state;
            const float x = 0.95f + 0.35f * side;
            const bool flat = snap.form == BoardForm::Laptop; // Soldered to the board instead of a card
            const float top = flat ? 0.62f : 1.36f;
            if (snap.gpu.integrated()) { // Stays above the processor lid
                draw_compared_way(i, {{x - 2.55f, 0.84f, -1.55f}, {x - 2.55f, 0.84f, -0.60f}}, gpu, f.drive.gpu, f.gpu_phase);
            } else { // Above the drive in between and on top of the card, where the card does not hide the end
                draw_compared_way(i, {{-0.45f + 0.20f * side, 0.55f, -0.20f}, {flat ? x - 1.0f : x, top, 0.90f}, {flat ? x - 1.0f : x, top, 1.95f + shown_card_offset().z}}, gpu, f.drive.gpu, f.gpu_phase);
                if (gpu == VisitState::Visited) {
                    draw_frame({-1.2f, flat ? 0.24f : 0.70f, 2.4f + shown_card_offset().z}, {(flat ? 4.40f : 6.62f) + grow, (flat ? 0.34f : 1.10f) + grow, 1.98f + grow}, color);
                }
            }
        }

        if (!snap.ssd.drives.empty() && spot) {
            const PartVisit& io = exe.part(BoardPart::Io);
            std::vector<Vector3> way = disk_route();
            std::reverse(way.begin(), way.end()); // A cross belongs at the drive, not at the processor
            for (Vector3& p : way) p = {p.x + 0.13f * side, std::max(p.y, 0.80f), p.z};
            draw_compared_way(i, way, io.state, f.drive.disk, f.disk_phase);
            // Only a real disk reading may mark the drive; other I/O counts include network and devices
            if (io.state == VisitState::Visited && exe.usage.io_disk_only) {
                if (spot->m2) draw_frame({spot->pos.x, spot->pos.y + 0.14f, spot->pos.z}, {3.45f + grow, 0.34f + grow, 0.96f + grow}, color);
                else draw_frame({spot->pos.x, spot->pos.y + 0.2f, spot->pos.z}, {2.45f + grow, 0.52f + grow, 1.30f + grow}, color);
            }
        }
    }
}

// Goes below the label of the part it belongs to
std::vector<MotherboardScene::ComparedLabel> MotherboardScene::comparison_labels(ComponentId part) const {
    std::vector<ComparedLabel> out;
    for (size_t i = 0; comparing_ && i < 2; ++i) {
        const ExeComparison::Exe& exe = comparison_.exe(i);
        const bool disk_only = exe.usage.io_disk_only;
        std::string text;
        if (exe.closed()) {
            text = "kapandı";
        } else if (comparison_.interrupted()) { // Its last values are old
            text = "karşılaştırma durdu";
        } else if (part == ComponentId::Gpu) {
            const PartVisit gpu = exe.gpu_visit();
            text = gpu.state != VisitState::Visited ? visit_note(BoardPart::Gpu, gpu, disk_only)
                 : visit_value(BoardPart::Gpu, exe.part(BoardPart::Gpu)) + ", " + visit_value(BoardPart::Vram, exe.part(BoardPart::Vram));
        } else {
            const BoardPart p = part == ComponentId::Cpu ? BoardPart::Cpu : part == ComponentId::Ram ? BoardPart::Ram : BoardPart::Io;
            const PartVisit& v = exe.part(p);
            text = v.state != VisitState::Visited ? visit_note(p, v, disk_only) : visit_value(p, v);
            if (p == BoardPart::Io && !disk_only && v.state != VisitState::NotVisited) text = "G/Ç " + text;
        }
        out.push_back({exe_label(comparison_, i) + "  " + text, exe_color(i)});
    }
    return out;
}

} // namespace mb
