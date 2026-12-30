#include "eng/editor/ItemTool.h"

#include "ScreenLines.h"
#include "eng/platform/Input.h"
#include "eng/ui/Ui.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace eng::editor {

using namespace eng::map;

namespace {

constexpr glm::vec4 kChosenColor{1.0f, 0.75f, 0.3f, 1.0f}, kHoverColor{1.0f, 1.0f, 1.0f, 0.55f};
constexpr glm::vec4 kBoxColor{0.3f, 0.85f, 0.95f, 1.0f}, kBlockerColor{1.0f, 0.42f, 0.35f, 1.0f};
constexpr float kLightSize = 0.4f;       // a light's mark, tiles across
constexpr float kDragStarts = 5.0f;      // pixels: less is a click with a shaky hand
constexpr float kHandleReach = 11.0f;    // pixels, at 1080p
constexpr int kSmallest = 50;            // a box's side
constexpr int kSteps[] = {250, 500, 1000, 2000};
constexpr const char* kStepNames[] = {"¼", "½", "1", "2"};

bool shiftDown(const Input& in) { return in.keyDown(GLFW_KEY_LEFT_SHIFT) || in.keyDown(GLFW_KEY_RIGHT_SHIFT); }

int grown(int v, float by, int lo, int hi) { return std::clamp(int(std::lround(double(v) * double(by))), lo, hi); }
float snapped(float v, const MapDocument::Snap& snap) {
    const float step = thousandths(snap.step);
    return snap.grid ? std::round(v / step) * step : v;
}
glm::vec3 turned(glm::vec3 v, int turn) {
    const SinCos t = sinCos(wrapTurn(turn));
    return {v.x * t.cos + v.z * t.sin, v.y, v.z * t.cos - v.x * t.sin};
}
glm::ivec3 toThousandths3(glm::vec3 v) { return {toThousandths(v.x), toThousandths(v.y), toThousandths(v.z)}; }

// Where along a line it passes nearest to a ray; nothing if they run side by side.
std::optional<float> alongLine(glm::vec3 origin, glm::vec3 dir, const Camera3D::Ray& ray) {
    const glm::vec3 w = origin - ray.origin;
    const float b = glm::dot(dir, ray.dir), d = 1.0f - b * b;
    if (d < 1e-3f) return std::nullopt;
    return (b * glm::dot(ray.dir, w) - glm::dot(dir, w)) / d;
}

// Whether you see that side of the box from here, rather than its inside.
bool facesEye(const SolidBox& box, int axis, int side, glm::vec3 eye) {
    return box.toLocal(eye)[axis] * float(side) > box.half[axis];
}

std::string number(float v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.2f", double(v));
    std::string s = buf;
    while (s.ends_with('0')) s.pop_back();
    if (s.ends_with('.')) s.pop_back();
    return s == "-0" ? "0" : s;
}

// Past the slider's end is fine in a file, and mustn't be pulled back in just by being shown.
bool slider(Clay_ElementId id, const char* label, int& thousandth, float lo, float hi, const char* format) {
    float v = thousandths(thousandth);
    ui::text(label, {.small = true});
    if (!ui::sliderFloat(id, "", v, std::min(lo, v), std::max(hi, v), format)) return false;
    thousandth = toThousandths(v);
    return true;
}

}  // namespace

const char* ItemTool::name() const {
    return m_work == Work::Objects ? "Objects" : m_work == Work::Collision ? "Collision" : "Lights";
}

std::string ItemTool::label(const Item& item) const {
    if (item.type == Item::Type::Blocker) return "Blocker";
    if (item.type == Item::Type::Light) return "Light";
    const ObjectKind* k = m_game.kind(item.kind);
    return k ? k->label : "\"" + item.kind + "\"";
}

// ── What's where ────────────────────────────────────────────────────────────

bool ItemTool::mine(const Item& item) const {
    if (m_work == Work::Lights) return item.type == Item::Type::Light;
    return item.type == Item::Type::Object || (m_work == Work::Collision && item.type == Item::Type::Blocker);
}

const std::vector<Box>& ItemTool::boxesOf(const Item& item) const {
    static const std::vector<Box> kNone;
    if (item.boxes) return *item.boxes;
    const ObjectKind* k = m_game.kind(item.kind);
    return k ? k->boxes : kNone;
}

SolidBox ItemTool::outline(const Item& item, const Terrain& ground) const {
    if (item.type == Item::Type::Blocker) return solidBlocker(item, ground);
    if (item.type == Item::Type::Light) return {itemPos(item, ground), glm::vec3(kLightSize * 0.5f), {}, 0};
    glm::vec3 lo{-0.5f, 0.0f, -0.5f}, hi{0.5f, 1.0f, 0.5f};
    if (const ObjectKind* k = m_game.kind(item.kind)) lo = k->min, hi = k->max;
    return solidBox(item, {toThousandths3((lo + hi) * 0.5f), toThousandths3(hi - lo), 0}, ground);
}

