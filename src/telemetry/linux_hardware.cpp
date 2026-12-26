#if defined(__linux__)

#include "telemetry/linux_hardware.hpp"
#include "telemetry/gpu_detail.hpp"
#include "core/brands.hpp"
#include "core/sockets.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/statvfs.h>
#include <unistd.h>

// Kernel headers. Without them only the unit counts of AMD and Intel GPUs are missing.
#if __has_include(<drm/amdgpu_drm.h>)
#include <drm/amdgpu_drm.h>
#define MB_HAS_AMDGPU 1
#endif
#if __has_include(<drm/i915_drm.h>)
#include <drm/i915_drm.h>
#define MB_HAS_I915 1
#endif

namespace fs = std::filesystem;

namespace mb {

namespace {

std::string trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    return s.substr(start);
}

std::string read_line(const fs::path& p) {
    std::ifstream f(p);
    std::string line;
    if (f.is_open()) std::getline(f, line);
    return trim(line);
}

bool read_number(const fs::path& p, double& out) {
    const std::string s = read_line(p);
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end != s.c_str();
}

int read_int(const fs::path& p, int fallback) {
    double v = 0.0;
    return read_number(p, v) ? static_cast<int>(v) : fallback;
}

uint32_t read_hex(const fs::path& p) {
    return static_cast<uint32_t>(std::strtoul(read_line(p).c_str(), nullptr, 16));
}

// "0-3,8" -> {0, 1, 2, 3, 8}
std::set<int> parse_cpu_list(const std::string& text) {
    std::set<int> out;
    std::istringstream is(text);
    std::string part;
    while (std::getline(is, part, ',')) {
        int a = 0, b = 0;
        const int n = std::sscanf(part.c_str(), "%d-%d", &a, &b);
        if (n < 1) continue;
        if (n == 1) b = a;
        for (int i = a; i <= b && i - a < 4096; ++i) out.insert(i);
    }
    return out;
}

std::vector<fs::path> list_dir(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) out.push_back(it->path());
    std::sort(out.begin(), out.end());
    return out;
}

bool on_disk(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}

bool starts_with(const std::string& s, const char* prefix) { return s.rfind(prefix, 0) == 0; }

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// "16.0 GT/s PCIe" and "16" of a PCI device
std::string read_pcie_link(const fs::path& device) {
    double gt = 0.0;
    if (!read_number(device / "current_link_speed", gt)) return {}; // "Unknown" for devices without a link
    const int gen = gt > 60.0 ? 6 : gt > 30.0 ? 5 : gt > 15.0 ? 4 : gt > 7.0 ? 3 : gt > 4.0 ? 2 : gt > 2.0 ? 1 : 0;
    const int lanes = read_int(device / "current_link_width", 0);
    return lanes > 0 && lanes <= 32 ? pcie_link_text(gen, lanes) : std::string{};
}

fs::path first_match(const fs::path& dir, const char* prefix) {
    for (const fs::path& p : list_dir(dir)) {
        if (starts_with(p.filename().string(), prefix)) return p;
    }
    return {};
}

#if defined(MB_HAS_AMDGPU) || defined(MB_HAS_I915)
class RenderNode {
public:
    explicit RenderNode(const std::string& name) : fd_(open(("/dev/dri/" + name).c_str(), O_RDWR | O_CLOEXEC)) {}
    ~RenderNode() { if (fd_ >= 0) close(fd_); }
    RenderNode(const RenderNode&) = delete;
    RenderNode& operator=(const RenderNode&) = delete;
    int fd() const { return fd_; }

private:
    int fd_;
};
#endif

#if defined(MB_HAS_AMDGPU)
// Kernels and their headers gained these fields one by one
template <typename Info>
void read_amd_caches(const Info& d, GpuFacts& f) {
    if constexpr (requires { d.gl2c_cache_size; }) f.l2_kb = static_cast<int>(d.gl2c_cache_size / 1024);
    if constexpr (requires { d.mall_size; }) f.l3_kb = static_cast<int>(d.mall_size / 1024);
}

