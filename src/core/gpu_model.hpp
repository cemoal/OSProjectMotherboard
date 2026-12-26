#pragma once

#include "core/process_usage.hpp"

#include <cstdint>
#include <string>

namespace mb {

// Live card-wide readings that go with the blocks of the GPU die. An invalid metric was not
// readable on this card or driver.
struct GpuDetail {
    Metric mem_util_pct;   // Share of time the VRAM was being read or written
    Metric encoder_pct;    // NVENC
    Metric decoder_pct;    // NVDEC
    Metric copy_pct;       // Copy engines; NVIDIA's driver has no such value
    Metric jpeg_pct;
    Metric ofa_pct;        // Optical flow accelerator
    Metric pcie_rx_mb_s;   // Into the card, averaged over about a second
    Metric pcie_tx_mb_s;   // Out of the card
    Metric mem_clock_mhz;
    Metric video_clock_mhz;
    Metric power_limit_w;
};

enum class GpuVendor : uint8_t { Unknown = 0, Nvidia, Amd, Intel };
enum class GpuKind : uint8_t { None = 0, Integrated, Discrete }; // None = no GPU found

// How much of the chip structure is known. Unknown parts are drawn as a generic, symbolic chip.
enum class GpuSpecSource : uint8_t {
    Generic = 0, // Only vendor and kind are known; block counts are symbolic
    Driver,      // Counts read from the driver of this card
    Published    // Card found in the table of published specifications
};

// Which units one compute unit of the card is built from
enum class GpuUnitStyle : uint8_t { Generic = 0, NvidiaSm, AmdCu, IntelXe, IntelEu }; // IntelEu: before the Xe-core

// What the driver or the OS reports about the chip. 0 / empty = not reported.
struct GpuFacts {
    int cores = 0;         // NVIDIA: CUDA cores
    int units = 0;         // SM / CU / Xe-core; Intel before the Xe-core: subslices
    int eus = 0;           // Intel: execution units of the whole GPU
    int clusters = 0;      // GPC / shader engine / render slice
    int arch = 0;          // NVIDIA: NVML architecture number
    int bus_bits = 0;
    int l2_kb = 0;
    int l3_kb = 0;         // Infinity Cache
    std::string vram_type;
};

// Structure of the GPU chip as the app shows it. None of this is a live reading.
struct GpuSpec {
    GpuVendor vendor = GpuVendor::Unknown;
    GpuKind kind = GpuKind::None;
    GpuSpecSource source = GpuSpecSource::Generic;
    GpuUnitStyle style = GpuUnitStyle::Generic;
    std::string chip;           // "GB205"; empty = unknown
    int clusters = 4;
    bool clusters_known = false;
    int units = 16;
    bool units_known = false;
    int units_off = 0;          // Present on the chip, switched off on this card
    int lanes = 0;              // CUDA cores per SM, stream processors per CU, shading units per EU; 0 = unknown
    int xmx = 0;                // Intel: XVE engines per Xe-core, and as many XMX when has_ai
    int textures = 0;           // Texture units per SM or CU; 0 = unknown
    int slow_vram_mb = 0;       // GTX 970: the last part of the memory has a slow path of its own
    int l2_kb = 0;
    int l3_mb = 0;              // Infinity Cache; 0 = none or unknown
    int bus_bits = 0;           // 0 = unknown
    std::string vram_type;
    int max_mem_gb_s = 0;
    bool has_ai = false;        // Tensor core, AI accelerator, XMX
    bool has_rt = false;
    bool has_amp = false;       // AI Management Processor, Blackwell only
    bool has_jpeg_ofa = false;  // Separate JPEG and optical flow units (NVIDIA)
    bool sm_sizes_known = false; // 64 KB registers per partition and 128 KB L1
    const char* reference = ""; // Where the published numbers come from

    bool operator==(const GpuSpec&) const = default;

