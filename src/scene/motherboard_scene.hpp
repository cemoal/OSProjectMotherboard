#pragma once

#include "core/exe_comparison.hpp"
#include "core/memory_path.hpp"
#include "core/types.hpp"
#include "scene/board_layout.hpp"
#include "scene/board_model.hpp"
#include "scene/gpu_layout.hpp"
#include "scene/inside_layout.hpp"
#include "scene/gpu_live.hpp"
#include "scene/journey_drive.hpp"
#include "scene/studio.hpp"
#include "raylib.h"
#include "rlgl.h"

#include "scene/view_switch.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace mb {

// Everything drawn while this exists is moved: a part modelled at the first place appears at another one
struct Moved {
    explicit Moved(Vector3 by) {
        rlPushMatrix();
        rlTranslatef(by.x, by.y, by.z);
    }
    ~Moved() { rlPopMatrix(); }
    Moved(const Moved&) = delete;
    Moved& operator=(const Moved&) = delete;
};

class MotherboardScene {
public:
    MotherboardScene();
    ~MotherboardScene();

    void init_resources();
    void update(float dt, const SystemSnapshot& snap, bool ui_wants_mouse, bool ui_wants_keyboard);
    void render(const SystemSnapshot& snap) const;
    void render_overlay_labels(const SystemSnapshot& snap) const;
    // Part of the window that no panel covers. The view is centered there; call before update().
    void set_view_area(Rectangle area) { view_area_ = area; }

    ComponentId selected() const { return selected_; }
    const Camera3D& camera() const { return camera_; }
    ComponentId hovered() const { return hovered_; }
    int selected_instance() const { return selected_instance_; }
    int hovered_instance() const { return hovered_instance_; }
    int hovered_gpu() const { return hovered_ == ComponentId::Gpu && hovered_card_ >= 0 && static_cast<size_t>(hovered_card_) < plan_.cards.size() ? plan_.cards[static_cast<size_t>(hovered_card_)] : -1; }
    int hovered_ram_block() const { return hovered_ram_block_; }
    int hovered_cpu_core() const { return hovered_cpu_core_; }
    GpuBlock hovered_gpu_block() const { return hovered_gpu_block_; }
    GpuBlock selected_gpu_block() const { return selected_gpu_block_; }
    int selected_gpu_sm() const { return selected_gpu_sm_; }
    int selected_cpu_core() const { return selected_cpu_core_; }
    CoreSubUnit hovered_core_unit() const { return hovered_core_unit_; }
    CoreSubUnit selected_core_unit() const { return selected_core_unit_; }
    int selected_ram_slot() const { return selected_ram_slot_; }
    int active_socket() const { return active_socket_; } // Processor whose inside is shown
    void focus_socket(int socket);
    const BoardPlan& plan() const { return plan_; }
    int active_ram_slot(const RamState& ram) const;
    // Graphics card clicked on the board, -1 = none. The caller passes it to the provider.
    void request_gpu(int index) { // Same as a click on its card
        gpu_request_ = index;
        focus_component(ComponentId::Gpu);
    }
    int take_gpu_request() { return std::exchange(gpu_request_, -1); }
    int selected_ssd_index() const { return selected_ssd_index_; }
    int highlighted_process() const { return highlighted_process_; }
    bool ram_xray_active() const { return ram_xray_active_; }
    const DigitalLogicSim& logic_sim() const { return logic_; }
    DigitalLogicSim& logic_sim_mut() { return logic_; }
    const MmuSimState& mmu_sim() const { return mmu_; }
    MmuSimState& mmu_sim_mut() { return mmu_; }
    int selected_logic_item() const { return selected_logic_item_; }
    void set_selected_logic_item(int idx) { selected_logic_item_ = idx; }

