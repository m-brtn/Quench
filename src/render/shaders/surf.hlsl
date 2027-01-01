// The water that a blow throws into the air (Scene::burstWater; docs/water.md, "Surf on rocks and walls"): a crest that
// strikes a rock or a wall. Drawn after TAA and upscaling over the image, against the depth of the scene.
//
// Nothing is stepped. Every drop flew off at one moment with one velocity, so a place in the air belongs, at a given
// time, to the one velocity that brings water there by now: with a drag of k, after t seconds, a drop thrown with v has
// flown v (1 - exp(-k t)) / k and fallen g / k (t - (1 - exp(-k t)) / k). The sheet's shape and its threads are laid
// down in those velocities. So they open with the sheet, tear as it grows, and fall back with it.
//
//   surf_burst_vs/fs: the sheet and its mist, marched within the burst's box
//   surf_drop_vs/fs: the drops that have come off it, each found from its number
//
// Bindings: vertex and fragment uniform slot 0 FrameUniforms, 1 SurfUniforms. Fragment 0: the depth, 1: the noise,
// 2: the sun's shadow maps, 3: the weather's maps. Vertex 0: the noise.

#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"

#include "SurfUniforms.h"

cbuffer SurfBlock : QUENCH_UNIFORM(1) {
    SurfUniforms burst;
};

static const float kGravity = 9.81;
static const float kLip = 0.04; // s: how long the water has flown when it is first seen (Surf.cpp)

// The share of its first speed that water keeps over a flight of t seconds, as a way (s), and how far it has fallen
// (m).
float2 flightOf(float drag, float t) {
    const float flown = (1.0 - exp(-drag * t)) / drag;
    return float2(flown, kGravity / drag * max(t - flown, 0.0));
}

// The line does not spring at once: the crest runs along it, from one end to the other.
float startOf(float x) { return burst.air.w * (0.5 + 0.5 * x); }

// The level of the noise at which a detail of `finest` metres is a texel, for a noise that repeats `turns` times a
// metre.
float levelOf(float finest, float turns) { return log2(max(finest * turns * 64.0, 1.0)); }

// How fast the water at x (-1..1 on the line) is at its fastest: fingers of unequal height, and little at the ends.
float tallAt(Texture3D<float4> noise, SamplerState s, float x, float finest) {
    const float at = x * burst.out_.z;
    const float broad = noise.SampleLevel(s, float3(at * 0.085, burst.out_.w * 0.137, 0.31), 0.0).r;
    const float fine = noise.SampleLevel(s, float3(at * 0.36, burst.out_.w * 0.093, 0.77), levelOf(finest, 0.36)).r;
    return min(0.30 + 0.48 * broad + 0.42 * fine * fine, 1.0) * pow(saturate(1.0 - x * x), 0.35) + 0.02;
}

// How wide the sheet is across, as a speed (m/s), at a share `s` of its greatest.
float widthAt(float s) { return burst.launch.x * (0.045 + 0.085 * s); }

// How fast the middle of the sheet goes out to the sea where it goes up with `up` (m/s).
float middleAt(float up) { return burst.launch.y * up * (0.55 + 0.45 * up / burst.launch.x); }

#if defined(QUENCH_ENTRY_surf_burst_vs)
struct BurstVaryings {
    float4 position : SV_Position;
};

