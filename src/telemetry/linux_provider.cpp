#if defined(__linux__)

#include "telemetry/linux_provider.hpp"
#include "core/brands.hpp"
#include "core/process_diff.hpp"
#include "core/sockets.hpp"
#include "telemetry/background_provider.hpp"
#include "telemetry/mock_provider.hpp"
#include "telemetry/ram_mapper.hpp"
#include "telemetry/self_cost.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>

#include <unistd.h>

namespace fs = std::filesystem;

namespace mb {

namespace {
constexpr size_t kRamBlockCount = 128;
constexpr size_t kMaxEvents = 256; // Every PID start/exit is logged, so leave room for bursts
constexpr size_t kMaxRecentLaunches = 64;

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

std::string trim_str(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) ++start;
    return s.substr(start);
}

std::string run_pipe_cmd(const char* cmd) {
    std::string output;
    FILE* pipe = popen(cmd, "r");
    if (!pipe) return output;
    char buf[512];
    while (std::fgets(buf, sizeof(buf), pipe) != nullptr) {
        output += buf;
    }
    pclose(pipe);
    return output;
}

uint64_t parse_digits_u64(const std::string& s) {
    uint64_t val = 0;
    for (char ch : s) {
        if (std::isdigit(static_cast<unsigned char>(ch))) {
            val = val * 10 + static_cast<uint64_t>(ch - '0');
        }
    }
    return val;
}

std::vector<std::string> split_fields(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream is(s);
    std::string item;
    while (std::getline(is, item, '|')) out.push_back(trim_str(item));
    return out;
}

double to_double(const std::string& s) { return std::strtod(s.c_str(), nullptr); }

const char* smbios_memory_name(uint64_t type) {
    switch (type) {
        case 20: return "DDR";
        case 21: return "DDR2";
        case 24: return "DDR3";
        case 26: return "DDR4";
        case 27: return "LPDDR";
        case 28: return "LPDDR2";
        case 29: return "LPDDR3";
        case 30: return "LPDDR4";
        case 32: return "HBM";
        case 33: return "HBM2";
        case 34: return "DDR5";
        case 35: return "LPDDR5";
        case 36: return "HBM3";
        default: return ""; // Shown as "tür okunamıyor"
    }
}
} // namespace

LinuxTelemetryProvider::LinuxTelemetryProvider() {
    std::string version = read_first_line("/proc/version");
    is_wsl_ = (version.find("WSL") != std::string::npos || version.find("Microsoft") != std::string::npos);
    snapshot_.backend_name = is_wsl_
        ? "Linux WSL2 + Windows Host Telemetry"
        : "Linux Native (/proc + /sys + hwmon)";
    snapshot_.ram.blocks.resize(kRamBlockCount);
    detect_static_hardware();
    if (is_wsl_) { // The guest's own counters describe a small virtual machine, never this computer
        snapshot_.host_link = HostLink::Waiting;
        snapshot_.cpu.queue_known = false;
    }

    push_event(ComponentId::Motherboard, EventSeverity::Info,
               is_wsl_ ? "WSL2 kernel + Windows Host EXE/Hardware bridge attached."
                       : "Linux native telemetry attached (/proc, /sys, hwmon).");

    if (is_wsl_) {
        wsl_worker_ = std::thread(&LinuxTelemetryProvider::wsl_host_worker, this);
        wsl_perf_thread_ = std::thread(&LinuxTelemetryProvider::wsl_perf_worker, this);
        wsl_process_thread_ = std::thread(&LinuxTelemetryProvider::wsl_process_worker, this);
        wsl_gpu_thread_ = std::thread(&LinuxTelemetryProvider::wsl_gpu_worker, this);
    }
}

LinuxTelemetryProvider::~LinuxTelemetryProvider() {
    stop_worker_.store(true);
    if (wsl_worker_.joinable()) {
        wsl_worker_.join();
    }
    if (wsl_perf_thread_.joinable()) {
        wsl_perf_thread_.join();
    }
    if (wsl_process_thread_.joinable()) {
        wsl_process_thread_.join();
    }
    if (wsl_gpu_thread_.joinable()) {
        wsl_gpu_thread_.join();
    }
}

void LinuxTelemetryProvider::push_event(ComponentId source, EventSeverity severity, const std::string& msg) {
    snapshot_.events.push_front(MotherboardEvent{elapsed_, source, severity, msg});
    while (snapshot_.events.size() > kMaxEvents) {
        snapshot_.events.pop_back();
    }
}

void LinuxTelemetryProvider::detect_static_hardware() {
    hardware_.read_cpu(snapshot_.cpu);
    prev_core_ticks_.resize(snapshot_.cpu.cores.size());
    if (is_wsl_) return; // The guest only sees a virtual machine; the rest comes from Windows

    hardware_.read_board(snapshot_);
    hardware_.read_onboard(snapshot_);
    hardware_.read_ram(snapshot_.ram);
    assign_slot_sockets(snapshot_.ram, snapshot_.cpu.sockets);
    hardware_.read_drives(snapshot_.ssd);
    snapshot_.gpus = hardware_.read_gpus();
    finalize_gpus(snapshot_);
    if (snapshot_.ram.slots.empty()) {
        push_event(ComponentId::Ram, EventSeverity::Info, "Bellek modülleri okunamadı (udev'de dmi kaydı yok).");
    }
    for (const GpuState& g : snapshot_.gpus) push_event(ComponentId::Gpu, EventSeverity::Info, "GPU bulundu: " + g.model);
}

void LinuxTelemetryProvider::select_gpu(int index) {
    if (index < 0 || index >= static_cast<int>(snapshot_.gpus.size())) return;
    gpu_chosen_ = true;
    snapshot_.gpu_index = index;
    snapshot_.gpu = snapshot_.gpus[static_cast<size_t>(index)];
}

void LinuxTelemetryProvider::update_gpus() {
    const std::vector<GpuState> nvidia = nvml_.latest();
    const size_t before = snapshot_.gpus.size();
    if (!is_wsl_) {
        for (GpuState& g : snapshot_.gpus) hardware_.poll_gpu(g);
    } else {
        std::lock_guard<std::mutex> lock(host_mutex_);
        for (GpuState& g : snapshot_.gpus) {
            g.clear_live();
            const auto it = windows_gpu_.find(g.key);
            if (it != windows_gpu_.end()) apply_windows_gpu_counters(g, it->second);
        }
    }
    merge_nvidia_cards(snapshot_.gpus, nvidia);
    if (!gpu_chosen_ && snapshot_.gpus.size() != before) snapshot_.gpu_index = -1;
    finalize_gpus(snapshot_);
    want_windows_gpu_.store(is_wsl_ && snapshot_.gpu.exists() &&
                            !(snapshot_.gpu.vendor == GpuVendor::Nvidia && !nvidia.empty()));
}

