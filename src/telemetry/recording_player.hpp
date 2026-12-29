#pragma once

#include "core/recording.hpp"
#include "core/telemetry.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace mb {

// Plays a recording in place of the live provider. Values stay as they were measured until the
// next recorded one; nothing is interpolated.
class RecordingPlayer final : public ITelemetryProvider {
public:
    struct Launch {
        double t = 0.0; // When the recording first shows it
        std::string name;
    };
    struct HistoryPoint {
        float cpu = -1.0f, ram = -1.0f, gpu = -1.0f, disk = -1.0f; // -1 = no value
    };

    // nullptr when the recording is empty or damaged
    static std::unique_ptr<RecordingPlayer> create(Recording rec, std::string file_name = {});

    void poll(double dt_sec) override; // Moves on by dt at the chosen speed
    const SystemSnapshot& snapshot() const override { return snapshot_; }
    void trigger_demo_spike(ComponentId) override {}
    void select_gpu(int index) override;
    const ProcessUsage& usage() const { return usage_; } // Of the exe that was watched while recording

    const std::vector<ProcessUsage>& usage_samples() const { return usage_samples_; } // Every one, in order

    double time() const { return time_; }
    double duration() const { return rec_.duration(); }
    int64_t wall_ms() const; // Clock time of the current position
    double sample_time(size_t i) const { return rec_.frames[i].t - rec_.frames.front().t; }
    size_t sample() const { return frame_; }
    size_t sample_count() const { return rec_.frames.size(); }
    double sample_age() const { return time_ - sample_time(frame_); }
    HistoryPoint history(double t) const; // Values shown at that time
    const std::vector<Launch>& launches() const { return launches_; }
    const Recording& recording() const { return rec_; }
    const std::string& file_name() const { return file_name_; } // Empty = from memory, not saved yet

    bool playing() const { return playing_; }
    void set_playing(bool on); // At the end, playing starts over
    float speed() const { return speed_; }
    void set_speed(float speed) { speed_ = speed; }
    void seek(double t);
    void step(int samples); // Pauses on another recorded sample

    // True once after the shown sample changed / after the position was moved by hand
    bool take_changed() { return std::exchange(changed_, false); }
    bool take_jumped() { return std::exchange(jumped_, false); }

private:
    RecordingPlayer() = default;
    bool show(size_t frame);
    size_t frame_at(double t) const;

    Recording rec_;
    std::string file_name_;
    std::vector<Launch> launches_;
    std::vector<HistoryPoint> history_;
    std::vector<ProcessUsage> usage_samples_;
    std::array<std::shared_ptr<const std::string>, kRecordParts> shown_;
    SystemSnapshot snapshot_;
    ProcessUsage usage_;
    int chosen_gpu_ = -1;
    double time_ = 0.0;
    size_t frame_ = 0;
    float speed_ = 0.5f;
    bool playing_ = false;
    bool changed_ = true;
    bool jumped_ = true;
};

} // namespace mb
