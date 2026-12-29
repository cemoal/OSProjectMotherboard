#include "telemetry/process_usage.hpp"

#include "core/types.hpp"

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

    std::vector<RawSample> sample(const std::vector<ProcessTarget>& targets) override {
        const double t = std::chrono::duration<double>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        const double dt = last_t_ > 0.0 ? t - last_t_ : 0.0;
        last_t_ = t;
        std::vector<RawSample> out;
        counters_.resize(targets.size());
        for (size_t i = 0; i < targets.size(); ++i) out.push_back(sample_one(targets[i], counters_[i], t, dt, 1.4 * static_cast<double>(i)));
        return out;
    }

private:
    struct Counters {
        uint64_t cpu = 0, kernel = 0, read = 0, write = 0, faults = 0, hard = 0;
    };

    RawSample sample_one(const ProcessTarget& target, Counters& c, double t, double dt, double shift) const {
        const double wave = 0.5 + 0.5 * std::sin(t * 0.7 + shift);
        c.cpu += static_cast<uint64_t>(dt * wave * 1.5 * 1e7);
        c.kernel += static_cast<uint64_t>(dt * wave * 0.4 * 1e7);
        c.faults += static_cast<uint64_t>(dt * (200.0 + 1800.0 * wave));
        c.hard += static_cast<uint64_t>(dt * 6.0 * wave);
        c.read += static_cast<uint64_t>(dt * wave * 40.0 * 1048576.0);
        c.write += static_cast<uint64_t>(dt * (1.0 - wave) * 15.0 * 1048576.0);

        RawSample s;
        s.ok = true;
        s.time_sec = t;
        s.cpu_count = 8;
        const uint64_t own = static_cast<uint64_t>((300.0 + 80.0 * wave) * 1048576.0);
        s.processes.push_back({target.pid, 1, true, true, true, c.cpu, own, c.read, c.write, c.kernel, own + 95 * 1048576ULL,
                               static_cast<uint32_t>(24.0 + 6.0 * wave), true, true, c.faults, c.hard});
        if (!has_gpu_) return s;
        s.gpu_engines.mark_read();
        if (classify_exe_profile(target.name) == AppWorkloadProfile::CliComputeDaemon) { // Example of an exe without GPU work
            s.gpu_pct = s.vram_mb = {true, 0.0f};
            return s;
        }
        s.gpu_pct = {true, static_cast<float>(35.0 * wave)};
        s.vram_mb = {true, static_cast<float>(400.0 + 100.0 * wave)};
        s.gpu_engines.graphics.value = s.gpu_pct.value;
        s.gpu_engines.copy.value = static_cast<float>(6.0 * wave);
        s.gpu_engines.decode.value = static_cast<float>(12.0 * (1.0 - wave));
        return s;
    }

    bool has_gpu_;
    double last_t_ = 0.0;
    std::vector<Counters> counters_;
};

} // namespace

