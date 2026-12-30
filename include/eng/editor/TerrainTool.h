#pragma once

#include "eng/editor/Tool.h"
#include "eng/map/Brush.h"
#include "eng/render3d/Renderer3D.h"

#include <optional>

namespace eng::editor {

// Sculpts the ground: raise, lower, smooth, flatten.
class TerrainTool final : public Tool {
public:
    map::Brush brush;

    const char* name() const override { return "Ground"; }
    void update(const Frame& frame) override;
    bool busy() const override { return m_stroke.active(); }
    void finish(MapDocument& document) override;
    void draw(Renderer3D& renderer, const MapDocument& document, const Camera3D& camera) override;
    void panel(ui::Context& ui, MapDocument& document) override;
    std::vector<KeyHelp> keys() const override;
    std::string status() const override;

private:
    map::Stroke m_stroke;
    map::BrushTool m_strokeTool = map::BrushTool::Raise;
    std::optional<glm::vec3> m_cursor;  // on the ground
    glm::vec3 m_lastRay[2]{};
    MeshId m_box = 0;
};

}  // namespace eng::editor
