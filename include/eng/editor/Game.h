#pragma once

// What a game tells the editor about itself: its kinds of object, its
// surfaces, and its usual light. And drawing a map's items with them, for the
// editor and for the game alike.

#include "eng/map/Items.h"
#include "eng/map/Sky.h"
#include "eng/render3d/Renderer3D.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace eng::editor {

// Something the game lets people put on a map. `name` goes into map files, so
// it can't change once maps use it (map::validKind); the rest can.
struct ObjectKind {
    std::string name;      // "rock"
    std::string label;     // "Rock", on its button
    std::string category;  // "Nature": kinds are listed under these, in the order they come
    // Draws it with its foot at the transform's origin, facing +Z. `params`
    // carries the see-through look it has before it's put down.
    std::function<void(Renderer3D&, const glm::mat4&, const DrawParams3D&)> draw;
    glm::vec3 min{-0.5f, 0.0f, -0.5f}, max{0.5f, 1.0f, 0.5f};  // how big that is: where a click hits it
    std::vector<map::Box> boxes;                               // what's solid of it, unless one is given its own
};

// Something to paint the ground with. `number` is what map files hold, so it
// can't change either; 0 is the ground as it comes.
struct Surface {
    uint8_t number = 0;
    std::string label;
    glm::vec3 color{0.5f};  // sRGB
};

struct Game {
    std::vector<ObjectKind> kinds;
    std::vector<Surface> surfaces;
    std::vector<Surface> tileKinds;  // what a tile is (its tag), if the game has kinds of them
    Environment3D environment;  // the light on maps that don't set their own

    const ObjectKind* kind(std::string_view name) const;
    map::KindBoxes kindBoxes() const;  // for map::solidBoxes; the Game must outlive it
};

map::Sky skyOf(const Environment3D& environment);
Environment3D withSky(Environment3D environment, const map::Sky& sky);  // what the sky doesn't say stays

glm::mat4 itemTransform(const map::Item& item, const map::Terrain& ground);
// The objects, and the lights' light, between Renderer3D's begin and end.
// `unknown` stands in for kinds the game doesn't have (0: they aren't drawn).
void drawItems(Renderer3D& renderer, const map::Items& items, const map::Terrain& ground, const Game& game, MeshId unknown = 0);

}  // namespace eng::editor
