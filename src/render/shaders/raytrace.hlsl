// Ray-traced shadows and ambient occlusion of quench::render::Renderer (docs/render.md, "Ray-traced shadows").
// DXC compiles the ray queries. glslang compiles rt_sun_mask_fs and rt_denoise_fs.
// rt_water_shadow_fs runs on water_vs with the copied opaque depth at t0 and WaterDrawUniforms in slot 2.
//
// rt_shadow_fs traces from the depth of a prepass: per pixel, rays toward the sun's disc and, with ambient
// occlusion, rays over the hemisphere of the normal reconstructed from the depth. Opaque instances end a ray. For
// the others (RayInstanceData at the instance id) every hit is a candidate: cut-out materials let the ray through
// where their alpha is below the cutoff, translucent ones tint it as their transmittance map does
// (quenchTransmittanceOf), once per instance, and a single-sided instance of a surface that moves its vertices lets
// it through its back (RayInstanceData::maps.w). Output: rgb the sun's transmittance, a the ambient occlusion.
// rt_sun_mask_fs goes before it in the same pass and marks in a depth target the pixels that need rays at all: a ray
// query shader costs its start even where it returns at once.
// rt_shadow_local_fs also traces one ray per pixel toward each local light with ray-traced shadows (LocalLight::cone:
// y the channel + 1, z the light's radius; area lights: toward a point of their shape) into a second target.
//
// Bindings (fragment): uniform 0 FrameUniforms, uniform 1 RayTracingUniforms, uniform 2 LightUniforms
// (rt_shadow_local_fs). rt_shadow_fs: sampler 0 the prepass depth, samplers 1..8 the alpha textures (texture 0 of
// the materials), sampler 9 the hit color array, storage buffers t10..t12 (instances, vertices, indices),
// acceleration structure t13. rt_sun_mask_fs: sampler 0 the depth, 1 the motion vectors, 2 the previous frame's
// depth, 3 the filtered mask of the frame before. rt_denoise_fs: sampler 0 the traced mask, sampler 1 the depth.

#include "quench/Bindings.hlsli"
#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"
#include "quench/Fullscreen.hlsli"
#include "quench/SceneUniforms.h"

#include "RayCommon.hlsli"
#include "RayTracingUniforms.h"

cbuffer RayTracingBlock : QUENCH_UNIFORM(1) {
    RayTracingUniforms rt;
};

#if defined(QUENCH_ENTRY_rt_shadow_fs) || defined(QUENCH_ENTRY_rt_shadow_local_fs) || defined(QUENCH_ENTRY_rt_water_shadow_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture2D<float4> alpha0 : QUENCH_TEXTURE(1);
SamplerState alphaSampler0 : QUENCH_SAMPLER(1);
Texture2D<float4> alpha1 : QUENCH_TEXTURE(2);
SamplerState alphaSampler1 : QUENCH_SAMPLER(2);
Texture2D<float4> alpha2 : QUENCH_TEXTURE(3);
SamplerState alphaSampler2 : QUENCH_SAMPLER(3);
Texture2D<float4> alpha3 : QUENCH_TEXTURE(4);
SamplerState alphaSampler3 : QUENCH_SAMPLER(4);
Texture2D<float4> alpha4 : QUENCH_TEXTURE(5);
SamplerState alphaSampler4 : QUENCH_SAMPLER(5);
Texture2D<float4> alpha5 : QUENCH_TEXTURE(6);
SamplerState alphaSampler5 : QUENCH_SAMPLER(6);
Texture2D<float4> alpha6 : QUENCH_TEXTURE(7);
SamplerState alphaSampler6 : QUENCH_SAMPLER(7);
Texture2D<float4> alpha7 : QUENCH_TEXTURE(8);
SamplerState alphaSampler7 : QUENCH_SAMPLER(8);
Texture2DArray<float4> shadowColors : QUENCH_TEXTURE(9);
SamplerState shadowColorSampler : QUENCH_SAMPLER(9);
StructuredBuffer<RayInstanceData> rtInstances : QUENCH_STORAGE(10);
StructuredBuffer<uint> rtVertices : QUENCH_STORAGE(11);
StructuredBuffer<uint> rtIndices : QUENCH_STORAGE(12);
RaytracingAccelerationStructure rtScene : QUENCH_STORAGE(13);

