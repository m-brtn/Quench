// The water that a blow throws into the air (Scene::burstWater; docs/water.md, "Surf on rocks and walls"): a crest that
// strikes a rock or a wall. Drawn after TAA and upscaling over the image, against the depth of the scene.
//
// Nothing is stepped. A burst is some ten thousand drops, and each has a number. From that come its place on the line
// along the stone, the moment it leaves it and its velocity, and from those where it is by now: with a drag of k, after t
// seconds, a drop thrown with v has flown v (1 - exp(-k t)) / k and fallen g / k (t - (1 - exp(-k t)) / k). It flies on
// until it is under the sea or behind a stone, where the depth hides it. So nothing comes or goes in the air.
//
// Thrown water is no cloud: it goes up in tongues. Each has a foot on the line, a way, a speed and a width of its own, one
// stands highest and the others fall off to both sides of it, and between them the crest only slops. Most of the water of a
// tongue is slow and near its middle, so it is thick at the foot and ends in single drops at its rim and its tip. A pull of
// two sizes draws the water from the middle of its cells to their seams as it opens, so holes and strands come in it. The
// numbers fill all that evenly (a low-discrepancy sequence): any first thousand drops show the same water as all of them, and
// their count may follow the distance.
//
// What makes it look like water are the drops: they are as fine as a pixel at every distance. A body of soft round puffs,
// however many, is steam from nearby and a blurred ball from afar. Two kinds are drawn, added up in two targets and shaded
// once:
//
//   drops, at the image's full size: the body, the rim and the tips. Close by most of the body are clumps of some hundred
//     and fifty of them out of a sheet that is made once (Surf.cpp), and single ones stand between those. From afar all are
//     single. The finer they are the more there are of them, as where a thrown sheet breaks up into threads and those into
//     drops (Watanabe and Ingram 2016, https://doi.org/10.1098/rspa.2016.0423).
//   puffs, at half its size: the finest spray, a thin veil in the heart of the tongues. A burst that is few pixels high has
//     more of it, for there the eye cannot part the water into drops.
//
//   surf_drop_vs/surf_drop_fs: both (3 vertices each). x: white, as an optical depth, y: z by its light, z: x by how near
//                              to the eye it is in the burst, w: x by its distance
//   surf_shade_fs (a fullscreen triangle): cuts the puffs at the stones, lights both and lays them over the image
//
// Bindings: vertex and fragment uniform slot 0 FrameUniforms, 1 SurfUniforms. Vertex of the drops 0: the noise, and of
// their fragment 0: the depth, 1: the sheet of clumps. Of the shade 0: the depth, 1: the puffs, 2: the sun's shadow maps,
// 3: the weather's maps, 4: the drops.

#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"

#include "SurfUniforms.h"

cbuffer SurfBlock : QUENCH_UNIFORM(1) {
    SurfUniforms burst;
};

static const float kGravity = 9.81;
static const float kNear = 7.0; // how much more a metre nearer to the eye counts in the field of the drops (1 / m)

// The share of its first speed that water keeps over a flight of t seconds, as a way (s), and how far it has fallen
// (m).
float2 flightOf(float drag, float t) {
    const float flown = (1.0 - exp(-drag * t)) / drag;
    return float2(flown, kGravity / drag * max(t - flown, 0.0));
}

// The same of the sheet. It comes out of the sea as if it had flown from a line some way down.
float2 sheetFlight(float t) { return flightOf(burst.launch.y, t) + float2(burst.fan.w / burst.launch.x, 0.0); }

// The line does not spring at once: the crest runs along it, from one end to the other.
float startOf(float x) { return burst.launch.w * (0.5 + 0.5 * x); }

// The noise repeats. Cut at an odd angle to its axes it does so nowhere in the image.
static const float3x3 kAskew = {0.38634, -0.18297, 0.90403,
                                0.85842, 0.42989, -0.27984,
                                -0.33744, 0.88415, 0.32315};

