// Compiled with -ffp-contract=off (build.zig): see sample().
#include "eng/map/Terrain.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace eng::map {

namespace {

int floorDiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
int wrap(int a, int b) { return a - floorDiv(a, b) * b; }
size_t pointIndex(int px, int pz) { return size_t(wrap(pz, kChunkPoints) * kChunkPoints + wrap(px, kChunkPoints)); }
size_t tileIndex(int tx, int tz) { return size_t(wrap(tz, kChunkTiles) * kChunkTiles + wrap(tx, kChunkTiles)); }

// FNV-1a, byte by byte in a fixed order, whatever the machine's own.
struct Hasher {
    uint64_t h = 14695981039346656037ull;
    void byte(uint8_t b) { h = (h ^ b) * 1099511628211ull; }
    void number(uint64_t v) {
        for (int i = 0; i < 8; ++i) byte(uint8_t(v >> (8 * i)));
    }
};

// Within a cell, positions are 0..kSteps.
constexpr int kStepBits = 12;
constexpr int64_t kSteps = 1 << kStepBits;

int64_t toSteps(float v, int firstPoint, int lastPoint) {
    float lo = float(firstPoint) / float(kTilePoints), hi = float(lastPoint) / float(kTilePoints);
    if (!(v > lo)) v = lo;  // (NaN too)
    if (v > hi) v = hi;
    return int64_t(std::floor(v * float(kTilePoints * kSteps)));  // times a power of two: exact
}

}  // namespace

bool Bounds::valid() const {
    return width >= 1 && depth >= 1 && width <= kMaxChunksPerSide && depth <= kMaxChunksPerSide && min.x >= -kMaxChunkCoord &&
           min.z >= -kMaxChunkCoord && min.x <= kMaxChunkCoord && min.z <= kMaxChunkCoord;
}

void PointRect::add(const PointRect& r) {
    if (r.empty()) return;
    if (empty()) {
        *this = r;
        return;
    }
    x0 = std::min(x0, r.x0), z0 = std::min(z0, r.z0);
    x1 = std::max(x1, r.x1), z1 = std::max(z1, r.z1);
}

ChunkCoord chunkOfPoint(int px, int pz) { return {floorDiv(px, kChunkPoints), floorDiv(pz, kChunkPoints)}; }
ChunkCoord chunkOfTile(int tx, int tz) { return {floorDiv(tx, kChunkTiles), floorDiv(tz, kChunkTiles)}; }

std::vector<ChunkCoord> chunksShowing(const Bounds& bounds, const PointRect& r) {
    std::vector<ChunkCoord> out;
    if (r.empty()) return out;
    // A chunk draws points 0..32 of its own, and slopes there look one further.
    ChunkCoord a = chunkOfPoint(r.x0 - kChunkPoints - 1, r.z0 - kChunkPoints - 1), b = chunkOfPoint(r.x1 + 1, r.z1 + 1);
    for (int z = a.z; z <= b.z; ++z)
        for (int x = a.x; x <= b.x; ++x) {
            bool shows = r.x1 >= x * kChunkPoints - 1 && r.x0 <= (x + 1) * kChunkPoints + 1 &&
                         r.z1 >= z * kChunkPoints - 1 && r.z0 <= (z + 1) * kChunkPoints + 1;
            if (shows && bounds.contains({x, z})) out.push_back({x, z});
        }
    return out;
}

Terrain::Terrain(Bounds bounds, BaseGround base) : m_bounds(bounds), m_base(std::move(base)) {
    if (!bounds.valid()) throw std::invalid_argument("eng::map::Terrain: bad bounds");
    m_chunks.resize(size_t(bounds.width) * size_t(bounds.depth));
}

PointRect Terrain::points() const {
    return {m_bounds.min.x * kChunkPoints, m_bounds.min.z * kChunkPoints, (m_bounds.min.x + m_bounds.width) * kChunkPoints - 1,
            (m_bounds.min.z + m_bounds.depth) * kChunkPoints - 1};
}

const Terrain::Chunk* Terrain::chunk(ChunkCoord c) const { return m_bounds.contains(c) ? m_chunks[slot(c)].get() : nullptr; }

