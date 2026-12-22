// Screen-space effects of quench::render::Renderer, the fallbacks of the traced ones (docs/render.md, "Screen-space
// effects"): ss_gtao_fs and ss_gtao_blur_fs, ambient occlusion from the depth of the opaque surfaces;
// ss_reflect_fs and ss_reflect_resolve_fs, reflections of what is on the screen.
//
// ss_gtao_fs is ground-truth ambient occlusion (Jimenez et al. 2016, "Practical Real-Time Strategies for Accurate
// Indirect Occlusion", Algorithm 1) adapted from XeGTAO's XeGTAO_MainPass (https://github.com/GameTechDev/XeGTAO,
// commit a5b1686, XeGTAO.hlsli):
//
//   Copyright (C) 2016-2021, Intel Corporation
//   SPDX-License-Identifier: MIT
//
// (the licence text is in THIRD_PARTY_LICENSES). Changes from it: at half resolution (the top-left pixel of every
// 2 x 2 block, as Ashfall's screen-space effects do), positions from the reversed depth along the camera rays of
// ScreenSpaceUniforms, normals from the depth, no depth MIP chain (full-resolution loads, the screen radius capped
// instead), a 4 x 4 noise tile over the R2 sequence in place of the Hilbert curve, no bent normals, the term in 16 bits
// without XeGTAO's packing. XeGTAO's default constants: radius multiplier 1.457 (applied by the renderer),
// falloff range 0.615, sample distribution power 2, final power 2.2; its fast acos (Lagarde's).
//
// ss_gtao_temporal_fs: at half resolution, the term accumulated over frames (the noise changes every frame; one
// frame's term is blotchy, and TAA alone leaves the blotches crawling). The texel's surface is looked up in the
// history where its motion vector says or, in a frame without them so far, where the camera's motion puts it (the
// scene is taken as still), its four texels
// weighted bilinearly and by how well their depth matches; the history takes in the mean of the 3 x 3 new terms
// around the texel that lie on its surface and is kept within their range, so occlusion that is gone (something
// moved away) does not linger. A texel without a history keeps its own term. r: the term, g: the depth,
// b: the history's length in frames.
//
// ss_gtao_blur_fs: at full resolution, the 4 x 4 term texels around the pixel (one period of the noise tile), each
// weighted by how well its depth (kept next to the term) continues the pixel's depth gradient (other surfaces do not
// bleed in): all 16 alike where the term is new (a first frame, a surface that has just come into view: its noise
// needs the whole tile), and the nearer ones more, as a tent 2 texels to either side, as the history grows (a term
// without noise shows the equal weights' steps of 2 x 2 pixels on every gradient). With the
// strength, into alpha of the mask the surfaces read (sampler 6, FrameUniforms::options.w bit 1); rgb 1, or kept by
// the pipeline's write mask where the traced sun's visibility is there.
//
// ss_reflect_fs and ss_reflect_resolve_fs, reflections from the previous frame's image: the march, its refinement
// and the hit's confidence are moved from Ashfall's ssr_fs (github.com/m-brtn/strategy, commit 2d5db57,
// shaders/scene.hlsl; the same author), generalized: per 2 x 2 pixels a ray along the GGX lobe of the G-buffer's
// normal and roughness (Ashfall: the mirror direction only), camera-relative, its steps and the surfaces' thickness
// relative to the view depth (Ashfall: meters for its top-down camera), the hit's color from the previous frame's
// image at the hit's position in that frame (Ashfall composites after its scene pass and reads the same frame's).
// The resolve: the 4 x 4 term texels around the pixel, weighted by the depth gradient as the GTAO blur and by a
// distance falloff that widens with roughness, their colors also by 1 / (1 + brightness) (Karis's average, against
// single bright rays); rgb the reflected radiance, a its confidence, which the surfaces
// multiply into their traced reflections' weight (sampler 7, FrameUniforms::options.w bit 6).
//
// Bindings (fragment): uniform 0 FrameUniforms, uniform 1 ScreenSpaceUniforms. ss_gtao_fs: sampler 0 the prepass
// depth. ss_gtao_temporal_fs: sampler 0 this frame's term, sampler 1 the history, sampler 2 the motion vectors
// (ScreenSpaceUniforms::rayOrigin.w). ss_gtao_blur_fs: sampler 0 the accumulated term (r; g: its depth; half
// resolution), sampler 1 the depth. ss_reflect_fs: sampler 0 the prepass depth, sampler 1 the G-buffer's normal and
// roughness, sampler 2 the previous frame's image (linear). ss_reflect_resolve_fs: sampler 0 the term (half
// resolution), sampler 1 the depth, sampler 2 the G-buffer's normal and roughness.

