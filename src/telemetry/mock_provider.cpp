#include "telemetry/mock_provider.hpp"
#include "telemetry/ram_mapper.hpp"
#include "core/sockets.hpp"

#include <algorithm>
#include <cmath>

namespace mb {

namespace {
constexpr size_t kRamBlockCount = 128;
constexpr size_t kMaxEvents = 32;
} // namespace

const std::vector<MockProfile>& mock_profiles() {
    static const std::vector<MockProfile> profiles{
        {"nvidia",  "masaüstü, 8 çekirdek, GeForce RTX 5070, 2 NVMe"},
        {"amd",     "masaüstü, Ryzen 9 7950X3D (iki ayrı L3), Radeon RX 7900 XTX, NVMe ve HDD"},
        {"intel",   "masaüstü, Core i9-14900K (P ve E çekirdekleri), Arc B580, NVMe ve SATA SSD"},
        {"laptop",  "dizüstü, Core Ultra 7 155H, yalnızca tümleşik GPU, lehimli LPDDR5X"},
        {"laptop-iris", "dizüstü, Core i5-1135G7, Iris Xe, takılabilir DDR4, NVMe ve SATA HDD"},
        {"laptop-gtx", "oyun dizüstüsü, Core i7-9750H, GTX 1660 Ti Laptop, iki NVMe"},
        {"gtx970",  "eski masaüstü, 4 çekirdek, GeForce GTX 970, SATA SSD ve HDD"},
        {"server",  "sunucu, EPYC 7763 (8 ayrı L3), 8 DIMM, GPU yok"},
        {"unknown", "tanınmayan GPU, modülleri ve çekirdek yapısı okunamayan sistem"},
        {"multi",   "tümleşik GPU ile birlikte iki ekran kartı"},
        {"dual",    "çift soketli sunucu, 2 x EPYC 9354, 24 DIMM, 4 x RTX 6000 Ada"},
        {"quad",    "dört soketli sunucu, 4 x Xeon Gold 6348H, 24 DIMM, GPU yok"},
    };
    return profiles;
}

MockTelemetryProvider::MockTelemetryProvider(const std::string& profile) {
    const std::string name = profile.empty() ? mock_profiles().front().name : profile;
    snapshot_.backend_name = "Simülasyon (örnek sistem: " + name + ")";
    snapshot_.board_name = "Örnek anakart";
    if (name != "unknown") {
        snapshot_.audio_chip = "Örnek ses yongası";
        snapshot_.lan_chip = "Örnek ağ yongası";
    }
    snapshot_.bios_version = "örnek";
    snapshot_.cpu.topology_known = true;
    snapshot_.ram.empty_slots_known = true;
    snapshot_.ram.blocks.resize(kRamBlockCount);
    build(name);
    assign_slot_sockets(snapshot_.ram, snapshot_.cpu.sockets);

    CpuState& cpu = snapshot_.cpu;
    cpu.logical_threads = static_cast<uint32_t>(cpu.cores.size());
    cpu.physical_cores = 0;
    float l2 = 0.0f;
    for (CpuCoreMetrics& c : cpu.cores) {
        if (c.smt != 0) continue;
        ++cpu.physical_cores;
        if (c.l2_shared_by > 0) l2 += static_cast<float>(c.l2_kb) / static_cast<float>(c.l2_shared_by);
    }
    if (!cpu.topology_known) cpu.physical_cores = 0;
    cpu.l2_cache_kb = static_cast<uint32_t>(l2 + 0.5f);
    for (uint32_t kb : cpu.l3_domains) cpu.l3_cache_kb += kb;
    if (!snapshot_.ssd.drives.empty()) {
        snapshot_.ssd.model = snapshot_.ssd.drives.front().model;
        snapshot_.ssd.device_name = "disk0";
    }
    snapshot_.ram.processes = {
        {4120, "chrome.exe",        4650, {}, -1, 0, 0, 0, 0},
        {8812, "Code.exe",          2940, {}, -1, 0, 0, 0, 0},
        {2044, "vmmemWSL",          2480, {}, -1, 0, 0, 0, 0},
        {6120, "Discord.exe",       1320, {}, -1, 0, 0, 0, 0},
        {9140, "clangd.exe",        1180, {}, -1, 0, 0, 0, 0},
        {1024, "explorer.exe",       640, {}, -1, 0, 0, 0, 0},
        {5512, "Spotify.exe",        520, {}, -1, 0, 0, 0, 0},
        {7720, "OSProjectMB.exe",    380, {}, -1, 0, 0, 0, 0},
    };
    finalize_gpus(snapshot_);
    push_event(ComponentId::Motherboard, EventSeverity::Info,
               "Simülasyon modu: değerler ölçülmüyor.");
}

void MockTelemetryProvider::add_cores(int count, int threads_per_core, CoreClass kind, int l3, uint32_t l1i_kb,
                                      uint32_t l1d_kb, uint32_t l2_kb, int l2_shared_by, int socket) {
    auto& cores = snapshot_.cpu.cores;
    int next = cores.empty() ? 0 : cores.back().core + 1;
    for (int i = 0; i < count; ++i, ++next) {
        for (int t = 0; t < threads_per_core; ++t) {
            CpuCoreMetrics c;
            c.id = static_cast<int>(cores.size());
            c.core = next;
            c.smt = t;
            c.socket = socket;
            c.l3 = l3;
            c.kind = kind;
            c.l1i_kb = l1i_kb;
            c.l1d_kb = l1d_kb;
            c.l2_kb = l2_kb;
            c.l2_shared_by = l2_shared_by;
            cores.push_back(c);
        }
    }
}

void MockTelemetryProvider::add_slot(const char* label, const char* type, uint32_t size_mb, uint32_t speed_mt, const char* form) {
    RamSlotInfo s;
    s.slot_index = static_cast<int>(snapshot_.ram.slots.size());
    s.populated = size_mb > 0;
    s.label = label;
    s.type = s.populated ? type : "";
    if (s.populated) s.manufacturer = "Örnek marka";
    s.size_mb = size_mb;
    s.speed_mt = speed_mt;
    s.form = form;
    s.soldered = s.type.rfind("LPDDR", 0) == 0;
    snapshot_.ram.total_mb += size_mb;
    snapshot_.ram.slots.push_back(std::move(s));
}

void MockTelemetryProvider::add_gpu(const char* model, GpuVendor vendor, GpuKind kind, uint32_t vram_mb, const char* link) {
    GpuState g;
    g.key = "mock" + std::to_string(snapshot_.gpus.size());
    g.model = model;
    g.vendor = vendor;
    g.kind = kind;
    g.vram_total_mb = vram_mb;
    g.pcie_link = link;
    g.simulated = true;
    g.source = "Simülasyon";
    snapshot_.gpus.push_back(std::move(g));
}

void MockTelemetryProvider::add_drive(const char* model, DiskKind kind, const char* volumes, uint64_t gb, uint64_t used_gb,
                                      const char* link) {
    SsdDriveInfo d;
    d.index = static_cast<int>(snapshot_.ssd.drives.size());
    d.model = model;
    d.kind = kind;
    d.interface_type = kind == DiskKind::Nvme ? "NVMe" : kind == DiskKind::Usb ? "USB" : "SATA";
    d.volumes = volumes;
    d.capacity_gb = gb;
    d.used_gb = used_gb;
    d.used_known = !d.volumes.empty();
    d.used_pct = gb > 0 ? 100.0f * static_cast<float>(used_gb) / static_cast<float>(gb) : 0.0f;
    d.link = link;
    snapshot_.ssd.drives.push_back(std::move(d));
}

void MockTelemetryProvider::build(const std::string& profile) {
    CpuState& cpu = snapshot_.cpu;
    snapshot_.form = BoardForm::Desktop;

    if (profile == "amd") {
        cpu.model = "AMD Ryzen 9 7950X3D 16-Core Processor";
        cpu.socket = "AM5";
        cpu.l3_domains = {96 * 1024, 32 * 1024};
        add_cores(8, 2, CoreClass::Unknown, 0, 32, 32, 1024, 1);
        add_cores(8, 2, CoreClass::Unknown, 1, 32, 32, 1024, 1);
        for (const char* label : {"DIMM_A1", "DIMM_A2", "DIMM_B1", "DIMM_B2"}) add_slot(label, "DDR5", 16384, 3600, "DIMM");
        add_gpu("AMD Radeon RX 7900 XTX", GpuVendor::Amd, GpuKind::Discrete, 24576, "PCIe Gen4 x16");
        add_drive("Örnek NVMe SSD 2 TB", DiskKind::Nvme, "C:", 2000, 1240, "PCIe Gen5 x4");
        add_drive("Örnek HDD 8 TB", DiskKind::Hdd, "D:", 8000, 5100, "");
    } else if (profile == "intel") {
        cpu.model = "Intel(R) Core(TM) i9-14900K";
        cpu.socket = "LGA1700";
        cpu.l3_domains = {36 * 1024};
        add_cores(8, 2, CoreClass::Performance, 0, 32, 48, 2048, 1);
        add_cores(16, 1, CoreClass::Efficient, 0, 64, 32, 4096, 4);
        add_slot("DIMM_A1", "", 0, 0, "DIMM");
        add_slot("DIMM_A2", "DDR5", 16384, 5600, "DIMM");
        add_slot("DIMM_B1", "", 0, 0, "DIMM");
        add_slot("DIMM_B2", "DDR5", 16384, 5600, "DIMM");
        add_gpu("Intel(R) Arc(TM) B580 Graphics", GpuVendor::Intel, GpuKind::Discrete, 12288, "PCIe Gen4 x8");
        add_drive("Örnek NVMe SSD 1 TB", DiskKind::Nvme, "C:", 1000, 480, "PCIe Gen4 x4");
        add_drive("Örnek SATA SSD 1 TB", DiskKind::SataSsd, "D:", 1000, 730, "");
    } else if (profile == "laptop") {
        snapshot_.form = BoardForm::Laptop;
        cpu.model = "Intel(R) Core(TM) Ultra 7 155H";
        cpu.l3_domains = {24 * 1024};
        add_cores(6, 2, CoreClass::Performance, 0, 64, 48, 2048, 1);
        add_cores(8, 1, CoreClass::Efficient, 0, 64, 32, 2048, 4);
        add_cores(2, 1, CoreClass::LowPower, -1, 64, 32, 2048, 2);
        for (const char* label : {"Kanal A", "Kanal B", "Kanal C", "Kanal D"}) add_slot(label, "LPDDR5X", 8192, 7467, "");
        add_gpu("Intel(R) Arc(TM) Graphics", GpuVendor::Intel, GpuKind::Integrated, 16384, "");
        add_drive("Örnek NVMe SSD 1 TB", DiskKind::Nvme, "C:", 1000, 390, "PCIe Gen4 x4");
    } else if (profile == "laptop-iris") {
        snapshot_.form = BoardForm::Laptop;
        cpu.model = "11th Gen Intel(R) Core(TM) i5-1135G7 @ 2.40GHz";
        cpu.l3_domains = {8 * 1024};
        add_cores(4, 2, CoreClass::Unknown, 0, 32, 48, 1280, 1);
        for (const char* label : {"DIMM A", "DIMM B"}) add_slot(label, "DDR4", 8192, 3200, "SODIMM");
        add_gpu("Intel(R) Iris(R) Xe Graphics", GpuVendor::Intel, GpuKind::Integrated, 8192, "");
        add_drive("Örnek NVMe SSD 512 GB", DiskKind::Nvme, "C:", 512, 300, "PCIe Gen3 x4");
        add_drive("Örnek HDD 1 TB", DiskKind::Hdd, "D:", 1000, 420, "");
    } else if (profile == "laptop-gtx") {
        snapshot_.form = BoardForm::Laptop;
        cpu.model = "Intel(R) Core(TM) i7-9750H CPU @ 2.60GHz";
        cpu.l3_domains = {12 * 1024};
        add_cores(6, 2, CoreClass::Unknown, 0, 32, 32, 256, 1);
        for (const char* label : {"DIMM A", "DIMM B"}) add_slot(label, "DDR4", 8192, 2667, "SODIMM");
        add_gpu("NVIDIA GeForce GTX 1660 Ti", GpuVendor::Nvidia, GpuKind::Discrete, 6144, "PCIe Gen3 x16");
        add_gpu("Intel(R) UHD Graphics 630", GpuVendor::Intel, GpuKind::Integrated, 8192, "");
        add_drive("Örnek NVMe SSD 512 GB", DiskKind::Nvme, "C:", 512, 350, "PCIe Gen3 x4");
        add_drive("Örnek NVMe SSD 1 TB", DiskKind::Nvme, "D:", 1000, 640, "PCIe Gen3 x4");
    } else if (profile == "gtx970") {
        cpu.model = "Intel(R) Core(TM) i5-4690 CPU @ 3.50GHz";
        cpu.socket = "LGA1150";
        cpu.l3_domains = {6 * 1024};
        add_cores(4, 1, CoreClass::Unknown, 0, 32, 32, 256, 1);
        add_slot("DIMM_A1", "", 0, 0, "DIMM");
        add_slot("DIMM_A2", "DDR3", 8192, 1600, "DIMM");
        add_slot("DIMM_B1", "", 0, 0, "DIMM");
        add_slot("DIMM_B2", "DDR3", 8192, 1600, "DIMM");
        add_gpu("NVIDIA GeForce GTX 970", GpuVendor::Nvidia, GpuKind::Discrete, 4096, "PCIe Gen3 x16");
        add_drive("Örnek SATA SSD 500 GB", DiskKind::SataSsd, "C:", 500, 310, "");
        add_drive("Örnek HDD 2 TB", DiskKind::Hdd, "D:", 2000, 1400, "");
    } else if (profile == "server") {
        snapshot_.form = BoardForm::Server;
        cpu.model = "AMD EPYC 7763 64-Core Processor";
        cpu.socket = "SP3";
        cpu.l3_domains.assign(8, 32 * 1024);
        for (int ccx = 0; ccx < 8; ++ccx) add_cores(8, 2, CoreClass::Unknown, ccx, 32, 32, 512, 1);
        for (const char* label : {"DIMM_A", "DIMM_B", "DIMM_C", "DIMM_D", "DIMM_E", "DIMM_F", "DIMM_G", "DIMM_H"}) {
            add_slot(label, "DDR4", 32768, 3200, "DIMM");
        }
        add_drive("Örnek NVMe SSD 2 TB", DiskKind::Nvme, "/", 2000, 300, "PCIe Gen4 x4");
        for (int i = 0; i < 4; ++i) add_drive("Örnek HDD 16 TB", DiskKind::Hdd, i == 0 ? "/srv" : "", 16000, i == 0 ? 9000 : 0, "");
    } else if (profile == "dual") {
        snapshot_.form = BoardForm::Server;
        cpu.model = "AMD EPYC 9354 32-Core Processor";
        cpu.socket = "SP5";
        cpu.sockets = 2;
        cpu.l3_domains.assign(16, 32 * 1024);
        for (int ccx = 0; ccx < 16; ++ccx) add_cores(4, 2, CoreClass::Unknown, ccx, 32, 32, 1024, 1, ccx / 8);
        for (const char* cpu_name : {"P1", "P2"}) {
            for (char channel = 'A'; channel <= 'L'; ++channel) {
                add_slot((std::string(cpu_name) + "-DIMM" + channel + "1").c_str(), "DDR5", 32768, 4800, "DIMM");
            }
        }
        for (int i = 0; i < 4; ++i) add_gpu("NVIDIA RTX 6000 Ada Generation", GpuVendor::Nvidia, GpuKind::Discrete, 49140, "PCIe Gen4 x16");
        for (GpuState& g : snapshot_.gpus) { // Not in the table: the counts come from the driver
            g.facts.cores = 18176;
            g.facts.arch = 8;
            g.facts.bus_bits = 384;
        }
        add_drive("Örnek NVMe SSD 4 TB", DiskKind::Nvme, "/", 4000, 900, "PCIe Gen4 x4");
        add_drive("Örnek NVMe SSD 8 TB", DiskKind::Nvme, "/data", 8000, 5200, "PCIe Gen4 x4");
    } else if (profile == "quad") {
        snapshot_.form = BoardForm::Server;
        cpu.model = "Intel(R) Xeon(R) Gold 6348H CPU @ 2.30GHz";
        cpu.socket = "LGA4189";
        cpu.sockets = 4;
        cpu.l3_domains.assign(4, 33 * 1024);
        for (int p = 0; p < 4; ++p) add_cores(24, 2, CoreClass::Unknown, p, 32, 32, 1024, 1, p);
        for (int p = 1; p <= 4; ++p) {
            for (int i = 1; i <= 6; ++i) {
                add_slot(("PROC " + std::to_string(p) + " DIMM " + std::to_string(i)).c_str(), "DDR4", 65536, 3200, "DIMM");
            }
        }
        add_drive("Örnek NVMe SSD 2 TB", DiskKind::Nvme, "/", 2000, 640, "PCIe Gen3 x4");
    } else if (profile == "unknown") {
        snapshot_.form = BoardForm::Unknown;
        cpu.model = "Bilinmeyen işlemci";
        cpu.topology_known = false;
        add_cores(12, 1, CoreClass::Unknown, -1, 0, 0, 0, 0);
        snapshot_.ram.total_mb = 24576;
        snapshot_.ram.empty_slots_known = false;
        add_gpu("Örnek X100 Hızlandırıcı", GpuVendor::Unknown, GpuKind::Discrete, 16384, "");
        add_drive("Örnek disk", DiskKind::Unknown, "", 512, 0, "");
    } else if (profile == "multi") {
        cpu.model = "AMD Ryzen 7 9700X 8-Core Processor";
        cpu.socket = "AM5";
        cpu.l3_domains = {32 * 1024};
        add_cores(8, 2, CoreClass::Unknown, 0, 32, 48, 1024, 1);
        add_slot("DIMM_A2", "DDR5", 32768, 6000, "DIMM");
        add_slot("DIMM_B2", "DDR5", 32768, 6000, "DIMM");
        add_gpu("AMD Radeon(TM) Graphics", GpuVendor::Amd, GpuKind::Integrated, 32768, "");
        add_gpu("NVIDIA GeForce RTX 4090", GpuVendor::Nvidia, GpuKind::Discrete, 24564, "PCIe Gen4 x8");
        add_gpu("NVIDIA GeForce RTX 4060", GpuVendor::Nvidia, GpuKind::Discrete, 8188, "PCIe Gen4 x8");
        snapshot_.gpus.back().facts.cores = 3072; // Not in the table: the counts come from the driver
        snapshot_.gpus.back().facts.arch = 8;
        snapshot_.gpus.back().facts.bus_bits = 128;
        add_drive("Örnek NVMe SSD 4 TB", DiskKind::Nvme, "C:", 4000, 1500, "PCIe Gen5 x4");
    } else { // nvidia
        cpu.model = "x86_64 8 çekirdekli işlemci (örnek)";
        cpu.l3_domains = {32 * 1024};
        add_cores(8, 2, CoreClass::Unknown, 0, 32, 32, 1024, 1);
        add_slot("DIMM_A1", "", 0, 0, "DIMM");
        add_slot("DIMM_A2", "DDR5", 16384, 6000, "DIMM");
        add_slot("DIMM_B1", "", 0, 0, "DIMM");
        add_slot("DIMM_B2", "DDR5", 16384, 6000, "DIMM");
        add_gpu("NVIDIA GeForce RTX 5070", GpuVendor::Nvidia, GpuKind::Discrete, 12288, "PCIe Gen4 x16");
        add_drive("Örnek NVMe SSD 1 TB", DiskKind::Nvme, "C:", 1000, 612, "PCIe Gen4 x4");
        add_drive("Örnek NVMe SSD 2 TB", DiskKind::Nvme, "D:", 2000, 1240, "PCIe Gen4 x4");
    }
}

void MockTelemetryProvider::select_gpu(int index) {
    if (index < 0 || index >= static_cast<int>(snapshot_.gpus.size())) return;
    snapshot_.gpu_index = index;
    snapshot_.gpu = snapshot_.gpus[static_cast<size_t>(index)];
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
            push_event(ComponentId::Ssd, EventSeverity::Notice, "Disk G/Ç yükü örneği başladı.");
            break;
        default:
            cpu_spike_ = ram_spike_ = gpu_spike_ = ssd_spike_ = 3.5;
            push_event(ComponentId::Motherboard, EventSeverity::Warning, "Full-system stress pulse triggered.");
            {
                static uint64_t mock_seq = 1;
                ProcessLaunchEvent ev;
                ev.seq_id = mock_seq++;
                ev.pid = 7720;
                ev.name = "chrome.exe";
                ev.rss_mb = 4650;
                ev.timestamp_sec = elapsed_;
                ev.is_live_capture = true;
                snapshot_.recent_launches.push_back(std::move(ev));
                if (snapshot_.recent_launches.size() > 8) {
                    snapshot_.recent_launches.erase(snapshot_.recent_launches.begin());
                }
            }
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
        c.kernel_pct = c.usage_pct * (0.20f + 0.05f * std::sin(static_cast<float>(elapsed_ + i)));
        c.irq_pct = std::clamp(c.usage_pct * 0.06f, 0.3f, 8.0f);
        c.user_pct = std::max(0.0f, c.usage_pct - c.kernel_pct - c.irq_pct);
        c.iowait_pct = {true, ssd_spike_ > 0.0 ? 8.0f : 1.2f};
        c.freq_mhz = {true, 2800.0f + (c.usage_pct / 100.0f) * 2400.0f};
        c.temp_c = {true, 41.0f + c.usage_pct * 0.42f + jitter(rng_) * 0.8f};
        cpu_sum += c.usage_pct;
    }
    snapshot_.cpu.procs_running = static_cast<uint32_t>(2 + snapshot_.cpu.total_usage_pct / 18.0f);
    snapshot_.cpu.procs_blocked = ssd_spike_ > 0.0 ? 2u : 0u;
    snapshot_.cpu.total_usage_pct = cpu_sum / static_cast<float>(snapshot_.cpu.cores.size());
    snapshot_.cpu.temp_c = {true, 43.0f + snapshot_.cpu.total_usage_pct * 0.44f};
    snapshot_.cpu.power_watts = {true, 22.0f + snapshot_.cpu.total_usage_pct * 1.15f};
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
    snapshot_.ram.hard_faults_per_sec = {true, ram_spike_ > 0.0 || ssd_spike_ > 0.0 ? 140.0f : 2.0f + std::abs(jitter(rng_)) * 3.0f};
    rebuild_ram_blocks();

