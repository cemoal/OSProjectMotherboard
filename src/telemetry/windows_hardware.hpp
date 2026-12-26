#pragma once

#if defined(_WIN32)

#include "core/types.hpp"

#include <vector>

namespace mb {

// One-time hardware detection through documented Win32 calls. What Windows does not answer stays empty.
void read_windows_cpu(CpuState& cpu);                // Threads of every processor group, cores, core types, caches
void read_windows_smbios(SystemSnapshot& snap);      // Board, BIOS, chassis and memory modules
std::vector<SsdDriveInfo> read_windows_drives();     // Every physical drive with its bus, medium and volumes
void read_windows_onboard(SystemSnapshot& snap);     // Sound codec and network chips
std::vector<GpuState> read_windows_gpus();           // Every DXGI adapter, key = LUID as the GPU counters write it

} // namespace mb

#endif
