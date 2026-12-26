#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "telemetry/windows_hardware.hpp"
#include "core/brands.hpp"
#include "core/sockets.hpp"

#include <windows.h>
#include <winioctl.h>
#include <dxgi.h>
#include <setupapi.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <string>

namespace mb {

namespace {

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) s.pop_back();
    const size_t start = s.find_first_not_of(' ');
    return start == std::string::npos ? std::string{} : s.substr(start);
}

std::string narrow(const wchar_t* text) {
    char buf[512] = {};
    WideCharToMultiByte(CP_UTF8, 0, text, -1, buf, sizeof(buf) - 1, nullptr, nullptr);
    return trim(buf);
}

struct Handle {
    explicit Handle(const std::string& path) // Access 0: the queries used here need no administrator rights
        : h(CreateFileA(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr)) {}
    ~Handle() { if (ok()) CloseHandle(h); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    bool ok() const { return h != INVALID_HANDLE_VALUE; }
    HANDLE h;
};

const char* memory_type_name(uint8_t code) { // SMBIOS 7.18.2
    switch (code) {
        case 0x12: return "DDR";
        case 0x13: return "DDR2";
        case 0x18: return "DDR3";
        case 0x1A: return "DDR4";
        case 0x1B: return "LPDDR";
        case 0x1C: return "LPDDR2";
        case 0x1D: return "LPDDR3";
        case 0x1E: return "LPDDR4";
        case 0x20: return "HBM";
        case 0x21: return "HBM2";
        case 0x22: return "DDR5";
        case 0x23: return "LPDDR5";
        case 0x24: return "HBM3";
        default:   return ""; // Shown as "tür okunamıyor"
    }
}

std::string smbios_string(const uint8_t* p, const uint8_t* end, uint8_t index) {
    for (uint8_t cur = 1; index != 0 && p < end && *p != 0; ++cur) {
        const size_t len = strnlen(reinterpret_cast<const char*>(p), static_cast<size_t>(end - p));
        if (cur == index) return trim(std::string(reinterpret_cast<const char*>(p), len));
        p += len + 1;
    }
    return {};
}

} // namespace

void read_windows_cpu(CpuState& cpu) {
    // Threads are numbered group by group, the order in which the provider reads their load
    std::vector<int> group_base;
    int total = 0;
    for (WORD g = 0; g < GetActiveProcessorGroupCount(); ++g) {
        group_base.push_back(total);
        total += static_cast<int>(GetActiveProcessorCount(g));
    }
    cpu.cores.assign(static_cast<size_t>(std::max(1, total)), {});
    for (size_t i = 0; i < cpu.cores.size(); ++i) cpu.cores[i].id = static_cast<int>(i);
    cpu.logical_threads = static_cast<uint32_t>(cpu.cores.size());

    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationAll, nullptr, &bytes);
    std::vector<uint8_t> buf(bytes);
    if (bytes == 0 || !GetLogicalProcessorInformationEx(
            RelationAll, reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()), &bytes)) return;

    auto for_threads = [&](const GROUP_AFFINITY& a, auto&& fn) {
        if (a.Group >= group_base.size()) return;
        for (int bit = 0; bit < 64; ++bit) {
            const size_t at = static_cast<size_t>(group_base[a.Group] + bit);
            if ((static_cast<uint64_t>(a.Mask) >> bit & 1u) && at < cpu.cores.size()) fn(cpu.cores[at]);
        }
    };
    auto for_records = [&](LOGICAL_PROCESSOR_RELATIONSHIP kind, auto&& fn) {
        for (DWORD at = 0; at < bytes;) {
            const auto* info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buf.data() + at);
            if (info->Size == 0) break;
            if (info->Relationship == kind) fn(*info);
            at += info->Size;
        }
    };

    int cores = 0;
    std::vector<int> efficiency(cpu.cores.size(), 0);
    std::set<int> classes;
    for_records(RelationProcessorCore, [&](const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX& r) {
        int smt = 0;
        for (WORD g = 0; g < r.Processor.GroupCount; ++g) {
            for_threads(r.Processor.GroupMask[g], [&](CpuCoreMetrics& c) {
                c.core = cores;
                c.smt = smt++;
                efficiency[static_cast<size_t>(c.id)] = r.Processor.EfficiencyClass; // Higher = faster core
            });
        }
        classes.insert(r.Processor.EfficiencyClass);
        ++cores;
    });
    cpu.physical_cores = static_cast<uint32_t>(cores);
    cpu.topology_known = cores > 0;

    int packages = 0;
    std::vector<int> package(cpu.cores.size(), -1);
    for_records(RelationProcessorPackage, [&](const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX& r) {
        for (WORD g = 0; g < r.Processor.GroupCount; ++g) { // A large processor spans several groups
            for_threads(r.Processor.GroupMask[g], [&](CpuCoreMetrics& c) { package[static_cast<size_t>(c.id)] = packages; });
        }
        ++packages;
    });
    assign_core_sockets(cpu, package);

    cpu.l3_domains.clear();
    cpu.l2_cache_kb = cpu.l3_cache_kb = 0;
    for_records(RelationCache, [&](const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX& r) {
        const CACHE_RELATIONSHIP& cache = r.Cache;
        const uint32_t kb = cache.CacheSize / 1024;
        if (cache.Level == 2) {
            std::set<int> users;
            for_threads(cache.GroupMask, [&](CpuCoreMetrics& c) { users.insert(c.core); });
            for_threads(cache.GroupMask, [&](CpuCoreMetrics& c) {
                c.l2_kb = kb;
                c.l2_shared_by = static_cast<int>(users.size());
            });
            cpu.l2_cache_kb += kb;
        } else if (cache.Level == 3) {
            const int domain = static_cast<int>(cpu.l3_domains.size());
            for_threads(cache.GroupMask, [&](CpuCoreMetrics& c) { c.l3 = domain; });
            cpu.l3_domains.push_back(kb);
            cpu.l3_cache_kb += kb;
        } else if (cache.Level == 1) {
            for_threads(cache.GroupMask, [&](CpuCoreMetrics& c) {
                if (cache.Type == CacheData) c.l1d_kb = kb;
                if (cache.Type == CacheInstruction) c.l1i_kb = kb;
            });
        }
    });

    if (classes.size() > 1) {
        for (CpuCoreMetrics& c : cpu.cores) {
            const int e = efficiency[static_cast<size_t>(c.id)];
            const bool low = (classes.size() > 2 && e == *classes.begin()) || (c.l3 < 0 && !cpu.l3_domains.empty());
            c.kind = e == *classes.rbegin() ? CoreClass::Performance : low ? CoreClass::LowPower : CoreClass::Efficient;
        }
    }
}

