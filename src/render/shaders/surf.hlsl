// The water that a blow throws into the air (Scene::burstWater; docs/water.md, "Surf on rocks and walls"): a crest that
// strikes a rock or a wall. Drawn after TAA and upscaling over the image, against the depth of the scene.
//
// Thrown water is no cloud: it goes up in tongues. Each has a foot on the struck line, a way, a speed and a width of its
// own, one stands highest and the others fall off to both sides of it, and between them the crest only slops. Each tongue is
// a card, some dozen to two dozen of them a burst. Its picture comes from a sheet that is made once, drop by drop
// (Surf.cpp): what games do with the frames of a simulation, but without frames. A tile of the sheet holds the velocities
// of a tongue's water. With a drag of k a drop thrown with v has flown v (1 - exp(-k t)) / k after t seconds and
// fallen g / k (t - (1 - exp(-k t)) / k). Only the first of these depends on the drop, and by v alone. So a tile that grows
// with (1 - exp(-k t)) / k and sinks by the fall moves every drop on its own true path. Nothing is stored or stepped, and
// nothing comes or goes in the air: the water flies until it is under the sea or behind a stone, where the depth hides it.
//
//   surf_card_vs: a tongue's card, turned about its way to the eye (6 vertices each)
//   surf_card_fs: its water, lit by the sun and its shadows, the clouds' shadow, the sky and the haze
//
// Bindings: vertex and fragment uniform slot 0 FrameUniforms, 1 SurfUniforms. Fragment samplers 0: the depth, 1: the
// sheet, 2: the sun's shadow maps, 3: the weather's maps.

#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"

#include "SurfUniforms.h"

cbuffer SurfBlock : QUENCH_UNIFORM(1) {
    SurfUniforms burst;
};

static const float kGravity = 9.81;
// The sheet (Surf.cpp, SurfRenderer::Sheet has the same numbers).
static const float2 kTiles = float2(6.0, 4.0), kTile = float2(128.0, 256.0);
static const float kGrainCells = 24.0, kGrainTexels = 256.0;
static const float kLow = 0.06, kTop = 1.10; // what a tile holds under the foot and up to over the tip, of a tongue's height
static const float kDropFirst = 0.0150, kDropStep = 1.640; // the radius of the drops in the first row, and how much finer the next is

struct CardVaryings {
    float4 position : SV_Position;
    float4 at : TEXCOORD0;                   // xy: the place in the tile (0..1), z: how far ahead of the eye (m), w: up the tongue (0..1)
    float3 world : TEXCOORD1;
    nointerpolation float4 tile : TEXCOORD2; // x: the tongue in the sheet, y: the row, z: what has gone of the water, w: how much wider it is than its tile, under 0 mirrored
    nointerpolation float4 sun : TEXCOORD3;  // xyz: across the card, up it and out of it, w: how often the grain repeats over its height
};

#if defined(QUENCH_ENTRY_surf_card_vs)
// Four numbers from 0 to 1 that belong to a card.
float4 chance(uint n) {
    uint4 v = uint4(n, n ^ 0x5bd1e995u, n * 3u + 7u, uint(burst.out_.w * 64.0 + 0.5)) * 1664525u + 1013904223u;
    v.x += v.y * v.w;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v.w += v.y * v.z;
    v ^= v >> 16u;
    v.x += v.y * v.w;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v.w += v.y * v.z;
    return float4(v >> 8u) * (1.0 / 16777216.0);
}

