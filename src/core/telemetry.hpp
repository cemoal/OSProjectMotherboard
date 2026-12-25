#pragma once

#include "core/types.hpp"

#include <memory>
#include <string>

namespace mb {

class ITelemetryProvider {
public:
    virtual ~ITelemetryProvider() = default;

    // Called periodically (e.g. 4-10 Hz) to refresh hardware & OS telemetry
    virtual void poll(double dt_sec) = 0;

    // Latest immutable snapshot for rendering & HUD
    virtual const SystemSnapshot& snapshot() const = 0;

    // Optional synthetic stress trigger for testing/demos
    virtual void trigger_demo_spike(ComponentId target) = 0;

    // Shows another entry of snapshot().gpus from now on
    virtual void select_gpu(int index) = 0;
};

std::unique_ptr<ITelemetryProvider> create_telemetry_provider(bool force_mock, const std::string& mock_profile = {});

} // namespace mb
