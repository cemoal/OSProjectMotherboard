#include "ui/logic_panel.hpp"

#include "ui/style.hpp"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace mb {

namespace {
constexpr const char* kRegisterNames[4] = {"RAX", "RBX", "RIP", "RSP"};
}

void draw_logic_panel(const SystemSnapshot& snap, MotherboardScene& scene) {
    using ui::draw_info_card;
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
            sim.evaluate();
        }
    };

    switch (scene.selected()) {
        case ComponentId::AluInternals: {
            auto& sim = scene.logic_sim_mut();

            ui::begin_section("AluCtrlCard");
            ImGui::Checkbox("Saati elle ilerlet", &sim.manual_mode);
            ImGui::SameLine();
            if (ImGui::Button("Bir çevrim ilerlet")) {
                scene.step_logic();
            }

            // Operation selector
            const AluOp ops[6] = {AluOp::Add, AluOp::Sub, AluOp::And, AluOp::Or, AluOp::Xor, AluOp::Shl};
            const char* op_short[6] = {"ADD", "SUB", "AND", "OR", "XOR", "SHL"};
            for (int i = 0; i < 6; ++i) {
                bool sel = (sim.op == ops[i]);
                if (ui::toggle_button(op_short[i], sel)) {
                    sim.op = ops[i];
                    sim.manual_mode = true;
                    sim.evaluate();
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
                        sim.evaluate();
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
            if (sim.op == AluOp::Sub) {
                ui::hint(sim.flag_carry ? "Çıkarma, B'nin tersi ile 1'i toplar. Son elde 0 çıktı, yani ödünç alındı: x86'da CF=1."
                                        : "Çıkarma, B'nin tersi ile 1'i toplar. Son elde 1 çıktı, yani ödünç yok: x86'da CF=0.");
            } else if (sim.op == AluOp::Shl) {
                ui::hint("CF dışarı kayan bittir. OF, işaret biti değiştiyse 1 olur.");
            }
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

            draw_info_card("AluIntEdu", "ALU nasıl çalışır?",
                "A ve B aynı anda toplayıcıya, mantık birimine (AND, OR, XOR) ve kaydırıcıya girer. Hepsi birer sonuç "
                "üretir, kontrol birimi MUX ile istenen sonucu seçer. Bayraklar da bu sonuçtan çıkar: ZF sıfır, SF işaret "
                "biti, CF işaretsiz taşma, OF işaretli taşma.\n\n"
                "Bu 4 bitlik örnekte elde bir toplayıcıdan ötekine sırayla geçer (ripple carry). 64 bitte bu yol çok "
                "uzun olurdu. Gerçek işlemciler eldeleri önceden, ağaç biçiminde hesaplar (carry lookahead, parallel "
                "prefix). Sonuç aynıdır, yalnızca bekleme kısalır.");
            break;
        }
        case ComponentId::MmuInternals: {
            auto& m = scene.mmu_sim_mut();

            // 1. Target .exe Process Selector + Scenario Triggers
            ui::begin_section("MmuCtrlCard");
            ImGui::Checkbox("Senaryoyu elle seç", &m.manual_mode);
            ui::hint("Elle seçmezsen örnekler sırayla gelir. Sayfa hatası örneği yalnızca sistemde sayfa hatası oluyorsa, "
                     "diskten okuma örneği de yalnızca diskten sayfa okunuyorsa çıkar.");
            if (const char* missing = missing_text(snap)) {
                ui::kv_row("Sayfa hatası", "%s", missing);
            } else {
                ui::kv_row("Sayfa hatası", "%llu /s (bütün sistem)", static_cast<unsigned long long>(snap.ram.page_faults_per_sec));
                ui::metric_row("Diskten okunan", snap.ram.hard_faults_per_sec, "%.1f /s");
            }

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
            sc_btn("TLB hit", MmuScenario::TlbHit);
            ImGui::SameLine(0.0f, 5.0f);
            sc_btn("TLB miss", MmuScenario::TlbMiss);
            sc_btn("Sayfa hatası, RAM'de", MmuScenario::SoftFault);
            ImGui::SameLine(0.0f, 5.0f);
            sc_btn("Diskten", MmuScenario::HardFault);
            const char* what = "Çeviri TLB'de hazır. Ek bekleme yok denecek kadar azdır.";
            if (m.scenario == MmuScenario::TlbMiss) what = "Donanım sayfa tablolarını kendisi okur, işletim sistemi karışmaz. Tablolar önbellekteyse onlarca çevrim sürer.";
            if (m.scenario == MmuScenario::SoftFault) what = "Tabloda geçerli kayıt yok ama disk gerekmez: sayfa zaten RAM'dedir ya da sıfırlanmış boş bir sayfa verilir. Genelde mikrosaniye sürer.";
            if (m.scenario == MmuScenario::HardFault) what = "Sayfa diskten gelir. SSD'de kabaca 100 mikrosaniye, HDD'de milisaniyeler sürer. Bu sırada iş parçacığı uyur, çekirdek başka iş yapar.";
            ui::hint(what);
            ImGui::Spacing();
            if (ImGui::SmallButton("Bu exe'yi 3D RAM'de göster")) {
                scene.set_highlighted_process(m.process_index);
                scene.focus_component(ComponentId::Ram);
            }
            ui::end_section();

            // 2. Live 48-Bit Virtual → Physical Address Breakdown
            ui::begin_section("MmuAddrCard");
            ui::heading("48 bit adres çevirisi");
            ImGui::TextColored(ui::color::kUnmeasured, "Sembolik: adresler üretilmiştir");
            ui::kv_row("Süreç", "%s (PID %u)", m.process_name.c_str(), m.pid);
            ui::kv_row("CR3 tabanı", "0x%012llX", static_cast<unsigned long long>(m.cr3_phys));
            ui::kv_row("Sanal adres", "0x%012llX", static_cast<unsigned long long>(m.virtual_addr));
            ui::kv_row("Tablo yolu", "PML4[%u] PDPT[%u] PD[%u] PT[%u]",
                   m.pml4_idx, m.pdpt_idx, m.pd_idx, m.pt_idx);
            ui::kv_row("Ofset (12 bit)", "0x%03X (4 KB sayfa)", m.page_offset);
            ui::kv_row("PTE Present", "%s", m.page_present ? "P=1, kayıt geçerli" : "P=0, işletim sistemi çağrılır");
            ui::kv_row("Fiziksel adres", "0x%012llX (blok #%d)",
                   static_cast<unsigned long long>(m.phys_addr), m.ram_block_idx);
            ui::end_section();

            // 3. Per-Node Educational Card when clicking any 3D block (0..7)
            const char* node_title = "Sanal bellek nasıl çalışır?";
            const char* node_body =
                "Her süreç kendi sanal adres uzayında çalışır. MMU önce TLB'ye bakar. Çeviri orada yoksa sayfa tablolarını "
                "dört basamakta dolaşır (PML4, PDPT, PD, PT). Son kayıtta Present biti 0 ise bir #PF istisnası oluşur ve "
                "işletim sistemi devreye girer.\n\n"
                "Sayfa hatası bir arıza değildir ve çoğu diske hiç gitmez: yeni ayrılan bellek ilk dokunuşta verilir, "
                "ortak kütüphaneler ve dosya önbelleği zaten RAM'dedir.";
            switch (m.selected_node) {
                case 0:
                    node_title = "Sanal adres (48 bit)";
                    node_body = "Adres beş parçaya bölünür: PML4, PDPT, PD ve PT için dokuzar bit, sayfa içi konum için 12 bit (4 KB). Bazı yeni sunucu işlemcileri beşinci bir basamakla 57 bit de kullanabilir.";
                    break;
                case 1:
                    node_title = "TLB (çeviri önbelleği)";
                    node_body = "Son kullanılan sanal ve fiziksel sayfa eşlerini tutar. Programlar kısa sürede aynı sayfalara döndüğü için çoğu erişim burada biter. Büyük ve dağınık belleğe rastgele erişen programlarda ise TLB miss belirgin yavaşlık yapar.";
                    break;
                case 2:
                    node_title = "PML4 ve CR3";
                    node_body = "Çekirdeğin CR3 yazmacı, çalışan sürecin kök tablosunu gösterir. Başka bir sürece geçilince CR3 değişir. Aynı sürecin iş parçacıkları arasında geçilirken değişmez, çünkü adres uzayı ortaktır.";
                    break;
                case 3:
                case 4:
                    node_title = "PDPT ve PD (ara basamaklar)";
                    node_body = "Ağaç yapısı sayesinde kullanılmayan adres aralıkları için tablo tutulmaz. Büyük sayfalarda (2 MB veya 1 GB) dolaşma bu basamaklarda biter ve TLB daha geniş alan kapsar.";
                    break;
                case 5:
                    node_title = "PT ve PTE";
                    node_body = "Son kayıt, fiziksel çerçeve numarasını ve izinleri tutar (yazma, kullanıcı, çalıştırma yasağı, Present). P=0 ya da yasak bir erişim #PF üretir. Bu bir kesme değil istisnadır: dışarıdan gelmez, o anki komut yol açar.";
                    break;
                case 6:
                    node_title = "Fiziksel çerçeve (4 KB)";
                    node_body = "Sayfanın RAM'de durduğu yer. Fiziksel adres = (çerçeve numarası << 12) | sayfa içi konum.";
                    break;
                case 7:
                    node_title = "Disk (exe dosyası veya sayfa dosyası)";
                    node_body = "Yalnızca sayfa RAM'in hiçbir yerinde yoksa gerekir. İşletim sistemi okumayı başlatır, iş parçacığını uyutur ve çekirdeği başkasına verir. Veri DMA ile gelince kaydı P=1 yapar ve komut baştan çalışır.";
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
                scene.step_logic();
            }
            for (int r = 0; r < 4; ++r) {
                uint8_t v = sim.regs[r];
                ui::kv_row(kRegisterNames[r], "0x%02X   %d%d%d%d %d%d%d%d", v,
                       (v >> 7) & 1, (v >> 6) & 1, (v >> 5) & 1, (v >> 4) & 1,
                       (v >> 3) & 1, (v >> 2) & 1, (v >> 1) & 1, v & 1);
            }
            ui::hint("Bir bit hücresinin kapılarını görmek için 3D'de hücreye tıkla.");
            if (ImGui::Button("RAX, bit 0: flip-flop kapıları")) {
                scene.focus_flip_flop(0, 0);
            }
            ui::end_section();

            draw_info_card("RegIntEdu", "Yazmaçlar ve flip-flop",
                "Bu örnekte her bit, saatin yükselen kenarında D girişini alan bir flip-flop'tur. Bütün bitler aynı "
                "kenarda birlikte değişir.\n\n"
                "Gerçek işlemcide bu düzen iş hattının ara kayıtlarında ve kontrol yazmaçlarında kullanılır. RAX ve RBX "
                "gibi genel yazmaçlar ise çok kapılı küçük bir SRAM dizisinde durur. Üstelik adları sabit bir yere bağlı "
                "değildir: işlemci onları yüzlerce fiziksel yazmaca eşler (register renaming).");
            break;
        }
        case ComponentId::FullAdderGates: {
            auto& sim = scene.logic_sim_mut();

            int bit = std::clamp(sim.inspected_bit, 0, 3);
            bool in_a = ((sim.input_a >> bit) & 1u) != 0;
            const uint8_t b_eff = sim.adder_b();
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
                sim.evaluate();
            }
            ImGui::SameLine();
            if (ImGui::Button(in_b ? "B = 1" : "B = 0")) {
                sim.input_b ^= static_cast<uint8_t>(1u << bit);
                sim.manual_mode = true;
                sim.evaluate();
            }
            ImGui::SameLine();
            if (ImGui::Button(cin ? "Cin = 1" : "Cin = 0")) {
                sim.toggle_carry_in(bit);
                sim.evaluate();
            }
            forced_carry_note();
            ui::kv_row("Girişler",  "A=%d   B=%d   Cin=%d", in_a ? 1 : 0, in_b ? 1 : 0, cin ? 1 : 0);
            ui::kv_row("XOR1",    "A ^ B = %d", xor1 ? 1 : 0);
            ui::kv_row("XOR2",    "(A ^ B) ^ Cin = %d (toplam)", sum ? 1 : 0);
            ui::kv_row("AND1",    "A & B = %d", and1 ? 1 : 0);
            ui::kv_row("AND2",    "(A ^ B) & Cin = %d", and2 ? 1 : 0);
            ui::kv_row("OR1",     "AND1 | AND2 = %d (elde)", cout ? 1 : 0);
            ui::end_section();

            draw_info_card("FaGateEdu", "Full Adder",
                "Üç biti toplar: A, B ve alttan gelen elde. 2 XOR, 2 AND ve 1 OR ile kurulur. Toplayıcıların en küçük "
                "parçası budur. Büyük toplayıcılarda aynı mantık kalır, yalnızca elde önceden hesaplanır. 3D'de A, B "
                "ve Cin kutularına tıklayarak biti çevir, bir kapıya tıklayarak açıklamasını oku.");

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
                            "CMOS'ta tasarıma göre 6 ile 12 transistör.");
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
            const bool d = sim.ff_d(), master = sim.ff_master(), q = sim.ff_q();

            ui::begin_section("FfGateCard");
            ImGui::Checkbox("Saati elle ilerlet", &sim.manual_mode);
            ImGui::Spacing();
            if (ImGui::Button(d ? "D = 1" : "D = 0")) sim.toggle_d();
            ImGui::SameLine();
            if (ImGui::Button(sim.clk_high ? "CLK = 1" : "CLK = 0")) sim.toggle_clock();
            ImGui::SameLine();
            if (ImGui::Button("Tam darbe")) {
                sim.manual_mode = true;
                scene.step_logic();
            }
            ui::kv_row("Bit", "%s, bit %d", kRegisterNames[sim.inspected_reg], sim.inspected_bit);
            ui::kv_row("Giriş D", "%d", d ? 1 : 0);
            ui::kv_row("1. mandal", "%d, %s", master ? 1 : 0, sim.clk_high ? "kapalı, saklıyor" : "açık, D'yi izliyor");
            ui::kv_row("2. mandal", "%d, %s", q ? 1 : 0, sim.clk_high ? "açık, birinciyi izliyor" : "kapalı, saklıyor");
            ui::kv_row("Çıkış Q", "%d  (Q' = %d)", q ? 1 : 0, q ? 0 : 1);
            if (sim.clk_high && d != master) ui::hint("D değişti ama Q değişmedi: CLK=1 iken birinci mandal kapalıdır. Yeni değer bir sonraki yükselen kenarda geçer.");
            ui::end_section();

            draw_info_card("FfGateEdu", "Neden iki mandal?",
                "Tek bir mandal (latch), saat 1 olduğu sürece girişi çıkışa geçirir. Bu sırada D değişirse çıkış da "
                "değişir. Flip-flop ters saatlerle çalışan iki mandaldan oluşur: CLK=0 iken birincisi D'yi izler, CLK "
                "1'e çıkınca birincisi kapanır ve ikincisi o değeri gösterir. Böylece Q yalnızca yükselen kenarda değişir.\n\n"
                "Dene: CLK'yi 1 yap, sonra D'yi değiştir. Q aynı kalır.\n\n"
                "Bu, kapılarla kurulan ders kitabı biçimidir. Gerçek yongalarda aynı iş daha az transistörle yapılır.");

            switch (scene.selected_logic_item()) { // Numbers as in scene/logic_view.cpp
                case 0:
                    draw_info_card("FfDetail", "Giriş D", "Saklanacak yeni bit. Tıklayınca değişir, Q'ya ise ancak bir sonraki yükselen kenarda geçer.");
                    break;
                case 1:
                    draw_info_card("FfDetail", "CLK (saat)", "Tıklayınca 0 ile 1 arasında değişir ve öyle kalır. İkinci mandala doğrudan, birinciye tersi alınarak gider.");
                    break;
                case 2:
                case 7:
                    draw_info_card("FfDetail", "NOT (2 transistör)", scene.selected_logic_item() == 2
                        ? "D'nin tersini üretir. NAND1 ve NAND2 böylece hiçbir zaman aynı anda 0 veremez."
                        : "Saatin tersini üretir. İki mandalın aynı anda açık olmamasını bu sağlar.");
                    break;
                case 3:
                case 4:
                    draw_info_card("FfDetail", "1. mandalın girişi (NAND, 4 transistör)", "CLK=1 iken çıkışı hep 1'dir ve mandal eski değerini korur. CLK=0 iken D'yi içeri alır.");
                    break;
                case 5:
                case 6:
                    draw_info_card("FfDetail", "1. mandalın belleği (NAND)", "İki kapı birbirinin çıkışını girişine alır. Bu geri besleme, giriş kapandıktan sonra da biti tutar.");
                    break;
                case 8:
                case 9:
                    draw_info_card("FfDetail", "2. mandalın girişi (NAND)", "CLK=0 iken kapalıdır. CLK=1 olunca birinci mandalın tuttuğu biti alır.");
                    break;
                case 10:
                case 11:
                    draw_info_card("FfDetail", "2. mandalın belleği (NAND)", "Q ve tersini tutar. Güç kesilince bilgi kaybolur.");
                    break;
                case 12:
                case 13:
                    draw_info_card("FfDetail", scene.selected_logic_item() == 12 ? "Çıkış Q" : "Çıkış Q'", "Saklanan bit ve tersi. Yalnızca saatin yükselen kenarında değişir.");
                    break;
                default: break;
            }
            break;
        }
        default: break;
    }
}

} // namespace mb
