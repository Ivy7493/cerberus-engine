#include "eng/render3d/Mesh3D.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace eng {

namespace {

glm::u8vec4 pack(glm::vec4 c) { return glm::u8vec4(glm::clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f); }
glm::vec3 at(const glm::mat4& m, glm::vec3 p) { return glm::vec3(m * glm::vec4(p, 1.0f)); }

glm::vec3 faceNormal(glm::vec3 a, glm::vec3 b, glm::vec3 c) {
    glm::vec3 n = glm::cross(b - a, c - a);
    float len = glm::length(n);
    return len > 1e-12f ? n / len : glm::vec3(0, 1, 0);
}

}  // namespace

void MeshData::append(const MeshData& other, const glm::mat4& transform) {
    auto base = static_cast<uint32_t>(vertices.size());
    glm::mat3 normalMatrix = glm::transpose(glm::inverse(glm::mat3(transform)));
    for (Vertex3D v : other.vertices) {
        v.pos = at(transform, v.pos);
        v.normal = glm::normalize(normalMatrix * v.normal);
        vertices.push_back(v);
    }
    for (uint32_t i : other.indices) indices.push_back(base + i);
}

void MeshData::addTriangle(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec4 color) {
    auto base = static_cast<uint32_t>(vertices.size());
    glm::vec3 n = faceNormal(a, b, c);
    for (glm::vec3 p : {a, b, c}) vertices.push_back({p, n, glm::vec2(0.5f), pack(color)});
    for (uint32_t i = 0; i < 3; ++i) indices.push_back(base + i);
}

void MeshData::addQuad(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec4 color, glm::vec4 uv) {
    auto base = static_cast<uint32_t>(vertices.size());
    glm::vec3 n = faceNormal(a, b, c);
    vertices.push_back({a, n, {uv.x, uv.w}, pack(color)});
    vertices.push_back({b, n, {uv.z, uv.w}, pack(color)});
    vertices.push_back({c, n, {uv.z, uv.y}, pack(color)});
    vertices.push_back({d, n, {uv.x, uv.y}, pack(color)});
    for (uint32_t i : {0u, 1u, 2u, 2u, 3u, 0u}) indices.push_back(base + i);
}

void MeshData::addBox(const glm::mat4& t, glm::vec3 size, glm::vec4 color) {
    glm::vec3 h = size * 0.5f;
    auto p = [&](float x, float y, float z) { return at(t, glm::vec3(x, y, z) * h); };
    addQuad(p(-1, 1, 1), p(1, 1, 1), p(1, 1, -1), p(-1, 1, -1), color);      // top
    addQuad(p(-1, -1, -1), p(1, -1, -1), p(1, -1, 1), p(-1, -1, 1), color);  // bottom
    addQuad(p(-1, -1, 1), p(1, -1, 1), p(1, 1, 1), p(-1, 1, 1), color);      // +Z
    addQuad(p(1, -1, -1), p(-1, -1, -1), p(-1, 1, -1), p(1, 1, -1), color);  // -Z
    addQuad(p(1, -1, 1), p(1, -1, -1), p(1, 1, -1), p(1, 1, 1), color);      // +X
    addQuad(p(-1, -1, -1), p(-1, -1, 1), p(-1, 1, 1), p(-1, 1, -1), color);  // -X
}

