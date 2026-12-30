#include "eng/map/Brush.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace eng::map {

namespace {

constexpr double kStep = 1.0 / 60.0;
constexpr double kMaxCatchUp = 0.25;  // after a hitch, don't dig a hole

PointRect apply(Terrain& terrain, const HeightEdit& edit, bool after) {
    PointRect changed;
    for (const auto& c : edit.chunks)
        for (const auto& h : c.heights) {
            int px = c.chunk.x * kChunkPoints + h.index % kChunkPoints, pz = c.chunk.z * kChunkPoints + h.index / kChunkPoints;
            terrain.setOffset(px, pz, after ? h.after : h.before);
            changed.add(px, pz);
        }
    return changed;
}

}  // namespace

const char* brushName(BrushTool tool) {
    switch (tool) {
        case BrushTool::Raise: return "Raise";
        case BrushTool::Lower: return "Lower";
        case BrushTool::Smooth: return "Smooth";
        case BrushTool::Flatten: return "Flatten";
    }
    return "?";
}

size_t HeightEdit::bytes() const {
    size_t n = sizeof(HeightEdit);
    for (const auto& c : chunks) n += sizeof(c) + c.heights.capacity() * sizeof(Change);
    return n;
}
PointRect HeightEdit::undo(Terrain& terrain) const { return apply(terrain, *this, false); }
PointRect HeightEdit::redo(Terrain& terrain) const { return apply(terrain, *this, true); }

Stroke::Work& Stroke::work(const Terrain& terrain, ChunkCoord c) {
    auto [it, isNew] = m_work.try_emplace(c);
    if (isNew) {
        const Terrain::Chunk* from = terrain.chunk(c);
        for (size_t i = 0; i < it->second.before.size(); ++i) {
            it->second.before[i] = from ? from->heights[i] : int16_t(0);
            it->second.height[i] = float(it->second.before[i]);
        }
    }
    return it->second;
}

void Stroke::begin(const Terrain& terrain, BrushTool tool, float x, float z) {
    m_active = true;
    m_tool = tool;
    m_x = x, m_z = z;
    m_target = std::round(terrain.sampleHeight(x, z) * float(kHeightUnits));
    m_time = kStep;  // the shortest click still does one step
    m_work.clear();
}

PointRect Stroke::advance(Terrain& terrain, const Brush& brush, float x, float z, float seconds) {
    PointRect changed;
    if (!m_active) return changed;
    double dt = std::clamp(double(seconds), 0.0, kMaxCatchUp);
    double before = m_time, total = m_time + dt;
    int steps = int(std::floor(total / kStep + 1e-9));
    for (int i = 1; i <= steps; ++i) {
        // Where the cursor was when this step fell due.
        double t = dt > 0.0 ? std::clamp((i * kStep - before) / dt, 0.0, 1.0) : 1.0;
        changed.add(step(terrain, brush, float(m_x + (x - m_x) * t), float(m_z + (z - m_z) * t)));
    }
    m_time = std::max(0.0, total - steps * kStep);
    m_x = x, m_z = z;
    return changed;
}

PointRect Stroke::step(Terrain& terrain, const Brush& brush, float x, float z) {
    const float radius = std::clamp(brush.radius, kMinBrushRadius, kMaxBrushRadius);
    const float strength = std::clamp(brush.strength, 0.01f, 1.0f);
    const PointRect all = terrain.points();
    PointRect r{int(std::ceil((x - radius) * kTilePoints)), int(std::ceil((z - radius) * kTilePoints)),
                int(std::floor((x + radius) * kTilePoints)), int(std::floor((z + radius) * kTilePoints))};
    r = {std::max(r.x0, all.x0), std::max(r.z0, all.z0), std::min(r.x1, all.x1), std::min(r.z1, all.z1)};
    if (r.empty()) return {};

    // Tiles per second at the middle (raise, lower), and how fast flatten closes in.
    const float speed = 0.3f + 11.7f * strength * strength, pull = 1.0f + 19.0f * strength;
    const float lift = speed * float(kHeightUnits * kStep) * (m_tool == BrushTool::Lower ? -1.0f : 1.0f);

    // Smoothing reads the ground as it was before this step.
    const int nearWidth = r.x1 - r.x0 + 3;
    if (m_tool == BrushTool::Smooth) {
        m_near.resize(size_t(nearWidth) * size_t(r.z1 - r.z0 + 3));
        for (int pz = r.z0 - 1; pz <= r.z1 + 1; ++pz)
            for (int px = r.x0 - 1; px <= r.x1 + 1; ++px) {
                int cx = std::clamp(px, all.x0, all.x1), cz = std::clamp(pz, all.z0, all.z1);
                ChunkCoord c = chunkOfPoint(cx, cz);
                auto it = m_work.find(c);
                float h = it != m_work.end()
                              ? it->second.height[size_t((cz - c.z * kChunkPoints) * kChunkPoints + cx - c.x * kChunkPoints)]
                              : float(terrain.offset(cx, cz));
                m_near[size_t((pz - r.z0 + 1) * nearWidth + px - r.x0 + 1)] = h + float(terrain.baseHeight(cx, cz));
            }
    }

    ChunkCoord a = chunkOfPoint(r.x0, r.z0), b = chunkOfPoint(r.x1, r.z1);
    for (int cz = a.z; cz <= b.z; ++cz)
        for (int cx = a.x; cx <= b.x; ++cx) {
            Work& w = work(terrain, {cx, cz});
            int x0 = cx * kChunkPoints, z0 = cz * kChunkPoints;
            for (int pz = std::max(r.z0, z0); pz <= std::min(r.z1, z0 + kChunkPoints - 1); ++pz)
                for (int px = std::max(r.x0, x0); px <= std::min(r.x1, x0 + kChunkPoints - 1); ++px) {
                    float dx = float(px) / kTilePoints - x, dz = float(pz) / kTilePoints - z;
                    float q = 1.0f - (dx * dx + dz * dz) / (radius * radius);
                    if (q <= 0.0f) continue;
                    float fade = q * q;
                    float& h = w.height[size_t((pz - z0) * kChunkPoints + px - x0)];
                    float base = float(terrain.baseHeight(px, pz));
                    if (m_tool == BrushTool::Raise || m_tool == BrushTool::Lower) {
                        h += lift * fade;
                    } else if (m_tool == BrushTool::Flatten) {
                        h += (m_target - base - h) * (1.0f - std::exp(-pull * fade * float(kStep)));
                    } else {
                        const float* n = &m_near[size_t((pz - r.z0 + 1) * nearWidth + px - r.x0 + 1)];
                        float mean = (n[-nearWidth - 1] + n[-nearWidth + 1] + n[nearWidth - 1] + n[nearWidth + 1] +
                                      2.0f * (n[-nearWidth] + n[-1] + n[1] + n[nearWidth]) + 4.0f * n[0]) / 16.0f;
                        h += (mean - base - h) * std::min(1.0f, 2.0f * strength + 0.1f) * q;
                    }
                    h = std::clamp(h, float(kMinHeight), float(kMaxHeight));
                    terrain.setOffset(px, pz, int(std::lround(h)));
                }
        }
    return r;
}

