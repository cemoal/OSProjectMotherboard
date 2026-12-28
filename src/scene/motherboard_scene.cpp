#include "scene/motherboard_scene.hpp"
#include "core/brands.hpp"
#include "core/sockets.hpp"

#include "raymath.h"
#include "rlgl.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace mb {

namespace {
BoundingBox make_box(Vector3 center, Vector3 size) {
    Vector3 half{size.x * 0.5f, size.y * 0.5f, size.z * 0.5f};
    return BoundingBox{
        Vector3{center.x - half.x, center.y - half.y, center.z - half.z},
        Vector3{center.x + half.x, center.y + half.y, center.z + half.z}
    };
}

struct CoreUnitSpec {
    CoreSubUnit id;
    const char* short_label;
    Vector3 local_offset; // Offset relative to CPU center {-1.6, 0.42, -1.6}
    Vector3 size;
    Color base_color;
};

// Architecturally ordered x86-64 Core Floorplan (centered at CPU die)
constexpr CoreUnitSpec kCoreUnits[9] = {
    // Top Row: Front-End (Instruction Fetch -> Control/Decode -> Interrupts)
    {CoreSubUnit::L1Instruction, "L1i",      {-0.68f, 0.0f, -0.66f}, {0.56f, 0.14f, 0.42f}, {80, 159, 166, 255}},
    {CoreSubUnit::ControlUnit,   "CU",       { 0.00f, 0.0f, -0.66f}, {0.66f, 0.17f, 0.42f}, {99, 161, 208, 255}},
    {CoreSubUnit::LocalApic,     "APIC",     { 0.68f, 0.0f, -0.66f}, {0.56f, 0.14f, 0.42f}, {206, 152, 104, 255}},
    // Middle Row: Execution Engine (Integer ALU <-> Register File <-> Vector FPU/SIMD)
    {CoreSubUnit::Alu,           "ALU",      {-0.66f, 0.0f, -0.10f}, {0.62f, 0.22f, 0.50f}, {96, 179, 216, 255}},
    {CoreSubUnit::Registers,     "REG",      { 0.00f, 0.0f, -0.10f}, {0.56f, 0.18f, 0.50f}, {199, 169, 107, 255}},
    {CoreSubUnit::FpuSimd,       "FPU/SIMD", { 0.66f, 0.0f, -0.10f}, {0.62f, 0.20f, 0.50f}, {159, 137, 208, 255}},
    // Lower-Middle Row: Load/Store & Virtual Memory (L1d Data Cache <-> MMU & TLB)
    {CoreSubUnit::L1Data,        "L1d",      {-0.48f, 0.0f,  0.42f}, {0.92f, 0.15f, 0.36f}, {85, 171, 144, 255}},
    {CoreSubUnit::MmuTlb,        "MMU/TLB",  { 0.48f, 0.0f,  0.42f}, {0.92f, 0.16f, 0.36f}, {197, 136, 123, 255}},
    // Bottom Full-Width Strip: Private Unified L2 Cache
    {CoreSubUnit::L2Cache,       "L2 CACHE", { 0.00f, 0.0f,  0.82f}, {1.92f, 0.14f, 0.28f}, {123, 136, 197, 255}},
};

constexpr Vector3 kCpuDieCenter{-1.6f, 0.46f, -1.6f};

Ray moved_ray(Ray ray, Vector3 part_offset) {
    ray.position = Vector3Subtract(ray.position, part_offset);
    return ray;
}

// Every other L3 domain in a lighter tone, so the cores that share one can be told apart
Color cache_tone(Color base, int l3_domain) {
    return l3_domain % 2 == 1 ? ColorBrightness(base, 0.35f) : base;
}
} // namespace

MotherboardScene::MotherboardScene() {
    camera_.up = Vector3{0.0f, 1.0f, 0.0f};
    camera_.fovy = 42.0f;
    camera_.projection = CAMERA_PERSPECTIVE;
    camera_.target = desired_target_;
    camera_.position = Vector3{9.0f, 9.5f, 9.5f};

    pick_boxes_ = {
        {ComponentId::Cpu,          0, make_box({-1.6f,  0.45f, -1.6f},  {2.7f,  0.7f,  2.7f}),  4.8f,  0.35f, 0.96f},
        {ComponentId::Gpu,          0, make_box({-1.2f,  0.70f,  2.4f},  {6.6f,  1.1f,  2.0f}),  6.6f,  0.22f, 0.34f},
        {ComponentId::Chipset,      0, make_box({ 3.3f,  0.45f,  2.4f},  {2.2f,  0.7f,  2.2f}),  5.0f,  0.60f, 0.75f},
        {ComponentId::VrmHeatsink,  0, make_box({-4.18f, 0.42f, -1.60f}, {0.48f, 0.62f, 3.10f}), 4.2f,  0.65f, 0.72f},
        {ComponentId::CmosBattery,  0, make_box({ 1.25f, 0.24f,  2.75f}, {0.85f, 0.35f, 0.85f}), 3.4f,  0.45f, 0.92f},
        {ComponentId::PowerAtx24,   0, make_box({ 5.55f, 0.32f, -1.2f},  {0.65f, 0.55f, 2.5f}),  4.4f,  1.15f, 0.62f},
        {ComponentId::PowerEps8,    0, make_box({-3.95f, 0.32f, -4.08f}, {1.15f, 0.55f, 0.65f}), 3.8f,  0.35f, 0.78f},
        {ComponentId::RearIo,       0, make_box({-4.95f, 0.48f, -1.6f},  {0.85f, 0.95f, 4.5f}),  5.2f, -0.85f, 0.55f},
        {ComponentId::PcieSlot,     0, make_box({-1.6f,  0.22f,  4.15f}, {2.55f, 0.30f, 0.40f}), 4.2f,  0.25f, 0.78f},
        {ComponentId::AudioCodec,   0, make_box({-4.45f, 0.22f,  3.92f}, {0.58f, 0.26f, 0.58f}), 3.5f, -0.35f, 0.82f},
        {ComponentId::BiosRom,      0, make_box({ 2.02f, 0.20f,  2.75f}, {0.42f, 0.22f, 0.34f}), 3.2f,  0.45f, 0.92f},
        {ComponentId::PostDebugLed, 0, make_box({ 4.65f, 0.26f,  3.85f}, {0.72f, 0.26f, 0.48f}), 3.4f,  0.65f, 0.85f},
        // Laptop: ports on both sides, fans in the rear corners
        {ComponentId::RearIo,       1, make_box({-6.25f, 0.25f, -0.70f}, {0.75f, 0.50f, 4.30f}), 5.6f, -0.95f, 0.62f},
        {ComponentId::RearIo,       2, make_box({ 7.05f, 0.25f, -1.20f}, {0.75f, 0.50f, 3.10f}), 5.6f,  1.35f, 0.62f},
        {ComponentId::CoolingFan,   0, make_box({-4.50f, 0.18f, -5.15f}, {2.40f, 0.50f, 1.90f}), 5.4f,  0.35f, 0.80f},
        {ComponentId::CoolingFan,   1, make_box({ 5.30f, 0.18f, -5.15f}, {2.40f, 0.50f, 1.90f}), 5.4f,  0.35f, 0.80f},
        {ComponentId::WlanCard,     0, make_box({ 5.90f, 0.24f,  1.10f}, {1.05f, 0.34f, 1.30f}), 3.8f,  0.45f, 0.85f},
        {ComponentId::EmbeddedController, 0, make_box({5.90f, 0.20f, 2.75f}, {0.66f, 0.26f, 0.66f}), 3.4f, 0.45f, 0.88f},
    };

    // Individual Gold Japanese Audio Capacitors (0..3, cleanly south of GPU shroud at z=3.55..4.30)
    for (int a = 0; a < 4; ++a) {
        pick_boxes_.push_back({ComponentId::AudioCapacitor, a, make_box({-3.92f, 0.24f, 3.55f + a * 0.25f}, {0.22f, 0.28f, 0.22f}), 3.1f, -0.30f, 0.85f});
    }

    // Individual Ferrite Chokes (0..5 Left VCore, 6..10 Top SoC) + Individual Solid Capacitors (0..5 Left, 6..10 Top)
    for (int i = 0; i < 6; ++i) {
        float z = -2.85f + i * 0.50f;
        pick_boxes_.push_back({ComponentId::VrmChokes,     i, make_box({-3.66f, 0.30f, z}, {0.38f, 0.32f, 0.38f}), 3.4f, 0.55f, 0.80f});
        pick_boxes_.push_back({ComponentId::VrmCapacitors, i, make_box({-3.24f, 0.27f, z}, {0.26f, 0.30f, 0.26f}), 3.2f, 0.55f, 0.82f});
    }
    for (int i = 0; i < 5; ++i) {
        float x = -2.72f + i * 0.56f;
        pick_boxes_.push_back({ComponentId::VrmChokes,     6 + i, make_box({x, 0.30f, -3.62f}, {0.38f, 0.32f, 0.38f}), 3.4f, 0.22f, 0.82f});
        pick_boxes_.push_back({ComponentId::VrmCapacitors, 6 + i, make_box({x, 0.27f, -3.22f}, {0.26f, 0.30f, 0.26f}), 3.2f, 0.22f, 0.84f});
    }

    // Individual SATA III Ports (0..3 on bottom-right edge)
    for (int s = 0; s < 4; ++s) {
        float z = 1.55f + s * 0.48f;
        pick_boxes_.push_back({ComponentId::SataPort, s, make_box({5.45f, 0.24f, z}, {0.60f, 0.28f, 0.38f}), 3.4f, 1.15f, 0.68f});
    }

    // Clickable 3D PCB Data Buses (CPU <-> RAM, GPU, NVMe, Chipset)
    pick_boxes_.push_back({ComponentId::BusDdr,      0, make_box({ 0.55f, 0.16f, -1.60f}, {1.65f, 0.18f, 1.35f}), 4.6f, 0.30f, 0.96f});
    pick_boxes_.push_back({ComponentId::BusPcieGpu,  0, make_box({-1.40f, 0.16f,  1.10f}, {2.05f, 0.18f, 0.65f}), 5.2f, 0.25f, 0.88f});
    pick_boxes_.push_back({ComponentId::BusPcieNvme, 0, make_box({-1.40f, 0.16f, -0.05f}, {1.10f, 0.18f, 0.45f}), 4.2f, 0.35f, 0.92f});
    pick_boxes_.push_back({ComponentId::BusDmi,      0, make_box({ 1.05f, 0.16f,  0.55f}, {1.65f, 0.18f, 1.45f}), 5.2f, 0.50f, 0.88f});

    focus_component(ComponentId::Motherboard);
}

int MotherboardScene::resolve_process_index(const RamState& ram, uint32_t pid, const std::string& name) {
    if (pid > 0) {
        for (size_t i = 0; i < ram.processes.size(); ++i) {
            if (ram.processes[i].pid == pid) return static_cast<int>(i);
        }
        if (ram.processes_per_pid) return -1; // This PID exited; another copy with the same name is not it
    }
    std::string target_base = normalize_exe_base(name);
    if (!target_base.empty()) {
        for (size_t i = 0; i < ram.processes.size(); ++i) {
            if (normalize_exe_base(ram.processes[i].name) == target_base) {
                return static_cast<int>(i);
            }
        }
    }
    return -1;
}

void MotherboardScene::remap_process_indices(const RamState& ram) {
    // The list is re-sorted by RSS on every poll, so carry the MMU selection over by PID.
    // highlighted_process_ is restored by ProcessPanel right after the poll; mapping it here too would shift it twice
    auto remap = [&](int& idx) {
        if (idx < 0 || static_cast<size_t>(idx) >= last_processes_.size()) return;
        const auto& [pid, name] = last_processes_[static_cast<size_t>(idx)];
        idx = resolve_process_index(ram, pid, name);
    };
    remap(mmu_.process_index);

    last_processes_.clear();
    for (const auto& p : ram.processes) last_processes_.emplace_back(p.pid, p.name);
}

void MotherboardScene::apply_lifecycle_camera(const SystemSnapshot& snap) {
    if (!lifecycle_.active || !lifecycle_.camera_follow) return;
    set_active_socket(kJourneySocket);
    switch (lifecycle_.stage) {
        case LifecycleStage::DiskRead:
            focus_ssd(system_drive_);
            break;
        case LifecycleStage::RamAlloc: {
            int slot = active_ram_slot(snap.ram);
            focus_ram_slot(slot, snap);
            break;
        }
        case LifecycleStage::CpuSchedule:
            focus_component(ComponentId::Cpu);
            break;
        case LifecycleStage::CpuExecute:
            focus_cpu_core(lifecycle_.target_core);
            break;
        case LifecycleStage::GpuPresent:
            focus_component(ComponentId::Gpu);
            break;
        case LifecycleStage::Running:
            focus_component(ComponentId::Motherboard);
            break;
    }
}

void MotherboardScene::update_lifecycle_camera(const SystemSnapshot& snap) {
    if (!lifecycle_.active || !lifecycle_.camera_follow || !lifecycle_.playing) return;
    set_active_socket(kJourneySocket);

    const float t = stage_progress();
    const Vector3 ppos = payload_.pos;

    switch (lifecycle_.stage) {
        case LifecycleStage::DiskRead:
            if (t < 0.36f) {
                // At the system drive, watching the read
                if (selected_ != ComponentId::Ssd || selected_ssd_index_ != system_drive_) focus_ssd(system_drive_);
            } else if (t < 0.64f && ssd_position(system_drive_).z > 1.4f) {
                // A drive far from the processor: go along with the payload
                selected_ = ComponentId::Motherboard;
                desired_target_ = ppos;
                desired_distance_ = 6.4f;
                desired_yaw_ = 0.35f;
                desired_pitch_ = 0.90f;
            } else {
                // Zoom to CPU I/O Die (PCIe Root Complex -> IMC) to watch DMA bypass the CPU Cores!
                selected_ = ComponentId::Motherboard;
                desired_target_ = {-1.30f, 0.46f, -0.88f};
                desired_distance_ = 4.6f;
                desired_yaw_ = 0.28f;
                desired_pitch_ = 0.96f;
            }
            break;
        case LifecycleStage::RamAlloc:
            if (t < 0.42f) {
                // Follow payload crossing DDR5 Memory Bus from CPU -> RAM
                selected_ = ComponentId::Motherboard;
                desired_target_ = ppos;
                desired_distance_ = 5.6f;
                desired_yaw_ = 0.48f;
                desired_pitch_ = 0.78f;
            } else if (selected_ != ComponentId::Ram) {
                // Enter 90-degree side-on X-Ray RAM view!
                focus_ram_slot(active_ram_slot(snap.ram), snap);
            }
            break;
        case LifecycleStage::CpuSchedule:
            if (t < 0.40f) {
                // Follow instruction fetch crossing DDR5 back from RAM -> CPU
                selected_ = ComponentId::Motherboard;
                desired_target_ = ppos;
                desired_distance_ = 5.5f;
                desired_yaw_ = 0.44f;
                desired_pitch_ = 0.82f;
            } else if (selected_ != ComponentId::Cpu) {
                // Open CPU lid & zoom into CPU Die (IMC -> L3 -> Target Core)!
                focus_component(ComponentId::Cpu);
            }
            break;
        case LifecycleStage::CpuExecute:
            // Enter right inside the target CPU Core microarchitecture!
            if (selected_ != ComponentId::CpuCore) {
                focus_cpu_core(lifecycle_.target_core);
            }
            break;
        case LifecycleStage::GpuPresent:
            if (t < 0.46f) {
                // Follow graphics payload racing from the CPU to the graphics card
                selected_ = ComponentId::Motherboard;
                desired_target_ = ppos;
                desired_distance_ = 6.2f;
                desired_yaw_ = 0.32f;
                desired_pitch_ = 0.72f;
            } else if (selected_ != ComponentId::Gpu && selected_ != ComponentId::GpuSm) {
                // Open the card and follow the work through the die
                focus_component(ComponentId::Gpu);
            }
            break;
        case LifecycleStage::Running:
            if (selected_ != ComponentId::Motherboard) {
                focus_component(ComponentId::Motherboard);
            }
            break;
    }
}

void MotherboardScene::start_process_lifecycle(const std::string& name, uint32_t pid, uint64_t rss_mb,
                                               bool follow_camera, bool is_live_capture, const SystemSnapshot& snap) {
    lifecycle_.active = true;
    lifecycle_.auto_started = false;
    lifecycle_.playing = true;
    lifecycle_.looping = false;
    payload_.fresh = true;
    lifecycle_.camera_follow = follow_camera;
    lifecycle_.is_live_capture = is_live_capture;
    lifecycle_.process_name = name.empty() ? "application.exe" : name;
    lifecycle_.pid = pid;
    lifecycle_.rss_mb = rss_mb;
    lifecycle_.profile = classify_exe_profile(lifecycle_.process_name, rss_mb);

    // Build profile-specific stage sequence (CLI/Compute skips GPU stage completely!)
    if (lifecycle_.profile == AppWorkloadProfile::CliComputeDaemon) {
        lifecycle_.stages[0] = LifecycleStage::DiskRead;
        lifecycle_.stages[1] = LifecycleStage::RamAlloc;
        lifecycle_.stages[2] = LifecycleStage::CpuSchedule;
        lifecycle_.stages[3] = LifecycleStage::CpuExecute;
        lifecycle_.stages[4] = LifecycleStage::Running;
        lifecycle_.stage_count = 5;
        lifecycle_.guessed_core_span = 4;
        lifecycle_.guessed_vram_banks = 0;
    } else if (lifecycle_.profile == AppWorkloadProfile::HeavyGpu3D) {
        lifecycle_.stages[0] = LifecycleStage::DiskRead;
        lifecycle_.stages[1] = LifecycleStage::RamAlloc;
        lifecycle_.stages[2] = LifecycleStage::CpuSchedule;
        lifecycle_.stages[3] = LifecycleStage::CpuExecute;
        lifecycle_.stages[4] = LifecycleStage::GpuPresent;
        lifecycle_.stages[5] = LifecycleStage::Running;
        lifecycle_.stage_count = 6;
        lifecycle_.guessed_core_span = 4;
        lifecycle_.guessed_vram_banks = 12;
    } else if (lifecycle_.profile == AppWorkloadProfile::MultiProcBrowser) {
        lifecycle_.stages[0] = LifecycleStage::DiskRead;
        lifecycle_.stages[1] = LifecycleStage::RamAlloc;
        lifecycle_.stages[2] = LifecycleStage::CpuSchedule;
        lifecycle_.stages[3] = LifecycleStage::CpuExecute;
        lifecycle_.stages[4] = LifecycleStage::GpuPresent;
        lifecycle_.stages[5] = LifecycleStage::Running;
        lifecycle_.stage_count = 6;
        lifecycle_.guessed_core_span = 3;
        lifecycle_.guessed_vram_banks = 6;
    } else {
        // LightweightGui
        lifecycle_.stages[0] = LifecycleStage::DiskRead;
        lifecycle_.stages[1] = LifecycleStage::RamAlloc;
        lifecycle_.stages[2] = LifecycleStage::CpuSchedule;
        lifecycle_.stages[3] = LifecycleStage::CpuExecute;
        lifecycle_.stages[4] = LifecycleStage::GpuPresent;
        lifecycle_.stages[5] = LifecycleStage::Running;
        lifecycle_.stage_count = 6;
        lifecycle_.guessed_core_span = 1;
        lifecycle_.guessed_vram_banks = 2;
    }

    if (!snap.gpu.exists() && lifecycle_.stage_count == 6) { // No GPU, no GPU stage
        lifecycle_.stages[4] = LifecycleStage::Running;
        lifecycle_.stage_count = 5;
        lifecycle_.guessed_vram_banks = 0;
    }
    lifecycle_.active_core_span = lifecycle_.guessed_core_span;
    lifecycle_.gpu_vram_bank_target = lifecycle_.guessed_vram_banks;
    lifecycle_.gpu_seen = false;
    journey_ = make_journey_drive(process_usage_, pid, lifecycle_.process_name, snap);

    lifecycle_.stage_index = 0;
    lifecycle_.stage = lifecycle_.stages[0];
    lifecycle_.stage_elapsed = 0.0f;
    lifecycle_.stage_duration = journey_stage_seconds(journey_.for_stage(lifecycle_.stage));
    lifecycle_.resolved_proc_index = resolve_process_index(snap.ram, pid, lifecycle_.process_name);
    if (lifecycle_.resolved_proc_index >= 0) {
        highlighted_process_ = lifecycle_.resolved_proc_index;
    }

    // Pick the busiest core (or core 0) as the OS Scheduler's target core
    int best_core = 0;
    float best_load = -1.0f;
    for (size_t i = 0; i < snap.cpu.cores.size(); ++i) {
        if (std::min(snap.cpu.cores[i].socket, plan_.sockets - 1) == kJourneySocket && snap.cpu.cores[i].usage_pct > best_load) {
            best_load = snap.cpu.cores[i].usage_pct;
            best_core = static_cast<int>(i);
        }
    }
    lifecycle_.target_core = best_core;
    update_payload(0.0f, snap);
    payload_.fresh = true; // Its place is settled by the next update, which knows the current layout
    update_lifecycle_camera(snap);
}

float MotherboardScene::journey_phase(LifecycleStage stage) const {
    switch (stage) {
        case LifecycleStage::DiskRead:   return flow_phase_disk_;
        case LifecycleStage::RamAlloc:   return flow_phase_ram_;
        case LifecycleStage::GpuPresent: return flow_phase_gpu_;
        default:                         return flow_phase_cpu_;
    }
}

void MotherboardScene::update_journey_drive(float dt, float flow_dt, const SystemSnapshot& snap) {
    // Samples arrive about once a second; ease what they drive so nothing jumps
    const JourneyDrive prev = journey_;
    journey_ = make_journey_drive(process_usage_, lifecycle_.pid, lifecycle_.process_name, snap);
    ease_channel(journey_.disk, prev.disk, dt);
    ease_channel(journey_.ram, prev.ram, dt);
    ease_channel(journey_.cpu, prev.cpu, dt);
    ease_channel(journey_.gpu, prev.gpu, dt);

    auto advance = [dt = flow_dt](float& phase, const JourneyChannel& ch) {
        phase = std::fmod(phase + dt * ch.speed, 1.0f);
    };
    advance(flow_phase_disk_, journey_.disk);
    advance(flow_phase_ram_, journey_.ram);
    advance(flow_phase_cpu_, journey_.cpu);
    advance(flow_phase_gpu_, journey_.gpu);

    // Core span and VRAM banks: measured when available, otherwise the guess made from the exe name
    lifecycle_.active_core_span = journey_.cpu.known()
        ? std::max(1, static_cast<int>(std::ceil(journey_.busy_cores - 0.05f)))
        : lifecycle_.guessed_core_span;
    if (journey_.vram.known() && snap.gpu.vram_total_mb > 0) {
        lifecycle_.gpu_vram_bank_target = journey_.vram.idle() ? 0
            : std::clamp(static_cast<int>(std::ceil(12.0f * journey_.vram.value / snap.gpu.vram_total_mb)), 1, 12);
    } else {
        lifecycle_.gpu_vram_bank_target = lifecycle_.guessed_vram_banks;
    }

    // The GPU stage follows measured GPU use; the name-based profile decides only when GPU was not read
    const bool gpu_known = journey_.gpu.known() || journey_.vram.known();
    if ((journey_.gpu.known() && !journey_.gpu.idle()) || (journey_.vram.known() && !journey_.vram.idle())) {
        lifecycle_.gpu_seen = true;
    }
    const bool want_gpu = !snap.gpu.exists() ? false
                        : gpu_known ? lifecycle_.gpu_seen
                                    : (lifecycle_.gpu_seen || lifecycle_.profile != AppWorkloadProfile::CliComputeDaemon);
    const bool has_gpu = lifecycle_.stage_count == 6;
    if (want_gpu != has_gpu && lifecycle_.stage != LifecycleStage::GpuPresent) {
        int n = 4; // DiskRead, RamAlloc, CpuSchedule, CpuExecute are always present
        if (want_gpu) lifecycle_.stages[n++] = LifecycleStage::GpuPresent;
        lifecycle_.stages[n++] = LifecycleStage::Running;
        lifecycle_.stage_count = n;
        if (lifecycle_.stage == LifecycleStage::Running) lifecycle_.stage_index = n - 1;
    }

    // Rescale the current stage in place so a new pace keeps the payload where it is
    const float seconds = Lerp(lifecycle_.stage_duration, journey_stage_seconds(journey_.for_stage(lifecycle_.stage)),
                               1.0f - std::exp(-4.0f * dt));
    lifecycle_.stage_elapsed *= seconds / std::max(0.1f, lifecycle_.stage_duration);
    lifecycle_.stage_duration = seconds;
}

void MotherboardScene::stop_process_lifecycle() {
    lifecycle_.active = false;
    lifecycle_.playing = false;
    lifecycle_.camera_follow = false;
    lifecycle_.resolved_proc_index = -1;
}

void MotherboardScene::set_lifecycle_stage_index(int index, const SystemSnapshot& snap) {
    if (!lifecycle_.active || lifecycle_.stage_count <= 0) return;
    lifecycle_.stage_index = std::clamp(index, 0, lifecycle_.stage_count - 1);
    lifecycle_.stage = lifecycle_.stages[lifecycle_.stage_index];
    lifecycle_.stage_duration = journey_stage_seconds(journey_.for_stage(lifecycle_.stage));
    lifecycle_.stage_elapsed = 0.0f;
    if (!lifecycle_.playing) { // Chosen by hand: repeat what the opened view shows
        lifecycle_.looping = true;
        lifecycle_.stage_elapsed = lifecycle_.stage_duration * stage_loop_range(lifecycle_.stage).first;
        payload_.jumped = true;
        apply_lifecycle_camera(snap);
    }
}

