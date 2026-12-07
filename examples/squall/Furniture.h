#pragma once

#include "Finish.h"

namespace quench::render {
class Renderer;
} // namespace quench::render

namespace squall {

quench::Result<void> addFurniture(quench::render::Scene& scene, quench::render::Renderer& renderer,
                                  const FinishTextures& timber);

} // namespace squall
