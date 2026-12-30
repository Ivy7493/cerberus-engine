#include "eng/editor/Editor.h"

#include "Sliders.h"
#include "eng/platform/Input.h"
#include "eng/render3d/Renderer3D.h"
#include "eng/ui/Ui.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace eng::editor {

using namespace eng::map;

namespace {

struct MapSize {
    const char* name;
    int chunks;
};
constexpr MapSize kSizes[] = {{"Small  64 x 64", 4}, {"Medium  128 x 128", 8}, {"Large  256 x 256", 16}};
constexpr size_t kMaxNameBytes = 48;

const std::vector<KeyHelp> kShellKeys = {
    {"W A S D", "move the camera"},   {"Right mouse", "drag to look around"}, {"Q / E", "turn"},
    {"Mouse wheel", "closer / further"}, {"Middle mouse", "drag the map"},     {"Home", "see the whole map"},
    {"Ctrl + Z", "undo"},             {"Ctrl + Y", "redo"},                 {"Ctrl + S", "save"},
    {"F1", "show or hide this list"},
};

bool ctrlDown(const Input& in) {
    return in.keyDown(GLFW_KEY_LEFT_CONTROL) || in.keyDown(GLFW_KEY_RIGHT_CONTROL) || in.keyDown(GLFW_KEY_LEFT_SUPER) ||
           in.keyDown(GLFW_KEY_RIGHT_SUPER);
}

// The letter pressed, as the keyboard says: GLFW's codes are US positions, and
// Ctrl+Z should be where the keyboard has its Z. 0 = none.
char letterPressed(const Input& in) {
    for (int key = GLFW_KEY_A; key <= GLFW_KEY_Z; ++key)
        if (in.keyPressed(key)) {
            const char* name = glfwGetKeyName(key, 0);
            char typed = name && name[0] && !name[1] ? name[0] : char(0);
            return typed >= 'a' && typed <= 'z' ? typed : char('a' + (key - GLFW_KEY_A));
        }
    return 0;
}

// "My Map" -> "my-map": names stay the same on Windows and Linux.
std::string asMapName(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if (c == ' ') c = '-';
    }
    return s;
}

}  // namespace

Editor::Editor(EditorOptions options)
    : m_options(std::move(options)), m_document(m_options.base, m_options.autosaveSeconds) {
    m_camera.projection = Camera3D::Projection::Perspective;
    m_camera.yaw = 0.5f;
    m_camera.pitch = glm::radians(42.0f);
    m_camera.farPlane = 900.0f;
    show(Dialog::Start);
}

// ── Files ───────────────────────────────────────────────────────────────────

void Editor::show(Dialog d) {
    if (d != Dialog::None && tool()) tool()->finish(m_document);
    m_dialog = d;
    m_dialogNew = true;
    m_problem.clear();
    if (d == Dialog::SaveAs) m_name = m_document.name() + "-copy";
    if (d != Dialog::Start) return;
    m_name.clear();
    m_maps.clear();
    std::error_code ec;
    for (fs::directory_iterator it(m_options.mapsFolder, ec), end; !ec && it != end; it.increment(ec))
        if (MapFolder::isMap(it->path())) m_maps.push_back(pathText(it->path().filename()));
    std::sort(m_maps.begin(), m_maps.end());
}

void Editor::message(std::string title, const MapErrors& errors) {
    m_messageTitle = std::move(title);
    m_messageLines.clear();
    for (const auto& e : errors) m_messageLines.push_back(e.text());
    show(Dialog::Message);
}

bool Editor::open(const fs::path& folder) {
    MapErrors errors;
    if (!m_document.open(folder, errors)) {
        message("This map can't be opened", errors);
        return false;
    }
    wholeMap();
    say("Opened " + pathText(m_document.path()));
    show(m_document.hasAutosave() ? Dialog::Restore : Dialog::None);
    return true;
}

bool Editor::create(const fs::path& folder, int tilesWide, int tilesDeep) {
    int w = (tilesWide + kChunkTiles - 1) / kChunkTiles, d = (tilesDeep + kChunkTiles - 1) / kChunkTiles;
    MapErrors errors;
    if (!m_document.create(folder, {{-w / 2, -d / 2}, w, d}, errors)) {
        message("The map couldn't be made", errors);
        return false;
    }
    wholeMap();
    say("Made " + pathText(m_document.path()));
    show(Dialog::None);
    return true;
}

