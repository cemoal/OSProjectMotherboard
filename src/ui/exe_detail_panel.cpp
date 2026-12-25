#include "ui/exe_detail_panel.hpp"

#include "ui/style.hpp"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace mb {

namespace {

void body(const char* s) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui::color::kBody);
    ImGui::TextWrapped("%s", s);
    ImGui::PopStyleColor();
}

void note(const char* s, const ImVec4& col) {
    ui::push_small();
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::TextWrapped("%s", s);
    ImGui::PopStyleColor();
    ui::pop();
}

// The part of the board a kind of library works with has its color there as well
ImVec4 role_color(ModuleRole r) {
    switch (r) {
        case ModuleRole::Graphics: return ui::color::kGpu;
        case ModuleRole::Network:  return ui::color::kBoard;
        case ModuleRole::Own:      return ui::color::kText;
        default:                   return ui::color::kBody;
    }
}

void unreadable_note(const ExeDetail& d) {
    if (d.unreadable <= 0) return;
    char buf[160];
    if (d.unreadable >= d.process_count) std::snprintf(buf, sizeof(buf), "Okunamadı: işletim sistemi bu exe'ye erişim vermedi.");
    else std::snprintf(buf, sizeof(buf), "%d sürecin %d tanesi okunamadı, liste eksik.", d.process_count, d.unreadable);
    note(buf, ui::color::kWarning);
}

} // namespace

void ExeDetailPanel::draw_threads(const ExeDetail& d) {
    char buf[240];
    const std::string summary = thread_summary(d);
    body(summary.empty() ? "Kimin çalıştığını görmek için ikinci ölçüm bekleniyor." : summary.c_str());
    unreadable_note(d);

    const bool measured = d.interval_sec > 0.0;
    size_t shown = 0;
    if (measured) {
        const size_t limit = all_threads_ ? 40 : 8;
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        for (const ThreadRow& t : d.threads) {
            if (shown >= limit || !t.core_pct.valid || t.core_pct.value <= 0.0f) break;
            ++shown;
            std::string label = t.name.empty() ? "İş parçacığı " + std::to_string(t.tid) : t.name + ", " + std::to_string(t.tid);
            if (t.first) label += " (ilk açılan)";
            char value[64];
            if (t.last_core >= 0) std::snprintf(value, sizeof(value), "%%%.1f, son: CPU %d", t.core_pct.value, t.last_core);
            else std::snprintf(value, sizeof(value), "%%%.1f", t.core_pct.value);
            const ImVec2 from = ImGui::GetCursorScreenPos();
            const float width = ImGui::GetContentRegionAvail().x;
            ui::meter(t.core_pct.value / 100.0f, label.c_str(), value, ui::color::kCpu);
            if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(from, ImVec2(from.x + width, ImGui::GetCursorScreenPos().y))) {
                ImGui::SetTooltip("PID %u, okunduğu anda: %s\n%%100, bir çekirdeğin hiç durmadan çalışmasıdır.", t.pid, thread_state_text(t.state));
            }
        }
        if (d.working > 8 && ui::text_button(all_threads_ ? "Daha az göster" : "Daha fazla göster")) all_threads_ = !all_threads_;
        if (d.working > static_cast<int>(shown)) {
            std::snprintf(buf, sizeof(buf), "%d iş parçacığı daha az çalıştı.", d.working - static_cast<int>(shown));
            ui::hint(buf);
        }
        int zero = 0;
        for (const ThreadRow& t : d.threads) zero += t.core_pct.valid && t.core_pct.value <= 0.0f ? 1 : 0;
        if (zero > 0) {
            std::snprintf(buf, sizeof(buf), "%d iş parçacığında işlemci süresi ölçülmedi (sıfır). Birkaç milisaniyelik işler sayaca yansımayabilir.", zero);
            ui::hint(buf);
        }
        if (d.simulated) ImGui::TextColored(ui::color::kEstimated, "Örnek");
        else ImGui::TextColored(ui::color::kMeasured, "Ölçülen");
        ImGui::SameLine();
        std::snprintf(buf, sizeof(buf), "%.1f saniyenin ortalaması, bir çekirdeğe göre yüzde", d.interval_sec);
        ui::hint(buf);
    }

    ImGui::Dummy(ImVec2(0.0f, 4.0f));
    std::snprintf(buf, sizeof(buf), "Okunduğu anda %zu iş parçacığı", d.threads.size());
    ui::push_strong();
    ImGui::TextUnformatted(buf);
    ui::pop();
    for (size_t i = 1; i <= kThreadStates; ++i) { // Unknown last
        const size_t k = i % kThreadStates;
        if (d.states[k] == 0) continue;
        ui::kv_row(thread_state_text(static_cast<ThreadState>(k)), "%d", d.states[k]);
    }
    const bool has_core = std::any_of(d.threads.begin(), d.threads.end(), [](const ThreadRow& t) { return t.last_core >= 0; });
    ui::hint(has_core ? "\"son\", iş parçacığının en son çalıştığı işlemcidir. Sistem onu sürekli başka çekirdeğe taşıyabilir."
             : d.simulated ? "Örnek değerler, ölçülmedi."
                       : "Hangi çekirdekte çalıştıkları burada okunamıyor. Windows onları sürekli çekirdekler arasında taşır.");
}

