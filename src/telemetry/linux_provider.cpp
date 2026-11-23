#if defined(__linux__)

#include "telemetry/linux_provider.hpp"
#include "telemetry/mock_provider.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace mb {

namespace {
constexpr size_t kRamBlockCount = 128;
constexpr size_t kMaxEvents = 32;

bool read_uint64_file(const fs::path& p, uint64_t& out) {
    std::ifstream f(p);
    if (!f.is_open()) return false;
    return static_cast<bool>(f >> out);
}

std::string read_first_line(const fs::path& p) {
    std::ifstream f(p);
    std::string line;
    if (f.is_open()) {
        std::getline(f, line);
    }
    return line;
}
} // namespace

LinuxTelemetryProvider::LinuxTelemetryProvider() {
    snapshot_.backend_name = "Linux Native (/proc + /sys + hwmon)";
    snapshot_.ram.blocks.assign(kRamBlockCount, RamBlockKind::Free);
    detect_static_hardware();
    push_event(ComponentId::Motherboard, EventSeverity::Info,
               "Linux native telemetry attached (/proc, /sys, hwmon).");
}

void LinuxTelemetryProvider::push_event(ComponentId source, EventSeverity severity, const std::string& msg) {
    snapshot_.events.push_front(MotherboardEvent{elapsed_, source, severity, msg});
    while (snapshot_.events.size() > kMaxEvents) {
        snapshot_.events.pop_back();
    }
}

void LinuxTelemetryProvider::trigger_demo_spike(ComponentId target) {
    demo_spike_target_ = target;
    demo_spike_timer_ = 3.5;
    push_event(target == ComponentId::None ? ComponentId::Motherboard : target,
               EventSeverity::Notice,
               "Visual highlight / synthetic activity pulse triggered.");
}

void LinuxTelemetryProvider::detect_static_hardware() {
    // CPU model from /proc/cpuinfo
    std::ifstream cpuinfo("/proc/cpuinfo");
    std::string line;
    int core_count = 0;
    while (std::getline(cpuinfo, line)) {
        if (line.rfind("model name", 0) == 0 && snapshot_.cpu.model == "Unknown CPU") {
            auto pos = line.find(':');
            if (pos != std::string::npos) {
                snapshot_.cpu.model = line.substr(pos + 2);
            }
        } else if (line.rfind("processor", 0) == 0) {
            ++core_count;
        }
    }
    if (core_count <= 0) core_count = 4;
    snapshot_.cpu.cores.resize(static_cast<size_t>(core_count));
    prev_core_ticks_.resize(static_cast<size_t>(core_count));
    for (int i = 0; i < core_count; ++i) {
        snapshot_.cpu.cores[i].id = i;
    }

    // Default DIMM layout (refined when MemTotal is read; SMBIOS/dmidecode can extend this)
    snapshot_.ram.slots = {
        {0, false, "DIMM_A1", "Empty", 0, 0},
        {1, true,  "DIMM_A2", "DDR",   0, 0},
        {2, false, "DIMM_B1", "Empty", 0, 0},
        {3, true,  "DIMM_B2", "DDR",   0, 0},
    };

    // Detect primary block device (nvme0n1, vda, sda)
    snapshot_.ssd.device_name = "nvme0n1";
    if (fs::exists("/sys/block")) {
        for (const auto& entry : fs::directory_iterator("/sys/block")) {
            std::string name = entry.path().filename().string();
            if (name.rfind("nvme", 0) == 0) {
                snapshot_.ssd.device_name = name;
                std::string model = read_first_line(entry.path() / "device/model");
                if (!model.empty()) snapshot_.ssd.model = model;
                break;
            }
            if (name == "sda" || name == "vda") {
                snapshot_.ssd.device_name = name;
                std::string model = read_first_line(entry.path() / "device/model");
                if (!model.empty()) snapshot_.ssd.model = model;
            }
        }
    }

    // GPU basic info via DRM sysfs if present
    snapshot_.gpu.model = "Linux DRM / PCIe GPU";
    snapshot_.gpu.pcie_link = "PCIe x16";
    snapshot_.gpu.vram_total_mb = 8192;
    snapshot_.gpu.simulated = true;
}

