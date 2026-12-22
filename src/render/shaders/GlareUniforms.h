#ifndef QUENCH_RENDER_GLARE_UNIFORMS_H
#define QUENCH_RENDER_GLARE_UNIFORMS_H

// Uniform block of the sun's glare (src/render/shaders/glare.hlsl), read by src/render/SunGlare.cpp.

#include "quench/Shared.h"

QUENCH_SHARED_BEGIN

// Fragment uniform slot 1 of the glare passes (slot 0 holds FrameUniforms).
struct QUENCH_ALIGN16 GlareUniforms {
    float4 sun;  // xyz: the direction toward the sun in the camera's axes (x right, y up, z ahead), w: the disc's
                 // angular radius (radians)
    float4 lens; // xy: tangents of half the horizontal and vertical field of view, z: the ghosts' strength, w: how much
                 // of the glare is left as the sun leaves the picture (1 inside)
    float4 light; // rgb: the sun's irradiance times the glare's strength, as the target takes it, w: the weight of this
                  // frame's look at the disc against the frames before (1: no frames before)
    float4 target; // xy: 1 / the picture's size (pixels), zw: unused
};

QUENCH_SHARED_END

#endif
