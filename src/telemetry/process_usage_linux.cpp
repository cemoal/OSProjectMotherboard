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

    RawSample sample(const ProcessTarget& target) override {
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
        read_gpu(target, s);
        return s;
    }

private:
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
    // NVIDIA driver does not, and then nothing is found and the metrics stay unavailable.
    void read_gpu(const ProcessTarget& target, RawSample& s) {
        if (!(target == gpu_target_)) {
            gpu_target_ = target;
            prev_gpu_time_ = 0.0;
        }
        std::map<std::string, uint64_t> busy_ns; // "device|client|engine"
        std::set<std::string> clients;
        double vram = 0.0;
        bool has_engine = false, has_vram = false, complete = true;

        for (const RawProcess& p : s.processes) {
            const fs::path dir = fs::path("/proc") / std::to_string(p.pid);
            std::error_code ec;
            fs::directory_iterator it(dir / "fd", ec), end;
            if (ec) { complete = false; continue; }
            for (; !ec && it != end; it.increment(ec)) {
                std::error_code link_ec;
                if (fs::read_symlink(it->path(), link_ec).string().rfind("/dev/dri/", 0) != 0) continue;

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

        if (complete && has_vram) s.vram_mb = {true, static_cast<float>(vram)};
        const double t = now_sec();
        if (complete && has_engine) {
            if (prev_gpu_time_ > 0.0 && t > prev_gpu_time_) {
                std::map<std::string, double> load; // "device|engine"
                for (const auto& [key, ns] : busy_ns) {
                    const auto it = prev_busy_ns_.find(key);
                    const uint64_t base = it != prev_busy_ns_.end() ? std::min(it->second, ns) : 0;
                    const size_t a = key.find('|'), b = key.find('|', a + 1);
                    load[key.substr(0, a) + key.substr(b)] += static_cast<double>(ns - base);
                }
                double top = 0.0;
                for (const auto& [_, ns] : load) top = std::max(top, ns);
                s.gpu_pct = {true, static_cast<float>(std::clamp(top / ((t - prev_gpu_time_) * 1e7), 0.0, 100.0))};
            }
            prev_busy_ns_ = std::move(busy_ns);
            prev_gpu_time_ = t;
        } else {
            prev_gpu_time_ = 0.0;
        }
    }

    static double to_mb(uint64_t n, const std::string& unit) {
        if (unit == "KiB") return static_cast<double>(n) / 1024.0;
        if (unit == "MiB") return static_cast<double>(n);
        return static_cast<double>(n) / (1024.0 * 1024.0);
    }

    ProcessTarget gpu_target_;
    std::map<std::string, uint64_t> prev_busy_ns_;
    double prev_gpu_time_ = 0.0;
};

// ---------------------------------------------------------------------------------------
// WSL2: the process list holds Windows PIDs, which /proc knows nothing about. One
// PowerShell process stays open and answers a request line per sample; it ends by itself
// when its stdin is closed.
// ---------------------------------------------------------------------------------------
constexpr const char* kPowerShell = "/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe";

// Request: "P|<pid>" or "G|<exe name>". Only single quotes, so no argument re-quoting is needed.
constexpr const char* kHostScript = R"PS(
$ErrorActionPreference = 'Stop';
$utf8 = New-Object Text.UTF8Encoding($false);
$in = New-Object IO.StreamReader([Console]::OpenStandardInput(), $utf8);
$out = New-Object IO.StreamWriter([Console]::OpenStandardOutput(), $utf8);
$ns = 'Win32_PerfFormattedData_GPUPerformanceCounters_';
$gpu = $null;
while ($null -ne ($l = $in.ReadLine())) {
  $v = $l.Substring(2);
  $one = $l[0] -eq 'P';
  $ok = 1; $ps = @();
  try {
    if ($one) { $f = 'ProcessId=' + [uint32]$v }
    else { $f = 'Name=''' + $v.Replace('\', '\\').Replace('''', '\''') + '''' }
    $ps = @(Get-CimInstance Win32_Process -Filter $f)
  } catch { $ok = 0 }
  $ms = [int64]([Diagnostics.Stopwatch]::GetTimestamp() * 1000.0 / [Diagnostics.Stopwatch]::Frequency);
  $out.WriteLine('S|' + $ok + '|' + $ms + '|' + [Environment]::ProcessorCount);
  $ids = @{};
  foreach ($p in $ps) {
    $ids[[string]$p.ProcessId] = 1;
    $c = ''; if ($p.CreationDate) { $c = $p.CreationDate.ToFileTimeUtc() }
    $t = ''; if ($null -ne $p.KernelModeTime -and $null -ne $p.UserModeTime) { $t = [uint64]$p.KernelModeTime + [uint64]$p.UserModeTime }
    $out.WriteLine('P|' + $p.ProcessId + '|' + $c + '|' + $t + '|' + $p.WorkingSetSize + '|' + $p.ReadTransferCount + '|' + $p.WriteTransferCount);
  }
  if ($ps.Count -gt 0) {
    try {
      if ($null -eq $gpu) { $gpu = @(Get-CimInstance ($ns + 'GPUEngine')).Count -gt 0 }
      if ($gpu) {
        $a = @{}; if ($one) { $a = @{ Filter = 'Name LIKE ''pid[_]' + [uint32]$v + '[_]%''' } }
        $e = @(Get-CimInstance ($ns + 'GPUEngine') @a);
        $m = @(Get-CimInstance ($ns + 'GPUProcessMemory') @a);
        foreach ($x in $e) { $n = $x.Name -split '_', 3; if ($ids[$n[1]]) { $out.WriteLine('E|' + $n[2] + '|' + $x.UtilizationPercentage) } }
        foreach ($x in $m) { $n = $x.Name -split '_', 3; if ($ids[$n[1]]) { $out.WriteLine('V|' + $x.DedicatedUsage) } }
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

    RawSample sample(const ProcessTarget& target) override {
        RawSample s;
        if (pid_ < 0 && !start_child()) return s;

        const std::string request =
            (target.group ? "G|" + target.name : "P|" + std::to_string(target.pid)) + "\n";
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
    static constexpr double kMaxGpuGapSec = 6.0;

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
        last_gpu_ms_ = 0;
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

    void parse(const std::vector<std::string>& lines, RawSample& s) {
        std::map<std::string, double> engines;
        uint64_t ms = 0, n = 0;
        double vram = 0.0;
        bool gpu_ok = false, vram_ok = true;

        for (const std::string& line : lines) {
            const auto f = split(line, '|');
            if (f.empty()) continue;
            if (f[0] == "S" && f.size() == 4) {
                s.ok = f[1] == "1" && parse_u64(f[2], ms);
                s.time_sec = static_cast<double>(ms) / 1000.0;
                if (parse_u64(f[3], n)) s.cpu_count = static_cast<uint32_t>(n);
            } else if (f[0] == "P" && f.size() == 7 && parse_u64(f[1], n)) {
                RawProcess p;
                p.pid = static_cast<uint32_t>(n);
                parse_u64(f[2], p.start_id);
                p.has_cpu = parse_u64(f[3], p.cpu_100ns);
                p.has_ram = parse_u64(f[4], p.ram_bytes);
                p.has_io = parse_u64(f[5], p.read_bytes) && parse_u64(f[6], p.write_bytes);
                s.processes.push_back(p);
            } else if (f[0] == "E" && f.size() == 3 && parse_u64(f[2], n)) {
                engines[f[1]] += static_cast<double>(n);
            } else if (f[0] == "V" && f.size() == 2) {
                if (parse_u64(f[1], n)) vram += static_cast<double>(n) / (1024.0 * 1024.0);
                else vram_ok = false;
            } else if (f[0] == "GPUOK") {
                gpu_ok = true;
            }
        }
        if (!gpu_ok) return;

        if (vram_ok) s.vram_mb = {true, static_cast<float>(vram)};
        // Utilization is averaged since the previous query; without a recent one it is only a baseline.
        const bool fresh = last_gpu_ms_ > 0 && ms - last_gpu_ms_ < static_cast<uint64_t>(kMaxGpuGapSec * 1000.0);
        last_gpu_ms_ = ms;
        if (fresh) {
            double top = 0.0;
            s.gpu_engines.mark_read();
            for (const auto& [name, v] : engines) { // "luid_0x.._0x.._phys_0_eng_5_engtype_VideoEncode"
                top = std::max(top, v);
                const size_t type = name.find("engtype_");
                if (type != std::string::npos) {
                    s.gpu_engines.add(name.substr(type + 8), static_cast<float>(std::min(v, 100.0)));
                }
            }
            s.gpu_pct = {true, static_cast<float>(std::clamp(top, 0.0, 100.0))};
        }
    }

    std::string shell_;
    std::atomic<bool> cancelled_{false};
    pid_t pid_ = -1;
    int to_child_ = -1;
    int from_child_ = -1;
    double last_start_ = 0.0;
    uint64_t last_gpu_ms_ = 0;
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

// Test hook: runs the WSL protocol against another PowerShell executable.
std::unique_ptr<IProcessUsageBackend> create_wsl_backend_for_test(const std::string& shell) {
    return std::make_unique<WslHostBackend>(shell);
}

} // namespace mb

#endif
