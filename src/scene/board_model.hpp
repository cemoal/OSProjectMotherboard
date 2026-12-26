#pragma once

#include "scene/board_layout.hpp"
#include "core/types.hpp"
#include "scene/geometry.hpp"

#include "raylib.h"

#include <functional>
#include <string>
#include <vector>

namespace mb {

// Everything on the board that never moves and stands for no value: copper, print, small parts, screws,
// sockets and ports. It fills the board the way real ones are filled, but no part of it is detected.

struct BoardModelInput {
    BoardPlan plan;
    std::vector<DimmPlace> dimms;
    std::vector<DriveSpot> drives;
    std::string name; // Printed on the board; empty when the machine does not tell it
    bool same_as(const BoardModelInput& other) const;
};

// The board seen from above in x and z. A laptop's board has cut-outs for the fans, they lie outside of it.
Rectangle board_area(const BoardPlan& plan);

// Rectangles in x and z that small parts have to leave free
std::vector<Rectangle> board_keep_out(const BoardModelInput& in);

// Capacitors, resistors, small chips, coils and plugs that can be pointed at. What they are is general
// knowledge about boards; where they are and how many is made up.
struct SmallPart {
    ComponentId id = ComponentId::None;
    Vector3 center{}, size{};
};
std::vector<SmallPart> board_small_parts(const BoardModelInput& in);

void build_board_mesh(const BoardModelInput& in, Sink& out, const std::function<void(Vector3)>& move_to);

// Color of the board, copper height in alpha. The font is for the print, its glyphs must be loaded.
Image paint_board(const BoardModelInput& in, const Font& font);

} // namespace mb