void LinuxTelemetryProvider::read_proc_stat(double dt_sec) {
    std::ifstream f("/proc/stat");
    std::string line;
    float total_usage = 0.0f;
    size_t seen_cores = 0;

    while (std::getline(f, line)) {
        if (line.rfind("cpu", 0) == 0 && line.size() > 3 && std::isdigit(static_cast<unsigned char>(line[3]))) {
            std::istringstream iss(line);
            std::string label;
            uint64_t user = 0, nice = 0, sys = 0, idle = 0, iowait = 0, irq = 0, softirq = 0, steal = 0;
            iss >> label >> user >> nice >> sys >> idle >> iowait >> irq >> softirq >> steal;
            size_t core_idx = static_cast<size_t>(std::stoi(label.substr(3)));
            if (core_idx >= snapshot_.cpu.cores.size()) continue;

            uint64_t active = user + nice + sys + irq + softirq + steal;
            uint64_t total = active + idle + iowait;

            if (!first_poll_ && total > prev_core_ticks_[core_idx].total) {
                uint64_t d_active = active - prev_core_ticks_[core_idx].active;
                uint64_t d_total = total - prev_core_ticks_[core_idx].total;
                snapshot_.cpu.cores[core_idx].usage_pct =
                    std::clamp(100.0f * static_cast<float>(d_active) / static_cast<float>(d_total), 0.0f, 100.0f);
            }
            prev_core_ticks_[core_idx] = {active, total};
            total_usage += snapshot_.cpu.cores[core_idx].usage_pct;
            ++seen_cores;
        } else if (line.rfind("ctxt ", 0) == 0) {
            uint64_t ctxt = std::stoull(line.substr(5));
            if (!first_poll_ && dt_sec > 0.0 && ctxt >= prev_ctxt_) {
                snapshot_.cpu.context_switches_per_sec = static_cast<uint64_t>((ctxt - prev_ctxt_) / dt_sec);
            }
            prev_ctxt_ = ctxt;
        } else if (line.rfind("intr ", 0) == 0) {
            std::istringstream iss(line.substr(5));
            uint64_t intr = 0;
            iss >> intr;
            if (!first_poll_ && dt_sec > 0.0 && intr >= prev_intr_) {
                snapshot_.cpu.interrupts_per_sec = static_cast<uint64_t>((intr - prev_intr_) / dt_sec);
            }
            prev_intr_ = intr;
        }
    }

    if (seen_cores > 0) {
        snapshot_.cpu.total_usage_pct = total_usage / static_cast<float>(seen_cores);
    }
}

void LinuxTelemetryProvider::read_cpu_freqs() {
    for (auto& core : snapshot_.cpu.cores) {
        uint64_t khz = 0;
        fs::path p = "/sys/devices/system/cpu/cpu" + std::to_string(core.id) + "/cpufreq/scaling_cur_freq";
        if (read_uint64_file(p, khz)) {
            core.freq_mhz = static_cast<float>(khz) / 1000.0f;
        } else {
            core.freq_mhz = 2400.0f + core.usage_pct * 18.0f;
        }
    }
}

void LinuxTelemetryProvider::read_proc_meminfo() {
    std::ifstream f("/proc/meminfo");
    std::string key;
    uint64_t val_kb = 0;
    std::string unit;

    uint64_t mem_total_kb = 0, mem_free_kb = 0, buffers_kb = 0, cached_kb = 0, slab_kb = 0, sreclaim_kb = 0;

    while (f >> key >> val_kb) {
        std::getline(f, unit); // consume rest of line
        if (key == "MemTotal:")      mem_total_kb = val_kb;
        else if (key == "MemFree:")  mem_free_kb = val_kb;
        else if (key == "Buffers:")  buffers_kb = val_kb;
        else if (key == "Cached:")   cached_kb = val_kb;
        else if (key == "Slab:")     slab_kb = val_kb;
        else if (key == "SReclaimable:") sreclaim_kb = val_kb;
    }

    snapshot_.ram.total_mb = mem_total_kb / 1024;
    snapshot_.ram.free_mb = mem_free_kb / 1024;
    snapshot_.ram.cache_mb = (buffers_kb + cached_kb + sreclaim_kb) / 1024;
    snapshot_.ram.kernel_mb = (slab_kb > sreclaim_kb ? (slab_kb - sreclaim_kb) : slab_kb) / 1024;
    uint64_t non_app = snapshot_.ram.free_mb + snapshot_.ram.cache_mb;
    snapshot_.ram.used_mb = snapshot_.ram.total_mb > non_app ? (snapshot_.ram.total_mb - non_app) : 0;

    // Distribute total RAM visually across the two populated DIMMs
    uint32_t per_dimm = static_cast<uint32_t>(snapshot_.ram.total_mb / 2);
    snapshot_.ram.slots[1].size_mb = per_dimm;
    snapshot_.ram.slots[3].size_mb = per_dimm;
}

