#pragma once

#include "core/gpu_model.hpp"
#include "raylib.h"

#include <string>
#include <utility>
#include <vector>

namespace mb {

// One block of the opened GPU. Positions are relative to the die center, y is unused.
struct GpuBox {
    GpuBlock id = GpuBlock::None;
    int index = 0;
    Vector3 center{};
    Vector3 size{};
    bool off = false;       // On the chip, but switched off on this card
    int cols = 1, rows = 1; // Drawn as a grid of single lanes
};

struct GpuCell {
    Vector3 center{};
    float width = 0.0f;
    float outer = -1.0f; // Side away from the L2: -1 upper row, +1 lower row
};

struct GpuLabel {
    GpuBlock id = GpuBlock::None;
    float x = 0.0f, z = 0.0f;
    std::string text;
};

// Schematic arrangement of a GPU chip, worked out from its unit counts. It fits any vendor and size.
struct GpuLayout {
    std::vector<GpuBox> die;
    std::vector<GpuCell> clusters;
    GpuCell media;
    float l2_z = 0.10f;
    bool lower_gap = false; // The lower row can be reached through a gap between the columns
    std::vector<std::pair<float, float>> channels; // side (-1/+1), z

    std::vector<GpuBox> unit; // Inside of one SM / CU / Xe-core
    std::vector<GpuBox> unit_plates;
    std::vector<GpuLabel> unit_labels;
    std::vector<std::pair<Vector2, Vector2>> issue_paths, data_paths; // Inside the unit, (x, z)
};

GpuLayout build_gpu_layout(const GpuSpec& spec);

} // namespace mb
