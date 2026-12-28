#include "scene/inside_layout.hpp"

#include <algorithm>

namespace mb {

namespace {

void ram_chip(std::vector<InsideBox>& out, const DramSpec& spec) {
    // Banks on both sides of a strip with the logic, as on real chips
    const int half_groups = std::max(1, spec.groups / 2);
    const bool grouped = spec.groups > 1;
    const int cols = grouped ? half_groups * 2 : spec.banks() / 2; // Columns of banks in one half
    const int rows = grouped ? std::max(1, spec.banks_per_group / 2) : 1;
    const float gap = grouped ? 0.07f : 0.0f;
    const float w = (2.92f - gap * static_cast<float>(half_groups - 1)) / static_cast<float>(cols), d = 0.86f / static_cast<float>(rows);
    for (int b = 0; b < spec.banks(); ++b) {
        const int group = grouped ? b / spec.banks_per_group : b / cols;
        const int in = grouped ? b % spec.banks_per_group : b % cols;
        const int side = grouped ? group / half_groups : group;
        const int col = grouped ? (group % half_groups) * 2 + in % 2 : in;
        const int row = grouped ? in / 2 : 0;
        const float x = -1.46f + (static_cast<float>(col) + 0.5f) * w + (grouped ? gap * static_cast<float>(group % half_groups) : 0.0f);
        const float z = (side == 0 ? -1.03f : 0.17f) + (static_cast<float>(row) + 0.5f) * d;
        out.push_back({InsidePart::Bank, b, {x, 0.0f, z}, {w - 0.035f, 0.09f, d - 0.035f}});
    }
    out.push_back({InsidePart::CommandLogic, 0, {-0.76f, 0.0f, 0.0f}, {1.40f, 0.11f, 0.24f}});
    out.push_back({InsidePart::DataPins, 0, {0.76f, 0.0f, 0.0f}, {1.40f, 0.11f, 0.24f}});
}

void ram_bank(std::vector<InsideBox>& out) {
    constexpr float d = 1.50f / static_cast<float>(DramBankSim::kRows);
    out.push_back({InsidePart::RowDecoder, 0, {-1.34f, 0.0f, -0.28f}, {0.22f, 0.12f, 1.48f}});
    for (int r = 0; r < DramBankSim::kRows; ++r) {
        out.push_back({InsidePart::Row, r, {0.14f, 0.0f, -1.03f + (static_cast<float>(r) + 0.5f) * d}, {2.60f, 0.05f, d - 0.02f}});
    }
    out.push_back({InsidePart::SenseAmps, 0, {0.14f, 0.0f, 0.65f}, {2.60f, 0.08f, 0.20f}});
    out.push_back({InsidePart::ColumnDecoder, 0, {0.14f, 0.0f, 0.93f}, {2.60f, 0.10f, 0.18f}});
}

void ram_cell(std::vector<InsideBox>& out) {
    out.push_back({InsidePart::WordLine, 0, {0.0f, 0.0f, -0.80f}, {2.80f, 0.08f, 0.14f}});
    out.push_back({InsidePart::BitLine, 0, {-0.95f, 0.0f, -0.05f}, {0.14f, 0.06f, 1.30f}});
    out.push_back({InsidePart::AccessTransistor, 0, {-0.28f, 0.0f, -0.20f}, {0.52f, 0.14f, 0.44f}});
    out.push_back({InsidePart::Capacitor, 0, {0.86f, 0.0f, 0.16f}, {0.78f, 0.20f, 1.16f}});
    out.push_back({InsidePart::SenseAmp, 0, {-0.95f, 0.0f, 0.84f}, {0.70f, 0.14f, 0.32f}});
}

void ssd_controller(std::vector<InsideBox>& out) {
    out.push_back({InsidePart::HostPort, 0, {-1.20f, 0.0f, -0.16f}, {0.46f, 0.14f, 0.50f}});
    out.push_back({InsidePart::SsdCpu, 0, {-0.40f, 0.0f, -0.78f}, {0.72f, 0.16f, 0.42f}});
    out.push_back({InsidePart::MapTable, 0, {0.44f, 0.0f, -0.78f}, {0.80f, 0.12f, 0.42f}});
    out.push_back({InsidePart::SsdCache, 0, {1.18f, 0.0f, -0.78f}, {0.54f, 0.12f, 0.42f}});
    out.push_back({InsidePart::ErrorCorrection, 0, {0.36f, 0.0f, -0.16f}, {2.10f, 0.13f, 0.40f}});
    for (int i = 0; i < kFlashChannels; ++i) {
        const float x = -1.11f + 0.74f * static_cast<float>(i);
        out.push_back({InsidePart::FlashChannel, i, {x, 0.0f, 0.34f}, {0.50f, 0.10f, 0.20f}});
        out.push_back({InsidePart::NandPackage, i, {x, 0.0f, 0.85f}, {0.64f, 0.16f, 0.40f}});
    }
}

void ssd_nand(std::vector<InsideBox>& out) {
    constexpr float d = 1.56f / static_cast<float>(kNandBlocksPerPlane);
    for (int p = 0; p < kNandPlanes; ++p) {
        const float x = -1.11f + 0.74f * static_cast<float>(p);
        for (int b = 0; b < kNandBlocksPerPlane; ++b) {
            out.push_back({InsidePart::NandBlock, p * kNandBlocksPerPlane + b, {x, 0.0f, -1.00f + (static_cast<float>(b) + 0.5f) * d}, {0.66f, 0.08f, d - 0.03f}});
        }
        out.push_back({InsidePart::PageRegister, p, {x, 0.0f, 0.70f}, {0.66f, 0.07f, 0.16f}});
    }
    out.push_back({InsidePart::NandLogic, 0, {0.0f, 0.0f, 0.95f}, {2.88f, 0.10f, 0.18f}});
}

void ssd_block(std::vector<InsideBox>& out) {
    constexpr int rows = NandBlockSim::kPages / kPageCols;
    for (int i = 0; i < NandBlockSim::kPages; ++i) {
        const float x = -1.46f + (static_cast<float>(i % kPageCols) + 0.5f) * 0.365f;
        const float z = -0.98f + (static_cast<float>(i / kPageCols) + 0.5f) * (1.96f / static_cast<float>(rows));
        out.push_back({InsidePart::Page, i, {x, 0.0f, z}, {0.32f, 0.06f, 0.42f}});
    }
}

void ssd_cell(std::vector<InsideBox>& out, const NandCellSim& cell) {
    out.push_back({InsidePart::ControlGate, 0, {-0.62f, 0.0f, -0.74f}, {1.56f, 0.16f, 0.36f}});
    out.push_back({InsidePart::ChargeTrap, 0, {-0.62f, 0.0f, -0.18f}, {1.56f, 0.10f, 0.50f}});
    out.push_back({InsidePart::TunnelOxide, 0, {-0.62f, 0.0f, 0.20f}, {1.56f, 0.12f, 0.12f}});
    out.push_back({InsidePart::Channel, 0, {-0.62f, 0.0f, 0.60f}, {1.70f, 0.08f, 0.40f}});
    const int n = cell.levels();
    const float d = 1.96f / static_cast<float>(n);
    for (int i = 0; i < n; ++i) { // Least charge at the bottom
        out.push_back({InsidePart::Level, i, {0.98f, 0.0f, 0.98f - (static_cast<float>(i) + 0.5f) * d}, {0.86f, 0.06f, d - 0.02f}});
    }
}

} // namespace

std::vector<InsideBox> inside_layout(ComponentId view, const DramSpec& dram, const NandCellSim& cell) {
    std::vector<InsideBox> out;
    switch (view) {
        case ComponentId::RamChip:       ram_chip(out, dram); break;
        case ComponentId::RamBank:       ram_bank(out); break;
        case ComponentId::RamCell:       ram_cell(out); break;
        case ComponentId::SsdController: ssd_controller(out); break;
        case ComponentId::SsdNand:       ssd_nand(out); break;
        case ComponentId::SsdBlock:      ssd_block(out); break;
        case ComponentId::SsdCell:       ssd_cell(out, cell); break;
        default: break;
    }
    return out;
}

} // namespace mb
