#pragma once

#include "Finish.h"

#include <glm/vec3.hpp>

#include <array>

namespace quench::render {
class Renderer;
} // namespace quench::render

namespace squall {

// A pair of chaises with a side table between them and a parasol behind (its frame: the chaises at x = +-0.8 m, their
// length along z from -0.94 to 1.04 m, the parasol's pole at z = -0.66 m). Yaw turns the frame about y.
struct LoungerGroup {
    glm::vec3 center;
    float yaw, radius;
    bool stripes, folded;
};
inline constexpr std::array<LoungerGroup, 6> kLoungerGroups{{{{9.5f, 0, 7.2f}, -1.52f, 1.50f, false, true},
                                                             {{9.2f, 0, 1.75f}, -1.64f, 1.66f, true, false},
                                                             {{10.35f, 0, -5.7f}, -1.35f, 1.60f, false, false},
                                                             {{4.25f, 0, -12.4f}, -0.16f, 1.53f, true, true},
                                                             {{-3.55f, 0, -12.55f}, 0.23f, 1.72f, false, false},
                                                             {{-10.6f, 0, 4.5f}, 1.31f, 1.65f, true, false}}};
inline constexpr float kParasolCrown = 2.72f;
// The oval daybeds: 2.16 by 1.68 m, 0.45 m high, turned by an angle about y.
struct DaybedPlace {
    glm::vec3 centre;
    float angle;
};
inline constexpr std::array<DaybedPlace, 2> kDaybeds{{{{-6.75f, 0, 12.2f}, -0.34f}, {{1.30f, 0, 13.3f}, 0.60f}}};

quench::Result<void> addFurniture(quench::render::Scene& scene, quench::render::Renderer& renderer,
                                  const FinishTextures& timber, const FinishTextures& stone);

} // namespace squall