void MotherboardScene::set_lifecycle_stage(LifecycleStage stage, const SystemSnapshot& snap) {
    if (!lifecycle_.active) return;
    for (int i = 0; i < lifecycle_.stage_count; ++i) {
        if (lifecycle_.stages[i] == stage) {
            set_lifecycle_stage_index(i, snap);
            return;
        }
    }
}

void MotherboardScene::step_lifecycle(int delta, const SystemSnapshot& snap) {
    if (!lifecycle_.active) return;
    int next = std::clamp(lifecycle_.stage_index + delta, 0, lifecycle_.stage_count - 1);
    lifecycle_.playing = false; // Manual step pauses auto-advance so user can inspect calmly
    set_lifecycle_stage_index(next, snap);
}

void MotherboardScene::skip_launches(const SystemSnapshot& snap) {
    last_seen_launch_seq_ = snap.recent_launches.empty() ? 0 : snap.recent_launches.back().seq_id;
    dismiss_launch_toast();
}

void MotherboardScene::reset_view() {
    stop_process_lifecycle();
    selected_cpu_core_ = -1;
    selected_ram_slot_ = -1;
    selected_ssd_index_ = 0;
    selected_ram_block_ = -1;
    selected_bank_ = selected_nand_block_ = 0;
    selected_gpu_sm_ = 0;
    set_active_socket(0);
    highlighted_process_ = -1;
    mmu_.process_index = 0;
    last_processes_.clear();
    focus_component(ComponentId::Motherboard);
}

void MotherboardScene::dismiss_launch_toast() {
    lifecycle_.has_pending_toast = false;
    lifecycle_.toast_timer = 0.0f;
}

void MotherboardScene::accept_launch_toast(const SystemSnapshot& snap) {
    if (!lifecycle_.has_pending_toast) return;
    const auto ev = lifecycle_.pending_toast;
    dismiss_launch_toast();
    start_process_lifecycle(ev.name, ev.pid, ev.rss_mb, true, ev.is_live_capture, snap);
}

void MotherboardScene::select_mmu_process(int proc_idx, const SystemSnapshot& snap) {
    if (!snap.ram.processes.empty()) {
        int idx = std::clamp(proc_idx, 0, static_cast<int>(snap.ram.processes.size()) - 1);
        const auto& p = snap.ram.processes[static_cast<size_t>(idx)];
        mmu_.process_index = idx;
        mmu_.process_name = p.name;
        mmu_.pid = p.pid;
        mmu_.ram_block_idx = std::max(0, p.block_start);
        uint64_t seed = static_cast<uint64_t>(p.pid) * 2654435761ULL + static_cast<uint64_t>(idx + 1) * 0x13579ULL;
        mmu_.cr3_phys = 0x0000000100000000ULL | ((seed & 0xFFFFFULL) << 12);
        mmu_.virtual_addr = 0x00007FF600000000ULL | ((seed & 0x7FFFFFFFULL) << 4) | 0x8B0ULL;
        uint64_t blk_mb = (p.block_start >= 0 && static_cast<size_t>(p.block_start) < snap.ram.blocks.size())
            ? snap.ram.blocks[static_cast<size_t>(p.block_start)].phys_offset_mb
            : static_cast<uint64_t>(idx + 1) * 512ULL;
        mmu_.phys_frame = (blk_mb * 256ULL) + ((seed >> 8) & 0xFFULL);
    }
    decode_mmu_address(mmu_);
}

void MotherboardScene::trigger_mmu_scenario(MmuScenario sc, const SystemSnapshot& snap) {
    mmu_.scenario = sc;
    mmu_.anim_progress = 0.0f;
    if (sc == MmuScenario::TlbHit) mmu_.tlb_hits++;
    else if (sc == MmuScenario::TlbMiss) mmu_.tlb_misses++;
    else if (sc == MmuScenario::PageFault) { mmu_.tlb_misses++; mmu_.page_faults++; }
    mmu_.virtual_addr = (mmu_.virtual_addr + 0x0000000000203000ULL) & 0x00007FFFFFFFFFFFULL;
    if (mmu_.process_index >= 0 && static_cast<size_t>(mmu_.process_index) < snap.ram.processes.size()) {
        mmu_.phys_frame += 17ULL;
    }
    decode_mmu_address(mmu_);
}

void MotherboardScene::focus_mmu_internals(const SystemSnapshot& snap) {
    selected_ = ComponentId::MmuInternals;
    selected_logic_item_ = -1;
    mmu_.selected_node = -1;
    desired_target_ = {-1.6f, 0.46f, -1.6f};
    desired_distance_ = 3.55f;
    desired_yaw_ = 0.0f;
    desired_pitch_ = 1.22f;
    int pick = (highlighted_process_ >= 0) ? highlighted_process_ : mmu_.process_index;
    select_mmu_process(pick, snap);
}

MotherboardScene::~MotherboardScene() {
    if (has_custom_font_) {
        UnloadFont(label_font_);
    }
    if (has_print_font_) UnloadFont(print_font_);
    if (board_mesh_.vertexCount > 0) UnloadMesh(board_mesh_);
    if (board_texture_.id != 0) UnloadTexture(board_texture_);
}

void MotherboardScene::init_resources() {
    const char* candidates[] = {
        "/mnt/c/Windows/Fonts/seguisb.ttf",
        "C:/Windows/Fonts/seguisb.ttf",
        "/usr/share/fonts/truetype/ubuntu/Ubuntu-M.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    };
    // Latin plus Turkish letters; the default set is ASCII only
    int glyph_count = 0;
    int* glyphs = LoadCodepoints(" !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`"
                                 "abcdefghijklmnopqrstuvwxyz{|}~°ÇĞİÖŞÜçğıöşü", &glyph_count);
    for (const char* path : candidates) {
        if (FileExists(path)) {
            label_font_ = LoadFontEx(path, 15, glyphs, glyph_count); // Drawn at this size, so text stays sharp
            SetTextureFilter(label_font_.texture, TEXTURE_FILTER_BILINEAR);
            has_custom_font_ = true;
            print_font_ = LoadFontEx(path, 48, glyphs, glyph_count); // Print on parts is seen from any distance
            GenTextureMipmaps(&print_font_.texture);
            SetTextureFilter(print_font_.texture, TEXTURE_FILTER_TRILINEAR);
            has_print_font_ = true;
            break;
        }
    }
    UnloadCodepoints(glyphs);

    studio_.init();
    resources_ready_ = true;
}

const DriveSpot* MotherboardScene::drive_spot(int drive) const {
    for (const DriveSpot& s : drive_spots_) {
        if (s.drive == drive) return &s;
    }
    return nullptr;
}

Vector3 MotherboardScene::ssd_position(int drive) const {
    const DriveSpot* s = drive_spot(drive);
    return s ? s->pos : Vector3{0.8f, 0.10f, 6.05f};
}

DimmPlace MotherboardScene::dimm_place(int slot_idx) const {
    return slot_idx >= 0 && static_cast<size_t>(slot_idx) < dimm_places_.size() ? dimm_places_[static_cast<size_t>(slot_idx)] : DimmPlace{};
}

float MotherboardScene::last_dimm_x(int socket) const {
    float x = DimmPlace{}.x;
    for (const DimmPlace& p : dimm_places_) {
        if (p.socket == socket) x = std::max(x, p.x);
    }
    return x;
}

int MotherboardScene::socket_of_core(int core) const {
    return core >= 0 && static_cast<size_t>(core) < core_sockets_.size() ? core_sockets_[static_cast<size_t>(core)] : 0;
}

bool MotherboardScene::in_socket_area(ComponentId id) {
    switch (id) {
        case ComponentId::Cpu:
        case ComponentId::CpuCore:
        case ComponentId::CpuL3Cache:
        case ComponentId::CpuImc:
        case ComponentId::CpuPcieRoot:
        case ComponentId::AluInternals:
        case ComponentId::RegisterInternals:
        case ComponentId::MmuInternals:
        case ComponentId::FullAdderGates:
        case ComponentId::FlipFlopGates:
        case ComponentId::MemoryPath:
        case ComponentId::Ram:
        case ComponentId::RamChip:
        case ComponentId::RamBank:
        case ComponentId::RamCell:
        case ComponentId::BusDdr:
        case ComponentId::VrmHeatsink:
        case ComponentId::VrmChokes:
        case ComponentId::VrmCapacitors:
        case ComponentId::PowerEps8: return true;
        default: return false;
    }
}

Vector3 MotherboardScene::shown_card_offset() const {
    return plan_.card_offset(std::max(0, plan_.slot_of(shown_gpu_))); // An integrated GPU opens above the first slot
}

Vector3 MotherboardScene::view_offset() const {
    if (in_socket_area(selected_)) return plan_.socket_offset(active_socket_);
    if (selected_ == ComponentId::Gpu || selected_ == ComponentId::GpuSm) return shown_card_offset();
    return {};
}

void MotherboardScene::set_active_socket(int socket) {
    socket = std::clamp(socket, 0, plan_.sockets - 1);
    if (socket == active_socket_) return;
    active_socket_ = socket;
    if (selected_cpu_core_ >= 0 && socket_of_core(selected_cpu_core_) != socket) selected_cpu_core_ = -1;
    if (selected_ram_slot_ >= 0 && dimm_place(selected_ram_slot_).socket != socket) selected_ram_slot_ = -1;
}

void MotherboardScene::focus_socket(int socket) {
    set_active_socket(socket);
    focus_component(ComponentId::Cpu);
}

bool MotherboardScene::part_present(ComponentId id, const SystemSnapshot& snap) const {
    const bool laptop = snap.form == BoardForm::Laptop;
    switch (id) {
        case ComponentId::Gpu:
        case ComponentId::BusPcieGpu:  return !plan_.cards.empty();
        case ComponentId::BusPcieNvme:
            for (const DriveSpot& s : drive_spots_) {
                if (s.m2) return true;
            }
            return false;
        case ComponentId::PowerAtx24:
        case ComponentId::PowerEps8:
        case ComponentId::SataPort:
        case ComponentId::PcieSlot:
        case ComponentId::AudioCapacitor:
        case ComponentId::PostDebugLed: return !laptop;
        case ComponentId::Battery:
        case ComponentId::CoolingFan:
        case ComponentId::WlanCard:
        case ComponentId::EmbeddedController: return laptop;
        default: return true;
    }
}

int MotherboardScene::active_ram_slot(const RamState& ram) const { return ram_slot_in(ram, active_socket_); }

int MotherboardScene::ram_slot_in(const RamState& ram, int socket) const {
    auto usable = [&](int s) { return ram.slots[static_cast<size_t>(s)].populated && dimm_place(s).socket == socket; };
    const int count = static_cast<int>(ram.slots.size());
    if (selected_ram_slot_ >= 0 && selected_ram_slot_ < count && usable(selected_ram_slot_)) return selected_ram_slot_;
    for (int s = count - 1; s >= 0; --s) {
        if (usable(s)) return s;
    }
    for (int s = 0; s < count; ++s) { // This processor has no memory of its own
        if (dimm_place(s).socket == socket) return s;
    }
    return 0;
}

void MotherboardScene::focus_ram_slot(int slot_idx, const SystemSnapshot& snap) {
    selected_ = ComponentId::Ram;
    if (const int socket = dimm_place(slot_idx).socket; socket >= 0) set_active_socket(socket);
    selected_ram_slot_ = slot_idx;
    int active = active_ram_slot(snap.ram);
    desired_target_ = {dimm_slot_x(active), 0.78f, -1.6f};
    desired_distance_ = 6.3f;
    desired_yaw_ = 1.5708f; // +90 deg side-on
    desired_pitch_ = 0.14f;
}

void MotherboardScene::focus_cpu_core(int core_idx) {
    selected_ = ComponentId::CpuCore;
    set_active_socket(socket_of_core(std::max(0, core_idx)));
    selected_cpu_core_ = std::max(0, core_idx);
    selected_core_unit_ = CoreSubUnit::None;
    desired_target_ = {-1.6f, 0.46f, -1.6f};
    desired_distance_ = 3.55f;
    desired_yaw_ = 0.0f;
    desired_pitch_ = 1.16f;
}

void MotherboardScene::focus_alu_internals() {
    selected_ = ComponentId::AluInternals;
    selected_logic_item_ = -1;
    desired_target_ = {-1.6f, 0.46f, -1.6f};
    desired_distance_ = 3.45f;
    desired_yaw_ = 0.0f;
    desired_pitch_ = 1.22f;
    evaluate_digital_logic();
}

void MotherboardScene::focus_register_internals() {
    selected_ = ComponentId::RegisterInternals;
    selected_logic_item_ = -1;
    desired_target_ = {-1.6f, 0.46f, -1.6f};
    desired_distance_ = 3.45f;
    desired_yaw_ = 0.0f;
    desired_pitch_ = 1.22f;
    evaluate_digital_logic();
}

void MotherboardScene::focus_full_adder(int bit_idx) {
    selected_ = ComponentId::FullAdderGates;
    selected_logic_item_ = -1;
    logic_.inspected_bit = std::clamp(bit_idx, 0, 3);
    desired_target_ = {-1.6f, 0.46f, -1.6f};
    desired_distance_ = 3.25f;
    desired_yaw_ = 0.0f;
    desired_pitch_ = 1.26f;
    evaluate_digital_logic();
}

void MotherboardScene::focus_flip_flop(int reg_idx, int bit_idx) {
    selected_ = ComponentId::FlipFlopGates;
    selected_logic_item_ = -1;
    logic_.inspected_reg = std::clamp(reg_idx, 0, 3);
    logic_.inspected_bit = std::clamp(bit_idx, 0, 7);
    logic_.ff_q = ((logic_.regs[logic_.inspected_reg] >> logic_.inspected_bit) & 1u) != 0;
    logic_.ff_d = logic_.ff_q;
    desired_target_ = {-1.6f, 0.46f, -1.6f};
    desired_distance_ = 3.35f;
    desired_yaw_ = 0.0f;
    desired_pitch_ = 1.26f;
}

void MotherboardScene::evaluate_digital_logic() {
    uint8_t a = logic_.input_a & 0x0Fu;
    uint8_t b = logic_.input_b & 0x0Fu;
    uint8_t b_eff = (logic_.op == AluOp::Sub) ? static_cast<uint8_t>((~b) & 0x0Fu) : b;

    uint8_t sums = 0;
    uint8_t carries = 0;
    uint8_t c_msb_in = 0;
    for (int k = 0; k < 4; ++k) {
        logic_.fa_carries = carries; // carry_in() reads the carry of the bit before from here
        const uint8_t c_prev = logic_.carry_in(k) ? 1u : 0u;
        if (k == 3) c_msb_in = c_prev;
        uint8_t ak = (a >> k) & 1u;
        uint8_t bk = (b_eff >> k) & 1u;
        uint8_t s = ak ^ bk ^ c_prev;
        uint8_t cout = (ak & bk) | (c_prev & (ak ^ bk));
        sums |= static_cast<uint8_t>(s << k);
        carries |= static_cast<uint8_t>(cout << k);
    }
    logic_.fa_sums = sums;
    logic_.fa_carries = carries;

    uint8_t out = 0;
    bool carry_out = (carries >> 3) & 1u;
    switch (logic_.op) {
        case AluOp::Add:
        case AluOp::Sub:
            out = sums;
            logic_.flag_carry = carry_out;
            logic_.flag_overflow = (carry_out != (c_msb_in != 0));
            break;
        case AluOp::And:
            out = a & b;
            logic_.flag_carry = false;
            logic_.flag_overflow = false;
            break;
        case AluOp::Or:
            out = a | b;
            logic_.flag_carry = false;
            logic_.flag_overflow = false;
            break;
        case AluOp::Xor:
            out = a ^ b;
            logic_.flag_carry = false;
            logic_.flag_overflow = false;
            break;
        case AluOp::Shl:
            logic_.flag_carry = ((a >> 3) & 1u) != 0;
            out = static_cast<uint8_t>((a << 1) & 0x0Fu);
            logic_.flag_overflow = false;
            break;
    }

    logic_.result = out & 0x0Fu;
    logic_.flag_zero = (logic_.result == 0);
    logic_.flag_sign = ((logic_.result >> 3) & 1u) != 0;
}

void MotherboardScene::step_logic_clock() {
    ++logic_.cycle_count;
    logic_.clk_high = true;
    // Latch D -> Q on rising clock edge
    logic_.ff_q = logic_.ff_d;
    if (logic_.ff_q) {
        logic_.regs[logic_.inspected_reg] |= static_cast<uint8_t>(1u << logic_.inspected_bit);
    } else {
        logic_.regs[logic_.inspected_reg] &= static_cast<uint8_t>(~(1u << logic_.inspected_bit));
    }

    if (!logic_.manual_mode) {
        logic_.release_carry_in(); // The live clock shows the real chain
        // Advance realistic micro-ops driven by live core activity
        logic_.input_a = static_cast<uint8_t>((logic_.cycle_count * 3 + 5) & 0x0Fu);
        logic_.input_b = static_cast<uint8_t>((logic_.cycle_count * 5 + 2) & 0x0Fu);
        logic_.op = static_cast<AluOp>(logic_.cycle_count % 6);
        logic_.regs[2] = static_cast<uint8_t>(logic_.regs[2] + 4); // RIP increments
        logic_.regs[0] = static_cast<uint8_t>((logic_.regs[0] ^ (logic_.result * 17)) + 1); // RAX
        logic_.regs[1] = static_cast<uint8_t>((logic_.input_a << 4) | logic_.input_b);       // RBX
        logic_.regs[3] = static_cast<uint8_t>(0xF0u - ((logic_.cycle_count & 3u) * 4u));     // RSP
        logic_.ff_d = ((logic_.cycle_count & 1u) == 0);
    } else {
        // In manual mode, store ALU result into low nibble of RAX and advance RIP
        logic_.regs[0] = static_cast<uint8_t>((logic_.regs[0] & 0xF0u) | (logic_.result & 0x0Fu));
        logic_.regs[2] = static_cast<uint8_t>(logic_.regs[2] + 4);
    }
    evaluate_digital_logic();
}

void MotherboardScene::focus_ssd(int ssd_idx) {
    selected_ = ComponentId::Ssd;
    selected_ssd_index_ = std::max(0, ssd_idx);
    Vector3 pos = ssd_position(selected_ssd_index_);
    desired_target_ = {pos.x, pos.y + 0.1f, pos.z};
    desired_distance_ = 5.6f;
    desired_yaw_ = 0.35f;
    desired_pitch_ = 0.85f;
}

void MotherboardScene::focus_component(ComponentId id) {
    selected_ = id;
    switch (id) {
        case ComponentId::Cpu:
            desired_target_ = {-1.6f, 0.45f, -1.6f};
            desired_distance_ = 4.8f;
            desired_yaw_ = 0.35f;
            desired_pitch_ = 0.96f;
            break;
        case ComponentId::Ram:
            desired_target_ = {2.45f, 0.78f, -1.6f};
            if (last_dimm_x(active_socket_) > 3.24f) desired_target_.x = last_dimm_x(active_socket_) - 0.78f; // More than four
            desired_distance_ = 6.3f;
            desired_yaw_ = 1.5708f; // +90 deg side-on
            desired_pitch_ = 0.14f;
            break;
        case ComponentId::Gpu:
            selected_gpu_block_ = GpuBlock::None;
            desired_target_ = {-1.2f, 1.24f, 2.26f}; // The die, lifted out of the shroud
            desired_distance_ = 6.9f;
            desired_yaw_ = 0.0f;
            desired_pitch_ = 1.12f;
            break;
        case ComponentId::Ssd: {
            Vector3 pos = ssd_position(std::max(0, selected_ssd_index_));
            desired_target_ = {pos.x, pos.y + 0.1f, pos.z};
            desired_distance_ = 4.6f;
            desired_yaw_ = 0.35f;
            desired_pitch_ = 0.85f;
            break;
        }
        case ComponentId::Chipset:
            desired_target_ = {3.3f, 0.45f, 2.4f};
            desired_distance_ = 5.0f;
            desired_yaw_ = 0.60f;
            desired_pitch_ = 0.75f;
            break;
        case ComponentId::VrmHeatsink:
            desired_target_ = {-4.18f, 0.42f, -1.60f};
            desired_distance_ = 4.2f;
            desired_yaw_ = 0.65f;
            desired_pitch_ = 0.72f;
            break;
        case ComponentId::VrmChokes:
            desired_target_ = {-3.66f, 0.30f, -1.60f};
            desired_distance_ = 4.0f;
            desired_yaw_ = 0.55f;
            desired_pitch_ = 0.80f;
            break;
        case ComponentId::VrmCapacitors:
            desired_target_ = {-3.24f, 0.27f, -1.60f};
            desired_distance_ = 3.8f;
            desired_yaw_ = 0.55f;
            desired_pitch_ = 0.84f;
            break;
        case ComponentId::CmosBattery:
            desired_target_ = {1.25f, 0.22f, 2.75f};
            desired_distance_ = 3.4f;
            desired_yaw_ = 0.45f;
            desired_pitch_ = 0.92f;
            break;
        case ComponentId::PowerAtx24:
            desired_target_ = {5.45f, 0.32f, -1.2f};
            desired_distance_ = 4.4f;
            desired_yaw_ = 1.15f;
            desired_pitch_ = 0.62f;
            break;
        case ComponentId::PowerEps8:
            desired_target_ = {-3.95f, 0.32f, -4.08f};
            desired_distance_ = 3.8f;
            desired_yaw_ = 0.35f;
            desired_pitch_ = 0.78f;
            break;
        case ComponentId::Battery:
            desired_target_ = {plan_.battery_x(), 0.2f, plan_.battery_z()};
            desired_distance_ = 9.0f;
            desired_yaw_ = 0.25f;
            desired_pitch_ = 0.80f;
            break;
        case ComponentId::CoolingFan:
        case ComponentId::WlanCard:
        case ComponentId::EmbeddedController:
            for (const PickBox& p : pick_boxes_) {
                if (p.id != id) continue;
                desired_target_ = Vector3Scale(Vector3Add(p.box.min, p.box.max), 0.5f);
                desired_distance_ = p.distance;
                desired_yaw_ = p.yaw;
                desired_pitch_ = p.pitch;
                break;
            }
            break;
        case ComponentId::RearIo:
            desired_target_ = plan_.laptop ? Vector3{-6.0f, 0.3f, -0.7f} : Vector3{-4.85f, 0.48f, -1.6f};
            desired_distance_ = 5.2f;
            desired_yaw_ = -0.85f;
            desired_pitch_ = 0.55f;
            break;
        case ComponentId::MemoryPath:
            focus_memory_path();
            break;
        case ComponentId::RamChip:
        case ComponentId::RamBank:
        case ComponentId::RamCell:
        case ComponentId::SsdController:
        case ComponentId::SsdNand:
        case ComponentId::SsdBlock:
        case ComponentId::SsdCell:
            focus_inside(id);
            break;
        case ComponentId::ChipCapacitor:
        case ComponentId::ChipResistor:
        case ComponentId::SmallChip:
        case ComponentId::PowerCoil:
        case ComponentId::CanCapacitor:
        case ComponentId::FanHeader:
        case ComponentId::PinHeader: { // The example nearest to a place that nothing hides
            const Vector3 open_place{4.3f, 0.12f, -2.8f};
            int best = -1;
            float best_way = 1e9f;
            for (size_t i = 0; i < small_parts_.size(); ++i) {
                const float way = Vector3Distance(small_parts_[i].center, open_place);
                if (small_parts_[i].id == id && way < best_way) best = static_cast<int>(i), best_way = way;
            }
            if (best < 0) focus_component(ComponentId::Motherboard); // A laptop has no plugs for fans
            else look_at_small_part(best);
            break;
        }
        case ComponentId::Motherboard:
        default:
            selected_ = ComponentId::Motherboard;
            desired_target_ = {0.4f, 0.25f, 0.2f};
            desired_distance_ = kOverviewDistance;
            if (plan_.laptop) { // The whole case, and the USB drives in front of it
                const bool outside = std::any_of(drive_spots_.begin(), drive_spots_.end(), [&](const DriveSpot& d) { return !d.m2 && d.pos.z > plan_.battery_z() + 1.0f; });
                desired_target_.z = outside ? 2.1f : 1.5f;
                desired_distance_ *= outside ? 1.44f : 1.33f;
            } else if (std::any_of(drive_spots_.begin(), drive_spots_.end(), [](const DriveSpot& d) { return !d.m2; })) {
                desired_target_.z += 1.1f; // Room for the drives in front of the board
                desired_distance_ *= 1.16f;
            }
            desired_target_.z += plan_.front() * 0.62f - plan_.back() * 0.38f; // The near end takes more of the picture than the far end
            if (const float extra = plan_.front() + plan_.back(); extra > 0.0f) desired_distance_ *= 1.2f + 0.06f * extra;
            desired_yaw_ = plan_.laptop ? 0.40f : 0.52f;
            desired_pitch_ = 0.68f;
            break;
    }
}

void MotherboardScene::look_at_small_part(int index) {
    const SmallPart& p = small_parts_[static_cast<size_t>(index)];
    selected_ = p.id;
    selected_instance_ = index;
    desired_target_ = p.center;
    desired_distance_ = 2.2f + std::max(p.size.x, p.size.z) * 1.6f;
    desired_yaw_ = 0.52f;
    desired_pitch_ = 0.85f;
}

void MotherboardScene::update(float dt, const SystemSnapshot& snap, bool ui_wants_mouse, bool ui_wants_keyboard) {
    dt = std::min(dt, 0.1f); // After a hitch the animation goes on instead of skipping ahead
    const float flow_dt = dt * time_scale_;
    anim_time_ += flow_dt;
    remap_process_indices(snap.ram);
    const BoardPlan plan_before = plan_;
    plan_ = build_board_plan(snap);
    cpu_layouts_.clear();
    for (int s = 0; s < plan_.sockets; ++s) cpu_layouts_.push_back(build_cpu_layout(snap.cpu, s));
    core_sockets_.clear(); // Processors that are not drawn are shown at the last one
    for (const CpuCoreMetrics& c : snap.cpu.cores) core_sockets_.push_back(std::min(c.socket, plan_.sockets - 1));
    dimm_places_ = build_dimm_places(snap.ram, plan_.sockets, plan_.laptop);
    if (active_socket_ >= plan_.sockets) set_active_socket(0);
    const size_t drives_before = drive_spots_.size();
    drive_spots_ = build_drive_spots(snap.ssd, plan_);
    if (plan_ != plan_before) { // The battery takes the room that the drives leave
        std::erase_if(pick_boxes_, [](const PickBox& p) { return p.id == ComponentId::Battery; });
        pick_boxes_.push_back({ComponentId::Battery, 0, make_box({plan_.battery_x(), 0.15f, plan_.battery_z()}, {plan_.battery_width(), 0.40f, 1.90f}), 9.0f, 0.25f, 0.80f});
    }
    const bool board_changed = drive_spots_.size() != drives_before || plan_.laptop != plan_before.laptop || plan_.front() != plan_before.front() || plan_.back() != plan_before.back();
    if (board_changed && selected_ == ComponentId::Motherboard) focus_component(ComponentId::Motherboard);
    system_drive_ = system_drive_index(snap.ssd);
    stick_aside_.resize(std::max<size_t>(1, snap.ram.slots.size()), 0.0f);
    update_camera(dt, ui_wants_mouse, ui_wants_keyboard);
    update_picking(snap, ui_wants_mouse);

    // --- Live .exe Launch Detection & Lifecycle State Machine ---
    if (!snap.recent_launches.empty()) {
        const auto& latest = snap.recent_launches.back();
        if (latest.seq_id > last_seen_launch_seq_) {
            last_seen_launch_seq_ = latest.seq_id;
            if (lifecycle_.auto_capture) {
                lifecycle_.has_pending_toast = true;
                lifecycle_.pending_toast = latest;
                lifecycle_.toast_timer = 10.0f;

                // Only auto-start the 3D motherboard trace passively if user is on Overview
                // and not already stepping manually; never hijack a zoomed-in inspection,
                // and never replace an exe the user has chosen!
                bool safe_passive_start = !exe_pinned_ && (selected_ == ComponentId::Motherboard) &&
                                          (!lifecycle_.active || (lifecycle_.auto_started && !lifecycle_.playing));
                if (safe_passive_start) {
                    start_process_lifecycle(latest.name, latest.pid, latest.rss_mb,
                                            false, latest.is_live_capture, snap);
                    lifecycle_.auto_started = true;
                }
            }
        }
    }

    if (lifecycle_.has_pending_toast) {
        lifecycle_.toast_timer -= dt;
        if (lifecycle_.toast_timer <= 0.0f) {
            dismiss_launch_toast();
        }
    }

    if (lifecycle_.active) {
        update_journey_drive(dt, flow_dt, snap);
        lifecycle_.resolved_proc_index = resolve_process_index(snap.ram, lifecycle_.pid, lifecycle_.process_name);
        if (lifecycle_.resolved_proc_index >= 0 &&
            static_cast<size_t>(lifecycle_.resolved_proc_index) < snap.ram.processes.size()) {
            highlighted_process_ = lifecycle_.resolved_proc_index;
            lifecycle_.rss_mb = snap.ram.processes[static_cast<size_t>(lifecycle_.resolved_proc_index)].rss_mb;
        }

        if (!ui_wants_keyboard && !replaying_) {
            if (IsKeyPressed(KEY_SPACE)) {
                lifecycle_.playing = !lifecycle_.playing;
            } else if (IsKeyPressed(KEY_RIGHT)) {
                step_lifecycle(+1, snap);
            } else if (IsKeyPressed(KEY_LEFT)) {
                step_lifecycle(-1, snap);
            }
        }

        if (lifecycle_.playing) lifecycle_.looping = false;
        if (lifecycle_.looping && lifecycle_.stage != LifecycleStage::Running) {
            const auto [from, to] = stage_loop_range(lifecycle_.stage);
            lifecycle_.stage_elapsed += flow_dt;
            if (stage_progress() >= to) {
                lifecycle_.stage_elapsed = from * lifecycle_.stage_duration;
                payload_.jumped = true;
            }
        }
        if (lifecycle_.playing) {
            lifecycle_.stage_elapsed += flow_dt;
            if (lifecycle_.stage_elapsed >= lifecycle_.stage_duration) {
                int next = lifecycle_.stage_index + 1;
                if (next < lifecycle_.stage_count) {
                    set_lifecycle_stage_index(next, snap);
                } else {
                    lifecycle_.stage_elapsed = lifecycle_.stage_duration;
                    lifecycle_.playing = false;
                }
            }
        }
        update_payload(dt, snap);
        update_lifecycle_camera(snap);
    }

    update_comparison(dt, flow_dt, snap);

    bool in_logic_level = (selected_ == ComponentId::AluInternals ||
                           selected_ == ComponentId::RegisterInternals ||
                           selected_ == ComponentId::MmuInternals ||
                           selected_ == ComponentId::FullAdderGates ||
                           selected_ == ComponentId::FlipFlopGates);

    const bool igpu_view = snap.gpu.integrated() && (selected_ == ComponentId::Gpu || selected_ == ComponentId::GpuSm);
    if ((payload_in_cpu() && !in_socket_area(selected_)) || igpu_view) set_active_socket(kJourneySocket);
    const bool dma_xray_cpu = payload_in_cpu() && active_socket_ == kJourneySocket;
    bool in_cpu_die = (selected_ == ComponentId::Cpu || selected_ == ComponentId::CpuL3Cache ||
                       selected_ == ComponentId::CpuImc || selected_ == ComponentId::CpuPcieRoot);
    update_board_motion(dt, flow_dt, snap);
    rebuild_board(snap);
    int cpu_view = kViewLid;
    switch (selected_) {
        case ComponentId::CpuCore:           cpu_view = kViewCore; break;
        case ComponentId::AluInternals:      cpu_view = kViewAlu; break;
        case ComponentId::RegisterInternals: cpu_view = kViewRegister; break;
        case ComponentId::MmuInternals:      cpu_view = kViewMmu; break;
        case ComponentId::FullAdderGates:    cpu_view = kViewAdder; break;
        case ComponentId::FlipFlopGates:     cpu_view = kViewFlipFlop; break;
        case ComponentId::MemoryPath:        cpu_view = kViewMemoryPath; break;
        default:                             cpu_view = in_cpu_die || dma_xray_cpu || igpu_view ? kViewDie : kViewLid; break;
    }
    // Every other processor closes while the shown one opens
    cpu_covers_.resize(static_cast<size_t>(plan_.sockets));
    for (int s = 0; s < plan_.sockets; ++s) {
        CpuCover& c = cpu_covers_[static_cast<size_t>(s)];
        const int wanted = s == active_socket_ ? cpu_view : kViewLid;
        c.view.update(dt, wanted);
        const bool deep = c.view.shown() > kViewDie && wanted > kViewDie;
        c.plate = std::clamp(c.plate + (deep ? dt / kStepIn : -dt / kStepAside), 0.0f, 1.0f);
    }
    const ViewSwitch& shown_cpu = cpu_covers_[static_cast<size_t>(active_socket_)].view;
    cpu_open_  = shown_cpu.of(kViewDie);
    core_open_ = shown_cpu.of(kViewCore);
    alu_open_  = shown_cpu.of(kViewAlu);
    reg_open_  = shown_cpu.of(kViewRegister);
    mmu_open_  = shown_cpu.of(kViewMmu);
    fa_open_   = shown_cpu.of(kViewAdder);
    ff_open_   = shown_cpu.of(kViewFlipFlop);
    memory_path_open_ = shown_cpu.of(kViewMemoryPath);
    const bool gpu_view = selected_ == ComponentId::Gpu || selected_ == ComponentId::GpuSm;
    pipes_.update(dt, cpu_view != kViewLid || gpu_view || in_socket_area(selected_) ? 1 : 0);
    memory_path_end_x_ = memory_path_end_x(snap.ram);
    memory_path_.has_l3 = mem_latency(snap.cpu).has_l3;
    if (selected_ == ComponentId::MemoryPath) memory_path_.update(flow_dt);
    update_gpu(dt, flow_dt, snap);
    update_inside(dt, flow_dt, snap);
    update_opening(dt, snap);

    // Animate MMU/TLB address translation wave when inside MmuInternals
    if (selected_ == ComponentId::MmuInternals) {
        mmu_.anim_progress += dt * 0.38f;
        if (mmu_.anim_progress >= 1.0f) {
            mmu_.anim_progress = 0.0f;
            if (!mmu_.manual_mode) {
                static int mmu_cycle = 0;
                ++mmu_cycle;
                MmuScenario next_sc = MmuScenario::TlbHit;
                if (mmu_cycle % 4 == 0 && snap.ram.page_faults_per_sec > 500) {
                    next_sc = MmuScenario::PageFault;
                } else if (mmu_cycle % 2 == 0) {
                    next_sc = MmuScenario::TlbMiss;
                }
                trigger_mmu_scenario(next_sc, snap);
            }
        }
    }

    // Drive digital logic clock from selected core's real live utilization when in Auto mode
    if (in_logic_level) {
        if (!logic_.manual_mode) {
            int cidx = (selected_cpu_core_ >= 0 && static_cast<size_t>(selected_cpu_core_) < snap.cpu.cores.size())
                ? selected_cpu_core_ : 0;
            float load = snap.cpu.cores.empty() ? 0.3f : std::clamp(snap.cpu.cores[cidx].usage_pct / 100.0f, 0.1f, 1.0f);
            float period = 2.40f - load * 0.80f; // Calm, readable 1.6s..2.4s visual clock rhythm
            logic_clk_accum_ += dt;
            logic_.clk_high = (logic_clk_accum_ < period * 0.45f);
            if (logic_clk_accum_ >= period) {
                logic_clk_accum_ = 0.0f;
                step_logic_clock();
            }
        } else {
            logic_clk_accum_ += dt;
            if (logic_clk_accum_ > 0.28f) logic_.clk_high = false;
        }
    }

    // Dynamic mouse cursor feedback when interacting with the 3D canvas
    if (!ui_wants_mouse) {
        if (is_panning_) {
            SetMouseCursor(MOUSE_CURSOR_RESIZE_ALL);
        } else if (is_orbiting_) {
            SetMouseCursor(MOUSE_CURSOR_CROSSHAIR);
        } else if (hovered_ != ComponentId::None || hovered_ram_block_ >= 0 ||
                   hovered_cpu_core_ >= 0 || hovered_gpu_block_ != GpuBlock::None ||
                   hovered_core_unit_ != CoreSubUnit::None || hovered_logic_item_ >= 0 || hovered_inside_ != InsidePart::None) {
            SetMouseCursor(MOUSE_CURSOR_POINTING_HAND);
        } else {
            SetMouseCursor(MOUSE_CURSOR_DEFAULT);
        }
    }
}

void MotherboardScene::update_camera(float dt, bool ui_wants_mouse, bool ui_wants_keyboard) {
    if (!ui_wants_keyboard) {
        if (IsKeyPressed(KEY_ESCAPE)) {
            if (selected_ == ComponentId::FullAdderGates)         focus_alu_internals();
            else if (selected_ == ComponentId::FlipFlopGates)     focus_register_internals();
            else if (selected_ == ComponentId::AluInternals ||
                     selected_ == ComponentId::RegisterInternals ||
                     selected_ == ComponentId::MmuInternals)      focus_cpu_core(std::max(0, selected_cpu_core_));
            else if (selected_ == ComponentId::CpuCore ||
                     selected_ == ComponentId::CpuL3Cache ||
                     selected_ == ComponentId::CpuImc ||
                     selected_ == ComponentId::MemoryPath ||
                     selected_ == ComponentId::CpuPcieRoot)       focus_component(ComponentId::Cpu);
            else if (selected_ == ComponentId::GpuSm)             focus_component(ComponentId::Gpu);
            else if (is_inside_view(selected_))                   focus_component(inside_parent(selected_));
            else if (selected_ != ComponentId::Motherboard)       focus_component(ComponentId::Motherboard);
            else if (lifecycle_.active)                           stop_process_lifecycle();
        }
        if (IsKeyPressed(KEY_ZERO))  focus_component(ComponentId::Motherboard);
        if (IsKeyPressed(KEY_ONE))   focus_component(ComponentId::Cpu);
        if (IsKeyPressed(KEY_TWO))   focus_component(ComponentId::Ram);
        if (IsKeyPressed(KEY_THREE)) focus_component(ComponentId::Gpu);
        if (IsKeyPressed(KEY_FOUR))  focus_component(ComponentId::Ssd);
        if (IsKeyPressed(KEY_FIVE))  focus_component(ComponentId::Chipset);
    }

    is_panning_ = false;
    is_orbiting_ = false;
    const Vector3 part_offset = view_offset();
    auto limit_pan = [&] {
        desired_target_.x = std::clamp(desired_target_.x, -6.5f, 6.5f);
        desired_target_.z = std::clamp(desired_target_.z, -5.5f - plan_.back() - part_offset.z, 5.5f + plan_.front() - part_offset.z);
    };

    if (!ui_wants_mouse) {
        // Middle-mouse drag (scroll wheel press) OR Shift+Right-Drag: free pan across the motherboard
        bool pan_drag = IsMouseButtonDown(MOUSE_BUTTON_MIDDLE) ||
                        (IsMouseButtonDown(MOUSE_BUTTON_RIGHT) && (IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT)));
        if (pan_drag) {
            is_panning_ = true;
            lifecycle_.camera_follow = false; // User manually panned — release camera follow
            Vector2 delta = GetMouseDelta();
            float pan_scale = orbit_distance_ * 0.00145f;
            Vector3 right{std::cos(orbit_yaw_), 0.0f, -std::sin(orbit_yaw_)};
            Vector3 fwd{-std::sin(orbit_yaw_), 0.0f, -std::cos(orbit_yaw_)};
            desired_target_.x -= (right.x * delta.x - fwd.x * delta.y) * pan_scale;
            desired_target_.z -= (right.z * delta.x - fwd.z * delta.y) * pan_scale;
            limit_pan();
        } else if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) {
            is_orbiting_ = true;
            lifecycle_.camera_follow = false; // User manually orbited — release camera follow
            Vector2 delta = GetMouseDelta();
            desired_yaw_ -= delta.x * 0.006f;
            desired_pitch_ = std::clamp(desired_pitch_ + delta.y * 0.006f, 0.08f, 1.45f);
        }
        float wheel = GetMouseWheelMove();
        if (std::abs(wheel) > 0.001f) {
            desired_distance_ = std::clamp(desired_distance_ - wheel * 0.9f, 2.4f, 22.0f + 1.4f * (plan_.front() + plan_.back()));
        }
    }

    if (!ui_wants_keyboard) {
        float key_pan = orbit_distance_ * 0.65f * dt;
        Vector3 right{std::cos(orbit_yaw_), 0.0f, -std::sin(orbit_yaw_)};
        Vector3 fwd{-std::sin(orbit_yaw_), 0.0f, -std::cos(orbit_yaw_)};
        if (IsKeyDown(KEY_W)) { desired_target_.x += fwd.x * key_pan; desired_target_.z += fwd.z * key_pan; }
        if (IsKeyDown(KEY_S)) { desired_target_.x -= fwd.x * key_pan; desired_target_.z -= fwd.z * key_pan; }
        if (IsKeyDown(KEY_D)) { desired_target_.x += right.x * key_pan; desired_target_.z += right.z * key_pan; }
        if (IsKeyDown(KEY_A)) { desired_target_.x -= right.x * key_pan; desired_target_.z -= right.z * key_pan; }
        limit_pan();
    }

    if (view_area_.width > 0.0f) {
        const Vector2 want{view_area_.x + (view_area_.width - static_cast<float>(GetScreenWidth())) * 0.5f,
                           view_area_.y + (view_area_.height - static_cast<float>(GetScreenHeight())) * 0.5f};
        view_shift_ = view_shift_ready_ ? Vector2{glide_shift_[0].step(view_shift_.x, want.x, dt), glide_shift_[1].step(view_shift_.y, want.y, dt)} : want;
        view_shift_ready_ = true;
    }
    // Full turns made by hand do not count: take the short way around
    const float turns = std::round((orbit_yaw_ - desired_yaw_) / (2.0f * PI)) * 2.0f * PI;
    orbit_yaw_ -= turns;
    goal_.yaw -= turns;
    // While the camera follows a journey its goal moves gently as well, so a new shot starts without a jerk
    const float glide = lifecycle_.active && lifecycle_.camera_follow && lifecycle_.playing ? 1.0f - std::exp(-5.0f * dt) : 1.0f;
    goal_.target = Vector3Lerp(goal_.target, Vector3Add(desired_target_, part_offset), glide);
    goal_.distance = Lerp(goal_.distance, desired_distance_, glide);
    goal_.yaw = Lerp(goal_.yaw, desired_yaw_, glide);
    goal_.pitch = Lerp(goal_.pitch, desired_pitch_, glide);
    camera_.target = {glide_target_[0].step(camera_.target.x, goal_.target.x, dt),
                      glide_target_[1].step(camera_.target.y, goal_.target.y, dt),
                      glide_target_[2].step(camera_.target.z, goal_.target.z, dt)};
    orbit_distance_ = glide_distance_.step(orbit_distance_, goal_.distance, dt);
    orbit_yaw_ = glide_yaw_.step(orbit_yaw_, goal_.yaw, dt);
    orbit_pitch_ = glide_pitch_.step(orbit_pitch_, goal_.pitch, dt);

    // Never eased on its own: a position that trails behind the point it looks at makes the picture slide
    camera_.position = {
        camera_.target.x + orbit_distance_ * std::cos(orbit_pitch_) * std::sin(orbit_yaw_),
        camera_.target.y + orbit_distance_ * std::sin(orbit_pitch_),
        camera_.target.z + orbit_distance_ * std::cos(orbit_pitch_) * std::cos(orbit_yaw_)
    };
}

