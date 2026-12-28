#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "telemetry/windows_provider.hpp"

#include "core/process_diff.hpp"
#include "telemetry/mock_provider.hpp"
#include "telemetry/ram_mapper.hpp"
#include "telemetry/windows_hardware.hpp"

#include <windows.h>
#include <winternl.h>
#include <psapi.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

namespace mb {

namespace {

constexpr size_t kRamBlockCount = 128;
constexpr size_t kMaxEvents = 256; // Every PID start/exit is logged, so leave room for bursts
constexpr size_t kMaxRecentLaunches = 64;

// Minimal NT kernel structures for real per-core CPU & OS counters
struct SysPerfInfoMinimal {
    LARGE_INTEGER IdleProcessTime;
    LARGE_INTEGER IoReadTransferCount;
    LARGE_INTEGER IoWriteTransferCount;
    LARGE_INTEGER IoOtherTransferCount;
    ULONG IoReadOperationCount;
    ULONG IoWriteOperationCount;
    ULONG IoOtherOperationCount;
    ULONG AvailablePages;
    ULONG CommittedPages;
    ULONG CommitLimit;
    ULONG PeakCommitment;
    ULONG PageFaultCount;
    ULONG CopyOnWriteCount;
    ULONG TransitionCount;
    ULONG CacheTransitionCount;
    ULONG DemandZeroCount;
    ULONG PageReadCount;
    ULONG PageReadIoCount;
    ULONG CacheReadCount;
    ULONG CacheIoCount;
    ULONG DirtyPagesWriteCount;
    ULONG DirtyWriteIoCount;
    ULONG MappedPagesWriteCount;
    ULONG MappedWriteIoCount;
    ULONG PagedPoolPages;
    ULONG NonPagedPoolPages;
    ULONG PagedPoolAllocs;
    ULONG PagedPoolFrees;
    ULONG NonPagedPoolAllocs;
    ULONG NonPagedPoolFrees;
    ULONG FreeSystemPtes;
    ULONG ResidentSystemCodePage;
    ULONG TotalSystemDriverPages;
    ULONG TotalSystemCodePages;
    ULONG NonPagedPoolLookasideHits;
    ULONG PagedPoolLookasideHits;
    ULONG AvailablePagedPoolPages;
    ULONG ResidentSystemCachePage;
    ULONG ResidentPagedPoolPage;
    ULONG ResidentSystemDriverPage;
    ULONG CcFastReadNoWait;
    ULONG CcFastReadWait;
    ULONG CcFastReadResourceMiss;
    ULONG CcFastReadNotPossible;
    ULONG CcFastMdlReadNoWait;
    ULONG CcFastMdlReadWait;
    ULONG CcFastMdlReadResourceMiss;
    ULONG CcFastMdlReadNotPossible;
    ULONG CcMapDataNoWait;
    ULONG CcMapDataWait;
    ULONG CcMapDataNoWaitMiss;
    ULONG CcMapDataWaitMiss;
    ULONG CcPinMappedDataCount;
    ULONG CcPinReadNoWait;
    ULONG CcPinReadWait;
    ULONG CcPinReadNoWaitMiss;
    ULONG CcPinReadWaitMiss;
    ULONG CcCopyReadNoWait;
    ULONG CcCopyReadWait;
    ULONG CcCopyReadNoWaitMiss;
    ULONG CcCopyReadWaitMiss;
    ULONG CcMdlReadNoWait;
    ULONG CcMdlReadWait;
    ULONG CcMdlReadNoWaitMiss;
    ULONG CcMdlReadWaitMiss;
    ULONG CcReadAheadIos;
    ULONG CcLazyWriteIos;
    ULONG CcLazyWritePages;
    ULONG CcDataFlushes;
    ULONG CcDataPages;
    ULONG ContextSwitches;
    ULONG FirstLevelTbFills;
    ULONG SecondLevelTbFills;
    ULONG SystemCalls;
    ULONGLONG CcTotalDirtyPages;
    ULONGLONG CcDirtyPageThreshold;
    LONGLONG ResidentAvailablePages;
    ULONGLONG SharedCommittedPages;
};

struct SysProcPerfInfoMinimal {
    LARGE_INTEGER IdleTime;
    LARGE_INTEGER KernelTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER DpcTime;
    LARGE_INTEGER InterruptTime;
    ULONG InterruptCount;
};

// Class 5 record (Vista+). Lists every process, including protected ones, without opening handles.
struct SysProcessInfoMinimal {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER KernelTime;
    UNICODE_STRING ImageName;
    LONG BasePriority;
    HANDLE UniqueProcessId;
    HANDLE InheritedFromUniqueProcessId;
    ULONG HandleCount;
    ULONG SessionId;
    ULONG_PTR UniqueProcessKey;
    SIZE_T PeakVirtualSize;
    SIZE_T VirtualSize;
    ULONG PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
};

using NtQuerySystemInformationFn = NTSTATUS (NTAPI*)(ULONG, PVOID, ULONG, PULONG);

NtQuerySystemInformationFn get_nt_query_sys_info() {
    static NtQuerySystemInformationFn fn = []() -> NtQuerySystemInformationFn {
        HMODULE ntdll = GetModuleHandleA("ntdll.dll");
        if (!ntdll) return nullptr;
        return reinterpret_cast<NtQuerySystemInformationFn>(
            reinterpret_cast<void*>(GetProcAddress(ntdll, "NtQuerySystemInformation")));
    }();
    return fn;
}

// Class 8 of one processor group at a time: the plain call only covers the group this thread runs in
bool query_processor_times(std::vector<SysProcPerfInfoMinimal>& out) {
    using QueryExFn = NTSTATUS (NTAPI*)(ULONG, PVOID, ULONG, PVOID, ULONG, PULONG);
    static const QueryExFn query_ex = reinterpret_cast<QueryExFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQuerySystemInformationEx")));
    if (!query_ex) return false;
    size_t at = 0;
    for (USHORT group = 0; group < GetActiveProcessorGroupCount(); ++group) {
        const size_t count = GetActiveProcessorCount(group);
        if (at + count > out.size()) return false;
        ULONG got = 0;
        if (query_ex(8, &group, sizeof(group), out.data() + at, static_cast<ULONG>(count * sizeof(SysProcPerfInfoMinimal)), &got) != 0) return false;
        at += count;
    }
    return at == out.size();
}

std::string utf8_from_unicode_string(const UNICODE_STRING& us) {
    const int wide_len = static_cast<int>(us.Length / sizeof(WCHAR));
    if (!us.Buffer || wide_len == 0) return {};
    const int len = WideCharToMultiByte(CP_UTF8, 0, us.Buffer, wide_len, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(std::max(0, len)), '\0');
    if (len > 0) {
        WideCharToMultiByte(CP_UTF8, 0, us.Buffer, wide_len, out.data(), len, nullptr, nullptr);
    }
    return out;
}

std::string read_reg_string(HKEY root, const char* subkey, const char* value_name) {
    char buf[256] = {};
    DWORD size = sizeof(buf);
    if (RegGetValueA(root, subkey, value_name, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS) {
        std::string s(buf);
        while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) s.pop_back();
        return s;
    }
    return {};
}

uint32_t read_reg_dword(HKEY root, const char* subkey, const char* value_name, uint32_t fallback) {
    DWORD val = fallback;
    DWORD size = sizeof(val);
    if (RegGetValueA(root, subkey, value_name, RRF_RT_REG_DWORD, nullptr, &val, &size) == ERROR_SUCCESS) {
        return static_cast<uint32_t>(val);
    }
    return fallback;
}

// All instances of a wildcard counter with their values. Unreadable ones are left out.
std::vector<std::pair<std::string, double>> read_instances(void* counter) {
    std::vector<std::pair<std::string, double>> out;
    if (!counter) return out;
    std::vector<PDH_FMT_COUNTERVALUE_ITEM_A> items;
    DWORD count = 0;
    for (int attempt = 0; attempt < 3; ++attempt) { // Instances come and go between the two calls
        DWORD bytes = static_cast<DWORD>(items.size() * sizeof(PDH_FMT_COUNTERVALUE_ITEM_A));
        const PDH_STATUS st = PdhGetFormattedCounterArrayA(static_cast<PDH_HCOUNTER>(counter), PDH_FMT_DOUBLE | PDH_FMT_NOCAP100,
                                                           &bytes, &count, items.empty() ? nullptr : items.data());
        if (st == ERROR_SUCCESS) {
            for (DWORD i = 0; i < count && !items.empty(); ++i) {
                const DWORD status = items[i].FmtValue.CStatus;
                if (status == PDH_CSTATUS_VALID_DATA || status == PDH_CSTATUS_NEW_DATA) {
                    out.emplace_back(items[i].szName, items[i].FmtValue.doubleValue);
                }
            }
            return out;
        }
        if (static_cast<DWORD>(st) != static_cast<DWORD>(PDH_MORE_DATA)) return out;
        items.resize(bytes / sizeof(PDH_FMT_COUNTERVALUE_ITEM_A) + 64);
    }
    return out;
}

} // namespace

WindowsTelemetryProvider::WindowsTelemetryProvider() {
    snapshot_.backend_name = "Windows Native (Win32 + SMBIOS + PDH + DXGI)";
    snapshot_.ram.blocks.resize(kRamBlockCount);
    detect_static_hardware();
    init_pdh();
    push_event(ComponentId::Motherboard, EventSeverity::Info,
               "Windows native telemetry attached (NT kernel, SMBIOS, PDH, DXGI).");
}

WindowsTelemetryProvider::~WindowsTelemetryProvider() {
    if (pdh_query_) {
        PdhCloseQuery(static_cast<PDH_HQUERY>(pdh_query_));
        pdh_query_ = nullptr;
    }
}

void WindowsTelemetryProvider::push_event(ComponentId source, EventSeverity severity, const std::string& msg) {
    snapshot_.events.push_front(MotherboardEvent{elapsed_, source, severity, msg});
    while (snapshot_.events.size() > kMaxEvents) {
        snapshot_.events.pop_back();
    }
}

void WindowsTelemetryProvider::trigger_demo_spike(ComponentId target) {
    spike_target_ = target;
    spike_timer_ = 4.0;
    push_event(target == ComponentId::None ? ComponentId::Motherboard : target,
               EventSeverity::Notice,
               "Örnek yük animasyonu başladı (ölçüm değil).");
}

void WindowsTelemetryProvider::detect_static_hardware() {
    // CPU model & base MHz from Registry
    std::string model = read_reg_string(
        HKEY_LOCAL_MACHINE,
        "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
        "ProcessorNameString");
    if (!model.empty()) {
        snapshot_.cpu.model = model;
    }
    const uint32_t base_mhz = read_reg_dword(
        HKEY_LOCAL_MACHINE,
        "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
        "~MHz",
        0);
    read_windows_cpu(snapshot_.cpu);
    snapshot_.cpu.queue_known = false; // Windows does not count running and blocked processes
    snapshot_.cpu.max_clock_mhz = base_mhz;
    prev_cores_.resize(snapshot_.cpu.cores.size());
    for (auto& c : snapshot_.cpu.cores) {
        c.freq_mhz = static_cast<float>(base_mhz);
        c.freq_simulated = true; // The nominal clock, not a reading
    }

    read_windows_smbios(snapshot_);
    read_windows_onboard(snapshot_);
    push_event(ComponentId::Ram, EventSeverity::Info,
               snapshot_.ram.slots.empty() ? "Bellek modülleri okunamadı (SMBIOS boş)."
                                           : "SMBIOS: " + std::to_string(snapshot_.ram.slots.size()) + " bellek yuvası bulundu.");

    snapshot_.ssd.drives = read_windows_drives();
    if (!snapshot_.ssd.drives.empty()) {
        const SsdDriveInfo& system = snapshot_.ssd.drives[static_cast<size_t>(system_drive_index(snapshot_.ssd))];
        snapshot_.ssd.model = system.model;
        snapshot_.ssd.device_name = "PhysicalDrive" + std::to_string(system.index);
    }

    snapshot_.gpus = read_windows_gpus();
    finalize_gpus(snapshot_);
    for (const GpuState& g : snapshot_.gpus) push_event(ComponentId::Gpu, EventSeverity::Info, "GPU bulundu: " + g.model);
}

void WindowsTelemetryProvider::select_gpu(int index) {
    if (index < 0 || index >= static_cast<int>(snapshot_.gpus.size())) return;
    gpu_chosen_ = true;
    snapshot_.gpu_index = index;
    snapshot_.gpu = snapshot_.gpus[static_cast<size_t>(index)];
}

void WindowsTelemetryProvider::update_gpus() {
    const size_t before = snapshot_.gpus.size();
    for (GpuState& g : snapshot_.gpus) {
        g.clear_live();
        const auto it = gpu_counters_.find(g.key);
        if (it != gpu_counters_.end()) apply_windows_gpu_counters(g, it->second);
    }
    merge_nvidia_cards(snapshot_.gpus, nvml_.latest());
    if (!gpu_chosen_ && snapshot_.gpus.size() != before) snapshot_.gpu_index = -1;
    finalize_gpus(snapshot_);
}

void WindowsTelemetryProvider::init_pdh() {
    PDH_HQUERY query = nullptr;
    if (PdhOpenQueryA(nullptr, 0, &query) != ERROR_SUCCESS) return;

    // English names work on every display language. A counter this Windows does not have stays null.
    auto add = [&](const char* path) -> void* {
        PDH_HCOUNTER counter = nullptr;
        return PdhAddEnglishCounterA(query, path, 0, &counter) == ERROR_SUCCESS ? counter : nullptr;
    };
    pdh_disk_read_ = add("\\PhysicalDisk(*)\\Disk Read Bytes/sec");
    pdh_disk_write_ = add("\\PhysicalDisk(*)\\Disk Write Bytes/sec");
    pdh_disk_iops_ = add("\\PhysicalDisk(*)\\Disk Transfers/sec");
    pdh_disk_queue_ = add("\\PhysicalDisk(*)\\Current Disk Queue Length");
    pdh_disk_idle_ = add("\\PhysicalDisk(*)\\% Idle Time");
    pdh_gpu_engine_ = add("\\GPU Engine(*)\\Utilization Percentage");
    pdh_gpu_dedicated_ = add("\\GPU Adapter Memory(*)\\Dedicated Usage");
    pdh_gpu_shared_ = add("\\GPU Adapter Memory(*)\\Shared Usage");
    PdhCollectQueryData(query);
    pdh_query_ = query;
}

void WindowsTelemetryProvider::poll_cpu_and_os(double dt_sec) {
    auto nt_query = get_nt_query_sys_info();
    const size_t n = snapshot_.cpu.cores.size();

    if (nt_query && n > 0) {
        // Class 8: SystemProcessorPerformanceInformation
        std::vector<SysProcPerfInfoMinimal> proc_info(n);
        ULONG ret_len = 0;
        if (query_processor_times(proc_info)) {
            float sum_usage = 0.0f;
            uint64_t total_irq_delta = 0;
            for (size_t i = 0; i < n; ++i) {
                int64_t idle = proc_info[i].IdleTime.QuadPart;
                int64_t kernel = proc_info[i].KernelTime.QuadPart;
                int64_t user = proc_info[i].UserTime.QuadPart;
                int64_t irq = proc_info[i].InterruptTime.QuadPart + proc_info[i].DpcTime.QuadPart;
                uint32_t intr = proc_info[i].InterruptCount;

                if (!first_poll_) {
                    int64_t d_idle = idle - prev_cores_[i].idle;
                    int64_t d_total = (kernel - prev_cores_[i].kernel) + (user - prev_cores_[i].user);
                    if (d_total > 0) {
                        float busy = 100.0f * (1.0f - static_cast<float>(d_idle) / static_cast<float>(d_total));
                        CpuCoreMetrics& c = snapshot_.cpu.cores[i];
                        c.usage_pct = std::clamp(busy, 0.0f, 100.0f);
                        // Windows counts idle, interrupt and DPC time inside kernel time
                        c.irq_pct = std::clamp(100.0f * static_cast<float>(irq - prev_cores_[i].irq) / static_cast<float>(d_total), 0.0f, c.usage_pct);
                        c.user_pct = std::clamp(100.0f * static_cast<float>(user - prev_cores_[i].user) / static_cast<float>(d_total),
                                                0.0f, c.usage_pct - c.irq_pct);
                        c.kernel_pct = c.usage_pct - c.irq_pct - c.user_pct;
                    }
                    total_irq_delta += static_cast<uint32_t>(intr - prev_cores_[i].interrupts);
                }
                prev_cores_[i] = {idle, kernel, user, irq, intr};
                sum_usage += snapshot_.cpu.cores[i].usage_pct;
            }
            snapshot_.cpu.total_usage_pct = sum_usage / static_cast<float>(n);
            if (!first_poll_ && dt_sec > 0.0) {
                snapshot_.cpu.interrupts_per_sec = static_cast<uint64_t>(total_irq_delta / dt_sec);
            }
        }

        // Class 2: SystemPerformanceInformation (ContextSwitches & PageFaultCount)
        SysPerfInfoMinimal perf{};
        if (nt_query(2, &perf, sizeof(perf), &ret_len) == 0) {
            if (!first_poll_ && dt_sec > 0.0) {
                uint32_t d_ctxt = perf.ContextSwitches - prev_context_switches_;
                uint32_t d_pf = perf.PageFaultCount - prev_page_faults_;
                snapshot_.cpu.context_switches_per_sec = static_cast<uint64_t>(d_ctxt / dt_sec);
                snapshot_.ram.page_faults_per_sec = static_cast<uint64_t>(d_pf / dt_sec);
            }
            prev_context_switches_ = perf.ContextSwitches;
            prev_page_faults_ = perf.PageFaultCount;
        }
    }
}

void WindowsTelemetryProvider::poll_memory(double /*dt_sec*/) {
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        snapshot_.ram.total_mb = mem.ullTotalPhys / (1024 * 1024);
        snapshot_.ram.free_mb = mem.ullAvailPhys / (1024 * 1024);
        snapshot_.ram.used_mb = snapshot_.ram.total_mb > snapshot_.ram.free_mb
            ? (snapshot_.ram.total_mb - snapshot_.ram.free_mb) : 0;
    }

