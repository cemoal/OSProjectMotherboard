#pragma once

#include <cstdint>
#include <string>

namespace mb {

struct ProcessTarget {
    std::string name;    // Plain exe name, no "(Nx)" suffix
    uint32_t pid = 0;
    bool group = false;  // Sum every process that has this name

    bool empty() const { return name.empty() && pid == 0; }
    bool operator==(const ProcessTarget&) const = default;
};

} // namespace mb
