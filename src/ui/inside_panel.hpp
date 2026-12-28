#pragma once

#include "core/types.hpp"
#include "scene/motherboard_scene.hpp"

namespace mb {

// Right-hand panel of the views inside a memory chip and inside an SSD
void draw_inside_panel(const SystemSnapshot& snap, MotherboardScene& scene);
void draw_inside_tooltip(const MotherboardScene& scene);

} // namespace mb
