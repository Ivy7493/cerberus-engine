#pragma once

#include "eng/map/Items.h"

namespace eng::map {

// The light over a whole map. Whole numbers of 1/1000, colours sRGB 0..255.
struct Sky {
    int sunTurn = 53 * kThousand;    // where it stands, as items turn: 0 = +Z, 90 = +X
    int sunHeight = 53 * kThousand;  // degrees over the horizon
    glm::ivec3 sunColor{255, 242, 217};
    int sunStrength = kThousand;
    glm::ivec3 above{82, 92, 117};   // the light out of the sun, on what faces up
    glm::ivec3 below{46, 38, 41};    // and on what faces down
    glm::ivec3 sky{128, 153, 179};   // behind everything, and what fog fades to
    int fogStart = 0, fogEnd = 0;    // tiles from the eye; an end of 0 = no fog
    int mistTop = 0, mistDepth = 0;  // fog lying below a height; a depth of 0 = none
    bool operator==(const Sky&) const = default;
};
inline constexpr int kMaxSunStrength = 100 * kThousand;

glm::vec3 sunDirection(const Sky& sky);  // toward the sun

}  // namespace eng::map
