#if defined(__linux__)

#include "telemetry/exe_detail.hpp"
#include "telemetry/powershell_child.hpp"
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

bool parse_u64(const std::string& s, uint64_t& out) {
    if (s.empty() || !std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); })) return false;
    out = std::strtoull(s.c_str(), nullptr, 10);
    return true;
}

// ---- Native Linux: /proc ----
struct Stat {
    std::string name;
    char state = '?';
    uint64_t parent = 0, cpu_ticks = 0, start = 0, core = 0;
    bool has_core = false;
};

bool read_stat(const fs::path& file, Stat& out) {
    const std::string text = read_text(file);
    const size_t open = text.find('('), close = text.rfind(')'); // The name itself may contain ')'
    if (open == std::string::npos || close == std::string::npos) return false;
    std::istringstream rest(text.substr(close + 1));
    const std::vector<std::string> f{std::istream_iterator<std::string>(rest), {}}; // f[0] is field 3, state
    uint64_t user = 0, kernel = 0;
    if (f.size() < 20 || !parse_u64(f[1], out.parent) || !parse_u64(f[11], user) || !parse_u64(f[12], kernel) ||
        !parse_u64(f[19], out.start)) return false;
    out.name = text.substr(open + 1, close - open - 1);
    out.state = f[0].front();
    out.cpu_ticks = user + kernel;
    out.has_core = f.size() > 36 && parse_u64(f[36], out.core);
    return true;
}

ThreadState linux_state(char c) {
    switch (c) {
        case 'R': return ThreadState::Running;
        case 'S': return ThreadState::Event;
        case 'D': return ThreadState::Disk;
        case 'T':
        case 't': return ThreadState::Suspended;
        default:  return ThreadState::Unknown;
    }
}

class ProcfsDetailBackend final : public IExeDetailBackend {
public:
    RawDetail sample(const ProcessTarget& target, DetailPart part) override {
        RawDetail d;
        d.part = part;
        d.time_sec = now_sec();
        std::error_code ec;
        for (fs::directory_iterator it("/proc", ec), end; !ec && it != end; it.increment(ec)) {
            uint64_t pid = 0;
            Stat s;
            if (!parse_u64(it->path().filename().string(), pid) || !read_stat(it->path() / "stat", s)) continue;
            if (s.state == 'Z' || s.state == 'X') continue;
            d.processes.push_back({static_cast<uint32_t>(pid), static_cast<uint32_t>(s.parent), s.start + 1, s.name});
        }
        d.ok = !d.processes.empty();
        if (part == DetailPart::Threads) {
            for (uint32_t pid : target_pids(target, d.processes)) read_threads(pid, d);
        } else if (part == DetailPart::Modules) {
            std::map<std::string, RawModule> all;
            for (uint32_t pid : target_pids(target, d.processes)) read_modules(pid, all, d);
            for (auto& [_, m] : all) d.modules.push_back(std::move(m));
        }
        return d;
    }

private:
    static void read_threads(uint32_t pid, RawDetail& d) {
        const uint64_t hz = static_cast<uint64_t>(std::max(1L, sysconf(_SC_CLK_TCK)));
        const fs::path dir = fs::path("/proc") / std::to_string(pid) / "task";
        std::error_code ec;
        bool any = false;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            uint64_t tid = 0;
            Stat s;
            if (!parse_u64(it->path().filename().string(), tid) || !read_stat(it->path() / "stat", s)) continue;
            any = true;
            d.threads.push_back({pid, static_cast<uint32_t>(tid), s.start + 1, true, s.cpu_ticks * (10'000'000ULL / hz),
                                 linux_state(s.state), s.has_core ? static_cast<int>(s.core) : -1, s.name});
        }
        if (!any) ++d.unreadable;
    }

    // maps is the kernel's own list of what is mapped, not the memory behind it. It opens only for processes
    // of the same user.
    static void read_modules(uint32_t pid, std::map<std::string, RawModule>& all, RawDetail& d) {
        const fs::path dir = fs::path("/proc") / std::to_string(pid);
        std::ifstream maps(dir / "maps");
        std::error_code ec;
        const fs::path exe = fs::read_symlink(dir / "exe", ec);
        if (!maps || ec) {
            ++d.unreadable;
            return;
        }
        const std::string home = exe.parent_path().string() + "/";
        const bool shared_home = home == "/usr/bin/" || home == "/bin/" || home == "/usr/sbin/" || home == "/sbin/" ||
                                 home == "/usr/lib/" || home == "/" || home == "/usr/local/bin/";
        std::set<std::string> files;
        std::string line;
        while (std::getline(maps, line)) {
            const size_t slash = line.find('/');
            if (slash == std::string::npos) continue;
            const std::string path = line.substr(slash);
            const std::string file = path.substr(path.rfind('/') + 1);
            const size_t so = file.find(".so");
            if (so == std::string::npos || (so + 3 != file.size() && file[so + 3] != '.' && file[so + 3] != ' ')) continue;
            files.insert(path);
        }
        for (const std::string& path : files) {
            RawModule& m = all[path];
            if (m.processes++ > 0) continue;
            m.file = path.substr(path.rfind('/') + 1);
            auto starts = [&](const std::string& p) { return path.compare(0, p.size(), p) == 0; };
            m.place = !shared_home && starts(home) ? ModulePlace::Own
                    : starts("/usr/lib") || starts("/lib") ? ModulePlace::System : ModulePlace::Other;
        }
    }
};