// Windows does not hand its core layout to WSL. Windows numbers the threads of a core one after the
// other, so the totals are enough to pair them; the split into P and E cores is a deduction.
void LinuxTelemetryProvider::infer_wsl_topology() {
    CpuState& cpu = snapshot_.cpu;
    const uint32_t threads = host_hw_.cpu_logical_threads, cores = host_hw_.cpu_phys_cores;
    if (threads == 0 || cores == 0) return;
    const CpuState guest = cpu;
    uint64_t guest_l3 = 0;
    for (uint32_t kb : guest.l3_domains) guest_l3 += kb;
    // The guest's own view is right only when it was given the whole processor
    const bool guest_whole = guest.cores.size() == threads && guest.topology_known;
    const bool guest_l3_right = guest_whole && host_hw_.cpu_l3_kb > 0 && guest_l3 == host_hw_.cpu_l3_kb;

    cpu.cores.assign(threads, {});
    const bool plausible = threads >= cores && threads <= 2 * cores;
    const uint32_t doubled = plausible ? threads - cores : 0; // Cores that run two threads
    cpu.topology_known = plausible;
    cpu.kinds_inferred = doubled > 0 && doubled < cores;
    for (uint32_t i = 0; i < threads; ++i) {
        CpuCoreMetrics& c = cpu.cores[i];
        if (i < guest.cores.size() && guest_whole) c = guest.cores[i]; // Cache sizes
        c.id = static_cast<int>(i);
        c.core = !plausible ? -1 : static_cast<int>(i < 2 * doubled ? i / 2 : i - doubled);
        c.smt = plausible && i < 2 * doubled ? static_cast<int>(i % 2) : 0;
        c.kind = !cpu.kinds_inferred ? CoreClass::Unknown : i < 2 * doubled ? CoreClass::Performance : CoreClass::Efficient;
        if (!guest_l3_right) c.l3 = -1;
        if (cpu.kinds_inferred) c.l1d_kb = c.l1i_kb = c.l2_kb = 0, c.l2_shared_by = 0; // The guest shows every core alike
    }
    if (!guest_l3_right) cpu.l3_domains.clear();
    // Windows lists the processors one by one and numbers their threads in the same order
    std::vector<int> package;
    for (size_t p = 0; p < host_hw_.cpu_socket_threads.size(); ++p) {
        package.insert(package.end(), host_hw_.cpu_socket_threads[p], static_cast<int>(p));
    }
    assign_core_sockets(cpu, package);
}

