#pragma once

#include "core/process_usage.hpp"
#include "core/types.hpp"

#include <algorithm>
#include <cmath>

namespace mb {

// Where a value shown in the .exe journey comes from. Every journey label carries one of these tags.
enum class ValueSource : uint8_t {
    Missing = 0, // The provider could not read it; the animation falls back to a fixed symbolic pace
    Pending,     // Exe selected, first rate sample not ready yet
    Measured,    // Read from the OS for this exe
    Simulated,   // Produced by --mock
    Estimated,   // Guessed (e.g. workload profile from the exe name)
    Symbolic     // Illustration only (RAM block positions, MMU addresses, in-core route)
};

inline const char* value_source_tag(ValueSource s) {
    switch (s) {
        case ValueSource::Pending:   return "ölçülüyor";
        case ValueSource::Measured:  return "ölçüldü";
        case ValueSource::Simulated: return "simülasyon";
        case ValueSource::Estimated: return "tahmini";
        case ValueSource::Symbolic:  return "sembolik";
        default:                     return "ölçüm yok";
    }
}

struct JourneyChannel {
    ValueSource source = ValueSource::Missing;
    float value = 0.0f;
    float activity = 0.0f;  // 0..1, drives packet speed/count and stage pace
    float speed = 0.0f;     // Eased packet cycles per second and packet count, see ease_channel()
    float packets = 0.0f;
    bool approximate = false; // Value is measured, but attributing it to this hardware is a guess

    bool known() const { return source == ValueSource::Measured || source == ValueSource::Simulated; }
    bool paced() const { return known() || source == ValueSource::Estimated; } // The activity sets the pace
    bool idle() const { return paced() && activity <= 0.0f; }
};

// Animation inputs derived from one ProcessUsage sample. Holds no measurement of its own.
struct JourneyDrive {
    JourneyChannel disk; // MB/s, read + write (approximate when the OS count includes network/device I/O)
    JourneyChannel ram;  // MB, resident set
    JourneyChannel cpu;  // % of the whole machine
    JourneyChannel gpu;  // %
    JourneyChannel vram; // MB
    float disk_read = 0.0f;
    float disk_write = 0.0f;
    float busy_cores = 0.0f; // cpu % expressed as fully used logical threads
    bool exited = false;
    bool grouped = false; // Values are the sum of all processes with this name
    int process_count = 0;