BoundingBox MotherboardScene::ram_block_box(size_t local_idx, float face_x) {
    const int cols = 16;
    const int row = static_cast<int>(local_idx) / cols;
    const int col = static_cast<int>(local_idx) % cols;
    const float bz = -3.32f + col * 0.228f;
    const float by = 0.40f + row * 0.098f;
    return make_box({face_x, by, bz}, {0.07f, 0.082f, 0.195f});
}

BoundingBox MotherboardScene::cpu_core_box(size_t thread) const {
    const CpuLayout& layout = cpu_layouts_[static_cast<size_t>(std::clamp(socket_of_core(static_cast<int>(thread)), 0, static_cast<int>(cpu_layouts_.size()) - 1))];
    if (thread >= layout.threads.size() || layout.threads[thread].w <= 0.0f) return make_box({-1.82f, 0.55f, -1.81f}, {0.2f, 0.4f, 0.2f});
    const CpuThreadBox& t = layout.threads[thread];
    return make_box({t.x, 0.55f, t.z}, {t.w, 0.50f, t.d * 1.3f});
}

float MotherboardScene::card_in_way(const Ray& ray) const {
    float nearest = 1e9f;
    for (int c = 0; c < static_cast<int>(plan_.cards.size()) && !plan_.laptop; ++c) {
        if (card_alpha(c) < 0.5f) continue;
        const RayCollision hit = GetRayCollisionBox(ray, make_box(Vector3Add({-1.2f, 0.65f, 2.4f}, plan_.card_offset(c)), {6.2f, 0.80f, 1.7f}));
        if (hit.hit) nearest = std::min(nearest, hit.distance);
    }
    return nearest;
}

