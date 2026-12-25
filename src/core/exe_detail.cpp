#include "core/exe_detail.hpp"

#include "core/types.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <unordered_map>

namespace mb {

namespace {

constexpr double kMinInterval = 0.2;
constexpr double kMaxInterval = 6.0; // An older reading would describe the past, not now

std::string lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

struct Known {
    const char* prefix; // Start of the lower-case file name
    ModuleRole role;
};
// Windows libraries by the API they carry, as the requirements table of each function on Microsoft Learn
// names them, and common Linux libraries by their projects. Only used to sort the list; what a single file
// is comes from the file itself. "name." matches the whole name before the extension.
constexpr Known kKnown[] = {
    {"d3d8.", ModuleRole::Graphics}, {"d3d9.", ModuleRole::Graphics}, {"d3d10", ModuleRole::Graphics},
    {"d3d11", ModuleRole::Graphics}, {"d3d12", ModuleRole::Graphics}, {"d3dcompiler", ModuleRole::Graphics},
    {"dxgi.", ModuleRole::Graphics}, {"dxcore.", ModuleRole::Graphics}, {"dcomp.", ModuleRole::Graphics},
    {"d2d1.", ModuleRole::Graphics}, {"opengl32.", ModuleRole::Graphics}, {"vulkan-1.", ModuleRole::Graphics},
    {"opencl.", ModuleRole::Graphics}, {"nvcuda.", ModuleRole::Graphics},
    {"libgl.", ModuleRole::Graphics}, {"libglx", ModuleRole::Graphics}, {"libegl", ModuleRole::Graphics},
    {"libgles", ModuleRole::Graphics}, {"libvulkan", ModuleRole::Graphics}, {"libdrm", ModuleRole::Graphics},
    {"libgbm", ModuleRole::Graphics}, {"libgallium", ModuleRole::Graphics},

    {"ws2_32.", ModuleRole::Network}, {"wsock32.", ModuleRole::Network}, {"mswsock.", ModuleRole::Network},
    {"winhttp.", ModuleRole::Network}, {"wininet.", ModuleRole::Network}, {"dnsapi.", ModuleRole::Network},
    {"iphlpapi.", ModuleRole::Network}, {"urlmon.", ModuleRole::Network}, {"dhcpcsvc", ModuleRole::Network},
    {"libcurl", ModuleRole::Network}, {"libnss_dns", ModuleRole::Network}, {"libresolv", ModuleRole::Network},
    {"libnghttp", ModuleRole::Network},

    {"mmdevapi.", ModuleRole::Media}, {"audioses.", ModuleRole::Media}, {"dsound.", ModuleRole::Media},
    {"xaudio2", ModuleRole::Media}, {"winmm.", ModuleRole::Media}, {"avrt.", ModuleRole::Media},
    {"mf.", ModuleRole::Media}, {"mfplat.", ModuleRole::Media}, {"mfreadwrite.", ModuleRole::Media},
    {"evr.", ModuleRole::Media}, {"dxva2.", ModuleRole::Media},
    {"libasound", ModuleRole::Media}, {"libpulse", ModuleRole::Media}, {"libpipewire", ModuleRole::Media},
    {"libavcodec", ModuleRole::Media}, {"libavformat", ModuleRole::Media}, {"libavutil", ModuleRole::Media},

    {"user32.", ModuleRole::Interface}, {"gdi32", ModuleRole::Interface}, {"gdiplus.", ModuleRole::Interface},
    {"comctl32.", ModuleRole::Interface}, {"comdlg32.", ModuleRole::Interface}, {"uxtheme.", ModuleRole::Interface},
    {"dwmapi.", ModuleRole::Interface}, {"imm32.", ModuleRole::Interface}, {"msctf.", ModuleRole::Interface},
    {"dwrite.", ModuleRole::Interface}, {"uiautomationcore.", ModuleRole::Interface}, {"shell32.", ModuleRole::Interface},
    {"libx11", ModuleRole::Interface}, {"libxcb", ModuleRole::Interface}, {"libwayland", ModuleRole::Interface},
    {"libgtk", ModuleRole::Interface}, {"libgdk", ModuleRole::Interface}, {"libqt", ModuleRole::Interface},
    {"libpango", ModuleRole::Interface}, {"libcairo", ModuleRole::Interface}, {"libfreetype", ModuleRole::Interface},

    {"bcrypt", ModuleRole::Security}, {"ncrypt", ModuleRole::Security}, {"crypt32.", ModuleRole::Security},
    {"secur32.", ModuleRole::Security}, {"schannel.", ModuleRole::Security}, {"wintrust.", ModuleRole::Security},
    {"webauthn.", ModuleRole::Security},
    {"libssl", ModuleRole::Security}, {"libcrypto", ModuleRole::Security}, {"libgnutls", ModuleRole::Security},
    {"libgcrypt", ModuleRole::Security},

    {"ntdll.", ModuleRole::Base}, {"kernel32.", ModuleRole::Base}, {"kernelbase.", ModuleRole::Base},
    {"advapi32.", ModuleRole::Base}, {"rpcrt4.", ModuleRole::Base}, {"sechost.", ModuleRole::Base},
    {"ucrtbase", ModuleRole::Base}, {"msvcrt.", ModuleRole::Base}, {"msvcp", ModuleRole::Base},
    {"vcruntime", ModuleRole::Base}, {"combase.", ModuleRole::Base}, {"ole32.", ModuleRole::Base},
    {"oleaut32.", ModuleRole::Base}, {"wow64", ModuleRole::Base},
    {"libc.", ModuleRole::Base}, {"libm.", ModuleRole::Base}, {"libstdc++", ModuleRole::Base},
    {"libgcc_s", ModuleRole::Base}, {"libpthread", ModuleRole::Base}, {"libdl.", ModuleRole::Base},
    {"ld-linux", ModuleRole::Base},
};

} // namespace

ModuleRole module_role(const RawModule& m) {
    if (m.place == ModulePlace::Own) return ModuleRole::Own;
    const std::string name = lower(m.file);
    for (const Known& k : kKnown) {
        if (name.compare(0, std::strlen(k.prefix), k.prefix) == 0) return k.role;
    }
    // Graphics drivers have a name per maker, but say in the file what they serve
    for (const char* word : {"Direct3D", "D3D1", "OpenGL", "Vulkan"}) {
        if (m.description.find(word) != std::string::npos) return ModuleRole::Graphics;
    }
    return ModuleRole::Other;
}

const char* module_role_title(ModuleRole r) {
    switch (r) {
        case ModuleRole::Own:       return "Programın kendi parçaları";
        case ModuleRole::Graphics:  return "Grafik";
        case ModuleRole::Network:   return "Ağ";
        case ModuleRole::Media:     return "Ses ve video";
        case ModuleRole::Interface: return "Pencere ve yazı";
        case ModuleRole::Security:  return "Şifreleme ve güvenlik";
        case ModuleRole::Base:      return "Temel sistem";
        default:                    return "Diğer";
    }
}

const char* module_role_text(ModuleRole r) {
    switch (r) {
        case ModuleRole::Own:       return "Exe ile aynı klasörden yüklendi, programla birlikte gelir.";
        case ModuleRole::Graphics:  return "Çizimle ilgilidir, çoğu işi GPU'ya iletir. Yüklü olması GPU'nun şu an çalıştığını göstermez.";
        case ModuleRole::Network:   return "Ağ bağlantısı kurmaya yarar. Yüklü olması şu an veri gittiğini göstermez.";
        case ModuleRole::Media:     return "Ses çalar, kaydeder veya video çözer.";
        case ModuleRole::Interface: return "Pencereleri, düğmeleri ve yazıyı hazırlar.";
        case ModuleRole::Security:  return "Veriyi şifreler, sertifika ve imza denetler.";
        case ModuleRole::Base:      return "Bellek, dosya ve iş parçacığı gibi temel hizmetler. Hemen her programda bulunur.";
        default:                    return "Adından görevi kesin bilinmeyenler. Açıklama varsa dosyanın kendisinden gelir.";
    }
}

const char* thread_state_text(ThreadState s) {
    switch (s) {
        case ThreadState::Running:   return "çalışıyor";
        case ThreadState::Event:     return "olay bekliyor";
        case ThreadState::Queue:     return "yeni iş bekliyor";
        case ThreadState::Sleep:     return "uyuyor";
        case ThreadState::Disk:      return "disk bekliyor";
        case ThreadState::Suspended: return "durduruldu";
        case ThreadState::Waiting:   return "bekliyor";
        default:                     return "okunamadı";
    }
}

std::vector<uint32_t> target_pids(const ProcessTarget& target, const std::vector<RawNode>& processes) {
    std::vector<uint32_t> out;
    const std::string name = normalize_exe_base(target.name);
    for (const RawNode& p : processes) {
        if (target.group ? normalize_exe_base(p.name) == name : p.pid == target.pid) out.push_back(p.pid);
    }
    return out;
}

std::vector<ModuleGroup> group_modules(std::vector<RawModule> modules) {
    std::vector<ModuleGroup> all(kModuleRoles), out;
    for (RawModule& m : modules) all[static_cast<size_t>(module_role(m))].modules.push_back(std::move(m));
    for (size_t i = 0; i < kModuleRoles; ++i) {
        if (all[i].modules.empty()) continue;
        all[i].role = static_cast<ModuleRole>(i);
        std::sort(all[i].modules.begin(), all[i].modules.end(), [](const RawModule& a, const RawModule& b) {
            return a.processes != b.processes ? a.processes > b.processes : lower(a.file) < lower(b.file);
        });
        out.push_back(std::move(all[i]));
    }
    return out;
}

void build_tree(ExeDetail& d, const std::vector<RawNode>& processes, const std::vector<uint32_t>& members) {
    std::unordered_map<uint32_t, const RawNode*> by_pid;
    for (const RawNode& p : processes) by_pid[p.pid] = &p;
    // The OS only keeps the number of the starter. When that process ended and the number was given away
    // again, the new owner is younger than its supposed child.
    auto parent_of = [&](const RawNode& p) -> const RawNode* {
        const auto it = by_pid.find(p.parent);
        if (p.parent == 0 || p.parent == p.pid || it == by_pid.end()) return nullptr;
        const RawNode* q = it->second;
        return p.start_id > 0 && q->start_id > 0 && q->start_id <= p.start_id ? q : nullptr;
    };
    std::unordered_map<uint32_t, std::vector<const RawNode*>> children;
    for (const RawNode& p : processes) {
        if (const RawNode* q = parent_of(p)) children[q->pid].push_back(&p);
    }
    for (auto& [_, list] : children) {
        std::sort(list.begin(), list.end(), [](const RawNode* a, const RawNode* b) {
            return a->start_id != b->start_id ? a->start_id < b->start_id : a->pid < b->pid;
        });
    }
    const std::set<uint32_t> own(members.begin(), members.end());
    std::set<uint32_t> seen;

    struct Item {
        const RawNode* node;
        int depth;
    };
    std::vector<Item> stack;
    std::vector<const RawNode*> roots;
    for (uint32_t pid : members) {
        const auto it = by_pid.find(pid);
        if (it == by_pid.end()) continue;
        bool below = false; // Has another process of the exe somewhere above it
        std::set<uint32_t> path{pid};
        for (const RawNode* q = parent_of(*it->second); q && !below && path.insert(q->pid).second; q = parent_of(*q)) {
            below = own.count(q->pid) > 0;
        }
        if (!below) roots.push_back(it->second);
    }
    std::sort(roots.begin(), roots.end(), [](const RawNode* a, const RawNode* b) {
        return a->start_id != b->start_id ? a->start_id < b->start_id : a->pid < b->pid;
    });
    if (!roots.empty()) {
        // Name a starter only when it holds for every root
        const RawNode* starter = parent_of(*roots.front());
        for (const RawNode* r : roots) {
            if (parent_of(*r) != starter) starter = nullptr;
        }
        if (starter) {
            d.started_by = starter->name;
            d.started_by_pid = starter->pid;
        }
    }

    // Equal leaves next to each other become one row; a browser has dozens of them
    auto add_siblings = [&](const std::vector<const RawNode*>& list, int depth) {
        std::vector<Item> items;
        std::map<std::string, size_t> leaf_row;
        std::vector<const RawNode*> with_children;
        for (const RawNode* p : list) {
            if (seen.count(p->pid)) continue;
            if (children.count(p->pid)) {
                with_children.push_back(p);
                continue;
            }
            seen.insert(p->pid);
            const auto [it, fresh] = leaf_row.try_emplace(p->name, d.tree.size());
            if (fresh) d.tree.push_back({p->name, depth, own.count(p->pid) > 0, {}});
            d.tree[it->second].pids.push_back(p->pid);
        }
        for (auto it = with_children.rbegin(); it != with_children.rend(); ++it) stack.push_back({*it, depth});
    };
    add_siblings(roots, 0);
    while (!stack.empty()) {
        const Item item = stack.back();
        stack.pop_back();
        if (!seen.insert(item.node->pid).second) continue;
        d.tree.push_back({item.node->name, item.depth, own.count(item.node->pid) > 0, {item.node->pid}});
        add_siblings(children[item.node->pid], item.depth + 1);
    }
    for (const TreeRow& r : d.tree) {
        if (!r.selected) d.children += static_cast<int>(r.pids.size());
    }
}

void ExeDetailBuilder::add_threads(ExeDetail& d, const RawDetail& now) {
    const double dt = now.time_sec - prev_time_;
    const bool rates = !prev_.empty() && dt >= kMinInterval && dt <= kMaxInterval;
    if (rates) d.interval_sec = dt;

    std::map<uint32_t, const RawThread*> oldest;
    for (const RawThread& t : now.threads) {
        const RawThread*& o = oldest[t.pid];
        if (t.start_id > 0 && (!o || t.start_id < o->start_id || (t.start_id == o->start_id && t.tid < o->tid))) o = &t;
    }
    std::map<std::pair<uint32_t, uint32_t>, RawThread> next;
    for (const RawThread& t : now.threads) {
        ThreadRow r;
        r.pid = t.pid;
        r.tid = t.tid;
        r.name = t.name;
        r.first = oldest[t.pid] == &t;
        r.state = t.state;
        r.last_core = t.last_core;
        if (rates && t.has_cpu) {
            // A thread that is new here started from zero, and so did a new one with an old number
            uint64_t base = 0;
            bool known = true;
            const auto it = prev_.find({t.pid, t.tid});
            if (it != prev_.end() && it->second.start_id == t.start_id) {
                known = it->second.has_cpu;
                base = std::min(it->second.cpu_100ns, t.cpu_100ns);
            }
            // It cannot have worked longer than it was there: then it is old and was only missed before
            if (base == 0 && static_cast<double>(t.cpu_100ns) > dt * 1.1e7) known = false;
            const double pct = 100.0 * static_cast<double>(t.cpu_100ns - base) / (dt * 1e7);
            if (known) r.core_pct = {true, static_cast<float>(std::clamp(pct, 0.0, 100.0))};
        }
        if (r.core_pct.valid && r.core_pct.value > 0.0f) ++d.working;
        ++d.states[static_cast<size_t>(t.state)];
        d.threads.push_back(std::move(r));
        next[{t.pid, t.tid}] = t;
    }
    std::sort(d.threads.begin(), d.threads.end(), [](const ThreadRow& a, const ThreadRow& b) {
        const float x = a.core_pct.valid ? a.core_pct.value : -1.0f, y = b.core_pct.valid ? b.core_pct.value : -1.0f;
        if (x != y) return x > y;
        return a.pid != b.pid ? a.pid < b.pid : a.tid < b.tid;
    });
    prev_ = std::move(next);
    prev_time_ = now.time_sec;
}

ExeDetail ExeDetailBuilder::update(const ProcessTarget& target, RawDetail now) {
    ExeDetail d;
    d.target = target;
    d.part = now.part;
    d.seq = 1;
    d.readable = now.ok;
    if (!now.ok) {
        prev_.clear();
        return d;
    }
    std::vector<uint32_t> members = target_pids(target, now.processes);
    if (!target.group && !members.empty()) { // A PID can be given to a stranger
        for (const RawNode& p : now.processes) {
            if (p.pid != target.pid || p.start_id == 0) continue;
            if (single_start_id_ == 0) single_start_id_ = p.start_id;
            if (p.start_id != single_start_id_) members.clear();
            break;
        }
    }
    d.alive = !members.empty();
    d.process_count = static_cast<int>(members.size());
    if (!d.alive) {
        prev_.clear();
        return d;
    }
    d.unreadable = now.unreadable;
    d.partial = now.partial;
    if (now.part == DetailPart::Threads) {
        add_threads(d, now);
    } else if (now.part == DetailPart::Modules) {
        d.module_count = static_cast<int>(now.modules.size());
        d.modules = group_modules(std::move(now.modules));
    } else if (now.part == DetailPart::Tree) {
        build_tree(d, now.processes, members);
    }
    return d;
}

std::string thread_summary(const ExeDetail& d) {
    if (d.interval_sec <= 0.0 || d.threads.empty()) return {};
    const Metric& top = d.threads.front().core_pct;
    char buf[200];
    if (!top.valid) return "İş parçacıklarının işlemci süresi okunamadı.";
    if (d.working == 0) {
        std::snprintf(buf, sizeof(buf), "Son %.0f saniyede hiçbirinde işlemci süresi ölçülmedi. Program boşta görünüyor.", d.interval_sec);
        if (d.unreadable > 0) return "Okunabilen iş parçacıklarının hiçbirinde işlemci süresi ölçülmedi.";
        return buf;
    }
    double sum = 0.0;
    for (const ThreadRow& t : d.threads) sum += t.core_pct.valid ? t.core_pct.value : 0.0f;
    const double share = 100.0 * top.value / sum;
    if (d.working == 1) {
        std::snprintf(buf, sizeof(buf), "Son %.0f saniyede %zu iş parçacığından yalnızca biri çalıştı.", d.interval_sec, d.threads.size());
    } else if (share >= 50.0) {
        std::snprintf(buf, sizeof(buf), "Son %.0f saniyedeki işin %%%.0f kadarını tek bir iş parçacığı yaptı.", d.interval_sec, share);
    } else {
        std::snprintf(buf, sizeof(buf), "Son %.0f saniyedeki iş %d iş parçacığına yayıldı. En çok çalışan, işin %%%.0f kadarını yaptı.",
                      d.interval_sec, d.working, share);
    }
    return buf;
}

} // namespace mb