    // Live .exe Launch Lifecycle Visualizer
    bool part_present(ComponentId id, const SystemSnapshot& snap) const; // Does this machine have this part?
    const ProcessLifecycleState& lifecycle() const { return lifecycle_; }
    ProcessLifecycleState& lifecycle_mut() { return lifecycle_; }
    // Usage sample of the traced exe; call before update(). Samples of another PID are ignored.
    void set_process_usage(const ProcessUsage& usage) { process_usage_ = usage; }
    // Two exes to show on the overview, nullptr = none; call before update()
    void set_comparison(const ExeComparison* c);
    bool comparing() const { return comparing_; }
    struct ComparedLabel {
        std::string text;
        Color color;
    };
    std::vector<ComparedLabel> comparison_labels(ComponentId part) const; // For CPU, RAM, GPU or disk
    // Pace of everything that moves on its own: 1 = live, 0 = a paused recording. Camera and mouse stay as they are.
    void set_time_scale(float scale) { time_scale_ = scale; }
    // While a recording plays, space and arrow keys belong to its player
    void set_replaying(bool on) { replaying_ = on; }
    // After a jump to another moment: launches listed there are old news and start nothing
    void skip_launches(const SystemSnapshot& snap);
    // Another computer is shown from now on: leave views that may not exist there
    void reset_view();
    const JourneyDrive& journey() const { return journey_; }
    Vector3 journey_marker() const { return payload_.pos; } // Place of the traced exe on the board
    void start_process_lifecycle(const std::string& name, uint32_t pid, uint64_t rss_mb,
                                 bool follow_camera, bool is_live_capture, const SystemSnapshot& snap);
    void stop_process_lifecycle();
    void apply_lifecycle_camera(const SystemSnapshot& snap); // Shows the part of the current stage
    void set_lifecycle_stage(LifecycleStage stage, const SystemSnapshot& snap);
    void set_lifecycle_stage_index(int index, const SystemSnapshot& snap);
    void step_lifecycle(int delta, const SystemSnapshot& snap);
    void dismiss_launch_toast();
    void accept_launch_toast(const SystemSnapshot& snap);
    static int resolve_process_index(const RamState& ram, uint32_t pid, const std::string& name);

    void set_highlighted_process(int proc_idx) { highlighted_process_ = proc_idx; }
    // While the user has chosen an exe, other launches only show a notification
    void set_exe_pinned(bool pinned) { exe_pinned_ = pinned; }
    void set_selected_cpu_core(int core_idx) { selected_cpu_core_ = core_idx; }
    void set_selected_core_unit(CoreSubUnit unit) { selected_core_unit_ = unit; }
    void focus_component(ComponentId id);
    void focus_cpu_core(int core_idx);
    void focus_gpu_sm(int sm_idx);
    void set_selected_gpu_block(GpuBlock block) { selected_gpu_block_ = block; }
    bool gpu_unit_has(GpuBlock block) const; // Is this part drawn inside the unit of the shown card?
    void focus_memory_path(); // Von Neumann bottleneck: core, caches, shared path, RAM
    MemoryPathSim& memory_path_mut() { return memory_path_; }
    void focus_alu_internals();
    void focus_register_internals();
    void focus_mmu_internals(const SystemSnapshot& snap);
    void trigger_mmu_scenario(MmuScenario sc, const SystemSnapshot& snap);
    void select_mmu_process(int proc_idx, const SystemSnapshot& snap);
    void focus_full_adder(int bit_idx);
    void focus_flip_flop(int reg_idx, int bit_idx);
    void step_logic();
    void focus_ram_slot(int slot_idx, const SystemSnapshot& snap);
    void focus_ssd(int ssd_idx);
    // Inside of the memory and of an SSD
    void focus_inside(ComponentId view);
    void press_inside(InsidePart part, int index); // Same as a click on it
    bool drive_opens(const SystemSnapshot& snap, int drive) const; // Made of flash, and drawn
    InsidePart hovered_inside() const { return hovered_inside_; }
    int hovered_inside_index() const { return hovered_inside_index_; }
    InsidePart selected_inside() const { return selected_inside_; }
    void set_selected_inside(InsidePart part) { selected_inside_ = part; }
    const DramSpec& dram() const { return dram_; }
    int selected_bank() const { return selected_bank_; }
    int selected_ram_block() const { return selected_ram_block_; } // Of the memory map, -1 = none
    DramBankSim& bank_sim_mut() { return bank_sim_; }
    DramCellSim& cell_sim_mut() { return cell_sim_; }
    NandBlockSim& block_sim_mut() { return block_sim_; }
    NandCellSim& flash_cell_mut() { return flash_cell_; }
    float inside_alpha() const; // How much of the chosen inside view is on screen
    float open_stick_alpha() const { return 1.0f - stick_gone_; } // The stick whose chip is shown
    float ram_inside_alpha() const { return ram_cells_.shown() >= kSlotViews ? ram_cells_.of(ram_cells_.shown()) : 0.0f; } // Also while it is leaving
    float drive_alpha(int drive) const { return static_cast<size_t>(drive) < drive_covers_.size() ? drive_covers_[static_cast<size_t>(drive)].of(0) : 1.0f; }
    // Capacitors, resistors, plugs: they answer no program, so the picture only says what such parts do
    static bool is_small_part(ComponentId id) { return id >= ComponentId::ChipCapacitor && id <= ComponentId::PinHeader; }
    const std::vector<SmallPart>& small_parts() const { return small_parts_; }
    void show_part_names(bool on) { part_names_ = on; }
    bool part_names_shown() const { return part_names_; }

private:
    static constexpr float kOverviewDistance = 16.5f; // Whole board between the rail and the panel
    static constexpr Color kUnmeasuredColor{178, 164, 206, 255};

