#include "core/recording.hpp"

#include "core/app_data.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <type_traits>

namespace mb {

namespace {

namespace fs = std::filesystem;

constexpr char kMagic[8] = {'M', 'B', 'R', 'E', 'C', '\r', '\n', '\x1a'};
constexpr uint32_t kVersion = 4; // 1 had no processor sockets, 2 no host link, 3 held estimates; all still open
constexpr uint8_t kEndMark = 0xFF;
constexpr uint64_t kMaxFileBytes = 64u << 20;
constexpr size_t kMaxFrames = 50000;
constexpr size_t kMaxString = 512;
constexpr size_t kMaxCores = 1024, kMaxGpus = 16, kMaxDrives = 64;
constexpr double kMaxSkip = 1.0; // Unchanged polls are left out, but never for longer than this

// Both directions run through the same field lists below, so they cannot drift apart
class Writer {
public:
    std::string out;

    template <class T> void operator()(const T& v) {
        if constexpr (std::is_same_v<T, std::string>) {
            const uint16_t n = static_cast<uint16_t>(std::min(v.size(), kMaxString));
            (*this)(n);
            out.append(v, 0, n);
        } else if constexpr (std::is_same_v<T, bool>) {
            out.push_back(v ? 1 : 0);
        } else if constexpr (std::is_same_v<T, float>) {
            (*this)(std::bit_cast<uint32_t>(v));
        } else if constexpr (std::is_same_v<T, double>) {
            (*this)(std::bit_cast<uint64_t>(v));
        } else {
            static_assert(std::is_integral_v<T>);
            const auto u = static_cast<std::make_unsigned_t<T>>(v);
            for (size_t i = 0; i < sizeof(T); ++i) out.push_back(static_cast<char>(static_cast<uint64_t>(u) >> (8 * i)));
        }
    }
    template <class T> void limited(const T& v, T lo, T hi) { (*this)(std::clamp(v, lo, hi)); }
    template <class E> void choice(const E& v, E) { (*this)(static_cast<uint8_t>(v)); }
    template <class F> void added_later(F fields) { fields(); }
    template <class C, class F> void list(const C& c, size_t max, F each) {
        const uint32_t n = static_cast<uint32_t>(std::min(c.size(), max));
        (*this)(n);
        for (size_t i = 0; i < n; ++i) each(c[i]);
    }
    template <class C, class F> void known_list(const C& c, size_t max, F each) { list(c, max, each); }
};

class Reader {
public:
    explicit Reader(const std::string& data) : in_(data) {}
    bool ok = true;
    bool finished() const { return ok && pos_ == in_.size(); }

