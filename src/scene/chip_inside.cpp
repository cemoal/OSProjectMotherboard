// Inside of the memory and of an SSD: from the chip down to a single cell. The structure is general
// knowledge, see core/memory_inside.hpp. The only reading in here is the traffic of the drive.
#include "scene/motherboard_scene.hpp"

#include "raymath.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace mb {

namespace {
constexpr Color kTray{30, 30, 29, 255};
constexpr Color kFrameLine{44, 44, 42, 255};
constexpr Color kLitRow{190, 170, 246, 255};
constexpr Color kLitFlash{120, 214, 184, 255};
constexpr Color kStale{206, 152, 104, 255};

Color part_color(InsidePart part) {
    switch (part) {
        case InsidePart::Bank:
        case InsidePart::Row:
        case InsidePart::Capacitor:       return {152, 133, 208, 255};
        case InsidePart::RowDecoder:
        case InsidePart::WordLine:
        case InsidePart::ControlGate:
        case InsidePart::SsdCpu:          return {206, 152, 104, 255};
        case InsidePart::ColumnDecoder:
        case InsidePart::CommandLogic:
        case InsidePart::MapTable:        return {199, 169, 107, 255};
        case InsidePart::BitLine:
        case InsidePart::DataPins:
        case InsidePart::HostPort:
        case InsidePart::FlashChannel:
        case InsidePart::NandLogic:
        case InsidePart::Channel:         return {92, 166, 203, 255};
        case InsidePart::SenseAmps:
        case InsidePart::SenseAmp:
        case InsidePart::PageRegister:
        case InsidePart::AccessTransistor: return {80, 159, 166, 255};
        case InsidePart::ErrorCorrection: return {123, 136, 197, 255};
        case InsidePart::SsdCache:        return {178, 164, 206, 255};
        case InsidePart::TunnelOxide:     return {150, 148, 143, 255};
        default:                          return {85, 171, 144, 255}; // Flash and what is stored in it
    }
}

Color quiet(Color c, float by = 0.42f) { return ColorBrightness(c, -by); }

void wires(Vector3 at, Vector3 size, Color color) {
    DrawCubeWires(at, size.x + 0.006f, size.y + 0.006f, size.z + 0.006f, ColorAlpha(color, Opacity::now() * static_cast<float>(color.a) / 255.0f));
}

bool example_bit(int row, int col) { return ((row * 7 + col * 13 + (row * col) % 5) % 3) != 0; }
} // namespace

InsideFrame MotherboardScene::ram_frame(int slot) const { return {{dimm_slot_x(slot) + 0.20f, 1.52f, -1.6f}, true}; }

InsideFrame MotherboardScene::ssd_frame(int drive) const {
    const Vector3 p = ssd_position(drive);
    return {{p.x, 1.62f, p.z}, false}; // Above everything that stands around the drive
}

InsideFrame MotherboardScene::inside_frame() const { return ram_depth(selected_) > 0 ? ram_frame(shown_slot_) : ssd_frame(selected_ssd_index_); }

float MotherboardScene::inside_alpha() const {
    if (const int depth = ram_depth(selected_); depth > 0) return ram_cells_.of(ram_view(shown_slot_, depth));
    const size_t drive = static_cast<size_t>(selected_ssd_index_);
    return ssd_depth(selected_) > 0 && drive < drive_covers_.size() ? drive_covers_[drive].of(ssd_depth(selected_)) : 0.0f;
}

bool MotherboardScene::drive_opens(const SystemSnapshot& snap, int drive) const {
    return drive >= 0 && static_cast<size_t>(drive) < snap.ssd.drives.size() && has_flash_inside(snap.ssd.drives[static_cast<size_t>(drive)].kind) && drive_spot(drive);
}

void MotherboardScene::focus_inside(ComponentId view) {
    lifecycle_.camera_follow = false;
    selected_ = view;
    selected_inside_ = InsidePart::None;
    hovered_inside_ = InsidePart::None;
    desired_target_ = inside_frame().origin;
    desired_distance_ = ram_depth(view) > 0 ? 4.25f : 4.7f; // The whole tray also fits between both panels
    if (ram_depth(view) > 0) { // Same side as the memory map before it
        desired_yaw_ = 1.5708f;
        desired_pitch_ = 0.14f;
    } else {
        desired_yaw_ = 0.0f;
        desired_pitch_ = 1.24f;
    }
}