void ask_amdgpu(const std::string& node, GpuState& g) {
    const RenderNode render(node);
    if (render.fd() < 0) return;
    drm_amdgpu_info_device d{};
    drm_amdgpu_info request{};
    request.return_pointer = reinterpret_cast<uintptr_t>(&d);
    request.return_size = sizeof(d);
    request.query = AMDGPU_INFO_DEV_INFO;
    if (ioctl(render.fd(), DRM_IOCTL_AMDGPU_INFO, &request) != 0) return;
    g.kind = (d.ids_flags & AMDGPU_IDS_FLAGS_FUSION) != 0 ? GpuKind::Integrated : GpuKind::Discrete;
    g.facts.units = static_cast<int>(d.cu_active_number);
    g.facts.clusters = static_cast<int>(d.num_shader_engines);
    g.facts.bus_bits = static_cast<int>(d.vram_bit_width);
    read_amd_caches(d, g.facts);
    switch (d.vram_type) {
        case AMDGPU_VRAM_TYPE_GDDR5: g.facts.vram_type = "GDDR5"; break;
        case AMDGPU_VRAM_TYPE_HBM:   g.facts.vram_type = "HBM"; break;
        case AMDGPU_VRAM_TYPE_GDDR6: g.facts.vram_type = "GDDR6"; break;
        default: break;
    }
}
#endif

#if defined(MB_HAS_I915)
void ask_i915(const std::string& node, GpuState& g) {
    const RenderNode render(node);
    if (render.fd() < 0) return;
    int value = 0;
    drm_i915_getparam_t request{};
    request.param = I915_PARAM_SUBSLICE_TOTAL;
    request.value = &value;
    if (ioctl(render.fd(), DRM_IOCTL_I915_GETPARAM, &request) == 0 && value > 0) g.facts.units = value;
    value = 0;
    request.param = I915_PARAM_EU_TOTAL;
    if (ioctl(render.fd(), DRM_IOCTL_I915_GETPARAM, &request) == 0 && value > 0) g.facts.eus = value;
}
#endif

} // namespace

void LinuxHardware::read_board(SystemSnapshot& snap) const {
    const fs::path dmi = root_ + "/sys/class/dmi/id";
    const std::string vendor = read_line(dmi / "board_vendor"), board = read_line(dmi / "board_name");
    if (!board.empty()) {
        snap.board_name = vendor.empty() ? board : vendor + " " + board;
    } else if (const std::string model = read_line(root_ + "/proc/device-tree/model"); !model.empty()) {
        snap.board_name = model.substr(0, model.find('\0')); // ARM boards
    }
    if (const std::string bios = read_line(dmi / "bios_version"); !bios.empty()) snap.bios_version = bios;
    snap.form = board_form_from_chassis(read_int(dmi / "chassis_type", 0));
}

void LinuxHardware::read_onboard(SystemSnapshot& snap) const {
    snap.audio_chip.clear(), snap.lan_chip.clear(), snap.wlan_chip.clear();
    for (const fs::path& codec : list_dir(root_ + "/sys/bus/hdaudio/devices")) {
        const uint32_t id = read_hex(codec / "vendor_id"); // Vendor and device in one number
        if (snap.audio_chip.empty()) snap.audio_chip = audio_codec_name(id >> 16, id & 0xFFFFu);
    }
    for (const fs::path& net : list_dir(root_ + "/sys/class/net")) {
        if (!on_disk(net / "device/vendor") || !on_disk(net / "device/class")) continue; // Virtual, or on USB
        std::string& chip = on_disk(net / "wireless") || on_disk(net / "phy80211") ? snap.wlan_chip : snap.lan_chip;
        if (chip.empty()) chip = pci_name(read_hex(net / "device/vendor"), read_hex(net / "device/device"));
    }
}