void read_windows_smbios(SystemSnapshot& snap) {
    constexpr DWORD kRsmb = 0x52534D42; // 'RSMB'
    const UINT size = GetSystemFirmwareTable(kRsmb, 0, nullptr, 0);
    if (size <= 8) return;
    std::vector<uint8_t> raw(size);
    if (GetSystemFirmwareTable(kRsmb, 0, raw.data(), size) != size) return;

    const uint8_t* p = raw.data() + 8; // Header of RawSMBIOSData
    const uint8_t* end = raw.data() + raw.size();
    std::vector<RamSlotInfo>& slots = snap.ram.slots;
    slots.clear();
    std::set<int> system_arrays; // Type 16 handles whose use is "system memory"; others are flash or cache
    bool board_seen = false;
    while (p + 4 <= end) {
        const uint8_t type = p[0], length = p[1];
        if (length < 4 || p + length > end) break;
        const uint8_t* strings = p + length;
        const uint8_t* next = strings;
        while (next + 1 < end && !(next[0] == 0 && next[1] == 0)) ++next;
        next = next + 2 <= end ? next + 2 : end;
        auto text = [&](int at) { return at < length ? smbios_string(strings, next, p[at]) : std::string{}; };
        auto word = [&](int at) { return at + 1 < length ? static_cast<uint32_t>(p[at] | (p[at + 1] << 8)) : 0u; };

        if (type == 0) {
            if (const std::string bios = text(0x05); !bios.empty()) snap.bios_version = bios;
        } else if (type == 2 && !board_seen) {
            const std::string maker = text(0x04), product = text(0x05);
            if (!product.empty()) snap.board_name = maker.empty() ? product : maker + " " + product;
            board_seen = true;
        } else if (type == 3 && length > 0x05 && snap.form == BoardForm::Unknown) {
            snap.form = board_form_from_chassis(p[0x05] & 0x7F); // Bit 7 = lock present
        } else if (type == 16 && length > 0x05 && p[0x05] == 0x03) {
            system_arrays.insert(static_cast<int>(word(0x02)));
        } else if (type == 17 && length >= 0x15 && system_arrays.count(static_cast<int>(word(0x04)))) {
            const uint32_t field = word(0x0C);
            RamSlotInfo s;
            if (field == 0x7FFF && length >= 0x20) s.size_mb = (word(0x1C) | (word(0x1E) << 16)) & 0x7FFFFFFFu;
            else if (field != 0xFFFF) s.size_mb = (field & 0x8000u) ? (field & 0x7FFFu) / 1024 : field;
            s.slot_index = static_cast<int>(slots.size());
            s.populated = s.size_mb > 0;
            s.label = text(0x10);
            s.bank = text(0x11);
            if (s.label.empty()) s.label = "Yuva " + std::to_string(slots.size() + 1);
            const uint8_t form = p[0x0E];
            s.form = form == 0x09 ? "DIMM" : form == 0x0D ? "SODIMM" : "";
            if (s.populated) {
                s.type = memory_type_name(p[0x12]);
                s.speed_mt = word(0x20) != 0 ? word(0x20) : word(0x15); // Configured speed, else rated speed
                s.manufacturer = text(0x17);
                s.part_number = text(0x1A);
                s.soldered = s.type.rfind("LPDDR", 0) == 0 || form == 0x05 || form == 0x0B || form == 0x10;
            }
            slots.push_back(std::move(s));
        }
        if (type == 127) break;
        p = next;
    }
    assign_slot_sockets(snap.ram, snap.cpu.sockets); // Needs the processors, so read_windows_cpu() comes first
    number_repeated_labels(slots);
    snap.ram.empty_slots_known = !slots.empty();
}

