#if defined(__linux__)

#include "telemetry/linux_sensors.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <initializer_list>

namespace fs = std::filesystem;

namespace mb {

namespace {

constexpr double kSearchAgainSec = 30.0; // Drivers can be loaded later

std::string first_line(const fs::path& p) {
    std::ifstream f(p);
    std::string line;
    std::getline(f, line);
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
    return line;
}

template <class T> bool read_number(const fs::path& p, T& out) {
    std::ifstream f(p);
    return static_cast<bool>(f >> out);
}

// Sensors that are not connected report placeholders such as -273150 or exactly 0
Metric celsius(const fs::path& p) {
    int64_t milli = 0;
    if (!read_number(p, milli) || milli == 0 || milli < -60000 || milli > 200000) return {};
    return {true, static_cast<float>(milli) / 1000.0f};
}

Metric rpm(const fs::path& p) {
    uint64_t v = 0;
    if (!read_number(p, v) || v > 30000) return {};
    return {true, static_cast<float>(v)};
}

template <class Read> Metric highest(const std::vector<fs::path>& files, Read read) {
    Metric best;
    for (const fs::path& f : files) {
        const Metric m = read(f);
        if (m.valid && (!best.valid || m.value > best.value)) best = m;
    }
    return best;
}

bool starts(const std::string& s, const char* with) { return s.rfind(with, 0) == 0; }

bool has_any(std::string s, std::initializer_list<const char*> parts) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return std::any_of(parts.begin(), parts.end(), [&](const char* p) { return s.find(p) != std::string::npos; });
}

} // namespace

void LinuxSensors::search(const SystemSnapshot& snap) {
    package_.clear(), vrm_.clear(), pch_.clear(), drive_.clear(), cpu_fan_.clear(), case_fan_.clear(), cores_.clear();
    std::error_code ec;
    for (fs::directory_iterator hw(sys_ / "class/hwmon", ec), end; !ec && hw != end; hw.increment(ec)) {
        const std::string chip = first_line(hw->path() / "name");
        if (chip == "amdgpu" || chip == "nouveau" || chip == "i915" || chip == "xe") continue; // Read with the graphics cards

        std::vector<std::pair<fs::path, std::string>> temps, fans; // Input file and its label
        std::error_code file_ec;
        for (fs::directory_iterator it(hw->path(), file_ec); !file_ec && it != end; it.increment(file_ec)) {
            const std::string file = it->path().filename().string();
            const size_t at = file.rfind("_input");
            if (at == std::string::npos || at + 6 != file.size()) continue;
            const std::string label = first_line(hw->path() / (file.substr(0, at) + "_label"));
            if (starts(file, "temp")) temps.emplace_back(it->path(), label);
            if (starts(file, "fan")) fans.emplace_back(it->path(), label);
        }

        if (chip == "coretemp") { // One of these per processor
            int package = 0;
            for (const auto& [file, label] : temps) {
                if (!starts(label, "Package id ")) continue;
                package = std::atoi(label.c_str() + 11);
                package_.push_back(file);
            }
            for (const auto& [file, label] : temps) {
                if (starts(label, "Core ")) cores_.push_back({package, std::atoi(label.c_str() + 5), file});
            }
        } else if (chip == "k10temp" || chip == "zenpower") { // Tctl can lie above the real temperature, Tdie does not
            const auto die = std::find_if(temps.begin(), temps.end(), [](const auto& t) { return t.second == "Tdie"; });
            package_.push_back(die != temps.end() ? die->first : hw->path() / "temp1_input");
        } else if (chip == "nvme" || chip == "drivetemp") { // Only the drive that the summary describes
            const std::string& disk = snap.ssd.device_name; // "nvme0n1", "sda"
            std::error_code link_ec;
            const std::string owner = fs::canonical(hw->path() / "device", link_ec).filename().string(); // "nvme0"
            const bool same = chip == "nvme" ? !owner.empty() && starts(disk, (owner + "n").c_str())
                                             : !disk.empty() && fs::exists(hw->path() / "device/block" / disk, link_ec);
            if (same) drive_.push_back(hw->path() / "temp1_input");
        } else if (starts(chip, "pch_")) {
            pch_.push_back(hw->path() / "temp1_input");
        } else {
            for (const auto& [file, label] : temps) {
                if (has_any(label, {"vrm", "vr mos"})) vrm_.push_back(file);
                else if (has_any(label, {"pch", "chipset"})) pch_.push_back(file);
            }
        }
        // Without a label nobody knows what hangs on a connector of a desktop board. The drivers of laptops list the machine's own fan.
        const bool laptop_fan = chip == "thinkpad" || chip == "dell_smm" || chip == "asus" || chip == "hp";
        for (const auto& [file, label] : fans) {
            if (has_any(label, {"cpu"}) || (laptop_fan && label.empty())) cpu_fan_.push_back(file);
            else if (has_any(label, {"case", "chassis", "system", "sys fan", "sys_fan"})) case_fan_.push_back(file);
        }
    }

    thread_place_.clear();
    for (const CpuCoreMetrics& c : snap.cpu.cores) {
        const fs::path t = sys_ / "devices/system/cpu" / ("cpu" + std::to_string(c.id)) / "topology";
        std::pair<int, int> place{-1, -1};
        if (!read_number(t / "physical_package_id", place.first) || !read_number(t / "core_id", place.second)) place = {-1, -1};
        thread_place_.push_back(place);
    }

    std::vector<Energy> energy;
    ec.clear();
    for (fs::directory_iterator it(sys_ / "class/powercap", ec), end; !ec && it != end; it.increment(ec)) {
        if (!starts(first_line(it->path() / "name"), "package-")) continue;
        Energy e;
        e.file = it->path() / "energy_uj";
        read_number(it->path() / "max_energy_range_uj", e.range);
        for (const Energy& old : energy_) {
            if (old.file == e.file) e = old;
        }
        energy.push_back(e);
    }
    energy_ = std::move(energy);
}

