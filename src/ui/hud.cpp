#include "ui/hud.hpp"

#include "imgui.h"

#include <cstdio>

namespace mb {

namespace {
ImVec4 severity_color(EventSeverity sev) {
    switch (sev) {
        case EventSeverity::Warning: return ImVec4(1.0f, 0.45f, 0.25f, 1.0f);
        case EventSeverity::Notice:  return ImVec4(0.35f, 0.80f, 1.0f, 1.0f);
        case EventSeverity::Info:
        default:                     return ImVec4(0.75f, 0.82f, 0.88f, 1.0f);
    }
}
} // namespace

void Hud::render(const SystemSnapshot& snap, MotherboardScene& scene, ITelemetryProvider& provider) const {
    const ImGuiIO& io = ImGui::GetIO();
    const float w = io.DisplaySize.x;
    const float h = io.DisplaySize.y;

    // --- Top Navigation & Status Bar ---
    ImGui::SetNextWindowPos(ImVec2(12, 12), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.84f);
    ImGui::Begin("Motherboard Navigator", nullptr,
                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar);

    ImGui::TextColored(ImVec4(0.35f, 0.82f, 1.0f, 1.0f), "OSProjectMotherboard");
    ImGui::SameLine();
    ImGui::TextDisabled("| %s", snap.backend_name.c_str());

    auto nav_btn = [&](const char* label, ComponentId id) {
        bool active = (scene.selected() == id);
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.48f, 0.72f, 1.0f));
        if (ImGui::Button(label)) scene.focus_component(id);
        if (active) ImGui::PopStyleColor();
        ImGui::SameLine();
    };

    nav_btn("0: Overview", ComponentId::Motherboard);
    nav_btn("1: CPU",      ComponentId::Cpu);
    nav_btn("2: RAM",      ComponentId::Ram);
    nav_btn("3: GPU",      ComponentId::Gpu);
    nav_btn("4: SSD",      ComponentId::Ssd);
    nav_btn("5: Chipset",  ComponentId::Chipset);

    if (ImGui::Button("Pulse Spike")) {
        provider.trigger_demo_spike(scene.selected());
    }

    ImGui::TextDisabled("Left-Click: Inspect 3D Component | Right-Drag: Orbit | Scroll: Zoom | ESC: Overview");
    if (scene.hovered() != ComponentId::None) {
        ImGui::TextColored(ImVec4(0.55f, 0.95f, 0.75f, 1.0f), "Hovering: %s", component_name(scene.hovered()));
    }
    ImGui::End();

    // --- Right Component Inspector ---
    const float panel_w = 350.0f;
    ImGui::SetNextWindowPos(ImVec2(w - panel_w - 12.0f, 12.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(panel_w, h - 200.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.86f);
    ImGui::Begin("Component Inspector", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize);

    ImGui::TextColored(ImVec4(0.40f, 0.85f, 1.0f, 1.0f), "%s", component_name(scene.selected()));
    ImGui::Separator();

    switch (scene.selected()) {
        case ComponentId::Cpu: {
            ImGui::TextWrapped("%s", snap.cpu.model.c_str());
            ImGui::Spacing();
            ImGui::Text("Total Usage : %.1f %%", snap.cpu.total_usage_pct);
            ImGui::Text("Package Temp: %.1f C%s", snap.cpu.package_temp_c, snap.cpu.temp_simulated ? " (est)" : "");
            ImGui::Text("Power Draw  : %.1f W", snap.cpu.power_watts);
            ImGui::Text("Ctx Switch/s: %llu", static_cast<unsigned long long>(snap.cpu.context_switches_per_sec));
            ImGui::Text("Interrupts/s: %llu", static_cast<unsigned long long>(snap.cpu.interrupts_per_sec));
            ImGui::Separator();
            ImGui::Text("Per-Core Telemetry:");
            for (const auto& c : snap.cpu.cores) {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "C%02d  %.0f%%  %.0f MHz  %.0fC", c.id, c.usage_pct, c.freq_mhz, c.temp_c);
                ImGui::ProgressBar(c.usage_pct / 100.0f, ImVec2(-1.0f, 18.0f), buf);
            }
            break;
        }
        case ComponentId::Ram: {
            ImGui::Text("Total RAM   : %llu MB", static_cast<unsigned long long>(snap.ram.total_mb));
            ImGui::Text("Used (App)  : %llu MB", static_cast<unsigned long long>(snap.ram.used_mb));
            ImGui::Text("Kernel Slab : %llu MB", static_cast<unsigned long long>(snap.ram.kernel_mb));
            ImGui::Text("Page Cache  : %llu MB", static_cast<unsigned long long>(snap.ram.cache_mb));
            ImGui::Text("Free        : %llu MB", static_cast<unsigned long long>(snap.ram.free_mb));
            ImGui::Text("Page Faults : %llu /s", static_cast<unsigned long long>(snap.ram.page_faults_per_sec));
            ImGui::Text("Est. BW     : %.1f GB/s", snap.ram.bandwidth_gbps);
            ImGui::Separator();
            ImGui::Text("3D Memory Block Legend:");
            ImGui::TextColored(ImVec4(0.66f, 0.33f, 0.97f, 1.0f), "  [■] Kernel / Slab");
            ImGui::TextColored(ImVec4(0.22f, 0.74f, 0.97f, 1.0f), "  [■] Application Heap");
            ImGui::TextColored(ImVec4(0.20f, 0.83f, 0.60f, 1.0f), "  [■] OS Page Cache");
            ImGui::TextColored(ImVec4(1.00f, 0.65f, 0.18f, 1.0f), "  [■] Active Page Fault");
            ImGui::TextColored(ImVec4(0.40f, 0.48f, 0.60f, 1.0f), "  [■] Free Memory");
            ImGui::Separator();
            ImGui::Text("Physical DIMM Slots:");
            for (const auto& s : snap.ram.slots) {
                if (s.populated) {
                    ImGui::BulletText("%s: %u MB %s (%u MT/s)", s.label.c_str(), s.size_mb, s.type.c_str(), s.speed_mt);
                } else {
                    ImGui::TextDisabled("  - %s: Empty", s.label.c_str());
                }
            }
            break;
        }
        case ComponentId::Gpu: {
            ImGui::TextWrapped("%s", snap.gpu.model.c_str());
            ImGui::Text("PCIe Link   : %s", snap.gpu.pcie_link.c_str());
            ImGui::Text("GPU Usage   : %.1f %%", snap.gpu.usage_pct);
            ImGui::Text("Core Clock  : %u MHz", snap.gpu.clock_mhz);
            ImGui::Text("Temperature : %.1f C", snap.gpu.temp_c);
            ImGui::Text("Power Draw  : %.1f W", snap.gpu.power_watts);
            if (snap.gpu.simulated) ImGui::TextDisabled("(Estimated / fallback in VM)");
            ImGui::Spacing();
            float ratio = snap.gpu.vram_total_mb > 0
                ? static_cast<float>(snap.gpu.vram_used_mb) / static_cast<float>(snap.gpu.vram_total_mb)
                : 0.0f;
            char vbuf[64];
            std::snprintf(vbuf, sizeof(vbuf), "VRAM %u / %u MB", snap.gpu.vram_used_mb, snap.gpu.vram_total_mb);
            ImGui::ProgressBar(ratio, ImVec2(-1.0f, 20.0f), vbuf);
            break;
        }
        case ComponentId::Ssd: {
            ImGui::TextWrapped("%s (%s)", snap.ssd.model.c_str(), snap.ssd.device_name.c_str());
            ImGui::Spacing();
            ImGui::Text("Read Speed  : %.1f MB/s", snap.ssd.read_mb_s);
            ImGui::Text("Write Speed : %.1f MB/s", snap.ssd.write_mb_s);
            ImGui::Text("IOPS        : %u", snap.ssd.iops);
            ImGui::Text("Queue Depth : %u", snap.ssd.queue_depth);
            ImGui::Text("Temperature : %.1f C%s", snap.ssd.temp_c, snap.ssd.temp_simulated ? " (est)" : "");
            ImGui::Text("SMART Health: %.0f %%", snap.ssd.health_pct);
            break;
        }
        case ComponentId::Chipset: {
            ImGui::Text("VRM Temp    : %.1f C", snap.chipset.vrm_temp_c);
            ImGui::Text("PCH Temp    : %.1f C", snap.chipset.pch_temp_c);
            ImGui::Text("CPU Fan     : %u RPM", snap.chipset.fan_cpu_rpm);
            ImGui::Text("Case Fan    : %u RPM", snap.chipset.fan_case_rpm);
            ImGui::Text("PCIe Bus    : %.0f %%", snap.chipset.pcie_bus_activity * 100.0f);
            if (snap.chipset.simulated) ImGui::TextDisabled("(Estimated / fallback in VM)");
            break;
        }
        case ComponentId::Motherboard:
        default: {
            ImGui::TextWrapped("Click any component on the 3D motherboard to zoom in and inspect its internal state.");
            ImGui::Separator();
            ImGui::Text("CPU     : %.1f%% | %.1f C", snap.cpu.total_usage_pct, snap.cpu.package_temp_c);
            ImGui::Text("RAM     : %llu / %llu MB",
                        static_cast<unsigned long long>(snap.ram.used_mb),
                        static_cast<unsigned long long>(snap.ram.total_mb));
            ImGui::Text("GPU     : %.1f%% | %.1f C", snap.gpu.usage_pct, snap.gpu.temp_c);
            ImGui::Text("NVMe SSD: R %.0f / W %.0f MB/s", snap.ssd.read_mb_s, snap.ssd.write_mb_s);
            ImGui::Text("VRM/PCH : %.1f C / %.1f C", snap.chipset.vrm_temp_c, snap.chipset.pch_temp_c);
            ImGui::Text("CPU Fan : %u RPM", snap.chipset.fan_cpu_rpm);
            break;
        }
    }

    ImGui::End();

    // --- Bottom Live Event Feed ---
    const float feed_h = 165.0f;
    ImGui::SetNextWindowPos(ImVec2(12.0f, h - feed_h - 12.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w - 24.0f, feed_h), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.84f);
    ImGui::Begin("Live Motherboard Event Feed", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize);

    for (const auto& ev : snap.events) {
        ImGui::TextColored(severity_color(ev.severity), "[%6.1fs] [%s] %s",
                           ev.timestamp_sec, component_name(ev.source), ev.message.c_str());
    }
    ImGui::End();
}

} // namespace mb
