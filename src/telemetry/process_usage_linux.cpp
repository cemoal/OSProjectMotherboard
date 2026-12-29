#if defined(__linux__)

#include "telemetry/powershell_child.hpp"
#include "telemetry/process_usage.hpp"
#include "telemetry/self_cost.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <unistd.h>

namespace fs = std::filesystem;

namespace mb {

namespace {

double now_sec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string read_text(const fs::path& p) {
    std::ifstream f(p);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string item;
    std::istringstream is(s);
    while (std::getline(is, item, sep)) out.push_back(item);
    if (!s.empty() && s.back() == sep) out.emplace_back();
    return out;
}

bool parse_u64(const std::string& s, uint64_t& out) {
    if (s.empty() || !std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); })) return false;
    out = std::strtoull(s.c_str(), nullptr, 10);
    return true;
}

// ---------------------------------------------------------------------------------------
// Native Linux: /proc/<pid>/{stat,statm,io} and the DRM fdinfo GPU counters
// ---------------------------------------------------------------------------------------
class ProcfsBackend final : public IProcessUsageBackend {
public:
    bool io_disk_only() const override { return true; }

    std::vector<RawSample> sample(const std::vector<ProcessTarget>& targets) override {
        std::vector<RawSample> out;
        gpu_.resize(targets.size());
        const double t = now_sec(); // One time for the whole pass, so that two exes cover the same span
        for (size_t i = 0; i < targets.size(); ++i) out.push_back(sample_one(targets[i], gpu_[i], t));
        return out;
    }

private:
    struct GpuBase { // Counters of the sample before
        ProcessTarget target;
        std::map<std::string, uint64_t> busy_ns;
        double time = 0.0;
    };

    static RawSample sample_one(const ProcessTarget& target, GpuBase& gpu, double t) {
        RawSample s;
        s.ok = true;
        s.time_sec = t;
        s.cpu_count = static_cast<uint32_t>(std::max(1L, sysconf(_SC_NPROCESSORS_ONLN)));

        RawProcess p;
        if (!target.group) {
            if (read_process(target.pid, nullptr, p)) s.processes.push_back(p);
        } else {
            std::error_code ec;
            fs::directory_iterator it("/proc", ec), end;
            if (ec) s.ok = false;
            for (; !ec && it != end; it.increment(ec)) {
                uint64_t pid = 0;
                if (parse_u64(it->path().filename().string(), pid) &&
                    read_process(static_cast<uint32_t>(pid), &target.name, p)) {
                    s.processes.push_back(p);
                }
            }
        }
        read_gpu(target, gpu, s);
        return s;
    }

    static bool read_process(uint32_t pid, const std::string* required_name, RawProcess& p) {
        const fs::path dir = fs::path("/proc") / std::to_string(pid);
        const std::string stat = read_text(dir / "stat");
        const size_t open = stat.find('('), close = stat.rfind(')'); // The name itself may contain ')'
        if (open == std::string::npos || close == std::string::npos) return false;
        if (required_name && stat.substr(open + 1, close - open - 1) != *required_name) return false;

        std::istringstream rest(stat.substr(close + 1));
        std::vector<std::string> f{std::istream_iterator<std::string>(rest), {}};
        if (f.size() < 20 || f[0] == "Z" || f[0] == "X") return false; // f[0] is field 3, state

        p = RawProcess{};
        p.pid = pid;
        uint64_t utime = 0, stime = 0;
        const long hz = sysconf(_SC_CLK_TCK);
        p.has_cpu = hz > 0 && parse_u64(f[11], utime) && parse_u64(f[12], stime);
        if (p.has_cpu) {
            p.cpu_100ns = (utime + stime) * (10'000'000ULL / static_cast<uint64_t>(hz));
            p.kernel_100ns = stime * (10'000'000ULL / static_cast<uint64_t>(hz));
        }
        uint64_t minor = 0, threads = 0;
        p.has_faults = p.has_hard_faults = parse_u64(f[7], minor) && parse_u64(f[9], p.hard_faults);
        p.faults = minor + p.hard_faults;
        if (parse_u64(f[17], threads)) p.threads = static_cast<uint32_t>(threads);
        parse_u64(f[19], p.start_id);

        std::ifstream statm(dir / "statm");
        uint64_t size_pages = 0, rss_pages = 0, shared_pages = 0;
        if (statm >> size_pages >> rss_pages >> shared_pages) {
            const uint64_t page = static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
            p.working_bytes = rss_pages * page;
            p.ram_bytes = (rss_pages - std::min(rss_pages, shared_pages)) * page;
            p.has_ram = true;
        }

        // Only readable for the user's own processes (or as root)
        std::ifstream io(dir / "io");
        std::string key;
        uint64_t value = 0;
        int seen = 0;
        while (io >> key >> value) {
            if (key == "read_bytes:") { p.read_bytes = value; ++seen; }
            if (key == "write_bytes:") { p.write_bytes = value; ++seen; }
        }
        p.has_io = seen == 2;
        return true;
    }

