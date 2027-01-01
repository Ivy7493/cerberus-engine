#pragma once

// eng::physics: NVIDIA PhysX 5 (CPU), behind a small interface. Games never
// include PhysX's own headers. Built only with -Dphysics=true
// (b.dependency("eng", .{ .physics = true })).
//
// Two halves:
//  - Questions about shapes (touches, sweep, slide): no world and no memory,
//    only what you pass in. Right for anything a client has to predict.
//  - World: rigid bodies that fall, tumble and come to rest.
//
// The questions give the same bits for the same input on every x86-64 machine,
// Windows or Linux, Intel or AMD: third_party/physx is patched for it
// (PATCHES.md), built without fused multiply-adds, and tests/physics_test.cpp
// holds them to a stored number. A World doesn't promise that: where its bodies
// end up also depends on how memory happened to be laid out, so use it for
// what only has to look right, or what one machine decides and tells the rest.
//
// Units: tiles (= metres) and seconds, +Y up, as in render3d. Keep numbers
// within a few hundred of the origin.

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace eng::physics {

struct Shape {
    enum Kind : uint8_t { Box, Ball, Capsule } kind = Box;
    glm::vec3 half{0.5f};  // Box: half its size. Ball: x = radius. Capsule: x = radius, y = half its height, ends and all
    static Shape box(glm::vec3 half) { return {Box, half}; }
    static Shape ball(float radius) { return {Ball, glm::vec3(radius)}; }
    static Shape capsule(float radius, float height) { return {Capsule, {radius, height * 0.5f, radius}}; }  // upright
};
struct Pose {
    glm::vec3 pos{0.0f};
    glm::quat turn{1.0f, 0.0f, 0.0f, 0.0f};
};
struct Solid {
    Shape shape;
    Pose pose;
};

bool touches(const Solid& a, const Solid& b);  // (only just touching counts)

struct Hit {
    bool hit = false;
    float distance = 0.0f;  // how far it got; 0 and `inside` if they overlapped to begin with
    glm::vec3 normal{0.0f};  // out of what was hit, towards what moved
    bool inside = false;
    int which = -1;
};
// `mover` along `delta` until it meets one of `solids`.
Hit sweep(const Solid& mover, glm::vec3 delta, std::span<const Solid> solids);

// `mover` along `delta`, sliding along whatever it meets and staying `skin`
// clear of it. Something it's already inside of doesn't hold it while it's on
// its way out.
struct Slide {
    glm::vec3 moved{0.0f};
    int hits = 0;
    glm::vec3 normals[4];  // of what it met, in order
};
Slide slide(const Solid& mover, glm::vec3 delta, std::span<const Solid> solids, float skin = 1e-3f);

// ── Bodies ──────────────────────────────────────────────────────────────────
using BodyId = uint32_t;  // never used twice in a World; 0 is none

struct BodyDesc {
    Shape shape;
    Pose pose;
    glm::vec3 velocity{0.0f}, spin{0.0f};
    float density = 1.0f;
    float friction = 0.6f, bounce = 0.15f;
    float drag = 0.02f, spinDrag = 0.3f;
};

class World {
public:
    explicit World(glm::vec3 gravity = {0.0f, -20.0f, 0.0f});
    ~World();
    World(World&&) noexcept;
    World& operator=(World&&) noexcept;

    // What doesn't move. `ground`: heights of a grid, `cell` apart, rows along +Z, the first at `corner`;
    // the heights are kept to 1/256 of a unit, within 127 of corner.y.
    BodyId addSolid(const Solid& s, float friction = 0.7f);
    BodyId addGround(int wide, int deep, float cell, std::span<const float> heights, glm::vec3 corner, float friction = 0.8f);

    BodyId add(const BodyDesc& d);
    void remove(BodyId id);  // either sort; one that's gone is ignored
    bool has(BodyId id) const;
    int bodies() const;  // that move
    bool asleep(BodyId id) const;
    Pose pose(BodyId id) const;
    glm::vec3 velocity(BodyId id) const;
    void push(BodyId id, glm::vec3 velocity, glm::vec3 spin = glm::vec3(0.0f));  // added to what it has; wakes it
    void blast(glm::vec3 at, float radius, float speed);  // everything that moves within `radius`, less the further off

    void step(float seconds);  // the same length each time

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

}  // namespace eng::physics
