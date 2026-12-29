#pragma once

#include "core/digital_logic.hpp"
#include "core/gpu_model.hpp"
#include "core/mmu.hpp"

#include <cstdint>
#include <deque>
#include <initializer_list>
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
    Chipset,
    VrmHeatsink,
    VrmChokes,
    VrmCapacitors,
    CmosBattery,
    PowerAtx24,
    PowerEps8,
    RearIo,
    SataPort,
    PcieSlot,
    BusDdr,
    BusPcieGpu,
    BusPcieNvme,
    BusDmi,
    CpuCore,
    AluInternals,
    RegisterInternals,
    MmuInternals,
    FullAdderGates,
    FlipFlopGates,
    CpuL3Cache,
    CpuImc,
    CpuPcieRoot,
    GpuSm,
    AudioCodec,
    AudioCapacitor,
    BiosRom,
    PostDebugLed,
    MemoryPath, // Explains the von Neumann bottleneck between CPU and RAM
    Battery,    // Laptops only, as the ones below
    CoolingFan,
    WlanCard,
    EmbeddedController,
    ChipCapacitor, // Small parts that fill the board, see scene/board_model.hpp
    ChipResistor,
    SmallChip,
    PowerCoil,
    CanCapacitor,
    FanHeader,
    PinHeader,
    RamChip,  // Inside of the memory and of an SSD, see core/memory_inside.hpp
    RamBank,
    RamCell,
    SsdController,
    SsdNand,
    SsdBlock,
    SsdCell,
    Last = SsdCell
};

enum class CoreSubUnit {
    None = 0,
    ControlUnit,   // Fetch, Decode, Branch Predictor
    Alu,           // Integer Arithmetic & Logic Unit
    FpuSimd,       // Floating-Point & AVX/SIMD Vector Unit
    Registers,     // General Purpose & Vector Register File
    MmuTlb,        // Memory Management Unit & TLB
    L1Instruction, // L1i Cache
    L1Data,        // L1d Cache
    L2Cache,       // Private Unified L2 Cache
    LocalApic      // Interrupt & Timer Controller (IRQ)
};

inline const char* core_subunit_name(CoreSubUnit u) {
    switch (u) {
        case CoreSubUnit::ControlUnit:   return "Control Unit";
        case CoreSubUnit::Alu:           return "ALU";
        case CoreSubUnit::FpuSimd:       return "FPU / SIMD";
        case CoreSubUnit::Registers:     return "Yazmaçlar";
        case CoreSubUnit::MmuTlb:        return "MMU ve TLB";
        case CoreSubUnit::L1Instruction: return "L1i önbelleği";
        case CoreSubUnit::L1Data:        return "L1d önbelleği";
        case CoreSubUnit::L2Cache:       return "L2 önbelleği";
        case CoreSubUnit::LocalApic:     return "Local APIC";
        default:                         return "Core Overview";
    }
}

