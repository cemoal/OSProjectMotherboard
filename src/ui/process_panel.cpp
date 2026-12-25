#include "ui/process_panel.hpp"

#include "ui/style.hpp"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace mb {

namespace {

// The WSL provider merges processes of one exe into a row called "chrome.exe (12x)".
bool is_merged_row(const std::string& name) {
    const size_t open = name.rfind(" (");
    return open != std::string::npos && name.size() > open + 4 && name.compare(name.size() - 2, 2, "x)") == 0 &&
           name.find_first_not_of("0123456789", open + 2) == name.size() - 2;
}

std::string plain_name(const std::string& name) {
    return is_merged_row(name) ? name.substr(0, name.rfind(" (")) : name;
}

// One cell of the reading grid
void metric(const char* label, const char* fmt, const Metric& m, bool sampled, const char* tooltip = nullptr) {
    ImGui::TableNextColumn();
    char text[48];
    if (m.valid) std::snprintf(text, sizeof(text), fmt, m.value);
    else std::snprintf(text, sizeof(text), "%s", sampled ? "yok" : "...");
    if (!m.valid) tooltip = sampled ? "Bu değer okunamadı. Tahmini değer gösterilmez." : "Ölçülüyor";
    ui::stat(label, text, m.valid, tooltip);
}

} // namespace

void ProcessPanel::select_row(const ProcessMemInfo& row) {
    const bool merged = is_merged_row(row.name);
    const std::string name = plain_name(row.name);
    if (row.pid == target_.pid && name == target_.name) {
        target_.group = target_.group || merged;
        return;
    }
    target_ = {name, row.pid, merged};
}

int ProcessPanel::find_row(const RamState& ram) const {
    if (target_.empty()) return -1;
    for (size_t i = 0; i < ram.processes.size(); ++i) {
        if (target_.pid != 0 && ram.processes[i].pid == target_.pid) return static_cast<int>(i);
    }
    // The first PID of a merged row can exit while the exe itself keeps running
    const std::string base = normalize_exe_base(target_.name);
    for (size_t i = 0; i < ram.processes.size(); ++i) {
        const std::string& name = ram.processes[i].name;
        if ((target_.group || is_merged_row(name)) && normalize_exe_base(name) == base) return static_cast<int>(i);
    }
    return -1;
}

void ProcessPanel::restore_selection(const SystemSnapshot& snap, MotherboardScene& scene) {
    const int row = find_row(snap.ram);
    if (row >= 0 && is_merged_row(snap.ram.processes[static_cast<size_t>(row)].name)) target_.group = true;
    if (row != scene.highlighted_process()) scene.set_highlighted_process(row);
    applied_index_ = row;
}

void ProcessPanel::capture_selection(const SystemSnapshot& snap, const MotherboardScene& scene) {
    const ProcessLifecycleState& lc = scene.lifecycle();
    if (lc.active) {
        pinned_ = !lc.auto_started;
        // The trace decides. Its own row lookup falls back to another process of the same
        // name when the PID is gone; the measurement must not follow it there.
        const std::string name = plain_name(lc.process_name);
        if (name != target_.name || lc.pid != target_.pid) {
            // A browser draws in a separate process of the same exe, and the PID that was just
            // opened is often a short-lived helper, so its GPU work only shows in the total.
            const bool group = lc.profile == AppWorkloadProfile::MultiProcBrowser ||
                               (target_.group && name == target_.name);
            target_ = {name, lc.pid, group};
        }
        if (lc.pid == 0 || is_merged_row(lc.process_name)) target_.group = true;
        applied_index_ = scene.highlighted_process();
        return;
    }
    const int row = scene.highlighted_process();
    if (row == applied_index_) return;
    applied_index_ = row;
    pinned_ = row >= 0;
    if (row >= 0 && static_cast<size_t>(row) < snap.ram.processes.size()) {
        select_row(snap.ram.processes[static_cast<size_t>(row)]);
    } else {
        target_ = {};
    }
}

void ProcessPanel::pick(int row, MotherboardScene& scene) {
    // A running trace pins the selection to its own exe
    if (scene.lifecycle().active) scene.stop_process_lifecycle();
    scene.set_highlighted_process(row);
    pinned_ = row >= 0; // Also when the row is the one an automatic trace had already picked
}

void ProcessPanel::draw_picker(const SystemSnapshot& snap, MotherboardScene& scene) {
    char preview[160];
    if (target_.empty()) std::snprintf(preview, sizeof(preview), "Bir exe seç");
    else if (target_.group) std::snprintf(preview, sizeof(preview), "%s", target_.name.c_str());
    else std::snprintf(preview, sizeof(preview), "%s, PID %u", target_.name.c_str(), target_.pid);

    ImGui::SetNextItemWidth(target_.empty() ? -1.0f : -68.0f);
    if (ImGui::BeginCombo("##ExePicker", preview, ImGuiComboFlags_HeightLarge)) {
        if (ImGui::IsWindowAppearing()) {
            filter_[0] = '\0';
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##ExeFilter", "Ada göre ara", filter_, sizeof(filter_));
        const std::string wanted = normalize_exe_base(filter_);
        for (size_t i = 0; i < snap.ram.processes.size(); ++i) {
            const ProcessMemInfo& p = snap.ram.processes[i];
            if (normalize_exe_base(p.name).find(wanted) == std::string::npos) continue;
            char label[200];
            std::snprintf(label, sizeof(label), "%s, PID %u, %llu MB##%zu", p.name.c_str(), p.pid,
                          static_cast<unsigned long long>(p.rss_mb), i);
            if (ImGui::Selectable(label, scene.highlighted_process() == static_cast<int>(i))) {
                pick(static_cast<int>(i), scene);
            }
        }
        ImGui::EndCombo();
    }
    if (!target_.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Bırak", ImVec2(-1.0f, 0.0f))) {
            pick(-1, scene);
            applied_index_ = -1;
            target_ = {};
        }
    }
}

