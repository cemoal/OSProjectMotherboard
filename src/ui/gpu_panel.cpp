#include "ui/gpu_panel.hpp"

#include "scene/gpu_live.hpp"
#include "ui/style.hpp"

#include "imgui.h"

#include <cstdio>
#include <string>

namespace mb {

namespace {

std::string text(const Metric& m, const char* fmt, const char* missing = "okunamıyor") {
    if (!m.valid) return missing;
    char buf[48];
    std::snprintf(buf, sizeof(buf), fmt, m.value);
    return buf;
}

bool busy(const Metric& m) { return m.valid && m.value >= 0.5f; }

void body(const char* s) {
    ImGui::PushStyleColor(ImGuiCol_Text, ui::color::kBody);
    ImGui::TextWrapped("%s", s);
    ImGui::PopStyleColor();
}

// One plain sentence per kind of work the exe gives the GPU right now
std::string describe_work(const GpuLive& g, const GpuSpec& spec) {
    const GpuTerms& t = gpu_terms(spec);
    std::string out;
    char line[192];
    auto add = [&](const Metric& m, const std::string& what) {
        if (!busy(m)) return;
        std::snprintf(line, sizeof(line), "%s (%%%.0f).", what.c_str(), m.value);
        if (!out.empty()) out += "\n";
        out += line;
    };
    const bool nv = spec.vendor == GpuVendor::Nvidia;
    add(g.exe_3d, std::string(t.units_to) + " çizim işi veriyor");
    add(g.exe_compute, std::string(t.units_in) + " hesaplama yaptırıyor");
    add(g.exe_dec, nv ? "NVDEC'e video çözdürüyor" : "Video birimine video çözdürüyor");
    add(g.exe_enc, nv ? "NVENC'e video kodlatıyor" : "Video birimine video kodlatıyor");
    add(g.exe_copy, spec.integrated() ? "Bellekte veri kopyalatıyor" : "RAM ile VRAM arasında veya VRAM içinde veri kopyalatıyor");
    add(g.exe_jpeg, "JPEG çözücüyü kullanıyor");
    add(g.exe_ofa, "Optik akış birimini kullanıyor");
    if (out.empty()) out = "Son ölçümde GPU'ya iş vermedi.";
    if (g.exe_vram.valid && g.exe_vram.value >= 1.0f) {
        std::snprintf(line, sizeof(line), spec.integrated() ? "\nGPU belleğinde %.0f MB yer tutuyor." : "\nVRAM'de %.0f MB yer tutuyor.",
                      g.exe_vram.value);
        out += line;
    }
    return out;
}

std::string block_text(GpuBlock b, const GpuSpec& s) {
    const GpuTerms& t = gpu_terms(s);
    const std::string unit = t.unit, cluster = t.cluster;
    const bool nv = s.style == GpuUnitStyle::NvidiaSm, amd = s.style == GpuUnitStyle::AmdCu, xe = s.style == GpuUnitStyle::IntelXe,
               eu = s.style == GpuUnitStyle::IntelEu;
    char buf[160];
    switch (b) {
        case GpuBlock::PcieHost:
            return s.integrated()
                ? "GPU'nun işlemci içindeki bağlantısı. Komutlar ve veriler PCIe'ye çıkmadan buradan geçer."
                : "Kartın anakarta açılan kapısı. İşlemcinin hazırladığı komutlar, dokular ve modeller buradan girer, "
                  "geri istenen sonuçlar buradan çıkar.";
        case GpuBlock::Amp:
            return "Kartın önündeki RISC-V işlemci. Aynı anda kartı kullanan uygulamaların sırasını düzenler, "
                   "bu işi işlemciden devralır.";
        case GpuBlock::GigaThread:
            return std::string("İş dağıtıcı. Gelen işi parçalara böler ve boş ") + t.units_to + " yollar.";
        case GpuBlock::Raster:
            return "Üçgenlerin ekranda hangi piksellere denk geldiğini bulur. Yalnızca çizimde çalışır, hesaplama "
                   "işlerinde atlanır. Burada her " + cluster + " için bir tane çizilir.";
        case GpuBlock::Sm:
            return "Asıl işi yapan birim. İşlemci çekirdeğine en çok benzeyen parça budur, ama tek bir işi hızlı bitirmek "
                   "yerine aynı komutu çok sayıda veriye birden uygular.";
        case GpuBlock::Rop:
            return "Hesaplanan pikselleri birleştirip görüntüye yazar: derinlik testi, saydamlık ve kenar yumuşatma burada biter.";
        case GpuBlock::L2:
            if (s.integrated() && s.vendor == GpuVendor::Intel) {
                return "GPU'nun bütün birimlerinin ortak önbelleği. Intel buna kuşağa göre L3 ya da L2 der. İşlemcinin L3 önbelleğiyle "
                       "karıştırma. Burada bulunan veri için sistem RAM'ine gidilmez.";
            }
            return std::string("Bütün ") + t.clusters_gen + " ortak önbelleği. Burada bulunan veri için " +
                   (s.l3_mb > 0 ? "Infinity Cache'e ve belleğe gidilmez." : s.integrated() ? "sistem RAM'ine gidilmez." : "VRAM'e gidilmez.");
        case GpuBlock::L3:
            return "L2 ile VRAM arasındaki büyük önbellek. Burada bulunan veri VRAM'den yeniden okunmaz, "
                   "bu yüzden dar bir bellek yolu daha uzun süre yeter.";
        case GpuBlock::MemController:
            if (s.integrated()) return "Tümleşik GPU'nun kendi belleği yoktur. İşlemcinin bellek denetleyicisini kullanır ve sistem RAM'ini paylaşır.";
            if (s.bus_bits > 0) std::snprintf(buf, sizeof(buf), "VRAM ile konuşan denetleyiciler, toplam %d bit. ", s.bus_bits);
            else std::snprintf(buf, sizeof(buf), "VRAM ile konuşan denetleyiciler. Bu kartın yol genişliği okunamadı, çizilen sayı semboliktir. ");
            return std::string(buf) + "Buradaki yüzde, belleğin okunduğu veya yazıldığı sürenin payıdır. Dolulukla karıştırma.";
        case GpuBlock::Vram:
            if (s.slow_vram_mb > 0) {
                return "Kartın kendi belleği. GTX 970'te ikiye bölünmüştür: 3,5 GB'lık bölüm 196 GB/s, kalan 0,5 GB yalnızca 28 GB/s hızla "
                       "çalışır. Kart önce hızlı bölümü doldurur. Bölümlerin doluluğu ayrı okunamaz, koyu sarı yonga yavaş bölümü gösterir.";
            }
            return "Kartın kendi belleği. Dokular, modeller ve görüntüler burada durur. Adresler yongalara dağıtıldığı için "
                   "hepsi aynı dolulukta çizilir, yonga başına doluluk okunamaz.";
        case GpuBlock::Nvenc:
            return std::string("Görüntüyü videoya sıkıştıran ayrı devre. Ekran kaydı ve yayın buradan geçer, ") + t.units_acc + " pek yormaz.";
        case GpuBlock::Nvdec:
            return "Sıkıştırılmış videoyu açan ayrı devre. Tarayıcıda video izlerken çalışan birim genellikle budur.";
        case GpuBlock::Jpeg:
            return "JPEG resimleri açan ayrı devre.";
        case GpuBlock::Ofa:
            return "İki kare arasında neyin nereye gittiğini bulur. Video işlemede ve kare üretiminde kullanılabilir.";
        case GpuBlock::Copy:
            return std::string(t.units_acc) + " meşgul etmeden bellekte veri taşır." +
                   (nv ? " Windows bunu yalnızca exe bazında verir, kartın toplamı okunamaz." : "");
        case GpuBlock::Scheduler:
            if (nv) return "Her bölümde bir tane vardır. İş parçacıklarını 32'lik gruplar (warp) halinde tutar ve her saat "
                           "adımında hazır olan gruba bir komut verir.";
            if (amd) return "Her SIMD biriminin kendi zamanlayıcısı vardır. İş parçacıklarını 32'lik ya da 64'lük gruplar "
                            "(wavefront) halinde tutar ve hazır olan gruba komut verir.";
            if (eu) return "EU birkaç iş parçacığını aynı anda hazır tutar. Bu parça, verisi hazır olanları seçip komutlarını hesap hatlarına gönderir.";
            return "Hazır olan iş parçacığı grubunu seçer ve ona bir komut verir.";
        case GpuBlock::RegisterFile:
            return std::string(s.sm_sizes_known ? "Bölüm başına 64 KB, SM başına 256 KB. " : "") +
                   "İşlemci çekirdeğindekinden çok daha büyüktür, çünkü çok sayıda iş parçacığının ara değerleri burada bekler.";
        case GpuBlock::Cuda:
            if (nv) {
                if (s.lanes > 0) std::snprintf(buf, sizeof(buf), "SM'de %d, bölüm başına %d tane. ", s.lanes, s.lanes / 4);
                else buf[0] = '\0';
                return std::string(buf) + "Her biri bir ondalıklı (FP32) ya da tamsayı (INT32) işlem yapar. "
                                          "Bir gruptaki iş parçacıkları aynı komutu farklı verilerle yürütür.";
            }
            if (amd) return "CU'da iki SIMD32 birimi, toplam 64 akış işlemcisi vardır. Her SIMD aynı komutu 32 veriye birden uygular.";
            if (xe) {
                if (s.xmx > 0) std::snprintf(buf, sizeof(buf), "Her Xe çekirdeğinde %d vektör motoru (XVE) vardır. ", s.xmx);
                else std::snprintf(buf, sizeof(buf), "Vektör motorları (XVE). Bu modeldeki sayısı bilinmiyor, çizim semboliktir. ");
                return std::string(buf) + "Her motor aynı komutu birden çok veriye uygular.";
            }
            if (eu) return "EU'nun hesap yapan kısmı. Üretici her EU'yu 8 gölgeleme birimi sayar. Aynı komutu birden çok veriye birlikte uygular.";
            return "Aynı komutu çok sayıda veriye birden uygulayan hesap hatları. Bu modeldeki sayısı bilinmiyor, çizilen sayı semboliktir.";
        case GpuBlock::Tensor:
            if (amd) return "Matris çarpımı için özel birim, CU'da iki tane. Yapay zeka modelleri ve görüntü yükseltme bunu kullanır.";
            if (xe) return "Matris motorları (XMX). Yapay zeka modelleri ve XeSS bunları kullanır.";
            return "Matris çarpımı için özel birim, SM'de dört tane. DLSS ve yapay zeka modelleri bunu kullanır.";
        case GpuBlock::LoadStore:
            return "Yazmaçlarla L1 arasında veri taşır.";
        case GpuBlock::Sfu:
            return amd ? "Bütün grup için aynı olan değerleri bir kez hesaplar: adresler, döngü sayaçları ve dallanma kararları."
                       : "Sinüs, karekök ve bölme gibi özel işlevleri hesaplar.";
        case GpuBlock::L1:
            if (amd) return "L0, CU'nun en yakın önbelleğidir. LDS ise iş parçacıklarının birbirine veri bıraktığı paylaşılan alandır.";
            if (eu) return "Bu bellek EU'nun içinde değildir. Aynı subslice'taki EU'lar onu ortak kullanır.";
            return std::string(s.sm_sizes_known ? "SM'nin kendi 128 KB belleği. " : "Birimin kendi yakın belleği. ") +
                   "Bir bölümü önbellek, bir bölümü iş parçacıklarının paylaştığı alan olur.";
        case GpuBlock::Texture:
            if (eu) return "Kaplama resimlerinden renk okur ve yumuşatır. EU'nun içinde değildir, aynı subslice'taki EU'lar onu ortak kullanır.";
            return std::string(s.textures > 0 ? unit + (s.textures == 8 ? " başına sekiz tane. " : " başına dört tane. ") : "") + "Kaplama resimlerinden renk okur ve yumuşatır.";
        case GpuBlock::RtCore:
            return "Işın izleme birimi, " + unit + " başına bir tane. Bir ışının sahnede hangi üçgene çarptığını bulur.";
        default: return "";
    }
}

// Live value of a block, empty when nothing about it can be read
std::string block_value(GpuBlock b, const GpuLive& g, const GpuSpec& spec) {
    auto pair = [&](const Metric& card, const Metric& exe) {
        std::string s = (spec.integrated() ? "GPU " : "Kart ") + text(card, "%%%.0f");
        if (g.has_exe) s += ", exe " + text(exe, "%%%.0f", g.exe_pending ? "ölçülüyor" : "okunamıyor");
        return s;
    };
    switch (b) {
        case GpuBlock::PcieHost:
            if (spec.integrated()) return "";
            return "Giren " + text(g.card_rx, "%.0f MB/s") + ", çıkan " + text(g.card_tx, "%.0f MB/s");
        case GpuBlock::Sm:            return pair(g.card_sm, g.exe_sm);
        case GpuBlock::MemController: return g.card_mem.valid ? "Kart " + text(g.card_mem, "%%%.0f") + " meşgul" : "";
        case GpuBlock::Vram: {
            std::string s = "Kart " + text(g.card_vram, "%.0f MB");
            if (g.has_exe) s += ", exe " + text(g.exe_vram, "%.0f MB");
            return s;
        }
        case GpuBlock::Nvenc:         return pair(g.card_enc, g.exe_enc);
        case GpuBlock::Nvdec:         return pair(g.card_dec, g.exe_dec);
        case GpuBlock::Jpeg:          return pair(g.card_jpeg, g.exe_jpeg);
        case GpuBlock::Ofa:           return pair(g.card_ofa, g.exe_ofa);
        case GpuBlock::Copy:
            if (g.card_copy.valid) return pair(g.card_copy, g.exe_copy);
            return g.has_exe ? "Exe " + text(g.exe_copy, "%%%.0f", g.exe_pending ? "ölçülüyor" : "okunamıyor")
                             : "Görmek için bir exe seç";
        default: return "";
    }
}

void draw_block_card(GpuBlock b, const GpuLive& g, const GpuSpec& spec) {
    if (b == GpuBlock::None) return;
    ui::begin_section("GpuBlock");
    ui::heading("%s", gpu_block_name(b, spec));
    const std::string value = block_value(b, g, spec);
    if (!value.empty()) ImGui::TextUnformatted(value.c_str());
    else ImGui::TextColored(ui::color::kUnmeasured, "Bu birim ayrı ölçülemiyor");
    body(block_text(b, spec).c_str());
    ui::end_section();
}

void cell(const Metric& m, const char* fmt, const char* missing) {
    ImGui::TableNextColumn();
    if (m.valid) ImGui::TextColored(m.value >= 0.5f ? ui::color::kText : ui::color::kDim, fmt, m.value);
    else ImGui::TextColored(ui::color::kUnmeasured, "%s", missing);
}

void source_line(const GpuLive& g) {
    const ValueSource s = g.has_exe ? g.exe_source : g.card_source;
    if (s == ValueSource::Simulated) ImGui::TextColored(ui::color::kEstimated, "simülasyon, ölçüm değil");
}

// Structure of the chip with the origin of every number. Unknown parts are named as symbolic.
void draw_spec_section(const GpuState& gpu) {
    const GpuSpec& s = gpu.spec;
    const GpuTerms& t = gpu_terms(s);
    ui::begin_section("GpuSpec");
    if (s.chip.empty()) ui::heading("Yonganın yapısı");
    else ui::heading("Yonganın yapısı (%s)", s.chip.c_str());
    ui::kv_row("Üretici", "%s, %s", gpu_vendor_name(s.vendor), s.integrated() ? "tümleşik" : "ayrı kart");
    if (s.units_known) ui::kv_row(t.unit, "%d", s.units);
    else ui::kv_row(t.unit, "okunamıyor, %d kare sembolik", s.units);
    if (s.clusters_known) ui::kv_row(t.cluster, "%d", s.clusters);
    else ui::kv_row(t.cluster, "okunamıyor, %d grup sembolik", s.clusters);
    if (s.units_known && s.lanes > 0) {
        ui::kv_row(s.vendor == GpuVendor::Nvidia ? "CUDA çekirdeği" : s.vendor == GpuVendor::Intel ? "Gölgeleme birimi" : "Akış işlemcisi", "%d", s.units * s.lanes);
    } else if (s.units_known && s.xmx > 0) {
        if (s.has_ai) ui::kv_row("Motorlar", "%d XVE, %d XMX", s.units * s.xmx, s.units * s.xmx);
        else ui::kv_row("Motorlar", "%d XVE", s.units * s.xmx);
    }
    const char* l2 = s.integrated() && s.vendor == GpuVendor::Intel ? "Ortak önbellek" : "L2";
    if (s.l2_kb >= 1024) ui::kv_row(l2, "%.4g MB", static_cast<float>(s.l2_kb) / 1024.0f);
    else if (s.l2_kb > 0) ui::kv_row(l2, "%d KB", s.l2_kb);
    else ui::kv_row(l2, "boyutu bilinmiyor");
    if (s.l3_mb > 0) ui::kv_row("Infinity Cache", "%d MB", s.l3_mb);
    if (s.integrated()) ui::kv_row("Bellek", "sistem RAM'i, işlemciyle ortak");
    else if (s.bus_bits > 0) {
        std::string bus = std::to_string(s.bus_bits) + " bit";
        if (!s.vram_type.empty()) bus += " " + s.vram_type;
        if (s.max_mem_gb_s > 0) bus += ", en çok " + std::to_string(s.max_mem_gb_s) + " GB/s";
        ui::kv_row("Bellek yolu", "%s", bus.c_str());
    } else ui::kv_row("Bellek yolu", "okunamıyor, %d yonga sembolik", s.mem_channels());

    if (s.slow_vram_mb > 0) ui::kv_row("Bellek hızı", "3,5 GB: 196 GB/s, son 0,5 GB: 28 GB/s");

    std::string note;
    if (s.source == GpuSpecSource::Published) note = std::string("Sayıların kaynağı: ") + s.reference + ".";
    else if (s.source == GpuSpecSource::Driver) note = "Bilinen sayılar bu kartın sürücüsünden okundu.";
    else note = "Genel gösterim: bu modelin iç yapısı bilinmiyor. Kare sayıları semboliktir, ölçümler yine bu GPU'ya aittir.";
    if (s.source != GpuSpecSource::Generic && s.symbolic()) note += " Okunamayanlar sembolik çizilir.";
    if (s.units_off > 0) {
        note += " Tam yongadaki " + std::to_string(s.units_drawn()) + " birimden " + std::to_string(s.units_off) +
                " tanesi bu kartta kapalı. Koyu karelerin yeri temsilidir.";
    }
    note += " Blokların yerleşimi şematiktir.";
    ui::hint(note.c_str());
    ui::end_section();
}

} // namespace

void draw_gpu_panel(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& telemetry, const ProcessUsage& usage,
                    const float* history, int history_len, int history_offset) {
    const GpuLive g = make_gpu_live(snap, usage);
    const GpuState& gpu = snap.gpu;
    const GpuDetail& d = gpu.detail;
    const GpuSpec& spec = gpu.spec;
    const GpuTerms& t = gpu_terms(spec);
    const char* whole = spec.integrated() ? "GPU" : "Kart";

    if (snap.gpus.size() > 1) {
        ui::begin_section("GpuPick");
        ui::heading("Bu makinede %zu GPU var", snap.gpus.size());
        for (int i = 0; i < static_cast<int>(snap.gpus.size()); ++i) {
            const GpuState& other = snap.gpus[static_cast<size_t>(i)];
            const std::string label = other.model + (other.integrated() ? " (tümleşik)" : "") + "##gpu" + std::to_string(i);
            if (ImGui::Selectable(label.c_str(), i == snap.gpu_index) && i != snap.gpu_index) telemetry.select_gpu(i);
        }
        ui::hint("Bir exe'nin GPU yüzdesi bütün GPU'ların toplamı olabilir.");
        ui::end_section();
    }
    if (!gpu.exists()) {
        ui::begin_section("GpuNone");
        ui::heading("Ekran kartı bulunamadı");
        body("İşletim sistemi bu makinede bir GPU bildirmiyor. Yuva boş çizilir ve değer gösterilmez.");
        ui::end_section();
        return;
    }

    ui::begin_section("GpuWork");
    if (g.has_exe) {
        ui::heading("%s GPU'da ne yapıyor?", g.exe.c_str());
        body(g.exe_pending ? "Ölçülüyor..." : !usage.gpu_pct.valid ? "Bu exe'nin GPU kullanımı okunamadı." : describe_work(g, spec).c_str());
    } else {
        ui::heading("GPU'da neler dönüyor?");
        body("Aşağıdaki değerler GPU'nun tamamına ait. Tek bir programın payını görmek için yukarıdan bir exe seç.");
    }
    source_line(g);
    ImGui::Spacing();

    if (ImGui::BeginTable("GpuEngines", 3, ImGuiTableFlags_NoPadOuterX)) {
        ImGui::TableSetupColumn("unit", ImGuiTableColumnFlags_WidthStretch, 1.9f);
        ImGui::TableSetupColumn("card", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("exe", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ui::push_small();
        ImGui::TableNextColumn(); ImGui::TextDisabled("Birim");
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", whole);
        ImGui::TableNextColumn(); ImGui::TextDisabled("Bu exe");
        ui::pop();
        const char* none = !g.has_exe ? "-" : g.exe_pending ? "..." : "yok";
        auto row = [&](const char* name, GpuBlock block, const Metric& card, const Metric& exe, const char* fmt, const char* tip) {
            ImGui::TableNextColumn();
            if (ImGui::Selectable(name, scene.selected_gpu_block() == block)) {
                scene.set_selected_gpu_block(scene.selected_gpu_block() == block ? GpuBlock::None : block);
            }
            if (tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
            cell(card, fmt, "yok");
            cell(exe, fmt, none);
        };
        row(t.units, GpuBlock::Sm, g.card_sm, g.exe_sm, "%%%.0f",
            "GPU: en az bir işin çalıştığı sürenin payı. Kaç birimin dolu olduğunu göstermez.\n"
            "Exe: 3D ve hesaplama motorlarından yoğun olanı. İki sayı farklı kaynaktan geldiği için birebir tutmayabilir.");
        row("Video çözücü", GpuBlock::Nvdec, g.card_dec, g.exe_dec, "%%%.0f", nullptr);
        row("Video kodlayıcı", GpuBlock::Nvenc, g.card_enc, g.exe_enc, "%%%.0f", nullptr);
        row("Kopyalama", GpuBlock::Copy, g.card_copy, g.exe_copy, "%%%.0f",
            g.card_copy.valid ? nullptr : "Sürücü kartın toplamını vermiyor, yalnızca exe bazında okunur.");
        if (spec.has_jpeg_ofa) row("JPEG çözücü", GpuBlock::Jpeg, g.card_jpeg, g.exe_jpeg, "%%%.0f", nullptr);
        if (spec.has_jpeg_ofa) row("Optik akış", GpuBlock::Ofa, g.card_ofa, g.exe_ofa, "%%%.0f", nullptr);
        if (!spec.integrated()) row("Bellek trafiği", GpuBlock::MemController, g.card_mem, Metric{}, "%%%.0f",
            "VRAM'in okunduğu veya yazıldığı sürenin payı. Exe bazında okunamaz.");
        row(spec.integrated() ? "Paylaşılan RAM" : "VRAM", spec.integrated() ? GpuBlock::MemController : GpuBlock::Vram, g.card_vram, g.exe_vram, "%.0f MB", nullptr);
        ImGui::EndTable();
    }
    if (g.has_exe) {
        ImGui::TextColored(ui::color::kGpu, "Parlak");
        ImGui::SameLine(0.0f, 5.0f);
        ImGui::TextDisabled("bu exe,");
        ImGui::SameLine(0.0f, 5.0f);
        ImGui::TextColored(ImVec4(0.66f, 0.42f, 0.37f, 1.0f), "koyu");
        ImGui::SameLine(0.0f, 5.0f);
        ImGui::TextDisabled("diğer programlar");
    }
    ui::end_section();

    draw_block_card(scene.selected_gpu_block(), g, spec);

    ui::begin_section("GpuEnter");
    if (ImGui::Button(t.unit_into, ImVec2(-1.0f, 0.0f))) scene.focus_gpu_sm(scene.selected_gpu_sm());
    ui::hint("Yongadaki bir kareye tıklayarak da girebilirsin.");
    ui::end_section();

    ui::begin_section("GpuCard");
    ui::area_graph(spec.integrated() ? "GPU kullanımı" : "Kart kullanımı", text({gpu.has_usage, gpu.usage_pct}, "%%%.0f").c_str(), history, history_len,
                   history_offset, 100.0f, ui::color::kGpu, 56.0f);
    ImGui::Spacing();
    ui::meter(gpu.vram_total_mb > 0 ? static_cast<float>(gpu.vram_used_mb) / static_cast<float>(gpu.vram_total_mb) : 0.0f,
              spec.integrated() ? "Paylaşılan RAM" : "VRAM",
              (text({gpu.has_vram_used, static_cast<float>(gpu.vram_used_mb)}, "%.0f") + " / " +
               text({gpu.vram_total_mb > 0, static_cast<float>(gpu.vram_total_mb)}, "%.0f MB")).c_str(), ui::color::kGpu);
    ImGui::Spacing();
    if (!spec.integrated()) {
        ui::kv_row("PCIe trafiği", "giren %s, çıkan %s", text(d.pcie_rx_mb_s, "%.0f MB/s").c_str(), text(d.pcie_tx_mb_s, "%.0f MB/s").c_str());
        ui::kv_row("PCIe hattı", "%s", gpu.pcie_link.empty() ? "okunamıyor" : gpu.pcie_link.c_str());
    }
    ui::kv_row("Çekirdek saati", "%s", text({gpu.has_clock, static_cast<float>(gpu.clock_mhz)}, "%.0f MHz").c_str());
    ui::kv_row("Bellek saati", "%s", text(d.mem_clock_mhz, "%.0f MHz").c_str());
    ui::kv_row("Video saati", "%s", text(d.video_clock_mhz, "%.0f MHz").c_str());
    ui::kv_row("Sıcaklık", "%s", text({gpu.has_temp, gpu.temp_c}, "%.0f °C").c_str());
    std::string power = text({gpu.has_power, gpu.power_watts}, "%.0f W");
    if (gpu.has_power && d.power_limit_w.valid) power += text(d.power_limit_w, ", sınır %.0f W");
    ui::kv_row("Güç", "%s", power.c_str());
    std::string fan = text({gpu.has_fan_pct, gpu.fan_pct}, "%%%.0f");
    if (gpu.has_fan_rpm) fan += text({true, static_cast<float>(gpu.fan_rpm)}, ", %.0f RPM");
    if (!spec.integrated()) ui::kv_row("Fan", "%s", fan.c_str());
    const bool live = gpu.has_usage || gpu.has_temp || gpu.has_vram_used;
    ui::kv_row("Veri kaynağı", "%s", gpu.simulated ? "tahmini (simülasyon)"
                                     : live         ? (gpu.source + ", canlı").c_str()
                                                    : "canlı değer okunamıyor");
    ui::end_section();

    draw_spec_section(gpu);
}

void draw_gpu_sm_panel(const SystemSnapshot& snap, MotherboardScene& scene, const ProcessUsage& usage) {
    const GpuLive g = make_gpu_live(snap, usage);
    const GpuSpec& spec = snap.gpu.spec;
    const GpuTerms& t = gpu_terms(spec);

    ui::begin_section("SmLive");
    if (spec.units_known) ui::heading("%s, toplam %d taneden biri", t.unit, spec.units);
    else ui::heading("%s, sayısı bilinmiyor", t.unit);
    ui::kv_row("Kullanım", "%s", block_value(GpuBlock::Sm, g, spec).c_str());
    source_line(g);
    ui::hint("Bu değer bütün birimlerin ortak ölçümüdür. Tek bir birimin ya da içindeki parçaların payı okunamaz.");
    if (spec.style == GpuUnitStyle::Generic) {
        ui::hint("Genel gösterim: bu mimarinin birim yapısı bilinmiyor. Yalnızca her GPU'da bulunan parçalar çizilir.");
    }
    ui::end_section();

    draw_block_card(scene.selected_gpu_block(), g, spec);

    ui::begin_section("SmUnits");
    ui::heading("Birimin parçaları");
    ui::hint("Açıklaması için bir parça seç ya da 3D'de tıkla.");
    ImGui::Spacing();
    for (GpuBlock b : {GpuBlock::Scheduler, GpuBlock::RegisterFile, GpuBlock::Cuda, GpuBlock::Tensor, GpuBlock::LoadStore,
                       GpuBlock::Sfu, GpuBlock::L1, GpuBlock::Texture, GpuBlock::RtCore}) {
        if (!scene.gpu_unit_has(b)) continue;
        const bool sel = scene.selected_gpu_block() == b;
        if (ImGui::Selectable(gpu_block_name(b, spec), sel)) scene.set_selected_gpu_block(sel ? GpuBlock::None : b);
    }
    ui::end_section();

    ui::begin_section("SmVsCpu");
    ui::heading("CPU çekirdeğinden farkı");
    body("CPU çekirdeği bir iki iş parçacığını olabildiğince hızlı bitirir. GPU'nun hesap birimi ise aynı komutu çok sayıda "
         "veriye birden uygular ve veri bekleyen grubu bırakıp hazır olana geçer. Tek bir iş yavaş, binlerce benzer iş çok hızlı biter.");
    ui::end_section();
}

void draw_gpu_tooltip(const SystemSnapshot& snap, const MotherboardScene& scene, const ProcessUsage& usage) {
    const GpuBlock b = scene.hovered_gpu_block();
    if (b == GpuBlock::None) return;
    const std::string value = block_value(b, make_gpu_live(snap, usage), snap.gpu.spec);
    ImGui::BeginTooltip();
    ui::heading("%s", gpu_block_name(b, snap.gpu.spec));
    if (!value.empty()) ImGui::TextUnformatted(value.c_str());
    else ImGui::TextColored(ui::color::kUnmeasured, "Ayrı ölçülemiyor");
    ImGui::TextDisabled("%s", b == GpuBlock::Sm ? "İçine girmek için tıkla" : "Açıklaması için tıkla");
    ImGui::EndTooltip();
}

} // namespace mb