inline const char* component_name(ComponentId id) {
    switch (id) {
        case ComponentId::Motherboard:   return "Anakart";
        case ComponentId::Cpu:           return "CPU";
        case ComponentId::Ram:           return "RAM";
        case ComponentId::Gpu:           return "GPU";
        case ComponentId::Ssd:           return "Disk";
        case ComponentId::Chipset:       return "Yonga seti";
        case ComponentId::VrmHeatsink:   return "VRM soğutucusu";
        case ComponentId::VrmChokes:     return "VRM bobini";
        case ComponentId::VrmCapacitors: return "VRM kapasitörü";
        case ComponentId::CmosBattery:   return "CMOS pili";
        case ComponentId::PowerAtx24:    return "24 pin ATX girişi";
        case ComponentId::PowerEps8:     return "8 pin EPS girişi";
        case ComponentId::RearIo:        return "Arka G/Ç paneli";
        case ComponentId::SataPort:      return "SATA portu";
        case ComponentId::PcieSlot:      return "İkincil PCIe yuvası";
        case ComponentId::BusDdr:        return "Bellek yolu";
        case ComponentId::BusPcieGpu:    return "GPU yolu";
        case ComponentId::BusPcieNvme:   return "Disk yolu";
        case ComponentId::BusDmi:            return "Yonga seti yolu";
        case ComponentId::CpuCore:           return "CPU çekirdeği";
        case ComponentId::AluInternals:      return "ALU devresi";
        case ComponentId::RegisterInternals: return "Yazmaçlar";
        case ComponentId::MmuInternals:      return "MMU / TLB";
        case ComponentId::FullAdderGates:    return "Full Adder";
        case ComponentId::FlipFlopGates:     return "D flip-flop";
        case ComponentId::CpuL3Cache:        return "L3 önbelleği";
        case ComponentId::CpuImc:            return "Bellek denetleyicisi";
        case ComponentId::CpuPcieRoot:       return "PCIe Root Complex";
        case ComponentId::GpuSm:             return "Tek hesap birimi";
        case ComponentId::AudioCodec:        return "Ses kodeği";
        case ComponentId::AudioCapacitor:    return "Ses kapasitörü";
        case ComponentId::BiosRom:           return "BIOS yongası";
        case ComponentId::PostDebugLed:      return "POST göstergesi";
        case ComponentId::MemoryPath:        return "Von Neumann darboğazı";
        case ComponentId::Battery:           return "Pil";
        case ComponentId::CoolingFan:        return "Fan ve ısı boruları";
        case ComponentId::WlanCard:          return "Kablosuz ağ kartı";
        case ComponentId::EmbeddedController: return "Gömülü denetleyici";
        case ComponentId::ChipCapacitor:     return "Seramik kondansatör";
        case ComponentId::ChipResistor:      return "Direnç";
        case ComponentId::SmallChip:         return "Küçük yonga";
        case ComponentId::PowerCoil:         return "Bobin";
        case ComponentId::CanCapacitor:      return "Silindir kondansatör";
        case ComponentId::FanHeader:         return "Fan konnektörü";
        case ComponentId::PinHeader:         return "Pinli konnektör";
        case ComponentId::RamChip:           return "Bellek yongası";
        case ComponentId::RamBank:           return "Bellek bankı";
        case ComponentId::RamCell:           return "Bellek hücresi";
        case ComponentId::SsdController:     return "SSD denetleyicisi";
        case ComponentId::SsdNand:           return "NAND yongası";
        case ComponentId::SsdBlock:          return "Flash bloğu";
        case ComponentId::SsdCell:           return "Flash hücresi";
        default:                             return "None";
    }
}

enum class RamBlockKind : uint8_t {
    Free = 0,
    Kernel,
    PageCache,
    Application
};

// Hybrid processors mix core types. Unknown = the OS makes no difference between the cores.
enum class CoreClass : uint8_t { Unknown = 0, Performance, Efficient, LowPower };

inline const char* core_class_name(CoreClass c) {
    switch (c) {
        case CoreClass::Performance: return "P çekirdeği";
        case CoreClass::Efficient:   return "E çekirdeği";
        case CoreClass::LowPower:    return "LP-E çekirdeği";
        default:                     return "Çekirdek";
    }
}

// One entry per logical thread, the unit the OS measures
struct CpuCoreMetrics {
    int id = 0;
    int core = -1;                // Physical core this thread belongs to, -1 = unknown
    int smt = 0;                  // 0 = first thread of its core, 1 = second
    int socket = 0;               // Processor on the board, 0 on ordinary machines
    int l3 = -1;                  // Index into CpuState::l3_domains, -1 = none or unknown
    CoreClass kind = CoreClass::Unknown;
    uint32_t l1d_kb = 0;          // Of this core, 0 = not reported
    uint32_t l1i_kb = 0;
    uint32_t l2_kb = 0;           // Size of the L2 this core uses
    int l2_shared_by = 0;         // Physical cores using that L2, 0 = not reported
    float usage_pct = 0.0f;       // 0..100 total active
    float user_pct = 0.0f;        // User-space execution %
    float kernel_pct = 0.0f;      // OS kernel / syscall %
    float irq_pct = 0.0f;         // Hardware + software IRQ %
    Metric iowait_pct;            // Idle with a disk request open; Windows has no such counter
    Metric freq_mhz;              // Average over the time the core was awake
    Metric temp_c;                // This core's own sensor, not the one of the package
};

