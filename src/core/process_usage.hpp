#pragma once

#include <cstdint>
#include <string>

namespace mb {

// A reading that may be unavailable. valid == false means "could not be read" and is
// never the same thing as a measured 0.
struct Metric {
    bool valid = false;
    float value = 0.0f;
};

// Share of time each kind of GPU engine worked for the exe, as Windows counts it.
struct GpuEngineUsage {
    Metric graphics;     // "3D"
    Metric compute;
    Metric copy;
    Metric encode;
    Metric decode;
    Metric jpeg;
    Metric optical_flow;

    // Windows engine type such as "3D", "Compute_0", "videodecode" or "3D#1"; nullptr if not shown
    Metric* find(std::string type) {
        for (char& c : type) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        auto starts = [&](const char* p) { return type.rfind(p, 0) == 0; };
        if (starts("3d")) return &graphics;
        if (starts("compute") || starts("cuda")) return &compute;
        if (starts("copy")) return &copy;
        if (starts("videoencode")) return &encode;
        if (starts("videodecode")) return &decode;
        if (starts("jpeg")) return &jpeg;
        if (starts("ofa")) return &optical_flow;
        return nullptr;
    }
    // The counters are readable, so an engine that is not listed did no work for this exe
    void mark_read() {
        for (Metric* m : {&graphics, &compute, &copy, &encode, &decode, &jpeg, &optical_flow}) m->valid = true;
    }
    // Several engines of one type: keep the busiest, like Task Manager
    void add(const std::string& type, float pct) {
        if (Metric* m = find(type)) m->value = m->value > pct ? m->value : pct;
    }
};

// Live resource usage of the selected executable.
struct ProcessUsage {
    std::string name;
    uint32_t pid = 0;
    int process_count = 0;      // Processes included in the totals below
    bool grouped = false;       // true = sum of every process with this exe name, false = one PID
    bool alive = false;
    bool readable = true;       // false = the process list could not be read, so alive says nothing
    bool simulated = false;     // --mock mode
    bool io_disk_only = false;  // true = block device bytes, false = all I/O (file + network + device)
    uint64_t sample_seq = 0;    // Restarts at 0 on a new selection, +1 per sample
    double sampled_at_sec = 0.0;
    Metric cpu_pct;             // 0..100, share of the whole machine
    Metric kernel_pct;          // The part of cpu_pct spent inside the operating system
    Metric ram_mb;              // Memory that belongs to the exe alone, so that its processes can be added up
    Metric working_set_mb;      // With what it shares; counted once per process
    Metric threads;
    Metric page_faults_per_sec;
    Metric hard_faults_per_sec; // The ones that waited for a disk
    Metric read_mb_s;
    Metric write_mb_s;
    Metric gpu_pct;             // Busiest GPU engine
    Metric vram_mb;             // Dedicated VRAM
    GpuEngineUsage gpu_engines; // The same measurement, split by engine type
};

} // namespace mb
