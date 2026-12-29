#include "ui/hud.hpp"

#include "core/app_data.hpp"
#include "core/brands.hpp"
#include "core/part_notes.hpp"
#include "core/sockets.hpp"

#include "ui/gpu_panel.hpp"
#include "ui/inside_panel.hpp"
#include "ui/memory_path_panel.hpp"
#include "ui/style.hpp"

#include "imgui.h"
#include "raylib.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace mb {

namespace {

// Transfer limit of a PCIe link such as "PCIe Gen4 x16" in GB/s per direction, 0 when it is not known
float pcie_limit_gb_s(const std::string& link) {
    int gen = 0, lanes = 0;
    if (std::sscanf(link.c_str(), "PCIe Gen%d x%d", &gen, &lanes) != 2 || gen < 1 || gen > 6) return 0.0f;
    constexpr float per_lane[6] = {0.25f, 0.5f, 0.985f, 1.969f, 3.938f, 7.563f};
    return per_lane[gen - 1] * static_cast<float>(lanes);
}

std::string or_unreadable(const std::string& s) { return s.empty() ? "okunamıyor" : s; }

// "DDR5"; empty when no module could be read
std::string ram_type(const RamState& ram) {
    for (const auto& s : ram.slots) {
        if (s.populated && !s.type.empty()) return s.type;
    }
    return "";
}

std::string size_text(uint32_t kb) {
    char buf[32];
    if (kb >= 1024) std::snprintf(buf, sizeof(buf), "%.4g MB", static_cast<float>(kb) / 1024.0f);
    else std::snprintf(buf, sizeof(buf), "%u KB", kb);
    return buf;
}

std::string core_count_text(const CpuState& cpu) {
    const std::string threads = std::to_string(cpu.logical_threads > 0 ? cpu.logical_threads : cpu.cores.size()) + " iş parçacığı";
    return cpu.physical_cores > 0 ? std::to_string(cpu.physical_cores) + " çekirdek, " + threads
                                  : threads + ", çekirdek sayısı okunamıyor";
}

// "4 P çekirdeği, 8 E çekirdeği"; empty for processors with one kind of core
std::string core_mix(const CpuState& cpu) {
    std::string out;
    for (CoreClass kind : {CoreClass::Performance, CoreClass::Efficient, CoreClass::LowPower}) {
        int n = 0;
        for (const auto& c : cpu.cores) n += c.kind == kind && c.smt == 0 ? 1 : 0;
        if (n > 0) out += (out.empty() ? "" : ", ") + std::to_string(n) + " " + core_class_name(kind);
    }
    return out;
}


constexpr float kRailW = 208.0f;
constexpr float kPanelW = 372.0f;
constexpr float kStatusH = 32.0f;
constexpr float kEventsH = 168.0f;
constexpr float kPlayerH = 146.0f;

constexpr ImGuiWindowFlags kFixedWindow = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                          ImGuiWindowFlags_NoFocusOnAppearing; // A notice that appears must not close an open list

// Formats a sensor value, or "okunamıyor" when the backend cannot read it
std::string value_or_na(bool available, const char* fmt, double value) {
    if (!available) return "okunamıyor";
    char buf[32];
    std::snprintf(buf, sizeof(buf), fmt, value);
    return buf;
}

void draw_info_card(const char* id, const char* title, const char* body) {
    ui::begin_section(id);
    ui::heading("%s", title);
    ImGui::PushStyleColor(ImGuiCol_Text, ui::color::kBody);
    ImGui::TextWrapped("%s", body);
    ImGui::PopStyleColor();
    ui::end_section();
}

ImVec4 source_color(ValueSource source) {
    switch (source) {
        case ValueSource::Measured:  return ui::color::kMeasured;
        case ValueSource::Simulated:
        case ValueSource::Estimated: return ui::color::kEstimated;
        default:                     return ui::color::kUnmeasured;
    }
}

// Some parts look and are called different in a laptop
const char* part_name(ComponentId id, const SystemSnapshot& snap) {
    if (snap.form == BoardForm::Laptop && id == ComponentId::VrmHeatsink) return "VRM güç katı";
    if (snap.form == BoardForm::Laptop && id == ComponentId::RearIo) return "Yan bağlantılar";
    return component_name(id);
}

// Slot, GPU or drive a note is about: the chosen one
int chosen_index(ComponentId id, const SystemSnapshot& snap, const MotherboardScene& scene) {
    if (id == ComponentId::Ram) return scene.active_ram_slot(snap.ram);
    if (id == ComponentId::Gpu) return snap.gpu_index;
    if (id == ComponentId::Ssd) return scene.selected_ssd_index();
    return -1;
}

// Same two lines for every part: who made it, or why that cannot be told
void draw_maker(const SystemSnapshot& snap, const MotherboardScene& scene) {
    const PartNote n = part_note(snap, scene.selected(), chosen_index(scene.selected(), snap, scene));
    if (!n.purpose) return;
    ui::begin_section("PartMaker");
    ui::kv_row("Görevi", "%s", n.purpose);
    ui::kv_row("Markası", "%s", n.maker.c_str());
    ui::end_section();
}

void draw_small_part(ComponentId id) {
    ui::begin_section("SmallPartCard");
    ui::kv_row("Çizim", "sembolik: yeri ve sayısı senin kartından okunmaz");
    ui::end_section();
    switch (id) {
        case ComponentId::ChipCapacitor:
            draw_info_card("CapEdu", "Seramik kondansatör ne yapar?",
                "Karttaki en kalabalık parçadır, açık kahverengi ve iki ucu gümüş renklidir. Yonga bir anda çok akım isterse "
                "gerilim düşmesin diye hemen yanında küçük bir elektrik deposu gibi durur. Sinyaldeki paraziti de süzer.");
            break;
        case ComponentId::ChipResistor:
            draw_info_card("ResEdu", "Direnç ne yapar?",
                "Siyah gövdeli, iki ucu gümüş renkli parçadır. İçinden geçen akımı sınırlar. Bir hattı, kimse kullanmazken belli "
                "bir gerilimde tutmak için de kullanılır.");
            break;
        case ComponentId::SmallChip:
            draw_info_card("ChipEdu", "Bu küçük yongalar ne iş yapar?",
                "Gerçek kartlarda bunların her birinin ayrı bir görevi vardır: gerilim düzenleyici, saat üreteci, fan ve sıcaklık "
                "denetimi, USB hattı anahtarı gibi. Hangisinin nerede olduğu bilgisayardan okunamaz, bu yüzden burada tek tek adları yazmaz.");
            break;
        case ComponentId::PowerCoil:
            draw_info_card("CoilEdu", "Bobin ne yapar?",
                "İçinde sarılmış bakır tel vardır. RAM, yonga seti veya ses gibi bölümlere giden küçük güç devrelerinde akımın "
                "ani değişmesini engeller. İşlemcinin yanındaki büyük bobinler aynı işi çok daha yüksek akımla yapar.");
            break;
        case ComponentId::CanCapacitor:
            draw_info_card("CanEdu", "Silindir kondansatör ne yapar?",
                "Metal kutu biçimindeki bu parça, seramik olanlardan çok daha fazla elektrik depolar. Üstündeki koyu çizgi eksi ucu "
                "gösterir. Güç kaynağından gelen gerilimdeki yavaş dalgalanmaları düzeltir.");
            break;
        case ComponentId::FanHeader:
            draw_info_card("FanHeaderEdu", "Fan konnektörü nasıl çalışır?",
                "Dört pini vardır: toprak, 12 V, hız bilgisi ve hız komutu. Fan kaç tur attığını üçüncü pinden bildirir, kart da "
                "dördüncü pinden hızlanmasını ya da yavaşlamasını ister.");
            break;
        default:
            draw_info_card("PinHeaderEdu", "Bu pinlere ne takılır?",
                "Kasadan gelen kablolar buraya takılır: açma tuşu, ışıklar, ön USB ve ön ses girişi. Her birinin pin dizilişi "
                "farklıdır, kartın üstündeki yazı hangisi olduğunu söyler.");
            break;
    }
}

// The view one level up, None for the overview
ComponentId parent_of(ComponentId id) {
    switch (id) {
        case ComponentId::Motherboard:
        case ComponentId::None:              return ComponentId::None;
        case ComponentId::CpuCore:
        case ComponentId::CpuL3Cache:
        case ComponentId::CpuImc:
        case ComponentId::MemoryPath:
        case ComponentId::CpuPcieRoot:       return ComponentId::Cpu;
        case ComponentId::GpuSm:             return ComponentId::Gpu;
        case ComponentId::AluInternals:
        case ComponentId::RegisterInternals:
        case ComponentId::MmuInternals:      return ComponentId::CpuCore;
        case ComponentId::FullAdderGates:    return ComponentId::AluInternals;
        case ComponentId::FlipFlopGates:     return ComponentId::RegisterInternals;
        case ComponentId::VrmChokes:
        case ComponentId::VrmCapacitors:     return ComponentId::VrmHeatsink;
        default:                             return is_inside_view(id) ? inside_parent(id) : ComponentId::Motherboard;
    }
}

void open_view(ComponentId id, MotherboardScene& scene) {
    switch (id) {
        case ComponentId::CpuCore:           scene.focus_cpu_core(std::max(0, scene.selected_cpu_core())); break;
        case ComponentId::AluInternals:      scene.focus_alu_internals(); break;
        case ComponentId::RegisterInternals: scene.focus_register_internals(); break;
        default:                             scene.focus_component(id); break;
    }
}

// True when the open view is this component or something inside it
bool is_inside(ComponentId view, ComponentId component) {
    if (component == ComponentId::Motherboard) return view == component;
    for (; view != ComponentId::None; view = parent_of(view)) {
        if (view == component) return true;
    }
    return false;
}

// Row of a value that needs live readings: says so when there are none
template <class... Args> void live_row(const char* missing, const char* label, const char* fmt, Args... args) {
    if (missing) ui::kv_row(label, "%s", missing);
    else ui::kv_row(label, fmt, args...);
}

} // namespace

void Hud::setup_theme_and_fonts() {
    ui::setup();
}

void Hud::record_sample(const SystemSnapshot& snap) {
    History& h = live_hist_;
    const size_t i = static_cast<size_t>(h.offset);
    const bool live = !missing_text(snap);
    h.cpu[i] = live ? snap.cpu.total_usage_pct : -1.0f;
    h.ram[i] = !missing_ram_text(snap)
        ? (100.0f * static_cast<float>(snap.ram.used_mb) / static_cast<float>(snap.ram.total_mb))
        : -1.0f;
    h.gpu[i] = snap.gpu.has_usage ? snap.gpu.usage_pct : -1.0f;
    h.ssd[i] = live ? snap.ssd.read_mb_s + snap.ssd.write_mb_s : -1.0f;
    h.offset = (h.offset + 1) % kHistoryLen;
}

void Hud::load_history(const RecordingPlayer& player) {
    constexpr double kStep = 0.25; // Same span as the live curves
    replay_hist_.offset = 0;
    for (size_t i = 0; i < kHistoryLen; ++i) {
        const auto h = player.history(player.time() - kStep * static_cast<double>(kHistoryLen - 1 - i));
        replay_hist_.cpu[i] = h.cpu;
        replay_hist_.ram[i] = h.ram;
        replay_hist_.gpu[i] = h.gpu;
        replay_hist_.ssd[i] = h.disk;
    }
}

Rectangle Hud::free_area(const MotherboardScene& scene, bool replaying) const {
    const float w = static_cast<float>(GetScreenWidth());
    const float h = static_cast<float>(GetScreenHeight());
    if (start_open_) {
        const float column = StartScreen::width(w);
        return {column, 0.0f, w - column, h};
    }
    float bottom = events_open_ ? kEventsH : kStatusH;
    if (scene.lifecycle().active) bottom += kPlayerH;
    if (replaying) bottom += kReplayBarH;
    const float top = replaying ? kReplayNoticeH : 0.0f;
    return {kRailW, top, std::max(120.0f, w - kRailW - (sidebar_open_ ? kPanelW : 0.0f)), std::max(120.0f, h - bottom - top)};
}

void Hud::open_start_screen(bool tour_after, bool at_once) {
    if (at_once) slide_ = 0.0f;
    tour_.stop();
    if (ui::popup_open()) ui::close_popups();
    start_open_ = true;
    tour_after_ = tour_after;
    start_.open();
}

void Hud::start_tour(int step) {
    start_open_ = false;
    tour_after_ = false;
    tour_.start(step);
}

void Hud::advance(float dt) {
    constexpr float kSlideSec = 0.32f;
    const float step = std::min(dt, 0.05f) / kSlideSec;
    slide_ = std::clamp(slide_ + (start_open_ ? -step : step), 0.0f, 1.0f);
}

float Hud::hud_in() const { return smooth_step(slide_); }

void Hud::draw_guide(const SystemSnapshot& snap, MotherboardScene& scene, ProcessPanel& process_panel) {
    if (slide_ < 1.0f) {
        const float width = StartScreen::width(ImGui::GetIO().DisplaySize.x);
        const StartScreen::Action action = start_.draw(snap, process_panel.target().name, width * hud_in(), !start_open_);
        bool leave = action == StartScreen::Action::Leave || action == StartScreen::Action::Tour;
        if (action == StartScreen::Action::Pick) {
            leave = process_panel.choose(start_.picked(), snap, scene);
            if (leave) scene.focus_component(ComponentId::Motherboard);
            else start_.report_closed(start_.picked());
        }
        if (leave) {
            start_open_ = false;
            if (tour_after_ || action == StartScreen::Action::Tour) {
                scene.focus_component(ComponentId::Motherboard); // The first note is about the whole board
                start_tour(0);
                mark_tour_seen();
            }
        }
        return; // The tour waits until everything it points at is in place
    }
    if (!tour_.active()) return;
    if (scene.lifecycle().active && !scene.lifecycle().auto_started) { // The user is already on the way
        tour_.stop();
        return;
    }
    const Rectangle view = free_area(scene, false);
    Tour::Places places{{view.x, view.y, view.x + view.width, view.y + view.height}, {}, {}};
    if (sidebar_open_) {
        places.exe = process_panel.section_at();
        places.journey = process_panel.journey_at();
    }
    const int before = tour_.step();
    tour_.draw(places, process_panel.target().name, snap.backend_name.rfind("Simülasyon", 0) == 0);
    if (tour_.step() != before && tour_.needs_panel()) sidebar_open_ = true;
}

void Hud::render(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& provider,
                 ProcessPanel& process_panel, const ProcessUsage& usage, ReplayUi& replay) {
    const ImGuiIO& io = ImGui::GetIO();
    if (ui::popup_open() && IsKeyPressed(KEY_ESCAPE)) ui::close_popups(); // Lists close with Esc as well
    if (!start_open_ && !io.WantTextInput && IsKeyPressed(KEY_TAB)) sidebar_open_ = !sidebar_open_;

    hist_ = replay.player ? &replay_hist_ : &live_hist_;
    handle_replay_keys(replay);
    const Rectangle view = free_area(scene, replay.player != nullptr);
    if (replay.player) draw_replay_notice(replay, view.x, 0.0f, view.width, view.y + view.height);

    if (slide_ <= 0.0f) {
        draw_guide(snap, scene, process_panel);
        return;
    }
    draw_rail(snap, scene, provider, process_panel, replay.player != nullptr);
    if (sidebar_open_) draw_panel(snap, scene, provider, process_panel, usage);
    if (slide_ >= 1.0f) draw_canvas_notices(snap, scene, view.y, replay.player != nullptr);
    if (scene.lifecycle().active) draw_player(snap, scene, replay);
    if (replay.player) {
        draw_replay_bar(replay, view.x, ImGui::GetIO().DisplaySize.y - (events_open_ ? kEventsH : kStatusH) - kReplayBarH, view.width);
    }
    draw_status(snap, scene, replay);
    draw_hover_tooltips(snap, scene, usage);
    if (replay.player) tour_.stop(); // A recording has its own notes on screen
    else draw_guide(snap, scene, process_panel);
}

