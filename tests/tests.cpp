// Tests of the logic that needs no window. Run one group with "mb_tests <group>", all of them without arguments.
#include "core/app_data.hpp"
#include "core/brands.hpp"
#include "core/exe_list.hpp"
#include "core/part_notes.hpp"
#include "core/exe_detail.hpp"
#include "core/process_diff.hpp"
#include "core/recording.hpp"
#include "core/sockets.hpp"
#include "scene/board_layout.hpp"
#include "scene/gpu_layout.hpp"
#include "scene/motherboard_scene.hpp"
#include "scene/view_switch.hpp"
#include "core/usage_history.hpp"
#include "telemetry/background_provider.hpp"
#include "telemetry/linux_sensors.hpp"
#include "telemetry/exe_detail.hpp"
#include "telemetry/mock_provider.hpp"
#include "telemetry/process_usage.hpp"
#include "telemetry/recording_player.hpp"
#include "ui/process_panel.hpp"
#include "ui/replay_bar.hpp"
#include "ui/start_screen.hpp"
#include "ui/tour.hpp"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <thread>

#if defined(_WIN32)
#include <process.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

using namespace mb;

#if defined(__linux__)
namespace mb {
std::unique_ptr<IProcessUsageBackend> create_procfs_backend_for_test();
std::unique_ptr<IExeDetailBackend> create_procfs_detail_backend_for_test();
}
#endif

namespace {

int g_failed = 0, g_checked = 0;

void check(bool ok, const char* what, int line, const std::string& detail = {}) {
    ++g_checked;
    if (ok) return;
    ++g_failed;
    std::printf("  FAILED line %d: %s %s\n", line, what, detail.c_str());
    // On GitHub also as a note on the run's page, which can be read without signing in
    if (std::getenv("GITHUB_ACTIONS")) std::printf("::error file=tests/tests.cpp,line=%d::%s %s\n", line, what, detail.c_str());
}
#define CHECK(x) check((x), #x, __LINE__)
#define CHECK_IN(x, detail) check((x), #x, __LINE__, detail)

bool near(double a, double b, double tolerance = 0.01) { return std::abs(a - b) <= tolerance; }

ProcessUsage sample_usage(const std::string& name, uint32_t pid, float cpu) {
    ProcessUsage u;
    u.name = name;
    u.pid = pid;
    u.alive = true;
    u.process_count = 1;
    u.sample_seq = 5;
    u.cpu_pct = {true, cpu};
    u.ram_mb = {true, 300.0f};
    u.read_mb_s = {true, 0.0f};  // A measured zero ...
    u.write_mb_s = {false, 0.0f}; // ... is not the same as a value that could not be read
    u.gpu_engines.graphics = {true, 12.0f};
    return u;
}

// A session on an example machine, one sample every 0.25 s; chrome.exe opens in the middle
Recording make_recording(const std::string& profile, int samples, Recorder& recorder) {
    MockTelemetryProvider mock(profile);
    for (int i = 0; i < samples; ++i) {
        if (i == samples / 2) mock.trigger_demo_spike(ComponentId::Motherboard);
        mock.poll(0.25);
        recorder.push(100.0 + 0.25 * i, 1766662000000 + 250 * i, mock.snapshot(), sample_usage("chrome.exe", 4120, static_cast<float>(i)));
    }
    return recorder.copy();
}
Recording make_recording(const std::string& profile, int samples) {
    Recorder r;
    return make_recording(profile, samples, r);
}

std::string encode_all(const SystemSnapshot& s, const ProcessUsage& u) {
    std::string all;
    for (size_t i = 0; i < kRecordParts; ++i) all += encode_part(static_cast<RecordPart>(i), s, u);
    return all;
}

struct TempFile {
    std::filesystem::path path;
    explicit TempFile(const char* name) {
        path = std::filesystem::temp_directory_path() / (std::string("mb_test_") + std::to_string(std::random_device{}()) + name);
    }
    ~TempFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
    std::string str() const { // UTF-8, as the app uses it
        const std::u8string s = path.u8string();
        return {s.begin(), s.end()};
    }
};

std::string read_file(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

void test_recording() {
    for (const MockProfile& p : mock_profiles()) {
        const std::string name = p.name;
        MockTelemetryProvider mock(name);
        mock.poll(0.25);
        const ProcessUsage usage = sample_usage("chrome.exe", 4120, 7.5f);

        // Nothing is lost on the way through the file format
        SystemSnapshot s;
        ProcessUsage u;
        for (size_t i = 0; i < kRecordParts; ++i) {
            const RecordPart part = static_cast<RecordPart>(i);
            CHECK_IN(decode_part(part, encode_part(part, mock.snapshot(), usage), s, u), name);
        }
        CHECK_IN(encode_all(s, u) == encode_all(mock.snapshot(), usage), name);
        CHECK(u.read_mb_s.valid && !u.write_mb_s.valid);
    }

    const Recording rec = make_recording("amd", 24);
    TempFile file("round.mbrec");
    std::string error;
    CHECK(save_recording(rec, file.str(), error));
    Recording back;
    CHECK_IN(load_recording(file.str(), back, error), error);
    CHECK(back.frames.size() == rec.frames.size());
    CHECK(near(back.duration(), rec.duration(), 1e-9));
    for (size_t i = 0; i < back.frames.size() && i < rec.frames.size(); ++i) {
        for (size_t k = 0; k < kRecordParts; ++k) CHECK(*back.frames[i].parts[k] == *rec.frames[i].parts[k]);
    }

    // Damaged and foreign files are refused, whatever the damage is
    const std::string good = read_file(file.path);
    TempFile bad("bad.mbrec");
    auto loads = [&](const std::string& data) {
        std::ofstream(bad.path, std::ios::binary | std::ios::trunc) << data;
        Recording r;
        const bool ok = load_recording(bad.str(), r, error);
        if (ok) CHECK(RecordingPlayer::create(r) != nullptr); // What is accepted must also play
        return ok;
    };
    CHECK(!loads(""));
    CHECK(!loads("PNG"));
    CHECK(!loads(good.substr(0, good.size() / 2)));
    CHECK(!loads(good.substr(0, good.size() - 1)));
    CHECK(!loads(good + "x"));
    std::string newer = good;
    newer[8] = 99;
    CHECK(!loads(newer));
    CHECK(error.find("sürüm") != std::string::npos);

    // Recordings from before the processor sockets still open: their hardware part ends earlier
    {
        MockTelemetryProvider dual("dual"), single("amd");
        dual.poll(0.25);
        single.poll(0.25);
        SystemSnapshot s;
        ProcessUsage u;
        CHECK(decode_part(RecordPart::Hardware, encode_part(RecordPart::Hardware, dual.snapshot(), {}), s, u));
        CHECK(s.cpu.sockets == 2 && s.cpu.cores.back().socket == 1 && s.ram.slots.back().socket == 1);
        std::string old = encode_part(RecordPart::Hardware, single.snapshot(), {});
        const size_t added = 4 + 1 + 4 + 4 * single.snapshot().cpu.cores.size() + 4 + 4 * single.snapshot().ram.slots.size() +
                             4 + 4 * single.snapshot().gpus.size() +
                             6 + single.snapshot().audio_chip.size() + single.snapshot().lan_chip.size() + single.snapshot().wlan_chip.size() +
                             4 + 2 * single.snapshot().gpus.size() + [&] { size_t n = 0; for (const GpuState& g : single.snapshot().gpus) n += g.card_maker.size(); return n; }();
        old.resize(old.size() - added);
        CHECK(decode_part(RecordPart::Hardware, old, s, u));
        CHECK(s.audio_chip.empty() && s.lan_chip.empty());
        CHECK(s.cpu.sockets == 1 && s.cpu.cores.size() == 32 && s.cpu.cores.back().socket == 0 && s.ssd.drives.size() == 2);
        // Values from before the host link: what WSL's virtual machine counted is not passed off as Windows' own
        SystemSnapshot wsl = single.snapshot();
        wsl.backend_name = "Linux WSL2 + Windows Host Telemetry";
        wsl.host_link = HostLink::Lost;
        wsl.cpu.ready_threads = 7;
        const std::string values = encode_part(RecordPart::Values, wsl, {});
        CHECK(decode_part(RecordPart::Hardware, encode_part(RecordPart::Hardware, wsl, {}), s, u));
        CHECK(decode_part(RecordPart::Values, values, s, u));
        CHECK(s.host_link == HostLink::Lost && s.cpu.ready_threads == 7 && s.cpu.os_counters_known);
        // Values from before unread sensors were left out: an estimate came with a mark and is dropped now
        const size_t version4 = 4 + 6 * wsl.cpu.cores.size() + 11 * 5;
        CHECK(decode_part(RecordPart::Values, values.substr(0, values.size() - version4), s, u));
        CHECK(s.host_link == HostLink::Lost && s.cpu.ready_threads == 7 && s.cpu.temp_c.valid && !s.cpu.cores[0].temp_c.valid);
        CHECK(!s.cpu.cores[0].iowait_pct.valid && !s.chipset.vrm_temp_c.valid && !s.ram.hard_faults_per_sec.valid && !u.threads.valid);
        wsl.cpu.temp_c.valid = wsl.cpu.cores[0].freq_mhz.valid = false; // Written like the old mark "estimated"
        const std::string estimated = encode_part(RecordPart::Values, wsl, {});
        CHECK(decode_part(RecordPart::Values, estimated.substr(0, estimated.size() - version4), s, u));
        CHECK(!s.cpu.temp_c.valid && !s.cpu.cores[0].freq_mhz.valid && s.cpu.cores[1].freq_mhz.valid);
        CHECK(decode_part(RecordPart::Values, values.substr(0, values.size() - version4 - 7), s, u));
        CHECK(s.host_link == HostLink::Live && s.cpu.ready_threads == -1 && !s.cpu.os_counters_known && !s.cpu.queue_known);

        std::string first_version = good;
        first_version[8] = 1;
        CHECK(loads(first_version));
    }
    std::mt19937 rng(7);
    for (int i = 0; i < 400; ++i) {
        std::string broken = good;
        for (int k = 0; k < 3; ++k) broken[rng() % broken.size()] = static_cast<char>(rng());
        loads(broken); // Must neither crash nor hang
    }

    // The folder in the user's local data: names follow the clock and never replace an older recording
    TempFile home("home");
#if defined(_WIN32)
    _putenv_s("LOCALAPPDATA", home.str().c_str());
#else
    setenv("XDG_DATA_HOME", home.str().c_str(), 1);
#endif
    CHECK(list_recordings().empty());
    const std::string first = new_recording_path(rec.frames.front().wall_ms);
    CHECK(save_recording(rec, first, error));
    const std::string second = new_recording_path(rec.frames.front().wall_ms);
    CHECK(second != first && save_recording(rec, second, error));
    CHECK(list_recordings().size() == 2 && list_recordings()[1].path.size() == first.size());
    CHECK(!save_recording({}, first, error));
    std::error_code ec;
    std::filesystem::remove_all(home.path, ec);

    // Memory stays bounded by time and by size, and the byte count matches what is held
    Recorder by_time(5.0);
    make_recording("nvidia", 60, by_time);
    CHECK(by_time.duration() <= 5.0 && by_time.duration() > 4.0);
    Recorder by_size(600.0, 60000);
    const Recording small = make_recording("nvidia", 200, by_size);
    CHECK(by_size.bytes() <= 60000 && by_size.frame_count() > 5);
    size_t held = 0;
    const RecordedFrame* last = nullptr;
    for (const RecordedFrame& f : small.frames) {
        held += sizeof(RecordedFrame);
        for (size_t k = 0; k < kRecordParts; ++k) held += last && last->parts[k] == f.parts[k] ? 0 : f.parts[k]->size();
        last = &f;
    }
    CHECK(held == by_size.bytes());

    // A long, busy process list: ten minutes have to fit, at a cost nobody notices
    MockTelemetryProvider mock("server");
    mock.poll(0.25);
    SystemSnapshot busy = mock.snapshot();
    for (uint32_t i = 0; i < 400; ++i) busy.ram.processes.push_back({10000 + i, "ornek_surec_" + std::to_string(i) + ".exe", 50, {}, -1, 0, 0, 0, 0});
    Recorder full;
    const auto start = std::chrono::steady_clock::now();
    constexpr int kPolls = 2400;
    for (int i = 0; i < kPolls; ++i) {
        for (size_t c = 0; c < busy.cpu.cores.size(); ++c) busy.cpu.cores[c].usage_pct = static_cast<float>((i * 7 + c) % 100);
        if (i % 4 == 0) busy.ram.processes[20].rss_mb = 50u + static_cast<uint64_t>(i);
        full.push(0.25 * i, 0, busy, {});
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / kPolls;
    std::printf("  10 min, 128 threads, 408 processes: %.1f MB, %.3f ms per poll\n", static_cast<double>(full.bytes()) / 1048576.0, ms);
    CHECK(full.bytes() <= Recorder::kMaxBytes);
    CHECK(full.duration() > 590.0);
}

void test_player() {
    auto p = RecordingPlayer::create(make_recording("intel", 40));
    CHECK(p != nullptr);
    if (!p) return;
    CHECK(near(p->duration(), 9.75));
    CHECK(p->snapshot().cpu.model.find("14900K") != std::string::npos); // The recorded machine, not this one
    CHECK(p->snapshot().gpu.vendor == GpuVendor::Intel);
    CHECK(p->snapshot().ram.blocks.size() == 128);

    // Between two samples the values stay exactly as recorded
    p->set_speed(0.1f);
    p->set_playing(true);
    const float before = p->usage().cpu_pct.value;
    p->poll(1.0); // 0.1 s of the recording
    CHECK(near(p->time(), 0.1));
    CHECK(p->sample() == 0 && p->usage().cpu_pct.value == before);
    CHECK(near(p->sample_age(), 0.1));
    p->poll(1.6);
    CHECK(p->sample() == 1 && p->usage().cpu_pct.value == 1.0f);

    // Going back shows the same moment again, also the symbolic blocks
    p->seek(5.0);
    const std::string there = encode_all(p->snapshot(), p->usage());
    std::vector<int> blocks;
    for (const RamBlock& b : p->snapshot().ram.blocks) blocks.push_back(static_cast<int>(b.kind));
    CHECK(p->sample() == 20 && p->usage().cpu_pct.value == 20.0f);
    p->seek(1.0);
    p->seek(5.0);
    CHECK(encode_all(p->snapshot(), p->usage()) == there);
    for (size_t i = 0; i < blocks.size(); ++i) CHECK(static_cast<int>(p->snapshot().ram.blocks[i].kind) == blocks[i]);

    CHECK(p->launches().size() == 1);
    if (!p->launches().empty()) CHECK(near(p->launches()[0].t, 5.0) && p->launches()[0].name == "chrome.exe");

    p->step(-1);
    CHECK(!p->playing() && p->sample() == 19);
    p->step(+100);
    CHECK(p->sample() == 39);
    p->set_playing(true); // At the end it starts over
    CHECK(p->playing() && p->time() == 0.0);
    p->set_speed(4.0f);
    size_t last = 0;
    for (int i = 0; i < 1000 && p->playing(); ++i) {
        p->poll(1.0 / 60.0);
        CHECK(p->sample() - last <= 1); // No sample is skipped, so no launch is either
        last = p->sample();
    }
    CHECK(!p->playing() && p->sample() == 39);
    CHECK(p->history(-1.0).cpu < 0.0f && p->history(3.0).cpu >= 0.0f);

    // A recording that sees its hardware arrive late
    Recorder r;
    SystemSnapshot empty;
    r.push(0.0, 0, empty, {});
    MockTelemetryProvider mock("multi");
    mock.poll(0.25);
    r.push(1.0, 0, mock.snapshot(), {});
    auto late = RecordingPlayer::create(r.copy());
    CHECK(late != nullptr);
    if (!late) return;
    CHECK(late->snapshot().gpus.empty() && !late->snapshot().gpu.exists());
    late->seek(1.0);
    CHECK(late->snapshot().gpus.size() == 3 && late->snapshot().cpu.cores[3].usage_pct == mock.snapshot().cpu.cores[3].usage_pct);
    late->select_gpu(2);
    late->seek(0.0);
    late->seek(1.0);
    CHECK(late->snapshot().gpu_index == 2); // The chosen card stays chosen
    CHECK(RecordingPlayer::create({}) == nullptr);
}

// The controls themselves, with a simulated mouse and without a window
void test_controls() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1440.0f, 860.0f);
    unsigned char* pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);

