#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>

namespace eng {

// The engine's 3D conventions (shared with glTF, so models import as they are):
//   - right-handed, +Y up, one unit = one metre (or one tile), angles in radians
//   - counter-clockwise triangles face outward; models face +Z
//   - a 2D game's (x, y-down) is the ground plane: (x, y) -> (x, 0, y).
//     Keep floors' tops at or a hair under y = 0, so drawings on it show
//   - clip space is Vulkan's (depth 0..1, y down); the matrices here do the flip
//
// A camera orbiting `target`: at yaw 0 it stands to the +Z ("south") looking
// north, so world +X is screen right. `yaw` turns it counter-clockwise seen
// from above; `pitch` is how far it looks down (0 = level, pi/2 = top-down).
struct Camera3D {
    enum class Projection { Orthographic, Perspective };

    glm::vec3 target{0.0f};
    float yaw = 0.0f;
    float pitch = glm::radians(40.0f);
    Projection projection = Projection::Orthographic;
    // Orthographic: framebuffer pixels per world unit (measured across the view).
    float pixelsPerUnit = 48.0f;
    // Perspective: vertical field of view and the distance from the target.
    float fovY = glm::radians(45.0f);
    float distance = 20.0f;
    float nearPlane = 0.1f;
    // Perspective: the far plane. Orthographic: the depth range, centred on the target.
    float farPlane = 160.0f;

    // Classic diamond: a square tile's corners point up/down/left/right.
    static Camera3D isometric(glm::vec3 target, float pixelsPerUnit, float pitchDegrees = 38.0f) {
        Camera3D c;
        c.target = target;
        c.yaw = glm::radians(45.0f);
        c.pitch = glm::radians(pitchDegrees);
        c.pixelsPerUnit = pixelsPerUnit;
        return c;
    }

    bool orthographic() const { return projection == Projection::Orthographic; }
    glm::vec3 forward() const {
        return {-std::sin(yaw) * std::cos(pitch), -std::sin(pitch), -std::cos(yaw) * std::cos(pitch)};
    }
    glm::vec3 right() const { return {std::cos(yaw), 0.0f, -std::sin(yaw)}; }
    glm::vec3 up() const { return glm::cross(right(), forward()); }
    glm::vec3 eye() const { return target - forward() * (orthographic() ? farPlane * 0.5f : distance); }

    glm::mat4 view() const {
        glm::vec3 r = right(), u = up(), f = forward(), e = eye();
        glm::mat4 m(1.0f);
        m[0] = {r.x, u.x, -f.x, 0.0f};
        m[1] = {r.y, u.y, -f.y, 0.0f};
        m[2] = {r.z, u.z, -f.z, 0.0f};
        m[3] = {-glm::dot(r, e), -glm::dot(u, e), glm::dot(f, e), 1.0f};
        return m;
    }
    // `viewport` in framebuffer pixels.
    glm::mat4 proj(glm::vec2 viewport) const {
        glm::mat4 p;
        if (orthographic()) {
            glm::vec2 half = viewport * 0.5f / pixelsPerUnit;
            p = glm::orthoRH_ZO(-half.x, half.x, -half.y, half.y, 0.0f, farPlane);
        } else {
            p = glm::perspectiveRH_ZO(fovY, viewport.x / viewport.y, nearPlane, farPlane);
        }
        p[1][1] *= -1.0f;  // Vulkan's clip space is y-down
        return p;
    }
    glm::mat4 viewProj(glm::vec2 viewport) const { return proj(viewport) * view(); }

    // World -> framebuffer pixels. Behind a perspective camera: far off the screen.
    glm::vec2 project(glm::vec3 world, glm::vec2 viewport) const {
        glm::vec4 c = viewProj(viewport) * glm::vec4(world, 1.0f);
        if (c.w < 0.05f) return glm::vec2(-1e6f);
        return (glm::vec2(c) / c.w * 0.5f + 0.5f) * viewport;
    }
    // How far in front of the eye a point is, along the view.
    float depth(glm::vec3 world) const { return glm::dot(world - eye(), forward()); }
    struct Ray {
        glm::vec3 origin, dir;
    };
    Ray ray(glm::vec2 pixel, glm::vec2 viewport) const {
        glm::vec2 ndc = (pixel / viewport - 0.5f) * 2.0f;  // y down
        if (orthographic()) {
            glm::vec2 off = ndc * viewport * 0.5f / pixelsPerUnit;
            return {eye() + right() * off.x - up() * off.y, forward()};
        }
        float t = std::tan(fovY * 0.5f);
        return {eye(), glm::normalize(forward() + right() * (ndc.x * t * viewport.x / viewport.y) - up() * (ndc.y * t))};
    }
    // Where a pixel's ray meets the horizontal plane y = `height` (mouse aim).
    glm::vec3 pickGround(glm::vec2 pixel, glm::vec2 viewport, float height = 0.0f) const {
        Ray r = ray(pixel, viewport);
        float dy = std::abs(r.dir.y) < 1e-5f ? -1e-5f : r.dir.y;
        return r.origin + r.dir * ((height - r.origin.y) / dy);
    }
    // A screen direction (stick or WASD, y-down) as a ground direction (x, z).
    glm::vec2 screenToGroundDir(glm::vec2 d) const {
        return {d.x * std::cos(yaw) + d.y * std::sin(yaw), -d.x * std::sin(yaw) + d.y * std::cos(yaw)};
    }
};

}  // namespace eng
