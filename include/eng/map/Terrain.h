#pragma once

// eng::map: the ground of a map, its brushes and its files. No graphics or
// window code, so a headless simulation can link it. eng::editor edits it.

#include <glm/glm.hpp>

#include <array>
#include <compare>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace eng::map {

inline constexpr int kChunkTiles = 16;   // a chunk (one file) is 16x16 tiles
inline constexpr int kTilePoints = 2;    // heights sit every half tile
inline constexpr int kChunkPoints = kChunkTiles * kTilePoints;
inline constexpr int kHeightUnits = 64;  // heights are whole numbers of 1/64 tile
inline constexpr int kMinHeight = -32768, kMaxHeight = 32767;  // so +-512 tiles
inline constexpr int kMaxChunksPerSide = 128;
inline constexpr int kMaxChunkCoord = 4096;

struct ChunkCoord {
    int x = 0, z = 0;
    auto operator<=>(const ChunkCoord&) const = default;
};

// The chunks a map covers. Tile (x, z) covers world [x, x+1) by [z, z+1);
// point (x, z) stands at world (x / 2, z / 2). Chunks may be negative.
struct Bounds {
    ChunkCoord min;
    int width = 0, depth = 0;  // in chunks
    bool operator==(const Bounds&) const = default;
    bool contains(ChunkCoord c) const { return c.x >= min.x && c.z >= min.z && c.x < min.x + width && c.z < min.z + depth; }
    bool valid() const;  // within what a Terrain accepts
};

// Points x0..x1 by z0..z1, both ends included. Starts empty.
struct PointRect {
    int x0 = 0, z0 = 0, x1 = -1, z1 = -1;
    bool empty() const { return x1 < x0 || z1 < z0; }
    void add(int x, int z) { add(PointRect{x, z, x, z}); }
    void add(const PointRect& r);
};

// Ground the game works out itself, which the map's heights are then offsets
// on. `name` is saved with the map, so it can't be opened over other ground.
// `height`: that ground at a point, in 1/64 tile.
struct BaseGround {
    std::string name;  // lower-case letters, digits, '-', '_'; empty = none: flat at 0
    std::function<int(int pointX, int pointZ)> height;
};

struct RayHit {
    glm::vec3 pos{0.0f};
    float distance = 0.0f;
};

// Heights on a half-tile grid, plus a tag and a paint byte per tile whose
// meaning is the game's.
//
// Each point belongs to exactly one chunk: chunk (cx, cz) owns points
// cx*32 .. cx*32+31, and its far edge is drawn from the first row of the next
// chunk. So no height is stored twice and files can't disagree. Past the
// map's last points the edge heights carry on.
//
// The surface between points is two triangles per half-tile cell; drawing,
// sampling and picking all use the same ones (splitsForward).
class Terrain {
public:
    Terrain() = default;
    explicit Terrain(Bounds bounds, BaseGround base = {});  // throws std::invalid_argument on bad bounds

    const Bounds& bounds() const { return m_bounds; }
    const BaseGround& base() const { return m_base; }
    bool empty() const { return m_chunks.empty(); }
    PointRect points() const;  // every point the map owns

    // The stored number, and the ground it makes (on top of the base, if any).
    int offset(int px, int pz) const;
    int height(int px, int pz) const { return offset(px, pz) + baseHeight(px, pz); }
    int baseHeight(int px, int pz) const { return m_base.height ? m_base.height(px, pz) : 0; }
    // Clamped to what a file can hold; ignored outside the map.
    void setOffset(int px, int pz, int value);

    uint8_t tag(int tx, int tz) const;
    uint8_t paint(int tx, int tz) const;
    void setTag(int tx, int tz, uint8_t v);
    void setPaint(int tx, int tz, uint8_t v);

    // In tiles, at a world position: whole-number arithmetic inside, so every
    // machine and build gets the same bits. A game with ground of its own adds
    // sampleOffset to it (exactly 0 where nothing was sculpted); sampleHeight
    // joins the base's values at the points with straight lines.
    float sampleOffset(float x, float z) const;
    float sampleHeight(float x, float z) const;
    std::optional<RayHit> raycast(glm::vec3 origin, glm::vec3 direction, float maxDistance = 4000.0f) const;

    // Which way a cell is cut: from its (0,0) corner to (1,1), or across.
    static bool splitsForward(int px, int pz) { return ((px + pz) & 1) == 0; }

    // Of the values, not of any file: equal maps have equal hashes on every
    // machine. Covers the bounds, the base's name and everything stored.
    uint64_t hash() const;
    uint64_t chunkHash(ChunkCoord c) const;  // 0 = nothing in it (all zeros)

    struct Chunk {
        std::array<int16_t, kChunkPoints * kChunkPoints> heights{};  // rows along x
        std::array<uint8_t, kChunkTiles * kChunkTiles> tags{}, paint{};
    };
    const Chunk* chunk(ChunkCoord c) const;  // null = all zeros
    void setChunk(ChunkCoord c, const Chunk* values);

private:
    template <bool kWithBase>
    float sample(float x, float z) const;
    size_t slot(ChunkCoord c) const { return size_t(c.z - m_bounds.min.z) * size_t(m_bounds.width) + size_t(c.x - m_bounds.min.x); }
    Chunk& writable(ChunkCoord c);

    Bounds m_bounds;
    BaseGround m_base;
    std::vector<std::unique_ptr<Chunk>> m_chunks;  // null = all zeros
};

ChunkCoord chunkOfPoint(int px, int pz);
ChunkCoord chunkOfTile(int tx, int tz);
// The chunks whose surface or shading uses any of these points: what to redraw
// after they change. A little more than the chunks that own them.
std::vector<ChunkCoord> chunksShowing(const Bounds& bounds, const PointRect& changed);

}  // namespace eng::map