ItemTool::Pick ItemTool::pick(const MapDocument& d, const Camera3D::Ray& ray, float groundDistance) const {
    const float furthest = groundDistance + 0.3f;  // (a foot sunk in the ground still counts)
    Pick solid, thing;  // a box wins over the object it's part of
    float solidAt = furthest, thingAt = furthest;
    auto test = [&](const SolidBox& box, Pick as, Pick& best, float& nearest) {
        if (auto t = box.raycast(ray.origin, ray.dir); t && *t < nearest) nearest = *t, best = as;
    };
    for (const auto& [id, item] : d.items()) {
        if (!mine(item)) continue;
        if (item.type == Item::Type::Blocker) {
            test(solidBlocker(item, d.terrain()), {id, -1}, solid, solidAt);
            continue;
        }
        if (m_work == Work::Collision) {
            const auto& boxes = boxesOf(item);
            for (size_t i = 0; i < boxes.size(); ++i) test(solidBox(item, boxes[i], d.terrain()), {id, int(i)}, solid, solidAt);
        }
        test(outline(item, d.terrain()), {id, -1}, thing, thingAt);
    }
    return solid.id ? solid : thing;
}

const Item* ItemTool::chosen(const MapDocument& d) const {
    if (m_chosen.size() != 1) return nullptr;
    auto it = d.items().find(m_chosen[0]);
    return it == d.items().end() ? nullptr : &it->second;
}

bool ItemTool::objectBoxes(const MapDocument& d) const {
    const Item* item = chosen(d);
    return m_work == Work::Collision && item && item->type == Item::Type::Object;
}

std::optional<SolidBox> ItemTool::resizable(const MapDocument& d) const {
    const Item* item = chosen(d);
    if (!item || m_work != Work::Collision) return std::nullopt;
    if (item->type == Item::Type::Blocker) return solidBlocker(*item, d.terrain());
    if (m_box < 0) return std::nullopt;
    return solidBox(*item, boxesOf(*item)[size_t(m_box)], d.terrain());
}

// ── Choosing ────────────────────────────────────────────────────────────────

void ItemTool::prune(const MapDocument& d) {  // undo can take them away
    std::erase_if(m_chosen, [&](ItemId id) {
        auto it = d.items().find(id);
        return it == d.items().end() || !mine(it->second);
    });
    if (!objectBoxes(d) || m_box >= int(boxesOf(*chosen(d)).size())) m_box = -1;
}

void ItemTool::choose(const MapDocument& d, Pick what, bool several) {
    auto blocker = [&](ItemId id) { return d.items().at(id).type == Item::Type::Blocker; };
    // An object's boxes are worked on one object at a time.
    if (m_work == Work::Collision && several && (!blocker(what.id) || (!m_chosen.empty() && !blocker(m_chosen[0])))) several = false;
    if (!several) m_chosen = {what.id};
    else if (auto it = std::find(m_chosen.begin(), m_chosen.end(), what.id); it != m_chosen.end()) m_chosen.erase(it);
    else m_chosen.push_back(what.id);
    m_box = what.box;
}

// ── Changing ────────────────────────────────────────────────────────────────

void ItemTool::begin(MapDocument& d, const std::string& label) {
    m_touched = true;
    if (m_edit && (m_edit->label == label || m_drag.kind != Drag::Kind::None)) return;
    if (m_edit) finish(d);
    Edit e;
    e.label = label;
    for (ItemId id : m_chosen) {
        const Item& item = d.items().at(id);
        e.before[id] = item;
        e.middle += itemPos(item, d.terrain()) / float(m_chosen.size());
    }
    m_edit = std::move(e);
}

void ItemTool::finish(MapDocument& d) {
    m_drag = {};
    if (!m_edit) return;
    Edit e = std::move(*m_edit);
    m_edit.reset();
    d.commitItems(e.label, e.before);
}

void ItemTool::apply(MapDocument& d) {
    const Edit& e = *m_edit;
    const bool boxes = objectBoxes(d);
    for (const auto& [id, before] : e.before) {
        auto it = d.items().find(id);
        if (!before || it == d.items().end()) continue;
        Item now = *before;
        if (boxes) {
            if (m_box < 0) return;
            if (!now.boxes) now.boxes = boxesOf(now);
            Box& b = (*now.boxes)[size_t(m_box)];
            b.center += toThousandths3(turned(e.move, -now.turn) / thousandths(now.scale));
            b.turn = wrapTurn(b.turn + e.turn);
            for (int i = 0; i < 3; ++i) b.size[i] = grown(b.size[i], e.grow, 1, kMaxItemSize);
        } else {
            glm::vec3 by{e.move.x, 0.0f, e.move.z};
            if (e.before.size() > 1 && e.turn) {  // several turn about their middle
                const glm::vec3 from = itemPos(*before, d.terrain()) - e.middle;
                by += turned(from, e.turn) - from;
            }
            now.x = std::clamp(now.x + toThousandths(by.x), -kMaxItemPos, kMaxItemPos);
            now.z = std::clamp(now.z + toThousandths(by.z), -kMaxItemPos, kMaxItemPos);
            now.y = std::clamp(now.y + toThousandths(e.move.y), -kMaxItemPos, kMaxItemPos);
            now.turn = wrapTurn(now.turn + e.turn);
            if (now.type == Item::Type::Object) now.scale = grown(now.scale, e.grow, kMinItemScale, kMaxItemScale);
            if (now.type == Item::Type::Light) now.reach = grown(now.reach, e.grow, 100, kMaxItemSize);
            if (now.type == Item::Type::Blocker)
                for (int i = 0; i < 3; ++i) now.size[i] = grown(now.size[i], e.grow, kSmallest, kMaxItemSize);
        }
        it->second = std::move(now);
    }
    d.itemsChanged();
}