// Left rail: navigation and live readings in one place
void Hud::draw_rail(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& provider, const ProcessPanel& process_panel, bool replaying) {
    const float h = ImGui::GetIO().DisplaySize.y;
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(kRailW, h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 16.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 3.0f));
    ImGui::Begin("##Rail", nullptr, kFixedWindow);

    auto item = [&](ComponentId id, const char* name, const char* value, const ImVec4& col, const float* hist, float max_val,
                    const char* note = nullptr) {
        const float width = ImGui::GetContentRegionAvail().x;
        const float note_h = note ? 16.0f : 0.0f;
        const float height = (hist ? 66.0f : 34.0f) + note_h;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::PushID(name);
        if (ImGui::InvisibleButton("item", ImVec2(width, height))) scene.focus_component(id);
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const bool active = is_inside(scene.selected(), id);
        if (active || hovered) {
            dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height),
                              ImGui::GetColorU32(active ? ui::color::kHover : ui::color::kRaised), 5.0f);
        }
        ui::push_strong();
        dl->AddText(ImVec2(p.x + 10.0f, p.y + 7.0f), ImGui::GetColorU32(active ? ui::color::kText : ui::color::kBody), name);
        ui::pop();
        const bool big = hist && value != missing_text(snap) && value != missing_ram_text(snap); // Words are too wide for the large type
        if (big) ui::push_value(); else ui::push_small();
        const ImVec2 size = ImGui::CalcTextSize(value);
        dl->AddText(ImVec2(p.x + width - 10.0f - size.x, p.y + (big ? 6.0f : 8.0f)),
                    ImGui::GetColorU32(big ? ui::color::kText : ui::color::kDim), value);
        ui::pop();
        if (note) {
            ui::push_small();
            dl->AddText(ImVec2(p.x + width - 10.0f - ImGui::CalcTextSize(note).x, p.y + 30.0f), ImGui::GetColorU32(ui::color::kDim), note);
            ui::pop();
        }
        if (hist) {
            ui::sparkline(ImVec2(p.x + 10.0f, p.y + 32.0f + note_h), ImVec2(p.x + width - 10.0f, p.y + height - 8.0f),
                          hist, kHistoryLen, hist_->offset, max_val, col);
        }
    };

    char v[64];
    const char* missing = missing_text(snap);
    const char* no_ram = missing_ram_text(snap);
    { // What the whole app is about comes first
        const std::string& watched = process_panel.target().name;
        const float width = ImGui::GetContentRegionAvail().x;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::BeginDisabled(replaying);
        if (ImGui::InvisibleButton("##WatchedExe", ImVec2(width, 50.0f))) open_start_screen(false);
        const bool hovered = ImGui::IsItemHovered();
        ImGui::EndDisabled();
        if (hovered) ImGui::SetTooltip("%s", watched.empty() ? "Çalışan exe'lerin listesini aç" : "Başka bir exe seç");
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + width, p.y + 50.0f), ImGui::GetColorU32(hovered ? ui::color::kHover : ui::color::kRaised), 5.0f);
        dl->PushClipRect(p, ImVec2(p.x + width - 8.0f, p.y + 50.0f), true);
        ui::push_small();
        dl->AddText(ImVec2(p.x + 10.0f, p.y + 6.0f), ImGui::GetColorU32(ui::color::kDim), "İzlenen exe");
        ui::pop();
        ui::push_strong();
        dl->AddText(ImVec2(p.x + 10.0f, p.y + 23.0f), ImGui::GetColorU32(ui::color::kText), watched.empty() ? "Bir exe seç" : watched.c_str());
        ui::pop();
        dl->PopClipRect();
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
    }
    item(ComponentId::Motherboard, "Anakart", "", ui::color::kBoard, nullptr, 0.0f);
    ImGui::Dummy(ImVec2(0.0f, 4.0f));
    std::snprintf(v, sizeof(v), "%%%.0f", snap.cpu.total_usage_pct);
    item(ComponentId::Cpu, "CPU", missing ? missing : v, ui::color::kCpu, hist_->cpu.data(), 100.0f);
    std::snprintf(v, sizeof(v), "%.1f GB", snap.ram.used_mb / 1024.0f);
    item(ComponentId::Ram, "RAM", no_ram ? no_ram : v, ui::color::kRam, hist_->ram.data(), 100.0f);
    if (snap.gpu.has_usage) std::snprintf(v, sizeof(v), "%s%%%.0f", snap.gpu.simulated ? "~" : "", snap.gpu.usage_pct);
    else std::snprintf(v, sizeof(v), "%s", snap.gpu.exists() ? "okunamıyor" : "yok");
    item(ComponentId::Gpu, "GPU", v, ui::color::kGpu, hist_->gpu.data(), 100.0f);
    // The disk curve follows its own peak: idle traffic stays readable next to a 5 GB/s burst
    const float ssd_peak = std::max(20.0f, *std::max_element(hist_->ssd.begin(), hist_->ssd.end()));
    std::snprintf(v, sizeof(v), "%.0f MB/s", snap.ssd.read_mb_s + snap.ssd.write_mb_s);
    char active[32];
    std::snprintf(active, sizeof(active), "%%%.0f etkin", snap.ssd.active_pct);
    item(ComponentId::Ssd, "Disk", missing ? missing : v, ui::color::kSsd, hist_->ssd.data(), ssd_peak, missing ? "" : active);
    ImGui::Dummy(ImVec2(0.0f, 4.0f));
    std::snprintf(v, sizeof(v), "%.0f °C%s", snap.chipset.vrm_temp_c, snap.chipset.board_simulated ? " tahmini" : "");
    item(ComponentId::VrmHeatsink, "VRM", missing ? missing : v, ui::color::kBoard, nullptr, 0.0f);
    std::snprintf(v, sizeof(v), "%.0f °C%s", snap.chipset.pch_temp_c, snap.chipset.board_simulated ? " tahmini" : "");
    item(ComponentId::Chipset, "Yonga seti", missing ? missing : v, ui::color::kBoard, nullptr, 0.0f);

    constexpr float kFooterH = 132.0f;
    if (h - kFooterH > ImGui::GetCursorPosY() + 12.0f) {
        ImGui::SetCursorPosY(h - kFooterH);
        const char* keys[4][2] = {{"Sol tık", "incele"}, {"Sağ tuş", "döndür"}, {"Orta tuş", "kaydır"}, {"Tekerlek", "yakınlaş"}};
        ui::push_small();
        for (const auto& key : keys) {
            ImGui::SetCursorPosX(20.0f);
            ImGui::TextColored(ui::color::kBody, "%s", key[0]);
            ImGui::SameLine(88.0f);
            ImGui::TextDisabled("%s", key[1]);
        }
        ui::pop();
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        ImGui::SetCursorPosX(14.0f);
        ImGui::BeginDisabled(replaying);
        if (ui::text_button("Örnek yük animasyonu")) provider.trigger_demo_spike(scene.selected());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Seçili parçada birkaç saniyelik yapay etkinlik gösterir. Ölçüm değildir.");
        ImGui::EndDisabled();
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void Hud::draw_panel(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& provider, ProcessPanel& process_panel,
                     const ProcessUsage& usage) {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const char* missing = missing_text(snap);
    ImGui::SetNextWindowPos(ImVec2(display.x - kPanelW * hud_in(), 0.0f));
    ImGui::SetNextWindowSize(ImVec2(kPanelW, display.y));
    ImGui::Begin("##Inspector", nullptr, kFixedWindow);

    const ComponentId parent = parent_of(scene.selected());
    if (parent != ComponentId::None) {
        char back[96];
        std::snprintf(back, sizeof(back), "← %s", part_name(parent, snap));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() - 6.0f);
        if (ui::text_button(back)) open_view(parent, scene);
    }
    const ImVec2 title_pos = ImGui::GetCursorPos();
    ui::push_title();
    ImGui::TextUnformatted(part_name(scene.selected(), snap));
    ui::pop();
    const ImVec2 after_title = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(kPanelW - 60.0f, title_pos.y + 1.0f));
    if (ui::text_button("Gizle")) sidebar_open_ = false;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Paneli gizle (Tab ile geri gelir)");
    ImGui::SetCursorPos(after_title);

    process_panel.draw(snap, scene, usage);
    if (scene.selected() != ComponentId::Motherboard) draw_maker(snap, scene);

    // A carry-in set by hand gives sums no real adder would give, so it is said wherever they are shown
    auto forced_carry_note = [&] {
        auto& sim = scene.logic_sim_mut();
        if (sim.cin_forced == 0) return;
        for (int k = 0; k < 4; ++k) {
            if (sim.carry_in_forced(k)) {
                ImGui::TextColored(ui::color::kUnmeasured, "FA%d: Cin elle %d, zincirden gelen %d", k, sim.carry_in(k) ? 1 : 0, sim.chain_carry_in(k) ? 1 : 0);
            }
        }
        if (ImGui::Button("Gerçek eldeye dön")) {
            sim.release_carry_in();
            scene.evaluate_digital_logic();
        }
    };

    switch (scene.selected()) {
        case ComponentId::AluInternals: {
            auto& sim = scene.logic_sim_mut();

            ui::begin_section("AluCtrlCard");
            ImGui::Checkbox("Saati elle ilerlet", &sim.manual_mode);
            ImGui::SameLine();
            if (ImGui::Button("Bir çevrim ilerlet")) {
                scene.step_logic_clock();
            }

            // Operation selector
            const AluOp ops[6] = {AluOp::Add, AluOp::Sub, AluOp::And, AluOp::Or, AluOp::Xor, AluOp::Shl};
            const char* op_short[6] = {"ADD", "SUB", "AND", "OR", "XOR", "SHL"};
            for (int i = 0; i < 6; ++i) {
                bool sel = (sim.op == ops[i]);
                if (ui::toggle_button(op_short[i], sel)) {
                    sim.op = ops[i];
                    sim.manual_mode = true;
                    scene.evaluate_digital_logic();
                }
                if (i < 5) ImGui::SameLine(0.0f, 5.0f);
            }
            ImGui::Spacing();

            // Interactive 4-bit toggles for Input A & B
            auto bit_row = [&](const char* lbl, uint8_t& val, const char* id_pfx) {
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%s = %u", lbl, val & 0x0Fu);
                ImGui::SameLine(142.0f);
                for (int b = 3; b >= 0; --b) {
                    bool on = ((val >> b) & 1u) != 0;
                    char bt[24];
                    std::snprintf(bt, sizeof(bt), "%d##%s%d", on ? 1 : 0, id_pfx, b);
                    if (ui::toggle_button(bt, on, ImVec2(34.0f, 0.0f))) {
                        val ^= static_cast<uint8_t>(1u << b);
                        sim.manual_mode = true;
                        scene.evaluate_digital_logic();
                    }
                    if (b > 0) ImGui::SameLine(0.0f, 5.0f);
                }
            };
            bit_row("Giriş A", sim.input_a, "A");
            bit_row("Giriş B", sim.input_b, "B");

            ui::kv_row("İşlem", "%s", alu_op_name(sim.op));
            ui::kv_row("Sonuç", "%d%d%d%d  (dec %u, 0x%X)",
                   (sim.result >> 3) & 1, (sim.result >> 2) & 1, (sim.result >> 1) & 1, sim.result & 1,
                   sim.result, sim.result);
            ui::kv_row("Bayraklar", "ZF=%d  CF=%d  SF=%d  OF=%d",
                   sim.flag_zero ? 1 : 0, sim.flag_carry ? 1 : 0,
                   sim.flag_sign ? 1 : 0, sim.flag_overflow ? 1 : 0);
            ui::kv_row("Saat çevrimi", "#%llu (%s)", static_cast<unsigned long long>(sim.cycle_count),
                   sim.clk_high ? "yüksek" : "düşük");
            forced_carry_note();
            ui::end_section();

            ui::begin_section("AluDrillCard");
            ui::heading("Full Adder kapılarına in");
            ui::hint("3D'de FA0..FA3'e tıkla ya da buradan bir bit seç.");
            ImGui::Spacing();
            for (int k = 0; k < 4; ++k) {
                char bl[24];
                std::snprintf(bl, sizeof(bl), "FA%d (Bit %d)", k, k);
                if (ImGui::Button(bl)) scene.focus_full_adder(k);
                if (k < 3) ImGui::SameLine(0.0f, 6.0f);
            }
            ui::end_section();

            draw_info_card("AluIntEdu", "ALU İçi Nasıl Çalışır?",
                "Giriş A ve B bitleri aynı anda Full Adder zincirine, Logic birimine (AND/OR/XOR) "
                "ve Barrel Shifter'a girer. Control Unit'ten gelen işlem seçimine göre MUX sadece "
                "istenen sonucu çıkışa aktarır ve Flags (ZF/CF/SF/OF) bayraklarını günceller.");
            break;
        }
        case ComponentId::MmuInternals: {
            auto& m = scene.mmu_sim_mut();

            // 1. Target .exe Process Selector + Scenario Triggers
            ui::begin_section("MmuCtrlCard");
            ImGui::Checkbox("Senaryoyu elle seç", &m.manual_mode);
            ImGui::SameLine();
            ImGui::TextDisabled("Sayfa hatası %llu/s", static_cast<unsigned long long>(snap.ram.page_faults_per_sec));

            if (!snap.ram.processes.empty()) {
                const char* preview = m.process_name.c_str();
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::BeginCombo("##MmuProc", preview)) {
                    for (size_t i = 0; i < snap.ram.processes.size(); ++i) {
                        bool sel = (m.process_index == static_cast<int>(i));
                        const auto& mp = snap.ram.processes[i];
                        const std::string label = mp.name + " (PID " + std::to_string(mp.pid) + ")";
                        if (ImGui::Selectable(label.c_str(), sel)) {
                            scene.select_mmu_process(static_cast<int>(i), snap);
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            ImGui::Spacing();

            auto sc_btn = [&](const char* lbl, MmuScenario sc) {
                if (ui::toggle_button(lbl, m.scenario == sc)) {
                    m.manual_mode = true;
                    scene.trigger_mmu_scenario(sc, snap);
                }
            };
            sc_btn("TLB hit (~1 çevrim)",   MmuScenario::TlbHit);
            ImGui::SameLine(0.0f, 5.0f);
            sc_btn("TLB miss (~40 çevrim)", MmuScenario::TlbMiss);
            sc_btn("Page fault, SSD (~100.000 çevrim)", MmuScenario::PageFault);
            ImGui::Spacing();
            if (ImGui::SmallButton("Bu exe'yi 3D RAM'de göster")) {
                scene.set_highlighted_process(m.process_index);
                scene.focus_component(ComponentId::Ram);
            }
            ui::end_section();

            // 2. Live 48-Bit Virtual → Physical Address Breakdown
            ui::begin_section("MmuAddrCard");
            ui::heading("48 bit adres çevirisi");
            ImGui::TextColored(ui::color::kUnmeasured, "Sembolik: adresler ve sayaçlar üretilmiştir");
            ui::kv_row("Süreç", "%s (PID %u)", m.process_name.c_str(), m.pid);
            ui::kv_row("CR3 tabanı", "0x%012llX", static_cast<unsigned long long>(m.cr3_phys));
            ui::kv_row("Sanal adres", "0x%012llX", static_cast<unsigned long long>(m.virtual_addr));
            ui::kv_row("Tablo yolu", "PML4[%u] PDPT[%u] PD[%u] PT[%u]",
                   m.pml4_idx, m.pdpt_idx, m.pd_idx, m.pt_idx);
            ui::kv_row("Ofset (12 bit)", "0x%03X (4 KB sayfa)", m.page_offset);
            ui::kv_row("PTE Present", "%s", m.page_present ? "P=1, sayfa RAM'de" : "P=0, sayfa RAM'de değil");
            ui::kv_row("Fiziksel adres", "0x%012llX (blok #%d)",
                   static_cast<unsigned long long>(m.phys_addr), m.ram_block_idx);
            ui::kv_row("Sayaçlar", "%llu hit, %llu miss, %llu fault",
                   static_cast<unsigned long long>(m.tlb_hits),
                   static_cast<unsigned long long>(m.tlb_misses),
                   static_cast<unsigned long long>(m.page_faults));
            ui::end_section();

            // 3. Per-Node Educational Card when clicking any 3D block (0..7)
            const char* node_title = "Sanal Bellek & Page Table Nasıl Çalışır?";
            const char* node_body =
                "Her .exe kendi 48-bit sanal adres uzayında çalışır. MMU önce TLB önbelleğine bakar: "
                "TLB Hit olursa (~1 döngü) doğrudan fiziksel RAM adresine gidilir. TLB Miss olursa "
                "donanım 4 seviyeli Page Table Walk (PML4 → PDPT → PD → PT) yapar. PTE'de Present biti "
                "P=0 ise Page Fault oluşur ve OS Kernel eksik 4 KB sayfayı diskten RAM'e yükler.";
            switch (m.selected_node) {
                case 0:
                    node_title = "VA (48-Bit Canonical Virtual Address)";
                    node_body = "x86-64'te 48-bit sanal adres 5 parçaya bölünür: 9 bit PML4 + 9 bit PDPT + 9 bit PD + 9 bit PT + 12 bit Sayfa İçi Offset (4096 byte = 4 KB).";
                    break;
                case 1:
                    node_title = "TLB (Translation Lookaside Buffer)";
                    node_body = "MMU içindeki çok hızlı ilişkisel (CAM) önbellektir. Son çevrilen sanal → fiziksel sayfa eşleşmelerini tutar. Hit oranı genelde %98+ seviyesindedir.";
                    break;
                case 2:
                    node_title = "PML4 (Page Map Level 4 — CR3)";
                    node_body = "Her sürecin kendi CR3 yazmacı o sürecin PML4 kök tablosunun fiziksel adresini tutar. Context Switch sırasında CR3 değişerek bellek izolasyonu sağlanır.";
                    break;
                case 3:
                case 4:
                    node_title = "PDPT & PD (Page Directory Seviyeleri)";
                    node_body = "4 seviyeli ağaç yapısı sayesinde boş sanal adres aralıkları için bellek harcanmaz (sparse allocation); yalnızca kullanılan dallar RAM'de tutulur.";
                    break;
                case 5:
                    node_title = "PT / PTE (Page Table Entry & Present Bit)";
                    node_body = "Son seviye tablo girişi (PTE), fiziksel çerçeve numarasını (PFN) ve izin bitlerini (Read/Write, User/Supervisor, NX, Present P) içerir. P=0 ise CPU #PF kesmesi üretir.";
                    break;
                case 6:
                    node_title = "Physical RAM Frame (4 KB Çerçeve)";
                    node_body = "Sanal sayfanın RAM'de yerleştiği gerçek 4 KB fiziksel çerçevedir. Fiziksel Adres = (PFN << 12) | Offset olarak hesaplanır.";
                    break;
                case 7:
                    node_title = "Disk / Pagefile (Demand Paging)";
                    node_body = "Page Fault (P=0) oluştuğunda işletim sistemi süreci duraklatir, eksik 4 KB sayfayı diskten DMA ile boş bir RAM çerçevesine yükler, PTE'yi P=1 yapar ve komutu yeniden başlatır.";
                    break;
                default: break;
            }
            draw_info_card("MmuEduCard", node_title, node_body);
            break;
        }
        case ComponentId::RegisterInternals: {
            auto& sim = scene.logic_sim_mut();

            ui::begin_section("RegCtrlCard");
            ImGui::Checkbox("Saati elle ilerlet", &sim.manual_mode);
            ImGui::SameLine();
            if (ImGui::Button("Saat darbesi")) {
                scene.step_logic_clock();
            }
            const char* rnames[4] = {"RAX", "RBX", "RIP", "RSP"};
            for (int r = 0; r < 4; ++r) {
                uint8_t v = sim.regs[r];
                ui::kv_row(rnames[r], "0x%02X   %d%d%d%d %d%d%d%d", v,
                       (v >> 7) & 1, (v >> 6) & 1, (v >> 5) & 1, (v >> 4) & 1,
                       (v >> 3) & 1, (v >> 2) & 1, (v >> 1) & 1, v & 1);
            }
            ui::hint("Bir bit hücresinin kapılarını görmek için 3D'de hücreye tıkla.");
            if (ImGui::Button("RAX[0] flip-flop kapıları")) {
                scene.focus_flip_flop(0, 0);
            }
            ui::end_section();

            draw_info_card("RegIntEdu", "Register File & D-Flip-Flop'lar",
                "Her 1 bitlik register hücresi bir D-Flip-Flop devresidir. Soldaki sarı CLK (Saat) "
                "hattı yükselen kenara (rising edge) geçtiği anda tüm Flip-Flop'lar yeni bit değerini "
                "senkron şekilde kilitler. 64-bit bir CPU'da her yazmaç 64 adet Flip-Flop'tan oluşur.");
            break;
        }
        case ComponentId::FullAdderGates: {
            auto& sim = scene.logic_sim_mut();

            int bit = std::clamp(sim.inspected_bit, 0, 3);
            bool in_a = ((sim.input_a >> bit) & 1u) != 0;
            uint8_t b_eff = (sim.op == AluOp::Sub) ? static_cast<uint8_t>((~sim.input_b) & 0x0Fu) : sim.input_b;
            bool in_b = ((b_eff >> bit) & 1u) != 0;
            bool cin = sim.carry_in(bit);
            bool xor1 = in_a ^ in_b;
            bool sum  = xor1 ^ cin;
            bool and1 = in_a && in_b;
            bool and2 = xor1 && cin;
            bool cout = and1 || and2;

            ui::begin_section("FaGateCard");
            if (ImGui::Button(in_a ? "A = 1" : "A = 0")) {
                sim.input_a ^= static_cast<uint8_t>(1u << bit);
                sim.manual_mode = true;
                scene.evaluate_digital_logic();
            }
            ImGui::SameLine();
            if (ImGui::Button(in_b ? "B = 1" : "B = 0")) {
                sim.input_b ^= static_cast<uint8_t>(1u << bit);
                sim.manual_mode = true;
                scene.evaluate_digital_logic();
            }
            ImGui::SameLine();
            if (ImGui::Button(cin ? "Cin = 1" : "Cin = 0")) {
                sim.toggle_carry_in(bit);
                scene.evaluate_digital_logic();
            }
            forced_carry_note();
            ui::kv_row("Girişler",  "A=%d   B=%d   Cin=%d", in_a ? 1 : 0, in_b ? 1 : 0, cin ? 1 : 0);
            ui::kv_row("XOR1",    "A ^ B = %d", xor1 ? 1 : 0);
            ui::kv_row("XOR2",    "(A ^ B) ^ Cin = %d (toplam)", sum ? 1 : 0);
            ui::kv_row("AND1",    "A & B = %d", and1 ? 1 : 0);
            ui::kv_row("AND2",    "(A ^ B) & Cin = %d", and2 ? 1 : 0);
            ui::kv_row("OR1",     "AND1 | AND2 = %d (elde)", cout ? 1 : 0);
            ui::end_section();

            draw_info_card("FaGateEdu", "Full Adder Mantık Kapıları",
                "Bilgisayardaki tüm toplama ve çıkarma işlemleri bu 5 temel mantık kapısından "
                "(2 XOR, 2 AND, 1 OR) oluşan Full Adder devresiyle yapılır. 3D'de A, B ve Cin kutularına "
                "tıklayarak biti anında çevirebilir, herhangi bir kapıya tıklayarak detayını görebilirsin.");

            int sel_g = scene.selected_logic_item();
            if (sel_g >= 0) {
                switch (sel_g) {
                    case 0:
                    case 1:
                    case 2:
                        draw_info_card("FaPinDetail", sel_g == 0 ? "Giriş A" : (sel_g == 1 ? "Giriş B" : "Elde girişi (Cin)"),
                            "3D'de A, B veya Cin'e tıklamak o girişi 0 ↔ 1 çevirir. Normalde Cin bir önceki bitin "
                            "eldesinden (Cout) gelir; FA0'da yalnızca çıkarmada 1'dir. Elle verdiğin Cin bunun yerine "
                            "geçer ve sonraki bitlere, sonuca ve bayraklara yansır.");
                        break;
                    case 3:
                    case 5:
                        draw_info_card("FaXorDetail", sel_g == 3 ? "XOR1 Gate (A ^ B)" : "XOR2 Gate (Sum = (A^B)^Cin)",
                            "Özel VEYA (XOR) kapısı: İki giriş FARKLI olduğunda 1, aynı olduğunda 0 verir.\n"
                            "Doğruluk Tablosu: 0^0=0 | 0^1=1 | 1^0=1 | 1^1=0\n"
                            "CMOS Maliyeti: ~12 transistör.");
                        break;
                    case 4:
                    case 6:
                        draw_info_card("FaAndDetail", sel_g == 4 ? "AND1 Gate (A & B)" : "AND2 Gate ((A^B) & Cin)",
                            "VE (AND) kapısı: Yalnızca iki giriş de 1 olduğunda 1 üretir (elde oluşturma).\n"
                            "Doğruluk Tablosu: 0&0=0 | 0&1=0 | 1&0=0 | 1&1=1\n"
                            "CMOS Maliyeti: 6 transistör (1 NAND + 1 NOT).");
                        if (sel_g == 6) ui::hint("AND2'nin yanması için A ile B farklı, Cin ise 1 olmalı.");
                        break;
                    case 7:
                        draw_info_card("FaOrDetail", "OR1 Gate (Carry-Out = AND1 | AND2)",
                            "VEYA (OR) kapısı: Girişlerden en az biri 1 ise bir sonraki bite elde (Cout=1) aktarır.\n"
                            "Doğruluk Tablosu: 0|0=0 | 0|1=1 | 1|0=1 | 1|1=1\n"
                            "CMOS Maliyeti: 6 transistör (1 NOR + 1 NOT).");
                        break;
                }
            }
            break;
        }
        case ComponentId::FlipFlopGates: {
            auto& sim = scene.logic_sim_mut();

            ui::begin_section("FfGateCard");
            ImGui::Checkbox("Saati elle ilerlet", &sim.manual_mode);
            ImGui::Spacing();
            if (ImGui::Button(sim.ff_d ? "D = 1" : "D = 0")) {
                sim.ff_d = !sim.ff_d;
                sim.manual_mode = true;
            }
            if (ImGui::Button("Saat darbesi (D, Q'ya geçer)")) {
                sim.manual_mode = true;
                scene.step_logic_clock();
            }
            bool d_not = !sim.ff_d;
            bool n1 = !(sim.ff_d && sim.clk_high);
            bool n2 = !(d_not && sim.clk_high);
            ui::kv_row("Giriş D",  "%d  (D' = %d)", sim.ff_d ? 1 : 0, d_not ? 1 : 0);
            ui::kv_row("Saat",    "%s", sim.clk_high ? "1 (yüksek)" : "0 (düşük)");
            ui::kv_row("NAND1/2",  "NAND1=%d   NAND2=%d", n1 ? 1 : 0, n2 ? 1 : 0);
            ui::kv_row("Çıkış Q", "%d   (Q' = %d)", sim.ff_q ? 1 : 0, sim.ff_q ? 0 : 1);
            ui::end_section();

            draw_info_card("FfGateEdu", "D-Flip-Flop (1x NOT + 4x NAND) Nasıl Bit Saklar?",
                "D-Flip-Flop XOR ile değil, 1 adet NOT (Inverter) ve 4 adet NAND kapısıyla kurulur:\n"
                "• NOT kapısı D'nin tersini (D') üretir.\n"
                "• NAND1 & NAND2 saat (CLK=1) gelene kadar girişi kilitler.\n"
                "• NAND3 & NAND4 çapraz geri beslemeli SR-Latch oluşturarak biti sonsuza dek saklar.\n\n"
                "3D'de D veya CLK kutusuna doğrudan tıklayabilir, her kapıyı tek tek inceleyebilirsin!");

            int sel_f = scene.selected_logic_item();
            if (sel_f >= 0) {
                switch (sel_f) {
                    case 0:
                        draw_info_card("FfDDetail", "Giriş D (veri biti)",
                            "Saklanmak istenen yeni bit değeri (0 veya 1). 3D'de tıklayınca anında değişir "
                            "ama CLK=1 olmadan çıkış Q'ya geçmez.");
                        break;
                    case 1:
                        draw_info_card("FfClkDetail", "CLK (saat sinyali)",
                            "Saat darbesi. 3D'de tıklayınca bir saat darbesi (CLK ^) üretir ve D girişindeki "
                            "biti NAND1/NAND2 üzerinden Q çıkışına kilitler.");
                        break;
                    case 2:
                        draw_info_card("FfNotDetail", "NOT kapısı (2 transistör)",
                            "D girişinin tersini (D') üretip NAND2'ye verir. Böylece SR-Latch'in yasaklı "
                            "(S=0, R=0) durumuna düşmesini tamamen engeller.");
                        break;
                    case 3:
                    case 4:
                        draw_info_card("FfNandInDetail", sel_f == 3 ? "NAND1 (set kapısı, 4 transistör)" : "NAND2 (reset kapısı, 4 transistör)",
                            "CLK=0 iken çıkışı her zaman 1'de kalır ve SR-Latch'in mevcut değerini korumasını "
                            "sağlar. CLK=1 olduğunda D (veya D') değerini tersleyerek iç latch'e iletir.");
                        break;
                    case 5:
                    case 6:
                        draw_info_card("FfNandLatchDetail", sel_f == 5 ? "NAND3 (saklama, Q)" : "NAND4 (saklama, Q')",
                            "NAND3 ve NAND4 birbirinin çıkışını giriş olarak besler (çapraz geri besleme). "
                            "Bu 8 transistörlük döngü, güç kesilmediği sürece 1 bitlik bilgiyi hafızada tutar!");
                        break;
                    case 7:
                    case 8:
                        draw_info_card("FfQDetail", sel_f == 7 ? "Çıkış Q (saklanan bit)" : "Çıkış Q' (tersi)",
                            "Flip-Flop'un sakladığı gerçek bit değeri (Q) ve onun mantıksal tersi (Q').");
                        break;
                }
            }
            break;
        }
        case ComponentId::CpuCore: {
            int cidx = (scene.selected_cpu_core() >= 0 && static_cast<size_t>(scene.selected_cpu_core()) < snap.cpu.cores.size())
                ? scene.selected_cpu_core() : 0;
            const CpuCoreMetrics core = snap.cpu.cores.empty() ? CpuCoreMetrics{} : snap.cpu.cores[static_cast<size_t>(cidx)];


            ui::begin_section("CoreLiveCard");
            ui::kv_row("Yer", "%s, %s", cpu_thread_tag(snap.cpu, cidx).c_str(),
                       snap.cpu.topology_known ? core_class_name(core.kind) : "iş parçacığı (hangi çekirdekte olduğu okunamıyor)");
            std::string caches;
            auto cache = [&](const char* name, uint32_t kb) {
                if (kb > 0) caches += (caches.empty() ? "" : ", ") + std::string(name) + " " + size_text(kb);
            };
            cache("L1i", core.l1i_kb);
            cache("L1d", core.l1d_kb);
            cache("L2", core.l2_kb);
            if (core.l2_shared_by > 1) caches += " (" + std::to_string(core.l2_shared_by) + " çekirdek ortak)";
            ui::kv_row("Önbellek", "%s", caches.empty() ? "çekirdek başına okunamıyor" : caches.c_str());
            ui::kv_row("Saat / sıcaklık", "%.0f MHz%s, %.1f °C%s", core.freq_mhz, ui::est(core.freq_simulated),
                   core.temp_c, ui::est(snap.cpu.temp_simulated));
            ui::kv_row("Yük dağılımı", "Kullanıcı %%%.1f, çekirdek %%%.1f, IRQ %%%.1f", core.user_pct, core.kernel_pct, core.irq_pct);
            ui::kv_row("G/Ç bekleme", "%%%.1f", core.iowait_pct);
            ui::end_section();

            ui::begin_section("CoreUnitPickerCard");
            ui::heading("Çekirdeğin birimleri");
            ui::hint("Açıklama için bir birim seç, devresini görmek için içine gir.");
            ImGui::Spacing();
            if (ImGui::Button("ALU devresi")) {
                scene.focus_alu_internals();
            }
            ImGui::SameLine();
            if (ImGui::Button("Flip-flop'lar")) {
                scene.focus_register_internals();
            }
            ImGui::SameLine();
            if (ImGui::Button("MMU / TLB")) {
                scene.focus_mmu_internals(snap);
            }
            ImGui::Spacing();

            const CoreSubUnit units[9] = {
                CoreSubUnit::ControlUnit, CoreSubUnit::Alu, CoreSubUnit::FpuSimd,
                CoreSubUnit::Registers, CoreSubUnit::MmuTlb, CoreSubUnit::L1Instruction,
                CoreSubUnit::L1Data, CoreSubUnit::L2Cache, CoreSubUnit::LocalApic
            };
            for (CoreSubUnit u : units) {
                bool sel = (scene.selected_core_unit() == u);
                if (ImGui::Selectable(core_subunit_name(u), sel)) {
                    scene.set_selected_core_unit(sel ? CoreSubUnit::None : u);
                }
            }
            ui::end_section();

            switch (scene.selected_core_unit()) {
                case CoreSubUnit::ControlUnit:
                    draw_info_card("CuEdu", "Control Unit: fetch, decode, dallanma tahmini",
                        "L1i önbelleğinden makine komutlarını çeker (Fetch), karmaşık x86-64 "
                        "komutlarını basit mikro-işlemlere (uOps) böler (Decode) ve dallanma "
                        "tahmincisiyle (Branch Predictor) bir sonraki komutu önceden tahmin edip "
                        "ALU / FPU birimlerine yönlendirir.");
                    break;
                case CoreSubUnit::Alu:
                    draw_info_card("AluEdu", "ALU: aritmetik ve mantık birimi",
                        "Çekirdeğin tamsayı matematik ve mantık motorudur. Toplama, çıkarma, "
                        "karşılaştırma (ADD, SUB, CMP), bit kaydırma (SHL/SHR), AND/OR/XOR ve "
                        "bellek adresi hesaplamaları burada 1 saat döngüsünde (sub-nanosaniye) yapılır.");
                    break;
                case CoreSubUnit::FpuSimd:
                    draw_info_card("FpuEdu", "FPU / SIMD: vektör birimi",
                        "Kayan noktalı (float/double) ve tek komutla çoklu veri (SIMD / AVX2 / AVX-512) "
                        "hesaplamalarını yapar. 3D grafik, fizik motorları, video kodlama ve yapay zeka "
                        "matris işlemleri bu birimde paralel yürütülür.");
                    break;
                case CoreSubUnit::Registers:
                    draw_info_card("RegEdu", "Register File (RAX, RBX, RIP, RSP, XMM/YMM)",
                        "Bilgisayardaki en hızlı bellek katmanıdır (~0.25 ns, 1 saat döngüsü). "
                        "ALU ve FPU'nun o an işlediği sayılar, komut sayacı (RIP) ve yığın göstergesi (RSP) "
                        "burada tutulur. Context switch sırasında işletim sistemi bu yazmaçları RAM'e kaydeder.");
                    break;
                case CoreSubUnit::MmuTlb:
                    draw_info_card("MmuEdu", "MMU ve TLB: sanaldan fiziksel adrese",
                        "Çalışan her .exe kendi sanal bellek adresini görür. MMU ve TLB önbelleği "
                        "bu sanal adresleri fiziksel RAM adreslerine çevirir. Aranan sayfa RAM'de "
                        "yoksa Page Fault kesmesi üretip işletim sistemini devreye sokar.");
                    break;
                case CoreSubUnit::L1Instruction:
                    draw_info_card("L1iEdu", ("L1i önbelleği" + (core.l1i_kb > 0 ? " (" + size_text(core.l1i_kb) + ")" : "")).c_str(),
                        "Sadece yürütülecek program komutlarını tutan en hızlı önbellektir (~4 döngü). "
                        "Control Unit'in komut çekmek için RAM'i beklemesini önler.");
                    break;
                case CoreSubUnit::L1Data:
                    draw_info_card("L1dEdu", ("L1d önbelleği" + (core.l1d_kb > 0 ? " (" + size_text(core.l1d_kb) + ")" : "")).c_str(),
                        "Program değişkenlerini ve aktif verileri tutan çekirdek içi SRAM önbelleğidir "
                        "(~4-5 döngü). Load/Store birimi veriyi önce burada arar; bulamazsa L2'ye gider.");
                    break;
                case CoreSubUnit::L2Cache:
                    draw_info_card("L2Edu", ("L2 önbelleği" + (core.l2_kb > 0 ? " (" + size_text(core.l2_kb) + ")" : "")).c_str(),
                        "Hem komut hem veri tutan birleşik SRAM katmanıdır. Çoğu işlemcide çekirdeğe özeldir, bazılarında "
                        "birkaç çekirdek paylaşır. "
                        "L1i/L1d'de bulunamayan (cache miss) veriler burada yakalanır; burada da yoksa "
                        "varsa L3'e, sonra RAM'e gidilir.");
                    break;
                case CoreSubUnit::LocalApic:
                    draw_info_card("ApicEdu", "Local APIC: kesme denetleyicisi",
                        "Zamanlayıcı kesmelerini (OS scheduler tick), klavye/fare, ağ ve disk "
                        "tamamlanma sinyallerini (IRQ) alır. Gelen kesmeyi Control Unit'e ileterek "
                        "işlemcinin Kernel moduna geçip kesme işleyicisini çalıştırmasını sağlar.");
                    break;
                case CoreSubUnit::None:
                default:
                    draw_info_card("CoreOverviewEdu", "Bir CPU Çekirdeğinin İçinde Neler Dönüyor?",
                        "Bir .exe çalıştırdığında:\n"
                        "1. Komutlar L2 → L1i → Control Unit'e akar ve mikro-işlemlere (uOps) bölünür.\n"
                        "2. Register File verileri hazırlar; ALU (tamsayı) ve FPU/SIMD (vektor) hesaplar.\n"
                        "3. Veri gerekiyorsa L1d → MMU/TLB (sanal → fiziksel çeviri) → L2 → RAM hattından gelir.\n"
                        "4. Donanım kesmeleri Local APIC üzerinden çekirdeğe ulaşır.\n\n"
                        "Detay için 3D çekirdek üzerindeki herhangi bir birime tıkla!");
                    break;
            }
            break;
        }
        case ComponentId::Cpu: {
            ui::begin_section("CpuSpecsCard");
            ImGui::TextWrapped("%s", snap.cpu.model.c_str());
            if (!snap.cpu.cores.empty()) {
                if (!snap.cpu.socket.empty()) ui::kv_row("Soket", "%s", snap.cpu.socket.c_str());
                ui::kv_row("Çekirdek", "%s", core_count_text(snap.cpu).c_str());
                const std::string mix = core_mix(snap.cpu);
                if (!mix.empty()) ui::kv_row("Çekirdek türü", "%s%s", mix.c_str(), snap.cpu.kinds_inferred ? " (sayılardan çıkarıldı)" : "");
                if (snap.cpu.max_clock_mhz > 0) ui::kv_row("Bildirilen saat", "%u MHz", snap.cpu.max_clock_mhz);
                std::string l3 = snap.cpu.l3_cache_kb > 0 ? size_text(snap.cpu.l3_cache_kb) : "yok veya okunamıyor";
                if (snap.cpu.l3_domains.size() > 1) l3 += " (" + std::to_string(snap.cpu.l3_domains.size()) + " parça)";
                ui::kv_row("Toplam L2", "%s", snap.cpu.l2_cache_kb > 0 ? size_text(snap.cpu.l2_cache_kb).c_str() : "okunamıyor");
                ui::kv_row("Toplam L3", "%s", l3.c_str());
            }
            if (snap.cpu.sockets > 1) ui::kv_row("İşlemci sayısı", "%d, sayılar hepsinin toplamı", snap.cpu.sockets);
            live_row(missing, "Sıcaklık", "%.1f °C%s", snap.cpu.package_temp_c, ui::est(snap.cpu.temp_simulated));
            live_row(missing, "Güç", "%.1f W%s", snap.cpu.power_watts, ui::est(snap.cpu.power_simulated));
            if (snap.cpu.ready_threads >= 0) live_row(missing, "Kuyruk", "%d iş parçacığı sıra bekliyor", snap.cpu.ready_threads);
            else live_row(missing ? missing : snap.cpu.queue_known ? nullptr : "okunamıyor", "Kuyruk", "%u çalışıyor, %u G/Ç bekliyor",
                          snap.cpu.procs_running, snap.cpu.procs_blocked);
            const char* no_counters = missing ? missing : snap.cpu.os_counters_known ? nullptr : "okunamıyor";
            live_row(no_counters, "Bağlam değişimi", "%llu /s", static_cast<unsigned long long>(snap.cpu.context_switches_per_sec));
            live_row(no_counters, "Kesme", "%llu /s", static_cast<unsigned long long>(snap.cpu.interrupts_per_sec));
            if (ImGui::Button("Von Neumann darboğazını göster")) scene.focus_memory_path();
            ui::end_section();

            if (snap.cpu.sockets > 1) {
                ui::begin_section("CpuSocketsCard");
                ui::heading("İşlemciler");
                for (int s = 0; s < snap.cpu.sockets; ++s) {
                    const SocketSummary sum = socket_summary(snap.cpu, s);
                    char line[128], load[24];
                    std::snprintf(load, sizeof(load), "%%%.0f", sum.usage_pct);
                    if (missing) std::snprintf(load, sizeof(load), "%s", missing);
                    if (sum.cores > 0) std::snprintf(line, sizeof(line), "CPU %d   %s   %d çekirdek, %d iş parçacığı##socket%d", s + 1, load, sum.cores, sum.threads, s);
                    else std::snprintf(line, sizeof(line), "CPU %d   %s   %d iş parçacığı##socket%d", s + 1, load, sum.threads, s);
                    ImGui::BeginDisabled(s >= scene.plan().sockets); // Beyond the places on the board
                    if (ImGui::Selectable(line, s == scene.active_socket())) scene.focus_socket(s);
                    ImGui::EndDisabled();
                }
                ui::hint("İşlemciler arasındaki yolun trafiği okunmaz.");
                ui::end_section();
            }

            ui::begin_section("CpuGraphCard");
            char cval[32];
            std::snprintf(cval, sizeof(cval), "%%%.1f", snap.cpu.total_usage_pct);
            ui::area_graph("Kullanım", missing ? missing : cval, hist_->cpu.data(), kHistoryLen, hist_->offset, 100.0f, ui::color::kCpu, 54.0f);
            ui::hint("3D katmanlar");
            ImGui::SameLine();
            ImGui::TextColored(ui::color::kRam, "● Çekirdek");
            ImGui::SameLine();
            ImGui::TextColored(ui::color::kCpu, "● Kullanıcı");
            ImGui::SameLine();
            ImGui::TextColored(ui::color::kBoard, "● IRQ");
            ui::end_section();

            ui::begin_section("CpuCoresCard");
            ui::heading("Çekirdekler (%zu iş parçacığı)", snap.cpu.cores.size());
            ui::hint("İçine girmek için bir satıra ya da 3D çekirdeğe tıkla.");
            ImGui::Spacing();

            if (ImGui::BeginTable("CpuCoreTable", 5, ImGuiTableFlags_ScrollY, ImVec2(-1.0f, 220.0f))) {
                ImGui::TableSetupColumn("No", ImGuiTableColumnFlags_WidthFixed, 44.0f);
                ImGui::TableSetupColumn("Kull.", ImGuiTableColumnFlags_WidthFixed, 48.0f);
                ImGui::TableSetupColumn("Çek.", ImGuiTableColumnFlags_WidthFixed, 48.0f);
                ImGui::TableSetupColumn("IRQ",  ImGuiTableColumnFlags_WidthFixed, 42.0f);
                ImGui::TableSetupColumn("Saat", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableHeadersRow();

                for (size_t i = 0; i < snap.cpu.cores.size(); ++i) {
                    const auto& c = snap.cpu.cores[i];
                    bool sel = (scene.selected_cpu_core() == static_cast<int>(i));
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    const std::string cid = cpu_thread_tag(snap.cpu, static_cast<int>(i)) + "##" + std::to_string(i);
                    if (ImGui::Selectable(cid.c_str(), sel, ImGuiSelectableFlags_SpanAllColumns)) {
                        scene.focus_cpu_core(static_cast<int>(i));
                    }
                    ImGui::TableSetColumnIndex(1);
                    if (missing) {
                        ImGui::TextDisabled("--");
                        continue;
                    }
                    ImGui::TextColored(ui::color::kCpu, "%%%.0f", c.user_pct);
                    ImGui::TableSetColumnIndex(2);
                    ImGui::TextColored(ui::color::kRam, "%%%.0f", c.kernel_pct);
                    ImGui::TableSetColumnIndex(3);
                    ImGui::TextColored(ui::color::kBoard, "%%%.1f", c.irq_pct);
                    ImGui::TableSetColumnIndex(4);
                    ImGui::TextDisabled("%.0f MHz%s", c.freq_mhz, ui::est(c.freq_simulated));
                }
                ImGui::EndTable();
            }
            ui::end_section();
            break;
        }
        case ComponentId::Ram: {
            // Individual DIMM Stick Selector
            ui::begin_section("RamDimmSelectCard");
            ui::heading("RAM modülleri");
            ImGui::Spacing();
            int cur_slot = scene.selected_ram_slot();
            if (cur_slot < 0 || static_cast<size_t>(cur_slot) >= snap.ram.slots.size() || !snap.ram.slots[cur_slot].populated) {
                cur_slot = scene.active_ram_slot(snap.ram);
            }
            if (snap.ram.slots.empty()) {
                ui::hint("Modül bilgisi okunamadı: işletim sistemi yuva sayısını ve türünü bildirmiyor. Toplam miktar gerçektir.");
            }
            int shown = 0, free_slots = 0;
            for (const auto& slot : snap.ram.slots) free_slots += slot.populated ? 0 : 1;
            for (size_t s = 0; s < snap.ram.slots.size(); ++s) {
                const auto& slot = snap.ram.slots[s];
                if (!slot.populated) continue;
                const bool active = cur_slot == static_cast<int>(s);
                char blbl[48];
                std::snprintf(blbl, sizeof(blbl), "%s  %.0f GB##dimm%zu",
                              slot.label.c_str(), slot.size_mb / 1024.0f, s);
                if (ui::toggle_button(blbl, active)) {
                    scene.focus_ram_slot(static_cast<int>(s), snap);
                }
                if (shown % 2 == 0) ImGui::SameLine();
                ++shown;
            }
            if (shown % 2 == 1) ImGui::NewLine();
            if (cur_slot >= 0 && static_cast<size_t>(cur_slot) < snap.ram.slots.size()) {
                const auto& st = snap.ram.slots[static_cast<size_t>(cur_slot)];
                std::string kind = st.type.empty() ? "tür okunamıyor" : st.type;
                if (st.speed_mt > 0) kind += " " + std::to_string(st.speed_mt) + " MT/s";
                ui::kv_row(st.soldered ? "Yonga" : "Yuva", "%s, %s", st.label.c_str(), kind.c_str());
                if (snap.cpu.sockets > 1) ui::kv_row("Bağlı olduğu", "CPU %d%s", st.socket + 1, snap.ram.slot_sockets_known ? "" : " (yuva adından anlaşılmıyor, tahmini)");
                if (st.soldered) ui::kv_row("Biçim", "karta lehimli, değiştirilemez");
                else if (!st.form.empty()) ui::kv_row("Biçim", "%s", st.form.c_str());
                ui::kv_row("Kapasite", "%.0f GB (%u MB)", st.size_mb / 1024.0f, st.size_mb);
                if (!st.manufacturer.empty() && short_maker(st.manufacturer).empty()) ui::kv_row("Üretici", "%s", st.manufacturer.c_str());
                if (!st.part_number.empty())  ui::kv_row("Parça no", "%s", st.part_number.c_str());
                ui::kv_row("Boş yuva", "%s", snap.ram.empty_slots_known ? std::to_string(free_slots).c_str() : "okunamıyor");
            }
            ui::end_section();

            ui::begin_section("RamInsideCard");
            if (ui::primary_button("Bellek yongasının içine in")) scene.focus_inside(ComponentId::RamChip);
            ui::hint("3D'de herhangi bir bloğa tıklamak da aynı işi yapar.");
            ui::end_section();

            ui::begin_section("RamSummaryCard");
            const char* no_ram = missing_ram_text(snap);
            live_row(snap.ram.total_mb > 0 ? nullptr : no_ram, "Toplam", "%.1f GB", snap.ram.total_mb / 1024.0f);
            live_row(no_ram, "Kullanılan", "%.1f GB", snap.ram.used_mb / 1024.0f);
            live_row(no_ram, "İşletim sistemi", "%.1f GB", snap.ram.kernel_mb / 1024.0f);
            live_row(no_ram, "Sayfa önbelleği", "%.1f GB", snap.ram.cache_mb / 1024.0f);
            live_row(no_ram, "Boş", "%.1f GB", snap.ram.free_mb / 1024.0f);
            live_row(missing, "Sayfa hatası", "%llu /s", static_cast<unsigned long long>(snap.ram.page_faults_per_sec));
            ImGui::Spacing();
            char rval[32];
            float rpct = snap.ram.total_mb > 0 ? (100.0f * snap.ram.used_mb / static_cast<float>(snap.ram.total_mb)) : 0.0f;
            std::snprintf(rval, sizeof(rval), "%%%.1f", rpct);
            ui::area_graph("Doluluk", no_ram ? no_ram : rval, hist_->ram.data(), kHistoryLen, hist_->offset, 100.0f, ui::color::kRam, 46.0f);
            ui::end_section();

            ui::begin_section("RamProcCard");
            ui::heading("Hangi exe hangi blokta");
            ui::hint("Bloklarını görmek için bir satıra tıkla. Konumlar semboliktir.");
            if (scene.highlighted_process() >= 0 &&
                static_cast<size_t>(scene.highlighted_process()) < snap.ram.processes.size()) {
                if (ImGui::SmallButton("Tümünü göster")) {
                    scene.set_highlighted_process(-1);
                }
            }
            ImGui::Spacing();

            if (ImGui::BeginTable("RamProcTable", 4, ImGuiTableFlags_ScrollY, ImVec2(-1.0f, 185.0f))) {
                ImGui::TableSetupColumn("Exe", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("PID", ImGuiTableColumnFlags_WidthFixed, 46.0f);
                ImGui::TableSetupColumn("RAM", ImGuiTableColumnFlags_WidthFixed, 60.0f);
                ImGui::TableSetupColumn("Bloklar", ImGuiTableColumnFlags_WidthFixed, 102.0f);
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableHeadersRow();

                const uint64_t block_mb = snap.ram.blocks.empty() ? 1 : snap.ram.blocks[0].block_size_mb;
                for (size_t i = 0; i < snap.ram.processes.size(); ++i) {
                    const auto& p = snap.ram.processes[i];
                    bool sel = (scene.highlighted_process() == static_cast<int>(i));
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImVec4 col(p.color_r / 255.0f, p.color_g / 255.0f, p.color_b / 255.0f, 1.0f);
                    ImGui::TextColored(col, "●");
                    ImGui::SameLine(0.0f, 6.0f);
                    ImGui::PushID(static_cast<int>(p.pid)); // Several rows can share one exe name
                    if (ImGui::Selectable(p.name.c_str(), sel, ImGuiSelectableFlags_SpanAllColumns)) {
                        scene.set_highlighted_process(sel ? -1 : static_cast<int>(i));
                    }
                    ImGui::PopID();
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextDisabled("%u", p.pid);
                    ImGui::TableSetColumnIndex(2);
                    ImGui::Text("%llu MB", static_cast<unsigned long long>(p.rss_mb));
                    ImGui::TableSetColumnIndex(3);
                    if (p.block_start >= 0 && p.block_count > 0) {
                        uint64_t off_mb = static_cast<uint64_t>(p.block_start) * block_mb;
                        ImGui::TextDisabled("#%d-%d (~%lluM)", p.block_start, p.block_start + p.block_count - 1,
                                            static_cast<unsigned long long>(off_mb));
                    } else {
                        ui::hint("-");
                    }
                }
                ImGui::EndTable();
            }
            ui::end_section();
            break;
        }
        case ComponentId::RamChip:
        case ComponentId::RamBank:
        case ComponentId::RamCell:
        case ComponentId::SsdController:
        case ComponentId::SsdNand:
        case ComponentId::SsdBlock:
        case ComponentId::SsdCell:
            draw_inside_panel(snap, scene);
            break;
        case ComponentId::MemoryPath:
            draw_memory_path_panel(snap, scene, usage);
            break;
        case ComponentId::Gpu:
            draw_gpu_panel(snap, scene, provider, usage, hist_->gpu.data(), kHistoryLen, hist_->offset);
            break;
        case ComponentId::GpuSm:
            draw_gpu_sm_panel(snap, scene, usage);
            break;
        case ComponentId::Ssd: {
            ui::begin_section("SsdDrivesCard");
            if (snap.ssd.drives.empty()) {
                ui::heading("Disk bulunamadı");
            }
            for (size_t i = 0; i < snap.ssd.drives.size(); ++i) {
                const auto& d = snap.ssd.drives[i];
                if (i > 0) ImGui::Dummy(ImVec2(0.0f, 6.0f));
                char label[192];
                std::snprintf(label, sizeof(label), "%s%s%s##ssd%zu", d.volumes.c_str(),
                              d.volumes.empty() ? "" : "  ", d.model.c_str(), i);
                if (ImGui::Selectable(label, scene.selected_ssd_index() == static_cast<int>(i))) {
                    scene.focus_ssd(static_cast<int>(i));
                }
                char used[64], io[96];
                std::snprintf(used, sizeof(used), "%llu / %llu GB", static_cast<unsigned long long>(d.used_gb),
                              static_cast<unsigned long long>(d.capacity_gb));
                if (!d.used_known) std::snprintf(used, sizeof(used), "%llu GB, doluluk okunamıyor", static_cast<unsigned long long>(d.capacity_gb));
                ui::meter(d.used_known ? d.used_pct / 100.0f : 0.0f, used, disk_kind_name(d.kind), ui::color::kSsd);
                if (d.kind == DiskKind::Nvme) ui::kv_row("Bağlantı", "%s", or_unreadable(d.link).c_str());
                std::snprintf(io, sizeof(io), "Okuma %.1f, yazma %.1f MB/s, %%%.0f etkin, kuyruk %u",
                              d.read_mb_s, d.write_mb_s, d.active_pct, d.queue_depth);
                if (missing) std::snprintf(io, sizeof(io), "Okuma ve yazma %s", missing);
                ui::hint(io);
            }
            ui::end_section();

            if (const int chosen = scene.selected_ssd_index(); static_cast<size_t>(chosen) < snap.ssd.drives.size()) {
                ui::begin_section("SsdInsideCard");
                if (scene.drive_opens(snap, chosen)) {
                    if (ui::primary_button("Denetleyicinin içi")) scene.focus_inside(ComponentId::SsdController);
                    ImGui::SameLine();
                    if (ui::primary_button("NAND'ın içi")) scene.focus_inside(ComponentId::SsdNand);
                    ui::hint(snap.ssd.drives[static_cast<size_t>(chosen)].kind == DiskKind::Nvme ? "3D'de denetleyiciye veya NAND yongalarına da tıklayabilirsin." : "3D'de seçili diske bir daha tıklamak da içini açar.");
                } else {
                    ui::hint(snap.ssd.drives[static_cast<size_t>(chosen)].kind == DiskKind::Hdd ? "Bu bir sabit disk: Veri yongada değil, dönen manyetik plakalarda durur."
                                                                                               : "Bu diskin içinde ne olduğu bilinmiyor, bu yüzden içi gösterilmiyor.");
                }
                ui::end_section();
            }

            ui::begin_section("SsdIoCard");
            live_row(missing, "Okuma", "%.1f MB/s", snap.ssd.read_mb_s);
            live_row(missing, "Yazma", "%.1f MB/s", snap.ssd.write_mb_s);
            live_row(missing, snap.ssd.drives.size() > 1 ? "En yoğun disk" : "Etkin süre", "%%%.1f etkin", snap.ssd.active_pct);
            live_row(missing, "IOPS", "%u", snap.ssd.iops);
            live_row(missing, "Kuyruk derinliği", "%u", snap.ssd.queue_depth);
            live_row(missing, "Sıcaklık", "%.1f °C%s", snap.ssd.temp_c, ui::est(snap.ssd.temp_simulated));
            ImGui::Spacing();
            char sval[32];
            std::snprintf(sval, sizeof(sval), "%.0f MB/s", snap.ssd.read_mb_s + snap.ssd.write_mb_s);
            ui::area_graph("Okuma ve yazma", missing ? missing : sval, hist_->ssd.data(), kHistoryLen, hist_->offset, 500.0f, ui::color::kSsd, 60.0f);
            ui::end_section();
            break;
        }
        case ComponentId::Battery: {
            ui::begin_section("BatteryCard");
            ui::kv_row("Parça", "Lityum iyon pil paketi");
            ui::kv_row("Doluluk", "uygulama henüz okumuyor");
            ui::kv_row("Çizim", "hücre sayısı ve boyut sembolik");
            ui::end_section();
            draw_info_card("BatteryEdu", "Pil anakarta nasıl bağlanır?",
                "Pil, kasanın ön tarafında bilek dayama yerinin altında durur ve kısa bir kabloyla anakarta takılır. "
                "Şarjı ve hücrelerin durumunu kendi içindeki küçük bir devre izler. Adaptör takılıyken makine adaptörden "
                "beslenir, artan güç pili doldurur.\n\nPil gerilimi işlemci için çok yüksektir. Onu anakarttaki VRM düşürür.");
            break;
        }
        case ComponentId::CoolingFan: {
            ui::begin_section("FanCard");
            ui::kv_row("Fan hızı", "%u RPM%s", snap.chipset.fan_cpu_rpm, ui::est(snap.chipset.simulated));
            ui::kv_row("Çizim", "fan sayısı ve boruların yolu sembolik");
            ui::end_section();
            draw_info_card("FanEdu", "Dizüstü nasıl soğur?",
                "Masaüstündeki büyük soğutucuya yer yoktur. Yassı bakır ısı boruları, işlemcinin ve varsa ekran kartı "
                "yongasının ısısını kasanın arka kenarındaki ince kanatçıklara taşır. Fan havayı alttan çeker ve "
                "kanatçıkların arasından dışarı üfler.\n\nBazı dizüstülerde fan hiç yoktur.");
            break;
        }
        case ComponentId::WlanCard: {
            ui::begin_section("WlanCard");
            ui::kv_row("Parça", "Wi-Fi ve Bluetooth kartı");
            ui::kv_row("Model", "%s", or_unreadable(snap.wlan_chip).c_str());
            ui::kv_row("Çizim", "M.2 kart olarak sembolik");
            ui::end_section();
            draw_info_card("WlanEdu", "Kablosuz ağ kartı nerede?",
                "Çoğu dizüstünde küçük bir M.2 karttır, ince modellerde anakarta lehimlidir. İki ince kablo, ekranın "
                "çerçevesindeki antenlere gider.");
            break;
        }
        case ComponentId::EmbeddedController: {
            ui::begin_section("EcCard");
            ui::kv_row("Parça", "Küçük yardımcı denetleyici (EC)");
            ui::kv_row("Ölçüm", "yok");
            ui::end_section();
            draw_info_card("EcEdu", "Gömülü denetleyici ne yapar?",
                "Makine kapalıyken bile çalışan küçük bir işlemcidir. Açma tuşunu, kapağı, fan hızını, pil şarjını ve "
                "çoğu modelde klavyeyi yönetir. Masaüstünde bu işlerin bir kısmını başka yongalar yapar.");
            break;
        }
        case ComponentId::VrmHeatsink: {
            if (snap.form == BoardForm::Laptop) {
                ui::begin_section("VrmLaptopCard");
                ui::kv_row("Parça", "Yassı güç transistörleri");
                live_row(missing, "VRM sıcaklığı", "%.1f °C%s", snap.chipset.vrm_temp_c, ui::est(snap.chipset.board_simulated));
                ui::kv_row("CPU gücü", "%.1f W%s", snap.cpu.power_watts, ui::est(snap.cpu.power_simulated));
                ui::kv_row("Giriş", "adaptör veya pil");
                ui::end_section();
                draw_info_card("VrmLaptopEdu", "Dizüstünde VRM",
                    "Adaptörden ya da pilden gelen gerilimi, işlemcinin çalıştığı düşük gerilime indirir. Kasa ince olduğu "
                    "için parçalar yassıdır ve üstlerinde ayrı bir alüminyum blok yoktur.");
                break;
            }
            ui::begin_section("VrmHsCard");
            ui::kv_row("Parça", "Alüminyum soğutucu ve MOSFET'ler");
            live_row(missing, "VRM sıcaklığı", "%.1f °C%s", snap.chipset.vrm_temp_c, ui::est(snap.chipset.board_simulated));
            ui::kv_row("CPU gücü", "%.1f W, 1,25V'ta ~%.0f A%s", snap.cpu.power_watts, snap.cpu.power_watts / 1.25f,
                   ui::est(snap.cpu.power_simulated));
            ui::kv_row("Giriş hattı", "+12V DC (8 pin EPS)");
            ui::end_section();

            draw_info_card("VrmHsEdu", "VRM Soğutucu & MOSFET'ler nedir?",
                "Sol kenardaki uzun alüminyum blok, altındaki yüksek hızlı güç transistörlerini "
                "(MOSFET / DrMOS) soğutur.\n\n"
                "MOSFET'ler 8-pin EPS'ten gelen 12V akımı saniyede yüz binlerce kez açıp kapatarak "
                "(PWM anahtarlama) işlemcinin ihtiyacı olan düşük voltajı oluşturur. En çok ısınan "
                "kısım olduğu için üstleri geniş alüminyum blokla kaplanır.");
            break;
        }
        case ComponentId::VrmChokes: {
            int idx = std::max(0, scene.selected_instance());
            const char* rail = (idx < 6) ? "VCore (sol sıra)" : "SoC / yardımcı (üst sıra)";
            ui::begin_section("VrmChokeCard");
            ui::kv_row("Parça", "Ferrit bobin, faz %d", idx + 1);
            ui::kv_row("Hat", "%s", rail);
            ui::kv_row("Faz akımı", "~%.1f A (tahmini)", (snap.cpu.power_watts / 1.25f) / 11.0f);
            ui::end_section();

            draw_info_card("VrmChokeEdu", "Ferrit Bobin (Choke) nedir?",
                "Her kare ferrit bobin bir güç fazını temsil eder. MOSFET'lerin yüksek frekansta "
                "anahtarladığı 12V akımı manyetik enerji olarak depolayıp düzgün ve sürekli bir "
                "akıma çevirir. Faz sayısı arttıkça işlemciye giden akım daha serin ve kararlı olur.");
            break;
        }
        case ComponentId::VrmCapacitors: {
            int idx = std::max(0, scene.selected_instance());
            const char* rail = (idx < 6) ? "VCore çıkış filtresi (sol sıra)" : "SoC / yardımcı çıkış filtresi (üst sıra)";
            ui::begin_section("VrmCapCard");
            ui::kv_row("Parça", "Katı polimer kapasitör %d", idx + 1);
            ui::kv_row("Hat", "%s", rail);
            ui::kv_row("Konum", "CPU soketinin hemen yanı");
            ui::end_section();

            draw_info_card("VrmCapEdu", "Katı Kapasitör (Solid Capacitor) nedir?",
                "Bobinler ile CPU soketi arasındaki silindirik metalik parçalardır. Bobinlerden "
                "çıkan voltajdaki mikro saniyelik dalgalanmaları (ripple) emer ve işlemci aniden "
                "yük altına girdiğinde (örn. yeni bir .exe veya oyun açıldığında) anlık akım deposu "
                "görevi görerek voltajın düşmesini (Vdroop) engeller.");
            break;
        }
        case ComponentId::SataPort: {
            int idx = std::max(0, scene.selected_instance());
            ui::begin_section("SataCard");
            ui::kv_row("Port", "SATA III, %d numara (6 Gbps)", idx + 1);
            ui::kv_row("Denetleyici", "Yonga seti (PCH)");
            ui::kv_row("En yüksek hız", "Teorik ~600 MB/s, pratikte ~550 MB/s");
            ui::end_section();

            draw_info_card("SataEdu", "SATA III Portu ne işe yarar?",
                "Anakartın sağ alt kenarındaki 2.5\" SATA SSD ve 3.5\" HDD bağlantı yuvalarıdır. "
                "Veri trafiği doğrudan Chipset (PCH) üzerinden işlemciye iletilir. M.2 NVMe'ye göre "
                "daha düşük hızlıdır (~550 MB/s) ancak büyük kapasiteli arşiv diskleri için kullanılır.");
            break;
        }
        case ComponentId::PcieSlot: {
            ui::begin_section("PcieSlotCard");
            ui::kv_row("Yuva", "İkincil PCIe");
            ui::kv_row("Denetleyici", "Yonga seti (PCH)");
            ui::kv_row("Durum", "okunamıyor, yuva temsili çizilir");
            ui::end_section();

            draw_info_card("PcieSlotEdu", "İkincil PCIe Genişleme Slotu nedir?",
                "Ana ekran kartı slotunun (PCIe x16) altındaki genişleme yuvasıdır. "
                "Capture card (yayın kartı), 10GbE ağ kartı, ses kartı veya ekstra M.2 NVMe "
                "adaptörleri takmak için kullanılır ve Chipset üzerinden sisteme bağlanır.");
            break;
        }
        case ComponentId::CpuL3Cache: {
            ui::begin_section("L3Card");
            const size_t parts = snap.cpu.l3_domains.size();
            ui::kv_row("Toplam", "%s", snap.cpu.l3_cache_kb > 0 ? size_text(snap.cpu.l3_cache_kb).c_str() : "okunamıyor");
            ui::kv_row("Toplam L2", "%s", snap.cpu.l2_cache_kb > 0 ? size_text(snap.cpu.l2_cache_kb).c_str() : "okunamıyor");
            if (parts > 1) {
                for (size_t i = 0; i < parts && i < 16; ++i) {
                    int threads = 0;
                    for (const auto& c : snap.cpu.cores) threads += c.l3 == static_cast<int>(i) ? 1 : 0;
                    ui::kv_row(("Parça " + std::to_string(i + 1)).c_str(), "%s, %d iş parçacığı", size_text(snap.cpu.l3_domains[i]).c_str(), threads);
                }
                ui::hint("Bir çekirdek en hızlı kendi parçasına erişir.");
            } else {
                ui::kv_row("Paylaşım", "%s", parts == 1 ? "L3'e bağlı bütün çekirdekler" : "okunamıyor");
            }
            ui::end_section();

            draw_info_card("L3Edu", "Paylaşımlı L3 Cache (Last-Level Cache) nedir?",
                "Çekirdeklerin ortak kullandığı büyük SRAM önbelleğidir. Bazı işlemcilerde tek parça, bazılarında "
                "çekirdek grubu başına ayrı parçadır, bazılarında hiç yoktur. "
                "Bir çekirdek kendi L1 ve L2 önbelleğinde aradığı veriyi bulamazsa (L2 miss), "
                "yavaş olan RAM'e gitmeden önce buraya bakar. Oyunlarda FPS'i en çok artıran "
                "bileşenlerden biridir (X3D işlemciler bu blogu 3D dikey olarak büyütür).");
            break;
        }
        case ComponentId::CpuImc: {
            ui::begin_section("ImcCard");
            ui::kv_row("Birim", "Bellek denetleyicisi (IMC)");
            ui::kv_row("Bellek türü", "%s", or_unreadable(ram_type(snap.ram)).c_str());
            live_row(missing, "Trafik", "%.1f GB/s (tahmini)", snap.ram.bandwidth_gbps);
            live_row(missing, "Sayfa hatası", "%llu /s", static_cast<unsigned long long>(snap.ram.page_faults_per_sec));
            if (ImGui::Button("Von Neumann darboğazını göster")) scene.focus_memory_path();
            ui::end_section();

            draw_info_card("ImcEdu", "IMC (Dahili Bellek Denetleyicisi) nedir?",
                "İşlemcinin sağ kenarında, doğrudan RAM slotlarına bakan özel donanım birimidir. "
                "L3 Cache'te bulunamayan (cache miss) bellek isteklerini RAM komutlarına (RAS/CAS, "
                "banka seçimi, zamanlama) çevirip RAM modüllerinden okur ve yazar.");
            break;
        }
        case ComponentId::CpuPcieRoot: {
            ui::begin_section("PcieRootCard");
            ui::kv_row("Birim", "PCIe Root Complex");
            ui::kv_row("GPU bağlantısı", "%s", !snap.gpu.exists() ? "GPU yok" : snap.gpu.integrated() ? "işlemcinin içinde"
                                                                            : or_unreadable(snap.gpu.pcie_link).c_str());
            live_row(missing, "Disk G/Ç", "okuma %.1f, yazma %.1f MB/s", snap.ssd.read_mb_s, snap.ssd.write_mb_s);
            ui::end_section();

            draw_info_card("PcieRootEdu", "PCIe Root Complex (I/O Die) nedir?",
                "İşlemci ile yüksek hızlı PCIe cihazları (ekran kartı, birincil M.2 NVMe SSD "
                "ve Chipset) arasındaki doğrudan trafik yöneticisidir. DMA (Direct Memory Access) "
                "transferlerini yöneterek cihazların CPU'yu meşgul etmeden RAM'e veri yazmasını sağlar.");
            break;
        }
        case ComponentId::AudioCodec: {
            ui::begin_section("AudioCard");
            ui::kv_row("Parça", "HD Audio kodeği ve kapasitörleri");
            ui::kv_row("Model", "%s", or_unreadable(snap.audio_chip).c_str());
            ui::kv_row("Konum", "Sol alt, izole bölge");
            ui::kv_row("Veri yolu", "HD Audio, yonga setine");
            ui::end_section();

            draw_info_card("AudioEdu", "Dahili Ses Yongası (Audio Codec) & Altın Kapasitörler",
                "Dijital ses verisini hoparlör/kulaklık için analog sinyale (DAC) ve mikrofon "
                "sinyalini dijitale (ADC) çevirir. Anakartın sol altında özel izole bir PCB bölgesinde "
                "bulunur; yanındaki altın renkli ses kapasitörleri dip gürültüyü temizler.");
            break;
        }
        case ComponentId::BiosRom: {
            ui::begin_section("BiosRomCard");
            ui::kv_row("Parça", "SPI NOR flash (128/256 Mbit)");
            ui::kv_row("Yazılım", "UEFI / BIOS %s", snap.bios_version.c_str());
            ui::kv_row("Tür", "Kalıcı bellek");
            ui::end_section();

            draw_info_card("BiosRomEdu", "UEFI / BIOS SPI Flash ROM Yongası nedir?",
                "Bilgisayarın açma tuşuna bastığın ilk milisaniyede CPU'nun çalıştırdığı UEFI/BIOS "
                "yazılımını barındıran kalıcı bellek cipidir. RAM'i eğitir (memory training), PCIe "
                "cihazlarını tanır (POST) ve ardından işletim sistemini (Windows/Linux) başlatır.");
            break;
        }
        case ComponentId::PostDebugLed: {
            ui::begin_section("PostLedCard");
            ui::kv_row("Kod", "karttan okunamaz, bu yüzden boş çizilir");
            ui::kv_row("Gösterge", "İki haneli 7 segment LED");
            ui::kv_row("Kaynak", "BIOS POST kodları (port 80h)");
            ui::end_section();

            draw_info_card("PostLedEdu", "POST Debug LED (Hata Kodu Ekranı) nedir?",
                "Sistem açılırken BIOS'un o an hangi donanımı test ettiğini 2 haneli Hex kodlarla "
                "gösterir (örn. RAM hatası: 55/C5, GPU hatası: d6, sorunsuz OS açılışı: A0/AA). "
                "Donanım arızası tespitinde en sevilen anakart özelliklerinden biridir.");
            break;
        }
        case ComponentId::BusDdr: {
            uint32_t mt = 0;
            for (const auto& s : snap.ram.slots) {
                if (s.populated && s.speed_mt > 0) mt = s.speed_mt;
            }
            const std::string dtype = ram_type(snap.ram);
            ui::begin_section("BusDdrCard");
            ui::heading("%s bellek yolu", dtype.empty() ? "RAM" : dtype.c_str());
            if (mt > 0) {
                ui::kv_row("Hız", "%u MT/s", mt);
                ui::kv_row("64 bit kanal sınırı", "%.1f GB/s", static_cast<float>(mt) * 8.0f / 1000.0f);
            } else {
                ui::kv_row("Hız", "okunamıyor");
            }
            ui::kv_row("Kanal sayısı", "okunamıyor");
            live_row(missing, "Anlık", "%.1f GB/s (tahmini)", snap.ram.bandwidth_gbps);
            live_row(missing, "Sayfa hatası", "%llu /s", static_cast<unsigned long long>(snap.ram.page_faults_per_sec));
            if (ImGui::Button("Von Neumann darboğazını göster")) scene.focus_memory_path();
            ui::end_section();

            draw_info_card("BusDdrEdu", "CPU ↔ RAM Bellek Veri Yolu (DDR Bus)",
                "İşlemcinin dahili bellek denetleyicisi (IMC) ile RAM modülleri arasındaki en "
                "yüksek bant genişlikli ana yoldur. Bir .exe çalıştırdığında veya L3 cache miss "
                "oluştuğunda komutlar ve veriler bu bakır izlerden CPU'ya akar.");
            break;
        }
        case ComponentId::BusPcieGpu: {
            const float limit = pcie_limit_gb_s(snap.gpu.pcie_link);
            const GpuDetail& d = snap.gpu.detail;
            ui::begin_section("BusGpuCard");
            ui::heading("CPU ile GPU arasındaki PCIe yolu");
            ui::kv_row("Ekran kartı", "%s", snap.gpu.model.c_str());
            ui::kv_row("Hat", "%s", or_unreadable(snap.gpu.pcie_link).c_str());
            ui::kv_row("Teorik sınır", "%s", value_or_na(limit > 0.0f, "%.1f GB/s (her yönde)", limit).c_str());
            ui::kv_row("Giren", "%s", value_or_na(d.pcie_rx_mb_s.valid, "%.0f MB/s", d.pcie_rx_mb_s.value).c_str());
            ui::kv_row("Çıkan", "%s", value_or_na(d.pcie_tx_mb_s.valid, "%.0f MB/s", d.pcie_tx_mb_s.value).c_str());
            if (limit > 0.0f && d.pcie_rx_mb_s.valid) {
                ImGui::Spacing();
                char bbuf[48];
                std::snprintf(bbuf, sizeof(bbuf), "%.2f / %.1f GB/s", d.pcie_rx_mb_s.value / 1000.0f, limit);
                ui::meter(d.pcie_rx_mb_s.value / 1000.0f / limit, "Giren", bbuf, ui::color::kGpu);
            }
            ui::end_section();

            draw_info_card("BusGpuEdu", "CPU ↔ GPU PCIe Veri Yolu",
                "İşlemci ile ekran kartı arasındaki yüksek hızlı bağlantıdır. "
                "3D oyun dokuları, shader komutları, DMA bellek transferleri ve yapay zeka tensorleri "
                "RAM'den GPU VRAM'ine bu PCIe şeritleri üzerinden aktarılır.");
            break;
        }
        case ComponentId::BusPcieNvme: {
            ui::begin_section("BusNvmeCard");
            ui::heading("CPU ile NVMe arasındaki PCIe yolu");
            for (const auto& drv : snap.ssd.drives) {
                if (drv.kind != DiskKind::Nvme) continue;
                const float limit = pcie_limit_gb_s(drv.link);
                const float now = drv.read_mb_s + drv.write_mb_s;
                ui::kv_row("Disk", "%s", drv.model.c_str());
                ui::kv_row("Hat", "%s", or_unreadable(drv.link).c_str());
                ui::kv_row("Anlık", "okuma %.1f, yazma %.1f MB/s", drv.read_mb_s, drv.write_mb_s);
                if (limit > 0.0f) {
                    char bbuf[48];
                    std::snprintf(bbuf, sizeof(bbuf), "%.2f / %.1f GB/s", now / 1000.0f, limit);
                    ui::meter(now / 1000.0f / limit, "Kullanım", bbuf, ui::color::kSsd);
                }
                ImGui::Spacing();
            }
            ui::end_section();

            draw_info_card("BusNvmeEdu", "CPU ↔ NVMe SSD PCIe Veri Yolu",
                "NVMe SSD'yi işlemciye bağlayan PCIe yoludur. Birincil M.2 yuvası çoğu anakartta doğrudan "
                "işlemciye, diğerleri yonga setine bağlıdır. Bir .exe çalıştırdığında veya dosya okuduğunda veri önce bu hattan "
                "RAM'e (Page Cache), oradan işlemciye taşınır.");
            break;
        }
        case ComponentId::BusDmi: {
            ui::begin_section("BusDmiCard");
            ui::heading("CPU ile yonga seti arasındaki yol");
            ui::kv_row("Hat", "nesli ve genişliği okunamıyor");
            live_row(missing, "Etkinlik", "%%%.0f (tahmini)", snap.chipset.pcie_bus_activity * 100.0f);
            ui::meter(snap.chipset.pcie_bus_activity, "Etkinlik (tahmini)", "", ui::color::kBoard);
            ui::end_section();

            draw_info_card("BusDmiEdu", "CPU ↔ Chipset (DMI / Uplink) Veri Yolu",
                "İşlemci ile anakart yonga setini (PCH) birbirine bağlayan ana omurgadır. "
                "Tüm USB cihazları (klavye, fare, harici disk), Ethernet ağ trafiği, SATA diskler, "
                "ses ve ikincil PCIe slotları bu paylaşımlı hat üzerinden CPU'ya ulaşır.");
            break;
        }
        case ComponentId::Chipset: {
            ui::begin_section("ChipsetCard");
            live_row(missing, "PCH sıcaklığı", "%.1f °C%s", snap.chipset.pch_temp_c, ui::est(snap.chipset.board_simulated));
            ui::kv_row("CPU fanı", "%u RPM%s", snap.chipset.fan_cpu_rpm, ui::est(snap.chipset.simulated));
            if (snap.form != BoardForm::Laptop) ui::kv_row("Kasa fanı", "%u RPM%s", snap.chipset.fan_case_rpm, ui::est(snap.chipset.board_simulated));
            live_row(missing, "PCIe etkinliği", "%%%.0f (tahmini)", snap.chipset.pcie_bus_activity * 100.0f);
            ui::end_section();

            draw_info_card("ChipsetEduCard", "Chipset (PCH) ne işe yarar?",
                snap.form == BoardForm::Laptop
                ? "İşlemci ile USB, ses ve ağ gibi yavaş aygıtlar arasındaki köprüdür. Birçok dizüstü işlemcisinde ayrı "
                  "bir yonga değildir, işlemciyle aynı pakettedir. Hangisi olduğu okunamadığı için burada ayrı çizilir."
                : "Anakartın sağ altındaki yonga seti (örn. AMD B650 / Intel PCH), işlemci ile "
                "ikincil çevre birimleri (USB, SATA diskler, ses, Ethernet, ikincil PCIe/M.2 hatları) "
                "arasındaki veri trafiğini yöneten merkezdir. CPU'ya yüksek hızlı DMI / PCIe uplink ile bağlanır.");
            break;
        }
        case ComponentId::CmosBattery: {
            ui::begin_section("CmosCard");
            ui::kv_row("Pil türü", "CR2032 (3 V)");
            ui::kv_row("BIOS sürümü", "%s", snap.bios_version.c_str());
            ui::kv_row("Görev", "Saat ve BIOS ayarları");
            ui::end_section();

            draw_info_card("CmosEduCard", "CMOS Pili (CR2032) ne işe yarar?",
                "Bilgisayar fişten çekilse bile anakart üzerindeki Gerçek Zamanlı Saat'i (RTC) "
                "çalışır tutar ve BIOS/UEFI ayarlarının (XMP/EXPO RAM profilleri, boot sırası, "
                "fan eğrileri) silinmemesini sağlar. Pili çıkarmak BIOS ayarlarını fabrika ayarlarına sıfırlar.");
            break;
        }
        case ComponentId::PowerAtx24: {
            ui::begin_section("Atx24Card");
            ui::kv_row("Konnektör", "24 pin ATX");
            ui::kv_row("Hatlar", "+12V, +5V, +3.3V, +5VSB, PS_ON#");
            ui::kv_row("Konum", "Sağ kenar, RAM'in yanı");
            ui::kv_row("Sistem gücü", "%.1f W, %s (tahmini)", snap.cpu.power_watts + snap.gpu.power_watts,
                   snap.gpu.has_power ? "CPU + GPU" : "yalnızca CPU");
            ui::end_section();

            draw_info_card("Atx24EduCard", "24-Pin ATX Ana Güç Girişi nedir?",
                "Anakartın sağ kenarındaki ana güç konnektörüdür. Yonga seti (Chipset), RAM slotları, "
                "PCIe slot taban gücü (75W'a kadar), USB/SATA portları, ses ve ağ yongalarını besler.\n\n"
                "Ayrıca kasa güç düğmesine bastığında PS_ON# sinyalini güç kaynağına (PSU) ileterek "
                "sistemin açılmasını ve PWR_OK sinyaliyle voltajlarin kararlı olduğunu bildirir.");
            break;
        }
        case ComponentId::PowerEps8: {
            ui::begin_section("Eps8Card");
            ui::kv_row("Konnektör", "8 pin EPS 12V");
            ui::kv_row("Hat", "CPU'ya özel +12V");
            ui::kv_row("Konum", "Sol üst köşe");
            ui::kv_row("CPU çekişi", "%.1f W, 12V'ta ~%.1f A%s",
                   snap.cpu.power_watts, snap.cpu.power_watts / 12.0f, ui::est(snap.cpu.power_simulated));
            ui::end_section();

            draw_info_card("Eps8EduCard", "8-Pin EPS İşlemci Güç Girişi nedir?",
                "Anakartın sol üst köşesinde, doğrudan VRM fazlarının yanında yer alır. "
                "Yalnızca işlemciye özel yüksek akımlı +12V DC güç sağlar (tek 8-pin kablo 300W+ "
                "güç taşıyabilir).\n\n"
                "Buradan giren 12V gerilim, hemen yanındaki VRM MOSFET'leri ve bobinleri tarafından "
                "işlemcinin kullandığı ~1.1V-1.35V VCore gerilimine dönüştürülür.");
            break;
        }
        case ComponentId::AudioCapacitor: {
            int cap_idx = std::max(0, scene.selected_instance()) + 1;
            ui::begin_section("AudioCapCard");
            ui::kv_row("Parça", "Ses kapasitörü %d / 4", cap_idx);
            ui::kv_row("Tür", "Elektrolitik");
            ui::kv_row("Konum", "Ses kodeğinin yanı, sol alt");
            ui::kv_row("Görev", "DC ve parazit filtresi");
            ui::end_section();

            draw_info_card("AudioCapEdu", "Altın Ses Kapasitörleri ne işe yarar?",
                "HD Audio Codec cipinin hemen yanında bulunan bu altın renkli özel elektrolitik "
                "kapasitörler, ses sinyalindeki istenmeyen DC bileşenini ve anakart güç hattından "
                "sızan yüksek frekanslı parazitleri (dip gürültüsü / cızırtı) filtreler.\n\n"
                "Özellikle kulaklık ve hoparlör çıkışında daha sıcak, temiz ve yüksek dinamik "
                "aralıklı analog ses kalitesi elde edilmesini sağlar.");
            break;
        }
        case ComponentId::RearIo: {
            if (snap.form == BoardForm::Laptop) {
                ui::begin_section("SidePortsCard");
                ui::kv_row("Konum", "Kasanın iki yanı");
                ui::kv_row("Çizim", "portların türü ve sayısı sembolik");
                ui::end_section();
                draw_info_card("SidePortsEdu", "Dizüstünde bağlantılar",
                    "Masaüstündeki arka panel yerine portlar iki yan kenara dağılır. USB-C çoğu modelde hem veri, hem görüntü, "
                    "hem de şarj taşır. Şarj girişi ayrı bir soket de olabilir.");
                break;
            }
            ui::begin_section("RearIoCard");
            ui::kv_row("Konum", "Sol arka kenar");
            ui::kv_row("Arabirimler", "USB, Ethernet, ses, görüntü");
            ui::kv_row("Ağ yongası", "%s", or_unreadable(snap.lan_chip).c_str());
            ui::end_section();

            draw_info_card("RearIoEduCard", "Rear I/O Paneli ne işe yarar?",
                "Kasanın arkasına açılan dış bağlantı panelidir. USB denetleyicileri, "
                "Gigabit/2.5G Ethernet, dahili ses kodeği ve anakart görüntü çıkışları buradan "
                "Chipset/CPU hatlarına bağlanır. Metal koruma elektromanyetik paraziti (EMI) engeller.");
            break;
        }
        case ComponentId::ChipCapacitor:
        case ComponentId::ChipResistor:
        case ComponentId::SmallChip:
        case ComponentId::PowerCoil:
        case ComponentId::CanCapacitor:
        case ComponentId::FanHeader:
        case ComponentId::PinHeader:
            draw_small_part(scene.selected());
            break;
        case ComponentId::Motherboard:
        default: {
            ui::begin_section("OverviewLifecycle");
            ui::heading("Yeni açılan exe'ler");
            ImGui::Checkbox("Açılınca haber ver", &scene.lifecycle_mut().auto_capture);
            ui::hint("Ölçümsüz örnek yolculuklar:");
            if (ImGui::Button("Not defteri")) scene.start_process_lifecycle("notepad.exe", 0, 28, true, false, snap);
            ImGui::SameLine();
            if (ImGui::Button("3D uygulama")) scene.start_process_lifecycle("blender.exe", 0, 2400, true, false, snap);
            ImGui::SameLine();
            if (ImGui::Button("Komut satırı")) scene.start_process_lifecycle("clangd.exe", 0, 640, true, false, snap);
            ui::end_section();

            ui::begin_section("OverviewExplain");
            ui::heading("Nasıl çalışır?");
            if (ImGui::Button("Von Neumann darboğazı")) scene.focus_memory_path();
            ui::end_section();

            ui::begin_section("OverviewParts");
            ui::heading("Karttaki parçalar");
            bool names = scene.part_names_shown();
            if (ImGui::Checkbox("Adlarını kartta göster", &names)) scene.show_part_names(names);
            ui::hint("Fareyle bir parçanın üstüne gelince adı, görevi ve markası yazar.");
            ui::end_section();

            ui::begin_section("OverviewSpecs");
            ui::heading("Donanım");
            const std::string board = short_board_name(snap.board_name);
            ui::kv_row("Anakart", "%s", or_unreadable(board).c_str());
            ui::kv_row("Yonga seti", "%s", or_unreadable(chipset_from_board(board)).c_str());
            ui::kv_row("BIOS", "%s", snap.bios_version.c_str());
            if (snap.cpu.sockets > 1) ui::kv_row("İşlemci", "%d x %s", snap.cpu.sockets, snap.cpu.model.c_str());
            else ui::kv_row("İşlemci", "%s", snap.cpu.model.c_str());
            ui::kv_row("Çekirdek", "%s", core_count_text(snap.cpu).c_str());
            const std::string mix = core_mix(snap.cpu);
            if (!mix.empty()) ui::kv_row("Çekirdek türü", "%s", mix.c_str());
            if (snap.gpus.empty()) ui::kv_row("Ekran kartı", "yok");
            for (const auto& g : snap.gpus) {
                ui::kv_row(g.integrated() ? "Tümleşik GPU" : "Ekran kartı", "%s", g.model.c_str());
                if (!g.integrated()) {
                    ui::kv_row("Kart üreticisi", "%s", or_unreadable(g.card_maker).c_str());
                    ui::kv_row("VRAM", "%s, %s", value_or_na(g.vram_total_mb > 0, "%.1f GB", g.vram_total_mb / 1024.0f).c_str(),
                               g.pcie_link.empty() ? "PCIe hattı okunamıyor" : g.pcie_link.c_str());
                }
            }

            int pop_dimms = 0;
            uint32_t dimm_speed = 0;
            std::string dimm_type = "DDR";
            for (const auto& s : snap.ram.slots) {
                if (s.populated) {
                    ++pop_dimms;
                    if (s.speed_mt > 0) dimm_speed = s.speed_mt;
                    if (!s.type.empty()) dimm_type = s.type;
                }
            }
            if (dimm_speed > 0) {
                ui::kv_row("Bellek", "%.1f GB, %d x %s %u MT/s", snap.ram.total_mb / 1024.0f, pop_dimms, dimm_type.c_str(), dimm_speed);
            } else {
                ui::kv_row("Bellek", "%.1f GB", snap.ram.total_mb / 1024.0f);
            }
            std::string makers; // Each once
            for (const auto& s : snap.ram.slots) {
                const std::string m = s.populated ? short_maker(s.manufacturer) : std::string{};
                if (!m.empty() && (", " + makers + ",").find(", " + m + ",") == std::string::npos) makers += (makers.empty() ? "" : ", ") + m;
            }
            ui::kv_row("Bellek markası", "%s", or_unreadable(makers).c_str());
            for (const auto& d : snap.ssd.drives) {
                ui::kv_row(d.volumes.empty() ? "Disk" : d.volumes.c_str(), "%s, %llu GB", drive_title(d.model).c_str(),
                           static_cast<unsigned long long>(d.capacity_gb));
            }
            ui::kv_row("Ses yongası", "%s", or_unreadable(snap.audio_chip).c_str());
            ui::kv_row("Ağ yongası", "%s", or_unreadable(snap.lan_chip).c_str());
            if (snap.form == BoardForm::Laptop || !snap.wlan_chip.empty()) ui::kv_row("Kablosuz ağ", "%s", or_unreadable(snap.wlan_chip).c_str());
            ui::kv_row("Kasa türü", "%s", board_form_name(snap.form));
            ui::hint("Kondansatör, direnç, bobin, pil, konnektör ve VRM bilgisayara kendini tanıtmaz. Onların markası okunamaz.");
            ui::hint(snap.form == BoardForm::Laptop
                ? "Dizüstü yerleşimi: işlemci, RAM, GPU ve diskler algılanan donanımdır. Yerleri, portlar, pil, fan ve kablosuz ağ kartı semboliktir."
                : "Parçalar algılanan donanıma göre çizilir. Kart üzerindeki yerleri şematiktir, bu anakartın gerçek planı değildir.");
            ui::end_section();
            break;
        }
    }
    ImGui::End();
}

void Hud::draw_canvas_notices(const SystemSnapshot& snap, MotherboardScene& scene, float top, bool replaying) {
    const float right = ImGui::GetIO().DisplaySize.x - (sidebar_open_ ? kPanelW : 0.0f);
    if (!sidebar_open_) {
        ImGui::SetNextWindowPos(ImVec2(right - 14.0f, top + 14.0f), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("##ShowPanel", nullptr, kFixedWindow | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoBackground);
        if (ImGui::Button("Paneli göster")) sidebar_open_ = true;
        ImGui::End();
        ImGui::PopStyleVar();
    }

    if (snap.host_link == HostLink::Lost) { // Stays until the values are back
        ImGui::SetNextWindowPos(ImVec2(kRailW + 16.0f, top + 16.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 11.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
        ImGui::Begin("##HostLost", nullptr, kFixedWindow | ImGuiWindowFlags_AlwaysAutoResize);
        ui::push_strong();
        ImGui::TextColored(ui::color::kWarning, "Windows'tan ölçüm gelmiyor");
        ui::pop();
        ImGui::TextUnformatted("CPU, RAM ve disk değerleri okunamıyor.");
        ImGui::TextDisabled("%s", replaying ? "Kayıt sırasında bağlantı kesilmişti." : "Bağlantı yeniden deneniyor.");
        top += ImGui::GetWindowHeight() + 10.0f;
        ImGui::End();
        ImGui::PopStyleVar(2);
    }

    if (!scene.lifecycle().has_pending_toast) return;
    const auto& toast = scene.lifecycle().pending_toast;
    ImGui::SetNextWindowPos(ImVec2(kRailW + 16.0f, top + 16.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 11.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::Begin("##NewExeToast", nullptr, kFixedWindow | ImGuiWindowFlags_AlwaysAutoResize);
    ui::push_strong();
    ImGui::Text("%s açıldı", toast.name.c_str());
    ui::pop();
    ImGui::SameLine();
    ImGui::TextDisabled("%llu MB", static_cast<unsigned long long>(toast.rss_mb));
    if (ui::primary_button("Yolculuğunu izle")) scene.accept_launch_toast(snap);
    ImGui::SameLine();
    if (ImGui::Button("Kapat")) scene.dismiss_launch_toast();
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void Hud::draw_player(const SystemSnapshot& snap, MotherboardScene& scene, const ReplayUi& replay) {
    auto& lc = scene.lifecycle_mut();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float width = std::max(360.0f, display.x - kRailW - (sidebar_open_ ? kPanelW : 0.0f));
    ImGui::SetNextWindowPos(ImVec2(kRailW, display.y - (events_open_ ? kEventsH : kStatusH) -
                                                (replay.player ? kReplayBarH : 0.0f) - kPlayerH));
    ImGui::SetNextWindowSize(ImVec2(width, kPlayerH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 12.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.110f, 0.110f, 0.104f, 1.0f));
    ImGui::Begin("##LifecyclePlayer", nullptr, kFixedWindow | ImGuiWindowFlags_NoScrollbar);

    ui::push_value();
    ImGui::TextUnformatted(lc.process_name.c_str());
    ui::pop();
    ImGui::SameLine(0.0f, 10.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", workload_profile_badge(lc.profile));
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::TextColored(ui::color::kEstimated, "tahmini");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Profil exe adından ve RAM miktarından tahmin edilir, ölçülmez.");

    ImGui::SameLine(std::max(330.0f, width - 358.0f));
    if (ImGui::Button("Geri")) scene.step_lifecycle(-1, snap);
    ImGui::SameLine(0.0f, 4.0f);
    const bool halted = replay.player && !replay.player->playing();
    ImGui::BeginDisabled(halted);
    if (ui::toggle_button(lc.playing ? "Duraklat" : "Oynat", !replay.player, ImVec2(82.0f, 0.0f))) {
        if (!lc.playing && lc.stage_index >= lc.stage_count - 1) scene.set_lifecycle_stage_index(0, snap);
        lc.playing = !lc.playing;
    }
    ImGui::EndDisabled();
    if (halted && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Kayıt duraklatıldı, yolculuk da bekliyor");
    ImGui::SameLine(0.0f, 4.0f);
    if (ImGui::Button("İleri")) scene.step_lifecycle(+1, snap);
    ImGui::SameLine(0.0f, 14.0f);
    bool follow = lc.camera_follow;
    if (ImGui::Checkbox("Kamera", &follow)) {
        lc.camera_follow = follow;
        if (follow) scene.apply_lifecycle_camera(snap);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Kamera aşamayı takip etsin");
    ImGui::SameLine(0.0f, 14.0f);
    if (ImGui::Button("Kapat")) scene.stop_process_lifecycle();

    // Stages: one track split into equal, clickable parts
    {
        const float gap = 4.0f;
        const float total = ImGui::GetContentRegionAvail().x;
        const float part = (total - gap * static_cast<float>(lc.stage_count - 1)) / static_cast<float>(std::max(1, lc.stage_count));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ui::push_small();
        for (int s = 0; s < lc.stage_count; ++s) {
            const float x = p.x + static_cast<float>(s) * (part + gap);
            ImGui::SetCursorScreenPos(ImVec2(x, p.y));
            ImGui::PushID(s);
            if (ImGui::InvisibleButton("stage", ImVec2(part, 28.0f))) {
                lc.playing = false;
                scene.set_lifecycle_stage_index(s, snap);
            }
            const bool hovered = ImGui::IsItemHovered();
            ImGui::PopID();
            const bool current = lc.stage_index == s;
            const ImVec4 bar = current ? ui::color::kText : (lc.stage_index > s ? ui::color::kDim : ui::color::kHover);
            dl->AddRectFilled(ImVec2(x, p.y + 3.0f), ImVec2(x + part, p.y + 6.0f), ImGui::GetColorU32(bar), 1.5f);
            dl->AddText(ImVec2(x, p.y + 10.0f), ImGui::GetColorU32(current || hovered ? ui::color::kText : ui::color::kDim),
                        lifecycle_stage_short(lc.stages[s]));
        }
        ui::pop();
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + 32.0f));
    }

    // Live values that drive the animation, each with its source
    {
        const JourneyDrive& jd = scene.journey();
        auto channel = [&](const char* label, const JourneyChannel& ch, const char* value) {
            ImGui::TextDisabled("%s", label);
            ImGui::SameLine(0.0f, 5.0f);
            ui::push_strong();
            ImGui::TextUnformatted(ch.known() ? value : "--");
            ui::pop();
            ImGui::SameLine(0.0f, 5.0f);
            ui::push_small();
            ImGui::TextColored(source_color(ch.source), "%s", value_source_tag(ch.source));
            ui::pop();
            ImGui::SameLine(0.0f, 20.0f);
        };
        char v[64];
        std::snprintf(v, sizeof(v), "%.1f MB/s", jd.disk.value);
        channel(jd.disk.approximate ? "G/Ç" : "Disk", jd.disk, v);
        std::snprintf(v, sizeof(v), "%.0f MB", jd.ram.value);
        channel("RAM", jd.ram, v);
        std::snprintf(v, sizeof(v), "%%%.1f", jd.cpu.value);
        channel("CPU", jd.cpu, v);
        std::snprintf(v, sizeof(v), "%%%.1f", jd.gpu.value);
        channel("GPU", jd.gpu, v);
        if (jd.grouped) ImGui::TextDisabled("%d sürecin toplamı", jd.process_count);
        else ImGui::NewLine();
    }

    {
        const char* stage_desc = "";
        switch (lc.stage) {
            case LifecycleStage::DiskRead:
                stage_desc = "DMA Bypass: Disk → CPU I/O (PCIe Root) → IMC → RAM. CPU çekirdekleri meşgul edilmeden doğrudan RAM'e aktarılır!";
                break;
            case LifecycleStage::RamAlloc:
                if (lc.profile == AppWorkloadProfile::MultiProcBrowser) {
                    stage_desc = "Çoklu Süreç RAM Tahsisi: Tarayıcı/IDE birden fazla sandbox süreci açar; OS Loader geniş DRAM blokları ve ayrı Page Table'lar tahsis eder.";
                } else if (lc.profile == AppWorkloadProfile::HeavyGpu3D) {
                    stage_desc = "3D Staging RAM Tahsisi: Büyük doku, model ve shader tamponları önce fiziksel RAM'e yerleştirilir.";
                } else {
                    stage_desc = "OS Loader → RAM: Çekirdek PCB + Sanal Bellek Page Table (CR3) oluşturur ve fiziksel DRAM sayfalarını tahsis eder.";
                }
                break;
            case LifecycleStage::CpuSchedule:
                if (lc.active_core_span == 1) {
                    stage_desc = "Tek Çekirdek Planlama: Hafif GUI uygulaması tek bir çekirdeğe atanır; komutlar RAM → IMC → L3 → L2 üzerinden çekilir.";
                } else {
                    stage_desc = "Çoklu Çekirdek Planlama: OS Scheduler paralel thread'leri birden fazla çekirdeğe dağıtır; Shared L3 Cache üzerinden veri paylaşılır.";
                }
                break;
            case LifecycleStage::CpuExecute:
                if (lc.profile == AppWorkloadProfile::HeavyGpu3D) {
                    stage_desc = "Core FPU/SIMD Yürütme: 3D fizik ve matris hesapları için AVX/SIMD vektor birimi yoğun şekilde çalışır, draw call'lar hazırlanır.";
                } else if (lc.profile == AppWorkloadProfile::MultiProcBrowser) {
                    stage_desc = "Core MMU/TLB + JIT: Çoklu sekme/sandbox sanal adresleri MMU/TLB'de çevrilir, JS/JIT kodları ALU'da işlenir.";
                } else if (lc.profile == AppWorkloadProfile::CliComputeDaemon) {
                    stage_desc = "Saf ALU & Register Hesaplama: CLI/derleyici süreci GPU'ya hiç uğramadan ALU ↔ Register File döngüsünde saf işlem yapar.";
                } else {
                    stage_desc = "Hafif GUI Döngüsü: Tek çekirdek temel ALU işlemini yapıp Local APIC üzerinden klavye/fare kesmelerini (IRQ) bekler.";
                }
                break;
            case LifecycleStage::GpuPresent:
                {
                    static std::string gpu_desc;
                    const GpuTerms& t = gpu_terms(snap.gpu.spec);
                    const bool igpu = snap.gpu.integrated();
                    if (lc.profile == AppWorkloadProfile::HeavyGpu3D) {
                        gpu_desc = std::string(igpu ? "İş, işlemcinin içindeki GPU'ya geçer" : "İş PCIe'den girer") + " ve " + t.units_to +
                                   " dağıtılır. Orada gölgelendirilir, veri L2 üzerinden " + (igpu ? "sistem RAM'ine" : "VRAM'e") + " gidip gelir.";
                    } else if (lc.profile == AppWorkloadProfile::MultiProcBrowser) {
                        gpu_desc = std::string("GPU Compositor: WebGL ve arayüz katmanları ") + t.units_in + " birleştirilir, video varsa ayrı video birimi çözer.";
                    } else {
                        gpu_desc = std::string("Hafif 2D çizim: Pencere yüzeyi ") + (igpu ? "RAM'de" : "VRAM'de") + " tutulur, " + t.units_to + " kısa ve küçük işler düşer.";
                    }
                    stage_desc = gpu_desc.c_str();
                }
                break;
            case LifecycleStage::Running:
                if (lc.profile == AppWorkloadProfile::CliComputeDaemon) {
                    stage_desc = "Canlı Hesaplama: GPU kullanılmadan yalnızca disk ↔ RAM ↔ CPU arasında çalışıyor. Boşluk duraklatır, ok tuşları adımlar, Esc kapatır.";
                } else {
                    stage_desc = "Canlı Çalışma: Süreç profiline uygun donanım döngüsünde çalışıyor. Boşluk duraklatır, ok tuşları adımlar, Esc kapatır.";
                }
                break;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, ui::color::kBody);
        ImGui::TextWrapped("%s", stage_desc);
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sembolik anlatım: bu aşamalar ölçülmez, yalnızca üstteki değerler okunur.");
    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

// One line at the bottom: what is under the cursor, otherwise the newest event. Opens into the full log.
void Hud::draw_status(const SystemSnapshot& snap, const MotherboardScene& scene, ReplayUi& replay) {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float width = std::max(320.0f, display.x - kRailW - (sidebar_open_ ? kPanelW * hud_in() : 0.0f));
    const float height = events_open_ ? kEventsH : kStatusH;
    ImGui::SetNextWindowPos(ImVec2(kRailW, display.y - height * hud_in()));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 5.0f));
    ImGui::Begin("##Status", nullptr, kFixedWindow | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    auto event_line = [](const MotherboardEvent& ev) {
        ImGui::TextDisabled("%.0f sn", ev.timestamp_sec);
        ImGui::SameLine(62.0f);
        ImGui::TextColored(ev.severity == EventSeverity::Warning ? ui::color::kWarning : ui::color::kBody, "%s", ev.message.c_str());
    };

    const char* toggle = events_open_ ? "Olayları gizle" : "Tüm olaylar";
    ui::push_small();
    const float toggle_x = width - ImGui::CalcTextSize(toggle).x - 24.0f;
    const float text_end = replay.player ? toggle_x : toggle_x - ImGui::CalcTextSize("Geri sar").x - 20.0f;
    ImGui::PushClipRect(ImGui::GetWindowPos(), ImVec2(kRailW + text_end - 8.0f, display.y), true);
    ImGui::SetCursorPosY(8.0f);
    if (scene.hovered() != ComponentId::None) {
        ImGui::Text("%s", part_name(scene.hovered(), snap));
        ImGui::SameLine();
        ImGui::TextDisabled("incelemek için tıkla");
    } else if (events_open_) {
        ImGui::TextDisabled("Olaylar");
    } else if (!snap.events.empty()) {
        event_line(snap.events.front());
    }
    ImGui::PopClipRect();
    ui::pop();
    if (!replay.player) {
        ImGui::SetCursorPos(ImVec2(text_end, 5.0f));
        draw_replay_entry(replay);
    }
    ImGui::SetCursorPos(ImVec2(toggle_x, 5.0f));
    if (ui::text_button(toggle)) events_open_ = !events_open_;

    if (events_open_) {
        ImGui::SetCursorPosY(34.0f);
        ImGui::BeginChild("##EventScroll");
        ui::push_small();
        for (const auto& ev : snap.events) event_line(ev);
        ui::pop();
        ImGui::EndChild();
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void Hud::draw_hover_tooltips(const SystemSnapshot& snap, const MotherboardScene& scene, const ProcessUsage& usage) {
    const CoreSubUnit unit = scene.hovered_core_unit();
    if (unit != CoreSubUnit::None) {
        ImGui::BeginTooltip();
        ui::heading("%s", core_subunit_name(unit));
        ImGui::TextDisabled("Açıklaması için tıkla");
        ImGui::EndTooltip();
    }

    const int core = scene.hovered_cpu_core();
    if (core >= 0 && static_cast<size_t>(core) < snap.cpu.cores.size()) {
        const auto& c = snap.cpu.cores[static_cast<size_t>(core)];
        const char* missing = missing_text(snap);
        ImGui::BeginTooltip();
        if (missing) ui::heading("%s, %s", cpu_thread_tag(snap.cpu, core).c_str(), missing);
        else ui::heading("%s, %%%.1f", cpu_thread_tag(snap.cpu, core).c_str(), c.usage_pct);
        if (!snap.cpu.topology_known) ImGui::TextDisabled("İş parçacığı, çekirdeği okunamıyor");
        else ImGui::TextDisabled("%s %d, %d. iş parçacığı", core_class_name(c.kind), c.core, c.smt + 1);
        if (!missing) {
            ImGui::TextDisabled("%.0f MHz%s, %.1f °C%s", c.freq_mhz, ui::est(c.freq_simulated), c.temp_c, ui::est(snap.cpu.temp_simulated));
            ImGui::TextColored(ui::color::kCpu, "Kullanıcı %%%.1f", c.user_pct);
            ImGui::TextColored(ui::color::kRam, "Çekirdek (OS) %%%.1f", c.kernel_pct);
            ImGui::TextColored(ui::color::kBoard, "IRQ %%%.1f", c.irq_pct);
            ImGui::TextDisabled("G/Ç bekleme %%%.1f", c.iowait_pct);
        }
        ImGui::EndTooltip();
    }

    draw_gpu_tooltip(snap, scene, usage);
    draw_inside_tooltip(scene);

    // A part of the board: what it is, what it is for, who made it
    const ComponentId part = scene.hovered();
    const bool described = unit != CoreSubUnit::None || core >= 0 || scene.hovered_ram_block() >= 0 || scene.hovered_gpu_block() != GpuBlock::None || scene.hovered_inside() != InsidePart::None;
    if (part != ComponentId::None && !described) {
        const int index = part == ComponentId::Gpu ? scene.hovered_gpu() : part == ComponentId::Ram || part == ComponentId::Ssd ? scene.hovered_instance() : -1;
        const PartNote n = part_note(snap, part, index);
        if (n.purpose) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(330.0f);
            ui::heading("%s", part_name(part, snap));
            ImGui::TextUnformatted(n.purpose);
            if (n.maker_known) ImGui::Text("Marka: %s", n.maker.c_str());
            else ImGui::TextDisabled("Marka: %s", n.maker.c_str());
            if (n.drawn_symbolic) ImGui::TextDisabled("Çizimi sembolik");
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }

    const int block = scene.hovered_ram_block();
    if (block >= 0 && static_cast<size_t>(block) < snap.ram.blocks.size()) {
        const auto& b = snap.ram.blocks[static_cast<size_t>(block)];
        std::string dimm_label = "DIMM_" + std::to_string(b.dimm_index + 1);
        for (const auto& s : snap.ram.slots) {
            if (s.slot_index == b.dimm_index) {
                dimm_label = s.label;
                break;
            }
        }
        ImGui::BeginTooltip();
        if (b.kind == RamBlockKind::Kernel) {
            ui::heading("İşletim sistemi çekirdeği");
        } else if (b.kind == RamBlockKind::PageCache) {
            ui::heading("Sayfa önbelleği");
        } else if (b.kind == RamBlockKind::Free) {
            ui::heading("Boş bellek");
        } else if (b.process_index >= 0 && static_cast<size_t>(b.process_index) < snap.ram.processes.size()) {
            const auto& p = snap.ram.processes[static_cast<size_t>(b.process_index)];
            ui::heading("%s", p.name.c_str());
            ImGui::Text("%llu MB, PID %u", static_cast<unsigned long long>(p.rss_mb), p.pid);
            if (b.kind == RamBlockKind::HotFault) ImGui::TextColored(ui::color::kWarning, "Sayfa hatası oluyor");
        } else {
            ui::heading("Uygulama belleği");
        }
        ImGui::TextDisabled("%s, blok %d, ~%llu - %llu MB (sembolik)", dimm_label.c_str(), block,
                            static_cast<unsigned long long>(b.phys_offset_mb),
                            static_cast<unsigned long long>(b.phys_offset_mb + b.block_size_mb));
        ImGui::TextDisabled("Yonganın içine girmek için tıkla");
        ImGui::EndTooltip();
    }
}

} // namespace mb
