#pragma once

// Lines through the 3D world, drawn over the finished picture: always in
// sight, and as thick near as far.

#include "eng/map/Items.h"
#include "eng/render/DrawList.h"
#include "eng/render3d/Camera3D.h"

#include <cmath>
#include <optional>

namespace eng::editor {

class ScreenLines {
public:
    ScreenLines(Renderer2D& renderer, const Camera3D& camera, glm::vec2 viewport)
        : m_draw(renderer), m_camera(camera), m_viewport(viewport), m_viewProj(camera.viewProj(viewport)), m_scale(viewport.y / 1080.0f) {}

    // Where it is on the screen, if it's in front of the eye.
    std::optional<glm::vec2> at(glm::vec3 p) const {
        if (!m_camera.orthographic() && m_camera.depth(p) < m_camera.nearPlane) return std::nullopt;
        glm::vec4 c = m_viewProj * glm::vec4(p, 1.0f);
        return (glm::vec2(c) / c.w * 0.5f + 0.5f) * m_viewport;
    }
    void line(glm::vec3 a, glm::vec3 b, glm::vec4 color, float width = 2.0f) {
        if (!m_camera.orthographic()) {  // cut off what's behind the eye
            const float near = m_camera.nearPlane * 1.01f, da = m_camera.depth(a), db = m_camera.depth(b);
            if (da < near && db < near) return;
            if (da < near) a += (b - a) * ((near - da) / (db - da));
            else if (db < near) b += (a - b) * ((near - db) / (da - db));
        }
        auto p = at(a), q = at(b);
        if (!p || !q) return;
        const glm::vec2 lo = glm::min(*p, *q), hi = glm::max(*p, *q);
        if (hi.x < 0 || hi.y < 0 || lo.x > m_viewport.x || lo.y > m_viewport.y) return;
        m_draw.line(*p, *q, packColor(color), std::max(1.0f, width * m_scale));
    }
    void box(const map::SolidBox& b, glm::vec4 color, float width = 2.0f) {
        auto corner = [&](int i) { return b.toWorld(b.half * glm::vec3(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1)); };
        for (int i = 0; i < 8; ++i)
            for (int bit : {1, 2, 4})
                if (!(i & bit)) line(corner(i), corner(i | bit), color, width);
    }
    // Round `middle`, in the plane of two directions.
    void ring(glm::vec3 middle, glm::vec3 u, glm::vec3 v, float radius, glm::vec4 color, float width = 2.0f) {
        constexpr int kSides = 64;
        glm::vec3 last = middle + u * radius;
        for (int i = 1; i <= kSides; ++i) {
            const float a = 6.2831853f * float(i) / kSides;
            glm::vec3 next = middle + (u * std::cos(a) + v * std::sin(a)) * radius;
            line(last, next, color, width);
            last = next;
        }
    }
    void dot(glm::vec3 p, glm::vec4 color, float radius) {
        auto c = at(p);
        if (!c) return;
        m_draw.circleFilled(*c, (radius + 1.5f) * m_scale, packColor({0.05f, 0.04f, 0.03f, 0.9f}));
        m_draw.circleFilled(*c, radius * m_scale, packColor(color));
    }

private:
    DrawList m_draw;
    const Camera3D& m_camera;
    glm::vec2 m_viewport;
    glm::mat4 m_viewProj;
    float m_scale;
};

}  // namespace eng::editor