    // amdgpu, i915/xe and nouveau publish per-client GPU time in fdinfo. The proprietary
    // NVIDIA driver does not; an exe that has it open then stays without GPU values.
    static void read_gpu(const ProcessTarget& target, GpuBase& prev, RawSample& s) {
        if (!(target == prev.target)) {
            prev.target = target;
            prev.time = 0.0;
        }
        std::map<std::string, uint64_t> busy_ns; // "device|client|engine"
        std::set<std::string> clients;
        double vram = 0.0;
        bool has_engine = false, has_vram = false, complete = true, opened = false;

        for (const RawProcess& p : s.processes) {
            const fs::path dir = fs::path("/proc") / std::to_string(p.pid);
            std::error_code ec;
            fs::directory_iterator it(dir / "fd", ec), end;
            if (ec) { complete = false; continue; }
            for (; !ec && it != end; it.increment(ec)) {
                std::error_code link_ec;
                const std::string file = fs::read_symlink(it->path(), link_ec).string();
                for (const char* node : {"/dev/dri/", "/dev/nvidia", "/dev/kfd", "/dev/dxg"}) {
                    opened = opened || link_ec || file.rfind(node, 0) == 0;
                }
                if (file.rfind("/dev/dri/", 0) != 0) continue;

                std::string device, client;
                std::map<std::string, uint64_t> engines;
                double resident = 0.0, legacy = 0.0;
                bool has_resident = false, has_legacy = false;
                std::istringstream info(read_text(dir / "fdinfo" / it->path().filename()));
                std::string line;
                while (std::getline(info, line)) {
                    const size_t colon = line.find(':');
                    if (colon == std::string::npos) continue;
                    const std::string key = line.substr(0, colon);
                    std::istringstream vs(line.substr(colon + 1));
                    std::string value, unit;
                    vs >> value >> unit;
                    uint64_t n = 0;
                    if (key == "drm-pdev") device = value;
                    else if (key == "drm-client-id") client = value;
                    else if (!parse_u64(value, n)) continue;
                    else if (key.rfind("drm-engine-", 0) == 0 && unit == "ns") engines[key.substr(11)] = n;
                    else if (key.rfind("drm-resident-vram", 0) == 0) { resident += to_mb(n, unit); has_resident = true; }
                    else if (key.rfind("drm-memory-vram", 0) == 0) { legacy += to_mb(n, unit); has_legacy = true; }
                }
                // Duplicated descriptors report the same client again
                if (client.empty() || !clients.insert(device + "|" + client).second) continue;
                for (const auto& [name, ns] : engines) {
                    busy_ns[device + "|" + client + "|" + name] = ns;
                    has_engine = true;
                }
                if (has_resident || has_legacy) {
                    vram += has_resident ? resident : legacy;
                    has_vram = true;
                }
            }
        }

        if (complete && !opened && !s.processes.empty()) { // Work reaches a GPU only through its device file
            s.gpu_pct = s.vram_mb = {true, 0.0f};
            s.gpu_engines.mark_read();
        }
        if (complete && has_vram) s.vram_mb = {true, static_cast<float>(vram)};
        const double t = now_sec();
        if (complete && has_engine) {
            if (prev.time > 0.0 && t > prev.time) {
                std::map<std::string, double> load; // "device|engine"
                for (const auto& [key, ns] : busy_ns) {
                    const auto it = prev.busy_ns.find(key);
                    const uint64_t base = it != prev.busy_ns.end() ? std::min(it->second, ns) : 0;
                    const size_t a = key.find('|'), b = key.find('|', a + 1);
                    load[key.substr(0, a) + key.substr(b)] += static_cast<double>(ns - base);
                }
                double top = 0.0;
                for (const auto& [_, ns] : load) top = std::max(top, ns);
                s.gpu_pct = {true, static_cast<float>(std::clamp(top / ((t - prev.time) * 1e7), 0.0, 100.0))};
            }
            prev.busy_ns = std::move(busy_ns);
            prev.time = t;
        } else {
            prev.time = 0.0;
        }
    }