void LinuxHardware::read_cpu(CpuState& cpu) const {
    std::ifstream info(root_ + "/proc/cpuinfo");
    std::string line, model;
    int listed = 0;
    while (std::getline(info, line)) {
        const size_t colon = line.find(':');
        if (starts_with(line, "processor")) ++listed;
        if (colon == std::string::npos || !model.empty()) continue;
        if (starts_with(line, "model name") || starts_with(line, "Model")) model = trim(line.substr(colon + 1));
    }
    if (!model.empty()) cpu.model = model;

    // /proc/stat numbers the threads, and offline ones leave gaps
    const fs::path base = root_ + "/sys/devices/system/cpu";
    const std::set<int> present = parse_cpu_list(read_line(base / "present"));
    const int count = std::max({1, listed, present.empty() ? 0 : *present.rbegin() + 1});
    cpu.cores.assign(static_cast<size_t>(count), {});

    std::map<std::string, int> core_ids, l3_ids;                  // Physical core; L3 by the threads sharing it
    std::map<int, int> threads_seen;
    std::map<std::string, std::pair<uint32_t, std::set<int>>> l2; // Threads sharing it -> size, cores
    int without_core = 0;
    std::vector<int> package(static_cast<size_t>(count), -1);
    cpu.l3_domains.clear();
    double max_khz = 0.0;

    for (int i = 0; i < count; ++i) {
        CpuCoreMetrics& c = cpu.cores[static_cast<size_t>(i)];
        c.id = i;
        const fs::path dir = base / ("cpu" + std::to_string(i));
        const std::string core = read_line(dir / "topology/core_id");
        if (core.empty()) {
            ++without_core;
            continue;
        }
        const std::string key = read_line(dir / "topology/physical_package_id") + "/" + read_line(dir / "topology/die_id") +
                                "/" + read_line(dir / "topology/cluster_id") + "/" + core;
        c.core = core_ids.emplace(key, static_cast<int>(core_ids.size())).first->second;
        c.smt = threads_seen[c.core]++;
        package[static_cast<size_t>(i)] = read_int(dir / "topology/physical_package_id", -1);

        for (const fs::path& cache : list_dir(dir / "cache")) {
            if (!starts_with(cache.filename().string(), "index")) continue;
            const std::string size = read_line(cache / "size"), type = read_line(cache / "type");
            uint32_t kb = static_cast<uint32_t>(std::strtoul(size.c_str(), nullptr, 10));
            if (!size.empty() && size.back() == 'M') kb *= 1024;
            const std::string shared = read_line(cache / "shared_cpu_list");
            const int level = read_int(cache / "level", 0);
            if (level == 1 && type == "Data") c.l1d_kb = kb;
            if (level == 1 && type == "Instruction") c.l1i_kb = kb;
            if (level == 2) {
                c.l2_kb = kb;
                auto& entry = l2[shared];
                entry.first = kb;
                entry.second.insert(c.core);
            }
            if (level == 3) {
                const auto [it, added] = l3_ids.emplace(shared, static_cast<int>(l3_ids.size()));
                if (added) cpu.l3_domains.push_back(kb);
                c.l3 = it->second;
            }
        }
        double khz = 0.0;
        if (read_number(dir / "cpufreq/cpuinfo_max_freq", khz)) max_khz = std::max(max_khz, khz);
    }

    cpu.topology_known = without_core < count;
    // Boards described by a device tree are single chips; older kernels list their core clusters as packages
    if (fs::exists(root_ + "/proc/device-tree/model")) package.clear();
    assign_core_sockets(cpu, package);
    cpu.logical_threads = static_cast<uint32_t>(present.empty() ? count : static_cast<int>(present.size()));
    cpu.physical_cores = static_cast<uint32_t>(core_ids.size());
    if (max_khz > 0.0) cpu.max_clock_mhz = static_cast<uint32_t>(max_khz / 1000.0);
    cpu.l2_cache_kb = cpu.l3_cache_kb = 0;
    for (const auto& [shared, entry] : l2) {
        cpu.l2_cache_kb += entry.first;
        for (int t : parse_cpu_list(shared)) {
            if (t < count) cpu.cores[static_cast<size_t>(t)].l2_shared_by = static_cast<int>(entry.second.size());
        }
    }
    for (uint32_t kb : cpu.l3_domains) cpu.l3_cache_kb += kb;

    // Core types: Intel registers one PMU per type, Arm reports a relative capacity
    const std::set<int> big = parse_cpu_list(read_line(root_ + "/sys/devices/cpu_core/cpus"));
    const std::set<int> small = parse_cpu_list(read_line(root_ + "/sys/devices/cpu_atom/cpus"));
    if (!big.empty() && !small.empty()) {
        for (CpuCoreMetrics& c : cpu.cores) {
            if (big.count(c.id)) c.kind = CoreClass::Performance;
            // Meteor Lake's low power cores sit outside the ring and are the only ones without the L3
            else if (small.count(c.id)) c.kind = c.l3 < 0 && !cpu.l3_domains.empty() ? CoreClass::LowPower : CoreClass::Efficient;
        }
    } else {
        int top = 0, low = 1 << 30;
        for (int i = 0; i < count; ++i) {
            const int cap = read_int(base / ("cpu" + std::to_string(i)) / "cpu_capacity", 0);
            if (cap > 0) { top = std::max(top, cap); low = std::min(low, cap); }
        }
        for (int i = 0; top > 0 && low < top && i < count; ++i) {
            const int cap = read_int(base / ("cpu" + std::to_string(i)) / "cpu_capacity", 0);
            if (cap > 0) cpu.cores[static_cast<size_t>(i)].kind = cap == top ? CoreClass::Performance : CoreClass::Efficient;
        }
    }
}

