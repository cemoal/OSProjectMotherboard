#include "scene/gpu_layout.hpp"

#include <algorithm>
#include <cmath>

namespace mb {

namespace {

constexpr float kDieW = 3.06f;

void build_die(const GpuSpec& s, GpuLayout& out) {
    auto& b = out.die;
    b.push_back({GpuBlock::PcieHost, 0, {0.0f, 0.0f, -1.42f}, {kDieW, 0.09f, 0.16f}});
    if (s.has_amp) {
        b.push_back({GpuBlock::Amp, 0, {-0.77f, 0.0f, -1.19f}, {1.50f, 0.10f, 0.20f}});
        b.push_back({GpuBlock::GigaThread, 0, {0.77f, 0.0f, -1.19f}, {1.50f, 0.10f, 0.20f}});
    } else {
        b.push_back({GpuBlock::GigaThread, 0, {0.0f, 0.0f, -1.19f}, {kDieW, 0.10f, 0.20f}});
    }

    // Two rows of equal cells around the shared cache; the last cell holds the video and copy units
    const int cells = s.clusters + 1;
    const int upper = (cells + 1) / 2, lower = cells - upper;
    auto cell = [&](int i) {
        const bool up = i < upper;
        const int n = up ? upper : lower, col = up ? i : i - upper;
        const float pitch = kDieW / static_cast<float>(n);
        return GpuCell{{-kDieW * 0.5f + (static_cast<float>(col) + 0.5f) * pitch, 0.0f, up ? -0.60f : 0.80f},
                       pitch, up ? -1.0f : 1.0f};
    };
    out.lower_gap = upper == 3 && lower == 3;

    const int drawn = s.units_drawn();
    int unit = 0;
    for (int g = 0; g < s.clusters; ++g) {
        const GpuCell c = cell(g);
        out.clusters.push_back(c);
        const float bar = c.width - 0.12f;
        b.push_back({GpuBlock::Raster, g, {c.center.x, 0.0f, c.center.z + c.outer * 0.36f}, {bar, 0.08f, 0.08f}});
        b.push_back({GpuBlock::Rop, g, {c.center.x, 0.0f, c.center.z - c.outer * 0.36f}, {bar, 0.08f, 0.08f}});

        const int count = drawn / s.clusters + (g < drawn % s.clusters ? 1 : 0);
        const int most = s.units_per_cluster();
        const int rows = most <= 1 ? 1 : most <= 18 ? 2 : most <= 36 ? 3 : 4;
        const int cols = std::max(1, (most + rows - 1) / rows);
        const float px = std::min(0.30f, bar / static_cast<float>(cols));
        const float pz = 0.58f / static_cast<float>(rows);
        for (int k = 0; k < count; ++k) {
            // Column by column, so neighbours in a column belong together (TPC, WGP)
            const int col = k / rows, row = k % rows;
            GpuBox u{GpuBlock::Sm, unit, {}, {px * 0.83f, 0.05f, pz * 0.90f}};
            u.center = {c.center.x + (static_cast<float>(col) - static_cast<float>(cols - 1) * 0.5f) * px, 0.0f,
                        c.center.z + (static_cast<float>(row) - static_cast<float>(rows - 1) * 0.5f) * pz};
            u.off = unit >= s.units;
            b.push_back(u);
            ++unit;
        }
    }

    if (s.l3_mb > 0) {
        out.l2_z = 0.00f;
        b.push_back({GpuBlock::L2, 0, {0.0f, 0.0f, 0.00f}, {kDieW, 0.11f, 0.13f}});
        b.push_back({GpuBlock::L3, 0, {0.0f, 0.0f, 0.18f}, {kDieW, 0.13f, 0.18f}});
    } else {
        b.push_back({GpuBlock::L2, 0, {0.0f, 0.0f, 0.10f}, {kDieW, 0.12f, 0.34f}});
    }

    out.media = cell(cells - 1);
    const float mx = out.media.center.x, mz = out.media.center.z, half = out.media.width * 0.235f, w = out.media.width * 0.43f;
    const float video_z = s.has_jpeg_ofa ? mz - 0.29f : mz - 0.145f, video_d = s.has_jpeg_ofa ? 0.25f : 0.54f;
    b.push_back({GpuBlock::Nvdec, 0, {mx - half, 0.0f, video_z}, {w, 0.09f, video_d}});
    b.push_back({GpuBlock::Nvenc, 0, {mx + half, 0.0f, video_z}, {w, 0.09f, video_d}});
    if (s.has_jpeg_ofa) {
        b.push_back({GpuBlock::Jpeg, 0, {mx - half, 0.0f, mz}, {w, 0.09f, 0.25f}});
        b.push_back({GpuBlock::Ofa, 0, {mx + half, 0.0f, mz}, {w, 0.09f, 0.25f}});
    }
    b.push_back({GpuBlock::Copy, 0, {mx, 0.0f, mz + 0.29f}, {out.media.width * 0.90f, 0.09f, 0.25f}});

    // Memory on both sides: half of the channels left, half right
    const int channels = s.mem_channels();
    const int left = (channels + 1) / 2;
    for (int m = 0; m < channels; ++m) {
        const bool l = m < left;
        const int n = l ? left : channels - left, row = l ? m : m - left;
        const float side = l ? -1.0f : 1.0f, pitch = 2.61f / static_cast<float>(n);
        const float z = -1.395f + pitch * (static_cast<float>(row) + 0.5f);
        out.channels.emplace_back(side, z);
        b.push_back({GpuBlock::MemController, m, {side * 1.67f, 0.0f, z}, {0.16f, 0.10f, pitch * 0.87f}});
        if (!s.integrated()) b.push_back({GpuBlock::Vram, m, {side * 2.08f, 0.0f, z}, {0.48f, 0.12f, pitch * 0.805f}});
    }
}

void build_nvidia_sm(const GpuSpec& s, GpuLayout& out) {
    auto& b = out.unit;
    auto partition = [](int p) { return Vector2{p % 2 == 0 ? -0.62f : 0.62f, p < 2 ? -0.86f : 0.08f}; };
    const float lane_w = s.has_ai ? 0.72f : 1.10f, lane_x = s.has_ai ? -0.19f : 0.0f;
    const int per_partition = s.lanes / 4;
    for (int p = 0; p < 4; ++p) {
        const Vector2 c = partition(p);
        out.unit_plates.push_back({GpuBlock::None, p, {c.x, 0.0f, c.y - 0.01f}, {1.18f, 0.02f, 0.90f}});
        b.push_back({GpuBlock::Scheduler, p, {c.x, 0.0f, c.y - 0.36f}, {1.10f, 0.10f, 0.11f}});
        b.push_back({GpuBlock::RegisterFile, p, {c.x, 0.0f, c.y - 0.215f}, {1.10f, 0.12f, 0.14f}});
        b.push_back({GpuBlock::Cuda, p, {c.x + lane_x, 0.0f, c.y + 0.07f}, {lane_w, 0.10f, 0.38f}, false, per_partition == 16 ? 4 : 8, 4});
        if (s.has_ai) b.push_back({GpuBlock::Tensor, p, {c.x + 0.375f, 0.0f, c.y + 0.07f}, {0.35f, 0.14f, 0.38f}});
        b.push_back({GpuBlock::LoadStore, p, {c.x - 0.19f, 0.0f, c.y + 0.34f}, {0.72f, 0.08f, 0.11f}, false, 4, 1});
        b.push_back({GpuBlock::Sfu, p, {c.x + 0.375f, 0.0f, c.y + 0.34f}, {0.35f, 0.08f, 0.11f}});
        out.issue_paths.push_back({{c.x - 0.19f, c.y - 0.36f}, {c.x - 0.19f, c.y + 0.07f}});
        out.data_paths.push_back({{c.x - 0.19f, c.y + 0.07f}, {c.x - 0.40f, c.y + 0.34f}});
        out.data_paths.push_back({{c.x - 0.40f, c.y + 0.34f}, {c.x - 0.40f, 0.63f}});
    }
    b.push_back({GpuBlock::L1, 0, {0.0f, 0.0f, 0.63f}, {2.36f, 0.12f, 0.15f}});
    for (int t = 0; t < 4; ++t) {
        b.push_back({GpuBlock::Texture, t, {-0.90f + 0.60f * static_cast<float>(t), 0.0f, 0.82f}, {0.56f, 0.10f, 0.14f}});
    }
    if (s.has_rt) b.push_back({GpuBlock::RtCore, 0, {0.0f, 0.0f, 1.08f}, {2.36f, 0.12f, 0.28f}});

    // Four equal partitions: each name appears once
    const Vector2 p0 = partition(0), p1 = partition(1), p3 = partition(3);
    auto& l = out.unit_labels;
    l.push_back({GpuBlock::Scheduler, p0.x, p0.y - 0.36f, "Warp zamanlayıcı"});
    l.push_back({GpuBlock::RegisterFile, p1.x, p1.y - 0.215f, s.sm_sizes_known ? "Yazmaçlar 64 KB" : "Yazmaçlar"});
    l.push_back({GpuBlock::Cuda, p0.x + lane_x, p0.y + 0.07f, per_partition > 0 ? std::to_string(per_partition) + " CUDA" : "CUDA"});
    if (s.has_ai) l.push_back({GpuBlock::Tensor, p1.x + 0.375f, p1.y + 0.07f, "Tensor"});
    l.push_back({GpuBlock::LoadStore, p3.x - 0.19f, p3.y + 0.34f, "Load / Store"});
    l.push_back({GpuBlock::Sfu, p3.x + 0.375f, p3.y + 0.34f, "SFU"});
    l.push_back({GpuBlock::L1, 0.0f, 0.63f, s.sm_sizes_known ? "L1 128 KB" : "L1"});
    l.push_back({GpuBlock::Texture, -0.90f, 0.82f, "Doku"});
    if (s.has_rt) l.push_back({GpuBlock::RtCore, 0.0f, 1.08f, "RT çekirdeği"});
}

void build_amd_cu(const GpuSpec& s, GpuLayout& out) {
    auto& b = out.unit;
    auto& l = out.unit_labels;
    const float lane_w = s.has_ai ? 0.72f : 1.10f, lane_x = s.has_ai ? -0.19f : 0.0f;
    for (int p = 0; p < 2; ++p) {
        const float x = p == 0 ? -0.62f : 0.62f;
        out.unit_plates.push_back({GpuBlock::None, p, {x, 0.0f, -0.63f}, {1.18f, 0.02f, 1.36f}});
        b.push_back({GpuBlock::Scheduler, p, {x, 0.0f, -1.22f}, {1.10f, 0.10f, 0.12f}});
        b.push_back({GpuBlock::RegisterFile, p, {x, 0.0f, -1.04f}, {1.10f, 0.12f, 0.18f}});
        b.push_back({GpuBlock::Cuda, p, {x + lane_x, 0.0f, -0.46f}, {lane_w, 0.10f, 0.90f}, false, 4, 8});
        if (s.has_ai) b.push_back({GpuBlock::Tensor, p, {x + 0.375f, 0.0f, -0.46f}, {0.35f, 0.14f, 0.90f}});
        out.issue_paths.push_back({{x + lane_x, -1.22f}, {x + lane_x, -0.46f}});
        out.data_paths.push_back({{x + lane_x, -0.46f}, {x + lane_x, 0.42f}});
    }
    b.push_back({GpuBlock::Sfu, 0, {0.0f, 0.0f, 0.17f}, {2.36f, 0.09f, 0.14f}});
    b.push_back({GpuBlock::L1, 0, {0.0f, 0.0f, 0.42f}, {2.36f, 0.12f, 0.24f}});
    for (int t = 0; t < 4; ++t) {
        b.push_back({GpuBlock::Texture, t, {-0.90f + 0.60f * static_cast<float>(t), 0.0f, 0.70f}, {0.56f, 0.10f, 0.18f}});
    }
    if (s.has_rt) b.push_back({GpuBlock::RtCore, 0, {0.0f, 0.0f, 1.02f}, {2.36f, 0.12f, 0.32f}});

    l.push_back({GpuBlock::Scheduler, -0.62f, -1.22f, "Wavefront zamanlayıcı"});
    l.push_back({GpuBlock::RegisterFile, 0.62f, -1.04f, "Vektör yazmaçları"});
    l.push_back({GpuBlock::Cuda, -0.62f + lane_x, -0.46f, "SIMD32"});
    if (s.has_ai) l.push_back({GpuBlock::Tensor, 0.62f + 0.375f, -0.46f, "AI hızlandırıcı"});
    l.push_back({GpuBlock::Sfu, 0.0f, 0.17f, "Skaler birim"});
    l.push_back({GpuBlock::L1, 0.0f, 0.42f, "L0 ve LDS"});
    l.push_back({GpuBlock::Texture, -0.90f, 0.70f, "Doku"});
    if (s.has_rt) l.push_back({GpuBlock::RtCore, 0.0f, 1.02f, "Ray Accelerator"});
}

void build_intel_xe(const GpuSpec& s, GpuLayout& out) {
    auto& b = out.unit;
    auto& l = out.unit_labels;
    const int engines = std::max(4, s.xmx), rows = engines / 4;
    const float depth = 1.50f / static_cast<float>(rows);
    out.unit_plates.push_back({GpuBlock::None, 0, {0.0f, 0.0f, -0.55f}, {2.42f, 0.02f, 1.56f}});
    for (int e = 0; e < engines; ++e) {
        const float x = -0.90f + 0.60f * static_cast<float>(e % 4);
        const float z = -1.30f + (static_cast<float>(e / 4) + 0.5f) * depth;
        if (!s.has_ai) {
            b.push_back({GpuBlock::Cuda, e, {x, 0.0f, z}, {0.52f, 0.10f, depth * 0.84f}});
            if (e >= engines - 4) out.data_paths.push_back({{x, z}, {x, 0.56f}});
            continue;
        }
        b.push_back({GpuBlock::Cuda, e, {x - 0.13f, 0.0f, z}, {0.26f, 0.10f, depth * 0.84f}});
        b.push_back({GpuBlock::Tensor, e, {x + 0.14f, 0.0f, z}, {0.24f, 0.14f, depth * 0.84f}});
        if (e >= engines - 4) out.data_paths.push_back({{x - 0.13f, z}, {x - 0.13f, 0.56f}});
    }
    b.push_back({GpuBlock::LoadStore, 0, {0.0f, 0.0f, 0.34f}, {2.36f, 0.08f, 0.12f}, false, 8, 1});
    b.push_back({GpuBlock::L1, 0, {0.0f, 0.0f, 0.56f}, {2.36f, 0.12f, 0.22f}});
    b.push_back({GpuBlock::Texture, 0, {0.0f, 0.0f, 0.79f}, {2.36f, 0.10f, 0.16f}});
    if (s.has_rt) b.push_back({GpuBlock::RtCore, 0, {0.0f, 0.0f, 1.06f}, {2.36f, 0.12f, 0.28f}});

    const float first = -1.30f + 0.5f * depth;
    l.push_back({GpuBlock::Cuda, s.has_ai ? -1.03f : -0.90f, first, "XVE"});
    if (s.has_ai) l.push_back({GpuBlock::Tensor, 0.44f, first, "XMX"});
    l.push_back({GpuBlock::LoadStore, 0.0f, 0.34f, "Load / Store"});
    l.push_back({GpuBlock::L1, 0.0f, 0.56f, "L1 / SLM"});
    l.push_back({GpuBlock::Texture, 0.0f, 0.79f, "Sampler"});
    if (s.has_rt) l.push_back({GpuBlock::RtCore, 0.0f, 1.06f, "Işın izleme"});
}

// One execution unit, and below it what it shares with the others of its subslice
void build_intel_eu(GpuLayout& out) {
    auto& b = out.unit;
    out.unit_plates.push_back({GpuBlock::None, 0, {0.0f, 0.0f, -0.55f}, {2.42f, 0.02f, 1.46f}});
    out.unit_plates.push_back({GpuBlock::None, 1, {0.0f, 0.0f, 0.76f}, {2.42f, 0.02f, 0.86f}});
    b.push_back({GpuBlock::Scheduler, 0, {0.0f, 0.0f, -1.16f}, {2.36f, 0.10f, 0.14f}});
    b.push_back({GpuBlock::RegisterFile, 0, {0.0f, 0.0f, -0.92f}, {2.36f, 0.12f, 0.22f}});
    b.push_back({GpuBlock::Cuda, 0, {0.0f, 0.0f, -0.30f}, {2.36f, 0.10f, 0.84f}, false, 8, 1});
    b.push_back({GpuBlock::L1, 0, {0.0f, 0.0f, 0.56f}, {2.30f, 0.12f, 0.30f}});
    b.push_back({GpuBlock::Texture, 0, {0.0f, 0.0f, 0.96f}, {2.30f, 0.10f, 0.30f}});
    for (float x : {-0.74f, 0.74f}) {
        out.issue_paths.push_back({{x, -1.16f}, {x, -0.30f}});
        out.data_paths.push_back({{x, -0.30f}, {x, 0.56f}});
    }
    out.unit_labels = {{GpuBlock::Scheduler, 0.0f, -1.16f, "İş parçacığı seçici"}, {GpuBlock::RegisterFile, 0.0f, -0.92f, "Yazmaçlar"},
                       {GpuBlock::Cuda, 0.0f, -0.30f, "8 gölgeleme birimi"}, {GpuBlock::L1, 0.0f, 0.56f, "Yerel bellek (subslice ortak)"},
                       {GpuBlock::Texture, 0.0f, 0.96f, "Sampler (subslice ortak)"}};
}

// Parts every modern GPU has. Counts and sizes are not known, so none are written on them.
void build_generic_unit(GpuLayout& out) {
    auto& b = out.unit;
    out.unit_plates.push_back({GpuBlock::None, 0, {0.0f, 0.0f, -0.43f}, {2.42f, 0.02f, 1.70f}});
    b.push_back({GpuBlock::Scheduler, 0, {0.0f, 0.0f, -1.18f}, {2.36f, 0.10f, 0.14f}});
    b.push_back({GpuBlock::RegisterFile, 0, {0.0f, 0.0f, -0.96f}, {2.36f, 0.12f, 0.20f}});
    b.push_back({GpuBlock::Cuda, 0, {0.0f, 0.0f, -0.24f}, {2.36f, 0.10f, 1.12f}, false, 8, 4});
    b.push_back({GpuBlock::L1, 0, {0.0f, 0.0f, 0.58f}, {2.36f, 0.12f, 0.26f}});
    b.push_back({GpuBlock::Texture, 0, {0.0f, 0.0f, 0.92f}, {2.36f, 0.10f, 0.26f}});
    for (float x : {-0.70f, 0.70f}) {
        out.issue_paths.push_back({{x, -1.18f}, {x, -0.24f}});
        out.data_paths.push_back({{x, -0.24f}, {x, 0.58f}});
    }
    out.unit_labels = {{GpuBlock::Scheduler, 0.0f, -1.18f, "Zamanlayıcı"}, {GpuBlock::RegisterFile, 0.0f, -0.96f, "Yazmaçlar"},
                       {GpuBlock::Cuda, 0.0f, -0.24f, "Hesap hatları"}, {GpuBlock::L1, 0.0f, 0.58f, "Yerel önbellek"},
                       {GpuBlock::Texture, 0.0f, 0.92f, "Doku"}};
}

} // namespace

GpuLayout build_gpu_layout(const GpuSpec& spec) {
    GpuLayout out;
    if (!spec.exists()) return out;
    build_die(spec, out);
    switch (spec.style) {
        case GpuUnitStyle::NvidiaSm: build_nvidia_sm(spec, out); break;
        case GpuUnitStyle::AmdCu:    build_amd_cu(spec, out); break;
        case GpuUnitStyle::IntelXe:  build_intel_xe(spec, out); break;
        case GpuUnitStyle::IntelEu:  build_intel_eu(out); break;
        default:                     build_generic_unit(out); break;
    }
    return out;
}

} // namespace mb