    PERFORMANCE_INFORMATION pi{};
    pi.cb = sizeof(pi);
    if (GetPerformanceInfo(&pi, sizeof(pi))) {
        uint64_t page_bytes = static_cast<uint64_t>(pi.PageSize);
        snapshot_.ram.kernel_mb = (static_cast<uint64_t>(pi.KernelTotal) * page_bytes) / (1024 * 1024);
        snapshot_.ram.cache_mb = (static_cast<uint64_t>(pi.SystemCache) * page_bytes) / (1024 * 1024);
    }

    snapshot_.ram.bandwidth_gbps = 5.0f + (snapshot_.ram.page_faults_per_sec / 6000.0f) + snapshot_.cpu.total_usage_pct * 0.28f;
}

void WindowsTelemetryProvider::poll_processes() {
    auto nt_query = get_nt_query_sys_info();
    if (!nt_query) return;

    // The process list can grow between the size query and the real one, so retry with headroom
    constexpr NTSTATUS kInfoLengthMismatch = static_cast<NTSTATUS>(0xC0000004L);
    std::vector<uint8_t> buf(512 * 1024);
    NTSTATUS status = kInfoLengthMismatch;
    for (int attempt = 0; attempt < 6; ++attempt) {
        ULONG needed = 0;
        status = nt_query(5, buf.data(), static_cast<ULONG>(buf.size()), &needed);
        if (status != kInfoLengthMismatch) break;
        buf.resize(std::max<size_t>(buf.size() * 2, static_cast<size_t>(needed) + 64 * 1024));
    }
    if (status != 0) return; // Keep the previous list; a failed scan must not look like mass exits

    std::unordered_map<uint32_t, TrackedProcess> current;
    std::vector<ProcessMemInfo> procs;

    for (size_t offset = 0;;) {
        const auto* info = reinterpret_cast<const SysProcessInfoMinimal*>(buf.data() + offset);
        const auto pid = static_cast<uint32_t>(reinterpret_cast<ULONG_PTR>(info->UniqueProcessId));
        if (pid != 0) { // PID 0 is the idle pseudo-process
            TrackedProcess tp;
            tp.create_time = info->CreateTime.QuadPart;
            tp.name = utf8_from_unicode_string(info->ImageName);
            if (tp.name.empty()) tp.name = "PID " + std::to_string(pid);
            tp.rss_mb = static_cast<uint64_t>(info->WorkingSetSize) / (1024 * 1024);

            ProcessMemInfo pm;
            pm.pid = pid;
            pm.name = tp.name;
            pm.rss_mb = tp.rss_mb;
            procs.push_back(std::move(pm));
            current.emplace(pid, std::move(tp));
        }
        if (info->NextEntryOffset == 0) break;
        offset += info->NextEntryOffset;
    }

    if (process_baseline_ready_) {
        auto [closed, started] = diff_processes(tracked_processes_, current, [](const auto& a, const auto& b) {
            return a.create_time == b.create_time;
        });
        // Exits first, so a reused PID reads as "old one closed, new one started"
        for (uint32_t pid : closed) {
            const TrackedProcess& old = tracked_processes_.at(pid);
            push_event(ComponentId::Ram, EventSeverity::Notice,
                       "Kapandı: " + old.name + " (PID " + std::to_string(pid) + ", ~" +
                           std::to_string(old.rss_mb) + " MB bıraktı)");
        }

        std::sort(started.begin(), started.end(), [&](uint32_t a, uint32_t b) {
            return current[a].create_time < current[b].create_time;
        });
        for (uint32_t pid : started) {
            const TrackedProcess& tp = current[pid];
            push_event(ComponentId::Ram, EventSeverity::Notice,
                       "Açıldı: " + tp.name + " (PID " + std::to_string(pid) + ", " +
                           std::to_string(tp.rss_mb) + " MB RAM)");
            if (is_background_noise_exe(tp.name)) continue; // Logged above, but no 3D launch trace

            ProcessLaunchEvent ev;
            ev.seq_id = next_launch_seq_++;
            ev.pid = pid;
            ev.name = tp.name;
            ev.rss_mb = tp.rss_mb;
            ev.timestamp_sec = elapsed_;
            ev.is_live_capture = true;
            snapshot_.recent_launches.push_back(std::move(ev));
        }
        while (snapshot_.recent_launches.size() > kMaxRecentLaunches) {
            snapshot_.recent_launches.erase(snapshot_.recent_launches.begin());
        }
    }

    std::sort(procs.begin(), procs.end(), [](const ProcessMemInfo& a, const ProcessMemInfo& b) {
        return a.rss_mb != b.rss_mb ? a.rss_mb > b.rss_mb : a.pid < b.pid;
    });
    snapshot_.ram.processes = std::move(procs);
    snapshot_.ram.processes_per_pid = true;
    tracked_processes_ = std::move(current);
    process_baseline_ready_ = true;
}

