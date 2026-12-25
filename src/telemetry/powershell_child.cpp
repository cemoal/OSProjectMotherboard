#if defined(__linux__)

#include "telemetry/powershell_child.hpp"

#include <chrono>
#include <csignal>

#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

namespace mb {

namespace {
double now_sec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

bool PowerShellChild::ask(const std::string& request, std::vector<std::string>& lines) {
    if (pid_ < 0 && !start()) return false;
    const std::string text = request + "\n";
    if (write(to_child_, text.data(), text.size()) == static_cast<ssize_t>(text.size()) && receive(lines)) return true;
    if (!cancelled_.load()) { // It is broken: give Windows a pause before the next one
        stop();
        retry_after_ = now_sec() + kRestartDelaySec;
    }
    return false;
}

bool PowerShellChild::start() {
    if (now_sec() < retry_after_) return false;
    retry_after_ = now_sec() + kRestartDelaySec; // Taken back below once the child runs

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
        execl(shell_.c_str(), shell_.c_str(), "-NoProfile", "-NonInteractive", "-Command", script_, static_cast<char*>(nullptr));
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
    retry_after_ = 0.0;
    ++starts_;
    return true;
}

void PowerShellChild::stop() {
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

bool PowerShellChild::receive(std::vector<std::string>& lines) {
    const double deadline = now_sec() + kReplyTimeoutSec;
    while (!cancelled_.load() && now_sec() < deadline) {
        size_t begin = 0, nl;
        while ((nl = pending_.find('\n', begin)) != std::string::npos) {
            std::string line = pending_.substr(begin, nl - begin);
            begin = nl + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line == "END") {
                pending_.erase(0, begin);
                return true;
            }
            lines.push_back(std::move(line));
        }
        pending_.erase(0, begin);
        pollfd pfd{from_child_, POLLIN, 0};
        if (poll(&pfd, 1, 100) <= 0) continue;
        char buf[16384];
        const ssize_t n = read(from_child_, buf, sizeof(buf));
        if (n <= 0) return false;
        pending_.append(buf, static_cast<size_t>(n));
    }
    return false;
}

} // namespace mb

#endif
