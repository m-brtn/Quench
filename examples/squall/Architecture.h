#pragma once

#include "Finish.h"

namespace quench::render {
class Renderer;
} // namespace quench::render

namespace squall {

quench::Result<void> addArchitecture(quench::render::Scene& scene, quench::render::Renderer& renderer,
                                     const FinishTextures& timber, glm::vec2 rainDriftPerMetre);

} // namespace squall
