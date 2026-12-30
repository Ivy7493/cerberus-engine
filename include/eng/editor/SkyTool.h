#pragma once

#include "eng/editor/ColorMixer.h"
#include "eng/editor/Game.h"
#include "eng/editor/Tool.h"

#include <optional>

namespace eng::editor {

// The light over the whole map: the sun, the sky, and fog. All of it is in the
// panel, but dragging on the map moves the sun.
class SkyTool final : public Tool {
public:
    explicit SkyTool(const Game& game) : m_game(game) {}

    const char* name() const override { return "Sky"; }
    void update(const Frame& frame) override;
    bool busy() const override { return m_editing; }
    void finish(MapDocument& document) override;
    void draw(Renderer3D&, const MapDocument&, const Camera3D&) override {}
    void panel(ui::Context& ui, MapDocument& document) override;
    std::vector<KeyHelp> keys() const override { return {{"Left mouse", "drag to move the sun"}}; }
    std::string status() const override { return ""; }

private:
    void change(MapDocument& document, const map::Sky& sky);

    const Game& m_game;
    ColorMixer m_mixer;
    int m_color = 0;  // which one the mixer is on
    bool m_editing = false, m_touched = false;
    std::optional<map::Sky> m_before;
    bool m_dragging = false;
    glm::vec2 m_mouse{0.0f};
};

}  // namespace eng::editor
