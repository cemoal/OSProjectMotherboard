#pragma once

#include "core/process_usage.hpp"
#include "core/types.hpp"
#include "scene/motherboard_scene.hpp"

namespace mb {

// Right-hand panel of the von Neumann bottleneck view
void draw_memory_path_panel(const SystemSnapshot& snap, MotherboardScene& scene, const ProcessUsage& usage);

} // namespace mb
