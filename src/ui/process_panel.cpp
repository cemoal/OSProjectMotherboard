#include "ui/process_panel.hpp"

#include "core/usage_history.hpp"

#include "core/exe_list.hpp"
#include "ui/style.hpp"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace mb {

namespace {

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
    const std::string name = plain_exe_name(row.name);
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
        other_ = {}; // A journey follows one exe
        // The trace decides. Its own row lookup falls back to another process of the same
        // name when the PID is gone; the measurement must not follow it there.
        const std::string name = plain_exe_name(lc.process_name);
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
        if (target_.pid == other_.pid && target_.name == other_.name) other_ = {};
    } else {
        target_ = other_ = {};
    }
}

void ProcessPanel::pick(int row, MotherboardScene& scene) {
    // A running trace pins the selection to its own exe
    if (scene.lifecycle().active) scene.stop_process_lifecycle();
    scene.set_highlighted_process(row);
    pinned_ = row >= 0; // Also when the row is the one an automatic trace had already picked
}

bool ProcessPanel::choose(const std::string& name, const SystemSnapshot& snap, MotherboardScene& scene) {
    const std::string base = normalize_exe_base(name);
    int count = 0, row = -1;
    for (size_t i = 0; i < snap.ram.processes.size(); ++i) {
        if (normalize_exe_base(snap.ram.processes[i].name) != base) continue;
        if (++count == 1) row = static_cast<int>(i); // The list is sorted: this one uses the most memory
    }
    if (row < 0) return false;
    pick(row, scene);
    target_ = other_ = {};
    select_row(snap.ram.processes[static_cast<size_t>(row)]);
    target_.group = target_.group || count > 1;
    applied_index_ = row;
    return true;
}

void ProcessPanel::draw_picker(const SystemSnapshot& snap, MotherboardScene& scene) {
    char preview[160];
    if (target_.empty()) std::snprintf(preview, sizeof(preview), "Bir exe seç");
    else if (target_.group) std::snprintf(preview, sizeof(preview), "%s", target_.name.c_str());
    else std::snprintf(preview, sizeof(preview), "%s, PID %u", target_.name.c_str(), target_.pid);

    ImGui::SetNextItemWidth(target_.empty() ? -1.0f : -68.0f);
    const int row = process_combo("##ExePicker", preview, snap, scene.highlighted_process(), nullptr);
    if (row >= 0) pick(row, scene);
    if (!target_.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Bırak", ImVec2(-1.0f, 0.0f))) {
            pick(-1, scene);
            applied_index_ = -1;
            target_ = other_ = {};
        }
    }
}

// Searchable list of the running exes; returns the row that was picked, otherwise -1
int ProcessPanel::process_combo(const char* id, const char* preview, const SystemSnapshot& snap, int current, const ProcessTarget* skip) {
    int picked = -1;
    if (ImGui::BeginCombo(id, preview, ImGuiComboFlags_HeightLarge)) {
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
            if (skip && same_exe(*skip, p)) continue;
            char label[200];
            std::snprintf(label, sizeof(label), "%s, PID %u, %llu MB###%u", p.name.c_str(), p.pid,
                          static_cast<unsigned long long>(p.memory_mb()), p.pid); // Same row while size and order change
            if (ImGui::Selectable(label, current == static_cast<int>(i))) picked = static_cast<int>(i);
        }
        ImGui::EndCombo();
    }
    return picked;
}

bool ProcessPanel::compare_with(int row, const SystemSnapshot& snap, MotherboardScene& scene) {
    if (row < 0 || static_cast<size_t>(row) >= snap.ram.processes.size()) return false;
    const ProcessMemInfo& p = snap.ram.processes[static_cast<size_t>(row)];
    if (same_exe(target_, p)) return false;
    if (scene.lifecycle().active) scene.stop_process_lifecycle();
    other_ = {plain_exe_name(p.name), p.pid, is_merged_row(p.name)};
    scene.focus_component(ComponentId::Motherboard); // Both paths are drawn on the whole board
    return true;
}

