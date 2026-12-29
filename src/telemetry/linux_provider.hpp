#pragma once

#include "core/telemetry.hpp"
#include "telemetry/gpu_detail.hpp"
#include "telemetry/linux_hardware.hpp"
#include "telemetry/linux_sensors.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace mb {

class LinuxTelemetryProvider final : public ITelemetryProvider {
public:
    LinuxTelemetryProvider();
    ~LinuxTelemetryProvider() override;

    void poll(double dt_sec) override;
    const SystemSnapshot& snapshot() const override { return snapshot_; }
    void trigger_demo_spike(ComponentId) override {} // Only an example system shows made-up load
    void select_gpu(int index) override;

private:
    struct CoreTicks {
        uint64_t user = 0;
        uint64_t kernel = 0;
        uint64_t irq = 0;
        uint64_t iowait = 0;
        uint64_t active = 0;
        uint64_t total = 0;
    };

    struct HostHardwareInfo {
        bool ready = false;
        std::string board_name;
        std::string bios_version;
        std::string audio_chip, lan_chip, wlan_chip;
        std::string cpu_model;
        std::string cpu_socket;
        uint32_t cpu_phys_cores = 0;
        uint32_t cpu_logical_threads = 0;
        std::vector<uint32_t> cpu_socket_threads; // Threads of every processor
        uint32_t cpu_max_mhz = 0;
        uint32_t cpu_l2_kb = 0;
        uint32_t cpu_l3_kb = 0;
        BoardForm form = BoardForm::Unknown;
        std::vector<GpuState> gpus; // key = adapter LUID as the counters write it
        int slot_count = 0;         // What the board reports, 0 = nothing
        uint64_t host_total_ram_mb = 0;
        std::vector<RamSlotInfo> dimm_slots;
        std::vector<SsdDriveInfo> drives;
    };

    struct LiveHostPerf {
        bool valid = false;
        float host_cpu_total = 0.0f;
        struct CorePerf {
            float usage_pct = 0.0f;
            float privileged_pct = 0.0f; // Kernel, including interrupts
            float irq_pct = 0.0f;
            Metric mhz;
        };
        std::vector<CorePerf> host_cores;
        uint64_t host_ram_available_mb = 0;
        uint64_t host_ram_standby_mb = 0;
        uint64_t host_ram_kernel_mb = 0;
        uint64_t host_page_faults = 0;
        Metric hard_faults, package_watts;
        uint64_t context_switches = 0; // Per second, as the next one
        uint64_t interrupts = 0;
        int ready_threads = 0;
        float total_read_mb_s = 0.0f;
        float total_write_mb_s = 0.0f;
        float max_active_pct = 0.0f; // Busiest disk
        uint32_t total_queue_depth = 0;
        uint32_t total_iops = 0;
        struct DiskPerf {
            int index = 0;
            float read_mb_s = 0.0f;
            float write_mb_s = 0.0f;
            float active_pct = 0.0f;
            uint32_t queue_depth = 0;
        };
        std::vector<DiskPerf> disks;
    };

    void detect_static_hardware();
    void read_proc_stat(double dt_sec);
    void read_cpu_freqs();
    void read_proc_meminfo();
    void read_proc_vmstat(double dt_sec);
    void read_linux_processes();
    void update_gpus();
    void infer_wsl_topology();
    void wsl_host_worker();
    void wsl_perf_worker();
    void read_perf_stream();
    void update_host_link();
    void wait_before_retry(double seconds) const;
    void wsl_gpu_worker();
    void wsl_process_worker();
    void publish_host_processes(const std::unordered_map<uint32_t, ProcessMemInfo>& before,
                                const std::unordered_map<uint32_t, ProcessMemInfo>& now, bool report_changes);
    void apply_wsl_host_data();
    void take_processes();
    void rebuild_ram_blocks();
    void push_event(ComponentId source, EventSeverity severity, const std::string& msg);

    SystemSnapshot snapshot_;
    std::vector<CoreTicks> prev_core_ticks_;
    uint64_t prev_ctxt_ = 0;
    uint64_t prev_intr_ = 0;
    uint64_t prev_pgfault_ = 0;
    uint64_t prev_pgmajfault_ = 0;
    static constexpr double kRateWindowSec = 1.0;
    double rate_accum_ = 0.0;
    bool first_poll_ = true;
    bool is_wsl_ = false;
    bool host_hw_applied_ = false;
    bool gpu_chosen_ = false; // The user picked a GPU, so a late NVIDIA card must not take over
    LinuxHardware hardware_;
    LinuxSensors sensors_;
    double fill_accum_ = 0.0;

    std::atomic<bool> stop_worker_{false};
    std::thread wsl_worker_;
    std::thread wsl_perf_thread_;
    std::thread wsl_process_thread_;
    std::thread wsl_gpu_thread_;
    std::atomic<bool> want_windows_gpu_{false}; // The shown GPU has no other source of live values
    std::mutex host_mutex_;
    HostHardwareInfo host_hw_;
    NvmlSampler nvml_;
    std::unordered_map<std::string, WindowsGpuCounters> windows_gpu_; // By LUID
    LiveHostPerf live_host_perf_;
    bool host_perf_seen_ = false;
    std::chrono::steady_clock::time_point host_perf_at_ = std::chrono::steady_clock::now(); // Last values, or the start
    std::vector<ProcessMemInfo> host_processes_; // Newest list, from Windows or from /proc
    std::unordered_map<uint32_t, ProcessMemInfo> native_processes_; // The scan before
    std::vector<std::string> pending_host_events_;
    std::vector<ProcessLaunchEvent> pending_host_launches_;
    uint64_t next_launch_seq_ = 1;

    double elapsed_ = 0.0;
    double event_cooldown_ = 0.0;
    double proc_scan_accum_ = 2.0;
};

} // namespace mb