    auto player = RecordingPlayer::create(make_recording("amd", 40));
    ReplayUi ui;
    ui.player = player.get();
    constexpr float x = 208.0f, y = 724.0f, width = 860.0f;
    auto frame = [&] {
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        draw_replay_notice(ui, x, 0.0f, width, y);
        draw_replay_bar(ui, x, y, width);
        ImGui::Render();
    };
    auto click = [&](float mx, float my) {
        io.AddMousePosEvent(mx, my);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
    };
    frame();
    const float line_h = ImGui::GetFrameHeightWithSpacing();
    const float left = x + 18.0f, length = width - 36.0f;
    const float play_y = y + 9.0f + ImGui::GetFrameHeight() * 0.5f, timeline_y = y + 9.0f + line_h + 14.0f;

    click(left + 40.0f, play_y);
    CHECK(player->playing());
    click(left + 40.0f, play_y);
    CHECK(!player->playing());
    click(left + length * 0.25f, timeline_y);
    CHECK_IN(near(player->time(), player->duration() * 0.25, 0.05), std::to_string(player->time()));
    // The marker sits at 5.0 s; a click next to it starts just before that launch
    click(left + length * static_cast<float>(5.0 / player->duration()) + 2.0f, timeline_y);
    CHECK_IN(near(player->time(), 4.4, 0.01), std::to_string(player->time()));
    CHECK(player->snapshot().recent_launches.empty());
    // Dragging past the end stays inside the recording
    io.AddMousePosEvent(left + length * 0.6f, timeline_y);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMousePosEvent(left + length + 300.0f, timeline_y + 90.0f);
    frame();
    CHECK(near(player->time(), player->duration()));
    io.AddMouseButtonEvent(0, false);
    frame();
    CHECK(!ui.leave && !ui.save && ui.open.empty());
    ImGui::DestroyContext();
}

// Choosing an exe right after the start, and the short tour
void test_start() {
    SystemSnapshot s;
    s.backend_name = "Test";
    s.ram.processes_per_pid = true;
    auto row = [&](uint32_t pid, const char* name, uint64_t mb) {
        ProcessMemInfo p;
        p.pid = pid;
        p.name = name;
        p.rss_mb = mb;
        s.ram.processes.push_back(p);
    };
    row(1, "svchost.exe", 900);
    row(2, "game.exe", 800);
    row(3, "browser.exe", 500);
    row(4, "Browser.exe", 450);
    row(5, "tool.exe (12x)", 300);
    row(6, "NVIDIA Overlay.exe", 20);
    const std::vector<ExeGroup> g = group_exes(s.ram);
    CHECK(g.size() == 5);
    if (g.size() != 5) return;
    CHECK(g[0].name == "browser.exe" && g[0].count == 2 && g[0].rss_mb == 950); // Together more than the game
    CHECK(g[1].name == "game.exe" && g[1].count == 1);
    CHECK(g[2].name == "tool.exe" && g[2].count == 12);
    CHECK(g[3].name == "NVIDIA Overlay.exe" && !g[3].of_windows);
    CHECK(g[4].name == "svchost.exe" && g[4].of_windows);

    auto scene = std::make_unique<MotherboardScene>();
    ProcessPanel panel;
    CHECK(panel.choose("browser.exe", s, *scene));
    panel.capture_selection(s, *scene);
    CHECK((panel.target() == ProcessTarget{"browser.exe", 3, true}) && panel.pinned() && scene->highlighted_process() == 2);
    CHECK(panel.choose("game.exe", s, *scene));
    panel.capture_selection(s, *scene);
    CHECK((panel.target() == ProcessTarget{"game.exe", 2, false}));
    CHECK(!panel.choose("gone.exe", s, *scene) && panel.target().name == "game.exe"); // Nothing is lost

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1440.0f, 860.0f);
    unsigned char* pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    using Action = StartScreen::Action;
    StartScreen start;
    Action seen = Action::None;
    auto frame = [&](bool closing = false) {
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        const Action a = start.draw(s, "", 0.0f, closing);
        if (a != Action::None) seen = a;
        ImGui::Render();
    };
    auto key = [&](ImGuiKey k, bool closing = false) {
        seen = Action::None;
        io.AddKeyEvent(k, true);
        frame(closing);
        io.AddKeyEvent(k, false);
        frame(closing);
        frame(closing);
        return seen;
    };
    auto reopen = [&] {
        start.open();
        for (int i = 0; i < 3; ++i) frame();
    };
    reopen();
    CHECK(key(ImGuiKey_Enter) == Action::None); // Nothing typed, nothing marked
    io.AddInputCharactersUTF8("GAME");
    frame();
    frame();
    CHECK(key(ImGuiKey_Enter) == Action::Pick && start.picked() == "game.exe");
    reopen();
    key(ImGuiKey_DownArrow);
    key(ImGuiKey_DownArrow);
    key(ImGuiKey_DownArrow);
    CHECK(key(ImGuiKey_Enter) == Action::Pick && start.picked() == "tool.exe");
    reopen();
    io.AddInputCharactersUTF8("tool");
    frame();
    frame();
    CHECK(key(ImGuiKey_Escape) == Action::None); // Empties the search ...
    CHECK(key(ImGuiKey_Enter) == Action::None);
    CHECK(key(ImGuiKey_Escape) == Action::Leave); // ... and then leaves
    reopen();
    CHECK(key(ImGuiKey_Escape, true) == Action::None); // Not while it slides away

    // Every row can be clicked: walk down the column until the first and the second exe were hit
    reopen();
    std::vector<std::string> hit;
    for (float y = 100.0f; y < 740.0f; y += 12.0f) {
        seen = Action::None;
        io.AddMousePosEvent(120.0f, y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        if (seen == Action::Pick && (hit.empty() || hit.back() != start.picked())) hit.push_back(start.picked());
    }
    CHECK_IN((hit == std::vector<std::string>{"browser.exe", "game.exe", "tool.exe", "NVIDIA Overlay.exe", "svchost.exe"}), std::to_string(hit.size()));

    // The list may still be on its way, or be empty for good
    s.ram.processes.clear();
    s.host_link = HostLink::Waiting;
    reopen();
    s.host_link = HostLink::Lost;
    frame();
    CHECK(key(ImGuiKey_Escape) == Action::Leave);

    Tour tour;
    const Tour::Places places{{208.0f, 0.0f, 1068.0f, 828.0f}, {1088.0f, 60.0f, 1420.0f, 400.0f}, {}};
    auto tour_frame = [&] {
        ImGui::NewFrame();
        tour.draw(places, "game.exe", false);
        ImGui::Render();
    };
    CHECK(!tour.active());
    tour.start();
    for (int i = 0; i < 3; ++i) tour_frame();
    CHECK(tour.active() && tour.step() == 0 && !tour.needs_panel());
    for (int i = 0; i < Tour::kSteps; ++i) {
        tour.start(i);
        tour_frame();
        CHECK(tour.step() == i);
    }
    io.AddKeyEvent(ImGuiKey_Escape, true);
    tour_frame();
    CHECK(!tour.active());
    ImGui::DestroyContext();

#if !defined(_WIN32)
    // Seen once, seen for good; in a folder of its own
    const char* before = std::getenv("XDG_DATA_HOME");
    const std::string kept = before ? before : "";
    TempFile folder("data");
    setenv("XDG_DATA_HOME", folder.str().c_str(), 1);
    CHECK(!tour_seen());
    mark_tour_seen();
    CHECK(tour_seen() && recordings_dir() == app_data_dir() + "/recordings");
    if (before) setenv("XDG_DATA_HOME", kept.c_str(), 1);
    else unsetenv("XDG_DATA_HOME");
    std::error_code ec;
    std::filesystem::remove_all(folder.path, ec);
#endif
}

RawSample raw(double t, std::vector<RawProcess> list) {
    RawSample s;
    s.ok = true;
    s.time_sec = t;
    s.cpu_count = 4;
    s.processes = std::move(list);
    return s;
}
RawProcess process(uint32_t pid, uint64_t start, double cpu_sec, double read_mb) {
    return {pid, start, true, true, true, static_cast<uint64_t>(cpu_sec * 1e7), 100u << 20, static_cast<uint64_t>(read_mb * 1048576.0), 0};
}

void test_usage() {
    // Rates are averages over the time between two samples
    ProcessUsageCalculator calc;
    const ProcessTarget one{"a.exe", 10, false};
    ProcessUsage u = calc.update(one, raw(5.0, {process(10, 1, 3.0, 50.0)}));
    CHECK(u.alive && !u.cpu_pct.valid && !u.read_mb_s.valid && u.ram_mb.valid); // One sample gives no rate
    u = calc.update(one, raw(6.0, {process(10, 1, 5.0, 60.0)}));
    CHECK(u.cpu_pct.valid && near(u.cpu_pct.value, 50.0)); // 2 s of work in 1 s on 4 threads
    CHECK(near(u.read_mb_s.value, 10.0));
    u = calc.update(one, raw(8.0, {process(10, 1, 5.0, 60.0)}));
    CHECK(u.cpu_pct.valid && u.cpu_pct.value == 0.0f);

    // A PID that now belongs to another process is not the exe that was selected
    u = calc.update(one, raw(9.0, {process(10, 2, 1.0, 1.0)}));
    CHECK(!u.alive && !u.cpu_pct.valid);

    // Group: a process that opened in between counts from zero, one that closed does not go negative
    ProcessUsageCalculator group;
    const ProcessTarget all{"b.exe", 20, true};
    group.update(all, raw(1.0, {process(20, 1, 10.0, 0.0), process(21, 1, 8.0, 0.0)}));
    u = group.update(all, raw(2.0, {process(20, 1, 10.4, 0.0), process(22, 1, 0.4, 0.0)}));
    CHECK(u.process_count == 2 && near(u.cpu_pct.value, 20.0));

    // One unreadable member makes the total unavailable instead of too small
    std::vector<RawProcess> partly{process(20, 1, 10.5, 0.0), process(22, 1, 0.5, 0.0)};
    partly[1].has_cpu = false;
    u = group.update(all, raw(3.0, partly));
    CHECK(u.alive && !u.cpu_pct.valid && u.ram_mb.valid);

    // A failed scan is a gap, not an exit with a jump afterwards
    ProcessUsageCalculator gap;
    gap.update(one, raw(1.0, {process(10, 1, 1.0, 0.0)}));
    CHECK(gap.update(one, RawSample{}).cpu_pct.valid == false);
    CHECK(gap.update(one, raw(3.0, {process(10, 1, 9.0, 0.0)})).cpu_pct.valid == false);

    // Opening and closing by PID
    struct P { int64_t created; };
    const std::map<uint32_t, P> before{{1, {5}}, {2, {6}}, {3, {7}}}, now{{1, {5}}, {3, {9}}, {4, {8}}};
    const ProcessDiff d = diff_processes(before, now, [](const P& a, const P& b) { return a.created == b.created; });
    CHECK((d.closed == std::vector<uint32_t>{2, 3})); // 3 was reused: closed and opened
    CHECK((d.opened == std::vector<uint32_t>{3, 4}));
}

// Every value set, so a test only names what it is about
ProcessUsage measured(const char* name, uint32_t pid, uint64_t seq, double t, Metric gpu, Metric vram, float io) {
    ProcessUsage u = sample_usage(name, pid, 2.0f);
    u.grouped = true;
    u.sample_seq = seq;
    u.sampled_at_sec = t;
    u.gpu_pct = gpu;
    u.vram_mb = vram;
    u.read_mb_s = {true, io};
    u.write_mb_s = {true, 0.0f};
    if (seq < 2) u.cpu_pct = u.gpu_pct = u.read_mb_s = u.write_mb_s = {}; // Rates need two samples
    return u;
}