#include "RigidVertex.hlsli"

float4 alphaTexture(int slot, float2 uv) {
    switch (slot) {
    case 0: return alpha0.SampleLevel(alphaSampler0, uv, 0.0);
    case 1: return alpha1.SampleLevel(alphaSampler1, uv, 0.0);
    case 2: return alpha2.SampleLevel(alphaSampler2, uv, 0.0);
    case 3: return alpha3.SampleLevel(alphaSampler3, uv, 0.0);
    case 4: return alpha4.SampleLevel(alphaSampler4, uv, 0.0);
    case 5: return alpha5.SampleLevel(alphaSampler5, uv, 0.0);
    case 6: return alpha6.SampleLevel(alphaSampler6, uv, 0.0);
    case 7: return alpha7.SampleLevel(alphaSampler7, uv, 0.0);
    default: return float4(1.0, 1.0, 1.0, 1.0);
    }
}

// The standard surface's base color at a candidate hit: material color, texture 0 and the vertex color. Cut-out and
// translucent casters are in the vertex table with their bind-pose vertices (uv and color do not move with a pose).
float4 candidateColor(RayInstanceData d, uint primitive, float2 bary) {
    const uint first = asuint(d.geometry.x) + primitive * 3u;
    const uint base = asuint(d.geometry.y);
    const uint i0 = rtIndices[first];
    const uint i1 = rtIndices[first + 1u];
    const uint i2 = rtIndices[first + 2u];
    const float3 w = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
    const float2 uv = rtRigidRow(base, i0, 1u).zw * w.x + rtRigidRow(base, i1, 1u).zw * w.y + rtRigidRow(base, i2, 1u).zw * w.z;
    const float4 color = rtRigidRow(base, i0, 2u) * w.x + rtRigidRow(base, i1, 2u) * w.y + rtRigidRow(base, i2, 2u) * w.z;
    float4 c = d.color * color;
    const int slot = int(d.surface.z);
    if (slot >= 0) c *= alphaTexture(slot, uv);
    else if (d.layers.x >= 0.0) c *= shadowColors.SampleLevel(shadowColorSampler, float3(uv, d.layers.x), 0.0);
    return c;
}

// The light that passes along a ray: 0 behind opaque geometry and cut-out texels, the product of the transmittance
// of the translucent instances it crosses (each counted once), 1 otherwise.
float3 traceVisibility(float3 origin, float3 direction, float tMax) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = tMax;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(rtScene, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH,
                     QUENCH_RT_MASK_CASTER | QUENCH_RT_MASK_TRANSLUCENT, ray);
    float3 t = float3(1.0, 1.0, 1.0);
    uint seen0 = 0xffffffffu, seen1 = 0xffffffffu, seen2 = 0xffffffffu, seen3 = 0xffffffffu;
    while (q.Proceed()) {
        const uint id = q.CandidateInstanceID();
        const RayInstanceData d = rtInstances[id];
        if (d.maps.w > 0.5 && !q.CandidateTriangleFrontFace()) continue; // the back of a surface that moves
        const int mode = int(d.geometry.w);
        float4 c = float4(1.0, 1.0, 1.0, 1.0);
        if (mode != 0) c = candidateColor(d, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics());
        if (d.emissive.w > 0.0 && c.a < d.emissive.w) continue; // a cut-out hole
        if (mode != 2) {
            q.CommitNonOpaqueTriangleHit();
            q.Abort();
            break;
        }
        if (id == seen0 || id == seen1 || id == seen2 || id == seen3) continue;
        seen3 = seen2;
        seen2 = seen1;
        seen1 = seen0;
        seen0 = id;
        t *= quenchTransmittanceOf(c.rgb, c.a);
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? float3(0.0, 0.0, 0.0) : t;
}

