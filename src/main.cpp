#include "core/app_data.hpp"
#include "core/recording.hpp"
#include "core/telemetry.hpp"
#include "scene/motherboard_scene.hpp"
#include "telemetry/exe_detail.hpp"
#include "telemetry/mock_provider.hpp"
#include "telemetry/process_usage.hpp"
#include "telemetry/recording_player.hpp"
#include "ui/hud.hpp"
#include "ui/process_panel.hpp"
#include "ui/style.hpp"

#include "imgui.h"
#include "raylib.h"
#include "rlgl.h"
#include "rlImGui.h"

#include <algorithm>
#include <chrono>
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
    std::printf("Kullanım: OSProjectMotherboard [--mock[=profil]] [--gpu=N] [--socket=N] [--view=görünüm] [--exe=ad [--compare=ad | --detail=bölüm]] [--size=GxY] [--shot=dosya.png | --film=klasör --to=görünüm[,görünüm...]]\n"
                "          [--replay=dosya.mbrec [--at=saniye] [--speed=hız]] [--record=dosya.mbrec]\n\n"
                "  --mock     Ölçüm yapmaz, uydurma bir örnek sistemi gösterir. Profiller:\n");
    for (const mb::MockProfile& p : mb::mock_profiles()) std::printf("               %-8s %s\n", p.name, p.description);
    std::printf("  --gpu      Birden fazla GPU varsa gösterilecek olan (0'dan başlar)\n"
                "  --socket   Birden fazla işlemci varsa --view=cpu, core ve ram ile gösterilecek olan (0'dan başlar)\n"
                "  --view     Açılış görünümü: start (exe seçme ekranı), tour1, tour2, tour3 (kısa tur),\n"
                "             board, parts (parçaların adlarıyla), smallpart, cpu, core, alu, adder, register, flipflop, mmu, ram, gpu, unit, disk, journey,\n"
                "             ramchip, rambank, ramcell (belleğin içi), controller, nand, nandblock, nandcell (SSD'nin içi),\n"
                "             bottleneck, bottleneck-nocache, replay (bellekteki ölçümlere geri sarar)\n"
                "  --exe      Açılışta izlenecek exe, örneğin chrome.exe\n"
                "  --compare  --exe ile aynı anda ölçülüp karşılaştırılacak ikinci exe\n"
                "  --detail   --exe ile seçilenin iç ayrıntısını bütün süreçleriyle açar: threads, dlls veya tree\n"
                "  --size     Pencere boyutu, örneğin 1440x860\n"
                "  --shot     Görüntü oturunca ekranı bu dosyaya yazar ve kapanır\n"
                "  --film     Görünümler arasındaki geçişi kare kare bu klasöre yazar ve kapanır (saniyede 30 kare)\n"
                "  --replay   Kaydı açar ve oynatır; --at ile o anda duraklatılmış açılır\n"
                "  --record   Kapanırken bellekteki son ölçümleri bu dosyaya yazar\n");
}