void test_comparison() {
    const Metric zero{true, 0.0f}, none{};
    auto state = [](const ExeComparison& c, size_t i, BoardPart p) { return c.exe(i).part(p).state; };

    // One exe uses the GPU, the other one does not
    ExeComparison c;
    auto step = [&](uint64_t seq, double t, Metric gpu_b, Metric vram_b) {
        c.add(measured("game.exe", 1, seq, t, {true, 0.02f}, {true, 300.0f}, 1.0f), measured("tool.exe", 2, seq, t, gpu_b, vram_b, 0.0f));
    };
    step(1, 10.0, none, zero);
    CHECK(state(c, 1, BoardPart::Gpu) == VisitState::Pending && c.exe(1).gpu_visit().state == VisitState::Pending);
    CHECK(state(c, 1, BoardPart::Vram) != VisitState::NotVisited); // A single look is no span of time
    CHECK(gpu_summary(c).empty() && c.seconds() == 0.0);
    step(2, 11.0, zero, zero);
    step(3, 12.5, zero, zero);
    CHECK(near(c.seconds(), 2.5));
    CHECK(state(c, 0, BoardPart::Gpu) == VisitState::Visited); // 0.02 percent is little, but not zero
    CHECK(visit_value(BoardPart::Gpu, c.exe(0).part(BoardPart::Gpu)) == "<%0.1");
    CHECK(state(c, 1, BoardPart::Gpu) == VisitState::NotVisited);
    CHECK(near(c.exe(1).gpu_visit().zero_sec, 2.5));
    CHECK(visit_note(BoardPart::Gpu, c.exe(1).gpu_visit(), false) == "Uğramadı, 2 sn"); // Rounded down
    CHECK_IN(gpu_summary(c) == "GPU'ya bu sürede yalnızca game.exe uğradı.", gpu_summary(c));
    // Windows counts files, network and devices together, so zero or not, the drive is not named
    CHECK(visit_note(BoardPart::Io, c.exe(1).part(BoardPart::Io), false) == "G/Ç yok, 2 sn");
    CHECK(visit_note(BoardPart::Io, c.exe(0).part(BoardPart::Io), false).find("Uğradı") == std::string::npos);
    CHECK(visit_note(BoardPart::Io, c.exe(1).part(BoardPart::Io), true) == "Uğramadı, 2 sn");

    // A gap ends the claim, and it starts again from zero afterwards
    step(4, 13.5, none, zero);
    CHECK(state(c, 1, BoardPart::Gpu) == VisitState::Unreadable && c.exe(1).gpu_visit().state == VisitState::Unreadable);
    CHECK(visit_value(BoardPart::Gpu, c.exe(1).part(BoardPart::Gpu)) == "yok" && gpu_summary(c).empty());
    step(5, 14.5, zero, zero);
    CHECK(near(c.exe(1).part(BoardPart::Gpu).zero_sec, 1.0) && near(c.seconds(), 4.5));
    // Memory held on the card is a visit too, even without work
    step(6, 15.5, zero, {true, 40.0f});
    CHECK(state(c, 1, BoardPart::Gpu) == VisitState::NotVisited && c.exe(1).gpu_visit().state == VisitState::Visited);
    step(7, 16.5, zero, zero);
    CHECK(c.exe(1).gpu_visit().state == VisitState::Visited); // It was there, that does not go away

    // Never readable stays "not measured", however long it takes
    ExeComparison blind;
    for (uint64_t i = 1; i < 20; ++i) {
        blind.add(measured("a.exe", 1, i, static_cast<double>(i), none, none, 0.0f), measured("b.exe", 2, i, static_cast<double>(i), zero, zero, 0.0f));
    }
    CHECK(blind.exe(0).gpu_visit().state == VisitState::Unreadable && blind.exe(1).gpu_visit().state == VisitState::NotVisited);
    CHECK(gpu_summary(blind).empty());

    // Every running exe has used the processor: a measured zero is a pause, not a missing visit
    ExeComparison calm;
    for (uint64_t i = 1; i < 4; ++i) {
        ProcessUsage a = measured("a.exe", 1, i, static_cast<double>(i), zero, zero, 0.0f);
        if (i > 1) a.cpu_pct = zero;
        calm.add(a, a);
    }
    CHECK(state(calm, 0, BoardPart::Cpu) == VisitState::Idle && state(calm, 0, BoardPart::Ram) == VisitState::Visited);

    // One closes: results stay, time stops, and a return starts a new comparison
    const double before = c.seconds();
    ProcessUsage gone = measured("tool.exe", 2, 8, 17.5, zero, zero, 0.0f);
    gone.alive = false;
    c.add(measured("game.exe", 1, 8, 17.5, {true, 5.0f}, {true, 300.0f}, 1.0f), gone);
    CHECK(c.interrupted() && c.exe(1).closed() && c.seconds() == before && c.exe(1).gpu_visit().state == VisitState::Visited);
    ExeComparison never(measured("a.exe", 1, 0, 0.0, none, none, 0.0f), gone);
    never.add(measured("a.exe", 1, 1, 1.0, none, zero, 0.0f), gone);
    CHECK(state(never, 0, BoardPart::Gpu) == VisitState::Unreadable); // Not "being measured" for ever
    step(9, 30.0, zero, zero);
    CHECK(!c.interrupted() && c.seconds() == 0.0 && state(c, 1, BoardPart::Gpu) == VisitState::Pending);
    ProcessUsage unread = gone; // The list could not be read: that is not the same as closed
    unread.readable = false;
    c.add(unread, unread);
    CHECK(c.interrupted() && !c.exe(0).closed());
    ProcessUsageCalculator failed;
    { // Curve of the last two minutes: gaps stay gaps, an earlier selection does not count
        std::vector<ProcessUsage> samples;
        auto add = [&](uint64_t seq, double t, Metric cpu, const char* name) {
            ProcessUsage u;
            u.name = name, u.pid = 1, u.sample_seq = seq, u.sampled_at_sec = t, u.cpu_pct = cpu;
            samples.push_back(u);
        };
        auto cpu = [](const ProcessUsage& u) { return u.cpu_pct; };
        for (int i = 1; i <= 5; ++i) add(static_cast<uint64_t>(i), i, {true, 90.0f}, "old.exe");
        add(1, 100.0, {}, "a.exe"); // The first sample has no rate yet
        for (int i = 2; i <= 11; ++i) add(static_cast<uint64_t>(i), 98.0 + 1.0 * i + 1.0, {i != 6, i == 9 ? 50.0f : 10.0f}, "a.exe");
        const UsageCurve c = usage_curve(samples, samples.back(), cpu);
        CHECK(std::abs(c.measured_sec - 9.0) < 1e-6 && c.peak == 50.0f && std::abs(c.average - 130.0f / 9.0f) < 0.01f);
        CHECK(c.values[119] == 10.0f && c.values[117] == 50.0f && c.values[114] < 0.0f && c.values[100] < 0.0f);
        const UsageCurve back = usage_curve(samples, samples[10], cpu); // An earlier moment of a recording
        CHECK(back.peak == 10.0f && back.values[119] < 0.0f);
        add(12, 400.0, {true, 1.0f}, "a.exe"); // After a break only the newest seconds are known
        const UsageCurve late = usage_curve(samples, samples.back(), cpu);
        CHECK(late.values[119] == 1.0f && late.values[110] < 0.0f && late.measured_sec <= 3.0);
    }
    { // Kernel time, page faults, threads and shared pages; one unreadable process takes only its own values away
        RawProcess a = process(5, 1, 10.0, 0.0), b = process(6, 1, 4.0, 0.0);
        a.kernel_100ns = 20'000'000, a.working_bytes = a.ram_bytes + (50ULL << 20), a.threads = 7, a.has_faults = a.has_hard_faults = true, a.faults = 100, a.hard_faults = 4;
        b.kernel_100ns = 0, b.working_bytes = b.ram_bytes, b.threads = 2, b.has_faults = true, b.faults = 1000;
        ProcessUsageCalculator calc;
        const ProcessTarget both{"a.exe", 5, true};
        CHECK(!calc.update(both, raw(1.0, {a, b})).page_faults_per_sec.valid);
        a.cpu_100ns += 10'000'000, a.kernel_100ns += 5'000'000, a.faults += 60, a.hard_faults += 2, b.faults += 40;
        const ProcessUsage v = calc.update(both, raw(3.0, {a, b}));
        CHECK(v.kernel_pct.valid && std::abs(v.kernel_pct.value * 2.0f - v.cpu_pct.value) < 0.01f);
        CHECK(v.page_faults_per_sec.valid && std::abs(v.page_faults_per_sec.value - 50.0f) < 0.01f && !v.hard_faults_per_sec.valid);
        CHECK(v.threads.valid && v.threads.value == 9.0f && std::abs(v.working_set_mb.value - v.ram_mb.value - 50.0f) < 0.1f);
    }
    CHECK(!failed.update({"a.exe", 1, false}, RawSample{}).readable);

    CHECK(span_text(0.4) == "1 sn altı" && span_text(59.9) == "59 sn" && span_text(185.0) == "3 dk");
    CHECK(part_value(BoardPart::Io, 0.00001f) != part_value(BoardPart::Io, 0.0f));

    // Choosing the pair
    MockTelemetryProvider mock("nvidia");
    mock.poll(0.25);
    const SystemSnapshot& s = mock.snapshot();
    auto scene = std::make_unique<MotherboardScene>();
    scene->update(0.016f, s, true, true);
    ProcessPanel panel;
    auto row = [&](const char* name) { return MotherboardScene::resolve_process_index(s.ram, 0, name); };
    scene->set_highlighted_process(row("chrome.exe"));
    panel.capture_selection(s, *scene);
    CHECK(!panel.comparing() && !panel.compare_with(row("chrome.exe"), s, *scene) && !panel.compare_with(-1, s, *scene));
    CHECK(panel.compare_with(row("clangd.exe"), s, *scene) && panel.comparing() && panel.pinned());
    CHECK(panel.measured().first.group && panel.measured().second.group); // Same rule for both
    SystemSnapshot twins = s;
    twins.ram.processes.push_back(twins.ram.processes[static_cast<size_t>(row("chrome.exe"))]);
    twins.ram.processes.back().pid = 77777;
    CHECK(panel.compare_with(static_cast<int>(twins.ram.processes.size()) - 1, twins, *scene));
    CHECK(!panel.measured().first.group && !panel.measured().second.group && panel.measured().second.pid == 77777);
    panel.compare_with(row("clangd.exe"), s, *scene);

    // The scene names both exes at every part, on every kind of machine
    for (const MockProfile& p : mock_profiles()) {
        MockTelemetryProvider machine(p.name);
        machine.poll(0.25);
        auto board = std::make_unique<MotherboardScene>();
        ExeComparison pair;
        for (uint64_t i = 1; i < 5; ++i) {
            pair.add(measured("game.exe", 1, i, static_cast<double>(i), {true, 40.0f}, {true, 300.0f}, 9.0f),
                     measured("tool.exe", 2, i, static_cast<double>(i), zero, zero, 0.0f));
            board->set_comparison(&pair);
            for (int k = 0; k < 30; ++k) board->update(0.016f, machine.snapshot(), true, true);
        }
        const auto gpu = board->comparison_labels(ComponentId::Gpu);
        CHECK_IN(gpu.size() == 2 && gpu[0].text == "game.exe  %40.0, 300 MB" && gpu[1].text == "tool.exe  Uğramadı, 3 sn", p.name);
        CHECK_IN(board->comparison_labels(ComponentId::Cpu).size() == 2, p.name);
        board->set_comparison(nullptr);
        CHECK_IN(board->comparison_labels(ComponentId::Gpu).empty(), p.name);
    }

    // The panel draws every state; a journey and a recording end or hide the comparison
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1440.0f, 860.0f);
    unsigned char* pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    auto draw = [&](ProcessPanel& pn, const ExeComparison* cmp) {
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        ImGui::Begin("panel");
        pn.show_comparison(cmp);
        pn.draw(s, *scene, measured("chrome.exe", 4120, 5, 5.0, zero, zero, 0.0f));
        ImGui::End();
        ImGui::Render();
    };
    draw(panel, nullptr);
    for (const ExeComparison* cmp : {&c, &blind, &calm}) draw(panel, cmp);
    CHECK(panel.comparing());
    ProcessPanel recorded = panel;
    recorded.follow_recording(measured("chrome.exe", 4120, 5, 5.0, zero, zero, 0.0f));
    draw(recorded, nullptr);
    CHECK(!recorded.comparing() && recorded.measured().second.empty());
    ImGui::DestroyContext();
    scene->start_process_lifecycle("chrome.exe", 4120, 900, false, false, s);
    panel.capture_selection(s, *scene);
    CHECK(!panel.comparing() && panel.measured().second.empty());

    // Two exes through the tracker share one clock
    ProcessUsageTracker tracker(true, true);
    tracker.select({"chrome.exe", 4120, true}, {"clangd.exe", 9140, true});
    CHECK(tracker.comparison().exe(1).usage.name == "clangd.exe" && tracker.comparison().seconds() == 0.0);
    std::this_thread::sleep_for(std::chrono::milliseconds(2600));
    const ExeComparison live = tracker.comparison();
    CHECK(live.seconds() > 0.9 && live.exe(0).usage.sampled_at_sec == live.exe(1).usage.sampled_at_sec);
    CHECK(live.exe(0).gpu_visit().state == VisitState::Visited && live.exe(1).gpu_visit().state == VisitState::NotVisited);
    CHECK(tracker.usage().name == "chrome.exe"); // Journey and recording still follow the first exe
    tracker.restart();
    CHECK(tracker.comparison().seconds() == 0.0);
    tracker.select({"chrome.exe", 4120, true});
    CHECK(tracker.comparison().exe(0).usage.name.empty());

#if defined(__linux__)
    // Without an open GPU device the GPU was not used; with one it is unknown until the driver says more
    auto procfs = create_procfs_backend_for_test();
    const std::vector<ProcessTarget> self{{"mb_tests", static_cast<uint32_t>(getpid()), false}};
    CHECK(procfs->sample(self)[0].gpu_pct.valid && procfs->sample(self)[0].gpu_pct.value == 0.0f);
    const int fd = open("/dev/dxg", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        CHECK(!procfs->sample(self)[0].gpu_pct.valid);
        close(fd);
    }
#endif
}

void test_hardware() {
    // Published card, driver counts and a model nobody has heard of
    const GpuSpec known = resolve_gpu_spec("NVIDIA GeForce RTX 5070", GpuVendor::Nvidia, GpuKind::Discrete, {});
    CHECK(known.source == GpuSpecSource::Published && known.units == 48 && known.units_known && !known.symbolic());
    GpuFacts facts;
    facts.cores = 3072;
    facts.arch = 8;
    const GpuSpec driver = resolve_gpu_spec("NVIDIA GeForce RTX 9999", GpuVendor::Nvidia, GpuKind::Discrete, facts);
    CHECK(driver.source == GpuSpecSource::Driver && driver.units_known);
    for (GpuVendor v : {GpuVendor::Unknown, GpuVendor::Nvidia, GpuVendor::Amd, GpuVendor::Intel}) {
        const GpuSpec g = resolve_gpu_spec("Örnek X100", v, GpuKind::Discrete, {});
        CHECK(g.source == GpuSpecSource::Generic && !g.units_known && g.symbolic());
        CHECK(!build_gpu_layout(g).die.empty()); // Still drawn, as a generic chip
    }
    CHECK(!resolve_gpu_spec("", GpuVendor::Unknown, GpuKind::None, {}).exists());

    CHECK(board_form_from_chassis(3) == BoardForm::Desktop);
    CHECK(board_form_from_chassis(10) == BoardForm::Laptop);
    CHECK(board_form_from_chassis(2) == BoardForm::Unknown);

    for (const MockProfile& p : mock_profiles()) {
        const std::string name = p.name;
        MockTelemetryProvider mock(name);
        mock.poll(0.25);
        const SystemSnapshot& s = mock.snapshot();
        CHECK_IN(build_cpu_layout(s.cpu).threads.size() == s.cpu.cores.size(), name);
        CHECK_IN(s.gpu.exists() == !s.gpus.empty(), name);
        CHECK_IN(name != "unknown" || (s.gpu.spec.symbolic() && s.ram.slots.empty() && !s.cpu.topology_known), name);
        for (const auto& spot : build_drive_spots(s.ssd)) CHECK_IN(std::isfinite(spot.pos.x) && std::isfinite(spot.pos.z), name);
    }
    CHECK(build_cpu_layout(CpuState{}).threads.empty()); // Nothing detected yet
}