// The distance to the nearest opaque or cut-out caster along a ray (translucent ones are not in the mask); tMax:
// none. The candidates are cut-out casters and the single-sided instances of surfaces that move their vertices, whose
// backs the ray passes: it starts from where such a surface is drawn, which can be inside the mesh the rays meet.
float traceDistance(float3 origin, float3 direction, float tMax, uint mask) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = tMax;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(rtScene, RAY_FLAG_NONE, mask, ray);
    while (q.Proceed()) {
        const RayInstanceData d = rtInstances[q.CandidateInstanceID()];
        if (d.maps.w > 0.5 && !q.CandidateTriangleFrontFace()) continue;
        if (d.emissive.w > 0.0) {
            const float4 c = candidateColor(d, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics());
            if (c.a < d.emissive.w) continue;
        }
        q.CommitNonOpaqueTriangleHit();
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? q.CommittedRayT() : tMax;
}

float3 traceSun(float3 origin, float rotation) {
    const uint sunRays = uint(rt.shadow.x);
    const float3 sun = quenchFrame.sunDir.xyz;
    const float3 T = rtPerpendicular(sun);
    const float3 B = cross(sun, T);
    float3 sum = float3(0.0, 0.0, 0.0);
    for (uint i = 0u; i < sunRays; ++i) {
        // Vogel disc over the sun's cone.
        const float r = sqrt((float(i) + 0.5) / float(sunRays));
        const float a = float(i) * 2.3999632 + rotation;
        const float3 dir = normalize(sun + (T * cos(a) + B * sin(a)) * (r * rt.shadow.y));
        sum += traceVisibility(origin, dir, rt.shadow.z);
    }
    return sum / float(sunRays);
}

float sunRotation(float2 position) {
    return 6.2831853 * ign(position + float(uint(quenchFrame.options.y) & 63u) * 5.588238);
}

#if defined(QUENCH_ENTRY_rt_water_shadow_fs)
#include "WaterUniforms.h"
cbuffer WaterDrawBlock : QUENCH_UNIFORM(2) {
    WaterDrawUniforms wd;
};
#include "WaterSurface.hlsli"

float4 rt_water_shadow_fs(WaterVaryings i) : SV_Target0 {
    // Reject covered fragments before traversal even on devices with late depth testing for discard.
    if (i.position.z < depthTex.Load(int3(int2(i.position.xy), 0)) ||
        waterOutside(i.world.xz) || waterInHull(i.world)) discard;
    // The waves are receivers only. Start at the surface itself to retain contact with a hull.
    const float depth = max(quenchViewDepth(i.world), 0.01);
    if (rt.shadow.x == 0.0 && depth >= 80.0) discard;
    const float3 visibility = rt.shadow.x > 0.0 ? traceSun(i.world, sunRotation(i.position.xy)) : float3(1, 1, 1);
    // Nine neighbouring pixels share a cosine-weighted sky sample set. A low ceiling or hull
    // occludes the sky, distant shores do not. Keep the angular pattern fixed across frames.
    float sky = 1.0;
    [branch] if (depth < 80.0 && any(quenchFrame.skyAmbient.rgb > 0.0)) {
        const float2 disk = (float2(uint2(i.position.xy) % 3u) - 1.0) * 0.61;
        const float3 dir = float3(disk.x, sqrt(1.0 - dot(disk, disk)), disk.y);
        const float t = traceDistance(i.world, dir, 8.0, uint(rt.shadow.w));
        sky = max(smoothstep(0.0, 8.0, t), smoothstep(60.0, 80.0, depth));
    }
    // In the existing RGBA8 mask, keep all eight bits of wave depth. Each sun channel
    // lends its low bit to the sky. Point samples only (waterVisibility).
    const uint bits = uint(round(sky * 7.0));
    const uint3 rgb = uint3(round(saturate(visibility) * 127.0)) * 2u + (uint3(bits, bits >> 1u, bits >> 2u) & 1u);
    return float4(float3(rgb) / 255.0, clamp((log2(depth) + 7.0) / 24.0, 1.0 / 255.0, 1.0));
}
#endif

