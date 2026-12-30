#pragma once

#include "eng/editor/ColorMixer.h"
#include "eng/editor/Game.h"
#include "eng/editor/Tool.h"

#include <optional>
#include <string>
#include <vector>

namespace eng::editor {

// Puts things on the map and rearranges them. One class, plugged in once for
// each kind of work, since picking, moving, copying and undo are the same:
//   Objects    the game's kinds of object
//   Collision  blockers, and the boxes of a chosen object
//   Lights     point lights
class ItemTool final : public Tool {
public:
    enum class Work { Objects, Collision, Lights };
    ItemTool(const Game& game, Work work) : m_game(game), m_work(work) {}

    const char* name() const override;
    void update(const Frame& frame) override;
    bool busy() const override { return m_edit.has_value(); }
    void finish(MapDocument& document) override;
    void draw(Renderer3D& renderer, const MapDocument& document, const Camera3D& camera) override;
    void overlay(Renderer2D& renderer, const MapDocument& document, const Camera3D& camera, glm::vec2 viewport) override;
    void panel(ui::Context& ui, MapDocument& document) override;
    std::vector<KeyHelp> keys() const override;
    std::string status() const override { return m_status; }

private:
    struct Pick {
        map::ItemId id = 0;
        int box = -1;  // of an object's, in Work::Collision
        bool operator==(const Pick&) const = default;
    };
    // What's being done to the chosen things since the button (or key) went
    // down: always worked out afresh from how they were, so nothing drifts.
    struct Edit {
        std::string label;
        ItemsBefore before;
        glm::vec3 middle{0.0f};
        glm::vec3 move{0.0f};
        int turn = 0;
        float grow = 1.0f;
    };
    struct Drag {
        enum class Kind { None, Move, Face } kind = Kind::None;
        glm::vec2 pressed{0.0f};
        glm::vec3 from{0.0f};  // Move: where it was grabbed. Face: the middle of it
        glm::vec3 start{0.0f};  // Move: where the thing grabbed was
        int axis = 0, side = 1;  // Face
        map::SolidBox box;
        bool moved = false;
    };

    bool mine(const map::Item& item) const;
    const std::vector<map::Box>& boxesOf(const map::Item& item) const;
    map::SolidBox outline(const map::Item& item, const map::Terrain& ground) const;
    Pick pick(const MapDocument& document, const Camera3D::Ray& ray, float groundDistance) const;
    const map::Item* chosen(const MapDocument& document) const;  // when it's just one
    bool objectBoxes(const MapDocument& document) const;         // a chosen object, in Work::Collision
    std::optional<map::SolidBox> resizable(const MapDocument& document) const;

    void choose(const MapDocument& document, Pick what, bool several);
    void prune(const MapDocument& document);
    void begin(MapDocument& document, const std::string& label);
    void apply(MapDocument& document);
    void dragMove(MapDocument& document, const Camera3D::Ray& ray);
    void dragFace(MapDocument& document, const Camera3D::Ray& ray);
    struct Nudge {
        int turn = 0;
        float grow = 1.0f, lift = 0.0f;
    };
    Nudge nudge(const Frame& frame) const;  // what the keys ask for
    void placing(const Frame& frame);
    void place(MapDocument& document);
    void startPlacing(std::string kind);
    void stopPlacing();
    void copy(const MapDocument& document);
    void paste(MapDocument& document, glm::vec3 at);
    void copyBeside(MapDocument& document);
    void erase(MapDocument& document);
    void onGround(MapDocument& document);
    void kindsPanel(ui::Context& ui);
    void chosenPanel(ui::Context& ui, MapDocument& document);
    void boxesPanel(ui::Context& ui, MapDocument& document);
    void lightPanel(ui::Context& ui, MapDocument& document);
    void makeMeshes(Renderer3D& renderer);
    std::string label(const map::Item& item) const;

    const Game& m_game;
    Work m_work;
    std::vector<map::ItemId> m_chosen;
    int m_box = -1;  // of the chosen object's
    std::optional<map::Item> m_placing;  // follows the cursor until it's put down
    map::ItemId m_placed = 0;            // the last put down
    std::vector<map::Item> m_copied;
    std::optional<Edit> m_edit;
    bool m_touched = false;  // the edit went on this frame
    Drag m_drag;
    Pick m_hover;
    std::optional<glm::vec3> m_cursor;  // on the ground
    std::string m_status;
    ColorMixer m_mixer;
    MeshId m_cube = 0, m_ball = 0;
};

}  // namespace eng::editor
