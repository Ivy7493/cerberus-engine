// Compiled with -ffp-contract=off (build.zig), and written out number by
// number: a simulation that collides with these needs the same bits everywhere.
#include "eng/map/Items.h"

#include "eng/map/Sky.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>

namespace eng::map {

ItemId newItemId(const Items& taken) {
    static std::mt19937_64 random = [] {
        std::random_device device;
        std::seed_seq seed{device(), device(), device(), device()};
        return std::mt19937_64(seed);
    }();
    for (;;)
        if (ItemId id = random() >> 16; id && !taken.contains(id)) return id;
}

bool validKind(std::string_view kind) {
    if (kind.empty() || kind.size() > 64) return false;
    return std::all_of(kind.begin(), kind.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '/';
    });
}

int wrapTurn(int turn) {
    turn %= kFullTurn;
    return turn < 0 ? turn + kFullTurn : turn;
}

int toThousandths(float v) {
    if (!(v > -2.0e6f)) return -2000000000;  // (NaN too)
    if (v > 2.0e6f) return 2000000000;
    return int(std::floor(double(v) * kThousand + 0.5));
}

// Quarter turns are exact; within one, a series on doubles, which only ever
// adds and multiplies.
SinCos sinCos(int turn) {
    turn = wrapTurn(turn);
    const int quarter = turn / (90 * kThousand), rest = turn % (90 * kThousand);
    const double a = double(rest) * (3.14159265358979323846 / 180000.0), q = a * a;
    double s = 1.0, c = 1.0;
    for (int i = 10; i >= 1; --i) {
        s = 1.0 - s * (q / double(2 * i * (2 * i + 1)));
        c = 1.0 - c * (q / double((2 * i - 1) * 2 * i));
    }
    float sine = float(s * a), cosine = float(c);
    switch (quarter) {
        case 0: return {sine, cosine};
        case 1: return {cosine, -sine};
        case 2: return {-sine, -cosine};
        default: return {-cosine, sine};
    }
}

glm::vec3 itemPos(const Item& item, const Terrain& ground) {
    const float x = thousandths(item.x), z = thousandths(item.z), y = thousandths(item.y);
    return {x, item.followsGround ? ground.sampleHeight(x, z) + y : y, z};
}

void setItemPos(Item& item, glm::vec3 pos, const Terrain& ground) {
    auto keep = [](float v) { return std::clamp(toThousandths(v), -kMaxItemPos, kMaxItemPos); };
    item.x = keep(pos.x), item.z = keep(pos.z);
    item.y = keep(item.followsGround ? pos.y - ground.sampleHeight(thousandths(item.x), thousandths(item.z)) : pos.y);
}

glm::vec3 SolidBox::toWorld(glm::vec3 p) const {
    return {center.x + (p.x * turn.cos + p.z * turn.sin), center.y + p.y, center.z + (p.z * turn.cos - p.x * turn.sin)};
}
glm::vec3 SolidBox::toLocal(glm::vec3 p) const {
    const float x = p.x - center.x, z = p.z - center.z;
    return {x * turn.cos - z * turn.sin, p.y - center.y, x * turn.sin + z * turn.cos};
}
bool SolidBox::contains(glm::vec3 world) const {
    glm::vec3 p = toLocal(world);
    return std::abs(p.x) <= half.x && std::abs(p.y) <= half.y && std::abs(p.z) <= half.z;
}

std::optional<float> SolidBox::raycast(glm::vec3 origin, glm::vec3 direction) const {
    const glm::vec3 o = toLocal(origin);
    const glm::vec3 d{direction.x * turn.cos - direction.z * turn.sin, direction.y, direction.x * turn.sin + direction.z * turn.cos};
    float enter = 0.0f, leave = std::numeric_limits<float>::infinity();
    for (int i = 0; i < 3; ++i) {
        if (std::abs(d[i]) < 1e-9f) {
            if (std::abs(o[i]) > half[i]) return std::nullopt;
            continue;
        }
        float a = (-half[i] - o[i]) / d[i], b = (half[i] - o[i]) / d[i];
        enter = std::max(enter, std::min(a, b));
        leave = std::min(leave, std::max(a, b));
    }
    if (enter > leave) return std::nullopt;
    return enter;
}

SolidBox solidBox(const Item& item, const Box& box, const Terrain& ground) {
    const glm::vec3 foot = itemPos(item, ground);
    const SinCos t = sinCos(item.turn);
    const float s = thousandths(item.scale);
    const float x = thousandths(box.center.x) * s, y = thousandths(box.center.y) * s, z = thousandths(box.center.z) * s;
    SolidBox out;
    out.center = {foot.x + (x * t.cos + z * t.sin), foot.y + y, foot.z + (z * t.cos - x * t.sin)};
    for (int i = 0; i < 3; ++i) out.half[i] = thousandths(box.size[i]) * s * 0.5f;
    out.turn = sinCos(wrapTurn(item.turn) + wrapTurn(box.turn));
    return out;
}

SolidBox solidBlocker(const Item& item, const Terrain& ground) {
    SolidBox out;
    out.center = itemPos(item, ground);
    for (int i = 0; i < 3; ++i) out.half[i] = thousandths(item.size[i]) * 0.5f;
    out.center.y += out.half.y;
    out.turn = sinCos(item.turn);
    return out;
}

std::vector<SolidBox> solidBoxes(const Items& items, const Terrain& ground, const KindBoxes& kindBoxes) {
    std::vector<SolidBox> out;
    auto add = [&](ItemId id, SolidBox box) {
        box.item = id;
        out.push_back(box);
    };
    for (const auto& [id, item] : items) {
        if (item.type == Item::Type::Blocker) add(id, solidBlocker(item, ground));
        if (item.type != Item::Type::Object) continue;
        const std::vector<Box>* boxes = item.boxes ? &*item.boxes : kindBoxes ? kindBoxes(item.kind) : nullptr;
        if (boxes)
            for (const Box& b : *boxes) add(id, solidBox(item, b, ground));
    }
    return out;
}

glm::vec3 sunDirection(const Sky& sky) {
    const SinCos turn = sinCos(sky.sunTurn), up = sinCos(sky.sunHeight);
    return {turn.sin * up.cos, up.sin, turn.cos * up.cos};
}

}  // namespace eng::map