// ---- WSL2: asks Windows ----
// Request: "<T|M|R>|<P|G>|<pid or exe name>" for threads, modules or the relations between processes.
// Getters of a process that refuses give $null here. Process.Modules is the standard list of loaded files;
// Windows PowerShell leaves out most of a 32-bit process, which is reported as partial.
constexpr const char* kDetailScript = R"PS(
$utf8 = New-Object Text.UTF8Encoding($false);
$in = New-Object IO.StreamReader([Console]::OpenStandardInput(), $utf8);
$out = New-Object IO.StreamWriter([Console]::OpenStandardOutput(), $utf8);
$info = @{};
$win = $env:windir + '\';
$noFile = @{}; 'System', 'Secure System', 'Registry', 'Memory Compression', 'vmmem', 'vmmemWSL', 'Idle' | ForEach-Object { $noFile[$_] = 1 };
while ($null -ne ($l = $in.ReadLine())) {
  $q = $l.Split('|', 3);
  try {
    $ms = [int64]([Diagnostics.Stopwatch]::GetTimestamp() * 1000.0 / [Diagnostics.Stopwatch]::Frequency);
    if ($q[0] -eq 'R') {
      $ps = @(Get-CimInstance -Query 'SELECT ProcessId,ParentProcessId,Name,CreationDate FROM Win32_Process' -ErrorAction Stop);
      foreach ($p in $ps) {
        $c = ''; if ($p.CreationDate) { $c = $p.CreationDate.ToFileTimeUtc() }
        $out.WriteLine('N|' + $p.ProcessId + '|' + $p.ParentProcessId + '|' + $c + '|' + $p.Name);
      }
    } else {
      $all = [Diagnostics.Process]::GetProcesses();
      $sel = @(foreach ($p in $all) {
        if (($q[1] -eq 'P' -and [string]$p.Id -eq $q[2]) -or ($q[1] -eq 'G' -and ($p.ProcessName -eq $q[2] -or ($p.ProcessName + '.exe') -eq $q[2]))) { $p }
      });
      $files = @{}; $place = @{}; $bad = 0; $cut = 0;
      foreach ($p in $sel) {
        $c = ''; $s = $p.StartTime; if ($null -ne $s) { $c = $s.ToFileTimeUtc() }
        $n = $p.ProcessName; if (-not $noFile.ContainsKey($n)) { $n += '.exe' }
        $out.WriteLine('N|' + $p.Id + '|0|' + $c + '|' + $n);
        if ($q[0] -eq 'T') {
          $miss = 0; $got = 0;
          foreach ($t in $p.Threads) {
            $u = ''; $b = '';
            if ($miss -lt 3) {
              $x = $t.TotalProcessorTime;
              if ($null -ne $x) { $u = $x.Ticks; $got++; $miss = 0; $y = $t.StartTime; if ($null -ne $y) { $b = $y.ToFileTimeUtc() } } else { $miss++ }
            }
            $out.WriteLine('T|' + $p.Id + '|' + $t.Id + '|' + $b + '|' + $u + '|' + $t.ThreadState + '|' + $t.WaitReason);
          }
          if ($got -eq 0) { $bad++ }
        } else {
          $mods = $p.Modules;
          if ($null -eq $mods -or $mods.Count -eq 0) { $bad++; continue }
          $first = $mods[0].FileName; $own = [IO.Path]::GetDirectoryName($first) + '\'; $wow = $false;
          if ($own.StartsWith($win, 'OrdinalIgnoreCase')) { $own = $null }
          foreach ($m in $mods) {
            $f = $m.FileName;
            if ($m.ModuleName -eq 'wow64.dll') { $wow = $true }
            if ($f -eq $first) { continue }
            $files[$f] = 1 + $files[$f];
            if ($own -and $f.StartsWith($own, 'OrdinalIgnoreCase')) { $place[$f] = 2 }
            elseif (-not $place[$f]) { $place[$f] = [int]$f.StartsWith($win, 'OrdinalIgnoreCase') }
          }
          if ($wow) { $cut++ }
        }
      }
      foreach ($f in $files.Keys) {
        if (-not $info.ContainsKey($f)) {
          $v = $null; try { $v = [Diagnostics.FileVersionInfo]::GetVersionInfo($f) } catch { }
          $info[$f] = (([string]$v.CompanyName).Replace('|', ' ') + '|' + ([string]$v.FileDescription).Replace('|', ' ')) -replace '[\r\n]', ' '
        }
        $out.WriteLine('M|' + $files[$f] + '|' + $place[$f] + '|' + [IO.Path]::GetFileName($f) + '|' + $info[$f]);
      }
      $out.WriteLine('X|' + $bad + '|' + $cut);
      foreach ($p in $all) { $p.Dispose() }
    }
    $out.WriteLine('S|' + $ms);
  } catch { }
  $self = [Diagnostics.Process]::GetCurrentProcess(); $out.WriteLine('SELF|' + [int64]$self.TotalProcessorTime.TotalMilliseconds);
  $out.WriteLine('END');
  $out.Flush();
}
)PS";

