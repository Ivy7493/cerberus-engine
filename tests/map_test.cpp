// eng::map and the editor's document: files (exact round trip, CRLF, broken
// ones refused), hash, chunk borders, sampling against stored values, rays,
// brushes, undo, autosave. Run with `zig build map-test` or `zig build test`;
// argument: tests/maps/hills, a map every system must read and write alike.
#include "eng/editor/MapDocument.h"
#include "eng/map/Brush.h"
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
constexpr uint64_t kHillsHash = 0x01412d7aa3144df8ull;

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
    Terrain t = hills(), back;
    MapFolder folder, other;
    MapErrors errors;
    CHECK(t.hash() == kHillsHash);
    CHECK(folder.create(g_tmp / "hills", t, errors));
    CHECK(folder.unsaved(t).empty());
    CHECK(!fs::exists(g_tmp / "hills" / "chunk_x-1_z-1.txt"));  // blank
    CHECK(other.load(g_tmp / "hills", back, errors));
    CHECK(same(t, back) && back.hash() == kHillsHash);

    // The stored copy, whatever system it was written on, is what we write.
    CHECK(other.load(stored, back, errors));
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
    CHECK(MapFolder::writeSnapshot(g_tmp / "again", back, other.chunksOnDisk(), errors));
    for (const auto& e : fs::directory_iterator(stored)) CHECK(read(e.path()) == read(g_tmp / "again" / e.path().filename()));

    // CRLF from git on Windows (and Notepad's mark): the same map, nothing
    // unsaved, and what's saved over it is LF again.
    fs::create_directories(g_tmp / "crlf");
    for (const auto& e : fs::directory_iterator(stored)) write(g_tmp / "crlf" / e.path().filename(), "\xEF\xBB\xBF" + crlf(read(e.path())));
    CHECK(other.load(g_tmp / "crlf", back, errors));
    CHECK(back.hash() == kHillsHash && other.unsaved(back).empty());
    int was = back.offset(3, 3);
    back.setOffset(3, 3, was + 1);
    CHECK(back.hash() != kHillsHash);
    CHECK((other.unsaved(back) == std::vector<ChunkCoord>{ChunkCoord{0, 0}}));
    CHECK(other.save(back, errors) && other.unsaved(back).empty());  // renamed over the old file
    CHECK(read(g_tmp / "crlf" / "chunk_x0_z0.txt").find('\r') == std::string::npos);
    CHECK(read(g_tmp / "crlf" / "chunk_x-1_z0.txt").find('\r') != std::string::npos);  // untouched
    back.setOffset(3, 3, was);
    CHECK(other.save(back, errors));
    CHECK(read(g_tmp / "crlf" / "chunk_x0_z0.txt") == read(stored / "chunk_x0_z0.txt"));
    for (const auto& e : fs::directory_iterator(g_tmp / "crlf")) CHECK(e.path().extension() == ".txt");  // no leftovers
    CHECK(errors.empty());

    // Not over something else, nor over what changed behind our back.
    CHECK(!folder.create(stored, t, errors) && errors.size() == 1);
    errors.clear();
    std::string theirs = read(g_tmp / "crlf" / "chunk_x0_z0.txt") + "\n";
    write(g_tmp / "crlf" / "chunk_x0_z0.txt", theirs);
    back.setOffset(3, 3, 0);
    CHECK(!other.save(back, errors) && errors.size() == 1);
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
    Terrain t({{0, 0}, 1, 1});
    t.setOffset(1, 1, 7);
    uint64_t hash = t.hash();
    MapFolder folder;
    MapErrors errors;
    bool ok = !folder.load(dir, t, errors) && errors.size() == 1 && errors[0].file == name && errors[0].line == line &&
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
    refuses("unknown file", stored, "objects.txt", "x", 0, "isn't a file this editor knows");
    refuses("map size", stored, "map.txt", replaced(info, "size 2 2", "size 0 2"), 3, "out of range");
    refuses("other ground", stored, "map.txt", replaced(info, "base none", "base delve"), 0, "\"delve\"");
    // Beside the map's files, anything that isn't .txt is left alone.
    write(g_tmp / "hills" / "readme.md", "notes");
    Terrain t;
    MapFolder folder;
    MapErrors errors;
    CHECK(folder.load(g_tmp / "hills", t, errors));
    CHECK(!folder.load(g_tmp / "nowhere", t, errors) && errors.size() == 1);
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
        std::printf("%d, hash 0x%016llxull\n", f.create(argv[2], hills(), errors), (unsigned long long)hills().hash());
        return 0;
    }
    g_tmp = fs::temp_directory_path() / ("eng_map_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(g_tmp);
    testFiles(argv[1]);
    testBrokenFiles(argv[1]);
    testGround();
    testRays();
    testBrushesAndUndo();
    fs::remove_all(g_tmp);
    if (g_failures) return std::fprintf(stderr, "map_test: %d failures\n", g_failures), 1;
    std::printf("map_test: all passed\n");
}