    bool exists() const { return kind != GpuKind::None; }
    bool integrated() const { return kind == GpuKind::Integrated; }
    int units_drawn() const { return units + units_off; }
    int units_per_cluster() const { return clusters > 0 ? (units_drawn() + clusters - 1) / clusters : units_drawn(); }
    // Memory chips drawn next to the die: one per 32 bit, or one per 1024 bit stack for HBM
    int mem_channels() const {
        if (integrated()) return 2;
        if (bus_bits <= 0) return 4;
        const int n = bus_bits > 512 ? bus_bits / 1024 : bus_bits / 32;
        return n < 1 ? 1 : n > 16 ? 16 : n;
    }
    bool symbolic() const { return !units_known || !clusters_known || (!integrated() && bus_bits <= 0); }
};

// Words that differ per vendor, in the forms the Turkish texts need
struct GpuTerms {
    const char* unit;          // "SM"
    const char* unit_long;
    const char* units;         // "SM'ler"
    const char* units_to;      // "SM'lere"
    const char* units_in;      // "SM'lerde"
    const char* units_acc;     // "SM'leri"
    const char* unit_into;     // "Bir SM'in içine gir"
    const char* unit_gen;      // "SM'in"
    const char* cluster;       // "GPC"
    const char* clusters_gen;  // "GPC'lerin"
    const char* cluster_short; // Label on the die
    const char* dispatcher;    // Label on the die
    const char* decoder;
    const char* encoder;
};

inline const GpuTerms& gpu_terms(GpuVendor v) {
    static const GpuTerms nvidia{"SM", "SM (Streaming Multiprocessor)", "SM'ler", "SM'lere", "SM'lerde", "SM'leri",
                                 "Bir SM'in içine gir", "SM'in", "GPC", "GPC'lerin", "GPC", "GigaThread", "NVDEC", "NVENC"};
    static const GpuTerms amd{"CU", "CU (Compute Unit)", "CU'lar", "CU'lara", "CU'larda", "CU'ları",
                              "Bir CU'nun içine gir", "CU'nun", "Shader Engine", "Shader Engine'lerin", "SE", "Komut işlemcisi",
                              "VCN çözme", "VCN kodlama"};
    static const GpuTerms intel{"Xe çekirdeği", "Xe çekirdeği", "Xe çekirdekleri", "Xe çekirdeklerine",
                                "Xe çekirdeklerinde", "Xe çekirdeklerini", "Bir Xe çekirdeğinin içine gir",
                                "Xe çekirdeğinin", "Render Slice", "Render Slice'ların", "Slice", "Komut birimi",
                                "Video çözme", "Video kodlama"};
    static const GpuTerms generic{"Hesap birimi", "Hesap birimi", "Hesap birimleri", "Hesap birimlerine",
                                  "Hesap birimlerinde", "Hesap birimlerini", "Bir hesap biriminin içine gir",
                                  "Hesap biriminin", "Küme", "kümelerin", "Küme", "İş dağıtıcı", "Video çözme", "Video kodlama"};
    switch (v) {
        case GpuVendor::Nvidia: return nvidia;
        case GpuVendor::Amd:    return amd;
        case GpuVendor::Intel:  return intel;
        default:                return generic;
    }
}

// Intel's GPUs before the Xe-core count execution units
inline const GpuTerms& gpu_terms(const GpuSpec& s) {
    static const GpuTerms eu{"EU", "EU (Execution Unit)", "EU'lar", "EU'lara", "EU'larda", "EU'ları",
                             "Bir EU'nun içine gir", "EU'nun", "Subslice", "Subslice'ların", "Subslice", "Komut birimi",
                             "Video çözme", "Video kodlama"};
    return s.style == GpuUnitStyle::IntelEu ? eu : gpu_terms(s.vendor);
}

inline const char* gpu_vendor_name(GpuVendor v) {
    switch (v) {
        case GpuVendor::Nvidia: return "NVIDIA";
        case GpuVendor::Amd:    return "AMD";
        case GpuVendor::Intel:  return "Intel";
        default:                return "bilinmiyor";
    }
}

inline GpuVendor gpu_vendor_from_pci(uint32_t vendor_id) {
    switch (vendor_id) {
        case 0x10DE: return GpuVendor::Nvidia;
        case 0x1002:
        case 0x1022: return GpuVendor::Amd;
        case 0x8086: return GpuVendor::Intel;
        default:     return GpuVendor::Unknown;
    }
}

GpuVendor gpu_vendor_from_name(const std::string& model);

// For systems that list a GPU without saying whether it sits in the processor
GpuKind guess_gpu_kind(GpuVendor vendor, const std::string& model, uint32_t dedicated_mb);

// Combines the published table, the driver's numbers and, where neither helps, symbolic counts.
// The processor tells Intel's integrated GPUs apart, which often share one name.
GpuSpec resolve_gpu_spec(const std::string& model, GpuVendor vendor, GpuKind kind, const GpuFacts& facts,
                         const std::string& cpu_model = {});

// Blocks of the die (up to Copy) and of one compute unit (from Scheduler on)
enum class GpuBlock : uint8_t {
    None = 0,
    PcieHost, Amp, GigaThread, Raster, Sm, Rop, L2, L3, MemController, Vram,
    Nvenc, Nvdec, Jpeg, Ofa, Copy,
    Scheduler, RegisterFile, Cuda, Tensor, LoadStore, Sfu, L1, Texture, RtCore
};

const char* gpu_block_name(GpuBlock b, const GpuSpec& spec);

} // namespace mb
