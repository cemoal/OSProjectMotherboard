#pragma once

#include "core/exe_comparison.hpp"
#include "core/process_target.hpp"
#include "core/process_usage.hpp"

#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace mb {

// Cumulative counters of one process, as the OS reports them.
struct RawProcess {
    uint32_t pid = 0;
    uint64_t start_id = 0;  // Creation time; tells a reused PID from the original process
    bool has_cpu = false;
    bool has_ram = false;
    bool has_io = false;
    uint64_t cpu_100ns = 0;
    uint64_t ram_bytes = 0;     // Without pages that are shared with other processes
    uint64_t read_bytes = 0;
    uint64_t write_bytes = 0;
    uint64_t kernel_100ns = 0;  // Included in cpu_100ns
    uint64_t working_bytes = 0; // With the shared pages; read together with ram_bytes
    uint32_t threads = 0;       // 0 = not readable
    bool has_faults = false;
    bool has_hard_faults = false;
    uint64_t faults = 0;        // All page faults
    uint64_t hard_faults = 0;   // Those that read from a disk
};

struct RawSample {
    bool ok = false;           // false = the process list itself could not be read
    double time_sec = 0.0;
    uint32_t cpu_count = 0;
    std::vector<RawProcess> processes;
    Metric gpu_pct;
    Metric vram_mb;
    GpuEngineUsage gpu_engines;
};

class IProcessUsageBackend {
public:
    virtual ~IProcessUsageBackend() = default;
    // One sample per target, all taken in the same pass
    virtual std::vector<RawSample> sample(const std::vector<ProcessTarget>& targets) = 0;
    virtual void cancel() {} // Called from another thread at shutdown: make sample() return early
    virtual bool io_disk_only() const { return false; }
    virtual bool simulated() const { return false; }
};

// Turns consecutive raw samples of one target into rates.
class ProcessUsageCalculator {
public:
    ProcessUsage update(const ProcessTarget& target, const RawSample& now);

private:
    bool has_prev_ = false;
    double prev_time_ = 0.0;
    uint64_t single_start_id_ = 0;
    uint64_t seq_ = 0;
    std::unordered_map<uint32_t, RawProcess> prev_;
};

// Samples the selected exe, or two of them together, about once a second on its own thread,
// so slow OS queries never stall rendering.
class ProcessUsageTracker {
public:
    explicit ProcessUsageTracker(bool force_mock, bool mock_has_gpu = true);
    ~ProcessUsageTracker();
    ProcessUsageTracker(const ProcessUsageTracker&) = delete;
    ProcessUsageTracker& operator=(const ProcessUsageTracker&) = delete;

    void select(const ProcessTarget& target, const ProcessTarget& other = {}); // other: compared with target
    void restart(); // Forget the shared time of the comparison and measure again
    ProcessUsage usage() const;
    ExeComparison comparison() const; // Only filled while two exes are selected

private:
    void run();
    void begin_measurement();

    std::unique_ptr<IProcessUsageBackend> backend_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<ProcessTarget> targets_; // Empty, one, or two to compare
    uint64_t target_version_ = 0;
    ProcessUsage usage_;
    ExeComparison comparison_;
    bool stop_ = false;
    std::thread thread_;
};

std::unique_ptr<IProcessUsageBackend> create_process_usage_backend();

} // namespace mb
