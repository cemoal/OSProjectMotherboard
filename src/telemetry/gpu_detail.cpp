#include "telemetry/gpu_detail.hpp"

#include "core/brands.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace mb {

namespace {

// Subset of nvml.h, declared here so that the NVIDIA SDK is not needed to build
using Device = void*;
constexpr int kSuccess = 0;
constexpr int kTemperatureGpu = 0;
constexpr int kClockGraphics = 0;
constexpr int kClockMemory = 2;
constexpr int kClockVideo = 3;
constexpr int kPcieTx = 0;
constexpr int kPcieRx = 1;

struct Utilization { unsigned int gpu, memory; };
struct Memory { unsigned long long total, free, used; };
struct Temperature { unsigned int version; int sensor_type; int temperature; };
struct FanSpeedInfo { unsigned int version, fan, speed; };
struct PciInfo {
    char bus_id_legacy[16];
    unsigned int domain, bus, device, device_id, subsystem_id;
    char bus_id[32];
};

template <typename T>
constexpr unsigned int struct_v1() { return static_cast<unsigned int>(sizeof(T)) | (1u << 24); }

class Library {
public:
    Library() {
#if defined(_WIN32)
        handle_ = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        // Older drivers install it here instead of System32
        wchar_t dir[MAX_PATH] = {};
        const DWORD len = handle_ ? 0 : GetEnvironmentVariableW(L"ProgramW6432", dir, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            const std::wstring path = std::wstring(dir) + L"\\NVIDIA Corporation\\NVSMI\\nvml.dll";
            handle_ = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        }
#else
        handle_ = dlopen("libnvidia-ml.so.1", RTLD_LAZY | RTLD_LOCAL);
        if (!handle_) handle_ = dlopen("/usr/lib/wsl/lib/libnvidia-ml.so.1", RTLD_LAZY | RTLD_LOCAL);
#endif
    }
    ~Library() {
        if (!handle_) return;
#if defined(_WIN32)
        FreeLibrary(handle_);
#else
        dlclose(handle_);
#endif
    }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    template <typename Fn>
    void load(const char* name, Fn& out) const {
        out = nullptr;
        if (!handle_) return;
#if defined(_WIN32)
        out = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(handle_, name)));
#else
        out = reinterpret_cast<Fn>(dlsym(handle_, name));
#endif
    }

private:
#if defined(_WIN32)
    HMODULE handle_ = nullptr;
#else
    void* handle_ = nullptr;
#endif
};

} // namespace

NvmlSampler::NvmlSampler() : thread_(&NvmlSampler::run, this) {}

NvmlSampler::~NvmlSampler() {
    stop_.store(true);
    thread_.join();
}

std::vector<GpuState> NvmlSampler::latest() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return latest_;
}

