#ifndef QUENCH_RAY_SEA_HLSLI
#define QUENCH_RAY_SEA_HLSLI

// What a ray meets besides the triangles of the scene (RayHit.hlsli with QUENCH_RT_SAMPLERS 10): the scene's water
// and the sky with its clouds.
//
// The water's surface is a grid that its vertex shader moves and is not in the top level. A ray that comes down to the
// water's level before it meets anything ends in it (rtSeaMet), and rtSeaRadiance() is the light that it finds there:
// the sky's image on the waves of the water's own textures (of the frame before: the water is evaluated after the rays), the
// sun's glitter, and what the water and the bed under it send back of the light they get. The level stands for the
// surface: a crest does not hide the foot of what stands in the water.

#include "quench/Fog.hlsli"
#include "quench/WaterField.h"

#include "WaterUniforms.h"

TextureCube<float4> rtSkyCube : QUENCH_TEXTURE(7); // the sky with its clouds, without the sun's disc
SamplerState rtSkyCubeSampler : QUENCH_SAMPLER(7);
Texture2DArray<float4> rtWaves : QUENCH_TEXTURE(8); // the water's cascades: xy the height's slope (x, z)
SamplerState rtWavesSampler : QUENCH_SAMPLER(8);
Texture2DArray<float4> rtBed : QUENCH_TEXTURE(9); // the water's depth over its bed
SamplerState rtBedSampler : QUENCH_SAMPLER(9);

// Whether a ray comes down to the water, and how far away that is (m; 0 where it starts a little under the level: at
// the waterline of what stands in the waves).
bool rtSeaMet(float3 origin, float3 direction, out float way) {
    way = 0.0;
    const float height = origin.y - rtHit.sea.x;
    if (rtHit.sea.w <= 0.0 || direction.y > -5e-4 || height < -0.6) return false;
    way = max(height, 0.0) / -direction.y;
    if (way > 60000.0) return false;
    [branch] if (rtHit.seaBounds.z > 0.0) {
        const float2 at = origin.xz + direction.xz * way;
        if (any(abs(at - rtHit.seaBounds.xy) > rtHit.seaBounds.zw)) return false;
    }
    return true;
}

// The water's depth at a place (m; the bed map's deepest where there is no bed).
float rtSeaDepth(float2 xz) {
    float depth = QUENCH_WATER_BED_RANGE - QUENCH_WATER_BED_ABOVE;
    [branch] if (rtHit.seaExtinction.w > 0.5) {
        for (int layer = QUENCH_WATER_BED_LAYERS - 1; layer >= 0; --layer) {
            const float4 place = rtHit.seaBed[layer];
            const float2 uv = (xz - place.xy) * place.z + 0.5;
            const float2 edge = min(uv, 1.0 - uv);
            const float inside = place.z > 0.0 ? saturate(min(edge.x, edge.y) * 16.0) : 0.0;
            [branch] if (inside > 0.0)
                depth = lerp(depth, rtBed.SampleLevel(rtBedSampler, float3(uv, float(layer)), 0.0).r, inside);
        }
    }
    return depth;
}

// The sky along a direction as something of a roughness reflects it: with its clouds where there is a sky cube.
float3 rtSkyAt(float3 direction, float roughness) {
    return quenchSkyReflection(rtSkyCube, rtSkyCubeSampler, direction, roughness);
}