void LinuxSensors::poll(SystemSnapshot& snap, double now_sec) {
    if (now_sec - searched_at_ >= kSearchAgainSec || thread_place_.size() != snap.cpu.cores.size()) {
        search(snap);
        searched_at_ = now_sec;
    }
    snap.cpu.temp_c = highest(package_, celsius);
    snap.ssd.temp_c = highest(drive_, celsius);
    snap.chipset.vrm_temp_c = highest(vrm_, celsius);
    snap.chipset.pch_temp_c = highest(pch_, celsius);
    snap.chipset.fan_cpu_rpm = highest(cpu_fan_, rpm);
    snap.chipset.fan_case_rpm = highest(case_fan_, rpm);

    for (CpuCoreMetrics& c : snap.cpu.cores) c.temp_c = {};
    for (const CoreSensor& s : cores_) {
        const Metric m = celsius(s.file);
        for (size_t i = 0; i < thread_place_.size(); ++i) {
            if (thread_place_[i] == std::pair{s.package, s.core}) snap.cpu.cores[i].temp_c = m;
        }
    }

    // Power is the energy used since the last look. Most systems let only root read it.
    const double span = now_sec - energy_at_;
    if (span < 0.9) return;
    double joules = 0.0;
    bool all = !energy_.empty();
    for (Energy& e : energy_) {
        uint64_t now = 0;
        const bool ok = read_number(e.file, now);
        if (ok && e.has_last && (now >= e.last || e.range > e.last)) {
            joules += static_cast<double>(now >= e.last ? now - e.last : e.range - e.last + now) / 1e6; // The counter starts over
        } else {
            all = false;
        }
        e.last = now;
        e.has_last = ok;
    }
    snap.cpu.power_watts = all ? Metric{true, static_cast<float>(joules / span)} : Metric{};
    energy_at_ = now_sec;
}

} // namespace mb

#endif
