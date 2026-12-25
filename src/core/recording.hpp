#pragma once

#include "core/process_usage.hpp"
#include "core/types.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace mb {

// Recorded measurements. A frame holds what the screen showed at one poll, split into parts that
// change at a different pace; a part that did not change is shared with the frame before it.
enum class RecordPart : uint8_t { Hardware = 0, Processes, Events, Values };
inline constexpr size_t kRecordParts = 4;

struct RecordedFrame {
    double t = 0.0;        // Seconds on a steady clock, only differences matter
    int64_t wall_ms = 0;   // Local time of the recording computer is shown from this (Unix time)
    double uptime = 0.0;   // SystemSnapshot::uptime_sec
    std::array<std::shared_ptr<const std::string>, kRecordParts> parts;
};

struct Recording {
    std::vector<RecordedFrame> frames;
    double duration() const { return frames.size() < 2 ? 0.0 : frames.back().t - frames.front().t; }
};

// Keeps the last minutes in memory, so an exe can still be watched after it has opened.
// Nothing reaches the disk unless save_recording() is called.
class Recorder {
public:
    static constexpr double kMaxSeconds = 600.0;
    static constexpr size_t kMaxBytes = 24u << 20;

    explicit Recorder(double max_seconds = kMaxSeconds, size_t max_bytes = kMaxBytes)
        : max_seconds_(max_seconds), max_bytes_(max_bytes) {}

    void push(double t, int64_t wall_ms, const SystemSnapshot& snap, const ProcessUsage& usage);
    Recording copy() const { return {{frames_.begin(), frames_.end()}}; }
    size_t frame_count() const { return frames_.size(); }
    size_t bytes() const { return bytes_; }
    double duration() const { return frames_.size() < 2 ? 0.0 : frames_.back().t - frames_.front().t; }

private:
    void drop_front();

    double max_seconds_;
    size_t max_bytes_;
    size_t bytes_ = 0;
    std::deque<RecordedFrame> frames_;
};

std::string encode_part(RecordPart part, const SystemSnapshot& snap, const ProcessUsage& usage);
// false = damaged data. Hardware has to be decoded before Values, which checks its list sizes against it.
bool decode_part(RecordPart part, const std::string& data, SystemSnapshot& snap, ProcessUsage& usage);

// Files are read as untrusted input: every size and index is checked. On failure `error` gets a Turkish text.
bool save_recording(const Recording& rec, const std::string& path, std::string& error);
bool load_recording(const std::string& path, Recording& rec, std::string& error);

// Folder for recordings in the user's own local data, outside the project. Empty = no home folder known.
std::string recordings_dir();
std::string new_recording_path(int64_t wall_ms); // Free file name after the start of the recording
struct RecordingFile {
    std::string path, name;
    uint64_t bytes = 0;
};
std::vector<RecordingFile> list_recordings(); // Newest first

} // namespace mb
