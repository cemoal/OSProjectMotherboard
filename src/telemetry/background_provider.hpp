#pragma once

#include "core/telemetry.hpp"
#include "telemetry/self_cost.hpp"

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace mb {

// Runs another provider on its own thread, so a slow answer of the system never holds up the picture.
// The reading thread hands over finished copies; the picture takes the newest one in poll().
class BackgroundProvider final : public ITelemetryProvider {
public:
    explicit BackgroundProvider(std::unique_ptr<ITelemetryProvider> inner, double interval_sec = 0.25);
    ~BackgroundProvider() override;
    BackgroundProvider(const BackgroundProvider&) = delete;
    BackgroundProvider& operator=(const BackgroundProvider&) = delete;

    void poll(double dt_sec) override; // Never waits for a reading
    const SystemSnapshot& snapshot() const override { return shown_; } // Same place always, new content only in poll()
    void trigger_demo_spike(ComponentId target) override;
    void select_gpu(int index) override;

private:
    void run();
    void publish(); // By the reading thread only

    std::unique_ptr<ITelemetryProvider> inner_; // Belongs to the reading thread once it runs
    const double interval_;
    SelfCostMeter meter_;
    SelfCost cost_;
    SystemSnapshot shown_;

    std::mutex mutex_;
    std::condition_variable wake_;
    std::unique_ptr<SystemSnapshot> latest_; // Newest one that poll() has not taken yet
    std::vector<std::function<void(ITelemetryProvider&)>> requests_;
    bool stop_ = false;
    std::thread thread_;
};

} // namespace mb