    template <class T> void operator()(T& v) {
        if constexpr (std::is_same_v<T, std::string>) {
            uint16_t n = 0;
            (*this)(n);
            if (n > kMaxString || !take(n)) { ok = false; return; }
            v.assign(in_, pos_ - n, n);
            v.erase(std::remove(v.begin(), v.end(), '\0'), v.end());
        } else if constexpr (std::is_same_v<T, bool>) {
            uint8_t b = 0;
            (*this)(b);
            v = b != 0;
        } else if constexpr (std::is_same_v<T, float>) {
            uint32_t u = 0;
            (*this)(u);
            v = std::bit_cast<float>(u);
            v = std::isfinite(v) ? std::clamp(v, -1e9f, 1e9f) : 0.0f;
        } else if constexpr (std::is_same_v<T, double>) {
            uint64_t u = 0;
            (*this)(u);
            v = std::bit_cast<double>(u);
            v = std::isfinite(v) ? std::clamp(v, -1e15, 1e15) : 0.0;
        } else {
            static_assert(std::is_integral_v<T>);
            if (!take(sizeof(T))) { v = 0; return; }
            uint64_t u = 0;
            for (size_t i = 0; i < sizeof(T); ++i) {
                u |= static_cast<uint64_t>(static_cast<uint8_t>(in_[pos_ - sizeof(T) + i])) << (8 * i);
            }
            v = static_cast<T>(u);
        }
    }
    template <class T> void limited(T& v, T lo, T hi) {
        (*this)(v);
        if (v < lo || v > hi) ok = false;
    }
    template <class E> void choice(E& v, E last) {
        uint8_t u = 0;
        (*this)(u);
        if (u > static_cast<uint8_t>(last)) ok = false;
        else v = static_cast<E>(u);
    }
    template <class C, class F> void list(C& c, size_t max, F each) {
        uint32_t n = 0;
        (*this)(n);
        c.clear();
        if (n > max) ok = false;
        for (uint32_t i = 0; i < n && ok; ++i) {
            c.emplace_back();
            each(c.back());
        }
    }
    // Fields at the end of a part that older recordings do not have
    template <class F> void added_later(F fields) {
        if (ok && pos_ < in_.size()) fields();
    }
    // The hardware part already set the size of this list
    template <class C, class F> void known_list(C& c, size_t, F each) {
        uint32_t n = 0;
        (*this)(n);
        if (n != c.size()) ok = false;
        for (uint32_t i = 0; i < n && ok; ++i) each(c[i]);
    }

private:
    bool take(size_t n) {
        if (!ok || in_.size() - pos_ < n) return ok = false;
        pos_ += n;
        return true;
    }
    const std::string& in_;
    size_t pos_ = 0;
};

template <class A, class M> void io_metric(A& a, M& m) {
    a(m.valid);
    a(m.value);
}

// A value whose old field came with the mark "estimated" at another place. Estimates of older recordings are dropped.
template <class A, class M> void io_estimated(A& a, M& m) {
    bool estimated = !m.valid;
    a(estimated);
    if constexpr (!std::is_const_v<M>) {
        m.valid = !estimated;
        if (estimated) m.value = 0.0f;
    }
}

// Place of a field that no longer exists
template <class T, class A> void io_gone(A& a) {
    T unused{};
    a(unused);
}

// S is SystemSnapshot when reading and const SystemSnapshot when writing
template <class A, class S> void io_hardware(A& a, S& s) {
    a(s.backend_name);
    a(s.board_name);
    a(s.bios_version);
    a.choice(s.form, BoardForm::Server);

    auto& c = s.cpu;
    a(c.model);
    a(c.socket);
    a.limited(c.physical_cores, 0u, 4096u);
    a.limited(c.logical_threads, 0u, 4096u);
    a(c.max_clock_mhz);
    a(c.l2_cache_kb);
    a(c.l3_cache_kb);
    a(c.topology_known);
    a(c.kinds_inferred);
    a.list(c.l3_domains, 256, [&](auto& kb) { a(kb); });
    a.list(c.cores, kMaxCores, [&](auto& t) {
        a.limited(t.id, 0, 4095);
        a.limited(t.core, -1, 4095);
        a.limited(t.smt, 0, 15);
        a.limited(t.l3, -1, static_cast<int>(c.l3_domains.size()) - 1);
        a.choice(t.kind, CoreClass::LowPower);
        a(t.l1d_kb);
        a(t.l1i_kb);
        a(t.l2_kb);
        a.limited(t.l2_shared_by, 0, 4096);
    });

    a(s.ram.total_mb);
    a(s.ram.empty_slots_known);
    a.list(s.ram.slots, 64, [&](auto& m) {
        a.limited(m.slot_index, 0, 255);
        a(m.populated);
        a(m.label);
        a(m.manufacturer);
        a(m.part_number);
        a(m.type);
        a(m.size_mb);
        a(m.speed_mt);
        a(m.form);
        a(m.soldered);
    });

    a.list(s.gpus, kMaxGpus, [&](auto& g) {
        a(g.key);
        a(g.model);
        a.choice(g.vendor, GpuVendor::Intel);
        a.choice(g.kind, GpuKind::Discrete);
        a.limited(g.facts.cores, 0, 1 << 20);
        a.limited(g.facts.units, 0, 1024);
        a.limited(g.facts.clusters, 0, 128);
        a.limited(g.facts.arch, 0, 1 << 20);
        a.limited(g.facts.bus_bits, 0, 1 << 15);
        a.limited(g.facts.l2_kb, 0, 1 << 24);
        a.limited(g.facts.l3_kb, 0, 1 << 24);
        a(g.facts.vram_type);
        a(g.source);
        a(g.pcie_link);
        a(g.vram_total_mb);
        a(g.simulated);
    });
    a.limited(s.gpu_index, -1, static_cast<int>(std::min(s.gpus.size(), kMaxGpus)) - 1);

    a(s.ssd.model);
    a(s.ssd.device_name);
    a.list(s.ssd.drives, kMaxDrives, [&](auto& d) {
        a(d.index);
        a(d.model);
        a(d.interface_type);
        a(d.volumes);
        a(d.capacity_gb);
        a(d.status);
        a.choice(d.kind, DiskKind::Virtual);
        a(d.link);
        a(d.used_known);
    });

    if constexpr (!std::is_const_v<S>) {
        c.sockets = 1, s.ram.slot_sockets_known = true;
        s.audio_chip.clear(), s.lan_chip.clear(), s.wlan_chip.clear();
    }
    a.added_later([&] {
        a.limited(c.sockets, 1, 64);
        a(s.ram.slot_sockets_known);
        a.known_list(c.cores, kMaxCores, [&](auto& t) { a.limited(t.socket, 0, c.sockets - 1); });
        a.known_list(s.ram.slots, 64, [&](auto& m) { a.limited(m.socket, 0, c.sockets - 1); });
        a.added_later([&] {
            a.known_list(s.gpus, kMaxGpus, [&](auto& g) { a.limited(g.facts.eus, 0, 1024); });
            a.added_later([&] {
                a(s.audio_chip);
                a(s.lan_chip);
                a(s.wlan_chip);
                a.known_list(s.gpus, kMaxGpus, [&](auto& g) { a(g.card_maker); });
            });
        });
    });
}

// RAM blocks are left out: they are symbolic and follow from these lists
template <class A, class S> void io_processes(A& a, S& s) {
    a(s.ram.processes_per_pid);
    a.list(s.ram.processes, 8192, [&](auto& p) {
        a(p.pid);
        a(p.name);
        a(p.rss_mb);
    });
    if constexpr (!std::is_const_v<S>) {
        for (auto& p : s.ram.processes) p.own_mb = {};
    }
    a.added_later([&] { a.known_list(s.ram.processes, 8192, [&](auto& p) { io_metric(a, p.own_mb); }); });
}

template <class A, class S> void io_events(A& a, S& s) {
    a.list(s.events, 256, [&](auto& e) {
        a(e.timestamp_sec);
        a.choice(e.source, ComponentId::Last);
        a.choice(e.severity, EventSeverity::Warning);
        a(e.message);
    });
    a.list(s.recent_launches, 256, [&](auto& l) {
        a(l.seq_id);
        a(l.pid);
        a(l.name);
        a(l.rss_mb);
        a(l.timestamp_sec);
        a(l.is_live_capture);
    });
}

template <class A, class S, class U> void io_values(A& a, S& s, U& u) {
    auto& c = s.cpu;
    a(c.procs_running);
    a(c.procs_blocked);
    a(c.total_usage_pct);
    a(c.temp_c.value);
    a(c.power_watts.value);
    a(c.context_switches_per_sec);
    a(c.interrupts_per_sec);
    io_estimated(a, c.temp_c);
    io_estimated(a, c.power_watts);
    a.known_list(c.cores, kMaxCores, [&](auto& t) {
        a(t.usage_pct);
        a(t.user_pct);
        a(t.kernel_pct);
        a(t.irq_pct);
        a(t.iowait_pct.value);
        a(t.freq_mhz.value);
        io_estimated(a, t.freq_mhz);
        io_gone<float>(a); // Core temperatures were worked out from the load
    });

    auto& r = s.ram;
    a(r.used_mb);
    a(r.kernel_mb);
    a(r.cache_mb);
    a(r.free_mb);
    a(r.page_faults_per_sec);
    io_gone<float>(a); // Memory traffic, never measured

    a.known_list(s.gpus, kMaxGpus, [&](auto& g) {
        a(g.usage_pct);
        a(g.temp_c);
        a(g.power_watts);
        a(g.vram_used_mb);
        a(g.clock_mhz);
        a(g.fan_pct);
        a(g.fan_rpm);
        a(g.has_usage);
        a(g.has_temp);
        a(g.has_power);
        a(g.has_clock);
        a(g.has_vram_used);
        a(g.has_fan_pct);
        a(g.has_fan_rpm);
        auto& d = g.detail;
        for (auto* m : {&d.mem_util_pct, &d.encoder_pct, &d.decoder_pct, &d.copy_pct, &d.jpeg_pct, &d.ofa_pct,
                        &d.pcie_rx_mb_s, &d.pcie_tx_mb_s, &d.mem_clock_mhz, &d.video_clock_mhz, &d.power_limit_w}) {
            io_metric(a, *m);
        }
    });

    auto& ssd = s.ssd;
    a(ssd.read_mb_s);
    a(ssd.write_mb_s);
    a(ssd.active_pct);
    a(ssd.iops);
    a(ssd.queue_depth);
    a(ssd.temp_c.value);
    io_gone<float>(a); // Health, never read
    io_estimated(a, ssd.temp_c);
    a.known_list(ssd.drives, kMaxDrives, [&](auto& d) {
        a(d.used_gb);
        a(d.used_pct);
        a(d.read_mb_s);
        a(d.write_mb_s);
        a(d.active_pct);
        a(d.queue_depth);
    });

    auto& p = s.chipset;
    io_gone<float>(a); // VRM and chipset temperature, estimates
    io_gone<float>(a);
    uint32_t rpm = p.fan_cpu_rpm.valid ? static_cast<uint32_t>(p.fan_cpu_rpm.value) : 0u;
    a(rpm);
    if constexpr (!std::is_const_v<S>) p.fan_cpu_rpm.value = static_cast<float>(rpm);
    io_gone<uint32_t>(a); // Case fan and chipset traffic, estimates
    io_gone<float>(a);
    io_estimated(a, p.fan_cpu_rpm);
    io_gone<bool>(a);

    a(u.name);
    a(u.pid);
    a(u.process_count);
    a(u.grouped);
    a(u.alive);
    a(u.simulated);
    a(u.io_disk_only);
    a(u.sample_seq);
    a(u.sampled_at_sec);
    auto& e = u.gpu_engines;
    for (auto* m : {&u.cpu_pct, &u.ram_mb, &u.read_mb_s, &u.write_mb_s, &u.gpu_pct, &u.vram_mb,
                    &e.graphics, &e.compute, &e.copy, &e.encode, &e.decode, &e.jpeg, &e.optical_flow}) {
        io_metric(a, *m);
    }

    if constexpr (!std::is_const_v<S>) {
        // Older recordings made under WSL hold the counters of its virtual machine, and native Windows never read the queue
        const bool wsl = s.backend_name.find("WSL") != std::string::npos;
        s.host_link = HostLink::Live;
        c.os_counters_known = !wsl;
        c.queue_known = !wsl && s.backend_name.rfind("Windows", 0) != 0;
        c.ready_threads = -1;
        const bool iowait = !wsl && s.backend_name.rfind("Linux", 0) == 0;
        for (auto& t : c.cores) t.temp_c = {}, t.iowait_pct.valid = iowait;
        p.vrm_temp_c = p.pch_temp_c = p.fan_case_rpm = r.hard_faults_per_sec = {};
        s.self = {};
        u.kernel_pct = u.working_set_mb = u.threads = u.page_faults_per_sec = u.hard_faults_per_sec = {};
    }
    a.added_later([&] {
        a.choice(s.host_link, HostLink::Lost);
        a(c.os_counters_known);
        a(c.queue_known);
        a.limited(c.ready_threads, -1, 1 << 20);
        a.added_later([&] {
            a.known_list(c.cores, kMaxCores, [&](auto& t) {
                a(t.iowait_pct.valid);
                io_metric(a, t.temp_c);
            });
            for (auto* m : {&p.vrm_temp_c, &p.pch_temp_c, &p.fan_case_rpm, &r.hard_faults_per_sec, &s.self.app_cpu_pct, &s.self.helper_cpu_pct,
                            &u.kernel_pct, &u.working_set_mb, &u.threads, &u.page_faults_per_sec, &u.hard_faults_per_sec}) {
                io_metric(a, *m);
            }
        });
    });
}

template <class A, class S, class U> void io_part(A& a, RecordPart part, S& s, U& u) {
    switch (part) {
        case RecordPart::Hardware:  io_hardware(a, s); break;
        case RecordPart::Processes: io_processes(a, s); break;
        case RecordPart::Events:    io_events(a, s); break;
        case RecordPart::Values:    io_values(a, s, u); break;
    }
}

fs::path to_path(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }
std::string to_utf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

} // namespace

std::string encode_part(RecordPart part, const SystemSnapshot& snap, const ProcessUsage& usage) {
    Writer w;
    io_part(w, part, snap, usage);
    return std::move(w.out);
}

bool decode_part(RecordPart part, const std::string& data, SystemSnapshot& snap, ProcessUsage& usage) {
    Reader r(data);
    io_part(r, part, snap, usage);
    return r.finished();
}

void Recorder::push(double t, int64_t wall_ms, const SystemSnapshot& snap, const ProcessUsage& usage) {
    RecordedFrame f{t, wall_ms, snap.uptime_sec, {}};
    const RecordedFrame* last = frames_.empty() ? nullptr : &frames_.back();
    bool changed = !last;
    size_t added = 0;
    for (size_t i = 0; i < kRecordParts; ++i) {
        std::string data = encode_part(static_cast<RecordPart>(i), snap, usage);
        if (last && *last->parts[i] == data) {
            f.parts[i] = last->parts[i];
            continue;
        }
        changed = true;
        added += data.size();
        data.shrink_to_fit();
        f.parts[i] = std::make_shared<const std::string>(std::move(data));
    }
    if (!changed && t - last->t < kMaxSkip) return;
    bytes_ += added + sizeof(RecordedFrame);
    frames_.push_back(std::move(f));
    while (frames_.size() > 1 && (t - frames_.front().t > max_seconds_ || bytes_ > max_bytes_)) drop_front();
}

void Recorder::drop_front() {
    const RecordedFrame& gone = frames_[0];
    const RecordedFrame& next = frames_[1];
    bytes_ -= sizeof(RecordedFrame);
    for (size_t i = 0; i < kRecordParts; ++i) {
        if (gone.parts[i] != next.parts[i]) bytes_ -= gone.parts[i]->size();
    }
    frames_.pop_front();
}

bool save_recording(const Recording& rec, const std::string& path, std::string& error) {
    if (rec.frames.empty()) {
        error = "Kaydedilecek ölçüm yok";
        return false;
    }
    Writer w;
    w.out.append(kMagic, sizeof(kMagic));
    w(kVersion);
    const RecordedFrame* last = nullptr;
    for (const RecordedFrame& f : rec.frames) {
        uint8_t changed = 0;
        for (size_t i = 0; i < kRecordParts; ++i) {
            if (!last || last->parts[i] != f.parts[i]) changed |= static_cast<uint8_t>(1u << i);
        }
        w(changed);
        w(f.t);
        w(f.wall_ms);
        w(f.uptime);
        for (size_t i = 0; i < kRecordParts; ++i) {
            if (!(changed & (1u << i))) continue;
            w(static_cast<uint32_t>(f.parts[i]->size()));
            w.out += *f.parts[i];
        }
        last = &f;
    }
    w(kEndMark);
    w(static_cast<uint32_t>(rec.frames.size()));

    // Written next to the target first, so a full disk never leaves half a recording under the final name
    std::error_code ec;
    const fs::path target = to_path(path);
    fs::path temp = target;
    temp += ".tmp";
    if (target.has_parent_path()) fs::create_directories(target.parent_path(), ec);
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        // The names of running programs are nobody else's business
        fs::permissions(temp, fs::perms::owner_read | fs::perms::owner_write, ec);
        file.write(w.out.data(), static_cast<std::streamsize>(w.out.size()));
        file.close();
        if (!file) {
            fs::remove(temp, ec);
            error = "Kayıt dosyası yazılamadı";
            return false;
        }
    }
    fs::rename(temp, target, ec);
    if (ec) {
        std::error_code ignored;
        fs::remove(temp, ignored);
        error = "Kayıt dosyası yazılamadı";
        return false;
    }
    return true;
}