#include "quench/Bindings.hlsli"
#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"
#include "quench/Fullscreen.hlsli"
#include "quench/SceneUniforms.h"

#include "ScreenSpaceUniforms.h"

cbuffer ScreenSpaceBlock : QUENCH_UNIFORM(1) {
    ScreenSpaceUniforms ss;
};

// The position at render pixel coordinates `pixel` and reversed depth d, relative to the camera.
float3 ssViewAt(float2 pixel, float d) {
    return (ss.rayOrigin.xyz + pixel.x * ss.rayX.xyz + pixel.y * ss.rayY.xyz) / d;
}

// Fade receivers and reflected hits before their geometry leaves the local prepass.
// Squared distance keeps the same sphere on wide displays as at the centre.
float ssDetail(float3 P) {
    return 1.0 - smoothstep(0.5625, 1.0, dot(P, P) * ss.reflectionParams.w);
}

#if defined(QUENCH_ENTRY_ss_gtao_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);

static const float kPi = 3.14159265;
static const float kHalfPi = 1.57079633;

// The position at pixel q (clamped to the target), the sky as far away.
float3 ssPositionAt(int2 q) {
    q = clamp(q, int2(0, 0), int2(quenchFrame.screen.xy) - 1);
    return ssViewAt(float2(q) + 0.5, max(depthTex.Load(int3(q, 0)), 1e-7));
}

// XeGTAO_FastACos: input [-1, 1], output [0, pi].
float ssAcos(float x) {
    const float a = min(abs(x), 1.0);
    const float r = (-0.156583 * a + kHalfPi) * sqrt(1.0 - a);
    return x >= 0.0 ? r : kPi - r;
}