CardVaryings surf_card_vs(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    CardVaryings v;
    v.position = float4(0.0, 0.0, -2.0, 1.0);
    v.at = 0.0;
    v.world = 0.0;
    v.tile = 0.0;
    v.sun = 0.0;
    const float time = burst.place.w, life = burst.fan.z, half_ = burst.out_.z, drag = burst.launch.y;
    const float2 o = burst.out_.xy;
    const float3 eye = quenchFrame.cameraPos.xyz;
    // The cards come from the back of the fan to its front, as the eye sees them.
    const uint count = uint(burst.cards.x + 0.5), slops = count - uint(burst.look.z + 0.5);
    const uint n = dot(eye.xz - burst.place.xz, o) >= 0.0 ? iid : count - 1u - iid;
    const uint before = n * slops / count;
    const bool low = (n + 1u) * slops / count > before;
    const float4 a = chance(n * 7919u + 104729u), b = chance(n * 6007u + 224737u), blow = chance(31337u);

    // All along the line, in no order and at no even distance, which looked like teeth.
    const float from = 1.9 * (frac((low ? float(before) * 0.6180340 : float(n - before) * 0.6180340) + blow.z + 0.16 * (b.w - 0.5)) - 0.5);
    // Where the crest strikes hardest, and how far to both sides of it the water still goes up.
    // What only slops up between the stones is a torn fringe of drops with hardly any body, no two tongues alike.
    const float hard = smoothstep(3.5, 9.0, burst.launch.x);
    const float off = (from - 0.9 * (blow.x - 0.5)) / (lerp(0.45, 0.85, blow.y) * lerp(1.5, 1.0, hard));
    const float speed = burst.launch.x * (low ? lerp(0.24, 0.50, a.y) * (1.0 - 0.5 * smoothstep(0.5, 1.0, abs(from)))
                                              : lerp(0.40, 0.94, exp(-off * off)) * lerp(lerp(0.40, 0.72, hard), 1.0, a.y));
    const float age = time - burst.launch.w * (0.5 + 0.5 * from) - (low ? 0.0 : 0.10 * life * b.y * b.y);
    if (age <= 0.0) return v;
    const float flown = (1.0 - exp(-drag * age)) / drag, fallen = kGravity / drag * max(age - flown, 0.0);
    // It comes out of the sea as if it had flown from a line some way down.
    const float grown = speed * (flown + burst.fan.w / burst.launch.x);

    const float angle = burst.fan.x - burst.fan.y * (1.8 * (float(n) + 0.5) / float(count) - 0.9);
    const float aside = low ? 1.1 * (a.z - 0.5) + 0.4 * from : 0.75 * (a.z - 0.5) + 0.35 * from;
    const float3 axis = normalize(float3(aside + burst.launch.z, sin(angle), cos(angle)));
    // Before a wall the air stands, so the wind moves it only a little. With the whole wind the burst slid aside in one piece.
    const float3 foot = float3(from * half_, -fallen, 0.0) -
                        burst.fan.w * float3(0.0, sin(burst.fan.x), cos(burst.fan.x)) + burst.wind.xyz * (0.08 * (age - flown));
    if (foot.y + axis.y * grown * kTop < burst.look.w) return v;
    const float3 P = burst.place.xyz + float3(-o.y * foot.x + o.x * foot.z, foot.y, o.x * foot.x + o.y * foot.z);
    const float3 way = float3(-o.y * axis.x + o.x * axis.z, axis.y, o.x * axis.x + o.y * axis.z);

    // Turned about its way to the eye. Where it flies at the eye it lies back a little, or it would be seen from its edge.
    const float3 toEye = normalize(eye - (P + way * (0.5 * grown)));
    const float along = dot(way, toEye);
    const float3 across = way - toEye * along;
    const float seen = max(length(across), 1e-3);
    const float3 up = across / seen * max(seen, 0.55) + toEye * along, right = normalize(cross(up, toEye) + float3(1e-5, 0.0, 0.0));

    const float2 corner = float2(vid == 1u || vid == 2u || vid == 4u ? 1.0 : 0.0, vid == 2u || vid == 4u || vid == 5u ? 1.0 : 0.0);
    const float wide = (low ? lerp(1.3, 1.9, b.x) : lerp(0.95, 1.40, b.x)) * 0.5 * (kLow + kTop);
    const float climbs = lerp(-kLow, kTop, corner.y);
    const float3 world = P + up * (grown * climbs) + right * (grown * wide * (corner.x - 0.5));
    v.position = mul(burst.viewProjStable, float4(world, 1.0));
    const float ahead = dot(world - eye, quenchFrame.cameraFwd.xyz);
    v.at = float4(corner.x, 1.0 - corner.y, ahead, climbs);
    v.world = world;
    // The more the tongue has grown the finer its drops are beside it.
    const float row = log2(kDropFirst * max(grown, 1e-3) / burst.look.y) / log2(kDropStep);
    v.tile = float4(floor(b.w * 5.999), clamp(row, 0.0, kTiles.y - 1.0), 1.0 - lerp(0.58, 1.0, hard) * (1.0 - 0.85 * smoothstep(0.50, 1.20, age / life)), (b.z < 0.5 ? 1.0 : -1.0) * wide / (0.5 * (kLow + kTop)));
    const float3 L = quenchFrame.sunDir.xyz;
    v.sun = float4(dot(L, right), dot(L, normalize(up - toEye * dot(up, toEye))), dot(L, toEye),
                   grown * (kLow + kTop) / (kGrainCells * 1.1 * burst.look.y));
    return v;
}
#endif

