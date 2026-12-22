// The screen's probes of quench::render::Renderer (IndirectLight::Gather; docs/render.md, "Screen probes"), around the
// pass that traces their rays (rt_gather_fs in raylight.hlsl): where they stand this frame (gather_place_fs), the light
// of their rays as a mean and a direction (gather_project_fs), and that light smoothed among the probes on the same
// surface and over the frames (gather_temporal_fs), and what each pixel's surface takes from the probes around it
// (gather_resolve_fs), which is what the surfaces read (quench/Gather.hlsli).

#include "quench/Bindings.hlsli"
#include "quench/Fullscreen.hlsli"
#include "quench/Gather.hlsli"
#include "quench/WaterLight.hlsli"

#include "GatherRays.hlsli"
#include "RayTracingUniforms.h"

#if defined(QUENCH_ENTRY_gather_place_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture2D<float4> normalTex : QUENCH_TEXTURE(1);
SamplerState normalSampler : QUENCH_SAMPLER(1);

// A pixel of each tile with a surface, another one every frame: the frames together see the whole tile.
float4 gather_place_fs(FullscreenOut vin) : SV_Target0 {
    const int2 tile = int2(vin.position.xy);
    const int2 last = int2(quenchFrame.screen.xy) - 1;
    uint seed = rtSeed(uint2(tile), 0u, 0x6a09u);
    const float2 start = float2(rtRandom(seed), rtRandom(seed));
    const uint frame = uint(quenchFrame.options.y);
    [loop] for (uint k = 0u; k < 6u; ++k) {
        const float n = float((frame + k * 397u) & 1023u);
        const int2 offset =
            min(int2(frac(start + n * float2(0.7548777, 0.5698403)) * float(QUENCH_GATHER_TILE)), QUENCH_GATHER_TILE - 1);
        const int2 p = tile * QUENCH_GATHER_TILE + offset;
        if (any(p > last)) continue;
        const float d = depthTex.Load(int3(p, 0));
        if (d <= 0.0 || quenchGatherNear(quenchGatherPoint(float2(p) + 0.5, rtViewDepth(d))) <= 0.0) continue;
        const float4 g = normalTex.Load(int3(p, 0));
        // A leaf's roughness is stored with 2 added (surface_gbuffer_fs).
        return quenchGatherPack(offset, rtViewDepth(d), normalize(g.xyz), g.w > 1.5, 0.0);
    }
    return float4(0.0, 0.0, 0.0, 0.0);
}
#endif

#if defined(QUENCH_ENTRY_gather_project_fs)
Texture2D<float4> placeTex : QUENCH_TEXTURE(0);
SamplerState placeSampler : QUENCH_SAMPLER(0);
Texture2D<float4> raysTex : QUENCH_TEXTURE(1);
SamplerState raysSampler : QUENCH_SAMPLER(1);

// The first two bands of the light: for a surface with the normal n the irradiance / pi is x + dot(yzw, n). Around a
// leaf that is the projection on the first spherical harmonics. A probe on a surface sees only the half over it, where
// the light on its own normal N is exactly the mean of its cosine-weighted rays: the direction is made so that n = N
// gives that mean, a tilted n loses what sinks below it, and nothing comes from below the surface.
float4 gather_project_fs(FullscreenOut vin) : SV_Target0 {
    const int2 texel = int2(vin.position.xy);
    const int2 tiles = quenchGatherTiles();
    const int2 part = texel / tiles;
    const int2 tile = texel - part * tiles;
    const float4 m = placeTex.Load(int3(tile, 0));
    if (m.x < 0.5 || all(part == 0)) return m;
    const QuenchGatherPlace p = quenchGatherUnpack(tile, m);
    const float each = 1.0 / float(QUENCH_GATHER_RAYS * QUENCH_GATHER_RAYS);
    [branch] if (part.x == 2) {
        // The waves throw the sun's light up along its mirrored way, their slopes spread it.
        float2 water = float2(0.0, 0.0);
        [branch] if (part.y == 0 && quenchFrame.sunDir.w > 0.0) {
            const float3 way = quenchWaterLightWay(quenchFrame.sunDir.xyz) * float3(1.0, -1.0, 1.0);
            [loop] for (int n = 0; n < QUENCH_GATHER_RAYS * QUENCH_GATHER_RAYS; ++n) {
                const int2 cell = int2(n % QUENCH_GATHER_RAYS, n / QUENCH_GATHER_RAYS);
                const float w = saturate(5.0 * dot(rtGatherRay(tile, cell, p), way) - 4.0);
                if (w > 0.0) water += float2(raysTex.Load(int3(tile * QUENCH_GATHER_RAYS + cell, 0)).a, 1.0) * w;
            }
        }
        return float4(water * each, 0.0, 0.0);
    }
    const int channel = part.x + part.y * 2 - 1;
    float mean = 0.0;
    float3 toward = float3(0.0, 0.0, 0.0);
    [loop] for (int k = 0; k < QUENCH_GATHER_RAYS * QUENCH_GATHER_RAYS; ++k) {
        const int2 cell = int2(k % QUENCH_GATHER_RAYS, k / QUENCH_GATHER_RAYS);
        const float3 light = raysTex.Load(int3(tile * QUENCH_GATHER_RAYS + cell, 0)).rgb;
        const float l = channel == 0 ? light.r : (channel == 1 ? light.g : light.b);
        const float3 dir = rtGatherRay(tile, cell, p);
        if (p.leaf) {
            mean += l;
            toward += dir * (2.0 * l);
        } else {
            const float up = saturate(dot(dir, p.normal));
            const float share = 1.0 / max(up, 0.15);
            mean += 0.25 * l * share;
            toward += p.normal * l + (dir - p.normal * up) * (l * share);
        }
    }
    mean *= each;
    toward *= each;
    if (!p.leaf) toward -= p.normal * mean;
    return float4(mean, toward);
}
#endif

