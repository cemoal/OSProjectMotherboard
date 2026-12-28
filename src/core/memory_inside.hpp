#pragma once

#include "core/types.hpp"

#include <array>
#include <string>

namespace mb {

// What lies inside a memory chip and inside an SSD. No program can read any of it on a running machine:
// the structure is general knowledge from JEDEC-style data sheets, everything that moves is an example.

enum class InsidePart : uint8_t {
    None = 0,
    // Memory chip
    Bank, CommandLogic, DataPins,
    // One bank
    RowDecoder, Row, SenseAmps, ColumnDecoder,
    // One memory cell
    WordLine, BitLine, AccessTransistor, Capacitor, SenseAmp,
    // SSD controller
    HostPort, SsdCpu, MapTable, SsdCache, ErrorCorrection, FlashChannel, NandPackage,
    // Flash chip
    NandBlock, PageRegister, NandLogic,
    // One block of it
    Page,
    // One flash cell
    ControlGate, ChargeTrap, TunnelOxide, Channel, Level,
    Last = Level
};

const char* inside_name(InsidePart part);
const char* inside_text(InsidePart part);

// Views in this file, and how deep they are below the memory stick or the drive. 0 = the part itself, -1 = something else.
int ram_depth(ComponentId view);
int ssd_depth(ComponentId view);
inline bool is_inside_view(ComponentId view) { return ram_depth(view) > 0 || ssd_depth(view) > 0; }
ComponentId inside_parent(ComponentId view); // None for any other view

// Bank layout of the memory standard. How wide the chips on a stick are (x4, x8, x16) cannot be read, so
// this is the x8 chip that ordinary sticks use; LPDDR counts per channel.
struct DramSpec {
    const char* family = "";  // "DDR5"; empty = type unknown, the drawing is a general one
    int groups = 1;           // 1 = this standard has no bank groups
    int banks_per_group = 8;
    int burst = 0;            // Transfers per read, 0 = not stated here
    int refresh_ms = 0;       // Every row once in this time at normal temperature, 0 = not stated here
    bool per_channel = false;
    bool known() const { return family[0] != '\0'; }
    int banks() const { return groups * banks_per_group; }
};
DramSpec dram_spec(const std::string& type);

// Only drives that are known to be made of flash have such an inside
inline bool has_flash_inside(DiskKind kind) { return kind == DiskKind::Nvme || kind == DiskKind::SataSsd; }

// One bank answering reads: the row has to be open before a column can be read
struct DramBankSim {
    static constexpr int kRows = 12, kCols = 16; // Drawn; a real bank has tens of thousands of rows
    enum class Step : uint8_t { Rest, Close, Open, Read };
    Step step = Step::Rest;
    float t = 0.0f;        // 0..1 within the step
    int open_row = -1;     // Held in the sense amplifiers
    int row = 3, col = 2;  // Asked for
    bool last_hit = false;
    int hits = 0, misses = 0;
    bool manual = false;

    void request(int new_row, int new_col);
    void update(float dt);
};

// One transistor and one capacitor. The charge leaks away and is written again before it is lost.
struct DramCellSim {
    bool written = true;   // What was stored
    float charge = 1.0f;   // 0..1
    bool refresh = true;
    float since_refresh = 0.0f;
    float flash = 0.0f;    // Fades after the cell was read, written or refreshed
    int last_read = -1;    // -1 = not read yet
    static constexpr float kRefreshEvery = 2.6f; // Seconds on screen, far slower than real

    bool reads_as() const { return charge >= 0.5f; }
    bool lost() const { return reads_as() != written; }
    void write(bool bit);
    void read(); // Empties the capacitor, so the value found is written back
    void update(float dt);
};

// Pages are written one by one and never over old data; only the whole block can be erased
struct NandBlockSim {
    static constexpr int kPages = 32; // Drawn; a real block has hundreds or more
    enum class Page : uint8_t { Empty, Live, Stale };
    std::array<Page, kPages> pages{};
    int next = 0;
    int last = -1;         // Page written last
    int written = 0, erased = 0, moved = 0;
    float flash = 0.0f;    // After an erase
    bool manual = false;
    float wait = 0.0f;
    int turn = 0;

    bool full() const { return next >= kPages; }
    int count(Page kind) const;
    void write();          // Erases first when nothing is free
    void rewrite();        // Changes data that is already there
    void erase();          // Live pages are copied to another block before
    void update(float dt);
};

// The amount of trapped charge stands for one or more bits
struct NandCellSim {
    int bits = 3;
    int level = 5;         // 0 = erased, the least charge
    int levels() const { return 1 << bits; }
    void set_bits(int n);
    std::string value(int at) const; // Neighbouring levels differ in one bit; erased reads as all ones
};

} // namespace mb
