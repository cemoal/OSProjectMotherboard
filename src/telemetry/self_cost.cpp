#include "telemetry/self_cost.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#endif

namespace mb {

namespace {
struct Helpers {
    std::mutex mutex;
    std::map<std::string, double> last;
    double sum_ms = 0.0;
};
Helpers& helpers() {
    static Helpers h;
    return h;
}

double app_cpu_ms() {
#if defined(_WIN32)
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0.0;
    auto ms = [](const FILETIME& t) { return static_cast<double>((static_cast<uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 1e4; };
    return ms(kernel) + ms(user);
#else
    rusage r{};
    getrusage(RUSAGE_SELF, &r);
    auto ms = [](const timeval& t) { return static_cast<double>(t.tv_sec) * 1e3 + static_cast<double>(t.tv_usec) / 1e3; };
    return ms(r.ru_utime) + ms(r.ru_stime);
#endif
}
} // namespace

void report_helper_cpu(const std::string& who, double total_ms) {
    Helpers& h = helpers();
    std::lock_guard<std::mutex> lock(h.mutex);
    double& last = h.last[who];
    h.sum_ms += total_ms >= last ? total_ms - last : total_ms;
    last = total_ms;
}

SelfCost SelfCostMeter::sample(size_t processor_threads) {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const double app = app_cpu_ms();
    double helper = 0.0;
    bool any_helper = false;
    {
        std::lock_guard<std::mutex> lock(helpers().mutex);
        helper = helpers().sum_ms;
        any_helper = !helpers().last.empty();
    }
    SelfCost cost;
    if (time_ > 0.0 && now > time_ && processor_threads > 0) {
        auto share = [&](double ms) {
            return static_cast<float>(std::clamp(100.0 * ms / 1e3 / ((now - time_) * static_cast<double>(processor_threads)), 0.0, 100.0));
        };
        cost.app_cpu_pct = {true, share(app - app_ms_)};
        cost.helper_cpu_pct = {any_helper, share(helper - helper_ms_)};
    }
    time_ = now;
    app_ms_ = app;
    helper_ms_ = helper;
    return cost;
}

} // namespace mb
