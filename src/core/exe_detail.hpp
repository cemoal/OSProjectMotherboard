#pragma once

#include "core/process_target.hpp"
#include "core/process_usage.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace mb {

// What the panel shows of the inside of an exe. Only the open part is read.
enum class DetailPart : uint8_t { None = 0, Threads, Modules, Tree };

// What a thread was doing in the moment of the reading
enum class ThreadState : uint8_t {
    Unknown = 0, // Not readable
    Running,     // On a core, or ready and waiting for one
    Event,       // Waits for a signal: input, a lock, another program
    Queue,       // Idle worker that waits for its next job
    Sleep,       // Paused itself for a while
    Disk,        // Waits for data to come from the drive
    Suspended,
    Waiting      // Waits, but the OS names no reason that helps a reader
};
inline constexpr size_t kThreadStates = 8;

// Where a library lies. The full path is not kept, it can contain the name of the user.
enum class ModulePlace : uint8_t { Other = 0, System, Own };

enum class ModuleRole : uint8_t { Own = 0, Graphics, Network, Media, Interface, Security, Base, Other };
inline constexpr size_t kModuleRoles = 8;

// ---- As the OS reports it ----
struct RawNode {
    uint32_t pid = 0, parent = 0;
    uint64_t start_id = 0; // Creation time in any rising unit, 0 = unknown
    std::string name;
};
struct RawThread {
    uint32_t pid = 0, tid = 0;
    uint64_t start_id = 0;
    bool has_cpu = false;
    uint64_t cpu_100ns = 0;
    ThreadState state = ThreadState::Unknown;
    int last_core = -1; // Core of the last run; Windows does not say
    std::string name;
};
struct RawModule {
    std::string file;        // File name only
    std::string description; // From the version block of the file itself, empty = it has none
    std::string company;
    ModulePlace place = ModulePlace::Other;
    int processes = 0; // How many processes of the exe have loaded it
};
struct RawDetail {
    DetailPart part = DetailPart::None;
    bool ok = false; // false = nothing could be read
    double time_sec = 0.0;
    std::vector<RawNode> processes; // Tree: every process of the system. Otherwise at least those of the exe.
    std::vector<RawThread> threads;
    std::vector<RawModule> modules;
    int unreadable = 0; // Processes of the exe that refused
    int partial = 0;    // 32-bit processes whose list Windows cut short
};

// ---- Ready to show ----
struct ThreadRow {
    uint32_t pid = 0, tid = 0;
    std::string name;
    bool first = false; // Oldest thread of its process
    Metric core_pct;    // 100 = one core busy all the time
    ThreadState state = ThreadState::Unknown;
    int last_core = -1;
};
struct ModuleGroup {
    ModuleRole role = ModuleRole::Other;
    std::vector<RawModule> modules;
};
struct TreeRow {
    std::string name;
    int depth = 0;
    bool selected = false;      // Belongs to the exe itself
    std::vector<uint32_t> pids; // More than one: equal processes without children of their own
};

struct ExeDetail {
    ProcessTarget target;
    DetailPart part = DetailPart::None;
    uint64_t seq = 0;      // 0 = nothing read yet
    bool readable = true;
    bool alive = false;
    bool simulated = false;
    int process_count = 0; // Processes of the exe
    int unreadable = 0;
    int partial = 0;

    std::vector<ThreadRow> threads; // Busiest first
    double interval_sec = 0.0;      // Time the thread load is an average of, 0 = not known yet
    int working = 0;                // Threads with measured CPU time in the interval
    int states[kThreadStates] = {};

    std::vector<ModuleGroup> modules; // Only groups that are not empty
    int module_count = 0;

    std::vector<TreeRow> tree;
    int children = 0;            // Processes below the ones that were chosen
    std::string started_by;      // Empty = the starter is gone or cannot be told for sure
    uint32_t started_by_pid = 0;
};

// Turns raw readings of one target into what is shown
class ExeDetailBuilder {
public:
    ExeDetail update(const ProcessTarget& target, RawDetail now);

private:
    void add_threads(ExeDetail& d, const RawDetail& now);

    uint64_t single_start_id_ = 0;
    std::map<std::pair<uint32_t, uint32_t>, RawThread> prev_; // By PID and TID
    double prev_time_ = 0.0;
};

// PIDs that belong to the target
std::vector<uint32_t> target_pids(const ProcessTarget& target, const std::vector<RawNode>& processes);
std::vector<ModuleGroup> group_modules(std::vector<RawModule> modules);
void build_tree(ExeDetail& d, const std::vector<RawNode>& processes, const std::vector<uint32_t>& members);

ModuleRole module_role(const RawModule& m);
const char* module_role_title(ModuleRole r);
const char* module_role_text(ModuleRole r); // What such libraries do, in one sentence
const char* thread_state_text(ThreadState s);
std::string thread_summary(const ExeDetail& d); // One sentence about who works, empty until it is known

} // namespace mb
