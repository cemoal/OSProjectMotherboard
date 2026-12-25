#pragma once

#include "core/telemetry.hpp"

#include <random>
#include <string>
#include <vector>

namespace mb {

struct MockProfile {
    const char* name;
    const char* description;
};

// Invented example machines. They exercise the drawing code, they are not measurements.
const std::vector<MockProfile>& mock_profiles();

class MockTelemetryProvider final : public ITelemetryProvider {
public:
    explicit MockTelemetryProvider(const std::string& profile = {});

    void poll(double dt_sec) override;
    const SystemSnapshot& snapshot() const override { return snapshot_; }
    void trigger_demo_spike(ComponentId target) override;
    void select_gpu(int index) override;

private:
    void push_event(ComponentId source, EventSeverity severity, const std::string& msg);
    void rebuild_ram_blocks();

    // Building blocks of the example machines
    void add_cores(int count, int threads_per_core, CoreClass kind, int l3, uint32_t l1i_kb, uint32_t l1d_kb,
                   uint32_t l2_kb, int l2_shared_by, int socket = 0);
    void add_slot(const char* label, const char* type, uint32_t size_mb, uint32_t speed_mt, const char* form);
    void add_gpu(const char* model, GpuVendor vendor, GpuKind kind, uint32_t vram_mb, const char* link);
    void add_drive(const char* model, DiskKind kind, const char* volumes, uint64_t gb, uint64_t used_gb, const char* link);
    void build(const std::string& profile);

    SystemSnapshot snapshot_;
    std::mt19937 rng_{42};
    double elapsed_ = 0.0;
    double event_cooldown_ = 0.0;

    // Spike timers for interactive demo
    double cpu_spike_ = 0.0;
    double ram_spike_ = 0.0;
    double gpu_spike_ = 0.0;
    double ssd_spike_ = 0.0;
};

} // namespace mb
