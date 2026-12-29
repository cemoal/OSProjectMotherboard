#pragma once

#if defined(_WIN32)

#include "core/telemetry.hpp"
#include "telemetry/gpu_detail.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace mb {

class WindowsTelemetryProvider final : public ITelemetryProvider {
public:
    WindowsTelemetryProvider();
    ~WindowsTelemetryProvider() override;

    void poll(double dt_sec) override;
    const SystemSnapshot& snapshot() const override { return snapshot_; }
    void trigger_demo_spike(ComponentId) override {} // Only an example system shows made-up load
    void select_gpu(int index) override;

private:
    struct CorePrevTimes {
        int64_t idle = 0;
        int64_t kernel = 0;
        int64_t user = 0;
        int64_t irq = 0;
        uint32_t interrupts = 0;
    };

    struct TrackedProcess {
        int64_t create_time = 0; // PID + creation time identifies a process; Windows reuses PIDs
        std::string name;
        uint64_t mb = 0;
    };

    void detect_static_hardware();
    void init_pdh();
    void poll_cpu_and_os(double dt_sec);
    void poll_memory(double dt_sec);
    void poll_processes();
    void poll_pdh();
    void update_gpus();
    void rebuild_ram_blocks();
    void push_event(ComponentId source, EventSeverity severity, const std::string& msg);

    SystemSnapshot snapshot_;
    NvmlSampler nvml_;
    std::unordered_map<std::string, WindowsGpuCounters> gpu_counters_; // By LUID
    bool gpu_chosen_ = false; // The user picked a GPU, so a late NVIDIA card must not take over
    std::vector<CorePrevTimes> prev_cores_;
    uint32_t prev_context_switches_ = 0;
    uint32_t prev_page_faults_ = 0;
    uint32_t prev_page_reads_ = 0;
    std::vector<uint8_t> process_buffer_;
    bool first_poll_ = true;
    std::unordered_map<uint32_t, TrackedProcess> tracked_processes_;
    bool process_baseline_ready_ = false;
    uint64_t next_launch_seq_ = 1;

    // Opaque PDH handles to avoid pulling Windows headers into header file
    void* pdh_query_ = nullptr;
    void* pdh_disk_read_ = nullptr; // Every counter below has one value per drive or adapter
    void* pdh_disk_write_ = nullptr;
    void* pdh_disk_iops_ = nullptr;
    void* pdh_disk_queue_ = nullptr;
    void* pdh_disk_idle_ = nullptr;
    void* pdh_cpu_speed_ = nullptr;     // Percent of the nominal clock, per thread
    void* pdh_cpu_nominal_ = nullptr;
    void* pdh_power_ = nullptr;
    void* pdh_gpu_engine_ = nullptr;
    void* pdh_gpu_dedicated_ = nullptr;
    void* pdh_gpu_shared_ = nullptr;
    static constexpr double kRateWindowSec = 1.0;
    double rate_accum_ = 0.0;

    double elapsed_ = 0.0;
    double event_cooldown_ = 0.0;
};

} // namespace mb

#endif