float4 traceSunAndOcclusion(float2 position, float3 P, float3 N, float3 origin) {
    const float rotation = sunRotation(position);
    float4 result = float4(1.0, 1.0, 1.0, 1.0);
    if (rt.shadow.x > 0.0 && quenchFrame.sunDir.w > 0.0) {
        const float3 bias = N * rtSurfaceBias(P, quenchViewDepth(P));
        if (dot(N, quenchFrame.sunDir.xyz) > -0.05)
            result.rgb = traceSun(P + bias, rotation);
        else if (quenchViewDepth(P) < rt.local.w)
            result.rgb = traceSun(P - bias, rotation); // the light on the far side of a leaf
        else
            result.rgb = float3(0.0, 0.0, 0.0); // facing away: unlit anyway
    }

    const uint aoRays = uint(rt.occlusion.x);
    if (aoRays > 0u) {
        const float3 T = rtPerpendicular(N);
        const float3 B = cross(N, T);
        const float jitter = ign(position.yx + float(uint(quenchFrame.options.y) & 63u) * 3.17);
        float occluded = 0.0;
        for (uint i = 0u; i < aoRays; ++i) {
            // Cosine-weighted hemisphere: a Vogel disc projected up.
            const float u = (float(i) + jitter) / float(aoRays);
            const float r = sqrt(u);
            const float a = float(i) * 2.3999632 + rotation;
            const float3 dir = normalize(T * (r * cos(a)) + B * (r * sin(a)) + N * sqrt(max(1.0 - u, 0.0)));
            occluded += 1.0 - traceDistance(origin, dir, rt.occlusion.y, QUENCH_RT_MASK_CASTER) / rt.occlusion.y;
        }
        result.a = 1.0 - rt.occlusion.z * occluded / float(aoRays);
    }
    return result;
}
#endif

#if defined(QUENCH_ENTRY_rt_sun_mask_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture2D<float4> motionTex : QUENCH_TEXTURE(1);
SamplerState motionSampler : QUENCH_SAMPLER(1);
Texture2D<float> previousDepthTex : QUENCH_TEXTURE(2);
SamplerState previousDepthSampler : QUENCH_SAMPLER(2);
Texture2D<float4> historyTex : QUENCH_TEXTURE(3); // the sun's visibility accumulated up to the previous frame
SamplerState historySampler : QUENCH_SAMPLER(3);

struct SunMask {
    float4 light : SV_Target0;
    float depth : SV_Depth;
};

// Which pixels rt_shadow_fs traces (a 1 in the depth), before it in the same pass; the others get their value here.
// The sky and what faces away from the sun need no ray (but a leaf near the eye does: rt.local.w). With rt.local.z the
// light is soft and has a history: where that was the same all around a pixel, in full sun or deep in a shadow, one
// block of 2 x 2 in four is enough to notice a change, and the rest have no sample in this frame (alpha 0:
// rt_temporal_fs takes their history).
SunMask rt_sun_mask_fs(FullscreenOut vin) {
    SunMask o;
    o.light = float4(1.0, 1.0, 1.0, 1.0);
    o.depth = 0.0;
    const int2 p = int2(vin.position.xy);
    const float d = depthTex.Load(int3(p, 0));
    if (d <= 0.0) return o;
    [branch] if (rt.occlusion.x > 0.5) { // rays over every pixel's hemisphere
        o.depth = 1.0;
        return o;
    }
    if (quenchFrame.sunDir.w <= 0.0) return o;
    const float3 P = rtWorldAt(vin.position.xy, d);
    if (dot(rtDepthNormal(depthTex, p, P), quenchFrame.sunDir.xyz) <= -0.05 && quenchViewDepth(P) >= rt.local.w) {
        o.light = float4(0.0, 0.0, 0.0, 1.0);
        return o;
    }
    o.depth = 1.0;
    const uint2 block = uint2(p) >> 1u;
    if (rt.local.z <= 0.0 || ((uint(quenchFrame.options.y) + block.x + 2u * block.y) & 3u) == 0u) return o;
    float2 at;
    if (!rtPreviousUv(motionTex, previousDepthTex, previousDepthSampler, vin.position.xy, d, rt.local.z, at)) return o;
    // Near taps find what is narrow, far ones an edge on its way here.
    const float2 texel = quenchFrame.screen.zw;
    const float4 middle = historyTex.SampleLevel(historySampler, at, 0.0);
    if (middle.a <= 0.0) return o;
    float3 low = middle.rgb, high = middle.rgb;
    [unroll] for (int k = 0; k < 4; ++k) {
        const float2 corner = float2(k & 1 ? 1.0 : -1.0, k & 2 ? 1.0 : -1.0);
        const float2 side = k < 2 ? float2(corner.x, 0.0) : float2(0.0, corner.x);
        const float3 a = historyTex.SampleLevel(historySampler, at + corner * 2.0 * texel, 0.0).rgb;
        const float3 b = historyTex.SampleLevel(historySampler, at + corner * 5.0 * texel, 0.0).rgb;
        const float3 c = historyTex.SampleLevel(historySampler, at + side * 7.0 * texel, 0.0).rgb;
        low = min(low, min(a, min(b, c)));
        high = max(high, max(a, max(b, c)));
    }
    const float3 range = high - low;
    if (max(range.r, max(range.g, range.b)) < 0.02) {
        o.light = float4(0.0, 0.0, 0.0, 0.0);
        o.depth = 0.0;
    }
    return o;
}
#endif