// Integrated Intel GPUs and the older GeForce cards
void test_models() {
    auto igpu = [](const char* gpu, const char* cpu, GpuFacts facts = {}) { return resolve_gpu_spec(gpu, GpuVendor::Intel, GpuKind::Integrated, facts, cpu); };
    struct Known {
        const char *gpu, *cpu;
        int units;
        GpuUnitStyle style;
        bool ai, rt;
    };
    const Known known[] = {
        {"Intel(R) UHD Graphics 620", "Intel(R) Core(TM) i5-8250U CPU @ 1.60GHz", 24, GpuUnitStyle::IntelEu, false, false},
        {"Intel(R) UHD Graphics", "Intel(R) Core(TM) i5-10210U CPU @ 1.60GHz", 24, GpuUnitStyle::IntelEu, false, false},
        {"Intel(R) Iris(R) Xe Graphics", "11th Gen Intel(R) Core(TM) i5-1135G7 @ 2.40GHz", 80, GpuUnitStyle::IntelEu, false, false},
        {"Intel(R) Iris(R) Xe Graphics", "12th Gen Intel(R) Core(TM) i7-12700H", 96, GpuUnitStyle::IntelEu, false, false},
        {"Intel(R) UHD Graphics 770", "12th Gen Intel(R) Core(TM) i7-12700K", 32, GpuUnitStyle::IntelEu, false, false},
        {"Intel(R) Arc(TM) Graphics", "Intel(R) Core(TM) Ultra 7 155H", 8, GpuUnitStyle::IntelXe, false, true},
        {"Intel(R) Arc(TM) 140T GPU (16GB)", "Intel(R) Core(TM) Ultra 7 255H", 8, GpuUnitStyle::IntelXe, true, true},
        {"Intel(R) Arc(TM) 140V GPU (16GB)", "Intel(R) Core(TM) Ultra 7 258V", 8, GpuUnitStyle::IntelXe, true, true},
    };
    for (const Known& k : known) {
        const GpuSpec s = igpu(k.gpu, k.cpu);
        CHECK_IN(s.source == GpuSpecSource::Published && s.units == k.units && s.units_known && s.style == k.style, k.cpu);
        CHECK_IN(s.has_ai == k.ai && s.has_rt == k.rt && s.bus_bits == 0, k.cpu);
        CHECK_IN(!build_gpu_layout(s).die.empty(), k.cpu);
    }
    // The sources disagree, the processor is not listed, or it is not Intel's: never a number
    for (const auto& [gpu, cpu] : {std::pair{"Intel(R) Arc(TM) Graphics", "Intel(R) Core(TM) Ultra 5 135H"}, {"Intel(R) UHD Graphics", "Intel(R) Core(TM) i9-99999X"},
                                   {"Intel(R) UHD Graphics", ""}, {"Intel(R) UHD Graphics 630", "Intel(R) Core(TM) i3-8100 CPU @ 3.60GHz"}}) {
        const GpuSpec s = igpu(gpu, cpu);
        CHECK_IN(s.source == GpuSpecSource::Generic && !s.units_known && s.symbolic(), cpu);
    }
    GpuFacts counted;
    counted.eus = 23;
    counted.units = 3;
    const GpuSpec driver = igpu("Intel(R) UHD Graphics 630", "Intel(R) Core(TM) i3-8100 CPU @ 3.60GHz", counted);
    CHECK(driver.source == GpuSpecSource::Driver && driver.units == 23 && driver.clusters == 3 && driver.style == GpuUnitStyle::IntelEu);

    auto card = [](const char* name, GpuFacts facts = {}) { return resolve_gpu_spec(name, GpuVendor::Nvidia, GpuKind::Discrete, facts); };
    const GpuSpec gtx970 = card("NVIDIA GeForce GTX 970");
    CHECK(gtx970.units == 13 && gtx970.lanes == 128 && gtx970.l2_kb == 1792 && gtx970.slow_vram_mb == 512 && !gtx970.has_ai && !gtx970.has_rt);
    CHECK(card("NVIDIA GeForce GTX 980").slow_vram_mb == 0);
    const GpuSpec gtx1660 = card("NVIDIA GeForce GTX 1660 Ti"), rtx2080 = card("NVIDIA GeForce RTX 2080 Ti");
    CHECK(gtx1660.units == 24 && gtx1660.lanes == 64 && !gtx1660.has_ai && !gtx1660.has_rt);
    CHECK(rtx2080.units == 68 && rtx2080.lanes == 64 && rtx2080.has_ai && rtx2080.has_rt);
    CHECK(card("NVIDIA GeForce RTX 2070 Super").units == 40 && card("NVIDIA GeForce RTX 2070").units == 36);
    CHECK(card("NVIDIA GeForce GTX 1080").units == 20 && card("NVIDIA GeForce GTX 1080 Ti").units == 28);
    GpuFacts laptop;
    laptop.cores = 1024; // The laptop GTX 1650 has more units than the desktop card of that name
    laptop.arch = 6;
    const GpuSpec gtx1650 = card("NVIDIA GeForce GTX 1650", laptop);
    CHECK(gtx1650.source == GpuSpecSource::Driver && gtx1650.units == 16 && gtx1650.lanes == 64 && gtx1650.l2_kb == 0);
    // No Tensor or RT unit is drawn where the chip has none
    for (const GpuSpec& s : {gtx970, gtx1660, igpu("Intel(R) UHD Graphics 770", "")}) {
        for (const auto& b : build_gpu_layout(s).unit) CHECK_IN(b.id != GpuBlock::Tensor && b.id != GpuBlock::RtCore, s.chip);
    }
}

void test_laptop() {
    for (const char* name : {"laptop", "laptop-iris", "laptop-gtx"}) {
        MockTelemetryProvider mock(name);
        mock.poll(0.25);
        const SystemSnapshot& s = mock.snapshot();
        const BoardPlan plan = build_board_plan(s);
        CHECK_IN(plan.laptop && s.form == BoardForm::Laptop, name);
        const auto dimms = build_dimm_places(s.ram, plan.sockets, plan.laptop);
        for (size_t i = 0; i < dimms.size(); ++i) {
            CHECK_IN(dimms[i].flat != s.ram.slots[i].soldered, name);
            CHECK_IN(dimms[i].x + (dimms[i].flat ? 1.0f : 0.2f) < 7.0f, name);
            CHECK_IN(i == 0 || !dimms[i].flat || dimms[i].x - dimms[i - 1].x > 1.05f, name); // Flat modules do not overlap
        }
        // Battery and drives share the front of the case
        for (const DriveSpot& d : build_drive_spots(s.ssd, plan)) {
            if (!d.m2) CHECK_IN(d.pos.x - 1.2f > plan.battery_x() + plan.battery_width() * 0.5f && d.pos.z == plan.battery_z(), name);
        }

        auto scene = std::make_unique<MotherboardScene>();
        scene->update(0.016f, s, true, true);
        for (ComponentId id : {ComponentId::PowerAtx24, ComponentId::PowerEps8, ComponentId::SataPort, ComponentId::PcieSlot, ComponentId::AudioCapacitor}) CHECK_IN(!scene->part_present(id, s), name);
        for (ComponentId id : {ComponentId::Battery, ComponentId::CoolingFan, ComponentId::WlanCard, ComponentId::EmbeddedController, ComponentId::RearIo}) {
            CHECK_IN(scene->part_present(id, s), name);
            scene->focus_component(id);
            CHECK_IN(scene->selected() == id, name);
        }
        // A journey runs from the first to the last stage
        scene->start_process_lifecycle("chrome.exe", 4120, 900, true, false, s);
        for (int i = 0; i < 4000; ++i) scene->update(0.016f, s, true, true);
        CHECK_IN(scene->lifecycle().stage == LifecycleStage::Running, name);
    }
    // Soldered chips and one module, four modules
    RamState mixed;
    mixed.slots.resize(2);
    for (RamSlotInfo& s : mixed.slots) s.populated = true;
    mixed.slots[1].soldered = true;
    auto places = build_dimm_places(mixed, 1, true);
    CHECK(places[0].flat && !places[1].flat && places[1].x < places[0].x);
    RamState four;
    four.slots.resize(4);
    places = build_dimm_places(four, 1, true);
    for (size_t i = 1; i < 4; ++i) CHECK(places[i].x - places[i - 1].x > 1.05f && places[i].x + 1.0f < 7.0f);
    // Desktops keep upright modules and none of the laptop parts
    MockTelemetryProvider desk("nvidia");
    desk.poll(0.25);
    auto scene = std::make_unique<MotherboardScene>();
    scene->update(0.016f, desk.snapshot(), true, true);
    CHECK(!build_board_plan(desk.snapshot()).laptop && !scene->part_present(ComponentId::Battery, desk.snapshot()) && scene->part_present(ComponentId::PowerAtx24, desk.snapshot()));
}

void test_sockets() {
    // Threads to processors
    auto cpu_of = [](int threads) {
        CpuState c;
        c.topology_known = true;
        c.cores.resize(static_cast<size_t>(threads));
        for (int i = 0; i < threads; ++i) c.cores[static_cast<size_t>(i)].core = i;
        return c;
    };
    CpuState two = cpu_of(8);
    assign_core_sockets(two, {3, 3, 3, 3, 7, 7, 7, 7}); // The numbers of the OS need not start at 0
    CHECK(two.sockets == 2 && two.cores[3].socket == 0 && two.cores[4].socket == 1);
    CpuState vm = cpu_of(4);
    assign_core_sockets(vm, {0, 1, 2, 3}); // A virtual machine with one core per "processor"
    CHECK(vm.sockets == 1 && vm.cores[3].socket == 0);
    assign_core_sockets(vm, {});
    CHECK(vm.sockets == 1);

    // Memory slots to processors, by the names boards give them
    auto slots_of = [](std::vector<std::pair<const char*, const char*>> names) {
        RamState r;
        for (const auto& [label, bank] : names) {
            RamSlotInfo s;
            s.populated = true;
            s.label = label;
            s.bank = bank;
            r.slots.push_back(s);
        }
        return r;
    };
    const std::vector<std::vector<std::pair<const char*, const char*>>> named = {
        {{"P1-DIMMA1", ""}, {"P1-DIMMB1", ""}, {"P2-DIMMA1", ""}, {"P2-DIMMB1", ""}},
        {{"PROC 1 DIMM 1", ""}, {"PROC 1 DIMM 2", ""}, {"PROC 2 DIMM 1", ""}, {"PROC 2 DIMM 2", ""}},
        {{"CPU0_DIMM_A1", ""}, {"CPU0_DIMM_B1", ""}, {"CPU1_DIMM_A1", ""}, {"CPU1_DIMM_B1", ""}},
        {{"A1", ""}, {"A2", ""}, {"B1", ""}, {"B2", ""}},
        {{"DIMM_A1", "P0_Node0_Channel0_Dimm0"}, {"DIMM_B1", "P0_Node0_Channel1_Dimm0"}, {"DIMM_G1", "P1_Node1_Channel0_Dimm0"}, {"DIMM_H1", "P1_Node1_Channel1_Dimm0"}},
    };
    for (const auto& names : named) {
        RamState r = slots_of(names);
        assign_slot_sockets(r, 2);
        CHECK_IN(r.slot_sockets_known && r.slots[0].socket == 0 && r.slots[1].socket == 0 && r.slots[2].socket == 1 && r.slots[3].socket == 1, names[0].first);
    }
    RamState guess = slots_of({{"DIMM 0", "BANK 0"}, {"DIMM 1", "BANK 1"}, {"DIMM 2", "BANK 2"}, {"DIMM 3", "BANK 3"}});
    assign_slot_sockets(guess, 2);
    CHECK(!guess.slot_sockets_known && guess.slots[1].socket == 0 && guess.slots[2].socket == 1); // Shared out, and marked as a guess
    assign_slot_sockets(guess, 1);
    CHECK(guess.slot_sockets_known && guess.slots[3].socket == 0);

    for (const char* name : {"dual", "quad"}) {
        MockTelemetryProvider mock(name);
        mock.poll(0.25);
        const SystemSnapshot& s = mock.snapshot();
        const BoardPlan plan = build_board_plan(s);
        CHECK_IN(plan.sockets == s.cpu.sockets && plan.cards.size() == s.gpus.size(), name);
        size_t boxes = 0;
        for (int k = 0; k < plan.sockets; ++k) {
            const CpuLayout layout = build_cpu_layout(s.cpu, k);
            CHECK_IN(layout.threads.size() == s.cpu.cores.size() && !layout.l3.empty(), name);
            for (const CpuThreadBox& t : layout.threads) boxes += t.w > 0.0f ? 1 : 0;
            CHECK_IN(socket_summary(s.cpu, k).cores * plan.sockets == static_cast<int>(s.cpu.physical_cores), name);
        }
        CHECK_IN(boxes == s.cpu.cores.size(), name); // Every thread once
        for (const DimmPlace& p : build_dimm_places(s.ram, plan.sockets)) CHECK_IN(p.socket >= 0 && p.x < 5.15f, name);
    }

    // More cards than places: the chosen one is always drawn
    MockTelemetryProvider mock("dual");
    SystemSnapshot many = mock.snapshot();
    while (many.gpus.size() < 11) many.gpus.push_back(many.gpus.front());
    many.gpu_index = 9;
    const BoardPlan plan = build_board_plan(many);
    CHECK(plan.cards.size() == 8 && plan.hidden_cards == 3 && plan.slot_of(9) == 7 && plan.slot_of(10) == -1);

    // Opening a core of the second processor shows that processor
    auto scene = std::make_unique<MotherboardScene>();
    scene->update(0.016f, mock.snapshot(), true, true);
    scene->focus_cpu_core(static_cast<int>(mock.snapshot().cpu.cores.size()) - 1);
    CHECK(scene->active_socket() == 1);
    scene->focus_ram_slot(0, mock.snapshot());
    CHECK(scene->active_socket() == 0 && scene->selected_cpu_core() == -1);
    scene->focus_socket(1);
    CHECK(mock.snapshot().ram.slots[static_cast<size_t>(scene->active_ram_slot(mock.snapshot().ram))].socket == 1);
    scene->focus_socket(9);
    CHECK(scene->active_socket() == 1);
}

