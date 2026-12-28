#pragma once

#include "core/gpu_model.hpp"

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

enum class AluOp : uint8_t {
    Add = 0,
    Sub,
    And,
    Or,
    Xor,
    Shl
};

inline const char* alu_op_name(AluOp op) {
    switch (op) {
        case AluOp::Add: return "ADD (A + B)";
        case AluOp::Sub: return "SUB (A - B)";
        case AluOp::And: return "AND (A & B)";
        case AluOp::Or:  return "OR  (A | B)";
        case AluOp::Xor: return "XOR (A ^ B)";
        case AluOp::Shl: return "SHL (A << 1)";
        default:         return "ADD";
    }
}

struct DigitalLogicSim {
    bool manual_mode = false;     // false = driven by live CPU load, true = manual Step-Clock
    uint8_t input_a = 5;          // 4-bit (0..15)
    uint8_t input_b = 3;          // 4-bit (0..15)
    AluOp op = AluOp::Add;
    uint8_t result = 8;           // 4-bit output
    bool flag_zero = false;       // ZF
    bool flag_carry = false;      // CF
    bool flag_sign = false;       // SF
    bool flag_overflow = false;   // OF
    uint8_t fa_carries = 0;       // bit k = carry-out of FA_k
    uint8_t fa_sums = 0;          // bit k = sum of FA_k
    uint8_t cin_forced = 0;       // bit k = the carry-in of FA_k is set by hand
    uint8_t cin_forced_value = 0; // bit k = the value it is set to
    // 4 architectural 8-bit registers (RAX, RBX, RIP, RSP) for Register File D-Flip-Flop view
    uint8_t regs[4] = {0x5A, 0x3C, 0xA4, 0xF0};
    bool clk_high = false;
    uint64_t cycle_count = 0;
    // Level 5 single Full Adder & single D-Flip-Flop manual/live bits
    int inspected_bit = 0;        // 0..3 for Full Adder, 0..7 for D-Flip-Flop
    int inspected_reg = 0;        // 0..3 (RAX/RBX/RIP/RSP)
    bool ff_d = true;
    bool ff_q = true;

    // What the chain delivers to FA_k: the carry of the bit before, or the +1 of a subtraction for FA_0
    bool chain_carry_in(int bit) const { return bit == 0 ? op == AluOp::Sub : ((fa_carries >> (bit - 1)) & 1u) != 0; }
    bool carry_in_forced(int bit) const { return ((cin_forced >> bit) & 1u) != 0; }
    bool carry_in(int bit) const { return carry_in_forced(bit) ? ((cin_forced_value >> bit) & 1u) != 0 : chain_carry_in(bit); }
    // Flips the carry-in of FA_k by hand. Back at the value of the chain it follows the chain again.
    void toggle_carry_in(int bit) {
        const bool next = !carry_in(bit);
        const auto mask = static_cast<uint8_t>(1u << bit);
        cin_forced = static_cast<uint8_t>(next != chain_carry_in(bit) ? cin_forced | mask : cin_forced & ~mask);
        cin_forced_value = static_cast<uint8_t>(next ? cin_forced_value | mask : cin_forced_value & ~mask);
        manual_mode = true;
    }
    void release_carry_in() { cin_forced = cin_forced_value = 0; }
};

enum class MmuScenario : uint8_t {
    TlbHit = 0,    // Fast path (~1 cycle): VA -> TLB Hit -> Physical Frame
    TlbMiss = 1,   // Page Walk (~40 cycles): VA -> TLB Miss -> PML4 -> PDPT -> PD -> PT (P=1) -> RAM
    PageFault = 2  // Disk Trap (~100,000 cycles): VA -> TLB Miss -> PT (P=0) -> OS Trap -> NVMe SSD -> RAM -> TLB
};