void MotherboardScene::update_inside(float dt, float flow_dt, const SystemSnapshot& snap) {
    shown_slot_ = active_ram_slot(snap.ram);
    if (ssd_depth(selected_) > 0 && !drive_opens(snap, selected_ssd_index_)) focus_component(ComponentId::Motherboard); // Unplugged meanwhile
    const DramSpec spec = dram_spec(static_cast<size_t>(shown_slot_) < snap.ram.slots.size() ? snap.ram.slots[static_cast<size_t>(shown_slot_)].type : std::string{});
    dram_ = spec;
    selected_bank_ = std::clamp(selected_bank_, 0, spec.banks() - 1);
    switch (selected_) {
        case ComponentId::RamBank:  bank_sim_.update(flow_dt); break;
        case ComponentId::RamCell:  cell_sim_.update(flow_dt); break;
        case ComponentId::SsdBlock: block_sim_.update(flow_dt); break;
        default: break;
    }
    const size_t drive = static_cast<size_t>(selected_ssd_index_);
    auto run = [&](BoardFlow& f, float mb_s) {
        JourneyChannel next;
        next.source = missing_text(snap) ? ValueSource::Missing : ValueSource::Measured;
        next.activity = mb_s < 0.01f ? 0.0f : std::clamp(std::log1p(mb_s) / std::log1p(7000.0f), 0.02f, 1.0f);
        ease_channel(next, f.channel, dt);
        f.channel = next;
        f.phase = std::fmod(f.phase + flow_dt * next.speed * 0.6f, 1.0f);
    };
    run(inside_read_, drive < snap.ssd.drives.size() ? snap.ssd.drives[drive].read_mb_s : 0.0f);
    run(inside_write_, drive < snap.ssd.drives.size() ? snap.ssd.drives[drive].write_mb_s : 0.0f);
}

void MotherboardScene::pick_inside(const Ray& ray) {
    if (inside_alpha() < 0.5f) return;
    const Ray local = inside_frame().in(ray);
    float best = 1e9f;
    for (const InsideBox& b : inside_layout(selected_, dram_, flash_cell_)) {
        const float h = b.size.y + 0.05f;
        const BoundingBox box{{b.center.x - b.size.x * 0.5f, b.center.y, b.center.z - b.size.z * 0.5f},
                              {b.center.x + b.size.x * 0.5f, b.center.y + h, b.center.z + b.size.z * 0.5f}};
        const RayCollision hit = GetRayCollisionBox(local, box);
        if (!hit.hit || hit.distance >= best) continue;
        best = hit.distance;
        hovered_inside_ = b.part;
        hovered_inside_index_ = b.index;
    }
    if (hovered_inside_ == InsidePart::None) return;
    hovered_ = selected_;
    if (!IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) return;
    lifecycle_.camera_follow = false;
    press_inside(hovered_inside_, hovered_inside_index_);
}

void MotherboardScene::press_inside(InsidePart part, int index) {
    switch (part) {
        case InsidePart::Bank:
            selected_bank_ = index;
            focus_inside(ComponentId::RamBank);
            return;
        case InsidePart::Row:
            if (selected_inside_ == InsidePart::Row && bank_sim_.row == index) { // Second click on the same row
                focus_inside(ComponentId::RamCell);
                return;
            }
            bank_sim_.manual = true;
            bank_sim_.request(index, bank_sim_.col);
            break;
        case InsidePart::NandPackage: focus_inside(ComponentId::SsdNand); return;
        case InsidePart::NandBlock:
            selected_nand_block_ = index;
            focus_inside(ComponentId::SsdBlock);
            return;
        case InsidePart::Page: focus_inside(ComponentId::SsdCell); return;
        case InsidePart::Level: flash_cell_.level = std::clamp(index, 0, flash_cell_.levels() - 1); break;
        default:
            if (selected_inside_ == part) {
                selected_inside_ = InsidePart::None;
                return;
            }
            break;
    }
    selected_inside_ = part;
}

