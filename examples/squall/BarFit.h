#pragma once

// The bar's fitting-out: the stools at the counter and the foot rail, what stands on the counter's top, the back
// bar's small ware and the high tables on the terrace in front of the pavilion. The large pieces that the rain
// shelter's bake has to see (the back bar's cabinet with its sink and tap, the stemware rack's joinery) are built in
// Architecture.cpp's pavilion from the places below, so that the ware here lands on them.

#include "Court.h"
#include "Finish.h"

#include <glm/vec2.hpp>

#include <array>
#include <cstddef>
#include <vector>

namespace quench::render {
class Renderer;
} // namespace quench::render

namespace squall {

namespace bar {

// The bar's floor (y).
inline constexpr float kFloor = court::kTerrace;
// The counter (pavilion): its limestone top from kCounterWest to kCounterEast and from kCounterBack to its front
// edge kCounterEdge, its upper face at kCounterTop; the face of its slatted front at kCounterFace.
inline constexpr float kCounterWest = -7.11f, kCounterEast = 2.88f, kCounterBack = -21.67f, kCounterEdge = -20.70f;
inline constexpr float kCounterTop = 1.45f, kCounterFace = -20.79f;
// The back bar along the rear wall: a cabinet from kBackWest to kBackEast, from the wall's timber lining
// (kBackWall) to its front kBackFront, under a limestone top whose upper face is at kBackTop. A sink is let into the
// top about kSink, kSinkHalf (x, z) in size, with a gooseneck tap behind it.
inline constexpr float kBackWest = -7.55f, kBackEast = 2.35f, kBackWall = -23.865f, kBackFront = -23.29f;
inline constexpr float kBackTop = 1.33f;
inline constexpr glm::vec2 kSink{-1.95f, -23.56f}, kSinkHalf{0.23f, 0.15f};
// The niches in the rear wall (pavilion): their middles in x, and the upper faces of their two shelves, which run
// from the niche's panel (kShelfBack) to kShelfFront in z and kShelfHalf to each side of the middle.
inline constexpr std::array<float, 3> kNicheX{-5.45f, -0.65f, 4.15f};
inline constexpr std::array<float, 2> kShelfTops{1.775f, 2.425f};
inline constexpr float kShelfBack = -23.80f, kShelfFront = -23.51f, kShelfHalf = 1.13f;
// The stemware rack over the counter's east end: kRackSlots slots along z between kRackWest and kRackEast, from
// kRackBack to kRackFront. Its bronze rails (BarFit.cpp) are inverted tees: thin lips whose upper faces are at
// kRackFlange, on which the glasses' feet rest, and a web up to kRackWebTop, where the teak frame (pavilion) holds
// them. The slots between the lips are kRackGap wide, narrower than a glass's foot.
inline constexpr float kRackWest = 1.06f, kRackEast = 1.86f, kRackBack = -21.44f, kRackFront = -20.98f;
inline constexpr float kRackFlange = 2.40f, kRackWebTop = kRackFlange + 0.028f, kRackGap = 0.052f;
inline constexpr int kRackSlots = 8;
inline constexpr float kRackPitch = (kRackEast - kRackWest) / float(kRackSlots);

} // namespace bar

// Adds the bar's fitting-out to the scene, in the furniture's finishes: the timber and the stone that the court's
// furniture is made of.
quench::Result<void> addBarFit(quench::render::Scene& scene, quench::render::Renderer& renderer,
                               const FinishTextures& timber, const FinishTextures& stone);
// Logs the triangles that pavilion() builds for the bar (the back bar and the rack's frame), counted there.
void notePavilionTriangles(std::size_t backBar, std::size_t rack, std::size_t whole);
// Appends the static solids of the bar's fitting-out for the floats' physics (court::solids gathers them).
void barSolids(std::vector<court::Solid>& solids);

} // namespace squall