std::vector<SsdDriveInfo> read_windows_drives() {
    struct Volume { std::string names; double used = 0.0; };
    std::map<DWORD, Volume> volumes; // By drive number
    const DWORD letters = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(letters >> i & 1u)) continue;
        const std::string name = std::string(1, static_cast<char>('A' + i)) + ":";
        if (GetDriveTypeA((name + "\\").c_str()) != DRIVE_FIXED && GetDriveTypeA((name + "\\").c_str()) != DRIVE_REMOVABLE) continue;
        const Handle volume("\\\\.\\" + name);
        VOLUME_DISK_EXTENTS extents{};
        DWORD got = 0;
        // A volume across several drives returns more data than fits; its first drive is still filled in
        if (!volume.ok() || (!DeviceIoControl(volume.h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &extents, sizeof(extents), &got, nullptr) &&
                             GetLastError() != ERROR_MORE_DATA)) continue;
        ULARGE_INTEGER total{}, free_bytes{};
        if (extents.NumberOfDiskExtents == 0 || !GetDiskFreeSpaceExA((name + "\\").c_str(), nullptr, &total, &free_bytes)) continue;
        Volume& v = volumes[extents.Extents[0].DiskNumber];
        v.names += (v.names.empty() ? "" : ", ") + name;
        v.used += static_cast<double>(total.QuadPart - free_bytes.QuadPart);
    }

    std::vector<SsdDriveInfo> out;
    constexpr double kGb = 1024.0 * 1024.0 * 1024.0;
    for (DWORD n = 0; n < 64; ++n) {
        const Handle drive("\\\\.\\PhysicalDrive" + std::to_string(n));
        if (!drive.ok()) continue;
        SsdDriveInfo d;
        d.index = static_cast<int>(n);
        DWORD got = 0;

        STORAGE_PROPERTY_QUERY query{};
        query.PropertyId = StorageDeviceProperty;
        query.QueryType = PropertyStandardQuery;
        alignas(STORAGE_DEVICE_DESCRIPTOR) uint8_t buf[2048] = {};
        STORAGE_BUS_TYPE bus = BusTypeUnknown;
        if (DeviceIoControl(drive.h, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), buf, sizeof(buf) - 1, &got, nullptr)) {
            const auto* desc = reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(buf);
            bus = desc->BusType;
            auto text = [&](DWORD at) { return at > 0 && at < sizeof(buf) ? trim(reinterpret_cast<const char*>(buf + at)) : std::string{}; };
            d.model = trim(text(desc->VendorIdOffset) + " " + text(desc->ProductIdOffset));
        }
        if (d.model.empty()) d.model = "PhysicalDrive" + std::to_string(n);

        query.PropertyId = StorageDeviceSeekPenaltyProperty;
        DEVICE_SEEK_PENALTY_DESCRIPTOR seek{};
        const bool seek_known = DeviceIoControl(drive.h, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), &seek, sizeof(seek), &got, nullptr) != 0;

        DISK_GEOMETRY_EX geometry{};
        if (DeviceIoControl(drive.h, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0, &geometry, sizeof(geometry), &got, nullptr) ||
            GetLastError() == ERROR_MORE_DATA) {
            d.capacity_gb = static_cast<uint64_t>(static_cast<double>(geometry.DiskSize.QuadPart) / kGb + 0.5);
        }

        switch (bus) {
            case BusTypeNvme: d.kind = DiskKind::Nvme; d.interface_type = "NVMe"; break;
            case BusTypeUsb:  d.kind = DiskKind::Usb; d.interface_type = "USB"; break;
            case BusTypeVirtual:
            case BusTypeFileBackedVirtual: d.kind = DiskKind::Virtual; d.interface_type = "sanal"; break;
            case BusTypeSata:
            case BusTypeAta:
                d.interface_type = "SATA";
                if (seek_known) d.kind = seek.IncursSeekPenalty ? DiskKind::Hdd : DiskKind::SataSsd;
                break;
            default:
                d.interface_type = bus == BusTypeRAID ? "RAID" : bus == BusTypeSas ? "SAS" : "";
                if (seek_known && seek.IncursSeekPenalty) d.kind = DiskKind::Hdd;
                break;
        }
        const auto v = volumes.find(n);
        d.used_known = v != volumes.end();
        if (d.used_known) {
            d.volumes = v->second.names;
            d.used_gb = static_cast<uint64_t>(v->second.used / kGb + 0.5);
            if (d.capacity_gb > 0) {
                d.used_pct = static_cast<float>(std::clamp(100.0 * v->second.used / kGb / static_cast<double>(d.capacity_gb), 0.0, 100.0));
            }
        }
        d.status.clear();
        out.push_back(std::move(d));
    }
    return out;
}