void MotherboardScene::draw_inside(ComponentId view, float alpha, float used) const {
    const Opacity seen(alpha);
    const std::vector<InsideBox> boxes = inside_layout(view, dram_, flash_cell_);
    if (view == ComponentId::SsdNand) { // More dies below the one that is shown
        for (int i = 3; i > 0; --i) {
            const float k = static_cast<float>(i);
            draw_block({0.055f * k, -0.04f - 0.09f * k, -0.055f * k}, kTrayWidth, 0.06f, kTrayDepth, ColorBrightness({44, 70, 62, 255}, -0.12f * k));
        }
    }
    draw_block({0.0f, -0.04f, 0.0f}, kTrayWidth, 0.06f, kTrayDepth, kTray);

    auto lit = [&](const InsideBox& b) {
        const bool one_by_one = b.part == InsidePart::Bank || b.part == InsidePart::Row || b.part == InsidePart::NandBlock || b.part == InsidePart::Page || b.part == InsidePart::Level;
        return view == selected_ && ((hovered_inside_ == b.part && (!one_by_one || hovered_inside_index_ == b.index)) || (selected_inside_ == b.part && !one_by_one));
    };
    auto plain = [&](const InsideBox& b, Color color, float height) {
        const Vector3 at{b.center.x, b.center.y + height * 0.5f, b.center.z};
        draw_block(at, b.size.x, height, b.size.z, color);
        wires(at, {b.size.x, height, b.size.z}, lit(b) ? WHITE : kFrameLine);
    };

    const DramBankSim& bank = bank_sim_;
    using Step = DramBankSim::Step;
    const float t = smooth_step(bank.t);
    for (const InsideBox& b : boxes) {
        const float h = b.size.y + (lit(b) ? 0.03f : 0.0f);
        const float left = b.center.x - b.size.x * 0.5f;
        const Color color = part_color(b.part);
        switch (b.part) {
            case InsidePart::Bank: { // Banks take turns; which one works right now cannot be read
                const float beat = std::pow(std::max(0.0f, std::sin(anim_time_ * 1.4f + static_cast<float>(b.index) * 2.4f)), 8.0f);
                plain(b, ColorLerp(quiet(color, 0.50f), quiet(color, 0.05f), beat), h);
                break;
            }
            case InsidePart::Row: {
                const bool open = bank.open_row == b.index || (bank.step == Step::Open && bank.row == b.index);
                const float step = b.size.x / static_cast<float>(DramBankSim::kCols);
                for (int c = 0; c < DramBankSim::kCols; ++c) {
                    const Color bit = example_bit(b.index, c) ? quiet(color, open ? 0.0f : 0.45f) : Color{58, 56, 66, 255};
                    draw_block({left + (static_cast<float>(c) + 0.5f) * step, h * 0.5f, b.center.z}, step - 0.03f, h, b.size.z, open ? ColorBrightness(bit, 0.12f) : bit);
                }
                if (lit(b) || open) wires({b.center.x, h * 0.5f, b.center.z}, {b.size.x, h, b.size.z}, lit(b) ? WHITE : kLitRow);
                break;
            }
            case InsidePart::SenseAmps: {
                plain(b, Color{34, 48, 50, 255}, 0.03f);
                const int row = bank.step == Step::Open ? bank.row : bank.open_row;
                if (row < 0) break;
                // The whole row comes down, and is written back before another one is opened
                const float there = bank.step == Step::Open ? t : bank.step == Step::Close ? 1.0f - t : 1.0f;
                const float from = -1.03f + (static_cast<float>(row) + 0.5f) * (1.50f / static_cast<float>(DramBankSim::kRows));
                const float step = b.size.x / static_cast<float>(DramBankSim::kCols);
                const Opacity faint(std::min(1.0f, there * 4.0f));
                for (int c = 0; c < DramBankSim::kCols; ++c) {
                    const Color bit = example_bit(row, c) ? kLitRow : Color{84, 80, 98, 255};
                    const bool chosen = c == bank.col && bank.step == Step::Read;
                    draw_block({left + (static_cast<float>(c) + 0.5f) * step, 0.09f, Lerp(from, b.center.z, there)}, step - 0.03f, 0.05f, 0.11f, chosen ? WHITE : bit);
                }
                break;
            }
            case InsidePart::ColumnDecoder: {
                plain(b, quiet(color), h);
                if (bank.step != Step::Read) break;
                const float x = left + (static_cast<float>(bank.col) + 0.5f) * b.size.x / static_cast<float>(DramBankSim::kCols);
                draw_block({x, h + 0.05f, Lerp(0.65f, b.center.z, t)}, 0.12f, 0.07f, 0.12f, WHITE);
                break;
            }
            case InsidePart::RowDecoder: {
                plain(b, quiet(color), h);
                const float z = -1.03f + (static_cast<float>(bank.row) + 0.5f) * (1.50f / static_cast<float>(DramBankSim::kRows));
                draw_block({b.center.x + 0.06f, h + 0.01f, z}, 0.10f, 0.03f, 0.09f, bank.step == Step::Open ? WHITE : color);
                break;
            }
            case InsidePart::WordLine:
            case InsidePart::BitLine:
            case InsidePart::AccessTransistor:
            case InsidePart::SenseAmp:
                plain(b, ColorLerp(quiet(color, 0.45f), ColorBrightness(color, 0.2f), cell_sim_.flash), h);
                break;
            case InsidePart::Capacitor: {
                plain(b, Color{42, 40, 50, 255}, h);
                const float len = (b.size.z - 0.10f) * cell_sim_.charge;
                if (len > 0.004f) draw_block({b.center.x, h + 0.012f, b.center.z + (b.size.z - 0.10f) * 0.5f - len * 0.5f}, b.size.x - 0.10f, 0.03f, len, cell_sim_.reads_as() ? kLitRow : kStale);
                // Below this line the charge no longer counts as a one
                draw_block({b.center.x, h + 0.035f, b.center.z}, b.size.x, 0.014f, 0.016f, Color{238, 236, 229, 255});
                break;
            }
            case InsidePart::SsdCache: // Whether the drive has a chip for it is unknown: outline only
                draw_block({b.center.x, 0.02f, b.center.z}, b.size.x, 0.03f, b.size.z, Color{46, 44, 52, 255});
                wires({b.center.x, h * 0.5f, b.center.z}, {b.size.x, h, b.size.z}, lit(b) ? WHITE : kUnmeasuredColor);
                break;
            case InsidePart::NandPackage: {
                plain(b, Color{46, 46, 45, 255}, h);
                const float len = (b.size.x - 0.10f) * std::clamp(used, 0.0f, 1.0f); // Every package shows the fill level of the whole drive
                if (len > 0.004f) draw_block({left + 0.05f + len * 0.5f, h + 0.01f, b.center.z + 0.10f}, len, 0.03f, 0.10f, color);
                break;
            }
            case InsidePart::NandBlock:
                plain(b, b.index == selected_nand_block_ ? color : quiet(color, 0.50f), h);
                break;
            case InsidePart::Page: {
                const NandBlockSim::Page kind = block_sim_.pages[static_cast<size_t>(b.index)];
                const bool newest = b.index == block_sim_.last;
                const Color state = kind == NandBlockSim::Page::Live ? ColorBrightness(color, newest ? 0.25f : -0.15f) : kind == NandBlockSim::Page::Stale ? quiet(kStale, 0.25f) : Color{52, 52, 50, 255};
                plain(b, ColorLerp(state, Color{232, 226, 200, 255}, block_sim_.flash * 0.8f), kind == NandBlockSim::Page::Empty ? 0.03f : h + (newest ? 0.03f : 0.0f));
                break;
            }
            case InsidePart::ChargeTrap: {
                plain(b, Color{40, 52, 48, 255}, 0.06f);
                constexpr int cols = 10, rows = 3;
                const int count = static_cast<int>(std::lround(static_cast<float>(cols * rows * flash_cell_.level) / static_cast<float>(flash_cell_.levels() - 1)));
                for (int i = 0; i < count; ++i) { // Spread over the whole layer, whatever their number is
                    const int place = (i * 7) % (cols * rows);
                    now().ball({left + (static_cast<float>(place % cols) + 0.5f) * b.size.x / cols, 0.09f + 0.008f * std::sin(anim_time_ * 2.0f + static_cast<float>(i)),
                                b.center.z + (static_cast<float>(place / cols) - 1.0f) * 0.15f}, 0.040f, kLitFlash, finish::data);
                }
                break;
            }
            case InsidePart::Level: plain(b, b.index == flash_cell_.level ? kLitFlash : quiet(color, 0.60f), b.index == flash_cell_.level ? h + 0.04f : h); break;
            default: plain(b, quiet(color), h); break;
        }
    }
    if (view == ComponentId::RamCell) { // Wires between the parts
        const Color wire = ColorLerp(Color{96, 94, 104, 255}, kLitRow, cell_sim_.flash);
        draw_block({-0.28f, 0.03f, -0.575f}, 0.07f, 0.05f, 0.31f, wire);
        draw_block({-0.71f, 0.03f, -0.20f}, 0.34f, 0.05f, 0.07f, wire);
        draw_block({0.225f, 0.03f, -0.20f}, 0.49f, 0.05f, 0.07f, wire);
        draw_block({-0.95f, 0.03f, 0.64f}, 0.10f, 0.05f, 0.09f, wire);
    }
}