bool load_recording(const std::string& path, Recording& rec, std::string& error) {
    std::error_code ec;
    const fs::path source = to_path(path);
    const uint64_t size = fs::file_size(source, ec);
    if (ec) {
        error = "Kayıt dosyası açılamadı";
        return false;
    }
    if (size > kMaxFileBytes) {
        error = "Kayıt dosyası çok büyük";
        return false;
    }
    std::string data(static_cast<size_t>(size), '\0');
    std::ifstream file(source, std::ios::binary);
    if (!file.read(data.data(), static_cast<std::streamsize>(size))) {
        error = "Kayıt dosyası okunamadı";
        return false;
    }
    if (data.compare(0, sizeof(kMagic), kMagic, sizeof(kMagic)) != 0) {
        error = "Bu bir anakart kaydı değil";
        return false;
    }

    size_t pos = sizeof(kMagic);
    bool ok = true;
    auto number = [&](auto& v) {
        using T = std::remove_reference_t<decltype(v)>;
        if (!ok || data.size() - pos < sizeof(T)) {
            ok = false;
            return;
        }
        const std::string field = data.substr(pos, sizeof(T));
        Reader r(field);
        r(v);
        pos += sizeof(T);
    };
    uint32_t version = 0;
    number(version);
    if (ok && (version < 1 || version > kVersion)) {
        error = "Kayıt başka bir program sürümünden, açılamıyor";
        return false;
    }

    error = "Kayıt dosyası bozuk veya eksik";
    std::vector<RecordedFrame> frames;
    SystemSnapshot snap; // Every part is decoded once here, so playing cannot run into damaged data later
    ProcessUsage usage;
    while (true) {
        uint8_t changed = 0;
        number(changed);
        if (!ok) return false;
        if (changed == kEndMark) break;
        if (changed >> kRecordParts || frames.size() >= kMaxFrames) return false;
        RecordedFrame f;
        number(f.t);
        number(f.wall_ms);
        number(f.uptime);
        if (!frames.empty()) {
            f.parts = frames.back().parts;
            if (f.t < frames.back().t) return false;
        }
        for (size_t i = 0; i < kRecordParts; ++i) {
            if (!(changed & (1u << i))) continue;
            uint32_t n = 0;
            number(n);
            if (!ok || data.size() - pos < n) return false;
            f.parts[i] = std::make_shared<const std::string>(data, pos, n);
            pos += n;
            // Values are checked below, against the hardware of this frame
            if (i != static_cast<size_t>(RecordPart::Values) &&
                !decode_part(static_cast<RecordPart>(i), *f.parts[i], snap, usage)) {
                return false;
            }
        }
        const auto& values = f.parts[static_cast<size_t>(RecordPart::Values)];
        for (const auto& p : f.parts) ok = ok && p;
        if (!ok || !decode_part(RecordPart::Values, *values, snap, usage)) return false;
        frames.push_back(std::move(f));
    }
    uint32_t count = 0;
    number(count);
    if (!ok || pos != data.size() || count != frames.size() || frames.empty()) return false;
    rec.frames = std::move(frames);
    error.clear();
    return true;
}

