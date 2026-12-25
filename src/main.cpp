#include "core/telemetry.hpp"
#include "scene/motherboard_scene.hpp"
#include "telemetry/mock_provider.hpp"
#include "telemetry/process_usage.hpp"
#include "ui/hud.hpp"
#include "ui/process_panel.hpp"

#include "imgui.h"
#include "raylib.h"
#include "rlgl.h"
#include "rlImGui.h"

#include <cstdio>
#include <memory>
#include <string>
#include <cstdlib>
#if defined(__linux__)
#include <unistd.h>
#endif

#if defined(__linux__)
// Under WSL, Mesa can pick the software renderer (llvmpipe), which draws the scene with every CPU
// core. Ask for its Direct3D 12 driver when WSL offers the Windows GPU. A driver chosen by the user wins.
static void prefer_gpu_on_wsl() {
    const char* software = std::getenv("LIBGL_ALWAYS_SOFTWARE");
    if (software && software[0] != '\0') return;
    if (access("/dev/dxg", R_OK | W_OK) != 0 || access("/usr/lib/wsl/lib/libd3d12.so", R_OK) != 0) return;
    setenv("GALLIUM_DRIVER", "d3d12", 0);
}
#endif

static void print_usage() {
    std::printf("Kullanım: OSProjectMotherboard [--mock[=profil]] [--gpu=N] [--view=görünüm] [--exe=ad] [--size=GxY] [--shot=dosya.png]\n\n"
                "  --mock     Ölçüm yapmaz, uydurma bir örnek sistemi gösterir. Profiller:\n");
    for (const mb::MockProfile& p : mb::mock_profiles()) std::printf("               %-8s %s\n", p.name, p.description);
    std::printf("  --gpu      Birden fazla GPU varsa gösterilecek olan (0'dan başlar)\n"
                "  --view     Açılış görünümü: board, cpu, core, ram, gpu, unit, disk, journey,\n"
                "             bottleneck, bottleneck-nocache\n"
                "  --exe      Açılışta izlenecek exe, örneğin chrome.exe\n"
                "  --size     Pencere boyutu, örneğin 1440x860\n"
                "  --shot     Görüntü oturunca ekranı bu dosyaya yazar ve kapanır\n");
}

// Same moves as clicking the part
static bool open_view(mb::MotherboardScene& scene, const std::string& view, const mb::SystemSnapshot& snap) {
    using mb::ComponentId;
    if (view == "board") scene.focus_component(ComponentId::Motherboard);
    else if (view == "cpu") scene.focus_component(ComponentId::Cpu);
    else if (view == "core") scene.focus_cpu_core(0);
    else if (view == "ram") scene.focus_component(ComponentId::Ram);
    else if (view == "gpu") scene.focus_component(ComponentId::Gpu);
    else if (view == "unit") scene.focus_gpu_sm(0);
    else if (view == "disk") scene.focus_ssd(mb::system_drive_index(snap.ssd));
    else if (view == "bottleneck" || view == "bottleneck-nocache") {
        scene.focus_memory_path();
        scene.memory_path_mut().set_caches(view == "bottleneck");
    }
    else if (view == "journey") scene.start_process_lifecycle("blender.exe", 0, 2400, true, false, snap); // Example, not measured
    else return false;
    return true;
}

int main(int argc, char** argv) {
    bool force_mock = false;
    int gpu_index = -1, width = 1440, height = 860;
    std::string mock_profile, view, exe, shot;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--mock") {
            force_mock = true;
        } else if (arg.rfind("--mock=", 0) == 0) {
            force_mock = true;
            mock_profile = arg.substr(7);
            bool found = false;
            for (const mb::MockProfile& p : mb::mock_profiles()) found = found || mock_profile == p.name;
            if (!found) {
                std::fprintf(stderr, "Bilinmeyen profil: %s\n", mock_profile.c_str());
                print_usage();
                return 2;
            }
        } else if (arg.rfind("--gpu=", 0) == 0) {
            gpu_index = std::atoi(arg.c_str() + 6);
        } else if (arg.rfind("--view=", 0) == 0) {
            view = arg.substr(7);
        } else if (arg.rfind("--exe=", 0) == 0) {
            exe = arg.substr(6);
        } else if (arg.rfind("--size=", 0) == 0) {
            if (std::sscanf(arg.c_str() + 7, "%dx%d", &width, &height) != 2 || width < 640 || height < 400) {
                print_usage();
                return 2;
            }
        } else if (arg.rfind("--shot=", 0) == 0) {
            shot = arg.substr(7);
        } else {
            print_usage();
            return arg == "--help" ? 0 : 2;
        }
    }

