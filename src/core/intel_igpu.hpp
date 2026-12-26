#pragma once

#include <string>

namespace mb {

// Structure of the GPU inside an Intel processor
struct IntelIgpu {
    enum class Arch { Gen9, Gen11, XeLp, XeLpg, XeLpgPlus, Xe2, Xe3 };
    Arch arch = Arch::Gen9;
    int units = 0;    // Execution units up to Xe-LP, Xe-cores after it
    int clusters = 0; // Subslices or render slices; 0 = the sources do not say
    int l2_kb = 0;    // 0 = the sources do not say

    bool counts_eu() const { return arch <= Arch::XeLp; }
};

// The drivers call very different chips "UHD Graphics", "Iris Xe Graphics" or "Intel Graphics", so a
// name without a number is told apart by the processor. False = not in the tables, nothing is guessed.
bool find_intel_igpu(const std::string& gpu_name, const std::string& cpu_model, IntelIgpu& out);

} // namespace mb
