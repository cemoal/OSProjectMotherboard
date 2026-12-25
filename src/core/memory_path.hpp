#pragma once

#include "core/process_usage.hpp"
#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <string>

namespace mb {

// The von Neumann bottleneck: instructions and data come from one memory over one path, so the
// core waits for that path. This is a teaching model. It measures nothing: which cache level
// answers a request follows a fixed example pattern.

enum class MemLevel : uint8_t { L1 = 0, L2, L3, Ram };

// Published load-to-use latencies, used as the example:
//   L1d 4, L2 14, L3 about 50 cycles: AMD Zen 4 (en.wikichip.org/wiki/zen_4,
//   chipsandcheese.com/p/amds-zen-4-part-2-memory-subsystem-and-conclusion)
//   RAM a little over 70 ns: Ryzen 9 9950X with DDR5-6000 (chipsandcheese.com/p/amds-ryzen-9950x-zen-5-on-desktop)
inline constexpr float kL1Cycles = 4.0f;
inline constexpr float kL2Cycles = 14.0f;
inline constexpr float kL3Cycles = 50.0f;
inline constexpr float kRamNs = 70.0f;
inline constexpr float kFallbackGhz = 4.0f; // Only when the system does not report a clock

struct MemLatency {
    float ghz = kFallbackGhz;
    bool clock_known = false;
    bool has_l3 = true; // false = none, or the system does not report one

    float cycles(MemLevel level) const {
        switch (level) {
            case MemLevel::L1: return kL1Cycles;
            case MemLevel::L2: return kL2Cycles;
            case MemLevel::L3: return kL3Cycles;
            default:           return kRamNs * ghz; // ns x GHz = cycles
        }
    }
};

inline MemLatency mem_latency(const CpuState& cpu) {
    MemLatency l;
    if (cpu.max_clock_mhz > 0) {
        l.ghz = static_cast<float>(cpu.max_clock_mhz) / 1000.0f;
        l.clock_known = true;
    }
    l.has_l3 = cpu.l3_cache_kb > 0;
    return l;
}

// One step of the example program needs one instruction and one piece of data
struct MemStep {
    MemLevel instruction;
    MemLevel data;
};

inline constexpr std::array<MemStep, 8> kMemSteps{{
    {MemLevel::L1, MemLevel::L1},
    {MemLevel::L1, MemLevel::L2},
    {MemLevel::L1, MemLevel::Ram},
    {MemLevel::L1, MemLevel::L1},
    {MemLevel::L2, MemLevel::L1},
    {MemLevel::L1, MemLevel::L3},
    {MemLevel::L1, MemLevel::L1},
    {MemLevel::L1, MemLevel::L1},
}};

inline MemStep mem_step(int index, bool caches, bool has_l3) {
    if (!caches) return {MemLevel::Ram, MemLevel::Ram};
    MemStep s = kMemSteps[static_cast<size_t>(index) % kMemSteps.size()];
    if (!has_l3 && s.instruction == MemLevel::L3) s.instruction = MemLevel::Ram;
    if (!has_l3 && s.data == MemLevel::L3) s.data = MemLevel::Ram;
    return s;
}

// Average wait per step. The path carries one request at a time: two RAM requests add up,
// while the separate L1i and L1d answer side by side.
inline float mem_average_wait(const MemLatency& l, bool caches) {
    float sum = 0.0f;
    for (int i = 0; i < static_cast<int>(kMemSteps.size()); ++i) {
        const MemStep s = mem_step(i, caches, l.has_l3);
        const float a = l.cycles(s.instruction), b = l.cycles(s.data);
        sum += s.instruction == MemLevel::Ram && s.data == MemLevel::Ram ? a + b : std::max(a, b);
    }
    return sum / static_cast<float>(kMemSteps.size());
}

// Animation of the model. Times are chosen to be watchable, not to scale.
struct MemRequest {
    enum class Phase : uint8_t { Search, Queue, Bus, Ram, BusBack, Return, Done };
    MemLevel level = MemLevel::L1;
    Phase phase = Phase::Search;
    float t = 0.0f; // 0..1 within the phase

    bool on_path() const { return phase == Phase::Bus || phase == Phase::Ram || phase == Phase::BusBack; }
    bool returning() const { return phase == Phase::BusBack || phase == Phase::Return; }
};

struct MemoryPathSim {
    bool caches = true;
    bool playing = true;
    bool has_l3 = true;
    int step = 0;
    float compute = 0.0f; // Seconds left in which the core works
    MemRequest instruction;
    MemRequest data;