// Same moves as clicking the part
static bool open_view(mb::MotherboardScene& scene, const std::string& view, const mb::SystemSnapshot& snap, int socket) {
    using mb::ComponentId;
    if (socket > 0) scene.focus_socket(socket);
    int first_core = 0;
    for (size_t i = snap.cpu.cores.size(); i-- > 0;) {
        if (snap.cpu.cores[i].socket == scene.active_socket()) first_core = static_cast<int>(i);
    }
    if (view.rfind("ram", 0) == 0 && view.size() == 4) scene.focus_ram_slot(view[3] - '0', snap);
    else if (view.rfind("gpu", 0) == 0 && view.size() == 4) scene.request_gpu(view[3] - '0');
    else if (view.rfind("cpu", 0) == 0 && view.size() == 4) scene.focus_socket(view[3] - '0');
    else if (view == "alu") scene.focus_alu_internals();
    else if (view == "register") scene.focus_register_internals();
    else if (view == "adder") scene.focus_full_adder(1);
    else if (view == "flipflop") scene.focus_flip_flop(0, 0);
    else if (view == "mmu") scene.focus_mmu_internals(snap);
    else if (view == "board") scene.focus_component(ComponentId::Motherboard);
    else if (view == "cpu") scene.focus_component(ComponentId::Cpu);
    else if (view == "core") scene.focus_cpu_core(first_core);
    else if (view == "ram") scene.focus_component(ComponentId::Ram);
    else if (view == "gpu") scene.focus_component(ComponentId::Gpu);
    else if (view == "unit") scene.focus_gpu_sm(0);
    else if (view == "parts") {
        scene.show_part_names(true);
        scene.focus_component(ComponentId::Motherboard);
    }
    else if (view == "smallpart") scene.focus_component(ComponentId::SmallChip);
    else if (view == "ramchip") scene.focus_inside(ComponentId::RamChip);
    else if (view == "rambank") scene.focus_inside(ComponentId::RamBank);
    else if (view == "ramcell") scene.focus_inside(ComponentId::RamCell);
    else if (view == "controller" || view == "nand" || view == "nandblock" || view == "nandcell") {
        int drive = mb::system_drive_index(snap.ssd);
        for (size_t i = 0; i < snap.ssd.drives.size() && !scene.drive_opens(snap, drive); ++i) drive = static_cast<int>(i);
        scene.focus_ssd(drive);
        scene.focus_inside(view == "controller" ? ComponentId::SsdController : view == "nand" ? ComponentId::SsdNand : view == "nandblock" ? ComponentId::SsdBlock : ComponentId::SsdCell);
    }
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
    int gpu_index = -1, socket = 0, width = 1440, height = 860;
    std::string mock_profile, view, exe, compare, detail, shot, film, film_views, replay_file, record_file;
    double replay_at = -1.0;
    float replay_speed = 0.0f;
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
        } else if (arg.rfind("--socket=", 0) == 0) {
            socket = std::atoi(arg.c_str() + 9);
        } else if (arg.rfind("--view=", 0) == 0) {
            view = arg.substr(7);
        } else if (arg.rfind("--exe=", 0) == 0) {
            exe = arg.substr(6);
        } else if (arg.rfind("--compare=", 0) == 0) {
            compare = arg.substr(10);
        } else if (arg.rfind("--detail=", 0) == 0) {
            detail = arg.substr(9);
            if (detail != "threads" && detail != "dlls" && detail != "tree") {
                print_usage();
                return 2;
            }
        } else if (arg.rfind("--size=", 0) == 0) {
            if (std::sscanf(arg.c_str() + 7, "%dx%d", &width, &height) != 2 || width < 640 || height < 400) {
                print_usage();
                return 2;
            }
        } else if (arg.rfind("--shot=", 0) == 0) {
            shot = arg.substr(7);
        } else if (arg.rfind("--film=", 0) == 0) {
            film = arg.substr(7);
        } else if (arg.rfind("--to=", 0) == 0) {
            film_views = arg.substr(5);
        } else if (arg.rfind("--replay=", 0) == 0) {
            replay_file = arg.substr(9);
        } else if (arg.rfind("--record=", 0) == 0) {
            record_file = arg.substr(9);
        } else if (arg.rfind("--at=", 0) == 0) {
            replay_at = std::max(0.0, std::atof(arg.c_str() + 5));
        } else if (arg.rfind("--speed=", 0) == 0) {
            replay_speed = std::clamp(static_cast<float>(std::atof(arg.c_str() + 8)), 0.1f, 4.0f);
        } else {
            print_usage();
            return arg == "--help" ? 0 : 2;
        }
    }

#if defined(__linux__)
    prefer_gpu_on_wsl();
