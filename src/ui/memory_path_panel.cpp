#include "ui/memory_path_panel.hpp"

#include "core/memory_path.hpp"
#include "ui/style.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace mb {

namespace {

void body(const char* s) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui::color::kBody);
    ImGui::TextWrapped("%s", s);
    ImGui::PopStyleColor();
}

void tag(const char* s, const ImVec4& col) {
    ui::push_small();
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::TextWrapped("%s", s);
    ImGui::PopStyleColor();
    ui::pop();
}

std::string kb_text(uint32_t kb) {
    char buf[32];
    if (kb == 0) return "okunamıyor";
    if (kb >= 1024) std::snprintf(buf, sizeof(buf), "%.4g MB", static_cast<float>(kb) / 1024.0f);
    else std::snprintf(buf, sizeof(buf), "%u KB", kb);
    return buf;
}

// The same wait if one clock cycle lasted a second
std::string human_time(float cycles) {
    char buf[32];
    if (cycles < 90.0f) std::snprintf(buf, sizeof(buf), "%.0f saniye", cycles);
    else std::snprintf(buf, sizeof(buf), "%.0f dakika", cycles / 60.0f);
    return buf;
}

const char* describe(const MemoryPathSim& sim) {
    using P = MemRequest::Phase;
    const MemRequest &i = sim.instruction, &d = sim.data;
    if (!sim.waiting()) return "Komut ve veri geldi, çekirdek hesaplıyor.";
    if (d.phase == P::Queue && i.on_path()) return "Yolda komut var. Veri, yolun boşalmasını bekliyor.";
    if (i.phase == P::Queue && d.on_path()) return "Yolda veri var. Komut, yolun boşalmasını bekliyor.";
    if (i.on_path()) return "Komut RAM'den geliyor. Çekirdek bekliyor.";
    if (d.on_path()) return "Veri RAM'den geliyor. Çekirdek bekliyor.";
    return sim.caches ? "Komut ve veri önbelleklerde aranıyor." : "İki istek de RAM'e gidiyor.";
}

} // namespace

