#pragma once
#if defined(_WIN32)

// Include <windows.h> and <winternl.h> first

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mb {

// Record of NtQuerySystemInformation class 5 (Vista and later). It describes every process, protected
// ones too, without opening them.
struct NtProcessRecord {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER KernelTime;
    UNICODE_STRING ImageName;
    LONG BasePriority;
    HANDLE UniqueProcessId;
    HANDLE InheritedFromUniqueProcessId;
    ULONG HandleCount;
    ULONG SessionId;
    ULONG_PTR UniqueProcessKey;
    SIZE_T PeakVirtualSize;
    SIZE_T VirtualSize;
    ULONG PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
    SIZE_T PrivatePageCount;
    LARGE_INTEGER ReadOperationCount;
    LARGE_INTEGER WriteOperationCount;
    LARGE_INTEGER OtherOperationCount;
    LARGE_INTEGER ReadTransferCount;
    LARGE_INTEGER WriteTransferCount;
    LARGE_INTEGER OtherTransferCount;

    uint32_t pid() const { return static_cast<uint32_t>(reinterpret_cast<ULONG_PTR>(UniqueProcessId)); }
};
#if defined(_WIN64)
static_assert(offsetof(NtProcessRecord, WorkingSetSize) == 0x90 && offsetof(NtProcessRecord, PrivatePageCount) == 0xC8 &&
              offsetof(NtProcessRecord, ReadTransferCount) == 0xE8 && sizeof(NtProcessRecord) == 0x100);
#endif

using NtQuerySystemInformationFn = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);

inline NtQuerySystemInformationFn nt_query_system_information() {
    static const auto fn = reinterpret_cast<NtQuerySystemInformationFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQuerySystemInformation")));
    return fn;
}

// Calls fn(record) for every process except the idle one. false = the list could not be read.
template <class Fn> bool each_nt_process(std::vector<uint8_t>& buffer, Fn fn) {
    const auto query = nt_query_system_information();
    if (!query) return false;
    constexpr LONG kTooSmall = static_cast<LONG>(0xC0000004L);
    if (buffer.size() < 512 * 1024) buffer.resize(512 * 1024);
    LONG status = kTooSmall;
    for (int attempt = 0; attempt < 6; ++attempt) { // The list can grow between two calls
        ULONG needed = 0;
        status = query(5, buffer.data(), static_cast<ULONG>(buffer.size()), &needed);
        if (status != kTooSmall) break;
        buffer.resize(std::max<size_t>(buffer.size() * 2, static_cast<size_t>(needed) + 64 * 1024));
    }
    if (status != 0) return false;
    for (size_t at = 0;;) {
        const auto* record = reinterpret_cast<const NtProcessRecord*>(buffer.data() + at);
        if (record->pid() != 0) fn(*record);
        if (record->NextEntryOffset == 0) return true;
        at += record->NextEntryOffset;
    }
}

} // namespace mb

#endif
