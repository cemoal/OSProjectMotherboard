#pragma once

#include "core/types.hpp"

#include <cstdint>
#include <string>

namespace mb {

// Processor time so far of a helper process, as it reports it itself. who: one name per helper; a
// smaller number than before means that it was started again. Safe from every thread.
void report_helper_cpu(const std::string& who, double total_ms);

// Turns the processor time of this program and its helpers into shares of the whole processor
class SelfCostMeter {
public:
    SelfCost sample(size_t processor_threads); // Averaged since the call before; invalid the first time

private:
    double time_ = 0.0, app_ms_ = 0.0, helper_ms_ = 0.0;
};

} // namespace mb