    struct PickBox {
        ComponentId id;
        int instance_index; // Distinguishes repeating instances (e.g. Left VRM vs Top VRM)
        BoundingBox box;
        float distance;
        float yaw;
        float pitch;
    };

    // Animation state of the opened graphics card, eased towards the latest samples
    struct GpuFlows {
        JourneyChannel work, encode, decode, copy; // Selected exe, or the card when none is selected
        JourneyChannel memory, pcie_rx, pcie_tx;   // Always the whole card
        float work_phase = 0.0f, encode_phase = 0.0f, decode_phase = 0.0f, copy_phase = 0.0f;
        float memory_phase = 0.0f, rx_phase = 0.0f, tx_phase = 0.0f;
        float sm_card = 0.0f, sm_exe = 0.0f, vram_card = 0.0f, vram_exe = 0.0f; // 0..1
    };
    // Traffic of one of the two compared exes
    struct ComparedFlow {
        JourneyDrive drive;
        float cpu_phase = 0.0f, gpu_phase = 0.0f, disk_phase = 0.0f;
    };
    // Marker of the traced exe. Worked out once per update, so drawing, label and camera agree.
    struct JourneyPayload {
        Vector3 pos{};
        Vector3 carry{};            // Rest of the step between two stages, fades to zero
        Vector3 label{};
        std::vector<Vector3> trail; // From the last stop to pos
        Color color{};
        LifecycleStage stage = LifecycleStage::DiskRead;
        float size = 0.24f;
        float fade = 0.0f;
        bool visible = false;
        bool fresh = true;   // New journey: take over all values as they are
        bool jumped = false; // Moved to another place on purpose, do not glide there
    };
    // Traffic of a bus on the overview
    struct BoardFlow {
        JourneyChannel channel;
        float phase = 0.0f;
    };
    struct CardMotion {
        BoardFlow flow;
        float fan_speed = 0.0f, fan_angle = 0.0f;
    };
    struct CoreBar {
        float kernel = 0.0f, user = 0.0f, irq = 0.0f;
    };
    struct Print { // Text that lies on a part
        Vector3 at, right, down;
        float size;
        std::string text;
        Color color;
        bool centered;
    };
    struct CameraGoal {
        Vector3 target{0.0f, 0.2f, 0.0f};
        float yaw = 0.52f, pitch = 0.68f, distance = kOverviewDistance;
    };
    using PillFn = std::function<void(Vector3, const char*, Color, bool)>;