void LinuxHardware::read_ram(RamState& ram) const {
    // dmidecode needs root; systemd-udevd has already read the same table and stores it here
    std::ifstream f(root_ + "/run/udev/data/+dmi:id");
    std::map<int, std::map<std::string, std::string>> devices;
    std::string line;
    while (std::getline(f, line)) {
        const std::string prefix = "E:MEMORY_DEVICE_";
        if (!starts_with(line, prefix.c_str())) continue;
        const size_t under = line.find('_', prefix.size()), eq = line.find('=');
        if (under == std::string::npos || eq == std::string::npos || under > eq) continue;
        devices[std::atoi(line.c_str() + prefix.size())][line.substr(under + 1, eq - under - 1)] = trim(line.substr(eq + 1));
    }
    ram.slots.clear();
    for (auto& [index, d] : devices) {
        RamSlotInfo s;
        s.slot_index = static_cast<int>(ram.slots.size());
        s.size_mb = static_cast<uint32_t>(std::strtoull(d["SIZE"].c_str(), nullptr, 10) / (1024 * 1024));
        s.populated = s.size_mb > 0 && d["PRESENT"] != "0";
        s.label = !d["LOCATOR"].empty() ? d["LOCATOR"] : "Yuva " + std::to_string(index + 1);
        s.bank = d["BANK_LOCATOR"];
        s.form = d["FORM_FACTOR"];
        if (s.populated) {
            s.type = d["TYPE"];
            s.manufacturer = d["MANUFACTURER"];
            s.part_number = d["PART_NUMBER"];
            const std::string speed = !d["CONFIGURED_SPEED_MTS"].empty() ? d["CONFIGURED_SPEED_MTS"] : d["SPEED_MTS"];
            s.speed_mt = static_cast<uint32_t>(std::strtoul(speed.c_str(), nullptr, 10));
            s.soldered = starts_with(s.type, "LPDDR") || s.form == "Row Of Chips" || s.form == "Chip" || s.form == "Die";
        }
        ram.slots.push_back(std::move(s));
    }
    number_repeated_labels(ram.slots);
    ram.empty_slots_known = !ram.slots.empty();
}