#if defined(QUENCH_ENTRY_surf_shade_fs)
#include "quench/Clouds.hlsli"
#include "quench/Fog.hlsli"
#include "quench/Shadows.hlsli"

Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture2D<float4> puffTex : QUENCH_TEXTURE(1);
SamplerState puffSampler : QUENCH_SAMPLER(1);
Texture2DArray<float> sunMap : QUENCH_TEXTURE(2);
SamplerState sunMapSampler : QUENCH_SAMPLER(2);
Texture2D<float4> weatherMaps : QUENCH_TEXTURE(3);
SamplerState weatherSampler : QUENCH_SAMPLER(3);
Texture2D<float4> dropTex : QUENCH_TEXTURE(4);
SamplerState dropSampler : QUENCH_SAMPLER(4);

// How far the foremost of the puffs at a place stands out towards the eye (m). The drops have no say in it: they would
// pit the body.
float skinAt(float2 uv) { return log(puffTex.SampleLevel(puffSampler, uv, 0.0).z + 2e-3) / kNear; }

// The share of a normal distribution below x deviations.
float normalBelow(float x) { return 0.5 + 0.5 * tanh(0.85 * x); }

float4 surf_shade_fs(float4 position : SV_Position) : SV_Target0 {
    const float2 uv = position.xy * burst.target.zw;
    // The puffs by a cubic spline through sixteen texels, in four looks: with straight lines between them their grid shows.
    const float2 st = uv * burst.sums.xy - 0.5, cell = floor(st), f = st - cell;
    const float2 w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0, w1 = (4.0 - 6.0 * f * f + 3.0 * f * f * f) / 6.0;
    const float2 w3 = f * f * f / 6.0, g0 = w0 + w1, g1 = 1.0 - g0;
    const float2 h0 = (cell - 0.5 + w1 / g0) * burst.sums.zw, h1 = (cell + 1.5 + w3 / g1) * burst.sums.zw;
    float4 puffs = 0.0;
    for (int k = 0; k < 4; ++k)
        puffs += (k & 1 ? g1.x : g0.x) * (k & 2 ? g1.y : g0.y) *
                 puffTex.SampleLevel(puffSampler, float2(k & 1 ? h1.x : h0.x, k & 2 ? h1.y : h0.y), 0.0);
    const float4 drops = dropTex.SampleLevel(dropSampler, uv, 0.0);
    [branch] if (puffs.x + drops.x < 2e-3) return 0.0;
    const float3 camera = quenchFrame.cameraPos.xyz, sight = quenchViewRay(uv);
    const float ahead = max(dot(sight, quenchFrame.cameraFwd.xyz), 1e-3);
    // Of puffs behind a rim that is finer than their texels nothing shows. The farthest of the pixels around: the image
    // below has passed its temporal filter, whose soft rims reach a pixel beyond the depth.
    const float2 rim = 0.85 * burst.target.zw;
    const float away = min(min(depthTex.SampleLevel(depthSampler, uv + float2(0.0, rim.y), 0.0),
                               depthTex.SampleLevel(depthSampler, uv - float2(0.0, rim.y), 0.0)),
                           min(depthTex.SampleLevel(depthSampler, uv + float2(rim.x, 0.0), 0.0),
                               depthTex.SampleLevel(depthSampler, uv - float2(rim.x, 0.0), 0.0)));
    const float scene = burst.view.x / max(away, 1e-7), at = puffs.w / max(puffs.x, 1e-4);
    puffs *= normalBelow((scene - at) / max(0.12, 1.5 * at / burst.view.y) + 0.5);
    const float4 field = puffs + drops;
    const float whole_ = 1.0 - exp(-field.x);
    [branch] if (whole_ < 2e-3) return 0.0;
    const float3 L = quenchFrame.sunDir.xyz;
    // Against the sun its thin places glow, and what is thick lies in its own shade.
    const float through = smoothstep(0.2, 0.9, dot(sight, L));
    const float sunny = field.y / max(field.z, 1e-5);
    // The gaps between its tongues are dark: of what stands behind the foremost little light comes out.
    const float here = skinAt(uv), metre = burst.view.y / max(field.w / field.x, 0.5); // pixels
    const float r = max(0.45 * metre, 3.0);
    const float2 step_ = burst.field.zw;
    const float around = 0.25 * (skinAt(uv + float2(r, 0.0) * step_) + skinAt(uv - float2(r, 0.0) * step_) +
                                 skinAt(uv + float2(0.0, r) * step_) + skinAt(uv - float2(0.0, r) * step_));
    const float hollow = exp(-0.6 * clamp((around - here) * metre / r, 0.0, 1.5));
    const float light = lerp(lerp(0.16, 1.20, sunny), 0.25 + 0.95 * exp(-0.5 * field.x), through) * hollow;
    const float open = lerp(0.50, 1.0, sunny) * hollow;
    const float3 P = camera + sight * (max((puffs.w + 0.1 * drops.w) / (puffs.x + 0.1 * drops.x) - 0.3, burst.view.x) / ahead);
    // The light strays some decimetres in the water, so a shadow has no sharp edge on it.
    const float3 aside = normalize(float3(-sight.z, 0.0, sight.x) + float3(1e-4, 0.0, 0.0)) * 0.32, up = float3(0.0, 0.32, 0.0);
    float shown = quenchFrame.sunDir.w * 0.25 *
                  (shadowFactor(sunMap, sunMapSampler, P + aside + 0.5 * up, float3(0, 1, 0), 1) +
                   shadowFactor(sunMap, sunMapSampler, P - aside - 0.5 * up, float3(0, 1, 0), 1) +
                   shadowFactor(sunMap, sunMapSampler, P - 0.5 * aside + up, float3(0, 1, 0), 1) +
                   shadowFactor(sunMap, sunMapSampler, P + 0.5 * aside - up, float3(0, 1, 0), 1));
    // What is white all round it keeps some of the light even in a cleft between stones.
    shown = lerp(0.30 * quenchFrame.sunDir.w, 1.0, shown);
    [branch] if (quenchFrame.cloudShadow.w > 0.0) shown *= quenchCloudShadow(weatherMaps, weatherSampler, P);
    float3 color = burst.look.x * float3(0.985, 1.0, 1.01) *
                   (quenchFrame.sunColor.rgb * (shown * light / QUENCH_PI) +
                    quenchFrame.skyAmbient.rgb * open);
    const float4 fog = fogAt(P, camera);
    return float4((color * (1.0 - fog.a) + fog.rgb * fog.a) * whole_, whole_);
}
#endif