float4 ss_gtao_fs(FullscreenOut vin) : SV_Target0 {
    const int2 h = int2(vin.position.xy);
    const int2 p = min(h * 2, int2(quenchFrame.screen.xy) - 1);
    const float d = depthTex.Load(int3(p, 0));
    if (d <= 0.0) return float4(1.0, 0.0, 0.0, 1.0);
    const float3 surface = ssViewAt(float2(p) + 0.5, d);
    const float fade = ssDetail(surface);
    if (fade <= 0.0) return float4(1.0, d, 0.0, 1.0);
    // The normal from the depth: the smaller difference on each axis keeps edges from bending it.
    const float3 R = ssPositionAt(p + int2(1, 0)) - surface, L = surface - ssPositionAt(p - int2(1, 0));
    const float3 D = ssPositionAt(p + int2(0, 1)) - surface, U = surface - ssPositionAt(p - int2(0, 1));
    const float3 dx = dot(R, R) < dot(L, L) && dot(R, R) > 0.0 ? R : L;
    const float3 dy = dot(D, D) < dot(U, U) && dot(D, D) > 0.0 ? D : U;
    float3 N = cross(dy, dx);
    N *= rsqrt(max(dot(N, N), 1e-30));
    if (dot(N, surface) > 0.0) N = -N;
    // XeGTAO moves the center a little toward the camera (its 0.99999 for 32-bit depth): samples on its own plane
    // stay under the horizon.
    const float3 P = surface * 0.99999;
    const float3 V = normalize(-P);
    const float sliceCount = ss.occlusion.x, stepsPerSlice = ss.occlusion.y;
    const float effectRadius = ss.occlusion.z;
    const float falloffRange = 0.615 * effectRadius;
    const float falloffFrom = effectRadius * (1.0 - 0.615);
    const float falloffMul = -1.0 / falloffRange;
    const float falloffAdd = falloffFrom / falloffRange + 1.0;
    // A pixel's size in the world at the center's depth.
    const float pixelSize = length(ss.rayX.xyz) / d;
    const float screenRadius = min(effectRadius / max(pixelSize, 1e-6), ss.occlusionParams.y);
    // Fade out for small screen radii.
    float visibility = saturate((10.0 - screenRadius) / 100.0) * 0.5;
    // The closest step leaves the center pixel.
    const float minS = 1.3 / screenRadius;
    const uint tile = uint(h.x & 3) | (uint(h.y & 3) << 2u);
    const float2 noise = frac(0.5 + float(tile + 16u * uint(ss.occlusionParams.x)) * float2(0.7548776662, 0.5698402910));

    for (float slice = 0.0; slice < sliceCount; slice += 1.0) {
        const float phi = (slice + noise.x) / sliceCount * kPi;
        const float2 omega = float2(cos(phi), sin(phi)); // pixels, y down
        // The slice's direction in the world: toward the pixel one step along omega at the center's depth.
        const float3 directionVec = normalize(omega.x * ss.rayX.xyz + omega.y * ss.rayY.xyz);
        const float3 orthoDirectionVec = directionVec - dot(directionVec, V) * V;
        const float3 axisVec = normalize(cross(orthoDirectionVec, V));
        const float3 projectedNormalVec = N - axisVec * dot(N, axisVec);
        const float signNorm = dot(orthoDirectionVec, projectedNormalVec) < 0.0 ? -1.0 : 1.0;
        float projectedNormalVecLength = length(projectedNormalVec);
        const float cosNorm = saturate(dot(projectedNormalVec, V) / max(projectedNormalVecLength, 1e-6));
        const float n = signNorm * ssAcos(cosNorm);
        const float sinN = sin(n);
        // cos(n + pi / 2) and cos(n - pi / 2)
        const float lowHorizonCos0 = -sinN;
        const float lowHorizonCos1 = sinN;
        float horizonCos0 = lowHorizonCos0;
        float horizonCos1 = lowHorizonCos1;
        for (float step = 0.0; step < stepsPerSlice; step += 1.0) {
            // R1 sequence.
            const float stepNoise = frac(noise.y + (slice + step * stepsPerSlice) * 0.6180339887);
            float s = (step + stepNoise) / stepsPerSlice;
            s = s * s + minS;
            const int2 offset = int2(round(s * screenRadius * omega));
            const float3 delta0 = ssPositionAt(p + offset) - P;
            const float3 delta1 = ssPositionAt(p - offset) - P;
            const float dist0 = length(delta0), dist1 = length(delta1);
            // Samples beyond the radius fade out of the horizon.
            const float weight0 = saturate(dist0 * falloffMul + falloffAdd);
            const float weight1 = saturate(dist1 * falloffMul + falloffAdd);
            const float shc0 = lerp(lowHorizonCos0, dot(delta0, V) / max(dist0, 1e-6), weight0);
            const float shc1 = lerp(lowHorizonCos1, dot(delta1, V) / max(dist1, 1e-6), weight1);
            horizonCos0 = max(horizonCos0, shc0);
            horizonCos1 = max(horizonCos1, shc1);
        }
        // XeGTAO's fudge for the slight overdarkening on high slopes.
        projectedNormalVecLength = lerp(projectedNormalVecLength, 1.0, 0.05);
        const float h0 = -ssAcos(horizonCos1);
        const float h1 = ssAcos(horizonCos0);
        const float iarc0 = (cosNorm + 2.0 * h0 * sinN - cos(2.0 * h0 - n)) / 4.0;
        const float iarc1 = (cosNorm + 2.0 * h1 * sinN - cos(2.0 * h1 - n)) / 4.0;
        visibility += projectedNormalVecLength * (iarc0 + iarc1);
    }
    visibility /= sliceCount;
    visibility = pow(saturate(visibility), 2.2);
    return float4(lerp(1.0, max(0.03, visibility), fade), d, 0.0, 1.0);
}
#endif