#if defined(__linux__)
    prefer_gpu_on_wsl();
#endif
    // A screenshot run never shows its window, so it cannot cover what the user is doing
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT | (shot.empty() ? 0 : FLAG_WINDOW_HIDDEN | FLAG_WINDOW_UNFOCUSED));
    InitWindow(width, height, "OSProjectMotherboard");
    SetExitKey(KEY_NULL); // Let ESC return camera to Motherboard Overview
    SetTargetFPS(60);

    rlImGuiSetup(true);

    auto telemetry = mb::create_telemetry_provider(force_mock, mock_profile);
    auto scene_owner = std::make_unique<mb::MotherboardScene>();
    mb::MotherboardScene& scene = *scene_owner;
    scene.init_resources();
    mb::Hud hud;
    hud.setup_theme_and_fonts();
    mb::ProcessUsageTracker process_usage(force_mock, !telemetry->snapshot().gpus.empty());
    mb::ProcessPanel process_panel;

    constexpr double kPollInterval = 0.25; // 4 Hz hardware telemetry polling
    double poll_accum = kPollInterval;

    // The hardware list arrives a few seconds after the start under WSL, so --view and --shot wait for it
    const double settle = GetTime() + (force_mock ? 0.5 : 9.0);
    int frames = 0;
    if (view.empty() && gpu_index >= 0) view = "gpu";
    // Late enough for the camera to arrive; without caches the queue at the memory path shows early
    const double shot_delay = view == "journey" ? 14.0 : view == "bottleneck-nocache" ? 2.6 : 5.0;
    bool view_opened = view.empty() && exe.empty();

    while (!WindowShouldClose()) {
        if (!view_opened && frames++ > 2 && GetTime() > settle) {
            view_opened = true;
            if (gpu_index >= 0) telemetry->select_gpu(gpu_index);
            if (!exe.empty()) {
                const int row = mb::MotherboardScene::resolve_process_index(telemetry->snapshot().ram, 0, exe);
                if (row >= 0) scene.set_highlighted_process(row);
                else std::fprintf(stderr, "Çalışan exe bulunamadı: %s\n", exe.c_str());
            }
            if (!view.empty() && !open_view(scene, view, telemetry->snapshot())) std::fprintf(stderr, "Bilinmeyen görünüm: %s\n", view.c_str());
        }
        float dt = GetFrameTime();
        poll_accum += dt;
        if (poll_accum >= kPollInterval) {
            telemetry->poll(poll_accum);
            hud.record_sample(telemetry->snapshot());
            process_panel.restore_selection(telemetry->snapshot(), scene);
            poll_accum = 0.0;
        }

        const ImGuiIO& io = ImGui::GetIO();
        scene.set_process_usage(process_usage.usage());
        scene.set_view_area(hud.free_area(scene));
        scene.update(dt, telemetry->snapshot(), io.WantCaptureMouse, io.WantCaptureKeyboard);

        BeginDrawing();
        ClearBackground(Color{17, 17, 16, 255});

        scene.render(telemetry->snapshot());
        scene.render_overlay_labels(telemetry->snapshot());

        rlImGuiBegin();
        hud.render(telemetry->snapshot(), scene, *telemetry, process_panel, process_usage.usage());
        rlImGuiEnd();

        process_panel.capture_selection(telemetry->snapshot(), scene);
        process_usage.select(process_panel.target());
        scene.set_exe_pinned(process_panel.pinned());

        if (!shot.empty() && GetTime() > settle + shot_delay) {
            rlDrawRenderBatchActive();
            Image image = LoadImageFromScreen();
            const bool saved = ExportImage(image, shot.c_str());
            UnloadImage(image);
            EndDrawing();
            if (!saved) std::fprintf(stderr, "Görüntü yazılamadı: %s\n", shot.c_str());
            break;
        }
        EndDrawing();
    }

    scene_owner.reset(); // Its font and shader must go while the window still exists
    rlImGuiShutdown();
    CloseWindow();
    return 0;
}
