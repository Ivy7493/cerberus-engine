#include "eng/editor/TerrainMeshes.h"

#include <algorithm>
#include <array>
#include <chrono>

namespace eng::editor {

using namespace eng::map;

void buildChunkMesh(const Terrain& t, ChunkCoord c, const std::vector<Surface>& surfaces, MeshData& out) {
    out.clear();
    constexpr int kSide = kChunkPoints + 3;  // a point extra all round, for slopes
    const int x0 = c.x * kChunkPoints, z0 = c.z * kChunkPoints;
    std::vector<float> h(size_t(kSide * kSide));
    for (int z = 0; z < kSide; ++z)
        for (int x = 0; x < kSide; ++x) h[size_t(z * kSide + x)] = float(t.height(x0 + x - 1, z0 + z - 1)) / kHeightUnits;
    auto at = [&](int x, int z) { return h[size_t((z + 1) * kSide + x + 1)]; };

    const glm::vec3 rock{0.47f, 0.43f, 0.39f};
    std::array<glm::vec4, 256> colors;  // a: how much of it turns to rock
    glm::vec3 bare{0.40f, 0.50f, 0.27f};
    for (const Surface& s : surfaces)
        if (s.number == 0) bare = s.color;
    colors.fill(glm::vec4(bare, 1.0f));
    for (const Surface& s : surfaces)
        if (s.number != 0) colors[s.number] = glm::vec4(s.color, 0.0f);
    // Each tile's, and one more all round.
    std::array<glm::vec4, size_t((kChunkTiles + 2) * (kChunkTiles + 2))> tiles;
    for (int z = 0; z < kChunkTiles + 2; ++z)
        for (int x = 0; x < kChunkTiles + 2; ++x)
            tiles[size_t(z * (kChunkTiles + 2) + x)] = colors[t.paint(c.x * kChunkTiles + x - 1, c.z * kChunkTiles + z - 1)];
    auto tile = [&](int x, int z) { return tiles[size_t((z + 1) * (kChunkTiles + 2) + x + 1)]; };
    out.vertices.reserve(size_t(kChunkTiles * kChunkTiles * 9));
    out.indices.reserve(size_t(kChunkTiles * kChunkTiles * 24));
    for (int tz = 0; tz < kChunkTiles; ++tz)
        for (int tx = 0; tx < kChunkTiles; ++tx) {
            auto base = uint32_t(out.vertices.size());
            const float shade = ((tx + tz) & 1) ? 1.0f : 0.93f;
            for (int j = 0; j <= kTilePoints; ++j)
                for (int i = 0; i <= kTilePoints; ++i) {
                    int x = tx * kTilePoints + i, z = tz * kTilePoints + j;
                    Vertex3D v;
                    v.pos = {float(x0 + x) / kTilePoints, at(x, z), float(z0 + z) / kTilePoints};
                    // (Across two points, which are half a tile apart each.)
                    v.normal = glm::normalize(glm::vec3(at(x - 1, z) - at(x + 1, z), 2.0f / kTilePoints, at(x, z - 1) - at(x, z + 1)));
                    v.uv = {float(i) / kTilePoints, float(j) / kTilePoints};
                    // A tile's middle is all its own; its edges are shared.
                    const int ox = i - 1, oz = j - 1;
                    const glm::vec4 paint = (tile(tx, tz) + tile(tx + ox, tz) + tile(tx, tz + oz) + tile(tx + ox, tz + oz)) * 0.25f;
                    const float steep = 1.0f - glm::smoothstep(0.62f, 0.86f, v.normal.y);
                    v.color = glm::u8vec4(glm::vec4(glm::mix(glm::vec3(paint), rock, steep * paint.a) * shade * 255.0f + 0.5f, 255.0f));
                    out.vertices.push_back(v);
                }
            constexpr uint32_t kRow = kTilePoints + 1;
            for (int j = 0; j < kTilePoints; ++j)
                for (int i = 0; i < kTilePoints; ++i) {
                    uint32_t a = base + uint32_t(j) * kRow + uint32_t(i), b = a + 1, d = a + kRow, e = d + 1;
                    if (Terrain::splitsForward(x0 + tx * kTilePoints + i, z0 + tz * kTilePoints + j))
                        for (uint32_t k : {a, d, e, a, e, b}) out.indices.push_back(k);
                    else
                        for (uint32_t k : {a, d, b, b, d, e}) out.indices.push_back(k);
                }
        }
}

size_t TerrainMeshes::slot(ChunkCoord c) const {
    return size_t(c.z - m_bounds.min.z) * size_t(m_bounds.width) + size_t(c.x - m_bounds.min.x);
}

void TerrainMeshes::reset(const Terrain& terrain) {
    for (MeshId id : m_meshes) m_renderer.destroyMesh(id);
    m_bounds = terrain.bounds();
    m_meshes.assign(size_t(m_bounds.width) * size_t(m_bounds.depth), 0);
    m_waiting.clear();
    // From the middle out, where the camera starts.
    for (int z = 0; z < m_bounds.depth; ++z)
        for (int x = 0; x < m_bounds.width; ++x) m_waiting.push_back({m_bounds.min.x + x, m_bounds.min.z + z});
    auto fromMiddle = [&](ChunkCoord c) {
        int x = 2 * (c.x - m_bounds.min.x) + 1 - m_bounds.width, z = 2 * (c.z - m_bounds.min.z) + 1 - m_bounds.depth;
        return x * x + z * z;
    };
    std::stable_sort(m_waiting.begin(), m_waiting.end(), [&](ChunkCoord a, ChunkCoord b) { return fromMiddle(a) < fromMiddle(b); });
}

void TerrainMeshes::touch(const std::vector<ChunkCoord>& chunks) {
    for (ChunkCoord c : chunks)
        if (m_bounds.contains(c) && std::find(m_waiting.begin(), m_waiting.end(), c) == m_waiting.end()) m_waiting.push_back(c);
}

void TerrainMeshes::update(const Terrain& terrain, float milliseconds) {
    if (m_waiting.empty()) return;
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    float spent = 0.0f;
    size_t done = 0;
    while (done < m_waiting.size() && (done == 0 || spent < milliseconds)) {
        ChunkCoord c = m_waiting[done++];
        buildChunkMesh(terrain, c, m_surfaces, m_data);
        MeshId& id = m_meshes[slot(c)];
        m_renderer.destroyMesh(id);
        id = m_renderer.createMesh(m_data);
        spent = std::chrono::duration<float, std::milli>(Clock::now() - start).count();
    }
    m_waiting.erase(m_waiting.begin(), m_waiting.begin() + std::ptrdiff_t(done));
    m_stats.rebuilt += int(done);
    m_stats.totalMs += spent;
    m_stats.slowestUpdateMs = std::max(m_stats.slowestUpdateMs, spent);
}

void TerrainMeshes::draw() const {
    for (MeshId id : m_meshes)
        if (id) m_renderer.draw(id, glm::mat4(1.0f));
}

}  // namespace eng::editor
