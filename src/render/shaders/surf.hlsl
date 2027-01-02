// The water that a blow throws into the air (Scene::burstWater; docs/water.md, "Surf on rocks and walls"): a crest that
// strikes a rock or a wall. Drawn after TAA and upscaling over the image, against the depth of the scene.
//
// Thrown water is no cloud: it goes up in tongues. Each has a foot on the struck line, a way, a speed and a width of its
// own, one stands highest and the others fall off to both sides of it, and between them the crest only slops. Each tongue is
// a card, some dozen to two dozen of them a burst. What moves on a card are velocities: with a drag of k a drop thrown with
// v has flown v (1 - exp(-k t)) / k after t seconds and fallen g / k (t - (1 - exp(-k t)) / k). Only the first of these
// depends on the drop, and by v alone. So a card that grows with (1 - exp(-k t)) / k and sinks by the fall moves every
// place on it along the true path of the water there.
//
// No picture is drawn larger with it. A picture that grows with the tongue loses its detail and becomes a blurred little cloud.
// A sheet that is made once (Surf.cpp) only tells where a tongue has water and how it is lit. What one sees are single
// drops, worked out at each pixel: each has its place on the card, and a width in metres that stays. Close together at
// the stone they are one white body, and as the tongue grows they part, more and more of them, with edges as sharp as a
// pixel at every distance. Nothing is stored or stepped, and nothing comes or goes in the air: the water flies until it is
// under the sea or behind a stone, where the depth hides it.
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
static const float kTiles = 6.0;
static const float2 kTile = float2(128.0, 256.0);
static const float kLow = 0.06, kTop = 1.10; // what a tile holds under the foot and up to over the tip, of a tongue's height

