#include "core/intel_igpu.hpp"

#include <cctype>
#include <vector>

namespace mb {

namespace {

using Arch = IntelIgpu::Arch;

// Names that stand for one chip. "HD Graphics 630" also ends with "Graphics 630", as "UHD Graphics 630" does.
struct NamedGpu {
    const char* name;
    Arch arch;
    int units;
};

constexpr NamedGpu kByName[] = {
    {"Graphics 500", Arch::Gen9, 12}, {"Graphics 505", Arch::Gen9, 18}, {"Graphics 510", Arch::Gen9, 12},
    {"Graphics 515", Arch::Gen9, 24}, {"Graphics 520", Arch::Gen9, 24}, {"Graphics 530", Arch::Gen9, 24},
    {"Graphics 540", Arch::Gen9, 48}, {"Graphics 550", Arch::Gen9, 48}, {"Graphics 580", Arch::Gen9, 72},
    {"Graphics 600", Arch::Gen9, 12}, {"Graphics 605", Arch::Gen9, 18}, {"Graphics 610", Arch::Gen9, 12},
    {"Graphics 615", Arch::Gen9, 24}, {"Graphics 617", Arch::Gen9, 24}, {"Graphics 620", Arch::Gen9, 24},
    {"Graphics 630", Arch::Gen9, 24}, {"Graphics 640", Arch::Gen9, 48}, {"Graphics 645", Arch::Gen9, 48},
    {"Graphics 650", Arch::Gen9, 48}, {"Graphics 655", Arch::Gen9, 48},
    {"Graphics 710", Arch::XeLp, 16}, {"Graphics 730", Arch::XeLp, 24}, {"Graphics 750", Arch::XeLp, 32},
    {"Graphics 770", Arch::XeLp, 32},
    {"Arc 130T", Arch::XeLpgPlus, 7}, {"Arc 140T", Arch::XeLpgPlus, 8},
    {"Arc 130V", Arch::Xe2, 7},       {"Arc 140V", Arch::Xe2, 8},
    {"Arc B370", Arch::Xe3, 10},      {"Arc B390", Arch::Xe3, 12},
    {"Arc Pro B370", Arch::Xe3, 10},  {"Arc Pro B390", Arch::Xe3, 12},
};

// Processors whose GPU has a name without a number
struct CpuGroup {
    Arch arch;
    int units;
    const char* cpus; // Separated by spaces
};

constexpr CpuGroup kByCpu[] = {
    // 8th to 10th generation, listed as UHD Graphics
    {Arch::Gen9, 24, "10110U 10210U 10310U 10510U 10610U 10810U 10300H 10400H 10500H 10750H 10850H 10870H 10875H 10885H 10980HK"},
    // Ice Lake
    {Arch::Gen11, 32, "1005G1 1035G1"},
    {Arch::Gen11, 48, "1000G4 1030G4 1035G4"},
    {Arch::Gen11, 64, "1030G7 1035G7 1060G7 1065G7"},
    // Tiger Lake
    {Arch::XeLp, 96, "1160G7 1165G7 1180G7 1185G7 1195G7 11320H 11370H 11375H 11390H"},
    {Arch::XeLp, 80, "1130G7 1135G7 1140G7 1145G7 1155G7 11300H"},
    {Arch::XeLp, 48, "1110G4 1115G4 1120G4 1125G4 6305 7505"},
    {Arch::XeLp, 32, "11500H 11600H 11800H 11850H 11900H 11950H 11980HK 11855M 11955M"},
    {Arch::XeLp, 16, "11260H 11400H"},
    // Alder Lake, Raptor Lake and the Core Series 1 and 2 built from it
    {Arch::XeLp, 96, "12700H 12800H 12900H 12900HK 1260P 1270P 1280P 1250U 1255U 1260U 1265U "
                     "13700H 13705H 13800H 13900H 13900HK 13905H 1360P 1370P 1355U 1365U 150U 250U 250H 270H"},
    {Arch::XeLp, 80, "12500H 12600H 1240P 1250P 1230U 1235U 1240U 1245U 13500H 13505H 13600H 1340P 1350P "
                     "1334U 1335U 1345U 120U 220U 220H"},
    {Arch::XeLp, 64, "12650H 1220P 1210U 1215U 13620H 1305U 1315U 100U 240H"},
    {Arch::XeLp, 48, "12450H 8500 8505 7300 7305 13420H U300 210H"},
    {Arch::XeLp, 32, "12600HX 12650HX 12800HX 12850HX 12900HX 12950HX 13500HX 13600HX 13700HX 13850HX 13900HX 13950HX "
                     "13980HX 14500HX 14700HX 14900HX N200 N250 N300 N305 N350 N355"},
    {Arch::XeLp, 24, "N97 N100 N150"},
    {Arch::XeLp, 16, "12450HX 13450HX 13650HX 14450HX 14650HX N50 N95"},
    // Meteor Lake. The 135H is missing on purpose: the sources disagree about it.
    {Arch::XeLpg, 8, "155H 165H 185H"},
    {Arch::XeLpg, 7, "125H"},
    {Arch::XeLpg, 4, "125U 134U 135U 155U 164U 165U"},
    {Arch::XeLpg, 3, "115U"},
    // Arrow Lake
    {Arch::XeLpgPlus, 8, "235H 255H 265H 285H"},
    {Arch::XeLpgPlus, 7, "225H"},
    {Arch::XeLpg, 4, "225U 235U 255U 265U 255HX 265HX 270HX 275HX 285HX 290HX 245 245K 245T 265 265K 265T 285 285K 285T"},
    {Arch::XeLpg, 3, "235HX 245HX 251HX 235 235T"},
    {Arch::XeLpg, 2, "225 225T"},
    // Lunar Lake
    {Arch::Xe2, 8, "256V 258V 266V 268V 288V"},
    {Arch::Xe2, 7, "226V 228V 236V 238V"},
    // Panther Lake and Wildcat Lake
    {Arch::Xe3, 12, "358H 368H 378H 388H"},
    {Arch::Xe3, 10, "338H"},
    {Arch::Xe3, 4, "325 335 336H 355 356H 365 366H 386H"},
    {Arch::Xe3, 2, "315 320 322 330 332 350 360"},
    {Arch::Xe3, 1, "304 305"},
};

std::vector<std::string> words(const std::string& text) {
    std::vector<std::string> out(1);
    for (char c : text) {
        if (std::isalnum(static_cast<unsigned char>(c))) out.back() += c;
        else if (!out.back().empty()) out.emplace_back();
    }
    if (out.back().empty()) out.pop_back();
    return out;
}

bool contains(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

bool ends_with_word(const std::string& s, const std::string& end) {
    return s.size() >= end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0;
}

} // namespace

bool find_intel_igpu(const std::string& gpu_name, const std::string& cpu_model, IntelIgpu& out) {
    const std::vector<std::string> cpu = words(cpu_model);
    auto cpu_is = [&](const std::string& model) {
        for (const std::string& w : cpu) {
            if (w == model) return true;
        }
        return false;
    };
    auto found = [&](Arch arch, int units) {
        out = {};
        out.arch = arch;
        out.units = units;
        // Only the full chips: which subslices are off on the smaller ones is not published
        if (arch == Arch::Gen9 && units == 24) out.clusters = 3;
        if (arch == Arch::XeLp && units == 96) out.clusters = 6;
        if (arch == Arch::XeLpg && units == 8) out.clusters = 2;
        if (arch == Arch::Xe2 && units == 8) out.clusters = 2, out.l2_kb = 8192;
        if (arch == Arch::Xe3 && units == 12) out.clusters = 2, out.l2_kb = 16384;
        if (arch == Arch::Xe3 && units == 4) out.clusters = 1, out.l2_kb = 4096;
        return true;
    };

    for (const NamedGpu& g : kByName) {
        if (!ends_with_word(gpu_name, g.name)) continue;
        // Sold with 23 or 24 units under the same name
        if (contains(gpu_name, "Graphics 630") && (cpu_is("8100") || cpu_is("8350K"))) return false;
        return found(g.arch, g.units);
    }

    // Anything else with a number, and the older HD Graphics, is a chip the tables do not have
    if (contains(gpu_name, "HD Graphics") && !contains(gpu_name, "UHD Graphics")) return false;
    if (!cpu_model.empty() && !contains(cpu_model, "Intel")) return false;
    for (const CpuGroup& g : kByCpu) {
        for (const std::string& model : words(g.cpus)) {
            if (cpu_is(model)) return found(g.arch, g.units);
        }
    }
    return false;
}

} // namespace mb
