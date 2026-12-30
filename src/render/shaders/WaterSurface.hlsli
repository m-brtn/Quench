// Both the colour and the sun visibility pass rasterize water_vs. Clip the same displaced points in both.
struct WaterVaryings {
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    // xy: the rest position of the water here (world xz), z: how much of the waves the rings leave (they fade out
    // toward the last ring's rim; the skirt beyond it is flat), w: the wind's gust here along the mean wind, as a
    // share of it (0: the mean wind, or no weather)
    float4 rest : TEXCOORD1;
    // x: the height of the open sea's waves here (m over the level), before a shore takes its share of them, y: how
    // far the mesh is lifted here for the wash up a shore (m; waterWashLift), z: a basin's cat's paw here (-1: the
    // smooth lane of a lull .. 1: the middle of a paw; 0: none)
    float3 open : TEXCOORD2;
};

// Whether a world xz is outside a water with an end (WaterDrawUniforms::bounds).
bool waterOutside(float2 xz) { return wd.bounds.z > 0.0 && any(abs(xz - wd.bounds.xy) > wd.bounds.zw); }

#include "WaterHull.hlsli"
