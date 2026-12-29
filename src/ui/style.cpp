#include "ui/style.hpp"

#include "imgui_internal.h"
#include "raylib.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace mb::ui {

namespace {

constexpr float kTitleSize = 23.0f;
constexpr float kValueSize = 19.0f;
constexpr float kBodySize = 15.5f;
constexpr float kSmallSize = 13.5f;
constexpr float kLabelColumn = 122.0f;
constexpr const char* kEstSuffix = " (tahmini)";

ImFont* g_body = nullptr;
ImFont* g_strong = nullptr;
ImFont* g_display = nullptr;

ImFont* load_first(std::initializer_list<const char*> paths, float size) {
    for (const char* path : paths) {
        if (!FileExists(path)) continue;
        if (ImFont* font = ImGui::GetIO().Fonts->AddFontFromFileTTF(path, size)) return font;
    }
    return nullptr;
}

ImU32 u32(ImVec4 c, float alpha = 1.0f) {
    c.w *= alpha;
    return ImGui::ColorConvertFloat4ToU32(c);
}

} // namespace

void setup() {
    ImGui::GetIO().Fonts->Clear(); // Drop the bitmap font that rlImGui adds; ImGui falls back to it if nothing loads
    g_body = load_first({"/mnt/c/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/segoeui.ttf",
                         "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
                         "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"}, kBodySize);
    if (g_body) ImGui::GetIO().FontDefault = g_body;
    g_strong = load_first({"/mnt/c/Windows/Fonts/seguisb.ttf", "C:/Windows/Fonts/seguisb.ttf",
                           "/usr/share/fonts/truetype/ubuntu/Ubuntu-M.ttf",
                           "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"}, kBodySize);
    // Bahnschrift follows DIN 1451, the lettering of technical drawings and equipment plates
    g_display = load_first({"/mnt/c/Windows/Fonts/bahnschrift.ttf", "C:/Windows/Fonts/bahnschrift.ttf"}, kValueSize);
    if (!g_strong) g_strong = g_body;
    if (!g_display) g_display = g_strong;

    ImGuiStyle& s = ImGui::GetStyle();
    s.FontSizeBase = kBodySize;
    s.WindowRounding = 0.0f;
    s.ChildRounding = 0.0f;
    s.FrameRounding = 4.0f;
    s.PopupRounding = 6.0f;
    s.ScrollbarRounding = 4.0f;
    s.GrabRounding = 4.0f;
    s.WindowBorderSize = 0.0f;
    s.ChildBorderSize = 0.0f;
    s.PopupBorderSize = 1.0f;
    s.FrameBorderSize = 0.0f;
    s.WindowPadding = ImVec2(20.0f, 18.0f);
    s.FramePadding = ImVec2(10.0f, 5.0f);
    s.ItemSpacing = ImVec2(8.0f, 6.0f);
    s.CellPadding = ImVec2(4.0f, 3.0f);
    s.ScrollbarSize = 8.0f;

    ImVec4* c = s.Colors;
    const ImVec4 clear(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_WindowBg] = color::kPanel;
    c[ImGuiCol_ChildBg] = clear;
    c[ImGuiCol_PopupBg] = ImVec4(0.118f, 0.118f, 0.110f, 0.99f);
    c[ImGuiCol_Border] = ImVec4(1.0f, 1.0f, 1.0f, 0.10f);
    c[ImGuiCol_BorderShadow] = clear;
    c[ImGuiCol_Text] = color::kText;
    c[ImGuiCol_TextDisabled] = color::kDim;
    c[ImGuiCol_CheckMark] = color::kText;
    c[ImGuiCol_CheckboxSelectedBg] = ImVec4(0.235f, 0.235f, 0.220f, 1.0f);
    for (int i : {ImGuiCol_FrameBg, ImGuiCol_Button, ImGuiCol_Header}) c[i] = color::kRaised;
    for (int i : {ImGuiCol_FrameBgHovered, ImGuiCol_ButtonHovered, ImGuiCol_HeaderHovered}) c[i] = color::kHover;
    for (int i : {ImGuiCol_FrameBgActive, ImGuiCol_ButtonActive, ImGuiCol_HeaderActive}) {
        c[i] = ImVec4(0.235f, 0.235f, 0.220f, 1.0f);
    }
    c[ImGuiCol_Separator] = color::kLine;
    c[ImGuiCol_ScrollbarBg] = clear;
    c[ImGuiCol_ScrollbarGrab] = ImVec4(1.0f, 1.0f, 1.0f, 0.12f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(1.0f, 1.0f, 1.0f, 0.20f);
    c[ImGuiCol_ScrollbarGrabActive] = ImVec4(1.0f, 1.0f, 1.0f, 0.28f);
    c[ImGuiCol_TableHeaderBg] = color::kPanel;
    c[ImGuiCol_TableRowBg] = clear;
    c[ImGuiCol_TableRowBgAlt] = clear;
    c[ImGuiCol_TableBorderLight] = color::kLine;
    c[ImGuiCol_TableBorderStrong] = color::kLine;
}

void push_title() { ImGui::PushFont(g_display, kTitleSize); }
void push_value() { ImGui::PushFont(g_display, kValueSize); }
void push_strong() { ImGui::PushFont(g_strong, kBodySize); }
void push_small() { ImGui::PushFont(g_body, kSmallSize); }
void pop() { ImGui::PopFont(); }

void begin_section(const char* id) {
    ImGui::PushID(id);
    ImGui::Dummy(ImVec2(0.0f, 5.0f));
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0.0f, 5.0f));
}

