#pragma once
#if defined(__linux__)

#include "core/types.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace mb {

// Temperatures, fans and processor power that the kernel shows in /sys. What no driver tells stays unread.
class LinuxSensors {
public:
    explicit LinuxSensors(std::filesystem::path sys = "/sys") : sys_(std::move(sys)) {}
    void poll(SystemSnapshot& snap, double now_sec);

private:
    using Files = std::vector<std::filesystem::path>;
    struct CoreSensor {
        int package = 0, core = 0; // As the kernel numbers them
        std::filesystem::path file;
    };
    struct Energy {
        std::filesystem::path file;
        uint64_t range = 0, last = 0;
        bool has_last = false;
    };

    void search(const SystemSnapshot& snap);

    std::filesystem::path sys_;
    double searched_at_ = -1e9, energy_at_ = 0.0;
    Files package_, vrm_, pch_, drive_, cpu_fan_, case_fan_;
    std::vector<CoreSensor> cores_;
    std::vector<std::pair<int, int>> thread_place_; // Package and core of every thread
    std::vector<Energy> energy_;
};

} // namespace mb

#endif
