#if defined(__linux__)

#include "telemetry/process_usage.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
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
        for (size_t i = 0; i < targets.size(); ++i) out.push_back(sample_one(targets[i], gpu_[i]));
        return out;
    }

private:
    struct GpuBase { // Counters of the sample before
        ProcessTarget target;
        std::map<std::string, uint64_t> busy_ns;
        double time = 0.0;
    };

    static RawSample sample_one(const ProcessTarget& target, GpuBase& gpu) {
        RawSample s;
        s.ok = true;
        s.time_sec = now_sec();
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
        if (p.has_cpu) p.cpu_100ns = (utime + stime) * (10'000'000ULL / static_cast<uint64_t>(hz));
        parse_u64(f[19], p.start_id);

        std::ifstream statm(dir / "statm");
        uint64_t size_pages = 0, rss_pages = 0;
        if (statm >> size_pages >> rss_pages) {
            p.ram_bytes = rss_pages * static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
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
constexpr const char* kPowerShell = "/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe";

// Request: "P|<pid>" or "G|<exe name>", a second target follows after another '|'. One pass answers for all
// targets, so they share the same interval. GPU time comes from the raw counters: the formatted class rounds to
// whole percent, which would turn light GPU work into a zero, and takes several times longer to query.
// Only single quotes, so no argument re-quoting is needed.
constexpr const char* kHostScript = R"PS(
$ErrorActionPreference = 'Stop';
$utf8 = New-Object Text.UTF8Encoding($false);
$in = New-Object IO.StreamReader([Console]::OpenStandardInput(), $utf8);
$out = New-Object IO.StreamWriter([Console]::OpenStandardOutput(), $utf8);
$ns = 'Win32_PerfRawData_GPUPerformanceCounters_';
$gpu = $null;
while ($null -ne ($l = $in.ReadLine())) {
  $q = $l.Split('|');
  $ok = 1; $ps = @(); $all = $true; $f = @();
  try {
    for ($i = 0; $i -lt $q.Length; $i += 2) {
      if ($q[$i] -eq 'P') { $f += 'ProcessId=' + [uint32]$q[$i + 1] }
      else { $all = $false; $f += 'Name=''' + $q[$i + 1].Replace('\', '\\').Replace('''', '\''') + '''' }
    }
    $ps = @(Get-CimInstance Win32_Process -Filter ($f -join ' OR '))
  } catch { $ok = 0 }
  $ms = [int64]([Diagnostics.Stopwatch]::GetTimestamp() * 1000.0 / [Diagnostics.Stopwatch]::Frequency);
  $out.WriteLine('S|' + $ok + '|' + $ms + '|' + [Environment]::ProcessorCount);
  $ids = @{};
  foreach ($p in $ps) {
    $k = 0;
    for ($i = 0; $i -lt $q.Length; $i += 2) {
      if (($q[$i] -eq 'P' -and [string]$p.ProcessId -eq $q[$i + 1]) -or ($q[$i] -eq 'G' -and $p.Name -eq $q[$i + 1])) { $k = $i / 2 }
    }
    $ids[[string]$p.ProcessId] = 1;
    $c = ''; if ($p.CreationDate) { $c = $p.CreationDate.ToFileTimeUtc() }
    $t = ''; if ($null -ne $p.KernelModeTime -and $null -ne $p.UserModeTime) { $t = [uint64]$p.KernelModeTime + [uint64]$p.UserModeTime }
    $out.WriteLine('P|' + $k + '|' + $p.ProcessId + '|' + $c + '|' + $t + '|' + $p.WorkingSetSize + '|' + $p.ReadTransferCount + '|' + $p.WriteTransferCount);
  }
  if ($ps.Count -gt 0) {
    try {
      if ($null -eq $gpu) { $gpu = @(Get-CimInstance ($ns + 'GPUEngine')).Count -gt 0 }
      if ($gpu) {
        $a = @{}; if ($all) { $a = @{ Filter = (@($ids.Keys | ForEach-Object { 'Name LIKE ''pid[_]' + $_ + '[_]%''' }) -join ' OR ') } }
        $e = @(Get-CimInstance ($ns + 'GPUEngine') @a);
        $m = @(Get-CimInstance ($ns + 'GPUProcessMemory') @a);
        foreach ($x in $e) { $n = $x.Name -split '_', 3; if ($ids[$n[1]]) { $out.WriteLine('E|' + $n[1] + '|' + $n[2] + '|' + $x.UtilizationPercentage + '|' + $x.Timestamp_Sys100NS) } }
        foreach ($x in $m) { $n = $x.Name -split '_', 3; if ($ids[$n[1]]) { $out.WriteLine('V|' + $n[1] + '|' + $x.DedicatedUsage) } }
        $out.WriteLine('GPUOK');
      }
    } catch { }
  }
  $out.WriteLine('END');
  $out.Flush();
}
)PS";

class WslHostBackend final : public IProcessUsageBackend {
public:
    explicit WslHostBackend(std::string shell) : shell_(std::move(shell)) {}
    ~WslHostBackend() override { stop_child(); }

    void cancel() override { cancelled_.store(true); }

    std::vector<RawSample> sample(const std::vector<ProcessTarget>& targets) override {
        std::vector<RawSample> s(targets.size());
        if (pid_ < 0 && !start_child()) return s;
        if (targets != gpu_targets_) { // Another exe has no earlier counters to compare with
            gpu_targets_ = targets;
            has_gpu_base_ = false;
        }

        std::string request;
        for (const ProcessTarget& t : targets) {
            request += (request.empty() ? "" : "|") + (t.group ? "G|" + t.name : "P|" + std::to_string(t.pid));
        }
        request += "\n";
        std::vector<std::string> lines;
        if (!send(request) || !receive(lines)) {
            if (!cancelled_.load()) stop_child();
            return s;
        }
        parse(lines, s);
        return s;
    }

private:
    static constexpr double kReplyTimeoutSec = 20.0;
    static constexpr double kRestartDelaySec = 10.0;

    bool start_child() {
        const double t = now_sec();
        if (last_start_ > 0.0 && t - last_start_ < kRestartDelaySec) return false;
        last_start_ = t;

        // A dead child must be an error from write(), not a signal that ends the app.
        sigset_t pipe_signal;
        sigemptyset(&pipe_signal);
        sigaddset(&pipe_signal, SIGPIPE);
        pthread_sigmask(SIG_BLOCK, &pipe_signal, nullptr);

        int in[2], out[2];
        if (pipe2(in, O_CLOEXEC) != 0) return false;
        if (pipe2(out, O_CLOEXEC) != 0) {
            close(in[0]); close(in[1]);
            return false;
        }
        const pid_t child = fork();
        if (child == 0) {
            const int null_fd = open("/dev/null", O_WRONLY);
            dup2(in[0], STDIN_FILENO);
            dup2(out[1], STDOUT_FILENO);
            if (null_fd >= 0) dup2(null_fd, STDERR_FILENO);
            execl(shell_.c_str(), shell_.c_str(), "-NoProfile", "-NonInteractive", "-Command", kHostScript,
                  static_cast<char*>(nullptr));
            _exit(127);
        }
        close(in[0]);
        close(out[1]);
        if (child < 0) {
            close(in[1]); close(out[0]);
            return false;
        }
        pid_ = child;
        to_child_ = in[1];
        from_child_ = out[0];
        pending_.clear();
        has_gpu_base_ = false;
        return true;
    }

    void stop_child() {
        if (pid_ < 0) return;
        close(to_child_);
        close(from_child_);
        bool ended = false;
        for (int i = 0; i < 20 && !ended; ++i) {
            ended = waitpid(pid_, nullptr, WNOHANG) != 0;
            if (!ended) usleep(50'000);
        }
        if (!ended) {
            kill(pid_, SIGKILL);
            waitpid(pid_, nullptr, 0);
        }
        pid_ = -1;
    }

    bool send(const std::string& text) const {
        return write(to_child_, text.data(), text.size()) == static_cast<ssize_t>(text.size());
    }

    bool receive(std::vector<std::string>& lines) {
        const double deadline = now_sec() + kReplyTimeoutSec;
        while (!cancelled_.load() && now_sec() < deadline) {
            size_t nl;
            while ((nl = pending_.find('\n')) != std::string::npos) {
                std::string line = pending_.substr(0, nl);
                pending_.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line == "END") return true;
                lines.push_back(std::move(line));
            }
            pollfd pfd{from_child_, POLLIN, 0};
            if (poll(&pfd, 1, 100) <= 0) continue;
            char buf[4096];
            const ssize_t n = read(from_child_, buf, sizeof(buf));
            if (n <= 0) return false;
            pending_.append(buf, static_cast<size_t>(n));
        }
        return false;
    }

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
            } else if (f[0] == "P" && f.size() == 8 && parse_u64(f[1], n) && n < out.size()) {
                const size_t target = static_cast<size_t>(n);
                if (!parse_u64(f[2], n)) continue;
                RawProcess p;
                p.pid = static_cast<uint32_t>(n);
                parse_u64(f[3], p.start_id);
                p.has_cpu = parse_u64(f[4], p.cpu_100ns);
                p.has_ram = parse_u64(f[5], p.ram_bytes);
                p.has_io = parse_u64(f[6], p.read_bytes) && parse_u64(f[7], p.write_bytes);
                out[target].processes.push_back(p);
                owner[f[2]] = target;
            } else if (f[0] == "E" && f.size() == 5 && owner.count(f[1]) && parse_u64(f[3], n)) {
                running[f[1] + "|" + f[2]] = n;
                parse_u64(f[4], stamp); // The same for every row of one query
            } else if (f[0] == "V" && f.size() == 3 && owner.count(f[1])) {
                const size_t target = owner[f[1]];
                if (parse_u64(f[2], n)) vram[target] += static_cast<double>(n) / (1024.0 * 1024.0);
                else vram_ok[target] = false;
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

    std::string shell_;
    std::atomic<bool> cancelled_{false};
    pid_t pid_ = -1;
    int to_child_ = -1;
    int from_child_ = -1;
    double last_start_ = 0.0;
    std::vector<ProcessTarget> gpu_targets_;
    std::map<std::string, uint64_t> gpu_base_; // "pid|engine" -> running time in 100 ns at the sample before
    uint64_t gpu_base_ms_ = 0, gpu_base_stamp_ = 0;
    bool has_gpu_base_ = false;
    std::string pending_;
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