ProcessUsage ProcessUsageCalculator::update(const ProcessTarget& target, const RawSample& now) {
    ProcessUsage u = describe(target);
    u.sample_seq = ++seq_;
    u.sampled_at_sec = now.time_sec;
    if (!now.ok) {
        u.readable = false;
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
    bool faults_ok = io_ok, hard_ok = io_ok, threads_ok = true;
    uint64_t cpu = 0, rd = 0, wr = 0, ram = 0, kernel = 0, working = 0, threads = 0, faults = 0, hard = 0;

    for (const RawProcess& p : procs) {
        // A total that silently skips an unreadable process would be wrong, so one
        // unreadable member makes that metric unavailable.
        cpu_ok = cpu_ok && p.has_cpu;
        io_ok = io_ok && p.has_io;
        ram_ok = ram_ok && p.has_ram;
        faults_ok = faults_ok && p.has_faults;
        hard_ok = hard_ok && p.has_hard_faults;
        threads_ok = threads_ok && p.threads > 0;
        ram += p.ram_bytes;
        working += p.working_bytes;
        threads += p.threads;

        // Not in the previous scan = started since then, so everything it has counted
        // belongs to this interval and the baseline is 0.
        RawProcess base;
        auto it = prev_.find(p.pid);
        if (it != prev_.end() && it->second.start_id == p.start_id) {
            base = it->second;
            cpu_ok = cpu_ok && base.has_cpu;
            io_ok = io_ok && base.has_io;
            faults_ok = faults_ok && base.has_faults;
            hard_ok = hard_ok && base.has_hard_faults;
        }
        kernel += p.kernel_100ns - std::min(p.kernel_100ns, base.kernel_100ns);
        faults += p.faults - std::min(p.faults, base.faults);
        hard += p.hard_faults - std::min(p.hard_faults, base.hard_faults);
        cpu += p.cpu_100ns - std::min(p.cpu_100ns, base.cpu_100ns);
        rd += p.read_bytes - std::min(p.read_bytes, base.read_bytes);
        wr += p.write_bytes - std::min(p.write_bytes, base.write_bytes);
    }

    if (cpu_ok) {
        auto pct = [&](uint64_t time) {
            return static_cast<float>(std::clamp(100.0 * (static_cast<double>(time) / 1e7) / (dt * now.cpu_count), 0.0, 100.0));
        };
        u.cpu_pct = {true, pct(cpu)};
        u.kernel_pct = {true, pct(std::min(kernel, cpu))};
    }
    if (io_ok) {
        u.read_mb_s = {true, static_cast<float>(mb(rd) / dt)};
        u.write_mb_s = {true, static_cast<float>(mb(wr) / dt)};
    }
    if (faults_ok) u.page_faults_per_sec = {true, static_cast<float>(static_cast<double>(faults) / dt)};
    if (hard_ok) u.hard_faults_per_sec = {true, static_cast<float>(static_cast<double>(hard) / dt)};
    if (ram_ok) {
        u.ram_mb = {true, mb(ram)};
        if (working > 0) u.working_set_mb = {true, mb(working)};
    }
    if (threads_ok) u.threads = {true, static_cast<float>(threads)};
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

// Everything on screen starts from "not measured yet". Call with the lock held.
void ProcessUsageTracker::begin_measurement() {
    ++target_version_;
    auto fresh = [&](size_t i) {
        ProcessUsage u = i < targets_.size() ? describe(targets_[i]) : ProcessUsage{};
        u.simulated = backend_->simulated();
        u.io_disk_only = backend_->io_disk_only();
        return u;
    };
    usage_ = fresh(0);
    comparison_ = targets_.size() == 2 ? ExeComparison(usage_, fresh(1)) : ExeComparison{};
}

void ProcessUsageTracker::select(const ProcessTarget& target, const ProcessTarget& other) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<ProcessTarget> wanted;
        if (!target.empty()) wanted.push_back(target);
        if (!target.empty() && !other.empty()) wanted.push_back(other);
        if (wanted == targets_) return;
        targets_ = std::move(wanted);
        begin_measurement();
    }
    wake_.notify_all();
}

void ProcessUsageTracker::restart() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        begin_measurement();
    }
    wake_.notify_all();
}

ProcessUsage ProcessUsageTracker::usage() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return usage_;
}

ExeComparison ProcessUsageTracker::comparison() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return comparison_;
}

void ProcessUsageTracker::run() {
    constexpr auto kInterval = std::chrono::milliseconds(1000);
    std::unique_lock<std::mutex> lock(mutex_);
    std::vector<ProcessUsageCalculator> calc;
    uint64_t version = target_version_ - 1;

    while (!stop_) {
        if (version != target_version_) {
            version = target_version_;
            calc.assign(targets_.size(), {});
        }
        if (targets_.empty()) {
            wake_.wait(lock, [&] { return stop_ || version != target_version_; });
            continue;
        }

        const std::vector<ProcessTarget> targets = targets_;
        lock.unlock();
        const std::vector<RawSample> raw = backend_->sample(targets);
        std::vector<ProcessUsage> now;
        for (size_t i = 0; i < targets.size(); ++i) {
            ProcessUsage u = calc[i].update(targets[i], i < raw.size() ? raw[i] : RawSample{});
            u.simulated = backend_->simulated();
            u.io_disk_only = backend_->io_disk_only();
            now.push_back(std::move(u));
        }
        lock.lock();

        if (version == target_version_) {
            if (now.size() == 2) comparison_.add(now[0], now[1]);
            usage_ = std::move(now[0]);
        }
        wake_.wait_for(lock, kInterval, [&] { return stop_ || version != target_version_; });
    }
}

} // namespace mb