bool Editor::save() {
    MapErrors errors;
    if (!m_document.save(errors)) {
        errors.push_back({"", 0, "To keep your work, use \"Save as\" to put it in a new map."});
        message("The map wasn't saved", errors);
        return false;
    }
    say("Saved to " + pathText(m_document.path()));
    return true;
}

void Editor::leave(Leaving to) {
    m_leaving = to;
    if (tool()) tool()->finish(m_document);
    if (m_document.isOpen() && m_document.unsaved()) show(Dialog::Unsaved);
    else left();
}
void Editor::left() {
    if (m_leaving == Leaving::Close) m_closed = true;
    else show(Dialog::Start);
}
void Editor::requestClose() { leave(Leaving::Close); }

std::string Editor::windowTitle() const {
    if (!m_document.isOpen()) return "Map editor";
    return m_document.name() + (m_document.unsaved() ? "* (unsaved) - Map editor" : " - Map editor");
}

void Editor::undo(bool redo) {
    if (tool() && tool()->busy()) return;
    const History::Step* s = redo ? m_document.history.redo() : m_document.history.undo();
    say(s ? (redo ? "Redone: " : "Undone: ") + s->label : redo ? "Nothing to redo" : "Nothing to undo");
}

// ── Each frame ──────────────────────────────────────────────────────────────

char Editor::shortcuts(const Input& in) {
    if (in.keyPressed(GLFW_KEY_F1)) m_showKeys = !m_showKeys;
    if (in.keyPressed(GLFW_KEY_HOME)) wholeMap();
    if (!ctrlDown(in) || (tool() && tool()->busy())) return 0;
    bool shift = in.keyDown(GLFW_KEY_LEFT_SHIFT) || in.keyDown(GLFW_KEY_RIGHT_SHIFT);
    const char letter = letterPressed(in);
    if (letter == 'z') undo(shift);
    else if (letter == 'y') undo(true);
    else if (letter == 's') save();
    else return letter;
    return 0;
}

void Editor::wholeMap() {
    PointRect p = m_document.terrain().points();
    float w = float(p.x1 - p.x0 + 1) / kTilePoints, d = float(p.z1 - p.z0 + 1) / kTilePoints;
    m_camera.target = {float(p.x0) / kTilePoints + w * 0.5f, 0.0f, float(p.z0) / kTilePoints + d * 0.5f};
    m_camera.target.y = m_document.terrain().sampleHeight(m_camera.target.x, m_camera.target.z);
    m_camera.pitch = glm::radians(42.0f);
    m_camera.distance = std::max(w, d) * 1.15f;
}

