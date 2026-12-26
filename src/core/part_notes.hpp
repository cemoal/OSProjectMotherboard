#pragma once

#include "core/types.hpp"

#include <string>

namespace mb {

// What a part on the board is for, and what the machine tells about who made it. Every part that can be
// pointed at has a purpose and a maker text; a maker that no program can read is never guessed.
struct PartNote {
    const char* purpose = nullptr; // nullptr: not a part of the board, such as a view inside the processor
    std::string maker;             // Or the reason why it cannot be told
    bool maker_known = false;
    bool drawn_symbolic = false;   // The part itself is not detected, a board simply has such parts
};

// index: memory slot, GPU or drive the note is for; -1 = the first one
PartNote part_note(const SystemSnapshot& snap, ComponentId id, int index = -1);

} // namespace mb