struct CpuState {
    std::string model = "İşlemci";
    std::string socket;           // Empty = not reported
    int sockets = 1;              // Processors on the board; the counts below add up all of them
    uint32_t physical_cores = 0;
    uint32_t logical_threads = 0;
    uint32_t max_clock_mhz = 0;
    uint32_t l2_cache_kb = 0;
    uint32_t l3_cache_kb = 0;
    uint32_t procs_running = 0;
    uint32_t procs_blocked = 0;
    bool queue_known = true;      // The two above; only Linux counts them
    int ready_threads = -1;       // Windows: threads waiting for a processor, -1 = not read
    bool os_counters_known = true; // Context switches and interrupts below belong to this machine
    float total_usage_pct = 0.0f;
    Metric temp_c;                // Of the package
    Metric power_watts;           // Of the package, as its own energy counter tells
    uint64_t context_switches_per_sec = 0;
    uint64_t interrupts_per_sec = 0;
    bool topology_known = false;  // core / smt / l3 below come from the OS
    bool kinds_inferred = false;  // P/E split worked out from the thread counts, not reported
    std::vector<uint32_t> l3_domains; // Size in KB of every separate L3; empty = none or unknown
    std::vector<CpuCoreMetrics> cores;
};

// "P3.2": performance core 3, second thread. "2:C70": core 70, on the second processor. "T07" when the OS does not tell which core a thread is on.
inline std::string cpu_thread_tag(const CpuState& cpu, int thread) {
    if (thread < 0 || static_cast<size_t>(thread) >= cpu.cores.size()) return "";
    const CpuCoreMetrics& c = cpu.cores[static_cast<size_t>(thread)];
    if (!cpu.topology_known || c.core < 0) return "T" + std::to_string(c.id);
    const char* kind = c.kind == CoreClass::Performance ? "P" : c.kind == CoreClass::Efficient ? "E"
                     : c.kind == CoreClass::LowPower ? "LP" : "C";
    bool smt = c.smt > 0;
    for (const CpuCoreMetrics& o : cpu.cores) smt = smt || (o.core == c.core && o.smt > 0);
    return (cpu.sockets > 1 ? std::to_string(c.socket + 1) + ":" : "") + kind + std::to_string(c.core) + (smt ? "." + std::to_string(c.smt + 1) : "");
}

struct RamSlotInfo {
    int slot_index = 0;
    bool populated = false;
    std::string label;        // e.g. "DIMM_A1"
    std::string manufacturer; // e.g. "Crucial Technology"
    std::string part_number;  // e.g. "CT16G56C46U5"
    std::string type;         // e.g. "DDR5"
    uint32_t size_mb = 0;
    uint32_t speed_mt = 0;
    std::string form;         // "DIMM", "SODIMM" or empty when not reported
    bool soldered = false;    // Memory chips on the board, no slot
    std::string bank;         // Second name of the slot, only used to find its processor
    bool placeholder = false; // Empty slot known by number only, without a name
    int socket = 0;           // Processor it belongs to, see assign_slot_sockets()
};

// Some boards give every slot the same name ("DIMM 0"): number those so they can be told apart
inline void number_repeated_labels(std::vector<RamSlotInfo>& slots) {
    const std::vector<RamSlotInfo> before = slots;
    for (size_t i = 0; i < slots.size(); ++i) {
        int same = 0, position = 0;
        for (size_t j = 0; j < before.size(); ++j) {
            if (before[j].label != before[i].label) continue;
            ++same;
            if (j <= i) ++position;
        }
        if (same > 1) slots[i].label += " (" + std::to_string(position) + ")";
    }
}

struct ProcessMemInfo {
    uint32_t pid = 0;
    std::string name;
    uint64_t rss_mb = 0;          // Working set: with the pages it shares with others
    Metric own_mb;                // Without them, so that several processes can be added up
    int block_start = -1;
    int block_count = 0;
    uint8_t color_r = 56;
    uint8_t color_g = 189;
    uint8_t color_b = 248;

    uint64_t memory_mb() const { return own_mb.valid ? static_cast<uint64_t>(own_mb.value + 0.5f) : rss_mb; }
};

struct RamBlock {
    RamBlockKind kind = RamBlockKind::Free;
    int process_index = -1;       // Index into RamState::processes, or -1
    int dimm_index = 0;           // Symbolic DIMM bank index
    uint64_t phys_offset_mb = 0;  // Symbolic physical start offset in MB
    uint64_t block_size_mb = 0;   // Size represented by this block in MB
};

