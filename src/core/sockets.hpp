#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <string>
#include <vector>

// Which processor a thread and a memory slot belong to on boards with several processors.
namespace mb {

// package = the number the OS gives the processor of every thread, in the order of cpu.cores
inline void assign_core_sockets(CpuState& cpu, const std::vector<int>& package) {
    cpu.sockets = 1;
    for (CpuCoreMetrics& c : cpu.cores) c.socket = 0;
    if (package.size() != cpu.cores.size() || !cpu.topology_known) return;
    std::map<int, std::set<int>> cores;
    for (size_t i = 0; i < package.size(); ++i) {
        if (package[i] >= 0) cores[package[i]].insert(cpu.cores[i].core);
    }
    // Virtual machines often report every core as a processor of its own; that is no board with many sockets
    if (cores.size() < 2 || std::any_of(cores.begin(), cores.end(), [](const auto& p) { return p.second.size() < 2; })) return;
    for (size_t i = 0; i < package.size(); ++i) {
        if (package[i] >= 0) cpu.cores[i].socket = static_cast<int>(std::distance(cores.begin(), cores.find(package[i])));
    }
    cpu.sockets = static_cast<int>(cores.size());
}

struct SocketSummary {
    int cores = 0; // 0 = not known
    int threads = 0;
    float usage_pct = 0.0f;
    uint32_t l3_kb = 0;
};

inline SocketSummary socket_summary(const CpuState& cpu, int socket) {
    SocketSummary s;
    std::set<int> cores, l3;
    for (const CpuCoreMetrics& c : cpu.cores) {
        if (c.socket != socket) continue;
        ++s.threads;
        s.usage_pct += c.usage_pct;
        if (cpu.topology_known && c.core >= 0) cores.insert(c.core);
        if (c.l3 >= 0 && static_cast<size_t>(c.l3) < cpu.l3_domains.size()) l3.insert(c.l3);
    }
    s.cores = static_cast<int>(cores.size());
    if (s.threads > 0) s.usage_pct /= static_cast<float>(s.threads);
    for (int d : l3) s.l3_kb += cpu.l3_domains[static_cast<size_t>(d)];
    return s;
}

namespace detail {

// Number that follows a word: "P1-DIMMA1" and "P" give 1, "PROC 2 DIMM 3" and "PROC" give 2; -1 = not there
inline int number_after(const std::string& text, const std::string& word) {
    for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) {
        if (at > 0 && std::isalnum(static_cast<unsigned char>(text[at - 1]))) continue;
        size_t p = at + word.size();
        while (p < text.size() && (text[p] == ' ' || text[p] == '_' || text[p] == '-' || text[p] == '#')) ++p;
        if (p < text.size() && std::isdigit(static_cast<unsigned char>(text[p]))) return text[p] - '0';
    }
    return -1;
}

// Dell names slots A1.. for the first and B1.. for the second processor: "A1" or "DIMM.Socket.A1"
inline int letter_group(std::string text) {
    const std::string prefix = "DIMM.SOCKET.";
    if (text.rfind(prefix, 0) == 0) text = text.substr(prefix.size());
    if (text.size() < 2 || text.size() > 3 || text[0] < 'A' || text[0] > 'Z') return -1;
    for (size_t i = 1; i < text.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(text[i]))) return -1;
    }
    return text[0] - 'A';
}

} // namespace detail

// The slot names printed by the board tell the processor on most servers. When they do not, the slots
// are shared out evenly in their order and slot_sockets_known says that this is a guess.
inline void assign_slot_sockets(RamState& ram, int sockets) {
    for (RamSlotInfo& s : ram.slots) s.socket = 0;
    ram.slot_sockets_known = true;
    if (sockets < 2 || ram.slots.empty()) return;

    std::vector<size_t> named, unnamed;
    std::vector<std::string> text;
    for (size_t i = 0; i < ram.slots.size(); ++i) {
        const RamSlotInfo& s = ram.slots[i];
        if (s.placeholder) {
            unnamed.push_back(i);
            continue;
        }
        named.push_back(i);
        std::string t = s.label + " | " + s.bank;
        std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        text.push_back(std::move(t));
    }

    auto apply = [&](auto&& group_of) {
        std::map<int, int> groups;
        std::vector<int> of;
        for (const std::string& t : text) {
            const int g = group_of(t);
            if (g < 0) return false;
            of.push_back(g);
            groups.emplace(g, 0);
        }
        if (static_cast<int>(groups.size()) != sockets) return false;
        int next = 0;
        for (auto& [g, index] : groups) index = next++;
        for (size_t i = 0; i < named.size(); ++i) ram.slots[named[i]].socket = groups[of[i]];
        return true;
    };
    bool known = false;
    for (const char* word : {"PROCESSOR", "PROC", "CPU", "SOCKET", "P"}) {
        known = known || apply([&](const std::string& t) { return detail::number_after(t, word); });
    }
    known = known || apply([](const std::string& t) { return detail::letter_group(t.substr(0, t.find(" | "))); });
    if (!known) {
        for (size_t i = 0; i < named.size(); ++i) {
            ram.slots[named[i]].socket = static_cast<int>(i * static_cast<size_t>(sockets) / named.size());
        }
    }
    // Empty slots of which only the number is known fill up the processor with the fewest slots
    std::vector<int> count(static_cast<size_t>(sockets), 0);
    for (size_t i : named) ++count[static_cast<size_t>(ram.slots[i].socket)];
    for (size_t i : unnamed) {
        const auto least = std::min_element(count.begin(), count.end());
        ram.slots[i].socket = static_cast<int>(least - count.begin());
        ++*least;
    }
    ram.slot_sockets_known = known;
}

} // namespace mb