    // --- GPU ---
    for (size_t i = 0; i < snapshot_.gpus.size(); ++i) {
        GpuState& g = snapshot_.gpus[i];
        const float base = 24.0f + 18.0f * std::sin(static_cast<float>(elapsed_ * 0.6 + 1.7 * static_cast<double>(i))) +
                           (gpu_spike_ > 0.0 ? 55.0f : 0.0f);
        const float use = std::clamp(base + jitter(rng_) * 4.0f, 4.0f, 100.0f);
        const bool card = !g.integrated();
        g.usage_pct = use;
        g.temp_c = 39.0f + use * 0.41f;
        g.power_watts = 18.0f + use * 2.1f;
        g.clock_mhz = static_cast<uint32_t>(900.0f + use * 16.0f);
        g.vram_used_mb = static_cast<uint32_t>(static_cast<float>(g.vram_total_mb) * std::clamp(0.12f + use * 0.0055f, 0.05f, 0.95f));
        g.has_usage = g.has_clock = g.has_vram_used = true;
        g.has_temp = g.has_power = card; // An integrated GPU has no sensor of its own
        GpuDetail& d = g.detail;
        d = {};
        d.decoder_pct = {true, 10.0f + 6.0f * std::sin(static_cast<float>(elapsed_ * 0.4))};
        d.encoder_pct = {true, 0.0f};
        if (g.vendor == GpuVendor::Nvidia) {
            d.jpeg_pct = d.ofa_pct = {true, 0.0f};
            d.pcie_rx_mb_s = {true, 40.0f + use * 18.0f};
            d.pcie_tx_mb_s = {true, 15.0f + use * 5.0f};
            d.video_clock_mhz = {true, 1700.0f};
        } else {
            d.copy_pct = {true, use * 0.1f};
        }
        if (card) {
            d.mem_util_pct = {true, use * 0.45f};
            d.mem_clock_mhz = {true, 2500.0f};
            d.power_limit_w = {true, 250.0f};
        }
    }
    finalize_gpus(snapshot_);

