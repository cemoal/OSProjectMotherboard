#pragma once

#include "core/telemetry.hpp"
#include "scene/motherboard_scene.hpp"
#include "ui/process_panel.hpp"

#include <array>

namespace mb {

class Hud {
public:
    void setup_theme_and_fonts();
    void record_sample(const SystemSnapshot& snap);
    void render(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& provider,
                ProcessPanel& process_panel, const ProcessUsage& usage);
    // Screen area left for the 3D view between the rail, the panel and the bottom bars
    Rectangle free_area(const MotherboardScene& scene) const;

private:
    void draw_rail(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& provider);
    void draw_panel(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& provider, ProcessPanel& process_panel,
                    const ProcessUsage& usage);
    void draw_canvas_notices(const SystemSnapshot& snap, MotherboardScene& scene);
    void draw_player(const SystemSnapshot& snap, MotherboardScene& scene);
    void draw_status(const SystemSnapshot& snap, const MotherboardScene& scene);
    void draw_hover_tooltips(const SystemSnapshot& snap, const MotherboardScene& scene, const ProcessUsage& usage);

    static constexpr int kHistoryLen = 60;
    bool sidebar_open_ = true;
    bool events_open_ = false;
    std::array<float, kHistoryLen> cpu_hist_{};
    std::array<float, kHistoryLen> ram_hist_{};
    std::array<float, kHistoryLen> gpu_hist_{};
    std::array<float, kHistoryLen> ssd_hist_{};
    int hist_offset_ = 0;
};

} // namespace mb