    const JourneyChannel& for_stage(LifecycleStage s) const {
        switch (s) {
            case LifecycleStage::DiskRead:   return disk;
            case LifecycleStage::RamAlloc:   return ram;
            case LifecycleStage::GpuPresent: return gpu;
            default:                         return cpu;
        }
    }
};

inline constexpr float kSymbolicStageSec = 4.4f; // No measurement: fixed pace, labelled as such
inline constexpr float kIdleStageSec = 3.4f;     // Measured zero: no traffic to watch, but time to see the stop
inline constexpr float kSlowStageSec = 6.5f;
inline constexpr float kFastStageSec = 3.0f;    // Any faster and neither the eye nor the camera can follow

inline float journey_stage_seconds(const JourneyChannel& ch) {
    if (!ch.known()) return kSymbolicStageSec;
    if (ch.idle()) return kIdleStageSec;
    return kSlowStageSec + (kFastStageSec - kSlowStageSec) * std::clamp(ch.activity, 0.0f, 1.0f);
}

// Packet cycles per second. A measured zero stops the flow.
inline float journey_flow_speed(const JourneyChannel& ch) {
    if (!ch.paced()) return 0.35f;
    return ch.idle() ? 0.0f : 0.25f + 2.0f * ch.activity;
}

inline int journey_packet_count(const JourneyChannel& ch) {
    if (!ch.paced()) return 2;
    return ch.idle() ? 0 : 1 + static_cast<int>(std::lround(5.0f * ch.activity));
}

// Takes over from the previous frame's channel, so a new sample never makes packets jump
inline void ease_channel(JourneyChannel& now, const JourneyChannel& before, float dt) {
    if (now.paced() && before.paced() && !now.idle() && !before.idle()) {
        now.activity = before.activity + (now.activity - before.activity) * (1.0f - std::exp(-5.0f * dt));
    }
    const float k = 1.0f - std::exp(-3.0f * dt);
    now.speed = before.speed + (journey_flow_speed(now) - before.speed) * k;
    const float count = static_cast<float>(journey_packet_count(now));
    now.packets = before.packets + (count - before.packets) * k;
    if (std::abs(now.packets - count) < 0.01f) now.packets = count;
}

struct FlowPacket {
    float at = 0.0f;    // 0..1 along the way
    float scale = 0.0f; // Grows in and shrinks out at both ends of the way, and when the count changes
};

inline FlowPacket flow_packet(const JourneyChannel& ch, float phase, int i) {
    const float index = static_cast<float>(i);
    FlowPacket p;
    p.at = std::fmod(phase + index / std::max(1.0f, ch.packets), 1.0f);
    p.scale = std::clamp(ch.packets - index, 0.0f, 1.0f) * std::clamp(std::min(p.at, 1.0f - p.at) / 0.06f, 0.0f, 1.0f);
    return p;
}

// Maps one usage sample to animation inputs. A sample of another exe counts as "not measured".
inline JourneyDrive make_journey_drive(const ProcessUsage& u, uint32_t traced_pid, const std::string& traced_name,
                                       const SystemSnapshot& snap) {
    JourneyDrive d;
    const bool same_pid = traced_pid != 0 && u.pid == traced_pid;
    const bool same_group = u.grouped && !u.name.empty() &&
                            normalize_exe_base(u.name) == normalize_exe_base(traced_name);
    if (!same_pid && !same_group) return d;
    if (u.sample_seq == 0) {
        for (JourneyChannel* ch : {&d.disk, &d.ram, &d.cpu, &d.gpu, &d.vram}) ch->source = ValueSource::Pending;
        return d;
    }
    if (!u.alive) {
        d.exited = true;
        return d;
    }
    d.grouped = u.grouped;
    d.process_count = u.process_count;

    const ValueSource src = u.simulated ? ValueSource::Simulated : ValueSource::Measured;
    const ValueSource unread = u.sample_seq < 2 ? ValueSource::Pending : ValueSource::Missing; // Rates need two samples
    auto set = [src, unread](JourneyChannel& ch, bool valid, float value, float idle_below, float activity) {
        if (!valid) {
            ch.source = unread;
            return;
        }
        ch.source = src;
        ch.value = value;
        ch.activity = value < idle_below ? 0.0f : std::clamp(activity, 0.02f, 1.0f);
    };

    d.disk_read = u.read_mb_s.valid ? u.read_mb_s.value : 0.0f;
    d.disk_write = u.write_mb_s.valid ? u.write_mb_s.value : 0.0f;
    const float mbs = d.disk_read + d.disk_write;
    // Log scale: 1 MB/s is visible, 3 GB/s saturates
    set(d.disk, u.read_mb_s.valid && u.write_mb_s.valid, mbs, 0.01f, std::log1p(mbs) / std::log1p(3000.0f));
    d.disk.approximate = !u.io_disk_only;

    const float total_ram = static_cast<float>(std::max<uint64_t>(1, snap.ram.total_mb));
    set(d.ram, u.ram_mb.valid, u.ram_mb.value, 0.01f, std::sqrt(std::max(0.0f, u.ram_mb.value) / total_ram));

    // Square root keeps one busy thread on a many-core machine visible
    set(d.cpu, u.cpu_pct.valid, u.cpu_pct.value, 0.01f, std::sqrt(std::max(0.0f, u.cpu_pct.value) / 100.0f));
    if (d.cpu.known()) {
        d.busy_cores = d.cpu.value / 100.0f * static_cast<float>(std::max<size_t>(1, snap.cpu.cores.size()));
    }

    set(d.gpu, u.gpu_pct.valid, u.gpu_pct.value, 0.05f, std::sqrt(std::max(0.0f, u.gpu_pct.value) / 100.0f));
    const float total_vram = static_cast<float>(std::max<uint32_t>(1, snap.gpu.vram_total_mb));
    set(d.vram, u.vram_mb.valid, u.vram_mb.value, 0.5f, u.vram_mb.value / total_vram);
    return d;
}

} // namespace mb