std::string recordings_dir() {
    const std::string dir = app_data_dir();
    return dir.empty() ? "" : to_utf8(to_path(dir) / "recordings");
}

std::string new_recording_path(int64_t wall_ms) {
    const std::string dir = recordings_dir();
    if (dir.empty()) return "";
    const std::time_t sec = static_cast<std::time_t>(wall_ms / 1000);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &sec);
#else
    localtime_r(&sec, &local);
#endif
    char name[64];
    std::strftime(name, sizeof(name), "%Y-%m-%d_%H-%M-%S", &local);
    std::string path = dir + "/" + name + ".mbrec";
    std::error_code ec;
    for (int i = 2; fs::exists(to_path(path), ec); ++i) path = dir + "/" + name + "_" + std::to_string(i) + ".mbrec";
    return path;
}

std::vector<RecordingFile> list_recordings() {
    std::vector<RecordingFile> out;
    const std::string dir = recordings_dir();
    std::error_code ec;
    if (dir.empty()) return out;
    for (fs::directory_iterator it(to_path(dir), ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != ".mbrec") continue;
        std::error_code size_error;
        const uint64_t bytes = it->file_size(size_error);
        if (!size_error) out.push_back({to_utf8(it->path()), to_utf8(it->path().stem()), bytes});
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.name > b.name; });
    return out;
}

} // namespace mb
