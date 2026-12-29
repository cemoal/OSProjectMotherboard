#pragma once

#include "core/process_usage.hpp"

#include <cstdint>
#include <string>

namespace mb {

// How one memory access ends. The cycle numbers in the texts are orders of magnitude, not measurements.
enum class MmuScenario : uint8_t {
    TlbHit = 0, // The translation is already in the TLB
    TlbMiss,    // The hardware walks the page tables and finds the page
    SoftFault,  // Exception, but the page is in memory or only has to be zeroed: the OS just enters it in the table
    HardFault   // Exception, and the page has to come from a disk while the thread sleeps
};

inline bool is_fault(MmuScenario s) { return s == MmuScenario::SoftFault || s == MmuScenario::HardFault; }

struct MmuSimState {
    bool manual_mode = false;
    MmuScenario scenario = MmuScenario::TlbHit;
    int process_index = 0;
    std::string process_name = "chrome.exe";
    uint32_t pid = 0;
    uint64_t cr3_phys = 0x00000001A4200000ULL;
    uint64_t virtual_addr = 0x00007FF6A23418B0ULL;
    uint16_t pml4_idx = 0;
    uint16_t pdpt_idx = 0;
    uint16_t pd_idx = 0;
    uint16_t pt_idx = 0;
    uint16_t page_offset = 0;
    uint64_t phys_frame = 0x000000000024B810ULL;
    uint64_t phys_addr = 0;
    bool tlb_hit = true;
    bool page_present = true;   // At the first look; after a fault the OS has entered it
    int ram_block_idx = 0;
    int selected_node = -1; // 0=VA, 1=TLB, 2=PML4, 3=PDPT, 4=PD, 5=PT, 6=PHYS_RAM, 7=SSD_SWAP
    float anim_progress = 0.0f; // 0..1 continuous signal wave through active path
    int cycle = 0;              // Accesses shown in live mode
};

inline void decode_mmu_address(MmuSimState& m) {
    m.pml4_idx    = static_cast<uint16_t>((m.virtual_addr >> 39) & 0x1FFULL);
    m.pdpt_idx    = static_cast<uint16_t>((m.virtual_addr >> 30) & 0x1FFULL);
    m.pd_idx      = static_cast<uint16_t>((m.virtual_addr >> 21) & 0x1FFULL);
    m.pt_idx      = static_cast<uint16_t>((m.virtual_addr >> 12) & 0x1FFULL);
    m.page_offset = static_cast<uint16_t>(m.virtual_addr & 0xFFFULL);
    m.phys_addr   = (m.phys_frame << 12) | static_cast<uint64_t>(m.page_offset);
    m.tlb_hit      = (m.scenario == MmuScenario::TlbHit);
    m.page_present = !is_fault(m.scenario);
}

// Which example the live view shows next. Faults appear only while the system really has some, and a disk only
// while pages are really read from one; how often each is shown says nothing about its share.
inline MmuScenario next_mmu_scenario(int cycle, uint64_t faults_per_sec, const Metric& hard_per_sec) {
    if (cycle % 4 == 0 && faults_per_sec > 0) {
        return cycle % 8 == 0 && hard_per_sec.valid && hard_per_sec.value >= 0.5f ? MmuScenario::HardFault : MmuScenario::SoftFault;
    }
    return cycle % 2 == 0 ? MmuScenario::TlbMiss : MmuScenario::TlbHit;
}

} // namespace mb
