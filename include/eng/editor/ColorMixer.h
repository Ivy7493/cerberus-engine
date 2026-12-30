#pragma once

#include <glm/glm.hpp>

namespace eng::ui {
class Context;
}

namespace eng::editor {

// Three sliders and a patch of the colour they make. It remembers the hue
// while the colour is a grey, which has none.
class ColorMixer {
public:
    bool sliders(ui::Context& ui, glm::ivec3& color);  // sRGB, 0..255; true when it changed

private:
    glm::vec3 m_hsv{0.0f};  // each 0..1
    glm::ivec3 m_of{-1};    // the colour that is
};

}  // namespace eng::editor
