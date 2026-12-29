#include "ui/start_screen.hpp"

#include "ui/style.hpp"

#include "imgui.h"

#include <algorithm>
#include <cstdio>

namespace mb {

namespace {

constexpr float kRowH = 34.0f;
constexpr double kRefreshSec = 1.5;

std::string size_text(uint64_t mb) {
    char buf[32];
    if (mb >= 1024) std::snprintf(buf, sizeof(buf), "%.1f GB", static_cast<double>(mb) / 1024.0);
    else std::snprintf(buf, sizeof(buf), "%llu MB", static_cast<unsigned long long>(mb));
    return buf;
}

} // namespace

float StartScreen::width(float display_w) { return std::min(460.0f, display_w * 0.55f); }

void StartScreen::open() {
    filter_[0] = '\0';
    refreshed_at_ = -1.0;
    list_hovered_ = false;
    cursor_ = -1;
    focus_ = true;
    message_.clear();
}

void StartScreen::report_closed(const std::string& name) {
    message_ = name + " bu arada kapandı. Başka bir exe seç.";
    refreshed_at_ = -1.0;
}

void StartScreen::refresh(const SystemSnapshot& snap) {
    const double now = ImGui::GetTime();
    if (refreshed_at_ >= 0.0 && !exes_.empty() && (list_hovered_ || cursor_ >= 0 || now - refreshed_at_ < kRefreshSec)) return;
    exes_ = group_exes(snap.ram);
    refreshed_at_ = now;
}

StartScreen::Action StartScreen::draw(const SystemSnapshot& snap, const std::string& watched, float shift, bool closing) {
    refresh(snap);
    Action action = Action::None;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(-shift, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(width(display.x), display.y));
    if (focus_) ImGui::SetNextWindowFocus(); // Above the rail
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28.0f, 30.0f));
    ImGui::Begin("##Start", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | (closing ? ImGuiWindowFlags_NoInputs : 0));
    ui::push_title();
    ImGui::TextWrapped("Hangi exe'yi izlemek istersin?");
    ui::pop();
    ImGui::PushStyleColor(ImGuiCol_Text, ui::color::kBody);
    ImGui::TextWrapped("Çalışan bir exe seç, anakartta neleri ne kadar kullandığını canlı gör.");
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0.0f, 8.0f));

    // Esc empties the search first and leaves the screen after that
    const bool had_filter = filter_[0] != '\0';
    if (focus_) ImGui::SetKeyboardFocusHere();
    focus_ = false;
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputTextWithHint("##StartFilter", "Ada göre ara", filter_, sizeof(filter_), ImGuiInputTextFlags_EscapeClearsAll)) {
        cursor_ = -1;
        message_.clear();
    }
    if (!closing && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (had_filter) focus_ = true;
        else action = Action::Leave;
    }

    std::vector<const ExeGroup*> rows;
    const std::string wanted = normalize_exe_base(filter_);
    for (const ExeGroup& g : exes_) {
        if (normalize_exe_base(g.name).find(wanted) != std::string::npos) rows.push_back(&g);
    }
    const int count = static_cast<int>(rows.size());
    bool moved = false;
    if (!closing && count > 0) {
        const int step = (ImGui::IsKeyPressed(ImGuiKey_DownArrow) ? 1 : 0) - (ImGui::IsKeyPressed(ImGuiKey_UpArrow) ? 1 : 0);
        if (step != 0) {
            cursor_ = std::clamp(cursor_ + step, 0, count - 1);
            moved = true;
        }
    }
    cursor_ = std::min(cursor_, count - 1);
    const int marked = cursor_ >= 0 ? cursor_ : wanted.empty() || count == 0 ? -1 : 0; // Enter takes this one
    if (!closing && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) {
        if (marked >= 0) {
            picked_ = rows[static_cast<size_t>(marked)]->name;
            action = Action::Pick;
        } else {
            focus_ = true; // Enter ends the typing, so that it can go on
        }
    }

    ui::push_small();
    if (!message_.empty()) ImGui::TextColored(ui::color::kWarning, "%s", message_.c_str());
    else if (snap.backend_name.rfind("Simülasyon", 0) == 0) ImGui::TextColored(ui::color::kEstimated, "Örnek sistem: bu exe'ler uydurma, bilgisayarından okunmadı.");
    else ImGui::TextDisabled("En çok RAM kullanan üstte. Aynı adlı süreçler birlikte sayılır.");
    ui::pop();

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##StartList", ImVec2(0.0f, std::max(kRowH * 2.0f, ImGui::GetContentRegionAvail().y - 100.0f)));
    if (exes_.empty()) {
        const bool lost = snap.host_link == HostLink::Lost;
        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, lost ? ui::color::kWarning : ui::color::kBody);
        ImGui::TextWrapped("%s", lost ? "Windows'tan exe listesi alınamıyor. Bağlantı yeniden deneniyor." : "Çalışan exe'ler okunuyor...");
        ImGui::PopStyleColor();
    } else if (rows.empty()) {
        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::TextWrapped("Bu adda çalışan bir exe yok.");
        ui::hint("Exe'yi şimdi açarsan listeye gelir.");
    }
    bool windows_heading = false;
    for (int i = 0; i < count; ++i) {
        const ExeGroup& g = *rows[static_cast<size_t>(i)];
        if (g.of_windows && !windows_heading) {
            windows_heading = true;
            ImGui::Dummy(ImVec2(0.0f, 12.0f));
            ui::hint("Windows'un kendi süreçleri");
            ImGui::Dummy(ImVec2(0.0f, 4.0f));
        }
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        ImGui::PushID(g.name.c_str());
        if (ImGui::InvisibleButton("row", ImVec2(w, kRowH)) && !closing) {
            picked_ = g.name;
            action = Action::Pick;
        }
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        if (moved && i == cursor_) ImGui::SetScrollHereY(0.5f);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const bool current = !watched.empty() && normalize_exe_base(watched) == normalize_exe_base(g.name);
        if (hovered || i == marked) dl->AddRectFilled(p, ImVec2(p.x + w - 4.0f, p.y + kRowH), ImGui::GetColorU32(hovered ? ui::color::kHover : ui::color::kRaised), 5.0f);
        const std::string size = size_text(g.rss_mb);
        const float size_w = ImGui::CalcTextSize(size.c_str()).x;
        const float text_y = p.y + (kRowH - ImGui::GetTextLineHeight()) * 0.5f;
        const float end = p.x + w - 16.0f - size_w;
        dl->AddText(ImVec2(end, text_y), ImGui::GetColorU32(ui::color::kDim), size.c_str());
        dl->PushClipRect(p, ImVec2(end - 10.0f, p.y + kRowH), true);
        ui::push_strong();
        dl->AddText(ImVec2(p.x + 12.0f, text_y), ImGui::GetColorU32(g.of_windows ? ui::color::kBody : ui::color::kText), g.name.c_str());
        const float name_w = ImGui::CalcTextSize(g.name.c_str()).x;
        ui::pop();
        std::string note = g.count > 1 ? std::to_string(g.count) + " süreç" : "";
        if (current) note += note.empty() ? "izleniyor" : ", izleniyor";
        ui::push_small();
        dl->AddText(ImVec2(p.x + 22.0f + name_w, text_y + 1.0f), ImGui::GetColorU32(ui::color::kDim), note.c_str());
        ui::pop();
        dl->PopClipRect();
    }
    if (!exes_.empty() && !snap.ram.processes_per_pid && snap.backend_name.rfind("Simülasyon", 0) != 0) {
        ImGui::Dummy(ImVec2(0.0f, 8.0f));
        ui::hint("Bu sistemde yalnızca en çok bellek kullanan süreçler listelenir.");
    }
    list_hovered_ = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    ImGui::EndChild();
    ImGui::PopStyleVar(2);

    ImGui::Dummy(ImVec2(0.0f, 6.0f));
    if (ImGui::Button(watched.empty() ? "Seçmeden genel görünüme geç" : "Seçimi değiştirmeden dön", ImVec2(-1.0f, 34.0f)) && !closing) action = Action::Leave;
    ImGui::Dummy(ImVec2(0.0f, 2.0f));
    if (ui::text_button("Kısa turu göster") && !closing) action = Action::Tour;
    ImGui::End();
    ImGui::PopStyleVar();
    return action;
}

} // namespace mb