void Editor::moveCamera(const Input& in, glm::vec2 viewport, float seconds, bool pointer, bool keys) {
    glm::vec2 mouse{float(in.mouseX()), float(in.mouseY())}, drag = mouse - m_mouse;
    m_mouse = mouse;
    if (pointer && in.mousePressed(GLFW_MOUSE_BUTTON_RIGHT)) m_turning = true;
    if (pointer && in.mousePressed(GLFW_MOUSE_BUTTON_MIDDLE)) m_sliding = true;
    m_turning &= in.mouseDown(GLFW_MOUSE_BUTTON_RIGHT);
    m_sliding &= in.mouseDown(GLFW_MOUSE_BUTTON_MIDDLE);

    Camera3D& c = m_camera;
    glm::vec2 slide{0.0f};
    if (m_turning) {
        c.yaw -= drag.x * 0.006f;
        c.pitch += drag.y * 0.006f;
    }
    if (m_sliding) slide -= drag * (2.0f * std::tan(c.fovY * 0.5f) * c.distance / viewport.y);
    if (pointer && !in.keyDown(GLFW_KEY_LEFT_SHIFT) && !in.keyDown(GLFW_KEY_RIGHT_SHIFT)) c.distance *= std::pow(0.88f, in.scrollY());
    if (keys) {
        auto axis = [&](int plus, int plus2, int minus, int minus2) {
            return float(in.keyDown(plus) || in.keyDown(plus2)) - float(in.keyDown(minus) || in.keyDown(minus2));
        };
        glm::vec2 move{axis(GLFW_KEY_D, GLFW_KEY_RIGHT, GLFW_KEY_A, GLFW_KEY_LEFT), axis(GLFW_KEY_S, GLFW_KEY_DOWN, GLFW_KEY_W, GLFW_KEY_UP)};
        if (glm::dot(move, move) > 1.0f) move = glm::normalize(move);
        slide += move * std::max(8.0f, c.distance) * 0.9f * seconds;
        c.yaw += (float(in.keyDown(GLFW_KEY_E)) - float(in.keyDown(GLFW_KEY_Q))) * 1.6f * seconds;
    }
    const Terrain& t = m_document.terrain();
    PointRect p = t.points();
    glm::vec2 by = c.screenToGroundDir(slide);
    c.target.x = std::clamp(c.target.x + by.x, float(p.x0) / kTilePoints, float(p.x1 + 1) / kTilePoints);
    c.target.z = std::clamp(c.target.z + by.y, float(p.z0) / kTilePoints, float(p.z1 + 1) / kTilePoints);
    c.distance = std::clamp(c.distance, 3.0f, 500.0f);
    c.pitch = std::clamp(c.pitch, glm::radians(4.0f), glm::radians(89.0f));
    // It rides over the hills (not while one is being made under it)...
    if (!tool() || !tool()->busy())
        c.target.y += (t.sampleHeight(c.target.x, c.target.z) - c.target.y) * (1.0f - std::exp(-8.0f * seconds));
    // ...and never goes under them.
    for (int i = 0; i < 90 && c.pitch < glm::radians(88.0f); ++i) {
        glm::vec3 eye = c.eye();
        if (eye.y > t.sampleHeight(eye.x, eye.z) + 0.7f) break;
        c.pitch += glm::radians(1.0f);
    }
}

void Editor::update(ui::Context& ui, float seconds) {
    const Input& in = ui.input();
    seconds = std::min(seconds, 0.25f);
    m_statusAge += seconds;
    if (!m_document.isOpen()) {
        m_mouse = {float(in.mouseX()), float(in.mouseY())};
        return;
    }
    const glm::vec2 viewport = ui.renderer().screenSize();
    const bool blocked = m_dialog != Dialog::None;
    const bool dragging = ui.wantsMouse() && in.mouseDown(GLFW_MOUSE_BUTTON_LEFT) && !(tool() && tool()->busy());  // a slider
    const bool pointer = !blocked && !dragging && !ui.isHovered(CLAY_ID("editor-main")) && !ui.isHovered(CLAY_ID("editor-keys"));
    const char command = blocked || ui.wantsKeyboard() ? char(0) : shortcuts(in);
    const bool keys = m_dialog == Dialog::None && !ctrlDown(in) && !ui.wantsKeyboard();
    moveCamera(in, viewport, seconds, pointer, keys);
    if (m_dialog == Dialog::None && tool()) tool()->update({m_document, in, m_camera, viewport, seconds, pointer, keys, command});

    MapErrors errors;
    if (m_document.tick(seconds, tool() && tool()->busy(), errors)) say("Autosaved a spare copy (the map itself is still unsaved)");
    if (!errors.empty()) say("Autosave failed: " + errors[0].text());
}

Environment3D Editor::environment() const {
    Environment3D e = m_document.sky() ? withSky(m_options.game.environment, *m_document.sky()) : m_options.game.environment;
    // As seen by someone standing where you're looking: from the editor's own
    // height the fog would hide the whole map.
    if (e.farFogEnd > 0.0f) e.farFogStart += m_camera.distance, e.farFogEnd += m_camera.distance;
    e.shadowRadius = std::clamp(m_camera.distance * 1.2f, 20.0f, 160.0f);
    return e;
}