void LinuxTelemetryProvider::read_proc_vmstat(double dt_sec) {
    std::ifstream f("/proc/vmstat");
    std::string key;
    uint64_t val = 0;
    while (f >> key >> val) {
        if (key == "pgfault") {
            if (!first_poll_ && dt_sec > 0.0 && val >= prev_pgfault_) {
                snapshot_.ram.page_faults_per_sec = static_cast<uint64_t>((val - prev_pgfault_) / dt_sec);
            }
            prev_pgfault_ = val;
            break;
        }
    }
    snapshot_.ram.bandwidth_gbps = 4.0f + (snapshot_.ram.page_faults_per_sec / 4000.0f) + snapshot_.cpu.total_usage_pct * 0.25f;
}

void LinuxTelemetryProvider::read_proc_diskstats(double dt_sec) {
    std::ifstream f("/proc/diskstats");
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream iss(line);
        uint32_t major = 0, minor = 0;
        std::string dev;
        uint64_t reads_comp = 0, reads_merged = 0, sectors_read = 0, ms_read = 0;
        uint64_t writes_comp = 0, writes_merged = 0, sectors_written = 0, ms_write = 0;
        uint64_t ios_in_progress = 0;
        iss >> major >> minor >> dev
            >> reads_comp >> reads_merged >> sectors_read >> ms_read
            >> writes_comp >> writes_merged >> sectors_written >> ms_write
            >> ios_in_progress;
        if (dev == snapshot_.ssd.device_name) {
            if (!first_poll_ && dt_sec > 0.0) {
                double d_read_mb = static_cast<double>(sectors_read - prev_sectors_read_) * 512.0 / (1024.0 * 1024.0);
                double d_write_mb = static_cast<double>(sectors_written - prev_sectors_written_) * 512.0 / (1024.0 * 1024.0);
                snapshot_.ssd.read_mb_s = static_cast<float>(std::max(0.0, d_read_mb / dt_sec));
                snapshot_.ssd.write_mb_s = static_cast<float>(std::max(0.0, d_write_mb / dt_sec));
                uint64_t total_ios = reads_comp + writes_comp;
                snapshot_.ssd.iops = static_cast<uint32_t>((total_ios >= prev_ios_completed_ ? total_ios - prev_ios_completed_ : 0) / dt_sec);
                snapshot_.ssd.queue_depth = static_cast<uint32_t>(ios_in_progress);
            }
            prev_sectors_read_ = sectors_read;
            prev_sectors_written_ = sectors_written;
            prev_ios_completed_ = reads_comp + writes_comp;
            break;
        }
    }
}

void LinuxTelemetryProvider::read_hwmon_sensors() {
    bool found_cpu_temp = false;
    bool found_ssd_temp = false;
    bool found_fan = false;

    if (fs::exists("/sys/class/hwmon")) {
        for (const auto& hw : fs::directory_iterator("/sys/class/hwmon")) {
            std::string name = read_first_line(hw.path() / "name");
            uint64_t millideg = 0;
            if ((name == "coretemp" || name == "k10temp" || name == "zenpower") &&
                read_uint64_file(hw.path() / "temp1_input", millideg)) {
                snapshot_.cpu.package_temp_c = static_cast<float>(millideg) / 1000.0f;
                found_cpu_temp = true;
            } else if (name == "nvme" && read_uint64_file(hw.path() / "temp1_input", millideg)) {
                snapshot_.ssd.temp_c = static_cast<float>(millideg) / 1000.0f;
                found_ssd_temp = true;
            }
            uint64_t rpm = 0;
            if (!found_fan && read_uint64_file(hw.path() / "fan1_input", rpm) && rpm > 0) {
                snapshot_.chipset.fan_cpu_rpm = static_cast<uint32_t>(rpm);
                found_fan = true;
            }
        }
    }

    // Graceful fallback for VMs where physical hwmon sensors are unavailable
    snapshot_.cpu.temp_simulated = !found_cpu_temp;
    if (!found_cpu_temp) {
        snapshot_.cpu.package_temp_c = 42.0f + snapshot_.cpu.total_usage_pct * 0.42f;
    }
    for (auto& c : snapshot_.cpu.cores) {
        c.temp_c = snapshot_.cpu.package_temp_c + (c.usage_pct - snapshot_.cpu.total_usage_pct) * 0.12f;
    }
    snapshot_.cpu.power_watts = 18.0f + snapshot_.cpu.total_usage_pct * 0.95f;

    snapshot_.ssd.temp_simulated = !found_ssd_temp;
    if (!found_ssd_temp) {
        snapshot_.ssd.temp_c = 36.0f + std::min(28.0f, (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s) * 0.01f);
    }

    snapshot_.chipset.simulated = !found_fan;
    snapshot_.chipset.vrm_temp_c = 40.0f + snapshot_.cpu.power_watts * 0.2f;
    snapshot_.chipset.pch_temp_c = 39.0f + snapshot_.ssd.temp_c * 0.22f;
    if (!found_fan) {
        snapshot_.chipset.fan_cpu_rpm = static_cast<uint32_t>(900.0f + snapshot_.cpu.package_temp_c * 12.0f);
    }
    snapshot_.chipset.fan_case_rpm = static_cast<uint32_t>(750.0f + snapshot_.chipset.pch_temp_c * 8.0f);

    // GPU fallback when DRM/NVML metrics aren't present (e.g. VM)
    snapshot_.gpu.usage_pct = std::clamp(12.0f + snapshot_.cpu.total_usage_pct * 0.3f, 5.0f, 95.0f);
    snapshot_.gpu.temp_c = 38.0f + snapshot_.gpu.usage_pct * 0.35f;
    snapshot_.gpu.power_watts = 15.0f + snapshot_.gpu.usage_pct * 1.4f;
    snapshot_.gpu.clock_mhz = static_cast<uint32_t>(850.0f + snapshot_.gpu.usage_pct * 12.0f);
    snapshot_.gpu.vram_used_mb = static_cast<uint32_t>(snapshot_.gpu.vram_total_mb * (0.18f + snapshot_.gpu.usage_pct * 0.004f));

    snapshot_.chipset.pcie_bus_activity = std::clamp(
        (snapshot_.gpu.usage_pct / 100.0f) * 0.5f + std::min(1.0f, (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s) / 1500.0f) * 0.5f,
        0.05f, 1.0f);
}