void ExeDetailPanel::draw_modules(const ExeDetail& d) {
    char buf[240];
    if (d.module_count > 0) {
        std::snprintf(buf, sizeof(buf), "%d farklı kitaplık yüklü. Kitaplık, programın hazır kullandığı kod parçasıdır.", d.module_count);
        body(buf);
    } else if (d.unreadable < d.process_count) {
        body("Yüklü kitaplık bulunamadı.");
    }
    unreadable_note(d);
    if (d.partial > 0) note("32 bit süreç var: Windows onların DLL listesini burada eksik veriyor.", ui::color::kWarning);

    for (const ModuleGroup& g : d.modules) {
        ImGui::PushID(static_cast<int>(g.role));
        ImGui::PushStyleColor(ImGuiCol_Text, role_color(g.role));
        std::snprintf(buf, sizeof(buf), "%s (%zu)###group", module_role_title(g.role), g.modules.size());
        const bool open = ImGui::TreeNodeEx(buf, ImGuiTreeNodeFlags_SpanAvailWidth |
                                                     (g.role == ModuleRole::Graphics ? ImGuiTreeNodeFlags_DefaultOpen : 0));
        ImGui::PopStyleColor();
        ui::hint(module_role_text(g.role));
        if (open) {
            for (const RawModule& m : g.modules) {
                ImGui::BeginGroup();
                ImGui::TextUnformatted(m.file.c_str());
                if (d.process_count > 1) {
                    ImGui::SameLine();
                    ui::push_small();
                    ImGui::TextDisabled("%d süreçte", m.processes);
                    ui::pop();
                }
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 4.0f);
                ui::hint(m.description.empty() ? "Dosyada açıklama yok" : m.description.c_str());
                ImGui::EndGroup();
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Üretici: %s\nKlasör: %s", m.company.empty() ? "dosyada yazmıyor" : m.company.c_str(),
                                      m.place == ModulePlace::Own ? "exe'nin klasörü" : m.place == ModulePlace::System ? "işletim sistemi" : "başka bir klasör");
                }
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (d.module_count > 0) {
        ui::hint(d.simulated ? "Örnek liste, okunmadı."
                             : "Açıklamalar dosyaların kendi bilgisinden gelir. Gruplama dosya adına göredir. Liste 20 saniyede bir yenilenir.");
    }
}