void Editor::draw(Renderer3D& renderer) {
    if (!m_document.isOpen()) return;
    if (!m_unknown) {
        MeshData box;
        box.addBox(glm::translate(glm::mat4(1.0f), {0, 0.5f, 0}), glm::vec3(1.0f), {1.0f, 0.2f, 0.75f, 1.0f});
        m_unknown = renderer.createMesh(box);
    }
    drawItems(renderer, m_document.items(), m_document.terrain(), m_options.game, m_unknown);
    if (m_dialog == Dialog::None && tool()) tool()->draw(renderer, m_document, m_camera);
}

// ── Panels ──────────────────────────────────────────────────────────────────

void Editor::panels(ui::Context& ui) {
    if (m_document.isOpen()) {
        if (tool() && m_dialog == Dialog::None) tool()->overlay(ui.renderer(), m_document, m_camera, ui.renderer().screenSize());
        mainPanel(ui);
        if (m_showKeys) keysPanel(ui);
        statusBar(ui);
    }
    dialog(ui);
}

void Editor::mainPanel(ui::Context& ui) {
    const uint16_t gap = uint16_t(ui.px(6));
    ui::beginPanel(CLAY_ID("editor-main"), {.width = 360, .anchor = {0, 0}, .offset = {12, 12}, .padX = 18, .padY = 16, .zIndex = 10, .scroll = true});
    ui::text(m_document.name(), {.size = 28});
    if (m_document.unsaved()) ui::text("• Unsaved changes", {.small = true, .color = ui.theme.accent});
    else ui::text("All saved", {.small = true, .dim = true});
    CLAY(CLAY_ID("editor-files"), {.layout = {.childGap = gap}}) {
        if (ui::button(CLAY_ID("editor-save"), "Save", {.disabled = !m_document.unsaved(), .small = true})) save();
        if (ui::button(CLAY_ID("editor-save-as"), "Save as...", {.small = true})) show(Dialog::SaveAs);
        if (ui::button(CLAY_ID("editor-open"), "Open or new...", {.small = true})) leave(Leaving::ToStart);
    }
    CLAY(CLAY_ID("editor-undo-row"), {.layout = {.childGap = gap}}) {
        if (ui::button(CLAY_ID("editor-undo"), "Undo", {.disabled = !m_document.history.canUndo(), .small = true})) undo(false);
        if (ui::button(CLAY_ID("editor-redo"), "Redo", {.disabled = !m_document.history.canRedo(), .small = true})) undo(true);
        if (ui::button(CLAY_ID("editor-help"), m_showKeys ? "Hide keys" : "Show keys", {.small = true})) m_showKeys = !m_showKeys;
    }
    constexpr size_t kPerRow = 3;
    for (size_t row = 0; m_tools.size() > 1 && row < m_tools.size(); row += kPerRow)
        CLAY(CLAY_IDI("editor-tools", int(row)), {.layout = {.childGap = gap}}) {
            for (size_t i = row; i < std::min(row + kPerRow, m_tools.size()); ++i)
                if (ui::button(CLAY_IDI("editor-tool", int(i)), m_tools[i]->name(), choice(ui, i == m_tool, 104)) && i != m_tool) {
                    tool()->finish(m_document);
                    m_tool = i;
                }
        }
    if (tool()) {
        CLAY(CLAY_ID("editor-rule"), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(std::max(1.0f, ui.px(1)))}},
                                      .backgroundColor = ui::color(ui.theme.widgetHover)}) {}
        tool()->panel(ui, m_document);
    }
    ui::endPanel();
}

void Editor::keysPanel(ui::Context& ui) {
    ui::beginPanel(CLAY_ID("editor-keys"), {.width = 390, .anchor = {1, 0}, .offset = {-12, 12}, .padX = 18, .padY = 14, .gap = 4, .zIndex = 10});
    int row = 0;
    auto list = [&](const std::vector<KeyHelp>& keys) {
        for (const KeyHelp& k : keys)
            CLAY(CLAY_IDI("editor-key", row++), {.layout = {.childGap = uint16_t(ui.px(10))}}) {
                CLAY(CLAY_IDI("editor-key-name", row), {.layout = {.sizing = {CLAY_SIZING_FIXED(ui.px(126)), CLAY_SIZING_FIT(0)}}}) {
                    ui::text(k.key, {.small = true, .color = ui.theme.accent});
                }
                ui::text(k.does, {.small = true});
            }
    };
    if (tool()) list(tool()->keys());
    list(kShellKeys);
    ui::endPanel();
}