    static double to_mb(uint64_t n, const std::string& unit) {
        if (unit == "KiB") return static_cast<double>(n) / 1024.0;
        if (unit == "MiB") return static_cast<double>(n);
        return static_cast<double>(n) / (1024.0 * 1024.0);
    }

    std::vector<GpuBase> gpu_; // One per target
};

// ---------------------------------------------------------------------------------------
// WSL2: the process list holds Windows PIDs, which /proc knows nothing about. One
// PowerShell process stays open and answers a request line per sample; it ends by itself
// when its stdin is closed.
// ---------------------------------------------------------------------------------------
// Request: "P|<pid>" or "G|<exe name>", a second target follows after another '|'. One pass answers for all
// targets, so they share the same interval. Everything comes from raw performance counters, which need no rights on
// the processes and cost a few milliseconds; the same values through WMI took ten times as long.
constexpr const char* kHostScript = R"PS(
$ErrorActionPreference = 'Stop';
$utf8 = New-Object Text.UTF8Encoding($false);
$in = New-Object IO.StreamReader([Console]::OpenStandardInput(), $utf8);
$out = New-Object IO.StreamWriter([Console]::OpenStandardOutput(), $utf8);
$me = [Diagnostics.Process]::GetCurrentProcess();
$v2 = [Diagnostics.PerformanceCounterCategory]::Exists('Process V2');
$pc = New-Object Diagnostics.PerformanceCounterCategory $(if ($v2) { 'Process V2' } else { 'Process' });
$gpu = [Diagnostics.PerformanceCounterCategory]::Exists('GPU Engine') -and [Diagnostics.PerformanceCounterCategory]::Exists('GPU Process Memory');
if ($gpu) {
  $gc = New-Object Diagnostics.PerformanceCounterCategory 'GPU Engine';
  $mc = New-Object Diagnostics.PerformanceCounterCategory 'GPU Process Memory';
}
$names = 'Elapsed Time', '% User Time', '% Privileged Time', 'Working Set - Private', 'Working Set', 'IO Read Bytes/sec', 'IO Write Bytes/sec', 'Thread Count', 'Page Faults/sec';
while ($null -ne ($l = $in.ReadLine())) {
  $q = $l.Split('|');
  $ok = 1; $ids = @{}; $rows = @();
  try {
    for ($i = 0; $i -lt $q.Length; $i += 2) {
      $k = [int]($i / 2);
      if ($q[$i] -eq 'P') { $ids[[string][uint32]$q[$i + 1]] = $k; continue }
      $base = $q[$i + 1]; if ($base -like '*.exe') { $base = $base.Substring(0, $base.Length - 4) }
      foreach ($p in [Diagnostics.Process]::GetProcessesByName($base)) { $ids[[string]$p.Id] = $k; $p.Dispose() }
    }
    if ($ids.Count -gt 0) {
      $all = $pc.ReadCategory();
      $id = $all['ID Process'];
      foreach ($n in $all['Working Set'].Keys) {
        $x = if ($v2) { $n.Substring($n.LastIndexOf(':') + 1) } else { [string]$id[$n].RawValue }
        if ($n -ne '_total' -and $x -ne '0' -and $ids.ContainsKey($x)) { $rows += 'P|' + $ids[$x] + '|' + $x + '|' + (@($names | ForEach-Object { $all[$_][$n].RawValue }) -join '|') }
      }
    }
  } catch { $ok = 0 }
  $ms = [int64]([Diagnostics.Stopwatch]::GetTimestamp() * 1000.0 / [Diagnostics.Stopwatch]::Frequency);
  $out.WriteLine('S|' + $ok + '|' + $ms + '|' + [Environment]::ProcessorCount);
  if ($ok) { foreach ($r in $rows) { $out.WriteLine($r) } }
  if ($gpu -and $ok -and $rows.Count -gt 0) {
    try {
      $e = $gc.ReadCategory()['Utilization Percentage']; $m = $mc.ReadCategory()['Dedicated Usage'];
      $g = @();
      foreach ($n in $e.Keys) { $y = $n.Split([char[]]'_', 3); if ($ids.ContainsKey($y[1])) { $v = $e[$n]; $g += 'E|' + $y[1] + '|' + $y[2] + '|' + $v.RawValue + '|' + $v.Sample.TimeStamp100nSec } }
      foreach ($n in $m.Keys) { $y = $n.Split([char[]]'_', 3); if ($ids.ContainsKey($y[1])) { $g += 'V|' + $y[1] + '|' + $m[$n].RawValue } }
      foreach ($r in $g) { $out.WriteLine($r) }
      $out.WriteLine('GPUOK');
    } catch { }
  }
  $me.Refresh();
  $out.WriteLine('SELF|' + [int64]$me.TotalProcessorTime.TotalMilliseconds);
  $out.WriteLine('END');
  $out.Flush();
}
)PS";

