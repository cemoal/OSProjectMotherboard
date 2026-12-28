#include "core/memory_inside.hpp"

#include <algorithm>

namespace mb {

const char* inside_name(InsidePart part) {
    switch (part) {
        case InsidePart::Bank:             return "Bank";
        case InsidePart::CommandLogic:     return "Komut ve adres mantığı";
        case InsidePart::DataPins:         return "Veri girişi ve çıkışı";
        case InsidePart::RowDecoder:       return "Satır seçici";
        case InsidePart::Row:              return "Satır";
        case InsidePart::SenseAmps:        return "Satır tamponu";
        case InsidePart::ColumnDecoder:    return "Sütun seçici";
        case InsidePart::WordLine:         return "Satır hattı";
        case InsidePart::BitLine:          return "Bit hattı";
        case InsidePart::AccessTransistor: return "Transistör";
        case InsidePart::Capacitor:        return "Kondansatör";
        case InsidePart::SenseAmp:         return "Algılayıcı yükselteç";
        case InsidePart::HostPort:         return "Bilgisayar bağlantısı";
        case InsidePart::SsdCpu:           return "Denetleyicinin işlemcisi";
        case InsidePart::MapTable:         return "Adres tablosu (FTL)";
        case InsidePart::SsdCache:         return "Önbellek";
        case InsidePart::ErrorCorrection:  return "Hata düzeltme (ECC)";
        case InsidePart::FlashChannel:     return "Flash kanalı";
        case InsidePart::NandPackage:      return "NAND yongası";
        case InsidePart::NandBlock:        return "Blok";
        case InsidePart::PageRegister:     return "Sayfa tamponu";
        case InsidePart::NandLogic:        return "Kanal bağlantısı ve denetim";
        case InsidePart::Page:             return "Sayfa";
        case InsidePart::ControlGate:      return "Kontrol kapısı";
        case InsidePart::ChargeTrap:       return "Yük tuzağı";
        case InsidePart::TunnelOxide:      return "Yalıtkan";
        case InsidePart::Channel:          return "Kanal";
        case InsidePart::Level:            return "Yük düzeyi";
        default:                           return "";
    }
}

const char* inside_text(InsidePart part) {
    switch (part) {
        case InsidePart::Bank:
            return "Yonganın kendi başına çalışabilen bir bölümüdür. Bir bank satır açarken diğerleri veri verebilir, bu yüzden bellek beklemeden akar.";
        case InsidePart::CommandLogic:
            return "İşlemcideki bellek denetleyicisinden gelen \"satırı aç\", \"oku\", \"yaz\", \"tazele\" komutlarını çözer ve doğru banka iletir.";
        case InsidePart::DataPins:
            return "Okunan bitler buradan modülün pinlerine çıkar. Modüldeki yongalar aynı anda çalışır, her biri verinin birkaç bitini taşır.";
        case InsidePart::RowDecoder:
            return "Adresin satır bölümüne bakar ve tek bir satırın hattına gerilim verir.";
        case InsidePart::Row:
            return "Aynı hatta bağlı hücrelerdir, hepsi birlikte açılır. Tek bir bayt istense bile satırın tamamı aşağıdaki tampona iner.";
        case InsidePart::SenseAmps:
            return "Açılan satırın içeriğini tutar. Sonraki istek aynı satırdansa satır yeniden açılmaz, veri doğrudan buradan verilir.";
        case InsidePart::ColumnDecoder:
            return "Tampondaki satırdan istenen sütunları seçip çıkışa gönderir.";
        case InsidePart::WordLine:
            return "Bütün satır boyunca uzanır. Gerilim verilince satırdaki her hücrenin transistörü açılır.";
        case InsidePart::BitLine:
            return "Kondansatördeki yükü aşağıdaki yükseltece taşır. Aynı sütundaki hücreler bu hattı paylaşır, aynı anda yalnızca biri bağlıdır.";
        case InsidePart::AccessTransistor:
            return "Kapı görevi görür. Kapalıyken yük kondansatörde kalır, açıkken bit hattına bağlanır.";
        case InsidePart::Capacitor:
            return "Bitin kendisi buradadır: dolu 1, boş 0 sayılır. Çok küçük olduğu için yük kendiliğinden sızar, bu yüzden bellek sürekli tazelenir.";
        case InsidePart::SenseAmp:
            return "Bit hattındaki çok küçük gerilim farkını büyütüp 0 ya da 1 kararını verir ve değeri hücreye geri yazar.";
        case InsidePart::HostPort:
            return "Bilgisayardan gelen okuma ve yazma isteklerini alır, veriyi geri gönderir.";
        case InsidePart::SsdCpu:
            return "SSD'nin kendi küçük işlemcisidir. Verinin nereye yazılacağına, hangi bloğun silineceğine ve blokların eşit yıpranmasına karar verir.";
        case InsidePart::MapTable:
            return "Bilgisayarın bildiği adres ile verinin flash üzerindeki gerçek yerini eşleştirir. Dosya değişince veri yeni bir sayfaya yazılır, burada yalnızca kayıt güncellenir.";
        case InsidePart::SsdCache:
            return "Adres tablosunun sık kullanılan bölümü hızlı bellekte tutulur. Bazı SSD'lerde bunun için ayrı DRAM yongası vardır, bazıları bilgisayarın RAM'inden küçük bir yer kullanır. "
                   "Seninkinde hangisi olduğu okunamıyor.";
        case InsidePart::ErrorCorrection:
            return "Yazarken veriye denetim bitleri ekler, okurken bozulan bitleri bunlarla bulup düzeltir.";
        case InsidePart::FlashChannel:
            return "Denetleyici ile NAND yongaları arasındaki yoldur. Kanallar aynı anda çalıştığı için SSD tek bir yongadan çok daha hızlıdır. Buradaki sayı semboliktir.";
        case InsidePart::NandPackage:
            return "Verinin kalıcı durduğu yongadır. İçinde üst üste yerleştirilmiş silikon parçalar (die) bulunabilir.";
        case InsidePart::NandBlock:
            return "Silinebilen en küçük birimdir. İçindeki tek bir sayfa silinemez, blok ancak bütün olarak silinir.";
        case InsidePart::PageRegister:
            return "Okunan ya da yazılacak sayfa burada bekler. Her düzlemin (plane) kendi tamponu vardır, bu yüzden düzlemler birlikte çalışabilir.";
        case InsidePart::NandLogic:
            return "Denetleyiciden gelen komutu alır, okuma, yazma ve silme için gereken gerilimleri yönetir.";
        case InsidePart::Page:
            return "Okunabilen ve yazılabilen en küçük birimdir. Dolu bir sayfanın üstüne yazılamaz, önce bütün bloğun silinmesi gerekir.";
        case InsidePart::ControlGate:
            return "Hücreye okuma ve yazma gerilimi buradan verilir. Aynı katmandaki hücreler ortak kullanır.";
        case InsidePart::ChargeTrap:
            return "Bilgi buraya hapsedilen elektronların miktarıdır. Çevresi yalıtkan olduğu için elektrik kesilse de kalır. Bazı üreticiler bunun yerine yüzer kapı kullanır.";
        case InsidePart::TunnelOxide:
            return "Elektronlar yazarken ve silerken yüksek gerilimle bu ince katmandan geçer. Her geçiş onu biraz yıpratır, SSD'nin yazma ömrü bu yüzden sınırlıdır.";
        case InsidePart::Channel:
            return "Okurken akımın geçtiği yoldur. Tuzaktaki yük ne kadar çoksa akımı başlatmak için o kadar yüksek gerilim gerekir.";
        case InsidePart::Level:
            return "Hücredeki yük bu düzeylerden birine denk gelir. Hücre başına bit arttıkça düzeyler birbirine yaklaşır; kapasite artar, okuma ve yazma zorlaşır.";
        default: return "";
    }
}

int ram_depth(ComponentId view) {
    switch (view) {
        case ComponentId::Ram:     return 0;
        case ComponentId::RamChip: return 1;
        case ComponentId::RamBank: return 2;
        case ComponentId::RamCell: return 3;
        default:                   return -1;
    }
}

int ssd_depth(ComponentId view) {
    switch (view) {
        case ComponentId::Ssd:           return 0;
        case ComponentId::SsdController: return 1;
        case ComponentId::SsdNand:       return 2;
        case ComponentId::SsdBlock:      return 3;
        case ComponentId::SsdCell:       return 4;
        default:                         return -1;
    }
}

ComponentId inside_parent(ComponentId view) {
    switch (view) {
        case ComponentId::RamChip:       return ComponentId::Ram;
        case ComponentId::RamBank:       return ComponentId::RamChip;
        case ComponentId::RamCell:       return ComponentId::RamBank;
        case ComponentId::SsdController:
        case ComponentId::SsdNand:       return ComponentId::Ssd;
        case ComponentId::SsdBlock:      return ComponentId::SsdNand;
        case ComponentId::SsdCell:       return ComponentId::SsdBlock;
        default:                         return ComponentId::None;
    }
}

// Bank counts, bursts and refresh times as in Micron's data sheets (DDR3L 4Gb x8, DDR4 8Gb x8, DDR5 16Gb x8,
// LPDDR4X, LPDDR5X). Values that were not found in one are left out. DDR5 chips of 8 Gbit have half the banks.
DramSpec dram_spec(const std::string& type) {
    auto is = [&](const char* start) { return type.rfind(start, 0) == 0; };
    if (is("LPDDR5")) return {"LPDDR5", 4, 4, 0, 0, true};
    if (is("LPDDR4")) return {"LPDDR4", 1, 8, 16, 32, true};
    if (is("DDR5")) return {"DDR5", 8, 4, 16, 32, false};
    if (is("DDR4")) return {"DDR4", 4, 4, 8, 64, false};
    if (is("DDR3")) return {"DDR3", 1, 8, 8, 64, false};
    return {};
}

void DramBankSim::request(int new_row, int new_col) {
    row = std::clamp(new_row, 0, kRows - 1);
    col = std::clamp(new_col, 0, kCols - 1);
    last_hit = open_row == row;
    ++(last_hit ? hits : misses);
    step = last_hit ? Step::Read : open_row >= 0 ? Step::Close : Step::Open;
    t = 0.0f;
}

void DramBankSim::update(float dt) {
    if (step == Step::Rest && manual) return;
    t += dt / (step == Step::Rest ? 0.7f : 0.9f);
    if (t < 1.0f) return;
    t = 0.0f;
    switch (step) {
        case Step::Close: open_row = -1; step = Step::Open; break;
        case Step::Open:  open_row = row; step = Step::Read; break;
        case Step::Read:  step = Step::Rest; break;
        case Step::Rest: // Programs often read on in the same row, then jump
            if ((hits + misses) % 4 != 0 && open_row >= 0) request(open_row, (col + 1) % kCols);
            else request((row * 5 + 7) % kRows, (col + 6) % kCols);
            break;
    }
}

void DramCellSim::write(bool bit) {
    written = bit;
    charge = bit ? 1.0f : 0.0f;
    since_refresh = 0.0f;
    flash = 1.0f;
}

void DramCellSim::read() {
    last_read = reads_as() ? 1 : 0;
    charge = reads_as() ? 1.0f : 0.0f;
    since_refresh = 0.0f;
    flash = 1.0f;
}

void DramCellSim::update(float dt) {
    charge = std::max(0.0f, charge - dt * 0.13f);
    flash = std::max(0.0f, flash - dt * 1.8f);
    since_refresh += dt;
    if (!refresh) return;
    if (since_refresh >= kRefreshEvery) {
        charge = reads_as() ? 1.0f : 0.0f;
        since_refresh = 0.0f;
        flash = 1.0f;
    }
}

int NandBlockSim::count(Page kind) const { return static_cast<int>(std::count(pages.begin(), pages.end(), kind)); }

void NandBlockSim::write() {
    if (full()) erase();
    pages[static_cast<size_t>(next)] = Page::Live;
    last = next++;
    ++written;
}

void NandBlockSim::rewrite() {
    // The oldest data that is still valid
    const auto old = std::find(pages.begin(), pages.end(), Page::Live);
    if (old != pages.end()) *old = Page::Stale;
    write();
}

void NandBlockSim::erase() {
    moved += count(Page::Live);
    pages.fill(Page::Empty);
    next = 0;
    last = -1;
    ++erased;
    flash = 1.0f;
}

void NandBlockSim::update(float dt) {
    flash = std::max(0.0f, flash - dt * 1.2f);
    if (manual) return;
    wait += dt;
    if (wait < (full() ? 1.8f : flash > 0.0f ? 1.2f : 0.45f)) return;
    wait = 0.0f;
    ++turn;
    if (full()) erase();
    else if (next < 8 || turn % 3 == 0) write();
    else rewrite();
}

void NandCellSim::set_bits(int n) {
    const float share = static_cast<float>(level) / static_cast<float>(levels() - 1);
    bits = std::clamp(n, 1, 4);
    level = std::clamp(static_cast<int>(share * static_cast<float>(levels() - 1) + 0.5f), 0, levels() - 1);
}

std::string NandCellSim::value(int at) const {
    const int code = ~(at ^ (at >> 1));
    std::string out;
    for (int b = bits - 1; b >= 0; --b) out += (code >> b) & 1 ? '1' : '0';
    return out;
}

} // namespace mb
