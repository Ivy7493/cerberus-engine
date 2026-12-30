#pragma once

// Sculpting: brushes and what a stroke of one changed.

#include "eng/map/Terrain.h"

#include <cstddef>
#include <cstdint>
#include <map>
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

}  // namespace eng::map
