#include "core/app_data.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace mb {

namespace {

namespace fs = std::filesystem;

fs::path tour_file() {
    const std::string dir = app_data_dir();
    return dir.empty() ? fs::path() : fs::path(std::u8string(dir.begin(), dir.end())) / "tour_seen";
}

} // namespace

std::string app_data_dir() {
#if defined(_WIN32)
    const wchar_t* base = _wgetenv(L"LOCALAPPDATA");
    if (!base || !*base) return "";
    const std::u8string s = (fs::path(base) / "OSProjectMotherboard").u8string();
    return {s.begin(), s.end()};
#else
    const char* data = std::getenv("XDG_DATA_HOME");
    if (data && data[0] == '/') return std::string(data) + "/OSProjectMotherboard";
    const char* home = std::getenv("HOME");
    return home && *home ? std::string(home) + "/.local/share/OSProjectMotherboard" : "";
#endif
}

bool tour_seen() {
    std::error_code ec;
    const fs::path file = tour_file();
    return file.empty() || fs::exists(file, ec); // Where nothing can be kept it would come back on every start
}

void mark_tour_seen() {
    const fs::path file = tour_file();
    if (file.empty()) return;
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream(file) << "1\n";
}

} // namespace mb