struct RamState {
    uint64_t total_mb = 0;
    uint64_t used_mb = 0;
    uint64_t kernel_mb = 0;
    uint64_t cache_mb = 0;
    uint64_t free_mb = 0;
    uint64_t page_faults_per_sec = 0; // All of them; most are solved in memory, see core/mmu.hpp
    Metric hard_faults_per_sec;       // The ones that had to wait for a disk
    // Real slots only. Empty = the module list could not be read; nothing is made up in that case.
    std::vector<RamSlotInfo> slots;
    bool slot_sockets_known = true; // false: several processors, and the slot names do not tell which is whose
    bool empty_slots_known = false; // The board reported its slot count, so empty ones are listed
    std::vector<ProcessMemInfo> processes;
    // true: one entry per PID (Windows and WSL host list). false: an entry may stand for several processes.
    bool processes_per_pid = false;
    // 128 logical/symbolic physical blocks (16x8 grid across DIMMs)
    std::vector<RamBlock> blocks;
};

struct GpuState {
    std::string key;              // Stable id of the adapter for this run (PCI address, LUID)
    std::string model;
    std::string card_maker;      // Who built the card around the chip, "ASUS"; empty = not told
    GpuVendor vendor = GpuVendor::Unknown;
    GpuKind kind = GpuKind::None; // None = this machine has no GPU the OS lists
    GpuFacts facts;
    GpuSpec spec;                 // Set by finalize_gpus()
    std::string source;           // Who delivers the live values, e.g. "NVIDIA sürücüsü (NVML)"
    std::string pcie_link;        // Empty = not readable
    float usage_pct = 0.0f;
    float temp_c = 0.0f;
    float power_watts = 0.0f;
    uint32_t vram_total_mb = 0;   // Integrated GPUs: the system memory they may use
    uint32_t vram_used_mb = 0;
    uint32_t clock_mhz = 0;
    float fan_pct = 0.0f;         // share of the card's maximum fan speed
    uint32_t fan_rpm = 0;
    bool simulated = false;
    // false = the backend cannot read this value; show it as N/A, not as 0
    bool has_usage = false;
    bool has_temp = false;
    bool has_power = false;
    bool has_clock = false;
    bool has_vram_used = false;
    bool has_fan_pct = false;
    bool has_fan_rpm = false;
    GpuDetail detail; // Values that belong to single blocks of the die

    bool exists() const { return kind != GpuKind::None; }
    bool integrated() const { return kind == GpuKind::Integrated; }
    void clear_live() {
        usage_pct = temp_c = power_watts = fan_pct = 0.0f;
        vram_used_mb = clock_mhz = fan_rpm = 0;
        has_usage = has_temp = has_power = has_clock = has_vram_used = has_fan_pct = has_fan_rpm = false;
        detail = {};
    }
};

enum class DiskKind : uint8_t { Unknown = 0, Nvme, SataSsd, Hdd, Usb, Virtual };

inline const char* disk_kind_name(DiskKind k) {
    switch (k) {
        case DiskKind::Nvme:    return "NVMe SSD";
        case DiskKind::SataSsd: return "SATA SSD";
        case DiskKind::Hdd:     return "Sabit disk (HDD)";
        case DiskKind::Usb:     return "USB disk";
        case DiskKind::Virtual: return "Sanal disk";
        default:                return "Disk";
    }
}

struct SsdDriveInfo {
    int index = 0;
    std::string model;
    std::string interface_type; // e.g. "NVMe", "SCSI", "SATA"
    std::string volumes;        // e.g. "C:" or "D:, E:"
    uint64_t capacity_gb = 0;
    uint64_t used_gb = 0;
    float used_pct = 0.0f;
    float read_mb_s = 0.0f;
    float write_mb_s = 0.0f;
    float active_pct = 0.0f;
    uint32_t queue_depth = 0;
    std::string status = "OK";
    DiskKind kind = DiskKind::Unknown;
    std::string link;           // "PCIe Gen4 x4"; empty = not readable
    bool used_known = true;     // false = no mounted volume to ask for the fill level
};

struct SsdState {
    std::string model;          // Disk the summary values belong to; empty = no disk found
    std::string device_name;
    float read_mb_s = 0.0f;
    float write_mb_s = 0.0f;
    float active_pct = 0.0f; // Busy time of the busiest disk
    uint32_t iops = 0;
    uint32_t queue_depth = 0;
    Metric temp_c;
    std::vector<SsdDriveInfo> drives;
};

struct ChipsetState {
    // Only boards whose sensor chip the system has a driver for. Windows gives none of them to a program.
    Metric vrm_temp_c;
    Metric pch_temp_c;
    Metric fan_cpu_rpm;
    Metric fan_case_rpm;
};

