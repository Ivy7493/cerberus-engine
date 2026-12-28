#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace eng {

// The one vertex format every 3D pipeline uses. `color` is sRGB, multiplied
// with the texture and the instance's tint.
struct Vertex3D {
    glm::vec3 pos{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 uv{0.0f};
    glm::u8vec4 color{255};
};

// Triangles on the CPU: what loaders and generators produce and
// Renderer3D::createMesh uploads. The add*() builders append (so one mesh can
// hold a whole prop or terrain chunk), are flat-shaded unless noted, and take
// a transform and an sRGB color.
struct MeshData {
    std::vector<Vertex3D> vertices;
    std::vector<uint32_t> indices;

    bool empty() const { return indices.empty(); }
    void clear() {
        vertices.clear();
        indices.clear();
    }
    void append(const MeshData& other, const glm::mat4& transform = glm::mat4(1.0f));

    // Corners counter-clockwise seen from the front.
    void addTriangle(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec4 color);
    void addQuad(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec4 color, glm::vec4 uv = {0, 0, 1, 1});
    // Centred on the transform's origin, `size` along each axis.
    void addBox(const glm::mat4& transform, glm::vec3 size, glm::vec4 color);
    // Standing on y = 0 of the transform. radiusTop 0 = a cone.
    void addCylinder(const glm::mat4& transform, float radiusBottom, float radiusTop, float height, int sides,
                     glm::vec4 color, bool smooth = false);
    // An icosphere; `jitter` (0..1 of the radius) pushes corners about for
    // rocks and foliage, the same way for the same seed.
    void addSphere(const glm::mat4& transform, float radius, int subdivisions, glm::vec4 color, bool smooth = false,
                   float jitter = 0.0f, uint32_t seed = 0);
};

}  // namespace eng