std::vector<std::string> split(const std::string& s, size_t fields) { // The last field keeps any further '|'
    std::vector<std::string> out;
    size_t at = 0;
    while (out.size() + 1 < fields) {
        const size_t bar = s.find('|', at);
        if (bar == std::string::npos) break;
        out.push_back(s.substr(at, bar - at));
        at = bar + 1;
    }
    out.push_back(s.substr(at));
    return out;
}

// .NET names of the thread states and wait reasons. It calls the kernel's WrQueue "EventPairLow".
ThreadState windows_state(const std::string& state, const std::string& reason) {
    if (state == "Running" || state == "Ready" || state == "Standby") return ThreadState::Running;
    if (state != "Wait") return ThreadState::Unknown;
    if (reason == "UserRequest") return ThreadState::Event;
    if (reason == "EventPairLow") return ThreadState::Queue;
    if (reason == "ExecutionDelay") return ThreadState::Sleep;
    if (reason == "PageIn") return ThreadState::Disk;
    if (reason == "Suspended") return ThreadState::Suspended;
    return ThreadState::Waiting;
}

class WslDetailBackend final : public IExeDetailBackend {
public:
    explicit WslDetailBackend(std::string shell) : shell_(std::move(shell), kDetailScript) {}
    void idle() override { shell_.stop(); }
    void cancel() override { shell_.cancel(); }

    RawDetail sample(const ProcessTarget& target, DetailPart part) override {
        RawDetail d;
        d.part = part;
        std::string request = part == DetailPart::Threads ? "T|" : part == DetailPart::Modules ? "M|" : "R|";
        request += target.group ? "G|" + target.name : "P|" + std::to_string(target.pid);
        std::vector<std::string> lines;
        if (!shell_.ask(request, lines)) return d;
        uint64_t a = 0, b = 0;
        for (const std::string& line : lines) {
            if (line.rfind("SELF|", 0) == 0) {
                report_helper_cpu("detail", std::strtod(line.c_str() + 5, nullptr));
                continue;
            }
            const char kind = line.empty() ? ' ' : line[0];
            if (kind == 'S') {
                const auto f = split(line, 2);
                if (f.size() == 2 && parse_u64(f[1], a)) {
                    d.ok = true;
                    d.time_sec = static_cast<double>(a) / 1000.0;
                }
            } else if (kind == 'N') {
                const auto f = split(line, 5);
                if (f.size() != 5 || !parse_u64(f[1], a) || !parse_u64(f[2], b) || a == 0) continue;
                RawNode n{static_cast<uint32_t>(a), static_cast<uint32_t>(b), 0, f[4]};
                parse_u64(f[3], n.start_id);
                n.start_id /= 10; // The query for the tree gives whole microseconds, .NET one digit more
                d.processes.push_back(std::move(n));
            } else if (kind == 'T') {
                const auto f = split(line, 7);
                if (f.size() != 7 || !parse_u64(f[1], a) || !parse_u64(f[2], b)) continue;
                RawThread t;
                t.pid = static_cast<uint32_t>(a);
                t.tid = static_cast<uint32_t>(b);
                parse_u64(f[3], t.start_id);
                t.has_cpu = parse_u64(f[4], t.cpu_100ns);
                t.state = windows_state(f[5], f[6]);
                d.threads.push_back(std::move(t));
            } else if (kind == 'M') {
                const auto f = split(line, 6);
                if (f.size() != 6 || !parse_u64(f[1], a) || !parse_u64(f[2], b)) continue;
                RawModule m;
                m.processes = static_cast<int>(a);
                m.place = b == 2 ? ModulePlace::Own : b == 1 ? ModulePlace::System : ModulePlace::Other;
                m.file = f[3];
                m.company = f[4];
                m.description = f[5];
                d.modules.push_back(std::move(m));
            } else if (kind == 'X') {
                const auto f = split(line, 3);
                if (f.size() != 3 || !parse_u64(f[1], a) || !parse_u64(f[2], b)) continue;
                d.unreadable = static_cast<int>(a);
                d.partial = static_cast<int>(b);
            }
        }
        return d;
    }

private:
    PowerShellChild shell_;
};

} // namespace

std::unique_ptr<IExeDetailBackend> create_procfs_detail_backend_for_test() { return std::make_unique<ProcfsDetailBackend>(); }

std::unique_ptr<IExeDetailBackend> create_exe_detail_backend() {
    const std::string version = read_text("/proc/version");
    if (version.find("WSL") != std::string::npos || version.find("Microsoft") != std::string::npos) {
        return std::make_unique<WslDetailBackend>(kPowerShell);
    }
    return std::make_unique<ProcfsDetailBackend>();
}

} // namespace mb

#endif
