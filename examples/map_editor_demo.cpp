// eng::editor demo: a map editor with a few plain shapes to build from. What a
// game supplies of its own (docs/map-editor.md) is in demoGame().
//
//   zig build map-editor-demo                    # pick or make a map (kept in maps/)
//   zig build map-editor-demo -- maps/hollow     # straight into one
//   zig build map-editor-demo -- --maps dir      # keep maps somewhere else
//   ... -- maps/hollow --screenshot out.png      # draw it, save the picture, quit
//   ... -- --no-vsync                          # keeps going while hidden (scripted tests)
#include "eng/editor/Editor.h"
#include "eng/editor/ItemTool.h"
#include "eng/editor/PaintTool.h"
#include "eng/editor/SkyTool.h"
#include "eng/editor/TerrainMeshes.h"
#include "eng/editor/TerrainTool.h"
#include "eng/platform/FrameLimiter.h"
#include "eng/platform/Input.h"
#include "eng/platform/Window.h"
#include "eng/render/Renderer2D.h"
#include "eng/render3d/Renderer3D.h"
#include "eng/ui/Ui.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
namespace editor = eng::editor;

namespace {

// Next to the program when it's been copied somewhere, else in the engine's source.
std::string findFont(const char* program) {
    std::error_code ec;
    for (const fs::path& dir : {fs::path(program).parent_path() / "fonts", fs::path("fonts"), fs::path("examples/fonts")})
        if (fs::path p = dir / "AdwaitaSans-Regular.ttf"; fs::exists(p, ec)) return p.string();
    return "";
}

// ── What the game supplies ──────────────────────────────────────────────────

struct Shape {
    const char *name, *label, *category;
    void (*build)(eng::MeshData&);
    glm::vec3 min, max;
    std::vector<eng::map::Box> boxes;  // thousandths: middle, size, turn
    glm::vec3 glow{0.0f};
};

glm::mat4 at(float x, float y, float z) { return glm::translate(glm::mat4(1.0f), {x, y, z}); }

const std::vector<Shape>& shapes() {
    static const std::vector<Shape> all = {
        {"rock", "Rock", "Nature",
         [](eng::MeshData& m) { m.addSphere(glm::scale(at(0, 0.35f, 0), {1.0f, 0.8f, 0.9f}), 0.7f, 2, {0.55f, 0.54f, 0.52f, 1}, false, 0.25f, 7); },
         {-0.75f, 0, -0.7f}, {0.75f, 0.95f, 0.7f}, {{{0, 400, 0}, {1200, 900, 1100}, 0}}},
        {"tree", "Tree", "Nature",
         [](eng::MeshData& m) {
             m.addCylinder(glm::mat4(1.0f), 0.22f, 0.13f, 1.6f, 8, {0.42f, 0.29f, 0.19f, 1});
             m.addSphere(at(0, 2.5f, 0), 1.15f, 2, {0.32f, 0.50f, 0.22f, 1}, false, 0.2f, 3);
             m.addSphere(at(0.55f, 1.95f, 0.3f), 0.7f, 2, {0.36f, 0.55f, 0.25f, 1}, false, 0.2f, 5);
         },
         {-1.2f, 0, -1.2f}, {1.3f, 3.6f, 1.2f}, {{{0, 900, 0}, {450, 1800, 450}, 0}}},
        {"crate", "Crate", "Built",
         [](eng::MeshData& m) {
             m.addBox(at(0, 0.5f, 0), glm::vec3(0.92f), {0.66f, 0.48f, 0.29f, 1});
             for (float y : {0.06f, 0.94f})
                 for (float s : {-0.46f, 0.46f}) {
                     m.addBox(at(0, y, s), {1.0f, 0.12f, 0.08f}, {0.50f, 0.35f, 0.20f, 1});
                     m.addBox(at(s, y, 0), {0.08f, 0.12f, 1.0f}, {0.50f, 0.35f, 0.20f, 1});
                 }
         },
         {-0.5f, 0, -0.5f}, {0.5f, 1, 0.5f}, {{{0, 500, 0}, {1000, 1000, 1000}, 0}}},
        {"wall", "Wall", "Built",
         [](eng::MeshData& m) {
             m.addBox(at(0, 0.9f, 0), {4.0f, 1.8f, 0.4f}, {0.62f, 0.60f, 0.56f, 1});
             m.addBox(at(0, 1.86f, 0), {4.1f, 0.14f, 0.55f}, {0.48f, 0.46f, 0.44f, 1});
         },
         {-2.05f, 0, -0.3f}, {2.05f, 1.93f, 0.3f}, {{{0, 960, 0}, {4000, 1920, 500}, 0}}},
        {"lamp", "Lamp", "Built",
         [](eng::MeshData& m) {
             m.addCylinder(glm::mat4(1.0f), 0.09f, 0.06f, 2.0f, 8, {0.25f, 0.24f, 0.26f, 1});
             m.addCylinder(at(0, 2.32f, 0), 0.24f, 0.0f, 0.2f, 6, {0.25f, 0.24f, 0.26f, 1});
         },
         {-0.25f, 0, -0.25f}, {0.25f, 2.55f, 0.25f}, {{{0, 1200, 0}, {300, 2400, 300}, 0}}, {1.0f, 0.78f, 0.42f}},
    };
    return all;
}

editor::Game demoGame(eng::Renderer3D& r3d) {
    editor::Game game;
    eng::MeshData pane;
    pane.addBox(at(0, 2.16f, 0), {0.26f, 0.32f, 0.26f}, {1, 1, 1, 1});
    const eng::MeshId glass = r3d.createMesh(pane);
    for (const Shape& s : shapes()) {
        eng::MeshData data;
        s.build(data);
        const eng::MeshId mesh = r3d.createMesh(data);
        auto draw = [mesh, glass, glow = s.glow](eng::Renderer3D& r, const glm::mat4& where, const eng::DrawParams3D& params) {
            r.draw(mesh, where, params);
            if (glow == glm::vec3(0.0f)) return;
            eng::DrawParams3D lit = params;
            lit.emissive = glow;
            r.draw(glass, where, lit);
        };
        game.kinds.push_back({s.name, s.label, s.category, draw, s.min, s.max, s.boxes});
    }
    game.surfaces = {{0, "Grass", {0.40f, 0.50f, 0.27f}},
                     {1, "Path", {0.60f, 0.49f, 0.33f}},
                     {2, "Rock", {0.47f, 0.43f, 0.39f}},
                     {3, "Sand", {0.80f, 0.72f, 0.50f}},
                     {4, "Mud", {0.33f, 0.25f, 0.18f}}};
    game.environment.sunDirection = {0.65f, 0.6f, 0.3f};
    game.environment.sunIntensity = 1.15f;
    game.environment.background = {0.50f, 0.60f, 0.70f};
    return game;
}

// ────────────────────────────────────────────────────────────────────────────

int run(int argc, char** argv) {
    std::string screenshot;
    bool vsync = true;
    fs::path map;
    editor::EditorOptions options;
    for (int i = 1; i < argc; ++i) {
        bool more = i + 1 < argc;
        if (more && !std::strcmp(argv[i], "--maps")) options.mapsFolder = argv[++i];
        else if (more && !std::strcmp(argv[i], "--screenshot")) screenshot = argv[++i];
        else if (!std::strcmp(argv[i], "--no-vsync")) vsync = false;
        else if (argv[i][0] != '-') map = argv[i];
        else return std::fprintf(stderr, "usage: map_editor_demo [map folder] [--maps folder] [--screenshot file.png] [--no-vsync]\n"), 2;
    }

    eng::Window window("Map editor", 1600, 900);
    eng::Renderer2D r2d(window, {.appName = "map-editor-demo", .vsync = vsync});
    eng::Renderer3D r3d(r2d);
    eng::Input input;
    eng::FrameLimiter limiter;
    eng::ui::Context ui(r2d, window);
    std::string font = findFont(argv[0]);
    if (font.empty())
        return std::fprintf(stderr, "Can't find fonts/AdwaitaSans-Regular.ttf: keep the fonts folder next to the program.\n"), 1;
    ui.theme.font = r2d.loadFont(font);

    options.game = demoGame(r3d);
    editor::Editor ed(std::move(options));
    editor::TerrainMeshes ground(r3d, ed.game().surfaces);
    using Work = editor::ItemTool::Work;
    editor::TerrainTool sculpt;
    editor::PaintTool paint(ed.game());
    editor::SkyTool sky(ed.game());
    editor::ItemTool objects(ed.game(), Work::Objects), collision(ed.game(), Work::Collision), lights(ed.game(), Work::Lights);
    ed.addTool(sculpt);
    ed.addTool(paint);
    ed.addTool(objects);
    ed.addTool(collision);
    ed.addTool(lights);
    ed.addTool(sky);
    ed.document().opened = [&](const eng::map::Terrain& t) { ground.reset(t); };
    ed.document().chunksChanged = [&](const eng::map::Terrain&, const auto& chunks) { ground.touch(chunks); };
    if (!map.empty()) ed.open(map);

    const eng::Style3D style = eng::Style3D::smooth();

    std::string title;
    auto last = std::chrono::steady_clock::now();
    float slowest = 0.0f;
    for (int frame = 0; !ed.closed(); ++frame) {
        limiter.wait(240);
        window.pollEvents();
        input.update(window.handle());
        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        if (frame > 30) slowest = std::max(slowest, dt);
        if (window.shouldClose()) {
            glfwSetWindowShouldClose(window.handle(), GLFW_FALSE);
            ed.requestClose();
        }
        if (std::string t = ed.windowTitle(); t != title) window.setTitle(title = t);
        if (!r2d.beginFrame()) continue;

        ui.setScale(std::max(0.75f, r2d.screenSize().y / 1080.0f));
        ui.begin(input, dt, ed.wantsNavigation());
        ed.update(ui, dt);
        ground.update(ed.document().terrain());
        r3d.begin(ed.camera(), ed.environment(), style);
        ground.draw();
        ed.draw(r3d);
        r3d.end();
        ed.panels(ui);
        ui.end();

        bool shoot = !screenshot.empty() && frame > 10 && !ground.waiting();
        if (shoot) r2d.requestScreenshot(screenshot);
        r2d.endFrame();
        if (shoot) break;
    }
    const auto& s = ground.stats();
    std::printf("ground: %d chunk meshes built, %.2f ms each, slowest frame's share %.2f ms; slowest frame %.1f ms\n", s.rebuilt,
                double(s.rebuilt ? s.totalMs / float(s.rebuilt) : 0.0f), double(s.slowestUpdateMs), double(slowest * 1000.0f));
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "map_editor_demo: %s\n", e.what());
        return 1;
    }
}
