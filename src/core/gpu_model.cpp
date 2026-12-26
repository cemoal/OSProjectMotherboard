#include "core/gpu_model.hpp"
#include "core/intel_igpu.hpp"

#include <algorithm>
#include <cctype>

namespace mb {

namespace {

constexpr const char* kBlackwellDoc = "NVIDIA Blackwell mimari belgesi (ek A, B, C)";
constexpr const char* kAdaDoc = "NVIDIA Ada mimari belgesi";
constexpr const char* kAmpereDoc = "NVIDIA Ampere GA102 ve Blackwell mimari belgeleri";
constexpr const char* kRadeonDoc = "AMD Radeon model tabloları (Wikipedia, TechPowerUp)";
constexpr const char* kArcDoc = "Intel Arc model sayfaları ve TechPowerUp";
constexpr const char* kIgpuDoc = "Intel mimari belgeleri ve işlemci tabloları (Wikipedia)";
constexpr const char* kGeforceDoc = "GeForce model tabloları (Wikipedia)";
constexpr const char* kTuringDoc = "NVIDIA Turing mimari belgesi ve GeForce model tabloları (Wikipedia)";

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

    // Older GeForce. The number of GPCs is only given where a source names it for the very card.
    {"TITAN RTX",      "TU102", 6, 72, 0, 6144, 0, 384, "GDDR6", 672, kTuringDoc},
    {"RTX 2080 Ti",    "TU102", 6, 68, 4, 5632, 0, 352, "GDDR6", 616, kTuringDoc},
    {"RTX 2080 SUPER", "TU104", 6, 48, 0, 4096, 0, 256, "GDDR6", 496, kTuringDoc},
    {"RTX 2080",       "TU104", 6, 46, 2, 4096, 0, 256, "GDDR6", 448, kTuringDoc},
    {"RTX 2070 SUPER", "TU104", 0, 40, 0, 4096, 0, 256, "GDDR6", 448, kTuringDoc},
    {"RTX 2070",       "TU106", 3, 36, 0, 4096, 0, 256, "GDDR6", 448, kTuringDoc},
    {"RTX 2060 SUPER", "TU106", 0, 34, 0, 4096, 0, 256, "GDDR6", 448, kTuringDoc},
    {"RTX 2060",       "",      0, 30, 0, 3072, 0, 192, "GDDR6", 336, kTuringDoc}, // TU106 or TU104
    {"GTX 1660 Ti",    "TU116", 0, 24, 0, 1536, 0, 192, "GDDR6", 288, kGeforceDoc},
    {"GTX 1660 SUPER", "TU116", 0, 22, 0, 1536, 0, 192, "GDDR6", 336, kGeforceDoc},
    {"GTX 1660",       "TU116", 0, 22, 0, 1536, 0, 192, "GDDR5", 192, kGeforceDoc},
    {"GTX 1650 SUPER", "TU116", 0, 20, 0, 1024, 0, 128, "GDDR6", 192, kGeforceDoc},
    {"GTX 1650",       "",      0, 14, 0, 1024, 0, 128, "",      0,   kGeforceDoc}, // Three chips, GDDR5 or GDDR6
    {"GTX 1630",       "TU117", 0, 8,  0, 1024, 0, 64,  "GDDR6", 96,  kGeforceDoc},