#if defined(QUENCH_ENTRY_surf_drop_vs) || defined(QUENCH_ENTRY_surf_drop_fs)
struct DropVaryings {
    float4 position : SV_Position;
    float2 at : TEXCOORD0;                   // from its middle to its rim (1)
    nointerpolation float4 much : TEXCOORD1; // x: the white at its heart (optical depth), y: how much light it gets, z: how
                                             // far ahead of the eye (m), w: how near to the eye it is for its place (m)
    nointerpolation float4 tile : TEXCOORD2; // xy: its tile in the sheet of drops, z: from 1: a clump of them, and how far it
                                             // has thinned out, 0: one alone, -1: a puff, w: over what depth it goes into what stands behind it (m)
    nointerpolation float2 turn : TEXCOORD3; // of its tile, the cosine and the sine; its length: how deep it is (m)
};
#endif

#if defined(QUENCH_ENTRY_surf_drop_vs)
Texture3D<float4> noiseTex : QUENCH_TEXTURE(0);
SamplerState noiseSampler : QUENCH_SAMPLER(0);

// A place among all the water of the burst: along the line, from the slowest to the fastest, across the fan, and one
// more. The places of any number of drops, counted from the first, lie as evenly as on a grid (the R4 sequence), so
// fewer of them show the same water. Nothing of it is left to chance: chance reads as noise.
float4 shareOf(uint n) {
    const uint seed = uint(burst.out_.w * 64.0 + 0.5);
    const uint4 v = n * uint4(0xdb4f0b91u, 0xbbe05633u, 0xa0f2ec76u, 0x89e18285u) + seed * uint4(0x9e3779b9u, 0x7f4a7c15u, 0x94d049bbu, 0xbf58476du);
    return (float4(v >> 8u) + 0.5) * (1.0 / 16777216.0);
}

