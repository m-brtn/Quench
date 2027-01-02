#ifndef QUENCH_RAY_SEA_HLSLI
#define QUENCH_RAY_SEA_HLSLI

// What a ray meets besides the triangles of the scene (RayHit.hlsli with QUENCH_RT_SAMPLERS 11): the scene's water
// and the sky with its clouds.
//
// The water's surface is a grid that its vertex shader moves and is not in the top level. A ray that comes down to the
// water before it meets anything ends in it (rtSeaMet), and rtSeaRadiance() is the light that it finds there: the sky's
// image on the waves of the water's own textures (of the frame before: the water is evaluated after the rays), the sun's
// glitter, the foam of the wakes, and what the water and the bed under it send back of the light they get. Close to the
// camera the water stands as high as its waves there (water_near_fs), farther away its level stands for the surface.

#include "quench/Fog.hlsli"
#include "quench/WaterField.h"

#include "WaterUniforms.h"
#include "WaterWind.hlsli"
#include "WakeOptics.hlsli"

TextureCube<float4> rtSkyCube : QUENCH_TEXTURE(7); // the sky with its clouds, without the sun's disc
SamplerState rtSkyCubeSampler : QUENCH_SAMPLER(7);
Texture2DArray<float4> rtWaves : QUENCH_TEXTURE(8); // the water's cascades: xy the height's slope (x, z)
SamplerState rtWavesSampler : QUENCH_SAMPLER(8);
Texture2DArray<float4> rtBed : QUENCH_TEXTURE(9); // the water's depth over its bed
SamplerState rtBedSampler : QUENCH_SAMPLER(9);
Texture2DArray<float4> rtShelter : QUENCH_TEXTURE(10); // what headlands and walls leave of the waves
SamplerState rtShelterSampler : QUENCH_SAMPLER(10);

#define WATER_SHELTER rtHit.seaShelter
#include "WaterShelter.hlsli"

// The share of each cascade's waves at a place behind headlands and walls.
float4 rtSeaLee(float2 xz) {
    float4 lee = float4(1.0, 1.0, 1.0, 1.0);
    [branch] if (rtHit.seaShelter.state.x > 0.0) lee = waterShelterAt(rtShelter, rtShelterSampler, xz);
    return lee;
}

// The water close to the camera (water_near_fs) over a width (m): x: how high it stands over its level (m), y: the share
// of it that foam covers, z: the air that a hull has beaten into it. All 0 beyond that square.
float3 rtSeaNear(float2 xz, float width) {
    float3 near = float3(0.0, 0.0, 0.0);
    [branch] if (rtHit.seaNear.z > 0.0) {
        const float2 uv = (xz - rtHit.seaNear.xy) * rtHit.seaNear.z + 0.5;
        const float2 edge = min(uv, 1.0 - uv);
        const float inside = saturate(min(edge.x, edge.y) * 12.0);
        const float lod = log2(max(width * rtHit.seaNear.z * rtHit.seaGrid.x, 1.0));
        [branch] if (inside > 0.0)
            near = rtWaves.SampleLevel(rtWavesSampler, float3(uv, float(QUENCH_WATER_NEAR_LAYER)), lod).xyz * inside;
    }
    return near;
}

// How far a ray goes before it is under the waves of that map: it ends in the faces that turn to it, which hide the
// troughs behind them, as they do for the eye. `over`: its start over the level, `height`: over the water there (m, more
// than 0). Where it leaves the map the level stands for the water.
float rtSeaMarch(float3 origin, float3 direction, float over, float height) {
    static const int kSteps = 10;
    const float down = -direction.y, crest = rtHit.seaNear.w;
    const float level = max(over, 0.0) / down;
    if (rtHit.seaNear.z <= 0.0) return level;
    const float2 room = (0.5 / rtHit.seaNear.z - (origin.xz - rtHit.seaNear.xy) * sign(direction.xz)) /
                        max(abs(direction.xz), 1e-5);
    const float edge = min(room.x, room.y), from = max(over - crest, 0.0) / down;
    if (edge <= from) return level;
    const float to = min((over + crest) / down, edge);
    float t = from;
    float clear = from > 0.0 ? max(crest - rtSeaNear(origin.xz + direction.xz * from, 0.0).x, 1e-3) : height;
    [loop] for (int k = 1; k <= kSteps; ++k) {
        // Short steps first where the ray starts among the waves.
        const float u = float(k) / float(kSteps);
        const float next = lerp(from, to, from > 0.0 ? u : u * u);
        const float gap = over - down * next - rtSeaNear(origin.xz + direction.xz * next, 0.5 * (next - t)).x;
        if (gap <= 0.0) return lerp(t, next, clear / (clear - gap));
        t = next;
        clear = gap;
    }
    return max(level, t);
}