std::pair<ProcessTarget, ProcessTarget> ProcessPanel::measured() const {
    if (!comparing()) return {target_, {}};
    ProcessTarget a = target_, b = other_;
    // Two copies of one exe can only be told apart by PID. Otherwise all processes of each exe count,
    // because browsers and similar programs do their GPU work in a process of their own.
    a.group = b.group = normalize_exe_base(a.name) != normalize_exe_base(b.name);
    return {a, b};
}

void ProcessPanel::draw_comparison(const SystemSnapshot& snap, MotherboardScene& scene) {
    ImGui::SetNextItemWidth(comparing() ? -68.0f : -1.0f);
    const std::string preview = comparing() ? other_.name : "Başka bir exe ile karşılaştır";
    const int row = process_combo("##OtherPicker", preview.c_str(), snap, -1, &target_);
    if (row >= 0) compare_with(row, snap, scene);
    if (!comparing()) return;
    ImGui::SameLine();
    if (ImGui::Button("Bitir", ImVec2(-1.0f, 0.0f))) {
        other_ = {};
        return;
    }
    if (!comparison_) return; // Picked in this frame

    const ExeComparison& c = *comparison_;
    ImGui::Dummy(ImVec2(0.0f, 2.0f));
    if (ImGui::BeginTable("Comparison", 3, ImGuiTableFlags_NoPadOuterX | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn("part", ImGuiTableColumnFlags_WidthFixed, 62.0f);
        ImGui::TableSetupColumn("a", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("b", ImGuiTableColumnFlags_WidthStretch);
        auto color_of = [](size_t i) {
            const auto& rgb = kExeColors[i];
            return ImVec4(rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f, 1.0f);
        };
        ImGui::TableNextRow();
        for (size_t i = 0; i < 2; ++i) {
            ImGui::TableSetColumnIndex(static_cast<int>(i) + 1);
            const ProcessUsage& u = c.exe(i).usage;
            ui::push_strong();
            ImGui::PushStyleColor(ImGuiCol_Text, color_of(i));
            ImGui::TextWrapped("%s", exe_label(c, i).c_str());
            ImGui::PopStyleColor();
            ui::pop();
            ui::push_small();
            if (c.exe(i).closed()) ImGui::TextColored(ui::color::kWarning, "Kapandı");
            else if (!u.readable) ImGui::TextColored(ui::color::kWarning, "Okunamıyor");
            else if (u.sample_seq == 0) ImGui::TextDisabled("Ölçülüyor");
            else ImGui::TextDisabled("%d süreç", u.process_count);
            ui::pop();
        }
        const bool disk_only = c.exe(0).usage.io_disk_only;
        const std::pair<BoardPart, const char*> rows[] = {{BoardPart::Cpu, "CPU"}, {BoardPart::Ram, "RAM"}, {BoardPart::Gpu, "GPU"},
                                                          {BoardPart::Vram, "VRAM"}, {BoardPart::Io, disk_only ? "Disk" : "G/Ç"}};
        for (const auto& [part, name] : rows) {
            if (!snap.gpu.exists() && (part == BoardPart::Gpu || part == BoardPart::Vram)) continue;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextDisabled("%s", name);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", part == BoardPart::Cpu ? "Tüm işlemci kapasitesine göre yüzde. Çalışan her exe işlemciyi kullanmıştır."
                                      : part == BoardPart::Ram ? "Çalışan her exe RAM kullanır. Yalnızca exe'nin kendine ait sayfalar sayılır."
                                      : part == BoardPart::Gpu ? "En yoğun GPU motorunun kullanımı. Birden fazla GPU varsa hepsine bakılır."
                                      : part == BoardPart::Vram ? "Exe için ayrılmış GPU belleği. İş yapmadan da tutulabilir."
                                      : disk_only ? "Diskten gerçekten okunan ve yazılan veri, toplam"
                                                  : "Okuma ve yazma toplamı: dosya, ağ ve aygıt birlikte. Ne kadarının diske\n"
                                                    "gittiği bilinmez. Belleğe eşlenen dosyalar bu sayıya girmez.");
            }
            for (size_t i = 0; i < 2; ++i) {
                ImGui::TableSetColumnIndex(static_cast<int>(i) + 1);
                const PartVisit& v = c.exe(i).part(part);
                const bool known = v.now.valid;
                ui::push_value();
                ImGui::TextColored(known && v.state != VisitState::NotVisited ? ui::color::kText : ui::color::kDim, "%s", visit_value(part, v).c_str());
                ui::pop();
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 5.0f);
                ui::push_small();
                const ImVec4 tone = v.state == VisitState::Visited ? color_of(i)
                                  : v.state == VisitState::Unreadable || v.state == VisitState::Pending ? ui::color::kUnmeasured : ui::color::kBody;
                ImGui::TextColored(tone, "%s", visit_note(part, v, disk_only).c_str());
                ui::pop();
            }
        }
        ImGui::EndTable();
    }

    const std::string summary = gpu_summary(c);
    if (snap.gpu.exists() && !summary.empty()) ImGui::TextWrapped("%s", summary.c_str());
    if (c.interrupted()) {
        ImGui::TextColored(ui::color::kWarning, "Karşılaştırma durdu");
        ui::hint("İki exe birden ölçülemiyor. Üstteki sonuçlar durmadan önceki ortak süreye aittir.");
    }
    ui::push_small();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 3.0f); // Same line as the text inside the button
    ImGui::TextDisabled("Ortak ölçüm: %s", c.seconds() > 0.0 ? span_text(c.seconds()).c_str() : c.interrupted() ? "yok" : "başlıyor");
    ui::pop();
    ImGui::SameLine();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 3.0f);
    if (ui::text_button("Baştan ölç")) restart_ = true;
}

