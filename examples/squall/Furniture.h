#pragma once

#include "Finish.h"

#include <glm/vec3.hpp>

#include <array>

namespace quench::render {
class Renderer;
} // namespace quench::render

namespace squall {

// A pair of chaises with a side table between them and a parasol behind (its frame: the chaises at x = +-0.8 m, their
// length along z from -0.94 to 1.04 m, the parasol's pole at z = -0.66 m; whoever lies on one looks along +z). Yaw
// turns the frame about y. A group stands on one level of the court: center.y is that floor (Court.h).
// Groups 0 to 2 and 5 stand on the deck beside the pool, 4 on its north-west part (the table with the drink can,
// with open paving downwind of it), 3 and 6 on the north terrace beside the pergola, 7 on the bar terrace's east
// part. The side tables of the odd groups carry cups.
struct LoungerGroup {
    glm::vec3 center;
    float yaw, radius;
    bool stripes, folded;
};
inline constexpr std::array<LoungerGroup, 8> kLoungerGroups{{{{9.5f, 0, 7.2f}, -1.52f, 1.50f, false, true},
                                                             {{9.2f, 0, 1.75f}, -1.64f, 1.66f, true, false},
                                                             {{10.35f, 0, -5.7f}, -1.35f, 1.60f, false, false},
                                                             {{8.4f, 0.65f, 18.0f}, 3.32f, 1.53f, true, true},
                                                             {{-9.6f, 0, 11.2f}, 2.36f, 1.72f, false, false},
                                                             {{-10.6f, 0, 4.5f}, 1.31f, 1.65f, true, false},
                                                             {{-8.4f, 0.65f, 18.0f}, -3.32f, 1.60f, false, false},
                                                             {{12.6f, 0.39f, -19.8f}, -0.20f, 1.55f, true, false}}};
inline constexpr float kParasolCrown = 2.72f;
// The oval daybeds: 2.16 by 1.68 m, 0.45 m high, turned by an angle about y. Both stand on the north terrace under
// the pergola, between its rows of posts.
struct DaybedPlace {
    glm::vec3 centre;
    float angle;
};
inline constexpr std::array<DaybedPlace, 2> kDaybeds{{{{-3.2f, 0.65f, 18.3f}, -0.22f}, {{3.2f, 0.65f, 18.4f}, 0.30f}}};

quench::Result<void> addFurniture(quench::render::Scene& scene, quench::render::Renderer& renderer,
                                  const FinishTextures& timber, const FinishTextures& stone);

} // namespace squall