#endif
    // A screenshot run never shows its window, so it cannot cover what the user is doing
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT | (shot.empty() && film.empty() ? 0 : FLAG_WINDOW_HIDDEN | FLAG_WINDOW_UNFOCUSED));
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
    mb::ExeDetailTracker exe_detail(force_mock);
    mb::ProcessPanel process_panel;

    // The last minutes are always kept in memory. A recording on screen has its own panel, so the live
    // choice of exe goes on being measured and recorded behind it.
    mb::Recorder recorder;
    std::unique_ptr<mb::RecordingPlayer> player;
    mb::ProcessPanel replay_panel;
    mb::ReplayUi replay;

    auto same_machine = [](const mb::SystemSnapshot& a, const mb::SystemSnapshot& b) {
        return a.backend_name == b.backend_name && a.board_name == b.board_name && a.cpu.model == b.cpu.model &&
               a.cpu.cores.size() == b.cpu.cores.size() && a.gpus.size() == b.gpus.size() &&
               a.ssd.drives.size() == b.ssd.drives.size() && a.ram.slots.size() == b.ram.slots.size();
    };
    auto show_source = [&](const mb::SystemSnapshot& from, const mb::SystemSnapshot& to) {
        scene.stop_process_lifecycle();
        if (!same_machine(from, to)) scene.reset_view();
        scene.skip_launches(to);
        scene.set_highlighted_process(-1);
        scene.set_replaying(player != nullptr);
        replay.player = player.get();
        replay.message.clear();
    };
    auto start_replay = [&](mb::Recording rec, const std::string& file) {
        auto next = mb::RecordingPlayer::create(std::move(rec), file);
        if (!next) return false;
        const mb::SystemSnapshot before = player ? player->snapshot() : telemetry->snapshot();
        player = std::move(next);
        replay_panel = {};
        show_source(before, player->snapshot());
        return true;
    };
    auto open_file = [&](const std::string& path) {
        mb::Recording rec;
        std::string error;
        if (mb::load_recording(path, rec, error) && !start_replay(std::move(rec), path)) error = "Kayıt dosyası bozuk veya eksik";
        replay.message = error;
        return error.empty();
    };

    constexpr double kPollInterval = 0.25; // 4 Hz hardware telemetry polling
    double poll_accum = kPollInterval;

    // The hardware list arrives a few seconds after the start under WSL, so --view and --shot wait for it
    const double settle = GetTime() + (force_mock || !replay_file.empty() ? 0.5 : 9.0);
    int frames = 0;
    if (view.empty() && gpu_index >= 0) view = "gpu";
    // Whoever says on the command line what to show is not asked. Hidden runs never count as a seen tour.
    const bool asked_for_nothing = view.empty() && exe.empty() && replay_file.empty() && shot.empty() && film.empty();
    if (asked_for_nothing || view == "start") hud.open_start_screen(asked_for_nothing && !mb::tour_seen(), true);
    if (view == "start") view.clear();
    auto show_view = [&](const std::string& name, const mb::SystemSnapshot& snap) {
        if (name == "start") {
            hud.open_start_screen(false);
        } else if (name.size() == 5 && name.rfind("tour", 0) == 0 && name[4] >= '1' && name[4] <= '3') {
            hud.start_tour(name[4] - '1');
        } else {
            hud.close_start_screen();
            return open_view(scene, name, snap, socket);
        }
        return true;
    };
    // Late enough for the camera to arrive; without caches the queue at the memory path shows early
    const double shot_delay = view == "journey" ? 14.0 : view == "bottleneck-nocache" ? 2.6 : !compare.empty() ? 12.0 : !detail.empty() ? 9.0 : 5.0;
    bool view_opened = view.empty() && exe.empty();

    if (!replay_file.empty()) {
        if (!open_file(replay_file)) {
            std::fprintf(stderr, "%s: %s\n", replay.message.c_str(), replay_file.c_str());
        } else {
            if (replay_speed > 0.0f) player->set_speed(replay_speed);
            if (replay_at >= 0.0) player->seek(replay_at);
            else player->set_playing(true);
        }
    }

    // A film moves on by one picture at a time, however long it takes to write each of them
    constexpr int kFilmFrames = 32;
    int film_frame = -1;

    while (!WindowShouldClose()) {
        if (!view_opened && frames++ > 2 && GetTime() > settle) {
            view_opened = true;
            mb::ITelemetryProvider& shown = player ? static_cast<mb::ITelemetryProvider&>(*player) : *telemetry;
            if (gpu_index >= 0) shown.select_gpu(gpu_index);
            if (!exe.empty()) {
                const int row = mb::MotherboardScene::resolve_process_index(shown.snapshot().ram, 0, exe);
                if (row >= 0) {
                    if (scene.lifecycle().active) scene.stop_process_lifecycle(); // An exe that opened meanwhile was being traced
                    scene.set_highlighted_process(row);
                } else std::fprintf(stderr, "Çalışan exe bulunamadı: %s\n", exe.c_str());
                if (!compare.empty() && player) {
                    std::fprintf(stderr, "Kayıtta karşılaştırma yok: kayıt tek exe'nin ölçümünü tutar\n");
                } else if (!compare.empty() && row >= 0) {
                    process_panel.capture_selection(shown.snapshot(), scene);
                    const int other = mb::MotherboardScene::resolve_process_index(shown.snapshot().ram, 0, compare);
                    if (!process_panel.compare_with(other, shown.snapshot(), scene)) {
                        std::fprintf(stderr, "Karşılaştırılacak başka çalışan exe bulunamadı: %s\n", compare.c_str());
                    }
                }
            }
            if (!detail.empty()) {
                if (!player && compare.empty()) { // Browsers and the like spread their work over many processes
                    process_panel.capture_selection(shown.snapshot(), scene);
                    process_panel.count_all_processes();
                }
                (player ? replay_panel : process_panel).detail_panel().open(
                    detail == "threads" ? mb::DetailPart::Threads : detail == "dlls" ? mb::DetailPart::Modules : mb::DetailPart::Tree);
            }
            if (view == "replay") replay.enter = true; // Same as the button in the status line
            else if (!view.empty() && !show_view(view, shown.snapshot())) std::fprintf(stderr, "Bilinmeyen görünüm: %s\n", view.c_str());
        }
        if (!film.empty() && (film_frame >= 0 || GetTime() > settle + shot_delay) && ++film_frame % kFilmFrames == 0) {
            if (film_views.empty()) break;
            const size_t comma = std::min(film_views.find(','), film_views.size());
            const std::string next = film_views.substr(0, comma);
            film_views.erase(0, comma + 1);
            if (!show_view(next, player ? player->snapshot() : telemetry->snapshot())) std::fprintf(stderr, "Bilinmeyen görünüm: %s\n", next.c_str());
        }
        float dt = film_frame >= 0 ? 1.0f / 30.0f : GetFrameTime();
        poll_accum += dt;
        if (poll_accum >= kPollInterval) {
            telemetry->poll(poll_accum);
            hud.record_sample(telemetry->snapshot());
            if (!player) process_panel.restore_selection(telemetry->snapshot(), scene);
            using namespace std::chrono;
            recorder.push(duration<double>(steady_clock::now().time_since_epoch()).count(),
                          duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count(),
                          telemetry->snapshot(), process_usage.usage());
            poll_accum = 0.0;
        }
        if (player) {
            player->poll(std::min(dt, 0.1f)); // After a hitch the picture goes on instead of skipping ahead
            if (player->take_jumped()) {
                // Launches that lie behind the new position start nothing; those ahead do when playing gets there
                scene.skip_launches(player->snapshot());
                if (scene.lifecycle().active && scene.lifecycle().auto_started) scene.stop_process_lifecycle();
            }
            if (player->take_changed()) {
                replay_panel.follow_recording(player->usage());
                replay_panel.restore_selection(player->snapshot(), scene);
            }
            hud.load_history(*player);
        }

        mb::ITelemetryProvider& source = player ? static_cast<mb::ITelemetryProvider&>(*player) : *telemetry;
        mb::ProcessPanel& panel = player ? replay_panel : process_panel;
        const mb::ProcessUsage usage = player ? player->usage() : process_usage.usage();
        const mb::SystemSnapshot& snap = source.snapshot();
        replay.recorded_sec = recorder.duration();
        replay.mock = snap.gpu.simulated || usage.simulated || snap.backend_name.rfind("Simülasyon", 0) == 0;

        const ImGuiIO& io = ImGui::GetIO();
        scene.set_process_usage(usage);
        if (!player) process_panel.record(usage);
        else replay_panel.show_samples(&player->usage_samples());
        // A recording holds one exe only. The live comparison goes on behind it.
        const bool comparing = !player && process_panel.comparing();
        const mb::ExeComparison comparison = comparing ? process_usage.comparison() : mb::ExeComparison{};
        scene.set_comparison(comparing ? &comparison : nullptr);
        panel.show_comparison(comparing ? &comparison : nullptr);
        scene.set_time_scale(!player ? 1.0f : player->playing() ? std::min(player->speed(), 2.0f) : 0.0f);
        hud.advance(dt);
        scene.set_view_area(hud.free_area(scene, player != nullptr));
        const bool start_shown = hud.start_screen_shown(); // The board is only a picture then
        scene.update(dt, snap, io.WantCaptureMouse || start_shown,
                     io.WantCaptureKeyboard || mb::ui::popup_open() || start_shown || (hud.guiding() && IsKeyPressed(KEY_ESCAPE)));
        if (const int gpu = scene.take_gpu_request(); gpu >= 0) source.select_gpu(gpu);

        const std::shared_ptr<const mb::ExeDetail> inside = exe_detail.detail();
        panel.detail_panel().begin_frame(inside.get());

        BeginDrawing();
        ClearBackground(Color{17, 17, 16, 255});

        scene.render(snap);
        scene.render_overlay_labels(snap);

        rlImGuiBegin();
        hud.render(snap, scene, source, panel, usage, replay);
        rlImGuiEnd();

        panel.capture_selection(snap, scene);
        if (!player) {
            const auto [first, second] = process_panel.measured();
            process_usage.select(first, second);
            if (process_panel.take_restart()) process_usage.restart();
        }
        // Nothing is read for a closed section, a hidden panel, a recording or a minimized window
        exe_detail.watch(process_panel.target(), player || IsWindowMinimized() ? mb::DetailPart::None : process_panel.detail_panel().visible_part());
        scene.set_exe_pinned(panel.pinned() || hud.guiding());

        if (film_frame >= 0) {
            rlDrawRenderBatchActive();
            Image image = LoadImageFromScreen();
            const bool saved = ExportImage(image, TextFormat("%s/%03d.png", film.c_str(), film_frame));
            UnloadImage(image);
            if (!saved) {
                std::fprintf(stderr, "Görüntü yazılamadı: %s\n", film.c_str());
                break;
            }
        }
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

        // Last in the frame: these replace the data everything above was drawn from
        if (replay.save && player) {
            std::string error;
            const std::string path = mb::new_recording_path(player->recording().frames.front().wall_ms);
            if (path.empty()) error = "Kayıt klasörü bulunamadı";
            else mb::save_recording(player->recording(), path, error);
            replay.message = error.empty() ? "Kaydedildi: " + path : error;
        }
        if (!replay.open.empty()) {
            open_file(std::string(replay.open));
        } else if (replay.leave && player) {
            const mb::SystemSnapshot before = player->snapshot();
            player.reset();
            show_source(before, telemetry->snapshot());
            process_panel.restore_selection(telemetry->snapshot(), scene);
        } else if (replay.enter && !player && start_replay(recorder.copy(), "")) {
            // Begin at the newest launch, otherwise with the last half minute
            const double back = player->launches().empty() ? player->duration() - 30.0 : player->launches().back().t - 0.6;
            player->seek(back);
            player->set_playing(true);
        }
        replay.clear_requests();
    }

    if (!record_file.empty()) {
        std::string error;
        if (!mb::save_recording(recorder.copy(), record_file, error)) std::fprintf(stderr, "%s\n", error.c_str());
    }

    scene_owner.reset(); // Its font and shader must go while the window still exists
    rlImGuiShutdown();
    CloseWindow();
    return 0;
}