struct MmuSimState {
    bool manual_mode = false;
    MmuScenario scenario = MmuScenario::TlbHit;
    int process_index = 0;
    std::string process_name = "chrome.exe";
    uint32_t pid = 0;
    uint64_t cr3_phys = 0x00000001A4200000ULL;
    uint64_t virtual_addr = 0x00007FF6A23418B0ULL;
    uint16_t pml4_idx = 0;
    uint16_t pdpt_idx = 0;
    uint16_t pd_idx = 0;
    uint16_t pt_idx = 0;
    uint16_t page_offset = 0;
    uint64_t phys_frame = 0x000000000024B810ULL;
    uint64_t phys_addr = 0;
    bool tlb_hit = true;
    bool page_present = true;
    int ram_block_idx = 0;
    int selected_node = -1; // 0=VA, 1=TLB, 2=PML4, 3=PDPT, 4=PD, 5=PT, 6=PHYS_RAM, 7=SSD_SWAP
    float anim_progress = 0.0f; // 0..1 continuous signal wave through active path
    uint64_t tlb_hits = 142;
    uint64_t tlb_misses = 16;
    uint64_t page_faults = 2;
};

inline void decode_mmu_address(MmuSimState& m) {
    m.pml4_idx    = static_cast<uint16_t>((m.virtual_addr >> 39) & 0x1FFULL);
    m.pdpt_idx    = static_cast<uint16_t>((m.virtual_addr >> 30) & 0x1FFULL);
    m.pd_idx      = static_cast<uint16_t>((m.virtual_addr >> 21) & 0x1FFULL);
    m.pt_idx      = static_cast<uint16_t>((m.virtual_addr >> 12) & 0x1FFULL);
    m.page_offset = static_cast<uint16_t>(m.virtual_addr & 0xFFFULL);
    m.phys_addr   = (m.phys_frame << 12) | static_cast<uint64_t>(m.page_offset);
    m.tlb_hit      = (m.scenario == MmuScenario::TlbHit);
    m.page_present = (m.scenario != MmuScenario::PageFault);
}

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
    Application,
    HotFault // Recently allocated / page-faulted block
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
    float iowait_pct = 0.0f;      // Waiting on I/O %
    float freq_mhz = 0.0f;        // e.g. 3600.0
    bool freq_simulated = false;  // Derived from load because the real clock is not readable
    float temp_c = 0.0f;          // per-core or package fallback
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
    float package_temp_c = 0.0f;
    float power_watts = 0.0f;
    uint64_t context_switches_per_sec = 0;
    uint64_t interrupts_per_sec = 0;
    bool temp_simulated = false;
    bool power_simulated = true;  // No backend can read CPU power yet; it is derived from load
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
    uint64_t rss_mb = 0;
    int block_start = -1;
    int block_count = 0;
    uint8_t color_r = 56;
    uint8_t color_g = 189;
    uint8_t color_b = 248;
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
    uint64_t page_faults_per_sec = 0;
    float bandwidth_gbps = 0.0f;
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
    float temp_c = 0.0f;
    float health_pct = 100.0f;
    bool temp_simulated = false;
    std::vector<SsdDriveInfo> drives;
};

struct ChipsetState {
    float vrm_temp_c = 0.0f;
    float pch_temp_c = 0.0f;
    uint32_t fan_cpu_rpm = 0;
    uint32_t fan_case_rpm = 0;
    float pcie_bus_activity = 0.0f; // 0..1 normalized
    bool simulated = false;         // CPU fan speed is estimated
    bool board_simulated = true;    // VRM/PCH temperature and case fan: no backend can read them yet
};

enum class AppWorkloadProfile : uint8_t {
    LightweightGui = 0,   // Notepad, Calc, Explorer -> Small RAM, 1 Core, 2D DWM blit
    MultiProcBrowser = 1, // Chrome, Edge, VS Code, Discord -> Heavy RAM, Multi-Core + L3 + MMU/TLB, GPU Compositor
    HeavyGpu3D = 2,       // Games, Blender, OBS, 3D engines -> Massive DMA, Multi-Core FPU/SIMD, Full 12-Bank VRAM
    CliComputeDaemon = 3  // Compilers, Python, WSL, Daemons -> Pure SSD/RAM/Multi-Core ALU, NO GPU stage!
};