void Terrain::setChunk(ChunkCoord c, const Chunk* values) {
    if (m_bounds.contains(c)) m_chunks[slot(c)] = values ? std::make_unique<Chunk>(*values) : nullptr;
}

Terrain::Chunk& Terrain::writable(ChunkCoord c) {
    auto& p = m_chunks[slot(c)];
    if (!p) p = std::make_unique<Chunk>();
    return *p;
}

int Terrain::offset(int px, int pz) const {
    if (empty()) return 0;
    PointRect all = points();
    px = std::clamp(px, all.x0, all.x1), pz = std::clamp(pz, all.z0, all.z1);
    const Chunk* c = m_chunks[slot(chunkOfPoint(px, pz))].get();
    return c ? c->heights[pointIndex(px, pz)] : 0;
}

void Terrain::setOffset(int px, int pz, int value) {
    ChunkCoord c = chunkOfPoint(px, pz);
    if (!m_bounds.contains(c)) return;
    if (value == 0 && !m_chunks[slot(c)]) return;
    writable(c).heights[pointIndex(px, pz)] = int16_t(std::clamp(value, kMinHeight, kMaxHeight));
}

uint8_t Terrain::tag(int tx, int tz) const {
    const Chunk* c = chunk(chunkOfTile(tx, tz));
    return c ? c->tags[tileIndex(tx, tz)] : 0;
}
uint8_t Terrain::paint(int tx, int tz) const {
    const Chunk* c = chunk(chunkOfTile(tx, tz));
    return c ? c->paint[tileIndex(tx, tz)] : 0;
}
void Terrain::setTag(int tx, int tz, uint8_t v) {
    if (ChunkCoord c = chunkOfTile(tx, tz); m_bounds.contains(c)) writable(c).tags[tileIndex(tx, tz)] = v;
}
void Terrain::setPaint(int tx, int tz, uint8_t v) {
    if (ChunkCoord c = chunkOfTile(tx, tz); m_bounds.contains(c)) writable(c).paint[tileIndex(tx, tz)] = v;
}

// The position becomes whole steps (exact: a multiply by a power of two, then
// floor), everything up to the last line is integers, and that line rounds
// once and divides by a power of two. Nothing for a compiler or CPU to do
// differently.
template <bool kWithBase>
float Terrain::sample(float x, float z) const {
    if (empty()) return 0.0f;
    PointRect all = points();
    int64_t sx = toSteps(x, all.x0, all.x1 + 1), sz = toSteps(z, all.z0, all.z1 + 1);
    int px = int(sx >> kStepBits), pz = int(sz >> kStepBits);
    int64_t u = sx & (kSteps - 1), v = sz & (kSteps - 1);
    auto at = [&](int i, int j) { return int64_t(kWithBase ? height(px + i, pz + j) : offset(px + i, pz + j)); };
    int64_t a = at(0, 0), b = at(1, 0), c = at(0, 1), d = at(1, 1), h;
    if (splitsForward(px, pz))
        h = a * kSteps + (u >= v ? u * (b - a) + v * (d - b) : v * (c - a) + u * (d - c));
    else if (u + v <= kSteps)
        h = a * kSteps + u * (b - a) + v * (c - a);
    else
        h = d * kSteps + (kSteps - u) * (c - d) + (kSteps - v) * (b - d);
    return float(h) / float(kSteps * kHeightUnits);
}

float Terrain::sampleOffset(float x, float z) const { return sample<false>(x, z); }
float Terrain::sampleHeight(float x, float z) const { return sample<true>(x, z); }

