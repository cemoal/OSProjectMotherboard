#include "core/brands.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <iterator>

namespace mb {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool alnum(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; }
bool digit(char c) { return c >= '0' && c <= '9'; }

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? std::string{} : s.substr(a, b - a + 1);
}

struct Maker {
    const char* reported; // Beginning, in small letters
    const char* name;
};

// Longer beginnings first where one contains the other
constexpr Maker kMakers[] = {
    {"asustek computer inc.", "ASUS"}, {"asustek", "ASUS"}, {"asus", "ASUS"},
    {"micro-star international co., ltd.", "MSI"}, {"micro-star international co., ltd", "MSI"}, {"micro-star international", "MSI"}, {"msi", "MSI"},
    {"gigabyte technology co., ltd.", "Gigabyte"}, {"gigabyte", "Gigabyte"},
    {"asrock", "ASRock"}, {"biostar group", "Biostar"}, {"biostar", "Biostar"}, {"nzxt", "NZXT"},
    {"hewlett-packard", "HP"}, {"hp", "HP"}, {"dell inc.", "Dell"}, {"dell", "Dell"}, {"lenovo", "Lenovo"}, {"acer", "Acer"},
    {"intel corporation", "Intel"}, {"intel", "Intel"}, {"supermicro", "Supermicro"}, {"huawei", "Huawei"},
    {"crucial technology", "Crucial"}, {"crucial", "Crucial"}, {"micron technology", "Micron"}, {"micron", "Micron"},
    {"samsung electronics", "Samsung"}, {"samsung", "Samsung"}, {"sk hynix", "SK hynix"}, {"hynix semiconductor", "SK hynix"}, {"hynix", "SK hynix"},
    {"kingston", "Kingston"}, {"corsair", "Corsair"}, {"g.skill international", "G.Skill"}, {"g skill intl", "G.Skill"}, {"g.skill", "G.Skill"},
    {"a-data technology", "ADATA"}, {"adata technology", "ADATA"}, {"adata", "ADATA"}, {"patriot", "Patriot"}, {"team group", "Team Group"},
    {"lexar", "Lexar"}, {"nanya", "Nanya"}, {"ramaxel", "Ramaxel"}, {"transcend", "Transcend"},
};

// Is `word` in `text` as the beginning of a word?
size_t find_word(const std::string& text, const std::string& word) {
    for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) {
        if (at == 0 || !alnum(text[at - 1])) return at;
    }
    return std::string::npos;
}

// Does the reported name begin with this maker, as whole words?
bool begins_with(const std::string& text, const std::string& maker) {
    return text.rfind(maker, 0) == 0 && (text.size() == maker.size() || !alnum(text[maker.size()]));
}

bool placeholder(const std::string& text) {
    if (text.empty()) return true;
    for (const char* p : {"unknown", "undefined", "to be filled", "not specified", "default string", "none", "n/a", "oem", "o.e.m", "okunamad", "system manufacturer"}) {
        if (text.rfind(p, 0) == 0) return true;
    }
    // JEDEC codes such as "859B" or "0x029E": a number, not a name
    const std::string code = text.rfind("0x", 0) == 0 ? text.substr(2) : text;
    return std::any_of(code.begin(), code.end(), digit) &&
           std::all_of(code.begin(), code.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
}

} // namespace

std::string short_maker(const std::string& reported) {
    const std::string text = trim(reported), low = lower(text);
    if (placeholder(low)) return {};
    for (const Maker& m : kMakers) {
        if (begins_with(low, m.reported)) return m.name;
    }
    return text;
}

std::string short_board_name(const std::string& reported) {
    const std::string text = trim(reported), low = lower(text);
    if (placeholder(low)) return {};
    for (const Maker& m : kMakers) {
        if (!begins_with(low, m.reported)) continue;
        const std::string rest = trim(text.substr(std::string(m.reported).size()));
        return rest.empty() ? m.name : m.name + (" " + rest);
    }
    return text;
}

std::string chipset_from_board(const std::string& board_name) {
    static constexpr const char* kAmd[] = {"A320", "B350", "X370", "B450", "X470", "A520", "B550", "X570", "A620", "B650", "X670", "B840", "B850", "X870",
                                           "X399", "TRX40", "TRX50", "WRX80", "WRX90"};
    static constexpr const char* kIntel[] = {"H110", "B150", "H170", "Z170", "Q170", "B250", "H270", "Z270", "Q270", "H310", "B360", "B365", "H370", "Z370", "Q370",
                                             "Z390", "H410", "B460", "H470", "Z490", "W480", "H510", "B560", "H570", "Z590", "W580", "H610", "B660", "H670", "Z690",
                                             "W680", "B760", "H770", "Z790", "H810", "B860", "Z890", "W880", "X299"};
    auto find = [&](const char* const* names, size_t count, const char* maker) -> std::string {
        for (size_t i = 0; i < count; ++i) {
            const std::string name = names[i];
            const size_t at = find_word(board_name, name);
            if (at == std::string::npos) continue;
            const size_t end = at + name.size();
            if (end < board_name.size() && digit(board_name[end])) continue; // A longer number is something else
            // B650E and X870E are chipsets of their own
            const bool extreme = end < board_name.size() && board_name[end] == 'E' && (end + 1 == board_name.size() || !alnum(board_name[end + 1]));
            return maker + (" " + name) + (extreme && maker[0] == 'A' ? "E" : "");
        }
        return {};
    };
    std::string found = find(kAmd, std::size(kAmd), "AMD");
    return found.empty() ? find(kIntel, std::size(kIntel), "Intel") : found;
}