// The light that comes back from the water at P (at its level) against `direction`. `footprint`: how wide the ray is
// there (m): narrower waves are not seen one by one, they roughen the surface. `lights`: how many of the frame's
// lights shine on it. `sunlit`: how much of the sun reaches it.
float3 rtSeaRadiance(float3 P, float3 direction, float footprint, int lights, out float sunlit) {
    sunlit = 0.0;
    const float3 V = -direction;
    const float depth = rtSeaDepth(P.xz);
    const int held = int(rtHit.sea.y);
    const float modes = rtHit.seaBody.w;
    const float width = footprint / sqrt(max(V.y, 0.06));
    float2 slope = float2(0.0, 0.0);
    float rough = rtHit.sea.z;
    for (int c = 0; c < 4; ++c) {
        const float scale = rtHit.seaPatches[c];
        if (scale <= 0.0) continue;
        const float share = rtHit.seaExtinction.w > 0.5 ? quenchWaterShoal(depth, rtHit.seaShoal[c]) : 1.0;
        const float lod = log2(max(width * scale * modes, 1.0));
        const float seen = c < held ? saturate(1.0 - lod / log2(modes)) : 0.0;
        [branch] if (seen > 0.05 && share > 0.0)
            slope += rtWaves.SampleLevel(rtWavesSampler, float3(P.xz * scale + 0.5 / modes, float(c)), lod).xy * share;
        rough += rtHit.seaSlopes[c] * share * share * (1.0 - seen);
    }
    rough = clamp(rough, 1e-4, 0.4);
    float3 n = normalize(float3(-slope.x, 1.0, -slope.y));
    const float facing = dot(n, V);
    if (facing < 0.04) n = normalize(n + V * (0.04 - facing));
    const float NdotV = max(dot(n, V), 0.04);
    // The mean reflectance of a rough water (Bruneton et al. 2010).
    const float sigma = sqrt(0.5 * rough);
    const float fresnel =
        0.02 + 0.98 * pow(1.0 - NdotV, 5.0 * exp(-2.69 * sigma)) / (1.0 + 22.7 * pow(sigma, 1.5));
    float3 up = reflect(direction, n);
    up.y = max(up.y, 0.0) + 0.5 * sigma + 0.01;
    const float3 mirrored = rtSkyAt(normalize(up), sqrt(sqrt(rough)));
    // The light that goes in: the sun's and the sky's. Some of it comes back from the water, some from the bed.
    const float3 kept = exp(-2.0 * rtHit.seaExtinction.rgb * max(depth, 0.0));
    const float3 bed = float3(0.40, 0.36, 0.27);
    RtSurface s;
    s.position = P;
    s.normal = n;
    s.back = false;
    s.albedo = lerp(rtHit.seaBody.rgb, bed, kept);
    s.opacity = 1.0;
    s.roughness = sqrt(sqrt(rough + 0.0008));
    s.metallic = 0.0;
    s.emissive = float3(0.0, 0.0, 0.0);
    s.anisotropy = 0.0;
    s.anisotropyDirection = float3(1.0, 0.0, 0.0);
    s.light = 0;
    float3 color = float3(0.0, 0.0, 0.0);
    const float3 sun = quenchFrame.sunDir.xyz;
    [branch] if (quenchFrame.sunDir.w > 0.0 && sun.y > 0.0) {
        const float3 arrives = rtVisibility(P + float3(0.0, 0.03, 0.0), sun, rtHit.params.z);
        sunlit = max(arrives.x, max(arrives.y, arrives.z));
        const float3 E = quenchFrame.sunColor.rgb * quenchOvercastSun() * arrives;
        const float3 H = normalize(sun + V);
        const float glint = ggxSpec(saturate(dot(n, H)), NdotV, saturate(dot(n, sun)), s.roughness) * saturate(dot(n, sun));
        color += E * (s.albedo * (sun.y * 0.97 / QUENCH_PI) +
                      glint * fresnelSchlick(((float3)(0.02)), saturate(dot(V, H))));
    }
    color += rtPunctualLights(s, V, false, lights);
    color += quenchFrame.skyAmbient.rgb * s.albedo;
    color = lerp(color, mirrored, fresnel);
    return color;
}

float3 rtSeaRadiance(float3 P, float3 direction, float footprint, int lights) {
    float sunlit;
    return rtSeaRadiance(P, direction, footprint, lights, sunlit);
}

// What the air between two places of a ray adds and takes: the fog and the haze over a sea, for what lies far away.
float3 rtThroughAir(float3 color, float3 at, float3 origin) {
    const float4 fog = fogAt(at, origin);
    return lerp(color, fog.rgb, fog.a);
}

#endif
