// The screen's probes of quench::render::Renderer (IndirectLight::Gather; docs/render.md, "Screen probes"), around the
// pass that traces their rays (rt_gather_fs in raylight.hlsl): where they stand this frame (gather_place_fs), the light
// of their rays as a mean and a direction (gather_project_fs), and that light smoothed among the probes on the same
// surface and over the frames (gather_temporal_fs), smoothed again for newly seen surfaces (gather_spatial_fs),
// and what each pixel's surface takes from the probes around it
// (gather_resolve_fs), which is what the surfaces read (quench/Gather.hlsli).

#include "quench/Bindings.hlsli"
#include "quench/Fullscreen.hlsli"
#include "quench/Gather.hlsli"
#include "quench/WaterLight.hlsli"

#include "RayTracingUniforms.h"
#include "GatherRays.hlsli"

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
        return quenchGatherPack(offset, rtViewDepth(d), normalize(g.xyz), g.w > 1.5);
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

// The mean that tells a change of the light from its noise holds this many frames.
static const float kGatherFew = 6.0;

// How much a probe at Q stands where one at P does: in the same plane and turned alike, or among the same leaves.
float gatherLike(QuenchGatherPlace own, float3 P, QuenchGatherPlace other, float3 Q) {
    if (own.leaf != other.leaf) return 0.0;
    const float3 d = Q - P;
    if (own.leaf) return saturate(1.3 - length(d) / (0.05 * own.depth + 0.35));
    const float plane =
        max(abs(dot(d, own.normal)), abs(dot(d, other.normal))) / (quenchGatherThickness(own.depth) + 0.2 * length(d));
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
    if (all(part == 0)) return m;
    const QuenchGatherPlace own = quenchGatherUnpack(tile, m);
    const float3 P = quenchGatherPoint(own.pixel, own.depth);

    // What the last frame's probes around this one's place kept, each by how well it stood where this one stands, how
    // near and how many frames it holds. Its depth is brought to this frame both for a scene that stands and for one
    // that moves with the camera (a boat). The nearest probe alone would let the light jump: a probe stands on another
    // pixel every frame, and the nearest one is another one each time.
    const int2 course = int2(2, 1) * tiles;
    float4 before = float4(0.0, 0.0, 0.0, 0.0), went = before;
    float held = 0.0;
    [branch] if (gather.history.x > 0.5) {
        const float2 motion = motionTex.Load(int3(int2(own.pixel), 0)).xy * quenchFrame.screen.xy;
        const float2 was = own.pixel - motion;
        const float stood = mul(quenchFrame.prevViewProj, float4(P, 1.0)).w;
        const int2 centre = int2(floor(was / float(QUENCH_GATHER_TILE)));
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
            const float w = like * exp2(-4.0 * dot(off, off));
            if (w <= 0.0) continue;
            const float4 c = lastTex.Load(int3(t + course, 0));
            before += lastTex.Load(int3(t + part * tiles, 0)) * (w * c.z);
            went += float4(c.x, c.y, 1.0, c.w) * (w * c.z);
            held += w;
        }
    }
    float age = 0.0;
    if (held > 0.05 && went.z > 0.0) {
        before /= went.z;
        age = went.z / held;
        went /= went.z;
    }
    // Light that changed for good: the mean of the last few frames has left the long one by more than its rays' noise
    // explains. The long one is cut short then.
    const float noise = sqrt(max(went.w - went.y * went.y, 0.0) * (1.0 / (2.0 * kGatherFew - 1.0))) + 0.01 * went.y;
    const float change = saturate(0.5 * abs(went.x - went.y) / max(noise, 1e-5) - 1.5);
    const float older = min(age + 1.0, lerp(gather.history.y, min(kGatherFew, gather.history.y), change));

    // This frame's light among the neighbours on the same surface, farther out while there is no history.
    const int reach = age < 3.0 ? 2 : 1;
    const bool coursePart = all(part == int2(2, 1));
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
            [branch] if (coursePart)
                light.x += w * luminance(float3(lightTex.Load(int3(t + int2(1, 0) * tiles, 0)).x,
                                                lightTex.Load(int3(t + int2(0, 1) * tiles, 0)).x,
                                                lightTex.Load(int3(t + tiles, 0)).x));
            else
                light += lightTex.Load(int3(t + part * tiles, 0)) * w;
            total += w;
        }
    }
    light /= max(total, 1e-4);
    if (coursePart) {
        // The mean over the last few frames and over all that are kept, how many those are, and the mean of the square.
        const float l = light.x;
        return float4(lerp(went.x, l, 1.0 / min(older, kGatherFew)), lerp(went.y, l, 1.0 / older), older,
                      lerp(went.w, l * l, 1.0 / older));
    }
    return lerp(before, light, 1.0 / older);
}
#endif

