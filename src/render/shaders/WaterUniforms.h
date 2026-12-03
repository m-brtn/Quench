#ifndef QUENCH_RENDER_WATER_UNIFORMS_H
#define QUENCH_RENDER_WATER_UNIFORMS_H

// Uniform blocks of the water (src/render/shaders/water.hlsl), filled by src/render/Water.cpp.

#include "quench/Shared.h"

// Mip levels in WaterDrawUniforms::slopes (a cascade of 512 modes has 10).
#define QUENCH_WATER_SLOPE_LEVELS 10

QUENCH_SHARED_BEGIN

// Uniform slot 0 of the waves' compute passes.
struct QUENCH_ALIGN16 WaterSimUniforms {
    float4 grid; // x: modes per side of a cascade, y: its log2, z: cascades, w: unused
    // water_spectrum_cs: x: the waves' clock, 0..1 over QUENCH_WATER_PERIOD. water_fft_cs: x: the stage (0: the
    // first, which also puts the modes in bit-reversed order), y: 1 along a column, 0 along a row.
    float4 stage;
};

// Uniform slot 0 of the fragment shader that turns a cascade's transformed fields into its textures.
struct QUENCH_ALIGN16 WaterResolveUniforms {
    float4 grid; // x: modes per side, y: the cascade, z: the choppiness, w: 1 when the history is read
    float4 foam; // x: how far the folded water's mark recovers this frame (stretch), yzw: unused
};

// Uniform slot 1 of the water's draw, vertex and fragment (slot 0 holds FrameUniforms).
struct QUENCH_ALIGN16 WaterDrawUniforms {
    // The ring being drawn: xy: its centre (world xz, m; a multiple of two cells), z: its cell (m), w: cells per
    // side.
    float4 ring;
    // x: the distance from the camera (the larger of |x| and |z|, and of the camera's height term) where the ring's
    // vertices start to move onto the next ring's grid, y: 1 / the distance over which they do, z: the camera's
    // height term (m), w: 0 a ring, 1 the last ring (the waves fade toward its rim), 2 the skirt to the horizon
    float4 morph;
    float4 place;      // x: the water's level (world y, m), y: cascades, z: modes per side, w: the textures' last mip
    float4 patches;    // per cascade: 1 / its patch's length (1/m; 0: none)
    float4 lens;       // xy: half the projection's scale (uv per unit of x / depth, y / depth), z: the near plane (m)
    float4 absorption; // rgb: what a metre of water takes from light (1/m)
    float4 scattering; // rgb: what a metre of water scatters back (1/m)
    float4 foam;       // rgb: the foam's colour, w: its amount (WaterLook::foam)
    // x: the mean square slope of the waves shorter than any texture shows, y: the significant wave height (m),
    // z: the share of the sea the breaking waves whiten on average (0..1), w: unused
    float4 waves;
    // Per mip level, per cascade: the mean square slope of the waves that level of the cascade's textures cannot
    // show (water::Waves::unresolvedSlopes).
    float4 slopes[QUENCH_WATER_SLOPE_LEVELS];
};

QUENCH_SHARED_END

#endif
