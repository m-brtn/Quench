// The water that a blow throws into the air (Scene::burstWater; docs/water.md, "Surf on rocks and walls"): a crest that
// strikes a rock or a wall. Drawn after TAA and upscaling over the image, against the depth of the scene.
//
// Nothing is stepped. Every drop flew off at one moment with one velocity, so a place in the air belongs, at a given time,
// to the one velocity that brings water there by now: with a drag of k, after t seconds, a drop thrown with v has flown
// v (1 - exp(-k t)) / k and fallen g / k (t - (1 - exp(-k t)) / k). The sheet's shape and its threads are laid down in
// those velocities. So they open with the sheet, tear as it grows, and fall back with it.
//
//   surf_burst_vs/fs: the sheet and its mist, a march through the burst's box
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

// The share of its first speed that water keeps over a flight of t seconds, as a way (s), and how far it has fallen (m).
float2 flightOf(float drag, float t) {
    const float flown = (1.0 - exp(-drag * t)) / drag;
    return float2(flown, kGravity / drag * max(t - flown, 0.0));
}

// The line does not spring at once: the crest runs along it, from one end to the other.
float startOf(float x) { return burst.air.w * (0.5 + 0.5 * x); }

// How fast the water at x (-1..1 on the line) is at its fastest: fingers of unequal height, and little at the ends.
float tallAt(Texture3D<float4> noise, SamplerState s, float x) {
    const float at = x * burst.out_.z;
    const float broad = noise.SampleLevel(s, float3(at * 0.085, burst.out_.w * 0.137, 0.31), 0.0).r;
    const float fine = noise.SampleLevel(s, float3(at * 0.36, burst.out_.w * 0.093, 0.77), 0.0).r;
    return min(0.30 + 0.48 * broad + 0.42 * fine * fine, 1.0) * pow(saturate(1.0 - x * x), 0.35) + 0.02;
}

// How wide the sheet is across, as a speed (m/s), at a share `s` of its greatest.
float widthAt(float s) { return burst.launch.x * (0.045 + 0.085 * s); }

#if defined(QUENCH_ENTRY_surf_burst_vs)
struct BurstVaryings {
    float4 position : SV_Position;
};