void test_brands() {
    // What the computers really report, and what is shown of it
    CHECK(short_maker("ASUSTeK COMPUTER INC.") == "ASUS" && short_maker("Crucial Technology") == "Crucial" && short_maker("Micron") == "Micron");
    for (const char* nothing : {"", "Unknown", "To Be Filled By O.E.M.", "859B", "0x029E", "Undefined", "029E00000000"}) CHECK_IN(short_maker(nothing).empty(), nothing);
    CHECK(short_maker("Some New Maker") == "Some New Maker"); // Unknown to the table, but it is what the part says
    CHECK(short_board_name("ASUSTeK COMPUTER INC. PRIME B650M-R") == "ASUS PRIME B650M-R");
    CHECK(short_board_name("Default string").empty());
    CHECK(chipset_from_board("ASUS PRIME B650M-R") == "AMD B650" && chipset_from_board("ROG STRIX B650E-F GAMING") == "AMD B650E");
    CHECK(chipset_from_board("MSI PRO Z790-A WIFI") == "Intel Z790" && chipset_from_board("LENOVO 20Y7").empty() && chipset_from_board("XB650").empty());
    CHECK(drive_maker("CT500P3PSSD8").name == "Crucial" && drive_maker("CT500P3PSSD8").from_code && drive_title("CT500P3PSSD8") == "Crucial CT500P3PSSD8");
    CHECK(drive_maker("WD Blue SN5000 2TB").name == "WD" && drive_title("WD Blue SN5000 2TB") == "WD Blue SN5000 2TB");
    CHECK(drive_maker("Örnek NVMe SSD 1 TB").name.empty() && drive_title("ABC123") == "ABC123");
    CHECK(audio_codec_from_pnp("HDAUDIO\\FUNC_01&VEN_10EC&DEV_0897&SUBSYS_10438797&REV_1004") == "Realtek ALC897");
    CHECK(audio_codec_from_pnp("HDAUDIO\\FUNC_01&VEN_10DE&DEV_00A7").empty() && audio_codec_from_pnp("USB\\VID_1234").empty()); // Sound of the graphics card
    CHECK(card_maker_from_pnp("PCI\\VEN_10DE&DEV_2F04&SUBSYS_89E61043&REV_A1\\10C48E3F") == "ASUS" && card_maker_from_pnp("PCI\\VEN_10DE").empty() && card_maker_from_pci(0xABCD).empty());
    CHECK(is_wireless_name("Intel(R) Wi-Fi 6 AX200 160MHz") && !is_wireless_name("Realtek Gaming 2.5GbE Family Controller"));
}

void test_parts() {
    for (const MockProfile& profile : mock_profiles()) {
        MockTelemetryProvider mock(profile.name);
        mock.poll(0.25);
        const SystemSnapshot& s = mock.snapshot();
        auto scene = std::make_unique<MotherboardScene>();
        scene->update(0.016f, s, true, true);
        // Every part of the board says what it is for and who made it, or why that cannot be told
        for (int i = 0; i <= static_cast<int>(ComponentId::Last); ++i) {
            const ComponentId id = static_cast<ComponentId>(i);
            const PartNote n = part_note(s, id);
            const bool inside = id == ComponentId::None || id == ComponentId::CpuCore || id == ComponentId::CpuL3Cache || id == ComponentId::CpuImc ||
                                id == ComponentId::CpuPcieRoot || id == ComponentId::GpuSm || id == ComponentId::AluInternals || id == ComponentId::RegisterInternals ||
                                id == ComponentId::MmuInternals || id == ComponentId::FullAdderGates || id == ComponentId::FlipFlopGates || id == ComponentId::MemoryPath || is_inside_view(id);
            CHECK_IN((n.purpose == nullptr) == inside, component_name(id));
            CHECK_IN(inside || !n.maker.empty(), component_name(id));
            if (MotherboardScene::is_small_part(id)) CHECK_IN(!n.maker_known && n.drawn_symbolic, component_name(id));
        }
        // The small parts lie on the board, not in each other
        const std::vector<SmallPart>& parts = scene->small_parts();
        const Rectangle area = board_area(scene->plan());
        std::map<ComponentId, int> kinds;
        for (const SmallPart& p : parts) {
            ++kinds[p.id];
            CHECK_IN(p.center.x > area.x && p.center.x < area.x + area.width && p.center.z > area.y && p.center.z < area.y + area.height, profile.name);
        }
        const bool laptop = s.form == BoardForm::Laptop;
        for (int i = static_cast<int>(ComponentId::ChipCapacitor); i <= static_cast<int>(ComponentId::PinHeader); ++i) {
            const ComponentId id = static_cast<ComponentId>(i);
            const bool plug = id == ComponentId::FanHeader || id == ComponentId::PinHeader || id == ComponentId::CanCapacitor;
            CHECK_IN(laptop && plug ? kinds[id] == 0 : kinds[id] > 1, component_name(id));
            scene->focus_component(id);
            CHECK_IN(scene->selected() == (laptop && plug ? ComponentId::Motherboard : id), component_name(id));
        }
    }
    MockTelemetryProvider mock("nvidia");
    mock.poll(0.25);
    SystemSnapshot s = mock.snapshot();
    s.board_name = "ASUSTeK COMPUTER INC. PRIME B650M-R";
    s.gpus[0].card_maker = "ASUS";
    s.ram.slots[0].populated = true, s.ram.slots[0].manufacturer = "Crucial Technology", s.ram.slots[0].part_number = "CT16G56C46U5.M8G1";
    CHECK(part_note(s, ComponentId::Motherboard).maker == "ASUS PRIME B650M-R" && part_note(s, ComponentId::Chipset).maker == "AMD B650");
    CHECK(part_note(s, ComponentId::Ram, 0).maker == "Crucial CT16G56C46U5.M8G1" && part_note(s, ComponentId::Gpu, 0).maker.find("ASUS") != std::string::npos);
}

void test_inside() {
    // Every view has a way back to the stick or the drive, and every part in it a name and an explanation
    int views = 0;
    NandCellSim cell;
    for (int i = 0; i <= static_cast<int>(ComponentId::Last); ++i) {
        const ComponentId id = static_cast<ComponentId>(i);
        CHECK_IN(is_inside_view(id) == (inside_parent(id) != ComponentId::None), component_name(id));
        if (!is_inside_view(id)) continue;
        ++views;
        ComponentId up = id;
        for (int n = 0; n < 5 && is_inside_view(up); ++n) up = inside_parent(up);
        CHECK_IN(up == (ram_depth(id) > 0 ? ComponentId::Ram : ComponentId::Ssd), component_name(id));
        for (const char* type : {"DDR5", "DDR4", "DDR3L", "LPDDR5X", "LPDDR4X", ""}) {
            for (cell.bits = 1; cell.bits <= 4; ++cell.bits) {
                const std::vector<InsideBox> boxes = inside_layout(id, dram_spec(type), cell);
                CHECK_IN(!boxes.empty(), component_name(id));
                for (size_t a = 0; a < boxes.size(); ++a) {
                    const InsideBox& b = boxes[a];
                    CHECK_IN(inside_name(b.part)[0] != '\0' && inside_text(b.part)[0] != '\0', component_name(id));
                    CHECK_IN(std::abs(b.center.x) + b.size.x * 0.5f <= kTrayWidth * 0.5f && std::abs(b.center.z) + b.size.z * 0.5f <= kTrayDepth * 0.5f, inside_name(b.part));
                    for (size_t c = a + 1; c < boxes.size(); ++c) {
                        const InsideBox& o = boxes[c];
                        CHECK_IN(std::abs(b.center.x - o.center.x) > (b.size.x + o.size.x) * 0.5f - 0.001f || std::abs(b.center.z - o.center.z) > (b.size.z + o.size.z) * 0.5f - 0.001f,
                                 std::string(inside_name(b.part)) + " / " + inside_name(o.part));
                    }
                }
            }
        }
    }
    CHECK(views == 7);
    CHECK(dram_spec("DDR5").banks() == 32 && dram_spec("DDR4").banks() == 16 && dram_spec("DDR3L").banks() == 8 && dram_spec("LPDDR5X").banks() == 16);
    CHECK(!dram_spec("").known() && !dram_spec("RDRAM").known());

    // The upright tray and the mouse agree about what is where
    const InsideFrame frame{{1.0f, 2.0f, 3.0f}, true};
    const Vector3 p{0.3f, 0.1f, -0.7f}, q = frame.out(p), back = frame.in(Ray{q, {0.0f, 0.0f, 0.0f}}).position;
    CHECK(std::abs(back.x - p.x) < 1e-5f && std::abs(back.y - p.y) < 1e-5f && std::abs(back.z - p.z) < 1e-5f);

    DramBankSim bank;
    bank.manual = true;
    auto settle = [&] { for (int i = 0; i < 400; ++i) bank.update(1.0f / 60.0f); };
    bank.request(4, 1);
    CHECK(!bank.last_hit && bank.step == DramBankSim::Step::Open);
    settle();
    CHECK(bank.open_row == 4 && bank.step == DramBankSim::Step::Rest);
    bank.request(4, 2);
    CHECK(bank.last_hit && bank.step == DramBankSim::Step::Read);
    settle();
    bank.request(5, 2);
    CHECK(!bank.last_hit && bank.step == DramBankSim::Step::Close && bank.hits == 1 && bank.misses == 2);
    settle();
    CHECK(bank.open_row == 5);
    bank.manual = false;
    for (int i = 0; i < 20000; ++i) {
        bank.update(1.0f / 60.0f);
        CHECK(bank.row >= 0 && bank.row < DramBankSim::kRows && bank.col >= 0 && bank.col < DramBankSim::kCols);
    }
    CHECK(bank.hits > bank.misses);

    DramCellSim dram;
    for (int i = 0; i < 3000; ++i) dram.update(1.0f / 60.0f);
    CHECK(!dram.lost()); // Refreshed in time
    dram.refresh = false;
    for (int i = 0; i < 600; ++i) dram.update(1.0f / 60.0f);
    CHECK(dram.lost());
    dram.read();
    CHECK(dram.last_read == 0);

    NandBlockSim block;
    block.manual = true;
    for (int i = 0; i < NandBlockSim::kPages; ++i) block.write();
    CHECK(block.full() && block.erased == 0);
    block.rewrite(); // Nothing free: the live pages move away and the whole block is erased
    CHECK(block.erased == 1 && block.moved == NandBlockSim::kPages - 1 && block.count(NandBlockSim::Page::Live) == 1);
    block.manual = false;
    for (int i = 0; i < 20000; ++i) {
        block.update(1.0f / 60.0f);
        for (int k = 0; k < NandBlockSim::kPages; ++k) CHECK((block.pages[static_cast<size_t>(k)] == NandBlockSim::Page::Empty) == (k >= block.next));
    }
    CHECK(block.erased > 3);

    for (int bits = 1; bits <= 4; ++bits) {
        cell.set_bits(bits);
        CHECK(cell.value(0) == std::string(static_cast<size_t>(bits), '1') && cell.level < cell.levels());
        for (int l = 1; l < cell.levels(); ++l) {
            int changed = 0;
            for (int b = 0; b < bits; ++b) changed += cell.value(l)[static_cast<size_t>(b)] != cell.value(l - 1)[static_cast<size_t>(b)] ? 1 : 0;
            CHECK(changed == 1);
        }
    }

    // Down and up again on every example machine. Outside and inside are never on screen together.
    for (const MockProfile& profile : mock_profiles()) {
        MockTelemetryProvider mock(profile.name);
        mock.poll(0.25);
        const SystemSnapshot& s = mock.snapshot();
        auto scene = std::make_unique<MotherboardScene>();
        auto run = [&](int frames) {
            for (int i = 0; i < frames; ++i) {
                scene->update(1.0f / 60.0f, s, true, true);
                CHECK_IN(scene->open_stick_alpha() == 0.0f || scene->ram_inside_alpha() == 0.0f, profile.name);
                if (ssd_depth(scene->selected()) > 0) CHECK_IN(scene->drive_alpha(scene->selected_ssd_index()) == 0.0f || scene->inside_alpha() == 0.0f, profile.name);
            }
        };
        run(5);
        for (ComponentId id : {ComponentId::Ram, ComponentId::RamChip, ComponentId::RamBank, ComponentId::RamCell, ComponentId::RamChip}) {
            scene->focus_component(id);
            run(90);
            CHECK_IN(scene->selected() == id && (id == ComponentId::Ram || scene->inside_alpha() == 1.0f), profile.name);
        }
        for (size_t d = 0; d < s.ssd.drives.size(); ++d) {
            const bool opens = scene->drive_opens(s, static_cast<int>(d));
            CHECK_IN(!opens || has_flash_inside(s.ssd.drives[d].kind), profile.name);
            scene->focus_ssd(static_cast<int>(d));
            run(20);
            for (ComponentId id : {ComponentId::SsdController, ComponentId::SsdNand, ComponentId::SsdBlock, ComponentId::SsdCell}) {
                if (scene->selected() == ComponentId::Motherboard) break;
                scene->focus_component(id);
                run(90);
                CHECK_IN(opens ? scene->selected() == id && scene->inside_alpha() == 1.0f : scene->selected() == ComponentId::Motherboard, profile.name);
            }
        }
        scene->focus_component(ComponentId::Motherboard);
        run(90);
        for (size_t d = 0; d < s.ssd.drives.size(); ++d) CHECK_IN(scene->drive_alpha(static_cast<int>(d)) == 1.0f, profile.name);
    }
}

void test_opening() {
    // Outside and inside of a part are never on screen together, whichever way and however quickly one clicks
    ViewSwitch v;
    int wanted = 0;
    for (int i = 0; i < 4000; ++i) {
        if (i % 37 == 0 || i % 11 == 0) wanted = (i * 7 / 11) % 4;
        const float before = v.of(v.shown());
        const int was = v.shown();
        v.update(1.0f / 60.0f, wanted, i % 300 < 20);
        int seen = 0;
        for (int k = 0; k < 4; ++k) seen += v.of(k) > 0.0f ? 1 : 0;
        CHECK(seen <= 1);
        CHECK(was == v.shown() || (before < 0.35f && v.of(v.shown()) == 0.0f)); // Changes only while nothing is seen
    }
    for (int i = 0; i < 60; ++i) v.update(1.0f / 60.0f, 2);
    CHECK(v.shown() == 2 && v.of(2) == 1.0f);
    v.drop_inside();
    CHECK(v.shown() == 0 && v.of(0) == 0.0f);

    // Target, distance and direction of the camera arrive together at any pace, so the picture never slides
    MockTelemetryProvider mock("nvidia");
    mock.poll(0.25);
    for (const float dt : {1.0f / 144.0f, 1.0f / 30.0f}) {
        auto scene = std::make_unique<MotherboardScene>();
        for (int i = 0; i < 300; ++i) scene->update(dt, mock.snapshot(), true, true);
        for (ComponentId id : {ComponentId::Gpu, ComponentId::Cpu, ComponentId::Ssd, ComponentId::Chipset, ComponentId::Motherboard}) {
            auto pose = [&] {
                const Camera3D& c = scene->camera();
                const float x = c.position.x - c.target.x, y = c.position.y - c.target.y, z = c.position.z - c.target.z;
                const float far = std::sqrt(x * x + y * y + z * z);
                return std::array<float, 6>{c.target.x, c.target.y, c.target.z, far, std::atan2(x, z), std::asin(y / far)};
            };
            const auto from = pose();
            scene->focus_component(id);
            std::vector<std::array<float, 6>> way;
            for (int i = 0; i < static_cast<int>(3.0f / dt); ++i) {
                scene->update(dt, mock.snapshot(), true, true);
                way.push_back(pose());
            }
            const auto to = way.back();
            for (const auto& at : way) {
                float low = 2.0f, high = -1.0f;
                for (size_t k = 0; k < 6; ++k) {
                    if (std::abs(to[k] - from[k]) < 0.05f) continue;
                    const float done = (at[k] - from[k]) / (to[k] - from[k]);
                    low = std::min(low, done);
                    high = std::max(high, done);
                }
                CHECK_IN(high - low < 0.02f && high < 1.01f, component_name(id));
            }
        }
    }
}