// What watching costs: the program is part of the system it measures
struct SelfCost {
    Metric app_cpu_pct;    // Of the whole processor
    Metric helper_cpu_pct; // PowerShell processes that read Windows for the version under WSL
};

enum class AppWorkloadProfile : uint8_t {
    LightweightGui = 0,   // Also every name that is not known
    MultiProcBrowser = 1, // Browsers, Electron apps, large IDEs
    HeavyGpu3D = 2,       // Games, 3D and video tools
    CliComputeDaemon = 3  // Compilers, interpreters, servers: usually without a window
};

inline const char* workload_profile_badge(AppWorkloadProfile p) {
    switch (p) {
        case AppWorkloadProfile::LightweightGui:   return "pencere uygulaması";
        case AppWorkloadProfile::MultiProcBrowser: return "çok süreçli / tarayıcı";
        case AppWorkloadProfile::HeavyGpu3D:       return "3D / GPU yoğun";
        case AppWorkloadProfile::CliComputeDaemon: return "komut satırı / hesaplama";
        default:                                   return "APP";
    }
}

enum class LifecycleStage : uint8_t {
    DiskRead = 0,     // 1. Pages of the exe that are not in the page cache yet
    RamAlloc = 1,     // 2. Address space first, real memory page by page on first touch
    CpuSchedule = 2,  // 3. The scheduler gives its threads a core
    CpuExecute = 3,   // 4. Instructions run
    GpuPresent = 4,   // 5. Its picture; left out for programs without a window
    Running = 5       // 6. All of the above at once, from now on
};

inline const char* lifecycle_stage_short(LifecycleStage s) {
    switch (s) {
        case LifecycleStage::DiskRead:    return "Diskten okuma";
        case LifecycleStage::RamAlloc:    return "RAM ayırma";
        case LifecycleStage::CpuSchedule: return "CPU planlama";
        case LifecycleStage::CpuExecute:  return "Çekirdekte";
        case LifecycleStage::GpuPresent:  return "GPU'ya çizim";
        case LifecycleStage::Running:     return "Çalışıyor";
        default:                          return "Idle";
    }
}

inline std::string normalize_exe_base(const std::string& raw) {
    // Strip " (Nx)" instance count suffix and lowercase for reliable matching
    size_t paren = raw.find(" (");
    std::string base = (paren != std::string::npos) ? raw.substr(0, paren) : raw;
    for (char& ch : base) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return base;
}

// What kind of program this is, guessed from its name. The whole first word has to match, so that "obsidian"
// is not taken for "obs" or "digital" for "git".
inline AppWorkloadProfile classify_exe_profile(const std::string& raw) {
    std::string stem = normalize_exe_base(raw);
    if (stem.size() > 4 && stem.compare(stem.size() - 4, 4, ".exe") == 0) stem.resize(stem.size() - 4);
    auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    size_t end = 0;
    while (end < stem.size() && letter(stem[end])) ++end;
    const std::string word = stem.substr(0, end); // "python3" of "python3.12"
    while (end > 0 && stem[end - 1] >= '0' && stem[end - 1] <= '9') --end;
    const std::string bare = stem.substr(0, end); // "python"
    auto any = [&](std::initializer_list<const char*> names) {
        for (const char* n : names) {
            if (stem == n || word == n || bare == n) return true;
        }
        return false;
    };
    const std::string shipping = "-win64-shipping"; // How the Unreal Engine names finished games
    if (stem.size() > shipping.size() && stem.compare(stem.size() - shipping.size(), shipping.size(), shipping) == 0) return AppWorkloadProfile::HeavyGpu3D;

    if (stem == "docker desktop") return AppWorkloadProfile::MultiProcBrowser;
    if (any({"blender", "unrealeditor", "ue4editor", "unity", "obs", "furmark", "valorant", "cs2", "eldenring", "cyberpunk", "gta", "gtav",
             "minecraft", "fortniteclient", "r5apex", "dota", "leagueoflegends", "witcher", "resolve", "adobe premiere pro", "osprojectmotherboard"})) {
        return AppWorkloadProfile::HeavyGpu3D;
    }
    if (any({"clang", "clangd", "gcc", "g++", "cl", "link", "ld", "cc1plus", "cmake", "ninja", "make", "python", "pythonw", "node", "vmmem", "vmmemwsl",
             "wsl", "wslservice", "wslhost", "docker", "dockerd", "com.docker.backend", "rustc", "cargo", "go", "git", "bash", "sh", "zsh", "ssh", "sshd",
             "java", "dotnet", "msbuild", "mysqld", "postgres", "sqlservr", "powershell", "pwsh", "cmd"})) {
        return AppWorkloadProfile::CliComputeDaemon;
    }
    if (any({"chrome", "chromium", "msedge", "msedgewebview2", "firefox", "brave", "opera", "vivaldi", "code", "cursor", "discord", "spotify", "teams", "ms-teams",
             "slack", "electron", "steam", "steamwebhelper", "devenv", "idea", "clion", "pycharm", "rider", "obsidian", "claude", "notion"})) {
        return AppWorkloadProfile::MultiProcBrowser;
    }
    return AppWorkloadProfile::LightweightGui;
}

