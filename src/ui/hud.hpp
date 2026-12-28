#pragma once

#include "core/telemetry.hpp"
#include "scene/motherboard_scene.hpp"
#include "ui/process_panel.hpp"
#include "ui/replay_bar.hpp"

#include <array>

namespace mb {

class Hud {
public:
    void setup_theme_and_fonts();
    void record_sample(const SystemSnapshot& snap); // Live only, also while a recording is on screen
    void load_history(const RecordingPlayer& player); // Curves up to the shown moment of the recording
    void render(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& provider,
                ProcessPanel& process_panel, const ProcessUsage& usage, ReplayUi& replay);
    // Screen area left for the 3D view between the rail, the panel and the bottom bars
    Rectangle free_area(const MotherboardScene& scene, bool replaying) const;

private:
    void draw_rail(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& provider, bool replaying);
    void draw_panel(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& provider, ProcessPanel& process_panel,
                    const ProcessUsage& usage);
    void draw_canvas_notices(const SystemSnapshot& snap, MotherboardScene& scene, float top, bool replaying);
    void draw_player(const SystemSnapshot& snap, MotherboardScene& scene, const ReplayUi& replay);
    void draw_status(const SystemSnapshot& snap, const MotherboardScene& scene, ReplayUi& replay);
    void draw_hover_tooltips(const SystemSnapshot& snap, const MotherboardScene& scene, const ProcessUsage& usage);

    static constexpr int kHistoryLen = 60;
    bool sidebar_open_ = true;
    bool events_open_ = false;
    struct History { // Negative = no sample
        std::array<float, kHistoryLen> cpu, ram, gpu, ssd;
        int offset = 0;
        History() {
            for (auto* h : {&cpu, &ram, &gpu, &ssd}) h->fill(-1.0f);
        }
    };
    History live_hist_, replay_hist_;
    const History* hist_ = &live_hist_; // The one on screen
};

} // namespace mb