void read_windows_onboard(SystemSnapshot& snap) {
    snap.audio_chip.clear(), snap.lan_chip.clear(), snap.wlan_chip.clear();
    // Every present device of one bus: its id, its class and the name its driver gives it
    auto each = [](const wchar_t* bus, auto use) {
        const HDEVINFO list = SetupDiGetClassDevsW(nullptr, bus, nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
        if (list == INVALID_HANDLE_VALUE) return;
        SP_DEVINFO_DATA dev{};
        dev.cbSize = sizeof(dev);
        for (DWORD i = 0; SetupDiEnumDeviceInfo(list, i, &dev); ++i) {
            wchar_t id[256] = {}, kind[64] = {}, name[256] = {};
            SetupDiGetDeviceInstanceIdW(list, &dev, id, 255, nullptr);
            SetupDiGetDeviceRegistryPropertyW(list, &dev, SPDRP_CLASS, nullptr, reinterpret_cast<BYTE*>(kind), sizeof(kind) - sizeof(wchar_t), nullptr);
            SetupDiGetDeviceRegistryPropertyW(list, &dev, SPDRP_DEVICEDESC, nullptr, reinterpret_cast<BYTE*>(name), sizeof(name) - sizeof(wchar_t), nullptr);
            use(narrow(id), narrow(kind), narrow(name));
        }
        SetupDiDestroyDeviceInfoList(list);
    };
    each(L"HDAUDIO", [&](const std::string& id, const std::string&, const std::string&) {
        if (snap.audio_chip.empty()) snap.audio_chip = audio_codec_from_pnp(id);
    });
    each(L"PCI", [&](const std::string&, const std::string& kind, const std::string& name) {
        if (kind != "Net") return;
        std::string& chip = is_wireless_name(name) ? snap.wlan_chip : snap.lan_chip;
        if (chip.empty()) chip = name;
    });
}

std::vector<GpuState> read_windows_gpus() {
    std::vector<GpuState> out;
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) return out;
    for (UINT i = 0;; ++i) {
        IDXGIAdapter1* adapter = nullptr;
        if (FAILED(factory->EnumAdapters1(i, &adapter)) || !adapter) break;
        DXGI_ADAPTER_DESC1 desc{};
        const bool ok = SUCCEEDED(adapter->GetDesc1(&desc));
        adapter->Release();
        if (!ok || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 || desc.VendorId == 0x1414) continue; // Microsoft's software renderer
        char key[32];
        std::snprintf(key, sizeof(key), "0x%08lx_0x%08lx", static_cast<unsigned long>(desc.AdapterLuid.HighPart),
                      static_cast<unsigned long>(desc.AdapterLuid.LowPart));
        if (std::any_of(out.begin(), out.end(), [&](const GpuState& g) { return g.key == key; })) continue;
        GpuState g;
        g.key = key;
        g.model = narrow(desc.Description);
        g.vendor = gpu_vendor_from_pci(desc.VendorId);
        g.card_maker = card_maker_from_pci(desc.SubSysId & 0xFFFFu);
        const auto dedicated = static_cast<uint32_t>(desc.DedicatedVideoMemory / (1024 * 1024));
        g.kind = guess_gpu_kind(g.vendor, g.model, dedicated);
        g.vram_total_mb = dedicated + (g.integrated() ? static_cast<uint32_t>(desc.SharedSystemMemory / (1024 * 1024)) : 0);
        g.source = "Windows GPU sayaçları";
        out.push_back(std::move(g));
    }
    factory->Release();
    return out;
}

} // namespace mb

#endif