    {"GTX 1080 Ti",    "GP102", 0, 28, 0, 2816, 0, 352, "GDDR5X", 484, kGeforceDoc},
    {"GTX 1080",       "GP104", 4, 20, 0, 2048, 0, 256, "GDDR5X", 0,   kGeforceDoc}, // 320 or 352 GB/s
    {"GTX 1070 Ti",    "GP104", 0, 19, 0, 2048, 0, 256, "GDDR5", 256, kGeforceDoc},
    {"GTX 1070",       "GP104", 3, 15, 0, 2048, 0, 256, "GDDR5", 256, kGeforceDoc},
    {"GTX 1060 3GB",   "GP106", 0, 9,  0, 1536, 0, 192, "GDDR5", 192, kGeforceDoc},
    {"GTX 1060 5GB",   "GP106", 0, 10, 0, 1280, 0, 160, "GDDR5", 160, kGeforceDoc},
    {"GTX 1060 6GB",   "",      0, 10, 0, 1536, 0, 192, "",      0,   kGeforceDoc}, // GP106 or GP104, GDDR5 or GDDR5X
    {"GTX 1060",       "",      0, 10, 0, 1536, 0, 192, "",      0,   kGeforceDoc},
    {"GTX 1050 Ti",    "GP107", 0, 6,  0, 1024, 0, 128, "GDDR5", 112, kGeforceDoc},
    {"GTX 1050",       "GP107", 0, 5,  0, 1024, 0, 128, "GDDR5", 112, kGeforceDoc}, // The 3 GB card has 6 SMs, the driver says so
    {"GT 1030",        "GP108", 0, 3,  0, 512,  0, 64,  "",      0,   kGeforceDoc}, // DDR4 or GDDR5