// Is this row the same thing as the target? Merged rows stand for every process with that name.
bool ProcessPanel::same_exe(const ProcessTarget& t, const ProcessMemInfo& row) {
    if (normalize_exe_base(t.name) != normalize_exe_base(row.name)) return false;
    return t.pid == row.pid || is_merged_row(row.name);
}

void ProcessPanel::follow_recording(const ProcessUsage& recorded) {
    recorded_ = true;
    const ProcessTarget watched{recorded.name, recorded.pid, recorded.grouped};
    if (watched == followed_) return;
    followed_ = watched;
    target_ = watched;
    pinned_ = false;
}

bool ProcessPanel::is_target(const ProcessUsage& usage) const {
    if (normalize_exe_base(usage.name) != normalize_exe_base(target_.name)) return false;
    return usage.grouped || usage.pid == target_.pid;
}

void ProcessPanel::record(const ProcessUsage& usage) {
    if (usage.sample_seq == 0) return;
    if (!samples_.empty() && samples_.back().name == usage.name && samples_.back().sampled_at_sec == usage.sampled_at_sec) return;
    if (!samples_.empty() && !continues(samples_.back(), usage)) samples_.clear();
    constexpr size_t kKept = 180;
    if (samples_.size() >= kKept) samples_.erase(samples_.begin());
    samples_.push_back(usage);
}

void ProcessPanel::draw_curves(const ProcessUsage& usage) {
    if (ui::text_button(curves_open_ ? "Son 2 dakikayı gizle" : "Son 2 dakikayı göster")) curves_open_ = !curves_open_;
    if (!curves_open_) return;
    const std::vector<ProcessUsage>& samples = recorded_ && recorded_samples_ ? *recorded_samples_ : samples_;
    // floor: the scale never gets finer than this, so that noise near zero stays small
    auto curve = [&](const char* title, const char* fmt, float floor, const ImVec4& col, auto read) {
        const UsageCurve c = usage_curve(samples, usage, read);
        char text[96] = "ölçüm yok";
        if (c.measured_sec > 0.0) std::snprintf(text, sizeof(text), fmt, c.average, c.peak);
        ui::area_graph(title, text, c.values.data(), UsageCurve::kSeconds, 0, std::max(floor, c.peak * 1.1f), col, 28.0f);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Son %.0f saniyenin ortalaması ve en yüksek ölçümü. Her ölçüm yaklaşık bir saniyelik\n"
                              "ortalamadır, daha kısa sıçramalar içinde erir. Boşluk, ölçüm olmayan süredir.", c.measured_sec);
        }
    };
    curve("CPU", "ort. %%%.1f, en çok %%%.1f", 2.0f, ui::color::kCpu, [](const ProcessUsage& u) { return u.cpu_pct; });
    curve("RAM", "ort. %.0f MB, en çok %.0f MB", 10.0f, ui::color::kRam, [](const ProcessUsage& u) { return u.ram_mb; });
    curve(usage.io_disk_only ? "Disk" : "G/Ç", "ort. %.2f, en çok %.2f MB/s", 0.5f, ui::color::kSsd, [](const ProcessUsage& u) {
        return Metric{u.read_mb_s.valid && u.write_mb_s.valid, u.read_mb_s.value + u.write_mb_s.value};
    });
}