// Measured traffic of the drive. Which channel carries it is not known, so all of them show the same.
void MotherboardScene::draw_inside_flows() const {
    const float a = inside_alpha();
    if (selected_ != ComponentId::SsdController || a < 0.5f) return;
    const InsideFrame frame = ssd_frame(selected_ssd_index_);
    auto at = [&](float x, float z) { return frame.out({x, 0.24f, z}); };
    for (int i = 0; i < kFlashChannels; ++i) {
        const float x = -1.11f + 0.74f * static_cast<float>(i);
        const std::vector<Vector3> up{at(x + 0.10f, 0.72f), at(x + 0.10f, 0.10f), at(-0.62f, 0.10f), at(-1.10f, 0.02f)};
        const std::vector<Vector3> down{at(-1.10f, -0.30f), at(-0.62f, -0.10f), at(x - 0.10f, -0.10f), at(x - 0.10f, 0.72f)};
        draw_flow_path(up, inside_read_.phase, inside_read_.channel, ColorAlpha(Color{88, 190, 174, 255}, a), 0.026f);
        draw_flow_path(down, inside_write_.phase, inside_write_.channel, ColorAlpha(Color{216, 164, 110, 255}, a), 0.026f);
    }
}

const char* MotherboardScene::inside_note() const {
    switch (selected_) {
        case ComponentId::RamChip:
            return dram_.known() ? "Bank düzeni bellek standardından gelir. Hangi bankın çalıştığı okunamaz, hareket sembolik"
                                 : "Genel gösterim: Bellek türü okunamadı, bank sayısı sembolik";
        case ComponentId::RamBank:       return "Sembolik: Satır sayısı, bitler ve istekler örnektir, RAM'in içi okunmaz";
        case ComponentId::RamCell:       return "Sembolik: Örnek bir hücre, süreler gözle görülsün diye çok yavaşlatıldı";
        case ComponentId::SsdController: return "Akış hızı bu diskin ölçülen okuma ve yazmasından gelir. Parçalar ve kanal sayısı sembolik";
        case ComponentId::SsdNand:       return "Sembolik: Üst üste die, düzlem ve blok sayısı modele göre değişir, okunamaz";
        case ComponentId::SsdBlock:      return "Sembolik: Örnek bir blok, diskine hiçbir şey yazılmaz";
        case ComponentId::SsdCell:       return "Sembolik: Örnek bir hücre. Diskin hücre başına kaç bit tuttuğu okunamaz";
        default:                         return nullptr;
    }
}

