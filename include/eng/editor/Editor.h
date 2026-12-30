#pragma once

// eng::editor: an in-engine editor for a game's maps. The Editor is the
// shell: camera, panels, files, undo, shortcuts, warnings. What you do to the
// map is a Tool plugged into it; TerrainTool is the first.
//
//   editor::Editor ed({.mapsFolder = "maps", .game = {.kinds = ..., .surfaces = ..., .environment = ...}});
//   editor::TerrainTool ground;
//   editor::ItemTool objects(ed.game(), editor::ItemTool::Work::Objects);
//   ed.addTool(ground);  ed.addTool(objects);
//   ed.document().opened = ...; ed.document().chunksChanged = ...;  // keep your drawing up to date
//   each frame, after Renderer2D::beginFrame():
//     ui.begin(input, dt, ed.wantsNavigation());
//     ed.update(ui, dt);
//     r3d.begin(ed.camera(), ed.environment(), style);  ...draw the ground...  ed.draw(r3d);  r3d.end();
//     ed.panels(ui);
//     ui.end();
//   when the window is asked to close: ed.requestClose(); quit once ed.closed().
//
// Hooks later steps will need, not here yet: names for tags, map checks, and
// "play from here".

#include "eng/editor/Game.h"
#include "eng/editor/MapDocument.h"
#include "eng/editor/Tool.h"
#include "eng/render3d/Camera3D.h"

#include <filesystem>
#include <string>
#include <vector>

namespace eng::editor {

struct EditorOptions {
    std::filesystem::path mapsFolder = "maps";  // where new maps go, and what the start screen lists
    map::BaseGround base;                       // the game's own ground, if maps are changes to it
    Game game;
    float autosaveSeconds = 30.0f;
};

class Editor {
public:
    explicit Editor(EditorOptions options = {});
    Editor(const Editor&) = delete;  // tools point at its game
    Editor& operator=(const Editor&) = delete;
    void addTool(Tool& tool) { m_tools.push_back(&tool); }  // must outlive this

    MapDocument& document() { return m_document; }
    const Camera3D& camera() const { return m_camera; }
    const Game& game() const { return m_options.game; }  // stays where it is
    Environment3D environment() const;                    // the map's sky, or the game's usual light

    // Starts on the screen for picking or making a map; these skip it.
    // Failures are shown to the person, as well as returned.
    bool open(const std::filesystem::path& folder);
    bool create(const std::filesystem::path& folder, int tilesWide, int tilesDeep);

    bool wantsNavigation() const { return m_dialog != Dialog::None; }  // for ui::Context::begin
    void update(ui::Context& ui, float seconds);
    void draw(Renderer3D& renderer);  // the map's items, and the tool in use
    void panels(ui::Context& ui);

    void requestClose();  // asks first if there's unsaved work
    bool closed() const { return m_closed; }
    std::string windowTitle() const;

private:
    enum class Dialog { None, Start, SaveAs, Unsaved, Restore, Message };
    enum class Leaving { ToStart, Close };

    Tool* tool() const { return m_tool < m_tools.size() ? m_tools[m_tool] : nullptr; }
    void show(Dialog d);
    void message(std::string title, const map::MapErrors& errors);
    void leave(Leaving to);
    void left();
    bool save();
    void undo(bool redo);
    char shortcuts(const Input& in);  // a letter it had no use for
    void moveCamera(const Input& in, glm::vec2 viewport, float seconds, bool pointer, bool keys);
    void wholeMap();
    void mainPanel(ui::Context& ui);
    void keysPanel(ui::Context& ui);
    void statusBar(ui::Context& ui);
    void dialog(ui::Context& ui);
    void startDialog(ui::Context& ui);
    void say(std::string text) { m_status = std::move(text), m_statusAge = 0.0f; }

    EditorOptions m_options;
    MapDocument m_document;
    std::vector<Tool*> m_tools;
    size_t m_tool = 0;
    MeshId m_unknown = 0;  // stands in for kinds the game doesn't have

    Camera3D m_camera;
    glm::vec2 m_mouse{0.0f};
    bool m_turning = false, m_sliding = false;

    Dialog m_dialog = Dialog::None;
    bool m_dialogNew = false;  // first frame of it
    Leaving m_leaving = Leaving::ToStart;
    std::vector<std::string> m_maps;  // on the start screen
    std::string m_name, m_problem;
    int m_size = 1;
    std::string m_messageTitle;
    std::vector<std::string> m_messageLines;

    std::string m_status;
    float m_statusAge = 0.0f;
    bool m_showKeys = true;
    bool m_closed = false;
};

}  // namespace eng::editor