// "nvme0n1p2" or "dm-0" -> "nvme0n1"
std::string LinuxHardware::parent_disk(const std::string& block_device) const {
    std::string name = block_device;
    for (int depth = 0; depth < 6; ++depth) {
        const fs::path dir = fs::path(root_ + "/sys/class/block") / name;
        const auto slaves = list_dir(dir / "slaves"); // LVM, LUKS, RAID
        if (!slaves.empty()) {
            name = slaves.front().filename().string();
            continue;
        }
        if (on_disk(dir / "partition")) {
            std::error_code ec;
            const fs::path real = fs::canonical(dir, ec);
            if (!ec) name = real.parent_path().filename().string();
        }
        break;
    }
    return name;
}

void LinuxHardware::read_drives(SsdState& ssd) {
    ssd.drives.clear();
    drive_names_.clear();
    for (const fs::path& dir : list_dir(root_ + "/sys/block")) {
        const std::string name = dir.filename().string();
        bool skip = false;
        for (const char* p : {"loop", "ram", "zram", "dm-", "md", "sr", "fd", "nbd", "zd"}) skip = skip || starts_with(name, p);
        double sectors = 0.0;
        if (skip || read_int(dir / "hidden", 0) == 1 || !read_number(dir / "size", sectors) || sectors <= 0.0) continue;

        SsdDriveInfo d;
        d.index = static_cast<int>(ssd.drives.size());
        d.model = read_line(dir / "device/model");
        if (d.model.empty()) d.model = read_line(dir / "device/name"); // SD and eMMC
        if (d.model.empty()) d.model = name;
        d.capacity_gb = static_cast<uint64_t>(sectors * 512.0 / (1024.0 * 1024.0 * 1024.0) + 0.5);
        std::error_code ec;
        const std::string real = fs::canonical(dir, ec).string();
        const std::string id = lower(read_line(dir / "device/vendor") + " " + d.model);
        const bool is_virtual = starts_with(name, "vd") || starts_with(name, "xvd") || id.find("virtual") != std::string::npos ||
                                id.find("qemu") != std::string::npos || id.find("vbox") != std::string::npos ||
                                id.find("vmware") != std::string::npos;
        if (starts_with(name, "nvme")) {
            d.kind = DiskKind::Nvme;
            d.interface_type = "NVMe";
            d.link = read_pcie_link(dir / "device/device");
        } else if (is_virtual) {
            d.kind = DiskKind::Virtual;
            d.interface_type = "sanal";
        } else if (real.find("/usb") != std::string::npos) {
            d.kind = DiskKind::Usb;
            d.interface_type = "USB";
        } else if (starts_with(name, "sd")) {
            d.kind = read_int(dir / "queue/rotational", 0) == 1 ? DiskKind::Hdd : DiskKind::SataSsd;
            d.interface_type = real.find("/ata") != std::string::npos ? "SATA" : "SCSI";
        }
        d.used_known = false;
        d.status.clear();
        ssd.drives.push_back(std::move(d));
        drive_names_.push_back(name);
    }
    read_fill_levels(ssd);
}