#if defined(QUENCH_ENTRY_ss_gtao_temporal_fs)
Texture2D<float4> termTex : QUENCH_TEXTURE(0);
SamplerState termSampler : QUENCH_SAMPLER(0);
Texture2D<float4> historyTex : QUENCH_TEXTURE(1);
SamplerState historySampler : QUENCH_SAMPLER(1);
Texture2D<float4> motionTex : QUENCH_TEXTURE(2);
SamplerState motionSampler : QUENCH_SAMPLER(2);

float4 ss_gtao_temporal_fs(FullscreenOut vin) : SV_Target0 {
    const int2 h = int2(vin.position.xy);
    const float2 term = termTex.Load(int3(h, 0)).rg;
    const float longest = ss.occlusionParams.w;
    if (term.g <= 0.0 || longest < 1.5) return float4(term, 1.0, 1.0);
    const int2 last = int2(quenchFrame.screen.xy) - 1;
    const int2 halfLast = last >> 1;
    const int2 p = min(h * 2, last);
    const float3 P = ssViewAt(float2(p) + 0.5, term.g);
    const float4 now = mul(ss.occlusionViewProj, float4(P, 1.0));
    const float4 then = mul(ss.occlusionHistoryViewProj, float4(P, 1.0));
    if (now.w <= 0.0 || then.w <= 0.0) return float4(term, 1.0, 1.0);
    // The motion in term texels: none for a still camera and scene, whose texels read their own history.
    const bool vectors = ss.rayOrigin.w > 0.5;
    const float2 motion = (vectors ? -0.5 * motionTex.Load(int3(p, 0)).xy
                                   : (then.xy / then.w - now.xy / now.w) * float2(0.25, -0.25)) *
                          quenchFrame.screen.xy;
    const float2 t = float2(h) + motion;
    const int2 t0 = int2(floor(t));
    const float2 f = t - floor(t);
    // The surface's depth in the history's frame: x: where it stands, y: where it moves with the camera (a cabin
    // around it). Another surface: further off than the blur's tolerance, or than a quarter of the effect's radius
    // where that is less (a camera far away with a narrow view).
    const float2 expected = float2(then.z / then.w, vectors ? term.g : then.z / then.w);
    const float tolerance = min(ss.occlusionParams.z, 0.25 * ss.occlusion.z / now.w);
    const float2 invTolerance = 1.0 / (tolerance * expected);
    float sum = 0.0, length = 0.0, weight = 0.0;
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            const int2 q = t0 + int2(i, j);
            if (any(q < int2(0, 0)) || any(q > halfLast)) continue;
            const float3 old = historyTex.Load(int3(q, 0)).rgb;
            const float bilinear = (i == 0 ? 1.0 - f.x : f.x) * (j == 0 ? 1.0 - f.y : f.y);
            const float2 off = abs(old.g - expected) * invTolerance;
            const float w = old.g > 0.0 ? bilinear * saturate(2.0 - 2.0 * min(off.x, off.y)) : 0.0;
            sum += old.r * w;
            length += old.b * w;
            weight += w;
        }
    if (weight < 0.05) return float4(term, 1.0, 1.0);
    // The new terms on the texel's surface around it (as the blur finds them: those that continue its depth
    // gradient): their mean is what the history takes in, their range what it is kept within.
    float2 near[9];
    for (int n = 0; n < 9; ++n)
        near[n] = termTex.Load(int3(clamp(h + int2(n % 3 - 1, n / 3 - 1), int2(0, 0), halfLast), 0)).rg;
    const float dr = near[5].g - term.g, dl = term.g - near[3].g, dd = near[7].g - term.g, du = term.g - near[1].g;
    const float2 gradient = float2(abs(dr) < abs(dl) ? dr : dl, abs(dd) < abs(du) ? dd : du);
    const float invNear = 1.0 / (ss.occlusionParams.z * term.g);
    float lowest = term.r, highest = term.r, mean = 0.0, meanWeight = 0.0;
    for (int m = 0; m < 9; ++m) {
        const float surface = term.g + dot(float2(m % 3 - 1, m / 3 - 1), gradient);
        const float w = near[m].g > 0.0 ? saturate(1.0 - abs(near[m].g - surface) * invNear) : 0.0;
        if (w <= 0.0) continue;
        lowest = min(lowest, near[m].r);
        highest = max(highest, near[m].r);
        mean += near[m].r * w;
        meanWeight += w;
    }
    const float frames = min(length / weight + 1.0, longest);
    return float4(lerp(clamp(sum / weight, lowest, highest), mean / meanWeight, 1.0 / frames), term.g, frames, 1.0);
}
#endif

