#pragma once

#include "core/recording.hpp"
#include "telemetry/recording_player.hpp"

#include <string>
#include <vector>

namespace mb {

inline constexpr float kReplayBarH = 104.0f;
inline constexpr float kReplayNoticeH = 62.0f; // Kept free for the label above the 3D view

// What the recording controls show and what the user asked for in this frame. main() acts on it.
struct ReplayUi {
    RecordingPlayer* player = nullptr; // nullptr = live
    double recorded_sec = 0.0;         // Length of what is in memory while live
    bool mock = false;                 // The recording comes from --mock
    std::string message;               // Result of the last save or open

    bool enter = false;
    bool leave = false;
    bool save = false;
    std::string open; // File to open

    void clear_requests() {
        enter = leave = save = false;
        open.clear();
    }
};

// Transport, timeline and files, in the bottom area next to the rail
void draw_replay_bar(ReplayUi& ui, float x, float y, float width);
// Frame and label over the 3D view: what is shown is not live
void draw_replay_notice(const ReplayUi& ui, float x, float y, float width, float height);
// Button in the status line that goes back in time
void draw_replay_entry(ReplayUi& ui);
void handle_replay_keys(ReplayUi& ui); // Space and arrows

} // namespace mb
