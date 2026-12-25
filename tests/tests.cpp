// Tests of the logic that needs no window. Run one group with "mb_tests <group>", all of them without arguments.
#include "core/process_diff.hpp"
#include "core/recording.hpp"
#include "scene/board_layout.hpp"
#include "scene/gpu_layout.hpp"
#include "scene/motherboard_scene.hpp"
#include "telemetry/mock_provider.hpp"
#include "telemetry/process_usage.hpp"
#include "telemetry/recording_player.hpp"
#include "ui/process_panel.hpp"
#include "ui/replay_bar.hpp"

#include "imgui.h"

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
}
#endif

namespace {

int g_failed = 0, g_checked = 0;

void check(bool ok, const char* what, int line, const std::string& detail = {}) {
    ++g_checked;
    if (ok) return;
    ++g_failed;
    std::printf("  FAILED line %d: %s %s\n", line, what, detail.c_str());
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
    for (uint32_t i = 0; i < 400; ++i) busy.ram.processes.push_back({10000 + i, "ornek_surec_" + std::to_string(i) + ".exe", 50, -1, 0, 0, 0, 0});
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

void test_journey() {
    // The marker never jumps: not between stages, not when a new sample changes the pace
    float largest = 0.0f;
    const char* exes[] = {"blender.exe", "chrome.exe", "python.exe", "notepad.exe"};
    for (const MockProfile& p : mock_profiles()) {
        for (const char* exe : exes) {
            const std::string what = std::string(p.name) + " " + exe;
            MockTelemetryProvider mock(p.name);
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
    CHECK(poll_until(30.0, [&] { return !s.ram.processes.empty() && s.ram.total_mb > 0 && (!wsl || s.ram.processes_per_pid); }));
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
        CHECK(wsl || (u.ram_mb.valid && u.ram_mb.value > 1.0f));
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
        {"recording", test_recording}, {"player", test_player},   {"controls", test_controls}, {"usage", test_usage},
        {"comparison", test_comparison}, {"hardware", test_hardware}, {"journey", test_journey}, {"provider", test_provider},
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