void ProcessPanel::draw(const SystemSnapshot& snap, MotherboardScene& scene, const ProcessUsage& source) {
    ProcessUsage usage = source;
    const bool unwatched = recorded_ && !target_.empty() && !is_target(source);
    if (unwatched) { // The recording has no sample of this exe: every value stays "yok"
        usage = {};
        usage.sample_seq = 2;
        usage.alive = true;
        usage.simulated = source.simulated;
        usage.io_disk_only = source.io_disk_only;
    }
    section_at_ = journey_at_ = {};
    ui::begin_section("SelectedExe");
    const ImVec2 top = ImGui::GetCursorScreenPos();
    const float right = top.x + ImGui::GetContentRegionAvail().x;
    auto end_section = [&] {
        section_at_ = {top.x, top.y, right, ImGui::GetCursorScreenPos().y};
        ui::end_section();
    };
    ui::push_strong();
    ImGui::TextUnformatted("İzlenen exe");
    ui::pop();
    if (usage.simulated && !target_.empty()) {
        ImGui::SameLine();
        ImGui::TextColored(ui::color::kEstimated, "simülasyon");
    }
    if (recorded_) {
        ImGui::SameLine();
        ImGui::TextColored(ui::color::kWarning, "kayıt");
    }
    draw_picker(snap, scene);
    if (recorded_) {
        if (!target_.empty()) ui::hint("Kayıtta karşılaştırma yok: kayıt aynı anda tek exe'nin ölçümünü tutar. İki exe için canlıya dön.");
    } else if (!target_.empty()) {
        draw_comparison(snap, scene);
        if (comparing()) {
            ui::hint("İş parçacıkları, DLL'ler ve süreç ağacı için karşılaştırmayı bitir.");
            end_section();
            return;
        }
    }
    if (unwatched) ui::hint("Kayıt sırasında bu exe izlenmediği için ona ait ölçüm yok.");

    if (target_.empty()) {
        // The overview offers the largest exes directly
        if (scene.selected() == ComponentId::Motherboard) {
            const size_t shown = std::min<size_t>(6, snap.ram.processes.size());
            for (size_t i = 0; i < shown; ++i) {
                const ProcessMemInfo& p = snap.ram.processes[i];
                char size[32];
                std::snprintf(size, sizeof(size), "%llu MB", static_cast<unsigned long long>(p.memory_mb()));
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
        end_section();
        return;
    }

    const bool sampled = usage.sample_seq > 0;
    if (sampled && !usage.alive) {
        ImGui::TextColored(ui::color::kWarning, "Süreç çalışmıyor veya bulunamadı");
    }

    // Rates need two samples
    const bool rates = usage.sample_seq > 1 || (sampled && !usage.alive);
    if (ImGui::BeginTable("SelectedExeMetrics", 3, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX)) {
        char cpu_hint[256], ram_hint[256], fault_hint[320];
        std::snprintf(cpu_hint, sizeof(cpu_hint), "Tüm işlemci kapasitesine göre yüzde. Karşılığı: sürekli dolu %.2f mantıksal çekirdek.",
                      static_cast<double>(usage.cpu_pct.value) / 100.0 * static_cast<double>(snap.cpu.cores.size()));
        int n = std::snprintf(ram_hint, sizeof(ram_hint), "%s", usage.working_set_mb.valid || !recorded_ ? "Yalnızca bu exe'ye ait, RAM'de duran sayfalar."
                                                               : "Bu eski kayıtta başka programlarla paylaşılan sayfalar da içindedir.");
        if (usage.working_set_mb.valid) {
            std::snprintf(ram_hint + n, sizeof(ram_hint) - static_cast<size_t>(n), "\nBaşka programlarla paylaştığı sayfalarla birlikte %.0f MB%s.",
                          usage.working_set_mb.value, usage.grouped ? " (ortak sayfalar her süreçte yeniden sayılır)" : "");
        }
        n = std::snprintf(fault_hint, sizeof(fault_hint), "RAM'de hazır olmayan ya da ilk kez dokunulan sayfalar. Çoğu diske gitmez.");
        if (usage.hard_faults_per_sec.valid) std::snprintf(fault_hint + n, sizeof(fault_hint) - static_cast<size_t>(n), "\nDiskten okunan: %.1f /s", usage.hard_faults_per_sec.value);
        else std::snprintf(fault_hint + n, sizeof(fault_hint) - static_cast<size_t>(n), "\nKaçının diskten okunduğu bu exe için okunamıyor.");
        metric("CPU", "%%%.1f", usage.cpu_pct, rates, cpu_hint);
        metric("RAM", "%.0f MB", usage.ram_mb, sampled, ram_hint);
        metric("GPU", "%%%.1f", usage.gpu_pct, rates, "En yoğun GPU motorunun kullanımı");
        const char* io_hint = usage.io_disk_only
            ? "Diskten gerçekten okunan ve yazılan veri"
            : "Windows süreç bazında yalnızca toplam G/Ç verir: disk, ağ ve aygıt birlikte";
        metric(usage.io_disk_only ? "Disk okuma" : "G/Ç okuma", "%.2f MB/s", usage.read_mb_s, rates, io_hint);
        metric(usage.io_disk_only ? "Disk yazma" : "G/Ç yazma", "%.2f MB/s", usage.write_mb_s, rates, io_hint);
        metric("GPU belleği", "%.0f MB", usage.vram_mb, sampled, "Ayrılmış (dedicated) VRAM");
        metric("Çekirdek modu", "%%%.1f", usage.kernel_pct, rates, "CPU değerinin işletim sistemi içinde geçen kısmı: sistem çağrıları, sayfa hataları, sürücüler");
        metric("İş parçacığı", "%.0f", usage.threads, sampled, "Açık olan hepsi. Çoğu genelde bir olayı bekler ve işlemci kullanmaz.");
        metric("Sayfa hatası", "%.0f /s", usage.page_faults_per_sec, rates, fault_hint);
        ImGui::EndTable();
    }

    if (sampled && !unwatched) draw_curves(usage);

    const int row = scene.highlighted_process();
    const bool known_row = row >= 0 && static_cast<size_t>(row) < snap.ram.processes.size();
    const bool merged = applied_index_ >= 0 && static_cast<size_t>(applied_index_) < snap.ram.processes.size() &&
                        is_merged_row(snap.ram.processes[static_cast<size_t>(applied_index_)].name);
    if (!recorded_ && !merged && target_.pid != 0) ImGui::Checkbox("Aynı adlı tüm süreçleri topla", &target_.group);
    if (sampled && usage.alive && usage.grouped) ImGui::TextDisabled("%d sürecin toplamı", usage.process_count);

    if (known_row && !scene.lifecycle().active) {
        if (ui::primary_button("Anakarttaki yolculuğunu izle", ImVec2(-1.0f, 0.0f))) {
            const ProcessMemInfo& p = snap.ram.processes[static_cast<size_t>(row)];
            scene.start_process_lifecycle(p.name, p.pid, p.memory_mb(), true, false, snap);
        }
        journey_at_ = {ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y};
    }
    if (scene.selected() != ComponentId::MemoryPath &&
        ImGui::Button("RAM'i bekliyor olabilir mi?", ImVec2(-1.0f, 0.0f))) {
        scene.focus_memory_path();
    }
    end_section();

    detail_panel_.draw(target_, recorded_);
}

} // namespace mb