void MotherboardScene::update_picking(const SystemSnapshot& snap, bool ui_wants_mouse) {
    hovered_ = ComponentId::None;
    hovered_instance_ = -1;
    hovered_socket_ = -1;
    hovered_card_ = -1;
    hovered_ram_block_ = -1;
    hovered_cpu_core_ = -1;
    hovered_gpu_block_ = GpuBlock::None;
    hovered_gpu_index_ = -1;
    hovered_core_unit_ = CoreSubUnit::None;
    hovered_logic_item_ = -1;
    hovered_inside_ = InsidePart::None;
    hovered_inside_index_ = -1;
    if (ui_wants_mouse) return;

    const Ray board_ray = GetScreenToWorldRay(Vector2Subtract(GetMousePosition(), view_shift_), camera_);
    // The opened processor is described at the place of the first one
    const Ray ray = moved_ray(board_ray, plan_.socket_offset(active_socket_));

    // Inside of a memory chip or an SSD: nothing behind the tray can be picked
    if (is_inside_view(selected_)) {
        pick_inside(ram_depth(selected_) > 0 ? ray : board_ray);
        return;
    }

    // 0. Level 4 picking: ALL blocks inside ALU (FA0..FA3 -> Level 5, plus LOGIC, SHL, MUX)
    if (selected_ == ComponentId::AluInternals && alu_open_ > 0.5f) {
        const Vector3 c = kCpuDieCenter;
        for (int k = 0; k < 4; ++k) {
            float fx = c.x - 0.80f + k * 0.30f;
            RayCollision hit = GetRayCollisionBox(ray, make_box({fx, c.y + 0.10f, c.z - 0.14f}, {0.24f, 0.22f, 0.34f}));
            if (hit.hit) {
                hovered_logic_item_ = k;
                hovered_ = ComponentId::AluInternals;
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    focus_full_adder(k);
                }
                return;
            }
        }
        struct AluBox { int id; BoundingBox box; };
        const AluBox extras[3] = {
            {4, make_box({c.x + 0.42f, c.y + 0.10f, c.z - 0.14f}, {0.36f, 0.22f, 0.36f})}, // LOGIC
            {5, make_box({c.x + 0.84f, c.y + 0.10f, c.z - 0.14f}, {0.36f, 0.22f, 0.36f})}, // SHL
            {6, make_box({c.x,         c.y + 0.10f, c.z + 0.34f}, {1.40f, 0.20f, 0.26f})}, // MUX
        };
        for (const auto& eb : extras) {
            if (GetRayCollisionBox(ray, eb.box).hit) {
                hovered_logic_item_ = eb.id;
                hovered_ = ComponentId::AluInternals;
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    selected_logic_item_ = (selected_logic_item_ == eb.id) ? -1 : eb.id;
                }
                return;
            }
        }
        return; // Stay inside ALU view; never fall through to outer motherboard CPU box!
    }

    // 0. Level 4 picking: 32 D-Flip-Flop bit cells inside Register File -> Level 5 FlipFlopGates
    if (selected_ == ComponentId::RegisterInternals && reg_open_ > 0.5f) {
        for (int r = 0; r < 4; ++r) {
            for (int b = 0; b < 8; ++b) {
                int bit = 7 - b; // MSB on left
                float bx = kCpuDieCenter.x - 0.72f + b * 0.21f;
                float bz = kCpuDieCenter.z - 0.62f + r * 0.42f;
                RayCollision hit = GetRayCollisionBox(ray, make_box({bx, kCpuDieCenter.y + 0.08f, bz}, {0.17f, 0.18f, 0.24f}));
                if (hit.hit) {
                    hovered_logic_item_ = r * 8 + bit;
                    hovered_ = ComponentId::RegisterInternals;
                    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                        focus_flip_flop(r, bit);
                    }
                    return;
                }
            }
        }
        return; // Stay inside Register File view
    }

    // 0. Level 5A picking: EVERY gate & pin inside FullAdderGates (0=A, 1=B, 2=Cin, 3=XOR1, 4=AND1, 5=XOR2, 6=AND2, 7=OR1)
    if (selected_ == ComponentId::FullAdderGates && fa_open_ > 0.5f) {
        const Vector3 c = kCpuDieCenter;
        struct GateBox { int id; BoundingBox box; };
        const GateBox gboxes[8] = {
            {0, make_box({c.x - 0.82f, c.y + 0.08f, c.z - 0.55f}, {0.26f, 0.18f, 0.26f})}, // A
            {1, make_box({c.x - 0.82f, c.y + 0.08f, c.z + 0.00f}, {0.26f, 0.18f, 0.26f})}, // B
            {2, make_box({c.x - 0.82f, c.y + 0.08f, c.z + 0.55f}, {0.26f, 0.18f, 0.26f})}, // Cin
            {3, make_box({c.x - 0.22f, c.y + 0.10f, c.z - 0.34f}, {0.38f, 0.22f, 0.32f})}, // XOR1
            {4, make_box({c.x - 0.22f, c.y + 0.10f, c.z + 0.34f}, {0.38f, 0.22f, 0.32f})}, // AND1
            {5, make_box({c.x + 0.38f, c.y + 0.10f, c.z - 0.42f}, {0.38f, 0.22f, 0.30f})}, // XOR2
            {6, make_box({c.x + 0.30f, c.y + 0.10f, c.z + 0.04f}, {0.34f, 0.20f, 0.28f})}, // AND2
            {7, make_box({c.x + 0.72f, c.y + 0.10f, c.z + 0.42f}, {0.38f, 0.22f, 0.30f})}, // OR1
        };
        for (const auto& gb : gboxes) {
            if (GetRayCollisionBox(ray, gb.box).hit) {
                hovered_logic_item_ = gb.id;
                hovered_ = ComponentId::FullAdderGates;
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    selected_logic_item_ = gb.id;
                    int bit = std::clamp(logic_.inspected_bit, 0, 3);
                    if (gb.id == 0) { // Direct 3D toggle of Input A!
                        logic_.input_a ^= static_cast<uint8_t>(1u << bit);
                        logic_.manual_mode = true;
                        evaluate_digital_logic();
                    } else if (gb.id == 1) { // Direct 3D toggle of Input B!
                        logic_.input_b ^= static_cast<uint8_t>(1u << bit);
                        logic_.manual_mode = true;
                        evaluate_digital_logic();
                    } else if (gb.id == 2) { // Carry-in by hand, also against the chain
                        logic_.toggle_carry_in(bit);
                        evaluate_digital_logic();
                    }
                }
                return;
            }
        }
        return;
    }

    // 0. Level 5B picking: EVERY gate & pin inside FlipFlopGates (0=D, 1=CLK, 2=NOT, 3=NAND1, 4=NAND2, 5=NAND3, 6=NAND4, 7=Q, 8=Q')
    if (selected_ == ComponentId::FlipFlopGates && ff_open_ > 0.5f) {
        const Vector3 c = kCpuDieCenter;
        struct GateBox { int id; BoundingBox box; };
        const GateBox fboxes[9] = {
            {0, make_box({c.x - 0.86f, c.y + 0.08f, c.z - 0.44f}, {0.26f, 0.18f, 0.26f})}, // D
            {1, make_box({c.x - 0.86f, c.y + 0.08f, c.z + 0.44f}, {0.26f, 0.18f, 0.26f})}, // CLK
            {2, make_box({c.x - 0.54f, c.y + 0.09f, c.z + 0.06f}, {0.24f, 0.18f, 0.24f})}, // NOT (Inverter)
            {3, make_box({c.x - 0.14f, c.y + 0.10f, c.z - 0.44f}, {0.36f, 0.22f, 0.28f})}, // NAND1
            {4, make_box({c.x - 0.14f, c.y + 0.10f, c.z + 0.44f}, {0.36f, 0.22f, 0.28f})}, // NAND2
            {5, make_box({c.x + 0.42f, c.y + 0.10f, c.z - 0.44f}, {0.36f, 0.22f, 0.28f})}, // NAND3
            {6, make_box({c.x + 0.42f, c.y + 0.10f, c.z + 0.44f}, {0.36f, 0.22f, 0.28f})}, // NAND4
            {7, make_box({c.x + 0.86f, c.y + 0.08f, c.z - 0.44f}, {0.24f, 0.18f, 0.24f})}, // Q
            {8, make_box({c.x + 0.86f, c.y + 0.08f, c.z + 0.44f}, {0.24f, 0.18f, 0.24f})}, // Q'
        };
        for (const auto& fb : fboxes) {
            if (GetRayCollisionBox(ray, fb.box).hit) {
                hovered_logic_item_ = fb.id;
                hovered_ = ComponentId::FlipFlopGates;
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    selected_logic_item_ = fb.id;
                    if (fb.id == 0) { // Direct 3D toggle of Input D!
                        logic_.ff_d = !logic_.ff_d;
                        logic_.manual_mode = true;
                    } else if (fb.id == 1) { // Direct 3D Clock Pulse!
                        logic_.manual_mode = true;
                        step_logic_clock();
                    }
                }
                return;
            }
        }
        return;
    }

    // 0. Level 4C picking: 8 clickable nodes inside MmuInternals (0=VA, 1=TLB, 2=PML4, 3=PDPT, 4=PD, 5=PT, 6=PHYS_RAM, 7=SSD_SWAP)
    if (selected_ == ComponentId::MmuInternals && mmu_open_ > 0.5f) {
        const Vector3 c = kCpuDieCenter;
        struct MmuBox { int id; BoundingBox box; };
        const MmuBox mboxes[8] = {
            {0, make_box({c.x - 0.66f, c.y + 0.09f, c.z - 0.62f}, {0.54f, 0.20f, 0.34f})}, // VA (48-bit)
            {1, make_box({c.x + 0.28f, c.y + 0.10f, c.z - 0.62f}, {0.90f, 0.22f, 0.34f})}, // TLB Cache
            {2, make_box({c.x - 0.72f, c.y + 0.09f, c.z - 0.02f}, {0.38f, 0.20f, 0.34f})}, // PML4
            {3, make_box({c.x - 0.24f, c.y + 0.09f, c.z - 0.02f}, {0.38f, 0.20f, 0.34f})}, // PDPT
            {4, make_box({c.x + 0.24f, c.y + 0.09f, c.z - 0.02f}, {0.38f, 0.20f, 0.34f})}, // PD
            {5, make_box({c.x + 0.72f, c.y + 0.09f, c.z - 0.02f}, {0.38f, 0.20f, 0.34f})}, // PT (PTE)
            {6, make_box({c.x + 0.48f, c.y + 0.10f, c.z + 0.62f}, {0.82f, 0.22f, 0.36f})}, // PHYS RAM FRAME
            {7, make_box({c.x - 0.48f, c.y + 0.10f, c.z + 0.62f}, {0.82f, 0.22f, 0.36f})}, // NVMe SSD / SWAP
        };
        for (const auto& mb : mboxes) {
            if (GetRayCollisionBox(ray, mb.box).hit) {
                hovered_logic_item_ = mb.id;
                hovered_ = ComponentId::MmuInternals;
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    selected_logic_item_ = mb.id;
                    mmu_.selected_node = mb.id;
                }
                return;
            }
        }
        return; // Never fall through to CPU cores when clicking empty die space
    }

    // 0a. Inside-Core microarchitecture unit picking when zoomed into a CPU Core
    if (selected_ == ComponentId::CpuCore && core_open_ > 0.5f) {
        float best_d = 1e9f;
        CoreSubUnit best_u = CoreSubUnit::None;
        for (const auto& u : kCoreUnits) {
            Vector3 pos{
                kCpuDieCenter.x + u.local_offset.x,
                kCpuDieCenter.y + u.size.y * 0.5f,
                kCpuDieCenter.z + u.local_offset.z
            };
            RayCollision hit = GetRayCollisionBox(ray, make_box(pos, {u.size.x, u.size.y + 0.08f, u.size.z}));
            if (hit.hit && hit.distance < best_d) {
                best_d = hit.distance;
                best_u = u.id;
            }
        }
        hovered_core_unit_ = best_u;
        if (best_u != CoreSubUnit::None) {
            hovered_ = ComponentId::CpuCore;
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                if (selected_core_unit_ == best_u && best_u == CoreSubUnit::Alu) {
                    focus_alu_internals();
                } else if (selected_core_unit_ == best_u && best_u == CoreSubUnit::Registers) {
                    focus_register_internals();
                } else if (selected_core_unit_ == best_u && best_u == CoreSubUnit::MmuTlb) {
                    focus_mmu_internals(snap);
                } else {
                    selected_core_unit_ = (selected_core_unit_ == best_u) ? CoreSubUnit::None : best_u;
                }
            }
            return;
        }
        return; // Stay inside Core view when clicking empty die space
    }

    // The explained path has nothing to open: clicks on it must not land on the processor below
    if (selected_ == ComponentId::MemoryPath &&
        (GetRayCollisionBox(ray, make_box({-1.6f, 0.45f, -1.6f}, {2.7f, 0.7f, 2.7f})).hit ||
         GetRayCollisionBox(ray, make_box({0.55f, 0.30f, -1.6f}, {1.80f, 0.40f, 0.60f})).hit)) {
        return;
    }

    // 0b. Blocks inside the opened graphics card
    if (pick_gpu(board_ray)) return;

    // 1. CPU Die sub-block picking (Shared L3 Cache, IMC, PCIe Root Complex, and individual Cores)
    bool viewing_cpu_die = (selected_ == ComponentId::Cpu || selected_ == ComponentId::CpuL3Cache ||
                            selected_ == ComponentId::CpuImc || selected_ == ComponentId::CpuPcieRoot);
    if (viewing_cpu_die && cpu_open_ > 0.5f) {
        struct DieBox { ComponentId id; BoundingBox box; };
        const DieBox die_blocks[4] = {
            {ComponentId::CpuL3Cache,  make_box({-0.80f, 0.44f, -1.92f}, {0.46f, 0.26f, 1.24f})},
            {ComponentId::Gpu,         make_box({-1.60f, 0.44f, -0.53f}, {2.00f, 0.24f, 0.18f})},
            {ComponentId::CpuImc,      make_box({-0.80f, 0.44f, -0.96f}, {0.46f, 0.24f, 0.54f})},
            {ComponentId::CpuPcieRoot, make_box({-1.82f, 0.44f, -0.82f}, {1.44f, 0.24f, 0.34f})},
        };
        int igpu = snap.gpu.integrated() ? snap.gpu_index : -1;
        for (size_t i = 0; igpu < 0 && i < snap.gpus.size(); ++i) igpu = snap.gpus[i].integrated() ? static_cast<int>(i) : -1;
        for (const auto& db : die_blocks) {
            if (db.id == ComponentId::CpuL3Cache && cpu_layouts_[static_cast<size_t>(active_socket_)].l3.empty()) continue;
            if (db.id == ComponentId::Gpu && (igpu < 0 || active_socket_ != 0)) continue;
            if (GetRayCollisionBox(ray, db.box).hit) {
                hovered_ = db.id;
                hovered_socket_ = active_socket_;
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    selected_ = db.id;
                    if (db.id == ComponentId::Gpu) {
                        gpu_request_ = igpu;
                        focus_component(ComponentId::Gpu);
                    }
                }
                return;
            }
        }

        if (!snap.cpu.cores.empty()) {
            float best_d = 1e9f;
            int best_c = -1;
            for (size_t i = 0; i < snap.cpu.cores.size(); ++i) {
                if (snap.cpu.cores[i].socket != active_socket_) continue;
                RayCollision hit = GetRayCollisionBox(ray, cpu_core_box(i));
                if (hit.hit && hit.distance < best_d) {
                    best_d = hit.distance;
                    best_c = static_cast<int>(i);
                }
            }
            hovered_cpu_core_ = best_c;
            if (best_c >= 0) {
                hovered_ = ComponentId::Cpu;
                hovered_socket_ = active_socket_;
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                    focus_cpu_core(best_c);
                }
                return;
            }
        }
    }

    // 2. Per-cell DRAM picking when zoomed into RAM (90-degree side-on X-ray view)
    if (selected_ == ComponentId::Ram && ram_open_ > 0.5f && !snap.ram.blocks.empty()) {
        int slot = active_ram_slot(snap.ram);
        float face_x = dimm_slot_x(slot) + 0.11f;
        float best_block_dist = 1e9f;
        int best_block = -1;
        for (size_t i = 0; i < snap.ram.blocks.size(); ++i) {
            RayCollision hit = GetRayCollisionBox(ray, ram_block_box(i, face_x));
            if (hit.hit && hit.distance < best_block_dist) {
                best_block_dist = hit.distance;
                best_block = static_cast<int>(i);
            }
        }
        hovered_ram_block_ = best_block;
        if (best_block >= 0) {
            hovered_ = ComponentId::Ram;
            hovered_socket_ = active_socket_;
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                const int p_idx = snap.ram.blocks[static_cast<size_t>(best_block)].process_index;
                if (p_idx >= 0) highlighted_process_ = p_idx; // Its blocks are marked on the way back
                selected_ram_block_ = best_block;
                shown_slot_ = slot;
                focus_inside(ComponentId::RamChip);
            }
            return;
        }
    }

    // 3. Individual RAM DIMM slot picking (BOTH populated sticks AND empty slots!)
    {
        float best_d = card_in_way(board_ray);
        int best_slot = -1;
        for (size_t s = 0; s < stick_aside_.size(); ++s) {
            const DimmPlace place = dimm_place(static_cast<int>(s));
            if (place.socket < 0) continue;
            const float sx = place.x;
            const bool unknown = s >= snap.ram.slots.size();
            bool pop = unknown || (snap.ram.slots[s].populated && !snap.ram.slots[s].soldered);
            const bool lying = place.flat && stick_aside(s) < 0.5f;
            BoundingBox sb = lying ? make_box({sx + 0.45f, 0.26f, -1.6f}, {1.15f, 0.26f, 4.05f}) : pop
                ? make_box({sx, 0.78f, -1.6f}, {0.26f * place.width, 1.05f, 3.95f})
                : make_box({sx, 0.24f, -1.6f}, {0.24f * place.width, 0.24f, 4.15f});
            RayCollision hit = GetRayCollisionBox(moved_ray(board_ray, plan_.socket_offset(place.socket)), sb);
            if (hit.hit && hit.distance < best_d) {
                best_d = hit.distance;
                best_slot = static_cast<int>(s);
            }
        }
        if (best_slot >= 0) {
            hovered_ = ComponentId::Ram;
            hovered_instance_ = best_slot;
            hovered_socket_ = dimm_place(best_slot).socket;
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                lifecycle_.camera_follow = false;
                focus_ram_slot(best_slot, snap);
            }
            return;
        }
    }

    // 4. Individual SSD picking (click each M.2 / storage drive separately!)
    {
        float best_d = card_in_way(board_ray); // A card in front of a drive is what the mouse points at
        int best_ssd = -1;
        for (const DriveSpot& spot : drive_spots_) {
            const Vector3 p = spot.pos;
            BoundingBox db = spot.m2 ? make_box({p.x, p.y + 0.1f, p.z}, {3.5f, 0.42f, 0.95f})
                                     : make_box({p.x, p.y + 0.2f, p.z}, {2.5f, 0.55f, 1.35f});
            RayCollision hit = GetRayCollisionBox(board_ray, db);
            if (hit.hit && hit.distance < best_d) {
                best_d = hit.distance;
                best_ssd = spot.drive;
            }
        }
        if (best_ssd >= 0) {
            hovered_ = ComponentId::Ssd;
            hovered_instance_ = best_ssd;
            ComponentId inside = ComponentId::None; // The drive that is already chosen opens at the part under the mouse
            if (selected_ == ComponentId::Ssd && best_ssd == selected_ssd_index_ && drive_opens(snap, best_ssd)) {
                const DriveSpot& spot = *drive_spot(best_ssd);
                const float x = board_ray.position.x + board_ray.direction.x * best_d / std::max(0.0001f, Vector3Length(board_ray.direction)) - spot.pos.x;
                if (!spot.m2 || (x > -1.50f && x < -0.80f)) inside = ComponentId::SsdController;
                else if (x > -0.58f && x < 1.48f) inside = ComponentId::SsdNand;
                if (inside != ComponentId::None) hovered_inside_ = inside == ComponentId::SsdNand ? InsidePart::NandPackage : InsidePart::SsdCpu;
            }
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                lifecycle_.camera_follow = false;
                if (inside != ComponentId::None) focus_inside(inside);
                else focus_ssd(best_ssd);
            }
            return;
        }
    }

    // 5. General & repeating component picking — always focuses on the EXACT clicked instance's 3D center
    float best_dist = 1e9f;
    const PickBox* best_item = nullptr;
    int best_copy = 0; // Processor or card slot the part belongs to

    for (const auto& item : pick_boxes_) {
        if (!part_present(item.id, snap)) continue;
        if (item.id == ComponentId::RearIo && (item.instance_index > 0) != plan_.laptop) continue;
        if (item.id == ComponentId::CoolingFan && item.instance_index > 0 && !plan_.second_fan()) continue;
        const bool per_socket = in_socket_area(item.id), per_card = item.id == ComponentId::Gpu;
        const int copies = per_socket ? plan_.sockets : per_card ? static_cast<int>(plan_.cards.size()) : 1;
        for (int k = 0; k < copies; ++k) {
            const Vector3 by = per_socket ? plan_.socket_offset(k) : per_card ? plan_.card_offset(k) : Vector3{};
            const RayCollision hit = GetRayCollisionBox(moved_ray(board_ray, by), per_card && plan_.laptop ? make_box({-1.2f, 0.24f, 2.4f}, {4.4f, 0.34f, 1.8f}) : item.box); // Soldered GPU: flat
            if (hit.hit && hit.distance < best_dist) {
                best_dist = hit.distance;
                best_item = &item;
                best_copy = k;
            }
        }
    }

    int best_small = -1;
    for (size_t i = 0; i < small_parts_.size(); ++i) { // The smallest ones get a little extra room for the mouse
        const SmallPart& p = small_parts_[i];
        const RayCollision hit = GetRayCollisionBox(board_ray, make_box(p.center, {std::max(p.size.x, 0.10f), p.size.y + 0.02f, std::max(p.size.z, 0.10f)}));
        if (hit.hit && hit.distance < best_dist) {
            best_dist = hit.distance;
            best_small = static_cast<int>(i);
        }
    }
    if (best_small >= 0) {
        hovered_ = small_parts_[static_cast<size_t>(best_small)].id;
        hovered_instance_ = best_small;
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            lifecycle_.camera_follow = false;
            look_at_small_part(best_small);
        }
        return;
    }

    if (best_item) {
        hovered_ = best_item->id;
        hovered_instance_ = best_item->instance_index;
        if (in_socket_area(hovered_)) hovered_socket_ = best_copy;
        if (hovered_ == ComponentId::Gpu) hovered_card_ = best_copy;
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            lifecycle_.camera_follow = false; // Respect manual user click, never fight camera
            selected_ = best_item->id;
            selected_instance_ = best_item->instance_index;
            desired_target_ = Vector3Scale(Vector3Add(best_item->box.min, best_item->box.max), 0.5f);
            desired_distance_ = best_item->distance;
            desired_yaw_ = best_item->yaw;
            desired_pitch_ = best_item->pitch;
            if (in_socket_area(selected_)) set_active_socket(best_copy);
            if (selected_ == ComponentId::Gpu) {
                gpu_request_ = plan_.cards[static_cast<size_t>(best_copy)];
                focus_component(ComponentId::Gpu);
            }
        }
    }
}

Color MotherboardScene::heat_color(float temp_c, float min_t, float max_t) {
    float t = std::clamp((temp_c - min_t) / std::max(1.0f, max_t - min_t), 0.0f, 1.0f);
    // Cool parts stay neutral, so only heat draws the eye
    const Color cool{112, 116, 114, 255}, warm{206, 162, 92, 255}, hot{222, 88, 62, 255};
    return t < 0.5f ? ColorLerp(cool, warm, t * 2.0f) : ColorLerp(warm, hot, (t - 0.5f) * 2.0f);
}

Color MotherboardScene::ram_block_color(const RamState& ram, const RamBlock& block, float pulse) {
    switch (block.kind) {
        case RamBlockKind::Kernel:
            return Color{178, 124, 230, 255};   // Purple
        case RamBlockKind::PageCache:
            return Color{93, 196, 158, 255};   // Emerald
        case RamBlockKind::HotFault: {
            unsigned char g = static_cast<unsigned char>(130 + 115 * pulse);
            return Color{255, g, 40, 255};     // Pulsing Amber/Orange
        }
        case RamBlockKind::Application: {
            if (block.process_index >= 0 && static_cast<size_t>(block.process_index) < ram.processes.size()) {
                const auto& p = ram.processes[static_cast<size_t>(block.process_index)];
                return Color{p.color_r, p.color_g, p.color_b, 255};
            }
            return Color{91, 139, 181, 255};   // Generic app blue
        }
        case RamBlockKind::Free:
        default:
            return Color{66, 65, 63, 200};     // Dark Slate
    }
}

void MotherboardScene::draw_lifecycle_effects(const SystemSnapshot& snap) const {
    if (!lifecycle_.active || selected_ == ComponentId::MemoryPath) return;

    // Fade out board-level bus surges smoothly when zoomed inside CPU Core / Logic Gates
    float board_alpha = 1.0f - cpu_covers_[static_cast<size_t>(active_socket_)].plate;
    float pulse = 0.5f + 0.5f * std::sin(anim_time_ * 6.5f);

    if (board_alpha > 0.05f) {
        switch (lifecycle_.stage) {
            case LifecycleStage::DiskRead: {
                // Highlight the system drive and the way to the PCIe root, bypassing the cores
                const DriveSpot* spot = drive_spot(system_drive_);
                const Vector3 ssd_p = ssd_position(system_drive_);
                Color col = ColorAlpha(Color{109, 223, 192, 255}, board_alpha);
                const Color halo = ColorAlpha(col, (0.55f + 0.45f * pulse) * board_alpha);
                if (spot && !spot->m2) {
                    DrawCubeWires({ssd_p.x, ssd_p.y + 0.2f, ssd_p.z}, 2.45f, 0.52f, 1.30f, halo);
                    if (plan_.front() > 0.0f) { // Along the front edge and past the further graphics cards
                        draw_flow_path({{ssd_p.x, 0.5f, ssd_p.z - 0.6f}, {3.3f, 0.5f, ssd_p.z - 0.9f}, {3.3f, 0.56f, 3.4f}}, flow_phase_disk_, journey_.disk, col, 0.068f);
                    } else {
                        draw_flow_packets({ssd_p.x, 0.5f, ssd_p.z - 0.6f}, {3.3f, 0.56f, 3.4f}, flow_phase_disk_, journey_.disk, col, 0.068f);
                    }
                    draw_flow_packets({2.40f, 0.24f, 1.60f}, {-0.25f, 0.24f, -0.50f}, flow_phase_disk_, journey_.disk, col, 0.068f);
                } else {
                    DrawCubeWires({ssd_p.x, ssd_p.y + 0.14f, ssd_p.z}, 3.45f, 0.34f, 0.96f, halo);
                    if (spot && (spot->pos.x > 1.0f || spot->pos.z > 1.4f)) {
                        draw_flow_path(disk_route(), flow_phase_disk_, journey_.disk, col, 0.068f);
                    } else {
                        for (int lane = 0; lane < 3; ++lane) {
                            float lx = -1.96f + lane * 0.18f;
                            draw_flow_packets({lx, 0.24f, 0.32f}, {lx, 0.34f, -0.78f}, flow_phase_disk_, journey_.disk, col, 0.068f);
                        }
                    }
                }
                // Highlight the Uncore DMA Bypass inside CPU I/O Die: PCIe Root Complex -> IMC -> DDR5
                DrawCubeWires({-1.82f, 0.46f, -0.82f}, 1.48f, 0.24f, 0.36f, ColorAlpha(col, (0.65f + 0.35f * pulse) * board_alpha));
                DrawCubeWires({-0.80f, 0.46f, -0.96f}, 0.50f, 0.24f, 0.56f, ColorAlpha(col, (0.65f + 0.35f * pulse) * board_alpha));
                draw_flow_packets({-1.82f, 0.62f, -0.82f}, {-0.80f, 0.62f, -0.96f}, flow_phase_disk_, journey_.disk, WHITE, 0.055f);
                draw_flow_packets({-0.55f, 0.26f, -1.25f}, {1.35f, 0.26f, -1.60f}, flow_phase_disk_, journey_.disk, col, 0.068f);
                break;
            }
            case LifecycleStage::RamAlloc: {
                // Intense CPU -> RAM burst along DDR5 lanes + halo around populated DIMMs
                Color col = ColorAlpha(Color{113, 208, 237, 255}, board_alpha);
                for (int lane = 0; lane < 4; ++lane) {
                    float z = -2.12f + lane * 0.35f;
                    draw_flow_packets({-0.25f, 0.24f, z}, {1.45f, 0.24f, z}, flow_phase_ram_, journey_.ram, col, 0.085f);
                }
                int slot = ram_slot_in(snap.ram, kJourneySocket);
                float rx = dimm_slot_x(slot);
                DrawCubeWires({rx, 0.78f, -1.6f}, 0.34f, 1.32f, 3.72f,
                              ColorAlpha(col, (0.50f + 0.50f * pulse) * board_alpha));
                break;
            }
            case LifecycleStage::CpuSchedule: {
                // RAM -> CPU instruction & data fetch into L3/L2 + CPU socket halo
                Color col = ColorAlpha(Color{228, 196, 113, 255}, board_alpha);
                for (int lane = 0; lane < 4; ++lane) {
                    float z = -2.12f + lane * 0.35f;
                    draw_flow_packets({1.45f, 0.24f, z}, {-0.25f, 0.24f, z}, flow_phase_cpu_, journey_.cpu, col, 0.085f);
                }
                DrawCubeWires({-1.6f, 0.42f, -1.6f}, 2.95f, 0.62f, 2.95f,
                              ColorAlpha(col, (0.55f + 0.45f * pulse) * board_alpha));
                break;
            }
            case LifecycleStage::CpuExecute: {
                // Vibrant cyan/amber execution ring on CPU socket
                Color col = ColorAlpha(Color{108, 217, 237, 255}, board_alpha);
                DrawCubeWires({-1.6f, 0.44f, -1.6f}, 2.90f, 0.66f, 2.90f,
                              ColorAlpha(col, (0.55f + 0.45f * pulse) * board_alpha));
                break;
            }
            case LifecycleStage::GpuPresent: {
                Color col = ColorAlpha(Color{237, 132, 114, 255}, board_alpha);
                if (snap.gpu.integrated()) {
                    draw_flow_packets({-0.80f, 0.62f, -0.96f}, {-1.60f, 0.62f, -0.53f}, flow_phase_gpu_, journey_.gpu, col, 0.05f);
                    break;
                }
                const float gpu_xs[4] = {-2.25f, -1.95f, -0.85f, -0.55f};
                for (float gx : gpu_xs) {
                    draw_flow_packets({gx, 0.24f, -0.35f}, {gx, 0.24f, 1.65f + shown_card_offset().z}, flow_phase_gpu_, journey_.gpu, col, 0.085f);
                }
                DrawCubeWires({-1.2f, 0.72f, 2.4f + shown_card_offset().z}, 6.75f, 1.18f, 2.12f,
                              ColorAlpha(col, (0.50f + 0.50f * pulse) * board_alpha * card_alpha(std::max(0, plan_.slot_of(shown_gpu_)))));
                break;
            }
            case LifecycleStage::Running: {
                // Calm living multi-bus steady-state flow (CPU <-> RAM <-> GPU)
                Color ddr_c = ColorAlpha(Color{106, 199, 231, 255}, 0.75f * board_alpha);
                Color gpu_c = ColorAlpha(Color{232, 129, 111, 255}, 0.65f * board_alpha);
                draw_flow_packets({-0.25f, 0.22f, -1.60f}, {1.40f, 0.22f, -1.60f}, flow_phase_cpu_, journey_.cpu, ddr_c, 0.065f);
                Color ssd_c = ColorAlpha(Color{109, 223, 192, 255}, 0.75f * board_alpha);
                const DriveSpot* spot = drive_spot(system_drive_);
                if (spot && !spot->m2) draw_flow_packets({2.40f, 0.24f, 1.60f}, {-0.25f, 0.24f, -0.50f}, flow_phase_disk_, journey_.disk, ssd_c, 0.065f);
                else draw_flow_packets({-1.78f, 0.24f, 0.32f}, {-1.78f, 0.34f, -0.78f}, flow_phase_disk_, journey_.disk, ssd_c, 0.065f);
                if (lifecycle_.stage_count == 6 && snap.gpu.kind == GpuKind::Discrete) {
                    draw_flow_packets({-1.40f, 0.22f, -0.30f}, {-1.40f, 0.22f, 1.60f + shown_card_offset().z}, flow_phase_gpu_, journey_.gpu, gpu_c, 0.065f);
                }
                break;
            }
        }
    }

    // Physical traveling 3D .exe Data Payload cube + glowing energy trail (works BOTH on buses AND inside Core!)
    const Vector3 ppos = payload_.pos;
    Color pcol = payload_.color;
    // The payload travels between chips; inside a single SM it would only cover the units
    if (payload_.visible && payload_.fade > 0.02f && selected_ != ComponentId::GpuSm) {
        const float sz = payload_.size * payload_.fade;
        float glow_sz = sz * (1.35f + 0.18f * pulse);
        const JourneyChannel& flow = journey_.for_stage(lifecycle_.stage);
        if (!flow.known()) pcol = kUnmeasuredColor;
        for (size_t i = 0; i < payload_.trail.size(); ++i) {
            DrawLine3D(payload_.trail[i], i + 1 < payload_.trail.size() ? payload_.trail[i + 1] : ppos, ColorAlpha(pcol, 0.85f * payload_.fade));
        }
        DrawCubeWires(ppos, glow_sz, glow_sz, glow_sz, pcol);
        if (flow.known() && !flow.idle() && !flow.approximate) {
            // Solid payload = measured activity. Hollow = not measured, measured zero, or guessed route.
            DrawCube(ppos, sz, sz, sz, WHITE);
            DrawSphere(ppos, sz * 0.95f, ColorAlpha(pcol, 0.35f));
        }
    }
}