struct CardVaryings {
    float4 position : SV_Position;
    float4 at : TEXCOORD0;                   // xy: the place in the tile (0..1), z: how far ahead of the eye (m), w: up the tongue (0..1)
    float3 world : TEXCOORD1;
    nointerpolation float4 tile : TEXCOORD2; // x: the tongue in the sheet, y: how much of its water there is, z: how wide the card is to its height at the top of the flight, w: 1 or -1 mirrored
    nointerpolation float4 sun : TEXCOORD3;  // xyz: across the card, up it and out of it, w: how far the tongue is torn, 0 to 1
    nointerpolation float4 drops : TEXCOORD4; // x: the finest drops' cells over the card's height, y: their radius in such cells now, z: that radius (m), w: a number of the tongue's own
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
    v.drops = 0.0;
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
    const float speed = burst.launch.x * (low ? lerp(0.20, 0.66, a.y * a.y * a.y) * (1.0 - 0.5 * smoothstep(0.5, 1.0, abs(from)))
                                              : lerp(0.40, 0.94, exp(-off * off)) * lerp(lerp(0.40, 0.72, hard), 1.0, a.y) *
                                                    (1.0 - 0.5 * smoothstep(0.35, 1.0, abs(from))));
    const float age = time - burst.launch.w * (0.5 + 0.5 * from) - (low ? 0.16 * b.y : 0.10 * b.y * b.y) * life;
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
    // It leaves from a piece of the line, not from a point: from one the tongues came up as a row of posts.
    const float peak = speed * (burst.cards.y + burst.fan.w / burst.launch.x), base = (low ? 0.6 : 0.4) * peak;
    const float wide = (low ? lerp(1.0, 2.0, b.x) : lerp(0.95, 1.40, b.x)) * 0.5 * (kLow + kTop) * peak / (peak + base);
    const float climbs = lerp(-kLow, kTop, corner.y);
    const float3 world = P + up * (grown * climbs) + right * ((grown + base) * wide * (corner.x - 0.5));
    v.position = mul(burst.viewProjStable, float4(world, 1.0));
    const float ahead = dot(world - eye, quenchFrame.cameraFwd.xyz);
    v.at = float4(corner.x, 1.0 - corner.y, ahead, climbs);
    v.world = world;
    v.tile = float4(floor(b.w * (kTiles - 0.001)), lerp(0.58, 1.0, hard), (peak + base) * wide / (peak * (kLow + kTop)), b.z < 0.5 ? 1.0 : -1.0);
    const float3 L = quenchFrame.sunDir.xyz;
    v.sun = float4(dot(L, right), dot(L, normalize(up - toEye * dot(up, toEye))), dot(L, toEye),
                   smoothstep(0.18, 1.10, age / life));
    // How far apart the finest drops are at the top of the flight (m): what the burst's size asks for, and from afar no less
    // than the eye can part. From then on they only move apart. Their number is a power of two, so that it holds still while
    // the camera moves, and not all tongues change it at once.
    const float apart = max(2.0 * burst.look.y, 1.6 * max(dot(P - eye, quenchFrame.cameraFwd.xyz), 0.5) / burst.view.y);
    const float highest = peak * (kLow + kTop);
    // What hardly rises has no body: a few drops. With one it was a white knob on the edge of the wave.
    v.tile.y *= lerp(0.45, 1.0, smoothstep(0.4, 1.3, highest));
    const float cells = exp2(max(floor(log2(max(highest / apart, 1.0)) + 0.2 + 0.3 * (a.w - 0.5)), 2.0));
    // As it falls the air takes them apart: they get smaller, they do not fade.
    const float radius = 0.52 * apart * (1.0 - 0.50 * smoothstep(0.35, 1.0, age / life));
    v.drops = float4(cells, radius * cells / max(grown * (kLow + kTop), 1e-3), radius, float(n) + 64.0 * burst.out_.w);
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


uint scrambled(int2 c, uint seed) {
    uint h = (uint(c.x) * 0x8da6b343u) ^ (uint(c.y) * 0xd8163841u) ^ seed;
    h = (h ^ (h >> 15u)) * 0x2c1b3c6du;
    h = (h ^ (h >> 12u)) * 0x297a2d39u;
    return h ^ (h >> 15u);
}

// Smooth lumps of about a unit: how high (0..1), and how that rises along x and y.
float3 lumps(float2 at, uint seed) {
    const float2 first = floor(at), f = at - first, u = f * f * (3.0 - 2.0 * f), rises = 6.0 * f * (1.0 - f);
    const int2 c = int2(first);
    const float4 held = float4(scrambled(c, seed) & 65535u, scrambled(c + int2(1, 0), seed) & 65535u,
                               scrambled(c + int2(0, 1), seed) & 65535u, scrambled(c + int2(1, 1), seed) & 65535u) / 65535.0;
    return float3(lerp(lerp(held.x, held.y, u.x), lerp(held.z, held.w, u.x), u.y),
                  rises.x * lerp(held.y - held.x, held.w - held.z, u.y), rises.y * lerp(held.z - held.x, held.w - held.y, u.x));
}

// The drops of one size at a place, which is given in their cells: a height that is over 0.3 in them. `radius` in cells,
// `share` how many of the cells hold one. Drops that touch run into each other.
float dropsAt(float2 at, float radius, float share, uint seed) {
    const float2 first = floor(at - 0.5), in_ = at - first;
    const float near = min(1.5 * radius, 0.75);
    // As they part they also leave the even order of the cells.
    const float strays = clamp(2.0 - 2.0 * near, 0.5, 1.0);
    float sum = 0.0;
    [unroll] for (uint i = 0u; i < 4u; ++i) {
        const float2 cell = float2(i & 1u, i >> 1u);
        const uint h = scrambled(int2(first + cell), seed);
        // Many small ones and few large ones.
        const float own = float(h & 1023u) / 1023.0, size = float((h >> 10u) & 63u) / 63.0, big = near * lerp(0.42, 1.0, size * size * size);
        const float2 d = in_ - cell - 0.5 - strays * (float2((h >> 16u) & 255u, h >> 24u) / 255.0 - 0.5);
        const float k = own < share ? saturate(1.0 - dot(d, d) / (big * big)) : 0.0;
        sum += k * k;
    }
    return sum;
}

// How much of a pixel lies over the edge at 0.3 of a height, where the drops are `pixels` in radius.
float coverOf(float height, float pixels) {
    const float edge = 0.5 / max(pixels, 0.8), low = max(0.3 - edge, 0.03);
    return saturate((height - low) / (0.3 + edge - low));
}

struct CardOut {
    float4 image : SV_Target0;
    float4 open : SV_Target1; // takes from what the image shows of the scene (SurfRenderer::open)
};

CardOut surf_card_fs(CardVaryings v) {
    const float2 at = float2(v.tile.w > 0.0 ? v.at.x : 1.0 - v.at.x, v.at.y);
    const float2 dx = ddx(v.at.xy) * kTile, dy = ddy(v.at.xy) * kTile;
    const float level = clamp(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-6)), 0.0, 4.0);
    const float2 rim = 0.5 * exp2(ceil(level)) / kTile, in_ = clamp(at, rim, 1.0 - rim);
    const float4 water = sheetTex.SampleLevel(sheetSampler, float2((v.tile.x + in_.x) / kTiles, in_.y), level);
    [branch] if (water.r < 0.02) discard;
    // A few stray drops reach the end of the tile. Nothing may end there in a line.
    const float ends = smoothstep(0.0, 0.14, min(min(at.x, 1.0 - at.x), 1.5 * at.y));
    const float2 place = float2((v.at.x - 0.5) * v.tile.z, v.at.y) * v.drops.x + 64.0;
    const float pixels = v.drops.z * burst.view.y / max(v.at.z, 0.1);
    const uint seed = uint(v.drops.w * 64.0) * 0x9e3779b9u;
    // Nothing in water lies in rows: the grid of the drops is bent, by so little that they stay round.
    const float2 bent = place + 0.9 * float2(sin(0.17 * place.y + 2.3 * v.drops.w), sin(0.19 * place.x + 1.1 * v.drops.w));
    // One white body at first. It tears from its thin places inwards, in lumps, and what has come off it flies in flocks.
    const float2 turn = float2(0.80, 0.60);
    const float3 great = lumps(bent / 6.5, seed + 11u), little = lumps(float2(dot(bent, turn), dot(bent, float2(-turn.y, turn.x))) / 2.3, seed + 23u);
    float2 slope = 0.62 * great.yz + 0.38 * (turn * little.y + float2(-turn.y, turn.x) * little.z);
    const float torn = saturate(v.sun.w + 0.45 * v.at.w * smoothstep(0.0, 0.35, v.sun.w)), lump = 0.62 * great.x + 0.38 * little.x;
    const float body = water.r * lerp(0.1, 1.0, v.tile.y) + 0.9 * (lump - 0.5) - lerp(0.0, 1.15, torn) -
                       0.9 * (1.0 - ends * smoothstep(0.03, 0.36, water.r));
    const float flock = lerp(1.0, 0.06 + 1.5 * smoothstep(0.44, 0.68, lump), saturate(1.6 * torn));
    const float held = v.tile.y * smoothstep(0.05, 0.60, water.r) * ends * flock;
    // Drops of three sizes. The coarse ones are rare clots that shed drops and get smaller on their way, and none of them is so
    // large that a small burst is made of balls.
    float white = 0.0, highest = 0.0;
    [unroll] for (int size = 0; size < 3; ++size) {
        const float times = float(1 << size), wider = size == 0 ? 1.0 : size == 1 ? lerp(0.80, 0.44, torn) : lerp(0.66, 0.22, torn), turned = 0.5 + 0.9 * float(size);
        const float2 way = float2(cos(turned), sin(turned));
        const float2 there = float2(dot(bent, way), dot(bent, float2(-way.y, way.x))) / times;
        const float share = held * (size == 0 ? 0.90 : size == 1 ? 0.26 : 0.07) * (size == 0 ? 1.0 : saturate((v.drops.x / times - 5.0) / 8.0));
        const float height = dropsAt(there, v.drops.y * wider, share, seed + uint(size) * 0xcb1ab31fu);
        white = max(white, coverOf(height, pixels * times * wider));
        highest = max(highest, height);
    }
    // The body's rim is as rough as the drops that leave it, and as sharp as a pixel.
    const float3 grit = lumps(float2(dot(bent, turn), dot(bent, float2(-turn.y, turn.x))) / 0.65 + 37.0, seed + 41u);
    const float solid = body + 0.40 * min(highest, 0.8) + 0.80 * (grit.x - 0.5) - 0.24;
    white = max(white, saturate(0.5 + solid / max(fwidth(solid), 0.02)));
    // The farther of this place and the one over it: the image's edges are smooth, the depth's are not, and along the top of a
    // wave a dark line of what is behind stood between the sea and the water over it.
    const float2 uv = v.position.xy * burst.target.zw;
    const float scene = burst.view.x / max(min(depthTex.SampleLevel(depthSampler, uv, 0.0),
                                               depthTex.SampleLevel(depthSampler, uv, 0.0, int2(0, -1))), 1e-7);
    white *= saturate((scene - v.at.z) / 0.16 + 0.5) * smoothstep(0.4, 1.4, v.at.z);
    [branch] if (white < 4e-3) discard;

    float3 face = float3((2.0 * water.g - 1.0) * v.tile.w, 2.0 * water.b - 1.0, 0.0);
    // Its lumps have a side to the light and one away from it.
    slope += 0.35 * (turn * grit.y + float2(-turn.y, turn.x) * grit.z);
    face.xy += float2(-slope.x, slope.y);
    face.xy /= max(length(face.xy), 1.0);
    face.z = sqrt(saturate(1.0 - dot(face.xy, face.xy)));
    const float3 sight = normalize(v.world - quenchFrame.cameraPos.xyz);
    // The foot of it lies in the shade of the rest. Against the sun its thin places glow and what is thick is dark.
    const float foot = smoothstep(0.0, 0.5, v.at.w), sunny = smoothstep(-0.35, 1.15, dot(face, v.sun.xyz)) * lerp(0.65, 1.0, foot);
    const float through = smoothstep(0.2, 0.9, dot(sight, quenchFrame.sunDir.xyz));
    const float light = lerp(lerp(0.08, 1.05, sunny), 0.28 + 0.80 * (1.0 - water.r), through) * lerp(0.22, 1.0, water.a);
    const float sky = lerp(0.50, 1.0, 0.5 + 0.5 * face.y) * lerp(0.35, 1.0, water.a) * lerp(0.75, 1.0, foot);
    float shown = quenchFrame.sunDir.w * shadowFactor(sunMap, sunMapSampler, v.world, float3(0.0, 1.0, 0.0), 1);
    // What is white all round it keeps some of the light even in a cleft between stones.
    shown = lerp(0.30 * quenchFrame.sunDir.w, 1.0, shown);
    [branch] if (quenchFrame.cloudShadow.w > 0.0) shown *= quenchCloudShadow(weatherMaps, weatherSampler, v.world);
    const float3 color = burst.look.x * float3(0.985, 1.0, 1.01) *
                         (quenchFrame.sunColor.rgb * (shown * light / QUENCH_PI) + quenchFrame.skyAmbient.rgb * sky);
    const float4 fog = fogAt(v.world, quenchFrame.cameraPos.xyz);
    CardOut o;
    o.image = float4((color * (1.0 - fog.a) + fog.rgb * fog.a) * white, white);
    o.open = float4(0.0, 0.0, 0.0, white);
    return o;
}
#endif
