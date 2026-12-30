#include "eng/editor/SkyTool.h"

#include "Sliders.h"
#include "eng/platform/Input.h"

#include <GLFW/glfw3.h>

#include <algorithm>

namespace eng::editor {

using namespace eng::map;

namespace {

struct Color {
    const char *name, *help;
    glm::ivec3 Sky::*value;
};
constexpr Color kColors[] = {
    {"Sun", "The sun's own light.", &Sky::sunColor},
    {"Sky", "The sky behind everything. Fog fades to it.", &Sky::sky},
    {"From above", "The soft light in the shade, on what faces up.", &Sky::above},
    {"From below", "The soft light in the shade, on what faces down.", &Sky::below},
};

}  // namespace

void SkyTool::change(MapDocument& d, const Sky& sky) {
    if (!m_editing) m_before = d.sky(), m_editing = true;
    m_touched = true;
    d.setSky(sky);
}

void SkyTool::finish(MapDocument& d) {
    m_dragging = false;
    if (!m_editing) return;
    m_editing = false;
    d.commitSky("Sky", m_before);
}

void SkyTool::update(const Frame& f) {
    const bool down = f.input.mouseDown(GLFW_MOUSE_BUTTON_LEFT);
    if (m_editing && !m_touched && !down) finish(f.document);
    m_touched = false;
    const glm::vec2 mouse{float(f.input.mouseX()), float(f.input.mouseY())}, by = mouse - m_mouse;
    m_mouse = mouse;
    if (f.pointer && f.input.mousePressed(GLFW_MOUSE_BUTTON_LEFT)) m_dragging = true;
    else if (m_dragging && down && by != glm::vec2(0.0f)) {
        Sky s = f.document.sky().value_or(skyOf(m_game.environment));
        s.sunTurn = wrapTurn(s.sunTurn + toThousandths(by.x * 0.25f));
        s.sunHeight = std::clamp(s.sunHeight - toThousandths(by.y * 0.15f), kThousand, 90 * kThousand);
        change(f.document, s);
    }
    m_dragging &= down;
}

void SkyTool::panel(ui::Context& ui, MapDocument& d) {
    Sky s = d.sky().value_or(skyOf(m_game.environment));
    const Sky was = s;
    if (slider(CLAY_ID("sky-turn"), "Where the sun stands", s.sunTurn, 0.0f, 359.0f, "%.0f°")) s.sunTurn = wrapTurn(s.sunTurn);
    slider(CLAY_ID("sky-height"), "How high the sun is", s.sunHeight, 1.0f, 90.0f, "%.0f°");
    slider(CLAY_ID("sky-strength"), "How strong the sun is", s.sunStrength, 0.0f, 3.0f, "%.2f");

    ui::text("Colours", {.small = true, .dim = true});
    for (int row = 0; row < int(std::size(kColors)); row += 2)
        CLAY(CLAY_IDI("sky-colors", row), {.layout = {.childGap = uint16_t(ui.px(6))}}) {
            for (int i = row; i < row + 2; ++i)
                if (ui::button(CLAY_IDI("sky-color", i), kColors[i].name, choice(ui, i == m_color, 158))) m_color = i;
        }
    ui::text(kColors[m_color].help, {.small = true, .dim = true});
    m_mixer.sliders(ui, s.*kColors[m_color].value);

    bool fog = s.fogEnd > 0, mist = s.mistDepth > 0;
    if (ui::checkbox(CLAY_ID("sky-fog"), "Fog in the distance", fog)) s.fogStart = fog ? 20 * kThousand : 0, s.fogEnd = fog ? 90 * kThousand : 0;
    if (fog && s.fogEnd > 0) {
        if (slider(CLAY_ID("sky-fog-start"), "Starts this many tiles away", s.fogStart, 0.0f, 200.0f, "%.0f")) s.fogEnd = std::max(s.fogEnd, s.fogStart + kThousand);
        if (slider(CLAY_ID("sky-fog-end"), "Hides everything from here on", s.fogEnd, 1.0f, 400.0f, "%.0f")) s.fogStart = std::min(s.fogStart, std::max(0, s.fogEnd - kThousand));
    }
    if (ui::checkbox(CLAY_ID("sky-mist"), "Mist in low places", mist)) s.mistTop = 0, s.mistDepth = mist ? 4 * kThousand : 0;
    if (mist && s.mistDepth > 0) {
        slider(CLAY_ID("sky-mist-top"), "Lies below height", s.mistTop, -20.0f, 20.0f, "%.1f");
        if (slider(CLAY_ID("sky-mist-depth"), "Hides everything this far down", s.mistDepth, 0.5f, 30.0f, "%.1f")) s.mistDepth = std::max(1, s.mistDepth);
    }
    if (!(s == was)) change(d, s);
    if (ui::button(CLAY_ID("sky-usual"), "Back to the usual", {.disabled = !d.sky(), .small = true})) {
        finish(d);
        const auto before = d.sky();
        d.setSky(std::nullopt);
        d.commitSky("Usual sky", before);
    }
}

}  // namespace eng::editor
