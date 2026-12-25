#pragma once

#include "core/types.hpp"
#include "raylib.h"

#include <vector>

namespace mb {

// Where the detected cores, caches and drives are drawn. Counts come from the machine, positions are schematic.

struct CpuTile { // One physical core, or one thread when the OS does not say which threads share a core
    int core = 0;
    int l3 = -1;
    CoreClass kind = CoreClass::Unknown;
    float x = 0.0f, z = 0.0f, w = 0.0f, d = 0.0f;
};

struct CpuThreadBox { // The part of a tile that shows one logical thread
    float x = 0.0f, z = 0.0f, w = 0.0f, d = 0.0f;
};

struct CpuL3Box {
    int domain = 0;
    uint32_t size_kb = 0;
    float z = 0.0f, d = 0.0f;
};

struct CpuLayout {
    std::vector<CpuTile> tiles;
    std::vector<CpuThreadBox> threads; // Same order as CpuState::cores
    std::vector<CpuL3Box> l3;          // Empty when the CPU has no L3 or its size is unknown
};

CpuLayout build_cpu_layout(const CpuState& cpu);

struct DriveSpot {
    int drive = 0;   // Index into SsdState::drives
    bool m2 = false; // On the board; otherwise a box in front of it
    Vector3 pos{};
};

// NVMe drives take the M.2 places, everything else a bay in front of the board. Drives beyond the
// places are listed in the panel only.
std::vector<DriveSpot> build_drive_spots(const SsdState& ssd);

} // namespace mb
