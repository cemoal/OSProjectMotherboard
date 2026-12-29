#include "telemetry/recording_player.hpp"

#include "telemetry/ram_mapper.hpp"

#include <algorithm>

namespace mb {

std::unique_ptr<RecordingPlayer> RecordingPlayer::create(Recording rec, std::string file_name) {
    if (rec.frames.empty()) return nullptr;
    std::unique_ptr<RecordingPlayer> p(new RecordingPlayer);
    p->rec_ = std::move(rec);
    p->file_name_ = std::move(file_name);

    uint64_t last_launch = 0;
    for (size_t i = 0; i < p->rec_.frames.size(); ++i) {
        if (!p->show(i)) return nullptr;
        const SystemSnapshot& s = p->snapshot_;
        HistoryPoint h;
        const bool live = !missing_text(s);
        h.cpu = live ? s.cpu.total_usage_pct : -1.0f;
        h.ram = !missing_ram_text(s) ? 100.0f * static_cast<float>(s.ram.used_mb) / static_cast<float>(s.ram.total_mb) : -1.0f;
        h.gpu = s.gpu.has_usage ? s.gpu.usage_pct : -1.0f;
        h.disk = live ? s.ssd.read_mb_s + s.ssd.write_mb_s : -1.0f;
        p->history_.push_back(h);
        const ProcessUsage& u = p->usage_;
        const bool same = !p->usage_samples_.empty() && p->usage_samples_.back().sample_seq == u.sample_seq &&
                          p->usage_samples_.back().sampled_at_sec == u.sampled_at_sec && p->usage_samples_.back().name == u.name;
        if (u.sample_seq > 0 && !same) p->usage_samples_.push_back(u);
        for (const ProcessLaunchEvent& l : s.recent_launches) {
            if (l.seq_id <= last_launch) continue;
            last_launch = l.seq_id;
            if (i > 0) p->launches_.push_back({p->sample_time(i), l.name}); // Those in the first frame are older
        }
    }
    p->show(0);
    return p;
}

bool RecordingPlayer::show(size_t frame) {
    const RecordedFrame& f = rec_.frames[frame];
    bool ok = true, new_data = false;
    for (size_t i = 0; i < kRecordParts; ++i) {
        if (shown_[i] == f.parts[i]) continue;
        ok = ok && decode_part(static_cast<RecordPart>(i), *f.parts[i], snapshot_, usage_);
        // A new hardware part starts new core, GPU and drive lists, so the values have to be filled in again
        if (i == static_cast<size_t>(RecordPart::Hardware)) shown_[static_cast<size_t>(RecordPart::Values)] = nullptr;
        shown_[i] = f.parts[i];
        new_data = true;
    }
    if (chosen_gpu_ >= 0 && chosen_gpu_ < static_cast<int>(snapshot_.gpus.size())) snapshot_.gpu_index = chosen_gpu_;
    finalize_gpus(snapshot_);
    if (new_data) {
        build_symbolic_ram_blocks(snapshot_.ram, 128);
    }
    snapshot_.uptime_sec = f.uptime;
    frame_ = frame;
    return ok;
}

size_t RecordingPlayer::frame_at(double t) const {
    const double at = rec_.frames.front().t + t + 1e-6;
    const auto it = std::upper_bound(rec_.frames.begin(), rec_.frames.end(), at,
                                     [](double v, const RecordedFrame& f) { return v < f.t; });
    return it == rec_.frames.begin() ? 0 : static_cast<size_t>(it - rec_.frames.begin()) - 1;
}

RecordingPlayer::HistoryPoint RecordingPlayer::history(double t) const {
    return t < 0.0 ? HistoryPoint{} : history_[frame_at(t)];
}

int64_t RecordingPlayer::wall_ms() const {
    return rec_.frames[frame_].wall_ms + static_cast<int64_t>(sample_age() * 1000.0);
}

void RecordingPlayer::poll(double dt_sec) {
    if (!playing_) return;
    time_ += dt_sec * speed_;
    time_ = std::min(time_, duration());
    // One sample at a time: a launch that only a skipped sample shows would be missed otherwise
    const size_t next = frame_at(time_);
    if (next > frame_) {
        show(std::min(next, frame_ + 1));
        changed_ = true;
    }
    if (time_ >= duration() && frame_ + 1 >= rec_.frames.size()) playing_ = false;
}

void RecordingPlayer::set_playing(bool on) {
    if (on && time_ >= duration()) seek(0.0);
    playing_ = on;
}

void RecordingPlayer::seek(double t) {
    time_ = std::clamp(t, 0.0, duration());
    const size_t next = frame_at(time_);
    if (next != frame_) show(next);
    changed_ = jumped_ = true;
}

void RecordingPlayer::step(int samples) {
    playing_ = false;
    const int last = static_cast<int>(rec_.frames.size()) - 1;
    seek(sample_time(static_cast<size_t>(std::clamp(static_cast<int>(frame_) + samples, 0, last))));
}

void RecordingPlayer::select_gpu(int index) {
    if (index < 0 || index >= static_cast<int>(snapshot_.gpus.size())) return;
    chosen_gpu_ = snapshot_.gpu_index = index;
    finalize_gpus(snapshot_);
}

} // namespace mb
