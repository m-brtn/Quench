#pragma once

// The court's props: the lanterns and the terracotta pots (their places are Court.h's kLanterns and kPots), the
// pool's fittings (the handrail at the entry steps, the lifebuoy, the shower) and the deck's small services.

#include "Court.h"
#include "Finish.h"

#include <vector>

namespace quench::render {
class Renderer;
} // namespace quench::render

namespace squall {

// Adds the props to the scene, in the furniture's finishes: the timber and the stone that the court's furniture is
// made of.
quench::Result<void> addCourtProps(quench::render::Scene& scene, quench::render::Renderer& renderer,
                                   const FinishTextures& timber, const FinishTextures& stone);
// Lights the lanterns' candles or puts them out: their lights, the flames and the glow in the wax. addCourtProps
// adds them lit; the court lights them from dusk to dawn, as it does the pool's lamps (PoolLamps::light).
void lightCourtLanterns(quench::render::Scene& scene, bool lit);
// Appends the props' static solids for the floats' physics (court::solids gathers them).
void propsSolids(std::vector<court::Solid>& solids);

} // namespace squall
