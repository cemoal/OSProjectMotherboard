#pragma once

#include "core/telemetry.hpp"
#include "scene/motherboard_scene.hpp"
#include "ui/process_panel.hpp"
#include "ui/replay_bar.hpp"
#include "ui/start_screen.hpp"
#include "ui/tour.hpp"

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

    // The question which exe to watch. tour_after: the short tour follows once it is answered.
    // at_once: it is there from the first frame instead of sliding in.
    void open_start_screen(bool tour_after, bool at_once = false);
    void close_start_screen() { start_open_ = false; }
    void start_tour(int step);
    // The start screen or the tour is on: the user is still finding the way, nothing may start by itself
    bool guiding() const { return start_open_ || tour_.active(); }
    bool start_screen_shown() const { return start_open_; }
    void advance(float dt); // Once per frame, before free_area()

private:
    void draw_guide(const SystemSnapshot& snap, MotherboardScene& scene, ProcessPanel& process_panel);
    float hud_in() const; // 0 = only the start screen, 1 = rail, panel and status line are in place
    void draw_rail(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& provider, const ProcessPanel& process_panel, bool replaying);
    void draw_panel(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& provider, ProcessPanel& process_panel,
                    const ProcessUsage& usage);
    void draw_canvas_notices(const SystemSnapshot& snap, MotherboardScene& scene, float top, bool replaying);
    void draw_player(const SystemSnapshot& snap, MotherboardScene& scene, const ReplayUi& replay);
    void draw_status(const SystemSnapshot& snap, const MotherboardScene& scene, ReplayUi& replay);
    void draw_hover_tooltips(const SystemSnapshot& snap, const MotherboardScene& scene, const ProcessUsage& usage);

    static constexpr int kHistoryLen = 60;
    StartScreen start_;
    Tour tour_;
    bool start_open_ = false, tour_after_ = false;
    float slide_ = 1.0f; // Towards 0 while the start screen is open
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
