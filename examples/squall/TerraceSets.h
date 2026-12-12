#pragma once

// The cafe sets on the bar terrace's west part: four round tables of turned limestone on bronze pedestals, each with
// two or three teak armchairs with sling seats and backs, of the same make as the court's chaises. One table is left
// with two espresso cups on it, one has a bud vase; each has a hurricane candle with a small warm light.

#include "Court.h"
#include "Finish.h"

#include <vector>

namespace quench::render {
class Renderer;
} // namespace quench::render

namespace squall {

// Adds the terrace's sets to the scene, in the furniture's finishes: the timber and the stone that the court's
// furniture is made of. Each piece is one mesh in its own frame with an instance at each place.
quench::Result<void> addTerraceSets(quench::render::Scene& scene, quench::render::Renderer& renderer,
                                    const FinishTextures& timber, const FinishTextures& stone);
// Appends the sets' static solids for the floats' physics (court::solids gathers them): an upright cylinder for each
// table and two boxes for each chair (its seat and arms, its back).
void terraceSetSolids(std::vector<court::Solid>& solids);
// Lights the candles' small lights (on: as they are added) or puts them out (by day, when a candle's light would
// only show as a warm stain on the chairs; the flames stay). The game calls it when the time of day changes.
void lightTerraceCandles(quench::render::Scene& scene, bool on);
// Where the sets stand on the floor, for the dust and dirt that gather round what stands on the paving: (x, y, z,
// radius) of each table's foot and of each chair's four feet.
std::vector<glm::vec4> terraceSetFeet();

} // namespace squall
