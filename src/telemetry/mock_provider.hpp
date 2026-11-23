#pragma once

#include "core/telemetry.hpp"

#include <random>

namespace mb {

class MockTelemetryProvider final : public ITelemetryProvider {
public:
    MockTelemetryProvider();

    void poll(double dt_sec) override;
    const SystemSnapshot& snapshot() const override { return snapshot_; }
    void trigger_demo_spike(ComponentId target) override;

private:
    void push_event(ComponentId source, EventSeverity severity, const std::string& msg);
    void rebuild_ram_blocks();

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