void LinuxHardware::read_fill_levels(SsdState& ssd) const {
    struct Fill { double used = 0.0; std::set<std::string> seen; std::vector<std::string> mounts; };
    std::vector<Fill> fill(ssd.drives.size());
    std::ifstream f(root_ + "/proc/mounts");
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream is(line);
        std::string device, mount;
        is >> device >> mount;
        if (!starts_with(device, "/dev/")) continue;
        std::error_code ec;
        const fs::path real = fs::canonical(device, ec); // /dev/mapper names are links to dm-N
        const std::string block = (ec ? fs::path(device) : real).filename().string();
        const std::string disk = parent_disk(block);
        const auto it = std::find(drive_names_.begin(), drive_names_.end(), disk);
        if (it == drive_names_.end()) continue;
        Fill& entry = fill[static_cast<size_t>(it - drive_names_.begin())];
        if (!entry.seen.insert(block).second) continue; // Bind mounts and btrfs subvolumes repeat the device
        struct statvfs vfs{};
        if (statvfs((root_ + mount).c_str(), &vfs) != 0) continue;
        entry.used += static_cast<double>(vfs.f_blocks - vfs.f_bfree) * static_cast<double>(vfs.f_frsize);
        entry.mounts.push_back(mount);
    }
    for (size_t i = 0; i < fill.size(); ++i) {
        SsdDriveInfo& d = ssd.drives[i];
        std::sort(fill[i].mounts.begin(), fill[i].mounts.end()); // "/" first
        d.used_known = !fill[i].mounts.empty();
        d.volumes.clear();
        for (const std::string& m : fill[i].mounts) d.volumes += (d.volumes.empty() ? "" : ", ") + m;
        const double gb = fill[i].used / (1024.0 * 1024.0 * 1024.0);
        d.used_gb = static_cast<uint64_t>(gb + 0.5);
        d.used_pct = d.capacity_gb > 0 ? static_cast<float>(std::clamp(100.0 * gb / static_cast<double>(d.capacity_gb), 0.0, 100.0)) : 0.0f;
    }
    if (ssd.drives.empty()) return;
    const size_t system = static_cast<size_t>(system_drive_index(ssd));
    ssd.model = ssd.drives[system].model;
    ssd.device_name = drive_names_[system];
}

void LinuxHardware::poll_drives(SsdState& ssd, double dt_sec) {
    ssd.read_mb_s = ssd.write_mb_s = ssd.active_pct = 0.0f;
    ssd.iops = ssd.queue_depth = 0;
    std::ifstream f(root_ + "/proc/diskstats");
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream is(line);
        uint64_t major = 0, minor = 0, reads = 0, writes = 0, skip = 0, in_flight = 0;
        std::string name;
        DiskCounters now;
        is >> major >> minor >> name >> reads >> skip >> now.sectors_read >> skip >> writes >> skip >> now.sectors_written >>
            skip >> in_flight >> now.active_ms;
        const auto it = std::find(drive_names_.begin(), drive_names_.end(), name);
        if (!is || it == drive_names_.end()) continue;
        now.ios = reads + writes;
        SsdDriveInfo& d = ssd.drives[static_cast<size_t>(it - drive_names_.begin())];
        const auto prev = prev_.find(name);
        if (prev != prev_.end() && dt_sec > 0.0) {
            const DiskCounters& old = prev->second;
            auto delta = [](uint64_t a, uint64_t b) { return a > b ? static_cast<double>(a - b) : 0.0; };
            const double mb = 512.0 / (1024.0 * 1024.0) / dt_sec;
            d.read_mb_s = static_cast<float>(delta(now.sectors_read, old.sectors_read) * mb);
            d.write_mb_s = static_cast<float>(delta(now.sectors_written, old.sectors_written) * mb);
            d.active_pct = static_cast<float>(std::clamp(delta(now.active_ms, old.active_ms) / (dt_sec * 10.0), 0.0, 100.0));
            ssd.iops += static_cast<uint32_t>(delta(now.ios, old.ios) / dt_sec);
        }
        d.queue_depth = static_cast<uint32_t>(in_flight);
        prev_[name] = now;
        ssd.read_mb_s += d.read_mb_s;
        ssd.write_mb_s += d.write_mb_s;
        ssd.active_pct = std::max(ssd.active_pct, d.active_pct);
        ssd.queue_depth += d.queue_depth;
    }
}

std::string LinuxHardware::pci_name(uint32_t vendor, uint32_t device) const {
    char vendor_id[8], id[8];
    std::snprintf(vendor_id, sizeof(vendor_id), "%04x", vendor & 0xFFFFu);
    std::snprintf(id, sizeof(id), "%04x", device & 0xFFFFu);
    std::string line, maker;
    for (const char* path : {"/usr/share/misc/pci.ids", "/usr/share/hwdata/pci.ids"}) {
        std::ifstream f(root_ + path);
        maker.clear();
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            if (line[0] != '\t') {
                if (!maker.empty()) return maker; // The maker is listed, this device is not
                if (starts_with(line, vendor_id)) maker = trim(line.substr(4));
            } else if (!maker.empty() && line[1] != '\t' && starts_with(line.substr(1), id)) {
                return maker + " " + trim(line.substr(5));
            }
        }
    }
    return maker;
}

