#ifndef QUENCH_GATHER_RAYS_HLSLI
#define QUENCH_GATHER_RAYS_HLSLI

// The directions a probe of the screen looks in (quench/Gather.hlsli), known to the pass that traces them
// (rt_gather_fs) and to the one that adds them up (gather_project_fs).

#include "quench/Gather.hlsli"

#include "RayCommon.hlsli"

// The direction of one ray: a part of its own of the square of directions, a new place in it every frame (the steps of
// the R2 sequence cover it evenly over the frames). Over a surface in proportion to the cosine, around a leaf evenly.
float3 rtGatherRay(int2 tile, int2 cell, QuenchGatherPlace p) {
    uint seed = rtSeed(uint2(tile), uint(cell.x + cell.y * QUENCH_GATHER_RAYS), 0x3c6eu);
    const float2 start = float2(rtRandom(seed), rtRandom(seed));
    const float frame = float(uint(quenchFrame.options.y) & 1023u);
    const float2 u =
        (float2(cell) + frac(start + frame * float2(0.7548777, 0.5698403))) / float(QUENCH_GATHER_RAYS);
    if (!p.leaf) return rtCosineDirection(p.normal, u);
    const float y = 1.0 - 2.0 * u.x;
    const float r = sqrt(saturate(1.0 - y * y));
    const float a = 6.2831853 * u.y;
    return float3(r * cos(a), y, r * sin(a));
}

#endif
