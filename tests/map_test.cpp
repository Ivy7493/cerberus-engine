// eng::map and the editor's document: files (exact round trip, CRLF, broken
// ones refused), hash, chunk borders, sampling against stored values, rays,
// brushes, undo, autosave. Run with `zig build map-test` or `zig build test`;
// argument: tests/maps/hills, a map every system must read and write alike.
#include "eng/editor/MapDocument.h"
#include "eng/map/Brush.h"
#include "eng/map/Items.h"
#include "eng/map/MapFolder.h"
#include "eng/map/Terrain.h"

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>

namespace fs = std::filesystem;
using namespace eng::map;

static int g_failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)

static fs::path g_tmp;

static std::string read(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
static void write(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
static std::string crlf(const std::string& s) {
    std::string out;
    for (char c : s) (c == '\n' ? out += '\r' : out) += c;
    return out;
}
static std::string replaced(std::string s, const std::string& from, const std::string& to) {
    size_t at = s.find(from);
    CHECK(at != std::string::npos);
    return at == std::string::npos ? s : s.replace(at, from.size(), to);
}

// Whole numbers only, so it's the same everywhere: tests/maps/hills is this.
static Terrain hills() {
    Terrain t({{-1, -1}, 2, 2});
    PointRect all = t.points();
    for (int z = all.z0; z <= all.z1; ++z)
        for (int x = all.x0; x <= all.x1; ++x)
            if (x >= 0 || z >= 0)  // chunk -1 -1 stays blank
                t.setOffset(x, z, (x * x * 3 - z * z * 2 + x * z * 5) / 16 + ((x * 7 + z * 13) & 31));
    for (int i = 0; i < 16; ++i) t.setTag(i, 15 - i, uint8_t(i)), t.setPaint(-1 - i, i, uint8_t(255 - i));
    return t;
}
constexpr uint64_t kSolidBits = 0x2b6025b376ddee90ull;
constexpr uint64_t kHillsHash = 0x01412d7aa3144df8ull;

static Map asMap(Terrain t) {
    Map m;
    m.ground = std::move(t);
    return m;
}

static bool same(const Terrain& a, const Terrain& b) {
    if (a.bounds() != b.bounds()) return false;
    PointRect all = a.points();
    for (int z = all.z0; z <= all.z1; ++z)
        for (int x = all.x0; x <= all.x1; ++x)
            if (a.offset(x, z) != b.offset(x, z)) return false;
    for (int z = all.z0 / 2; z <= all.z1 / 2; ++z)
        for (int x = all.x0 / 2; x <= all.x1 / 2; ++x)
            if (a.tag(x, z) != b.tag(x, z) || a.paint(x, z) != b.paint(x, z)) return false;
    return true;
}

static void testFiles(const fs::path& stored) {
    Map map = asMap(hills()), backMap;
    Terrain &t = map.ground, &back = backMap.ground;
    MapFolder folder, other;
    MapErrors errors;
    CHECK(t.hash() == kHillsHash);
    CHECK(folder.create(g_tmp / "hills", map, errors));
    CHECK(folder.unsaved(map).empty());
    CHECK(!fs::exists(g_tmp / "hills" / "chunk_x-1_z-1.txt"));  // blank
    CHECK(other.load(g_tmp / "hills", backMap, errors));
    CHECK(same(t, back) && back.hash() == kHillsHash);

    // The stored copy, whatever system it was written on, is what we write.
    CHECK(other.load(stored, backMap, errors));
    CHECK(same(t, back) && back.hash() == kHillsHash);
    int files = 0;
    for (const auto& e : fs::directory_iterator(stored)) {
        std::string text = read(e.path());
        CHECK(text.find('\r') == std::string::npos);
        CHECK(text == read(g_tmp / "hills" / e.path().filename()));
        ++files;
    }
    CHECK(files == 4);

    // Loading and writing every chunk again gives the same bytes.
    CHECK(MapFolder::writeSnapshot(g_tmp / "again", backMap, other.filesOnDisk(), errors));
    for (const auto& e : fs::directory_iterator(stored)) CHECK(read(e.path()) == read(g_tmp / "again" / e.path().filename()));

    // CRLF from git on Windows (and Notepad's mark): the same map, nothing
    // unsaved, and what's saved over it is LF again.
    fs::create_directories(g_tmp / "crlf");
    for (const auto& e : fs::directory_iterator(stored)) write(g_tmp / "crlf" / e.path().filename(), "\xEF\xBB\xBF" + crlf(read(e.path())));
    CHECK(other.load(g_tmp / "crlf", backMap, errors));
    CHECK(back.hash() == kHillsHash && other.unsaved(backMap).empty());
    int was = back.offset(3, 3);
    back.setOffset(3, 3, was + 1);
    CHECK(back.hash() != kHillsHash);
    CHECK((other.unsaved(backMap) == std::vector<std::string>{"chunk_x0_z0.txt"}));
    CHECK(other.save(backMap, errors) && other.unsaved(backMap).empty());  // renamed over the old file
    CHECK(read(g_tmp / "crlf" / "chunk_x0_z0.txt").find('\r') == std::string::npos);
    CHECK(read(g_tmp / "crlf" / "chunk_x-1_z0.txt").find('\r') != std::string::npos);  // untouched
    back.setOffset(3, 3, was);
    CHECK(other.save(backMap, errors));
    CHECK(read(g_tmp / "crlf" / "chunk_x0_z0.txt") == read(stored / "chunk_x0_z0.txt"));
    for (const auto& e : fs::directory_iterator(g_tmp / "crlf")) CHECK(e.path().extension() == ".txt");  // no leftovers
    CHECK(errors.empty());

    // Not over something else, nor over what changed behind our back.
    CHECK(!folder.create(stored, map, errors) && errors.size() == 1);
    errors.clear();
    std::string theirs = read(g_tmp / "crlf" / "chunk_x0_z0.txt") + "\n";
    write(g_tmp / "crlf" / "chunk_x0_z0.txt", theirs);
    back.setOffset(3, 3, 0);
    CHECK(!other.save(backMap, errors) && errors.size() == 1);
    CHECK(read(g_tmp / "crlf" / "chunk_x0_z0.txt") == theirs);

    CHECK(mapNameProblem("low-water_2").empty());
    for (const char* bad : {"", "Hollow", "a b", "a/b", "a\\b", "..", "con", "com1"}) CHECK(!mapNameProblem(bad).empty());
}

// One broken file: refused, saying where, and neither the terrain nor the file is touched.
static void refuses(const char* what, const fs::path& stored, const std::string& name, const std::string& text, int line, const char* says) {
    fs::path dir = g_tmp / "broken";
    fs::remove_all(dir);
    fs::create_directories(dir);
    for (const auto& e : fs::directory_iterator(stored)) fs::copy_file(e.path(), dir / e.path().filename());
    write(dir / name, text);
    Map map = asMap(Terrain({{0, 0}, 1, 1}));
    Terrain& t = map.ground;
    t.setOffset(1, 1, 7);
    uint64_t hash = t.hash();
    MapFolder folder;
    MapErrors errors;
    bool ok = !folder.load(dir, map, errors) && errors.size() == 1 && errors[0].file == name && errors[0].line == line &&
              errors[0].message.find(says) != std::string::npos && t.hash() == hash && read(dir / name) == text;
    if (ok) return;
    std::fprintf(stderr, "FAIL broken file: %s: %s\n", what, errors.empty() ? "(no error)" : errors[0].text().c_str());
    ++g_failures;
}

static void testBrokenFiles(const fs::path& stored) {
    const std::string name = "chunk_x0_z0.txt", good = read(stored / name), info = read(stored / "map.txt");
    size_t row = good.find("heights\n") + 8, rowEnd = good.find('\n', row);
    std::string first = good.substr(row, rowEnd - row);
    auto withRow = [&](const std::string& r) { return good.substr(0, row) + r + good.substr(rowEnd); };
    refuses("letters", stored, name, withRow("abc" + first.substr(first.find(' '))), 4, "\"abc\" isn't a whole number");
    refuses("fraction", stored, name, withRow("1.5" + first.substr(first.find(' '))), 4, "isn't a whole number");
    refuses("too high", stored, name, withRow("40000" + first.substr(first.find(' '))), 4, "out of range");
    refuses("huge", stored, name, withRow("99999999999999" + first.substr(first.find(' '))), 4, "out of range");
    refuses("short row", stored, name, withRow(first.substr(first.find(' ') + 1)), 4, "has 31 numbers, not 32");
    refuses("long row", stored, name, withRow(first + " 1"), 4, "has 33 numbers, not 32");
    refuses("missing row", stored, name, good.substr(0, row) + good.substr(rowEnd + 1), 35, "row 32 of 32 of the heights");
    refuses("cut off", stored, name, good.substr(0, rowEnd + 1), 0, "ends too early");
    refuses("empty", stored, name, "", 0, "ends too early");
    refuses("no end", stored, name, replaced(good, "end\n", ""), 0, "ends too early");
    refuses("more after the end", stored, name, good + "5\n", 71, "more after");
    refuses("not text", stored, name, std::string("\0\xff\x01\n\n", 5), 1, "isn't a map file");
    refuses("git's marks", stored, name, withRow("<<<<<<< HEAD\n" + first), 4, "git");
    refuses("newer", stored, name, replaced(good, "eng-map-chunk 1", "eng-map-chunk 2"), 1, "newer editor");
    refuses("copied", stored, name, replaced(good, "chunk 0 0", "chunk -1 0"), 2, "should be called chunk_x-1_z0.txt");
    refuses("paint over 255", stored, name, replaced(good, "paint\n0", "paint\n256"), 54, "out of range (0 to 255)");
    refuses("outside", stored, "chunk_x9_z0.txt", replaced(good, "chunk 0 0", "chunk 9 0"), 0, "outside the map's size");
    refuses("capitals", stored, "Chunk_x-1_z-1.txt", good, 0, "should be called chunk_x-1_z-1.txt");
    refuses("odd name", stored, "chunk_x01_z0.txt", good, 0, "isn't a file this editor knows");
    refuses("unknown file", stored, "notes.txt", "x", 0, "isn't a file this editor knows");
    refuses("map size", stored, "map.txt", replaced(info, "size 2 2", "size 0 2"), 3, "out of range");
    refuses("other ground", stored, "map.txt", replaced(info, "base none", "base delve"), 0, "\"delve\"");
    // Beside the map's files, anything that isn't .txt is left alone.
    write(g_tmp / "hills" / "readme.md", "notes");
    Map map;
    MapFolder folder;
    MapErrors errors;
    CHECK(folder.load(g_tmp / "hills", map, errors));
    CHECK(!folder.load(g_tmp / "nowhere", map, errors) && errors.size() == 1);
}

// ── What stands on it ───────────────────────────────────────────────────────

static Items someItems() {
    Items items;
    Item rock;
    rock.kind = "rocks/big_rock-2";
    rock.x = 1500, rock.z = -12345, rock.y = -1, rock.turn = 359999, rock.scale = 1250;
    items[0x0123456789ab] = rock;
    Item crate;
    crate.kind = "gone-from-the-game", crate.followsGround = false, crate.y = 4050;
    crate.boxes = {{{0, 500, 0}, {1000, 1000, 1000}, 0}, {{-250, 1500, 10}, {500, 1, 2500}, 45000}};
    items[1] = crate;
    crate.kind = "ghost", crate.boxes.emplace();  // nothing solid, on purpose
    items[2] = crate;
    Item wall;
    wall.type = Item::Type::Blocker;
    wall.x = 3000, wall.z = 4000, wall.size = {4000, 2500, 100}, wall.turn = 90000;
    items[0xffffffffffff] = wall;
    Item lamp;
    lamp.type = Item::Type::Light;
    lamp.y = 2200, lamp.color = {255, 0, 7}, lamp.reach = 8750, lamp.strength = 0;
    items[0xa] = lamp;
    return items;
}

static void testItemFiles(const fs::path& stored) {
    const Items items = someItems();
    Map map = asMap(hills()), back;
    MapFolder folder, other;
    MapErrors errors;
    CHECK(folder.create(g_tmp / "items", map, errors));
    CHECK(!fs::exists(g_tmp / "items" / "objects.txt") && !fs::exists(g_tmp / "items" / "sky.txt"));
    map.items = items;
    Sky sky;
    sky.sunTurn = 12345, sky.fogEnd = 90500, sky.mistTop = -2500, sky.mistDepth = 4000, sky.sky = {1, 2, 3};
    map.sky = sky;
    CHECK((folder.unsaved(map) == std::vector<std::string>{"objects.txt", "sky.txt"}));
    CHECK(folder.save(map, errors) && folder.unsaved(map).empty());
    CHECK(other.load(g_tmp / "items", back, errors) && back.items == items && back.sky == sky && back.ground.hash() == kHillsHash);

    // The stored copy is what we write, on every system.
    fs::path old = stored.parent_path() / "items";
    CHECK(other.load(old, back, errors) && back.items == items && back.sky == sky);
    for (const char* name : {"objects.txt", "sky.txt"}) CHECK(read(old / name) == read(g_tmp / "items" / name));
    const std::string text = read(old / "objects.txt");
    write(g_tmp / "items" / "objects.txt", "\xEF\xBB\xBF" + crlf(text));
    CHECK(other.load(g_tmp / "items", back, errors) && back.items == items && other.unsaved(back).empty());

    // Taking everything off is saved too.
    back.items.clear(), back.sky.reset();
    CHECK(other.save(back, errors) && other.unsaved(back).empty());
    CHECK(other.load(g_tmp / "items", back, errors) && back.items.empty() && !back.sky);
    CHECK(errors.empty());
    for (const MapError& e : errors) std::fprintf(stderr, "  %s\n", e.text().c_str());

    // Two people's changes to different things: git's own three-way merge does
    // it line by line, so one thing's lines must not depend on another's.
    Items moved = items;
    moved.erase(1);
    moved[0xb] = items.at(0xa);
    map.items = moved;
    MapFolder::writeSnapshot(g_tmp / "moved", map, {"objects.txt"}, errors);
    std::string less = read(g_tmp / "moved" / "objects.txt");
    size_t at = text.find("object 000000000001\n"), to = text.find("object 000000000002\n");
    size_t in = less.find("light 00000000000b\n"), out = less.find("object 0123456789ab\n");
    CHECK(at < to && in < out && out != std::string::npos);
    CHECK(text.substr(0, at) + text.substr(to) == less.substr(0, in) + less.substr(out));

    const std::string name = "objects.txt";
    refuses("a kind with a space", stored, name, replaced(text, "kind ghost", "kind big ghost"), 14, "expected \"kind\"");
    refuses("a kind in capitals", stored, name, replaced(text, "kind ghost", "kind Ghost"), 14, "can't be a kind");
    refuses("four decimals", stored, name, replaced(text, "height 4.05", "height 4.0501"), 6, "more than three decimals");
    refuses("not a number", stored, name, replaced(text, "height 4.05", "height 4,05"), 6, "\"4,05\" isn't a number");
    refuses("half a number", stored, name, replaced(text, "height 4.05", "height 4."), 6, "isn't a number");
    refuses("far too big", stored, name, replaced(text, "height 4.05", "height 99999999999999999999"), 6, "out of range (-100000 to 100000)");
    refuses("a whole turn", stored, name, replaced(text, "turn 359.999", "turn 360"), 32, "out of range (0 to 359.999)");
    refuses("no box", stored, name, replaced(text, "boxes 2", "boxes 3"), 12, "expected \"box\" and 7 numbers");
    refuses("a flat box", stored, name, replaced(text, "0.5 0.001 2.5", "0.5 0 2.5"), 11, "more than 0");
    refuses("the same id", stored, name, replaced(text, "object 000000000002", "object 000000000001"), 13, "two things with the id 000000000001");
    refuses("a short id", stored, name, replaced(text, "object 000000000002", "object 2"), 13, "isn't an id");
    refuses("unknown thing", stored, name, replaced(text, "light 0", "sound 0"), 21, "expected \"object\"");
    refuses("colour", stored, name, replaced(text, "color 255 0 7", "color 256 0 7"), 24, "out of range (0 to 255)");
    refuses("cut off", stored, name, replaced(text, "\nend\n", "\n"), 0, "ends too early");
    refuses("git's marks", stored, name, replaced(text, "object 000000000002", "=======\nobject 000000000002"), 13, "git");
    refuses("sky", stored, "sky.txt", replaced(read(old / "sky.txt"), "fog 0 90.5", "fog 0"), 10, "\"fog\" and 2 numbers");
}

static void testItemsInTheWorld() {
    // Angles: exact at the quarters, and near enough to the real thing between.
    for (int turn = -720000; turn <= 720000; turn += 1237) {
        SinCos t = sinCos(turn);
        CHECK(std::abs(double(t.sin) - std::sin(turn * 3.14159265358979 / 180000)) < 1e-7 &&
              std::abs(double(t.cos) - std::cos(turn * 3.14159265358979 / 180000)) < 1e-7);
    }
    CHECK(sinCos(90000).sin == 1.0f && sinCos(90000).cos == 0.0f && sinCos(180000).cos == -1.0f && sinCos(-90000).sin == -1.0f);

    Terrain ground = hills();
    Item item;
    item.x = 3300, item.z = 5100, item.y = 250;
    const float at = ground.sampleHeight(3.3f, 5.1f);
    CHECK(itemPos(item, ground).y == at + 0.25f);
    ground.setOffset(6, 10, ground.offset(6, 10) + 200);  // it rides on the ground...
    CHECK(itemPos(item, ground).y > at + 0.25f);
    item.followsGround = false;  // ...or doesn't
    CHECK(itemPos(item, ground).y == 0.25f);
    for (bool follows : {false, true}) {
        item.followsGround = follows;
        setItemPos(item, {-7.5f, 3.0f, 2.25f}, ground);
        CHECK(glm::distance(itemPos(item, ground), glm::vec3(-7.5f, 3.0f, 2.25f)) < 0.002f && item.x == -7500);
    }

    // What's solid: a kind's own boxes, an item's instead of them, blockers; no lights, nothing for unknown kinds.
    const std::vector<Box> rockBoxes{{{0, 1000, 500}, {2000, 2000, 1000}, 0}};
    auto kinds = [&](std::string_view kind) { return kind == "rocks/big_rock-2" || kind == "ghost" ? &rockBoxes : nullptr; };
    Items items = someItems();
    std::vector<SolidBox> solid = solidBoxes(items, ground, kinds);
    CHECK(solid.size() == 4 && solid[0].item == 1 && solid[1].item == 1 && solid[2].item == 0x0123456789ab && solid[3].item == 0xffffffffffff);
    CHECK(solid[2].half == glm::vec3(1.25f, 1.25f, 0.625f));
    items[1].boxes.reset();
    CHECK(solidBoxes(items, ground, kinds).size() == 2 && solidBoxes(items, ground, {}).size() == 1);

    // Turned a quarter left, what was ahead (+Z) is at +X.
    Terrain flat({{-1, -1}, 2, 2});
    Item rock = items[0x0123456789ab];
    rock.x = 1000, rock.z = 2000, rock.y = 0, rock.turn = 90000, rock.scale = 2000;
    SolidBox b = solidBox(rock, rockBoxes[0], flat);
    CHECK(b.center == glm::vec3(2, 2, 2) && b.half == glm::vec3(2, 2, 1));
    CHECK(b.contains({2.9f, 0.1f, 3.9f}) && !b.contains({3.9f, 0.1f, 2.0f}));
    auto hit = b.raycast({10, 1, 2}, {-1, 0, 0});
    CHECK(hit && std::abs(*hit - 7.0f) < 1e-5f && !b.raycast({10, 1, 2}, {1, 0, 0}) && !b.raycast({10, 5, 2}, {-1, 0, 0}));
    CHECK(glm::distance(b.toLocal(b.toWorld({0.3f, 0.2f, -0.7f})), glm::vec3(0.3f, 0.2f, -0.7f)) < 1e-5f);

    // The same bits on every machine and build.
    uint64_t h = 14695981039346656037ull;
    auto add = [&](float v) { h = (h ^ std::bit_cast<uint32_t>(v)) * 1099511628211ull; };
    Terrain land = hills();
    Item k = rock;
    for (int i = 0; i < 500; ++i) {
        k.x = (i * 7919) % 30000 - 15000, k.z = (i * 104729) % 30000 - 15000, k.turn = wrapTurn(i * 77777), k.scale = 100 + i * 13;
        SolidBox s = solidBox(k, {{i, 2 * i, -3 * i}, {i + 1, 500, 700}, wrapTurn(i * 31337)}, land);
        for (int a = 0; a < 3; ++a) add(s.center[a]), add(s.half[a]);
        add(s.turn.sin), add(s.turn.cos);
        glm::vec3 l = s.toLocal({1.7f, 2.9f, -0.3f});
        for (int a = 0; a < 3; ++a) add(l[a]);
    }
    CHECK(h == kSolidBits);
    if (h != kSolidBits) std::fprintf(stderr, "0x%016llxull\n", (unsigned long long)h);
    CHECK(glm::distance(sunDirection({.sunTurn = 90000, .sunHeight = 0}), glm::vec3(1, 0, 0)) < 1e-6f);
}

static void testPaint() {
    using eng::editor::MapDocument;
    MapErrors errors;
    MapDocument d;
    CHECK(d.create(g_tmp / "painted", {{-1, -1}, 2, 2}, errors));
    std::vector<ChunkCoord> redrawn;
    d.chunksChanged = [&](const Terrain&, const std::vector<ChunkCoord>& c) { redrawn = c; };
    auto stroke = [&](uint8_t surface, float radius, glm::vec2 from, glm::vec2 to) {
        PaintStroke s;
        s.begin(surface);
        d.groundChanged(s.advance(d.terrain(), radius, from.x, from.y));
        d.groundChanged(s.advance(d.terrain(), radius, to.x, to.y));
        auto edit = std::make_shared<PaintEdit>(s.finish(d.terrain()));
        d.history.push({"Paint", [&d, edit] { d.groundChanged(edit->undo(d.terrain())); }, [&d, edit] { d.groundChanged(edit->redo(d.terrain())); }, edit->bytes()});
        return edit->tiles.size();
    };
    const uint64_t blank = d.terrain().hash();
    CHECK(stroke(3, 0.5f, {-0.9f, 5.1f}, {-0.9f, 5.1f}) == 1 && d.terrain().paint(-1, 5) == 3);  // the smallest: one tile
    CHECK(redrawn.size() == 2);  // its neighbour's edge has its colour too
    CHECK(stroke(3, 0.5f, {-0.9f, 5.1f}, {-0.9f, 5.1f}) == 0);
    const uint64_t one = d.terrain().hash();
    CHECK(stroke(200, 1.5f, {-14.0f, -14.0f}, {14.0f, 14.0f}) > 60);  // fast: no gaps
    for (int i = -14; i < 14; ++i) CHECK(d.terrain().paint(i, i) == 200);
    stroke(7, 4.0f, {15.0f, 15.0f}, {40.0f, 40.0f});  // off the map's edge
    const uint64_t all = d.terrain().hash();
    CHECK(d.save(errors));
    MapDocument again;
    CHECK(again.open(g_tmp / "painted", errors) && again.terrain().hash() == all && again.terrain().paint(3, 3) == 200);
    // Tags go the same way, and leave the paint alone.
    PaintStroke tags;
    tags.begin(7, TileLayer::Tag);
    tags.advance(again.terrain(), 0.5f, 3.5f, 3.5f);
    const PaintEdit tagged = tags.finish(again.terrain());
    CHECK(tagged.tiles.size() == 1 && again.terrain().tag(3, 3) == 7 && again.terrain().paint(3, 3) == 200);
    tagged.undo(again.terrain());
    CHECK(again.terrain().hash() == all);
    d.history.undo(), d.history.undo(), d.history.undo();
    CHECK(d.terrain().hash() == one);
    CHECK(d.history.undo() && d.terrain().hash() == blank);
    while (d.history.redo()) {}
    CHECK(d.terrain().hash() == all && errors.empty());
}

static void testItemsUndo() {
    using namespace eng::editor;
    MapErrors errors;
    MapDocument d({}, 10.0f);
    CHECK(d.create(g_tmp / "placed", {{-1, -1}, 2, 2}, errors));
    std::vector<Items> was{d.items()};
    auto step = [&](const char* label, ItemsBefore before, auto change) {
        change();
        d.itemsChanged();
        d.commitItems(label, before);
        was.push_back(d.items());
    };
    Item rock;
    rock.kind = "rock";
    step("Place", {{5, std::nullopt}, {6, std::nullopt}}, [&] { d.items()[5] = rock, d.items()[6] = rock; });
    step("Move", {{5, rock}, {6, rock}}, [&] { d.items()[5].x = 4000; });  // 6 is as it was
    step("Boxes", {{6, rock}}, [&] { d.items()[6].boxes = {Box{}, Box{}}; });
    step("Delete", {{5, d.items()[5]}}, [&] { d.items().erase(5); });
    for (size_t i = was.size() - 1; i-- > 0;) CHECK(d.history.undo() && d.items() == was[i]);
    CHECK(!d.history.undo());
    d.tick(0.0f, false, errors);
    CHECK(!d.unsaved());
    for (size_t i = 1; i < was.size(); ++i) CHECK(d.history.redo() && d.items() == was[i]);
    d.commitItems("Nothing", {{6, d.items()[6]}, {99, std::nullopt}});
    Sky dusk;
    dusk.sunHeight = 8000;
    d.setSky(dusk);
    d.commitSky("Sky", std::nullopt);
    d.setSky(std::nullopt), d.commitSky("Usual sky", dusk);
    CHECK(!d.sky() && d.history.undo()->label == "Usual sky" && d.sky() == dusk);
    CHECK(d.history.undo()->label == "Sky" && !d.sky());
    CHECK(d.history.undo()->label == "Delete" && d.items() == was[3]);
    d.history.redo(), d.history.redo();

    // The spare copy has them too, and it's taken as it is: gone things stay gone.
    CHECK(d.save(errors));
    d.items().clear(), d.itemsChanged();
    d.setSky(std::nullopt);
    d.items()[7] = rock;
    CHECK(d.tick(11.0f, false, errors));
    MapDocument next;
    CHECK(next.open(g_tmp / "placed", errors) && next.items() == was.back() && next.sky() == dusk && next.hasAutosave());
    CHECK(next.restoreAutosave(errors) && next.unsaved() && next.items() == d.items() && !next.sky());
    CHECK(next.save(errors) && next.open(g_tmp / "placed", errors) && next.items().size() == 1 && !next.sky());
    CHECK(errors.empty());
}

static void testGround() {
    // Borders: chunk 0's far edge is chunk 1's first row, from either side.
    Terrain t = hills();
    for (float z : {-15.75f, -0.25f, 0.0f, 3.3f, 15.9f}) {
        float at = t.sampleHeight(0.0f, z);
        CHECK(std::abs(t.sampleHeight(-1.0f / 8192, z) - at) < 0.01f);
        CHECK(std::abs(t.sampleHeight(1.0f / 8192, z) - at) < 0.01f);
    }
    PointRect all = t.points();
    for (int z = all.z0; z <= all.z1; ++z)
        for (int x = all.x0; x <= all.x1; ++x) CHECK(t.sampleHeight(float(x) / 2, float(z) / 2) == float(t.height(x, z)) / 64);
    CHECK(t.sampleHeight(500.0f, 3.0f) == t.sampleHeight(16.0f, 3.0f));  // past the edge: carries on
    CHECK(t.sampleHeight(NAN, NAN) == t.sampleHeight(-16.0f, -16.0f));

    // One point changes what's drawn in every chunk that touches it.
    Bounds b = t.bounds();
    CHECK(chunksShowing(b, {0, 0, 0, 0}).size() == 4);
    CHECK(chunksShowing(b, {5, 5, 5, 5}).size() == 1);
    CHECK(chunksShowing(b, {31, 10, 31, 10}).size() == 1);
    CHECK(chunksShowing(b, {-1, 10, -1, 10}).size() == 2);

    // The same bits on every machine and build.
    static const uint32_t kStored[] = {
        0xc057ffe0u, 0xc040a7a0u, 0xbfc8ef40u, 0x3ea07f80u, 0x00000000u, 0x00000000u, 0xbf215880u, 0x00000000u,
        0xbf6ad640u, 0x00000000u, 0x3ec05100u, 0xbf132a00u, 0xbfe2fac0u, 0xbf635c80u, 0xbf5c0580u, 0xbf6a8d00u,
        0xbfbd6ae0u, 0xc046c580u, 0x3ffb7280u, 0x3fca8b20u, 0xbf8990c0u, 0x406b9bb0u, 0x3ecae200u, 0x40a092d0u,
    };
    int i = 0;
    bool print = false;
    for (int k = 0; k < 24; ++k) {
        float x = -15.9f + float(k) * 1.3717f, z = 15.3f - float(k * k % 29) * 1.0931f;
        auto bits = std::bit_cast<uint32_t>(t.sampleHeight(x, z));
        if (i >= int(std::size(kStored)) || bits != kStored[i]) print = true;
        ++i;
    }
    CHECK(!print);
    if (print)
        for (int k = 0; k < 24; ++k)
            std::fprintf(stderr, "0x%08xu, ", std::bit_cast<uint32_t>(t.sampleHeight(-15.9f + float(k) * 1.3717f, 15.3f - float(k * k % 29) * 1.0931f)));

    // Over a game's own ground: zero where untouched, and the base in height().
    BaseGround base{"slope", [](int px, int) { return px * 10; }};
    Terrain over({{0, 0}, 2, 1}, base);
    CHECK(over.sampleOffset(7.3f, 2.1f) == 0.0f && over.sampleHeight(2.0f, 1.0f) == 40.0f / 64);
    over.setOffset(4, 2, 64);
    CHECK(over.sampleOffset(2.0f, 1.0f) == 1.0f && over.height(4, 2) == 104);
    Terrain plain({{0, 0}, 2, 1});
    plain.setOffset(4, 2, 64);
    CHECK(plain.hash() != over.hash());
}

static void testRays() {
    Terrain t({{-1, -1}, 2, 2});
    auto down = t.raycast({3.3f, 10.0f, -4.7f}, {0, -1, 0});
    CHECK(down && std::abs(down->distance - 10.0f) < 1e-4f && down->pos.x == 3.3f);
    auto slant = t.raycast({0.0f, 5.0f, 0.0f}, {1, -1, 0});
    CHECK(slant && glm::distance(slant->pos, glm::vec3(5, 0, 0)) < 1e-3f);
    CHECK(!t.raycast({0, 5, 0}, {0, 1, 0}));
    CHECK(!t.raycast({0, 5, 0}, {1, 0, 0}));
    CHECK(!t.raycast({100, 5, 0}, {1, -1, 0}));
    auto outside = t.raycast({-26.0f, 11.0f, 0.5f}, {1, -1, 0});  // from beyond the map
    CHECK(outside && glm::distance(outside->pos, glm::vec3(-15, 0, 0.5f)) < 1e-3f);
    // A wall on the way is hit before the ground behind it.
    for (int z = -8; z <= 8; ++z) t.setOffset(8, z, 4 * 64);
    auto wall = t.raycast({0.0f, 2.0f, 0.0f}, {1, 0, 0});
    CHECK(wall && std::abs(wall->pos.x - 3.75f) < 1e-3f);
    // Every ray from above meets the surface where sampling says it is.
    t = hills();
    for (int i = 0; i < 400; ++i) {
        glm::vec3 to(std::sin(float(i) * 1.7f) * 14.0f, 0.0f, std::cos(float(i) * 2.3f) * 14.0f), from(2.0f, 300.0f, 1.0f);
        auto hit = t.raycast(from, to - from);
        CHECK(hit && std::abs(hit->pos.y - t.sampleHeight(hit->pos.x, hit->pos.z)) < 0.01f);
    }
}

static void sculpt(eng::editor::MapDocument& d, Brush b, glm::vec2 from, glm::vec2 to, float seconds, int frames) {
    Stroke s;
    s.begin(d.terrain(), b.tool, from.x, from.y);
    for (int i = 1; i <= frames; ++i) {
        glm::vec2 at = glm::mix(from, to, float(i) / float(frames));
        d.groundChanged(s.advance(d.terrain(), b, at.x, at.y, seconds / float(frames)));
    }
    auto edit = std::make_shared<HeightEdit>(s.finish(d.terrain()));
    d.history.push({brushName(b.tool), [&d, edit] { d.groundChanged(edit->undo(d.terrain())); },
                    [&d, edit] { d.groundChanged(edit->redo(d.terrain())); }, edit->bytes()});
}

static void testBrushesAndUndo() {
    using eng::editor::MapDocument;
    MapErrors errors;
    MapDocument d({}, 10.0f);
    size_t redrawn = 0;
    d.chunksChanged = [&](const Terrain&, const std::vector<ChunkCoord>& c) { redrawn += c.size(); };
    CHECK(d.create(g_tmp / "sculpted", {{-1, -1}, 2, 2}, errors));
    CHECK(!d.unsaved());
    std::vector<uint64_t> hashes{d.terrain().hash()};
    // Across the corner where four chunks meet.
    const std::pair<BrushTool, float> strokes[] = {{BrushTool::Raise, 1.0f}, {BrushTool::Lower, 0.3f}, {BrushTool::Smooth, 0.5f}, {BrushTool::Flatten, 0.8f}};
    for (auto [tool, seconds] : strokes) {
        sculpt(d, {tool, 5.0f, 0.5f}, {-3, -2}, {3, 2}, seconds, 40);
        hashes.push_back(d.terrain().hash());
        CHECK(hashes.back() != hashes[hashes.size() - 2]);
    }
    CHECK(d.unsaved() && redrawn > 0);
    for (size_t i = hashes.size() - 1; i-- > 0;) CHECK(d.history.undo() && d.terrain().hash() == hashes[i]);
    CHECK(!d.history.undo());
    d.tick(0.0f, false, errors);
    CHECK(!d.unsaved());  // undone all the way back to the files
    for (size_t i = 1; i < hashes.size(); ++i) CHECK(d.history.redo() && d.terrain().hash() == hashes[i]);
    CHECK(!d.history.redo());
    d.history.undo();
    sculpt(d, {BrushTool::Raise, 2.0f, 0.5f}, {5, 5}, {5, 5}, 0.1f, 3);
    CHECK(!d.history.canRedo());

    // An editor that dies here leaves a spare copy, which the next one offers.
    CHECK(!d.tick(5.0f, false, errors) && !d.hasAutosave());
    CHECK(!d.tick(6.0f, true, errors));  // not in the middle of a stroke
    CHECK(d.tick(6.0f, false, errors) && d.hasAutosave());
    CHECK(read(g_tmp / ".autosave" / ".gitignore") == "*\n");
    {
        MapDocument next;
        CHECK(next.open(g_tmp / "sculpted", errors) && next.hasAutosave() && !next.unsaved());
        CHECK(next.restoreAutosave(errors) && next.unsaved() && next.terrain().hash() == d.terrain().hash());
    }
    CHECK(d.save(errors) && !d.unsaved() && !d.hasAutosave());
    MapDocument again;
    CHECK(again.open(g_tmp / "sculpted", errors) && again.terrain().hash() == d.terrain().hash() && !again.hasAutosave());
    CHECK(again.saveAs(g_tmp / "copy", errors) && again.name() == "copy");
    CHECK(errors.empty());

    // The same hill at 20, 60 and 240 frames a second.
    Terrain hill[3];
    for (int k = 0; k < 3; ++k) {
        hill[k] = Terrain({{-1, -1}, 2, 2});
        Stroke s;
        Brush b{BrushTool::Raise, 4.0f, 0.5f};
        int frames = k == 0 ? 20 : k == 1 ? 60 : 240;
        s.begin(hill[k], b.tool, 0, 0);
        s.advance(hill[k], b, 0, 0, 0.0f);
        for (int i = 0; i < frames; ++i) s.advance(hill[k], b, 0, 0, 1.0f / float(frames));
        s.finish(hill[k]);
    }
    CHECK(hill[0].offset(0, 0) > 100);
    CHECK(same(hill[0], hill[1]) && same(hill[1], hill[2]));

    // Flatten gets exactly to the height first pressed, over a game's ground too.
    Terrain over({{-1, -1}, 2, 2}, {"slope", [](int px, int) { return px * 10; }});
    Stroke s;
    s.begin(over, BrushTool::Flatten, 2.0f, 0.0f);
    for (int i = 0; i < 300; ++i) s.advance(over, {BrushTool::Flatten, 6.0f, 1.0f}, 2.0f, 0.0f, 1.0f / 60);
    s.finish(over);
    CHECK(over.height(4, 0) == 40 && over.height(8, 0) == 40 && over.height(0, 3) == 40);

    // The oldest steps go when undo holds too much; the newest never does.
    eng::editor::History h(100);
    int undone = 0;
    for (int i = 0; i < 5; ++i) h.push({"x", [&] { ++undone; }, [] {}, 40});
    CHECK(h.bytes() == 80);
    while (h.undo()) {}
    CHECK(undone == 2);
    h.push({"big", [] {}, [] {}, 1000});
    CHECK(h.canUndo() && !h.canRedo() && h.bytes() == 1000);
}

int main(int argc, char** argv) {
    if (argc < 2) return std::fprintf(stderr, "usage: map_test tests/maps/hills\n"), 2;
    if (!std::strcmp(argv[1], "--write")) {  // to make tests/maps/hills afresh
        MapFolder f;
        MapErrors errors;
        std::printf("%d, hash 0x%016llxull\n", f.create(argv[2], asMap(hills()), errors), (unsigned long long)hills().hash());
        return 0;
    }
    g_tmp = fs::temp_directory_path() / ("eng_map_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(g_tmp);
    testFiles(argv[1]);
    testBrokenFiles(argv[1]);
    testItemFiles(argv[1]);
    testItemsInTheWorld();
    testItemsUndo();
    testPaint();
    testGround();
    testRays();
    testBrushesAndUndo();
    fs::remove_all(g_tmp);
    if (g_failures) return std::fprintf(stderr, "map_test: %d failures\n", g_failures), 1;
    std::printf("map_test: all passed\n");
}