#if defined(QUENCH_ENTRY_ss_gtao_blur_fs)
Texture2D<float4> termTex : QUENCH_TEXTURE(0);
SamplerState termSampler : QUENCH_SAMPLER(0);
Texture2D<float> depthTex : QUENCH_TEXTURE(1);
SamplerState depthSampler : QUENCH_SAMPLER(1);

float4 ss_gtao_blur_fs(FullscreenOut vin) : SV_Target0 {
    const int2 p = int2(vin.position.xy);
    const int2 last = int2(quenchFrame.screen.xy) - 1;
    const float d = depthTex.Load(int3(p, 0));
    if (d <= 0.0) return float4(1.0, 1.0, 1.0, 1.0);
    // A reversed depth is linear over the screen on a plane: its gradient (the smaller difference on each axis) says
    // what a texel on the pixel's surface would hold.
    const float dr = depthTex.Load(int3(min(p + int2(1, 0), last), 0)) - d;
    const float dl = d - depthTex.Load(int3(max(p - int2(1, 0), int2(0, 0)), 0));
    const float dd = depthTex.Load(int3(min(p + int2(0, 1), last), 0)) - d;
    const float du = d - depthTex.Load(int3(max(p - int2(0, 1), int2(0, 0)), 0));
    const float2 gradient = float2(abs(dr) < abs(dl) ? dr : dl, abs(dd) < abs(du) ? dd : du);
    const float invTolerance = 1.0 / (ss.occlusionParams.z * d);
    // The 4 x 4 texels around the pixel (the half-resolution texel of p is the second or third of each row).
    const int2 first = (p >> 1) - 2 + (p & 1);
    const int2 halfLast = last >> 1;
    // From equal weights to the tent over the first 8 frames of the pixel's own texel. The tent per axis: the texels
    // are 4, 2, 0 and 2 pixels from an even pixel, 3, 1, 1 and 3 from an odd one.
    const float settled = saturate((termTex.Load(int3(min(p >> 1, halfLast), 0)).b - 1.0) / 7.0);
    const float4 even = lerp(float4(1.0, 1.0, 1.0, 1.0), float4(0.0, 0.5, 1.0, 0.5), settled);
    const float4 odd = lerp(float4(1.0, 1.0, 1.0, 1.0), float4(0.25, 0.75, 0.75, 0.25), settled);
    const float4 across = (p.x & 1) != 0 ? odd : even, down = (p.y & 1) != 0 ? odd : even;
    float sum = 0.0, weight = 0.0;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            const int2 t = clamp(first + int2(x, y), int2(0, 0), halfLast);
            const float2 term = termTex.Load(int3(t, 0)).rg;
            const float expected = d + dot(float2(min(t * 2, last) - p), gradient);
            const float w =
                term.g > 0.0 ? saturate(1.0 - abs(term.g - expected) * invTolerance) * across[x] * down[y] : 0.0;
            sum += term.r * w;
            weight += w;
        }
    const float occlusion = weight > 0.0 ? sum / weight : termTex.Load(int3(p >> 1, 0)).r;
    return float4(1.0, 1.0, 1.0, lerp(1.0, occlusion, ss.occlusion.w));
}
#endif