void MotherboardScene::draw_cpu(const SystemSnapshot& snap, int socket) const {
    const Vector3 center{-1.6f, 0.24f, -1.6f};
    const bool active = socket == active_socket_; // Only this one is ever open
    const bool hover = (hovered_ == ComponentId::Cpu) && socket == hovered_socket_;
    const bool focused = (selected_ == ComponentId::Cpu) && active;
    const CpuCover& cover = cpu_covers_[static_cast<size_t>(socket)];
    const CpuLayout& layout = cpu_layouts_[static_cast<size_t>(socket)];

    // Socket, green carrier with its small parts and, under the lid, the silicon
    Sink& s = now();
    s.box(center, {2.75f, 0.18f, 2.75f}, {38, 38, 40, 255}, finish::plastic, 0.03f);
    if (hover || focused) DrawCubeWires(center, 2.77f, 0.20f, 2.77f, Color{106, 192, 231, 255});
    s.box({center.x, center.y + 0.12f, center.z}, {2.38f, 0.10f, 2.38f}, {22, 74, 54, 255}, finish::epoxy, 0.01f);
    const float edge_y = center.y + 0.17f;
    for (int i = 0; i < 18; ++i) {
        const float at = -0.98f + 0.115f * static_cast<float>(i);
        if (i % 6 == 5) continue;
        s.box({center.x + at, edge_y + 0.016f, center.z + 1.135f}, {0.036f, 0.032f, 0.062f}, {158, 126, 92, 255}, finish::epoxy, 0.0f);
        s.box({center.x + at, edge_y + 0.016f, center.z - 1.135f}, {0.036f, 0.032f, 0.062f}, {158, 126, 92, 255}, finish::epoxy, 0.0f);
    }
    if (cover.view.of(kViewLid) < 1.0f) s.box({center.x, edge_y + 0.004f, center.z}, {2.16f, 0.012f, 2.16f}, {66, 70, 88, 255}, {3.0f, 0.36f}, 0.0f);

    const float grid_scale = cover.view.of(kViewDie);
    fade(grid_scale, [=, this, &snap, &layout] {
        // One plate per physical core with its L2 strip; efficiency cores get another tone
        for (const CpuTile& t : layout.tiles) {
            const Color plate = t.kind == CoreClass::Efficient ? Color{34, 58, 52, 255}
                              : t.kind == CoreClass::LowPower  ? Color{62, 54, 36, 255} : Color{42, 42, 40, 255};
            draw_block({t.x, center.y + 0.19f, t.z + t.d * 0.34f}, t.w * 0.74f, 0.045f * grid_scale, t.d * 0.16f,
                     ColorAlpha(cache_tone({123, 136, 197, 255}, t.l3), grid_scale));
            draw_block({t.x, center.y + 0.19f, t.z - t.d * 0.06f}, t.w * 0.80f, 0.04f, t.d * 0.62f, ColorAlpha(plate, grid_scale));
        }
        for (size_t i = 0; i < layout.threads.size() && i < snap.cpu.cores.size(); ++i) {
            const CpuThreadBox& t = layout.threads[i];
            if (t.w <= 0.0f) continue; // Belongs to another processor
            const auto& core = snap.cpu.cores[i];
            const bool is_hi = (static_cast<int>(i) == hovered_cpu_core_ || static_cast<int>(i) == selected_cpu_core_);
            float max_h = 0.62f * grid_scale;
            // Eased, so the bars rise and fall instead of jumping with every sample
            const CoreBar bar = i < core_bars_.size() ? core_bars_[i] : CoreBar{core.kernel_pct, core.user_pct, core.irq_pct};
            float h_kern = std::max(0.015f, (bar.kernel / 100.0f) * max_h);
            float h_user = std::max(0.015f, (bar.user / 100.0f) * max_h);
            float h_irq  = (bar.irq / 100.0f) * max_h;

            float y = center.y + 0.21f;
            draw_block({t.x, y + h_kern * 0.5f, t.z}, t.w, h_kern, t.d, ColorAlpha(Color{152, 133, 208, 255}, grid_scale));
            y += h_kern;
            draw_block({t.x, y + h_user * 0.5f, t.z}, t.w, h_user, t.d, ColorAlpha(Color{98, 167, 204, 255}, grid_scale));
            y += h_user;
            if (h_irq > 0.004f) {
                draw_block({t.x, y + h_irq * 0.5f, t.z}, t.w, h_irq, t.d, ColorAlpha(Color{214, 164, 105, 255}, grid_scale));
                y += h_irq;
            }
            if (is_hi && grid_scale > 0.5f) {
                float total_h = std::max(0.10f, y - (center.y + 0.21f));
                DrawCubeWires({t.x, center.y + 0.21f + total_h * 0.5f, t.z}, t.w * 1.06f, total_h + 0.02f, t.d * 1.08f, WHITE);
            }
        }

        // Popular CPU Die Blocks: Shared L3 Cache, Integrated Memory Controller (IMC), PCIe Root Complex
        const bool l3_hi   = (selected_ == ComponentId::CpuL3Cache  || hovered_ == ComponentId::CpuL3Cache);
        const bool imc_hi  = (selected_ == ComponentId::CpuImc      || hovered_ == ComponentId::CpuImc);
        const bool pcie_hi = (selected_ == ComponentId::CpuPcieRoot || hovered_ == ComponentId::CpuPcieRoot);

        float l3_h = (0.14f + (l3_hi ? 0.04f : 0.0f)) * grid_scale;
        for (const CpuL3Box& b : layout.l3) {
            draw_block({-0.80f, center.y + 0.18f + l3_h * 0.5f, b.z}, 0.44f, l3_h, b.d,
                     ColorAlpha(cache_tone({135, 124, 199, 255}, b.domain), grid_scale));
            DrawCubeWires({-0.80f, center.y + 0.18f + l3_h * 0.5f, b.z}, 0.45f, l3_h + 0.01f, b.d + 0.01f,
                          l3_hi ? WHITE : ColorAlpha(Color{175, 163, 228, 255}, 0.75f * grid_scale));
        }
        if (socket == 0 && std::any_of(snap.gpus.begin(), snap.gpus.end(), [](const GpuState& g) { return g.integrated(); })) {
            const bool gpu_hi = (snap.gpu.integrated() && (selected_ == ComponentId::Gpu || selected_ == ComponentId::GpuSm)) || (hovered_ == ComponentId::Gpu && hovered_card_ < 0);
            const float h = 0.13f * grid_scale;
            draw_block({-1.60f, center.y + 0.18f + h * 0.5f, -0.53f}, 2.00f, h, 0.17f, ColorAlpha(Color{221, 123, 106, 255}, grid_scale));
            DrawCubeWires({-1.60f, center.y + 0.18f + h * 0.5f, -0.53f}, 2.01f, h + 0.01f, 0.18f,
                          gpu_hi ? WHITE : ColorAlpha(Color{240, 160, 146, 255}, 0.75f * grid_scale));
        }

        float imc_h = (0.13f + (imc_hi ? 0.04f : 0.0f)) * grid_scale;
        draw_block({-0.80f, center.y + 0.18f + imc_h * 0.5f, -0.96f}, 0.44f, imc_h, 0.52f,
                 ColorAlpha(Color{92, 166, 203, 255}, grid_scale));
        DrawCubeWires({-0.80f, center.y + 0.18f + imc_h * 0.5f, -0.96f}, 0.45f, imc_h + 0.01f, 0.53f,
                      imc_hi ? WHITE : ColorAlpha(SKYBLUE, 0.75f * grid_scale));

        float pr_h = (0.13f + (pcie_hi ? 0.04f : 0.0f)) * grid_scale;
        draw_block({-1.82f, center.y + 0.18f + pr_h * 0.5f, -0.82f}, 1.42f, pr_h, 0.32f,
                 ColorAlpha(Color{89, 162, 151, 255}, grid_scale));
        DrawCubeWires({-1.82f, center.y + 0.18f + pr_h * 0.5f, -0.82f}, 1.43f, pr_h + 0.01f, 0.33f,
                      pcie_hi ? WHITE : ColorAlpha(Color{119, 203, 188, 255}, 0.75f * grid_scale));
    });

    // One floor for everything deeper than the die, so it does not blink when those views change
    fade(cover.plate, [=] {
        draw_block({kCpuDieCenter.x, kCpuDieCenter.y - 0.02f, kCpuDieCenter.z}, 2.16f, 0.04f, 2.08f, ColorAlpha(Color{28, 28, 27, 255}, cover.plate));
    });
    const int view = cover.view.shown();
    if (const float a = cover.view.of(view); view > kViewDie) {
        fade(a, [=, this, &snap] {
            switch (view) {
                case kViewCore:       draw_cpu_core_internals(snap, a); break;
                case kViewAlu:        draw_alu_internals(a); break;
                case kViewRegister:   draw_register_internals(a); break;
                case kViewMmu:        draw_mmu_internals(a); break;
                case kViewAdder:      draw_full_adder_gates(a); break;
                case kViewFlipFlop:   draw_flip_flop_gates(a); break;
                case kViewMemoryPath: draw_memory_path_blocks(a); break;
                default: break;
            }
        });
    }

    // Metallic IHS (Integrated Heat Spreader) smoothly fades away when zooming into CPU — no floating wireframe ghost!
    const float ihs_alpha = cover.view.of(kViewLid);
    fade(ihs_alpha, [=, this, &snap, &s] {
        const Color nickel = ColorAlpha(Color{196, 196, 194, 255}, ihs_alpha);
        s.box({center.x, center.y + 0.215f, center.z}, {2.04f, 0.09f, 2.04f}, nickel, finish::brushed, 0.014f);
        s.box({center.x, center.y + 0.31f, center.z}, {1.76f, 0.12f, 1.76f}, nickel, finish::brushed, 0.030f);
        const Color engraved = ColorAlpha(Color{70, 70, 70, 255}, ihs_alpha);
        // The name breaks into lines that fit the lid
        std::string line;
        std::vector<std::string> lines;
        for (size_t at = 0; at <= snap.cpu.model.size();) {
            const size_t next = std::min(snap.cpu.model.find(' ', at), snap.cpu.model.size());
            const std::string word = snap.cpu.model.substr(at, next - at);
            if (!line.empty() && line.size() + word.size() + 1 > 17) {
                lines.push_back(line);
                line.clear();
            }
            line += (line.empty() ? "" : " ") + word;
            at = next + 1;
        }
        lines.push_back(line);
        for (size_t i = 0; i < std::min<size_t>(lines.size(), 4); ++i) {
            const float z = center.z + (static_cast<float>(i) - static_cast<float>(std::min<size_t>(lines.size(), 4) - 1) * 0.5f) * 0.22f;
            print_on({center.x, center.y + 0.373f, z}, {1, 0, 0}, {0, 0, 1}, 0.18f, lines[i].c_str(), engraved);
        }
    });
}

void MotherboardScene::draw_cpu_core_internals(const SystemSnapshot& snap, float alpha) const {
    const int cidx = (selected_cpu_core_ >= 0 && static_cast<size_t>(selected_cpu_core_) < snap.cpu.cores.size())
        ? selected_cpu_core_ : 0;
    const float load = snap.cpu.cores.empty() ? 0.25f : std::clamp(snap.cpu.cores[cidx].usage_pct / 100.0f, 0.05f, 1.0f);
    const float irq_load = snap.cpu.cores.empty() ? 0.05f : std::clamp(snap.cpu.cores[cidx].irq_pct / 15.0f, 0.05f, 1.0f);
    const float pulse = 0.5f + 0.5f * std::sin(anim_time_ * (4.0f + load * 8.0f));

    for (const auto& u : kCoreUnits) {
        bool is_hi = (hovered_core_unit_ == u.id || selected_core_unit_ == u.id);
        float activity_h = 0.0f;
        if (u.id == CoreSubUnit::Alu || u.id == CoreSubUnit::ControlUnit) {
            activity_h = 0.06f * load * pulse;
        } else if (u.id == CoreSubUnit::LocalApic) {
            activity_h = 0.06f * irq_load * pulse;
        } else if (u.id == CoreSubUnit::MmuTlb) {
            activity_h = 0.05f * std::min(1.0f, snap.ram.page_faults_per_sec / 25000.0f) * pulse;
        }

        float h = (u.size.y + activity_h + (is_hi ? 0.04f : 0.0f)) * alpha;
        Vector3 pos{
            kCpuDieCenter.x + u.local_offset.x,
            kCpuDieCenter.y + h * 0.5f,
            kCpuDieCenter.z + u.local_offset.z
        };

        Color col = ColorAlpha(u.base_color, alpha);
        draw_block(pos, u.size.x, h, u.size.z, col);
        DrawCubeWires(pos, u.size.x + 0.006f, h + 0.006f, u.size.z + 0.006f,
                      is_hi ? WHITE : ColorAlpha(Color{44, 44, 42, 255}, alpha));
    }
}

void MotherboardScene::draw_cpu_core_pipeline(const SystemSnapshot& snap) const {
    if (core_open_ < 0.35f) return;
    const int cidx = (selected_cpu_core_ >= 0 && static_cast<size_t>(selected_cpu_core_) < snap.cpu.cores.size())
        ? selected_cpu_core_ : 0;
    const float load = snap.cpu.cores.empty() ? 0.25f : std::clamp(snap.cpu.cores[cidx].usage_pct / 100.0f, 0.08f, 1.0f);
    const float speed = 0.55f + load * 1.9f;
    const float py = kCpuDieCenter.y + 0.30f * core_open_; // Above the tallest unit

    auto unit_pos = [&](CoreSubUnit id) -> Vector3 {
        for (const auto& u : kCoreUnits) {
            if (u.id == id) return {kCpuDieCenter.x + u.local_offset.x, py, kCpuDieCenter.z + u.local_offset.z};
        }
        return kCpuDieCenter;
    };

    // Real x86-64 internal pipeline dataflow packets (sleek micro-scale 0.028 radius):
    const float r = 0.028f;
    draw_data_packets(unit_pos(CoreSubUnit::L1Instruction), unit_pos(CoreSubUnit::ControlUnit), speed * 0.7f, 2, Color{99, 199, 208, 255}, r);
    draw_data_packets(unit_pos(CoreSubUnit::ControlUnit), unit_pos(CoreSubUnit::Registers), speed * 0.75f, 2, Color{128, 190, 232, 255}, r);
    draw_data_packets(unit_pos(CoreSubUnit::Registers), unit_pos(CoreSubUnit::Alu), speed * 0.85f, 2, Color{223, 195, 123, 255}, r);
    draw_data_packets(unit_pos(CoreSubUnit::Registers), unit_pos(CoreSubUnit::FpuSimd), speed * 0.65f, 2, Color{186, 164, 231, 255}, r);
    draw_data_packets(unit_pos(CoreSubUnit::Alu), unit_pos(CoreSubUnit::L1Data), speed * 0.7f, 2, Color{101, 197, 167, 255}, r);
    draw_data_packets(unit_pos(CoreSubUnit::L1Data), unit_pos(CoreSubUnit::MmuTlb), speed * 0.65f, 2, Color{219, 156, 139, 255}, r);
    draw_data_packets(unit_pos(CoreSubUnit::MmuTlb), unit_pos(CoreSubUnit::L2Cache), speed * 0.6f, 2, Color{150, 163, 221, 255}, r);
    draw_data_packets(unit_pos(CoreSubUnit::LocalApic), unit_pos(CoreSubUnit::ControlUnit), speed * 0.55f, 1, Color{231, 171, 116, 255}, r);
}

void MotherboardScene::draw_gate_and_or_nand(Vector3 pos, float h, float scale, Color body, bool is_nand, bool hi) {
    // Classic IEEE D-shaped AND / NAND gate extruded in 3D (flat left, semicircular right nose)
    float s = scale;
    draw_block({pos.x - 0.07f * s, pos.y + h * 0.5f, pos.z}, 0.18f * s, h, 0.28f * s, body);
    draw_round({pos.x + 0.02f * s, pos.y, pos.z}, 0.14f * s, 0.14f * s, h, 24, body);
    if (hi) {
        DrawCubeWires({pos.x - 0.07f * s, pos.y + h * 0.5f, pos.z}, 0.19f * s, h + 0.01f, 0.29f * s, WHITE);
        DrawCylinderWires({pos.x + 0.02f * s, pos.y, pos.z}, 0.145f * s, 0.145f * s, h + 0.01f, 18, WHITE);
    }
    if (is_nand) {
        // Iconic 3D inversion bubble sphere at the output tip!
        Color bub = hi ? WHITE : Color{232, 240, 252, body.a};
        now().ball({pos.x + 0.195f * s, pos.y + h * 0.5f, pos.z}, 0.044f * s, bub, finish::data);
    }
}

void MotherboardScene::draw_gate_not(Vector3 pos, float h, float scale, Color body, bool hi) {
    // Classic IEEE right-pointing triangle Inverter + 3D inversion bubble sphere
    float s = scale;
    for (int i = 0; i < 6; ++i) {
        float t = static_cast<float>(i) / 5.0f;
        float x = pos.x - 0.11f * s + t * 0.20f * s;
        float w = (0.24f * (1.0f - t) + 0.03f) * s;
        draw_block({x, pos.y + h * 0.5f, pos.z}, 0.042f * s, h, w, body);
    }
    if (hi) {
        DrawCubeWires({pos.x - 0.01f * s, pos.y + h * 0.5f, pos.z}, 0.25f * s, h + 0.01f, 0.25f * s, WHITE);
    }
    Color bub = hi ? WHITE : Color{232, 240, 252, body.a};
    now().ball({pos.x + 0.135f * s, pos.y + h * 0.5f, pos.z}, 0.042f * s, bub, finish::data);
}

void MotherboardScene::draw_gate_or_or_xor(Vector3 pos, float h, float scale, Color body, bool is_xor, bool hi) {
    // Classic IEEE tapered curved-shield OR / XOR gate pointing right (+X)
    float s = scale;
    for (int i = 0; i < 6; ++i) {
        float t = static_cast<float>(i) / 5.0f;
        float x = pos.x - 0.12f * s + t * 0.28f * s;
        float w = (0.28f * std::sqrt(std::max(0.05f, 1.0f - t * t * 0.92f))) * s;
        draw_block({x, pos.y + h * 0.5f, pos.z}, 0.058f * s, h, w, body);
    }
    if (is_xor) {
        // Detached curved input bar on the left side (distinguishes XOR from OR)
        Color bar_col = hi ? WHITE : Color{215, 226, 245, body.a};
        draw_block({pos.x - 0.185f * s, pos.y + h * 0.5f, pos.z}, 0.032f * s, h * 0.92f, 0.27f * s, bar_col);
    }
    if (hi) {
        DrawCubeWires({pos.x + 0.01f * s, pos.y + h * 0.5f, pos.z}, 0.36f * s, h + 0.01f, 0.29f * s, WHITE);
    }
}

void MotherboardScene::draw_alu_internals(float alpha) const {
    const float a = alpha;
    const Vector3 c = kCpuDieCenter;

    auto bit_col = [&](bool high) {
        return ColorAlpha(high ? Color{106, 197, 231, 255} : Color{58, 57, 55, 255}, a);
    };

    // Row 1 (Top): Input A[3:0] (left) & Input B[3:0] (right) 4-bit latches
    for (int k = 0; k < 4; ++k) {
        int bit = 3 - k;
        bool va = ((logic_.input_a >> bit) & 1u) != 0;
        bool vb = ((logic_.input_b >> bit) & 1u) != 0;
        float ax = c.x - 0.84f + k * 0.21f;
        float bx = c.x + 0.16f + k * 0.21f;
        draw_block({ax, c.y + 0.06f * a, c.z - 0.74f}, 0.17f, 0.12f * a, 0.24f, bit_col(va));
        draw_block({bx, c.y + 0.06f * a, c.z - 0.74f}, 0.17f, 0.12f * a, 0.24f, bit_col(vb));
    }

    // Row 2 (Middle): 4x Clickable Full Adders (FA0..FA3) | Logic Unit | Barrel Shifter
    for (int k = 0; k < 4; ++k) {
        float fx = c.x - 0.80f + k * 0.30f;
        bool sum_hi = ((logic_.fa_sums >> k) & 1u) != 0;
        bool hi = (hovered_logic_item_ == k);
        Color fc = ColorAlpha(sum_hi ? Color{99, 172, 208, 255} : Color{86, 85, 82, 255}, a);
        draw_block({fx, c.y + 0.08f * a, c.z - 0.14f}, 0.24f, 0.16f * a, 0.34f, fc);
        DrawCubeWires({fx, c.y + 0.08f * a, c.z - 0.14f}, 0.25f, 0.17f * a, 0.35f, hi ? WHITE : ColorAlpha(SKYBLUE, 0.5f * a));
    }

    bool logic_active = (logic_.op == AluOp::And || logic_.op == AluOp::Or || logic_.op == AluOp::Xor);
    bool shift_active = (logic_.op == AluOp::Shl);
    draw_block({c.x + 0.42f, c.y + 0.075f * a, c.z - 0.14f}, 0.34f, 0.15f * a, 0.34f,
             ColorAlpha(logic_active ? Color{159, 137, 208, 255} : Color{68, 67, 65, 255}, a));
    draw_block({c.x + 0.84f, c.y + 0.075f * a, c.z - 0.14f}, 0.34f, 0.15f * a, 0.34f,
             ColorAlpha(shift_active ? Color{94, 173, 151, 255} : Color{38, 56, 54, 255}, a));

    // Row 3: Output Multiplexer (MUX)
    draw_block({c.x, c.y + 0.07f * a, c.z + 0.34f}, 1.38f, 0.14f * a, 0.24f, ColorAlpha(Color{199, 165, 107, 255}, a));

    // Row 4 (Bottom): Output Result[3:0] (left) & Status Flags [ZF, CF, SF, OF] (right)
    for (int k = 0; k < 4; ++k) {
        int bit = 3 - k;
        bool vr = ((logic_.result >> bit) & 1u) != 0;
        float rx = c.x - 0.84f + k * 0.21f;
        draw_block({rx, c.y + 0.065f * a, c.z + 0.78f}, 0.17f, 0.13f * a, 0.22f,
                 ColorAlpha(vr ? Color{100, 195, 166, 255} : Color{54, 53, 52, 255}, a));
    }
    const bool flags[4] = {logic_.flag_zero, logic_.flag_carry, logic_.flag_sign, logic_.flag_overflow};
    for (int f = 0; f < 4; ++f) {
        float fx = c.x + 0.16f + f * 0.21f;
        draw_block({fx, c.y + 0.06f * a, c.z + 0.78f}, 0.17f, 0.12f * a, 0.22f,
                 ColorAlpha(flags[f] ? Color{219, 154, 110, 255} : Color{52, 51, 50, 255}, a));
    }
}

