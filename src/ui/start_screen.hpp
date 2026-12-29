#pragma once

#include "core/exe_list.hpp"
#include "core/types.hpp"

#include <string>
#include <vector>

namespace mb {

// First thing on screen: which running exe should be watched? The board stays visible next to it.
class StartScreen {
public:
    enum class Action { None, Pick, Leave, Tour };

    static float width(float display_w); // Column at the left edge
    void open();
    // shift moves the column out to the left while it closes; input is ignored then. watched: exe chosen before, may be empty.
    Action draw(const SystemSnapshot& snap, const std::string& watched, float shift, bool closing);
    const std::string& picked() const { return picked_; } // After Action::Pick
    void report_closed(const std::string& name); // The picked exe ended in the meantime

private:
    void refresh(const SystemSnapshot& snap);

    std::vector<ExeGroup> exes_;
    double refreshed_at_ = -1.0;
    bool list_hovered_ = false; // The order stands still under the mouse
    bool focus_ = false;
    int cursor_ = -1;           // Chosen with the arrow keys, index of the visible rows
    char filter_[64] = {};
    std::string picked_, message_;
};

} // namespace mb