void ItemTool::dragMove(MapDocument& d, const Camera3D::Ray& ray) {
    // Along the level it was grabbed at, so it keeps to the cursor.
    if (std::abs(ray.dir.y) < 0.01f) return;
    const float t = (m_drag.from.y - ray.origin.y) / ray.dir.y;
    if (t <= 0.0f || t > 600.0f) return;
    const glm::vec3 to = m_drag.start + ray.origin + ray.dir * t - m_drag.from;
    begin(d, "Move");
    m_edit->move.x = snapped(to.x, d.snap) - m_drag.start.x;
    m_edit->move.z = snapped(to.z, d.snap) - m_drag.start.z;
    apply(d);
}

void ItemTool::dragFace(MapDocument& d, const Camera3D::Ray& ray) {
    glm::vec3 axis{0.0f};
    axis[m_drag.axis] = float(m_drag.side);
    const SolidBox& was = m_drag.box;
    axis = was.toWorld(axis) - was.center;
    auto by = alongLine(m_drag.from, axis, ray);
    if (!by || std::abs(*by) > 600.0f) return;
    begin(d, "Resize");
    const ItemId id = m_chosen[0];
    Item now = *m_edit->before.at(id);
    const float size = was.half[m_drag.axis] * 2.0f;
    const float want = std::clamp(snapped(size + *by, d.snap), std::max(thousandths(kSmallest), d.snap.grid ? thousandths(d.snap.step) : 0.0f), 5000.0f);
    const glm::vec3 shift = axis * ((want - size) * 0.5f);  // the other side stays where it is
    if (now.type == Item::Type::Blocker) {
        now.size[m_drag.axis] = toThousandths(want);
        const glm::vec3 center = was.center + shift;
        setItemPos(now, {center.x, center.y - thousandths(now.size.y) * 0.5f, center.z}, d.terrain());
    } else {
        if (!now.boxes) now.boxes = boxesOf(now);
        Box& b = (*now.boxes)[size_t(m_box)];
        const float scale = thousandths(now.scale);
        b.size[m_drag.axis] = std::max(1, toThousandths(want / scale));
        b.center += toThousandths3(turned(shift, -now.turn) / scale);
    }
    d.items().at(id) = std::move(now);
    d.itemsChanged();
}

ItemTool::Nudge ItemTool::nudge(const Frame& f) const {
    const Input& in = f.input;
    const auto& snap = f.document.snap;
    Nudge n;
    if (f.keys) {
        auto held = [&](int plus, int minus) { return float(in.keyDown(plus)) - float(in.keyDown(minus)); };
        auto pressed = [&](int plus, int minus) { return float(in.keyPressed(plus)) - float(in.keyPressed(minus)); };
        n.turn = snap.grid ? int(pressed(GLFW_KEY_T, GLFW_KEY_G)) * snap.turnStep() : toThousandths(held(GLFW_KEY_T, GLFW_KEY_G) * 90.0f * f.seconds);
        n.grow = std::exp(held(GLFW_KEY_R, GLFW_KEY_F) * 0.8f * f.seconds);
        n.lift = snap.grid ? pressed(GLFW_KEY_PAGE_UP, GLFW_KEY_PAGE_DOWN) * thousandths(snap.step)
                           : held(GLFW_KEY_PAGE_UP, GLFW_KEY_PAGE_DOWN) * 2.0f * f.seconds;
    }
    // (Some systems turn Shift + wheel into a sideways one.)
    if (f.pointer && shiftDown(in)) n.turn += int(std::lround(in.scrollY() + in.scrollX())) * (snap.grid ? snap.turnStep() : 5 * kThousand);
    return n;
}

// ── Putting things down ─────────────────────────────────────────────────────

void ItemTool::startPlacing(std::string kind) {
    Item item;
    if (m_work == Work::Objects) item.kind = std::move(kind);
    if (m_work == Work::Collision) item.type = Item::Type::Blocker;
    if (m_work == Work::Lights) item.type = Item::Type::Light, item.y = 2 * kThousand;
    m_placing = std::move(item);
    m_chosen.clear();
    m_placed = 0;
}

void ItemTool::stopPlacing() {
    m_placing.reset();
    if (m_placed) m_chosen = {m_placed};
    m_placed = 0;
}

void ItemTool::placing(const Frame& f) {
    Item& item = *m_placing;
    const Nudge n = nudge(f);
    item.turn = wrapTurn(item.turn + n.turn);
    item.y += toThousandths(n.lift);
    if (item.type == Item::Type::Object) item.scale = grown(item.scale, n.grow, kMinItemScale, kMaxItemScale);
    if (item.type == Item::Type::Light) item.reach = grown(item.reach, n.grow, 100, kMaxItemSize);
    if (item.type == Item::Type::Blocker)
        for (int i = 0; i < 3; ++i) item.size[i] = grown(item.size[i], n.grow, kSmallest, kMaxItemSize);
    if (m_cursor) {
        item.x = toThousandths(snapped(m_cursor->x, f.document.snap));
        item.z = toThousandths(snapped(m_cursor->z, f.document.snap));
        if (f.input.mousePressed(GLFW_MOUSE_BUTTON_LEFT)) place(f.document);
    }
    if (f.keys && f.input.keyPressed(GLFW_KEY_ESCAPE)) stopPlacing();
}