void MotherboardScene::draw_register_internals(float alpha) const {
    const float a = alpha;
    const Vector3 c = kCpuDieCenter;

    // Shared Clock Distribution Spine on left edge
    draw_block({c.x - 0.96f, c.y + 0.04f * a, c.z}, 0.08f, 0.08f * a, 1.72f,
             ColorAlpha(logic_.clk_high ? Color{228, 196, 113, 255} : Color{72, 62, 42, 255}, a));

    // 4 Registers (RAX, RBX, RIP, RSP) x 8 D-Flip-Flop Bit Cells = 32 individually clickable Flip-Flops!
    for (int r = 0; r < 4; ++r) {
        for (int b = 0; b < 8; ++b) {
            int bit = 7 - b;
            bool val = ((logic_.regs[r] >> bit) & 1u) != 0;
            bool hi = (hovered_logic_item_ == r * 8 + bit);
            float bx = c.x - 0.72f + b * 0.21f;
            float bz = c.z - 0.62f + r * 0.42f;
            float h = (val ? 0.15f : 0.07f) * a + (hi ? 0.04f : 0.0f);
            Color col = ColorAlpha(val ? Color{103, 188, 223, 255} : Color{56, 55, 53, 255}, a);
            draw_block({bx, c.y + h * 0.5f, bz}, 0.16f, h, 0.24f, col);
            if (hi) {
                DrawCubeWires({bx, c.y + h * 0.5f, bz}, 0.18f, h + 0.01f, 0.26f, WHITE);
            }
        }
    }
}

void MotherboardScene::draw_mmu_internals(float alpha) const {
    const float a = alpha;
    const Vector3 c = kCpuDieCenter;
    const bool is_hit   = (mmu_.scenario == MmuScenario::TlbHit);
    const bool is_miss  = (mmu_.scenario == MmuScenario::TlbMiss);
    const bool is_fault = (mmu_.scenario == MmuScenario::PageFault);
    const float pulse = 0.5f + 0.5f * std::sin(anim_time_ * 6.0f);

    auto draw_node = [&](int id, Vector3 pos, Vector3 sz, Color col, bool active_glow) {
        bool hi = (hovered_logic_item_ == id || mmu_.selected_node == id);
        float h = (sz.y + (active_glow ? 0.03f * pulse : 0.0f) + (hi ? 0.03f : 0.0f)) * a;
        draw_block({pos.x, c.y + h * 0.5f, pos.z}, sz.x, h, sz.z, ColorAlpha(col, a));
        if (hi || active_glow) {
            DrawCubeWires({pos.x, c.y + h * 0.5f, pos.z}, sz.x + 0.02f, h + 0.01f, sz.z + 0.02f,
                          hi ? WHITE : ColorAlpha(col, 0.85f * a));
        }
    };

    // 0: Virtual Address (48-bit Canonical VA)
    draw_node(0, {c.x - 0.66f, 0.0f, c.z - 0.62f}, {0.52f, 0.15f, 0.32f}, {103, 188, 223, 255}, true);

    // 1: TLB Associative Cache (Green on Hit, Amber/Orange on Miss)
    Color tlb_col = is_hit ? Color{93, 196, 158, 255} : Color{219, 158, 106, 255};
    draw_node(1, {c.x + 0.28f, 0.0f, c.z - 0.62f}, {0.88f, 0.17f, 0.32f}, tlb_col, true);

    // 2..5: 4-Level x86-64 Page Table Walk (PML4 -> PDPT -> PD -> PT)
    const bool walk_active = (is_miss || is_fault);
    Color walk_dim{62, 61, 59, 255};
    Color walk_on{159, 137, 208, 255};
    draw_node(2, {c.x - 0.72f, 0.0f, c.z - 0.02f}, {0.36f, 0.14f, 0.32f}, walk_active ? walk_on : walk_dim, walk_active);
    draw_node(3, {c.x - 0.24f, 0.0f, c.z - 0.02f}, {0.36f, 0.14f, 0.32f}, walk_active ? walk_on : walk_dim, walk_active);
    draw_node(4, {c.x + 0.24f, 0.0f, c.z - 0.02f}, {0.36f, 0.14f, 0.32f}, walk_active ? walk_on : walk_dim, walk_active);
    Color pt_col = is_fault ? Color{219, 122, 115, 255} : (is_miss ? Color{97, 186, 173, 255} : walk_dim);
    draw_node(5, {c.x + 0.72f, 0.0f, c.z - 0.02f}, {0.36f, 0.15f, 0.32f}, pt_col, walk_active);

    // 6: Physical RAM Frame (Destination)
    Color ram_col = is_hit ? Color{93, 196, 158, 255} : Color{111, 197, 231, 255};
    draw_node(6, {c.x + 0.48f, 0.0f, c.z + 0.62f}, {0.80f, 0.17f, 0.34f}, ram_col, true);

    // 7: NVMe SSD / Pagefile (Only lights up bright Orange/Red on Page Fault P=0!)
    Color ssd_col = is_fault ? Color{225, 144, 108, 255} : Color{56, 55, 53, 255};
    draw_node(7, {c.x - 0.48f, 0.0f, c.z + 0.62f}, {0.80f, 0.16f, 0.34f}, ssd_col, is_fault);
}

void MotherboardScene::draw_full_adder_gates(float alpha) const {
    const float a = alpha;
    const Vector3 c = kCpuDieCenter;

    int bit = std::clamp(logic_.inspected_bit, 0, 3);
    bool in_a = ((logic_.input_a >> bit) & 1u) != 0;
    uint8_t b_eff = (logic_.op == AluOp::Sub) ? static_cast<uint8_t>((~logic_.input_b) & 0x0Fu) : logic_.input_b;
    bool in_b = ((b_eff >> bit) & 1u) != 0;
    bool cin = logic_.carry_in(bit);

    bool xor1 = in_a ^ in_b;
    bool sum  = xor1 ^ cin;
    bool and1 = in_a && in_b;
    bool and2 = xor1 && cin;
    bool cout = and1 || and2;

    auto gcol = [&](bool high, Color on_c) {
        return ColorAlpha(high ? on_c : Color{68, 67, 65, 255}, a);
    };
    auto draw_pad = [&](int id, Vector3 pos, Color col) {
        bool hi = (hovered_logic_item_ == id || selected_logic_item_ == id);
        float h = (0.12f + (hi ? 0.03f : 0.0f)) * a;
        draw_block({pos.x, c.y + h * 0.5f, pos.z}, 0.22f, h, 0.22f, col);
        if (hi) DrawCubeWires({pos.x, c.y + h * 0.5f, pos.z}, 0.24f, h + 0.01f, 0.24f, WHITE);
    };

    // Input Pads: A (0), B (1), Cin (2)
    draw_pad(0, {c.x - 0.82f, 0.0f, c.z - 0.55f}, gcol(in_a, {106, 197, 231, 255}));
    draw_pad(1, {c.x - 0.82f, 0.0f, c.z + 0.00f}, gcol(in_b, {106, 197, 231, 255}));
    draw_pad(2, {c.x - 0.82f, 0.0f, c.z + 0.55f}, gcol(cin,  {223, 183, 111, 255}));

    // Real 3D Logic Gate Shapes!
    auto is_hi = [&](int id) { return hovered_logic_item_ == id || selected_logic_item_ == id; };
    draw_gate_or_or_xor({c.x - 0.22f, c.y, c.z - 0.34f}, 0.16f * a, 1.05f, gcol(xor1, {159, 137, 208, 255}), true,  is_hi(3)); // XOR1
    draw_gate_and_or_nand({c.x - 0.22f, c.y, c.z + 0.34f}, 0.16f * a, 1.05f, gcol(and1, {94, 173, 151, 255}), false, is_hi(4)); // AND1
    draw_gate_or_or_xor({c.x + 0.38f, c.y, c.z - 0.42f}, 0.16f * a, 1.00f, gcol(sum,  {100, 195, 166, 255}), true,  is_hi(5)); // XOR2 (Sum)
    draw_gate_and_or_nand({c.x + 0.30f, c.y, c.z + 0.04f}, 0.15f * a, 0.96f, gcol(and2, {94, 173, 151, 255}), false, is_hi(6)); // AND2
    draw_gate_or_or_xor({c.x + 0.72f, c.y, c.z + 0.42f}, 0.16f * a, 1.00f, gcol(cout, {219, 154, 110, 255}), false, is_hi(7)); // OR1 (Cout)
}

void MotherboardScene::draw_flip_flop_gates(float alpha) const {
    const float a = alpha;
    const Vector3 c = kCpuDieCenter;

    bool d = logic_.ff_d;
    bool d_not = !d;
    bool clk = logic_.clk_high;
    bool q = logic_.ff_q;
    bool qn = !q;
    bool n1 = !(d && clk);
    bool n2 = !(d_not && clk);

    auto gcol = [&](bool high, Color on_c) {
        return ColorAlpha(high ? on_c : Color{68, 67, 65, 255}, a);
    };
    auto is_hi = [&](int id) { return hovered_logic_item_ == id || selected_logic_item_ == id; };
    auto draw_pad = [&](int id, Vector3 pos, Color col) {
        bool hi = is_hi(id);
        float h = (0.12f + (hi ? 0.03f : 0.0f)) * a;
        draw_block({pos.x, c.y + h * 0.5f, pos.z}, 0.22f, h, 0.22f, col);
        if (hi) DrawCubeWires({pos.x, c.y + h * 0.5f, pos.z}, 0.24f, h + 0.01f, 0.24f, WHITE);
    };

    // Input Pads: D (0), CLK (1)
    draw_pad(0, {c.x - 0.86f, 0.0f, c.z - 0.44f}, gcol(d,   {106, 197, 231, 255}));
    draw_pad(1, {c.x - 0.86f, 0.0f, c.z + 0.44f}, gcol(clk, {228, 196, 113, 255}));

    // 1x NOT Inverter Gate (2) + 4x Iconic D-Shaped NAND Gates with 3D Inversion Bubbles (3..6)!
    draw_gate_not({c.x - 0.54f, c.y, c.z + 0.06f}, 0.14f * a, 0.92f, gcol(d_not, {199, 137, 163, 255}), is_hi(2));
    draw_gate_and_or_nand({c.x - 0.14f, c.y, c.z - 0.44f}, 0.16f * a, 0.98f, gcol(n1, {159, 137, 208, 255}), true, is_hi(3)); // NAND1
    draw_gate_and_or_nand({c.x - 0.14f, c.y, c.z + 0.44f}, 0.16f * a, 0.98f, gcol(n2, {159, 137, 208, 255}), true, is_hi(4)); // NAND2
    draw_gate_and_or_nand({c.x + 0.42f, c.y, c.z - 0.44f}, 0.16f * a, 0.98f, gcol(q,  {100, 195, 166, 255}), true, is_hi(5)); // NAND3 -> Q
    draw_gate_and_or_nand({c.x + 0.42f, c.y, c.z + 0.44f}, 0.16f * a, 0.98f, gcol(qn, {219, 154, 110, 255}), true, is_hi(6)); // NAND4 -> Q'

    // Output Pads: Q (7), Q' (8)
    draw_pad(7, {c.x + 0.86f, 0.0f, c.z - 0.44f}, gcol(q,  {100, 195, 166, 255}));
    draw_pad(8, {c.x + 0.86f, 0.0f, c.z + 0.44f}, gcol(qn, {219, 154, 110, 255}));
}

void MotherboardScene::draw_logic_wires() const {
    const Vector3 c = kCpuDieCenter;

    auto wire = [&](Vector3 p1, Vector3 p2, bool high, float alpha) {
        Color col = high ? ColorAlpha(Color{106, 206, 232, 255}, alpha) : ColorAlpha(Color{70, 69, 67, 200}, alpha);
        DrawLine3D(p1, p2, col);
        if (high && alpha > 0.65f) {
            draw_data_packets(p1, p2, 0.85f, 1, ColorAlpha(Color{162, 222, 237, 255}, alpha), 0.022f);
        }
    };

    if (alu_open_ > 0.45f) {
        const float y = c.y + 0.09f * alu_open_;
        for (int k = 0; k < 3; ++k) {
            bool carry = ((logic_.fa_carries >> k) & 1u) != 0;
            float x1 = c.x - 0.80f + k * 0.30f + 0.12f;
            float x2 = c.x - 0.80f + (k + 1) * 0.30f - 0.12f;
            wire({x1, y, c.z - 0.14f}, {x2, y, c.z - 0.14f}, carry, alu_open_);
        }
        wire({c.x - 0.52f, y, c.z - 0.60f}, {c.x - 0.52f, y, c.z - 0.32f}, logic_.input_a != 0, alu_open_);
        wire({c.x + 0.48f, y, c.z - 0.60f}, {c.x + 0.48f, y, c.z - 0.32f}, logic_.input_b != 0, alu_open_);
        wire({c.x - 0.35f, y, c.z + 0.04f}, {c.x - 0.35f, y, c.z + 0.22f}, logic_.op == AluOp::Add || logic_.op == AluOp::Sub, alu_open_);
        wire({c.x + 0.42f, y, c.z + 0.04f}, {c.x + 0.42f, y, c.z + 0.22f}, logic_.op == AluOp::And || logic_.op == AluOp::Or || logic_.op == AluOp::Xor, alu_open_);
        wire({c.x + 0.84f, y, c.z + 0.04f}, {c.x + 0.60f, y, c.z + 0.22f}, logic_.op == AluOp::Shl, alu_open_);
        wire({c.x - 0.52f, y, c.z + 0.46f}, {c.x - 0.52f, y, c.z + 0.66f}, logic_.result != 0, alu_open_);
    }
    if (fa_open_ > 0.45f) {
        const float y = c.y + 0.09f * fa_open_;
        int bit = std::clamp(logic_.inspected_bit, 0, 3);
        bool in_a = ((logic_.input_a >> bit) & 1u) != 0;
        uint8_t b_eff = (logic_.op == AluOp::Sub) ? static_cast<uint8_t>((~logic_.input_b) & 0x0Fu) : logic_.input_b;
        bool in_b = ((b_eff >> bit) & 1u) != 0;
        bool cin = logic_.carry_in(bit);
        bool xor1 = in_a ^ in_b;
        bool and1 = in_a && in_b;
        bool and2 = xor1 && cin;

        wire({c.x - 0.70f, y, c.z - 0.55f}, {c.x - 0.40f, y, c.z - 0.38f}, in_a, fa_open_);
        wire({c.x - 0.70f, y, c.z + 0.00f}, {c.x - 0.40f, y, c.z - 0.30f}, in_b, fa_open_);
        wire({c.x - 0.70f, y, c.z - 0.55f}, {c.x - 0.40f, y, c.z + 0.30f}, in_a, fa_open_);
        wire({c.x - 0.70f, y, c.z + 0.00f}, {c.x - 0.40f, y, c.z + 0.38f}, in_b, fa_open_);
        wire({c.x - 0.04f, y, c.z - 0.34f}, {c.x + 0.20f, y, c.z - 0.42f}, xor1, fa_open_);
        wire({c.x - 0.04f, y, c.z - 0.34f}, {c.x + 0.14f, y, c.z + 0.04f}, xor1, fa_open_);
        wire({c.x - 0.70f, y, c.z + 0.55f}, {c.x + 0.20f, y, c.z - 0.38f}, cin,  fa_open_);
        wire({c.x - 0.70f, y, c.z + 0.55f}, {c.x + 0.14f, y, c.z + 0.08f}, cin,  fa_open_);
        wire({c.x - 0.04f, y, c.z + 0.34f}, {c.x + 0.54f, y, c.z + 0.42f}, and1, fa_open_);
        wire({c.x + 0.46f, y, c.z + 0.04f}, {c.x + 0.54f, y, c.z + 0.38f}, and2, fa_open_);
    }
    if (ff_open_ > 0.45f) {
        const float y = c.y + 0.09f * ff_open_;
        bool d = logic_.ff_d;
        bool d_not = !d;
        bool clk = logic_.clk_high;
        bool q = logic_.ff_q;
        bool qn = !q;
        bool n1 = !(d && clk);
        bool n2 = !(d_not && clk);
        wire({c.x - 0.74f, y, c.z - 0.44f}, {c.x - 0.30f, y, c.z - 0.44f}, d,     ff_open_);
        wire({c.x - 0.74f, y, c.z - 0.40f}, {c.x - 0.62f, y, c.z + 0.02f}, d,     ff_open_);
        wire({c.x - 0.39f, y, c.z + 0.06f}, {c.x - 0.30f, y, c.z + 0.38f}, d_not, ff_open_);
        wire({c.x - 0.74f, y, c.z + 0.44f}, {c.x - 0.30f, y, c.z + 0.44f}, clk,   ff_open_);
        wire({c.x - 0.74f, y, c.z + 0.40f}, {c.x - 0.30f, y, c.z - 0.38f}, clk,   ff_open_);
        wire({c.x + 0.08f, y, c.z - 0.44f}, {c.x + 0.26f, y, c.z - 0.44f}, n1,    ff_open_);
        wire({c.x + 0.08f, y, c.z + 0.44f}, {c.x + 0.26f, y, c.z + 0.44f}, n2,    ff_open_);
        wire({c.x + 0.64f, y, c.z - 0.44f}, {c.x + 0.26f, y, c.z + 0.38f}, q,     ff_open_);
        wire({c.x + 0.64f, y, c.z + 0.44f}, {c.x + 0.26f, y, c.z - 0.38f}, qn,    ff_open_);
        wire({c.x + 0.64f, y, c.z - 0.44f}, {c.x + 0.75f, y, c.z - 0.44f}, q,     ff_open_);
        wire({c.x + 0.64f, y, c.z + 0.44f}, {c.x + 0.75f, y, c.z + 0.44f}, qn,    ff_open_);
    }
    if (mmu_open_ > 0.45f) {
        const float y = c.y + 0.10f * mmu_open_;
        const bool is_hit   = (mmu_.scenario == MmuScenario::TlbHit);
        const bool is_miss  = (mmu_.scenario == MmuScenario::TlbMiss);
        const bool is_fault = (mmu_.scenario == MmuScenario::PageFault);
        const bool walk = (is_miss || is_fault);

        // VA -> TLB (always active)
        wire({c.x - 0.40f, y, c.z - 0.62f}, {c.x - 0.16f, y, c.z - 0.62f}, true, mmu_open_);

        // Fast-path: TLB Hit -> PHYS RAM directly (bypasses Page Table!)
        if (is_hit) {
            Color hit_c = ColorAlpha(Color{99, 216, 174, 255}, mmu_open_);
            DrawLine3D({c.x + 0.52f, y, c.z - 0.46f}, {c.x + 0.52f, y, c.z + 0.45f}, hit_c);
            draw_data_packets({c.x + 0.52f, y, c.z - 0.46f}, {c.x + 0.52f, y, c.z + 0.45f}, 1.2f, 2, hit_c, 0.028f);
        }

        // Page Table Walk: TLB Miss -> PML4 -> PDPT -> PD -> PT
        wire({c.x - 0.05f, y, c.z - 0.46f}, {c.x - 0.72f, y, c.z - 0.18f}, walk, mmu_open_);
        wire({c.x - 0.54f, y, c.z - 0.02f}, {c.x - 0.42f, y, c.z - 0.02f}, walk, mmu_open_);
        wire({c.x - 0.06f, y, c.z - 0.02f}, {c.x + 0.06f, y, c.z - 0.02f}, walk, mmu_open_);
        wire({c.x + 0.42f, y, c.z - 0.02f}, {c.x + 0.54f, y, c.z - 0.02f}, walk, mmu_open_);

        // PT (P=1) -> PHYS RAM (on TLB Miss)
        wire({c.x + 0.72f, y, c.z + 0.14f}, {c.x + 0.64f, y, c.z + 0.45f}, is_miss, mmu_open_);

        // Page Fault (P=0): PT -> NVMe SSD Trap -> Load into PHYS RAM -> Refill TLB!
        if (is_fault) {
            Color flt_c = ColorAlpha(Color{228, 145, 109, 255}, mmu_open_);
            DrawLine3D({c.x + 0.60f, y, c.z + 0.14f}, {c.x - 0.35f, y, c.z + 0.45f}, flt_c);
            draw_data_packets({c.x + 0.60f, y, c.z + 0.14f}, {c.x - 0.35f, y, c.z + 0.45f}, 1.0f, 2, flt_c, 0.028f);
            DrawLine3D({c.x - 0.08f, y, c.z + 0.62f}, {c.x + 0.08f, y, c.z + 0.62f}, flt_c);
            draw_data_packets({c.x - 0.08f, y, c.z + 0.62f}, {c.x + 0.08f, y, c.z + 0.62f}, 1.1f, 2, ColorAlpha(Color{113, 208, 237, 255}, mmu_open_), 0.028f);
        }
    }
}