void MeshData::addCylinder(const glm::mat4& t, float r0, float r1, float height, int sides, glm::vec4 color, bool smooth) {
    sides = std::max(3, sides);
    auto rim = [&](int i, float r, float y) {
        float a = float(i % sides) * 6.2831853f / float(sides);
        return glm::vec3(std::cos(a) * r, y, -std::sin(a) * r);  // counter-clockwise from above
    };
    glm::mat3 nm = glm::transpose(glm::inverse(glm::mat3(t)));
    float slope = height > 0.0f ? (r0 - r1) / height : 0.0f;
    for (int i = 0; i < sides; ++i) {
        glm::vec3 a = rim(i, r0, 0), b = rim(i + 1, r0, 0), c = rim(i + 1, r1, height), d = rim(i, r1, height);
        size_t first = vertices.size();
        if (r1 > 0.0f && r0 > 0.0f) addQuad(at(t, a), at(t, b), at(t, c), at(t, d), color);
        else if (r1 <= 0.0f) addTriangle(at(t, a), at(t, b), at(t, d), color);
        else addTriangle(at(t, a), at(t, c), at(t, d), color);
        if (smooth) {
            auto side = [&](int k) { return glm::normalize(nm * (rim(k, 1.0f, 0.0f) + glm::vec3(0, slope, 0))); };
            glm::vec3 n0 = side(i), n1 = side(i + 1);
            if (r1 > 0.0f && r0 > 0.0f) {
                vertices[first].normal = vertices[first + 3].normal = n0;
                vertices[first + 1].normal = vertices[first + 2].normal = n1;
            } else {
                vertices[first].normal = n0;
                vertices[first + 1].normal = r1 <= 0.0f ? n1 : n1;
                vertices[first + 2].normal = r1 <= 0.0f ? glm::normalize(n0 + n1) : n0;
            }
        }
        if (r1 > 0.0f) addTriangle(at(t, {0, height, 0}), at(t, d), at(t, c), color);
        if (r0 > 0.0f) addTriangle(at(t, {0, 0, 0}), at(t, b), at(t, a), color);
    }
}

void MeshData::addSphere(const glm::mat4& t, float radius, int subdivisions, glm::vec4 color, bool smooth, float jitter,
                         uint32_t seed) {
    const float g = (1.0f + std::sqrt(5.0f)) * 0.5f;
    std::vector<glm::vec3> p = {{-1, g, 0}, {1, g, 0}, {-1, -g, 0}, {1, -g, 0}, {0, -1, g}, {0, 1, g},
                                {0, -1, -g}, {0, 1, -g}, {g, 0, -1}, {g, 0, 1}, {-g, 0, -1}, {-g, 0, 1}};
    std::vector<glm::uvec3> f = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4},
                                 {11, 10, 2}, {10, 7, 6}, {7, 1, 8}, {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8},
                                 {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
    for (auto& v : p) v = glm::normalize(v);
    for (int s = 0; s < std::clamp(subdivisions, 0, 5); ++s) {
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> mids;  // shared, so jitter can't open seams
        auto mid = [&](uint32_t a, uint32_t b) {
            auto [it, fresh] = mids.try_emplace(std::minmax(a, b), static_cast<uint32_t>(p.size()));
            if (fresh) p.push_back(glm::normalize(p[a] + p[b]));
            return it->second;
        };
        std::vector<glm::uvec3> next;
        for (glm::uvec3 q : f) {
            uint32_t a = mid(q.x, q.y), b = mid(q.y, q.z), c = mid(q.z, q.x);
            next.insert(next.end(), {{q.x, a, c}, {q.y, b, a}, {q.z, c, b}, {a, b, c}});
        }
        f = std::move(next);
    }
    std::vector<glm::vec3> pos(p.size());
    for (size_t i = 0; i < p.size(); ++i) {
        uint32_t h = (seed * 374761393u + static_cast<uint32_t>(i) * 668265263u) ^ 0x5bd1e995u;
        h = (h ^ (h >> 13)) * 1274126177u;
        h ^= h >> 16;
        pos[i] = at(t, p[i] * radius * (1.0f + jitter * (float(h & 0xffff) / 32767.5f - 1.0f)));
    }
    glm::mat3 nm = glm::transpose(glm::inverse(glm::mat3(t)));
    for (glm::uvec3 q : f) {
        size_t first = vertices.size();
        addTriangle(pos[q.x], pos[q.y], pos[q.z], color);
        if (smooth)
            for (int k = 0; k < 3; ++k) vertices[first + size_t(k)].normal = glm::normalize(nm * p[q[k]]);
    }
}

}  // namespace eng