#if defined(QUENCH_ENTRY_gather_temporal_fs)
cbuffer GatherBlock : QUENCH_UNIFORM(1) {
    GatherUniforms gather;
};
Texture2D<float4> placeTex : QUENCH_TEXTURE(0);
SamplerState placeSampler : QUENCH_SAMPLER(0);
Texture2D<float4> lightTex : QUENCH_TEXTURE(1);
SamplerState lightSampler : QUENCH_SAMPLER(1);
Texture2D<float4> lastTex : QUENCH_TEXTURE(2);
SamplerState lastSampler : QUENCH_SAMPLER(2);
Texture2D<float4> motionTex : QUENCH_TEXTURE(3);
SamplerState motionSampler : QUENCH_SAMPLER(3);

// How much a probe at Q stands where one at P does: in the same plane and turned alike, or among the same leaves.
float gatherLike(QuenchGatherPlace own, float3 P, QuenchGatherPlace other, float3 Q) {
    if (own.leaf != other.leaf) return 0.0;
    const float3 d = Q - P;
    if (own.leaf) return saturate(1.3 - length(d) / (0.05 * own.depth + 0.35));
    const float plane =
        max(abs(dot(d, own.normal)), abs(dot(d, other.normal))) / (0.012 * own.depth + 0.02 + 0.2 * length(d));
    const float turned = saturate(dot(own.normal, other.normal));
    return saturate(1.0 - plane * plane) * turned * turned * turned * turned;
}

