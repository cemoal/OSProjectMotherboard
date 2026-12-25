#include "telemetry/exe_detail.hpp"

#include <chrono>
#include <cmath>
#include <utility>

namespace mb {

namespace {

// Loaded libraries hardly change and the list is the most expensive one
std::chrono::milliseconds interval_of(DetailPart part) {
    return std::chrono::milliseconds(part == DetailPart::Modules ? 20000 : part == DetailPart::Tree ? 3000 : 2000);
}
constexpr auto kIdleAfter = std::chrono::seconds(20); // Closing and opening again soon costs no new helper

// Example of a browser-like exe with helper processes
class MockExeDetailBackend final : public IExeDetailBackend {
public:
    bool simulated() const override { return true; }

    RawDetail sample(const ProcessTarget& target, DetailPart part) override {
        RawDetail d;
        d.part = part;
        d.ok = true;
        d.time_sec = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const uint32_t pid = target.pid;
        d.processes = {{1024, 700, 10, "explorer.exe"}, {pid, 1024, 100, target.name}};
        if (target.group) {
            for (uint32_t i = 1; i <= 5; ++i) d.processes.push_back({pid + i * 4, pid, 100 + i, target.name});
        }
        d.processes.push_back({pid + 40, pid, 130, "crashhandler.exe"});
        d.processes.push_back({pid + 44, pid, 131, "updater.exe"});
        d.processes.push_back({pid + 48, pid + 44, 132, "conhost.exe"});

        if (part == DetailPart::Threads) {
            const double load[] = {0.62, 0.21, 0.08, 0.03, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
            const ThreadState states[] = {ThreadState::Running, ThreadState::Event, ThreadState::Queue, ThreadState::Sleep};
            for (uint32_t p : target_pids(target, d.processes)) {
                for (uint32_t i = 0; i < 12; ++i) {
                    const double scale = p == pid ? 1.0 : 0.15 / (p - pid);
                    const double cpu = load[i] * scale * (d.time_sec + 0.8 * std::sin(d.time_sec * 0.9 + i));
                    d.threads.push_back({p, p + 1000 + i * 4, 100 + i, true, static_cast<uint64_t>(cpu * 1e7),
                                         states[i < 1 ? 0 : 1 + i % 3], -1, {}});
                }
            }
        } else if (part == DetailPart::Modules) {
            const int n = static_cast<int>(target_pids(target, d.processes).size());
            d.modules = {{"engine.dll", "Örnek çizim motoru", "Örnek", ModulePlace::Own, n},
                         {"d3d11.dll", "Direct3D 11 Runtime", "Microsoft Corporation", ModulePlace::System, 1},
                         {"dxgi.dll", "DirectX Graphics Infrastructure", "Microsoft Corporation", ModulePlace::System, 1},
                         {"ws2_32.dll", "Windows Socket 2.0 32-Bit DLL", "Microsoft Corporation", ModulePlace::System, n},
                         {"audioses.dll", "Audio Session", "Microsoft Corporation", ModulePlace::System, 1},
                         {"user32.dll", "Multi-User Windows USER API Client DLL", "Microsoft Corporation", ModulePlace::System, n},
                         {"ntdll.dll", "NT Layer DLL", "Microsoft Corporation", ModulePlace::System, n},
                         {"kernel32.dll", "Windows NT BASE API Client DLL", "Microsoft Corporation", ModulePlace::System, n},
                         {"example.dll", "", "", ModulePlace::Other, 1}};
        }
        return d;
    }
};

} // namespace

std::unique_ptr<IExeDetailBackend> create_mock_exe_detail_backend() { return std::make_unique<MockExeDetailBackend>(); }

ExeDetailTracker::ExeDetailTracker(bool force_mock)
    : backend_(force_mock ? create_mock_exe_detail_backend() : create_exe_detail_backend()),
      detail_(std::make_shared<ExeDetail>()) {
    thread_ = std::thread(&ExeDetailTracker::run, this);
}

ExeDetailTracker::~ExeDetailTracker() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    backend_->cancel();
    wake_.notify_all();
    thread_.join();
}

void ExeDetailTracker::watch(const ProcessTarget& target, DetailPart part) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const DetailPart wanted = target.empty() ? DetailPart::None : part;
        if (wanted == part_ && (wanted == DetailPart::None || target == target_)) return;
        target_ = target;
        part_ = wanted;
        ++version_;
        auto fresh = std::make_shared<ExeDetail>(); // Never the old exe's data under a new name
        fresh->target = target;
        fresh->part = wanted;
        fresh->simulated = backend_->simulated();
        detail_ = std::move(fresh);
    }
    wake_.notify_all();
}

std::shared_ptr<const ExeDetail> ExeDetailTracker::detail() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return detail_;
}

uint64_t ExeDetailTracker::samples() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return samples_;
}

void ExeDetailTracker::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    ExeDetailBuilder builder;
    ProcessTarget built_for;
    bool resting = true;

    while (!stop_) {
        const uint64_t version = version_;
        auto changed = [&] { return stop_ || version != version_; };
        if (part_ == DetailPart::None) {
            if (resting) {
                wake_.wait(lock, changed);
            } else if (!wake_.wait_for(lock, kIdleAfter, changed)) {
                resting = true;
                lock.unlock();
                backend_->idle();
                lock.lock();
            }
            continue;
        }
        resting = false;
        const ProcessTarget target = target_;
        const DetailPart part = part_;
        ++samples_;
        lock.unlock();
        if (!(target == built_for)) {
            builder = {};
            built_for = target;
        }
        ExeDetail d = builder.update(target, backend_->sample(target, part));
        d.part = part;
        d.simulated = backend_->simulated();
        auto ready = std::make_shared<const ExeDetail>(std::move(d));
        lock.lock();
        if (version == version_) detail_ = std::move(ready);
        wake_.wait_for(lock, interval_of(part), changed);
    }
}

} // namespace mb
