#include "telemetry/background_provider.hpp"

#include <chrono>
#include <utility>

namespace mb {

BackgroundProvider::BackgroundProvider(std::unique_ptr<ITelemetryProvider> inner, double interval_sec)
    : inner_(std::move(inner)), interval_(interval_sec) {
    shown_ = inner_->snapshot(); // The hardware found so far
    thread_ = std::thread(&BackgroundProvider::run, this);
}

BackgroundProvider::~BackgroundProvider() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    thread_.join();
}

void BackgroundProvider::poll(double /*dt_sec*/) {
    std::unique_ptr<SystemSnapshot> next;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        next = std::move(latest_);
    }
    if (next) shown_ = std::move(*next);
}

void BackgroundProvider::trigger_demo_spike(ComponentId target) {
    std::lock_guard<std::mutex> lock(mutex_);
    requests_.push_back([target](ITelemetryProvider& p) { p.trigger_demo_spike(target); });
    wake_.notify_all();
}

void BackgroundProvider::select_gpu(int index) {
    std::lock_guard<std::mutex> lock(mutex_);
    requests_.push_back([index](ITelemetryProvider& p) { p.select_gpu(index); });
    wake_.notify_all();
}

void BackgroundProvider::publish() {
    auto copy = std::make_unique<SystemSnapshot>(inner_->snapshot());
    copy->self = cost_;
    std::lock_guard<std::mutex> lock(mutex_);
    latest_ = std::move(copy);
}

void BackgroundProvider::run() {
    using clock = std::chrono::steady_clock;
    auto seconds = [](clock::duration d) { return std::chrono::duration<double>(d).count(); };
    clock::time_point last_poll = clock::now() - std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(interval_));
    clock::time_point last_cost{};
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stop_) {
        const auto requests = std::exchange(requests_, {});
        lock.unlock();
        for (const auto& request : requests) request(*inner_);
        const clock::time_point now = clock::now();
        const bool due = seconds(now - last_poll) >= interval_;
        if (due) {
            inner_->poll(seconds(now - last_poll));
            last_poll = now;
            if (seconds(now - last_cost) >= 2.0) {
                cost_ = meter_.sample(inner_->snapshot().cpu.cores.size());
                last_cost = now;
            }
        }
        if (due || !requests.empty()) publish();
        lock.lock();
        const auto next = last_poll + std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(interval_));
        wake_.wait_until(lock, next, [&] { return stop_ || !requests_.empty(); });
    }
}

} // namespace mb
