#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "telemetry/exe_detail.hpp"

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace mb {

namespace {

// NtQuerySystemInformation(SystemProcessInformation): one call describes every process and thread, and no
// process has to be opened for it. Microsoft documents the call but leaves some fields unnamed.
struct NtString {
    USHORT length, capacity;
    WCHAR* text;
};
struct NtThread {
    LARGE_INTEGER kernel, user, created;
    ULONG wait_time;
    PVOID start_address;
    HANDLE pid, tid;
    LONG priority, base_priority;
    ULONG switches, state, wait_reason;
};
struct NtProcess {
    ULONG next, thread_count;
    LARGE_INTEGER reserved[3];
    LARGE_INTEGER created, user, kernel;
    NtString name;
    LONG base_priority;
    HANDLE pid, parent;
    ULONG handles, session;
    ULONG_PTR key;
    SIZE_T memory[11];
    SIZE_T private_pages;
    LARGE_INTEGER io[6];
    // The threads follow
};
#if defined(_WIN64)
static_assert(sizeof(NtThread) == 0x50 && sizeof(NtProcess) == 0x100);
#endif
using NtQueryFn = LONG(WINAPI*)(ULONG, PVOID, ULONG, PULONG);
using ThreadNameFn = HRESULT(WINAPI*)(HANDLE, PWSTR*); // Windows 10 1607 and later

template <class F> F load_function(const wchar_t* module, const char* name) {
    F f = nullptr;
    if (HMODULE m = GetModuleHandleW(module)) {
        const FARPROC p = GetProcAddress(m, name);
        std::memcpy(&f, &p, sizeof(f));
    }
    return f;
}

double now_sec() {
    LARGE_INTEGER freq{}, ticks{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&ticks);
    return static_cast<double>(ticks.QuadPart) / static_cast<double>(freq.QuadPart);
}

std::string utf8(const wchar_t* w, size_t length) {
    if (length == 0) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, static_cast<int>(length), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(std::max(n, 0)), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w, static_cast<int>(length), s.data(), n, nullptr, nullptr);
    return s;
}

uint32_t id_of(HANDLE h) { return static_cast<uint32_t>(reinterpret_cast<ULONG_PTR>(h)); }

ThreadState state_of(ULONG state, ULONG reason) { // KTHREAD_STATE and KWAIT_REASON
    if (state == 1 || state == 2 || state == 3) return ThreadState::Running;
    if (state != 5) return ThreadState::Unknown;
    switch (reason) {
        case 6: case 13: return ThreadState::Event;     // UserRequest, WrUserRequest
        case 15:         return ThreadState::Queue;     // WrQueue
        case 4: case 11: return ThreadState::Sleep;     // DelayExecution
        case 2: case 9:  return ThreadState::Disk;      // PageIn
        case 5: case 12: return ThreadState::Suspended;
        default:         return ThreadState::Waiting;
    }
}

bool starts_with(const std::wstring& s, const std::wstring& prefix) {
    return !prefix.empty() && s.size() >= prefix.size() && _wcsnicmp(s.c_str(), prefix.c_str(), prefix.size()) == 0;
}

std::wstring folder_of(const std::wstring& path) { return path.substr(0, path.rfind(L'\\') + 1); }

class WindowsDetailBackend final : public IExeDetailBackend {
public:
    WindowsDetailBackend()
        : query_(load_function<NtQueryFn>(L"ntdll.dll", "NtQuerySystemInformation")),
          thread_name_(load_function<ThreadNameFn>(L"kernelbase.dll", "GetThreadDescription")) {}

    void idle() override { info_.clear(); }

    RawDetail sample(const ProcessTarget& target, DetailPart part) override {
        RawDetail d;
        d.part = part;
        if (!read_system()) return d;
        d.ok = true;
        d.time_sec = now_sec();
        std::map<uint32_t, const NtProcess*> entries;
        for (const char* at = buffer_.data();;) {
            const NtProcess* p = reinterpret_cast<const NtProcess*>(at);
            if (const uint32_t pid = id_of(p->pid)) {
                const std::string name = p->name.text ? utf8(p->name.text, p->name.length / sizeof(WCHAR)) : "";
                d.processes.push_back({pid, id_of(p->parent), static_cast<uint64_t>(p->created.QuadPart), name});
                entries[pid] = p;
            }
            if (p->next == 0) break;
            at += p->next;
        }
        if (part == DetailPart::Threads) {
            for (uint32_t pid : target_pids(target, d.processes)) add_threads(pid, *entries[pid], d);
        } else if (part == DetailPart::Modules) {
            read_drives();
            std::map<std::wstring, RawModule> all;
            for (uint32_t pid : target_pids(target, d.processes)) add_modules(pid, all, d);
            for (auto& [_, m] : all) d.modules.push_back(std::move(m));
        }
        return d;
    }

private:
    bool read_system() {
        if (!query_) return false;
        if (buffer_.empty()) buffer_.resize(1 << 20);
        for (int attempt = 0; attempt < 5; ++attempt) { // Processes can start between two calls
            ULONG needed = 0;
            const LONG status = query_(5, buffer_.data(), static_cast<ULONG>(buffer_.size()), &needed);
            if (status >= 0) return needed > 0;
            if (static_cast<ULONG>(status) != 0xC0000004UL) return false; // STATUS_INFO_LENGTH_MISMATCH
            buffer_.resize(std::max<size_t>(buffer_.size() * 2, needed + 65536u));
        }
        return false;
    }

    void add_threads(uint32_t pid, const NtProcess& p, RawDetail& d) const {
        const NtThread* t = reinterpret_cast<const NtThread*>(&p + 1);
        for (ULONG i = 0; i < p.thread_count; ++i) {
            d.threads.push_back({pid, id_of(t[i].tid), static_cast<uint64_t>(t[i].created.QuadPart), true,
                                 static_cast<uint64_t>(t[i].kernel.QuadPart + t[i].user.QuadPart),
                                 state_of(t[i].state, t[i].wait_reason), -1, name_of(id_of(t[i].tid))});
        }
    }

    // The name the program gave its thread, empty when it gave none or Windows refuses
    std::string name_of(uint32_t tid) const {
        if (!thread_name_) return {};
        HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
        if (!h) return {};
        std::string name;
        PWSTR text = nullptr;
        if (SUCCEEDED(thread_name_(h, &text)) && text) {
            name = utf8(text, std::wcslen(text));
            LocalFree(text);
        }
        CloseHandle(h);
        return name;
    }

    // Walks the address map and asks which file each program image comes from. This needs no right to read
    // the memory itself, unlike EnumProcessModules, and also covers 32-bit processes.
    void add_modules(uint32_t pid, std::map<std::wstring, RawModule>& all, RawDetail& d) {
        HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
        if (!h) {
            ++d.unreadable;
            return;
        }
        std::wstring exe(1024, L'\0');
        DWORD length = static_cast<DWORD>(exe.size());
        exe.resize(QueryFullProcessImageNameW(h, PROCESS_NAME_NATIVE, exe.data(), &length) ? length : 0);
        const std::wstring home = starts_with(exe, windows_) ? std::wstring() : folder_of(exe);

        std::set<std::wstring> files;
        MEMORY_BASIC_INFORMATION area{};
        wchar_t name[1024];
        const void* last = nullptr;
        for (const char* at = nullptr; VirtualQueryEx(h, at, &area, sizeof(area)) == sizeof(area);) {
            if (area.State == MEM_COMMIT && area.Type == MEM_IMAGE && area.AllocationBase != last) {
                last = area.AllocationBase;
                const DWORD n = GetMappedFileNameW(h, area.AllocationBase, name, 1024);
                if (n > 0) files.insert(std::wstring(name, n));
            }
            const char* next = static_cast<const char*>(area.BaseAddress) + area.RegionSize;
            if (next <= at) break;
            at = next;
        }
        CloseHandle(h);
        if (files.empty()) ++d.unreadable;
        for (const std::wstring& path : files) {
            if (_wcsicmp(path.c_str(), exe.c_str()) == 0) continue;
            RawModule& m = all[path];
            if (m.processes++ > 0) continue;
            const std::wstring file = path.substr(path.rfind(L'\\') + 1);
            m.file = utf8(file.c_str(), file.size());
            m.place = starts_with(path, home) ? ModulePlace::Own
                    : starts_with(path, windows_) ? ModulePlace::System : ModulePlace::Other;
            auto known = info_.find(path);
            if (known == info_.end()) known = info_.emplace(path, read_info(path)).first;
            m.description = known->second.first;
            m.company = known->second.second;
        }
    }

    // Mapped files are named "\Device\HarddiskVolume3\...", files are opened as "C:\..."
    void read_drives() {
        drives_.clear();
        for (wchar_t c = L'A'; c <= L'Z'; ++c) {
            const wchar_t drive[] = {c, L':', 0};
            wchar_t device[512];
            if (QueryDosDeviceW(drive, device, 512)) drives_.emplace_back(std::wstring(device) + L"\\", std::wstring(drive) + L"\\");
        }
        wchar_t dir[MAX_PATH];
        const UINT n = GetWindowsDirectoryW(dir, MAX_PATH);
        windows_.clear();
        for (const auto& [device, drive] : drives_) {
            if (n > 3 && n < MAX_PATH && starts_with(dir, drive)) windows_ = device + (dir + 3) + L"\\";
        }
    }

    // Description and maker from the version block of the file
    std::pair<std::string, std::string> read_info(const std::wstring& path) const {
        std::wstring file;
        for (const auto& [device, drive] : drives_) {
            if (starts_with(path, device)) file = drive + path.substr(device.size());
        }
        DWORD unused = 0;
        const DWORD size = file.empty() ? 0 : GetFileVersionInfoSizeW(file.c_str(), &unused);
        std::vector<char> block(size);
        if (size == 0 || !GetFileVersionInfoW(file.c_str(), 0, size, block.data())) return {};
        struct Language { WORD language, codepage; }* lang = nullptr;
        UINT bytes = 0;
        if (!VerQueryValueW(block.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&lang), &bytes) ||
            bytes < sizeof(Language)) return {};
        auto value = [&](const wchar_t* key) {
            wchar_t query[96];
            std::swprintf(query, 96, L"\\StringFileInfo\\%04x%04x\\%ls", lang->language, lang->codepage, key);
            wchar_t* text = nullptr;
            UINT length = 0;
            if (!VerQueryValueW(block.data(), query, reinterpret_cast<void**>(&text), &length) || !text) return std::string();
            return utf8(text, wcsnlen(text, length));
        };
        return {value(L"FileDescription"), value(L"CompanyName")};
    }

    NtQueryFn query_;
    ThreadNameFn thread_name_;
    std::vector<char> buffer_;
    std::vector<std::pair<std::wstring, std::wstring>> drives_; // Device path -> drive letter
    std::wstring windows_;                                      // Device path of the Windows folder
    std::map<std::wstring, std::pair<std::string, std::string>> info_;
};

} // namespace

std::unique_ptr<IExeDetailBackend> create_exe_detail_backend() { return std::make_unique<WindowsDetailBackend>(); }

} // namespace mb

#endif
