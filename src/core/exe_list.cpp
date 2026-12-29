#include "core/exe_list.hpp"

#include <algorithm>
#include <cstdlib>
#include <unordered_map>

namespace mb {

namespace {

// Programs a user would hardly look for. Shells and the file explorer are not among them.
bool is_windows_own(const std::string& base) {
    static constexpr const char* kNames[] = {
        "system", "secure system", "registry", "memory compression", "vmmem", "vmmemwsl", "smss.exe", "csrss.exe",
        "wininit.exe", "winlogon.exe", "services.exe", "lsass.exe", "lsaiso.exe", "svchost.exe", "fontdrvhost.exe",
        "dwm.exe", "conhost.exe", "sihost.exe", "ctfmon.exe", "taskhostw.exe", "spoolsv.exe", "wudfhost.exe",
        "dllhost.exe", "wmiprvse.exe", "runtimebroker.exe", "backgroundtaskhost.exe", "applicationframehost.exe",
        "searchhost.exe", "searchindexer.exe", "searchprotocolhost.exe", "searchfilterhost.exe", "shellhost.exe",
        "shellexperiencehost.exe", "startmenuexperiencehost.exe", "textinputhost.exe", "audiodg.exe", "msmpeng.exe",
        "nissrv.exe", "securityhealthservice.exe", "smartscreen.exe", "tiworker.exe", "trustedinstaller.exe",
    };
    return std::any_of(std::begin(kNames), std::end(kNames), [&](const char* n) { return base == n; });
}

} // namespace

bool is_merged_row(const std::string& name) {
    const size_t open = name.rfind(" (");
    return open != std::string::npos && name.size() > open + 4 && name.compare(name.size() - 2, 2, "x)") == 0 &&
           name.find_first_not_of("0123456789", open + 2) == name.size() - 2;
}

std::string plain_exe_name(const std::string& name) {
    return is_merged_row(name) ? name.substr(0, name.rfind(" (")) : name;
}

std::vector<ExeGroup> group_exes(const RamState& ram) {
    std::vector<ExeGroup> out;
    std::unordered_map<std::string, size_t> known;
    for (const ProcessMemInfo& p : ram.processes) {
        const std::string base = normalize_exe_base(p.name);
        const auto [it, added] = known.try_emplace(base, out.size());
        if (added) out.push_back({plain_exe_name(p.name), 0, 0, is_windows_own(base)});
        ExeGroup& g = out[it->second];
        g.count += is_merged_row(p.name) ? std::max(1, std::atoi(p.name.c_str() + p.name.rfind(" (") + 2)) : 1;
        g.rss_mb += p.memory_mb();
    }
    std::sort(out.begin(), out.end(), [](const ExeGroup& a, const ExeGroup& b) {
        if (a.of_windows != b.of_windows) return b.of_windows;
        return a.rss_mb != b.rss_mb ? a.rss_mb > b.rss_mb : a.name < b.name;
    });
    return out;
}

} // namespace mb