std::string LinuxHardware::gpu_name(uint32_t vendor, uint32_t device, uint32_t revision) const {
    char id[8], rev[8];
    std::snprintf(id, sizeof(id), "%04X", device & 0xFFFFu);
    std::snprintf(rev, sizeof(rev), "%02X", revision & 0xFFu);
    std::string line;
    if (vendor == 0x1002) { // libdrm's list tells cards that share a chip apart by their revision
        std::ifstream f(root_ + "/usr/share/libdrm/amdgpu.ids");
        while (std::getline(f, line)) {
            const size_t a = line.find(','), b = a == std::string::npos ? a : line.find(',', a + 1);
            if (b != std::string::npos && trim(line.substr(0, a)) == id && trim(line.substr(a + 1, b - a - 1)) == rev) {
                return trim(line.substr(b + 1));
            }
        }
    }
    char vendor_id[8];
    std::snprintf(vendor_id, sizeof(vendor_id), "%04x", vendor & 0xFFFFu);
    const std::string brand = gpu_vendor_name(gpu_vendor_from_pci(vendor));
    for (const char* path : {"/usr/share/misc/pci.ids", "/usr/share/hwdata/pci.ids"}) {
        std::ifstream f(root_ + path);
        bool inside = false;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            if (line[0] != '\t') {
                if (inside) break;
                inside = starts_with(line, vendor_id);
            } else if (inside && line[1] != '\t' && starts_with(line.substr(1), lower(id).c_str())) {
                // "Navi 44 [Radeon RX 9060 XT]": the name people know is in the brackets
                std::string name = trim(line.substr(5));
                const size_t open = name.rfind('['), close = name.rfind(']');
                if (open != std::string::npos && close != std::string::npos && close > open) name = name.substr(open + 1, close - open - 1);
                return gpu_vendor_from_pci(vendor) == GpuVendor::Unknown ? name : brand + " " + name;
            }
        }
    }
    const bool known = gpu_vendor_from_pci(vendor) != GpuVendor::Unknown;
    return (known ? brand + " GPU " : "GPU ") + vendor_id + ":" + lower(id);
}

std::vector<GpuState> LinuxHardware::read_gpus() const {
    std::vector<GpuState> out;
    for (const fs::path& dev : list_dir(root_ + "/sys/bus/pci/devices")) {
        if ((read_hex(dev / "class") >> 16) != 0x03) continue; // Display controllers, with or without a driver
        const uint32_t vendor = read_hex(dev / "vendor");
        GpuState g;
        g.key = dev.filename().string();
        g.vendor = gpu_vendor_from_pci(vendor);
        // Emulated and server management adapters only show a picture, they compute nothing
        const bool display_only = vendor == 0x1a03 || vendor == 0x102b || vendor == 0x1234 || vendor == 0x1b36 ||
                                  vendor == 0x1af4 || vendor == 0x15ad || vendor == 0x80ee || vendor == 0x1414 || vendor == 0x1013;
        if (display_only) continue;
        g.card_maker = card_maker_from_pci(read_hex(dev / "subsystem_vendor"));
        g.model = gpu_name(vendor, read_hex(dev / "device"), read_hex(dev / "revision"));
        double bytes = 0.0;
        if (read_number(dev / "mem_info_vram_total", bytes)) g.vram_total_mb = static_cast<uint32_t>(bytes / (1024.0 * 1024.0));
        // Intel's integrated GPU is always device 00:02.0
        g.kind = g.vendor == GpuVendor::Intel ? (g.key.find(":00:02.") != std::string::npos ? GpuKind::Integrated : GpuKind::Discrete)
                                              : guess_gpu_kind(g.vendor, g.model, g.vram_total_mb);

        const std::string driver = [&] {
            std::error_code ec;
            return fs::read_symlink(dev / "driver", ec).filename().string();
        }();
        const std::string node = first_match(dev / "drm", "renderD").filename().string();
#if defined(MB_HAS_AMDGPU)
        if (driver == "amdgpu" && !node.empty() && root_.empty()) ask_amdgpu(node, g);
#endif
#if defined(MB_HAS_I915)
        if (driver == "i915" && !node.empty() && root_.empty()) ask_i915(node, g);
#endif
        if (g.integrated() && read_number(dev / "mem_info_gtt_total", bytes)) {
            g.vram_total_mb += static_cast<uint32_t>(bytes / (1024.0 * 1024.0));
        }
        g.source = driver.empty() ? "sürücü yok" : "Linux sürücüsü (" + driver + ")";
        out.push_back(std::move(g));
    }
    return out;
}

