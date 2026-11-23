#pragma once

#include "core/telemetry.hpp"
#include "scene/motherboard_scene.hpp"

namespace mb {

class Hud {
public:
    void render(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& provider) const;
};

} // namespace mb
