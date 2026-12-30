#pragma once

// What stands on a map: the game's objects, invisible blockers, and lights.
// Like Terrain, no graphics or window code: a headless simulation reads the
// same items and gets the same numbers.
//
// Everything is whole numbers of 1/1000 (tiles, degrees, times), written as
// decimals, so files read back exactly. Turns are counter-clockwise seen from
// above; at 0 a model faces +Z.

#include "eng/map/Terrain.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace eng::map {

inline constexpr int kThousand = 1000;
inline constexpr int kFullTurn = 360 * kThousand;
inline constexpr int kMaxItemPos = 100000 * kThousand;
inline constexpr int kMinItemScale = 10, kMaxItemScale = 1000 * kThousand;
inline constexpr int kMaxItemSize = 10000 * kThousand;   // a box's side, a light's reach
inline constexpr int kMaxLightStrength = 1000 * kThousand;
inline constexpr int kMaxItemBoxes = 256;

// A collision box, around the object's own origin and before its scale and turn.
struct Box {
    glm::ivec3 center{0, kThousand / 2, 0};
    glm::ivec3 size{kThousand};
    int turn = 0;
    bool operator==(const Box&) const = default;
};

// Random, so two people's new items never share one. 48 bits, never 0.
using ItemId = uint64_t;

struct Item {
    enum class Type : uint8_t { Object, Blocker, Light };
    Type type = Type::Object;

    int x = 0, z = 0;
    // Its foot: above the ground there if it `followsGround`, so it stays put
    // when the ground is reshaped; else above 0.
    int y = 0;
    bool followsGround = true;
    int turn = 0;  // 0 .. kFullTurn-1

    // Object. The kind is the game's name for it; one the game doesn't know is
    // kept as it is. `boxes`: its own collision; none = what the kind has.
    std::string kind;
    int scale = kThousand;
    std::optional<std::vector<Box>> boxes;

    // Blocker: a box you can't see, standing on (x, y, z).
    glm::ivec3 size{2 * kThousand};

    // Light, at (x, y, z).
    glm::ivec3 color{255, 214, 150};  // sRGB, 0..255
    int reach = 6 * kThousand;
    int strength = kThousand;

    bool operator==(const Item&) const = default;
};
using Items = std::map<ItemId, Item>;

ItemId newItemId(const Items& taken);
// Kinds are lower-case letters, digits, '-', '_' and '/'; 1 to 64 of them.
bool validKind(std::string_view kind);

int wrapTurn(int turn);
inline float thousandths(int v) { return float(v) / float(kThousand); }
int toThousandths(float v);

// The same bits on every machine, which sinf and cosf aren't.
struct SinCos {
    float sin = 0.0f, cos = 1.0f;
};
SinCos sinCos(int turn);

glm::vec3 itemPos(const Item& item, const Terrain& ground);
// Puts its foot there, keeping whether it follows the ground.
void setItemPos(Item& item, glm::vec3 pos, const Terrain& ground);

// A solid box as it stands in the world.
struct SolidBox {
    glm::vec3 center{0.0f}, half{0.5f};
    SinCos turn;
    ItemId item = 0;

    glm::vec3 toWorld(glm::vec3 local) const;  // from the box's middle and axes
    glm::vec3 toLocal(glm::vec3 world) const;
    bool contains(glm::vec3 world) const;
    // How far along the ray it's hit (0 from inside).
    std::optional<float> raycast(glm::vec3 origin, glm::vec3 direction) const;
};
SolidBox solidBox(const Item& item, const Box& box, const Terrain& ground);  // one of an object's
SolidBox solidBlocker(const Item& blocker, const Terrain& ground);

// The boxes a kind of object has unless it's given its own; null = none, or not a kind the game knows.
using KindBoxes = std::function<const std::vector<Box>*(std::string_view kind)>;
// Everything solid on the map but the ground, in the order of the items' ids.
std::vector<SolidBox> solidBoxes(const Items& items, const Terrain& ground, const KindBoxes& kindBoxes);

}  // namespace eng::map