void ItemTool::place(MapDocument& d) {
    const ItemId id = newItemId(d.items());
    d.items()[id] = *m_placing;
    d.itemsChanged();
    d.commitItems("Place " + label(*m_placing), {{id, std::nullopt}});
    m_placed = id;
}

void ItemTool::copy(const MapDocument& d) {
    if (m_chosen.empty() || objectBoxes(d)) return;
    m_copied.clear();
    for (ItemId id : m_chosen) m_copied.push_back(d.items().at(id));
}

void ItemTool::paste(MapDocument& d, glm::vec3 at) {
    if (m_copied.empty()) return;
    glm::dvec2 middle{0.0};
    for (const Item& i : m_copied) middle += glm::dvec2(i.x, i.z) / double(m_copied.size());
    if (d.snap.grid) middle = {m_copied[0].x, m_copied[0].z};  // so the first of them lands on the grid
    const glm::ivec2 by{toThousandths(snapped(at.x, d.snap)) - int(middle.x), toThousandths(snapped(at.z, d.snap)) - int(middle.y)};
    ItemsBefore before;
    m_chosen.clear();
    m_box = -1;
    for (Item item : m_copied) {
        const ItemId id = newItemId(d.items());
        item.x = std::clamp(item.x + by.x, -kMaxItemPos, kMaxItemPos);
        item.z = std::clamp(item.z + by.y, -kMaxItemPos, kMaxItemPos);
        d.items()[id] = std::move(item);
        before[id] = std::nullopt;
        m_chosen.push_back(id);
    }
    d.itemsChanged();
    d.commitItems(m_copied.size() == 1 ? "Copy " + label(m_copied[0]) : "Copy", before);
}

void ItemTool::copyBeside(MapDocument& d) {
    if (m_chosen.empty()) return;
    const int by = std::max(d.snap.grid ? d.snap.step : 0, kThousand);
    if (objectBoxes(d)) {
        if (m_box < 0) return;
        ItemsBefore before{{m_chosen[0], *chosen(d)}};
        Item& item = d.items().at(m_chosen[0]);
        if (!item.boxes) item.boxes = boxesOf(item);
        if (item.boxes->size() >= size_t(kMaxItemBoxes)) return;
        Box b = (*item.boxes)[size_t(m_box)];
        b.center.x += b.size.x;
        item.boxes->push_back(b);
        m_box = int(item.boxes->size()) - 1;
        d.itemsChanged();
        return d.commitItems("Copy box", before);
    }
    ItemsBefore before;
    std::vector<ItemId> made;
    for (ItemId from : m_chosen) {
        Item item = d.items().at(from);
        item.x = std::clamp(item.x + by, -kMaxItemPos, kMaxItemPos), item.z = std::clamp(item.z + by, -kMaxItemPos, kMaxItemPos);
        const ItemId id = newItemId(d.items());
        d.items()[id] = std::move(item);
        before[id] = std::nullopt;
        made.push_back(id);
    }
    m_chosen = std::move(made);
    d.itemsChanged();
    d.commitItems("Copy", before);
}

void ItemTool::erase(MapDocument& d) {
    if (m_chosen.empty()) return;
    ItemsBefore before;
    for (ItemId id : m_chosen) before[id] = d.items().at(id);
    if (objectBoxes(d)) {
        if (m_box < 0) return;
        Item& item = d.items().at(m_chosen[0]);
        if (!item.boxes) item.boxes = boxesOf(item);
        item.boxes->erase(item.boxes->begin() + m_box);
        m_box = -1;
        d.itemsChanged();
        return d.commitItems("Delete box", before);
    }
    const std::string what = m_chosen.size() == 1 ? "Delete " + label(*chosen(d)) : "Delete " + std::to_string(m_chosen.size()) + " things";
    for (ItemId id : m_chosen) d.items().erase(id);
    m_chosen.clear();
    d.itemsChanged();
    d.commitItems(what, before);
}

void ItemTool::onGround(MapDocument& d) {
    ItemsBefore before;
    for (ItemId id : m_chosen) {
        Item& item = d.items().at(id);
        before[id] = item;
        item.y = 0;
        item.followsGround = true;
    }
    d.itemsChanged();
    d.commitItems("Put on the ground", before);
}

// ── Each frame ──────────────────────────────────────────────────────────────

