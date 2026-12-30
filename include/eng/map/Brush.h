#pragma once

// Sculpting: brushes and what a stroke of one changed.

#include "eng/map/Terrain.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace eng::map {

enum class BrushTool : uint8_t { Raise, Lower, Smooth, Flatten };
const char* brushName(BrushTool tool);

struct Brush {
    BrushTool tool = BrushTool::Raise;
    float radius = 4.0f;    // tiles; the effect fades to nothing at the edge
    float strength = 0.4f;  // 0..1
};
inline constexpr float kMinBrushRadius = 0.5f, kMaxBrushRadius = 16.0f;

// The heights a stroke changed, both ways.
struct HeightEdit {
    struct Change {
        uint16_t index;  // into the chunk's heights
        int16_t before, after;
    };
    struct ChunkChanges {
        ChunkCoord chunk;
        std::vector<Change> heights;
    };
    std::vector<ChunkChanges> chunks;

    bool empty() const { return chunks.empty(); }
    size_t bytes() const;
    PointRect undo(Terrain& terrain) const;  // both return the points touched
    PointRect redo(Terrain& terrain) const;
};

// One press of the button. It works in steps of 1/60 s spread along the
// cursor's path, so the result doesn't depend on the frame rate, and keeps
// fractions of a height unit between steps, so gentle strokes add up.
class Stroke {
public:
    bool active() const { return m_active; }
    // `x`, `z`: world position. Flatten levels to the height there.
    void begin(const Terrain& terrain, BrushTool tool, float x, float z);
    // Returns the points that may have changed. `brush.tool` is ignored: a
    // stroke keeps the one it began with.
    PointRect advance(Terrain& terrain, const Brush& brush, float x, float z, float seconds);
    HeightEdit finish(const Terrain& terrain);

private:
    struct Work {
        std::array<int16_t, kChunkPoints * kChunkPoints> before;
        std::array<float, kChunkPoints * kChunkPoints> height;  // offsets, with fractions
    };
    Work& work(const Terrain& terrain, ChunkCoord c);
    PointRect step(Terrain& terrain, const Brush& brush, float x, float z);

    bool m_active = false;
    BrushTool m_tool = BrushTool::Raise;
    float m_x = 0.0f, m_z = 0.0f, m_target = 0.0f;
    double m_time = 0.0;
    std::map<ChunkCoord, Work> m_work;
    std::vector<float> m_near;
};

// Each tile has two numbers to paint with: what it looks like, and what it is.
enum class TileLayer : uint8_t { Paint, Tag };

// The same for painting: whole tiles, which are painted or aren't.
struct PaintEdit {
    struct Change {
        int x, z;  // tile
        uint8_t before, after;
    };
    std::vector<Change> tiles;
    TileLayer layer = TileLayer::Paint;

    bool empty() const { return tiles.empty(); }
    size_t bytes() const { return sizeof(PaintEdit) + tiles.capacity() * sizeof(Change); }
    PointRect undo(Terrain& terrain) const;
    PointRect redo(Terrain& terrain) const;
};

class PaintStroke {
public:
    // Whether a brush here paints this tile: its middle is under the brush, or
    // the brush's middle is on it (so the smallest paints one).
    static bool covers(float radius, float x, float z, int tileX, int tileZ);

    bool active() const { return m_active; }
    void begin(uint8_t number, TileLayer layer = TileLayer::Paint);
    // Paints from where it last was to here. Returns the points to redraw.
    PointRect advance(Terrain& terrain, float radius, float x, float z);
    PaintEdit finish(const Terrain& terrain);

private:
    bool m_active = false, m_moved = false;
    uint8_t m_number = 0;
    TileLayer m_layer = TileLayer::Paint;
    float m_x = 0.0f, m_z = 0.0f;
    std::map<std::pair<int, int>, uint8_t> m_before;
};

}  // namespace eng::map
