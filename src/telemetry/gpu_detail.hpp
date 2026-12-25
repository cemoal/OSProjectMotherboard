#pragma once

#include "core/types.hpp"

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mb {

// Reads every NVIDIA card through NVML, which the NVIDIA driver installs on Windows, on Linux and in WSL:
// name, chip facts, live values and the values that belong to single blocks of the die.
// PCIe counters block for 20 ms per read, so everything runs on its own thread.
class NvmlSampler {
public:
    NvmlSampler();
    ~NvmlSampler();
    NvmlSampler(const NvmlSampler&) = delete;
    NvmlSampler& operator=(const NvmlSampler&) = delete;

    // One entry per card, key = PCI address such as "0000:01:00.0". Empty without an NVIDIA driver.
    std::vector<GpuState> latest() const;

private:
    void run();

    mutable std::mutex mutex_;
    std::vector<GpuState> latest_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

// Puts NVML's readings into the list the OS gave. Cards the OS did not list are added.
void merge_nvidia_cards(std::vector<GpuState>& gpus, const std::vector<GpuState>& cards);

// Windows' own GPU counters, the figures Task Manager shows. They exist for every vendor.
struct WindowsGpuCounters {
    std::map<std::string, double> engine_pct; // Busiest engine per type: "3D", "Copy", "VideoDecode"...
    double dedicated_mb = -1.0;               // -1 = not readable
    double shared_mb = -1.0;
};
void apply_windows_gpu_counters(GpuState& gpu, const WindowsGpuCounters& counters);

// "PCIe Gen4 x16", empty when either number is unknown
std::string pcie_link_text(int gen, int lanes);

} // namespace mb
