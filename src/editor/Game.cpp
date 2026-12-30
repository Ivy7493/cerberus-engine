#include "eng/editor/Game.h"

#include <algorithm>
#include <cmath>

namespace eng::editor {

using namespace eng::map;

namespace {

glm::ivec3 toBytes(glm::vec3 c) { return glm::ivec3(glm::clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f); }

}  // namespace

const ObjectKind* Game::kind(std::string_view name) const {
    auto it = std::find_if(kinds.begin(), kinds.end(), [&](const ObjectKind& k) { return k.name == name; });
    return it == kinds.end() ? nullptr : &*it;
}

KindBoxes Game::kindBoxes() const {
    return [this](std::string_view name) {
        const ObjectKind* k = kind(name);
        return k ? &k->boxes : nullptr;
    };
}

Sky skyOf(const Environment3D& e) {
    Sky s;
    glm::vec3 d = glm::length(e.sunDirection) > 1e-6f ? glm::normalize(e.sunDirection) : glm::vec3(0, 1, 0);
    s.sunTurn = wrapTurn(toThousandths(glm::degrees(std::atan2(d.x, d.z))));
    s.sunHeight = std::clamp(toThousandths(glm::degrees(std::asin(d.y))), -90 * kThousand, 90 * kThousand);
    s.sunColor = toBytes(e.sunColor);
    s.sunStrength = std::clamp(toThousandths(e.sunIntensity), 0, kMaxSunStrength);
    s.above = toBytes(e.ambientSky);
    s.below = toBytes(e.ambientGround);
    s.sky = toBytes(e.background);
    s.fogStart = std::max(0, toThousandths(e.farFogStart));
    s.fogEnd = std::max(0, toThousandths(e.farFogEnd));
    s.mistTop = toThousandths(e.fogTop);
    s.mistDepth = std::max(0, toThousandths(e.fogDepth));
    return s;
}

Environment3D withSky(Environment3D e, const Sky& s) {
    e.sunDirection = sunDirection(s);
    e.sunColor = glm::vec3(s.sunColor) / 255.0f;
    e.sunIntensity = thousandths(s.sunStrength);
    e.ambientSky = glm::vec3(s.above) / 255.0f;
    e.ambientGround = glm::vec3(s.below) / 255.0f;
    e.background = glm::vec3(s.sky) / 255.0f;
    e.farFogStart = thousandths(s.fogStart);
    e.farFogEnd = thousandths(s.fogEnd);
    e.fogTop = thousandths(s.mistTop);
    e.fogDepth = thousandths(s.mistDepth);
    return e;
}

glm::mat4 itemTransform(const Item& item, const Terrain& ground) {
    const SinCos t = sinCos(item.turn);
    const float s = item.type == Item::Type::Object ? thousandths(item.scale) : 1.0f;
    return {glm::vec4(t.cos * s, 0, -t.sin * s, 0), glm::vec4(0, s, 0, 0), glm::vec4(t.sin * s, 0, t.cos * s, 0),
            glm::vec4(itemPos(item, ground), 1)};
}

void drawItems(Renderer3D& r3d, const Items& items, const Terrain& ground, const Game& game, MeshId unknown) {
    const ObjectKind* k = nullptr;
    for (const auto& [id, item] : items) {
        if (item.type == Item::Type::Light)
            r3d.addLight({itemPos(item, ground), thousandths(item.reach), glm::vec3(item.color) / 255.0f, thousandths(item.strength)});
        if (item.type != Item::Type::Object) continue;
        if (!k || k->name != item.kind) k = game.kind(item.kind);
        if (k && k->draw) k->draw(r3d, itemTransform(item, ground), {});
        else if (!k && unknown) r3d.draw(unknown, itemTransform(item, ground));
    }
}

}  // namespace eng::editor
