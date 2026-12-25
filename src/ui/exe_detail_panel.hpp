#pragma once

#include "core/exe_detail.hpp"

namespace mb {

// Section "Exe'nin içi": which threads work, what the loaded libraries are for, who started whom.
class ExeDetailPanel {
public:
    // Newest reading for this frame, nullptr = none. Until draw() runs, nothing counts as visible.
    void begin_frame(const ExeDetail* detail) {
        detail_ = detail;
        visible_ = DetailPart::None;
    }
    void draw(const ProcessTarget& target, bool recorded);
    void open(DetailPart part) { // As a click on the button does; None closes it
        part_ = part;
        scroll_to_ = part != DetailPart::None;
    }
    DetailPart visible_part() const { return visible_; } // What has to be read, None = nothing

private:
    void draw_threads(const ExeDetail& d);
    void draw_modules(const ExeDetail& d);
    void draw_tree(const ExeDetail& d);

    const ExeDetail* detail_ = nullptr;
    DetailPart part_ = DetailPart::None;
    DetailPart visible_ = DetailPart::None;
    bool scroll_to_ = false;
    bool all_threads_ = false;
};

} // namespace mb
