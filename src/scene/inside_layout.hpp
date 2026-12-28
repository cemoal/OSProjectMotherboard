#pragma once

#include "core/memory_inside.hpp"
#include "raylib.h"

#include <vector>

namespace mb {

// Schematic places of what lies inside a memory chip or an SSD, on a tray seen from above: x to the
// right, z towards the viewer, y out of the tray. Shared by drawing and mouse.
struct InsideBox {
    InsidePart part = InsidePart::None;
    int index = 0;
    Vector3 center{}; // y is the underside
    Vector3 size{};
};

inline constexpr float kTrayWidth = 3.10f, kTrayDepth = 2.24f;
inline constexpr int kNandPlanes = 4, kNandBlocksPerPlane = 9, kFlashChannels = 4;
inline constexpr int kPageCols = 8;

std::vector<InsideBox> inside_layout(ComponentId view, const DramSpec& dram, const NandCellSim& cell);

// The tray lies flat above a drive, or stands upright in front of a memory stick
struct InsideFrame {
    Vector3 origin{};
    bool upright = false;
    Vector3 way_out(Vector3 v) const { return upright ? Vector3{v.y, -v.z, -v.x} : v; } // Direction from tray to board
    Vector3 way_in(Vector3 v) const { return upright ? Vector3{-v.z, v.x, -v.y} : v; }
    Vector3 out(Vector3 p) const {
        const Vector3 v = way_out(p);
        return {origin.x + v.x, origin.y + v.y, origin.z + v.z};
    }
    Ray in(Ray ray) const {
        return {way_in({ray.position.x - origin.x, ray.position.y - origin.y, ray.position.z - origin.z}), way_in(ray.direction)};
    }
};

} // namespace mb