    void restart() {
        step = 0;
        begin_step();
    }
    void set_caches(bool on) {
        caches = on;
        restart();
    }
    bool waiting() const { return compute <= 0.0f; }
    bool path_busy() const { return instruction.on_path() || data.on_path(); }

    void update(float dt) {
        if (!playing) return;
        dt = std::min(dt, 0.1f); // A stalled frame must not skip a whole phase
        if (compute > 0.0f) {
            compute -= dt;
            if (compute <= 0.0f) {
                compute = 0.0f;
                ++step;
                begin_step();
            }
            return;
        }
        advance(instruction, data, dt); // The instruction goes first when both want the path
        advance(data, instruction, dt);
        if (instruction.phase == MemRequest::Phase::Done && data.phase == MemRequest::Phase::Done) compute = kComputeSec;
    }

private:
    static constexpr float kComputeSec = 0.45f;

    void begin_step() {
        const MemStep s = mem_step(step, caches, has_l3);
        compute = 0.0f;
        instruction = {s.instruction, MemRequest::Phase::Search, 0.0f};
        data = {s.data, MemRequest::Phase::Search, 0.0f};
    }

    static float inside_seconds(MemLevel level) {
        switch (level) {
            case MemLevel::L1: return 0.22f;
            case MemLevel::L2: return 0.45f;
            case MemLevel::L3: return 0.70f;
            default:           return 0.85f;
        }
    }

    static void advance(MemRequest& r, const MemRequest& other, float dt) {
        using P = MemRequest::Phase;
        if (r.phase == P::Done) return;
        if (r.phase == P::Queue) {
            if (!other.on_path()) r = {r.level, P::Bus, 0.0f};
            return;
        }
        const float seconds = r.phase == P::Bus || r.phase == P::BusBack ? 1.0f
                            : r.phase == P::Ram ? 0.8f : inside_seconds(r.level);
        r.t += dt / seconds;
        if (r.t < 1.0f) return;
        r.t = 0.0f;
        switch (r.phase) {
            case P::Search:  r.phase = r.level == MemLevel::Ram ? P::Queue : P::Return; break;
            case P::Bus:     r.phase = P::Ram; break;
            case P::Ram:     r.phase = P::BusBack; break;
            case P::BusBack: r.phase = P::Return; break;
            default:         r.phase = P::Done; break;
        }
    }
};

// What the readings of the selected exe allow to say about this bottleneck. Never a verdict:
// the time a core spends waiting for RAM is not among the values this program reads.
inline std::string memory_path_reading(const ProcessUsage& u, const SystemSnapshot& snap) {
    if (u.name.empty()) return "Yukarıdan bir exe seçersen ölçülen değerlerinin ne anlattığı burada yazar.";
    if (u.sample_seq > 0 && !u.alive) return "Bu exe şu an çalışmıyor.";
    if (u.sample_seq < 2) return "Ölçülüyor.";
    if (!u.cpu_pct.valid) return "Bu exe'nin işlemci kullanımı okunamadı, yorum yapılamıyor.";

    char buf[256];
    const float threads = u.cpu_pct.value / 100.0f * static_cast<float>(std::max<size_t>(1, snap.cpu.cores.size()));
    std::string out;
    if (threads < 0.05f) {
        out = "Şu an neredeyse hiç işlemci kullanmıyor. Bellek yolunun onu şu an yavaşlattığına dair bir işaret yok.";
    } else {
        std::snprintf(buf, sizeof(buf), "Yaklaşık %.1f iş parçacığını dolduracak kadar işlemci süresi kullanıyor. ", threads);
        out = buf;
        out += "Bu sürenin bir kısmı RAM beklemesi olabilir: işletim sistemi, veri bekleyen çekirdeği de meşgul sayar.";
    }
    if (u.gpu_pct.valid && u.gpu_pct.value >= 50.0f) {
        std::snprintf(buf, sizeof(buf), " GPU kullanımı %%%.0f, sınır orada da olabilir.", u.gpu_pct.value);
        out += buf;
    }
    if (u.read_mb_s.valid && u.write_mb_s.valid && u.read_mb_s.value + u.write_mb_s.value >= 50.0f) {
        std::snprintf(buf, sizeof(buf), " Saniyede %.0f MB okuyup yazıyor, %s da beklenebilir.",
                      u.read_mb_s.value + u.write_mb_s.value, u.io_disk_only ? "disk" : "disk veya ağ");
        out += buf;
    }
    return out;
}

} // namespace mb
