#pragma once

#include "core/process_usage.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

namespace mb {

// The last two minutes of one value of the watched exe
struct UsageCurve {
    static constexpr int kSeconds = 120;
    std::array<float, kSeconds> values{}; // Oldest first, one per second, -1 = not measured
    float average = 0.0f;                 // Over the time that was measured
    float peak = 0.0f;                    // Highest one-second sample; shorter bursts are inside the averages
    double measured_sec = 0.0;
};

// Samples of one selection follow each other; a new selection starts counting again
inline bool continues(const ProcessUsage& before, const ProcessUsage& after) {
    return before.name == after.name && before.pid == after.pid && before.grouped == after.grouped &&
           before.sample_seq < after.sample_seq && before.sampled_at_sec < after.sampled_at_sec;
}

// The curve that ends with the sample `now`. samples: in the order they were taken; later ones are left out.
template <class Read> UsageCurve usage_curve(const std::vector<ProcessUsage>& samples, const ProcessUsage& now, Read read) {
    constexpr double kLongestGap = 3.0; // A sample speaks for the time since the one before, but not for a break
    UsageCurve c;
    c.values.fill(-1.0f);
    size_t end = samples.size();
    while (end > 0 && !(samples[end - 1].sample_seq == now.sample_seq && samples[end - 1].sampled_at_sec == now.sampled_at_sec &&
                        samples[end - 1].name == now.name)) --end;
    double sum = 0.0;
    for (size_t i = end; i-- > 0;) {
        const ProcessUsage& s = samples[i];
        const double age = now.sampled_at_sec - s.sampled_at_sec;
        if (age >= UsageCurve::kSeconds) break;
        const bool has_before = i > 0 && continues(samples[i - 1], s);
        const double span = has_before ? std::min(kLongestGap, s.sampled_at_sec - samples[i - 1].sampled_at_sec) : 1.0;
        if (const Metric m = read(s); m.valid) {
            const int newest = UsageCurve::kSeconds - 1 - static_cast<int>(age);
            const int oldest = std::max(0, UsageCurve::kSeconds - 1 - static_cast<int>(age + span) + (span > 1.0 ? 0 : 1));
            for (int k = oldest; k <= newest; ++k) {
                if (c.values[static_cast<size_t>(k)] < 0.0f) c.values[static_cast<size_t>(k)] = m.value;
            }
            c.peak = std::max(c.peak, m.value);
            sum += static_cast<double>(m.value) * span;
            c.measured_sec += span;
        }
        if (!has_before) break;
    }
    if (c.measured_sec > 0.0) c.average = static_cast<float>(sum / c.measured_sec);
    return c;
}

} // namespace mb