#if defined(QUENCH_ENTRY_surf_card_fs)
#include "quench/Clouds.hlsli"
#include "quench/Fog.hlsli"
#include "quench/Shadows.hlsli"

Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture2D<float4> sheetTex : QUENCH_TEXTURE(1);
SamplerState sheetSampler : QUENCH_SAMPLER(1);
Texture2DArray<float> sunMap : QUENCH_TEXTURE(2);
SamplerState sunMapSampler : QUENCH_SAMPLER(2);
Texture2D<float4> weatherMaps : QUENCH_TEXTURE(3);
SamplerState weatherSampler : QUENCH_SAMPLER(3);
Texture2D<float> grainTex : QUENCH_TEXTURE(4);
SamplerState grainSampler : QUENCH_SAMPLER(4);

// The grain at a place of a tile, 0..1. It sits still in the tile, so it flies with the water. It repeats twice as often whenever the
// tongue has grown to twice its size, and never so often that a drop is under two pixels. `finer`: how many times twice as fine the
// drops really are.
float grainAt(float2 at, float often, float across, float texels, out float finer) {
    const float seen = log2(kTile.y / (3.4 * kGrainCells * max(texels, 1e-4))), octave = clamp(min(log2(often), seen), -2.0, 9.0);
    finer = max(log2(often) - seen, 0.0);
    const float whole = floor(octave), part = octave - whole;
    // Each octave has a shift of its own, the same whether it comes or goes: with another the drops jumped as one took over.
    const float2 uv = at * float2(0.5 * across, 1.0) * exp2(whole);
    const float level = log2(max(texels * exp2(whole) * kGrainTexels / kTile.y, 1e-4));
    return lerp(grainTex.SampleLevel(grainSampler, uv + 0.37 * whole, max(level, 0.0)),
                grainTex.SampleLevel(grainSampler, uv * 2.0 + 0.37 * (whole + 1.0), max(level + 1.0, 0.0)), part);
}

struct CardOut {
    float4 image : SV_Target0;
    float4 open : SV_Target1; // takes from what the image shows of the scene (SurfRenderer::open)
};

