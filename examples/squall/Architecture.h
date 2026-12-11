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

// The court's deck at y = 0 within these bounds (x, z), where a retaining wall drops 2.25 m to the gardens.
inline constexpr glm::vec2 kCourtLow{-22.94f, -24.94f}, kCourtHigh{22.94f, 21.94f};
// Raised planting beds on the deck (their caps 0.32 m high, shrubs above), from low to high corner in x and z.
struct GardenBed {
    glm::vec2 low, high;
    float corner;
};
inline constexpr std::array<GardenBed, 2> kGardenBeds{{{{SQUALL_BED_0_LOW}, {SQUALL_BED_0_HIGH}, SQUALL_BED_0_CORNER},
                                                       {{SQUALL_BED_1_LOW}, {SQUALL_BED_1_HIGH}, SQUALL_BED_1_CORNER}}};
// The cabana's posts stand at its corners; its roof from 2.48 m up.
inline constexpr glm::vec2 kCabanaLow{14.9f, -0.85f}, kCabanaHigh{18.25f, 3.85f};
// The bar: three risers of 0.13 m from z = kBarFront southward, a rear wall at its back.
inline constexpr float kBarWest = -8.25f, kBarEast = 7.25f, kBarFront = -15.92f, kBarBack = -24.4f;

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
