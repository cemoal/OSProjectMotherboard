#pragma once

#if defined(__linux__)

#include "core/types.hpp"

#include <map>
#include <string>
#include <vector>

namespace mb {

// Hardware detection on native Linux. Every function reads below `root`, which is empty on a real
// system and a folder with a copy of /sys, /proc and /run in tests.
class LinuxHardware {
public:
    explicit LinuxHardware(std::string root = {}) : root_(std::move(root)) {}

    void read_board(SystemSnapshot& snap) const;
    void read_onboard(SystemSnapshot& snap) const; // Sound codec and network chips
    void read_cpu(CpuState& cpu) const;   // Threads, cores, core types, cache sizes and L3 domains
    void read_ram(RamState& ram) const;   // Modules as systemd-udevd publishes them; leaves slots empty without it
    void read_drives(SsdState& ssd);
    void read_fill_levels(SsdState& ssd) const;
    void poll_drives(SsdState& ssd, double dt_sec);
    std::vector<GpuState> read_gpus() const;
    void poll_gpu(GpuState& gpu) const;   // AMD and Intel; NVIDIA's driver answers through NVML

private:
    struct DiskCounters {
        uint64_t sectors_read = 0, sectors_written = 0, ios = 0, active_ms = 0;
    };

    std::string pci_name(uint32_t vendor, uint32_t device) const; // From the list of PCI ids, empty when it is not installed
    std::string gpu_name(uint32_t vendor, uint32_t device, uint32_t revision) const;
    std::string parent_disk(const std::string& block_device) const;

    std::string root_;
    std::vector<std::string> drive_names_; // Same order as SsdState::drives
    std::map<std::string, DiskCounters> prev_;
};

} // namespace mb

#endif
