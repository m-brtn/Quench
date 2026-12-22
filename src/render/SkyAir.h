#pragma once

#include "quench/SceneUniforms.h"

namespace quench::render {

// Works out what the shaders read of the sky for every surface's haze, from the sky's members of the frame's uniforms:
// the scattering sky's scale (seaHazeColor.w) and the light around the horizon (hazeRing). Once a frame in place of the
// whole sky in every pixel. To be called again after a change of those members (Clouds.cpp).
void updateSkyAir(shader::FrameUniforms& fu);

} // namespace quench::render
