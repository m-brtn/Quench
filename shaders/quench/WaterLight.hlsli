#ifndef QUENCH_WATER_LIGHT_HLSLI
#define QUENCH_WATER_LIGHT_HLSLI

// The light that the waves of an open sea throw back at what stands over them (docs/water.md, "The light the waves
// throw back"): the moving net on a hull, a quay or the underside of a bridge. A material asks for it with
// MaterialDesc::waterLight and quenchShade adds it. The frame's map is the material's texture 3, with params[3] beside
// it; a custom surface can read them too while quenchMaterial.coat.w is over 0.5 (0 in a frame without the map: no water, a
// basin, caustics off).
//
// The map holds how many times denser than on flat water the sunlight is that the waves send past a place. The
// renderer throws the light of a grid of facets of the frame's own waves along their reflected rays and adds up where
// they land. Two tiles, side by side, each repeating with the patch of waves it was made from: the longer ripples'
// (metres) and the short ones' (decimetres). Four channels: the same after QUENCH_WATER_LIGHT_RUN metres of the way
// up, and 2.7, 7.4 and 20 times as far.

#include "quench/SceneUniforms.h"

// The way to the light that the map was made for: a low sun counts as QUENCH_WATER_LIGHT_LOW, or its rays would run
// tens of metres over the water before they meet anything and the net would have dissolved.
float3 quenchWaterLightWay(float3 L) {
    const float y = clamp(L.y, QUENCH_WATER_LIGHT_LOW, 1.0);
    return float3(L.xz * (sqrt(1.0 - y * y) * rsqrt(max(dot(L.xz, L.xz), 1e-6))), y).xzy;
}

float2 quenchWaterLightTile(float2 uv, float tile) {
    const float side = QUENCH_WATER_LIGHT_TILE + 2.0 * QUENCH_WATER_LIGHT_BORDER;
    const float2 texel = frac(uv) * QUENCH_WATER_LIGHT_TILE + QUENCH_WATER_LIGHT_BORDER;
    return float2(texel.x + tile * side, texel.y) / float2(2.0 * side, side);
}

// The density at a place (world) of the light that comes up from the water: 1 on the mean, near 0 in the net's
// meshes, several times 1 in its threads. `from`: where on the water (world xz) that light left it.
float quenchWaterLightNet(Texture2D<float4> map, SamplerState mapSampler, float4 info, float3 world, float3 L,
                          out float2 from) {
    const float3 way = quenchWaterLightWay(L);
    const float run = max(world.y - info.w, 0.0) / way.y;
    from = world.xz + way.xz * run;
    const float4 at = saturate(1.0 - abs(clamp(log(max(run, 1e-3) / QUENCH_WATER_LIGHT_RUN), 0.0, 3.0) -
                                         float4(0.0, 1.0, 2.0, 3.0)));
    const float4 wide = map.SampleLevel(mapSampler, quenchWaterLightTile(from * info.x, 0.0), 0.0);
    // The long ripples also shift the short ones' net to and fro: its repeats do not show along a ship's side.
    const float2 shift = 0.45 * (clamp(wide.yz, 0.0, 2.0) - 1.0);
    const float4 fine = map.SampleLevel(mapSampler, quenchWaterLightTile((from + shift) * info.y, 1.0), 0.0);
    return lerp(1.0, dot(wide, at) * dot(fine, at), saturate(run / QUENCH_WATER_LIGHT_RUN));
}

// How much of the sunlight on the water comes to a surface with the normal N by the waves' mirrors on the mean
// (multiply by the net): what water reflects at the sun's height, on the sides that its image shines at, times
// QUENCH_WATER_LIGHT_GAIN (an exposure for daylight hides what an eye in the shade of a hull still sees). The sides that
// face away from the sun get a part of it from the steep facets and on the underside of a hull's flare.
#define QUENCH_WATER_LIGHT_GAIN 2.6
float quenchWaterLightShare(float3 N, float3 L) {
    const float3 way = quenchWaterLightWay(L);
    const float facing = saturate(dot(N, float3(way.x, -way.y, way.z)));
    const float side = saturate(0.8 - N.y) * saturate(1.0 - 0.6 * dot(N.xz, L.xz) * rsqrt(max(dot(L.xz, L.xz), 1e-4)));
    const float mirror = 0.05 + 0.98 * pow(saturate(1.0 - way.y), 5.0);
    return QUENCH_WATER_LIGHT_GAIN * max(facing, 0.55 * side) * mirror * smoothstep(0.03, 0.16, L.y);
}

#endif
