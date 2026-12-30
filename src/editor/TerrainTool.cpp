#include "eng/editor/TerrainTool.h"

#include "eng/platform/Input.h"
#include "eng/ui/Ui.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <numbers>
#include <tuple>
#include <utility>

namespace eng::editor {

using namespace eng::map;

namespace {

constexpr BrushTool kTools[] = {BrushTool::Raise, BrushTool::Lower, BrushTool::Smooth, BrushTool::Flatten};
constexpr const char* kToolHelp[] = {
    "Hold the button to push the ground up.",
    "Hold the button to push the ground down.",
    "Hold the button to soften bumps and edges.",
    "Levels the ground to the height where you first press.",
};
constexpr glm::vec3 kToolColors[] = {{1.0f, 0.72f, 0.25f}, {0.35f, 0.7f, 1.0f}, {0.5f, 0.95f, 0.5f}, {0.95f, 0.55f, 0.95f}};

}  // namespace

void TerrainTool::update(const Frame& f) {
    const Input& in = f.input;
    if (f.keys) {
        for (int i = 0; i < 4; ++i)
            if (in.keyPressed(GLFW_KEY_1 + i) || in.keyPressed(GLFW_KEY_KP_1 + i)) brush.tool = kTools[i];
        float size = float(in.keyDown(GLFW_KEY_R)) - float(in.keyDown(GLFW_KEY_F));
        float strength = float(in.keyDown(GLFW_KEY_T)) - float(in.keyDown(GLFW_KEY_G));
        brush.radius *= std::exp(size * 1.3f * f.seconds);
        brush.strength += strength * 0.5f * f.seconds;
    }
    if (f.pointer && (in.keyDown(GLFW_KEY_LEFT_SHIFT) || in.keyDown(GLFW_KEY_RIGHT_SHIFT)))
        brush.radius *= std::pow(1.12f, in.scrollY() + in.scrollX());
    brush.radius = std::clamp(brush.radius, kMinBrushRadius, kMaxBrushRadius);
    brush.strength = std::clamp(brush.strength, 0.01f, 1.0f);

    // While the ground moves under a still cursor the brush stays put;
    // following the pick would walk it up the hill it's making.
    Camera3D::Ray ray = f.camera.ray({float(in.mouseX()), float(in.mouseY())}, f.viewport);
    bool moved = ray.origin != m_lastRay[0] || ray.dir != m_lastRay[1];
    m_lastRay[0] = ray.origin, m_lastRay[1] = ray.dir;
    if (!m_stroke.active() || moved) {
        auto hit = f.pointer || m_stroke.active() ? f.document.terrain().raycast(ray.origin, ray.dir) : std::nullopt;
        if (hit) m_cursor = hit->pos;
        else if (!m_stroke.active()) m_cursor.reset();
    }

    float seconds = f.seconds;
    if (!m_stroke.active() && f.pointer && m_cursor && in.mousePressed(GLFW_MOUSE_BUTTON_LEFT)) {
        m_strokeTool = brush.tool;
        m_stroke.begin(f.document.terrain(), brush.tool, m_cursor->x, m_cursor->z);
        seconds = 0.0f;
    }
    if (!m_stroke.active()) return;
    if (!in.mouseDown(GLFW_MOUSE_BUTTON_LEFT)) return finish(f.document);
    f.document.groundChanged(m_stroke.advance(f.document.terrain(), brush, m_cursor->x, m_cursor->z, seconds));
    m_cursor->y = f.document.terrain().sampleHeight(m_cursor->x, m_cursor->z);
}

void TerrainTool::finish(MapDocument& document) {
    if (!m_stroke.active()) return;
    auto edit = std::make_shared<const HeightEdit>(m_stroke.finish(document.terrain()));
    if (edit->empty()) return;
    document.history.push({brushName(m_strokeTool),
                           [&document, edit] { document.groundChanged(edit->undo(document.terrain())); },
                           [&document, edit] { document.groundChanged(edit->redo(document.terrain())); }, edit->bytes()});
}

void TerrainTool::draw(Renderer3D& r3d, const MapDocument& document, const Camera3D& camera) {
    if (!m_cursor) return;
    if (!m_box) {
        MeshData box;
        box.addBox(glm::mat4(1.0f), glm::vec3(1.0f), glm::vec4(1.0f));
        m_box = r3d.createMesh(box);
    }
    const Terrain& t = document.terrain();
    const float thick = std::max(0.03f, camera.depth(*m_cursor) * 0.0035f);
    const glm::vec3 color = kToolColors[int(m_stroke.active() ? m_strokeTool : brush.tool)];
    auto bar = [&](glm::vec3 a, glm::vec3 b, float width, float bright) {
        glm::vec3 along = b - a;
        float length = glm::length(along);
        if (length < 1e-5f) return;
        glm::vec3 x = along / length, z = glm::cross(x, glm::vec3(0, 1, 0));
        z = glm::dot(z, z) < 1e-6f ? glm::vec3(0, 0, 1) : glm::normalize(z);
        glm::mat4 m(1.0f);
        m[0] = glm::vec4(x * (length + width * 0.5f), 0.0f);
        m[1] = glm::vec4(glm::cross(z, x) * width, 0.0f);
        m[2] = glm::vec4(z * width, 0.0f);
        m[3] = glm::vec4((a + b) * 0.5f, 1.0f);
        r3d.draw(m_box, m, {.tint = {0, 0, 0, 1}, .emissive = color * bright, .outline = 0.0f, .castShadow = false});
    };
    // Drawn over the ground, bend by bend; the inner ring is where it's half as strong.
    const float half = brush.radius * std::sqrt(1.0f - std::sqrt(0.5f));
    for (auto [radius, width, bright] : {std::tuple{brush.radius, thick, 1.0f}, std::tuple{half, thick * 0.6f, 0.6f}}) {
        const int n = std::clamp(int(radius * 14.0f), 24, 160);
        auto at = [&](int i) {
            float a = 2.0f * std::numbers::pi_v<float> * float(i) / float(n);
            float x = m_cursor->x + std::cos(a) * radius, z = m_cursor->z + std::sin(a) * radius;
            return glm::vec3(x, t.sampleHeight(x, z) + 0.05f + width * 0.5f, z);
        };
        for (int i = 0; i < n; ++i) bar(at(i), at(i + 1), width, bright);
    }
    glm::vec3 middle = *m_cursor;
    bar(middle, middle + glm::vec3(0, thick * 8.0f, 0), thick, 1.0f);
}

void TerrainTool::panel(ui::Context& ui, MapDocument&) {
    const uint16_t gap = uint16_t(ui.px(6));
    for (int row = 0; row < 2; ++row)
        CLAY(CLAY_IDI("ground-tools", row), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = gap}}) {
            for (int i = row * 2; i < row * 2 + 2; ++i) {
                bool on = brush.tool == kTools[i];
                ui::ButtonOptions o;
                o.width = 158;
                if (on) o.color = ui.theme.accent, o.textColor = {0.08f, 0.06f, 0.04f, 1.0f};
                if (ui::button(CLAY_IDI("ground-tool", i), std::to_string(i + 1) + "  " + brushName(kTools[i]), o)) brush.tool = kTools[i];
            }
        }
    ui::text(kToolHelp[int(brush.tool)], {.small = true, .dim = true});
    float across = brush.radius * 2.0f, percent = brush.strength * 100.0f;
    ui::text("Size, in tiles across", {.small = true});
    if (ui::sliderFloat(CLAY_ID("ground-size"), "", across, 2.0f * kMinBrushRadius, 2.0f * kMaxBrushRadius, "%.1f")) brush.radius = across * 0.5f;
    ui::text("Strength", {.small = true});
    if (ui::sliderFloat(CLAY_ID("ground-strength"), "", percent, 1.0f, 100.0f, "%.0f%%")) brush.strength = percent * 0.01f;
}

std::vector<KeyHelp> TerrainTool::keys() const {
    return {{"Left mouse", "sculpt (hold and drag)"},
            {"1  2  3  4", "raise, lower, smooth, flatten"},
            {"R / F", "bigger / smaller brush"},
            {"Shift + wheel", "brush size"},
            {"T / G", "stronger / weaker"}};
}

std::string TerrainTool::status() const {
    if (!m_cursor) return "";
    char buf[96];
    std::snprintf(buf, sizeof buf, "Tile %d, %d     height %.2f", int(std::floor(m_cursor->x)), int(std::floor(m_cursor->z)), double(m_cursor->y));
    return buf;
}

}  // namespace eng::editor
