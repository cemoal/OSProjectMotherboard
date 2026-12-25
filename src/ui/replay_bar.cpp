#include "ui/replay_bar.hpp"

#include "ui/style.hpp"

#include "imgui.h"
#include "raylib.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace mb {

namespace {

constexpr float kSpeeds[] = {0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f};
constexpr double kBeforeLaunch = 0.6; // Start a little earlier, so the exe is seen arriving

std::string clock_text(int64_t wall_ms) {
    const std::time_t sec = static_cast<std::time_t>(wall_ms / 1000);
    std::tm local{};
#if defined(_WIN32)
    if (localtime_s(&local, &sec) != 0) return "--:--:--";
#else
    if (!localtime_r(&sec, &local)) return "--:--:--";
#endif
    char out[32];
    std::strftime(out, sizeof(out), "%d.%m.%Y %H:%M:%S", &local);
    return out;
}

std::string length_text(double sec) {
    const int tenths = static_cast<int>(std::max(0.0, sec) * 10.0);
    char out[32];
    std::snprintf(out, sizeof(out), "%d:%02d.%d", tenths / 600, tenths / 10 % 60, tenths % 10);
    return out;
}

std::string speed_text(float speed) {
    char out[16];
    std::snprintf(out, sizeof(out), "%gx", speed);
    return out;
}

void draw_timeline(RecordingPlayer& p) {
    const float w = std::max(60.0f, ImGui::GetContentRegionAvail().x);
    constexpr float h = 26.0f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const double length = std::max(0.001, p.duration());
    auto x_of = [&](double t) { return at.x + static_cast<float>(t / length) * w; };

    ImGui::InvisibleButton("##timeline", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    const float mouse = ImGui::GetIO().MousePos.x;

    // A click close to a marker goes to just before that launch
    const RecordingPlayer::Launch* near_launch = nullptr;
    for (const auto& l : p.launches()) {
        if (std::abs(x_of(l.t) - mouse) <= 5.0f) near_launch = &l;
    }
    if (ImGui::IsItemActivated() && near_launch) {
        p.seek(near_launch->t - kBeforeLaunch);
    } else if (ImGui::IsItemActive() && (ImGui::IsItemActivated() || std::abs(ImGui::GetIO().MouseDelta.x) > 0.0f)) {
        p.seek(std::clamp((mouse - at.x) / w, 0.0f, 1.0f) * length);
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float mid = at.y + 15.0f;
    dl->AddRectFilled(ImVec2(at.x, mid - 2.0f), ImVec2(at.x + w, mid + 2.0f), ImGui::GetColorU32(ui::color::kHover), 2.0f);
    dl->AddRectFilled(ImVec2(at.x, mid - 2.0f), ImVec2(x_of(p.time()), mid + 2.0f), ImGui::GetColorU32(ui::color::kDim), 2.0f);
    // One tick per recorded sample, as long as they can be told apart
    if (w / static_cast<float>(p.sample_count()) >= 5.0f) {
        for (size_t i = 0; i < p.sample_count(); ++i) {
            const float x = x_of(p.sample_time(i));
            dl->AddLine(ImVec2(x, mid + 4.0f), ImVec2(x, mid + 8.0f), ImGui::GetColorU32(ui::color::kDim));
        }
    }
    for (const auto& l : p.launches()) {
        const float x = x_of(l.t);
        dl->AddTriangleFilled(ImVec2(x - 4.0f, at.y + 1.0f), ImVec2(x + 4.0f, at.y + 1.0f), ImVec2(x, at.y + 9.0f),
                              ImGui::GetColorU32(&l == near_launch && hovered ? ui::color::kText : ui::color::kBoard));
    }
    const float x = x_of(p.time());
    dl->AddRectFilled(ImVec2(x - 1.5f, at.y + 5.0f), ImVec2(x + 1.5f, at.y + h - 1.0f), ImGui::GetColorU32(ui::color::kText), 1.0f);

    if (!hovered) return;
    if (near_launch) ImGui::SetTooltip("%s açıldı, %s", near_launch->name.c_str(), length_text(near_launch->t).c_str());
    else ImGui::SetTooltip("%s", length_text(std::clamp((mouse - at.x) / w, 0.0f, 1.0f) * length).c_str());
}

void draw_files(ReplayUi& ui) {
    static std::vector<RecordingFile> files;
    if (ImGui::Button("Kayıtlar")) {
        files = list_recordings();
        ImGui::OpenPopup("##Files");
    }
    if (!ImGui::BeginPopup("##Files")) return;
    if (files.empty()) ImGui::TextDisabled("Henüz kaydedilmiş dosya yok");
    for (const RecordingFile& f : files) {
        char label[200];
        std::snprintf(label, sizeof(label), "%s, %.1f MB", f.name.c_str(), static_cast<double>(f.bytes) / 1048576.0);
        if (ImGui::Selectable(label)) ui.open = f.path;
    }
    ImGui::Separator();
    ui::hint("Dosyalar yalnızca bu bilgisayarda durur. Çalışan exe'lerin adlarını içerir.");
    ui::hint(recordings_dir().c_str());
    ImGui::EndPopup();
}

} // namespace

void handle_replay_keys(ReplayUi& ui) {
    if (!ui.player || ImGui::GetIO().WantCaptureKeyboard) return;
    if (IsKeyPressed(KEY_SPACE)) ui.player->set_playing(!ui.player->playing());
    if (IsKeyPressed(KEY_RIGHT)) ui.player->step(+1);
    if (IsKeyPressed(KEY_LEFT)) ui.player->step(-1);
}

void draw_replay_entry(ReplayUi& ui) {
    ImGui::BeginDisabled(ui.recorded_sec < 1.0);
    if (ui::text_button("Geri sar")) ui.enter = true;
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Son %s dakikanın ölçümleri bellekte. Geri sarıp yavaş çekimde izle.\nSen kaydetmedikçe diske yazılmaz.",
                          length_text(ui.recorded_sec).c_str());
    }
}