// Whether a ray comes down to the water, and how far away that is (m; 0 where it starts a little under the surface: at
// the waterline of what stands in the waves). `image`: the ray is a part of a picture, in which waves hide each other.
bool rtSeaMet(float3 origin, float3 direction, bool image, out float way) {
    way = 0.0;
    const float over = origin.y - rtHit.sea.x;
    if (rtHit.sea.w <= 0.0 || direction.y > -5e-4) return false;
    const float height = over - rtSeaNear(origin.xz, 0.0).x;
    if (height < -0.6) return false;
    [branch] if (height > 0.0) {
        [branch] if (image) {
            way = rtSeaMarch(origin, direction, over, height);
        } else {
            way = height / -direction.y;
            // Where the ray comes down the water stands at another height.
            way = max(over - rtSeaNear(origin.xz + direction.xz * way, 0.1 * way).x, 0.0) / -direction.y;
        }
    }
    if (way > 60000.0) return false;
    [branch] if (rtHit.seaBounds.z > 0.0) {
        const float2 at = origin.xz + direction.xz * way;
        if (any(abs(at - rtHit.seaBounds.xy) > rtHit.seaBounds.zw)) return false;
    }
    return true;
}

// The water's depth at a place (m; the bed map's deepest where there is no bed).
float rtSeaDepth(float2 xz, int layers = QUENCH_WATER_BED_SHORES) {
    float depth = QUENCH_WATER_BED_RANGE - QUENCH_WATER_BED_ABOVE;
    [branch] if (rtHit.seaGrid.y > 0.5) {
        for (int layer = layers - 1; layer >= 0; --layer) {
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

#if defined(QUENCH_ENTRY_pt_fs)
// Continue the eye's ray beyond the map of the waves and wakes. rtSeaMarch already found
// the near part of the height, including the fade at its rim. Add only the missing share
// from the same displacement field water_near_fs reads. Other rays keep the cheaper level.
float ptFarWater(float3 origin, float3 direction, float way, float angle, int2 pixel) {
    const float height = rtHit.seaGrid.z;
    const float width = angle * way;
    [branch] if (height <= 0.0 || width >= 10.0 * height || way <= 0.0) return way;
    const float2 hit = origin.xz + direction.xz * way;
    const float2 off = abs(hit - rtHit.seaNear.xy) * rtHit.seaNear.z;
    const float edge = 0.5 - max(off.x, off.y);
    const float outside = rtHit.seaNear.z > 0.0 ? 1.0 - saturate(12.0 * edge) : 1.0;
    [branch] if (outside <= 0.0) return way;

    // Limit the correction near the horizon and skip water hidden by an opaque surface.
    const float down = max(-direction.y, 0.02);
    const float limit = min(0.25 * way, height / down);
    const float z = rtDepth.Load(int3(pixel, 0));
    [branch] if (z * (way - limit) * dot(direction, quenchFrame.cameraFwd.xyz) > quenchFrame.cameraFwd.w) return way;
    const float depth = rtSeaDepth(hit);
    [branch] if (depth <= 0.0) return way;
    const float modes = rtHit.seaGrid.x;
    const float texel = 1.0 / max(rtHit.seaNear.z * modes, 1.0);
    const float footprint = max(texel, 0.5 * width / down);
    const float scale = outside * (1.0 - smoothstep(4.0 * height, 10.0 * height, width)) / down;
    const float4 lee = rtSeaLee(hit);

    // Two evaluations: first at the level, then where that wave meets the ray, taking
    // out its horizontal displacement to find the rest position. Dampen the second
    // correction where a grazing ray can skip from a crest into the next trough.
    float2 rest = hit;
    float shift = 0.0;
    [unroll] for (int step = 0; step < 2; ++step) {
        float3 moved = float3(0.0, 0.0, 0.0);
        [loop] for (int c = 0; c < int(rtHit.sea.y); ++c) {
            const float frequency = rtHit.seaPatches[c];
            [branch] if (footprint * frequency >= 1.0) break;
            [branch] if (rtHit.seaSlopes[c] <= 0.0) continue;
            const float share = quenchWaterShoal(depth, rtHit.seaShoal[c]) * lee[c];
            const float lod = log2(max(footprint * frequency * modes, 1.0));
            const float3 uv = float3(rest * frequency + 0.5 / modes, float(c));
            moved += ptDisplacement.SampleLevel(ptDisplacementSampler, uv, lod).xyz * share;
        }
        const float next = clamp(-moved.y * scale, -limit, limit);
        shift = step == 0 ? next : lerp(shift, next, 0.5);
        rest = hit + direction.xz * shift - moved.xz;
    }
    return way + shift;
}
#endif

// The sky along a direction as something of a roughness reflects it: with its clouds where there is a sky cube.
float3 rtSkyAt(float3 direction, float roughness) {
    return quenchSkyReflection(rtSkyCube, rtSkyCubeSampler, direction, roughness);
}

// How much longer than wide the hardware's anisotropic filter makes a piece of the water at most.
static const float kRtSeaAnisotropy = 8.0;

// The slope of the water's waves at a place over a piece of it (`spread`, as rtSeaSeen() has it), and in `rough` the
// mean square slope of the waves narrower than that.
// The path tracer also keeps the longer waves in imageSlope for the reflected scene.
float2 rtSeaSlope(float2 xz, float depth, float4 spread, float squall, float imageSpan, out float rough,
                  out float2 imageSlope) {
    imageSlope = float2(0.0, 0.0);
    const int held = int(rtHit.sea.y);
    const float modes = rtHit.seaGrid.x;
    const float2 edges = float2(length(spread.xy), length(spread.zw));
    const float longer = max(edges.x, edges.y);
    const float shorter = max(min(edges.x, edges.y), longer / kRtSeaAnisotropy);
    float2 slope = float2(0.0, 0.0);
    rough = rtHit.sea.z;
    const float4 lee = rtSeaLee(xz);
    const float height = rtHit.seaShelter.state.x > 0.0 ? waterShelterHeight(lee) : 1.0;
    for (int c = 0; c < 4; ++c) {
        const float scale = rtHit.seaPatches[c];
        if (scale <= 0.0) continue;
        const float share = (rtHit.seaGrid.y > 0.5 ? quenchWaterShoal(depth, rtHit.seaShoal[c]) : 1.0) * lee[c];
        // The waves along the piece's length are lost sooner than those across it.
        const float2 lod = log2(max(float2(shorter, longer) * (scale * modes), 1.0));
        const float2 seen = c < held ? saturate(1.0 - lod / log2(modes)) : float2(0.0, 0.0);
        [branch] if (seen.x > 0.05 && share > 0.0) {
            const float3 uv = float3(xz * scale + 0.5 / modes, float(c));
            const float2 dx = spread.xy * scale, dy = spread.zw * scale;
            const float2 direct = rtWaves.SampleGrad(rtWavesSampler, uv, dx, dy).xy;
            const float2 d = waterLeeSlope(rtWaves, rtWavesSampler, direct, xz, scale, uv, dx, dy, height);
            const float2 wave = d * share * waterWindSlope(squall, scale * modes);
            slope += wave;
            imageSlope += wave * waterImageKeep(scale, imageSpan);
        }
        rough += rtHit.seaSlopes[c] * share * share * (1.0 - 0.5 * (seen.x + seen.y));
    }
    rough = clamp(rough, 1e-4, 0.4);
    return slope;
}

// The light that comes back from the water at P (on its surface) against `direction`. `spread`: the piece of it that the
// ray stands for, xy and zw its two edges (world xz, m): narrower waves are not seen one by one, they roughen the
// surface. `lights`: how many of the frame's lights shine on it. `sunlit`: how much of the sun reaches it.
float3 rtSeaSeen(float3 P, float3 direction, float4 spread, int lights, bool diffuse, out float sunlit) {
    sunlit = 0.0;
    const float3 V = -direction;
    const float depth = rtSeaDepth(P.xz);
    const float2 edges = float2(length(spread.xy), length(spread.zw));
    const float longer = max(edges.x, edges.y);
    const float shorter = max(min(edges.x, edges.y), longer / kRtSeaAnisotropy);
    float rough;
    float2 unused;
    const float2 slope = rtSeaSlope(P.xz, depth, spread, 0.0, 0.0, rough, unused);
    float3 n = normalize(float3(-slope.x, 1.0, -slope.y));
    const float facing = dot(n, V);
    if (facing < 0.04) n = normalize(n + V * (0.04 - facing));
    // A ray straight down onto a wave: rounding takes the cosine past 1, and a power of what is left is not a number.
    const float NdotV = clamp(dot(n, V), 0.04, 1.0);
    // The mean reflectance of a rough water (Bruneton et al. 2010).
    const float sigma = sqrt(0.5 * rough);
    const float fresnel =
        0.02 + 0.98 * pow(1.0 - NdotV, 5.0 * exp(-2.69 * sigma)) / (1.0 + 22.7 * pow(sigma, 1.5));
    float3 up = reflect(direction, n);
    up.y = max(up.y, 0.0) + 0.5 * sigma + 0.01;
    // A bounce off the water must not reintroduce open sky beneath an overhang. Check
    // the reflected direction once for the near field. The sun keeps its own visibility.
    const float3 reflected = normalize(up);
    const float far = smoothstep(60.0, 80.0, length(P - quenchFrame.cameraPos.xyz));
    float3 open = 1.0;
    [branch] if (far < 1.0 && any(quenchFrame.skyAmbient.rgb > 0.0))
        open = lerp(rtVisibility(P, reflected, 8.0), float3(1, 1, 1), far);
    const float3 mirrored = rtSkyAt(reflected, sqrt(sqrt(rough))) * open;
    // The light that goes in: the sun's and the sky's. Some of it comes back from the water, some from the bed.
    const QuenchWaterOptics medium = quenchWaterAt(rtHit.seaOptics, P.x, P.z, rtSeaDepth(P.xz, QUENCH_WATER_BED_LAYERS));
    const float3 extinction = medium.absorption.rgb + medium.scattering.rgb;
    const float3 kept = exp(-2.0 * extinction * max(depth, 0.0));
    const float3 bed = float3(0.40, 0.36, 0.27);
    RtSurface s;
    s.position = P;
    s.face = float3(0, 1, 0);
    s.normal = n;
    s.back = false;
    s.albedo = lerp(0.33 * medium.scattering.rgb / max(extinction, 1e-6), bed, kept);
    s.opacity = 1.0;
    s.roughness = sqrt(sqrt(rough + 0.0008));
    s.metallic = 0.0;
    s.emissive = float3(0.0, 0.0, 0.0);
    s.anisotropy = 0.0;
    s.anisotropyDirection = float3(1.0, 0.0, 0.0);
    s.coat = float3(0.0, 0.0, 0.0);
    s.light = 0;
    float3 color = float3(0.0, 0.0, 0.0), shine = color;
    const float3 sun = quenchFrame.sunDir.xyz;
    // The diffuse gather averages many directions. Its sky samples can estimate the light
    // scattered in the water too. A single mirror ray cannot: a small mirror directly above
    // a calm sea blocks its own image of the sky but leaves almost the whole hemisphere open.
    const float3 ambient = diffuse ? quenchFrame.skyAmbient.rgb * open : quenchFrame.skyAmbient.rgb;
    float3 lit = ambient;
    [branch] if (quenchFrame.sunDir.w > 0.0 && sun.y > 0.0) {
        const float3 arrives = rtVisibility(P + float3(0.0, 0.03, 0.0), sun, rtHit.params.z);
        sunlit = max(arrives.x, max(arrives.y, arrives.z));
        const float3 E = quenchFrame.sunColor.rgb * quenchOvercastSun(P) * arrives;
        lit += E * ((0.25 + 0.75 * saturate(dot(n, sun))) / QUENCH_PI);
        const float3 H = normalize(sun + V);
        const float glint = ggxSpec(saturate(dot(n, H)), NdotV, saturate(dot(n, sun)), s.roughness) * saturate(dot(n, sun));
        color += E * s.albedo * (sun.y * 0.97 / QUENCH_PI);
        shine = E * glint * fresnelSchlick(((float3)(0.02)), saturate(dot(V, H)));
    }
    color += rtPunctualLights(s, V, false, lights);
    color += ambient * s.albedo;
    // A wake: milky with fine bubbles, white where its foam lies (water_fs).
    const float3 near = rtSeaNear(P.xz, sqrt(shorter * longer));
    [branch] if (near.z > 0.01)
        color = wakeScatter(color, extinction, rtHit.seaFoam.rgb * lit, near.z, V.y);
    color = lerp(color + shine, mirrored, fresnel);
    return lerp(color, 0.94 * rtHit.seaFoam.rgb * lit, near.y);
}

// The same for a ray `footprint` m wide.
float3 rtSeaRadiance(float3 P, float3 direction, float footprint, int lights, out float sunlit) {
    const float width = footprint / sqrt(max(-direction.y, 0.06));
    return rtSeaSeen(P, direction, float4(width, 0.0, 0.0, width), lights, true, sunlit);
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
