#pragma once
#if defined(__linux__)

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include <sys/types.h>

namespace mb {

inline constexpr const char* kPowerShell = "/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe";

// One Windows PowerShell that stays open under WSL and answers a request line at a time. An answer ends
// with the line "END". The script ends by itself when its stdin is closed. It must hold only single
// quotes, so no argument re-quoting is needed.
class PowerShellChild {
public:
    PowerShellChild(std::string shell, const char* script) : shell_(std::move(shell)), script_(script) {}
    ~PowerShellChild() { stop(); }
    PowerShellChild(const PowerShellChild&) = delete;
    PowerShellChild& operator=(const PowerShellChild&) = delete;

    bool ask(const std::string& request, std::vector<std::string>& lines); // Starts the child when needed
    void stop();
    void cancel() { cancelled_.store(true); } // From another thread: ask() returns early from now on
    uint64_t starts() const { return starts_; } // Changes when the child is a new one without memory of the past

private:
    static constexpr double kReplyTimeoutSec = 20.0;
    static constexpr double kRestartDelaySec = 10.0;

    bool start();
    bool receive(std::vector<std::string>& lines);

    std::string shell_;
    const char* script_;
    std::atomic<bool> cancelled_{false};
    pid_t pid_ = -1;
    int to_child_ = -1;
    int from_child_ = -1;
    double retry_after_ = 0.0;
    uint64_t starts_ = 0;
    std::string pending_;
};

} // namespace mb

#endif
