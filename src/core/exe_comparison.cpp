#include "core/exe_comparison.hpp"

#include "core/types.hpp"

#include <algorithm>
#include <cstdio>

namespace mb {

namespace {

bool always_used(BoardPart p) { return p == BoardPart::Cpu || p == BoardPart::Ram; }
bool is_rate(BoardPart p) { return p != BoardPart::Ram && p != BoardPart::Vram; }

Metric reading(const ProcessUsage& u, BoardPart p) {
    switch (p) {
        case BoardPart::Cpu:  return u.cpu_pct;
        case BoardPart::Ram:  return u.ram_mb;
        case BoardPart::Gpu:  return u.gpu_pct;
        case BoardPart::Vram: return u.vram_mb;
        default:              return {u.read_mb_s.valid && u.write_mb_s.valid, u.read_mb_s.value + u.write_mb_s.value};
    }
}

void add_reading(PartVisit& v, BoardPart part, const Metric& m, double dt) {
    if (dt <= 0.0 && is_rate(part)) return; // First sample: a rate would describe the time before the comparison
    v.now.valid = m.valid;
    v.now.value = m.value;
    const bool visited = v.state == VisitState::Visited;
    if (!m.valid) {
        v.zero_sec = 0.0; // The zero before the gap says nothing about the time after it
        if (!visited) v.state = VisitState::Unreadable;
        return;
    }
    v.covered_sec += dt;
    v.sum += static_cast<double>(m.value) * dt;
    v.average = v.covered_sec > 0.0 ? static_cast<float>(v.sum / v.covered_sec) : m.value;
    if (m.value > 0.0f) {
        v.state = VisitState::Visited;
        v.zero_sec = 0.0;
    } else if (!visited) {
        v.zero_sec += dt;
        v.state = v.zero_sec <= 0.0 ? VisitState::Pending : always_used(part) ? VisitState::Idle : VisitState::NotVisited;
    }
}

} // namespace

PartVisit ExeComparison::Exe::gpu_visit() const {
    const PartVisit& work = part(BoardPart::Gpu);
    const PartVisit& memory = part(BoardPart::Vram);
    PartVisit v = work;
    v.zero_sec = 0.0;
    auto either = [&](VisitState s) { return work.state == s || memory.state == s; };
    if (either(VisitState::Visited)) v.state = VisitState::Visited;
    else if (either(VisitState::Unreadable)) v.state = VisitState::Unreadable;
    else if (either(VisitState::Pending)) v.state = VisitState::Pending;
    else v.zero_sec = std::min(work.zero_sec, memory.zero_sec);
    return v;
}

void ExeComparison::add(const ProcessUsage& a, const ProcessUsage& b) {
    exes_[0].usage = a;
    exes_[1].usage = b;
    if (!a.alive || !b.alive) {
        interrupted_ = true;
        for (Exe& e : exes_) {
            for (PartVisit& v : e.parts) {
                if (v.state == VisitState::Pending) v.state = VisitState::Unreadable; // Nothing is being measured any more
            }
        }
        return;
    }
    if (interrupted_) *this = ExeComparison(a, b);

    const double dt = has_base_ ? std::max(0.0, a.sampled_at_sec - last_time_) : 0.0;
    has_base_ = true;
    last_time_ = a.sampled_at_sec;
    seconds_ += dt;
    for (Exe& e : exes_) {
        for (size_t i = 0; i < kBoardParts; ++i) {
            const BoardPart part = static_cast<BoardPart>(i);
            add_reading(e.parts[i], part, reading(e.usage, part), dt);
        }
    }
}

std::string span_text(double seconds) {
    const int s = static_cast<int>(std::max(0.0, seconds)); // Rounded down: never claim more than was measured
    if (s < 1) return "1 sn altı";
    return s < 60 ? std::to_string(s) + " sn" : std::to_string(s / 60) + " dk";
}

std::string part_value(BoardPart part, float value) {
    char buf[32];
    switch (part) {
        case BoardPart::Cpu:
        case BoardPart::Gpu:
            if (value > 0.0f && value < 0.1f) return "<%0.1"; // Never shown as zero
            std::snprintf(buf, sizeof(buf), value > 0.0f ? "%%%.1f" : "%%%.0f", value);
            break;
        case BoardPart::Ram:
        case BoardPart::Vram:
            if (value > 0.0f && value < 1.0f) return "<1 MB";
            std::snprintf(buf, sizeof(buf), "%.0f MB", value);
            break;
        default:
            if (value <= 0.0f) return "0 MB/s";
            if (value < 0.1f / 1024.0f) return "<0.1 KB/s";
            if (value < 0.1f) std::snprintf(buf, sizeof(buf), "%.1f KB/s", value * 1024.0f);
            else std::snprintf(buf, sizeof(buf), "%.1f MB/s", value);
            break;
    }
    return buf;
}

std::string visit_value(BoardPart part, const PartVisit& v) {
    if (v.now.valid) return part_value(part, v.now.value);
    return v.state == VisitState::Pending ? "..." : "yok";
}

std::string visit_note(BoardPart part, const PartVisit& v, bool disk_only) {
    const bool any_io = part == BoardPart::Io && !disk_only; // Files, network and devices together
    switch (v.state) {
        case VisitState::Visited:
            if (!is_rate(part)) return "Uğradı";
            return (any_io ? "Ort. " : "Uğradı, ort. ") + part_value(part, v.average);
        case VisitState::NotVisited: return (any_io ? "G/Ç yok, " : "Uğramadı, ") + span_text(v.zero_sec);
        case VisitState::Idle:       return "Boşta, " + span_text(v.zero_sec);
        case VisitState::Unreadable: return "Ölçülemedi";
        default:                     return "Ölçülüyor";
    }
}

std::string exe_label(const ExeComparison& c, size_t i) {
    const ProcessUsage& u = c.exe(i).usage;
    std::string name = u.name;
    if (name.size() > 20) {
        size_t end = 20;
        while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80) --end; // Whole UTF-8 letters only
        name = name.substr(0, end) + "...";
    }
    if (normalize_exe_base(u.name) == normalize_exe_base(c.exe(1 - i).usage.name)) name += " (" + std::to_string(u.pid) + ")";
    return name;
}

std::string gpu_summary(const ExeComparison& c) {
    const VisitState a = c.exe(0).gpu_visit().state, b = c.exe(1).gpu_visit().state;
    auto known = [](VisitState s) { return s == VisitState::Visited || s == VisitState::NotVisited; };
    if (!known(a) || !known(b)) return "";
    if (a == b) return a == VisitState::Visited ? "GPU'ya ikisi de uğradı." : "GPU'ya bu sürede ikisi de uğramadı.";
    return "GPU'ya bu sürede yalnızca " + exe_label(c, a == VisitState::Visited ? 0 : 1) + " uğradı.";
}

} // namespace mb
