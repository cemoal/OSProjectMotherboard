#pragma once

#include "core/types.hpp"
#include "scene/journey_drive.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace mb {

// Readings of the whole card next to those of the selected exe, per block of the die.
// The 3D view and the panel both read this, so they can never disagree.
struct GpuLive {
    bool has_exe = false;     // An exe is selected and running
    bool exe_pending = false; // Selected, but the first GPU rate is not ready yet
    std::string exe;
    ValueSource card_source = ValueSource::Measured;
    ValueSource exe_source = ValueSource::Measured;

    Metric card_sm, card_mem, card_enc, card_dec, card_copy, card_jpeg, card_ofa, card_rx, card_tx, card_vram;
    Metric exe_sm; // Busier one of the 3D and compute engines; both run on the same units
    Metric exe_3d, exe_compute, exe_enc, exe_dec, exe_jpeg, exe_ofa, exe_copy, exe_vram;
    float vram_total = 0.0f;

    // What moves the animation: the selected exe if there is one, otherwise the card
    const Metric& sm() const { return has_exe ? exe_sm : card_sm; }
    const Metric& enc() const { return has_exe ? exe_enc : card_enc; }
    const Metric& dec() const { return has_exe ? exe_dec : card_dec; }
    const Metric& jpeg() const { return has_exe ? exe_jpeg : card_jpeg; }
    const Metric& copy() const { return has_exe ? exe_copy : card_copy; }
    const Metric& ofa() const { return has_exe ? exe_ofa : card_ofa; }
};

inline GpuLive make_gpu_live(const SystemSnapshot& snap, const ProcessUsage& u) {
    GpuLive g;
    const GpuState& s = snap.gpu;
    g.card_source = s.simulated ? ValueSource::Simulated : ValueSource::Measured;
    g.exe_source = u.simulated ? ValueSource::Simulated : ValueSource::Measured;
    g.vram_total = static_cast<float>(s.vram_total_mb);
    g.card_sm = {s.has_usage, s.usage_pct};
    g.card_vram = {s.has_vram_used && s.vram_total_mb > 0, static_cast<float>(s.vram_used_mb)};
    g.card_mem = s.detail.mem_util_pct;
    g.card_enc = s.detail.encoder_pct;
    g.card_dec = s.detail.decoder_pct;
    g.card_copy = s.detail.copy_pct;
    g.card_jpeg = s.detail.jpeg_pct;
    g.card_ofa = s.detail.ofa_pct;
    g.card_rx = s.detail.pcie_rx_mb_s;
    g.card_tx = s.detail.pcie_tx_mb_s;

    if (u.name.empty() || u.sample_seq == 0 || !u.alive) return g;
    g.has_exe = true;
    g.exe = u.name;
    g.exe_pending = u.sample_seq < 2 && !u.gpu_pct.valid;
    const GpuEngineUsage& e = u.gpu_engines;
    g.exe_3d = e.graphics;
    g.exe_compute = e.compute;
    if (e.graphics.valid || e.compute.valid) {
        g.exe_sm = {true, std::max(e.graphics.valid ? e.graphics.value : 0.0f, e.compute.valid ? e.compute.value : 0.0f)};
    }
    g.exe_enc = e.encode;
    g.exe_dec = e.decode;
    g.exe_jpeg = e.jpeg;
    g.exe_ofa = e.optical_flow;
    g.exe_copy = e.copy;
    g.exe_vram = u.vram_mb;
    return g;
}

// Percentage -> animation input. The rate is measured, the path between blocks is schematic.
inline JourneyChannel gpu_channel(const Metric& pct, ValueSource source) {
    JourneyChannel ch;
    if (!pct.valid) return ch;
    ch.source = source;
    ch.value = pct.value;
    ch.activity = pct.value < 0.5f ? 0.0f : std::clamp(std::sqrt(pct.value / 100.0f), 0.02f, 1.0f);
    ch.approximate = true;
    return ch;
}

// PCIe traffic, log scale: 1 MB/s is visible, 30 GB/s saturates
inline JourneyChannel gpu_pcie_channel(const Metric& mb_s, ValueSource source) {
    JourneyChannel ch;
    if (!mb_s.valid) return ch;
    ch.source = source;
    ch.value = mb_s.value;
    ch.activity = mb_s.value < 0.5f ? 0.0f : std::clamp(std::log1p(mb_s.value) / std::log1p(30000.0f), 0.02f, 1.0f);
    return ch;
}

} // namespace mb
