// Renderer3D demo and visual check: a small isometric diorama in each style.
//
//   zig build scene3d-demo                                  # 1 pixel art, 2 cel, 3 smooth, P perspective,
//                                                           # Q/E turn, WASD move, wheel zoom, Esc quits
//   zig build scene3d-demo -- --style cel --screenshot out.png
//   zig build scene3d-demo -- --with grade,rim,bloom,occlusion  # the optional lighting, any of it (F1-F4 toggle)
#include "eng/platform/Input.h"
#include "eng/platform/Window.h"
#include "eng/render/Renderer2D.h"
#include "eng/render3d/Renderer3D.h"

#include <GLFW/glfw3.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

using glm::vec2;
using glm::vec3;
using glm::vec4;

namespace {

glm::mat4 place(vec3 p, float yaw = 0.0f, vec3 scale = vec3(1.0f)) {
    return glm::scale(glm::rotate(glm::translate(glm::mat4(1.0f), p), yaw, vec3(0, 1, 0)), scale);
}
float noise(int x, int y) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffff) / 65535.0f;
}

}  // namespace

int main(int argc, char** argv) {
    std::string screenshot, styleName = "pixel", with;
    bool perspective = false;
    float turn = 45.0f;
    for (int i = 1; i < argc; ++i) {
        bool more = i + 1 < argc;
        if (more && !std::strcmp(argv[i], "--screenshot")) screenshot = argv[++i];
        else if (more && !std::strcmp(argv[i], "--style")) styleName = argv[++i];
        else if (more && !std::strcmp(argv[i], "--with")) with = argv[++i];
        else if (more && !std::strcmp(argv[i], "--turn")) turn = std::strtof(argv[++i], nullptr);
        else if (!std::strcmp(argv[i], "--perspective")) perspective = true;
    }
    auto styleOf = [](const std::string& n) {
        return n == "cel" ? eng::Style3D::cel() : n == "smooth" ? eng::Style3D::smooth() : eng::Style3D::pixelArt();
    };
    eng::Style3D style = styleOf(styleName);
    // What a game may turn on besides (all off by default).
    static const char* const kExtras[] = {"grade", "rim", "bloom", "occlusion"};
    bool extra[std::size(kExtras)]{};
    for (size_t i = 0; i < std::size(kExtras); ++i) extra[i] = with.find(kExtras[i]) != std::string::npos;

    eng::Window window("eng::Renderer3D demo", 1280, 720);
    eng::Renderer2D r2d(window, {.appName = "scene3d-demo"});
    eng::Renderer3D r3d(r2d);
    eng::Input input;

    const vec4 kStone{0.42f, 0.42f, 0.47f, 1}, kWood{0.45f, 0.29f, 0.17f, 1}, kLeaf{0.3f, 0.5f, 0.24f, 1};
    const glm::mat4 I(1.0f);

    // The ground, one mesh: flagstones, a chasm, walls round the back.
    auto chasm = [](int x, int z) { return x >= 3 && x <= 5 && z >= -2 && !(z == 3); };
    eng::MeshData ground;
    for (int z = -6; z <= 7; ++z)
        for (int x = -6; x <= 7; ++x) {
            if (chasm(x, z)) continue;
            float n = noise(x, z);
            vec4 c = kStone * vec4(vec3(0.75f + 0.3f * n), 1.0f);
            ground.addBox(place({x, -2.08f, z}), {1, 4, 1}, c * vec4(0.7f, 0.7f, 0.75f, 1));
            ground.addBox(place({x, -0.04f - 0.03f * n, z}), {0.94f, 0.08f, 0.94f}, c);  // tops at or under y = 0, where 2D drawing lies
        }
    for (int i = -6; i <= 7; ++i) {
        for (int layer = 0; layer < 4; ++layer) {  // brick courses
            float n = noise(i * 7 + layer, 99);
            vec4 c = kStone * vec4(vec3(0.8f + 0.35f * n), 1.0f);
            float off = layer & 1 ? 0.25f : 0.0f;
            ground.addBox(place({i + off, 0.3f + layer * 0.5f, -7.0f}), {0.96f, 0.46f, 0.7f + 0.1f * n}, c);
            ground.addBox(place({-7.0f, 0.3f + layer * 0.5f, i + off}), {0.7f + 0.1f * n, 0.46f, 0.96f}, c);
        }
    }
    eng::MeshId groundMesh = r3d.createMesh(ground);

    eng::MeshData d;
    d.addCylinder(I, 0.55f, 0.5f, 0.25f, 8, kStone);
    d.addCylinder(place({0, 0.25f, 0}), 0.36f, 0.32f, 2.0f, 8, kStone * vec4(1.1f, 1.1f, 1.1f, 1));
    d.addCylinder(place({0, 2.25f, 0}), 0.4f, 0.55f, 0.25f, 8, kStone);
    eng::MeshId pillar = r3d.createMesh(d);

    d.clear();
    d.addCylinder(I, 0.24f, 0.14f, 1.3f, 7, kWood);
    d.addSphere(place({0, 1.8f, 0}, 0, {1, 0.8f, 1}), 0.95f, 1, kLeaf, false, 0.25f, 3);
    d.addSphere(place({0.45f, 2.4f, 0.1f}, 0, {1, 0.8f, 1}), 0.6f, 1, kLeaf * vec4(1.15f, 1.15f, 1, 1), false, 0.25f, 5);
    eng::MeshId tree = r3d.createMesh(d);

    d.clear();
    d.addBox(place({0, 0.35f, 0}), vec3(0.7f), kWood);
    for (float s : {-1.0f, 1.0f}) {
        d.addBox(place({s * 0.31f, 0.35f, 0}), {0.12f, 0.76f, 0.76f}, kWood * vec4(0.7f, 0.7f, 0.7f, 1));
    }
    eng::MeshId crate = r3d.createMesh(d);

    d.clear();
    d.addCylinder(I, 0.05f, 0.07f, 1.0f, 6, kWood);
    d.addCylinder(place({0, 1.0f, 0}), 0.14f, 0.18f, 0.16f, 6, {0.3f, 0.3f, 0.33f, 1});
    eng::MeshId torch = r3d.createMesh(d);
    d.clear();
    d.addSphere(I, 0.13f, 1, vec4(0.2f, 0.1f, 0.05f, 1));
    eng::MeshId flame = r3d.createMesh(d);

    // A climber from rigid parts: hooded cloak, head, lantern hand.
    d.clear();
    d.addCylinder(place({0, 0.1f, 0}), 0.34f, 0.16f, 0.75f, 8, {0.55f, 0.16f, 0.15f, 1});
    d.addSphere(place({0, 0.98f, 0.02f}), 0.2f, 1, {0.92f, 0.74f, 0.58f, 1}, true);
    d.addCylinder(place({0, 0.92f, -0.05f}), 0.25f, 0.0f, 0.42f, 8, {0.62f, 0.2f, 0.17f, 1});
    d.addBox(place({0.3f, 0.55f, 0.22f}), {0.07f, 0.07f, 0.9f}, {0.75f, 0.77f, 0.85f, 1});
    eng::MeshId hero = r3d.createMesh(d);
    d.clear();
    d.addSphere(I, 0.5f, 3, {0.75f, 0.76f, 0.8f, 1}, true);
    eng::MeshId ball = r3d.createMesh(d);

    eng::Environment3D env;
    env.sunDirection = {0.5f, 0.9f, 0.15f};
    env.sunColor = {0.62f, 0.7f, 1.0f};
    env.sunIntensity = 0.7f;
    env.ambientSky = {0.3f, 0.32f, 0.46f};
    env.ambientGround = {0.2f, 0.15f, 0.2f};
    env.background = {0.035f, 0.03f, 0.06f};
    env.fogTop = -0.3f;
    env.fogDepth = 2.6f;
    env.shadowRadius = 16.0f;

    eng::Camera3D cam = eng::Camera3D::isometric({0.4f, 0.0f, 0.4f}, 62.0f);
    cam.yaw = glm::radians(turn);
    cam.distance = 17.0f;
    float time = 0.0f;
    auto last = std::chrono::steady_clock::now();
    for (int frame = 0; !window.shouldClose(); ++frame) {
        window.pollEvents();
        input.update(window.handle());
        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        time = screenshot.empty() ? time + dt : 1.3f;
        auto held = [&](int key) { return glfwGetKey(window.handle(), key) == GLFW_PRESS; };
        if (held(GLFW_KEY_ESCAPE)) break;
        if (held(GLFW_KEY_1)) style = styleOf("pixel");
        if (held(GLFW_KEY_2)) style = styleOf("cel");
        if (held(GLFW_KEY_3)) style = styleOf("smooth");
        if (held(GLFW_KEY_P)) perspective = true;
        if (held(GLFW_KEY_O)) perspective = false;
        for (size_t i = 0; i < std::size(kExtras); ++i)
            if (input.keyPressed(GLFW_KEY_F1 + int(i))) extra[i] = !extra[i];
        cam.yaw += (float(held(GLFW_KEY_E)) - float(held(GLFW_KEY_Q))) * dt;
        vec2 move = cam.screenToGroundDir({float(held(GLFW_KEY_D)) - float(held(GLFW_KEY_A)), float(held(GLFW_KEY_S)) - float(held(GLFW_KEY_W))});
        cam.target += vec3(move.x, 0, move.y) * dt * 5.0f;
        cam.projection = perspective ? eng::Camera3D::Projection::Perspective : eng::Camera3D::Projection::Orthographic;

        if (!r2d.beginFrame()) continue;
        cam.pixelsPerUnit = 62.0f * r2d.screenSize().y / 720.0f;
        eng::Style3D look = style;
        eng::Environment3D air = env;
        if (extra[0]) look.tint = {1.04f, 1.0f, 0.95f}, look.contrast = 1.12f, look.lift = {0.02f, 0.015f, 0.05f};
        if (extra[1]) air.rimColor = {0.75f, 0.85f, 1.0f}, air.rimIntensity = 0.8f;
        if (extra[2]) look.bloom = 0.5f, look.glowBoost = 4.0f;
        if (extra[3]) look.occlusion = 0.8f;
        r3d.begin(cam, air, look);
        r3d.draw(groundMesh, I);
        for (vec3 p : {vec3(-4, 0, -4), vec3(1, 0, -4), vec3(-4, 0, 1)}) r3d.draw(pillar, place(p));
        r3d.draw(tree, place({-4.6f, 0, 5}));
        r3d.draw(tree, place({7, 0, -5}, 2.0f, vec3(0.8f)));
        r3d.draw(crate, place({0.3f, 0, 4.6f}, 0.3f));
        r3d.draw(crate, place({1.2f, 0, 5.1f}, 1.1f));
        r3d.draw(crate, place({0.7f, 0.7f, 4.8f}, 0.7f, vec3(0.8f)));
        r3d.draw(hero, place({0.2f, 0, 0.6f}, 0.9f), {.rim = 1.0f});
        r3d.draw(ball, place({2.0f, 0.5f, -1.6f}));
        r3d.draw(pillar, place({6.6f, 0, 3.4f}), {.tint = {1, 1, 1, 0.45f}});  // faded, as if it hid the player
        int i = 0;
        for (vec3 p : {vec3(-1.5f, 0, -5.8f), vec3(-5.8f, 0, 3.0f), vec3(6.6f, 0, 0.6f), vec3(2.0f, 0, 6.4f)}) {
            float flick = 1.0f + 0.08f * std::sin(time * 11.0f + float(i) * 2.1f) + 0.05f * std::sin(time * 23.0f + float(i));
            r3d.draw(torch, place(p));
            r3d.draw(flame, place(p + vec3(0, 1.28f, 0), time, vec3(1, 1.5f * flick, 1)),
                     {.emissive = {1.0f, 0.72f, 0.3f}, .outline = 0.0f, .castShadow = false});
            r3d.addLight({p + vec3(0, 1.5f, 0), 5.5f * flick, {1.0f, 0.6f, 0.3f}, 2.6f});
            ++i;
        }

        // 2D drawing inside the scene: a telegraph on the ground (behind the
        // hero, over the flagstones) and an upright, lit, flat-art mushroom.
        r2d.beginScene(false);
        float pulse = 0.5f + 0.5f * std::sin(time * 5.0f);
        r2d.drawCircle({-0.8f, 2.6f}, 1.3f, {0.9f, 0.2f, 0.12f, 0.35f});
        r2d.drawCircle({-0.8f, 2.6f}, 1.3f * pulse, {1.0f, 0.35f, 0.15f, 0.4f});
        r2d.endScene();
        r2d.beginScene(true);
        vec2 at{-2.0f, 5.2f};
        r2d.setUpright(at, {0.0f, 0.0f});  // drawn round (0,0) = its foot
        r2d.drawRect({0.0f, -0.2f}, {0.16f, 0.4f}, {0.85f, 0.8f, 0.7f, 1});
        r2d.drawCircle({0.0f, -0.46f}, 0.26f, {0.6f, 0.25f, 0.6f, 1});
        r2d.drawCircle({-0.08f, -0.5f}, 0.06f, {0.95f, 0.85f, 0.95f, 1});
        r2d.clearUpright();
        r2d.endScene();
        r3d.end();

        // Over the scene, full resolution: a marker that must track the hero exactly.
        vec2 head = r2d.worldToScreen(vec3(0.2f, 1.6f, 0.6f));
        r2d.drawCircle(head, 5.0f * r2d.screenSize().y / 720.0f, {1.0f, 0.85f, 0.4f, 1}, eng::Space::Screen);

        if (!screenshot.empty() && frame == 5) r2d.requestScreenshot(screenshot);
        r2d.endFrame();
        if (!screenshot.empty() && frame == 6) {
            const auto& s = r3d.lastStats();
            std::printf("%dx%d scene, %u instances, %u draws, %u triangles, %u lights\n", s.resolution.x, s.resolution.y,
                        s.instances, s.drawCalls, s.triangles, s.lights);
            break;
        }
    }
    return 0;
}