#if defined(QUENCH_ENTRY_rt_shadow_fs)
float4 rt_shadow_fs(FullscreenOut vin) : SV_Target0 { // where rt_sun_mask_fs says so
    const int2 p = int2(vin.position.xy);
    const float d = depthTex.Load(int3(p, 0));
    const float3 P = rtWorldAt(vin.position.xy, d);
    const float3 N = rtDepthNormal(depthTex, p, P);
    const float3 origin = P + N * (rt.shadow.w * max(quenchViewDepth(P), 1.0));
    return traceSunAndOcclusion(vin.position.xy, P, N, origin);
}
#endif

#if defined(QUENCH_ENTRY_rt_shadow_local_fs)
cbuffer RayLightBlock : QUENCH_UNIFORM(2) {
    LightUniforms rtLights;
};

struct ShadowOut {
    float4 mask : SV_Target0;
    float4 local : SV_Target1; // one channel per local light with ray-traced shadows
};

ShadowOut rt_shadow_local_fs(FullscreenOut vin) {
    ShadowOut o;
    o.mask = float4(1.0, 1.0, 1.0, 1.0);
    o.local = float4(1.0, 1.0, 1.0, 1.0);
    const int2 p = int2(vin.position.xy);
    const float d = depthTex.Load(int3(p, 0));
    if (d <= 0.0) return o;
    const float3 P = rtWorldAt(vin.position.xy, d);
    const float3 N = rtDepthNormal(depthTex, p, P);
    const float3 origin = P + N * (rt.shadow.w * max(quenchViewDepth(P), 1.0));
    o.mask = traceSunAndOcclusion(vin.position.xy, P, N, origin);
    uint seed = rtSeed(uint2(p), uint(quenchFrame.options.y), 0x3c6eu);
    const int lights = int(rtLights.count.x);
    for (int k = 0; k < lights; ++k) {
        const LocalLight light = rtLights.lights[k];
        if (light.cone.y <= 0.0) continue;
        const int c = int(light.cone.y) - 1;
        float visible = 0.0;
        if (int(light.color.w) >= QUENCH_LIGHT_RECT) {
            // An area light: a point of its shape, uniformly over its area (a second one when the first lies below
            // the surface or on the shape's dark side; points the light does not shine from count as lit).
            visible = 1.0;
            for (int attempt = 0; attempt < 2; ++attempt) {
                float3 normal;
                const float3 target = rtAreaPoint(light, P, seed, normal);
                const float3 toLight = target - origin;
                const float distance = length(toLight);
                if (distance <= 1e-4 || dot(N, target - P) <= 0.0 || dot(normal, P - target) <= 0.0) continue;
                visible = luminance(traceVisibility(origin, toLight / distance, distance * 0.999));
                break;
            }
        } else {
            // A point on the light's sphere, uniformly over its area.
            const float z = rtRandom(seed) * 2.0 - 1.0;
            const float a = 6.2831853 * rtRandom(seed);
            const float r = sqrt(max(1.0 - z * z, 0.0));
            const float3 target = light.positionRange.xyz + float3(r * cos(a), z, r * sin(a)) * light.cone.z;
            const float3 toLight = target - origin;
            const float distance = length(toLight);
            if (distance > 1e-4 && dot(N, light.positionRange.xyz - P) > 0.0)
                visible = luminance(traceVisibility(origin, toLight / distance, max(distance - light.cone.z, 0.0)));
        }
        o.local = c == 0 ? float4(visible, o.local.yzw) : o.local;
        o.local = c == 1 ? float4(o.local.x, visible, o.local.zw) : o.local;
        o.local = c == 2 ? float4(o.local.xy, visible, o.local.w) : o.local;
        o.local = c == 3 ? float4(o.local.xyz, visible) : o.local;
    }
    // The lamps' images (LightDesc::highlightRange) share a channel: what hides the lamp nearest the pixel's mirror
    // direction, the one a smooth surface shows there (of LightUniforms::lamps, the shapes reflection rays pass). No
    // ray where no lamp is within 32 degrees of that direction; the ray goes to the lamp's centre (a hard shadow) and
    // ends at the lamp's shape.
    [branch] if (rtLights.lampLow.w > 0.0) {
        const float3 V = normalize(quenchFrame.cameraPos.xyz - P);
        const float3 R = reflect(-V, N);
        const int lamps = int(rtLights.images.w);
        float nearest = 0.85;
        int lamp = -1;
        for (int k = 0; k < lamps; ++k) {
            const float3 d = rtLights.lamps[k].xyz - P;
            const float toward = dot(d, R) * rsqrt(max(dot(d, d), 1e-6));
            if (toward > nearest) {
                nearest = toward;
                lamp = k;
            }
        }
        [branch] if (lamp >= 0) {
            const float3 toLamp = rtLights.lamps[lamp].xyz - origin;
            const float distance = length(toLamp);
            const float visible = luminance(
                traceVisibility(origin, toLamp / max(distance, 1e-4), max(distance - rtLights.lamps[lamp].w, 0.0)));
            const int c = int(rtLights.lampLow.w) - 1;
            o.local = c == 0 ? float4(visible, o.local.yzw) : o.local;
            o.local = c == 1 ? float4(o.local.x, visible, o.local.zw) : o.local;
            o.local = c == 2 ? float4(o.local.xy, visible, o.local.w) : o.local;
            o.local = c == 3 ? float4(o.local.xyz, visible) : o.local;
        }
    }
    return o;
}
#endif

