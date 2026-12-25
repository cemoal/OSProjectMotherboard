#include "telemetry/process_usage.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace mb {

namespace {

constexpr double kMinRateInterval = 0.05;

float mb(uint64_t bytes) {
    return static_cast<float>(static_cast<double>(bytes) / (1024.0 * 1024.0));
}

ProcessUsage describe(const ProcessTarget& target) {
    ProcessUsage u;
    u.name = target.name;
    u.pid = target.pid;
    u.grouped = target.group;
    return u;
}

class MockProcessUsageBackend final : public IProcessUsageBackend {
public:
    explicit MockProcessUsageBackend(bool has_gpu) : has_gpu_(has_gpu) {}
    bool simulated() const override { return true; }

    RawSample sample(const ProcessTarget& target) override {
        const double t = std::chrono::duration<double>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        const double dt = last_t_ > 0.0 ? t - last_t_ : 0.0;
        last_t_ = t;
        const double wave = 0.5 + 0.5 * std::sin(t * 0.7);
        cpu_ += static_cast<uint64_t>(dt * wave * 1.5 * 1e7);
        read_ += static_cast<uint64_t>(dt * wave * 40.0 * 1048576.0);
        write_ += static_cast<uint64_t>(dt * (1.0 - wave) * 15.0 * 1048576.0);

        RawSample s;
        s.ok = true;
        s.time_sec = t;
        s.cpu_count = 8;
        s.processes.push_back({target.pid, 1, true, true, true, cpu_,
                               static_cast<uint64_t>((300.0 + 80.0 * wave) * 1048576.0), read_, write_});
        if (!has_gpu_) return s;
        s.gpu_pct = {true, static_cast<float>(35.0 * wave)};
        s.vram_mb = {true, static_cast<float>(400.0 + 100.0 * wave)};
        s.gpu_engines.mark_read();
        s.gpu_engines.graphics.value = s.gpu_pct.value;
        s.gpu_engines.copy.value = static_cast<float>(6.0 * wave);
        s.gpu_engines.decode.value = static_cast<float>(12.0 * (1.0 - wave));
        return s;
    }

private:
    bool has_gpu_;
    double last_t_ = 0.0;
    uint64_t cpu_ = 0;
    uint64_t read_ = 0;
    uint64_t write_ = 0;
};

} // namespace

ProcessUsage ProcessUsageCalculator::update(const ProcessTarget& target, const RawSample& now) {
    ProcessUsage u = describe(target);
    u.sample_seq = ++seq_;
    u.sampled_at_sec = now.time_sec;
    if (!now.ok) {
        has_prev_ = false; // A gap in the data: rates need a fresh baseline
        return u;
    }

    std::vector<RawProcess> procs = now.processes;
    if (!target.group && !procs.empty()) {
        // Windows and Linux both reuse PIDs. Never report a stranger under the old name.
        if (single_start_id_ == 0) single_start_id_ = procs.front().start_id;
        if (procs.front().start_id != single_start_id_) procs.clear();
    }

    u.alive = !procs.empty();
    u.process_count = static_cast<int>(procs.size());
    if (!u.alive) {
        prev_.clear();
        has_prev_ = true;
        prev_time_ = now.time_sec;
        return u;
    }

    const double dt = now.time_sec - prev_time_;
    bool cpu_ok = has_prev_ && dt >= kMinRateInterval && now.cpu_count > 0;
    bool io_ok = has_prev_ && dt >= kMinRateInterval;
    bool ram_ok = true;
    uint64_t cpu = 0, rd = 0, wr = 0, ram = 0;

    for (const RawProcess& p : procs) {
        // A total that silently skips an unreadable process would be wrong, so one
        // unreadable member makes that metric unavailable.
        cpu_ok = cpu_ok && p.has_cpu;
        io_ok = io_ok && p.has_io;
        ram_ok = ram_ok && p.has_ram;
        ram += p.ram_bytes;

        // Not in the previous scan = started since then, so everything it has counted
        // belongs to this interval and the baseline is 0.
        RawProcess base;
        auto it = prev_.find(p.pid);
        if (it != prev_.end() && it->second.start_id == p.start_id) {
            base = it->second;
            cpu_ok = cpu_ok && base.has_cpu;
            io_ok = io_ok && base.has_io;
        }
        cpu += p.cpu_100ns - std::min(p.cpu_100ns, base.cpu_100ns);
        rd += p.read_bytes - std::min(p.read_bytes, base.read_bytes);
        wr += p.write_bytes - std::min(p.write_bytes, base.write_bytes);
    }

    if (cpu_ok) {
        const double pct = 100.0 * (static_cast<double>(cpu) / 1e7) / (dt * now.cpu_count);
        u.cpu_pct = {true, static_cast<float>(std::clamp(pct, 0.0, 100.0))};
    }
    if (io_ok) {
        u.read_mb_s = {true, static_cast<float>(mb(rd) / dt)};
        u.write_mb_s = {true, static_cast<float>(mb(wr) / dt)};
    }
    if (ram_ok) u.ram_mb = {true, mb(ram)};
    u.gpu_pct = now.gpu_pct;
    u.vram_mb = now.vram_mb;
    u.gpu_engines = now.gpu_engines;

    prev_.clear();
    for (const RawProcess& p : procs) prev_[p.pid] = p;
    prev_time_ = now.time_sec;
    has_prev_ = true;
    return u;
}

ProcessUsageTracker::ProcessUsageTracker(bool force_mock, bool mock_has_gpu)
    : backend_(force_mock ? std::make_unique<MockProcessUsageBackend>(mock_has_gpu)
                          : create_process_usage_backend()) {
    thread_ = std::thread(&ProcessUsageTracker::run, this);
}

ProcessUsageTracker::~ProcessUsageTracker() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    backend_->cancel();
    wake_.notify_all();
    thread_.join();
}

void ProcessUsageTracker::select(const ProcessTarget& target) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (target == target_) return;
        target_ = target;
        ++target_version_;
        usage_ = describe(target);
        usage_.simulated = backend_->simulated();
        usage_.io_disk_only = backend_->io_disk_only();
    }
    wake_.notify_all();
}

ProcessUsage ProcessUsageTracker::usage() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return usage_;
}

void ProcessUsageTracker::run() {
    constexpr auto kInterval = std::chrono::milliseconds(1000);
    std::unique_lock<std::mutex> lock(mutex_);
    ProcessUsageCalculator calc;
    uint64_t version = target_version_;

    while (!stop_) {
        if (version != target_version_) {
            version = target_version_;
            calc = ProcessUsageCalculator{};
        }
        if (target_.empty()) {
            wake_.wait(lock, [&] { return stop_ || version != target_version_; });
            continue;
        }

        const ProcessTarget target = target_;
        lock.unlock();
        const RawSample raw = backend_->sample(target);
        ProcessUsage u = calc.update(target, raw);
        u.simulated = backend_->simulated();
        u.io_disk_only = backend_->io_disk_only();
        lock.lock();

        if (version == target_version_) usage_ = std::move(u);
        wake_.wait_for(lock, kInterval, [&] { return stop_ || version != target_version_; });
    }
}

} // namespace mb