BurstVaryings surf_burst_vs(uint vid : SV_VertexID) {
    // The box from within: its far faces, so that an eye inside it sees it too.
    static const uint kCorners[36] = {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 4, 5, 0, 5, 1,
                                      2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
    const uint c = kCorners[vid];
    const float3 q =
        lerp(burst.low.xyz, burst.high.xyz, float3(float(c & 1u), float((c >> 1) & 1u), float((c >> 2) & 1u)));
    const float2 o = burst.out_.xy, a = float2(-o.y, o.x);
    BurstVaryings v;
    v.position = mul(burst.viewProjStable,
                     float4(burst.place.xyz + float3(a.x * q.x + o.x * q.z, q.y, a.y * q.x + o.y * q.z), 1.0));
    return v;
}
#endif

#if defined(QUENCH_ENTRY_surf_burst_fs)
#include "quench/Clouds.hlsli"
#include "quench/Fog.hlsli"
#include "quench/Shadows.hlsli"

Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture3D<float4> noiseTex : QUENCH_TEXTURE(1);
SamplerState noiseSampler : QUENCH_SAMPLER(1);
Texture2DArray<float> burstShadowMap : QUENCH_TEXTURE(2);
SamplerState burstShadowSampler : QUENCH_SAMPLER(2);
Texture2D<float4> burstWeatherMaps : QUENCH_TEXTURE(3);
SamplerState burstWeatherSampler : QUENCH_SAMPLER(3);

struct BurstVaryings {
    float4 position : SV_Position;
};

// How much light the mist at a place takes per metre: what the blow tore so fine that the air stops it. It hangs over
// the place, sinks and goes with the wind. `finest` is the smallest detail worth drawing there (m).
float mistAt(float3 q, float finest) {
    const float half_ = burst.out_.z, fast = burst.launch.x, t = burst.place.w;
    const float2 f = flightOf(burst.air.y, t);
    const float top = max(0.62 * fast * f.x - 0.35 * max(t - 0.5, 0.0), 0.0) + 0.35;
    const float3 p = q - burst.wind.xyz * max(t - f.x, 0.0);
    const float deep = 0.35 + 0.11 * fast * f.x + 0.35 * sqrt(t);
    const float lean = burst.launch.y * 0.6 * fast * f.x * 0.5;
    const float x = abs(p.x) / (half_ + 0.5 * deep);
    const float d = (p.z - lean) / deep;
    const float h = p.y / top;
    const float body =
        exp(-d * d) * (1.0 - smoothstep(0.45, 1.15, x)) * smoothstep(-0.1, 0.15, h) * (1.0 - smoothstep(0.25, 1.25, h));
    [branch] if (body < 0.002) return 0.0;
    // A thin haze without an outline: cut out of the noise it would hang there in separate balls, and thicker it would
    // be a dome. Its drops sink, so what is fine in it is drawn out downward.
    const float3 at = p * float3(0.11, 0.08, 0.11) + float3(burst.out_.w * 0.17, 0.05 * t, 0.0);
    const float broad = noiseTex.SampleLevel(noiseSampler, at, levelOf(finest, 0.11)).r;
    const float3 bent = at + 0.02 * (broad - 0.5);
    const float torn = noiseTex
                           .SampleLevel(noiseSampler, bent * float3(3.3, 2.1, 3.3) + float3(0.31, 0.11 * t, 0.17),
                                        levelOf(finest, 0.36))
                           .g;
    const float shreds = noiseTex
                             .SampleLevel(noiseSampler, bent * float3(9.1, 5.3, 9.1) + float3(0.11, 0.30 * t, 0.57),
                                          levelOf(finest, 1.0))
                             .g;
    const float dense = smoothstep(0.22, 0.80, 0.36 * broad + 0.34 * torn + 0.30 * shreds);
    return burst.air.z * body * (0.24 + 1.6 * dense * dense) * 0.33 * exp(-0.9 * t) * smoothstep(0.12, 0.8, t);
}

// How much light the sheet at a place takes per metre. `pixel` is the width of a pixel there (m): nothing smaller is
// drawn, or it would glitter. `fine` false leaves the smaller clots out (the way to the sun).
float sheetAt(float3 q, float pixel, bool fine) {
    const float half_ = burst.out_.z, fast = burst.launch.x;
    const float t = burst.place.w - startOf(clamp(q.x / half_, -1.0, 1.0));
    [branch] if (t <= 0.015) return 0.0;
    // Which velocity brings water here by now? It does not start from a line: the lip that strikes is already torn and
    // some hands high.
    const float2 f = flightOf(burst.air.x, t) + float2(kLip, 0.0);
    const float3 blown = burst.wind.xyz * (0.35 * max(t - f.x, 0.0));
    const float up = (q.y - blown.y + f.y) / f.x;
    const float fan = burst.wind.w * max(up, 0.0) * f.x / half_;
    const float x = (q.x - blown.x - burst.launch.z * up * f.x) / (half_ * (1.0 + fan));
    [branch] if (up <= 0.0 || abs(x) >= 1.0) return 0.0;
    const float s = up / (fast * max(tallAt(noiseTex, noiseSampler, x, pixel), 0.05));
    [branch] if (s >= 1.1) return 0.0;
    const float share = up / fast;
    const float width = 0.12 + 0.06 * burst.launch.w + widthAt(share) * f.x;
    const float a = (q.z - blown.z - middleAt(up) * f.x) / width;
    [branch] if (abs(a) > 2.3) return 0.0;
    // Most of the water is slow: a dense foot, and ever less toward the tips. It starts in lumps and ends in drops,
    // which take more light.
    const float mass = burst.launch.w * (0.16 + 2.3 * (1.0 - s) * (1.0 - s)) / (fast * f.x * (1.0 + fan));
    const float thick = (55.0 + 75.0 * saturate(t)) * mass * exp(-a * a) / width;
    // Fingers that lean apart, and lumps in them. These are drawn out along their way, and the longer ones break: twice
    // as many each time the sheet has grown to twice its size. So they stay a few times longer than wide.
    const float side = x * half_;
    const float bend =
        noiseTex.SampleLevel(noiseSampler, float3(side * 0.09, burst.out_.w * 0.13, 0.016 * up), 0.0).g - 0.5;
    const float3 lane = float3(side + 0.9 * bend * (0.3 + share), up, a * 0.30 + burst.out_.w);
    float torn = noiseTex.SampleLevel(noiseSampler, lane * float3(0.27, 0.055, 0.2), levelOf(pixel, 0.27)).r;
    // It thins out toward its ends and has no edge below: there the water that falls back breaks up.
    const float ends = (1.0 - smoothstep(0.62, 1.0, abs(x) + 0.35 * (torn - 0.5))) *
                       smoothstep(-0.05, 0.45, up * f.x + 0.9 * (torn - 0.5));
    [branch] if (fine) {
        const float grown = log2(f.x * 16.0), turn = floor(grown), breaks = smoothstep(0.2, 0.8, grown - turn);
        const float2 often = exp2(turn) * float2(0.022, 0.044),
                     level = float2(levelOf(pixel, 0.62), levelOf(pixel, 1.15));
        const float2 c = lane.xz * 0.62 + 0.37, d = lane.xz * 1.15 + 0.71;
        const float2 young =
            float2(noiseTex.SampleLevel(noiseSampler, float3(c.x, up * often.x, c.y), level.x).g,
                   noiseTex.SampleLevel(noiseSampler, float3(d.x, up * often.x * 2.1, d.y), level.y).r);
        const float2 old = float2(noiseTex.SampleLevel(noiseSampler, float3(c.x, up * often.y, c.y), level.x).g,
                                  noiseTex.SampleLevel(noiseSampler, float3(d.x, up * often.y * 2.1, d.y), level.y).r);
        const float2 clots = lerp(young, old, breaks);
        torn = 0.38 * torn + 0.34 * clots.x + 0.28 * clots.y;
    }
    // It tears from the tips down, and all of it as it gets thin. Where the clots are finer than a pixel they still
    // cover as much of it, and from afar the sheet stands for the drops over it too.
    const float holds = 0.26 + 0.34 * s + 0.20 * saturate(t - 0.15);
    const float blurred = 0.24 * saturate(levelOf(pixel, 0.62) * 0.3);
    return thick * smoothstep(holds - blurred, holds + 0.30 + blurred, torn) *
           (1.0 - smoothstep(0.12, lerp(0.74, 1.08, burst.view.w), s)) * smoothstep(0.0, 0.14, t) * ends;
}

// What water took of a line of sight: its light from the sun, the sky and the sun behind it, and what is left behind
// it.
struct BurstLight {
    float lit, sheen, sky, left;
};

float4 surf_burst_fs(BurstVaryings i) : SV_Target0 {
    const float2 uv = i.position.xy * burst.target.zw;
    const float3 camera = quenchFrame.cameraPos.xyz;
    const float3 sight = quenchViewRay(uv);
    const float2 o = burst.out_.xy, a = float2(-o.y, o.x);
    const float3 from = camera - burst.place.xyz;
    const float3 eye = float3(dot(from.xz, a), from.y, dot(from.xz, o));
    const float3 way = float3(dot(sight.xz, a), sight.y, dot(sight.xz, o));
    const float3 inv = 1.0 / (abs(way) > 1e-5 ? way : 1e-5);
    const float3 t0 = (burst.low.xyz - eye) * inv, t1 = (burst.high.xyz - eye) * inv;
    const float3 near3 = min(t0, t1), far3 = max(t0, t1);
    // The farthest of the pixels around: the rim of a crest before the spray was smoothed with what stood behind it,
    // and a line of that would show. The ones at the corners find every rim, also where it goes down in steps.
    const float2 by = burst.target.zw;
    const float depth =
        min(depthTex.SampleLevel(depthSampler, uv, 0.0),
            min(min(depthTex.SampleLevel(depthSampler, uv + by, 0.0), depthTex.SampleLevel(depthSampler, uv - by, 0.0)),
                min(depthTex.SampleLevel(depthSampler, uv + float2(by.x, -by.y), 0.0),
                    depthTex.SampleLevel(depthSampler, uv - float2(by.x, -by.y), 0.0))));
    const float solid = burst.view.x / max(depth, 1e-7) / max(dot(sight, quenchFrame.cameraFwd.xyz), 1e-3);
    const float start = max(max(max(near3.x, near3.y), near3.z), burst.view.x * 2.0);
    const float end = min(min(min(far3.x, far3.y), far3.z), solid);
    if (end <= start) discard;

    const float pixel = start / burst.view.y; // m
    const float3 L = quenchFrame.sunDir.xyz;
    const float3 toSun = float3(dot(L.xz, a), L.y, dot(L.xz, o));
    const float strength = burst.high.w;

    // The sheet, across its own thickness: between the same places of it in every pixel, or the steps would show as
    // rings.
    BurstLight sheet = {0.0, 0.0, 0.0, 1.0};
    float where = end;
    {
        const float2 f = flightOf(burst.air.x, max(burst.place.w - 0.5 * burst.air.w, 0.02)) + float2(kLip, 0.0);
        const float3 blown = burst.wind.xyz * (0.35 * max(burst.place.w - f.x, 0.0));
        const float fast = burst.launch.x;
        // Where the line of sight meets the sheet's middle, which bends a little: twice from where it did last.
        float s = 0.5 * (start + end), up = 0.0, rate = 1.0;
        [unroll] for (int n = 0; n < 3; ++n) {
            up = clamp((eye.y + way.y * s - blown.y + f.y) / f.x, 0.0, fast);
            const float lean = burst.launch.y * (0.55 + 0.9 * up / fast); // how far out it stands per metre up
            const float off = eye.z + way.z * s - blown.z - middleAt(up) * f.x;
            rate = way.z - lean * way.y;
            rate = abs(rate) > 0.05 ? rate : (rate < 0.0 ? -0.05 : 0.05);
            s = clamp(s - off / rate, start - 20.0, end + 20.0);
        }
        const float width = 0.12 + 0.06 * burst.launch.w + widthAt(up / fast) * f.x;
        const float reach = 2.1 * width / abs(rate);
        const float s0 = max(start, s - reach), s1 = min(end, s + reach);
        [branch] if (s1 > s0) {
            const int steps = int(burst.low.w);
            const float step_ = (s1 - s0) / float(steps);
            const float shadow = 0.3 + 0.03 * fast * min(burst.place.w, 1.0);
            // Where the sight runs along the sheet, two pixels side by side meet it far apart, and details between them
            // would show as lines.
            const float finest = pixel * min(1.0 / abs(rate), 12.0);
            float sum = 0.0, at = 0.0;
            for (int k = 0; k < steps; ++k) {
                const float here_ = s0 + (float(k) + 0.5) * step_;
                const float3 q = eye + way * here_;
                const float takes = sheetAt(q, finest, true) * strength;
                [branch] if (takes > 1e-3) {
                    const float stays = exp(-takes * step_), here = sheet.left * (1.0 - stays);
                    // The way to the sun through the sheet, and the sky over it.
                    float deep = 0.0;
                    [branch] if (here > 0.004) {
                        deep = sheetAt(q + toSun * 0.09, finest, true) * 0.18 +
                               sheetAt(q + toSun * 0.32, finest, true) * 0.30 +
                               sheetAt(q + toSun * (0.5 + shadow), finest, false) * shadow;
                        deep = min(deep * strength, 24.0);
                    }
                    sheet.lit += here * (0.72 * exp(-0.62 * deep) + 0.28 * exp(-0.07 * deep));
                    sheet.sheen += here * exp(-1.1 * deep);
                    sheet.sky += here * (0.52 + 0.48 * exp(-0.45 * deep)) *
                                 (0.72 + 0.28 * saturate(q.y / max(burst.high.y, 0.5)));
                    at += here * here_;
                    sum += here;
                    sheet.left *= stays;
                    if (sheet.left < 0.02) break;
                }
            }
            if (sum > 0.0) where = at / sum;
        }
    }

    // The mist before it and behind it.
    BurstLight all = {0.0, 0.0, 0.0, 1.0};
    bool passed = sheet.left >= 1.0;
    [branch] if (burst.air.z > 0.0 && burst.place.w > 0.12) {
        const int steps = int(burst.view.z);
        const float step_ = (end - start) / float(steps), finest = max(pixel, 0.02 * step_);
        for (int k = 0; k < steps; ++k) {
            const float s = start + (float(k) + 0.5) * step_;
            [branch] if (!passed && s > where) {
                all.lit += all.left * sheet.lit;
                all.sheen += all.left * sheet.sheen;
                all.sky += all.left * sheet.sky;
                all.left *= sheet.left;
                passed = true;
                if (all.left < 0.02) break;
            }
            const float stays = exp(-mistAt(eye + way * s, finest) * strength * step_), here = all.left * (1.0 - stays);
            all.lit += 0.94 * here;
            all.sheen += 0.9 * here;
            all.sky += 0.92 * here;
            all.left *= stays;
        }
    }
    if (!passed) {
        all.lit += all.left * sheet.lit;
        all.sheen += all.left * sheet.sheen;
        all.sky += all.left * sheet.sky;
        all.left *= sheet.left;
    }
    const float cover = 1.0 - all.left;
    if (cover < 0.004) discard;
    const float3 P = camera + sight * min(where, 0.5 * (start + end));
    float shade = shadowFactor(burstShadowMap, burstShadowSampler, P, float3(0, 1, 0), 1);
    [branch] if (quenchFrame.cloudShadow.w > 0.0) shade *= quenchCloudShadow(burstWeatherMaps, burstWeatherSampler, P);
    const float cosine = dot(sight, L);
    const float forward = 0.55 * phaseHG(cosine, 0.72) + 0.45 * phaseHG(cosine, 0.1);
    // As white as the foam on the sea beside it, whose light is that of a rough white face.
    const float3 sun = quenchFrame.sunColor.rgb * (quenchFrame.sunDir.w * shade);
    float3 color = burst.drops.z * (sun * (all.lit * 0.92 / QUENCH_PI + all.sheen * 0.55 * forward) +
                                    quenchFrame.skyAmbient.rgb * all.sky);
    const float4 fog = fogAt(P, camera);
    color = color * (1.0 - fog.a) + fog.rgb * (fog.a * cover);
    return float4(color, cover);
}
#endif

#if defined(QUENCH_ENTRY_surf_drop_vs) || defined(QUENCH_ENTRY_surf_drop_fs)
struct DropVaryings {
    float4 position : SV_Position;
    float2 at : TEXCOORD0;    // -1..1 across and along the streak
    float4 color : TEXCOORD1; // the light of it, a: how much of the image it hides
};
#endif

#if defined(QUENCH_ENTRY_surf_drop_vs)
#include "quench/Fog.hlsli"

Texture3D<float4> dropNoiseTex : QUENCH_TEXTURE(0);
SamplerState dropNoiseSampler : QUENCH_SAMPLER(0);

uint3 dropHash(uint3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}

DropVaryings surf_drop_vs(uint vid : SV_VertexID, uint drop : SV_InstanceID) {
    DropVaryings v;
    v.position = float4(2.0, 2.0, 2.0, 1.0);
    v.at = float2(0.0, 0.0);
    v.color = float4(0.0, 0.0, 0.0, 0.0);
    const uint seed = uint(burst.out_.w * 1024.0);
    // A finger of the sheet, whose drops flew off with nearly one velocity: a thread that grows longer and tears.
    const uint finger = drop / 20u;
    const float3 F = float3(dropHash(uint3(finger, seed, 17u)) >> 8u) * (1.0 / 16777216.0);
    const float3 G = float3(dropHash(uint3(finger, seed, 53u)) >> 8u) * (1.0 / 16777216.0);
    const float3 h = float3(dropHash(uint3(drop, seed, 91u)) >> 8u) * (1.0 / 16777216.0);
    const float3 g = float3(dropHash(uint3(drop, seed, 131u)) >> 8u) * (1.0 / 16777216.0);
    const float half_ = burst.out_.z, fast = burst.launch.x;
    // Most threads fly on as strings and groups of drops, some scatter: even spray would look like snow.
    const float loose = lerp(0.16, 1.15, G.z * G.z * G.z);
    const float x = clamp(2.0 * F.x - 1.0 + 0.05 * (h.y - 0.5) / half_, -1.0, 1.0);
    const float t = burst.place.w - startOf(x) - 0.03 * h.x;
    if (t < 0.02) return v;
    const float tall = tallAt(dropNoiseTex, dropNoiseSampler, x, 0.0);
    const float whole = 0.34 + 0.92 * pow(F.y, 0.55); // how fast the finger's tip is
    const float s = whole * (1.0 - 0.34 * loose * h.x * h.x);
    const float up = fast * tall * s, share = up / fast;
    // They come out of the thick places of the sheet.
    const float thick =
        dropNoiseTex.SampleLevel(dropNoiseSampler, float3(x * half_ * 0.27, up * 0.043, burst.out_.w * 0.27), 0.0).r;
    if (thick < 0.18 + 0.34 * F.z) return v;
    // Small ones are held back by the air and go with the wind. Those of one thread are much alike, or the air would
    // sort them apart.
    const float size = 0.0026 * exp(1.9 * pow(lerp(F.z, g.z, 0.35), 5.0)); // radius (m), 2.6 to 17 mm
    const float drag = clamp(0.0036 / size, 0.22, 1.5);
    const float2 f = flightOf(drag, t) + float2(kLip, 0.0);
    const float round_ = sqrt(saturate(1.0 - share)); // the slow water of the foot flies off to all sides
    const float aside =
        burst.wind.w * x + burst.launch.z + (0.26 + 0.30 * round_) * (G.x - 0.5) + 0.06 * loose * (h.y - 0.5);
    const float ahead = burst.launch.y * (0.55 + 0.45 * share) + (0.30 + 0.34 * round_) * (G.y + 0.5 * F.z - 0.75) +
                        0.06 * loose * (h.z - 0.5);
    const float3 speed = float3(aside * up, up, ahead * up);
    const float3 wind = burst.wind.xyz;
    const float3 q = float3(x * half_, 0.0, (h.z - 0.5) * (0.24 + 0.12 * burst.launch.w)) + speed * f.x +
                     wind * (t - f.x) - float3(0.0, f.y, 0.0);
    if (q.y < -0.4) return v;
    const float kept = exp(-drag * t);
    const float3 now_ = speed * kept + wind * (1.0 - kept) - float3(0.0, kGravity / drag * (1.0 - kept), 0.0);
    const float2 o = burst.out_.xy, b = float2(-o.y, o.x);
    const float3 P = burst.place.xyz + float3(b.x * q.x + o.x * q.z, q.y, b.y * q.x + o.y * q.z);
    const float3 V = float3(b.x * now_.x + o.x * now_.z, now_.y, b.y * now_.x + o.y * now_.z);
    const float4 head = mul(burst.viewProjStable, float4(P, 1.0));
    const float4 tail = mul(burst.viewProjStable, float4(P - V * burst.drops.y, 1.0));
    if (head.w < 0.15 || tail.w < 0.15) return v;
    const float2 pixels = 0.5 * burst.target.xy;
    const float2 h2 = head.xy / head.w, t2 = tail.xy / tail.w;
    float2 run = (h2 - t2) * pixels;
    const float length_ = length(run);
    run = length_ > 1e-3 ? run / length_ : float2(0.0, 1.0);
    const float radius = size * burst.view.y / head.w; // pixels
    const float shown = max(radius, 0.45);
    // A burst throws millions: each one drawn stands for the small ones around it. Thinner than a pixel they are
    // fainter, by the area they cover, never thinner: from afar they are a veil with a grain in it, not snow. A streak
    // spreads the light of its drop.
    const float thin = min(radius / shown, 1.0), many = lerp(burst.drops.w, 1.0, saturate(150.0 * (size - 0.004)));
    const float faint = min(thin * thin * many, 1.0) * (2.0 * shown / (2.0 * shown + length_) * 0.45 + 0.55);
    const float2 c = float2(vid & 1u ? 1.0 : -1.0, vid & 2u ? 1.0 : -1.0);
    const float2 side = float2(-run.y, run.x);
    const float2 offset = side * (c.x * (shown + 0.5)) + run * (c.y * (0.5 * length_ + shown + 0.5));
    const float2 middle = 0.5 * (h2 + t2);
    v.position = float4(middle + offset / pixels, head.z / head.w, 1.0);
    v.at = c;
    // A drop gathers the light of all that stands around it: the sky, and the sun from behind it.
    const float3 sight = normalize(P - quenchFrame.cameraPos.xyz);
    const float cosine = dot(sight, quenchFrame.sunDir.xyz);
    const float3 sun = quenchFrame.sunColor.rgb * quenchFrame.sunDir.w;
    const float3 light =
        burst.drops.z * (sun * (0.55 / QUENCH_PI + 0.5 * phaseHG(cosine, 0.75)) + quenchFrame.skyAmbient.rgb * 0.95);
    const float4 fog = fogAt(P, quenchFrame.cameraPos.xyz);
    // The spray around it spreads and is soon gone, a large drop stays what it is.
    const float spread = lerp(1.0 / (1.0 + 4.0 * t * t), 1.0, saturate((size - 0.0035) * 220.0));
    const float cover =
        saturate(0.95 * faint) * spread * (0.16 + 0.84 * h.y * h.y) * burst.high.w * smoothstep(-0.4, -0.1, q.y);
    v.color = float4(light * (1.0 - fog.a) + fog.rgb * fog.a, cover);
    return v;
}
#endif

#if defined(QUENCH_ENTRY_surf_drop_fs)
Texture2D<float> dropDepthTex : QUENCH_TEXTURE(0);
SamplerState dropDepthSampler : QUENCH_SAMPLER(0);

float4 surf_drop_fs(DropVaryings i) : SV_Target0 {
    if (dropDepthTex.SampleLevel(dropDepthSampler, i.position.xy * burst.target.zw, 0.0) > i.position.z) discard;
    const float2 d = i.at;
    const float cover = i.color.a * smoothstep(1.0, 0.35, dot(d, d));
    return float4(i.color.rgb * cover, cover);
}
#endif
