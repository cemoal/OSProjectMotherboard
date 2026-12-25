#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "telemetry/process_usage.hpp"

#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cwchar>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace mb {

namespace {

constexpr double kMaxGpuGapSec = 4.0;

double now_sec() {
    LARGE_INTEGER freq{}, ticks{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&ticks);
    return static_cast<double>(ticks.QuadPart) / static_cast<double>(freq.QuadPart);
}

std::wstring widen(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(std::max(n, 0)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

uint64_t to_u64(const FILETIME& ft) {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

// PIDs of every target from one pass over the system process list. Needs no rights on the processes.
bool find_pids(const std::vector<ProcessTarget>& targets, std::vector<std::vector<uint32_t>>& pids) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    std::vector<std::wstring> names;
    for (const ProcessTarget& t : targets) names.push_back(widen(t.name));
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    const bool ok = Process32FirstW(snap, &pe) != FALSE;
    if (ok) {
        do {
            for (size_t i = 0; i < targets.size(); ++i) {
                const bool match = targets[i].group ? _wcsicmp(pe.szExeFile, names[i].c_str()) == 0
                                                    : pe.th32ProcessID == targets[i].pid;
                if (match) pids[i].push_back(pe.th32ProcessID);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return ok;
}

RawProcess read_process(uint32_t pid) {
    RawProcess p;
    p.pid = pid;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return p; // Protected process: every metric stays unavailable

    FILETIME created{}, exited{}, kernel{}, user{};
    if (GetProcessTimes(h, &created, &exited, &kernel, &user)) {
        p.start_id = to_u64(created);
        p.cpu_100ns = to_u64(kernel) + to_u64(user);
        p.has_cpu = true;
    }
    PROCESS_MEMORY_COUNTERS mem{};
    mem.cb = sizeof(mem);
    if (GetProcessMemoryInfo(h, &mem, sizeof(mem))) {
        p.ram_bytes = mem.WorkingSetSize;
        p.has_ram = true;
    }
    IO_COUNTERS io{};
    if (GetProcessIoCounters(h, &io)) {
        p.read_bytes = io.ReadTransferCount;
        p.write_bytes = io.WriteTransferCount;
        p.has_io = true;
    }
    CloseHandle(h);
    return p;
}

// Instance names look like "pid_1234_luid_0x..._phys_0_eng_3_engtype_3D".
bool split_gpu_instance(const wchar_t* name, uint32_t& pid, std::wstring& engine) {
    if (std::wcsncmp(name, L"pid_", 4) != 0) return false;
    wchar_t* end = nullptr;
    pid = static_cast<uint32_t>(std::wcstoul(name + 4, &end, 10));
    if (end == name + 4) return false;
    engine = end;
    return true;
}

bool usable(DWORD status) {
    return status == PDH_CSTATUS_VALID_DATA || status == PDH_CSTATUS_NEW_DATA;
}

class WindowsProcessUsageBackend final : public IProcessUsageBackend {
public:
    WindowsProcessUsageBackend() {
        if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS) {
            query_ = nullptr;
            return;
        }
        // English names work on every Windows display language. Both counters are missing
        // on systems without a WDDM 2.x GPU driver; the metrics are then unavailable.
        if (PdhAddEnglishCounterW(query_, L"\\GPU Engine(*)\\Utilization Percentage", 0, &engine_) != ERROR_SUCCESS)
            engine_ = nullptr;
        if (PdhAddEnglishCounterW(query_, L"\\GPU Process Memory(*)\\Dedicated Usage", 0, &memory_) != ERROR_SUCCESS)
            memory_ = nullptr;
    }

    ~WindowsProcessUsageBackend() override {
        if (query_) PdhCloseQuery(query_);
    }

    std::vector<RawSample> sample(const std::vector<ProcessTarget>& targets) override {
        std::vector<RawSample> out(targets.size());
        std::vector<std::vector<uint32_t>> pids(targets.size());
        const bool ok = find_pids(targets, pids);
        const double t = now_sec();
        PidOwners owners;
        for (size_t i = 0; i < targets.size(); ++i) {
            out[i].ok = ok;
            out[i].time_sec = t;
            out[i].cpu_count = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
            for (uint32_t pid : pids[i]) {
                out[i].processes.push_back(read_process(pid));
                owners[pid] = i;
            }
        }
        if (!owners.empty()) read_gpu(owners, out);
        return out;
    }

private:
    using PidOwners = std::unordered_map<uint32_t, size_t>; // PID -> index of its target

    // Fills buffer_ and returns its items, or nullptr when the counter cannot be read.
    const PDH_FMT_COUNTERVALUE_ITEM_W* read_array(PDH_HCOUNTER counter, DWORD format, DWORD& count) {
        count = 0;
        if (!counter) return nullptr;
        // Instances come and go, so the size can grow between the two calls.
        for (int attempt = 0; attempt < 3; ++attempt) {
            DWORD bytes = static_cast<DWORD>(buffer_.size() * sizeof(PDH_FMT_COUNTERVALUE_ITEM_W));
            const PDH_STATUS st = PdhGetFormattedCounterArrayW(
                counter, format, &bytes, &count, buffer_.empty() ? nullptr : buffer_.data());
            if (st == ERROR_SUCCESS) return count > 0 && !buffer_.empty() ? buffer_.data() : nullptr;
            if (static_cast<DWORD>(st) != static_cast<DWORD>(PDH_MORE_DATA)) return nullptr;
            buffer_.resize(bytes / sizeof(PDH_FMT_COUNTERVALUE_ITEM_W) + 64);
        }
        return nullptr;
    }

    // The counters are collected once for all targets, so they cover the same interval
    void read_gpu(const PidOwners& owners, std::vector<RawSample>& out) {
        if (!query_ || (!engine_ && !memory_)) return;
        if (PdhCollectQueryData(query_) != ERROR_SUCCESS) {
            last_collect_ = 0.0;
            return;
        }
        const double t = now_sec();
        // Utilization is the average since the previous collection. Right after start or an
        // idle period that would describe the past, so this collection is only a baseline.
        const bool fresh = last_collect_ > 0.0 && t - last_collect_ < kMaxGpuGapSec;
        last_collect_ = t;

        DWORD count = 0;
        uint32_t pid = 0;
        std::wstring engine;

        if (fresh) {
            if (const auto* items = read_array(engine_, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, count)) {
                // Same rule as Task Manager: add the processes up per engine, show the busiest engine.
                struct Load {
                    std::map<std::wstring, double> engines;
                    bool found = false, readable = false;
                };
                std::vector<Load> loads(out.size());
                for (DWORD i = 0; i < count; ++i) {
                    if (!split_gpu_instance(items[i].szName, pid, engine)) continue;
                    const auto owner = owners.find(pid);
                    if (owner == owners.end()) continue;
                    Load& load = loads[owner->second];
                    load.found = true;
                    if (!usable(items[i].FmtValue.CStatus)) continue;
                    load.readable = true;
                    load.engines[engine] += items[i].FmtValue.doubleValue;
                }
                for (size_t k = 0; k < out.size(); ++k) {
                    RawSample& s = out[k];
                    double top = 0.0;
                    for (const auto& [name, v] : loads[k].engines) {
                        top = std::max(top, v);
                        const size_t type = name.find(L"engtype_");
                        if (type == std::wstring::npos) continue;
                        std::string ascii;
                        for (wchar_t c : name.substr(type + 8)) ascii += c < 128 ? static_cast<char>(c) : '?';
                        s.gpu_engines.add(ascii, static_cast<float>(std::min(v, 100.0)));
                    }
                    // Counter works but lists no engine for this exe: it really uses no GPU.
                    if (!s.processes.empty() && (loads[k].readable || !loads[k].found)) {
                        s.gpu_pct = {true, static_cast<float>(std::clamp(top, 0.0, 100.0))};
                        s.gpu_engines.mark_read();
                    }
                }
            }
        }

        if (const auto* items = read_array(memory_, PDH_FMT_LARGE, count)) {
            std::vector<double> bytes(out.size(), 0.0);
            std::vector<bool> complete(out.size(), true);
            for (DWORD i = 0; i < count; ++i) {
                if (!split_gpu_instance(items[i].szName, pid, engine)) continue;
                const auto owner = owners.find(pid);
                if (owner == owners.end()) continue;
                if (usable(items[i].FmtValue.CStatus)) bytes[owner->second] += static_cast<double>(items[i].FmtValue.largeValue);
                else complete[owner->second] = false;
            }
            for (size_t k = 0; k < out.size(); ++k) {
                if (complete[k] && !out[k].processes.empty()) out[k].vram_mb = {true, static_cast<float>(bytes[k] / (1024.0 * 1024.0))};
            }
        }
    }

    PDH_HQUERY query_ = nullptr;
    PDH_HCOUNTER engine_ = nullptr;
    PDH_HCOUNTER memory_ = nullptr;
    double last_collect_ = 0.0;
    std::vector<PDH_FMT_COUNTERVALUE_ITEM_W> buffer_;
};

} // namespace

std::unique_ptr<IProcessUsageBackend> create_process_usage_backend() {
    return std::make_unique<WindowsProcessUsageBackend>();
}

} // namespace mb

#endif
