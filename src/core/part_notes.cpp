#include "core/part_notes.hpp"

#include "core/brands.hpp"

#include <algorithm>

namespace mb {

namespace {
constexpr const char* kSilent = "okunamaz, bu parça bilgisayara kendini tanıtmaz";
constexpr const char* kUnread = "okunamıyor";

template <class List> const typename List::value_type* at(const List& list, int index) {
    if (list.empty()) return nullptr;
    return &list[static_cast<size_t>(std::clamp(index, 0, static_cast<int>(list.size()) - 1))];
}

const char* purpose_of(ComponentId id, bool laptop) {
    switch (id) {
        case ComponentId::Motherboard:   return "Bütün parçaları birbirine bağlar.";
        case ComponentId::Cpu:           return "Programların komutlarını çalıştırır.";
        case ComponentId::Ram:           return "Çalışan programların verisini tutar. Güç kesilince silinir.";
        case ComponentId::Gpu:           return "Görüntüyü hesaplar ve ekrana gönderir.";
        case ComponentId::Ssd:           return "Dosyaları güç kesilse de saklar.";
        case ComponentId::Chipset:       return "USB, SATA, ses ve ağı işlemciye bağlar.";
        case ComponentId::VrmHeatsink:   return laptop ? "İşlemcinin gerilimini üretir." : "İşlemcinin gerilimini üreten transistörleri soğutur.";
        case ComponentId::VrmChokes:     return "İşlemciye giden akımı düzgünleştirir.";
        case ComponentId::VrmCapacitors: return "İşlemci aniden akım isteyince onu besler.";
        case ComponentId::PowerAtx24:    return "Güç kaynağının ana kablosu buraya takılır.";
        case ComponentId::PowerEps8:     return "İşlemcinin kendi güç kablosu buraya takılır.";
        case ComponentId::CmosBattery:   return "Bilgisayar fişten çekiliyken saati çalıştırır.";
        case ComponentId::RearIo:        return "USB, ağ, ses ve görüntü kabloları buraya takılır.";
        case ComponentId::AudioCodec:    return "Sesi sayıdan elektrik sinyaline, mikrofonu sinyalden sayıya çevirir.";
        case ComponentId::AudioCapacitor: return "Ses sinyalindeki paraziti süzer.";
        case ComponentId::BiosRom:       return "Bilgisayarı açan yazılımı saklar.";
        case ComponentId::PostDebugLed:  return "Açılışta hangi adımda kalındığını kodla gösterir.";
        case ComponentId::SataPort:      return "SATA SSD ve sabit disk kabloları buraya takılır.";
        case ComponentId::PcieSlot:      return "Ses, ağ veya yayın kartı gibi ek kartlar buraya takılır.";
        case ComponentId::Battery:       return "Adaptör takılı değilken bilgisayarı besler.";
        case ComponentId::CoolingFan:    return "İşlemcinin ve GPU'nun ısısını dışarı atar.";
        case ComponentId::WlanCard:      return "Wi-Fi ve Bluetooth bağlantısını kurar.";
        case ComponentId::EmbeddedController: return "Açma tuşunu, fanı ve pil şarjını yönetir.";
        case ComponentId::BusDdr:        return "İşlemci ile RAM arasında veri taşıyan bakır yollar.";
        case ComponentId::BusPcieGpu:    return "İşlemci ile ekran kartı arasında veri taşıyan yollar.";
        case ComponentId::BusPcieNvme:   return "İşlemci ile M.2 disk arasında veri taşıyan yollar.";
        case ComponentId::BusDmi:        return "İşlemci ile yonga seti arasında veri taşıyan yollar.";
        case ComponentId::ChipCapacitor: return "Az miktarda elektrik depolar, yanındaki yonganın gerilimini sabit tutar.";
        case ComponentId::ChipResistor:  return "Akımı sınırlar, sinyal hattının gerilimini belirler.";
        case ComponentId::SmallChip:     return "Gerilim düzenleme, saat sinyali veya port denetimi gibi tek bir işi yapar.";
        case ComponentId::PowerCoil:     return "Küçük bir güç devresinin akımını düzgünleştirir.";
        case ComponentId::CanCapacitor:  return "Çok elektrik depolar, ani güç isteklerinde gerilimin düşmesini önler.";
        case ComponentId::FanHeader:     return "Fanın kablosu buraya takılır. Hem güç verir hem hızı ayarlar.";
        case ComponentId::PinHeader:     return "Kasanın açma tuşu, ön USB ve ön ses kabloları buraya takılır.";
        default:                         return nullptr;
    }
}
} // namespace

PartNote part_note(const SystemSnapshot& snap, ComponentId id, int index) {
    PartNote n;
    const bool laptop = snap.form == BoardForm::Laptop;
    n.purpose = purpose_of(id, laptop);
    if (!n.purpose) return n;
    auto known = [&](const std::string& maker, const char* otherwise = kUnread) {
        n.maker_known = !maker.empty();
        n.maker = n.maker_known ? maker : otherwise;
    };
    switch (id) {
        case ComponentId::Motherboard: known(short_board_name(snap.board_name)); break;
        case ComponentId::Cpu:         known(snap.cpu.model); break;
        case ComponentId::Ram: {
            const RamSlotInfo* slot = at(snap.ram.slots, index);
            if (slot && !slot->populated) n.maker = "yuva boş";
            else known(slot ? short_maker(slot->manufacturer) : std::string{});
            if (n.maker_known && !slot->part_number.empty()) n.maker += " " + slot->part_number;
            break;
        }
        case ComponentId::Gpu: {
            const GpuState* gpu = at(snap.gpus, index);
            known(gpu ? gpu->model : std::string{});
            if (gpu && !gpu->card_maker.empty() && !gpu->integrated()) n.maker += ", kartı üreten " + gpu->card_maker;
            break;
        }
        case ComponentId::Ssd: {
            const SsdDriveInfo* drive = at(snap.ssd.drives, index);
            known(drive ? drive_title(drive->model) : std::string{});
            break;
        }
        case ComponentId::Chipset:    known(chipset_from_board(short_board_name(snap.board_name)), "okunamıyor, anakartın adında geçmiyor"); break;
        case ComponentId::AudioCodec: known(snap.audio_chip); break;
        case ComponentId::WlanCard:   known(snap.wlan_chip); break;
        case ComponentId::RearIo: // The plugs have no name, the network chip behind one of them does
            known(snap.lan_chip.empty() ? std::string{} : "ağ yongası " + snap.lan_chip, kSilent);
            break;
        case ComponentId::BiosRom:    n.maker = "yonganınki okunamıyor, içindeki yazılımın sürümü okunur"; break;
        case ComponentId::BusDdr:
        case ComponentId::BusPcieGpu:
        case ComponentId::BusPcieNvme:
        case ComponentId::BusDmi:     n.maker = "yok, kartın içindeki bakır yollar"; break;
        case ComponentId::Battery:    n.maker = "uygulama henüz okumuyor"; break;
        default:                      n.maker = kSilent; break;
    }
    n.drawn_symbolic = !n.maker_known && id != ComponentId::Motherboard && id != ComponentId::Cpu && id != ComponentId::Ram && id != ComponentId::Gpu &&
                       id != ComponentId::Ssd;
    return n;
}

} // namespace mb