#if defined(QUENCH_ENTRY_ss_reflect_fs)
#include "RayCommon.hlsli"

Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture2D<float4> normalTex : QUENCH_TEXTURE(1);
SamplerState normalSampler : QUENCH_SAMPLER(1);
Texture2D<float4> historyTex : QUENCH_TEXTURE(2);
SamplerState historySampler : QUENCH_SAMPLER(2);

cbuffer ScreenSpaceLampBlock : QUENCH_UNIFORM(2) {
    ScreenSpaceLamps ssLamps;
};

// Whether a camera-relative point is in a lamp that draws its own image in surfaces (rtInLamp).
bool ssInLamp(float3 X) {
    const float3 world = X + quenchFrame.cameraPos.xyz;
    if (any(world <= ssLamps.low.xyz) || any(world >= ssLamps.high.xyz)) return false;
    const int lamps = int(ssLamps.count.x);
    for (int k = 0; k < lamps; ++k)
        if (rtInLamp(ssLamps.lamps[k], world)) return true;
    return false;
}

// Radiance above this is clipped, as the traced reflections' is.
static const float kMaxReflectedRadiance = 64.0;

// The render uv of a camera-relative position under a view-projection, and its clip w (> 0 in front).
float3 ssProject(float4x4 m, float3 X) {
    const float4 c = mul(m, float4(X, 1.0));
    return float3(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5, c.w);
}

// Fades a hit out toward the screen's border.
float ssEdge(float2 uv) { return saturate(min(min(uv.x, 1.0 - uv.x), min(uv.y, 1.0 - uv.y)) * 12.0); }