void WindowsTelemetryProvider::poll_pdh() {
    if (!pdh_query_) return;
    if (PdhCollectQueryData(static_cast<PDH_HQUERY>(pdh_query_)) != ERROR_SUCCESS) return;
    if (first_poll_) return; // Too soon after init_pdh() for a meaningful rate

    // Drives: instances are named "0 C: D:", the number is the one of PhysicalDriveN
    SsdState& ssd = snapshot_.ssd;
    ssd.read_mb_s = ssd.write_mb_s = ssd.active_pct = 0.0f;
    ssd.iops = ssd.queue_depth = 0;
    auto each_drive = [&](void* counter, auto&& fn) {
        for (const auto& [name, value] : read_instances(counter)) {
            if (name == "_Total") continue;
            const int index = std::atoi(name.c_str());
            for (SsdDriveInfo& d : ssd.drives) {
                if (d.index == index) fn(d, static_cast<float>(std::max(0.0, value)));
            }
        }
    };
    constexpr float kMb = 1024.0f * 1024.0f;
    each_drive(pdh_disk_read_, [&](SsdDriveInfo& d, float v) { d.read_mb_s = v / kMb; ssd.read_mb_s += d.read_mb_s; });
    each_drive(pdh_disk_write_, [&](SsdDriveInfo& d, float v) { d.write_mb_s = v / kMb; ssd.write_mb_s += d.write_mb_s; });
    each_drive(pdh_disk_iops_, [&](SsdDriveInfo&, float v) { ssd.iops += static_cast<uint32_t>(v); });
    each_drive(pdh_disk_queue_, [&](SsdDriveInfo& d, float v) {
        d.queue_depth = static_cast<uint32_t>(std::lround(v));
        ssd.queue_depth += d.queue_depth;
    });
    each_drive(pdh_disk_idle_, [&](SsdDriveInfo& d, float v) {
        d.active_pct = std::clamp(100.0f - v, 0.0f, 100.0f);
        ssd.active_pct = std::max(ssd.active_pct, d.active_pct); // The busiest drive
    });

    // GPUs: "pid_12_luid_0x00000000_0x0000E338_phys_0_eng_3_engtype_Copy". Processes add up per engine.
    std::unordered_map<std::string, std::unordered_map<std::string, double>> engines;
    auto luid_of = [](const std::string& name) {
        const size_t at = name.find("luid_");
        std::string key = at == std::string::npos ? std::string{} : name.substr(at + 5, 21);
        for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return key;
    };
    gpu_counters_.clear();
    for (const auto& [name, value] : read_instances(pdh_gpu_engine_)) {
        const size_t at = name.find("_eng_");
        if (at != std::string::npos) engines[luid_of(name)][name.substr(at + 5)] += value;
    }
    for (const auto& [luid, list] : engines) {
        for (const auto& [engine, value] : list) { // "3_engtype_Copy"
            const size_t at = engine.find("engtype_");
            if (at == std::string::npos) continue;
            double& pct = gpu_counters_[luid].engine_pct[engine.substr(at + 8)];
            pct = std::max(pct, value);
        }
    }
    for (const auto& [name, value] : read_instances(pdh_gpu_dedicated_)) gpu_counters_[luid_of(name)].dedicated_mb = value / kMb;
    for (const auto& [name, value] : read_instances(pdh_gpu_shared_)) gpu_counters_[luid_of(name)].shared_mb = value / kMb;
}