// Four numbers from 0 to 1 that belong to a drop, for what may be left to chance: its size.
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

// Where the water of a tongue draws together: away from the middle of the cells of one size (m) and to the seams between
// them, no farther than `far` of that size. So holes open in it, and what was between them are the strands of a net.
float3 drawn(float3 at, float size, float far) {
    const float3 p = mul(kAskew, at) / (4.0 * size) + 0.173 * burst.out_.w;
    // The slope from the four corners of a tetrahedron around the place.
    const float2 h = float2(1.0, -1.0) / 16.0;
    const float3 g = h.xyy * 8.0 * noiseTex.SampleLevel(noiseSampler, p + h.xyy, 2.0).r +
                     h.yyx * 8.0 * noiseTex.SampleLevel(noiseSampler, p + h.yyx, 2.0).r +
                     h.yxy * 8.0 * noiseTex.SampleLevel(noiseSampler, p + h.yxy, 2.0).r +
                     h.xxx * 8.0 * noiseTex.SampleLevel(noiseSampler, p + h.xxx, 2.0).r;
    return mul(g, kAskew) * (-far * size / (length(g) + 0.10));
}

// One of the tongues that a blow throws up. The crest does not strike a stone evenly: where it is steepest, or finds a
// gap, it shoots up, and beside that place it only slops. So one tongue of a burst is the highest, a few come near it,
// and the rest stay low.
struct Tongue {
    float from;  // its foot on the line (-1..1)
    float2 lean; // along the line, and in the fan (rad from the middle of it)
    float speed; // of its fastest water, as a share of the fastest of all
    float wide;  // rad, from its middle to its rim
    float late;  // s after the line springs there
};

Tongue tongueOf(uint n) {
    const float4 a = chance(n * 7919u + 104729u), b = chance(n * 6007u + 224737u);
    const float count = burst.look.z;
    Tongue t;
    t.from = clamp((float(n) + 0.5 + 0.9 * (a.x - 0.5)) / count * 2.0 - 1.0, -1.0, 1.0);
    // Where the crest strikes hardest, and how far to both sides of it the water still goes up.
    const float2 blow = chance(31337u).xy;
    const float off = (t.from - 0.9 * (blow.x - 0.5)) / lerp(0.45, 0.85, blow.y);
    t.speed = lerp(0.34, 1.16, exp(-off * off)) * lerp(0.72, 1.0, a.y);
    t.lean = float2(0.80 * (a.z - 0.5) + 0.35 * t.from, burst.fan.y * (1.9 * a.w - 0.95));
    t.wide = lerp(0.12, 0.30, b.x);
    t.late = 0.12 * burst.fan.z * b.y * b.y;
    return t;
}

