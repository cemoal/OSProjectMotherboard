#pragma once

#include "core/process_usage.hpp"
#include "core/types.hpp"
#include "scene/motherboard_scene.hpp"
#include "telemetry/process_usage.hpp"

namespace mb {

// Keeps track of which exe the user selected and draws its live usage card.
//
// The scene stores the selection as an index into RamState::processes, but that list is
// re-sorted by memory size on every scan. This class remembers the process itself and puts
// the index back after each poll, so the selection never slides onto another exe.
class ProcessPanel {
public:
    // Right after telemetry->poll(): the list may have a new order
    void restore_selection(const SystemSnapshot& snap, MotherboardScene& scene);
    // End of frame, before the next poll: pick up clicks and lifecycle changes
    void capture_selection(const SystemSnapshot& snap, const MotherboardScene& scene);
    // Inspector card. Call inside an ImGui window.
    void draw(const SystemSnapshot& snap, MotherboardScene& scene, const ProcessUsage& usage);

    const ProcessTarget& target() const { return target_; }
    // The user chose this exe; a trace that started by itself does not count
    bool pinned() const { return pinned_ && !target_.empty(); }

private:
    void pick(int row, MotherboardScene& scene);
    void draw_picker(const SystemSnapshot& snap, MotherboardScene& scene);
    void select_row(const ProcessMemInfo& row);
    int find_row(const RamState& ram) const;

    ProcessTarget target_;
    bool pinned_ = false;
    int applied_index_ = -1;
    char filter_[64] = {};
};

} // namespace mb