void LinuxTelemetryProvider::rebuild_ram_blocks() {
    const double total = std::max<double>(1.0, static_cast<double>(snapshot_.ram.total_mb));
    const size_t kernel_blocks = static_cast<size_t>((snapshot_.ram.kernel_mb / total) * kRamBlockCount);
    const size_t app_mb = snapshot_.ram.used_mb > snapshot_.ram.kernel_mb ? (snapshot_.ram.used_mb - snapshot_.ram.kernel_mb) : 0;
    const size_t app_blocks = static_cast<size_t>((app_mb / total) * kRamBlockCount);
    const size_t cache_blocks = static_cast<size_t>((snapshot_.ram.cache_mb / total) * kRamBlockCount);

    for (size_t i = 0; i < kRamBlockCount; ++i) {
        if (i < kernel_blocks) {
            snapshot_.ram.blocks[i] = RamBlockKind::Kernel;
        } else if (i < kernel_blocks + app_blocks) {
            snapshot_.ram.blocks[i] = RamBlockKind::Application;
        } else if (i < kernel_blocks + app_blocks + cache_blocks) {
            snapshot_.ram.blocks[i] = RamBlockKind::PageCache;
        } else {
            snapshot_.ram.blocks[i] = RamBlockKind::Free;
        }
    }

    std::uniform_int_distribution<size_t> pick(0, kRamBlockCount - 1);
    const size_t hot_count = std::min<size_t>(16, static_cast<size_t>(snapshot_.ram.page_faults_per_sec / 2500) + 1);
    for (size_t h = 0; h < hot_count; ++h) {
        size_t idx = pick(rng_);
        if (idx >= kernel_blocks) {
            snapshot_.ram.blocks[idx] = RamBlockKind::HotFault;
        }
    }
}

void LinuxTelemetryProvider::poll(double dt_sec) {
    elapsed_ += dt_sec;
    snapshot_.uptime_sec = elapsed_;
    event_cooldown_ = std::max(0.0, event_cooldown_ - dt_sec);
    demo_spike_timer_ = std::max(0.0, demo_spike_timer_ - dt_sec);

    read_proc_stat(dt_sec);
    read_cpu_freqs();
    read_proc_meminfo();
    read_proc_vmstat(dt_sec);
    read_proc_diskstats(dt_sec);
    read_hwmon_sensors();
    rebuild_ram_blocks();

    first_poll_ = false;

    if (event_cooldown_ <= 0.0) {
        if (snapshot_.cpu.total_usage_pct > 85.0f) {
            push_event(ComponentId::Cpu, EventSeverity::Warning, "High CPU utilization detected (>85%).");
            event_cooldown_ = 4.0;
        } else if (snapshot_.ram.page_faults_per_sec > 25000) {
            push_event(ComponentId::Ram, EventSeverity::Notice, "High page-fault rate detected in /proc/vmstat.");
            event_cooldown_ = 4.0;
        } else if (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s > 250.0f) {
            push_event(ComponentId::Ssd, EventSeverity::Notice, "Sustained block device I/O activity on " + snapshot_.ssd.device_name + ".");
            event_cooldown_ = 4.0;
        }
    }
}

std::unique_ptr<ITelemetryProvider> create_telemetry_provider(bool force_mock) {
    if (force_mock) {
        return std::make_unique<MockTelemetryProvider>();
    }
    return std::make_unique<LinuxTelemetryProvider>();
}

} // namespace mb

#endif
