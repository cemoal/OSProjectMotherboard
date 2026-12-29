#include "ui/tour.hpp"

#include "ui/style.hpp"

#include <algorithm>
#include <cstdio>

namespace mb {

void Tour::draw(const Places& places, const std::string& watched, bool example) {
    if (!active()) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        stop();
        return;
    }
    constexpr float kCardW = 340.0f, kGap = 18.0f;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const bool has_journey = places.journey.z > places.journey.x;
    const ImVec4 at = step_ == 0 ? places.board : step_ == 2 && has_journey ? places.journey : places.exe;
    const bool visible = at.z > at.x && at.w > at.y;

    if (visible && step_ > 0) {
        ImGui::GetForegroundDrawList()->AddRect(ImVec2(at.x - 6.0f, at.y - 6.0f), ImVec2(at.z + 6.0f, at.w + 6.0f), ImGui::GetColorU32(ui::color::kBoard), 7.0f, 0, 2.0f);
    }

    const float card_w = std::min(kCardW, display.x - 24.0f);
    if (step_ == 0 || !visible) {
        const ImVec4& b = places.board;
        ImGui::SetNextWindowPos(ImVec2((b.x + b.z) * 0.5f, b.w - kGap), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    } else {
        ImGui::SetNextWindowPos(ImVec2(std::max(12.0f, at.x - 6.0f - kGap - card_w), std::max(12.0f, at.y - 6.0f)));
    }
    ImGui::SetNextWindowSize(ImVec2(card_w, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 15.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Border, ui::color::kBoard);
    ImGui::Begin("##Tour", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoFocusOnAppearing);
    ui::push_strong();
    ImGui::TextUnformatted(step_ == 0 ? "Anakart" : step_ == 1 ? "İzlenen exe" : "Anakarttaki yolculuğu");
    ui::pop();
    char count[16];
    std::snprintf(count, sizeof(count), "%d / %d", step_ + 1, kSteps);
    ui::push_small();
    ImGui::SameLine(card_w - 18.0f - ImGui::CalcTextSize(count).x);
    ImGui::TextDisabled("%s", count);
    ui::pop();

    ImGui::PushStyleColor(ImGuiCol_Text, ui::color::kBody);
    if (step_ == 0) {
        ImGui::TextWrapped("%s", example ? "Bu kart örnek bir sistemi gösterir, bilgisayarından okunmadı. Bir parçaya tıklayınca içine girersin, Esc geri getirir. Sağ tuşla döndür, tekerlekle yakınlaş."
                                         : "Kart, bilgisayarında bulunan donanıma göre çizilir. Bir parçaya tıklayınca içine girersin, Esc geri getirir. Sağ tuşla döndür, tekerlekle yakınlaş.");
    } else if (step_ == 1) {
        if (watched.empty()) ImGui::TextWrapped("Henüz bir exe seçmedin. Seçince CPU, RAM, GPU ve okuma/yazma değerleri burada görünür. Sol üstteki düğme bütün listeyi açar.");
        else ImGui::TextWrapped("%s için CPU, RAM, GPU ve okuma/yazma değerleri burada sürekli yenilenir. Sol üstteki düğmeyle başka bir exe seçersin.", watched.c_str());
    } else {
        ImGui::TextWrapped("%s", has_journey && example ? "Bu düğme exe'nin donanımdaki adımlarını kart üzerinde sırayla gösterir. Örnek sistemde değerler de uydurmadır."
                                 : has_journey ? "Bu düğme exe'nin donanımdaki adımlarını kart üzerinde sırayla gösterir. Değerler ölçümdür, adımların sırası ve hızı semboliktir."
                                             : "Bir exe seçince burada yolculuğunu izleme düğmesi çıkar. Exe'nin donanımdaki adımlarını kart üzerinde sırayla gösterir. Adımların sırası ve hızı semboliktir.");
    }
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0.0f, 4.0f));

    const bool last = step_ == kSteps - 1;
    if (ui::primary_button(last ? "Bitir" : "İleri", ImVec2(84.0f, 0.0f))) step_ = last ? -1 : step_ + 1;
    else {
        if (step_ > 0) {
            ImGui::SameLine();
            if (ImGui::Button("Geri")) --step_;
        }
        if (!last) {
            ImGui::SameLine();
            if (ui::text_button("Turu geç")) stop();
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
}

} // namespace mb
