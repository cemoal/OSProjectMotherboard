#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace mb {

enum class ComponentId {
    None = 0,
    Motherboard,
    Cpu,
    Ram,
    Gpu,
    Ssd,
    Chipset
};

inline const char* component_name(ComponentId id) {
    switch (id) {
        case ComponentId::Motherboard: return "Motherboard (Overview)";
        case ComponentId::Cpu:         return "CPU";
        case ComponentId::Ram:         return "RAM (Memory Subsystems)";
        case ComponentId::Gpu:         return "GPU (PCIe x16)";
        case ComponentId::Ssd:         return "NVMe SSD (M.2)";
        case ComponentId::Chipset:     return "Chipset / VRM";
        default:                       return "None";
    }
}

enum class RamBlockKind : uint8_t {
    Free = 0,
    Kernel,
    PageCache,
    Application,
    HotFault // Recently allocated / page-faulted block
};

struct CpuCoreMetrics {
    int id = 0;
    float usage_pct = 0.0f;       // 0..100
    float freq_mhz = 0.0f;        // e.g. 3600.0
    float temp_c = 0.0f;          // per-core or package fallback
};

struct CpuState {
    std::string model = "Unknown CPU";
    float total_usage_pct = 0.0f;
    float package_temp_c = 0.0f;
    float power_watts = 0.0f;
    uint64_t context_switches_per_sec = 0;
    uint64_t interrupts_per_sec = 0;
    bool temp_simulated = false;
    std::vector<CpuCoreMetrics> cores;
};

struct RamSlotInfo {
    int slot_index = 0;
    bool populated = false;
    std::string label;     // e.g. "DIMM_A1"
    std::string type;      // e.g. "DDR5"
    uint32_t size_mb = 0;
    uint32_t speed_mt = 0;
};

struct RamState {
    uint64_t total_mb = 0;
    uint64_t used_mb = 0;
    uint64_t kernel_mb = 0;
    uint64_t cache_mb = 0;
    uint64_t free_mb = 0;
    uint64_t page_faults_per_sec = 0;
    float bandwidth_gbps = 0.0f;
    std::vector<RamSlotInfo> slots;
    // 128 logical blocks (e.g. 16x8 grid across DIMMs) for 3D drill-down visualization
    std::vector<RamBlockKind> blocks;
};

struct GpuState {
    std::string model = "PCIe Graphics Adapter";
    std::string pcie_link = "PCIe Gen4 x16";
    float usage_pct = 0.0f;
    float temp_c = 0.0f;
    float power_watts = 0.0f;
    uint32_t vram_total_mb = 0;
    uint32_t vram_used_mb = 0;
    uint32_t clock_mhz = 0;
    bool simulated = false;
};

struct SsdState {
    std::string model = "NVMe M.2 SSD";
    std::string device_name = "nvme0n1";
    float read_mb_s = 0.0f;
    float write_mb_s = 0.0f;
    uint32_t iops = 0;
    uint32_t queue_depth = 0;
    float temp_c = 0.0f;
    float health_pct = 100.0f;
    bool temp_simulated = false;
};

struct ChipsetState {
    float vrm_temp_c = 0.0f;
    float pch_temp_c = 0.0f;
    uint32_t fan_cpu_rpm = 0;
    uint32_t fan_case_rpm = 0;
    float pcie_bus_activity = 0.0f; // 0..1 normalized
    bool simulated = false;
};

enum class EventSeverity {
    Info,
    Notice,
    Warning
};

struct MotherboardEvent {
    double timestamp_sec = 0.0;
    ComponentId source = ComponentId::Motherboard;
    EventSeverity severity = EventSeverity::Info;
    std::string message;
};

struct SystemSnapshot {
    std::string backend_name = "Unknown";
    double uptime_sec = 0.0;
    CpuState cpu;
    RamState ram;
    GpuState gpu;
    SsdState ssd;
    ChipsetState chipset;
    std::deque<MotherboardEvent> events;
};

} // namespace mb