void test_journey() {
    // The marker never jumps: not between stages, not when a new sample changes the pace
    float largest = 0.0f;
    const char* exes[] = {"blender.exe", "chrome.exe", "python.exe", "notepad.exe"};
    for (const MockProfile& p : mock_profiles()) {
        for (const char* exe : exes) {
            const std::string what = std::string(p.name) + " " + exe;
            MockTelemetryProvider mock(p.name);
            if (std::strcmp(p.name, "dual") == 0) mock.select_gpu(3); // The card farthest from the processor
            mock.poll(0.25);
            auto scene = std::make_unique<MotherboardScene>();
            constexpr float dt = 1.0f / 60.0f;
            for (int i = 0; i < 30; ++i) scene->update(dt, mock.snapshot(), true, true);
            scene->start_process_lifecycle(exe, 4120, 900, false, false, mock.snapshot());
            scene->update(dt, mock.snapshot(), true, true);
            Vector3 last = scene->journey_marker();
            float worst = 0.0f;
            int stages = 0, stage = -1, frames = 0;
            while (scene->lifecycle().playing && ++frames < 60 * 60) {
                if (frames % 15 == 0) mock.poll(0.25);
                const float load = 50.0f + 50.0f * std::sin(static_cast<float>(frames / 60) * 1.9f);
                scene->set_process_usage(sample_usage(exe, 4120, load));
                scene->update(dt, mock.snapshot(), true, true);
                if (scene->lifecycle().stage == LifecycleStage::Running) break; // The marker is gone by then
                if (scene->lifecycle().stage_index != stage) {
                    ++stages;
                    stage = scene->lifecycle().stage_index;
                }
                const Vector3 at = scene->journey_marker();
                CHECK_IN(std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z), what);
                const float dx = at.x - last.x, dy = at.y - last.y, dz = at.z - last.z;
                worst = std::max(worst, std::sqrt(dx * dx + dy * dy + dz * dz));
                last = at;
            }
            CHECK_IN(scene->lifecycle().stage == LifecycleStage::Running, what);
            CHECK_IN(stages >= 4, what);
            CHECK_IN(worst < 0.30f, what + " step " + std::to_string(worst)); // The board is about 10 wide
            largest = std::max(largest, worst);
        }
    }

    std::printf("  largest step of the marker in one frame: %.3f\n", largest);

    // A paused recording holds the journey, slow motion slows it down
    MockTelemetryProvider mock("amd");
    mock.poll(0.25);
    auto scene = std::make_unique<MotherboardScene>();
    scene->update(0.016f, mock.snapshot(), true, true);
    scene->start_process_lifecycle("blender.exe", 0, 2400, false, false, mock.snapshot());
    scene->set_time_scale(0.0f);
    for (int i = 0; i < 60; ++i) scene->update(0.016f, mock.snapshot(), true, true);
    CHECK(scene->lifecycle().stage_elapsed == 0.0f);
    scene->set_time_scale(0.25f);
    for (int i = 0; i < 60; ++i) scene->update(0.016f, mock.snapshot(), true, true);
    CHECK(near(scene->lifecycle().stage_elapsed, 0.24, 0.02));

    // Launches from before a jump start nothing, later ones do
    scene->stop_process_lifecycle();
    scene->set_time_scale(1.0f);
    mock.trigger_demo_spike(ComponentId::Motherboard);
    scene->skip_launches(mock.snapshot());
    scene->update(0.016f, mock.snapshot(), true, true);
    CHECK(!scene->lifecycle().active && !scene->lifecycle().has_pending_toast);
    mock.trigger_demo_spike(ComponentId::Motherboard);
    scene->update(0.016f, mock.snapshot(), true, true);
    CHECK(scene->lifecycle().active && scene->lifecycle().has_pending_toast);

    // A measured zero stops the flow, a missing value keeps the symbolic pace
    JourneyChannel zero;
    zero.source = ValueSource::Measured;
    CHECK(journey_flow_speed(zero) == 0.0f && journey_packet_count(zero) == 0);
    CHECK(journey_flow_speed(JourneyChannel{}) > 0.0f);

    // An estimate keeps the pace of its value, but never counts as measured
    JourneyChannel guess;
    guess.source = ValueSource::Estimated;
    guess.activity = 0.8f;
    CHECK(!guess.known() && !guess.idle() && journey_packet_count(guess) == 5 && journey_flow_speed(guess) > 1.0f);
    guess.activity = 0.0f;
    CHECK(guess.idle() && journey_packet_count(guess) == 0);
}

// Windows' values under WSL: nothing old or foreign may look live
void test_host_link() {
    CHECK(host_link_state(false, 0.0) == HostLink::Waiting);
    CHECK(host_link_state(false, kHostFirstWaitSec + 0.1) == HostLink::Lost);
    CHECK(host_link_state(true, 1.2) == HostLink::Live);
    CHECK(host_link_state(true, kHostStaleSec + 0.1) == HostLink::Lost);

    SystemSnapshot s;
    s.ram.total_mb = 32768;
    CHECK(!missing_text(s) && !missing_ram_text(s));
    s.ram.total_mb = 0;
    CHECK(!missing_text(s) && missing_ram_text(s));
    s.host_link = HostLink::Lost;
    CHECK(missing_text(s) && missing_ram_text(s));

    // The curve of a recording has a gap there, not a zero
    MockTelemetryProvider mock("amd");
    Recorder recorder;
    mock.poll(0.25);
    SystemSnapshot shown = mock.snapshot();
    recorder.push(0.0, 0, shown, {});
    shown.host_link = HostLink::Lost;
    recorder.push(1.0, 1000, shown, {});
    auto player = RecordingPlayer::create(recorder.copy());
    CHECK(player != nullptr);
    if (player) {
        CHECK(player->history(0.0).cpu >= 0.0f && player->history(0.0).ram > 0.0f);
        const auto h = player->history(1.0);
        CHECK(h.cpu < 0.0f && h.ram < 0.0f && h.disk < 0.0f);
    }
}

// Carry-in of the full adders set by hand: checked against plain arithmetic for every input
void test_carry_in() {
    DigitalLogicSim sim;
    for (AluOp op : {AluOp::Add, AluOp::Sub}) {
        for (int ab = 0; ab < 256; ++ab) {
            const int a = ab & 15, b = ab >> 4, b_eff = op == AluOp::Sub ? (~b & 15) : b;
            for (int bit = 0; bit < 4; ++bit) {
                sim = DigitalLogicSim{};
                sim.input_a = static_cast<uint8_t>(a);
                sim.input_b = static_cast<uint8_t>(b);
                sim.op = op;
                sim.evaluate();
                const DigitalLogicSim real = sim;
                const int first = op == AluOp::Sub ? 1 : 0;
                CHECK(real.result == ((a + b_eff + first) & 15) && real.adder_carry_out() == (a + b_eff + first > 15));
                CHECK(real.flag_carry == (op == AluOp::Sub ? a < b : a + b > 15)); // A subtraction sets CF when it borrows

                sim.toggle_carry_in(bit);
                sim.evaluate();
                CHECK(sim.manual_mode && sim.carry_in_forced(bit) && sim.carry_in(bit) != real.carry_in(bit));
                CHECK(sim.chain_carry_in(bit) == real.carry_in(bit)); // The value to go back to
                // The bits below stay, the bits from here on add up with the new carry
                const int low = (1 << bit) - 1;
                const int high = (a >> bit) + (b_eff >> bit) + (sim.carry_in(bit) ? 1 : 0);
                CHECK((sim.result & low) == (real.result & low) && (sim.result >> bit) == (high & (15 >> bit)));
                CHECK(sim.adder_carry_out() == (high > (15 >> bit)));
                CHECK(sim.flag_zero == (sim.result == 0) && sim.flag_sign == (sim.result > 7));
                CHECK(sim.flag_overflow == (sim.carry_in(3) != sim.adder_carry_out()));
                for (int k = 0; k < 4; ++k) {
                    const int sum = ((a >> k) & 1) + ((b_eff >> k) & 1) + (sim.carry_in(k) ? 1 : 0);
                    CHECK(((sim.fa_sums >> k) & 1) == (sum & 1) && ((sim.fa_carries >> k) & 1) == (sum >> 1));
                }

                // Both ways back give the real sum again
                const DigitalLogicSim forced = sim;
                sim.toggle_carry_in(bit);
                sim.evaluate();
                CHECK(sim.cin_forced == 0 && sim.result == real.result && sim.fa_carries == real.fa_carries);
                sim = forced;
                sim.release_carry_in();
                sim.evaluate();
                CHECK(sim.cin_forced == 0 && sim.result == real.result && sim.flag_overflow == real.flag_overflow);
            }
        }
    }
    // The clock keeps a hand-set carry in manual mode and drops it in live mode
    sim = DigitalLogicSim{};
    sim.toggle_carry_in(0);
    sim.step_clock();
    CHECK(sim.carry_in_forced(0) && sim.result == 9);
    sim.manual_mode = false;
    sim.step_clock();
    CHECK(sim.cin_forced == 0);

    // Signed overflow and the operations without the adder, against plain arithmetic
    auto as_signed = [](int v) { return (v & 8) ? (v & 15) - 16 : v & 15; };
    for (int ab = 0; ab < 256; ++ab) {
        const int a = ab & 15, b = ab >> 4;
        for (AluOp op : {AluOp::Add, AluOp::Sub, AluOp::And, AluOp::Or, AluOp::Xor, AluOp::Shl}) {
            DigitalLogicSim t;
            t.input_a = static_cast<uint8_t>(a);
            t.input_b = static_cast<uint8_t>(b);
            t.op = op;
            t.evaluate();
            int want = 0;
            bool cf = false, of = false;
            switch (op) {
                case AluOp::Add: want = a + b; cf = want > 15; of = as_signed(a) + as_signed(b) != as_signed(want); break;
                case AluOp::Sub: want = a - b; cf = a < b; of = as_signed(a) - as_signed(b) != as_signed(want); break;
                case AluOp::And: want = a & b; break;
                case AluOp::Or:  want = a | b; break;
                case AluOp::Xor: want = a ^ b; break;
                case AluOp::Shl: want = a << 1; cf = a > 7; of = as_signed(a) * 2 != as_signed(want); break;
            }
            CHECK(t.result == (want & 15) && t.flag_carry == cf && t.flag_overflow == of);
            CHECK(t.flag_zero == ((want & 15) == 0) && t.flag_sign == ((want & 8) != 0));
        }
    }
}

// The register bit takes D over at the rising edge and at no other time
void test_flip_flop() {
    for (int reg = 0; reg < 4; ++reg) {
        for (int bit = 0; bit < 8; ++bit) {
            DigitalLogicSim sim;
            sim.evaluate();
            sim.inspect(reg, bit);
            sim.manual_mode = true;
            if (sim.clk_high) sim.toggle_clock();
            CHECK(!sim.clk_high && sim.ff_master() == sim.ff_d()); // Low: the master follows D
            const bool q = sim.ff_q();
            for (int i = 0; i < 3; ++i) {
                sim.toggle_d();
                CHECK(sim.ff_master() == sim.ff_d() && sim.ff_q() == q);
            }
            if (sim.ff_d() == q) sim.toggle_d();
            const bool d = sim.ff_d();
            sim.toggle_clock(); // Rising edge
            CHECK(sim.clk_high && sim.ff_q() == d);
            sim.toggle_d(); // High: a change of D reaches neither latch
            CHECK(sim.ff_d() != d && sim.ff_q() == d && sim.ff_master() == d);
            sim.toggle_clock(); // Falling edge: the master opens, Q stays
            CHECK(!sim.clk_high && sim.ff_q() == d && sim.ff_master() == sim.ff_d());
        }
    }
    DigitalLogicSim live; // The live clock stores what was calculated in the cycle before
    live.evaluate();
    for (int i = 0; i < 50; ++i) {
        const uint8_t result = live.result, rip = live.regs[2];
        live.step_clock();
        CHECK((live.regs[0] & 15) == result && live.regs[2] == static_cast<uint8_t>(rip + 4));
    }
}

void test_mmu() {
    MmuSimState m;
    for (uint64_t va : {0x00007FF6A23418B0ULL, 0x0000000000001234ULL, 0x00007FFFFFFFFFFFULL}) {
        m.virtual_addr = va;
        decode_mmu_address(m);
        const uint64_t back = (uint64_t{m.pml4_idx} << 39) | (uint64_t{m.pdpt_idx} << 30) | (uint64_t{m.pd_idx} << 21) |
                              (uint64_t{m.pt_idx} << 12) | m.page_offset;
        CHECK(back == va && m.phys_addr == ((m.phys_frame << 12) | (va & 0xFFF)));
    }
    // Only a system that reads pages from a disk shows such an access
    bool soft = false, hard = false;
    for (int i = 0; i < 64; ++i) {
        CHECK(!is_fault(next_mmu_scenario(i, 0, {})) && next_mmu_scenario(i, 5000, {}) != MmuScenario::HardFault);
        CHECK(next_mmu_scenario(i, 5000, {true, 0.0f}) != MmuScenario::HardFault);
        soft = soft || next_mmu_scenario(i, 5000, {}) == MmuScenario::SoftFault;
        hard = hard || next_mmu_scenario(i, 5000, {true, 12.0f}) == MmuScenario::HardFault;
    }
    CHECK(soft && hard);
}