void MotherboardScene::draw_ram(const SystemSnapshot& snap, int socket) const {
    const bool active = socket == active_socket_;
    const bool focused = (selected_ == ComponentId::Ram) && active;
    const bool hover = (hovered_ == ComponentId::Ram) && socket == hovered_socket_;
    const int active_slot = ram_slot_in(snap.ram, socket);
    const int open_slot = ram_cells_.shown() % kSlotViews - 1; // The stick whose cells are on screen
    const int open_depth = ram_cells_.shown() / kSlotViews;

    for (size_t s = 0; s < snap.ram.slots.size(); ++s) {
        const auto& slot = snap.ram.slots[s];
        const DimmPlace place = dimm_place(static_cast<int>(s));
        if (place.socket != socket) continue;
        const float x = place.x, dw = place.width;
        bool is_selected_stick = focused && (static_cast<int>(s) == active_slot);

        if (slot.soldered) { // Memory chips straight on the board
            for (int c = 0; c < 4; ++c) {
                const float z = -2.95f + static_cast<float>(c) * 0.90f;
                const Color edge = is_selected_stick ? Color{106, 192, 231, 255} : (hover ? Color{124, 169, 205, 220} : Color{86, 85, 82, 255});
                now().box({x, 0.18f, z}, {0.40f * dw, 0.12f, 0.62f}, {26, 26, 27, 255}, finish::epoxy, 0.012f);
                print_fit({x, 0.2425f, z}, {0, 0, -1}, {1, 0, 0}, 0.13f, 0.54f, short_maker(slot.manufacturer), {150, 150, 148, 255});
                if (is_selected_stick || hover) DrawCubeWires({x, 0.18f, z}, 0.41f * dw, 0.13f, 0.63f, edge);
            }
            continue;
        }

        // A laptop module lies flat to the right of its socket and stands up when it is opened
        const float angle = place.flat ? -90.0f * (1.0f - stick_aside(s)) : 0.0f;
        const float left = static_cast<int>(s) == posed_stick_ ? 1.0f - smooth_step(stick_gone_) : 1.0f; // Its place is needed for the inside of its chips
        if (place.flat) {
            const Color edge = is_selected_stick ? Color{106, 192, 231, 255} : (hover ? Color{124, 169, 205, 220} : Color{78, 77, 74, 255});
            now().box({x - 0.03f, 0.20f, -1.6f}, {0.26f, 0.22f, 4.10f}, {34, 34, 35, 255}, finish::plastic, 0.02f);
            if (is_selected_stick || hover) DrawCubeWires({x - 0.03f, 0.20f, -1.6f}, 0.27f, 0.23f, 4.12f, edge);
            for (float z : {-3.62f, 0.42f}) now().box({x + 0.45f, 0.19f, z}, {0.95f, 0.10f, 0.05f}, {176, 176, 174, 255}, finish::metal, 0.01f); // Clips
            if (!slot.populated) {
                DrawCubeWires({x + 0.55f, 0.16f, -1.6f}, 0.90f, 0.06f, 3.80f, edge);
                continue;
            }
        }
        if (place.flat) {
        rlPushMatrix();
        rlTranslatef(x, 0.26f, 0.0f);
        rlRotatef(angle, 0.0f, 0.0f, 1.0f);
        rlTranslatef(-x, -0.26f, 0.0f);
        } else {
        // DIMM slot base + retention clips
        now().box({x, 0.20f, -1.6f}, {0.24f * dw, 0.16f, 4.15f}, {36, 36, 38, 255}, finish::plastic, 0.016f);
        now().box({x, 0.282f, -1.6f}, {0.07f * dw, 0.004f, 3.86f}, {5, 5, 5, 255}, finish::rubber, 0.0f);
        for (float z : {-3.74f, 0.54f}) {
            now().box({x, 0.27f, z}, {0.22f * dw, 0.30f, 0.16f}, {74, 75, 78, 255}, finish::plastic, 0.02f);
            // Latch: closed over a stick, open at an empty slot
            now().box({x, 0.47f, z + (slot.populated ? 0.0f : z < -1.6f ? -0.09f : 0.09f)}, {0.16f * dw, 0.14f, 0.10f}, {92, 93, 97, 255}, finish::plastic, 0.02f);
        }
        if (is_selected_stick || hover) DrawCubeWires({x, 0.20f, -1.6f}, 0.25f * dw, 0.17f, 4.17f, is_selected_stick ? Color{106, 192, 231, 255} : Color{124, 169, 205, 220});
        }

        if (slot.populated) {
            const float solid = (place.flat ? 1.0f : 1.0f - stick_aside(s)) * left;
            fade(solid, [=, this, &snap] {
                Sink& sk = now();
                auto f = [solid](Color c) { return ColorAlpha(c, solid * static_cast<float>(c.a) / 255.0f); };
                sk.box({x, 0.31f, -1.6f}, {0.05f * dw, 0.10f, 3.80f}, f({206, 168, 96, 255}), finish::metal, 0.0f); // Contacts
                if (place.flat) {
                    for (int c = 0; c < 8; ++c) sk.box({x - 0.095f, 0.80f, -3.24f + static_cast<float>(c) * 0.47f}, {0.05f, 0.56f, 0.34f}, f({24, 24, 25, 255}), finish::epoxy, 0.0f);
                    sk.box({x - 0.122f, 0.86f, -1.6f}, {0.004f, 0.34f, 1.90f}, f({206, 205, 200, 255}), finish::label, 0.0f);
                    print_fit({x - 0.127f, 0.86f, -1.6f}, {0, 0, -1}, {0, 1, 0}, 0.24f, 1.7f, short_maker(slot.manufacturer), f({44, 44, 44, 255}));
                    sk.box({x, 0.78f, -1.6f}, {0.09f, 0.94f, 3.85f}, f({18, 48, 40, 255}), finish::epoxy, 0.0f);
                } else {
                    sk.box({x, 0.76f, -1.6f}, {0.06f * dw, 0.88f, 3.85f}, f({18, 20, 23, 255}), finish::epoxy, 0.0f);
                    // Metal cover with a pressed pattern and teeth along its upper edge
                    sk.box({x, 0.80f, -1.6f}, {0.16f * dw, 0.78f, 3.80f}, f({56, 58, 63, 255}), finish::painted, 0.03f);
                    const float flat = static_cast<int>(s) == open_slot ? 1.0f - smooth_step(stick_bare_) : 1.0f;
                    if (flat > 0.05f) {
                        for (int g = 0; g < 7; ++g) sk.box({x, 0.80f, -3.10f + 0.50f * static_cast<float>(g)}, {(0.16f + 0.022f * flat) * dw, 0.60f, 0.34f}, f({64, 66, 72, 255}), finish::painted, 0.008f);
                    }
                    print_fit({x + 0.094f * dw, 0.80f, -1.6f}, {0, 0, -1}, {0, -1, 0}, 0.30f, 2.6f, short_maker(slot.manufacturer), ColorAlpha({206, 207, 210, 255}, solid * flat));
                    for (int g = 0; g < 9; ++g) sk.box({x, 1.215f, -3.28f + 0.42f * static_cast<float>(g)}, {0.15f * dw, 0.07f, 0.26f}, f({56, 58, 63, 255}), finish::painted, 0.016f);
                }
                if (is_selected_stick) DrawCubeWires({x, 0.78f, -1.6f}, 0.17f * dw, 0.95f, 3.86f, f({106, 192, 231, 255}));
                float act = std::clamp(static_cast<float>(snap.ram.used_mb) / std::max<float>(1.0f, static_cast<float>(snap.ram.total_mb)), 0.1f, 1.0f);
                Color strip = ColorLerp(Color{98, 167, 204, 255}, Color{152, 133, 208, 255}, act);
                if (place.flat) {
                    draw_block({x, 1.26f, -1.6f}, 0.09f, 0.03f, 3.85f, f(strip));
                } else { // Light bar: its color follows how full the memory is
                    sk.box({x, 1.265f, -1.6f}, {0.09f * dw, 0.05f, 3.72f}, f(ColorLerp(strip, WHITE, 0.12f)), finish::light, 0.016f);
                    for (int g = 0; g < 8; ++g) glow({x, 1.30f, -3.26f + 0.474f * static_cast<float>(g)}, 0.30f, ColorAlpha(strip, 0.12f * solid));
                }
            });
        }
        if (place.flat) rlPopMatrix();
    }
    if (snap.ram.slots.empty() && socket == 0) {
        // The module list could not be read: one outline stands for all of it, nothing is counted
        const float x = dimm_slot_x(0);
        DrawCubeWires({x, 0.78f, -1.6f}, 0.16f, 0.94f, 3.85f, ColorAlpha(focused || hover ? WHITE : kUnmeasuredColor, 1.0f - smooth_step(stick_gone_)));
        DrawCubeWires({x, 0.20f, -1.6f}, 0.22f, 0.16f, 4.15f, kUnmeasuredColor);
    }

    // 90-Degree Side-On Drill-Down: Embedded 16x8 DRAM Cell Matrix smoothly emerges flush on the SELECTED DIMM stick
    if (open_depth > 0 && std::max(0, dimm_place(open_slot).socket) == socket) {
        constexpr ComponentId views[] = {ComponentId::Ram, ComponentId::RamChip, ComponentId::RamBank, ComponentId::RamCell};
        const float seen = ram_cells_.of(ram_cells_.shown());
        const InsideFrame frame = ram_frame(open_slot);
        rlPushMatrix();
        rlTranslatef(frame.origin.x, frame.origin.y, frame.origin.z);
        rlRotatef(90.0f, 0.0f, 1.0f, 0.0f); // Together the same turn as InsideFrame::way_out()
        rlRotatef(90.0f, 1.0f, 0.0f, 0.0f);
        fade(seen, [=, this] { draw_inside(views[open_depth], seen, 0.0f); });
        rlPopMatrix();
    }
    if (open_slot >= 0 && open_depth == 0 && dimm_place(open_slot).socket == socket && !snap.ram.blocks.empty()) {
        fade(ram_open_, [=, this, &snap] {
        const int cols = 16;
        const int rows = static_cast<int>(snap.ram.blocks.size()) / cols;
        const float pulse = 0.5f + 0.5f * std::sin(anim_time_ * 8.0f);
        const float face_x = dimm_slot_x(open_slot) + 0.09f;

        draw_block({face_x - 0.01f, 0.76f, -1.60f}, 0.015f, 0.86f, 3.74f, ColorAlpha(Color{23, 23, 22, 255}, ram_open_));

        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) {
                size_t idx = static_cast<size_t>(r * cols + c);
                const auto& block = snap.ram.blocks[idx];
                float bz = -3.32f + c * 0.228f;
                float by = 0.40f + r * 0.098f;

                bool on_this_dimm = (block.dimm_index == open_slot);
                bool is_hovered = (static_cast<int>(idx) == hovered_ram_block_);
                bool is_proc_hi = (highlighted_process_ >= 0 && block.process_index == highlighted_process_);

                float depth = ((block.kind == RamBlockKind::Free) ? 0.016f : (on_this_dimm ? 0.044f : 0.024f)) * ram_open_;
                if (block.kind == RamBlockKind::HotFault) depth += 0.018f * pulse * ram_open_;
                if (is_proc_hi) {
                    // During Stage 2 (RamAlloc), animate blocks progressively popping in as pages are committed
                    float alloc_boost = 1.0f;
                    if (lifecycle_.active && lifecycle_.stage == LifecycleStage::RamAlloc && socket == kJourneySocket) {
                        // A block rises as the payload passes it
                        const float passed = stage_progress() < 0.46f ? 0.0f : std::clamp((payload_.pos.z - bz) / 0.228f + 0.5f, 0.0f, 1.0f);
                        alloc_boost = Lerp(0.25f, 1.0f + 0.45f * pulse, passed);
                    }
                    depth += 0.045f * alloc_boost * ram_open_;
                }
                if (is_hovered) depth += 0.035f * ram_open_;

                Color col = ram_block_color(snap.ram, block, pulse);
                if (!on_this_dimm && !is_proc_hi && !is_hovered) {
                    col = ColorAlpha(col, 0.42f * ram_open_);
                } else {
                    col = ColorAlpha(col, ram_open_);
                }
                if (highlighted_process_ >= 0 && !is_proc_hi && block.kind != RamBlockKind::Free) {
                    col = ColorAlpha(col, 0.18f * ram_open_);
                }

                draw_block({face_x + depth * 0.5f, by, bz}, depth, 0.080f, 0.192f, col);
                if ((is_hovered || is_proc_hi) && ram_open_ > 0.5f) {
                    DrawCubeWires({face_x + depth * 0.5f, by, bz}, depth + 0.008f, 0.084f, 0.198f, WHITE);
                }
            }
        }
        });
    }

    // Sticks between the viewer and the open one are left as an outline. After the cells, which shine through.
    for (size_t s = 0; s < snap.ram.slots.size(); ++s) {
        const DimmPlace place = dimm_place(static_cast<int>(s));
        const float gone = stick_aside(s) * (1.0f - smooth_step(stick_gone_)); // Nothing stands in front of the inside of a chip
        if (place.socket != socket || place.flat || casting_ || gone <= 0.0f || !snap.ram.slots[s].populated || snap.ram.slots[s].soldered) continue;
        fade(gone * 0.99f, [=] {
            draw_block({place.x, 0.78f, -1.6f}, 0.16f * place.width, 0.94f, 3.85f, ColorAlpha(Color{95, 150, 195, 255}, gone * 0.10f));
            DrawCubeWires({place.x, 0.78f, -1.6f}, 0.16f * place.width, 0.94f, 3.85f, ColorAlpha(Color{127, 189, 228, 255}, gone * 0.70f));
        });
    }
}

void MotherboardScene::render(const SystemSnapshot& snap) const {
    auto draw_solid = [&] {
        draw_board_parts(snap);
        for (int s = 0; s < plan_.sockets; ++s) {
            const Moved at_socket(plan_.socket_offset(s));
            draw_cpu(snap, s);
            draw_ram(snap, s);
            draw_vrm(snap, s);
        }
        draw_gpu(snap);
        draw_ssd(snap);
        draw_chipset(snap);
        fade(pipes_.of(0), [this] { draw_heat_pipes(); });
    };
    studio_.clear_glows();
    fading_.clear();
    prints_.clear();
    casting_ = true;
    studio_.trace_shadows([&] {
        studio_.draw_kept(board_mesh_);
        draw_solid();
    });
    casting_ = false;

    BeginMode3D(camera_);
    // Same projection, moved to the center of the area that the panels leave free
    const int view_w = GetRenderWidth();
    const int view_h = GetRenderHeight();
    rlViewport(static_cast<int>(view_shift_.x), -static_cast<int>(view_shift_.y), view_w, view_h);

    // The board first: light on its copper is blended over it
    studio_.begin_lit(camera_);
    studio_.draw_kept(board_mesh_);
    studio_.end_lit();

    // Moving data shines by itself. Before the parts, so that a lid that fades away blends over it.
    draw_bus_traces(snap);
    draw_lifecycle_effects(snap);
    draw_comparison(snap);
    {
        const Moved at_socket(plan_.socket_offset(active_socket_));
        draw_cpu_core_pipeline(snap);
        draw_logic_wires();
        draw_memory_path_requests();
    }
    draw_gpu_flows();
    draw_inside_flows();

    studio_.begin_lit(camera_);
    draw_solid();
    draw_fading();
    studio_.end_lit();
    draw_prints();
    studio_.draw_glows(camera_);

    EndMode3D();
    rlViewport(0, 0, view_w, view_h);
}

Vector2 MotherboardScene::to_screen(Vector3 world) const {
    const Vector2 p = Vector2Add(GetWorldToScreen(world, camera_), view_shift_);
    return {std::round(p.x), std::round(p.y)};
}

// Plain caption at the top of the 3D view
void MotherboardScene::draw_screen_note(const char* txt) const {
    const float font_size = 15.0f;
    const Vector2 ts = has_custom_font_ ? MeasureTextEx(label_font_, txt, font_size, 0.5f)
                                        : Vector2{static_cast<float>(MeasureText(txt, 12)), 12.0f};
    const float x = std::round(std::max(view_area_.x + 14.0f, view_area_.x + (view_area_.width - ts.x) * 0.5f));
    const float y = view_area_.y + (lifecycle_.has_pending_toast ? 104.0f : 18.0f);
    DrawRectangleRounded({x - 12.0f, y - 6.0f, ts.x + 24.0f, ts.y + 12.0f}, 0.3f, 6, Color{22, 22, 21, 225});
    if (has_custom_font_) DrawTextEx(label_font_, txt, {x, y}, font_size, 0.5f, kUnmeasuredColor);
    else DrawText(txt, static_cast<int>(x), static_cast<int>(y), 12, kUnmeasuredColor);
}

