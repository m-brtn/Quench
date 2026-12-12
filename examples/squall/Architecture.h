#pragma once

#include "Finish.h"
#include "shaders/GardenBeds.h"

#include <glm/vec2.hpp>

#include <array>
#include <utility>
#include <vector>

namespace quench::render {
class Renderer;
} // namespace quench::render

namespace squall {

// The pool: straight sides at x = +-kPoolHalfWidth from the round end's centre north to the wall at z = kPoolNorth, and
// to the south a half circle of the same radius around kRoundEnd. The water's surface at rest is 0.24 m under the deck.
inline constexpr float kPoolHalfWidth = 6.0f;
inline constexpr float kPoolNorth = 10.0f;
inline constexpr glm::vec2 kRoundEnd{0.0f, -4.0f};
// The steel ladders: on the west (-1) or east (+1) wall, at a z; their rails stand 0.32 m out from the wall.
struct PoolLadder {
    float side;
    float z;
};
inline constexpr std::array<PoolLadder, 2> kPoolLadders{{{-1.0f, 3.7f}, {1.0f, 0.9f}}};

// The court's outline, its levels and what stands on them are Court.h's.
// Raised planting beds on the deck (their caps 0.32 m high, shrubs above), from low to high corner in x and z.
struct GardenBed {
    glm::vec2 low, high;
    float corner;
};
inline constexpr std::array<GardenBed, 2> kGardenBeds{{{{SQUALL_BED_0_LOW}, {SQUALL_BED_0_HIGH}, SQUALL_BED_0_CORNER},
                                                       {{SQUALL_BED_1_LOW}, {SQUALL_BED_1_HIGH}, SQUALL_BED_1_CORNER}}};
// The cabana's posts stand at its corners; its roof from 2.48 m up.
inline constexpr glm::vec2 kCabanaLow{14.9f, -0.85f}, kCabanaHigh{18.25f, 3.85f};
// The bar's pavilion on the terrace: its floor, level with the terrace (court::kTerrace), lies between x = kBarWest
// and kBarEast from z = kBarBack, where its rear wall stands, to its front edge at z = kBarFloorFront; around it lies
// a limestone threshold (0.30 m deep in front, 0.33 m at the sides) with a slot drain outside. Its roof ends 0.28 m
// behind the floor's front edge. kBarFront is where the forecourt in front of it begins.
inline constexpr float kBarWest = -8.25f, kBarEast = 7.25f, kBarFront = -15.92f, kBarBack = -24.4f;
inline constexpr float kBarFloorFront = kBarFront - 0.72f;
// What the walking eye stays out of in the pavilion (x and z, from a low to a high corner): the bar from the front
// edge of its counter's top (z = -20.70) back past the rear wall, across the pavilion and the thresholds at its
// sides; the timber screens at its sides together with the outer columns of its front; and the two middle columns
// of the front.
struct BarKeepOut {
    glm::vec2 low, high;
};
inline constexpr std::array<BarKeepOut, 5> kBarKeepOut{
    {{{kBarWest - 0.33f, kBarBack - 6.0f}, {kBarEast + 0.33f, -20.70f}},
     {{-8.15f, -20.70f}, {-7.85f, -17.48f}},
     {{6.85f, -20.70f}, {7.15f, -17.48f}},
     {{-3.15f, -17.96f}, {-2.85f, -17.48f}},
     {{1.85f, -17.96f}, {2.15f, -17.48f}}}};

// The pool's four wall lamps: their lights and the lens's glow, which the court switches on at dusk.
struct PoolLamps {
    std::vector<std::pair<quench::render::LightId, quench::render::LightDesc>> lights; // as they are when lit
    quench::render::MaterialId lens{};
    quench::render::MaterialDesc lensLit{};

    void light(quench::render::Scene& scene, bool on) const;
};

quench::Result<PoolLamps> addArchitecture(quench::render::Scene& scene, quench::render::Renderer& renderer,
                                          const FinishTextures& timber, const FinishTextures& stone,
                                          glm::vec2 rainDriftPerMetre);

} // namespace squall
