#pragma once

#include "eng/editor/Game.h"
#include "eng/editor/Tool.h"
#include "eng/map/Brush.h"

#include <optional>

namespace eng::editor {

// Paints the ground, tile by tile, with the game's surfaces.
class PaintTool final : public Tool {
public:
    explicit PaintTool(const Game& game) : m_game(game) {}

    const char* name() const override { return "Paint"; }
    void update(const Frame& frame) override;
    bool busy() const override { return m_stroke.active(); }
    void finish(MapDocument& document) override;
    void draw(Renderer3D&, const MapDocument&, const Camera3D&) override {}
    void overlay(Renderer2D& renderer, const MapDocument& document, const Camera3D& camera, glm::vec2 viewport) override;
    void panel(ui::Context& ui, MapDocument& document) override;
    std::vector<KeyHelp> keys() const override;
    std::string status() const override { return m_status; }

private:
    std::string label(uint8_t surface) const;

    const Game& m_game;
    size_t m_surface = 0;  // of the game's
    float m_radius = 1.5f;
    map::PaintStroke m_stroke;
    std::optional<glm::vec3> m_cursor;
    std::string m_status;
};

}  // namespace eng::editor