void NvmlSampler::run() {
    const Library lib;
    int (*init)() = nullptr;
    int (*shutdown)() = nullptr;
    int (*get_count)(unsigned int*) = nullptr;
    int (*get_handle)(unsigned int, Device*) = nullptr;
    lib.load("nvmlInit_v2", init);
    lib.load("nvmlShutdown", shutdown);
    lib.load("nvmlDeviceGetCount_v2", get_count);
    lib.load("nvmlDeviceGetHandleByIndex_v2", get_handle);
    if (!init || !shutdown || !get_count || !get_handle || init() != kSuccess) return;

    // Optional: a missing entry point only makes its own value unavailable
    using UintFn = int (*)(Device, unsigned int*);
    using EngineFn = int (*)(Device, unsigned int*, unsigned int*); // utilization, sampling period
    using IndexedFn = int (*)(Device, int, unsigned int*);
    int (*get_name)(Device, char*, unsigned int) = nullptr;
    int (*get_pci)(Device, PciInfo*) = nullptr;
    int (*get_memory)(Device, Memory*) = nullptr;
    int (*get_utilization)(Device, Utilization*) = nullptr;
    int (*get_temperature_v)(Device, Temperature*) = nullptr;
    int (*get_fan_rpm)(Device, FanSpeedInfo*) = nullptr;
    UintFn get_cores, get_bus_width, get_arch, get_power, get_power_limit, get_fan_pct, get_link_gen, get_link_width;
    EngineFn get_encoder, get_decoder, get_jpeg, get_ofa;
    IndexedFn get_temperature, get_clock, get_pcie;
    lib.load("nvmlDeviceGetName", get_name);
    lib.load("nvmlDeviceGetPciInfo_v3", get_pci);
    lib.load("nvmlDeviceGetMemoryInfo", get_memory);
    lib.load("nvmlDeviceGetUtilizationRates", get_utilization);
    lib.load("nvmlDeviceGetTemperatureV", get_temperature_v);
    lib.load("nvmlDeviceGetFanSpeedRPM", get_fan_rpm);
    lib.load("nvmlDeviceGetNumGpuCores", get_cores);
    lib.load("nvmlDeviceGetMemoryBusWidth", get_bus_width);
    lib.load("nvmlDeviceGetArchitecture", get_arch);
    lib.load("nvmlDeviceGetPowerUsage", get_power);
    lib.load("nvmlDeviceGetEnforcedPowerLimit", get_power_limit);
    lib.load("nvmlDeviceGetFanSpeed", get_fan_pct);
    lib.load("nvmlDeviceGetCurrPcieLinkGeneration", get_link_gen);
    lib.load("nvmlDeviceGetCurrPcieLinkWidth", get_link_width);
    lib.load("nvmlDeviceGetEncoderUtilization", get_encoder);
    lib.load("nvmlDeviceGetDecoderUtilization", get_decoder);
    lib.load("nvmlDeviceGetJpgUtilization", get_jpeg);
    lib.load("nvmlDeviceGetOfaUtilization", get_ofa);
    lib.load("nvmlDeviceGetTemperature", get_temperature);
    lib.load("nvmlDeviceGetClockInfo", get_clock);
    lib.load("nvmlDeviceGetPcieThroughput", get_pcie);

    auto number = [](UintFn fn, Device dev) -> Metric {
        unsigned int value = 0;
        if (!fn || fn(dev, &value) != kSuccess) return {};
        return {true, static_cast<float>(value)};
    };
    auto engine = [](EngineFn fn, Device dev) -> Metric {
        unsigned int value = 0, period = 0;
        if (!fn || fn(dev, &value, &period) != kSuccess) return {};
        return {true, static_cast<float>(value)};
    };
    auto indexed = [](IndexedFn fn, Device dev, int which, float scale) -> Metric {
        unsigned int value = 0;
        if (!fn || fn(dev, which, &value) != kSuccess) return {};
        return {true, static_cast<float>(value) * scale};
    };

    struct Card {
        Device dev = nullptr;
        GpuState fixed; // What does not change while the app runs
    };
    std::vector<Card> cards;
    unsigned int count = 0;
    if (get_count(&count) != kSuccess) count = 0;
    for (unsigned int i = 0; i < count; ++i) {
        Card c;
        if (get_handle(i, &c.dev) != kSuccess || !c.dev) continue;
        GpuState& g = c.fixed;
        g.vendor = GpuVendor::Nvidia;
        g.kind = GpuKind::Discrete;
        g.source = "NVIDIA sürücüsü (NVML)";
        char name[96] = {};
        g.model = get_name && get_name(c.dev, name, sizeof(name)) == kSuccess && name[0] ? name : "NVIDIA GPU";
        PciInfo pci{};
        if (get_pci && get_pci(c.dev, &pci) == kSuccess) {
            char key[32];
            std::snprintf(key, sizeof(key), "%04x:%02x:%02x.0", pci.domain, pci.bus, pci.device);
            g.key = key;
            g.card_maker = card_maker_from_pci(pci.subsystem_id & 0xFFFFu);
        } else {
            g.key = "nvml" + std::to_string(i);
        }
        g.facts.cores = static_cast<int>(number(get_cores, c.dev).value);
        g.facts.bus_bits = static_cast<int>(number(get_bus_width, c.dev).value);
        const Metric arch = number(get_arch, c.dev);
        g.facts.arch = arch.valid && arch.value < 1000.0f ? static_cast<int>(arch.value) : 0; // 0xffffffff = unknown
        cards.push_back(std::move(c));
    }

    using Clock = std::chrono::steady_clock;
    while (!cards.empty() && !stop_.load()) {
        std::vector<GpuState> now;
        for (const Card& c : cards) {
            GpuState g = c.fixed;
            GpuDetail& d = g.detail;
            Utilization util{};
            if (get_utilization && get_utilization(c.dev, &util) == kSuccess) {
                g.usage_pct = static_cast<float>(std::min(util.gpu, 100u));
                g.has_usage = true;
                d.mem_util_pct = {true, static_cast<float>(util.memory)};
            }
            Memory mem{};
            if (get_memory && get_memory(c.dev, &mem) == kSuccess) {
                g.vram_total_mb = static_cast<uint32_t>(mem.total / (1024 * 1024));
                g.vram_used_mb = static_cast<uint32_t>(mem.used / (1024 * 1024));
                g.has_vram_used = true;
            }
            // nvmlDeviceGetTemperature is deprecated since NVML 13; older drivers only have that one
            Temperature temp{struct_v1<Temperature>(), kTemperatureGpu, 0};
            if (get_temperature_v && get_temperature_v(c.dev, &temp) == kSuccess) {
                g.temp_c = static_cast<float>(temp.temperature);
                g.has_temp = true;
            } else if (const Metric t = indexed(get_temperature, c.dev, kTemperatureGpu, 1.0f); t.valid) {
                g.temp_c = t.value;
                g.has_temp = true;
            }
            if (const Metric mw = number(get_power, c.dev); mw.valid) {
                g.power_watts = mw.value / 1000.0f;
                g.has_power = true;
            }
            if (const Metric mhz = indexed(get_clock, c.dev, kClockGraphics, 1.0f); mhz.valid) {
                g.clock_mhz = static_cast<uint32_t>(mhz.value);
                g.has_clock = true;
            }
            // Not supported on most laptops, where the fans belong to the system and not to the GPU
            if (const Metric pct = number(get_fan_pct, c.dev); pct.valid) {
                g.fan_pct = pct.value;
                g.has_fan_pct = true;
            }
            FanSpeedInfo fan{struct_v1<FanSpeedInfo>(), 0, 0};
            if (get_fan_rpm && get_fan_rpm(c.dev, &fan) == kSuccess) {
                g.fan_rpm = fan.speed;
                g.has_fan_rpm = true;
            }
            g.pcie_link = pcie_link_text(static_cast<int>(number(get_link_gen, c.dev).value),
                                         static_cast<int>(number(get_link_width, c.dev).value));
            d.encoder_pct = engine(get_encoder, c.dev);
            d.decoder_pct = engine(get_decoder, c.dev);
            d.jpeg_pct = engine(get_jpeg, c.dev);
            d.ofa_pct = engine(get_ofa, c.dev);
            d.mem_clock_mhz = indexed(get_clock, c.dev, kClockMemory, 1.0f);
            d.video_clock_mhz = indexed(get_clock, c.dev, kClockVideo, 1.0f);
            d.power_limit_w = number(get_power_limit, c.dev);
            d.power_limit_w.value /= 1000.0f;
            now.push_back(std::move(g));
        }
        { // The PCIe average below takes a second; show the cards at once on the first round
            std::lock_guard<std::mutex> lock(mutex_);
            if (latest_.empty()) latest_ = now;
        }

        // Each PCIe reading covers 20 ms. Average many of them, or a short burst would be
        // shown as if it had lasted the whole second.
        struct Sum { float rx = 0.0f, tx = 0.0f; int rx_n = 0, tx_n = 0; };
        std::vector<Sum> sums(cards.size());
        const auto end = Clock::now() + std::chrono::seconds(1);
        while (!stop_.load() && Clock::now() < end) {
            for (size_t i = 0; i < cards.size(); ++i) {
                const Metric r = indexed(get_pcie, cards[i].dev, kPcieRx, 1.0f / 1000.0f); // KB/s -> MB/s
                const Metric t = indexed(get_pcie, cards[i].dev, kPcieTx, 1.0f / 1000.0f);
                if (r.valid) { sums[i].rx += r.value; ++sums[i].rx_n; }
                if (t.valid) { sums[i].tx += t.value; ++sums[i].tx_n; }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
        }
        for (size_t i = 0; i < cards.size(); ++i) {
            const Sum& s = sums[i];
            if (s.rx_n > 0) now[i].detail.pcie_rx_mb_s = {true, s.rx / static_cast<float>(s.rx_n)};
            if (s.tx_n > 0) now[i].detail.pcie_tx_mb_s = {true, s.tx / static_cast<float>(s.tx_n)};
        }

        std::lock_guard<std::mutex> lock(mutex_);
        latest_ = std::move(now);
    }
    shutdown();
}

void merge_nvidia_cards(std::vector<GpuState>& gpus, const std::vector<GpuState>& cards) {
    std::vector<bool> taken(gpus.size(), false);
    auto find = [&](auto&& match) {
        for (size_t i = 0; i < taken.size(); ++i) {
            if (!taken[i] && gpus[i].vendor == GpuVendor::Nvidia && match(gpus[i])) return static_cast<int>(i);
        }
        return -1;
    };
    for (const GpuState& card : cards) {
        int at = find([&](const GpuState& g) { return g.key == card.key; });
        // Windows lists cards by LUID, NVML by PCI address: the name has to do there
        if (at < 0) at = find([&](const GpuState& g) { return g.model == card.model; });
        if (at < 0) at = find([&](const GpuState&) { return true; });
        if (at < 0) {
            gpus.push_back(card);
            continue;
        }
        taken[static_cast<size_t>(at)] = true;
        GpuState& g = gpus[static_cast<size_t>(at)];
        const std::string key = g.key, maker = g.card_maker;
        g = card;
        g.key = key;
        if (g.card_maker.empty()) g.card_maker = maker;
    }
}

void apply_windows_gpu_counters(GpuState& gpu, const WindowsGpuCounters& c) {
    gpu.source = "Windows GPU sayaçları";
    double top = 0.0;
    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return s;
    };
    for (const auto& [type, pct] : c.engine_pct) {
        const float v = static_cast<float>(std::clamp(pct, 0.0, 100.0));
        top = std::max(top, static_cast<double>(v));
        const std::string t = lower(type);
        auto raise = [&](Metric& m) { m = {true, std::max(m.valid ? m.value : 0.0f, v)}; };
        if (t.rfind("copy", 0) == 0) raise(gpu.detail.copy_pct);
        else if (t.rfind("videodecode", 0) == 0 || t.rfind("video decode", 0) == 0) raise(gpu.detail.decoder_pct);
        else if (t.rfind("videoencode", 0) == 0 || t.rfind("video encode", 0) == 0) raise(gpu.detail.encoder_pct);
    }
    if (!c.engine_pct.empty()) {
        gpu.usage_pct = static_cast<float>(top);
        gpu.has_usage = true;
    }
    const double used = gpu.integrated() && c.shared_mb >= 0.0 && c.dedicated_mb >= 0.0 ? c.dedicated_mb + c.shared_mb
                                                                                      : c.dedicated_mb;
    if (used >= 0.0) {
        gpu.vram_used_mb = static_cast<uint32_t>(used);
        gpu.has_vram_used = true;
    }
}

std::string pcie_link_text(int gen, int lanes) {
    if (gen <= 0 || lanes <= 0) return {};
    return "PCIe Gen" + std::to_string(gen) + " x" + std::to_string(lanes);
}

} // namespace mb