    void update_camera(float dt, bool ui_wants_mouse, bool ui_wants_keyboard);
    void update_picking(const SystemSnapshot& snap, bool ui_wants_mouse);
    void update_board_motion(float dt, float flow_dt, const SystemSnapshot& snap);
    void rebuild_board(const SystemSnapshot& snap); // When the machine on screen has changed
    void draw_board_parts(const SystemSnapshot& snap) const;
    void draw_laptop_fans() const;
    static void draw_fan_blade(float inner, float outer, float sweep, float width, float thickness, Color color, bool axial);
    void glow(Vector3 at, float radius, Color color) const;
    void print_on(Vector3 at, Vector3 right, Vector3 down, float size, const char* text, Color color, bool centered = true) const;
    void print_fit(Vector3 at, Vector3 right, Vector3 down, float size, float width, const std::string& text, Color color) const; // Shrinks what is too long
    void draw_prints() const;
    // Draws at once, or, while it is partly transparent, after everything solid and as one picture:
    // its own back sides never shine through
    void fade(float alpha, std::function<void()> draw) const;
    void draw_fading() const;
    float stick_aside(size_t s) const { return s < stick_aside_.size() ? smooth_step(stick_aside_[s]) : 0.0f; }
    float card_alpha(int slot) const;
    float card_in_way(const Ray& ray) const; // How far a standing graphics card is along the ray, very far when there is none
    void update_opening(float dt, const SystemSnapshot& snap);
    void draw_heat_pipes() const;
    void draw_bus_traces(const SystemSnapshot& snap) const;
    void draw_lifecycle_effects(const SystemSnapshot& snap) const;
    void update_comparison(float dt, float flow_dt, const SystemSnapshot& snap);
    void draw_comparison(const SystemSnapshot& snap) const;
    void draw_compared_way(size_t exe, const std::vector<Vector3>& way, VisitState state, const JourneyChannel& ch, float phase) const;
    void remap_process_indices(const RamState& ram);
    void update_lifecycle_camera(const SystemSnapshot& snap);
    float stage_progress() const; // 0..1
    static std::pair<float, float> stage_loop_range(LifecycleStage stage);
    std::vector<Vector3> disk_route() const;
    Vector3 journey_point(const SystemSnapshot& snap, float t, std::vector<Vector3>& trail) const;
    void update_payload(float dt, const SystemSnapshot& snap);
    bool payload_in_cpu() const;
    void update_journey_drive(float dt, float flow_dt, const SystemSnapshot& snap);
    float journey_phase(LifecycleStage stage) const;
    void draw_flow_packets(Vector3 start, Vector3 end, float phase, const JourneyChannel& ch, Color color, float radius) const;
    void draw_packet(Vector3 pos, const JourneyChannel& ch, Color color, float radius, Vector3 way = {}, float behind = 0.0f) const; // Way it moves, and how far it has come
    void draw_flow_path(const std::vector<Vector3>& points, float phase, const JourneyChannel& ch, Color color, float radius) const;
    void draw_screen_note(const char* txt) const;
    Vector2 to_screen(Vector3 world) const;
    void draw_cpu(const SystemSnapshot& snap, int socket) const;
    void draw_vrm(const SystemSnapshot& snap, int socket) const;
    void draw_socket_link() const;
    void draw_cpu_core_internals(const SystemSnapshot& snap, float alpha) const;
    void draw_cpu_core_pipeline(const SystemSnapshot& snap) const;
    void draw_alu_internals(float alpha) const;
    void draw_register_internals(float alpha) const;
    void draw_mmu_internals(float alpha) const;
    void draw_full_adder_gates(float alpha) const;
    void draw_flip_flop_gates(float alpha) const;
    void draw_logic_wires() const;
    void update_logic(float dt, const SystemSnapshot& snap);
    bool pick_logic(const Ray& ray);
    bool draw_logic_labels(const PillFn& pill) const;
    static void draw_gate_not(Vector3 pos, float h, float scale, Color body, bool hi);
    static void draw_gate_and_or_nand(Vector3 pos, float h, float scale, Color body, bool is_nand, bool hi);
    static void draw_gate_or_or_xor(Vector3 pos, float h, float scale, Color body, bool is_xor, bool hi);
    float memory_path_end_x(const RamState& ram) const;
    Vector3 memory_request_pos(const MemRequest& r, bool instruction, float end_x) const;
    void draw_memory_path_blocks(float alpha) const;
    void draw_memory_path_requests() const;
    void draw_memory_path_labels(const SystemSnapshot& snap, const PillFn& pill) const;
    void draw_ram(const SystemSnapshot& snap, int socket) const;
    void draw_gpu(const SystemSnapshot& snap) const;
    void draw_gpu_card(const SystemSnapshot& snap, int slot) const;
    Vector3 gpu_die_center() const;
    void update_gpu(float dt, float flow_dt, const SystemSnapshot& snap);
    bool pick_gpu(const Ray& ray);
    void draw_gpu_die() const;
    void draw_gpu_sm() const;
    void draw_gpu_flows() const;
    void draw_gpu_labels(const PillFn& pill) const;
    void draw_ssd(const SystemSnapshot& snap) const;
    void draw_drive(const SystemSnapshot& snap, const DriveSpot& spot) const;
    InsideFrame ram_frame(int slot) const; // At the first processor, like everything in its area
    InsideFrame ssd_frame(int drive) const;
    InsideFrame inside_frame() const;
    static int ram_view(int slot, int depth) { return slot + 1 + depth * kSlotViews; } // For ram_cells_
    void update_inside(float dt, float flow_dt, const SystemSnapshot& snap);
    void pick_inside(const Ray& ray);
    void draw_inside(ComponentId view, float alpha, float used) const; // On its tray; used: 0..1 of the drive
    void draw_inside_flows() const;
    void draw_inside_labels(const PillFn& pill) const;
    const char* inside_note() const;
    void draw_chipset(const SystemSnapshot& snap) const;
    void look_at_small_part(int index);
    void draw_part_names(std::vector<Rectangle>& placed) const;
    void draw_data_packets(Vector3 start, Vector3 end, float speed, int count, Color color, float radius = 0.075f) const;

