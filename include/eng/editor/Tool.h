#pragma once

#include "eng/editor/MapDocument.h"
#include "eng/render3d/Camera3D.h"

#include <glm/glm.hpp>

#include <string>
#include <vector>

namespace eng {
class Input;
class Renderer2D;
class Renderer3D;
namespace ui {
class Context;
}
}  // namespace eng

namespace eng::editor {

struct KeyHelp {
    std::string key, does;
};

// One way of working on the map (sculpting is TerrainTool). The Editor owns
// the camera, the panels' layout, files and undo; the tool in use gets the
// left mouse button, Shift + wheel, and the keys the Editor doesn't list.
class Tool {
public:
    struct Frame {
        MapDocument& document;
        const Input& input;
        const Camera3D& camera;
        glm::vec2 viewport;
        float seconds;
        bool pointer;  // the mouse is over the map, not over a panel
        bool keys;     // key presses are for us, not for a text field or a shortcut
        char command;  // the letter pressed with Ctrl, if the Editor has no use for it; 0 = none
    };

    virtual ~Tool() = default;
    virtual const char* name() const = 0;
    // Changes the document, pushing a History::Step per thing done.
    virtual void update(const Frame& frame) = 0;
    virtual bool busy() const = 0;                   // half-way through something: no undo or saving now
    virtual void finish(MapDocument& document) = 0;  // so end it here (a dialog opens)
    virtual void draw(Renderer3D& renderer, const MapDocument& document, const Camera3D& camera) = 0;  // inside the scene
    // Lines and marks over the finished picture, under the panels.
    virtual void overlay(Renderer2D&, const MapDocument&, const Camera3D&, glm::vec2 /*viewport*/) {}
    virtual void panel(ui::Context& ui, MapDocument& document) = 0;  // its settings, in the Editor's panel
    virtual std::vector<KeyHelp> keys() const = 0;  // for the on-screen list
    virtual std::string status() const = 0;         // what's under the cursor
};

}  // namespace eng::editor