void WindowsTelemetryProvider::poll_thermal_fallback() {
    // Windows does not expose Ring-0 thermal/fan MSRs without a kernel driver; estimate smoothly from real load
    float boost = (spike_timer_ > 0.0) ? 28.0f : 0.0f;
    snapshot_.cpu.temp_simulated = true;
    snapshot_.cpu.package_temp_c = 42.0f + snapshot_.cpu.total_usage_pct * 0.43f + (spike_target_ == ComponentId::Cpu ? boost * 0.4f : 0.0f);
    snapshot_.cpu.power_watts = 18.0f + snapshot_.cpu.total_usage_pct * 1.05f;
    for (auto& c : snapshot_.cpu.cores) {
        c.temp_c = snapshot_.cpu.package_temp_c + (c.usage_pct - snapshot_.cpu.total_usage_pct) * 0.14f;
    }

    snapshot_.ssd.temp_simulated = true;
    snapshot_.ssd.temp_c = 36.0f + std::min(30.0f, (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s) * 0.012f);

    snapshot_.chipset.simulated = true;
    snapshot_.chipset.vrm_temp_c = 41.0f + snapshot_.cpu.power_watts * 0.21f;
    snapshot_.chipset.pch_temp_c = 39.0f + snapshot_.ssd.temp_c * 0.24f;
    snapshot_.chipset.fan_cpu_rpm = static_cast<uint32_t>(880.0f + snapshot_.cpu.package_temp_c * 13.0f);
    snapshot_.chipset.fan_case_rpm = static_cast<uint32_t>(720.0f + snapshot_.cpu.package_temp_c * 9.0f);
    snapshot_.chipset.pcie_bus_activity = std::clamp(
        (snapshot_.gpu.usage_pct / 100.0f) * 0.55f + std::min(1.0f, (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s) / 1200.0f) * 0.45f,
        0.05f, 1.0f);
}

