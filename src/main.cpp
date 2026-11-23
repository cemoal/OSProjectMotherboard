#include "core/telemetry.hpp"
#include "scene/motherboard_scene.hpp"
#include "ui/hud.hpp"

#include "imgui.h"
#include "raylib.h"
#include "rlImGui.h"

#include <cstring>

int main(int argc, char** argv) {
    bool force_mock = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--mock") == 0) {
            force_mock = true;
        }
    }

    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT);
    InitWindow(1440, 860, "OSProjectMotherboard — Live 3D Hardware & OS Telemetry");
    SetExitKey(KEY_NULL); // Let ESC return camera to Motherboard Overview
    SetTargetFPS(60);

    rlImGuiSetup(true);

    auto telemetry = mb::create_telemetry_provider(force_mock);
    mb::MotherboardScene scene;
    mb::Hud hud;

    constexpr double kPollInterval = 0.25; // 4 Hz hardware telemetry polling
    double poll_accum = kPollInterval;

    while (!WindowShouldClose()) {
        float dt = GetFrameTime();
        poll_accum += dt;
        if (poll_accum >= kPollInterval) {
            telemetry->poll(poll_accum);
            poll_accum = 0.0;
        }

        const ImGuiIO& io = ImGui::GetIO();
        scene.update(dt, telemetry->snapshot(), io.WantCaptureMouse, io.WantCaptureKeyboard);

        BeginDrawing();
        ClearBackground(Color{11, 15, 22, 255});

        scene.render(telemetry->snapshot());

        rlImGuiBegin();
        hud.render(telemetry->snapshot(), scene, *telemetry);
        rlImGuiEnd();

        EndDrawing();
    }

    rlImGuiShutdown();
    CloseWindow();
    return 0;
}