    static Color heat_color(const Metric& temp_c, float min_t, float max_t); // Grey without a reading
    static Color ram_block_color(const RamState& ram, const RamBlock& block);
    static BoundingBox ram_block_box(size_t local_idx, float face_x);
    BoundingBox cpu_core_box(size_t thread) const;
    const DriveSpot* drive_spot(int drive) const; // nullptr = no place on the picture for this drive
    Vector3 ssd_position(int drive) const;
    DimmPlace dimm_place(int slot_idx) const;
    float dimm_slot_x(int slot_idx) const { return dimm_place(slot_idx).x; }
    float last_dimm_x(int socket) const;
    int ram_slot_in(const RamState& ram, int socket) const; // The chosen stick, or the last one of this processor
    int socket_of_core(int core) const;
    void set_active_socket(int socket);
    static bool in_socket_area(ComponentId id); // Parts that every processor has for itself
    Vector3 view_offset() const;                // From the place of the first socket or card to the shown one
    Vector3 shown_card_offset() const;

    Camera3D camera_{};
    Vector3 desired_target_{0.0f, 0.2f, 0.0f};
    float orbit_yaw_ = 0.52f;
    float desired_yaw_ = 0.52f;
    float orbit_pitch_ = 0.68f;
    float desired_pitch_ = 0.68f;
    float orbit_distance_ = kOverviewDistance;
    float desired_distance_ = kOverviewDistance;
    CameraGoal goal_{}; // Between the desired view and the camera
    Glide glide_target_[3], glide_distance_, glide_yaw_, glide_pitch_, glide_shift_[2];

    Rectangle view_area_{0.0f, 0.0f, 0.0f, 0.0f};
    Vector2 view_shift_{0.0f, 0.0f}; // Offset of the view center from the window center, in pixels
    bool view_shift_ready_ = false;

    Font label_font_{};
    bool has_custom_font_ = false;
    Font print_font_{};
    bool has_print_font_ = false;
    bool resources_ready_ = false; // false: no window, as in the tests
    mutable Studio studio_; // Lamps, shadows and collected glows belong to the picture, not to the state
    BoardModelInput board_input_{};
    std::vector<SmallPart> small_parts_;
    bool part_names_ = false;
    bool board_built_ = false;
    Mesh board_mesh_{};
    Texture2D board_texture_{};
    mutable bool casting_ = false; // Drawing for the shadows only
    mutable std::vector<Print> prints_;
    BoardFlow ram_flow_{}, read_flow_{}, write_flow_{}, chipset_flow_{};
    std::vector<CardMotion> card_motion_; // By slot
    std::vector<CoreBar> core_bars_;      // By thread
    std::vector<float> drive_led_;        // By drive, 0 = dark
    float case_fan_speed_ = 0.0f, case_fan_angle_ = 0.0f;