// Nothing on screen may be made up: what a system does not tell stays unread, also through a recording
void test_measured_only() {
    MockTelemetryProvider mock("nvidia");
    for (int i = 0; i < 8; ++i) mock.poll(0.25);
    SystemSnapshot s = mock.snapshot();
    s.cpu.temp_c = s.cpu.power_watts = s.ssd.temp_c = s.ram.hard_faults_per_sec = {};
    s.chipset = {};
    s.cpu.cores[0].freq_mhz = s.cpu.cores[0].temp_c = s.cpu.cores[0].iowait_pct = {};
    s.cpu.cores[1].freq_mhz = {true, 4321.0f};
    s.cpu.cores[1].temp_c = {true, 0.0f}; // Measured zero stays a measurement
    s.self = {{true, 1.5f}, {}};
    s.ram.processes[0].own_mb = {true, 12.0f};
    s.ram.processes[1].own_mb = {};
    ProcessUsage u;
    u.name = "a.exe";
    u.sample_seq = 3;
    u.kernel_pct = {true, 2.0f};
    u.threads = {true, 17.0f};
    u.hard_faults_per_sec = {};
    Recorder recorder;
    recorder.push(0.0, 0, s, u);
    auto player = RecordingPlayer::create(recorder.copy());
    CHECK(player != nullptr);
    if (!player) return;
    const SystemSnapshot& p = player->snapshot();
    CHECK(!p.cpu.temp_c.valid && !p.cpu.power_watts.valid && !p.ssd.temp_c.valid && !p.ram.hard_faults_per_sec.valid);
    CHECK(!p.chipset.vrm_temp_c.valid && !p.chipset.pch_temp_c.valid && !p.chipset.fan_cpu_rpm.valid && !p.chipset.fan_case_rpm.valid);
    CHECK(!p.cpu.cores[0].freq_mhz.valid && !p.cpu.cores[0].temp_c.valid && !p.cpu.cores[0].iowait_pct.valid);
    CHECK(p.cpu.cores[1].freq_mhz.valid && p.cpu.cores[1].freq_mhz.value == 4321.0f && p.cpu.cores[1].temp_c.valid);
    CHECK(p.self.app_cpu_pct.valid && p.self.app_cpu_pct.value == 1.5f && !p.self.helper_cpu_pct.valid);
    CHECK(p.ram.processes[0].memory_mb() == 12 && !p.ram.processes[1].own_mb.valid);
    const ProcessUsage back = player->usage();
    CHECK(back.kernel_pct.valid && back.threads.value == 17.0f && !back.hard_faults_per_sec.valid);

    // Names: the whole word counts, not a part of it
    using P = AppWorkloadProfile;
    const std::pair<const char*, P> names[] = {
        {"obs64.exe", P::HeavyGpu3D}, {"Obsidian.exe", P::MultiProcBrowser}, {"git.exe", P::CliComputeDaemon}, {"digital.exe", P::LightweightGui},
        {"javaw.exe", P::LightweightGui}, {"java.exe", P::CliComputeDaemon}, {"python3.12", P::CliComputeDaemon}, {"node.exe", P::CliComputeDaemon},
        {"nodepad.exe", P::LightweightGui}, {"r5apex.exe", P::HeavyGpu3D}, {"idea64.exe", P::MultiProcBrowser}, {"ideal.exe", P::LightweightGui},
        {"notepad.exe", P::LightweightGui}, {"Game-Win64-Shipping.exe", P::HeavyGpu3D}, {"Code.exe", P::MultiProcBrowser}, {"decoder.exe", P::LightweightGui}};
    for (const auto& [name, want] : names) CHECK_IN(classify_exe_profile(name) == want, name);
}

#if defined(__linux__)
// Sensors of an invented computer, laid out like /sys
void test_sensors() {
    namespace fs = std::filesystem;
    TempFile dir("sys");
    const fs::path sys = dir.path;
    fs::remove_all(sys);
    auto put = [&](const std::string& file, const std::string& text) {
        fs::create_directories((sys / file).parent_path());
        std::ofstream(sys / file) << text << "\n";
    };
    const std::string hw = "class/hwmon/hwmon";
    put(hw + "0/name", "coretemp");
    put(hw + "0/temp1_label", "Package id 0"), put(hw + "0/temp1_input", "61000");
    put(hw + "0/temp2_label", "Core 0"), put(hw + "0/temp2_input", "55000");
    put(hw + "0/temp3_label", "Core 4"), put(hw + "0/temp3_input", "58000");
    put(hw + "1/name", "nct6798");
    put(hw + "1/temp1_label", "PCH_CHIP_TEMP"), put(hw + "1/temp1_input", "0"); // Not connected
    put(hw + "1/temp2_label", "VRM MOS"), put(hw + "1/temp2_input", "47500");
    put(hw + "1/fan1_input", "900"); // Nobody says what hangs on it
    put(hw + "1/fan2_label", "CPU Fan"), put(hw + "1/fan2_input", "1234");
    put(hw + "2/name", "nvme"), put(hw + "2/temp1_input", "-273150");
    for (int i = 0; i < 4; ++i) {
        const std::string cpu = "devices/system/cpu/cpu" + std::to_string(i) + "/topology/";
        put(cpu + "physical_package_id", "0"), put(cpu + "core_id", i < 2 ? "0" : "4");
    }
    put("class/powercap/intel-rapl:0/name", "package-0");
    put("class/powercap/intel-rapl:0/max_energy_range_uj", "100000000");
    put("class/powercap/intel-rapl:0/energy_uj", "90000000");

    SystemSnapshot s;
    s.ssd.device_name = "nvme0n1";
    for (int i = 0; i < 4; ++i) {
        CpuCoreMetrics c;
        c.id = i;
        s.cpu.cores.push_back(c);
    }
    LinuxSensors sensors(sys);
    sensors.poll(s, 10.0);
    CHECK(s.cpu.temp_c.valid && s.cpu.temp_c.value == 61.0f && !s.cpu.power_watts.valid);
    CHECK(s.cpu.cores[1].temp_c.value == 55.0f && s.cpu.cores[2].temp_c.value == 58.0f && s.cpu.cores[3].temp_c.valid);
    CHECK(s.chipset.vrm_temp_c.valid && s.chipset.vrm_temp_c.value == 47.5f && !s.chipset.pch_temp_c.valid);
    CHECK(s.chipset.fan_cpu_rpm.valid && s.chipset.fan_cpu_rpm.value == 1234.0f && !s.chipset.fan_case_rpm.valid && !s.ssd.temp_c.valid);
    put("class/powercap/intel-rapl:0/energy_uj", "20000000"); // The counter started over: 30 J in 2 s
    sensors.poll(s, 12.0);
    CHECK(s.cpu.power_watts.valid && std::abs(s.cpu.power_watts.value - 15.0f) < 0.01f);
    fs::remove(sys / "class/powercap/intel-rapl:0/energy_uj");
    sensors.poll(s, 14.0);
    CHECK(!s.cpu.power_watts.valid);
    fs::remove_all(sys);
}
#endif

// Reads slowly and counts how it is called
class SlowProvider final : public ITelemetryProvider {
public:
    explicit SlowProvider(std::atomic<int>& calls) : calls_(calls) {}
    void poll(double) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        snapshot_.uptime_sec += 1.0;
        snapshot_.ram.used_mb = static_cast<uint64_t>(snapshot_.uptime_sec) * 7; // Always fits the line above
        ++calls_;
    }
    const SystemSnapshot& snapshot() const override { return snapshot_; }
    void trigger_demo_spike(ComponentId) override {}
    void select_gpu(int index) override { snapshot_.gpu_index = index; }

private:
    std::atomic<int>& calls_;
    SystemSnapshot snapshot_;
};

void test_background() {
    using clock = std::chrono::steady_clock;
    std::atomic<int> calls{0};
    {
        BackgroundProvider provider(std::make_unique<SlowProvider>(calls), 0.05);
        provider.select_gpu(3);
        double slowest = 0.0, last = 0.0;
        const auto start = clock::now();
        while (std::chrono::duration<double>(clock::now() - start).count() < 1.5) {
            const SystemSnapshot& held = provider.snapshot();
            const double before = held.uptime_sec;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            CHECK(held.uptime_sec == before); // The picture's copy does not change under it
            const auto t = clock::now();
            provider.poll(0.0);
            slowest = std::max(slowest, std::chrono::duration<double>(clock::now() - t).count());
            const SystemSnapshot& s = provider.snapshot();
            CHECK(s.uptime_sec >= last && s.ram.used_mb == static_cast<uint64_t>(s.uptime_sec) * 7);
            last = s.uptime_sec;
        }
        CHECK(last >= 3.0 && provider.snapshot().gpu_index == 3);
        CHECK_IN(slowest < 0.1, std::to_string(slowest)); // Shorter than one reading: it does not wait for it
    }
    const int after = calls;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(calls == after);
}

std::string g_self;

uint32_t own_pid() {
#if defined(_WIN32)
    return static_cast<uint32_t>(_getpid());
#else
    return static_cast<uint32_t>(getpid());
#endif
}

// Reads the machine the test runs on
void test_provider() {
    using clock = std::chrono::steady_clock;
    auto provider = create_telemetry_provider(false);
    auto poll_until = [&](double seconds, const std::function<bool()>& done) {
        const auto end = clock::now() + std::chrono::duration<double>(seconds);
        while (clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            provider->poll(0.25);
            if (done()) return true;
        }
        return done();
    };
    const SystemSnapshot& s = provider->snapshot();
    std::printf("  backend: %s\n", s.backend_name.c_str());
    const bool wsl = s.backend_name.find("WSL") != std::string::npos;
    CHECK(poll_until(30.0, [&] { return !s.ram.processes.empty() && s.ram.total_mb > 0 && (!wsl || (s.ram.processes_per_pid && s.host_link == HostLink::Live)); }));
    poll_until(2.5, [] { return false; }); // Rates need a second sample
    CHECK(!s.cpu.cores.empty() && s.cpu.total_usage_pct >= 0.0f && s.cpu.total_usage_pct <= 100.0f);
    for (const CpuCoreMetrics& c : s.cpu.cores) CHECK(c.usage_pct >= 0.0f && c.usage_pct <= 100.0f);
    CHECK(s.ram.used_mb > 0 && s.ram.used_mb <= s.ram.total_mb);
    CHECK(s.ram.blocks.size() == 128);

    // What was read can be recorded and played
    Recorder recorder;
    recorder.push(0.0, 0, s, {});
    auto player = RecordingPlayer::create(recorder.copy());
    CHECK(player != nullptr);
    if (player) CHECK(encode_all(player->snapshot(), player->usage()) == encode_all(s, {}));

    // Usage of one exe: this test itself, or under WSL, where Windows is measured, the largest Windows process
    const ProcessMemInfo largest = s.ram.processes.front();
    ProcessTarget target{wsl ? largest.name : "mb_tests", wsl ? largest.pid : own_pid(), false};
    std::atomic<bool> stop{false};
    std::thread work([&] { while (!stop && !wsl) {} });
    // This test is a small program, so it takes a known amount of memory of its own to be measured
    const std::vector<char> own_memory(32u << 20, 1);
    {
        ProcessUsageTracker tracker(false);
        tracker.select(target);
        const auto end = clock::now() + std::chrono::seconds(20);
        while (clock::now() < end && !(tracker.usage().sample_seq >= 3 && tracker.usage().cpu_pct.valid)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        const ProcessUsage u = tracker.usage();
        CHECK(u.alive && !u.simulated && u.cpu_pct.valid && (wsl || u.cpu_pct.value > 0.0f));
        // Windows protects a few processes, and those keep their memory to themselves
        CHECK(wsl || (u.ram_mb.valid && u.ram_mb.value > 30.0f && own_memory.back() == 1));
        std::printf("  usage: CPU %.1f%%, RAM %.0f MB\n", u.cpu_pct.value, u.ram_mb.value);
    }
    stop = true;
    work.join();

#if defined(_WIN32)
    // A second copy of this program opens and closes; both have to be noticed under its own PID
    const uint64_t seen = s.recent_launches.empty() ? 0 : s.recent_launches.back().seq_id;
    std::thread child([] { std::system(("\"\"" + g_self + "\" child\"").c_str()); });
    uint32_t pid = 0;
    CHECK(poll_until(15.0, [&] {
        for (const ProcessLaunchEvent& l : s.recent_launches) {
            if (l.seq_id > seen && l.name == "mb_tests.exe") pid = l.pid;
        }
        return pid != 0;
    }));
    CHECK(pid != own_pid());
    const std::string closed = "Kapandı: mb_tests.exe (PID " + std::to_string(pid) + ",";
    CHECK(poll_until(15.0, [&] {
        for (const MotherboardEvent& e : s.events) {
            if (e.message.rfind(closed, 0) == 0) return true;
        }
        return false;
    }));
    child.join();
#endif
}

RawDetail raw_detail(DetailPart part, double t) {
    RawDetail d;
    d.part = part;
    d.ok = true;
    d.time_sec = t;
    d.processes = {{10, 5, 100, "app.exe"}};
    return d;
}
RawThread thread(uint32_t tid, uint64_t start, double cpu_sec, ThreadState state = ThreadState::Event) {
    return {10, tid, start, true, static_cast<uint64_t>(cpu_sec * 1e7), state, -1, {}};
}

void test_detail() {
    const ProcessTarget one{"app.exe", 10, false}, all{"App.exe", 10, true};

    // Load of a thread is its CPU time between two readings; one reading gives none
    ExeDetailBuilder b;
    RawDetail r = raw_detail(DetailPart::Threads, 10.0);
    r.threads = {thread(1, 100, 50.0), thread(2, 101, 7.0), thread(3, 102, 1.0)};
    ExeDetail d = b.update(one, r);
    CHECK(d.alive && d.threads.size() == 3 && !d.threads[0].core_pct.valid && thread_summary(d).empty());
    r.time_sec = 12.0;
    r.threads = {thread(1, 100, 50.0), thread(2, 101, 8.5, ThreadState::Running), thread(3, 150, 0.2), thread(4, 151, 40.0), thread(5, 152, 0.1)};
    r.threads[4].has_cpu = false;
    d = b.update(one, r);
    CHECK(d.threads[0].tid == 2 && near(d.threads[0].core_pct.value, 75.0) && near(d.interval_sec, 2.0));
    CHECK(d.threads[1].tid == 3 && near(d.threads[1].core_pct.value, 10.0)); // A reused number starts from zero
    CHECK(d.threads[2].tid == 1 && d.threads[2].core_pct.valid && d.threads[2].core_pct.value == 0.0f && d.threads[2].first);
    CHECK(!d.threads[3].core_pct.valid && !d.threads[4].core_pct.valid); // 40 s of work in 2 s is an old thread, not a busy one
    CHECK(d.working == 2 && d.states[static_cast<size_t>(ThreadState::Running)] == 1);
    CHECK_IN(thread_summary(d) == "Son 2 saniyedeki işin %88 kadarını tek bir iş parçacığı yaptı.", thread_summary(d));
    r.time_sec = 14.0;
    d = b.update(one, r);
    CHECK_IN(d.working == 0 && thread_summary(d).find("boşta") != std::string::npos, thread_summary(d));
    r.time_sec = 60.0; // Closed for a while: the average would not be about now
    CHECK(b.update(one, r).interval_sec == 0.0);
    r.time_sec = 62.0;
    CHECK(b.update(one, r).interval_sec > 0.0);
    CHECK(!b.update(one, RawDetail{}).readable);
    r.time_sec = 64.0;
    CHECK(b.update(one, r).interval_sec == 0.0);
    r.processes[0].start_id = 999; // Another program got the PID
    CHECK(!b.update(one, r).alive);
    CHECK(ExeDetailBuilder().update(all, r).alive);

    // Tree: 20 started 21 and 22, 21 started a helper; 30 claims a parent that is younger than itself
    r = raw_detail(DetailPart::Tree, 1.0);
    r.processes = {{4, 0, 1, "System"}, {5, 4, 50, "explorer.exe"}, {20, 5, 100, "app.exe"}, {21, 20, 101, "app.exe"},
                   {22, 20, 102, "app.exe"}, {23, 20, 103, "app.exe"}, {40, 21, 110, "helper.exe"}, {41, 40, 111, "conhost.exe"},
                   {30, 41, 60, "other.exe"}, {31, 777, 61, "orphan.exe"}};
    d = ExeDetailBuilder().update(all, r);
    CHECK(d.process_count == 4 && d.children == 2 && d.started_by == "explorer.exe" && d.started_by_pid == 5);
    CHECK(d.tree.size() == 5);
    CHECK(d.tree[0].pids == std::vector<uint32_t>{20} && d.tree[0].depth == 0);
    CHECK((d.tree[1].pids == std::vector<uint32_t>{22, 23}) && d.tree[1].depth == 1); // Equal leaves share a row
    CHECK(d.tree[2].pids == std::vector<uint32_t>{21} && d.tree[3].name == "helper.exe" && d.tree[3].depth == 2 && !d.tree[3].selected);
    CHECK(d.tree[4].name == "conhost.exe" && d.tree[4].depth == 3);
    d = ExeDetailBuilder().update({"app.exe", 21, false}, r);
    CHECK(d.tree.size() == 3 && d.started_by == "app.exe" && d.started_by_pid == 20);
    CHECK(ExeDetailBuilder().update({"other.exe", 30, false}, r).started_by.empty());
    CHECK(ExeDetailBuilder().update({"orphan.exe", 31, false}, r).started_by.empty());
    r.processes = {{1, 2, 7, "app.exe"}, {2, 1, 7, "app.exe"}, {3, 3, 7, "app.exe"}}; // Nonsense must still end
    CHECK(ExeDetailBuilder().update(all, r).process_count == 3);

    // Libraries: sorted by what they are for, never described beyond what the file says
    auto role = [](const char* file, ModulePlace place = ModulePlace::System, const char* text = "") {
        return module_role({file, text, "", place, 1});
    };
    CHECK(role("D3D11.dll") == ModuleRole::Graphics && role("WS2_32.dll") == ModuleRole::Network && role("ntdll.dll") == ModuleRole::Base);
    CHECK(role("libc.so.6") == ModuleRole::Base && role("libcairo.so.2") == ModuleRole::Interface && role("libssl.so.3") == ModuleRole::Security);
    CHECK(role("mfxyz.dll") == ModuleRole::Other && role("d3d11.dll", ModulePlace::Own) == ModuleRole::Own);
    CHECK(role("nvabc64.dll", ModulePlace::System, "NVIDIA D3D10 Driver") == ModuleRole::Graphics);
    const auto groups = group_modules({{"b.dll", "", "", ModulePlace::Other, 1}, {"a.dll", "", "", ModulePlace::Other, 3}, {"dxgi.dll", "", "", ModulePlace::System, 1}});
    CHECK(groups.size() == 2 && groups[0].role == ModuleRole::Graphics && groups[1].modules[0].file == "a.dll");

    // The panel draws every state, and nothing is asked for unless a part is open and on screen
    MockTelemetryProvider mock("nvidia");
    mock.poll(0.25);
    const SystemSnapshot& s = mock.snapshot();
    auto scene = std::make_unique<MotherboardScene>();
    scene->update(0.016f, s, true, true);
    ProcessPanel panel;
    scene->set_highlighted_process(MotherboardScene::resolve_process_index(s.ram, 0, "chrome.exe"));
    panel.capture_selection(s, *scene);
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1440.0f, 860.0f);
    unsigned char* pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    auto draw = [&](ProcessPanel& pn, const ExeDetail* detail, bool on_screen = true) {
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        pn.detail_panel().begin_frame(detail);
        ImGui::Begin("panel");
        if (on_screen) pn.draw(s, *scene, sample_usage("chrome.exe", 4120, 2.0f));
        ImGui::End();
        ImGui::Render();
        return pn.detail_panel().visible_part();
    };
    CHECK(draw(panel, nullptr) == DetailPart::None); // Closed at the start
    auto backend = create_mock_exe_detail_backend();
    for (DetailPart part : {DetailPart::Threads, DetailPart::Modules, DetailPart::Tree}) {
        panel.detail_panel().open(part);
        CHECK(draw(panel, nullptr) == part);
        CHECK(draw(panel, nullptr, false) == DetailPart::None); // Panel hidden with Tab
        ExeDetailBuilder builder;
        RawDetail first = backend->sample(panel.target(), part);
        builder.update(panel.target(), first);
        first.time_sec += 2.0;
        for (RawThread& t : first.threads) t.cpu_100ns += t.tid * 1000;
        ExeDetail shown = builder.update(panel.target(), first);
        draw(panel, &shown);
        shown.unreadable = shown.partial = 1;
        draw(panel, &shown);
        shown.alive = false;
        draw(panel, &shown);
        shown.readable = false;
        draw(panel, &shown);
    }
    ProcessPanel recorded = panel; // Recordings do not hold these details
    recorded.follow_recording(sample_usage("chrome.exe", 4120, 2.0f));
    CHECK(draw(recorded, nullptr) == DetailPart::None);
    CHECK(panel.compare_with(MotherboardScene::resolve_process_index(s.ram, 0, "clangd.exe"), s, *scene));
    CHECK(draw(panel, nullptr) == DetailPart::None);
    ImGui::DestroyContext();

    // The tracker rests while nobody looks and never shows one exe's data under another name
    ExeDetailTracker tracker(true);
    auto wait = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
    tracker.watch({"chrome.exe", 4120, true}, DetailPart::None);
    wait(300);
    CHECK(tracker.samples() == 0);
    // The first reading may already be there right after watch(), but it is always the watched exe's own
    tracker.watch({"chrome.exe", 4120, true}, DetailPart::Threads);
    auto shown = tracker.detail();
    CHECK(shown->target.name == "chrome.exe" && shown->part == DetailPart::Threads && shown->modules.empty());
    wait(2600);
    CHECK(tracker.detail()->interval_sec > 0.0 && tracker.detail()->simulated && tracker.detail()->working > 0);
    const uint64_t asked = tracker.samples();
    CHECK(asked >= 2 && asked <= 3);
    tracker.watch({"Code.exe", 8812, true}, DetailPart::Modules);
    shown = tracker.detail();
    CHECK(shown->target.name == "Code.exe" && shown->part == DetailPart::Modules && shown->threads.empty());
    wait(300);
    CHECK(tracker.detail()->module_count > 0);
    tracker.watch({"Code.exe", 8812, true}, DetailPart::None);
    const uint64_t before = tracker.samples();
    wait(2500);
    CHECK(tracker.samples() == before && tracker.detail()->part == DetailPart::None);
}

