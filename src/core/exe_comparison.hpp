#pragma once

#include "core/process_usage.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace mb {

enum class BoardPart : uint8_t { Cpu = 0, Ram, Gpu, Vram, Io };
inline constexpr size_t kBoardParts = 5;

enum class VisitState : uint8_t {
    Pending = 0, // Both exes are selected, the first shared interval is not over yet
    Visited,     // A value above zero was measured
    NotVisited,  // Every reading of the stated time was a measured zero
    Idle,        // The same for CPU and RAM, which every running exe has used
    Unreadable   // No reading, so nothing can be said
};

struct PartVisit {
    VisitState state = VisitState::Pending;
    Metric now;            // Newest reading
    float average = 0.0f;  // Over the shared time in which this part could be read
    double zero_sec = 0.0; // How long the measured zero has lasted without a gap; 0 once visited

    double covered_sec = 0.0, sum = 0.0;
};

// Compares two exes over the same stretch of time. Only intervals in which both ran and were measured
// count; when one closes or cannot be read, the results stay as they are and a later return starts over.
class ExeComparison {
public:
    struct Exe {
        ProcessUsage usage;
        std::array<PartVisit, kBoardParts> parts;

        const PartVisit& part(BoardPart p) const { return parts[static_cast<size_t>(p)]; }
        PartVisit gpu_visit() const; // Work and memory together: the state of the graphics card itself
        bool closed() const { return usage.sample_seq > 0 && usage.readable && !usage.alive; }
    };

    ExeComparison() = default;
    ExeComparison(const ProcessUsage& a, const ProcessUsage& b) : exes_{Exe{a, {}}, Exe{b, {}}} {}

    void add(const ProcessUsage& a, const ProcessUsage& b); // Two samples taken together
    const Exe& exe(size_t i) const { return exes_[i]; }
    double seconds() const { return seconds_; } // Shared time so far
    bool interrupted() const { return interrupted_; }

private:
    std::array<Exe, 2> exes_;
    double seconds_ = 0.0;
    double last_time_ = 0.0;
    bool has_base_ = false;
    bool interrupted_ = false;
};

// Texts used by the panel and the 3D labels alike, so both always say the same
inline constexpr uint8_t kExeColors[2][3] = {{196, 240, 84}, {255, 106, 205}}; // Not used by any component
std::string span_text(double seconds);                                     // "42 sn", "3 dk"
std::string part_value(BoardPart part, float value);                       // "%12.3", "340 MB", "1.20 MB/s"
std::string visit_value(BoardPart part, const PartVisit& v);               // The value, "yok" or "..."
std::string visit_note(BoardPart part, const PartVisit& v, bool disk_only); // "Uğramadı, 42 sn"
std::string exe_label(const ExeComparison& c, size_t i);                   // Name, with the PID when both share it
std::string gpu_summary(const ExeComparison& c);                           // Empty until both sides are known

} // namespace mb
