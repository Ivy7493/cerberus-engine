// eng::editor demo: make a map, sculpt it, save it, open it again.
//
//   zig build map-editor-demo                    # pick or make a map (kept in maps/)
//   zig build map-editor-demo -- maps/hollow     # straight into one
//   zig build map-editor-demo -- --maps dir      # keep maps somewhere else
//   ... -- maps/hollow --screenshot out.png      # draw it, save the picture, quit
//   ... -- --no-vsync                          # keeps going while hidden (scripted tests)
#include "eng/editor/Editor.h"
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

    editor::TerrainMeshes ground(r3d);
    editor::TerrainTool sculpt;
    editor::Editor ed(options);
    ed.addTool(sculpt);
    ed.document().opened = [&](const eng::map::Terrain& t) { ground.reset(t); };
    ed.document().chunksChanged = [&](const eng::map::Terrain&, const auto& chunks) { ground.touch(chunks); };
    if (!map.empty()) ed.open(map);

    eng::Environment3D env;
    env.sunDirection = {0.65f, 0.6f, 0.3f};
    env.sunIntensity = 1.15f;
    env.background = {0.50f, 0.60f, 0.70f};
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
        env.shadowRadius = std::clamp(ed.camera().distance * 1.2f, 20.0f, 160.0f);
        r3d.begin(ed.camera(), env, style);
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
