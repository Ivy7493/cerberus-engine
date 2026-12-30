#include "eng/editor/PaintTool.h"

#include "ScreenLines.h"
#include "Sliders.h"
#include "eng/platform/Input.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <memory>

namespace eng::editor {

using namespace eng::map;

std::string PaintTool::label(uint8_t number) const {
    for (const Surface& s : choices())
        if (s.number == number) return s.label;
    return (m_layer == TileLayer::Paint ? "Surface " : "Tile kind ") + std::to_string(number) + ", which this game doesn't have";
}

void PaintTool::update(const Frame& f) {
    const Input& in = f.input;
    const size_t count = choices().size();
    if (f.keys) {
        for (int i = 0; i < 9 && size_t(i) < count; ++i)
            if (in.keyPressed(GLFW_KEY_1 + i) || in.keyPressed(GLFW_KEY_KP_1 + i)) m_surface = size_t(i);
        m_radius *= std::exp((float(in.keyDown(GLFW_KEY_R)) - float(in.keyDown(GLFW_KEY_F))) * 1.3f * f.seconds);
    }
    if (f.pointer && (in.keyDown(GLFW_KEY_LEFT_SHIFT) || in.keyDown(GLFW_KEY_RIGHT_SHIFT))) m_radius *= std::pow(1.12f, in.scrollY() + in.scrollX());
    m_radius = std::clamp(m_radius, kMinBrushRadius, kMaxBrushRadius);

    const Camera3D::Ray ray = f.camera.ray({float(in.mouseX()), float(in.mouseY())}, f.viewport);
    auto hit = f.pointer || m_stroke.active() ? f.document.terrain().raycast(ray.origin, ray.dir) : std::nullopt;
    if (hit) m_cursor = hit->pos;
    else if (!m_stroke.active()) m_cursor.reset();
    m_status.clear();
    if (m_cursor) {
        const int x = int(std::floor(m_cursor->x)), z = int(std::floor(m_cursor->z));
        m_status = "Tile " + std::to_string(x) + ", " + std::to_string(z) + "     " + label(m_layer == TileLayer::Paint ? f.document.terrain().paint(x, z) : f.document.terrain().tag(x, z));
    }

    if (!count) return;
    if (!m_stroke.active() && f.pointer && m_cursor && in.mousePressed(GLFW_MOUSE_BUTTON_LEFT)) m_stroke.begin(choices()[m_surface].number, m_layer);
    if (!m_stroke.active()) return;
    if (!in.mouseDown(GLFW_MOUSE_BUTTON_LEFT)) return finish(f.document);
    f.document.groundChanged(m_stroke.advance(f.document.terrain(), m_radius, m_cursor->x, m_cursor->z));
}

void PaintTool::finish(MapDocument& d) {
    if (!m_stroke.active()) return;
    auto edit = std::make_shared<const PaintEdit>(m_stroke.finish(d.terrain()));
    if (edit->empty()) return;
    d.history.push({name(), [&d, edit] { d.groundChanged(edit->undo(d.terrain())); }, [&d, edit] { d.groundChanged(edit->redo(d.terrain())); },
                    edit->bytes()});
}

void PaintTool::overlay(Renderer2D& r2d, const MapDocument& d, const Camera3D& camera, glm::vec2 viewport) {
    if (!m_cursor || choices().empty()) return;
    ScreenLines lines(r2d, camera, viewport);
    const Terrain& t = d.terrain();
    const glm::vec4 color(glm::mix(choices()[m_surface].color, glm::vec3(1.0f), 0.45f), 1.0f);
    auto at = [&](float x, float z) { return glm::vec3(x, t.sampleHeight(x, z) + 0.03f, z); };
    // The edge of the tiles it would paint.
    const int reach = int(std::ceil(m_radius)) + 1, cx = int(std::floor(m_cursor->x)), cz = int(std::floor(m_cursor->z));
    auto in = [&](int x, int z) { return PaintStroke::covers(m_radius, m_cursor->x, m_cursor->z, x, z); };
    auto edge = [&](int x0, int z0, int x1, int z1) {
        const float mx = float(x0 + x1) * 0.5f, mz = float(z0 + z1) * 0.5f;  // (the ground bends every half tile)
        lines.line(at(float(x0), float(z0)), at(mx, mz), color, 2.5f);
        lines.line(at(mx, mz), at(float(x1), float(z1)), color, 2.5f);
    };
    for (int z = cz - reach; z <= cz + reach; ++z)
        for (int x = cx - reach; x <= cx + reach; ++x) {
            if (in(x, z) != in(x - 1, z)) edge(x, z, x, z + 1);
            if (in(x, z) != in(x, z - 1)) edge(x, z, x + 1, z);
        }
}

void PaintTool::panel(ui::Context& ui, MapDocument&) {
    if (choices().empty()) return ui::text(m_layer == TileLayer::Paint ? "This game has no surfaces to paint with." : "This game has no kinds of tile.", {.small = true, .dim = true});
    for (size_t i = 0; i < choices().size(); ++i) {
        const Surface& s = choices()[i];
        CLAY(CLAY_IDI("paint-row", int(i)), {.layout = {.childGap = uint16_t(ui.px(8)), .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}}}) {
            CLAY(CLAY_IDI("paint-patch", int(i)), {.layout = {.sizing = {CLAY_SIZING_FIXED(ui.px(26)), CLAY_SIZING_FIXED(ui.px(26))}},
                                                   .backgroundColor = ui::color(glm::vec4(s.color, 1.0f)),
                                                   .cornerRadius = ui::radius(ui.px(4))}) {}
            if (ui::button(CLAY_IDI("paint-surface", int(i)), (i < 9 ? std::to_string(i + 1) + "  " : "") + s.label, choice(ui, i == m_surface, 200))) m_surface = i;
        }
    }
    ui::text("Hold the button and drag to paint.", {.small = true, .dim = true});
    float across = m_radius * 2.0f;
    ui::text("Size, in tiles across", {.small = true});
    if (ui::sliderFloat(CLAY_ID("paint-size"), "", across, 2.0f * kMinBrushRadius, 2.0f * kMaxBrushRadius, "%.1f")) m_radius = across * 0.5f;
}

std::vector<KeyHelp> PaintTool::keys() const {
    return {{"Left mouse", "paint (hold and drag)"}, {"1 to 9", "pick a surface"}, {"R / F", "bigger / smaller brush"}, {"Shift + wheel", "brush size"}};
}

}  // namespace eng::editor