void MotherboardScene::draw_inside_labels(const PillFn& pill) const {
    if (inside_alpha() < 0.72f) return;
    const InsideFrame frame = inside_frame();
    auto put = [&](Vector3 at, const char* text, InsidePart part, bool hi) { pill(frame.out(at), text, part_color(part), hi); };
    char text[64];
    for (const InsideBox& b : inside_layout(selected_, dram_, flash_cell_)) {
        const Vector3 top{b.center.x, b.size.y + 0.08f, b.center.z};
        const bool hi = hovered_inside_ == b.part && hovered_inside_index_ == b.index;
        switch (b.part) {
            case InsidePart::Bank:
                if (dram_.groups > 1 && b.index % dram_.banks_per_group == 0) {
                    std::snprintf(text, sizeof(text), "Grup %d", b.index / dram_.banks_per_group + 1);
                    put({b.center.x + b.size.x * 0.5f, top.y, b.center.z + b.size.z * 0.5f}, text, b.part, hovered_inside_ == b.part && hovered_inside_index_ / dram_.banks_per_group == b.index / dram_.banks_per_group);
                } else if (dram_.groups == 1) {
                    std::snprintf(text, sizeof(text), "Bank %d", b.index);
                    put(top, text, b.part, hi);
                }
                break;
            case InsidePart::CommandLogic: put(top, "Komut mantığı", b.part, hi); break;
            case InsidePart::DataPins:     put(top, "Veri çıkışı", b.part, hi); break;
            case InsidePart::Row:
                if (b.index != bank_sim_.row) break;
                std::snprintf(text, sizeof(text), "%s %d", bank_sim_.open_row == b.index ? "Açık satır" : "İstenen satır", b.index);
                put({1.02f, top.y, b.center.z}, text, b.part, hi);
                break;
            case InsidePart::RowDecoder:   put({b.center.x + 0.12f, top.y, b.center.z - 0.86f}, inside_name(b.part), b.part, hi); break;
            case InsidePart::SenseAmps:
            case InsidePart::ColumnDecoder: put({-0.70f, top.y, b.center.z}, inside_name(b.part), b.part, hi); break;
            case InsidePart::FlashChannel:
            case InsidePart::NandPackage:
                std::snprintf(text, sizeof(text), "%s %d", b.part == InsidePart::NandPackage ? "NAND" : "Kanal", b.index + 1);
                put(top, text, b.part, hi);
                break;
            case InsidePart::HostPort:        put(top, "Bağlantı", b.part, hi); break;
            case InsidePart::SsdCpu:          put(top, "İşlemci", b.part, hi); break;
            case InsidePart::MapTable:        put(top, "Adres tablosu", b.part, hi); break;
            case InsidePart::SsdCache:        put({top.x, top.y, top.z + 0.14f}, "Önbellek ?", b.part, hi); break;
            case InsidePart::NandBlock:
                if (b.index % kNandBlocksPerPlane == 0) {
                    std::snprintf(text, sizeof(text), "Düzlem %d", b.index / kNandBlocksPerPlane + 1);
                    put({top.x, top.y, top.z - 0.06f}, text, b.part, false);
                }
                if (hi) put(top, "Blok", b.part, true);
                break;
            case InsidePart::PageRegister:
                if (b.index == 0) put(top, inside_name(b.part), b.part, hi);
                break;
            case InsidePart::Page:
                if (block_sim_.flash > 0.0f ? b.index == 11 : b.index == block_sim_.last) put(top, block_sim_.flash > 0.0f ? "Bütün blok silindi" : "Son yazılan", b.part, false);
                break;
            case InsidePart::Level: put(top, flash_cell_.value(b.index).c_str(), b.part, hi || b.index == flash_cell_.level); break;
            case InsidePart::Capacitor:
                std::snprintf(text, sizeof(text), "Kondansatör: %d", cell_sim_.reads_as() ? 1 : 0);
                put({top.x, top.y, top.z - 0.45f}, text, b.part, hi);
                break;
            default: put(top, inside_name(b.part), b.part, hi); break;
        }
    }
}

} // namespace mb