class WslHostBackend final : public IProcessUsageBackend {
public:
    explicit WslHostBackend(std::string shell) : shell_(std::move(shell), kHostScript) {}

    void cancel() override { shell_.cancel(); }

    std::vector<RawSample> sample(const std::vector<ProcessTarget>& targets) override {
        std::vector<RawSample> s(targets.size());
        std::string request;
        for (const ProcessTarget& t : targets) {
            request += (request.empty() ? "" : "|") + (t.group ? "G|" + t.name : "P|" + std::to_string(t.pid));
        }
        std::vector<std::string> lines;
        if (!shell_.ask(request, lines)) return s;
        if (targets != gpu_targets_ || shell_.starts() != gpu_child_) { // No earlier counters to compare with
            gpu_targets_ = targets;
            gpu_child_ = shell_.starts();
            has_gpu_base_ = false;
        }
        parse(lines, s);
        return s;
    }

private:
    void parse(const std::vector<std::string>& lines, std::vector<RawSample>& out) {
        std::map<std::string, size_t> owner;     // PID -> target
        std::map<std::string, uint64_t> running; // Same keys as gpu_base_
        std::vector<double> vram(out.size(), 0.0);
        std::vector<bool> vram_ok(out.size(), true);
        uint64_t ms = 0, stamp = 0, n = 0;
        bool gpu_ok = false;

        for (const std::string& line : lines) {
            const auto f = split(line, '|');
            if (f.empty()) continue;
            if (f[0] == "S" && f.size() == 4) {
                const bool ok = f[1] == "1" && parse_u64(f[2], ms);
                for (RawSample& s : out) {
                    s.ok = ok;
                    s.time_sec = static_cast<double>(ms) / 1000.0;
                    if (parse_u64(f[3], n)) s.cpu_count = static_cast<uint32_t>(n);
                }
            } else if (f[0] == "P" && f.size() == 12 && parse_u64(f[1], n) && n < out.size()) {
                const size_t target = static_cast<size_t>(n);
                if (!parse_u64(f[2], n)) continue;
                RawProcess p;
                p.pid = static_cast<uint32_t>(n);
                parse_u64(f[3], p.start_id);
                uint64_t threads = 0;
                p.has_cpu = parse_u64(f[4], p.cpu_100ns) && parse_u64(f[5], p.kernel_100ns);
                p.cpu_100ns += p.kernel_100ns;
                p.has_ram = parse_u64(f[6], p.ram_bytes) && parse_u64(f[7], p.working_bytes);
                p.has_io = parse_u64(f[8], p.read_bytes) && parse_u64(f[9], p.write_bytes);
                if (parse_u64(f[10], threads)) p.threads = static_cast<uint32_t>(threads);
                p.has_faults = parse_u64(f[11], p.faults); // Windows does not tell here which of them read a disk
                out[target].processes.push_back(p);
                owner[f[2]] = target;
            } else if (f[0] == "E" && f.size() == 5 && owner.count(f[1]) && parse_u64(f[3], n)) {
                running[f[1] + "|" + f[2]] = n;
                parse_u64(f[4], stamp); // The same for every row of one query
            } else if (f[0] == "V" && f.size() == 3 && owner.count(f[1])) {
                const size_t target = owner[f[1]];
                if (parse_u64(f[2], n)) vram[target] += static_cast<double>(n) / (1024.0 * 1024.0);
                else vram_ok[target] = false;
            } else if (f[0] == "SELF" && f.size() == 2 && parse_u64(f[1], n)) {
                report_helper_cpu("exe", static_cast<double>(n));
            } else if (f[0] == "GPUOK") {
                gpu_ok = true;
            }
        }
        if (!gpu_ok) {
            has_gpu_base_ = false;
            return;
        }

        for (size_t i = 0; i < out.size(); ++i) {
            if (vram_ok[i] && !out[i].processes.empty()) out[i].vram_mb = {true, static_cast<float>(vram[i])};
        }
        // The counters' own clock when both samples have one, otherwise that of the process list
        const double span = stamp > 0 && gpu_base_stamp_ > 0 ? static_cast<double>(stamp) - static_cast<double>(gpu_base_stamp_)
                                                             : (static_cast<double>(ms) - static_cast<double>(gpu_base_ms_)) * 1e4;
        if (has_gpu_base_ && span > 0.0) {
            std::vector<std::map<std::string, double>> load(out.size()); // Processes of one exe are added up per engine
            for (const auto& [key, time] : running) {
                const auto before = gpu_base_.find(key); // An engine that is new here started from zero
                const uint64_t base = before != gpu_base_.end() ? std::min(before->second, time) : 0;
                const size_t bar = key.find('|');
                load[owner[key.substr(0, bar)]][key.substr(bar + 1)] += 100.0 * static_cast<double>(time - base) / span;
            }
            for (size_t i = 0; i < out.size(); ++i) {
                if (out[i].processes.empty()) continue;
                double top = 0.0;
                out[i].gpu_engines.mark_read();
                for (const auto& [name, v] : load[i]) { // "luid_0x.._0x.._phys_0_eng_5_engtype_VideoEncode"
                    top = std::max(top, v);
                    const size_t type = name.find("engtype_");
                    if (type != std::string::npos) out[i].gpu_engines.add(name.substr(type + 8), static_cast<float>(std::min(v, 100.0)));
                }
                out[i].gpu_pct = {true, static_cast<float>(std::clamp(top, 0.0, 100.0))};
            }
        }
        gpu_base_ = std::move(running);
        gpu_base_ms_ = ms;
        gpu_base_stamp_ = stamp;
        has_gpu_base_ = true;
    }

    PowerShellChild shell_;
    uint64_t gpu_child_ = 0;
    std::vector<ProcessTarget> gpu_targets_;
    std::map<std::string, uint64_t> gpu_base_; // "pid|engine" -> running time in 100 ns at the sample before
    uint64_t gpu_base_ms_ = 0, gpu_base_stamp_ = 0;
    bool has_gpu_base_ = false;
};

} // namespace

std::unique_ptr<IProcessUsageBackend> create_process_usage_backend() {
    const std::string version = read_text("/proc/version");
    if (version.find("WSL") != std::string::npos || version.find("Microsoft") != std::string::npos) {
        return std::make_unique<WslHostBackend>(kPowerShell);
    }
    return std::make_unique<ProcfsBackend>();
}

std::unique_ptr<IProcessUsageBackend> create_procfs_backend_for_test() { return std::make_unique<ProcfsBackend>(); }

// Test hook: runs the WSL protocol against another PowerShell executable.
std::unique_ptr<IProcessUsageBackend> create_wsl_backend_for_test(const std::string& shell) {
    return std::make_unique<WslHostBackend>(shell);
}

} // namespace mb

#endif