#if defined(QUENCH_ENTRY_gather_spatial_fs)
Texture2D<float4> lightTex : QUENCH_TEXTURE(0);
SamplerState lightSampler : QUENCH_SAMPLER(0);

// A turn exposes whole patches with only nine rays per probe. Borrow the means and directions of nearby
// probes for display while their own rays accumulate. Never write the wider footprint back to probe history.
float4 gather_spatial_fs(FullscreenOut vin) : SV_Target0 {
    const int2 texel = int2(vin.position.xy);
    const int2 tiles = quenchGatherTiles();
    const int2 part = texel / tiles;
    const int2 tile = texel - part * tiles;
    const float4 local = lightTex.Load(int3(texel, 0));
    // Keep placement, water visibility and the statistics intact.
    if (all(part == 0) || part.x == 2) return local;
    const int2 course = int2(2, 1) * tiles;
    const float4 history = lightTex.Load(int3(tile + course, 0));
    const float age = history.z;
    [branch] if (age < 1.0 || age >= 13.0) return local;
    const QuenchGatherPlace own = quenchGatherUnpack(tile, lightTex.Load(int3(tile, 0)));
    if (own.leaf) return local;
    const float3 P = quenchGatherPoint(own.pixel, own.depth);
    const float thickness = quenchGatherThickness(own.depth);
    float4 sum = local;
    float total = 1.0;
    // Overlap the neighbourhoods of gather_temporal_fs as they shrink from five to three tiles.
    const int stride = age < 4.0 ? 3 : 2;
    [loop] for (int k = 0; k < 25; ++k) {
        const int2 offset = int2(k % 5, k / 5) - 2;
        const int2 t = tile + stride * offset;
        if (k == 12 || any(t < 0) || any(t >= tiles)) continue;
        const QuenchGatherPlace p = quenchGatherUnpack(t, lightTex.Load(int3(t, 0)));
        if (!p.placed || p.leaf) continue;
        const float3 d = quenchGatherPoint(p.pixel, p.depth) - P;
        // Test both tangent planes. Unlike the near filter, keep the tolerance bounded across the whole patch.
        const float plane = max(abs(dot(d, own.normal)), abs(dot(d, p.normal))) / thickness;
        const float like = saturate(1.0 - plane * plane) * saturate(10.0 * dot(own.normal, p.normal) - 9.0);
        if (like <= 0.0) continue;
        // Two coplanar patches can face very different light on opposite sides of a partition.
        // Use the same luminance for all three channels so the filter preserves their balance.
        const float other = lightTex.Load(int3(t + course, 0)).y;
        const float contrast = abs(other - history.y) / max(max(other, history.y), 1e-5);
        const float w = like * (1.0 - smoothstep(0.5, 0.8, contrast)) * exp2(-0.18 * dot(float2(offset), float2(offset)));
        sum += lightTex.Load(int3(t + part * tiles, 0)) * w;
        total += w;
    }
    return lerp(sum / total, local, smoothstep(1.0, 13.0, age));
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
Texture2D<float4> lastTex : QUENCH_TEXTURE(5); // what this pass made of the last frame
SamplerState lastSampler : QUENCH_SAMPLER(5);
Texture2D<float4> motionTex : QUENCH_TEXTURE(6);
SamplerState motionSampler : QUENCH_SAMPLER(6);
Texture2D<float> lastDepthTex : QUENCH_TEXTURE(7);
SamplerState lastDepthSampler : QUENCH_SAMPLER(7);

// The light that the last frames had for the surface at P, seen at a pixel: the pixels around its place in the last
// frame that showed it. frames: how many are in it (0: none showed it).
float4 gatherKept(int2 p, float3 P, float depth, int side, out float frames) {
    const float2 at = float2(p) - motionTex.Load(int3(p, 0)).xy * quenchFrame.screen.xy;
    const int2 base = int2(floor(at));
    const float2 f = at - float2(base);
    const int2 size = int2(quenchFrame.screen.xy);
    // As far away as it stood then, or as far as it is now (the cabin of a boat around the camera).
    const float stood = mul(quenchFrame.prevViewProj, float4(P, 1.0)).w;
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float total = 0.0;
    frames = 0.0;
    [unroll] for (int k = 0; k < 4; ++k) {
        const int2 o = int2(k & 1, k >> 1);
        const int2 q = base + o;
        if (any(q < 0) || any(q >= size)) continue;
        const float z = rtViewDepth(lastDepthTex.Load(int3(q, 0)));
        if (min(abs(z - stood), abs(z - depth)) > min(0.04 * depth, 2.0 * quenchGatherThickness(depth))) continue;
        // A little for the ones beside it: at an edge the camera's jitter shows another surface at the place itself.
        const float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y) + 0.01;
        const float4 front = lastTex.Load(int3(q, 0));
        if (front.a < 1.0) continue;
        sum += (side == 0 ? front : lastTex.Load(int3(q.x + side, q.y, 0))) * w;
        frames += (front.a - 1.0) * 64.0 * w;
        total += w;
    }
    if (total <= 0.0) return sum;
    frames /= total;
    return sum / total;
}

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
    float2 water = float2(a.found * a.water.x, a.water.y);
    [branch] if (a.found < 1.0) {
        QuenchGatherAround close = a;
        if (!leaf) close = quenchGatherClose(lightTex, pixel, P, N);
        float3 rest = quenchGatherToward(close, n);
        [branch] if (leaf || close.found < 1.0) {
            float3 grid = quenchAmbient(n), behind = grid;
            // Few pixels, alone among others: two probes drawn anew every frame, and the frames' mean smooths them.
            [branch] if (gather.history.x > 0.5) {
                uint seed = rtSeed(uint2(p), uint(quenchFrame.options.y), 0x7a21u);
                const float3 at = float3(rtRandom(seed), rtRandom(seed), rtRandom(seed));
                quenchProbeDrawn(irradianceTex, distanceTex, irradianceSampler, P, n, V, at, grid, behind);
            }
            rest = leaf ? grid : lerp(grid, rest, close.found);
        }
        light = lerp(rest, light, a.found);
        if (!leaf) water = lerp(float2(close.found * close.water.x, close.water.y), water, a.found);
    }
    float4 result = float4(light, other ? water.x / (water.y + 0.005) : 1.0);
    // The probes stand on other pixels every frame. On a bent surface or at an edge that changes which of them a pixel
    // finds: its light is the mean of the last frames.
    float older = 1.0;
    [branch] if (gather.history.y > 1.0) {
        float frames;
        const float4 kept = gatherKept(p, P, rtViewDepth(d), other ? width : 0, frames);
        if (frames > 0.0) {
            // Light that changed for good comes through sooner.
            const float a0 = luminance(kept.rgb), b0 = luminance(result.rgb);
            const float change = saturate(4.0 * abs(a0 - b0) / max(max(a0, b0), 1e-4) - 2.0);
            older = min(floor(frames + 1.5), lerp(gather.history.y, 2.0, change));
            result = lerp(kept, result, 1.0 / older);
        }
    }
    if (!other) result.a = 1.0 + older / 64.0;
    return result;
}
#endif
