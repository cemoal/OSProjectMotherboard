#pragma once

#include "core/process_usage.hpp"
#include "core/telemetry.hpp"
#include "core/types.hpp"
#include "scene/motherboard_scene.hpp"

namespace mb {

// Right-hand panel of the opened graphics card and of one SM. history holds the card usage curve.
void draw_gpu_panel(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& telemetry, const ProcessUsage& usage,
                    const float* history, int history_len, int history_offset);
void draw_gpu_sm_panel(const SystemSnapshot& snap, MotherboardScene& scene, const ProcessUsage& usage);
void draw_gpu_tooltip(const SystemSnapshot& snap, const MotherboardScene& scene, const ProcessUsage& usage);

} // namespace mb