BurstVaryings surf_burst_vs(uint vid : SV_VertexID) {
    // The box from within: its far faces, so that an eye inside it sees it too.
    static const uint kCorners[36] = {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 4, 5, 0, 5, 1,
                                      2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
    const uint c = kCorners[vid];
    const float3 q = lerp(burst.low.xyz, burst.high.xyz, float3(float(c & 1u), float((c >> 1) & 1u), float((c >> 2) & 1u)));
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

// How much light the water at a place takes per metre: x: the sheet, y: the mist. `near`: 1 where the pixel resolves the
// clots in it, 0 where only their mean counts; `fine` false leaves the smaller ones out (the way to the sun).
float2 waterAt(float3 q, float near, bool fine) {
    const float half_ = burst.out_.z, fast = burst.launch.x;
    float2 o = float2(0.0, 0.0);
    // The mist: what the blow tore so fine that the air stops it. It hangs over the place, sinks and goes with the wind.
    [branch] if (burst.air.z > 0.0 && burst.place.w > 0.12) {
        const float t = burst.place.w;
        const float2 f = flightOf(burst.air.y, t);
        const float top = max(0.62 * fast * f.x - 0.35 * max(t - 0.5, 0.0), 0.0) + 0.35;
        const float3 p = q - burst.wind.xyz * max(t - f.x, 0.0);
        const float deep = 0.35 + 0.11 * fast * f.x + 0.35 * sqrt(t);
        const float lean = burst.launch.y * 0.6 * fast * f.x * 0.5;
        const float x = abs(p.x) / (half_ + 0.5 * deep);
        const float d = (p.z - lean) / deep;
        const float h = p.y / top;
        const float body = exp(-d * d) * (1.0 - smoothstep(0.45, 1.15, x)) * smoothstep(-0.1, 0.15, h) *
                           (1.0 - smoothstep(0.25, 1.25, h));
        [branch] if (body > 0.002) {
            // Drawn out by the wind, and torn in small.
            const float3 at = p * float3(0.15, 0.12, 0.15) + float3(burst.out_.w * 0.17, -0.07 * t, 0.0);
            const float broad = noiseTex.SampleLevel(noiseSampler, at, 0.0).r;
            const float torn = noiseTex.SampleLevel(noiseSampler, at * 3.1 + float3(0.31, 0.02 * t, 0.17), 0.0).g;
            const float shreds = noiseTex.SampleLevel(noiseSampler, at * 7.3 + float3(0.11, 0.05 * t, 0.57), 0.0).g;
            o.y = burst.air.z * body * smoothstep(0.44, 0.98, 0.48 * broad + 0.30 * torn + 0.22 * shreds) * 1.1 *
                  exp(-0.9 * t) * smoothstep(0.12, 0.8, t);
        }
    }
    // The sheet. Which velocity brings water here by now?
    const float along0 = q.x / half_;
    const float t = burst.place.w - startOf(clamp(along0, -1.0, 1.0));
    [branch] if (t > 0.015) {
        const float2 f = flightOf(burst.air.x, t);
        const float3 blown = burst.wind.xyz * (0.35 * (t - f.x));
        const float up = (q.y - blown.y + f.y) / f.x;
        const float fan = burst.wind.w * max(up, 0.0) * f.x / half_;
        const float x = (q.x - blown.x - burst.launch.z * up * f.x) / (half_ * (1.0 + fan));
        [branch] if (up > 0.0 && abs(x) < 1.0) {
            const float tall = max(tallAt(noiseTex, noiseSampler, x), 0.05);
            const float s = up / (fast * tall);
            [branch] if (s < 1.1) {
                const float share = up / fast;
                const float middle = burst.launch.y * up * (0.55 + 0.45 * share);
                const float width = 0.12 + 0.06 * burst.launch.w + widthAt(share) * f.x;
                const float a = (q.z - blown.z - middle * f.x) / width;
                [branch] if (abs(a) < 2.3) {
                    // Most of the water is slow: a dense foot, and ever less toward the tips. It starts in lumps and ends
                    // in drops, which take more light.
                    const float mass = burst.launch.w * (0.16 + 2.3 * (1.0 - s) * (1.0 - s)) / (fast * f.x * (1.0 + fan));
                    const float thick = (55.0 + 75.0 * saturate(t)) * mass * exp(-a * a) / width;
                    // Fingers that lean apart, and lumps in them that are round when the sheet stands at its height.
                    const float side = x * half_;
                    const float bend = noiseTex.SampleLevel(noiseSampler, float3(side * 0.09, burst.out_.w * 0.13, 0.016 * up), 0.0).g - 0.5;
                    const float3 lane = float3(side + 0.9 * bend * (0.3 + share), up * 0.5, a * 0.30 + burst.out_.w);
                    const float broad = noiseTex.SampleLevel(noiseSampler, lane * float3(0.27, 0.11, 0.2), 0.0).r;
                    float torn = broad;
                    [branch] if (fine && near > 0.0) {
                        const float lumps = noiseTex.SampleLevel(noiseSampler, lane * float3(0.56, 0.50, 0.6) + 0.37, 0.0).g;
                        const float clots = noiseTex.SampleLevel(noiseSampler, lane * float3(1.03, 1.55, 1.1) + 0.71, 0.0).r;
                        torn = lerp(torn, 0.42 * broad + 0.33 * lumps + 0.25 * clots, near);
                    }
                    // It tears from the tips down, and all of it as it gets thin.
                    const float holds = 0.26 + 0.34 * s + 0.20 * saturate(t - 0.15);
                    o.x = thick * smoothstep(holds, holds + 0.30, torn) * (1.0 - smoothstep(0.12, 0.74, s));
                }
            }
        }
    }
    return o;
}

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
    const float solid = burst.view.x / max(depthTex.SampleLevel(depthSampler, uv, 0.0), 1e-7) /
                        max(dot(sight, quenchFrame.cameraFwd.xyz), 1e-3);
    const float start = max(max(max(near3.x, near3.y), near3.z), burst.view.x * 2.0);
    const float end = min(min(min(far3.x, far3.y), far3.z), solid);
    if (end <= start) discard;

    const float pixel = start / burst.view.y; // m
    const float near = saturate(1.35 - 5.0 * pixel);
    const int steps = int(burst.low.w);
    const float step_ = (end - start) / float(steps);
    const float3 L = quenchFrame.sunDir.xyz;
    const float3 toSun = float3(dot(L.xz, a), L.y, dot(L.xz, o));
    const float3 sunlight = quenchFrame.sunColor.rgb * quenchFrame.sunDir.w;
    const float cosine = dot(sight, L);
    const float forward = 0.55 * phaseHG(cosine, 0.72) + 0.45 * phaseHG(cosine, 0.1);
    const float reach = 0.3 + 0.03 * burst.launch.x * min(burst.place.w, 1.0);

    float left = 1.0, lit = 0.0, sky = 0.0, where = 0.0, weight = 0.0, sheen = 0.0;
    float shade = 1.0;
    for (int k = 0; k < steps; ++k) {
        const float s = start + (float(k) + 0.5) * step_;
        const float3 q = eye + way * s;
        const float2 water = waterAt(q, near, true);
        const float takes = (water.x + water.y) * burst.high.w;
        [branch] if (takes > 1e-3) {
            const float stays = exp(-takes * step_);
            const float here = left * (1.0 - stays);
            // The way to the sun through the sheet, and the sky over it.
            float deep = 0.0;
            [branch] if (here > 0.004) {
                deep = waterAt(q + toSun * 0.09, near, true).x * 0.18 + waterAt(q + toSun * 0.32, near, true).x * 0.30 +
                       waterAt(q + toSun * (0.5 + reach), near, false).x * reach;
                deep = min(deep * burst.high.w, 24.0);
            }
            const float open = 0.72 * exp(-0.62 * deep) + 0.28 * exp(-0.07 * deep);
            lit += here * open;
            sheen += here * exp(-1.1 * deep);
            sky += here * (0.52 + 0.48 * exp(-0.45 * deep)) * (0.72 + 0.28 * saturate(q.y / max(burst.high.y, 0.5)));
            where += here * s;
            weight += here;
            left *= stays;
            if (left < 0.02) break;
        }
    }
    if (weight < 0.004) discard;
    where /= weight;
    const float3 P = camera + sight * where;
    shade = shadowFactor(burstShadowMap, burstShadowSampler, P, float3(0, 1, 0), 1);
    [branch] if (quenchFrame.cloudShadow.w > 0.0) shade *= quenchCloudShadow(burstWeatherMaps, burstWeatherSampler, P);
    // As white as the foam on the sea beside it, whose light is that of a rough white face.
    const float3 sun = sunlight * shade;
    float3 color = burst.drops.z * (sun * (lit * 0.92 / QUENCH_PI + sheen * 0.55 * forward) + quenchFrame.skyAmbient.rgb * sky);
    const float4 fog = fogAt(P, camera);
    const float cover = 1.0 - left;
    color = color * (1.0 - fog.a) + fog.rgb * (fog.a * cover);
    return float4(color, cover);
}
#endif

#if defined(QUENCH_ENTRY_surf_drop_vs) || defined(QUENCH_ENTRY_surf_drop_fs)
struct DropVaryings {
    float4 position : SV_Position;
    float2 at : TEXCOORD0;     // -1..1 across and along the streak
    float4 color : TEXCOORD1;  // the light of it, a: how much of the image it hides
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
    const float x = clamp(2.0 * F.x - 1.0 + 0.05 * (h.y - 0.5) / half_, -1.0, 1.0);
    const float t = burst.place.w - startOf(x) - 0.03 * h.x;
    if (t < 0.02) return v;
    const float tall = tallAt(dropNoiseTex, dropNoiseSampler, x);
    const float whole = 0.34 + 0.92 * pow(F.y, 0.55); // how fast the finger's tip is
    const float s = whole * (1.0 - 0.34 * h.x * h.x);
    const float up = fast * tall * s, share = up / fast;
    // They come out of the thick places of the sheet.
    const float thick = dropNoiseTex.SampleLevel(dropNoiseSampler, float3(x * half_ * 0.27, up * 0.043, burst.out_.w * 0.27), 0.0).r;
    if (thick < 0.18 + 0.34 * G.z) return v;
    // Small ones are held back by the air and go with the wind.
    const float size = 0.0028 * exp(1.35 * g.z * g.z * g.z * g.z); // radius (m)
    const float drag = clamp(0.0036 / size, 0.22, 1.5);
    const float2 f = flightOf(drag, t);
    const float round_ = sqrt(saturate(1.0 - share)); // the slow water of the foot flies off to all sides
    const float aside = burst.wind.w * x + burst.launch.z + (0.26 + 0.30 * round_) * (G.x - 0.5) + 0.05 * (h.y - 0.5);
    const float ahead = burst.launch.y * (0.55 + 0.45 * share) + (0.30 + 0.34 * round_) * (G.y + 0.5 * F.z - 0.75) + 0.05 * (h.z - 0.5);
    const float3 speed = float3(aside * up, up, ahead * up);
    const float3 wind = burst.wind.xyz;
    const float3 q = float3(x * half_, 0.0, (h.z - 0.5) * (0.24 + 0.12 * burst.launch.w)) + speed * f.x + wind * (t - f.x) -
                     float3(0.0, f.y, 0.0);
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
    // Thinner than a pixel it is fainter, never thinner; and a streak spreads the light of its drop.
    // A burst throws millions: each one drawn stands for the spray around it, until it is some pixels wide itself.
    const float thin = min(radius / shown, 1.0);
    const float faint = min(thin * burst.drops.w, 1.0) * (2.0 * shown / (2.0 * shown + length_) * 0.45 + 0.55);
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
    const float3 light = burst.drops.z * (sun * (0.55 / QUENCH_PI + 0.5 * phaseHG(cosine, 0.75)) + quenchFrame.skyAmbient.rgb * 0.95);
    const float4 fog = fogAt(P, quenchFrame.cameraPos.xyz);
    // The spray around it spreads and is soon gone, a large drop stays what it is.
    const float spread = lerp(1.0 / (1.0 + 1.6 * t * t), 1.0, saturate(radius / 1.2));
    const float cover = saturate(0.95 * faint) * spread * (0.22 + 0.78 * h.y * h.y) * burst.high.w * smoothstep(-0.4, -0.1, q.y);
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