HeightEdit Stroke::finish(const Terrain& terrain) {
    HeightEdit edit;
    for (const auto& [coord, w] : m_work) {
        const Terrain::Chunk* now = terrain.chunk(coord);
        HeightEdit::ChunkChanges c{coord, {}};
        for (size_t i = 0; i < w.before.size(); ++i) {
            int16_t after = now ? now->heights[i] : int16_t(0);
            if (after != w.before[i]) c.heights.push_back({uint16_t(i), w.before[i], after});
        }
        c.heights.shrink_to_fit();
        if (!c.heights.empty()) edit.chunks.push_back(std::move(c));
    }
    m_work.clear();
    m_active = false;
    return edit;
}

// ── Paint ───────────────────────────────────────────────────────────────────

namespace {

// The points of a tile and of its neighbours, whose colours run into its own.
void addTile(PointRect& points, int x, int z) {
    points.add(PointRect{(x - 1) * kTilePoints, (z - 1) * kTilePoints, (x + 2) * kTilePoints - 1, (z + 2) * kTilePoints - 1});
}

uint8_t numberOf(const Terrain& t, TileLayer layer, int x, int z) { return layer == TileLayer::Paint ? t.paint(x, z) : t.tag(x, z); }
void setNumber(Terrain& t, TileLayer layer, int x, int z, uint8_t n) { layer == TileLayer::Paint ? t.setPaint(x, z, n) : t.setTag(x, z, n); }

PointRect apply(Terrain& terrain, const PaintEdit& edit, bool after) {
    PointRect changed;
    for (const auto& c : edit.tiles) {
        setNumber(terrain, edit.layer, c.x, c.z, after ? c.after : c.before);
        addTile(changed, c.x, c.z);
    }
    return changed;
}

}  // namespace

PointRect PaintEdit::undo(Terrain& terrain) const { return apply(terrain, *this, false); }
PointRect PaintEdit::redo(Terrain& terrain) const { return apply(terrain, *this, true); }

bool PaintStroke::covers(float radius, float x, float z, int tx, int tz) {
    if (int(std::floor(x)) == tx && int(std::floor(z)) == tz) return true;
    const float dx = float(tx) + 0.5f - x, dz = float(tz) + 0.5f - z;
    return dx * dx + dz * dz < radius * radius;
}

void PaintStroke::begin(uint8_t number, TileLayer layer) {
    m_active = true;
    m_moved = false;
    m_number = number;
    m_layer = layer;
    m_before.clear();
}

PointRect PaintStroke::advance(Terrain& terrain, float radius, float x, float z) {
    PointRect changed;
    if (!m_active) return changed;
    if (!m_moved) m_x = x, m_z = z, m_moved = true;
    const float dx = x - m_x, dz = z - m_z;
    const int steps = std::clamp(int(std::ceil(std::sqrt(dx * dx + dz * dz) * 2.0f)), 1, 4096);  // every half tile
    const int reach = int(std::ceil(radius)) + 1;
    for (int i = 1; i <= steps; ++i) {
        const float px = m_x + dx * float(i) / float(steps), pz = m_z + dz * float(i) / float(steps);
        const int cx = int(std::floor(px)), cz = int(std::floor(pz));
        for (int tz = cz - reach; tz <= cz + reach; ++tz)
            for (int tx = cx - reach; tx <= cx + reach; ++tx) {
                if (!covers(radius, px, pz, tx, tz) || !terrain.bounds().contains(chunkOfTile(tx, tz))) continue;
                const uint8_t was = numberOf(terrain, m_layer, tx, tz);
                if (was == m_number) continue;
                m_before.try_emplace({tx, tz}, was);
                setNumber(terrain, m_layer, tx, tz, m_number);
                addTile(changed, tx, tz);
            }
    }
    m_x = x, m_z = z;
    return changed;
}

PaintEdit PaintStroke::finish(const Terrain& terrain) {
    PaintEdit edit;
    edit.layer = m_layer;
    for (const auto& [tile, before] : m_before)
        if (uint8_t now = numberOf(terrain, m_layer, tile.first, tile.second); now != before) edit.tiles.push_back({tile.first, tile.second, before, now});
    m_before.clear();
    m_active = false;
    return edit;
}

}  // namespace eng::map