#if defined(QUENCH_ENTRY_rt_denoise_fs)
Texture2D<float4> maskTex : QUENCH_TEXTURE(0);
SamplerState maskSampler : QUENCH_SAMPLER(0);
Texture2D<float> depthTex : QUENCH_TEXTURE(1);
SamplerState depthSampler : QUENCH_SAMPLER(1);

// Depth-aware box blurs of the traced mask, one radius for rgb and one for alpha: neighbours at a different depth
// (other surfaces) do not bleed in.
float4 rt_denoise_fs(FullscreenOut vin) : SV_Target0 {
    const int2 p = int2(vin.position.xy);
    const float d = depthTex.Load(int3(p, 0));
    const float4 center = maskTex.Load(int3(p, 0));
    const int shadowRadius = int(rt.denoise.x), occlusionRadius = int(rt.denoise.z);
    const int radius = max(shadowRadius, occlusionRadius);
    if (d <= 0.0 || radius <= 0) return center;
    // Reversed infinite projection: view depth = near / depth.
    const float z = quenchFrame.cameraFwd.w / d;
    const float tolerance = rt.denoise.y * z;
    const int2 last = int2(quenchFrame.screen.xy) - 1;
    float4 sum = center;
    float2 weight = float2(1.0, 1.0); // rgb, a
    for (int y = -radius; y <= radius; ++y)
        for (int x = -radius; x <= radius; ++x) {
            if (x == 0 && y == 0) continue;
            const int2 q = clamp(p + int2(x, y), int2(0, 0), last);
            const float dq = depthTex.Load(int3(q, 0));
            if (dq <= 0.0) continue;
            const float w = saturate(1.0 - abs(quenchFrame.cameraFwd.w / dq - z) / tolerance);
            const int reach = max(abs(x), abs(y));
            const float2 wr = float2(reach <= shadowRadius ? w : 0.0, reach <= occlusionRadius ? w : 0.0);
            const float4 m = maskTex.Load(int3(q, 0));
            sum += float4(m.rgb * wr.x, m.a * wr.y);
            weight += wr;
        }
    return float4(sum.rgb / weight.x, sum.a / weight.y);
}
#endif