    // --- SSD ---
    float ssd_burst = ssd_spike_ > 0.0 ? 1.0f : 0.0f;
    snapshot_.ssd.read_mb_s = std::max(0.0f, 45.0f + 60.0f * std::max(0.0f, std::sin(static_cast<float>(elapsed_ * 1.1))) + ssd_burst * 2400.0f + jitter(rng_) * 18.0f);
    snapshot_.ssd.write_mb_s = std::max(0.0f, 22.0f + 35.0f * std::max(0.0f, std::cos(static_cast<float>(elapsed_ * 0.85))) + ssd_burst * 1600.0f + jitter(rng_) * 12.0f);
    snapshot_.ssd.active_pct = std::min(100.0f, (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s) / 50.0f);
    snapshot_.ssd.iops = static_cast<uint32_t>((snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s) * 42.0f);
    snapshot_.ssd.queue_depth = static_cast<uint32_t>(1 + (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s) / 140.0f);
    snapshot_.ssd.temp_c = {true, 37.0f + std::min(32.0f, (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s) * 0.008f)};

    for (size_t i = 0; i < snapshot_.ssd.drives.size(); ++i) { // First drive carries most of the load
        SsdDriveInfo& d = snapshot_.ssd.drives[i];
        const float share = snapshot_.ssd.drives.size() == 1 ? 1.0f : i == 0 ? 0.8f : 0.2f / static_cast<float>(snapshot_.ssd.drives.size() - 1);
        d.read_mb_s = snapshot_.ssd.read_mb_s * share;
        d.write_mb_s = snapshot_.ssd.write_mb_s * share;
        d.active_pct = snapshot_.ssd.active_pct * share;
    }