void draw_replay_bar(ReplayUi& ui, float x, float y, float width) {
    RecordingPlayer& p = *ui.player;
    ImGui::SetNextWindowPos(ImVec2(x, y));
    ImGui::SetNextWindowSize(ImVec2(width, kReplayBarH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 9.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.125f, 0.112f, 0.098f, 1.0f));
    ImGui::Begin("##Replay", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    if (ui::primary_button(p.playing() ? "Duraklat" : "Oynat", ImVec2(82.0f, 0.0f))) p.set_playing(!p.playing());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Boşluk tuşu. Oklar önceki ve sonraki ölçüme gider.");
    ImGui::SameLine(0.0f, 4.0f);
    if (ImGui::Button("<")) p.step(-1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Önceki ölçüm");
    ImGui::SameLine(0.0f, 4.0f);
    if (ImGui::Button(">")) p.step(+1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sonraki ölçüm");
    ImGui::SameLine(0.0f, 10.0f);
    ImGui::SetNextItemWidth(74.0f);
    if (ImGui::BeginCombo("##Speed", speed_text(p.speed()).c_str())) {
        for (float s : kSpeeds) {
            if (ImGui::Selectable(speed_text(s).c_str(), s == p.speed())) p.set_speed(s);
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Oynatma hızı");
    ImGui::SameLine(0.0f, 14.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s", length_text(p.time()).c_str());
    ImGui::SameLine(0.0f, 5.0f);
    ImGui::TextDisabled("/ %s", length_text(p.duration()).c_str());

    const float files_w = (p.file_name().empty() ? 72.0f : 0.0f) + 162.0f;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 330.0f, width - files_w - 18.0f));
    if (p.file_name().empty()) {
        if (ImGui::Button("Kaydet")) ui.save = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bu kaydı bilgisayarındaki bir dosyaya yazar");
        ImGui::SameLine(0.0f, 4.0f);
    }
    draw_files(ui);
    ImGui::SameLine(0.0f, 4.0f);
    if (ui::toggle_button("Canlıya dön", false)) ui.leave = true;

    draw_timeline(p);

    ui::push_small();
    if (!ui.message.empty()) {
        ImGui::TextColored(ui::color::kBoard, "%s", ui.message.c_str());
    } else {
        ImGui::TextDisabled("Son ölçüm %.1f sn önce. Değerler sonraki ölçüme kadar aynı kalır, aradaki hareket semboliktir.",
                            std::max(0.0, p.sample_age()));
    }
    ui::pop();
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

void draw_replay_notice(const ReplayUi& ui, float x, float y, float width, float height) {
    const RecordingPlayer& p = *ui.player;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImU32 line = ImGui::GetColorU32(ui::color::kWarning);
    dl->AddRect(ImVec2(x + 1.5f, y + 1.5f), ImVec2(x + width - 1.5f, y + height - 1.5f), line, 0.0f, 0, 3.0f);

    std::string title = ui.mock ? "SİMÜLASYON KAYDI, canlı değil" : "KAYIT, canlı değil";
    std::string detail = clock_text(p.wall_ms()) + "   " + (p.playing() ? speed_text(p.speed()) + " hız" : std::string("duraklatıldı"));
    if (!p.file_name().empty()) {
        const SystemSnapshot& s = p.snapshot();
        detail += "   " + s.cpu.model + (s.gpu.exists() ? ", " + s.gpu.model : "");
    }
    ui::push_strong();
    const ImVec2 a = ImGui::CalcTextSize(title.c_str());
    ui::pop();
    ui::push_small();
    const ImVec2 b = ImGui::CalcTextSize(detail.c_str());
    ui::pop();
    const float w = std::max(a.x, b.x) + 28.0f;
    const ImVec2 at(x + (width - w) * 0.5f, y + 12.0f);
    dl->AddRectFilled(at, ImVec2(at.x + w, at.y + 46.0f), ImGui::GetColorU32(ImVec4(0.086f, 0.086f, 0.082f, 0.94f)), 6.0f);
    dl->AddRect(at, ImVec2(at.x + w, at.y + 46.0f), line, 6.0f);
    ui::push_strong();
    dl->AddText(ImVec2(at.x + (w - a.x) * 0.5f, at.y + 6.0f), line, title.c_str());
    ui::pop();
    ui::push_small();
    dl->AddText(ImVec2(at.x + (w - b.x) * 0.5f, at.y + 25.0f), ImGui::GetColorU32(ui::color::kBody), detail.c_str());
    ui::pop();
}

} // namespace mb