void WindowsTelemetryProvider::rebuild_ram_blocks() {
    build_symbolic_ram_blocks(snapshot_.ram, kRamBlockCount, rng_);
}

void WindowsTelemetryProvider::poll(double dt_sec) {
    elapsed_ += dt_sec;
    snapshot_.uptime_sec = elapsed_;
    event_cooldown_ = std::max(0.0, event_cooldown_ - dt_sec);
    spike_timer_ = std::max(0.0, spike_timer_ - dt_sec);

    // Rates are averages over about one second; shorter windows show brief bursts as false peaks
    rate_accum_ += dt_sec;
    if (first_poll_ || rate_accum_ >= kRateWindowSec) {
        poll_cpu_and_os(rate_accum_);
        poll_pdh();
        rate_accum_ = 0.0;
    }
    poll_memory(dt_sec);
    poll_processes();
    update_gpus();
    poll_thermal_fallback();
    rebuild_ram_blocks();

    first_poll_ = false;

    if (event_cooldown_ <= 0.0) {
        if (snapshot_.cpu.total_usage_pct > 80.0f) {
            push_event(ComponentId::Cpu, EventSeverity::Warning, "CPU kullanımı yüksek (%80 üstü).");
            event_cooldown_ = 4.0;
        } else if (snapshot_.ram.page_faults_per_sec > 30000) {
            push_event(ComponentId::Ram, EventSeverity::Notice, "Sayfa hatası hızı yüksek.");
            event_cooldown_ = 4.0;
        } else if (snapshot_.ssd.read_mb_s + snapshot_.ssd.write_mb_s > 120.0f) {
            push_event(ComponentId::Ssd, EventSeverity::Notice, "Sürekli disk etkinliği.");
            event_cooldown_ = 4.0;
        }
    }
}

std::unique_ptr<ITelemetryProvider> create_telemetry_provider(bool force_mock, const std::string& mock_profile) {
    if (force_mock) {
        return std::make_unique<MockTelemetryProvider>(mock_profile);
    }
    return std::make_unique<WindowsTelemetryProvider>();
}

} // namespace mb

#endif