    ComponentId selected_ = ComponentId::Motherboard;
    ComponentId hovered_ = ComponentId::None;
    int selected_instance_ = -1;
    int hovered_instance_ = -1;
    int hovered_ram_block_ = -1;
    int hovered_cpu_core_ = -1;
    GpuBlock hovered_gpu_block_ = GpuBlock::None;
    int hovered_gpu_index_ = -1;
    GpuBlock selected_gpu_block_ = GpuBlock::None;
    int selected_gpu_sm_ = 0;
    int selected_cpu_core_ = -1;
    CoreSubUnit hovered_core_unit_ = CoreSubUnit::None;
    CoreSubUnit selected_core_unit_ = CoreSubUnit::None;
    int selected_ram_slot_ = -1;
    int selected_ssd_index_ = 0;
    int highlighted_process_ = -1;
    bool exe_pinned_ = false;
    std::vector<std::pair<uint32_t, std::string>> last_processes_; // (pid, name) rows the indices refer to
    // The route of a traced exe is drawn on the first processor: which one runs it is not measured
    static constexpr int kJourneySocket = 0;
    BoardPlan plan_{};
    std::vector<CpuLayout> cpu_layouts_{CpuLayout{}}; // One per drawn processor
    std::vector<DimmPlace> dimm_places_;
    std::vector<int> core_sockets_;
    int active_socket_ = 0;
    int hovered_socket_ = -1;
    int hovered_card_ = -1; // Slot number in the plan
    int shown_gpu_ = -1;    // Index of the GPU the layout below belongs to
    int gpu_request_ = -1;
    std::vector<DriveSpot> drive_spots_;
    int system_drive_ = 0;
    // What is seen of every part that opens. The values below are read from these once per frame.
    enum CpuView { kViewLid, kViewDie, kViewCore, kViewAlu, kViewRegister, kViewMmu, kViewAdder, kViewFlipFlop, kViewMemoryPath };
    enum GpuView { kCard, kGpuDie, kGpuUnit, kStoodAside }; // The last: an integrated GPU opens in its place
    struct CpuCover {
        ViewSwitch view;
        float plate = 0.0f; // Floor under everything deeper than the die, stays while those views change
    };
    std::vector<CpuCover> cpu_covers_{CpuCover{}}; // By socket
    std::vector<ViewSwitch> gpu_covers_;           // By GPU
    ViewSwitch pipes_;                             // Laptop heat pipes: 0 = in place, 1 = away
    static constexpr int kSlotViews = 1000;
    ViewSwitch ram_cells_;                         // 0 = none, else see ram_view(): the map on a stick or what is deeper
    float stick_bare_ = 0.0f;                      // The cover of the open stick is flat, stays while the views on it change
    float stick_gone_ = 0.0f;                      // The open stick has made room for the inside of its chips
    std::vector<ViewSwitch> drive_covers_;         // By drive, 0 = the drive itself, else ssd_depth()
    int posed_stick_ = -1;                         // The one the others make room for
    std::vector<float> stick_aside_;               // By stick: 1 = stood up (laptop) or faded in front of the open one
    std::vector<float> drive_open_;                // By drive
    struct Fading {
        Matrix place;
        std::function<void()> draw;
    };
    mutable std::vector<Fading> fading_;
    float cpu_open_ = 0.0f;
    float core_open_ = 0.0f;
    float alu_open_ = 0.0f;
    float reg_open_ = 0.0f;
    float mmu_open_ = 0.0f;
    float fa_open_ = 0.0f;
    float ff_open_ = 0.0f;
    float memory_path_open_ = 0.0f;
    float memory_path_end_x_ = 1.45f; // Where the shared path meets the first memory stick
    MemoryPathSim memory_path_{};
    float ram_open_ = 0.0f;
    int shown_slot_ = 0; // Stick that a RAM view belongs to
    InsidePart hovered_inside_ = InsidePart::None, selected_inside_ = InsidePart::None;
    int hovered_inside_index_ = -1;
    int selected_bank_ = 0, selected_nand_block_ = 0, selected_ram_block_ = -1;
    DramSpec dram_{};
    DramBankSim bank_sim_{};
    DramCellSim cell_sim_{};
    NandBlockSim block_sim_{};
    NandCellSim flash_cell_{};
    BoardFlow inside_read_{}, inside_write_{};
    float gpu_die_open_ = 0.0f;
    float gpu_sm_open_ = 0.0f;
    GpuFlows gpu_flows_{};
    GpuSpec gpu_spec_{};     // Chip the layout below was built for
    GpuLayout gpu_layout_{};
    bool gpu_has_vram_reading_ = false;
    bool ram_xray_active_ = false;
    bool is_panning_ = false;
    bool is_orbiting_ = false;
    float anim_time_ = 0.0f;
    float logic_clk_accum_ = 0.0f;
    DigitalLogicSim logic_{};
    MmuSimState mmu_{};
    int hovered_logic_item_ = -1;
    int selected_logic_item_ = -1;

    ProcessLifecycleState lifecycle_{};
    ProcessUsage process_usage_{};
    JourneyDrive journey_{};
    ExeComparison comparison_{};
    std::array<ComparedFlow, 2> compared_{};
    bool comparing_ = false;
    float comparison_alpha_ = 0.0f;
    JourneyPayload payload_{};
    Vector2 ram_span_{-3.32f, 0.10f}; // First and last block column of the exe, z
    float gpu_sweep_end_ = 1.37f;     // Last VRAM block of the exe on the closed card, x
    float flow_phase_disk_ = 0.0f; // Integrated per channel: a speed change never makes packets jump
    float flow_phase_ram_ = 0.0f;
    float flow_phase_cpu_ = 0.0f;
    float flow_phase_gpu_ = 0.0f;
    uint64_t last_seen_launch_seq_ = 0;
    float time_scale_ = 1.0f;
    bool replaying_ = false;

    std::vector<PickBox> pick_boxes_;
};

} // namespace mb