static const float kShutter = 0.008; // s
DropVaryings surf_drop_vs(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    DropVaryings v;
    v.position = float4(0.0, 0.0, -2.0, 1.0);
    v.at = 0.0;
    v.much = 0.0;
    v.tile = 0.0;
    v.turn = 0.0;
    const float4 q = shareOf(iid), e = chance(iid);
    const float time = burst.place.w, life = burst.fan.z, half_ = burst.out_.z;
    // Puffs are the finest spray, a thin veil. Close by the first of the rest are clumps of many drops, the body. Single drops
    // stand between them, at the rims and at the tips. From afar all of them are single.
    const bool puff = burst.field.x > 0.5, clump = !puff && float(iid) < burst.field.y;
    // A fifth of the water has no tongue: it slops up all along the line.
    const bool low = iid % 5u == 2u;

    const float count = burst.look.z;
    const Tongue tongue = tongueOf(min(uint(q.x * count), uint(count) - 1u));
    const float inside = frac(q.x * count); // evenly again from 0 to 1, within the tongue
    const float foot_ = low ? 2.0 * q.x - 1.0 : clamp(tongue.from + (inside - 0.5) * 0.9 / count, -1.0, 1.0);
    // From its slowest to its fastest water, and from its middle to its rim. Its tip is round: what flies at the rim lags.
    // Most of it is slow, and round the middle: a tongue grows thin towards its tip and its rim and ends in single drops.
    const float share = lerp(0.10, puff ? 0.88 : clump ? 0.94 : 1.0, pow(q.y, clump ? 1.0 : 0.85));
    const float rimward = (clump ? 0.55 : 0.68) * sqrt(-log(1.0 - 0.985 * q.z));
    const float turns = 2.0 * QUENCH_PI * q.w;
    const float speed = burst.launch.x *
                        (low ? lerp(0.12, 0.46, q.y) * (1.0 - 0.6 * smoothstep(0.35, 1.05, abs(foot_)))
                             : tongue.speed * share * (1.0 - 0.20 * rimward * rimward));
    const float age = time - startOf(foot_) - (low ? 0.0 : tongue.late) - 0.07 * life * (1.0 - share);
    if (age < 0.0) return v;
    const float2 f = sheetFlight(age), g = sheetFlight(max(age - kShutter, 0.0));
    const float t = age / life;

    const float angle = burst.fan.x + (low ? burst.fan.y * (1.8 * q.z - 0.9) : tongue.lean.y);
    const float3 axis = normalize(float3(low ? 0.9 * (e.x - 0.5) + 0.4 * foot_ : tongue.lean.x + burst.launch.z, sin(angle), cos(angle)));
    const float3 side = normalize(cross(axis, float3(1.0, 0.0, 0.0))), other = cross(axis, side);
    const float3 outward = side * cos(turns) + other * sin(turns);
    const float wide = low ? 0.16 : tongue.wide * (0.75 + 0.45 * share);
    const float3 way = axis + outward * (wide * rimward);

    // The net is laid out where the water is in the middle of its flight, and it opens as the tongue grows.
    const float far_ = sheetFlight(0.45 * life).x;
    const float3 start = float3(foot_ * half_, 0.0, 0.0), there = start + way * (speed * far_);
    const float size = burst.look.y;
    const float opens = f.x / far_;
    // What lies deep under the sea by now no pull brings back.
    if (way.y * speed * f.x - burst.fan.w * sin(burst.fan.x) - f.y + size * opens + 0.3 < burst.look.w) return v;
    const float3 big = drawn(there, size, 0.50);
    float3 small_ = 0.0;
    // From afar the finer holes are smaller than some pixels.
    [branch] if (0.36 * size * burst.view.y > 5.0 * distance(burst.place.xyz, quenchFrame.cameraPos.xyz))
        small_ = drawn(there + 7.7, 0.36 * size, 0.50);
    float3 own = big + small_;
    // The air takes the finest apart.
    const float fine = frac(e.w * 7.0);
    own += (e.xyz + chance(iid + 77777u).xyz - 1.0) * size * (puff ? 0.20 : 0.05 + 0.35 * fine * fine * fine);
    const float light = puff ? 0.6 * e.w * e.w : 0.12 * e.w;
    const float3 sunk = burst.fan.w * float3(0.0, sin(burst.fan.x), cos(burst.fan.x));
    // The wind hardly moves it: before a wall the air stands, and what is thrown there is heavy. With the whole wind the
    // burst slid aside in one piece as it fell.
    const float3 blown = burst.wind.xyz * (lerp(0.04, 0.22, light) * (age - flightOf(burst.launch.y, age).x));
    float3 at = start + way * (speed * f.x) - sunk + blown + own * opens;
    at.y -= f.y * (1.0 - 0.5 * light);
    float3 gone = (way * speed + own / far_) * (f.x - g.x);
    gone.y -= (f.y - g.y) * (1.0 - 0.5 * light);
    if (at.y < burst.look.w) return v;

    const float2 o = burst.out_.xy;
    const float3 P = burst.place.xyz + float3(-o.y * at.x + o.x * at.z, at.y, o.x * at.x + o.y * at.z);
    const float3 forward = quenchFrame.cameraFwd.xyz, sight = P - quenchFrame.cameraPos.xyz;
    const float ahead = dot(sight, forward), pixel = ahead / burst.view.y;
    if (ahead < 0.4) return v;
    // How wide it is, and how white for that.
    const float mean = burst.net.y;
    // The farther from the heart of its tongue the finer.
    const float away = saturate(max(rimward - 0.35, 1.4 * (share - 0.55)));
    float radius = mean * (0.70 + 0.8 * e.w * e.w * e.w) * lerp(1.0, 0.55, away), much = 1.0;
    if (puff) radius = mean * (0.6 + 0.9 * e.w) * lerp(0.7, 1.4, smoothstep(0.0, 0.8, t));
    if (clump) radius = burst.net.z * (0.6 + 0.8 * e.w);
    const float rim = max(radius, (puff ? 1.1 : 0.95) * pixel);
    // Where puffs lie alone each would be seen as a ball: there are none at the rims and the tips.
    if (puff) much = burst.net.z / (rim * rim) * smoothstep(1.0, 4.0, ahead) * (low ? 0.0 : 1.5 * (1.0 - smoothstep(0.35, 0.85, rimward)) * (1.0 - smoothstep(0.45, 0.80, share)));
    else much = 1.5 * radius * radius / (rim * rim);
    // It thins out as it falls: the air takes the smallest drops out of it, and the rest drop into the sea.
    much *= 1.0 - (puff ? 0.80 : lerp(0.70, 0.10, e.x)) * smoothstep(0.65, 1.25, t);
    much *= smoothstep(0.0, 0.03, age);
    v.tile = float4(floor(float2(8.0 * e.x, 4.0 * e.y)), puff ? -1.0 : clump ? 1.0 + 0.16 * smoothstep(0.35, 1.1, t) : 0.0,
                    puff ? 0.5 * rim + 0.05 : 0.04);
    sincos(2.0 * QUENCH_PI * e.z, v.turn.y, v.turn.x);
    v.turn *= radius;
    // How near to the eye it is, against the middle of the burst.
    const float3 middle = float3(0.0, 0.0, cos(burst.fan.x) * (0.5 * burst.launch.x * f.x - burst.fan.w));
    const float3 eyeward = -float3(-o.y * forward.x + o.x * forward.z, forward.y, o.x * forward.x + o.y * forward.z);
    const float nearer = dot(at - middle, eyeward);
    // The side of its tongue that looks at the sun is bright. The other lies in the shade of the tongue, and the foot of all
    // of them in that of the rest.
    const float3 L = quenchFrame.sunDir.xyz, toSun = float3(-o.y * L.x + o.x * L.z, L.y, o.x * L.x + o.y * L.z);
    // So have the strands of its net: each drop was drawn to one from the side on which it lies now.
    const float3 face = 0.55 * outward * min(rimward, 1.0) + axis * (0.9 * share - 0.45) + float3(0.25 * foot_, 0.0, 0.0) -
                        0.65 * big / (length(big) + 0.05 * size) - 0.45 * small_ / (length(small_) + 0.02 * size);
    const float sunny = smoothstep(-0.85, 0.95, dot(face, toSun)) * lerp(0.60, 1.0, smoothstep(0.1, 0.6, low ? 0.4 * q.y : share));
    v.much = float4(much, sunny, ahead, nearer);
    const float3 right = normalize(cross(forward, float3(0.0, 1.0, 0.0)) + float3(1e-5, 0.0, 0.0)), top = cross(right, forward);
    // Drawn out along its way for as long as a shutter stands open.
    const float3 d = float3(-o.y * gone.x + o.x * gone.z, gone.y, o.x * gone.x + o.y * gone.z);
    float2 w = float2(dot(d, right), dot(d, top));
    const float way_ = length(w), stretch = puff || clump ? 0.0 : min(way_ / (2.0 * rim), 1.5);
    w = way_ > 1e-5 ? w / way_ : float2(0.0, 1.0);
    v.much.x *= 1.0 / (1.0 + 0.5 * stretch);
    const float2 corner = vid == 0u ? float2(0.0, 2.0) : float2(vid == 1u ? -1.7321 : 1.7321, -1.0);
    const float2 to = w * (corner.y * (1.0 + stretch)) + float2(w.y, -w.x) * corner.x;
    v.at = corner;
    v.position = mul(burst.viewProjStable, float4(P + (right * to.x + top * to.y) * rim, 1.0));
    return v;
}
#endif