void ExeDetailPanel::draw_tree(const ExeDetail& d) {
    char buf[240];
    if (d.children > 0) std::snprintf(buf, sizeof(buf), "%s: %d süreç. Altında %d süreç daha çalışıyor.", d.target.name.c_str(), d.process_count, d.children);
    else std::snprintf(buf, sizeof(buf), "%s: %d süreç. Altında başka süreç yok.", d.target.name.c_str(), d.process_count);
    body(buf);
    if (d.started_by.empty()) ui::hint("Başlatan: bilinmiyor. Kapanmış olabilir veya süreçleri farklı programlar başlatmıştır.");
    else ui::kv_row("Başlatan", "%s, PID %u", d.started_by.c_str(), d.started_by_pid);
    ImGui::Dummy(ImVec2(0.0f, 2.0f));

    constexpr size_t kRows = 60;
    constexpr float kIndent = 16.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 line = ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, 0.22f));
    float row_y[12] = {}; // Middle of the last row at each depth, where the line of the next one begins
    for (size_t i = 0; i < std::min(kRows, d.tree.size()); ++i) {
        const TreeRow& r = d.tree[i];
        const int depth = std::min(r.depth, 10);
        const float middle = ImGui::GetCursorScreenPos().y + ImGui::GetTextLineHeight() * 0.5f;
        const float left = ImGui::GetCursorPosX();
        const float in = kIndent * static_cast<float>(depth);
        if (r.depth > 0) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float x = p.x + in - 9.0f, parent = row_y[depth - 1] + ImGui::GetTextLineHeight() * 0.5f;
            dl->AddLine(ImVec2(x, std::max(parent, row_y[depth])), ImVec2(x, middle), line);
            dl->AddLine(ImVec2(x, middle), ImVec2(x + 6.0f, middle), line);
        }
        row_y[depth] = middle;
        ImGui::SetCursorPosX(left + in);
        ImGui::BeginGroup();
        ImGui::TextColored(r.selected ? ui::color::kText : ui::color::kBody, "%s", r.name.c_str());
        ImGui::SameLine();
        ui::push_small();
        if (r.pids.size() == 1) ImGui::TextDisabled("PID %u", r.pids.front());
        else ImGui::TextDisabled("%zu adet", r.pids.size());
        ui::pop();
        ImGui::EndGroup();
        if (r.pids.size() > 1 && ImGui::IsItemHovered()) {
            std::string all = "PID";
            for (size_t k = 0; k < std::min<size_t>(r.pids.size(), 30); ++k) all += (k % 6 == 0 && k > 0 ? "\n" : " ") + std::to_string(r.pids[k]);
            ImGui::SetTooltip("%s", all.c_str());
        }
    }
    if (d.tree.size() > kRows) {
        std::snprintf(buf, sizeof(buf), "%zu satır daha var.", d.tree.size() - kRows);
        ui::hint(buf);
    }
    ui::hint(d.simulated ? "Örnek ağaç, okunmadı." : "İçteki satırı, üstündeki süreç başlattı. Çocuğu olmayan aynı adlı süreçler tek satırda toplanır.");
}

void ExeDetailPanel::draw(const ProcessTarget& target, bool recorded) {
    if (target.empty()) return;
    ui::begin_section("ExeInside");
    if (scroll_to_) {
        ImGui::SetScrollHereY(0.0f);
        scroll_to_ = false;
    }
    ui::push_strong();
    ImGui::TextUnformatted("Exe'nin içi");
    ui::pop();
    if (recorded) {
        ImGui::SameLine();
        ImGui::TextColored(ui::color::kWarning, "kayıtta yok");
        ui::hint("İş parçacıkları, DLL'ler ve alt süreçler kayda yazılmaz. Bunları görmek için canlıya dön.");
        ui::end_section();
        return;
    }
    if (detail_ && detail_->simulated && part_ != DetailPart::None) {
        ImGui::SameLine();
        ImGui::TextColored(ui::color::kEstimated, "simülasyon");
    }
    const std::pair<DetailPart, const char*> tabs[] = {
        {DetailPart::Threads, "İş parçacıkları"}, {DetailPart::Modules, "DLL'ler"}, {DetailPart::Tree, "Süreç ağacı"}};
    for (const auto& [part, name] : tabs) {
        if (part != DetailPart::Threads) ImGui::SameLine(0.0f, 5.0f);
        if (ui::toggle_button(name, part_ == part)) part_ = part_ == part ? DetailPart::None : part;
    }
    visible_ = part_;
    if (part_ == DetailPart::None) {
        ui::hint("Birini aç. Kapalıyken hiçbiri okunmaz.");
    } else if (!detail_ || detail_->part != part_ || !(detail_->target == target) || detail_->seq == 0) {
        ui::hint("Okunuyor...");
    } else if (!detail_->readable) {
        note("Okunamadı. Yeniden denenecek.", ui::color::kWarning);
    } else if (!detail_->alive) {
        note("Süreç çalışmıyor veya bulunamadı.", ui::color::kWarning);
    } else {
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        if (part_ == DetailPart::Threads) draw_threads(*detail_);
        else if (part_ == DetailPart::Modules) draw_modules(*detail_);
        else draw_tree(*detail_);
    }
    ui::end_section();
}

} // namespace mb