void LinuxTelemetryProvider::wsl_host_worker() {
    // 1. One-time real Windows host hardware discovery via PowerShell CIM (single-quoted so /bin/sh preserves $)
    const char* ps_hw_cmd =
        "/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe -NoProfile -NonInteractive -Command '"
        "$b = Get-CimInstance Win32_BaseBoard | Select-Object -First 1; "
        "Write-Output (\"BOARD|\" + $b.Manufacturer + \" \" + $b.Product); "
        "$bio = Get-CimInstance Win32_BIOS | Select-Object -First 1; "
        "Write-Output (\"BIOS|\" + $bio.SMBIOSBIOSVersion); "
        "Get-CimInstance Win32_SoundDevice | ForEach-Object { Write-Output (\"SOUND|\" + $_.PNPDeviceID) }; "
        "Get-CimInstance Win32_NetworkAdapter -Filter \"PhysicalAdapter=TRUE\" | Where-Object { $_.PNPDeviceID -like \"PCI*\" } | ForEach-Object { Write-Output (\"NET|\" + $_.Name) }; "
        "Get-CimInstance Win32_SystemEnclosure | Select-Object -First 1 | ForEach-Object { Write-Output (\"CHASSIS|\" + $_.ChassisTypes[0]) }; "
        "$n = 0; Get-CimInstance Win32_PhysicalMemoryArray | Where-Object { $_.Use -eq 3 } | ForEach-Object { $n += $_.MemoryDevices }; "
        "Write-Output (\"SLOTS|\" + $n); "
        "Get-CimInstance Win32_Processor | ForEach-Object { $p = $_; "
        "Write-Output (\"CPU|\" + $p.Name + \"|\" + $p.SocketDesignation + \"|\" + $p.NumberOfCores + \"|\" + $p.NumberOfLogicalProcessors + \"|\" + $p.MaxClockSpeed + \"|\" + $p.L2CacheSize + \"|\" + $p.L3CacheSize) }; "
        "$cs = Get-CimInstance Win32_ComputerSystem | Select-Object -First 1; "
        "Write-Output (\"TOTALRAM|\" + [math]::Round($cs.TotalPhysicalMemory / 1MB)); "
        "Get-CimInstance Win32_PhysicalMemory | ForEach-Object { "
        "  Write-Output (\"DIMM|\" + $_.DeviceLocator + \"|\" + $_.Manufacturer + \"|\" + $_.PartNumber + \"|\" + $_.SMBIOSMemoryType + \"|\" + [math]::Round($_.Capacity / 1MB) + \"|\" + $(if ($_.ConfiguredClockSpeed) { $_.ConfiguredClockSpeed } else { $_.Speed }) + \"|\" + $_.FormFactor + \"|\" + $_.BankLabel) "
        "}; "
        "$pnp = @{}; $names = @(Get-CimInstance Win32_VideoController | ForEach-Object { $pnp[[string]$_.Name] = $_.PNPDeviceID; $_.Name }); "
        "Get-ItemProperty \"HKLM:\\SOFTWARE\\Microsoft\\DirectX\\*\" -ErrorAction SilentlyContinue | "
        "  Where-Object { $_.AdapterLuid -and $_.VendorId -ne 5140 -and $names -contains $_.Description } | Sort-Object AdapterLuid -Unique | ForEach-Object { "
        "  $l = [uint64]$_.AdapterLuid; "
        "  Write-Output (\"GPU|\" + (\"0x{0:x8}_0x{1:x8}\" -f [uint64][math]::Floor($l / 4294967296), ($l % 4294967296)) + \"|\" + $_.VendorId + \"|\" + "
        "    [math]::Round($_.DedicatedVideoMemory / 1MB) + \"|\" + [math]::Round($_.SharedSystemMemory / 1MB) + \"|\" + $_.Description + \"|\" + $pnp[[string]$_.Description]) "
        "}; "
        "$media = @{}; Get-CimInstance -Namespace root/Microsoft/Windows/Storage -ClassName MSFT_PhysicalDisk -ErrorAction SilentlyContinue | "
        "  ForEach-Object { $media[[string]$_.DeviceId] = [string]$_.BusType + \"|\" + $_.MediaType }; "
        "Get-CimInstance Win32_DiskDrive | Sort-Object Index | ForEach-Object { "
        "  $idx = $_.Index; $used = 0; $tot = 0; $vols = @(); "
        "  $parts = Get-CimAssociatedInstance -InputObject $_ -ResultClassName Win32_DiskPartition -ErrorAction SilentlyContinue; "
        "  foreach ($pt in $parts) { "
        "    $lds = Get-CimAssociatedInstance -InputObject $pt -ResultClassName Win32_LogicalDisk -ErrorAction SilentlyContinue; "
        "    foreach ($ld in $lds) { "
        "      if ($ld.Size -gt 0) { $vols += $ld.DeviceID; $tot += $ld.Size; $used += ($ld.Size - $ld.FreeSpace) } "
        "    } "
        "  }; "
        "  $volStr = ($vols -join \",\"); "
        "  Write-Output (\"DISK|\" + $idx + \"|\" + $_.Model + \"|\" + $_.InterfaceType + \"|\" + [math]::Round($_.Size / 1GB) + \"|\" + [math]::Round($used / 1GB) + \"|\" + $volStr + \"|\" + $_.Status + \"|\" + $media[[string]$idx]) "
        "}' 2>/dev/null";

    std::string hw_out = run_pipe_cmd(ps_hw_cmd);
    while (hw_out.empty() && !stop_worker_.load()) { // Windows did not answer at all
        wait_before_retry(10.0);
        if (!stop_worker_.load()) hw_out = run_pipe_cmd(ps_hw_cmd);
    }
    if (!hw_out.empty() && !stop_worker_.load()) {
        HostHardwareInfo parsed;
        std::istringstream iss(hw_out);
        std::string line;
        while (std::getline(iss, line)) {
            line = trim_str(line);
            if (line.rfind("BOARD|", 0) == 0) {
                parsed.board_name = trim_str(line.substr(6));
            } else if (line.rfind("BIOS|", 0) == 0) {
                parsed.bios_version = trim_str(line.substr(5));
            } else if (line.rfind("SOUND|", 0) == 0) {
                if (parsed.audio_chip.empty()) parsed.audio_chip = audio_codec_from_pnp(line.substr(6));
            } else if (line.rfind("NET|", 0) == 0) {
                std::string& chip = is_wireless_name(line) ? parsed.wlan_chip : parsed.lan_chip;
                if (chip.empty()) chip = trim_str(line.substr(4));
            } else if (line.rfind("CPU|", 0) == 0) {
                const auto f = split_fields(line.substr(4));
                if (f.size() >= 5) { // One line per socket
                    parsed.cpu_model = f[0];
                    parsed.cpu_socket = f[1];
                    parsed.cpu_phys_cores += static_cast<uint32_t>(parse_digits_u64(f[2]));
                    parsed.cpu_logical_threads += static_cast<uint32_t>(parse_digits_u64(f[3]));
                    parsed.cpu_socket_threads.push_back(static_cast<uint32_t>(std::min<uint64_t>(4096, parse_digits_u64(f[3]))));
                    parsed.cpu_max_mhz = static_cast<uint32_t>(parse_digits_u64(f[4]));
                    if (f.size() > 5) parsed.cpu_l2_kb += static_cast<uint32_t>(parse_digits_u64(f[5]));
                    if (f.size() > 6) parsed.cpu_l3_kb += static_cast<uint32_t>(parse_digits_u64(f[6]));
                }
            } else if (line.rfind("CHASSIS|", 0) == 0) {
                parsed.form = board_form_from_chassis(static_cast<int>(parse_digits_u64(line.substr(8))));
            } else if (line.rfind("SLOTS|", 0) == 0) {
                parsed.slot_count = static_cast<int>(parse_digits_u64(line.substr(6)));
            } else if (line.rfind("GPU|", 0) == 0) {
                const auto f = split_fields(line.substr(4));
                if (f.size() >= 5) {
                    GpuState g;
                    g.key = f[0];
                    g.model = f[4];
                    if (f.size() > 5) g.card_maker = card_maker_from_pnp(f[5]);
                    g.vendor = gpu_vendor_from_pci(static_cast<uint32_t>(parse_digits_u64(f[1])));
                    const uint32_t dedicated = static_cast<uint32_t>(to_double(f[2]));
                    g.kind = guess_gpu_kind(g.vendor, g.model, dedicated);
                    g.vram_total_mb = dedicated + (g.integrated() ? static_cast<uint32_t>(to_double(f[3])) : 0);
                    g.source = "Windows GPU sayaçları";
                    parsed.gpus.push_back(std::move(g));
                }
            } else if (line.rfind("TOTALRAM|", 0) == 0) {
                parsed.host_total_ram_mb = parse_digits_u64(line.substr(9));
            } else if (line.rfind("DIMM|", 0) == 0) {
                const auto f = split_fields(line.substr(5));
                if (f.size() >= 6) {
                    RamSlotInfo slot;
                    slot.slot_index = static_cast<int>(parsed.dimm_slots.size());
                    slot.populated = true;
                    slot.label = f[0];
                    slot.manufacturer = f[1];
                    slot.part_number = f[2];
                    slot.type = smbios_memory_name(parse_digits_u64(f[3]));
                    slot.size_mb = static_cast<uint32_t>(parse_digits_u64(f[4]));
                    slot.speed_mt = static_cast<uint32_t>(parse_digits_u64(f[5]));
                    const uint64_t form = f.size() > 6 ? parse_digits_u64(f[6]) : 0; // CIM numbering, not SMBIOS
                    slot.form = form == 8 ? "DIMM" : form == 12 ? "SODIMM" : "";
                    slot.soldered = slot.type.rfind("LPDDR", 0) == 0;
                    if (f.size() > 7) slot.bank = f[7];
                    parsed.dimm_slots.push_back(std::move(slot));
                }
            } else if (line.rfind("DISK|", 0) == 0) {
                const auto f = split_fields(line.substr(5));
                if (f.size() >= 7) {
                    SsdDriveInfo d;
                    d.index = static_cast<int>(parse_digits_u64(f[0]));
                    d.model = f[1];
                    d.interface_type = f[2];
                    d.capacity_gb = parse_digits_u64(f[3]);
                    d.used_gb = parse_digits_u64(f[4]);
                    d.used_pct = d.capacity_gb > 0
                        ? std::clamp(100.0f * static_cast<float>(d.used_gb) / static_cast<float>(d.capacity_gb), 0.0f, 100.0f)
                        : 0.0f;
                    d.volumes = f[5];
                    d.used_known = !d.volumes.empty();
                    d.status = f[6];
                    const uint64_t bus = f.size() > 7 ? parse_digits_u64(f[7]) : 0;    // MSFT_PhysicalDisk.BusType
                    const uint64_t medium = f.size() > 8 ? parse_digits_u64(f[8]) : 0; // 3 = HDD, 4 = SSD
                    const bool nvme_name = d.model.find("NVMe") != std::string::npos || d.model.find("NVME") != std::string::npos;
                    if (bus == 17 || (bus == 0 && nvme_name)) d.kind = DiskKind::Nvme;
                    else if (bus == 7 || d.interface_type == "USB") d.kind = DiskKind::Usb;
                    else if (bus == 14 || bus == 15 || d.model.find("Virtual") != std::string::npos) d.kind = DiskKind::Virtual;
                    else if (medium == 3) d.kind = DiskKind::Hdd;
                    else if (medium == 4 && (bus == 3 || bus == 11)) d.kind = DiskKind::SataSsd;
                    if (d.kind == DiskKind::Nvme) d.interface_type = "NVMe";
                    parsed.drives.push_back(std::move(d));
                }
            }
        }
        parsed.ready = true;
        std::lock_guard<std::mutex> lock(host_mutex_);
        host_hw_ = std::move(parsed);
    }

}

