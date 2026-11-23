#include "telemetry/mock_provider.hpp"

#include <algorithm>
#include <cmath>

namespace mb {

namespace {
constexpr size_t kRamBlockCount = 128;
constexpr size_t kMaxEvents = 32;
} // namespace

MockTelemetryProvider::MockTelemetryProvider() {
    snapshot_.backend_name = "Simulation (Mock Telemetry)";

    // CPU: 8-core desktop processor
    snapshot_.cpu.model = "x86_64 8-Core Processor (Simulated)";
    snapshot_.cpu.temp_simulated = true;
    snapshot_.cpu.cores.resize(8);
    for (int i = 0; i < 8; ++i) {
        snapshot_.cpu.cores[i].id = i;
        snapshot_.cpu.cores[i].freq_mhz = 3800.0f;
        snapshot_.cpu.cores[i].temp_c = 46.0f;
    }

    // RAM: 4 DIMM slots, 2 populated (32 GB DDR5-6000)
    snapshot_.ram.total_mb = 32768;
    snapshot_.ram.slots = {
        {0, false, "DIMM_A1", "Empty", 0, 0},
        {1, true,  "DIMM_A2", "DDR5",  16384, 6000},
        {2, false, "DIMM_B1", "Empty", 0, 0},
        {3, true,  "DIMM_B2", "DDR5",  16384, 6000},
    };
    snapshot_.ram.blocks.assign(kRamBlockCount, RamBlockKind::Free);

    // GPU
    snapshot_.gpu.model = "Discrete PCIe GPU (Simulated)";
    snapshot_.gpu.pcie_link = "PCIe Gen4 x16";
    snapshot_.gpu.vram_total_mb = 12288;
    snapshot_.gpu.simulated = true;

    // SSD
    snapshot_.ssd.model = "NVMe Gen4 M.2 SSD (Simulated)";
    snapshot_.ssd.device_name = "nvme0n1";
    snapshot_.ssd.health_pct = 99.0f;
    snapshot_.ssd.temp_simulated = true;

    // Chipset
    snapshot_.chipset.simulated = true;

    push_event(ComponentId::Motherboard, EventSeverity::Info,
               "Telemetry initialized in simulation mode.");
}

void MockTelemetryProvider::push_event(ComponentId source, EventSeverity severity, const std::string& msg) {
    snapshot_.events.push_front(MotherboardEvent{
        elapsed_,
        source,
        severity,
        msg
    });
    while (snapshot_.events.size() > kMaxEvents) {
        snapshot_.events.pop_back();
    }
}

void MockTelemetryProvider::trigger_demo_spike(ComponentId target) {
    switch (target) {
        case ComponentId::Cpu:
            cpu_spike_ = 4.5;
            push_event(ComponentId::Cpu, EventSeverity::Warning, "Synthetic CPU burst triggered across all cores.");
            break;
        case ComponentId::Ram:
            ram_spike_ = 4.5;
            push_event(ComponentId::Ram, EventSeverity::Notice, "High page-fault & memory allocation wave triggered.");
            break;
        case ComponentId::Gpu:
            gpu_spike_ = 4.5;
            push_event(ComponentId::Gpu, EventSeverity::Notice, "GPU compute & PCIe DMA transfer surge triggered.");
            break;
        case ComponentId::Ssd:
            ssd_spike_ = 4.5;
            push_event(ComponentId::Ssd, EventSeverity::Notice, "NVMe high queue-depth random I/O burst triggered.");
            break;
        default:
            cpu_spike_ = ram_spike_ = gpu_spike_ = ssd_spike_ = 3.5;
            push_event(ComponentId::Motherboard, EventSeverity::Warning, "Full-system stress pulse triggered.");
            break;
    }
}

void MockTelemetryProvider::poll(double dt_sec) {
    elapsed_ += dt_sec;
    snapshot_.uptime_sec = elapsed_;

    cpu_spike_ = std::max(0.0, cpu_spike_ - dt_sec);
    ram_spike_ = std::max(0.0, ram_spike_ - dt_sec);
    gpu_spike_ = std::max(0.0, gpu_spike_ - dt_sec);
    ssd_spike_ = std::max(0.0, ssd_spike_ - dt_sec);
    event_cooldown_ = std::max(0.0, event_cooldown_ - dt_sec);

    std::uniform_real_distribution<float> jitter(-1.0f, 1.0f);

    // --- CPU ---
    float cpu_sum = 0.0f;
    float spike_cpu_boost = cpu_spike_ > 0.0 ? 55.0f : 0.0f;
    for (size_t i = 0; i < snapshot_.cpu.cores.size(); ++i) {
        auto& c = snapshot_.cpu.cores[i];
        float wave = 22.0f + 16.0f * std::sin(static_cast<float>(elapsed_ * (0.9 + 0.15 * i) + i));
        c.usage_pct = std::clamp(wave + spike_cpu_boost + jitter(rng_) * 6.0f, 3.0f, 100.0f);
        c.freq_mhz = 2800.0f + (c.usage_pct / 100.0f) * 2400.0f;
        c.temp_c = 41.0f + c.usage_pct * 0.42f + jitter(rng_) * 0.8f;
        cpu_sum += c.usage_pct;
    }
    snapshot_.cpu.total_usage_pct = cpu_sum / static_cast<float>(snapshot_.cpu.cores.size());
    snapshot_.cpu.package_temp_c = 43.0f + snapshot_.cpu.total_usage_pct * 0.44f;
    snapshot_.cpu.power_watts = 22.0f + snapshot_.cpu.total_usage_pct * 1.15f;
    snapshot_.cpu.context_switches_per_sec = static_cast<uint64_t>(45000.0f + snapshot_.cpu.total_usage_pct * 2400.0f);
    snapshot_.cpu.interrupts_per_sec = static_cast<uint64_t>(8000.0f + snapshot_.cpu.total_usage_pct * 450.0f);

    // --- RAM ---
    float ram_wave = 0.42f + 0.07f * std::sin(static_cast<float>(elapsed_ * 0.35)) + (ram_spike_ > 0.0 ? 0.28f : 0.0f);
    ram_wave = std::clamp(ram_wave, 0.15f, 0.92f);
    snapshot_.ram.kernel_mb = static_cast<uint64_t>(snapshot_.ram.total_mb * 0.09f);
    snapshot_.ram.cache_mb = static_cast<uint64_t>(snapshot_.ram.total_mb * (0.16f + 0.03f * std::cos(static_cast<float>(elapsed_ * 0.5))));
    uint64_t app_mb = static_cast<uint64_t>(snapshot_.ram.total_mb * ram_wave);
    snapshot_.ram.used_mb = std::min(snapshot_.ram.total_mb, snapshot_.ram.kernel_mb + app_mb);
    snapshot_.ram.free_mb = snapshot_.ram.total_mb > (snapshot_.ram.used_mb + snapshot_.ram.cache_mb)
        ? snapshot_.ram.total_mb - snapshot_.ram.used_mb - snapshot_.ram.cache_mb
        : 0;
    snapshot_.ram.page_faults_per_sec = static_cast<uint64_t>(
        1800.0f + (ram_spike_ > 0.0 ? 28000.0f : 0.0f) + std::abs(jitter(rng_)) * 1400.0f);
    snapshot_.ram.bandwidth_gbps = 12.0f + snapshot_.cpu.total_usage_pct * 0.35f + (ram_spike_ > 0.0 ? 24.0f : 0.0f);
    rebuild_ram_blocks();

    // --- GPU ---
    float gpu_base = 24.0f + 18.0f * std::sin(static_cast<float>(elapsed_ * 0.6)) + (gpu_spike_ > 0.0 ? 55.0f : 0.0f);
    snapshot_.gpu.usage_pct = std::clamp(gpu_base + jitter(rng_) * 4.0f, 4.0f, 100.0f);
    snapshot_.gpu.temp_c = 39.0f + snapshot_.gpu.usage_pct * 0.41f;
    snapshot_.gpu.power_watts = 18.0f + snapshot_.gpu.usage_pct * 2.1f;
    snapshot_.gpu.clock_mhz = static_cast<uint32_t>(900.0f + snapshot_.gpu.usage_pct * 16.0f);
    snapshot_.gpu.vram_used_mb = static_cast<uint32_t>(
        snapshot_.gpu.vram_total_mb * std::clamp(0.22f + snapshot_.gpu.usage_pct * 0.0055f, 0.1f, 0.95f));

    // --- SSD ---
    float ssd_burst = ssd_spike_ > 0.0 ? 1.0f : 0.0f;
    snapshot_.ssd.read_mb_s = std::max(0.0f, 45.0f + 60.0f * std::max(0.0f, std::sin(static_cast<float>(elapsed_ * 1.1))) + ssd_burst * 2400.0f + jitter(rng_) * 18.0f);
    snapshot_.ssd.write_mb_s = std::max(0.0f, 22.0f + 35.0f * std::max(0.0f, std::cos(static_cast<float>(elapsed_ * 0.85))) + ssd_burst * 1600.0f + jitter(rng_) * 12.0f);
    snapshot_.ssd.iops = static_cast<uint32_t>((snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s) * 42.0f);
    snapshot_.ssd.queue_depth = static_cast<uint32_t>(1 + (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s) / 140.0f);
    snapshot_.ssd.temp_c = 37.0f + std::min(32.0f, (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s) * 0.008f);

    // --- Chipset / VRM ---
    snapshot_.chipset.vrm_temp_c = 42.0f + snapshot_.cpu.power_watts * 0.22f;
    snapshot_.chipset.pch_temp_c = 40.0f + snapshot_.ssd.temp_c * 0.25f;
    snapshot_.chipset.fan_cpu_rpm = static_cast<uint32_t>(850.0f + snapshot_.cpu.package_temp_c * 14.0f);
    snapshot_.chipset.fan_case_rpm = static_cast<uint32_t>(700.0f + snapshot_.gpu.temp_c * 10.0f);
    snapshot_.chipset.pcie_bus_activity = std::clamp(
        (snapshot_.gpu.usage_pct / 100.0f) * 0.6f + std::min(1.0f, (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s) / 2500.0f) * 0.4f,
        0.05f, 1.0f);

    // Periodic ambient events
    if (event_cooldown_ <= 0.0) {
        if (snapshot_.cpu.package_temp_c > 78.0f) {
            push_event(ComponentId::Cpu, EventSeverity::Warning, "CPU package temperature above 78 C — boost scaling active.");
            event_cooldown_ = 4.0;
        } else if (snapshot_.ram.page_faults_per_sec > 15000) {
            push_event(ComponentId::Ram, EventSeverity::Notice, "Elevated minor page faults detected in user-space heap.");
            event_cooldown_ = 4.0;
        } else if (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s > 1500.0f) {
            push_event(ComponentId::Ssd, EventSeverity::Notice, "NVMe PCIe lanes saturated during high-throughput transfer.");
            event_cooldown_ = 4.0;
        }
    }
}

void MockTelemetryProvider::rebuild_ram_blocks() {
    const double total = std::max<double>(1.0, static_cast<double>(snapshot_.ram.total_mb));
    const size_t kernel_blocks = static_cast<size_t>((snapshot_.ram.kernel_mb / total) * kRamBlockCount);
    const size_t app_blocks = static_cast<size_t>(((snapshot_.ram.used_mb - snapshot_.ram.kernel_mb) / total) * kRamBlockCount);
    const size_t cache_blocks = static_cast<size_t>((snapshot_.ram.cache_mb / total) * kRamBlockCount);

    std::uniform_int_distribution<size_t> hot_pick(0, kRamBlockCount - 1);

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

    // Highlight active page-fault blocks dynamically
    const size_t hot_count = std::min<size_t>(18, static_cast<size_t>(snapshot_.ram.page_faults_per_sec / 2000) + 1);
    for (size_t h = 0; h < hot_count; ++h) {
        size_t idx = hot_pick(rng_);
        if (idx >= kernel_blocks) {
            snapshot_.ram.blocks[idx] = RamBlockKind::HotFault;
        }
    }
}

#if !defined(__linux__)
std::unique_ptr<ITelemetryProvider> create_telemetry_provider(bool /*force_mock*/) {
    return std::make_unique<MockTelemetryProvider>();
}
#endif

} // namespace mb