void ItemTool::update(const Frame& f) {
    const Input& in = f.input;
    MapDocument& d = f.document;
    const bool down = in.mouseDown(GLFW_MOUSE_BUTTON_LEFT);
    if (m_edit && !m_touched && !down) finish(d);
    if (!down) m_drag.kind = Drag::Kind::None;
    m_touched = false;
    prune(d);

    const glm::vec2 mouse{float(in.mouseX()), float(in.mouseY())};
    const Camera3D::Ray ray = f.camera.ray(mouse, f.viewport);
    auto hit = f.pointer ? d.terrain().raycast(ray.origin, ray.dir) : std::nullopt;
    m_cursor = hit ? std::optional(hit->pos) : std::nullopt;
    m_status.clear();
    if (m_cursor) m_status = number(m_cursor->x) + ", " + number(m_cursor->z);

    m_hover = {};
    if (m_placing) {
        placing(f);
        if (!m_status.empty() && m_placing) m_status = label(*m_placing) + " at " + number(thousandths(m_placing->x)) + ", " + number(thousandths(m_placing->z));
        return;
    }
    if (m_drag.kind == Drag::Kind::None && f.pointer) {
        m_hover = pick(d, ray, hit ? hit->distance : 4000.0f);
        if (m_hover.id) m_status = label(d.items().at(m_hover.id)) + (m_status.empty() ? "" : " at ") + m_status;
    }

    if (f.command == 'c') copy(d);
    if (f.command == 'v') {
        if (m_cursor) paste(d, *m_cursor);
        else if (!m_copied.empty()) paste(d, {thousandths(m_copied[0].x) + 1.0f, 0.0f, thousandths(m_copied[0].z) + 1.0f});
    }
    if (f.command == 'd') copyBeside(d);
    if (f.keys && !m_edit && in.keyPressed(GLFW_KEY_DELETE)) erase(d);
    if (f.keys && !m_edit && in.keyPressed(GLFW_KEY_ESCAPE)) m_chosen.clear(), m_box = -1;

    if (f.pointer && in.mousePressed(GLFW_MOUSE_BUTTON_LEFT)) {
        const bool several = shiftDown(in);
        m_drag = {};
        m_drag.pressed = mouse;
        if (auto box = resizable(d); box && !several) {
            float nearest = kHandleReach * f.viewport.y / 1080.0f;
            for (int axis = 0; axis < 3; ++axis)
                for (int side : {-1, 1}) {
                    glm::vec3 at{0.0f};
                    at[axis] = box->half[axis] * float(side);
                    at = box->toWorld(at);
                    float off = glm::distance(f.camera.project(at, f.viewport), mouse);
                    if (!facesEye(*box, axis, side, f.camera.eye())) off += kHandleReach * 0.4f;  // the near one, when two lie together
                    if (off < nearest) nearest = off, m_drag.kind = Drag::Kind::Face, m_drag.axis = axis, m_drag.side = side, m_drag.from = at;
                }
            m_drag.box = *box;
        }
        if (m_drag.kind == Drag::Kind::None && !m_hover.id) {
            if (!several) m_chosen.clear(), m_box = -1;
        } else if (m_drag.kind == Drag::Kind::None) {
            // One of several: keep them all, they may be about to move.
            const bool already = std::find(m_chosen.begin(), m_chosen.end(), m_hover.id) != m_chosen.end();
            if (several || !already || m_chosen.size() == 1) choose(d, m_hover, several);
            const Item& item = d.items().at(m_hover.id);
            const SolidBox grabbed = m_hover.box >= 0 ? solidBox(item, boxesOf(item)[size_t(m_hover.box)], d.terrain()) : outline(item, d.terrain());
            if (!several && !(objectBoxes(d) && m_box < 0)) {
                m_drag.kind = Drag::Kind::Move;
                m_drag.from = ray.origin + ray.dir * grabbed.raycast(ray.origin, ray.dir).value_or(0.0f);
                m_drag.start = m_hover.box >= 0 ? grabbed.center : itemPos(item, d.terrain());
            }
        }
    }
    if (m_drag.kind != Drag::Kind::None) {
        m_drag.moved |= glm::distance(mouse, m_drag.pressed) > kDragStarts;
        if (m_drag.moved) m_drag.kind == Drag::Kind::Move ? dragMove(d, ray) : dragFace(d, ray);
    }

    const Nudge n = nudge(f);
    if (m_chosen.empty() || (objectBoxes(d) && m_box < 0) || m_drag.kind == Drag::Kind::Face) return;
    if (!n.turn && n.grow == 1.0f && n.lift == 0.0f) return;
    begin(d, n.turn ? "Turn" : n.lift != 0.0f ? "Raise or lower" : "Resize");
    m_edit->turn += n.turn;
    m_edit->grow *= n.grow;
    m_edit->move.y += n.lift;
    apply(d);
}

// ── Drawing ─────────────────────────────────────────────────────────────────