float4 ss_reflect_fs(FullscreenOut vin) : SV_Target0 {
    const int2 h = int2(vin.position.xy);
    const int2 p = min(h * 2, int2(quenchFrame.screen.xy) - 1);
    const float d = depthTex.Load(int3(p, 0));
    if (d <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
    const float4 g = normalTex.Load(int3(p, 0));
    if (g.w >= ss.reflection.w || dot(g.xyz, g.xyz) <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
    const float3 P = ssViewAt(float2(p) + 0.5, d);
    const float fade = ssDetail(P);
    if (fade <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
    const float3 V = normalize(-P);
    const float3 N = normalize(g.xyz);
    uint seed = rtSeed(uint2(h), uint(ss.reflectionParams.x), 0x55e1u);
    const float2 u = float2(rtRandom(seed), rtRandom(seed));
    float3 R = reflect(-V, rtGgxVisibleNormal(N, V, max(g.w * g.w, 1e-3), u));
    if (dot(R, N) <= 0.0) R = reflect(-V, N);
    const float3 forward = quenchFrame.cameraFwd.xyz;
    const float near = quenchFrame.cameraFwd.w;
    const float z = near / d;
    const float3 origin = P + N * (0.002 * z);
    // The view depth the ray gains per meter: a ray toward the camera only passes behind what is in front of the
    // surfaces it would hit, which the screen does not show.
    const float depthRate = dot(R, forward);
    const float away = saturate(depthRate * 2.0 + 1.0);
    if (away <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
    // Steps that grow along the ray, from a jittered start; the first surface the ray passes behind (by less than
    // its thickness, or the depth of two steps) is the hit. Clip coordinates are linear along the ray, and clip w is
    // the view depth.
    const float4 clipOrigin = mul(ss.viewProj, float4(origin, 1.0));
    const float4 clipStep = mul(ss.viewProj, float4(R, 0.0));
    const float2 size = quenchFrame.screen.xy;
    const float steps = ss.reflection.x;
    float stride = ss.reflection.y * z;
    float t = stride * (0.5 + rtRandom(seed)), last = 0.0, i = 0.0;
    bool hit = false;
    float2 hitUv = float2(0.0, 0.0);
    [loop] for (; i < steps; i += 1.0) {
        const float4 c = clipOrigin + clipStep * t;
        if (c.w <= 1e-4) break;
        const float2 uv = float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5);
        if (uv.x < 0.0 || uv.x >= 1.0 || uv.y < 0.0 || uv.y >= 1.0) break;
        const int2 q = int2(uv * size);
        const float sd = depthTex.Load(int3(q, 0));
        const float behind = c.w - near / max(sd, 1e-8); // the sky (0) is never in front
        if (behind > 0.0 && behind < max(ss.reflection.z * near / sd, 2.0 * stride * depthRate)) {
            // Not the surface the ray leaves: within a pixel of a grazing plane the ray seems behind it. The ray
            // stays above the tangent plane at its origin, so what it hits does too. Nor a lamp that draws its own
            // image: the ray goes on past it.
            const float3 at = ssViewAt(float2(q) + 0.5, sd);
            if (dot(at - P, N) > 0.002 * z && !ssInLamp(at)) {
                hit = true;
                hitUv = uv;
                break;
            }
        }
        last = t;
        t += stride;
        stride *= ss.reflectionParams.z;
    }
    if (!hit) return float4(0.0, 0.0, 0.0, 0.0);
    // Bisection between the last step in front and the first behind.
    float lo = last, hi = t;
    [unroll] for (int j = 0; j < 5; ++j) {
        const float mid = 0.5 * (lo + hi);
        const float4 c = clipOrigin + clipStep * mid;
        const float2 uv = float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5);
        const float sd = depthTex.Load(int3(clamp(int2(uv * size), int2(0, 0), int2(size) - 1), 0));
        if (sd > 0.0 && c.w > near / sd) {
            hi = mid;
            hitUv = uv;
        } else {
            lo = mid;
        }
    }
    const float3 Nh = normalTex.Load(int3(clamp(int2(hitUv * quenchFrame.screen.xy), int2(0, 0),
                                                int2(quenchFrame.screen.xy) - 1),
                                          0))
                          .xyz;
    // The back of the hit surface (seen from the ray) is not what the ray would see; rays toward the camera, hits
    // near the screen's border and near the end of the march fade out.
    const float facing = dot(Nh, Nh) > 0.0 ? saturate(-dot(normalize(Nh), R) * 4.0 + 0.4) : 0.0;
    const float far = saturate((steps - i) / (steps * 0.25));
    const float3 previous = ssProject(ss.previousViewProj, origin + R * hi);
    if (previous.z <= 1e-4) return float4(0.0, 0.0, 0.0, 0.0);
    const float confidence = facing * away * far * ssEdge(hitUv) * ssEdge(previous.xy) *
                             min(fade, ssDetail(origin + R * hi));
    if (confidence <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
    float3 color = historyTex.SampleLevel(historySampler, previous.xy, 0.0).rgb;
    const float l = max(max(color.r, color.g), color.b);
    if (l > kMaxReflectedRadiance) color *= kMaxReflectedRadiance / l;
    return float4(max(color, 0.0), confidence);
}
#endif

#if defined(QUENCH_ENTRY_ss_reflect_resolve_fs)
Texture2D<float4> termTex : QUENCH_TEXTURE(0);
SamplerState termSampler : QUENCH_SAMPLER(0);
Texture2D<float> depthTex : QUENCH_TEXTURE(1);
SamplerState depthSampler : QUENCH_SAMPLER(1);
Texture2D<float4> normalTex : QUENCH_TEXTURE(2);
SamplerState normalSampler : QUENCH_SAMPLER(2);

float4 ss_reflect_resolve_fs(FullscreenOut vin) : SV_Target0 {
    const int2 p = int2(vin.position.xy);
    const int2 last = int2(quenchFrame.screen.xy) - 1;
    const float d = depthTex.Load(int3(p, 0));
    if (d <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
    const float roughness = normalTex.Load(int3(p, 0)).w;
    if (roughness >= ss.reflection.w) return float4(0.0, 0.0, 0.0, 0.0);
    // The depth gradient, as in ss_gtao_blur_fs.
    const float dr = depthTex.Load(int3(min(p + int2(1, 0), last), 0)) - d;
    const float dl = d - depthTex.Load(int3(max(p - int2(1, 0), int2(0, 0)), 0));
    const float dd = depthTex.Load(int3(min(p + int2(0, 1), last), 0)) - d;
    const float du = d - depthTex.Load(int3(max(p - int2(0, 1), int2(0, 0)), 0));
    const float2 gradient = float2(abs(dr) < abs(dl) ? dr : dl, abs(dd) < abs(du) ? dd : du);
    const float invTolerance = 1.0 / (ss.reflectionParams.y * d);
    // The lobe's spread on the screen grows with roughness (pixels); a mirror's reflection stays sharp.
    const float sigma = 0.8 + 6.0 * roughness;
    const float falloff = -0.5 / (sigma * sigma);
    const int2 first = (p >> 1) - 2 + (p & 1);
    const int2 halfLast = last >> 1;
    // Each ray's color counts less the brighter it is (a Karis average): a ray of a rough surface that finds a lamp
    // does not stand out as a square of the ray's texel.
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float weight = 0.0, colorWeight = 0.0;
    // The brightest of the sixteen rays, what it weighs here, and the next brightest.
    float4 top = float4(0.0, 0.0, 0.0, 0.0);
    float topLevel = 0.0, topWeight = 0.0, next = 0.0;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            const int2 t = clamp(first + int2(x, y), int2(0, 0), halfLast);
            const int2 q = min(t * 2, last);
            const float2 offset = float2(q - p);
            const float texelDepth = depthTex.Load(int3(q, 0));
            const float expected = d + dot(offset, gradient);
            const float w = texelDepth > 0.0 ? saturate(1.0 - abs(texelDepth - expected) * invTolerance) *
                                                   exp(dot(offset, offset) * falloff)
                                             : 0.0;
            const float4 term = termTex.Load(int3(t, 0));
            const float l = max(max(term.r, term.g), term.b);
            const float k = term.a * w / (1.0 + l);
            sum += float4(term.rgb * k, term.a * w);
            colorWeight += k;
            weight += w;
            if (l > topLevel) {
                next = topLevel;
                topLevel = l;
                top = term;
                topWeight = w;
            } else {
                next = max(next, l);
            }
        }
    // A ray brighter than every other of the sixteen is a firefly, a ray that alone found something small and bright
    // (a lamp seen over water that the rain ripples): it counts as no brighter than the next one, and as that much
    // less of a hit.
    if (topLevel > next) {
        const float less = next / topLevel;
        const float was = top.a * topWeight / (1.0 + topLevel);
        const float now = top.a * less * topWeight / (1.0 + next);
        sum += float4(top.rgb * (less * now - was), top.a * topWeight * (less - 1.0));
        colorWeight += now - was;
    }
    if (weight <= 0.0 || sum.a <= 1e-5 || colorWeight <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
    return float4(sum.rgb / colorWeight, sum.a / weight);
}
#endif
#include "ScreenBounce.hlsli"