std::optional<RayHit> Terrain::raycast(glm::vec3 origin, glm::vec3 direction, float maxDistance) const {
    double length = glm::length(glm::dvec3(direction));
    if (empty() || !(length > 0.0)) return std::nullopt;
    // In points along the ground (and the same scale upward), so a cell is 1x1.
    const double scale = kTilePoints;
    const glm::dvec3 o = glm::dvec3(origin) * scale, d = glm::dvec3(direction) / length;
    PointRect all = points();
    double enter = 0.0, leave = double(maxDistance) * scale;
    auto clip = [&](double from, double dir, double lo, double hi) {
        if (std::abs(dir) < 1e-12) {
            if (from < lo || from > hi) leave = -1.0;
            return;
        }
        double a = (lo - from) / dir, b = (hi - from) / dir;
        enter = std::max(enter, std::min(a, b)), leave = std::min(leave, std::max(a, b));
    };
    clip(o.x, d.x, all.x0, all.x1 + 1);
    clip(o.z, d.z, all.z0, all.z1 + 1);
    if (!(enter <= leave)) return std::nullopt;

    glm::dvec3 p = o + d * enter;
    int px = std::clamp(int(std::floor(p.x)), all.x0, all.x1), pz = std::clamp(int(std::floor(p.z)), all.z0, all.z1);
    const double inf = std::numeric_limits<double>::infinity();
    auto setup = [&](double from, double dir, int cell, double& next, double& step) {
        bool still = std::abs(dir) < 1e-12;
        step = still ? inf : 1.0 / std::abs(dir);
        next = still ? inf : ((dir > 0.0 ? cell + 1 : cell) - from) / dir;
    };
    double nextX, nextZ, stepX, stepZ;
    setup(o.x, d.x, px, nextX, stepX);
    setup(o.z, d.z, pz, nextZ, stepZ);

    auto corner = [&](int x, int z) { return glm::dvec3(x, double(height(x, z)) * scale / kHeightUnits, z); };
    double best = inf;
    auto triangle = [&](const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c) {
        glm::dvec3 e1 = b - a, e2 = c - a, q = glm::cross(d, e2);
        double det = glm::dot(e1, q);
        if (std::abs(det) < 1e-12) return;
        glm::dvec3 s = o - a, r = glm::cross(s, e1);
        double u = glm::dot(s, q) / det, v = glm::dot(d, r) / det, t = glm::dot(e2, r) / det;
        const double e = 1e-9;  // so a ray down an edge can't slip between two triangles
        if (u >= -e && v >= -e && u + v <= 1.0 + e && t >= 0.0) best = std::min(best, t);
    };
    while (px >= all.x0 && px <= all.x1 && pz >= all.z0 && pz <= all.z1) {
        glm::dvec3 a = corner(px, pz), b = corner(px + 1, pz), c = corner(px, pz + 1), e = corner(px + 1, pz + 1);
        if (splitsForward(px, pz)) {
            triangle(a, c, e);
            triangle(a, e, b);
        } else {
            triangle(a, c, b);
            triangle(b, c, e);
        }
        if (best < inf) {
            if (best > double(maxDistance) * scale) return std::nullopt;
            return RayHit{glm::vec3((o + d * best) / scale), float(best / scale)};
        }
        if (std::min(nextX, nextZ) > leave) break;
        if (nextX < nextZ) {
            px += d.x > 0.0 ? 1 : -1;
            nextX += stepX;
        } else {
            pz += d.z > 0.0 ? 1 : -1;
            nextZ += stepZ;
        }
    }
    return std::nullopt;
}

uint64_t Terrain::chunkHash(ChunkCoord coord) const {
    const Chunk* c = chunk(coord);
    if (!c) return 0;
    Hasher h;
    bool any = false;
    for (int16_t v : c->heights) {
        any |= v != 0;
        h.byte(uint8_t(uint16_t(v)));
        h.byte(uint8_t(uint16_t(v) >> 8));
    }
    for (const auto* bytes : {&c->tags, &c->paint})
        for (uint8_t v : *bytes) {
            any |= v != 0;
            h.byte(v);
        }
    return any ? h.h : 0;
}

uint64_t Terrain::hash() const {
    Hasher h;
    auto number = [&](int v) { h.number(uint64_t(int64_t(v))); };
    for (int v : {m_bounds.min.x, m_bounds.min.z, m_bounds.width, m_bounds.depth}) number(v);
    h.number(m_base.name.size());
    for (char c : m_base.name) h.byte(uint8_t(c));
    for (int z = m_bounds.min.z; z < m_bounds.min.z + m_bounds.depth; ++z)
        for (int x = m_bounds.min.x; x < m_bounds.min.x + m_bounds.width; ++x)
            if (uint64_t c = chunkHash({x, z})) {
                number(x);
                number(z);
                h.number(c);
            }
    return h.h;
}

}  // namespace eng::map