void draw_memory_path_panel(const SystemSnapshot& snap, MotherboardScene& scene, const ProcessUsage& usage) {
    MemoryPathSim& sim = scene.memory_path_mut();
    const MemLatency lat = mem_latency(snap.cpu);

    ui::begin_section("PathControls");
    if (ui::toggle_button("Önbellekli", sim.caches)) sim.set_caches(true);
    ImGui::SameLine(0.0f, 5.0f);
    if (ui::toggle_button("Önbelleksiz", !sim.caches)) sim.set_caches(false);
    ImGui::SameLine(0.0f, 14.0f);
    if (ImGui::Button(sim.playing ? "Duraklat" : "Oynat", ImVec2(82.0f, 0.0f))) sim.playing = !sim.playing;
    ImGui::TextColored(ui::color::kCpu, "● Komut");
    ImGui::SameLine(0.0f, 14.0f);
    ImGui::TextColored(ui::color::kEstimated, "● Veri");
    body(describe(sim));
    ui::end_section();

    ui::begin_section("PathWhat");
    ui::heading("Darboğaz nerede?");
    body("Programın komutları da verileri de aynı RAM'de durur ve işlemciye aynı yoldan gelir. "
         "Yol doluyken sıradaki istek bekler. Çekirdek, RAM'in yetişebildiğinden çok daha hızlı "
         "çalıştığı için bu sürede boş kalır. Buna Von Neumann darboğazı denir.");
    ImGui::Spacing();
    body("Önbellekler sık kullanılanı çekirdeğin yanında tutar, isteklerin çoğu yola hiç çıkmaz. "
         "En yakın önbellek ikiye ayrılır (L1i komut, L1d veri), bu yüzden ikisi aynı anda okunabilir. "
         "Darboğaz azalır ama bitmez: aranan şey önbellekte yoksa yine RAM beklenir.");
    ui::end_section();

    ui::begin_section("PathWait");
    ui::heading("Örnek programda adım başına bekleme");
    const float with = mem_average_wait(lat, true), without = mem_average_wait(lat, false);
    char buf[160];
    std::snprintf(buf, sizeof(buf), "~%.0f çevrim", with);
    ui::meter(with / without, "Önbellekli", buf, ui::color::kCpu);
    std::snprintf(buf, sizeof(buf), "~%.0f çevrim", without);
    ui::meter(1.0f, "Önbelleksiz", buf, ui::color::kWarning);
    int ram = 0;
    for (int i = 0; i < static_cast<int>(kMemSteps.size()); ++i) {
        const MemStep s = mem_step(i, true, lat.has_l3);
        ram += (s.instruction == MemLevel::Ram ? 1 : 0) + (s.data == MemLevel::Ram ? 1 : 0);
    }
    std::snprintf(buf, sizeof(buf), "Sembolik: örnekte %zu istekten %d tanesi RAM'e iner. Gerçek oran programa göre değişir ve burada okunmaz.",
                  kMemSteps.size() * 2, ram);
    tag(buf, ui::color::kUnmeasured);
    ui::end_section();

    ui::begin_section("PathExe");
    ui::heading(usage.name.empty() ? "İzlenen exe" : "%s için", usage.name.c_str());
    body(memory_path_reading(usage, snap).c_str());
    if (!usage.name.empty()) {
        tag("Kesin değil. Bunu ölçmek için işlemcinin donanım sayaçları gerekir, bu program onları okumuyor.", ui::color::kEstimated);
    }
    ui::end_section();

    ui::begin_section("PathLatency");
    ui::heading("Bir çevrim bir saniye sürseydi");
    auto row = [&](const char* name, MemLevel level) {
        const float c = lat.cycles(level);
        ui::kv_row(name, "%s%s", level == MemLevel::Ram ? "yaklaşık " : "", human_time(c).c_str());
    };
    row("L1", MemLevel::L1);
    row("L2", MemLevel::L2);
    if (lat.has_l3) row("L3", MemLevel::L3);
    row("RAM", MemLevel::Ram);
    std::snprintf(buf, sizeof(buf), "Örnek değerler, bu bilgisayarda ölçülmedi: L1-L3 AMD Zen 4, RAM %.0f ns (Ryzen 9 9950X, DDR5-6000).", kRamNs);
    tag(buf, ui::color::kEstimated);
    std::snprintf(buf, sizeof(buf), lat.clock_known ? "RAM süresi, işlemcinin bildirdiği %.1f GHz ile çevrime çevrildi."
                                                    : "Saat hızı okunamadı, RAM süresi %.1f GHz varsayılarak çevrildi.", lat.ghz);
    ui::hint(buf);
    ui::end_section();

    ui::begin_section("PathMachine");
    ui::heading("Bu bilgisayarda");
    uint32_t l1i = 0, l1d = 0, mt = 0;
    for (const auto& c : snap.cpu.cores) {
        l1i = std::max(l1i, c.l1i_kb);
        l1d = std::max(l1d, c.l1d_kb);
    }
    std::string type;
    for (const auto& s : snap.ram.slots) {
        if (!s.populated) continue;
        mt = std::max(mt, s.speed_mt);
        if (type.empty()) type = s.type;
    }
    if (l1i > 0 && l1d > 0) ui::kv_row("En büyük L1", "komut %s, veri %s", kb_text(l1i).c_str(), kb_text(l1d).c_str());
    else ui::kv_row("L1", "okunamıyor");
    ui::kv_row("Toplam L2", "%s", kb_text(snap.cpu.l2_cache_kb).c_str());
    ui::kv_row("Toplam L3", "%s", snap.cpu.l3_cache_kb > 0 ? kb_text(snap.cpu.l3_cache_kb).c_str() : "yok veya okunamıyor");
    ui::kv_row("RAM", "%.0f GB %s", static_cast<float>(snap.ram.total_mb) / 1024.0f, type.c_str());
    if (mt > 0) {
        ui::kv_row("Yolun sınırı", "64 bit kanal başına %.1f GB/s (%u MT/s)", static_cast<float>(mt) * 8.0f / 1000.0f, mt);
    } else {
        ui::kv_row("Yolun sınırı", "okunamıyor");
    }
    ui::hint("Sınır kuramsaldır. Kanal sayısı ve yoldan geçen gerçek trafik okunamıyor.");
    ui::end_section();

    ui::begin_section("PathModel");
    ui::heading("Modelin basitleştirdiği");
    body("Burada yol aynı anda tek istek taşır ve çekirdek her adımda durur. Gerçek işlemciler birçok isteği "
         "birlikte yollar, sırada bekleyen başka komutları işler ve gerekecek veriyi önceden getirmeye çalışır. "
         "Animasyonun hızı gerçek sürelerle orantılı değildir.");
    ui::end_section();
}

} // namespace mb
