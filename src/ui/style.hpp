#pragma once

#include "core/process_usage.hpp"

#include "imgui.h"

namespace mb::ui {

// Surfaces are neutral graphite. A hue always means a component, never decoration:
// the same color is used in the rail, in the panel and on the 3D board.
namespace color {
inline constexpr ImVec4 kPanel{0.086f, 0.086f, 0.082f, 1.0f};
inline constexpr ImVec4 kRaised{0.145f, 0.145f, 0.137f, 1.0f};
inline constexpr ImVec4 kHover{0.184f, 0.184f, 0.173f, 1.0f};
inline constexpr ImVec4 kLine{1.0f, 1.0f, 1.0f, 0.075f};
inline constexpr ImVec4 kText{0.925f, 0.918f, 0.894f, 1.0f};
inline constexpr ImVec4 kBody{0.760f, 0.753f, 0.729f, 1.0f};
inline constexpr ImVec4 kDim{0.580f, 0.573f, 0.549f, 1.0f};

inline constexpr ImVec4 kCpu{0.420f, 0.655f, 0.890f, 1.0f};
inline constexpr ImVec4 kRam{0.655f, 0.580f, 0.890f, 1.0f};
inline constexpr ImVec4 kGpu{0.910f, 0.510f, 0.435f, 1.0f};
inline constexpr ImVec4 kSsd{0.400f, 0.745f, 0.590f, 1.0f};
inline constexpr ImVec4 kBoard{0.830f, 0.690f, 0.400f, 1.0f};

// Where a value comes from
inline constexpr ImVec4 kMeasured{0.520f, 0.780f, 0.560f, 1.0f};
inline constexpr ImVec4 kEstimated{0.880f, 0.690f, 0.360f, 1.0f};
inline constexpr ImVec4 kUnmeasured{0.700f, 0.645f, 0.810f, 1.0f};
inline constexpr ImVec4 kWarning{0.940f, 0.560f, 0.340f, 1.0f};
} // namespace color

void setup();

// Type scale: title > value > strong > body > small
void push_title();
void push_value();
void push_strong();
void push_small();
void pop();

void begin_section(const char* id);
void end_section();
void heading(const char* fmt, ...) IM_FMTARGS(1);
void hint(const char* text); // Small wrapped secondary text

// Label on the left, wrapping value on the right. A trailing est() is drawn as a tag.
void kv_row(const char* label, const char* fmt, ...) IM_FMTARGS(2);
// A reading that may not be there. missing: why nothing at all can be read right now, or nullptr.
void metric_row(const char* label, const Metric& m, const char* fmt, const char* missing = nullptr);
void draw_info_card(const char* id, const char* title, const char* body);
// Marks values that are worked out from other values instead of read
const char* est(bool simulated);

void stat(const char* label, const char* value, bool available, const char* tooltip = nullptr);
void meter(float ratio, const char* left, const char* right, const ImVec4& col);
// Negative values mean "no sample yet" and are left out
void sparkline(ImVec2 min, ImVec2 max, const float* values, int count, int offset, float max_val, const ImVec4& col);
void area_graph(const char* title, const char* value, const float* values, int count, int offset,
                float max_val, const ImVec4& col, float height);

// Button that shows a lighter fill while its option is active
bool toggle_button(const char* label, bool active, ImVec2 size = ImVec2(0.0f, 0.0f));
bool primary_button(const char* label, ImVec2 size = ImVec2(0.0f, 0.0f));
bool text_button(const char* label);

bool popup_open(); // Any drop-down list or menu
void close_popups();

} // namespace mb::ui
