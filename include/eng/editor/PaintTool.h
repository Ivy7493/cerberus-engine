#pragma once

#include "eng/editor/Game.h"
#include "eng/editor/Tool.h"
#include "eng/map/Brush.h"

#include <optional>

namespace eng::editor {

// Paints the ground, tile by tile: with the game's surfaces, or (TileLayer::Tag)
// with its kinds of tile. Plugged in once for each.
class PaintTool final : public Tool {
public:
    explicit PaintTool(const Game& game, map::TileLayer layer = map::TileLayer::Paint) : m_game(game), m_layer(layer) {}

    const char* name() const override { return m_layer == map::TileLayer::Paint ? "Paint" : "Tiles"; }
    void update(const Frame& frame) override;
    bool busy() const override { return m_stroke.active(); }
    void finish(MapDocument& document) override;
    void draw(Renderer3D&, const MapDocument&, const Camera3D&) override {}
    void overlay(Renderer2D& renderer, const MapDocument& document, const Camera3D& camera, glm::vec2 viewport) override;
    void panel(ui::Context& ui, MapDocument& document) override;
    std::vector<KeyHelp> keys() const override;
    std::string status() const override { return m_status; }

private:
    std::string label(uint8_t number) const;
    const std::vector<Surface>& choices() const { return m_layer == map::TileLayer::Paint ? m_game.surfaces : m_game.tileKinds; }

    const Game& m_game;
    map::TileLayer m_layer;
    size_t m_surface = 0;  // of choices()
    float m_radius = 1.5f;
    map::PaintStroke m_stroke;
    std::optional<glm::vec3> m_cursor;
    std::string m_status;
};

}  // namespace eng::editor
