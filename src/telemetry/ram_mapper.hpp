#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>

namespace mb {

inline void build_symbolic_ram_blocks(RamState& ram, size_t block_count, std::mt19937& rng) {
    // Refined, eye-friendly satin telemetry palette (inspired by Mission Center / Grafana dark)
    static constexpr std::array<std::array<uint8_t, 3>, 12> kPalette{{
        {56,  163, 219}, // Calm Sky
        {118, 134, 224}, // Soft Indigo
        {64,  181, 168}, // Muted Teal
        {214, 152,  82}, // Warm Amber
        {196, 110, 156}, // Dusty Rose
        {126, 186, 118}, // Sage Green
        {158, 128, 214}, // Soft Violet
        {212, 118, 108}, // Muted Coral
        {86,  176, 204}, // Steel Cyan
        {188, 168,  92}, // Soft Gold
        {102, 148, 214}, // Slate Blue
        {146, 168, 188}, // Cool Mist
    }};

    ram.blocks.resize(block_count);

    const uint64_t total_mb = std::max<uint64_t>(1, ram.total_mb);
    const uint64_t block_mb = std::max<uint64_t>(1, total_mb / block_count);

    // Count populated DIMMs for symbolic DIMM assignment
    std::vector<int> pop_dimms;
    for (const auto& s : ram.slots) {
        if (s.populated) pop_dimms.push_back(s.slot_index);
    }
    if (pop_dimms.empty()) pop_dimms.push_back(0);

    for (size_t i = 0; i < block_count; ++i) {
        auto& b = ram.blocks[i];
        b.kind = RamBlockKind::Free;
        b.process_index = -1;
        b.phys_offset_mb = i * block_mb;
        b.block_size_mb = block_mb;
        // Interleave across populated DIMMs (dual-channel style) or split sequentially
        size_t dimm_pick = (i * pop_dimms.size()) / block_count;
        b.dimm_index = pop_dimms[std::min(dimm_pick, pop_dimms.size() - 1)];
    }

    size_t cursor = 0;

    // 1. Kernel / Slab region at low physical addresses
    size_t kernel_blocks = static_cast<size_t>(
        std::round((static_cast<double>(ram.kernel_mb) / static_cast<double>(total_mb)) * static_cast<double>(block_count)));
    kernel_blocks = std::clamp<size_t>(kernel_blocks, 2, block_count / 4);
    for (size_t i = 0; i < kernel_blocks && cursor < block_count; ++i, ++cursor) {
        ram.blocks[cursor].kind = RamBlockKind::Kernel;
    }

    // 2. Map top running processes (.exe / Linux daemons) contiguously into symbolic physical RAM
    size_t cache_reserve = static_cast<size_t>(
        (static_cast<double>(ram.cache_mb) / static_cast<double>(total_mb)) * static_cast<double>(block_count));
    size_t app_limit = block_count > cache_reserve ? (block_count - cache_reserve) : block_count;

    for (size_t p_idx = 0; p_idx < ram.processes.size(); ++p_idx) {
        auto& proc = ram.processes[p_idx];
        const auto& rgb = kPalette[p_idx % kPalette.size()];
        proc.color_r = rgb[0];
        proc.color_g = rgb[1];
        proc.color_b = rgb[2];
        proc.block_start = -1;
        proc.block_count = 0;

        if (cursor >= app_limit || proc.rss_mb == 0) continue;

        size_t needed = static_cast<size_t>(
            std::round((static_cast<double>(proc.rss_mb) / static_cast<double>(total_mb)) * static_cast<double>(block_count)));
        if (needed == 0) {
            // Only the top processes are guaranteed a block; a full per-PID list would otherwise fill the map
            constexpr size_t kGuaranteedVisible = 14;
            if (p_idx >= kGuaranteedVisible) continue;
            needed = 1;
        }
        needed = std::min(needed, app_limit - cursor);

        proc.block_start = static_cast<int>(cursor);
        proc.block_count = static_cast<int>(needed);
        for (size_t k = 0; k < needed && cursor < app_limit; ++k, ++cursor) {
            ram.blocks[cursor].kind = RamBlockKind::Application;
            ram.blocks[cursor].process_index = static_cast<int>(p_idx);
        }
    }

    // 3. Remaining anonymous application memory (processes not in top list)
    size_t target_used_blocks = static_cast<size_t>(
        (static_cast<double>(ram.used_mb) / static_cast<double>(total_mb)) * static_cast<double>(block_count));
    target_used_blocks = std::min(target_used_blocks, app_limit);
    while (cursor < target_used_blocks && cursor < block_count) {
        ram.blocks[cursor].kind = RamBlockKind::Application;
        ram.blocks[cursor].process_index = -1;
        ++cursor;
    }

    // 4. OS Page Cache region
    size_t cache_end = std::min(block_count, cursor + cache_reserve);
    while (cursor < cache_end) {
        ram.blocks[cursor].kind = RamBlockKind::PageCache;
        ++cursor;
    }

    // 5. Mark a few active page-fault blocks (preserving process_index so hover still shows owner)
    if (cursor > kernel_blocks) {
        std::uniform_int_distribution<size_t> pick(kernel_blocks, block_count - 1);
        const size_t hot_count = std::min<size_t>(10, static_cast<size_t>(ram.page_faults_per_sec / 4000) + 1);
        for (size_t h = 0; h < hot_count; ++h) {
            size_t idx = pick(rng);
            if (ram.blocks[idx].kind == RamBlockKind::Application) {
                ram.blocks[idx].kind = RamBlockKind::HotFault;
            }
        }
    }
}

} // namespace mb