CardOut surf_card_fs(CardVaryings v) {
    const float2 at = float2(v.tile.w > 0.0 ? v.at.x : 1.0 - v.at.x, v.at.y);
    const float2 dx = ddx(v.at.xy) * kTile, dy = ddy(v.at.xy) * kTile;
    // Sharper than smooth: the drops stay as fine as a pixel. From afar the more so, or the burst is a blurred ball there.
    const float wide = 0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-6)), level = clamp(wide - lerp(0.6, 1.3, saturate(0.4 * wide + 0.4)), 0.0, 4.0);
    const float2 rim = 0.5 * exp2(ceil(level)) / kTile, in_ = clamp(at, rim, 1.0 - rim);
    const float row = floor(v.tile.y), next = min(row + 1.0, kTiles.y - 1.0);
    const float4 water = lerp(sheetTex.SampleLevel(sheetSampler, (float2(v.tile.x, row) + in_) / kTiles, level),
                              sheetTex.SampleLevel(sheetSampler, (float2(v.tile.x, next) + in_) / kTiles, level), v.tile.y - row);
    // As it falls the air takes it apart. Less of it lies over the grain then, so its drops shrink, they do not fade. (Cut off
    // at a level of its own it drew together into white threads.)
    float white = water.r * (1.0 - v.tile.z);
    [branch] if (white < 4e-3) discard;
    // Its rim breaks into drops. What lies over the grain there is white, the rest a thin
    // spray, the more so the finer the drops are beside a pixel.
    float finer;
    const float fine = grainAt(at, v.sun.w, abs(v.tile.w), exp2(wide), finer);
    white = lerp(smoothstep(-0.12, 0.12, white - 1.0 + fine * 0.94 + 0.01), 1.0 - pow(1.0 - white, 1.0 + 0.8 * saturate(0.4 * finer)),
                 lerp(0.08, 0.50, saturate(0.4 * finer)));
    // The farther of this place and the one over it: the image's edges are smooth, the depth's are not, and along the top of a
    // wave a dark line of what is behind stood between the sea and the water over it.
    const float2 uv = v.position.xy * burst.target.zw;
    const float scene = burst.view.x / max(min(depthTex.SampleLevel(depthSampler, uv, 0.0),
                                               depthTex.SampleLevel(depthSampler, uv, 0.0, int2(0, -1))), 1e-7);
    white *= saturate((scene - v.at.z) / 0.16 + 0.5) * smoothstep(0.4, 1.4, v.at.z);
    [branch] if (white < 4e-3) discard;

    float3 face = float3((2.0 * water.g - 1.0) * sign(v.tile.w), 2.0 * water.b - 1.0, 0.0);
    face.z = sqrt(saturate(1.0 - dot(face.xy, face.xy)));
    const float3 sight = normalize(v.world - quenchFrame.cameraPos.xyz);
    // The foot of it lies in the shade of the rest. Against the sun its thin places glow and what is thick is dark.
    const float foot = smoothstep(0.0, 0.5, v.at.w), sunny = smoothstep(-0.35, 1.15, dot(face, v.sun.xyz)) * lerp(0.65, 1.0, foot);
    const float through = smoothstep(0.2, 0.9, dot(sight, quenchFrame.sunDir.xyz));
    const float light = lerp(lerp(0.08, 1.05, sunny), 0.28 + 0.80 * (1.0 - water.r), through) * lerp(0.22, 1.0, water.a);
    const float open = lerp(0.50, 1.0, 0.5 + 0.5 * face.y) * lerp(0.35, 1.0, water.a) * lerp(0.75, 1.0, foot);
    float shown = quenchFrame.sunDir.w * shadowFactor(sunMap, sunMapSampler, v.world, float3(0.0, 1.0, 0.0), 1);
    // What is white all round it keeps some of the light even in a cleft between stones.
    shown = lerp(0.30 * quenchFrame.sunDir.w, 1.0, shown);
    [branch] if (quenchFrame.cloudShadow.w > 0.0) shown *= quenchCloudShadow(weatherMaps, weatherSampler, v.world);
    const float3 color = burst.look.x * float3(0.985, 1.0, 1.01) *
                         (quenchFrame.sunColor.rgb * (shown * light / QUENCH_PI) + quenchFrame.skyAmbient.rgb * open);
    const float4 fog = fogAt(v.world, quenchFrame.cameraPos.xyz);
    CardOut o;
    o.image = float4((color * (1.0 - fog.a) + fog.rgb * fog.a) * white, white);
    o.open = float4(0.0, 0.0, 0.0, white);
    return o;
}
#endif