void Editor::statusBar(ui::Context& ui) {
    std::string where = tool() && m_dialog == Dialog::None ? tool()->status() : "";
    std::string s = m_statusAge < 6.0f ? m_status : "";
    if (!where.empty() && !s.empty()) s += "     ";
    s += where;
    if (s.empty()) return;
    ui::beginPanel(CLAY_ID("editor-status"), {.anchor = {0.5f, 1}, .offset = {0, -12}, .padX = 16, .padY = 7, .zIndex = 10, .capture = false});
    ui::text(s, {.small = true, .wrap = CLAY_TEXT_WRAP_NONE});
    ui::endPanel();
}

void Editor::startDialog(ui::Context& ui) {
    ui::beginPanel(CLAY_ID("editor-start"), {.width = 620, .zIndex = 100, .dim = true});
    ui::text("Map editor", {.size = 40});
    std::error_code ec;
    ui::text("Maps are kept in " + pathText(fs::absolute(m_options.mapsFolder, ec).lexically_normal()), {.small = true, .dim = true});
    std::string chosen;
    if (!m_maps.empty()) {
        ui::text("Open a map");
        CLAY(CLAY_ID("editor-maps"), {.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0, ui.px(300))},
                                                 .childGap = uint16_t(ui.px(5)),
                                                 .layoutDirection = CLAY_TOP_TO_BOTTOM},
                                      .clip = ui.scrollY()}) {
            for (size_t i = 0; i < m_maps.size(); ++i)
                if (ui::button(CLAY_IDI("editor-map", int(i)), m_maps[i], {.grow = true})) chosen = m_maps[i];
        }
    }
    ui::text("Make a new map");
    const Clay_ElementId field = CLAY_ID("editor-new-name");
    if (m_dialogNew && m_maps.empty()) ui.startEditing(field);
    bool make = ui.isEditing(field) && ui.input().keyPressed(GLFW_KEY_ENTER);
    if (ui::textField(field, m_name, "Name, for example: hollow", kMaxNameBytes)) m_name = asMapName(m_name), m_problem.clear();
    CLAY(CLAY_ID("editor-sizes"), {.layout = {.childGap = uint16_t(ui.px(6))}}) {
        for (int i = 0; i < int(std::size(kSizes)); ++i) {
            ui::ButtonOptions o{.small = true};
            if (i == m_size) o.color = ui.theme.accent, o.textColor = {0.08f, 0.06f, 0.04f, 1.0f};
            if (ui::button(CLAY_IDI("editor-size", i), kSizes[i].name, o)) m_size = i;
        }
        ui::text("tiles", {.small = true, .dim = true});
    }
    if (!m_problem.empty()) ui::text(m_problem, {.small = true, .color = {1.0f, 0.5f, 0.4f, 1.0f}});
    CLAY(CLAY_ID("editor-start-row"), {.layout = {.childGap = uint16_t(ui.px(8))}}) {
        make |= ui::button(CLAY_ID("editor-create"), "Create");
        if (m_document.isOpen() && (ui::button(CLAY_ID("editor-back"), "Back to " + m_document.name()) || ui.backPressed())) show(Dialog::None);
    }
    ui::endPanel();
    // Only now: these can replace the dialog.
    if (!chosen.empty()) {
        open(m_options.mapsFolder / pathFromText(chosen));
    } else if (make) {
        m_problem = mapNameProblem(m_name);
        if (m_problem.empty() && fs::exists(m_options.mapsFolder / m_name, ec)) m_problem = "There's already something called that. Pick another name.";
        if (m_problem.empty()) create(m_options.mapsFolder / m_name, kSizes[m_size].chunks * kChunkTiles, kSizes[m_size].chunks * kChunkTiles);
    }
}