inline bool is_background_noise_exe(const std::string& raw) {
    std::string b = normalize_exe_base(raw);
    if (b.empty()) return true;
    static constexpr const char* kNoise[] = {
        "tasklist.exe", "powershell.exe", "conhost.exe", "cmd.exe",
        "svchost.exe", "wmiprvse.exe", "runtimebroker.exe",
        "backgroundtaskhost.exe", "searchprotocolhost.exe", "searchfilterhost.exe",
        "dllhost.exe", "smartscreen.exe", "audiodg.exe", "msmpeng.exe",
        "tiworker.exe", "trustedinstaller.exe", "msiexec.exe",
        "werfault.exe", "csrss.exe", "sihost.exe", "ctfmon.exe",
        "compattelrunner.exe", "musnotification.exe", "system",
        "registry", "memory compression"
    };
    for (const char* n : kNoise) {
        if (b == n) return true;
    }
    return false;
}

struct ProcessLaunchEvent {
    uint64_t seq_id = 0;
    uint32_t pid = 0;
    std::string name;
    uint64_t rss_mb = 0;
    double timestamp_sec = 0.0;
    bool is_live_capture = true;
};

struct ProcessLifecycleState {
    bool active = false;
    bool playing = true;
    bool looping = false;      // Not playing: repeat the stage chosen by hand. A plain pause stands still.
    bool camera_follow = false;
    bool auto_capture = true;
    bool auto_started = false; // Started by a launch in the background, not by the user
    bool is_live_capture = false;
    AppWorkloadProfile profile = AppWorkloadProfile::MultiProcBrowser;
    LifecycleStage stages[6] = {
        LifecycleStage::DiskRead, LifecycleStage::RamAlloc, LifecycleStage::CpuSchedule,
        LifecycleStage::CpuExecute, LifecycleStage::GpuPresent, LifecycleStage::Running
    };
    int stage_count = 6;
    int stage_index = 0;
    LifecycleStage stage = LifecycleStage::DiskRead;
    float stage_elapsed = 0.0f;
    float stage_duration = 4.4f;  // Seconds; follows the measured activity of the current stage
    std::string process_name;
    uint32_t pid = 0;
    uint64_t rss_mb = 0;
    int resolved_proc_index = -1; // Dynamically resolved every frame against snap.ram.processes
    int target_core = 0;
    int active_core_span = 1;     // From measured CPU when available, else guessed from the profile
    int gpu_vram_bank_target = 6; // From measured VRAM when available, else guessed from the profile
    int guessed_core_span = 1;
    int guessed_vram_banks = 6;
    bool gpu_seen = false;        // This trace has measured GPU use at least once
    bool has_pending_toast = false;
    ProcessLaunchEvent pending_toast{};
    float toast_timer = 0.0f;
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

// Shape of the machine. It decides which board parts are drawn.
enum class BoardForm : uint8_t { Unknown = 0, Desktop, Laptop, Server };

inline const char* board_form_name(BoardForm f) {
    switch (f) {
        case BoardForm::Desktop: return "masaüstü";
        case BoardForm::Laptop:  return "dizüstü";
        case BoardForm::Server:  return "sunucu";
        default:                 return "bilinmiyor";
    }
}

// SMBIOS chassis type (DMTF DSP0134, System Enclosure or Chassis Types)
inline BoardForm board_form_from_chassis(int type) {
    switch (type) {
        case 3: case 4: case 5: case 6: case 7: case 13: case 15: case 16: case 24: case 35: case 36:
            return BoardForm::Desktop;
        case 8: case 9: case 10: case 11: case 14: case 30: case 31: case 32:
            return BoardForm::Laptop;
        case 17: case 23: case 25: case 28: case 29:
            return BoardForm::Server;
        default: return BoardForm::Unknown;
    }
}

// Under WSL every live value except NVIDIA's comes from Windows, over a stream that can break
enum class HostLink : uint8_t {
    Live = 0, // Also every system that reads its own values
    Waiting,  // Just started, the first values are on their way
    Lost      // Nothing arrived for too long
};

inline constexpr double kHostFirstWaitSec = 15.0; // A cold PowerShell takes its time
inline constexpr double kHostStaleSec = 5.0;      // Values come once a second

// age_sec: since the last values, or since the start when none have come yet
inline HostLink host_link_state(bool any_values, double age_sec) {
    if (any_values) return age_sec <= kHostStaleSec ? HostLink::Live : HostLink::Lost;
    return age_sec <= kHostFirstWaitSec ? HostLink::Waiting : HostLink::Lost;
}

struct SystemSnapshot {
    std::string backend_name = "Unknown";
    std::string board_name = "okunamadı";
    std::string bios_version = "okunamadı";
    std::string audio_chip; // "Realtek ALC897"; empty = the machine does not tell, as for the two below
    std::string lan_chip;   // As its driver calls it
    std::string wlan_chip;
    BoardForm form = BoardForm::Unknown;
    double uptime_sec = 0.0;
    HostLink host_link = HostLink::Live; // Not Live: load, RAM and disk values are 0 and must not be shown
    CpuState cpu;
    RamState ram;
    std::vector<GpuState> gpus; // Every GPU the OS lists
    int gpu_index = -1;         // The one shown, -1 = none
    GpuState gpu;               // Copy of gpus[gpu_index]
    SsdState ssd;
    ChipsetState chipset;
    SelfCost self;
    std::deque<MotherboardEvent> events;
    std::vector<ProcessLaunchEvent> recent_launches;
};

// The whole system is made up (--mock), so every value in it is an example
inline bool is_example(const SystemSnapshot& snap) { return snap.backend_name.rfind("Simülasyon", 0) == 0; }

// Shown in place of a live CPU, RAM or disk value that is not there; nullptr when it is
inline const char* missing_text(const SystemSnapshot& snap) {
    switch (snap.host_link) {
        case HostLink::Waiting: return "ölçülüyor";
        case HostLink::Lost:    return "okunamıyor";
        default:                return nullptr;
    }
}

inline const char* missing_ram_text(const SystemSnapshot& snap) {
    const char* missing = missing_text(snap);
    return missing || snap.ram.total_mb > 0 ? missing : "okunamıyor"; // Used memory needs the total
}

// Drive the running system is on, 0 when it cannot be told
inline int system_drive_index(const SsdState& ssd) {
    for (size_t i = 0; i < ssd.drives.size(); ++i) {
        const std::string& v = ssd.drives[i].volumes;
        if (v.find("C:") != std::string::npos || v == "/" || v.rfind("/,", 0) == 0) return static_cast<int>(i);
    }
    return 0;
}

// Discrete card with the most memory, otherwise the first GPU; -1 when there is none
inline int default_gpu_index(const std::vector<GpuState>& gpus) {
    int best = -1;
    auto rank = [&](int i) {
        const GpuState& g = gpus[static_cast<size_t>(i)];
        return (g.kind == GpuKind::Discrete ? 1ull << 40 : 0ull) + g.vram_total_mb;
    };
    for (int i = 0; i < static_cast<int>(gpus.size()); ++i) {
        if (best < 0 || rank(i) > rank(best)) best = i;
    }
    return best;
}

// Call after every change of snap.gpus: resolves the chip structure and copies the shown GPU
inline void finalize_gpus(SystemSnapshot& snap) {
    for (GpuState& g : snap.gpus) g.spec = resolve_gpu_spec(g.model, g.vendor, g.kind, g.facts, snap.cpu.model);
    if (snap.gpu_index < 0 || snap.gpu_index >= static_cast<int>(snap.gpus.size())) {
        snap.gpu_index = default_gpu_index(snap.gpus);
    }
    snap.gpu = snap.gpu_index >= 0 ? snap.gpus[static_cast<size_t>(snap.gpu_index)] : GpuState{};
}

} // namespace mb