// The inside of real programs on this computer
void test_detail_live() {
#if defined(_WIN32)
    const uint32_t me = static_cast<uint32_t>(_getpid());
    auto backend = create_exe_detail_backend();
#elif defined(__linux__)
    const uint32_t me = static_cast<uint32_t>(getpid());
    auto backend = create_procfs_detail_backend_for_test();
#endif
#if defined(_WIN32) || defined(__linux__)
    std::atomic<bool> stop{false};
    std::thread busy([&] {
        volatile uint64_t x = 0;
        while (!stop.load()) x = x + 1;
    });
    const ProcessTarget self{"mb_tests", me, false};
    ExeDetailBuilder builder;
    builder.update(self, backend->sample(self, DetailPart::Threads));
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    const ExeDetail t = builder.update(self, backend->sample(self, DetailPart::Threads));
    stop = true;
    busy.join();
    CHECK(t.alive && t.unreadable == 0 && t.threads.size() >= 2);
    // How much of a core the busy thread gets depends on what else runs here, that it leads the list does not
    CHECK_IN(t.working >= 1 && t.threads[0].core_pct.value > 1.0f && !t.threads[0].first,
             thread_summary(t) + " %" + std::to_string(t.threads[0].core_pct.value));

    const ExeDetail m = builder.update(self, backend->sample(self, DetailPart::Modules));
    CHECK(m.unreadable == 0 && m.module_count > 0);
    for (const ModuleGroup& g : m.modules) {
        for (const RawModule& x : g.modules) CHECK_IN(x.file.find_first_of("/\\") == std::string::npos, x.file);
    }
    CHECK(std::any_of(m.modules.begin(), m.modules.end(), [](const ModuleGroup& g) { return g.role == ModuleRole::Base; }));

    const ExeDetail r = builder.update(self, backend->sample(self, DetailPart::Tree));
    CHECK(!r.tree.empty() && r.tree[0].pids.front() == me && !r.started_by.empty());

    const ProcessTarget nobody{"mb_no_such_program.exe", 0, true};
    CHECK(!ExeDetailBuilder().update(nobody, backend->sample(nobody, DetailPart::Threads)).alive);
#endif
#if defined(__linux__)
    // Under WSL the app asks Windows instead. The helper program itself is always there to be looked at.
    std::ifstream version("/proc/version");
    const std::string text{std::istreambuf_iterator<char>(version), {}};
    if (text.find("WSL") == std::string::npos && text.find("Microsoft") == std::string::npos) return;
    auto windows = create_exe_detail_backend();
    const ProcessTarget shell{"powershell.exe", 0, true};
    ExeDetailBuilder w;
    w.update(shell, windows->sample(shell, DetailPart::Threads));
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    const ExeDetail wt = w.update(shell, windows->sample(shell, DetailPart::Threads));
    CHECK_IN(wt.alive && wt.interval_sec > 1.0 && wt.threads[0].core_pct.valid, thread_summary(wt));
    const ExeDetail wm = w.update(shell, windows->sample(shell, DetailPart::Modules));
    CHECK(wm.module_count > 10);
    bool described = false;
    for (const ModuleGroup& g : wm.modules) {
        for (const RawModule& x : g.modules) {
            described = described || (x.file == "ntdll.dll" && !x.description.empty() && g.role == ModuleRole::Base);
            CHECK_IN(x.file.find('\\') == std::string::npos, x.file);
        }
    }
    CHECK(described);
    const ExeDetail wr = w.update(shell, windows->sample(shell, DetailPart::Tree));
    CHECK(wr.alive && !wr.tree.empty());
    // One process seen through both queries is still the same process
    std::map<uint32_t, bool> shells;
    for (const ThreadRow& row : wt.threads) shells[row.pid] = true;
    int seen = 0;
    for (const auto& [pid, _] : shells) {
        const ProcessTarget one{"powershell.exe", pid, false};
        ExeDetailBuilder single;
        if (!single.update(one, windows->sample(one, DetailPart::Threads)).alive) continue; // Other tests close theirs
        const bool in_tree = single.update(one, windows->sample(one, DetailPart::Tree)).alive;
        CHECK(in_tree || !ExeDetailBuilder().update(one, windows->sample(one, DetailPart::Threads)).alive);
        if (in_tree) ++seen;
        if (seen == 3) break;
    }
    CHECK(seen > 0);
    std::printf("  powershell.exe: %d processes, %zu threads, %d libraries, %d unreadable\n", wt.process_count, wt.threads.size(), wm.module_count, wm.unreadable);
    // The kernel's own process lets nobody in: that is said, not shown as an empty list
    const ProcessTarget kernel{"System", 4, false};
    const ExeDetail locked = ExeDetailBuilder().update(kernel, windows->sample(kernel, DetailPart::Modules));
    CHECK(locked.alive && locked.unreadable == 1 && locked.module_count == 0);
    const ExeDetail quiet = ExeDetailBuilder().update(kernel, windows->sample(kernel, DetailPart::Threads));
    CHECK(quiet.alive && quiet.unreadable == 1);
#endif
}

// Two real programs on this computer, measured in the same pass
void test_pair() {
    auto provider = create_telemetry_provider(false);
    const SystemSnapshot& s = provider->snapshot();
    const auto start = std::chrono::steady_clock::now();
    auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
    const bool wsl = s.backend_name.find("WSL") != std::string::npos;
    while (elapsed() < 30.0 && (s.ram.processes.size() < 2 || (wsl && !s.ram.processes_per_pid))) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        provider->poll(0.25);
    }
    ProcessTarget a, b;
    for (const ProcessMemInfo& p : s.ram.processes) { // The two largest with different names
        if (a.empty()) a = {p.name, p.pid, true};
        else if (b.empty() && normalize_exe_base(p.name) != normalize_exe_base(a.name)) b = {p.name, p.pid, true};
    }
    if (b.empty()) {
        std::printf("  only one program is running here, nothing to compare\n");
        return;
    }
    if (!wsl) a.group = b.group = false; // Native Linux cuts long names, so go by PID there
    ProcessUsageTracker tracker(false);
    tracker.select(a, b);
    while (elapsed() < 55.0 && tracker.comparison().seconds() < 3.0) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const ExeComparison c = tracker.comparison();
    CHECK_IN(c.seconds() >= 3.0, std::to_string(c.seconds()));
    CHECK(c.exe(0).usage.sampled_at_sec == c.exe(1).usage.sampled_at_sec && c.exe(0).usage.sample_seq == c.exe(1).usage.sample_seq);
    for (size_t i = 0; i < 2; ++i) {
        CHECK(c.exe(i).usage.alive);
        for (size_t k = 0; k < kBoardParts; ++k) CHECK(c.exe(i).parts[k].state != VisitState::Pending);
        std::printf("  exe %zu: CPU %s, GPU %s\n", i + 1, visit_note(BoardPart::Cpu, c.exe(i).part(BoardPart::Cpu), false).c_str(),
                    visit_note(BoardPart::Gpu, c.exe(i).gpu_visit(), false).c_str());
    }
}

} // namespace

int main(int argc, char** argv) {
    g_self = argv[0];
    if (argc > 1 && std::strcmp(argv[1], "child") == 0) {
        std::this_thread::sleep_for(std::chrono::seconds(4));
        return 0;
    }
    const std::pair<const char*, void (*)()> groups[] = {
        {"recording", test_recording}, {"player", test_player},   {"controls", test_controls}, {"start", test_start}, {"usage", test_usage},
        {"comparison", test_comparison}, {"detail", test_detail}, {"detail_live", test_detail_live}, {"hardware", test_hardware}, {"models", test_models}, {"laptop", test_laptop}, {"sockets", test_sockets}, {"brands", test_brands}, {"parts", test_parts}, {"inside", test_inside}, {"opening", test_opening}, {"journey", test_journey}, {"host_link", test_host_link}, {"carry_in", test_carry_in}, {"flip_flop", test_flip_flop}, {"mmu", test_mmu}, {"measured_only", test_measured_only}, {"background", test_background},
#if defined(__linux__)
        {"sensors", test_sensors},
#endif
        {"provider", test_provider},
        {"pair", test_pair},
    };
    bool found = false;
    for (const auto& [name, run] : groups) {
        if (argc > 1 && std::strcmp(argv[1], name) != 0) continue;
        found = true;
        std::printf("%s\n", name);
        std::fflush(stdout);
        run();
    }
    std::printf("%d checks, %d failed\n", g_checked, g_failed);
    return found && g_failed == 0 ? 0 : 1;
}
