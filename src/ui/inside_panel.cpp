#include "ui/inside_panel.hpp"

#include "core/brands.hpp"
#include "ui/style.hpp"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <string>

namespace mb {

namespace {

void body(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui::color::kBody);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void card(const char* id, const char* title, const char* text) {
    ui::begin_section(id);
    ui::heading("%s", title);
    body(text);
    ui::end_section();
}

// List of the parts on screen. The chosen one is explained below it.
void part_list(MotherboardScene& scene, std::initializer_list<InsidePart> parts) {
    ui::begin_section("InsideParts");
    ui::heading("Parçalar");
    for (InsidePart p : parts) {
        const bool chosen = scene.selected_inside() == p;
        if (ImGui::Selectable(inside_name(p), chosen)) scene.set_selected_inside(chosen ? InsidePart::None : p);
        if (chosen) body(inside_text(p));
    }
    ui::end_section();
}

const RamSlotInfo* shown_stick(const SystemSnapshot& snap, const MotherboardScene& scene) {
    const size_t slot = static_cast<size_t>(scene.active_ram_slot(snap.ram));
    return slot < snap.ram.slots.size() ? &snap.ram.slots[slot] : nullptr;
}

std::string bank_text(const DramSpec& d, int bank) {
    if (d.groups == 1) return "bank " + std::to_string(bank);
    return "grup " + std::to_string(bank / d.banks_per_group + 1) + ", bank " + std::to_string(bank % d.banks_per_group);
}

void ram_chip(const SystemSnapshot& snap, MotherboardScene& scene) {
    const DramSpec& d = scene.dram();
    const RamSlotInfo* stick = shown_stick(snap, scene);
    ui::begin_section("RamChipFacts");
    if (stick) ui::kv_row("Modül", "%s", stick->label.c_str());
    ui::kv_row("Tür", "%s", stick && !stick->type.empty() ? stick->type.c_str() : "okunamıyor");
    if (!d.known()) ui::kv_row("Bank düzeni", "türü bilinmediği için sembolik");
    else if (d.groups > 1) ui::kv_row("Bank düzeni", "%d grup × %d bank = %d%s", d.groups, d.banks_per_group, d.banks(), d.per_channel ? ", kanal başına" : "");
    else ui::kv_row("Bank düzeni", "%d bank%s, grup yok", d.banks(), d.per_channel ? ", kanal başına" : "");
    if (d.burst > 0) ui::kv_row("Bir okuma", "arka arkaya %d aktarım", d.burst);
    if (d.refresh_ms > 0) ui::kv_row("Tazeleme", "her satır %d ms'de bir", d.refresh_ms);
    ui::kv_row("Yonga genişliği", "okunamıyor");
    if (d.known() && !d.per_channel) ui::hint("Düzen, sıradan modüllerdeki ×8 yongaya göredir. ×16 yongada grup sayısı yarıya iner, 8 Gbit DDR5'te bank sayısı da yarıdır.");
    if (d.known()) ui::hint("Kaynak: bellek standardı ve üretici belgeleri. Bu bilgisayardan okunan yalnızca türdür.");
    ui::end_section();

    const int block = scene.selected_ram_block();
    if (block >= 0 && static_cast<size_t>(block) < snap.ram.blocks.size()) {
        const RamBlock& b = snap.ram.blocks[static_cast<size_t>(block)];
        ui::begin_section("RamChipBlock");
        ui::heading("Tıkladığın blok");
        const bool owned = b.process_index >= 0 && static_cast<size_t>(b.process_index) < snap.ram.processes.size();
        ui::kv_row("İçinde", "%s", owned ? snap.ram.processes[static_cast<size_t>(b.process_index)].name.c_str()
                                 : b.kind == RamBlockKind::Kernel ? "işletim sistemi çekirdeği"
                                 : b.kind == RamBlockKind::PageCache ? "sayfa önbelleği"
                                 : b.kind == RamBlockKind::Free ? "boş" : "uygulama belleği");
        ui::kv_row("Boyut", "%llu MB", static_cast<unsigned long long>(b.block_size_mb));
        body("Haritadaki blok tek bir yongaya karşılık gelmez. Bellek denetleyicisi veriyi modüldeki bütün yongalara ve bankalara dağıtır, bu yüzden burada örnek bir yonganın içi görünür.");
        ui::end_section();
    }
    part_list(scene, {InsidePart::Bank, InsidePart::CommandLogic, InsidePart::DataPins});
    ui::begin_section("RamChipGo");
    if (ui::primary_button("Bir bankın içine in")) scene.press_inside(InsidePart::Bank, scene.selected_bank());
    ui::hint("3D'de istediğin banka da tıklayabilirsin.");
    ui::end_section();
}

void ram_bank(MotherboardScene& scene) {
    DramBankSim& sim = scene.bank_sim_mut();
    ui::begin_section("RamBankSim");
    ui::kv_row("Yer", "%s", bank_text(scene.dram(), scene.selected_bank()).c_str());
    const char* step = sim.step == DramBankSim::Step::Close ? "eski satır geri yazılıp kapatılıyor" : sim.step == DramBankSim::Step::Open ? "satır açılıyor"
                     : sim.step == DramBankSim::Step::Read ? "sütun okunuyor" : "istek bekleniyor";
    ui::kv_row("Şu an", "%s", step);
    ui::kv_row("İstenen", "satır %d, sütun %d", sim.row, sim.col);
    ui::kv_row("Sonuç", "%s", sim.last_hit ? "satır zaten açık, hızlı" : "satır açılması gerekti, yavaş");
    ui::kv_row("Örnek sayaç", "%d hızlı, %d yavaş", sim.hits, sim.misses);
    ImGui::Checkbox("İstekleri elle ver", &sim.manual);
    ImGui::BeginDisabled(sim.open_row < 0);
    if (ImGui::Button("Aynı satırdan oku")) {
        sim.manual = true;
        sim.request(sim.open_row, (sim.col + 1) % DramBankSim::kCols);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Başka satırdan oku")) {
        sim.manual = true;
        sim.request((std::max(0, sim.open_row) + 5) % DramBankSim::kRows, sim.col);
    }
    ui::end_section();
    card("RamBankEdu", "RAM'e erişim neden bazen yavaş?",
         "Bank büyük bir tablodur. Bir bilgiyi okumak için önce bulunduğu satırın tamamı aşağıdaki tampona indirilir. Sonraki istek aynı satırdansa veri "
         "hemen gelir. Başka satırdansa eldeki satır kapatılır, yenisi açılır ve istek daha uzun sürer. Belleği sırayla okuyan programlar bu yüzden daha hızlıdır.");
    part_list(scene, {InsidePart::RowDecoder, InsidePart::Row, InsidePart::SenseAmps, InsidePart::ColumnDecoder});
    ui::begin_section("RamBankGo");
    if (ui::primary_button("Tek bir hücreye in")) scene.focus_inside(ComponentId::RamCell);
    ui::hint("3D'de bir satıra tıklayınca o satır istenir, bir daha tıklayınca hücresine inilir.");
    ui::end_section();
}

void ram_cell(MotherboardScene& scene) {
    DramCellSim& sim = scene.cell_sim_mut();
    ui::begin_section("RamCellSim");
    char pct[24];
    std::snprintf(pct, sizeof(pct), "Yük %%%.0f", sim.charge * 100.0f);
    ui::meter(sim.charge, pct, sim.reads_as() ? "1 okunur" : "0 okunur", ui::color::kRam);
    ui::kv_row("Yazılan bit", "%d", sim.written ? 1 : 0);
    if (sim.last_read >= 0) ui::kv_row("Son okunan", "%d", sim.last_read);
    if (sim.lost()) ImGui::TextColored(ui::color::kWarning, "Yük sızdı, yazılan bit kayboldu");
    if (ImGui::Button("1 yaz")) sim.write(true);
    ImGui::SameLine();
    if (ImGui::Button("0 yaz")) sim.write(false);
    ImGui::SameLine();
    if (ImGui::Button("Oku")) sim.read();
    ImGui::Checkbox("Tazeleme açık", &sim.refresh);
    ui::hint("Kapatıp 1 yaz ve bekle: Yük çizginin altına inince bit kaybolur. Bu yalnızca örnek hücreyi etkiler.");
    ui::end_section();
    const DramSpec& d = scene.dram();
    std::string text = "Her bit, bir kondansatör ile onu açıp kapatan bir transistörden oluşur. Yük sürekli sızdığı için bellek her satırı düzenli aralıklarla okuyup yeniden yazar. ";
    if (d.refresh_ms > 0) text += std::string("Bu ") + d.family + " bellekte normal sıcaklıkta " + std::to_string(d.refresh_ms) + " ms'dir, burada yavaşlatıldı. ";
    text += "Elektrik kesilince tazeleme durur, RAM'deki her şey bu yüzden silinir.";
    card("RamCellEdu", "RAM neden elektrik kesilince silinir?", text.c_str());
    part_list(scene, {InsidePart::WordLine, InsidePart::AccessTransistor, InsidePart::Capacitor, InsidePart::BitLine, InsidePart::SenseAmp});
}

const SsdDriveInfo* shown_drive(const SystemSnapshot& snap, const MotherboardScene& scene) {
    const size_t drive = static_cast<size_t>(std::max(0, scene.selected_ssd_index()));
    return drive < snap.ssd.drives.size() ? &snap.ssd.drives[drive] : nullptr;
}

void ssd_controller(const SystemSnapshot& snap, MotherboardScene& scene) {
    ui::begin_section("SsdCtlFacts");
    if (const SsdDriveInfo* d = shown_drive(snap, scene)) {
        ui::kv_row("Disk", "%s", drive_title(d->model).c_str());
        ui::kv_row("Bağlantı", "%s", !d->link.empty() ? d->link.c_str() : d->kind == DiskKind::SataSsd ? "SATA" : "okunamıyor");
        ui::kv_row("Okuma", "%.1f MB/s", d->read_mb_s);
        ui::kv_row("Yazma", "%.1f MB/s", d->write_mb_s);
    }
    ui::kv_row("Denetleyici modeli", "okunamıyor");
    ui::kv_row("DRAM önbelleği", "var mı, okunamıyor");
    ui::hint("Yeşil akış okuma, turuncu akış yazmadır. Hangi kanaldan geçtiği okunamaz, hepsi aynı düzeyi gösterir.");
    ui::end_section();
    card("SsdCtlEdu", "SSD'nin içinde ayrı bir bilgisayar var",
         "Bilgisayar \"şu adresi oku\" der, verinin gerçekte nerede durduğunu yalnızca denetleyici bilir. Dosya her değiştiğinde veriyi başka bir yere yazar, "
         "tabloyu günceller, eski yeri sonra temizler. Bunu blokların eşit yıpranması ve silme beklenmemesi için yapar.");
    part_list(scene, {InsidePart::HostPort, InsidePart::SsdCpu, InsidePart::MapTable, InsidePart::SsdCache, InsidePart::ErrorCorrection, InsidePart::FlashChannel});
    ui::begin_section("SsdCtlGo");
    if (ui::primary_button("NAND yongasının içine in")) scene.focus_inside(ComponentId::SsdNand);
    ui::end_section();
}

void ssd_nand(MotherboardScene& scene) {
    card("SsdNandEdu", "NAND yongası nasıl düzenlenir?",
         "Yonganın içinde üst üste silikon parçalar (die) bulunabilir. Her die birkaç düzleme, her düzlem çok sayıda bloğa, her blok sayfalara ayrılır. "
         "Okuma ve yazma sayfa sayfa, silme ise yalnızca blok blok yapılır.\n\nBurada die, düzlem ve blok sayıları semboliktir, gerçek yongada çok daha fazla blok vardır.");
    part_list(scene, {InsidePart::NandBlock, InsidePart::PageRegister, InsidePart::NandLogic});
    ui::begin_section("SsdNandGo");
    if (ui::primary_button("Bir bloğun içine in")) scene.press_inside(InsidePart::NandBlock, 0);
    ui::hint("3D'de istediğin bloğa da tıklayabilirsin.");
    ui::end_section();
}

void ssd_block(MotherboardScene& scene) {
    NandBlockSim& sim = scene.block_sim_mut();
    using Page = NandBlockSim::Page;
    ui::begin_section("SsdBlockSim");
    ui::kv_row("Geçerli sayfa", "%d (yeşil)", sim.count(Page::Live));
    ui::kv_row("Eskimiş sayfa", "%d (turuncu)", sim.count(Page::Stale));
    ui::kv_row("Boş sayfa", "%d (koyu)", sim.count(Page::Empty));
    ui::kv_row("Örnek sayaç", "%d yazma, %d silme, %d sayfa taşındı", sim.written, sim.erased, sim.moved);
    ImGui::Checkbox("Elle dene", &sim.manual);
    if (ImGui::Button("Yeni veri yaz")) sim.manual = true, sim.write();
    ImGui::SameLine();
    if (ImGui::Button("Veriyi değiştir")) sim.manual = true, sim.rewrite();
    if (ImGui::Button("Bloğu sil")) sim.manual = true, sim.erase();
    ui::hint("Bu bir örnektir. Diskine hiçbir şey yazılmaz, diskinden hiçbir şey silinmez.");
    ui::end_section();
    card("SsdBlockEdu", "SSD neden dolunca yavaşlayabilir?",
         "Dolu bir sayfanın üstüne yazılamaz. Bir dosya değişince yeni hali boş bir sayfaya yazılır, eskisi \"eskimiş\" sayılır. Boş sayfa kalmayınca denetleyici "
         "geçerli sayfaları başka bloğa taşır ve bloğu bütün olarak siler. Disk doluysa taşınacak sayfa çoğalır, bu temizlik de uzar.");
    part_list(scene, {InsidePart::Page});
    ui::begin_section("SsdBlockGo");
    if (ui::primary_button("Tek bir hücreye in")) scene.focus_inside(ComponentId::SsdCell);
    ui::hint("3D'de bir sayfaya da tıklayabilirsin.");
    ui::end_section();
}

void ssd_cell(MotherboardScene& scene) {
    NandCellSim& sim = scene.flash_cell_mut();
    ui::begin_section("SsdCellSim");
    ui::heading("Hücre başına bit");
    const char* names[] = {"SLC 1", "MLC 2", "TLC 3", "QLC 4"};
    for (int i = 0; i < 4; ++i) {
        if (ui::toggle_button(names[i], sim.bits == i + 1)) sim.set_bits(i + 1);
        if (i < 3) ImGui::SameLine(0.0f, 5.0f);
    }
    ImGui::SetNextItemWidth(-1.0f);
    int level = sim.level;
    if (ImGui::SliderInt("##level", &level, 0, sim.levels() - 1, "Yük düzeyi %d")) sim.level = std::clamp(level, 0, sim.levels() - 1);
    ui::kv_row("Ayrılması gereken", "%d düzey", sim.levels());
    ui::kv_row("Okunan değer", "%s%s", sim.value(sim.level).c_str(), sim.level == 0 ? " (silinmiş)" : "");
    ui::kv_row("Senin diskin", "hücre türü okunamıyor");
    ui::hint("Düzeylerin hangi bitlere karşılık geldiği örnektir, üreticiye göre değişir.");
    ui::end_section();
    card("SsdCellEdu", "SSD elektrik kesilince neden silinmez?",
         "Bilgi, çevresi yalıtılmış bir katmanda hapsedilen elektronlardır. RAM'deki gibi sürekli tazelenmesi gerekmez, elektrik olmadan da uzun süre kalır. "
         "Bir hücreye daha çok bit sığdırmak için yük daha ince düzeylere ayrılır. Bu kapasiteyi artırır ama yazmayı yavaşlatır ve ömrü kısaltır.");
    part_list(scene, {InsidePart::ControlGate, InsidePart::ChargeTrap, InsidePart::TunnelOxide, InsidePart::Channel, InsidePart::Level});
}

} // namespace

void draw_inside_panel(const SystemSnapshot& snap, MotherboardScene& scene) {
    switch (scene.selected()) {
        case ComponentId::RamChip:       ram_chip(snap, scene); break;
        case ComponentId::RamBank:       ram_bank(scene); break;
        case ComponentId::RamCell:       ram_cell(scene); break;
        case ComponentId::SsdController: ssd_controller(snap, scene); break;
        case ComponentId::SsdNand:       ssd_nand(scene); break;
        case ComponentId::SsdBlock:      ssd_block(scene); break;
        case ComponentId::SsdCell:       ssd_cell(scene); break;
        default: break;
    }
}

void draw_inside_tooltip(const MotherboardScene& scene) {
    const InsidePart part = scene.hovered_inside();
    if (part == InsidePart::None) return;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(330.0f);
    if (scene.selected() == ComponentId::Ssd) {
        ui::heading("%s", part == InsidePart::NandPackage ? "NAND yongası" : "SSD denetleyicisi");
        ImGui::TextUnformatted(part == InsidePart::NandPackage ? "Verinin kalıcı durduğu yonga." : "Verinin nereye yazılacağına karar veren yonga.");
        ImGui::TextDisabled("İçine girmek için tıkla");
    } else {
        if (part == InsidePart::Bank) ui::heading("Bellek bankı: %s", bank_text(scene.dram(), scene.hovered_inside_index()).c_str());
        else ui::heading("%s", inside_name(part));
        ImGui::TextUnformatted(inside_text(part));
        const bool opens = part == InsidePart::Bank || part == InsidePart::NandPackage || part == InsidePart::NandBlock || part == InsidePart::Page;
        ImGui::TextDisabled("%s", opens ? "İçine girmek için tıkla" : part == InsidePart::Row ? "Satırı istemek için tıkla, hücresine inmek için bir daha tıkla"
                                        : part == InsidePart::Level ? "Bu düzeyi seçmek için tıkla" : "Panelde açıklaması için tıkla");
    }
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

} // namespace mb