void MotherboardScene::render_overlay_labels(const SystemSnapshot& snap) const {
    const Vector3 cam_fwd = Vector3Normalize(Vector3Subtract(camera_.target, camera_.position));
    // Labels inside a processor are placed at the first one, like the parts they name
    const Vector3 label_offset = in_socket_area(selected_) ? view_offset() : Vector3{};
    auto draw_pill = [&](Vector3 wpos, const char* txt, Color border, bool hi = false, bool keep_visible = false,
                         float drop = 0.0f) {
        if (!keep_visible) wpos = Vector3Add(wpos, label_offset);
        if (Vector3DotProduct(Vector3Subtract(wpos, camera_.position), cam_fwd) <= 0.1f) return;
        Vector2 sc = to_screen(wpos);
        const float font_size = 15.0f;
        Vector2 tsize = has_custom_font_
            ? MeasureTextEx(label_font_, txt, font_size, 0.5f)
            : Vector2{static_cast<float>(MeasureText(txt, 12)), 12.0f};
        const float bw = std::round(tsize.x + 27.0f);
        const float bh = 24.0f;
        float bx = std::round(sc.x - bw * 0.5f);
        if (keep_visible) bx = std::max(view_area_.x + 8.0f, std::min(bx, view_area_.x + view_area_.width - bw - 8.0f));
        const float by = std::round(sc.y - bh * 0.5f + drop);
        DrawRectangleRounded({bx, by, bw, bh}, 0.35f, 6, hi ? Color{238, 236, 229, 250} : Color{22, 22, 21, 228});
        DrawCircleV({bx + 11.0f, by + bh * 0.5f}, 3.0f, border);
        const Color ink = hi ? Color{22, 22, 21, 255} : Color{232, 230, 222, 255};
        if (has_custom_font_) {
            DrawTextEx(label_font_, txt, {bx + 19.0f, std::round(by + (bh - tsize.y) * 0.5f)}, font_size, 0.5f, ink);
        } else {
            DrawText(txt, static_cast<int>(bx + 19.0f), static_cast<int>(by + 6.0f), 12, ink);
        }
    };

    Rectangle callout_rect{};
    char callout_text[192] = "";
    Color callout_color{};
    // Runs after the labels of whichever view is open, so none of them covers the callout
    auto draw_callout = [&] {
        if (callout_text[0] != '\0') draw_pill(payload_.label, callout_text, callout_color, true, true);
    };
    struct AtEnd {
        decltype(draw_callout)& run;
        ~AtEnd() { run(); }
    } at_end{draw_callout};
    // Active .exe Lifecycle 3D floating stage callout attached right above the traveling payload!
    if (lifecycle_.active && !is_inside_view(selected_) && selected_ != ComponentId::MemoryPath &&
        selected_ != ComponentId::AluInternals && selected_ != ComponentId::RegisterInternals &&
        selected_ != ComponentId::MmuInternals && selected_ != ComponentId::GpuSm &&
        selected_ != ComponentId::FullAdderGates && selected_ != ComponentId::FlipFlopGates) {
        Color callout_col = payload_.color;
        const Vector3 callout_pos = payload_.label;
        char (&cb)[192] = callout_text;
        std::string short_exe = lifecycle_.process_name.size() > 22
            ? lifecycle_.process_name.substr(0, 22)
            : lifecycle_.process_name;
        const JourneyChannel& ch = journey_.for_stage(lifecycle_.stage);
        const char* tag = value_source_tag(ch.source);
        if (!ch.known()) callout_col = kUnmeasuredColor;
        if (journey_.exited) {
            std::snprintf(cb, sizeof(cb), "%s kapandı: ölçüm yok, hareket sembolik", short_exe.c_str());
        } else if (!ch.known()) {
            std::snprintf(cb, sizeof(cb), "%s: %s (%s, hareket sembolik)", short_exe.c_str(),
                          lifecycle_stage_short(lifecycle_.stage), tag);
        } else {
            const char* exe = short_exe.c_str();
            switch (lifecycle_.stage) {
                case LifecycleStage::DiskRead:
                    if (ch.approximate) {
                        std::snprintf(cb, sizeof(cb), "%s: G/Ç (dosya, ağ, aygıt) %.1f MB/s (%s), diske akış tahmini",
                                      exe, ch.value, tag);
                    } else {
                        std::snprintf(cb, sizeof(cb), "%s: disk okuma %.1f, yazma %.1f MB/s (%s)",
                                      exe, journey_.disk_read, journey_.disk_write, tag);
                    }
                    break;
                case LifecycleStage::RamAlloc:
                    std::snprintf(cb, sizeof(cb), "%s: RAM %.0f MB (%s)", exe, ch.value, tag);
                    break;
                case LifecycleStage::CpuSchedule:
                    std::snprintf(cb, sizeof(cb), "%s: CPU %%%.1f, %.1f çekirdeklik yük (%s)",
                                  exe, ch.value, journey_.busy_cores, tag);
                    break;
                case LifecycleStage::CpuExecute:
                    std::snprintf(cb, sizeof(cb), "%s: CPU %%%.1f (%s), çekirdek %s ve iç yol sembolik",
                                  exe, ch.value, tag, cpu_thread_tag(snap.cpu, lifecycle_.target_core).c_str());
                    break;
                case LifecycleStage::GpuPresent:
                    if (journey_.vram.known()) {
                        std::snprintf(cb, sizeof(cb), "%s: GPU %%%.1f, VRAM %.0f MB (%s)",
                                      exe, ch.value, journey_.vram.value, tag);
                    } else {
                        std::snprintf(cb, sizeof(cb), "%s: GPU %%%.1f (%s), VRAM ölçülemedi", exe, ch.value, tag);
                    }
                    break;
                case LifecycleStage::Running:
                    callout_col = {80, 200, 150, 255};
                    std::snprintf(cb, sizeof(cb), "%s: CPU %%%.1f (%s)", exe, ch.value, tag);
                    break;
            }
            if (ch.idle() && lifecycle_.stage != LifecycleStage::Running) { // The marker shows the stop, not traffic
                const size_t used = std::strlen(cb);
                std::snprintf(cb + used, sizeof(cb) - used, ", akış yok");
            }
        }
        callout_color = callout_col;
        const Vector2 cs = to_screen(callout_pos);
        const float cw = (has_custom_font_ ? MeasureTextEx(label_font_, cb, 15.0f, 0.5f).x
                                           : static_cast<float>(MeasureText(cb, 12))) + 27.0f;
        callout_rect = {cs.x - cw * 0.5f, cs.y - 12.0f, cw, 24.0f};
    }

    // Views whose content is an illustration, not a reading, say so on screen
    {
        const char* note = nullptr;
        switch (selected_) {
            case ComponentId::Ram:
                note = snap.ram.slots.empty()
                    ? "Bellek modülleri okunamadı. Çubuk ve blok konumları sembolik, blok sayısı RAM miktarından gelir"
                    : "Sembolik: Blok konumları fiziksel adres değil, yalnızca blok sayısı RAM miktarından gelir";
                break;
            case ComponentId::MemoryPath:
                note = "Sembolik: İstekler örnek programdan gelir, süreler yayımlanmış örnek değerlerdir. Ölçüm değildir";
                break;
            case ComponentId::MmuInternals:
                note = "Sembolik: CR3, adresler, tablo indeksleri ve TLB sayaçları üretilmiş örnektir";
                break;
            case ComponentId::AluInternals:
            case ComponentId::RegisterInternals:
            case ComponentId::FullAdderGates:
            case ComponentId::FlipFlopGates:
                note = "Sembolik: Bit ve register değerleri simülasyondur, işlemciden okunmaz";
                break;
            case ComponentId::CpuCore:
                if (lifecycle_.active && lifecycle_.stage == LifecycleStage::CpuExecute) break; // Callout says it
                note = "Sembolik: Çekirdek içi birimler ve veri yolu gösterimdir";
                break;
            case ComponentId::Gpu:
                if (!gpu_spec_.exists()) note = "Bu makinede ekran kartı bulunamadı";
                else if (gpu_spec_.source == GpuSpecSource::Generic) {
                    note = gpu_spec_.integrated()
                        ? "Genel gösterim: İşlemcinin içindeki GPU büyütüldü. İç yapısı bilinmiyor, kare sayısı sembolik"
                        : "Genel gösterim: Bu modelin iç yapısı bilinmiyor, kare sayısı sembolik. Ölçümler bu karta ait";
                } else if (gpu_spec_.integrated()) {
                    note = "İşlemcinin içindeki GPU büyütüldü. Yerleşim şematik, birimler tek tek ölçülemez";
                } else if (gpu_spec_.symbolic()) {
                    note = "Birim sayısı gerçek, gruplar ve yerleşim sembolik. Birimler tek tek ölçülemez";
                } else {
                    note = "Birim sayıları gerçek, yerleşim ve yollar şematik. Birimler tek tek okunamaz, hepsi aynı düzeyi gösterir";
                }
                break;
            case ComponentId::GpuSm:
                note = gpu_spec_.style == GpuUnitStyle::Generic
                    ? "Genel gösterim: Bu mimarinin birim yapısı bilinmiyor. Akış ölçülmez, hızı toplam GPU kullanımından gelir"
                    : "Sembolik: Birimin parçaları gerçek, içindeki akış ölçülmez, hızı toplam GPU kullanımından gelir";
                break;
            case ComponentId::Motherboard:
                if (plan_.sockets > 1 && (comparing_ || lifecycle_.active)) note = "Exe'nin hangi işlemcide çalıştığı ölçülmüyor. Yol sembolik olarak ilk işlemciden geçer";
                else if (comparing_) note = "Kesik çizgi ve çarpı: bu sürede ölçülen değer 0. Gri boş küp: ölçülemedi. Yollar şematik";
                break;
            default: note = inside_note(); break;
        }
        if (note) draw_screen_note(note);
    }

    // Level 4 & 5 Digital Logic Labels (using independent smooth open states!)
    if (alu_open_ > 0.72f && selected_ == ComponentId::AluInternals) {
        const Vector3 c = kCpuDieCenter;
        draw_pill({c.x - 0.52f, c.y + 0.18f, c.z - 0.74f}, "INPUT A", {106, 197, 231, 255});
        draw_pill({c.x + 0.48f, c.y + 0.18f, c.z - 0.74f}, "INPUT B", {106, 197, 231, 255});
        for (int k = 0; k < 4; ++k) {
            char fn[24];
            std::snprintf(fn, sizeof(fn), logic_.carry_in_forced(k) ? "FA%d (Cin elle)" : "FA%d", k);
            draw_pill({c.x - 0.80f + k * 0.30f, c.y + 0.22f, c.z - 0.14f}, fn, {99, 172, 208, 255}, hovered_logic_item_ == k);
        }
        draw_pill({c.x + 0.42f, c.y + 0.22f, c.z - 0.14f}, "LOGIC", {159, 137, 208, 255}, hovered_logic_item_ == 4 || selected_logic_item_ == 4);
        draw_pill({c.x + 0.84f, c.y + 0.22f, c.z - 0.14f}, "SHL",   {94, 173, 151, 255}, hovered_logic_item_ == 5 || selected_logic_item_ == 5);
        draw_pill({c.x,         c.y + 0.20f, c.z + 0.34f}, "MUX",   {199, 165, 107, 255}, hovered_logic_item_ == 6 || selected_logic_item_ == 6);
        draw_pill({c.x - 0.52f, c.y + 0.18f, c.z + 0.78f}, "RESULT", {100, 195, 166, 255});
        draw_pill({c.x + 0.48f, c.y + 0.18f, c.z + 0.78f}, "ZF CF SF OF", {219, 154, 110, 255});
        return;
    }
    if (reg_open_ > 0.72f && selected_ == ComponentId::RegisterInternals) {
        const Vector3 c = kCpuDieCenter;
        const char* rnames[4] = {"RAX", "RBX", "RIP", "RSP"};
        draw_pill({c.x - 0.96f, c.y + 0.16f, c.z - 0.94f}, "CLK", {228, 196, 113, 255});
        for (int r = 0; r < 4; ++r) {
            char rb[24];
            std::snprintf(rb, sizeof(rb), "%s 0x%02X", rnames[r], logic_.regs[r]);
            draw_pill({c.x + 0.96f, c.y + 0.18f, c.z - 0.62f + r * 0.42f}, rb, {103, 188, 223, 255});
        }
        return;
    }
    if (mmu_open_ > 0.72f && selected_ == ComponentId::MmuInternals) {
        const Vector3 c = kCpuDieCenter;
        auto mhi = [&](int id) { return hovered_logic_item_ == id || mmu_.selected_node == id; };
        const char* tlb_txt = (mmu_.scenario == MmuScenario::TlbHit) ? "TLB: HIT (~1 cyc)" : "TLB: MISS";
        const char* pt_txt  = (mmu_.scenario == MmuScenario::PageFault) ? "PT (P=0 FAULT!)" : "PT (P=1 RAM)";
        draw_pill({c.x - 0.66f, c.y + 0.22f, c.z - 0.62f}, "VA (48-bit)",    {103, 188, 223, 255}, mhi(0));
        draw_pill({c.x + 0.28f, c.y + 0.24f, c.z - 0.62f}, tlb_txt,          mmu_.tlb_hit ? Color{93, 196, 158, 255} : Color{219, 158, 106, 255}, mhi(1));
        draw_pill({c.x - 0.72f, c.y + 0.21f, c.z - 0.02f}, "PML4",           {159, 137, 208, 255}, mhi(2));
        draw_pill({c.x - 0.24f, c.y + 0.21f, c.z - 0.02f}, "PDPT",           {159, 137, 208, 255}, mhi(3));
        draw_pill({c.x + 0.24f, c.y + 0.21f, c.z - 0.02f}, "PD",             {159, 137, 208, 255}, mhi(4));
        draw_pill({c.x + 0.72f, c.y + 0.22f, c.z - 0.02f}, pt_txt,           mmu_.page_present ? Color{97, 186, 173, 255} : Color{219, 122, 115, 255}, mhi(5));
        draw_pill({c.x + 0.48f, c.y + 0.24f, c.z + 0.62f}, "PHYS RAM FRAME", {111, 197, 231, 255}, mhi(6));
        draw_pill({c.x - 0.48f, c.y + 0.24f, c.z + 0.62f}, "DISK / SWAP",{225, 144, 108, 255}, mhi(7));
        return;
    }
    if (fa_open_ > 0.72f && selected_ == ComponentId::FullAdderGates) {
        const Vector3 c = kCpuDieCenter;
        draw_pill({c.x - 0.82f, c.y + 0.18f, c.z - 0.55f}, "A",          {106, 197, 231, 255}, hovered_logic_item_ == 0 || selected_logic_item_ == 0);
        draw_pill({c.x - 0.82f, c.y + 0.18f, c.z + 0.00f}, "B",          {106, 197, 231, 255}, hovered_logic_item_ == 1 || selected_logic_item_ == 1);
        draw_pill({c.x - 0.82f, c.y + 0.18f, c.z + 0.55f}, logic_.carry_in_forced(std::clamp(logic_.inspected_bit, 0, 3)) ? "Cin (elle)" : "Cin", {223, 183, 111, 255}, hovered_logic_item_ == 2 || selected_logic_item_ == 2);
        draw_pill({c.x - 0.22f, c.y + 0.22f, c.z - 0.34f}, "XOR1",       {159, 137, 208, 255}, hovered_logic_item_ == 3 || selected_logic_item_ == 3);
        draw_pill({c.x - 0.22f, c.y + 0.22f, c.z + 0.34f}, "AND1",       {94, 173, 151, 255}, hovered_logic_item_ == 4 || selected_logic_item_ == 4);
        draw_pill({c.x + 0.38f, c.y + 0.22f, c.z - 0.42f}, "XOR2 (Sum)", {100, 195, 166, 255}, hovered_logic_item_ == 5 || selected_logic_item_ == 5);
        draw_pill({c.x + 0.30f, c.y + 0.22f, c.z + 0.04f}, "AND2",       {94, 173, 151, 255}, hovered_logic_item_ == 6 || selected_logic_item_ == 6);
        draw_pill({c.x + 0.72f, c.y + 0.22f, c.z + 0.42f}, "OR1 (Cout)", {219, 154, 110, 255}, hovered_logic_item_ == 7 || selected_logic_item_ == 7);
        return;
    }
    if (ff_open_ > 0.72f && selected_ == ComponentId::FlipFlopGates) {
        const Vector3 c = kCpuDieCenter;
        draw_pill({c.x - 0.86f, c.y + 0.18f, c.z - 0.44f}, "D",     {106, 197, 231, 255}, hovered_logic_item_ == 0 || selected_logic_item_ == 0);
        draw_pill({c.x - 0.86f, c.y + 0.18f, c.z + 0.44f}, "CLK",   {228, 196, 113, 255}, hovered_logic_item_ == 1 || selected_logic_item_ == 1);
        draw_pill({c.x - 0.54f, c.y + 0.19f, c.z + 0.06f}, "NOT",   {199, 137, 163, 255}, hovered_logic_item_ == 2 || selected_logic_item_ == 2);
        draw_pill({c.x - 0.14f, c.y + 0.22f, c.z - 0.44f}, "NAND1", {159, 137, 208, 255}, hovered_logic_item_ == 3 || selected_logic_item_ == 3);
        draw_pill({c.x - 0.14f, c.y + 0.22f, c.z + 0.44f}, "NAND2", {159, 137, 208, 255}, hovered_logic_item_ == 4 || selected_logic_item_ == 4);
        draw_pill({c.x + 0.42f, c.y + 0.22f, c.z - 0.44f}, "NAND3", {100, 195, 166, 255}, hovered_logic_item_ == 5 || selected_logic_item_ == 5);
        draw_pill({c.x + 0.42f, c.y + 0.22f, c.z + 0.44f}, "NAND4", {219, 154, 110, 255}, hovered_logic_item_ == 6 || selected_logic_item_ == 6);
        draw_pill({c.x + 0.86f, c.y + 0.18f, c.z - 0.44f}, "Q",     {100, 195, 166, 255}, hovered_logic_item_ == 7 || selected_logic_item_ == 7);
        draw_pill({c.x + 0.86f, c.y + 0.18f, c.z + 0.44f}, "Q'",    {219, 154, 110, 255}, hovered_logic_item_ == 8 || selected_logic_item_ == 8);
        return;
    }

    // Inside-Core microarchitecture unit labels when zoomed into a single core
    if (selected_ == ComponentId::CpuCore && core_open_ > 0.72f) {
        for (const auto& u : kCoreUnits) {
            Vector3 wpos{
                kCpuDieCenter.x + u.local_offset.x,
                kCpuDieCenter.y + u.size.y + 0.08f,
                kCpuDieCenter.z + u.local_offset.z
            };
            bool hi = (hovered_core_unit_ == u.id || selected_core_unit_ == u.id);
            draw_pill(wpos, u.short_label, u.base_color, hi);
        }
        return;
    }

    // CPU Die architectural labels (Shared L3 Cache, IMC, PCIe I/O Die) when zoomed into CPU
    bool viewing_cpu_die = (selected_ == ComponentId::Cpu || selected_ == ComponentId::CpuL3Cache ||
                            selected_ == ComponentId::CpuImc || selected_ == ComponentId::CpuPcieRoot);
    if (viewing_cpu_die && cpu_open_ > 0.72f) {
        const CpuLayout& layout = cpu_layouts_[static_cast<size_t>(active_socket_)];
        const bool l3_hi = hovered_ == ComponentId::CpuL3Cache || selected_ == ComponentId::CpuL3Cache;
        for (const CpuL3Box& b : layout.l3) {
            char l3_lbl[32];
            if (b.size_kb >= 1024) std::snprintf(l3_lbl, sizeof(l3_lbl), "L3 %.0f MB", static_cast<float>(b.size_kb) / 1024.0f);
            else std::snprintf(l3_lbl, sizeof(l3_lbl), "L3");
            draw_pill({-0.80f, 0.62f, b.z}, l3_lbl, {152, 133, 208, 255}, l3_hi);
        }
        // Mixed core types: name each group once
        for (CoreClass kind : {CoreClass::Performance, CoreClass::Efficient, CoreClass::LowPower}) {
            for (const CpuTile& t : layout.tiles) {
                if (t.kind != kind) continue;
                draw_pill({t.x, 0.66f, t.z}, core_class_name(kind), {99, 172, 208, 255});
                break;
            }
        }
        if (active_socket_ == 0 && std::any_of(snap.gpus.begin(), snap.gpus.end(), [](const GpuState& g) { return g.integrated(); })) draw_pill({-1.60f, 0.60f, -0.50f}, "Tümleşik GPU", {221, 123, 106, 255}, hovered_ == ComponentId::Gpu);
        draw_pill({-0.80f, 0.60f, -0.96f}, "IMC (DDR)", {106, 192, 231, 255}, hovered_ == ComponentId::CpuImc     || selected_ == ComponentId::CpuImc);
        draw_pill({-1.82f, 0.60f, -0.82f}, "PCIe I/O",  {94, 173, 161, 255}, hovered_ == ComponentId::CpuPcieRoot|| selected_ == ComponentId::CpuPcieRoot);
        return;
    }

    if (selected_ == ComponentId::MemoryPath) {
        if (memory_path_open_ > 0.72f) {
            draw_memory_path_labels(snap, [&](Vector3 pos, const char* txt, Color col, bool hi) { draw_pill(pos, txt, col, hi); });
        }
        return;
    }

    if (selected_ == ComponentId::Gpu || selected_ == ComponentId::GpuSm) {
        draw_gpu_labels([&](Vector3 pos, const char* txt, Color col, bool hi) { draw_pill(pos, txt, col, hi); });
        return;
    }

    const PillFn plain_pill = [&](Vector3 pos, const char* txt, Color col, bool hi) { draw_pill(pos, txt, col, hi); };
    if (is_inside_view(selected_)) {
        draw_inside_labels(plain_pill);
        return;
    }
    if (selected_ == ComponentId::Ssd && drive_opens(snap, selected_ssd_index_) && drive_alpha(selected_ssd_index_) > 0.72f) { // What can be opened
        const DriveSpot& spot = *drive_spot(selected_ssd_index_);
        const Color green{92, 168, 160, 255};
        const bool nand = hovered_inside_ == InsidePart::NandPackage, chip = hovered_inside_ == InsidePart::SsdCpu;
        if (spot.m2) {
            plain_pill({spot.pos.x - 1.17f, spot.pos.y + 0.30f, spot.pos.z}, "Denetleyici", green, chip);
            plain_pill({spot.pos.x + 0.45f, spot.pos.y + 0.42f, spot.pos.z}, "NAND yongaları", green, nand);
        } else {
            plain_pill({spot.pos.x, spot.pos.y + 0.45f, spot.pos.z}, "İçini aç", green, chip);
        }
        return;
    }

    // Only show motherboard 3D floating pills in Overview so zoomed-in inspection stays crisp and unobstructed.
    // On the way out they wait until the opened part has closed.
    if (selected_ != ComponentId::Motherboard) return;
    if (stick_gone_ > 0.02f || std::any_of(drive_covers_.begin(), drive_covers_.end(), [](const ViewSwitch& v) { return v.shown() != 0; })) return;
    if (std::max({gpu_die_open_, gpu_sm_open_, ram_open_, cpu_covers_[static_cast<size_t>(active_socket_)].plate}) > 0.02f) return;

    struct LabelItem {
        ComponentId id;
        Vector3 world_pos;
        char text[128];
        Color accent;
        bool hi;
    };

    std::vector<LabelItem> items;

    auto push_label = [&](ComponentId id, Vector3 pos, Color accent, const std::string& txt, int copy = -1) {
        LabelItem it{};
        it.hi = hovered_ == id && (copy < 0 || copy == (id == ComponentId::Gpu ? hovered_card_ : hovered_socket_));
        it.id = id;
        it.world_pos = pos;
        it.accent = accent;
        std::snprintf(it.text, sizeof(it.text), "%s", txt.c_str());
        items.push_back(it);
    };

    auto push_compared = [&](ComponentId id) { // Right after the label of the part, so they end up below it
        if (items.empty()) return;
        const Vector3 pos = items.back().world_pos;
        for (const ComparedLabel& l : comparison_labels(id)) push_label(id, pos, l.color, l.text);
    };

    char buf[96];
    std::snprintf(buf, sizeof(buf), "CPU  %%%.0f  %.0f °C%s", snap.cpu.total_usage_pct, snap.cpu.package_temp_c,
                  snap.cpu.temp_simulated ? " tahmini" : "");
    const char* missing = missing_text(snap);
    if (missing) std::snprintf(buf, sizeof(buf), "CPU  %s", missing);
    if (plan_.sockets == 1) push_label(ComponentId::Cpu, {-1.6f, 1.15f, -1.6f}, Color{106, 192, 231, 255}, buf);
    for (int s = 0; plan_.sockets > 1 && s < plan_.sockets; ++s) { // The temperature is one value for all, see the panel
        std::snprintf(buf, sizeof(buf), "CPU %d  %%%.0f", s + 1, socket_summary(snap.cpu, s).usage_pct);
        if (missing) std::snprintf(buf, sizeof(buf), "CPU %d  %s", s + 1, missing);
        push_label(ComponentId::Cpu, Vector3Add({-1.6f, 1.15f, -1.6f}, plan_.socket_offset(s)), Color{106, 192, 231, 255}, buf, s);
        if (s == 0) push_compared(ComponentId::Cpu);
    }
    if (plan_.sockets == 1) push_compared(ComponentId::Cpu);
    if (snap.cpu.sockets > plan_.sockets) {
        std::snprintf(buf, sizeof(buf), "+%d işlemci daha, listesi panelde", snap.cpu.sockets - plan_.sockets);
        push_label(ComponentId::Cpu, {-1.6f, 0.3f, -4.6f - plan_.back()}, Color{106, 192, 231, 255}, buf, 1 << 20);
    }

    std::snprintf(buf, sizeof(buf), "RAM  %.1f / %.0f GB", snap.ram.used_mb / 1024.0f, snap.ram.total_mb / 1024.0f);
    if (const char* no_ram = missing_ram_text(snap)) std::snprintf(buf, sizeof(buf), "RAM  %s", no_ram);
    push_label(ComponentId::Ram, {2.4f, 1.60f, -1.6f}, Color{152, 133, 208, 255}, buf, plan_.sockets > 1 ? 0 : -1);
    push_compared(ComponentId::Ram);
    for (int s = 1; s < plan_.sockets; ++s) { // How full the memory of one processor is, is not measured
        uint64_t mb = 0;
        for (const RamSlotInfo& m : snap.ram.slots) mb += m.socket == s && m.populated ? m.size_mb : 0;
        if (mb == 0) continue;
        std::snprintf(buf, sizeof(buf), "RAM %d  %.0f GB takılı%s", s + 1, static_cast<double>(mb) / 1024.0, snap.ram.slot_sockets_known ? "" : " (tahmini)");
        push_label(ComponentId::Ram, Vector3Add({2.4f, 1.60f, -1.6f}, plan_.socket_offset(s)), Color{152, 133, 208, 255}, buf, s);
    }

    auto label_gpu = [&](const GpuState& gpu, Vector3 pos, int slot) {
        std::string gpu_short = gpu.model;
        if (gpu.integrated()) gpu_short = "Tümleşik GPU";
        for (const char* mark : {"(R)", "(TM)", " Graphics"}) {
            if (const size_t at = gpu_short.find(mark); at != std::string::npos && at > 0) gpu_short.erase(at, std::char_traits<char>::length(mark));
        }
        for (const char* brand : {"NVIDIA ", "GeForce ", "AMD ", "Radeon ", "Intel "}) {
            if (gpu_short.rfind(brand, 0) == 0 && gpu_short.size() > std::char_traits<char>::length(brand) + 3) {
                gpu_short = gpu_short.substr(std::char_traits<char>::length(brand));
            }
        }
        if (gpu_short.size() > 20) { // Never cut a UTF-8 letter in half
            size_t end = 20;
            while (end > 0 && (static_cast<unsigned char>(gpu_short[end]) & 0xC0) == 0x80) --end;
            gpu_short = gpu_short.substr(0, end) + "...";
        }
        char gpu_usage[16] = "okunamıyor", gpu_temp[16] = "";
        if (gpu.has_usage) std::snprintf(gpu_usage, sizeof(gpu_usage), "%%%.0f", gpu.usage_pct);
        if (gpu.has_temp) std::snprintf(gpu_temp, sizeof(gpu_temp), "%.0f °C", gpu.temp_c);
        std::snprintf(buf, sizeof(buf), "%s  %s%s  %s", gpu_short.c_str(),
                      gpu.simulated ? "tahmini " : "", gpu_usage, gpu_temp);
        push_label(ComponentId::Gpu, pos, Color{221, 123, 106, 255}, buf, slot);
    };
    if (!snap.gpu.exists()) push_label(ComponentId::Gpu, {-1.2f, 0.55f, 1.9f}, kUnmeasuredColor, "Ekran kartı yok");
    for (size_t i = 0; i < snap.gpus.size(); ++i) {
        const GpuState& gpu = snap.gpus[i];
        const int slot = plan_.slot_of(static_cast<int>(i));
        if (gpu.integrated()) label_gpu(gpu, {-1.6f, 0.75f, -0.1f}, plan_.cards.empty() ? -1 : 1 << 20);
        else if (slot >= 0) label_gpu(gpu, Vector3Add({0.75f, 1.45f, 2.9f}, plan_.card_offset(slot)), slot);
        else continue;
        if (static_cast<int>(i) == snap.gpu_index) push_compared(ComponentId::Gpu);
    }
    if (plan_.hidden_cards > 0) {
        std::snprintf(buf, sizeof(buf), "+%d ekran kartı daha, listesi panelde", plan_.hidden_cards);
        push_label(ComponentId::Gpu, {-1.2f, 0.3f, 5.1f + plan_.front()}, Color{221, 123, 106, 255}, buf, 1 << 20);
    }

    for (const DriveSpot& spot : drive_spots_) {
        const auto& drv = snap.ssd.drives[static_cast<size_t>(spot.drive)];
        const char* kind = drv.kind == DiskKind::Hdd ? "HDD" : drv.kind == DiskKind::Usb ? "USB disk"
                         : drv.kind == DiskKind::Nvme || drv.kind == DiskKind::SataSsd ? "SSD" : "Disk";
        if (!drv.volumes.empty() && drv.used_known) {
            std::snprintf(buf, sizeof(buf), "%s %d (%s)  %%%.0f dolu", kind, drv.index, drv.volumes.substr(0, 24).c_str(), drv.used_pct);
        } else {
            std::snprintf(buf, sizeof(buf), "%s %d  %llu GB", kind, drv.index, static_cast<unsigned long long>(drv.capacity_gb));
        }
        push_label(ComponentId::Ssd, {spot.pos.x, spot.pos.y + 0.52f, spot.pos.z}, Color{92, 168, 160, 255}, buf);
        if (spot.drive == system_drive_) push_compared(ComponentId::Ssd);
    }
    if (snap.ssd.drives.size() > drive_spots_.size()) {
        std::snprintf(buf, sizeof(buf), "+%zu disk daha, listesi panelde", snap.ssd.drives.size() - drive_spots_.size());
        push_label(ComponentId::Ssd, {5.2f, 0.3f, (plan_.laptop ? 7.3f : 5.1f) + plan_.front()}, Color{92, 168, 160, 255}, buf);
    }

    std::snprintf(buf, sizeof(buf), "Yonga seti  %.0f °C%s", snap.chipset.pch_temp_c,
                  snap.chipset.board_simulated ? " tahmini" : "");
    if (missing) std::snprintf(buf, sizeof(buf), "Yonga seti  %s", missing); // The estimate needs the load
    push_label(ComponentId::Chipset, {3.3f, 0.95f, 2.4f}, Color{199, 169, 109, 255}, buf);
    if (plan_.laptop) push_label(ComponentId::Battery, {plan_.battery_x(), 0.35f, plan_.battery_z()}, Color{150, 148, 143, 255}, "Pil");

    std::vector<Rectangle> placed;
    for (const auto& item : items) {
        const Vector2 p = to_screen(item.world_pos);
        const float half = (has_custom_font_ ? MeasureTextEx(label_font_, item.text, 15.0f, 0.5f).x
                                             : static_cast<float>(MeasureText(item.text, 12))) * 0.5f + 14.0f;
        if (p.x - half < view_area_.x + 4.0f || p.x + half > view_area_.x + view_area_.width - 4.0f ||
            p.y < 14.0f || p.y > view_area_.y + view_area_.height - 14.0f) {
            continue;
        }
        const Rectangle box{p.x - half, p.y - 12.0f, half * 2.0f, 24.0f};
        // The traced exe's live reading wins over a component label at the same spot
        if (CheckCollisionRecs(callout_rect, box)) continue;
        // In a small window two labels can meet: the later one moves below
        float drop = 0.0f;
        for (size_t i = 0; i < placed.size(); ++i) {
            const Rectangle moved{box.x, box.y + drop, box.width, box.height};
            if (!CheckCollisionRecs(placed[i], moved)) continue;
            drop = placed[i].y + placed[i].height + 3.0f - box.y;
            i = static_cast<size_t>(-1); // The new place can meet a label that was free before; it only ever goes down
        }
        placed.push_back({box.x, box.y + drop, box.width, box.height});
        draw_pill(item.world_pos, item.text, item.accent, item.hi, false, drop);
    }
    if (part_names_) draw_part_names(placed);
}

// Names of everything on the board that has no label with a reading, each with a line to one example
void MotherboardScene::draw_part_names(std::vector<Rectangle>& placed) const {
    struct Named {
        ComponentId id;
        Vector3 top;
    };
    std::vector<Named> all;
    auto listed = [&](ComponentId id) { return std::any_of(all.begin(), all.end(), [&](const Named& n) { return n.id == id; }); };
    for (const PickBox& p : pick_boxes_) {
        const bool other = p.id == ComponentId::Gpu || p.id == ComponentId::Cpu || p.id == ComponentId::Ram || p.id == ComponentId::Ssd || p.id == ComponentId::Chipset ||
                           p.id == ComponentId::Battery || p.id == ComponentId::BusDdr || p.id == ComponentId::BusPcieGpu || p.id == ComponentId::BusPcieNvme || p.id == ComponentId::BusDmi;
        const bool absent = (p.id == ComponentId::RearIo && (p.instance_index > 0) != plan_.laptop) ||
                            (plan_.laptop ? p.id == ComponentId::PowerAtx24 || p.id == ComponentId::PowerEps8 || p.id == ComponentId::SataPort || p.id == ComponentId::PcieSlot ||
                                                p.id == ComponentId::AudioCapacitor || p.id == ComponentId::PostDebugLed
                                          : p.id == ComponentId::CoolingFan || p.id == ComponentId::WlanCard || p.id == ComponentId::EmbeddedController);
        if (other || absent || listed(p.id)) continue;
        const Vector3 c = Vector3Scale(Vector3Add(p.box.min, p.box.max), 0.5f);
        all.push_back({p.id, {c.x, p.box.max.y, c.z}});
    }
    // One example of each small part, spread over the places that nothing hides
    const std::pair<ComponentId, Vector2> examples[] = {
        {ComponentId::ChipCapacitor, {4.4f, -2.9f}}, {ComponentId::ChipResistor, {4.5f, 0.3f}}, {ComponentId::SmallChip, {4.4f, -1.6f}}, {ComponentId::PowerCoil, {0.6f, 3.9f}},
        {ComponentId::CanCapacitor, {3.2f, 4.2f}},   {ComponentId::FanHeader, {4.5f, -4.2f}},   {ComponentId::PinHeader, {1.7f, 4.8f}},
    };
    for (const auto& [id, spot] : examples) {
        const SmallPart* best = nullptr;
        float way = 1e9f;
        for (const SmallPart& p : small_parts_) {
            const float d = std::hypot(p.center.x - spot.x, p.center.z - spot.y);
            if (p.id == id && d < way) best = &p, way = d;
        }
        if (best) all.push_back({id, {best->center.x, best->center.y + best->size.y * 0.5f, best->center.z}});
    }

    for (const Named& n : all) {
        const char* text = plan_.laptop && n.id == ComponentId::VrmHeatsink ? "VRM güç katı" : plan_.laptop && n.id == ComponentId::RearIo ? "Yan bağlantılar" : component_name(n.id);
        // From some directions a graphics card stands in front of it
        const Vector3 way = Vector3Subtract(n.top, camera_.position);
        const bool hidden = card_in_way({camera_.position, Vector3Normalize(way)}) < Vector3Length(way) - 0.05f;
        const std::string behind = std::string(text) + " (kartın arkasında)";
        if (hidden) text = behind.c_str();
        const Vector2 p = to_screen(n.top);
        const float w = std::round((has_custom_font_ ? MeasureTextEx(label_font_, text, 14.0f, 0.5f).x : static_cast<float>(MeasureText(text, 12))) + 16.0f), h = 20.0f;
        // The nearest free place around the part
        Rectangle box{};
        bool found = false;
        for (float r = 26.0f; r < 190.0f && !found; r += 11.0f) {
            for (int a = 0; a < 16 && !found; ++a) {
                const float t = -PI * 0.5f + PI / 8.0f * static_cast<float>((a + 1) / 2) * (a % 2 == 0 ? 1.0f : -1.0f); // Straight up first, then to both sides
                box = {std::round(p.x + std::cos(t) * (r + w * 0.35f) - w * 0.5f), std::round(p.y + std::sin(t) * r - h * 0.5f), w, h};
                found = box.x > view_area_.x + 6.0f && box.x + w < view_area_.x + view_area_.width - 6.0f && box.y > 8.0f && box.y + h < view_area_.y + view_area_.height - 8.0f &&
                        std::none_of(placed.begin(), placed.end(), [&](const Rectangle& o) { return CheckCollisionRecs({o.x - 3.0f, o.y - 3.0f, o.width + 6.0f, o.height + 6.0f}, box); });
            }
        }
        if (!found) continue; // A small window has no room for all of them; the part still answers the mouse
        placed.push_back(box);
        const bool hi = hovered_ == n.id;
        const Color line = hi ? Color{238, 236, 229, 255} : Color{190, 188, 180, 200};
        DrawLineEx(p, {std::clamp(p.x, box.x, box.x + w), std::clamp(p.y, box.y, box.y + h)}, 1.0f, line);
        DrawCircleV(p, 2.5f, line);
        DrawRectangleRounded(box, 0.35f, 6, hi ? Color{238, 236, 229, 250} : Color{44, 44, 42, 235});
        const Color ink = hi ? Color{22, 22, 21, 255} : Color{214, 212, 204, 255};
        if (has_custom_font_) DrawTextEx(label_font_, text, {box.x + 8.0f, box.y + 3.0f}, 14.0f, 0.5f, ink);
        else DrawText(text, static_cast<int>(box.x + 8.0f), static_cast<int>(box.y + 4.0f), 12, ink);
    }
}

} // namespace mb