void ProcessPanel::draw(const SystemSnapshot& snap, MotherboardScene& scene, const ProcessUsage& usage) {
    ui::begin_section("SelectedExe");
    ui::push_strong();
    ImGui::TextUnformatted("İzlenen exe");
    ui::pop();
    if (usage.simulated && !target_.empty()) {
        ImGui::SameLine();
        ImGui::TextColored(ui::color::kEstimated, "simülasyon");
    }
    draw_picker(snap, scene);

    if (target_.empty()) {
        // The overview offers the largest exes directly
        if (scene.selected() == ComponentId::Motherboard) {
            const size_t shown = std::min<size_t>(6, snap.ram.processes.size());
            for (size_t i = 0; i < shown; ++i) {
                const ProcessMemInfo& p = snap.ram.processes[i];
                char size[32];
                std::snprintf(size, sizeof(size), "%llu MB", static_cast<unsigned long long>(p.rss_mb));
                ImGui::PushID(static_cast<int>(i));
                const float start = ImGui::GetCursorPosX();
                const float width = ImGui::GetContentRegionAvail().x;
                if (ImGui::Selectable("##row", false, ImGuiSelectableFlags_AllowOverlap)) pick(static_cast<int>(i), scene);
                ImGui::SameLine(start);
                ImGui::TextUnformatted(p.name.c_str());
                ImGui::SameLine(start + width - ImGui::CalcTextSize(size).x);
                ImGui::TextDisabled("%s", size);
                ImGui::PopID();
            }
        }
        ui::end_section();
        return;
    }

    const bool sampled = usage.sample_seq > 0;
    if (sampled && !usage.alive) {
        ImGui::TextColored(ui::color::kWarning, "Süreç çalışmıyor veya bulunamadı");
    }

    // Rates need two samples
    const bool rates = usage.sample_seq > 1 || (sampled && !usage.alive);
    if (ImGui::BeginTable("SelectedExeMetrics", 3, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX)) {
        metric("CPU", "%%%.1f", usage.cpu_pct, rates, "Tüm işlemci kapasitesine göre yüzde");
        metric("RAM", "%.0f MB", usage.ram_mb, sampled,
               usage.grouped ? "Süreçler arası paylaşılan sayfalar birden fazla sayılabilir" : nullptr);
        metric("GPU", "%%%.1f", usage.gpu_pct, rates, "En yoğun GPU motorunun kullanımı");
        const char* io_hint = usage.io_disk_only
            ? "Diskten gerçekten okunan ve yazılan veri"
            : "Windows süreç bazında yalnızca toplam G/Ç verir: disk, ağ ve aygıt birlikte";
        metric(usage.io_disk_only ? "Disk okuma" : "G/Ç okuma", "%.2f MB/s", usage.read_mb_s, rates, io_hint);
        metric(usage.io_disk_only ? "Disk yazma" : "G/Ç yazma", "%.2f MB/s", usage.write_mb_s, rates, io_hint);
        metric("GPU belleği", "%.0f MB", usage.vram_mb, sampled, "Ayrılmış (dedicated) VRAM");
        ImGui::EndTable();
    }

    const int row = scene.highlighted_process();
    const bool known_row = row >= 0 && static_cast<size_t>(row) < snap.ram.processes.size();
    const bool merged = applied_index_ >= 0 && static_cast<size_t>(applied_index_) < snap.ram.processes.size() &&
                        is_merged_row(snap.ram.processes[static_cast<size_t>(applied_index_)].name);
    if (!merged && target_.pid != 0) ImGui::Checkbox("Aynı adlı tüm süreçleri topla", &target_.group);
    if (sampled && usage.alive && usage.grouped) ImGui::TextDisabled("%d sürecin toplamı", usage.process_count);

    if (known_row && !scene.lifecycle().active) {
        if (ui::primary_button("Anakarttaki yolculuğunu izle", ImVec2(-1.0f, 0.0f))) {
            const ProcessMemInfo& p = snap.ram.processes[static_cast<size_t>(row)];
            scene.start_process_lifecycle(p.name, p.pid, p.rss_mb, true, false, snap);
        }
    }
    if (scene.selected() != ComponentId::MemoryPath &&
        ImGui::Button("RAM'i bekliyor olabilir mi?", ImVec2(-1.0f, 0.0f))) {
        scene.focus_memory_path();
    }
    ui::end_section();
}

} // namespace mb