#if defined(QUENCH_ENTRY_surf_drop_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture2D<float4> dropTex : QUENCH_TEXTURE(1);
SamplerState dropSampler : QUENCH_SAMPLER(1);

float4 surf_drop_fs(DropVaryings v) : SV_Target0 {
    const float inside = 1.0 - dot(v.at, v.at);
    [branch] if (inside <= 0.0) discard;
    const float2 uv = v.position.xy * burst.field.zw;
    float hidden = depthTex.SampleLevel(depthSampler, uv, 0.0);
    // A texel of the puffs covers four pixels: the farthest of them counts, and the shade pass cuts it to the pixel. By one
    // of them alone, a gap one pixel wide stood open here and there over the edge of the sea.
    [branch] if (v.tile.z < 0.0) {
        const float2 q = 0.25 * burst.field.zw;
        hidden = min(min(depthTex.SampleLevel(depthSampler, uv + q, 0.0), depthTex.SampleLevel(depthSampler, uv - q, 0.0)),
                     min(depthTex.SampleLevel(depthSampler, uv + float2(q.x, -q.y), 0.0),
                         depthTex.SampleLevel(depthSampler, uv + float2(-q.x, q.y), 0.0)));
    }
    const float scene = burst.view.x / max(hidden, 1e-7);
    float much = inside * inside, nearer = v.much.w;
    [branch] if (v.tile.z > 0.0) {
        const float deep = length(v.turn);
        const float2 c = v.turn / deep, at = float2(v.at.x * c.x - v.at.y * c.y, v.at.x * c.y + v.at.y * c.x);
        const float level = log2(max(max(length(ddx(v.at)), length(ddy(v.at))) * 63.0, 1.0));
        const float2 drops = dropTex.SampleLevel(
            dropSampler, (v.tile.xy + 0.5 + at * (0.5 * 126.0 / 128.0)) * float2(1.0 / 8.0, 1.0 / 4.0), clamp(level - 1.0, 0.0, 5.0)).rg;
        // On the way the drops of a clump go apart and thin out.
        much = max(drops.x - (v.tile.z - 1.0), 0.0) * 4.0;
        nearer += deep * (2.0 * drops.y - 1.0);
    } else if (v.tile.z < 0.0) {
        // A puff has the broad shape of a clump, each another one: what is round shows as a ball where few of them are left.
        const float2 c = normalize(v.turn), at = float2(v.at.x * c.x - v.at.y * c.y, v.at.x * c.y + v.at.y * c.x);
        much *= 0.60 + 1.5 * dropTex.SampleLevel(
            dropSampler, (v.tile.xy + 0.5 + at * (0.5 * 110.0 / 128.0)) * float2(1.0 / 8.0, 1.0 / 4.0), 2.8).r;
    }
    const float all = v.much.x * much * smoothstep(0.4, 1.4, v.much.z);
    const float white = all * saturate((scene - v.much.z) / v.tile.w + 0.5);
    // A puff has no face of its own: what is thin there must not stand for what lies behind it. The body goes on where the
    // sea or a stone hides it, or the relief would take that edge for a step of its own.
    const float front = (v.tile.z < 0.0 ? all : white) * exp(clamp(kNear * (v.tile.z < 0.0 ? 0.3 : 1.0) * nearer - 1.5, -9.0, 5.5));
    return float4(white, front * v.much.y, front, white * v.much.z);
}
#endif
