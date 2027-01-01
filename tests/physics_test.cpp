// eng::physics: shapes against shapes, sliding (the same bits everywhere), and bodies that fall and rest.
// `zig build physics-test`, and with -Dtarget=x86_64-windows-gnu -fwine.
#include "eng/physics/Physics.h"

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace eng::physics;
using glm::vec3;

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

struct Sum {
    uint64_t h = 1469598103934665603ull;
    void operator()(float v) { h = (h ^ std::bit_cast<uint32_t>(v)) * 1099511628211ull; }
    void operator()(vec3 v) { (*this)(v.x), (*this)(v.y), (*this)(v.z); }
};
struct Dice {  // (std's distributions differ between libraries)
    uint32_t s = 12345;
    float operator()(float lo, float hi) { s = s * 1664525u + 1013904223u; return lo + (hi - lo) * float(s >> 8) / 16777216.0f; }
};

// What the shapes added up to on the machine this was written on. It has to come to that on all of them.
constexpr uint64_t kShapes = 0x3c1a5c95d2817437ull;

int main() {
    const Solid wall{Shape::box({0.5f, 2.0f, 5.0f}), {{2.0f, 0.0f, 0.0f}}};
    const Solid me{Shape::capsule(0.3f, 1.2f), {}};
    CHECK(!touches(me, wall));
    CHECK(touches({me.shape, {{1.25f, 0, 0}}}, wall));
    Hit h = sweep(me, {3, 0, 0}, {&wall, 1});
    CHECK(h.hit && !h.inside && std::fabs(h.distance - 1.2f) < 1e-3f && h.normal.x < -0.99f && h.which == 0);
    CHECK(!sweep(me, {-3, 0, 0}, {&wall, 1}).hit);
    Slide s = slide(me, {3, 0, 1}, {&wall, 1});  // into the wall and along it
    CHECK(s.hits == 1 && std::fabs(s.moved.x - 1.199f) < 2e-3f && std::fabs(s.moved.z - 1.0f) < 1e-2f);
    const Solid corner[2] = {wall, {Shape::box({5.0f, 2.0f, 0.5f}), {{0.0f, 0.0f, 2.0f}}}};
    s = slide(me, {3, 0, 3}, corner);
    CHECK(s.hits == 2 && s.moved.x < 1.2f && s.moved.z < 1.2f && s.moved.x > 1.19f && s.moved.z > 1.19f);
    // In it already: out is allowed, further in isn't.
    const Solid stuck{me.shape, {{1.4f, 0, 0}}};
    CHECK(slide(stuck, {-1, 0, 0}, {&wall, 1}).moved.x < -0.99f && std::fabs(slide(stuck, {1, 0, 0}, {&wall, 1}).moved.x) < 1e-3f);

    // Somebody running about among boxes for a long time: never inside one.
    Sum shapes;
    Dice dice;
    std::vector<Solid> town;
    for (int i = 0; i < 60; ++i) town.push_back({Shape::box({dice(0.3f, 1.0f), 1.0f, dice(0.3f, 1.0f)}), {{dice(-8, 8), 0.0f, dice(-8, 8)}, glm::quat(std::sqrt(1 - 0.09f), 0.0f, i % 3 ? 0.0f : 0.3f, 0.0f)}});
    vec3 at{20, 0, 20};
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 20000; ++i) {
        const vec3 to{dice(-0.4f, 0.4f) - at.x * 0.02f, 0.0f, dice(-0.4f, 0.4f) - at.z * 0.02f};
        const Slide m = slide({me.shape, {at}}, to, town);
        at += m.moved;
        shapes(at);
        for (const Solid& b : town) CHECK(!touches({Shape::capsule(0.298f, 1.2f), {at}}, b));
        CHECK(glm::length(m.moved) <= glm::length(to) + 1e-3f);
    }
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 20000;

    // A heap of all sorts dropped on rough ground: it lands, stays on top, and goes to sleep.
    float heights[33 * 33];
    for (int z = 0; z < 33; ++z)
        for (int x = 0; x < 33; ++x) heights[z * 33 + x] = float((x * 7 + z * 13) % 5) * 0.0625f;
    World w;
    CHECK(w.addGround(33, 33, 0.5f, heights, {-8, 0, -8}) != 0);
    w.addSolid({Shape::box({1, 1, 1}), {{3, 0.5f, 0}}});
    std::vector<BodyId> heap;
    for (int i = 0; i < 90; ++i) {
        BodyDesc d;
        d.shape = i % 3 == 0 ? Shape::ball(dice(0.1f, 0.2f)) : i % 3 == 1 ? Shape::box({dice(0.08f, 0.25f), dice(0.08f, 0.25f), dice(0.08f, 0.25f)}) : Shape::capsule(0.1f, 0.5f);
        d.pose.pos = {dice(-2, 2), 2.0f + 0.15f * float(i), dice(-2, 2)};
        d.spin = {dice(-4, 4), dice(-4, 4), dice(-4, 4)};
        d.spinDrag = 1.0f;
        heap.push_back(w.add(d));
    }
    CHECK(w.bodies() == 90);
    for (int i = 0; i < 1200; ++i) {
        if (i == 300) w.blast({0, 0, 0}, 3.0f, 5.0f);
        w.step(1.0f / 60.0f);
    }
    int asleep = 0;
    for (BodyId b : heap) {
        const vec3 p = w.pose(b).pos;
        asleep += w.asleep(b);
        CHECK(p.y > 0.0f || std::fabs(p.x) > 7.8f || std::fabs(p.z) > 7.8f);
    }
    CHECK(asleep > 80);
    w.remove(heap[0]), w.remove(heap[0]);
    CHECK(!w.has(heap[0]) && w.bodies() == 89);

    std::printf("slide: %.2f us among 60 boxes; %d of 90 asleep; shapes %016llx\n", us, asleep, (unsigned long long)shapes.h);
    CHECK(shapes.h == kShapes);
    std::printf(g_failures ? "physics tests: %d FAILED\n" : "physics tests: all ok\n", g_failures);
    return g_failures != 0;
}
