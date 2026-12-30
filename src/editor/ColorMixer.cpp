#include "eng/editor/ColorMixer.h"

#include "eng/ui/Ui.h"

#include <algorithm>
#include <cmath>

namespace eng::editor {

namespace {

glm::vec3 toRgb(glm::vec3 hsv) {
    auto channel = [&](float shift) {
        float k = std::fmod(shift + hsv.x * 6.0f, 6.0f);
        return hsv.z * (1.0f - hsv.y * std::clamp(std::min(k, 4.0f - k), 0.0f, 1.0f));
    };
    return {channel(5.0f), channel(3.0f), channel(1.0f)};
}

glm::vec3 toHsv(glm::vec3 c, float greyHue) {
    const float hi = std::max({c.r, c.g, c.b}), lo = std::min({c.r, c.g, c.b}), d = hi - lo;
    if (d <= 0.0f) return {greyHue, 0.0f, hi};
    float h = hi == c.r ? (c.g - c.b) / d : hi == c.g ? 2.0f + (c.b - c.r) / d : 4.0f + (c.r - c.g) / d;
    return {std::fmod(h / 6.0f + 1.0f, 1.0f), d / hi, hi};
}

}  // namespace

bool ColorMixer::sliders(ui::Context& ui, glm::ivec3& color) {
    if (color != m_of) m_hsv = toHsv(glm::vec3(color) / 255.0f, m_hsv.x), m_of = color;
    CLAY(CLAY_ID("color-patch"), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui.px(22))}},
                                  .backgroundColor = ui::color(glm::vec4(glm::vec3(color) / 255.0f, 1.0f)),
                                  .cornerRadius = ui::radius(ui.px(4))}) {}
    bool changed = false;
    float hue = m_hsv.x * 360.0f, rich = m_hsv.y * 100.0f, bright = m_hsv.z * 100.0f;
    ui::text("Colour", {.small = true});
    changed |= ui::sliderFloat(CLAY_ID("color-hue"), "", hue, 0.0f, 359.0f, "%.0f°");
    ui::text("Richness", {.small = true});
    changed |= ui::sliderFloat(CLAY_ID("color-rich"), "", rich, 0.0f, 100.0f, "%.0f%%");
    ui::text("Brightness", {.small = true});
    changed |= ui::sliderFloat(CLAY_ID("color-bright"), "", bright, 0.0f, 100.0f, "%.0f%%");
    if (!changed) return false;
    m_hsv = {hue / 360.0f, rich / 100.0f, bright / 100.0f};
    m_of = glm::ivec3(glm::clamp(toRgb(m_hsv), 0.0f, 1.0f) * 255.0f + 0.5f);
    if (m_of == color) return false;
    color = m_of;
    return true;
}

}  // namespace eng::editor
