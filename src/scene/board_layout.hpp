#pragma once

#include "core/types.hpp"
#include "raylib.h"

#include <vector>

namespace mb {

// Where the detected cores, caches and drives are drawn. Counts come from the machine, positions are schematic.

struct CpuTile { // One physical core, or one thread when the OS does not say which threads share a core
    int core = 0;
    int l3 = -1;
    CoreClass kind = CoreClass::Unknown;
    float x = 0.0f, z = 0.0f, w = 0.0f, d = 0.0f;
};

struct CpuThreadBox { // The part of a tile that shows one logical thread
    float x = 0.0f, z = 0.0f, w = 0.0f, d = 0.0f;
};

struct CpuL3Box {
    int domain = 0;
    uint32_t size_kb = 0;
    float z = 0.0f, d = 0.0f;
};

struct CpuLayout {
    std::vector<CpuTile> tiles;
    std::vector<CpuThreadBox> threads; // Same order as CpuState::cores
    std::vector<CpuL3Box> l3;          // Empty when the CPU has no L3 or its size is unknown
};

// Threads of other processors keep an empty box, so the thread numbers stay the same
CpuLayout build_cpu_layout(const CpuState& cpu, int socket = 0);

// The board grows with the machine: every further processor gets its own area with memory slots behind
// the first one, every further graphics card a slot in front of it. All areas look the same, so they are
// drawn, clicked and shown at the place of the first one and moved by an offset.
struct BoardPlan {
    static constexpr int kMaxSockets = 4, kMaxCards = 8;
    int sockets = 1;        // Drawn, at most kMaxSockets
    std::vector<int> cards; // Index into SystemSnapshot::gpus of every drawn graphics card, by slot
    int hidden_cards = 0;   // Cards beyond the slots, listed in the panel only

    // A laptop has a board of its own: thin, in a case with fans behind and the battery in front of it
    static constexpr int kMaxLaptopBays = 2;
    bool laptop = false;
    int bays = 0;           // 2.5 inch drives inside the case, the battery is shorter by them
    float battery_z() const { return 5.67f + front(); }
    float battery_width() const { return 13.0f - 2.7f * static_cast<float>(bays); }
    float battery_x() const { return -6.1f + battery_width() * 0.5f; }
    bool second_fan() const { return !cards.empty(); } // How many there really are cannot be read

    float back() const { return static_cast<float>(sockets - 1) * 5.1f; } // Extra depth behind and in front
    float front() const { return cards.size() > 1 ? static_cast<float>(cards.size() - 1) * 2.3f : 0.0f; }
    Vector3 socket_offset(int socket) const { return {0.0f, 0.0f, -5.1f * static_cast<float>(socket)}; }
    Vector3 card_offset(int slot) const { return {0.0f, 0.0f, slot > 0 ? 3.75f + 2.3f * static_cast<float>(slot - 1) : 0.0f}; }
    int slot_of(int gpu) const; // -1 = not a drawn card
    bool operator==(const BoardPlan&) const = default;
};

BoardPlan build_board_plan(const SystemSnapshot& snap);

struct DimmPlace {
    int socket = 0; // -1 = its processor is not drawn
    float x = 1.55f;
    float width = 1.0f; // Many slots: thinner sticks
    bool flat = false;  // Laptop module, lies on the board from x to the right
};

std::vector<DimmPlace> build_dimm_places(const RamState& ram, int drawn_sockets, bool laptop = false); // Same order as RamState::slots

struct DriveSpot {
    int drive = 0;   // Index into SsdState::drives
    bool m2 = false; // On the board; otherwise a box in front of it
    Vector3 pos{};
};

// NVMe drives take the M.2 places, everything else a bay in front of the board. In a laptop the bays are
// inside the case and USB drives lie in front of it. Drives beyond the places are listed in the panel only.
std::vector<DriveSpot> build_drive_spots(const SsdState& ssd, const BoardPlan& plan = {});

} // namespace mb