void Editor::dialog(ui::Context& ui) {
    const Dialog showing = m_dialog;
    const bool isNew = m_dialogNew;
    auto row = [&] { return Clay_ElementDeclaration{.layout = {.childGap = uint16_t(ui.px(8))}}; };
    switch (showing) {
        case Dialog::None: return;
        case Dialog::Start: startDialog(ui); break;
        case Dialog::SaveAs: {
            ui::beginPanel(CLAY_ID("editor-dialog"), {.width = 600, .dim = true});
            ui::text("Save as a new map", {.size = 32});
            const Clay_ElementId field = CLAY_ID("editor-as-name");
            if (isNew) ui.startEditing(field);
            bool ok = ui.isEditing(field) && ui.input().keyPressed(GLFW_KEY_ENTER);
            if (ui::textField(field, m_name, "Name", kMaxNameBytes)) m_name = asMapName(m_name), m_problem.clear();
            if (!m_problem.empty()) ui::text(m_problem, {.small = true, .color = {1.0f, 0.5f, 0.4f, 1.0f}});
            bool cancel = false;
            CLAY(CLAY_ID("editor-dialog-row"), row()) {
                ok |= ui::button(CLAY_ID("editor-ok"), "Save");
                cancel = ui::button(CLAY_ID("editor-cancel"), "Cancel") || ui.backPressed();
            }
            ui::endPanel();
            if (cancel) {
                show(Dialog::None);
            } else if (ok) {
                MapErrors errors;
                m_problem = mapNameProblem(m_name);
                if (m_problem.empty() && !m_document.saveAs(m_options.mapsFolder / m_name, errors)) m_problem = errors[0].text();
                if (m_problem.empty()) say("Saved to " + pathText(m_document.path())), show(Dialog::None);
            }
            break;
        }
        case Dialog::Unsaved: {
            const bool closing = m_leaving == Leaving::Close;
            ui::beginPanel(CLAY_ID("editor-dialog"), {.width = 600, .dim = true});
            ui::text("Save your changes to " + m_document.name() + "?", {.size = 32});
            ui::text(closing ? "If you don't, they are lost." : "If you don't, they are lost when another map opens.", {.dim = true});
            int pick = 0;
            CLAY(CLAY_ID("editor-dialog-row"), row()) {
                if (ui::button(CLAY_ID("editor-ok"), "Save")) pick = 1;
                if (ui::button(CLAY_ID("editor-no"), closing ? "Close without saving" : "Don't save")) pick = 2;
                if (ui::button(CLAY_ID("editor-cancel"), "Cancel") || ui.backPressed()) pick = 3;
            }
            ui::endPanel();
            if (pick == 1 && save()) left();
            if (pick == 2) {
                m_document.dropAutosave();
                left();
            }
            if (pick == 3) show(Dialog::None);
            break;
        }
        case Dialog::Restore: {
            ui::beginPanel(CLAY_ID("editor-dialog"), {.width = 640, .dim = true});
            ui::text("Unsaved work was found", {.size = 32});
            ui::text("The editor stopped last time before " + m_document.name() + " was saved. A spare copy of the changes was kept.", {.dim = true});
            int pick = 0;
            CLAY(CLAY_ID("editor-dialog-row"), row()) {
                if (ui::button(CLAY_ID("editor-ok"), "Bring it back")) pick = 1;
                if (ui::button(CLAY_ID("editor-no"), "Throw it away")) pick = 2;
            }
            ui::endPanel();
            if (pick) show(Dialog::None);
            if (pick == 2) m_document.dropAutosave();
            MapErrors errors;
            if (pick == 1) {
                if (m_document.restoreAutosave(errors)) say("Brought back. Save to keep it");
                else message("The spare copy couldn't be used", errors);
            }
            break;
        }
        case Dialog::Message: {
            ui::beginPanel(CLAY_ID("editor-dialog"), {.width = 760, .dim = true, .scroll = true});
            ui::text(m_messageTitle, {.size = 32});
            for (const std::string& line : m_messageLines) ui::text(line, {.small = true});
            bool ok = ui::button(CLAY_ID("editor-ok"), "OK") || ui.backPressed();
            ui::endPanel();
            if (ok) show(m_document.isOpen() ? Dialog::None : Dialog::Start);
            break;
        }
    }
    if (m_dialog == showing && isNew) m_dialogNew = false;
}

}  // namespace eng::editor
