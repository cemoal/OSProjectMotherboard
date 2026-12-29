#pragma once

#include "core/process_usage.hpp"
#include "core/types.hpp"
#include "scene/motherboard_scene.hpp"
#include "telemetry/process_usage.hpp"
#include "ui/exe_detail_panel.hpp"

#include "imgui.h"

#include <string>
#include <utility>
#include <vector>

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
    // For a recording: only the exe that was watched back then has values. Selects it when it changes.
    void follow_recording(const ProcessUsage& recorded);
    // Newest measurement of the live exe; keeps the last ones for the curves
    void record(const ProcessUsage& usage);
    void show_samples(const std::vector<ProcessUsage>* samples) { recorded_samples_ = samples; } // Of the recording
    // Inspector card. Call inside an ImGui window.
    void draw(const SystemSnapshot& snap, MotherboardScene& scene, const ProcessUsage& usage);

    const ProcessTarget& target() const { return target_; }
    // The user chose this exe; a trace that started by itself does not count
    bool pinned() const { return (pinned_ || comparing()) && !target_.empty(); }

    // Watch all processes with this name. false = none is running any more.
    bool choose(const std::string& name, const SystemSnapshot& snap, MotherboardScene& scene);
    // Where the card and its journey button were drawn last (x, y, right, bottom); zero = not drawn
    const ImVec4& section_at() const { return section_at_; }
    const ImVec4& journey_at() const { return journey_at_; }

    void count_all_processes() { target_.group = !target_.empty(); } // Same as the checkbox

    // Second exe, measured together with the first. Row of RamState::processes; false = the same exe again.
    bool compare_with(int row, const SystemSnapshot& snap, MotherboardScene& scene);
    bool comparing() const { return !recorded_ && !target_.empty() && !other_.empty(); }
    // What to measure: one exe, or two under the same rule, so that neither is counted in parts
    std::pair<ProcessTarget, ProcessTarget> measured() const;
    // Newest result for draw(), nullptr = none
    void show_comparison(const ExeComparison* c) { comparison_ = c; }
    bool take_restart() { return std::exchange(restart_, false); } // The user wants to measure from now on

    // Inside of the exe: threads, libraries, child processes. Read only while it is on screen.
    ExeDetailPanel& detail_panel() { return detail_panel_; }
    const ExeDetailPanel& detail_panel() const { return detail_panel_; }

private:
    void pick(int row, MotherboardScene& scene);
    void draw_curves(const ProcessUsage& usage);
    void draw_comparison(const SystemSnapshot& snap, MotherboardScene& scene);
    int process_combo(const char* id, const char* preview, const SystemSnapshot& snap, int current, const ProcessTarget* skip);
    void draw_picker(const SystemSnapshot& snap, MotherboardScene& scene);
    void select_row(const ProcessMemInfo& row);
    static bool same_exe(const ProcessTarget& t, const ProcessMemInfo& row);
    int find_row(const RamState& ram) const;

    bool is_target(const ProcessUsage& usage) const;

    ExeDetailPanel detail_panel_;
    ProcessTarget target_;
    ProcessTarget other_;         // Compared with target_
    const ExeComparison* comparison_ = nullptr;
    bool restart_ = false;
    bool recorded_ = false;       // This panel shows a recording
    ProcessTarget followed_;      // Exe the recording was last watching
    bool pinned_ = false;
    int applied_index_ = -1;
    char filter_[64] = {};
    std::vector<ProcessUsage> samples_;
    const std::vector<ProcessUsage>* recorded_samples_ = nullptr;
    bool curves_open_ = true;
    ImVec4 section_at_{}, journey_at_{};
};

} // namespace mb