DriveMaker drive_maker(const std::string& model) {
    const std::string low = lower(trim(model));
    static constexpr Maker kSpelled[] = {
        {"wd", "WD"}, {"wdc", "WD"}, {"western digital", "WD"}, {"samsung", "Samsung"}, {"kingston", "Kingston"}, {"crucial", "Crucial"}, {"seagate", "Seagate"},
        {"toshiba", "Toshiba"}, {"kioxia", "Kioxia"}, {"sandisk", "SanDisk"}, {"intel", "Intel"}, {"adata", "ADATA"}, {"corsair", "Corsair"}, {"micron", "Micron"},
        {"sk hynix", "SK hynix"}, {"skhynix", "SK hynix"}, {"hynix", "SK hynix"}, {"solidigm", "Solidigm"}, {"lexar", "Lexar"}, {"patriot", "Patriot"},
        {"gigabyte", "Gigabyte"}, {"msi", "MSI"}, {"sabrent", "Sabrent"}, {"transcend", "Transcend"}, {"hgst", "HGST"}, {"hitachi", "Hitachi"}, {"pny", "PNY"},
        {"apple", "Apple"}, {"netac", "Netac"}, {"hikvision", "Hikvision"}, {"team", "Team Group"},
    };
    for (const Maker& m : kSpelled) {
        if (begins_with(low, m.reported)) return {m.name, false};
    }
    // Part numbers whose first letters belong to one maker
    auto code = [&](const char* start) { // The letters, then a digit
        const std::string s = start;
        return low.rfind(s, 0) == 0 && low.size() > s.size() && digit(low[s.size()]);
    };
    if (code("ct") && low.find("ssd") != std::string::npos) return {"Crucial", true};
    if (code("st")) return {"Seagate", true};
    if (code("wds") || code("wd")) return {"WD", true};
    if (low.rfind("mzvl", 0) == 0 || low.rfind("mz-", 0) == 0) return {"Samsung", true};
    if (low.rfind("mtfd", 0) == 0) return {"Micron", true};
    if (low.rfind("ssdpe", 0) == 0) return {"Intel", true};
    return {};
}

std::string drive_title(const std::string& model) {
    const DriveMaker maker = drive_maker(model);
    return maker.from_code ? maker.name + " " + model : model;
}

std::string audio_codec_name(uint32_t vendor, uint32_t device) {
    char text[48];
    switch (vendor) {
        case 0x10EC: { // Realtek: the number is mostly the name, a few differ
            switch (device) {
                case 0x0899: return "Realtek ALC898";
                case 0x0900: return "Realtek ALC1150";
                case 0x0B00: return "Realtek ALCS1200A";
                case 0x1168: return "Realtek ALC1220";
                default: break;
            }
            for (uint32_t same : {0x0233u, 0x0235u, 0x0236u, 0x0245u, 0x0255u, 0x0256u, 0x0257u, 0x0274u, 0x0285u, 0x0287u, 0x0289u, 0x0294u, 0x0295u, 0x0298u, 0x0299u,
                                  0x0662u, 0x0887u, 0x0892u, 0x0897u, 0x1220u}) {
                if (device != same) continue;
                std::snprintf(text, sizeof(text), "Realtek ALC%x", device);
                return text;
            }
            std::snprintf(text, sizeof(text), "Realtek (kod %04X)", device & 0xFFFFu);
            return text;
        }
        case 0x14F1: return "Conexant";
        case 0x1013: return "Cirrus Logic";
        case 0x1106: return "VIA";
        case 0x111D: return "IDT";
        default: return {}; // Graphics cards (HDMI sound), modems, virtual machines
    }
}

std::string audio_codec_from_pnp(const std::string& pnp_id) {
    auto hex_after = [&](const char* key) -> uint32_t {
        const size_t at = pnp_id.find(key);
        return at == std::string::npos ? 0u : static_cast<uint32_t>(std::strtoul(pnp_id.substr(at + 4, 4).c_str(), nullptr, 16));
    };
    if (pnp_id.rfind("HDAUDIO\\FUNC_01", 0) != 0) return {};
    return audio_codec_name(hex_after("VEN_"), hex_after("DEV_"));
}

std::string card_maker_from_pci(uint32_t subsystem_vendor) {
    switch (subsystem_vendor) {
        case 0x1043: return "ASUS";
        case 0x1462: return "MSI";
        case 0x1458: return "Gigabyte";
        case 0x1849: return "ASRock";
        case 0x3842: return "EVGA";
        case 0x19DA: return "Zotac";
        case 0x1569: return "Palit";
        case 0x10B0: return "Gainward";
        case 0x196E: return "PNY";
        case 0x1DA2:
        case 0x174B: return "Sapphire";
        case 0x148C: return "PowerColor";
        case 0x1682:
        case 0x1EAE: return "XFX";
        case 0x1028: return "Dell";
        case 0x103C: return "HP";
        case 0x17AA: return "Lenovo";
        case 0x1025: return "Acer";
        case 0x10DE: return "NVIDIA";
        case 0x1002: return "AMD";
        case 0x8086: return "Intel";
        default:     return {};
    }
}

std::string card_maker_from_pnp(const std::string& pnp_id) {
    const size_t at = pnp_id.find("SUBSYS_"); // Card number and maker, four digits each
    if (at == std::string::npos || pnp_id.size() < at + 15) return {};
    return card_maker_from_pci(static_cast<uint32_t>(std::strtoul(pnp_id.substr(at + 11, 4).c_str(), nullptr, 16)));
}

bool is_wireless_name(const std::string& adapter) {
    const std::string low = lower(adapter);
    for (const char* word : {"wi-fi", "wifi", "wireless", "wlan", "802.11", "centrino"}) {
        if (low.find(word) != std::string::npos) return true;
    }
    return false;
}

} // namespace mb
