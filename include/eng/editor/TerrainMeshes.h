#pragma once

#include "eng/editor/Game.h"
#include "eng/map/Terrain.h"
#include "eng/render3d/Renderer3D.h"

#include <utility>
#include <vector>

namespace eng::editor {

// One chunk's ground as triangles: smooth-shaded, tiles faintly checkered to
// give a sense of scale. Painted tiles have their surface's colour, running
// into the next one's; bare ones (and numbers the game doesn't have) are
// surface 0's if there is one, turning to rock where it's steep.
void buildChunkMesh(const map::Terrain& terrain, map::ChunkCoord chunk, const std::vector<Surface>& surfaces, MeshData& out);

// Keeps a mesh per chunk up to date with a terrain, for games and demos with
// no ground drawing of their own. Changed chunks are rebuilt a few per frame:
// an upload waits for the GPU (Renderer3D::createMesh).
class TerrainMeshes {
public:
    explicit TerrainMeshes(Renderer3D& renderer, std::vector<Surface> surfaces = {}) : m_renderer(renderer), m_surfaces(std::move(surfaces)) {}
    void reset(const map::Terrain& terrain);  // a new map: forget everything
    void touch(const std::vector<map::ChunkCoord>& chunks);
    // Rebuilds the longest-waiting chunks until `milliseconds` have gone (one at least).
    void update(const map::Terrain& terrain, float milliseconds = 4.0f);
    void draw() const;
    size_t waiting() const { return m_waiting.size(); }
    struct Stats {
        int rebuilt = 0;                             // chunks so far
        float totalMs = 0.0f, slowestUpdateMs = 0.0f;
    };
    const Stats& stats() const { return m_stats; }

private:
    size_t slot(map::ChunkCoord c) const;
    Renderer3D& m_renderer;
    std::vector<Surface> m_surfaces;
    map::Bounds m_bounds;
    std::vector<MeshId> m_meshes;
    std::vector<map::ChunkCoord> m_waiting;  // oldest first
    MeshData m_data;
    Stats m_stats;
};

}  // namespace eng::editor
