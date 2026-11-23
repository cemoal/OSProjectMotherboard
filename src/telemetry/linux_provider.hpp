#pragma once

#include "core/telemetry.hpp"

#include <cstdint>
#include <random>
#include <vector>

namespace mb {

class LinuxTelemetryProvider final : public ITelemetryProvider {
public:
    LinuxTelemetryProvider();

    void poll(double dt_sec) override;
    const SystemSnapshot& snapshot() const override { return snapshot_; }
    void trigger_demo_spike(ComponentId target) override;

private:
    struct CoreTicks {
        uint64_t active = 0;
        uint64_t total = 0;
    };

    void detect_static_hardware();
    void read_proc_stat(double dt_sec);
    void read_cpu_freqs();
    void read_proc_meminfo();
    void read_proc_vmstat(double dt_sec);
    void read_proc_diskstats(double dt_sec);
    void read_hwmon_sensors();
    void rebuild_ram_blocks();
    void push_event(ComponentId source, EventSeverity severity, const std::string& msg);

    SystemSnapshot snapshot_;
    std::vector<CoreTicks> prev_core_ticks_;
    uint64_t prev_ctxt_ = 0;
    uint64_t prev_intr_ = 0;
    uint64_t prev_pgfault_ = 0;
    uint64_t prev_sectors_read_ = 0;
    uint64_t prev_sectors_written_ = 0;
    uint64_t prev_ios_completed_ = 0;
    bool first_poll_ = true;

    double elapsed_ = 0.0;
    double event_cooldown_ = 0.0;
    double demo_spike_timer_ = 0.0;
    ComponentId demo_spike_target_ = ComponentId::None;
    std::mt19937 rng_{1337};
};

} // namespace mb
