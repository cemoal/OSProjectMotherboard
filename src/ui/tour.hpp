#pragma once

#include "imgui.h"

#include <string>

namespace mb {

// Three short notes over the running app. Everything behind them stays usable.
class Tour {
public:
    static constexpr int kSteps = 3; // The board, the watched exe, its journey

    // Places the notes point at, in screen pixels: x, y, right, bottom. Zero width = not on screen.
    struct Places {
        ImVec4 board, exe, journey;
    };

    void start(int step = 0) { step_ = step; }
    void stop() { step_ = -1; }
    bool active() const { return step_ >= 0; }
    int step() const { return step_; }
    bool needs_panel() const { return step_ >= 1; }
    void draw(const Places& places, const std::string& watched, bool example);

private:
    int step_ = -1;
};

} // namespace mb
