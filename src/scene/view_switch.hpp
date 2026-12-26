#pragma once

#include <algorithm>
#include <cmath>

namespace mb {

inline constexpr float kStepAside = 0.16f; // Seconds the old picture needs to leave
inline constexpr float kStepIn = 0.28f;    // Seconds the new one needs to appear

inline float smooth_step(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Pictures that take the same place, such as a lid and what lies under it. At most one of them can be
// seen at any moment: the old one leaves completely before the new one appears, in both directions.
// Everything on the board that opens goes through this, so no part can show its outside and inside at once.
class ViewSwitch {
public:
    // `hold` keeps the next picture back while something else still stands in its place
    void update(float dt, int wanted, bool hold = false) {
        if (shown_ != wanted) {
            level_ -= dt / kStepAside;
            if (level_ > 0.0f) return;
            level_ = 0.0f;
            if (!hold) shown_ = wanted;
        } else if (!hold || level_ > 0.0f) {
            level_ = std::min(1.0f, level_ + dt / kStepIn);
        }
    }
    int shown() const { return shown_; }
    bool empty() const { return level_ <= 0.0f; }
    float of(int view) const { return view == shown_ ? smooth_step(level_) : 0.0f; }
    // What is inside cannot be drawn any more: the outside (0) comes back from nothing
    void drop_inside() {
        if (shown_ == 0) return;
        shown_ = 0;
        level_ = 0.0f;
    }

private:
    int shown_ = 0;
    float level_ = 1.0f;
};

// Moves with a soft start and a soft end. Values that start together arrive together, so a camera built
// from several of them never swings to the side on its way.
struct Glide {
    float speed = 0.0f;
    float step(float value, float goal, float dt) {
        constexpr float w = 9.0f;
        const float d = value - goal, c = speed + w * d, e = std::exp(-w * dt);
        speed = (speed - w * c * dt) * e;
        return goal + (d + c * dt) * e;
    }
};

} // namespace mb