void ItemTool::makeMeshes(Renderer3D& r3d) {
    if (m_cube) return;
    MeshData m;
    m.addBox(glm::mat4(1.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    m_cube = r3d.createMesh(m);
    m.clear();
    m.addSphere(glm::mat4(1.0f), 0.5f, 2, glm::vec4(1.0f), true);
    m_ball = r3d.createMesh(m);
}

void ItemTool::draw(Renderer3D& r3d, const MapDocument& d, const Camera3D&) {
    makeMeshes(r3d);
    auto fill = [&](const SolidBox& b, glm::vec4 color, float alpha) {
        const glm::vec3 size = b.half * 2.0f + 0.03f;  // a hair outside the thing it's round
        glm::mat4 m{glm::vec4(b.turn.cos * size.x, 0, -b.turn.sin * size.x, 0), glm::vec4(0, size.y, 0, 0),
                    glm::vec4(b.turn.sin * size.z, 0, b.turn.cos * size.z, 0), glm::vec4(b.center, 1)};
        r3d.draw(m_cube, m, {.tint = {glm::vec3(color) * 0.6f, alpha}, .emissive = glm::vec3(color) * 0.45f, .outline = 0.0f, .castShadow = false});
    };
    auto mark = [&](const Item& item) {
        const glm::vec3 at = itemPos(item, d.terrain());
        r3d.draw(m_ball, glm::scale(glm::translate(glm::mat4(1.0f), at), glm::vec3(kLightSize)),
                 {.tint = {0, 0, 0, 1}, .emissive = glm::vec3(item.color) / 255.0f, .outline = 0.0f, .castShadow = false});
    };
    for (const auto& [id, item] : d.items()) {
        if (m_work == Work::Lights && item.type == Item::Type::Light) mark(item);
        if (m_work != Work::Collision) continue;
        if (item.type == Item::Type::Blocker) fill(solidBlocker(item, d.terrain()), kBlockerColor, 0.45f);
        if (item.type == Item::Type::Object)
            for (const Box& b : boxesOf(item)) fill(solidBox(item, b, d.terrain()), kBoxColor, 0.45f);
    }
    if (!m_placing || !m_cursor) return;
    const Item& item = *m_placing;
    if (item.type == Item::Type::Blocker) fill(solidBlocker(item, d.terrain()), kBlockerColor, 0.45f);
    if (item.type == Item::Type::Light) {
        mark(item);
        r3d.addLight({itemPos(item, d.terrain()), thousandths(item.reach), glm::vec3(item.color) / 255.0f, thousandths(item.strength)});
    }
    if (const ObjectKind* k = m_game.kind(item.kind); item.type == Item::Type::Object && k && k->draw)
        k->draw(r3d, itemTransform(item, d.terrain()), {.tint = {1, 1, 1, 0.6f}, .castShadow = false});
}

void ItemTool::overlay(Renderer2D& r2d, const MapDocument& d, const Camera3D& camera, glm::vec2 viewport) {
    ScreenLines lines(r2d, camera, viewport);
    const Terrain& ground = d.terrain();
    auto show = [&](Pick p, glm::vec4 color, float width) {
        auto it = d.items().find(p.id);
        if (it == d.items().end()) return;
        const Item& item = it->second;
        if (p.box >= 0 && p.box < int(boxesOf(item).size())) lines.box(solidBox(item, boxesOf(item)[size_t(p.box)], ground), color, width);
        else lines.box(outline(item, ground), color, width);
    };
    auto reach = [&](const Item& item, float alpha) {
        const glm::vec3 at = itemPos(item, ground);
        const glm::vec4 color(glm::vec3(item.color) / 255.0f, alpha);
        const float r = thousandths(item.reach);
        lines.ring(at, {1, 0, 0}, {0, 0, 1}, r, color);
        lines.ring(at, {1, 0, 0}, {0, 1, 0}, r, color * glm::vec4(1, 1, 1, 0.6f));
        lines.ring(at, {0, 0, 1}, {0, 1, 0}, r, color * glm::vec4(1, 1, 1, 0.6f));
        lines.line(at, {at.x, ground.sampleHeight(at.x, at.z), at.z}, color);  // which spot it's over
    };
    if (m_work == Work::Collision) {  // in sight through trees and the like, unless they're specks
        auto faint = [&](const SolidBox& b, glm::vec4 color) {
            const float size = std::max({b.half.x, b.half.y, b.half.z}), away = camera.depth(b.center);
            if (away < size * 120.0f) lines.box(b, color * glm::vec4(1, 1, 1, 0.6f), 1.0f);
        };
        for (const auto& [id, item] : d.items()) {
            if (item.type == Item::Type::Blocker) faint(solidBlocker(item, ground), kBlockerColor);
            if (item.type == Item::Type::Object)
                for (const Box& b : boxesOf(item)) faint(solidBox(item, b, ground), kBoxColor);
        }
    }
    if (m_placing) {
        if (m_cursor && m_placing->type == Item::Type::Light) reach(*m_placing, 0.8f);
        else if (m_cursor) lines.box(outline(*m_placing, ground), kChosenColor);
        return;
    }
    if (m_hover.id && m_drag.kind == Drag::Kind::None) show(m_hover, kHoverColor, 1.5f);
    for (ItemId id : m_chosen) {
        auto it = d.items().find(id);
        if (it == d.items().end()) continue;
        if (it->second.type == Item::Type::Light) reach(it->second, 0.9f);
        const bool boxes = objectBoxes(d);
        show({id, -1}, boxes && m_box >= 0 ? kChosenColor * glm::vec4(1, 1, 1, 0.35f) : kChosenColor, boxes ? 1.5f : 2.5f);
        if (boxes && m_box >= 0) show({id, m_box}, kChosenColor, 2.5f);
    }
    if (auto box = resizable(d))
        for (int axis = 0; axis < 3; ++axis)
            for (int side : {-1, 1}) {
                glm::vec3 at{0.0f};
                at[axis] = box->half[axis] * float(side);
                const bool held = m_drag.kind == Drag::Kind::Face && m_drag.axis == axis && m_drag.side == side;
                const bool near = facesEye(*box, axis, side, camera.eye());
                lines.dot(box->toWorld(at), held ? glm::vec4(1.0f) : kChosenColor * glm::vec4(1, 1, 1, near ? 1.0f : 0.5f), held ? 8.0f : near ? 6.5f : 4.0f);
            }
}

// ── Panel ───────────────────────────────────────────────────────────────────

void ItemTool::kindsPanel(ui::Context& ui) {
    const uint16_t gap = uint16_t(ui.px(6));
    auto button = [&](Clay_ElementId id, const std::string& label, bool on, float width) {
        ui::ButtonOptions o{.width = width, .small = true};
        if (on) o.color = ui.theme.accent, o.textColor = {0.08f, 0.06f, 0.04f, 1.0f};
        return ui::button(id, label, o);
    };
    if (m_work != Work::Objects) {
        const char* what = m_work == Work::Lights ? "New light" : "New blocker";
        if (button(CLAY_ID("item-new"), what, m_placing.has_value(), 158)) m_placing ? stopPlacing() : startPlacing("");
    } else {
        std::vector<std::string_view> categories;
        for (const ObjectKind& k : m_game.kinds)
            if (std::find(categories.begin(), categories.end(), k.category) == categories.end()) categories.push_back(k.category);
        for (std::string_view category : categories) {
            if (!category.empty()) ui::text(category, {.small = true, .dim = true});
            std::vector<int> in;
            for (size_t i = 0; i < m_game.kinds.size(); ++i)
                if (m_game.kinds[i].category == category) in.push_back(int(i));
            for (size_t row = 0; row < in.size(); row += 3)
                CLAY(CLAY_IDI("item-kinds", in[row]), {.layout = {.childGap = gap}}) {
                    for (size_t i = row; i < std::min(row + 3, in.size()); ++i) {
                        const ObjectKind& k = m_game.kinds[size_t(in[i])];
                        const bool on = m_placing && m_placing->kind == k.name;
                        if (button(CLAY_IDI("item-kind", in[i]), k.label, on, 104)) on ? stopPlacing() : startPlacing(k.name);
                    }
                }
        }
    }
    if (m_placing) ui::text("Click on the map to put it down, as many as you like. Esc when you're done.", {.small = true, .color = ui.theme.accent});
}

void ItemTool::panel(ui::Context& ui, MapDocument& d) {
    const uint16_t gap = uint16_t(ui.px(6));
    prune(d);
    kindsPanel(ui);
    ui::checkbox(CLAY_ID("item-grid"), "Snap to a grid", d.snap.grid);
    if (d.snap.grid)
        CLAY(CLAY_ID("item-steps"), {.layout = {.childGap = gap, .childAlignment = {CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}}}) {
            for (int i = 0; i < int(std::size(kSteps)); ++i) {
                ui::ButtonOptions o{.width = 52, .small = true};
                if (d.snap.step == kSteps[i]) o.color = ui.theme.accent, o.textColor = {0.08f, 0.06f, 0.04f, 1.0f};
                if (ui::button(CLAY_IDI("item-step", i), kStepNames[i], o)) d.snap.step = kSteps[i];
            }
            ui::text("tiles", {.small = true, .dim = true});
        }
    if (!m_placing) chosenPanel(ui, d);
}

void ItemTool::chosenPanel(ui::Context& ui, MapDocument& d) {
    const uint16_t gap = uint16_t(ui.px(6));
    if (m_chosen.empty()) {
        ui::text(m_work == Work::Collision ? "Click a blocker, or an object to change what's solid of it." : "Click something to choose it. Shift + click for several.",
                 {.small = true, .dim = true});
        return;
    }
    const Item* one = chosen(d);
    ui::text(one ? label(*one) : std::to_string(m_chosen.size()) + " chosen");
    if (one && one->type == Item::Type::Object && !m_game.kind(one->kind))
        ui::text("This game has no such object. It's kept as it is.", {.small = true, .color = {1.0f, 0.5f, 0.4f, 1.0f}});
    if (objectBoxes(d)) return boxesPanel(ui, d);

    // For one thing: `change` a copy, and it's an edit like any other.
    auto change = [&](const char* what, Item now) {
        begin(d, what);
        d.items().at(m_chosen[0]) = std::move(now);
        d.itemsChanged();
    };
    if (one && one->type != Item::Type::Light) {
        Item now = *one;
        if (slider(CLAY_ID("item-turn"), "Turn", now.turn, 0.0f, 359.0f, "%.0f°")) now.turn = wrapTurn(now.turn), change("Turn", now);
        now = *one;
        if (one->type == Item::Type::Object && slider(CLAY_ID("item-scale"), "Size", now.scale, 0.1f, 5.0f, "%.2f")) change("Resize", now);
    }
    if (one && one->type == Item::Type::Blocker)
        ui::text(number(thousandths(one->size.x)) + " wide, " + number(thousandths(one->size.y)) + " high, " + number(thousandths(one->size.z)) +
                     " deep. Drag a dot to move that side.",
                 {.small = true, .dim = true});
    if (one && one->type == Item::Type::Light) lightPanel(ui, d);
    one = chosen(d);
    if (one) {
        const std::string up = number(std::abs(thousandths(one->y)));
        ui::text(!one->followsGround ? "At height " + number(thousandths(one->y))
                 : one->y == 0       ? "On the ground"
                                     : up + (one->y > 0 ? " above the ground" : " into the ground"),
                 {.small = true, .dim = true});
        bool follows = one->followsGround;
        if (ui::checkbox(CLAY_ID("item-follow"), "Moves with the ground", follows)) {
            Item now = *one;
            const glm::vec3 at = itemPos(now, d.terrain());
            now.followsGround = follows;
            setItemPos(now, at, d.terrain());  // where it is now, either way
            change("Moves with the ground", now);
        }
    }
    CLAY(CLAY_ID("item-actions"), {.layout = {.childGap = gap}}) {
        if (ui::button(CLAY_ID("item-copy"), "Copy", {.small = true})) copyBeside(d);
        if (ui::button(CLAY_ID("item-ground"), m_work == Work::Lights ? "To the ground" : "Put on ground", {.small = true})) onGround(d);
        if (ui::button(CLAY_ID("item-delete"), "Delete", {.small = true})) erase(d);
    }
}

void ItemTool::boxesPanel(ui::Context& ui, MapDocument& d) {
    const uint16_t gap = uint16_t(ui.px(6));
    const Item& item = *chosen(d);
    const size_t count = boxesOf(item).size();
    const std::string many = count == 0 ? "nothing solid" : count == 1 ? "1 box" : std::to_string(count) + " boxes";
    ui::text(item.boxes ? "Its own collision: " + many : "The usual collision for its kind: " + many, {.small = true, .dim = true});
    if (count && m_box < 0) ui::text("Click a box to change it.", {.small = true, .dim = true});
    auto edit = [&](const char* what, auto&& how) {
        ItemsBefore before{{m_chosen[0], item}};
        how(d.items().at(m_chosen[0]));
        d.itemsChanged();
        d.commitItems(what, before);
    };
    if (m_box >= 0) {
        Item now = item;
        if (!now.boxes) now.boxes = boxesOf(now);
        Box& b = (*now.boxes)[size_t(m_box)];
        ui::text("Drag a dot to move that side, or the box to move it.", {.small = true, .dim = true});
        if (slider(CLAY_ID("item-box-turn"), "Turn the box", b.turn, 0.0f, 359.0f, "%.0f°")) {
            b.turn = wrapTurn(b.turn);
            begin(d, "Turn box");
            d.items().at(m_chosen[0]) = std::move(now);
            d.itemsChanged();
        }
    }
    int press = 0;
    CLAY(CLAY_ID("item-box-actions"), {.layout = {.childGap = gap}}) {
        if (ui::button(CLAY_ID("item-box-add"), "Add a box", {.disabled = count >= size_t(kMaxItemBoxes), .small = true})) press = 1;
        if (ui::button(CLAY_ID("item-box-delete"), "Delete box", {.disabled = m_box < 0, .small = true})) press = 2;
    }
    CLAY(CLAY_ID("item-box-actions2"), {.layout = {.childGap = gap}}) {
        if (ui::button(CLAY_ID("item-box-usual"), "Back to the usual", {.disabled = !item.boxes, .small = true})) press = 3;
        if (ui::button(CLAY_ID("item-box-none"), "Nothing solid", {.disabled = count == 0, .small = true})) press = 4;
    }
    if (press == 1) {
        edit("Add box", [&](Item& i) {
            std::vector<Box> all = boxesOf(i);
            const SolidBox whole = outline(i, d.terrain());  // as big as the thing, to be cut down
            const float s = thousandths(i.scale);
            Box b;
            b.center = {0, toThousandths((whole.center.y - itemPos(i, d.terrain()).y) / s), 0};
            b.size = glm::max(toThousandths3(whole.half * 2.0f / s), glm::ivec3(kSmallest));
            all.push_back(b);
            i.boxes = std::move(all);
        });
        m_box = int(boxesOf(*chosen(d)).size()) - 1;
    }
    if (press == 2) erase(d);
    if (press == 3) edit("Usual collision", [](Item& i) { i.boxes.reset(); }), m_box = -1;
    if (press == 4) edit("Nothing solid", [](Item& i) { i.boxes.emplace(); }), m_box = -1;
}

void ItemTool::lightPanel(ui::Context& ui, MapDocument& d) {
    auto change = [&](const char* what, const Item& now) {
        begin(d, what);
        d.items().at(m_chosen[0]) = now;
        d.itemsChanged();
    };
    Item now = *chosen(d);
    if (m_mixer.sliders(ui, now.color)) change("Light colour", now);
    if (slider(CLAY_ID("item-reach"), "Reach, in tiles", now.reach, 0.5f, 30.0f, "%.1f")) now.reach = std::max(now.reach, 1), change("Light reach", now);
    if (slider(CLAY_ID("item-strength"), "Strength", now.strength, 0.0f, 5.0f, "%.2f")) change("Light strength", now);
    const auto lights = std::count_if(d.items().begin(), d.items().end(), [](const auto& i) { return i.second.type == Item::Type::Light; });
    if (lights > Renderer3D::kMaxLights)
        ui::text(std::to_string(lights) + " lights on the map; only the " + std::to_string(Renderer3D::kMaxLights) + " nearest shine at once.",
                 {.small = true, .color = ui.theme.accent});
}

std::vector<KeyHelp> ItemTool::keys() const {
    std::vector<KeyHelp> out;
    if (m_work == Work::Objects) out = {{"Left mouse", "choose; drag to move"}};
    if (m_work == Work::Collision) out = {{"Left mouse", "choose; drag to move or resize"}};
    if (m_work == Work::Lights) out = {{"Left mouse", "choose; drag to move"}};
    out.push_back({"Shift + click", "choose several"});
    out.push_back({"T / G", "turn (or Shift + wheel)"});
    out.push_back({"R / F", m_work == Work::Lights ? "reach further / less far" : "bigger / smaller"});
    out.push_back({"Page Up / Dn", "raise / lower"});
    out.push_back({"Ctrl + D", "copy beside it"});
    out.push_back({"Ctrl + C, V", "copy, put at the cursor"});
    out.push_back({"Delete", "take it away"});
    out.push_back({"Esc", "let go"});
    return out;
}

}  // namespace eng::editor