void end_section() { ImGui::PopID(); }

void heading(const char* fmt, ...) {
    push_strong();
    va_list args;
    va_start(args, fmt);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextV(fmt, args);
    ImGui::PopTextWrapPos();
    va_end(args);
    pop();
    ImGui::Dummy(ImVec2(0.0f, 1.0f));
}

void hint(const char* text) {
    push_small();
    ImGui::PushStyleColor(ImGuiCol_Text, color::kDim);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
    pop();
}

const char* est(bool simulated) { return simulated ? kEstSuffix : ""; }

void kv_row(const char* label, const char* fmt, ...) {
    char text[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);

    const size_t len = std::strlen(text);
    const size_t suffix = std::strlen(kEstSuffix);
    const bool estimated = len >= suffix && std::strcmp(text + len - suffix, kEstSuffix) == 0;
    if (estimated) text[len - suffix] = '\0';

    const float left = ImGui::GetCursorPosX();
    ImGui::TextDisabled("%s", label);
    ImGui::SameLine(left + kLabelColumn);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    if (estimated) {
        ImGui::SameLine(0.0f, 6.0f);
        push_small();
        ImGui::TextColored(color::kEstimated, "tahmini");
        pop();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sensörden okunmadı, yüke göre hesaplandı.");
    }
}

void metric_row(const char* label, const Metric& m, const char* fmt, const char* missing) {
    char text[96];
    if (missing || !m.valid) std::snprintf(text, sizeof(text), "%s", missing ? missing : "okunamıyor");
    else std::snprintf(text, sizeof(text), fmt, static_cast<double>(m.value));
    kv_row(label, "%s", text);
}

void draw_info_card(const char* id, const char* title, const char* body) {
    begin_section(id);
    heading("%s", title);
    ImGui::PushStyleColor(ImGuiCol_Text, color::kBody);
    ImGui::TextWrapped("%s", body);
    ImGui::PopStyleColor();
    end_section();
}

void stat(const char* label, const char* value, bool available, const char* tooltip) {
    ImGui::BeginGroup();
    push_small();
    ImGui::TextDisabled("%s", label);
    pop();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 4.0f);
    push_value();
    ImGui::TextColored(available ? color::kText : color::kDim, "%s", value);
    pop();
    ImGui::EndGroup();
    if (tooltip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
}

void meter(float ratio, const char* left, const char* right, const ImVec4& col) {
    const float width = ImGui::GetContentRegionAvail().x;
    const float start = ImGui::GetCursorPosX();
    push_small();
    ImGui::TextColored(color::kBody, "%s", left);
    if (right && right[0]) {
        ImGui::SameLine(start + width - ImGui::CalcTextSize(right).x);
        ImGui::TextColored(color::kBody, "%s", right);
    }
    pop();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + 4.0f), u32(color::kRaised), 2.0f);
    const float filled = width * std::clamp(ratio, 0.0f, 1.0f);
    if (filled > 1.0f) dl->AddRectFilled(p, ImVec2(p.x + filled, p.y + 4.0f), u32(col), 2.0f);
    ImGui::Dummy(ImVec2(width, 7.0f));
}

void sparkline(ImVec2 min, ImVec2 max, const float* values, int count, int offset, float max_val, const ImVec4& col) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddLine(ImVec2(min.x, max.y), max, u32(col, 0.35f), 1.0f);
    if (count < 2 || max_val <= 0.0f) return;
    const float step = (max.x - min.x) / static_cast<float>(count - 1);
    const float height = max.y - min.y - 1.0f;
    ImVec2 prev{};
    bool has_prev = false;
    for (int i = 0; i < count; ++i) {
        const float value = values[(offset + i) % count];
        if (value < 0.0f) { // Not sampled: a gap, not a line across it
            has_prev = false;
            continue;
        }
        const float norm = std::clamp(value / max_val, 0.0f, 1.0f);
        const ImVec2 cur(min.x + static_cast<float>(i) * step, max.y - norm * height);
        if (has_prev) {
            dl->AddQuadFilled(prev, cur, ImVec2(cur.x, max.y), ImVec2(prev.x, max.y), u32(col, 0.16f));
            dl->AddLine(prev, cur, u32(col), 1.4f);
        }
        prev = cur;
        has_prev = true;
    }
}

void area_graph(const char* title, const char* value, const float* values, int count, int offset,
                float max_val, const ImVec4& col, float height) {
    const float width = std::max(60.0f, ImGui::GetContentRegionAvail().x);
    const float start = ImGui::GetCursorPosX();
    push_strong();
    ImGui::TextUnformatted(title);
    ImGui::SameLine(start + width - ImGui::CalcTextSize(value).x);
    ImGui::TextUnformatted(value);
    pop();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, height));
    sparkline(p, ImVec2(p.x + width, p.y + height), values, count, offset, max_val, col);
}

bool toggle_button(const char* label, bool active, ImVec2 size) {
    if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, color::kText);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color::kText);
        ImGui::PushStyleColor(ImGuiCol_Text, color::kPanel);
    }
    const bool pressed = ImGui::Button(label, size);
    if (active) ImGui::PopStyleColor(3);
    return pressed;
}

bool primary_button(const char* label, ImVec2 size) { return toggle_button(label, true, size); }

bool text_button(const char* label) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, color::kBody);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 3.0f));
    push_small();
    const bool pressed = ImGui::Button(label);
    pop();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    return pressed;
}

bool popup_open() { return ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel); }
void close_popups() { ImGui::ClosePopupToLevel(0, true); }

} // namespace mb::ui