float4 gather_temporal_fs(FullscreenOut vin) : SV_Target0 {
    const int2 texel = int2(vin.position.xy);
    const int2 tiles = quenchGatherTiles();
    const int2 part = texel / tiles;
    const int2 tile = texel - part * tiles;
    const float4 m = placeTex.Load(int3(tile, 0));
    if (m.x < 0.5) return float4(0.0, 0.0, 0.0, 0.0);
    const QuenchGatherPlace own = quenchGatherUnpack(tile, m);
    const float3 P = quenchGatherPoint(own.pixel, own.depth);

    // The probe of the last frame that stood where this one stands: the best near the place it had on the screen. Its
    // depth is brought to this frame both for a scene that stands and for one that moves with the camera (a boat).
    int2 from = int2(0, 0);
    float age = 0.0;
    [branch] if (gather.history.x > 0.5) {
        const float2 motion = motionTex.Load(int3(int2(own.pixel), 0)).xy * quenchFrame.screen.xy;
        const float2 was = own.pixel - motion;
        const float stood = mul(quenchFrame.prevViewProj, float4(P, 1.0)).w;
        const int2 centre = int2(floor(was / float(QUENCH_GATHER_TILE)));
        float best = 0.1;
        [loop] for (int k = 0; k < 9; ++k) {
            const int2 t = centre + int2(k % 3, k / 3) - 1;
            if (any(t < 0) || any(t >= tiles)) continue;
            const float4 h = lastTex.Load(int3(t, 0));
            if (h.x < 0.5) continue;
            const QuenchGatherPlace p = quenchGatherUnpack(t, h);
            const float2 now = p.pixel + motion;
            const float2 off = (p.pixel - was) / float(QUENCH_GATHER_TILE);
            const float like = max(gatherLike(own, P, p, quenchGatherPoint(now, p.depth + own.depth - stood)),
                                   gatherLike(own, P, p, quenchGatherPoint(now, p.depth)));
            const float w = like * exp2(-0.7 * dot(off, off));
            if (w > best) {
                best = w;
                from = t;
                age = p.age;
            }
        }
    }
    const float older = min(age + 1.0, gather.history.y);
    if (all(part == 0)) return float4(m.x + 128.0 * older, m.yzw);

    // This frame's light among the neighbours on the same surface, farther out while there is no history.
    const int reach = age < 3.0 ? 2 : 1;
    float4 light = float4(0.0, 0.0, 0.0, 0.0);
    float total = 0.0;
    [loop] for (int y = -reach; y <= reach; ++y) {
        [loop] for (int x = -reach; x <= reach; ++x) {
            const int2 t = tile + int2(x, y);
            if (any(t < 0) || any(t >= tiles)) continue;
            const float4 h = placeTex.Load(int3(t, 0));
            if (h.x < 0.5) continue;
            const QuenchGatherPlace p = quenchGatherUnpack(t, h);
            const float like = x == 0 && y == 0 ? 1.0 : gatherLike(own, P, p, quenchGatherPoint(p.pixel, p.depth));
            if (like <= 0.0) continue;
            const float w = like * exp2(-0.6 * float(x * x + y * y));
            light += lightTex.Load(int3(t + part * tiles, 0)) * w;
            total += w;
        }
    }
    light /= max(total, 1e-4);
    [branch] if (age > 0.0) light = lerp(lastTex.Load(int3(from + part * tiles, 0)), light, 1.0 / older);
    return light;
}
#endif

#if defined(QUENCH_ENTRY_gather_resolve_fs)
cbuffer GatherBlock : QUENCH_UNIFORM(1) {
    GatherUniforms gather;
};
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture2D<float4> normalTex : QUENCH_TEXTURE(1);
SamplerState normalSampler : QUENCH_SAMPLER(1);
Texture2D<float4> lightTex : QUENCH_TEXTURE(2);
SamplerState lightSampler : QUENCH_SAMPLER(2);
Texture2D<float4> irradianceTex : QUENCH_TEXTURE(3);
SamplerState irradianceSampler : QUENCH_SAMPLER(3);
Texture2D<float4> distanceTex : QUENCH_TEXTURE(4);
SamplerState distanceSampler : QUENCH_SAMPLER(4);

// quenchGathered()'s two halves. Where no probe stands on a pixel's surface its light is the probe grid's, or the
// sky's beyond that, and none comes up from the waves.
float4 gather_resolve_fs(FullscreenOut vin) : SV_Target0 {
    const int2 texel = int2(vin.position.xy);
    const int width = int(quenchFrame.screen.x);
    const bool other = texel.x >= width;
    const int2 p = int2(other ? texel.x - width : texel.x, texel.y);
    const float d = depthTex.Load(int3(p, 0));
    if (d <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
    const float4 g = normalTex.Load(int3(p, 0));
    const bool leaf = g.w > 1.5;
    const float3 N = normalize(g.xyz);
    const float2 pixel = float2(p) + 0.5;
    const float3 P = quenchGatherPoint(pixel, rtViewDepth(d));
    if (quenchGatherNear(P) <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
    const float3 V = normalize(quenchFrame.cameraPos.xyz - P);
    const float3 n = other ? (leaf ? -N : reflect(-V, N)) : N;
    const QuenchGatherAround a = quenchGather(lightTex, pixel, P, N, leaf);
    float3 light = quenchGatherToward(a, n);
    [branch] if (a.found < 1.0) {
        float3 rest = quenchAmbient(n), behind = rest;
        // Few pixels, alone among others: two probes drawn anew every frame, and the frames' mean smooths them.
        [branch] if (gather.history.x > 0.5) {
            uint seed = rtSeed(uint2(p), uint(quenchFrame.options.y), 0x7a21u);
            const float3 at = float3(rtRandom(seed), rtRandom(seed), rtRandom(seed));
            quenchProbeDrawn(irradianceTex, distanceTex, irradianceSampler, P, n, V, at, rest, behind);
        }
        light = lerp(rest, light, a.found);
    }
    return float4(light, other ? a.found * a.water.x / (a.water.y + 0.005) : 1.0);
}
#endif