void LinuxTelemetryProvider::wsl_gpu_worker() {
    // Reading every GPU counter takes Windows about half a second, so this runs only while the shown GPU
    // has no driver interface of its own.
    const char* cmd =
        "/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe -NoProfile -NonInteractive -Command '"
        "$ec = New-Object Diagnostics.PerformanceCounterCategory \"GPU Engine\"; "
        "$mc = New-Object Diagnostics.PerformanceCounterCategory \"GPU Adapter Memory\"; "
        "$e0 = $ec.ReadCategory()[\"Utilization Percentage\"]; "
        "while ($true) { "
        "  Start-Sleep -Milliseconds 1200; "
        "  $e = $ec.ReadCategory()[\"Utilization Percentage\"]; $sum = @{}; "
        "  foreach ($k in $e.Keys) { "
        "    if ($k -match \"luid_(0x\\w+?_0x\\w+?)_phys_\\d+_eng_(\\d+)_engtype_(.*)$\") { "
        "      $id = $matches[1] + \"|\" + $matches[2] + \"|\" + $matches[3]; $v = 0; "
        "      if ($e0.Contains($k)) { $v = [Diagnostics.CounterSample]::Calculate($e0[$k].Sample, $e[$k].Sample) }; "
        "      $sum[$id] += $v "
        "    } "
        "  }; "
        "  foreach ($id in $sum.Keys) { Write-Output (\"ENG|\" + $id + \"|\" + [math]::Round($sum[$id])) }; "
        "  $m = $mc.ReadCategory(); "
        "  foreach ($k in $m[\"Dedicated Usage\"].Keys) { "
        "    if ($k -match \"luid_(0x\\w+?_0x\\w+?)_phys\") { Write-Output (\"MEM|\" + $matches[1] + \"|\" + "
        "      [math]::Round($m[\"Dedicated Usage\"][$k].RawValue / 1MB) + \"|\" + [math]::Round($m[\"Shared Usage\"][$k].RawValue / 1MB)) } "
        "  }; "
        "  Write-Output \"ENDFRAME\"; $e0 = $e "
        "}' 2>/dev/null";

    auto lower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    while (!stop_worker_.load()) {
        FILE* pipe = want_windows_gpu_.load() ? popen(cmd, "r") : nullptr;
        if (pipe) {
            std::unordered_map<std::string, WindowsGpuCounters> frame;
            char buf[512];
            while (!stop_worker_.load() && want_windows_gpu_.load() && std::fgets(buf, sizeof(buf), pipe) != nullptr) {
                const auto f = split_fields(trim_str(buf));
                if (f.empty()) continue;
                if (f[0] == "ENG" && f.size() == 5) {
                    double& pct = frame[lower(f[1])].engine_pct[f[3]]; // Several engines of a type: the busiest one
                    pct = std::max(pct, to_double(f[4]));
                } else if (f[0] == "MEM" && f.size() == 4) {
                    WindowsGpuCounters& c = frame[lower(f[1])];
                    c.dedicated_mb = to_double(f[2]);
                    c.shared_mb = to_double(f[3]);
                } else if (f[0] == "ENDFRAME") {
                    std::lock_guard<std::mutex> lock(host_mutex_);
                    windows_gpu_ = std::move(frame);
                    frame.clear();
                }
            }
            pclose(pipe);
            std::lock_guard<std::mutex> lock(host_mutex_);
            windows_gpu_.clear(); // Old readings must not pass for live ones
        }
        for (int i = 0; i < 10 && !stop_worker_.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

void LinuxTelemetryProvider::wsl_process_worker() {
    // One PowerShell stays open and prints every Windows process about twice a second. It ends by
    // itself when this end of the pipe closes. .NET drops ".exe" from names, so it is put back for
    // everything except the kernel's own pseudo-processes, which have no file.
    // The memory that belongs to a process alone is a performance counter; it is read every two seconds
    // and once more when a process without a value appears. Older systems lack the newer category.
    const char* cmd =
        "/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe -NoProfile -NonInteractive -Command '"
        "$ErrorActionPreference = \"Stop\"; "
        "$o = New-Object IO.StreamWriter([Console]::OpenStandardOutput(), (New-Object Text.UTF8Encoding($false))); "
        "$noFile = @{}; \"System\", \"Secure System\", \"Registry\", \"Memory Compression\", \"vmmem\", \"vmmemWSL\" | ForEach-Object { $noFile[$_] = 1 }; "
        "$v2 = [Diagnostics.PerformanceCounterCategory]::Exists(\"Process V2\"); "
        "$cat = New-Object Diagnostics.PerformanceCounterCategory $(if ($v2) { \"Process V2\" } else { \"Process\" }); "
        "$me = [Diagnostics.Process]::GetCurrentProcess(); $own = @{}; $age = 99; $new = $false; "
        "while ($true) { "
        "  if ($age -ge 4 -or $new) { "
        "    $age = 0; $own = @{}; "
        "    try { "
        "      $all = $cat.ReadCategory(); $w = $all[\"Working Set - Private\"]; $ids = $all[\"ID Process\"]; "
        "      foreach ($k in $w.Keys) { "
        "        $id = if ($v2) { $k.Substring($k.LastIndexOf([char]58) + 1) } else { [string]$ids[$k].RawValue }; "
        "        $own[$id] = $w[$k].RawValue "
        "      } "
        "    } catch { } "
        "  }; "
        "  $age++; $new = $false; "
        "  foreach ($p in [Diagnostics.Process]::GetProcesses()) { "
        "    if ($p.Id -ne 0) { "
        "      $n = $p.ProcessName; if (-not $noFile.ContainsKey($n)) { $n += \".exe\" }; "
        "      $id = [string]$p.Id; if (-not $own.ContainsKey($id) -and $age -gt 1) { $new = $true }; "
        "      $o.WriteLine(\"PROC|\" + $id + \"|\" + $p.WorkingSet64 + \"|\" + $own[$id] + \"|\" + $n) "
        "    }; "
        "    $p.Dispose() "
        "  }; "
        "  $me.Refresh(); $o.WriteLine(\"SELF|\" + [long]$me.TotalProcessorTime.TotalMilliseconds); "
        "  $o.WriteLine(\"ENDFRAME\"); $o.Flush(); "
        "  Start-Sleep -Milliseconds 450 "
        "}' 2>/dev/null";

    std::unordered_map<uint32_t, ProcessMemInfo> tracked;
    bool baseline_ready = false;

    while (!stop_worker_.load()) {
        FILE* pipe = popen(cmd, "r");
        if (pipe) {
            char buf[1024];
            std::unordered_map<uint32_t, ProcessMemInfo> current;
            while (!stop_worker_.load() && std::fgets(buf, sizeof(buf), pipe) != nullptr) {
                const std::string line = trim_str(buf);
                if (line.rfind("PROC|", 0) == 0) {
                    const size_t a = line.find('|', 5);
                    const size_t b = a == std::string::npos ? a : line.find('|', a + 1);
                    const size_t c = b == std::string::npos ? b : line.find('|', b + 1);
                    if (c == std::string::npos) continue;
                    ProcessMemInfo pm;
                    pm.pid = static_cast<uint32_t>(parse_digits_u64(line.substr(5, a - 5)));
                    pm.rss_mb = parse_digits_u64(line.substr(a + 1, b - a - 1)) / (1024 * 1024);
                    if (c > b + 1) pm.own_mb = {true, static_cast<float>(to_double(line.substr(b + 1, c - b - 1)) / (1024.0 * 1024.0))};
                    pm.name = line.substr(c + 1);
                    if (pm.pid != 0) current[pm.pid] = std::move(pm);
                } else if (line.rfind("SELF|", 0) == 0) {
                    report_helper_cpu("processes", to_double(line.substr(5)));
                } else if (line == "ENDFRAME" && !current.empty()) {
                    publish_host_processes(tracked, current, baseline_ready);
                    tracked = std::move(current);
                    current.clear();
                    baseline_ready = true;
                }
            }
            pclose(pipe);
        }
        // The stream ended on its own: keep the last list and try again
        for (int i = 0; i < 50 && !stop_worker_.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

void LinuxTelemetryProvider::publish_host_processes(const std::unordered_map<uint32_t, ProcessMemInfo>& before,
                                                    const std::unordered_map<uint32_t, ProcessMemInfo>& now,
                                                    bool report_changes) {
    std::vector<std::string> new_events;
    std::vector<ProcessLaunchEvent> new_launches;

    if (report_changes) {
        // A PID that comes back under another name is a different process
        const ProcessDiff diff = diff_processes(before, now, [](const auto& a, const auto& b) { return a.name == b.name; });
        // Exits first, so a reused PID reads as "old one closed, new one started"
        for (uint32_t pid : diff.closed) {
            const ProcessMemInfo& p = before.at(pid);
            new_events.push_back("Kapandı: " + p.name + " (PID " + std::to_string(pid) + ", ~" +
                                 std::to_string(p.memory_mb()) + " MB bıraktı)");
        }
        for (uint32_t pid : diff.opened) {
            const ProcessMemInfo& p = now.at(pid);
            new_events.push_back("Açıldı: " + p.name + " (PID " + std::to_string(pid) + ", " +
                                 std::to_string(p.memory_mb()) + " MB RAM)");
            if (is_background_noise_exe(p.name)) continue; // Logged above, but no 3D launch trace
            if (!is_wsl_ && p.rss_mb < 4) continue;        // Small shell tools
            ProcessLaunchEvent ev;
            ev.pid = pid;
            ev.name = p.name;
            ev.rss_mb = p.memory_mb();
            ev.is_live_capture = true;
            new_launches.push_back(std::move(ev));
        }
    }

    std::vector<ProcessMemInfo> procs;
    procs.reserve(now.size());
    for (const auto& [_, p] : now) procs.push_back(p);
    std::sort(procs.begin(), procs.end(), [](const ProcessMemInfo& a, const ProcessMemInfo& b) {
        return a.memory_mb() != b.memory_mb() ? a.memory_mb() > b.memory_mb() : a.pid < b.pid;
    });

    std::lock_guard<std::mutex> lock(host_mutex_);
    host_processes_ = std::move(procs);
    for (auto& ev : new_events) pending_host_events_.push_back(std::move(ev));
    for (auto& ln : new_launches) pending_host_launches_.push_back(std::move(ln));
}

void LinuxTelemetryProvider::wait_before_retry(double seconds) const {
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (!stop_worker_.load() && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

void LinuxTelemetryProvider::wsl_perf_worker() {
    while (!stop_worker_.load()) {
        read_perf_stream();
        wait_before_retry(3.0); // The stream ended on its own; see update_host_link() for what is shown meanwhile
    }
}

void LinuxTelemetryProvider::read_perf_stream() {
    // Persistent PowerShell stream of Windows Host CPU, memory and per-disk counters. Each second it reads the raw
    // counters once and reports the average since the previous read, so no activity falls between two samples.
    // (The Win32_PerfFormattedData classes measure only ~250 ms per query, which turns short bursts into false peaks.)
    const char* cmd =
        "/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe -NoProfile -NonInteractive -Command '"
        "$pc = New-Object Diagnostics.PerformanceCounterCategory \"Processor Information\"; "
        "$dc = New-Object Diagnostics.PerformanceCounterCategory \"PhysicalDisk\"; "
        "$mc = New-Object Diagnostics.PerformanceCounterCategory \"Memory\"; "
        "$sc = New-Object Diagnostics.PerformanceCounterCategory \"System\"; "
        "$me = [Diagnostics.Process]::GetCurrentProcess(); "
        "$ec = if ([Diagnostics.PerformanceCounterCategory]::Exists(\"Energy Meter\")) { New-Object Diagnostics.PerformanceCounterCategory \"Energy Meter\" }; "
        "$e0 = if ($ec) { try { $ec.ReadCategory() } catch { } }; "
        "function Rate($o, $n, $c, $i) { [math]::Round([Diagnostics.CounterSample]::Calculate($o[$c][$i].Sample, $n[$c][$i].Sample), 2) } "
        "$p0 = $pc.ReadCategory(); $d0 = $dc.ReadCategory(); $m0 = $mc.ReadCategory(); $s0 = $sc.ReadCategory(); "
        "$key = @($m0[\"Available Bytes\"].Keys)[0]; $sk = @($s0[\"Context Switches/sec\"].Keys)[0]; "
        "$w = [Diagnostics.Stopwatch]::StartNew(); $next = 1000; "
        "while ($true) { "
        "  Start-Sleep -Milliseconds ([math]::Max(50, $next - $w.ElapsedMilliseconds)); "
        "  $next = [math]::Max($next + 1000, $w.ElapsedMilliseconds + 500); "
        "  $p = $pc.ReadCategory(); $d = $dc.ReadCategory(); $m = $mc.ReadCategory(); $s = $sc.ReadCategory(); "
        "  $cores = ($p[\"% Processor Time\"].Keys | Where-Object { $_ -match \"^\\d+,\\d+$\" } | Sort-Object { $a = $_ -split \",\"; [int]$a[0] * 1000 + [int]$a[1] } | ForEach-Object { "
        "    [string](Rate $p0 $p \"% Processor Time\" $_) + \";\" + (Rate $p0 $p \"% Privileged Time\" $_) + \";\" + "
        "    ((Rate $p0 $p \"% Interrupt Time\" $_) + (Rate $p0 $p \"% DPC Time\" $_)) + \";\" + "
        "    [math]::Round((Rate $p0 $p \"% Processor Performance\" $_) * $p[\"Processor Frequency\"][$_].RawValue / 100) }) -join \",\"; "
        "  $standby = 0; \"Normal Priority\", \"Reserve\", \"Core\" | ForEach-Object { $standby += $m[\"Standby Cache $_ Bytes\"][$key].RawValue }; "
        "  $kernel = $m[\"Pool Nonpaged Bytes\"][$key].RawValue + $m[\"Pool Paged Resident Bytes\"][$key].RawValue; "
        "  $mw = \"\"; "
        "  if ($ec) { try { "
        "    $e = $ec.ReadCategory(); "
        "    $e[\"Power\"].Keys | Where-Object { $_ -match \"^rapl_package\\d+_pkg$\" -and $e0 -and $e0[\"Power\"].Contains($_) } | ForEach-Object { $mw = [double](0 + $mw) + (Rate $e0 $e \"Power\" $_) }; "
        "    $e0 = $e "
        "  } catch { } }; "
        "  Write-Output (\"PERF|\" + (Rate $p0 $p \"% Processor Time\" \"_Total\") + \"|\" + [long](Rate $m0 $m \"Page Faults/sec\" $key) + \"|\" + "
        "    $m[\"Available Bytes\"][$key].RawValue + \"|\" + $standby + \"|\" + $kernel + \"|\" + "
        "    [long](Rate $s0 $s \"Context Switches/sec\" $sk) + \"|\" + [long](Rate $p0 $p \"Interrupts/sec\" \"_Total\") + \"|\" + "
        "    $s[\"Processor Queue Length\"][$sk].RawValue + \"|\" + (Rate $m0 $m \"Page Reads/sec\" $key) + \"|\" + $mw + \"|\" + $cores); "
        "  $d[\"% Idle Time\"].Keys | Where-Object { $_ -ne \"_Total\" -and $d0[\"% Idle Time\"].Contains($_) } | ForEach-Object { "
        "    Write-Output (\"DPERF|\" + ($_ -split \" \")[0] + \"|\" + "
        "      [math]::Round((Rate $d0 $d \"Disk Read Bytes/sec\" $_) / 1MB, 2) + \"|\" + "
        "      [math]::Round((Rate $d0 $d \"Disk Write Bytes/sec\" $_) / 1MB, 2) + \"|\" + "
        "      (100 - (Rate $d0 $d \"% Idle Time\" $_)) + \"|\" + $d[\"Current Disk Queue Length\"][$_].RawValue + \"|\" + "
        "      [long](Rate $d0 $d \"Disk Transfers/sec\" $_)) "
        "  }; "
        "  $me.Refresh(); Write-Output (\"SELF|\" + [long]$me.TotalProcessorTime.TotalMilliseconds); "
        "  Write-Output \"ENDFRAME\"; "
        "  $p0 = $p; $d0 = $d; $m0 = $m; $s0 = $s "
        "}' 2>/dev/null";

    FILE* pipe = popen(cmd, "r");
    if (!pipe) return;

    char buf[16384]; // One line holds every core
    LiveHostPerf frame;
    while (!stop_worker_.load() && std::fgets(buf, sizeof(buf), pipe) != nullptr) {
        std::string line = trim_str(buf);
        if (line.rfind("PERF|", 0) == 0) {
            frame = LiveHostPerf{};
            std::istringstream ls(line.substr(5));
            std::string tot_s, pf_s, avail_s, standby_s, kernel_s, ctx_s, irq_total_s, queue_s, hard_s, power_s, cores_s;
            if (std::getline(ls, tot_s, '|') && std::getline(ls, pf_s, '|') && std::getline(ls, avail_s, '|') &&
                std::getline(ls, standby_s, '|') && std::getline(ls, kernel_s, '|') && std::getline(ls, ctx_s, '|') &&
                std::getline(ls, irq_total_s, '|') && std::getline(ls, queue_s, '|') &&
                std::getline(ls, hard_s, '|') && std::getline(ls, power_s, '|')) {
                std::getline(ls, cores_s);
                try {
                    frame.host_cpu_total = std::stof(tot_s);
                    frame.host_page_faults = parse_digits_u64(pf_s);
                    frame.context_switches = parse_digits_u64(ctx_s);
                    frame.interrupts = parse_digits_u64(irq_total_s);
                    frame.ready_threads = static_cast<int>(std::min<uint64_t>(1 << 20, parse_digits_u64(queue_s)));
                    frame.host_ram_available_mb = parse_digits_u64(avail_s) / (1024 * 1024);
                    frame.host_ram_standby_mb = parse_digits_u64(standby_s) / (1024 * 1024);
                    frame.host_ram_kernel_mb = parse_digits_u64(kernel_s) / (1024 * 1024);
                    frame.hard_faults = {!hard_s.empty(), static_cast<float>(to_double(hard_s))};
                    const double watts = to_double(power_s) / 1000.0;
                    frame.package_watts = {watts > 0.0, static_cast<float>(watts)};
                    std::istringstream cs(cores_s);
                    std::string item;
                    while (std::getline(cs, item, ',')) {
                        std::istringstream fields(item);
                        std::string usage_s, kernel_pct_s, irq_s, mhz_s;
                        if (std::getline(fields, usage_s, ';') && std::getline(fields, kernel_pct_s, ';') && std::getline(fields, irq_s, ';')) {
                            std::getline(fields, mhz_s);
                            const float mhz = static_cast<float>(to_double(mhz_s));
                            frame.host_cores.push_back({std::stof(usage_s), std::stof(kernel_pct_s), std::stof(irq_s), Metric{mhz > 0.0f, mhz}});
                        }
                    }
                    frame.valid = true;
                } catch (...) {}
            }
        } else if (line.rfind("DPERF|", 0) == 0) {
            std::istringstream ls(line.substr(6));
            std::string idx_s, r_s, w_s, act_s, q_s, ops_s;
            if (std::getline(ls, idx_s, '|') && std::getline(ls, r_s, '|') &&
                std::getline(ls, w_s, '|') && std::getline(ls, act_s, '|') &&
                std::getline(ls, q_s, '|') && std::getline(ls, ops_s, '|')) {
                try {
                    LiveHostPerf::DiskPerf dp;
                    dp.index = std::stoi(idx_s);
                    dp.read_mb_s = std::stof(r_s);
                    dp.write_mb_s = std::stof(w_s);
                    dp.active_pct = std::clamp(std::stof(act_s), 0.0f, 100.0f);
                    dp.queue_depth = static_cast<uint32_t>(parse_digits_u64(q_s));
                    frame.total_read_mb_s += dp.read_mb_s;
                    frame.total_write_mb_s += dp.write_mb_s;
                    frame.max_active_pct = std::max(frame.max_active_pct, dp.active_pct);
                    frame.total_queue_depth += dp.queue_depth;
                    frame.total_iops += static_cast<uint32_t>(parse_digits_u64(ops_s));
                    frame.disks.push_back(dp);
                } catch (...) {}
            }
        } else if (line.rfind("SELF|", 0) == 0) {
            report_helper_cpu("system", to_double(line.substr(5)));
        } else if (line == "ENDFRAME" && frame.valid) {
            std::lock_guard<std::mutex> lock(host_mutex_);
            live_host_perf_ = frame;
            host_perf_seen_ = true;
            host_perf_at_ = std::chrono::steady_clock::now();
        }
    }
    pclose(pipe);
}

// Values that stopped coming are taken away instead of staying on screen as if they were live. Call with the lock held.
void LinuxTelemetryProvider::update_host_link() {
    const double age = std::chrono::duration<double>(std::chrono::steady_clock::now() - host_perf_at_).count();
    const HostLink before = snapshot_.host_link;
    snapshot_.host_link = host_link_state(host_perf_seen_, age);
    if (snapshot_.host_link == HostLink::Live) {
        if (before == HostLink::Lost) push_event(ComponentId::Motherboard, EventSeverity::Info, "Windows'tan yeniden ölçüm geliyor.");
        return;
    }
    if (snapshot_.host_link == HostLink::Lost && before != HostLink::Lost) {
        push_event(ComponentId::Motherboard, EventSeverity::Warning, "Windows'tan ölçüm gelmiyor. CPU, RAM ve disk değerleri okunamıyor.");
    }
    live_host_perf_ = LiveHostPerf{};
    CpuState& cpu = snapshot_.cpu;
    cpu.total_usage_pct = 0.0f;
    cpu.context_switches_per_sec = cpu.interrupts_per_sec = 0;
    cpu.ready_threads = -1;
    for (CpuCoreMetrics& c : cpu.cores) c.usage_pct = c.user_pct = c.kernel_pct = c.irq_pct = 0.0f, c.freq_mhz = {};
    cpu.power_watts = {};
    RamState& ram = snapshot_.ram;
    ram.total_mb = host_hw_.host_total_ram_mb; // Known from the hardware list, or 0
    ram.used_mb = ram.cache_mb = ram.free_mb = ram.kernel_mb = ram.page_faults_per_sec = 0;
    ram.hard_faults_per_sec = {};
    SsdState& ssd = snapshot_.ssd;
    ssd.read_mb_s = ssd.write_mb_s = ssd.active_pct = 0.0f;
    ssd.iops = ssd.queue_depth = 0;
    for (SsdDriveInfo& d : ssd.drives) {
        d.read_mb_s = d.write_mb_s = d.active_pct = 0.0f;
        d.queue_depth = 0;
    }
}

void LinuxTelemetryProvider::apply_wsl_host_data() {
    std::lock_guard<std::mutex> lock(host_mutex_);
    update_host_link();
    if (host_hw_.ready && !host_hw_applied_) {
        if (!host_hw_.board_name.empty()) snapshot_.board_name = host_hw_.board_name;
        if (!host_hw_.bios_version.empty()) snapshot_.bios_version = host_hw_.bios_version;
        snapshot_.audio_chip = host_hw_.audio_chip;
        snapshot_.lan_chip = host_hw_.lan_chip;
        snapshot_.wlan_chip = host_hw_.wlan_chip;
        if (!host_hw_.cpu_model.empty()) snapshot_.cpu.model = host_hw_.cpu_model;
        if (!host_hw_.cpu_socket.empty()) snapshot_.cpu.socket = host_hw_.cpu_socket;
        if (host_hw_.cpu_phys_cores > 0) snapshot_.cpu.physical_cores = host_hw_.cpu_phys_cores;
        if (host_hw_.cpu_logical_threads > 0) snapshot_.cpu.logical_threads = host_hw_.cpu_logical_threads;
        if (host_hw_.cpu_max_mhz > 0) snapshot_.cpu.max_clock_mhz = host_hw_.cpu_max_mhz;
        if (host_hw_.cpu_l2_kb > 0) snapshot_.cpu.l2_cache_kb = host_hw_.cpu_l2_kb;
        if (host_hw_.cpu_l3_kb > 0) snapshot_.cpu.l3_cache_kb = host_hw_.cpu_l3_kb;

        snapshot_.form = host_hw_.form;
        infer_wsl_topology();
        prev_core_ticks_.assign(snapshot_.cpu.cores.size(), {});
        snapshot_.gpus = host_hw_.gpus;

        if (!host_hw_.drives.empty()) {
            snapshot_.ssd.drives = host_hw_.drives;
            const SsdDriveInfo& system = host_hw_.drives[static_cast<size_t>(system_drive_index(snapshot_.ssd))];
            snapshot_.ssd.model = system.model;
            snapshot_.ssd.device_name = "PhysicalDrive" + std::to_string(system.index);
        }
        if (!host_hw_.dimm_slots.empty()) {
            snapshot_.ram.slots = host_hw_.dimm_slots;
            number_repeated_labels(snapshot_.ram.slots);
            // The board tells how many slots it has, but Windows lists only the filled ones
            snapshot_.ram.empty_slots_known = host_hw_.slot_count >= static_cast<int>(host_hw_.dimm_slots.size());
            for (int i = static_cast<int>(snapshot_.ram.slots.size()); i < std::min(host_hw_.slot_count, 64); ++i) {
                RamSlotInfo empty;
                empty.slot_index = i;
                empty.label = "Boş yuva";
                empty.placeholder = true;
                snapshot_.ram.slots.push_back(std::move(empty));
            }
            assign_slot_sockets(snapshot_.ram, snapshot_.cpu.sockets);
        }
        host_hw_applied_ = true;
        push_event(ComponentId::Motherboard, EventSeverity::Info,
                   "Donanım algılandı: " + snapshot_.board_name + ", " + std::to_string(snapshot_.ssd.drives.size()) + " disk, " +
                   std::to_string(snapshot_.gpus.size()) + " GPU");
    }

    // Same figure as Task Manager: everything that is not available. Adding up the working sets of all
    // processes would count shared pages many times.
    if (host_hw_.host_total_ram_mb > 0 && live_host_perf_.valid) {
        const uint64_t total = host_hw_.host_total_ram_mb;
        const uint64_t available = std::min(total, live_host_perf_.host_ram_available_mb);
        snapshot_.ram.total_mb = total;
        snapshot_.ram.used_mb = total - available;
        snapshot_.ram.cache_mb = std::min(available, live_host_perf_.host_ram_standby_mb);
        snapshot_.ram.free_mb = available - snapshot_.ram.cache_mb;
        snapshot_.ram.kernel_mb = live_host_perf_.host_ram_kernel_mb;
    }

    if (live_host_perf_.valid) {
        // Real Windows Host CPU utilization (so launching Windows .exes immediately lights up CPU cores!)
        snapshot_.cpu.total_usage_pct = live_host_perf_.host_cpu_total;
        const size_t count = std::min(snapshot_.cpu.cores.size(), live_host_perf_.host_cores.size());
        for (size_t i = 0; i < count; ++i) {
            const auto& hc = live_host_perf_.host_cores[i];
            auto& core = snapshot_.cpu.cores[i];
            core.usage_pct = std::clamp(hc.usage_pct, 0.0f, 100.0f);
            // Windows counts interrupt and DPC time inside privileged time
            core.irq_pct = std::clamp(hc.irq_pct, 0.0f, core.usage_pct);
            core.kernel_pct = std::clamp(hc.privileged_pct - core.irq_pct, 0.0f, core.usage_pct - core.irq_pct);
            core.user_pct = core.usage_pct - core.irq_pct - core.kernel_pct;
            core.freq_mhz = hc.mhz;
        }
        snapshot_.cpu.context_switches_per_sec = live_host_perf_.context_switches;
        snapshot_.cpu.interrupts_per_sec = live_host_perf_.interrupts;
        snapshot_.cpu.ready_threads = live_host_perf_.ready_threads;
        snapshot_.cpu.power_watts = live_host_perf_.package_watts;
        snapshot_.ram.page_faults_per_sec = live_host_perf_.host_page_faults;
        snapshot_.ram.hard_faults_per_sec = live_host_perf_.hard_faults;
        snapshot_.ssd.read_mb_s = live_host_perf_.total_read_mb_s;
        snapshot_.ssd.write_mb_s = live_host_perf_.total_write_mb_s;
        snapshot_.ssd.active_pct = live_host_perf_.max_active_pct;
        snapshot_.ssd.queue_depth = live_host_perf_.total_queue_depth;
        snapshot_.ssd.iops = live_host_perf_.total_iops;

        for (const auto& dp : live_host_perf_.disks) {
            for (auto& drv : snapshot_.ssd.drives) {
                if (drv.index == dp.index) {
                    drv.read_mb_s = dp.read_mb_s;
                    drv.write_mb_s = dp.write_mb_s;
                    drv.active_pct = dp.active_pct;
                    drv.queue_depth = dp.queue_depth;
                    break;
                }
            }
        }
    }

    take_processes();
}

// Call with the lock held
void LinuxTelemetryProvider::take_processes() {
    if (!host_processes_.empty()) {
        snapshot_.ram.processes = host_processes_;
        snapshot_.ram.processes_per_pid = true;
    }

    for (const auto& msg : pending_host_events_) {
        push_event(ComponentId::Ram, EventSeverity::Notice, msg);
    }
    pending_host_events_.clear();

    for (auto& ln : pending_host_launches_) {
        ln.seq_id = next_launch_seq_++;
        ln.timestamp_sec = elapsed_;
        snapshot_.recent_launches.push_back(std::move(ln));
        if (snapshot_.recent_launches.size() > kMaxRecentLaunches) {
            snapshot_.recent_launches.erase(snapshot_.recent_launches.begin());
        }
    }
    pending_host_launches_.clear();
}

void LinuxTelemetryProvider::read_linux_processes() {
    const double page_mb = static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
    std::unordered_map<uint32_t, ProcessMemInfo> now;
    std::error_code ec;
    for (fs::directory_iterator it("/proc", ec), end; !ec && it != end; it.increment(ec)) {
        const std::string number = it->path().filename().string();
        if (number.empty() || !std::isdigit(static_cast<unsigned char>(number[0]))) continue;
        std::ifstream statm(it->path() / "statm");
        uint64_t size = 0, resident = 0, shared = 0;
        if (!(statm >> size >> resident >> shared) || resident == 0) continue; // Gone meanwhile, or a thread of the kernel

        ProcessMemInfo p;
        p.pid = static_cast<uint32_t>(parse_digits_u64(number));
        p.name = trim_str(read_first_line(it->path() / "comm"));
        p.rss_mb = static_cast<uint64_t>(static_cast<double>(resident) * page_mb);
        p.own_mb = {true, static_cast<float>(static_cast<double>(resident - std::min(resident, shared)) * page_mb)};
        if (!p.name.empty()) now.emplace(p.pid, std::move(p));
    }
    if (now.empty()) return;
    publish_host_processes(native_processes_, now, !native_processes_.empty());
    native_processes_ = std::move(now);
    std::lock_guard<std::mutex> lock(host_mutex_);
    take_processes();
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
            if (core_idx >= snapshot_.cpu.cores.size() ) continue;

            uint64_t u_ticks = user + nice;
            uint64_t k_ticks = sys;
            uint64_t irq_ticks = irq + softirq;
            uint64_t active = u_ticks + k_ticks + irq_ticks;
            uint64_t total = active + idle + iowait + steal; // Stolen time ran another machine, not this one

            if (!first_poll_ && total > prev_core_ticks_[core_idx].total) {
                const auto& prev = prev_core_ticks_[core_idx];
                float d_total = static_cast<float>(total - prev.total);
                auto& cm = snapshot_.cpu.cores[core_idx];
                cm.user_pct   = std::clamp(100.0f * static_cast<float>(u_ticks - prev.user) / d_total, 0.0f, 100.0f);
                cm.kernel_pct = std::clamp(100.0f * static_cast<float>(k_ticks - prev.kernel) / d_total, 0.0f, 100.0f);
                cm.irq_pct    = std::clamp(100.0f * static_cast<float>(irq_ticks - prev.irq) / d_total, 0.0f, 100.0f);
                cm.iowait_pct = {true, std::clamp(100.0f * static_cast<float>(iowait - std::min(iowait, prev.iowait)) / d_total, 0.0f, 100.0f)};
                cm.usage_pct  = std::clamp(100.0f * static_cast<float>(active - prev.active) / d_total, 0.0f, 100.0f);
            }
            prev_core_ticks_[core_idx] = {u_ticks, k_ticks, irq_ticks, iowait, active, total};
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
        } else if (line.rfind("procs_running ", 0) == 0) {
            snapshot_.cpu.procs_running = static_cast<uint32_t>(std::stoul(line.substr(14)));
        } else if (line.rfind("procs_blocked ", 0) == 0) {
            snapshot_.cpu.procs_blocked = static_cast<uint32_t>(std::stoul(line.substr(14)));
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
        const bool ok = read_uint64_file(p, khz) && khz > 0;
        core.freq_mhz = {ok, ok ? static_cast<float>(khz) / 1000.0f : 0.0f};
    }
}

void LinuxTelemetryProvider::read_proc_meminfo() {
    std::ifstream f("/proc/meminfo");
    std::string key;
    uint64_t val_kb = 0;
    std::string unit;

    uint64_t mem_total_kb = 0, mem_free_kb = 0, buffers_kb = 0, cached_kb = 0, slab_kb = 0, sreclaim_kb = 0, available_kb = 0, shmem_kb = 0;

    while (f >> key >> val_kb) {
        std::getline(f, unit);
        if (key == "MemTotal:")          mem_total_kb = val_kb;
        else if (key == "MemFree:")      mem_free_kb = val_kb;
        else if (key == "MemAvailable:") available_kb = val_kb;
        else if (key == "Shmem:")        shmem_kb = val_kb;
        else if (key == "Buffers:")      buffers_kb = val_kb;
        else if (key == "Cached:")       cached_kb = val_kb;
        else if (key == "Slab:")         slab_kb = val_kb;
        else if (key == "SReclaimable:") sreclaim_kb = val_kb;
    }

    // Shared memory is counted in "Cached" but cannot be dropped. Kernels before 3.14 do not tell what is available.
    const uint64_t all_cache_kb = buffers_kb + cached_kb + sreclaim_kb;
    const uint64_t cache_kb = all_cache_kb - std::min(all_cache_kb, shmem_kb);
    if (available_kb == 0) available_kb = mem_free_kb + cache_kb;
    available_kb = std::min(available_kb, mem_total_kb);
    RamState& ram = snapshot_.ram;
    ram.total_mb = mem_total_kb / 1024;
    ram.used_mb = (mem_total_kb - available_kb) / 1024;
    ram.cache_mb = std::min(available_kb, cache_kb) / 1024;
    ram.free_mb = ram.total_mb - ram.used_mb - ram.cache_mb;
    ram.kernel_mb = (slab_kb - std::min(slab_kb, sreclaim_kb)) / 1024;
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
        } else if (key == "pgmajfault") {
            if (!first_poll_ && dt_sec > 0.0 && val >= prev_pgmajfault_) {
                snapshot_.ram.hard_faults_per_sec = {true, static_cast<float>(static_cast<double>(val - prev_pgmajfault_) / dt_sec)};
            }
            prev_pgmajfault_ = val;
            break;
        }
    }
}

void LinuxTelemetryProvider::rebuild_ram_blocks() {
    build_symbolic_ram_blocks(snapshot_.ram, kRamBlockCount);
}

void LinuxTelemetryProvider::poll(double dt_sec) {
    elapsed_ += dt_sec;
    snapshot_.uptime_sec = elapsed_;
    event_cooldown_ = std::max(0.0, event_cooldown_ - dt_sec);
    proc_scan_accum_ += dt_sec;

    // Rates are averages over about one second; shorter windows show brief bursts as false peaks
    rate_accum_ += dt_sec;
    if (first_poll_ || rate_accum_ >= kRateWindowSec) {
        if (!is_wsl_) {
            read_proc_stat(rate_accum_);
            read_proc_vmstat(rate_accum_);
            hardware_.poll_drives(snapshot_.ssd, rate_accum_);
            fill_accum_ += rate_accum_;
            if (fill_accum_ > 30.0) {
                hardware_.read_fill_levels(snapshot_.ssd);
                fill_accum_ = 0.0;
            }
        }
        rate_accum_ = 0.0;
    }
    if (is_wsl_) {
        apply_wsl_host_data();
    } else {
        read_cpu_freqs();
        read_proc_meminfo();
        sensors_.poll(snapshot_, elapsed_);
        if (proc_scan_accum_ >= 1.5) {
            read_linux_processes();
            proc_scan_accum_ = 0.0;
        }
    }

    update_gpus();
    rebuild_ram_blocks();

    first_poll_ = false;

    if (event_cooldown_ <= 0.0) {
        if (snapshot_.cpu.total_usage_pct > 85.0f) {
            push_event(ComponentId::Cpu, EventSeverity::Warning, "CPU kullanımı yüksek (%85 üstü).");
            event_cooldown_ = 4.0;
        } else if (snapshot_.ram.page_faults_per_sec > 25000) {
            push_event(ComponentId::Ram, EventSeverity::Notice, "Sayfa hatası hızı yüksek.");
            event_cooldown_ = 4.0;
        } else if (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s > 250.0f) {
            push_event(ComponentId::Ssd, EventSeverity::Notice, "Sürekli disk etkinliği: " + snapshot_.ssd.device_name + ".");
            event_cooldown_ = 4.0;
        }
    }
}

std::unique_ptr<ITelemetryProvider> create_telemetry_provider(bool force_mock, const std::string& mock_profile) {
    if (force_mock) {
        return std::make_unique<MockTelemetryProvider>(mock_profile);
    }
    return std::make_unique<BackgroundProvider>(std::make_unique<LinuxTelemetryProvider>());
}

} // namespace mb

#endif