    {"GTX TITAN X",    "GM200", 0, 24, 0, 3072, 0, 384, "GDDR5", 336, kGeforceDoc},
    {"GTX 980 Ti",     "GM200", 0, 22, 0, 3072, 0, 384, "GDDR5", 336, kGeforceDoc},
    {"GTX 980",        "GM204", 0, 16, 0, 2048, 0, 256, "GDDR5", 224, kGeforceDoc},
    {"GTX 970",        "GM204", 0, 13, 0, 1792, 0, 256, "GDDR5", 0,   kGeforceDoc}, // Two speeds, see slow_vram_mb
    {"GTX 960",        "GM206", 0, 8,  0, 1024, 0, 128, "GDDR5", 112, kGeforceDoc},
    {"GTX 950",        "GM206", 0, 6,  0, 1024, 0, 128, "GDDR5", 106, kGeforceDoc},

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
    // "Arc 140V GPU (16GB)": the size of the shared memory
    if (const size_t p = s.rfind(" ("); p != std::string::npos && s.size() - p <= 8 && s.compare(s.size() - 3, 3, "GB)") == 0) s.resize(p);
    // Suffixes that do not change the chip
    for (const char* suffix : {" GPU", " Graphics", " Founders Edition"}) {
        const std::string t = suffix;
        if (s.size() > t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0) s.resize(s.size() - t.size());
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

// The tables of integrated GPUs tell "HD Graphics 620" from "UHD Graphics", so the word stays
std::string name_with_graphics(const std::string& raw) {
    const std::string s = clean_name(raw);
    return has(s, "Graphics") || !has(raw, "Graphics") ? s : s + " Graphics";
}

const Card* find_card(std::string name) {
    auto upper = [](std::string& s) { // "SUPER" and "Super" are both in use
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    };
    upper(name);
    for (const Card& c : kCards) {
        std::string n = c.name;
        upper(n);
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

namespace {

// NVML numbers: 3 Maxwell, 4 Pascal, 6 Turing, 7 Ampere, 8 Ada, 10 Blackwell. Without the driver the name tells the older ones.
int nvidia_generation(const std::string& name, int arch) {
    if (arch > 0) return arch;
    if (has(name, "GTX 9") || has(name, "GTX TITAN X")) return 3;
    if (has(name, "GTX 10") || has(name, "GT 10")) return 4;
    if (has(name, "GTX 16") || has(name, "RTX 20") || has(name, "TITAN RTX")) return 6;
    return 0;
}

} // namespace

GpuSpec resolve_gpu_spec(const std::string& model, GpuVendor vendor, GpuKind kind, const GpuFacts& facts, const std::string& cpu_model) {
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
        const int arch = nvidia_generation(name, facts.arch);
        if (arch == 3 || arch == 4) { // Four partitions of 32 cores, as today, but none of the later units
            s.style = GpuUnitStyle::NvidiaSm;
            s.lanes = 128;
            s.textures = 8;
        } else if (rtx || arch == 6) {
            s.style = GpuUnitStyle::NvidiaSm;
            const bool wide = arch != 6 && (card || (rtx && (arch == 7 || arch == 8 || arch == 10)));
            s.lanes = wide ? 128 : arch == 6 ? 64 : 0;
            s.textures = 4;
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
            s.textures = 4;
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

    IntelIgpu igpu;
    const bool igpu_known = vendor == GpuVendor::Intel && kind == GpuKind::Integrated && find_intel_igpu(name_with_graphics(model), cpu_model, igpu);
    // The i915 driver counts execution units, also for a chip that is not in the tables
    const bool count_eus = kind == GpuKind::Integrated && vendor == GpuVendor::Intel && (igpu_known ? igpu.counts_eu() : facts.eus > 0 && has(name, "HD"));
    if (count_eus) {
        s.style = GpuUnitStyle::IntelEu;
        s.lanes = 8;
    } else if (igpu_known) {
        s.style = GpuUnitStyle::IntelXe;
        s.xmx = igpu.arch == IntelIgpu::Arch::Xe2 || igpu.arch == IntelIgpu::Arch::Xe3 ? 8 : 16;
        s.has_ai = igpu.arch != IntelIgpu::Arch::XeLpg; // Came back with Arrow Lake-H
        s.has_rt = true;
    }

    if (igpu_known) {
        s.source = GpuSpecSource::Published;
        s.reference = kIgpuDoc;
        s.units = igpu.units;
        s.units_known = true;
        s.clusters = igpu.clusters;
        s.l2_kb = igpu.l2_kb;
    } else if (card) {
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
        if (std::string(card->name) == "GTX 970") s.slow_vram_mb = 512;
    } else {
        s.units = 0;
        s.clusters = 0;
    }

    // The driver knows this very card, so it wins over the table
    int driver_units = count_eus ? facts.eus : facts.units;
    if (driver_units == 0 && facts.cores > 0 && s.lanes > 0) driver_units = facts.cores / s.lanes;
    if (driver_units > 0 && driver_units != s.units) {
        s.units = driver_units;
        s.units_off = 0;
        s.units_known = true;
        s.source = GpuSpecSource::Driver;
        if (igpu_known) {
            s.reference = "";
            s.clusters = s.l2_kb = 0;
        }
        if (card) { // Another variant that shares the name: keep none of the table's numbers
            s.chip.clear();
            s.reference = "";
            s.clusters = s.l2_kb = s.l3_mb = s.bus_bits = s.max_mem_gb_s = s.slow_vram_mb = 0;
            s.vram_type.clear();
        }
    }
    if (facts.clusters > 0) s.clusters = facts.clusters;
    if (count_eus && facts.units > 0) s.clusters = facts.units; // Subslices
    if (facts.bus_bits > 0) s.bus_bits = facts.bus_bits;
    if (facts.l2_kb > 0) s.l2_kb = facts.l2_kb;
    if (facts.l3_kb > 0) s.l3_mb = facts.l3_kb / 1024;
    if (!facts.vram_type.empty()) s.vram_type = facts.vram_type;
    if (kind == GpuKind::Integrated) s.bus_bits = 0; // Shares the system memory

    s.clusters_known = s.clusters > 0;
    if (!s.units_known) s.units = kind == GpuKind::Integrated ? 6 : 16; // Symbolic
    if (!s.clusters_known) { // Symbolic grouping
        s.clusters = kind == GpuKind::Discrete ? std::clamp((s.units + 11) / 12, 2, 8)
                   : count_eus                 ? std::clamp((s.units + 15) / 16, 1, 8) : std::clamp((s.units + 5) / 6, 1, 4);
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
        case GpuBlock::GigaThread:    return nv ? "GigaThread Engine" : gpu_terms(spec).dispatcher;
        case GpuBlock::Raster:        return nv ? "Raster Engine" : "Rasterizer";
        case GpuBlock::Sm:            return gpu_terms(spec).unit_long;
        case GpuBlock::Rop:           return amd ? "Render Backend (ROP)" : intel ? "Pixel Backend (ROP)" : "ROP birimleri";
        case GpuBlock::L2:            return intel && spec.integrated() ? "GPU'nun ortak önbelleği" : "L2 önbelleği";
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
                case GpuUnitStyle::IntelEu:  return "ALU, hesap hatları";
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