inline const char* workload_profile_badge(AppWorkloadProfile p) {
    switch (p) {
        case AppWorkloadProfile::LightweightGui:   return "hafif pencere uygulaması";
        case AppWorkloadProfile::MultiProcBrowser: return "çok süreçli / tarayıcı";
        case AppWorkloadProfile::HeavyGpu3D:       return "3D / GPU yoğun";
        case AppWorkloadProfile::CliComputeDaemon: return "komut satırı / hesaplama";
        default:                                   return "APP";
    }
}

enum class LifecycleStage : uint8_t {
    DiskRead = 0,     // 1. NVMe SSD -> PCIe x4 -> I/O Die (PCIe Root) -> IMC DMA -> RAM
    RamAlloc = 1,     // 2. OS Loader, Virtual Memory & RAM Allocation
    CpuSchedule = 2,  // 3. OS Scheduler, Context Switch & L3/L2 Cache Fetch
    CpuExecute = 3,   // 4. Core Execution Pipeline (Profile-specific units!)
    GpuPresent = 4,   // 5. PCIe -> GPU VRAM Render (skipped for CLI/Compute!)
    Running = 5       // 6. Steady-State Running Process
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

inline const char* lifecycle_stage_title(LifecycleStage s) {
    switch (s) {
        case LifecycleStage::DiskRead:    return "Disk -> I/O -> IMC DMA Transfer";
        case LifecycleStage::RamAlloc:    return "OS Loader & RAM Page Allocation";
        case LifecycleStage::CpuSchedule: return "OS Scheduler & L3/L2 Cache Fetch";
        case LifecycleStage::CpuExecute:  return "CPU Core Pipeline Execution";
        case LifecycleStage::GpuPresent:  return "GPU Present";
        case LifecycleStage::Running:     return "Steady-State Live Execution";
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

inline AppWorkloadProfile classify_exe_profile(const std::string& raw, uint64_t rss_mb = 0) {
    std::string b = normalize_exe_base(raw);
    auto has = [&](const char* sub) { return b.find(sub) != std::string::npos; };

    // 1. CLI / Compiler / Compute / VM Daemons (No GPU rendering pipeline!)
    if (has("clang") || has("gcc") || has("g++") || has("cmake") || has("ninja") ||
        has("python") || has("node") || has("vmmem") || has("wsl") || has("docker") ||
        has("rustc") || has("cargo") || has("git") || has("bash") || has("ssh") ||
        has("java") || has("dotnet") || has("msbuild") || has("mysql") || has("postgres")) {
        return AppWorkloadProfile::CliComputeDaemon;
    }

    // 2. Heavy 3D / Games / Video / GPU Workloads
    if (has("blender") || has("unreal") || has("unity") || has("obs") || has("furmark") ||
        has("valorant") || has("cs2") || has("elden") || has("cyberpunk") || has("gta") ||
        has("minecraft") || has("fortnite") || has("apex") || has("dota") || has("league") ||
        has("r5apex") || has("witcher") || has("premiere") || has("davinci") || has("resolve") ||
        has("osproject")) {
        return AppWorkloadProfile::HeavyGpu3D;
    }

    // 3. Multi-Process Browsers, Electron Apps & Heavy IDEs
    if (has("chrome") || has("msedge") || has("firefox") || has("brave") || has("opera") ||
        has("code.exe") || has("cursor") || has("discord") || has("spotify") || has("teams") ||
        has("slack") || has("electron") || has("steam") || has("devenv") || has("idea") ||
        has("clion") || rss_mb >= 900) {
        return AppWorkloadProfile::MultiProcBrowser;
    }

    // 4. Lightweight 2D Desktop GUI Utilities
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
    std::deque<MotherboardEvent> events;
    std::vector<ProcessLaunchEvent> recent_launches;
};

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