void LinuxHardware::poll_gpu(GpuState& g) const {
    if (g.vendor == GpuVendor::Nvidia) return;
    const fs::path dev = fs::path(root_ + "/sys/bus/pci/devices") / g.key;
    g.clear_live();
    g.pcie_link = g.integrated() ? std::string{} : read_pcie_link(dev);

    double v = 0.0;
    if (read_number(dev / "gpu_busy_percent", v)) {
        g.usage_pct = static_cast<float>(std::clamp(v, 0.0, 100.0));
        g.has_usage = true;
    }
    if (read_number(dev / "mem_info_vram_used", v)) {
        double gtt = 0.0;
        if (g.integrated()) read_number(dev / "mem_info_gtt_used", gtt);
        g.vram_used_mb = static_cast<uint32_t>((v + gtt) / (1024.0 * 1024.0));
        g.has_vram_used = true;
    }
    if (read_number(dev / "mem_busy_percent", v)) g.detail.mem_util_pct = {true, static_cast<float>(v)};

    for (const fs::path& hw : list_dir(dev / "hwmon")) {
        // On an APU these sensors describe the whole processor, so they are left out there
        if (!g.integrated() && read_number(hw / "temp1_input", v)) {
            g.temp_c = static_cast<float>(v / 1000.0);
            g.has_temp = true;
        }
        if (!g.integrated() && (read_number(hw / "power1_average", v) || read_number(hw / "power1_input", v))) {
            g.power_watts = static_cast<float>(v / 1e6);
            g.has_power = true;
        }
        if (!g.integrated() && read_number(hw / "power1_cap", v) && v > 0.0) g.detail.power_limit_w = {true, static_cast<float>(v / 1e6)};
        if (read_number(hw / "freq1_input", v)) {
            g.clock_mhz = static_cast<uint32_t>(v / 1e6);
            g.has_clock = true;
        }
        if (read_number(hw / "freq2_input", v)) g.detail.mem_clock_mhz = {true, static_cast<float>(v / 1e6)};
        if (read_number(hw / "fan1_input", v)) {
            g.fan_rpm = static_cast<uint32_t>(v);
            g.has_fan_rpm = true;
            double top = 0.0;
            if (read_number(hw / "fan1_max", top) && top > 0.0) {
                g.fan_pct = static_cast<float>(std::clamp(100.0 * v / top, 0.0, 100.0));
                g.has_fan_pct = true;
            }
        }
    }
    if (!g.has_clock) { // Intel: i915, then the newer xe driver
        const fs::path card = first_match(dev / "drm", "card");
        if ((!card.empty() && read_number(card / "gt_act_freq_mhz", v)) || read_number(dev / "tile0/gt0/freq0/act_freq", v)) {
            g.clock_mhz = static_cast<uint32_t>(v);
            g.has_clock = true;
        }
    }
}

} // namespace mb

#endif
