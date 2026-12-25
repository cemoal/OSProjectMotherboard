#include "core/gpu_model.hpp"

#include <algorithm>
#include <cctype>

namespace mb {

namespace {

constexpr const char* kBlackwellDoc = "NVIDIA Blackwell mimari belgesi (ek A, B, C)";
constexpr const char* kAdaDoc = "NVIDIA Ada mimari belgesi";
constexpr const char* kAmpereDoc = "NVIDIA Ampere GA102 ve Blackwell mimari belgeleri";
constexpr const char* kRadeonDoc = "AMD Radeon model tabloları (Wikipedia, TechPowerUp)";
constexpr const char* kArcDoc = "Intel Arc model sayfaları ve TechPowerUp";

struct Card {
    const char* name;  // End of the model name, without the vendor
    const char* chip;
    int clusters;      // 0 = not published in the sources used
    int units;
    int units_off;     // Only where every cluster of the chip is enabled
    int l2_kb;         // 0 = sources disagree or do not say
    int l3_mb;
    int bus_bits;
    const char* vram;
    int gb_s;
    const char* reference;
};

// Desktop cards whose numbers were checked against the named source. Everything else is resolved
// from the driver or shown as a generic chip, never guessed from a similar model.
constexpr Card kCards[] = {
    {"RTX 5090",    "GB202", 11, 170, 0, 98304, 0, 512, "GDDR7", 1792, kBlackwellDoc},
    {"RTX 5080",    "GB203", 7,  84,  0, 65536, 0, 256, "GDDR7", 0, kBlackwellDoc},
    {"RTX 5070 Ti", "GB203", 6,  70,  0, 49152, 0, 256, "GDDR7", 0, kBlackwellDoc},
    {"RTX 5070",    "GB205", 5,  48,  2, 49152, 0, 192, "GDDR7", 672, kBlackwellDoc},
    {"RTX 4090",    "AD102", 11, 128, 0, 73728, 0, 384, "GDDR6X", 1008, kAdaDoc},
    {"RTX 4080",    "AD103", 7,  76,  4, 65536, 0, 256, "GDDR6X", 0, kAdaDoc},
    {"RTX 4070 Ti", "AD104", 5,  60,  0, 49152, 0, 192, "GDDR6X", 0, kBlackwellDoc},
    {"RTX 4070",    "AD104", 5,  46,  0, 36864, 0, 192, "GDDR6X", 0, kBlackwellDoc},
    {"RTX 3090",    "GA102", 7,  82,  2, 6144,  0, 384, "GDDR6X", 936, kAmpereDoc},
    {"RTX 3080",    "GA102", 6,  68,  0, 5120,  0, 320, "GDDR6X", 0, kAmpereDoc},
    {"RTX 3070 Ti", "GA104", 6,  48,  0, 4096,  0, 256, "GDDR6X", 608, kBlackwellDoc},
    {"RTX 3070",    "GA104", 6,  46,  0, 4096,  0, 256, "GDDR6", 0, kBlackwellDoc},

    {"RX 9070 XT",  "Navi 48", 4, 64, 0, 8192, 64, 256, "GDDR6", 640, kRadeonDoc},
    {"RX 9070",     "Navi 48", 0, 56, 0, 8192, 64, 256, "GDDR6", 0, kRadeonDoc},
    {"RX 9060 XT",  "Navi 44", 0, 32, 0, 4096, 32, 128, "GDDR6", 0, kRadeonDoc},
    {"RX 7900 XTX", "Navi 31", 6, 96, 0, 6144, 96, 384, "GDDR6", 0, kRadeonDoc},
    {"RX 7900 XT",  "Navi 31", 0, 84, 0, 6144, 80, 320, "GDDR6", 0, kRadeonDoc},
    {"RX 7800 XT",  "Navi 32", 0, 60, 0, 4096, 64, 256, "GDDR6", 0, kRadeonDoc},
    {"RX 7700 XT",  "Navi 32", 0, 54, 0, 4096, 48, 192, "GDDR6", 0, kRadeonDoc},
    {"RX 6950 XT",  "Navi 21", 0, 80, 0, 4096, 128, 256, "GDDR6", 0, kRadeonDoc},
    {"RX 6900 XT",  "Navi 21", 0, 80, 0, 4096, 128, 256, "GDDR6", 0, kRadeonDoc},
    {"RX 6800 XT",  "Navi 21", 0, 72, 0, 4096, 128, 256, "GDDR6", 0, kRadeonDoc},
    {"RX 6800",     "Navi 21", 0, 60, 0, 4096, 128, 256, "GDDR6", 0, kRadeonDoc},
    {"RX 6700 XT",  "Navi 22", 0, 40, 0, 3072, 96, 192, "GDDR6", 0, kRadeonDoc},
    {"RX 6600 XT",  "Navi 23", 0, 32, 0, 2048, 32, 128, "GDDR6", 0, kRadeonDoc},
    {"RX 6600",     "Navi 23", 0, 28, 0, 2048, 32, 128, "GDDR6", 0, kRadeonDoc},

    // Battlemage L2: Intel's page and the model tables give different numbers, so it is left out
    {"Arc B580",    "BMG-G21", 5, 20, 0, 0,     0, 192, "GDDR6", 0, kArcDoc},
    {"Arc B570",    "BMG-G21", 5, 18, 0, 0,     0, 160, "GDDR6", 0, kArcDoc},
    {"Arc A770",    "ACM-G10", 8, 32, 0, 16384, 0, 256, "GDDR6", 0, kArcDoc},
    {"Arc A750",    "ACM-G10", 7, 28, 0, 16384, 0, 0,   "GDDR6", 0, kArcDoc},
    {"Arc A580",    "ACM-G10", 6, 24, 0, 8192,  0, 256, "GDDR6", 0, kArcDoc},
    {"Arc A380",    "ACM-G11", 2, 8,  0, 0,     0, 96,  "GDDR6", 0, kArcDoc},
};

bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

// "Intel(R) Arc(TM) A770 Graphics" -> "Intel Arc A770"
std::string clean_name(const std::string& raw) {
    std::string s;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw.compare(i, 3, "(R)") == 0) { i += 2; continue; }
        if (raw.compare(i, 4, "(TM)") == 0) { i += 3; continue; }
        s += raw[i];
    }
    // Suffixes that do not change the chip
    for (const char* suffix : {" Graphics", " Founders Edition"}) {
        const std::string t = suffix;
        if (s.size() > t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0) s.resize(s.size() - t.size());
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

const Card* find_card(const std::string& name) {
    for (const Card& c : kCards) {
        const std::string n = c.name;
        if (name.size() < n.size() || name.compare(name.size() - n.size(), n.size(), n) != 0) continue;
        if (name.size() == n.size() || name[name.size() - n.size() - 1] == ' ') return &c;
    }
    return nullptr;
}

// First digit of a four digit "RX 7900" style number, 0 when the name has none
int radeon_series(const std::string& name) {
    const size_t p = name.find("RX ");
    if (p == std::string::npos) return 0;
    size_t digits = 0;
    while (p + 3 + digits < name.size() && std::isdigit(static_cast<unsigned char>(name[p + 3 + digits]))) ++digits;
    return digits == 4 ? name[p + 3] - '0' : 0;
}

} // namespace

GpuVendor gpu_vendor_from_name(const std::string& m) {
    if (has(m, "NVIDIA") || has(m, "GeForce") || has(m, "Quadro")) return GpuVendor::Nvidia;
    if (has(m, "AMD") || has(m, "Radeon")) return GpuVendor::Amd;
    if (has(m, "Intel") || has(m, "Iris")) return GpuVendor::Intel;
    return GpuVendor::Unknown;
}

GpuKind guess_gpu_kind(GpuVendor vendor, const std::string& model, uint32_t dedicated_mb) {
    switch (vendor) {
        case GpuVendor::Intel:
            return dedicated_mb >= 2048 ? GpuKind::Discrete : GpuKind::Integrated; // Integrated ones reserve ~128 MB
        case GpuVendor::Amd: {
            // Radeon RX / Pro / Instinct are cards; "Radeon Graphics", "Radeon 780M" sit in the processor
            const bool card = has(model, "RX ") || has(model, "Pro") || has(model, "PRO") || has(model, "Instinct") ||
                              has(model, "FirePro") || has(model, "R9") || has(model, "R7 2") || has(model, "VII");
            return card ? GpuKind::Discrete : GpuKind::Integrated;
        }
        default: return GpuKind::Discrete;
    }
}

GpuSpec resolve_gpu_spec(const std::string& model, GpuVendor vendor, GpuKind kind, const GpuFacts& facts) {
    GpuSpec s;
    s.vendor = vendor;
    s.kind = kind;
    if (kind == GpuKind::None) return s;

    const std::string name = clean_name(model);
    const Card* card = kind == GpuKind::Discrete ? find_card(name) : nullptr;

    // Units that belong to the architecture rather than to one card
    if (vendor == GpuVendor::Nvidia) {
        const bool rtx = has(name, "RTX");
        const bool rtx50 = has(name, "RTX 50");
        if (rtx || has(name, "GTX 16")) {
            s.style = GpuUnitStyle::NvidiaSm;
            // NVML numbers: 6 Turing, 7 Ampere, 8 Ada, 10 Blackwell
            const bool wide = card || (rtx && (facts.arch == 7 || facts.arch == 8 || facts.arch == 10));
            s.lanes = wide ? 128 : facts.arch == 6 ? 64 : 0;
            s.sm_sizes_known = wide;
            s.has_ai = s.has_rt = rtx;
            s.has_amp = rtx50 || (rtx && facts.arch == 10);
            s.has_jpeg_ofa = wide;
        }
    } else if (vendor == GpuVendor::Amd) {
        const int series = radeon_series(name);
        if (series >= 6) {
            s.style = GpuUnitStyle::AmdCu;
            s.lanes = 64;
            s.has_rt = true;
            s.has_ai = series == 7 || series == 9;
        }
    } else if (vendor == GpuVendor::Intel) {
        const bool alchemist = kind == GpuKind::Discrete && has(name, "Arc A");
        const bool battlemage = kind == GpuKind::Discrete && has(name, "Arc B");
        if (alchemist || battlemage) {
            s.style = GpuUnitStyle::IntelXe;
            s.xmx = battlemage ? 8 : 16;
            s.has_ai = s.has_rt = true;
        }
    }

    if (card) {
        s.source = GpuSpecSource::Published;
        s.reference = card->reference;
        s.chip = card->chip;
        s.units = card->units;
        s.units_known = true;
        s.units_off = card->units_off;
        s.clusters = card->clusters;
        s.l2_kb = card->l2_kb;
        s.l3_mb = card->l3_mb;
        s.bus_bits = card->bus_bits;
        s.vram_type = card->vram;
        s.max_mem_gb_s = card->gb_s;
    } else {
        s.units = 0;
        s.clusters = 0;
    }

    // The driver knows this very card, so it wins over the table
    int driver_units = facts.units;
    if (driver_units == 0 && facts.cores > 0 && s.lanes > 0) driver_units = facts.cores / s.lanes;
    if (driver_units > 0 && driver_units != s.units) {
        s.units = driver_units;
        s.units_off = 0;
        s.units_known = true;
        s.source = GpuSpecSource::Driver;
        if (card) { // Another variant that shares the name: keep none of the table's numbers
            s.chip.clear();
            s.reference = "";
            s.clusters = s.l2_kb = s.l3_mb = s.bus_bits = s.max_mem_gb_s = 0;
        }
    }
    if (facts.clusters > 0) s.clusters = facts.clusters;
    if (facts.bus_bits > 0) s.bus_bits = facts.bus_bits;
    if (facts.l2_kb > 0) s.l2_kb = facts.l2_kb;
    if (facts.l3_kb > 0) s.l3_mb = facts.l3_kb / 1024;
    if (!facts.vram_type.empty()) s.vram_type = facts.vram_type;
    if (kind == GpuKind::Integrated) s.bus_bits = 0; // Shares the system memory

    s.clusters_known = s.clusters > 0;
    if (!s.units_known) s.units = kind == GpuKind::Integrated ? 6 : 16; // Symbolic
    if (!s.clusters_known) { // Symbolic grouping
        s.clusters = kind == GpuKind::Integrated ? 1 : std::clamp((s.units + 11) / 12, 2, 8);
        s.units_off = 0;
    }
    s.units = std::clamp(s.units, 1, 512);
    s.clusters = std::clamp(s.clusters, 1, std::min(16, s.units));
    return s;
}

const char* gpu_block_name(GpuBlock b, const GpuSpec& spec) {
    const GpuVendor v = spec.vendor;
    const bool nv = v == GpuVendor::Nvidia, amd = v == GpuVendor::Amd, intel = v == GpuVendor::Intel;
    switch (b) {
        case GpuBlock::PcieHost:      return spec.integrated() ? "İşlemci içi bağlantı" : "PCIe arabirimi";
        case GpuBlock::Amp:           return "AI Management Processor";
        case GpuBlock::GigaThread:    return nv ? "GigaThread Engine" : gpu_terms(v).dispatcher;
        case GpuBlock::Raster:        return nv ? "Raster Engine" : "Rasterizer";
        case GpuBlock::Sm:            return gpu_terms(v).unit_long;
        case GpuBlock::Rop:           return amd ? "Render Backend (ROP)" : intel ? "Pixel Backend (ROP)" : "ROP birimleri";
        case GpuBlock::L2:            return "L2 önbelleği";
        case GpuBlock::L3:            return "Infinity Cache";
        case GpuBlock::MemController: return spec.integrated() ? "Sistem RAM'ine bağlantı" : "Bellek denetleyicisi";
        case GpuBlock::Vram:          return "VRAM";
        case GpuBlock::Nvenc:         return nv ? "NVENC, video kodlayıcı" : amd ? "VCN, video kodlama" : "Video kodlayıcı";
        case GpuBlock::Nvdec:         return nv ? "NVDEC, video çözücü" : amd ? "VCN, video çözme" : "Video çözücü";
        case GpuBlock::Jpeg:          return "JPEG çözücü";
        case GpuBlock::Ofa:           return "Optik akış birimi";
        case GpuBlock::Copy:          return "Kopyalama motoru";
        case GpuBlock::Scheduler:     return nv ? "Warp zamanlayıcı" : amd ? "Wavefront zamanlayıcı" : "İş parçacığı zamanlayıcı";
        case GpuBlock::RegisterFile:  return amd ? "Vektör yazmaçları" : "Yazmaç dosyası";
        case GpuBlock::Cuda:
            switch (spec.style) {
                case GpuUnitStyle::NvidiaSm: return "CUDA çekirdekleri";
                case GpuUnitStyle::AmdCu:    return "SIMD32 vektör birimi";
                case GpuUnitStyle::IntelXe:  return "XVE, vektör motoru";
                default:                     return "Hesap hatları";
            }
        case GpuBlock::Tensor:        return amd ? "AI hızlandırıcı" : intel ? "XMX, matris motoru" : "Tensor çekirdeği";
        case GpuBlock::LoadStore:     return "Load / Store birimleri";
        case GpuBlock::Sfu:           return amd ? "Skaler birim" : "SFU";
        case GpuBlock::L1:            return amd ? "L0 önbelleği ve LDS" : intel ? "L1 / SLM" : "L1 / paylaşımlı bellek";
        case GpuBlock::Texture:       return intel ? "Sampler (doku)" : "Doku birimleri";
        case GpuBlock::RtCore:        return amd ? "Ray Accelerator" : intel ? "Işın izleme birimi" : "RT çekirdeği";
        default:                      return "";
    }
}

} // namespace mb
