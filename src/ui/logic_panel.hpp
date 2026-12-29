#pragma once

#include "core/types.hpp"
#include "scene/motherboard_scene.hpp"

namespace mb {

// Right-hand panel of the views below the core: ALU, full adder, registers, flip-flop, MMU
void draw_logic_panel(const SystemSnapshot& snap, MotherboardScene& scene);

} // namespace mb