    // --- Chipset / VRM ---
    ChipsetState& board = snapshot_.chipset;
    board.vrm_temp_c = {true, 42.0f + snapshot_.cpu.power_watts.value * 0.22f};
    board.pch_temp_c = {true, 40.0f + snapshot_.ssd.temp_c.value * 0.25f};
    board.fan_cpu_rpm = {true, 850.0f + snapshot_.cpu.temp_c.value * 14.0f};
    board.fan_case_rpm = {true, 700.0f + board.pch_temp_c.value * 9.0f};
    if (snapshot_.backend_name.find(": unknown)") != std::string::npos) { // The example of a system that tells little
        board = {};
        snapshot_.cpu.temp_c = snapshot_.cpu.power_watts = snapshot_.ssd.temp_c = snapshot_.ram.hard_faults_per_sec = {};
        for (CpuCoreMetrics& c : snapshot_.cpu.cores) c.freq_mhz = c.temp_c = c.iowait_pct = {};
    }

    // Periodic ambient events
    if (event_cooldown_ <= 0.0) {
        if (snapshot_.cpu.temp_c.value > 78.0f) {
            push_event(ComponentId::Cpu, EventSeverity::Warning, "İşlemci sıcaklığı 78 °C üstünde.");
            event_cooldown_ = 4.0;
        } else if (snapshot_.ram.page_faults_per_sec > 15000) {
            push_event(ComponentId::Ram, EventSeverity::Notice, "Sayfa hatası hızı yüksek.");
            event_cooldown_ = 4.0;
        } else if (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s > 1500.0f) {
            push_event(ComponentId::Ssd, EventSeverity::Notice, "Disk trafiği yüksek.");
            event_cooldown_ = 4.0;
        }
    }
}

void MockTelemetryProvider::rebuild_ram_blocks() {
    build_symbolic_ram_blocks(snapshot_.ram, kRamBlockCount);
}

#if !defined(__linux__) && !defined(_WIN32)
std::unique_ptr<ITelemetryProvider> create_telemetry_provider(bool /*force_mock*/, const std::string& mock_profile) {
    return std::make_unique<MockTelemetryProvider>(mock_profile);
}
#endif

} // namespace mb
