// The water that a blow throws into the air (Scene::burstWater; docs/water.md, "Surf on rocks and walls"): a crest that
// strikes a rock or a wall. Drawn after TAA and upscaling over the image, against the depth of the scene.
//
// Nothing is stepped. Every drop flew off at one moment with one velocity, so a place in the air belongs, at a given
// time, to the one velocity that brings water there by now: with a drag of k, after t seconds, a drop thrown with v has
// flown v (1 - exp(-k t)) / k and fallen g / k (t - (1 - exp(-k t)) / k). The sheet's shape and its clumps are laid down
// in those velocities. So they open with the sheet, tear as it grows, and fall back with it.
//
// The bursts are added up first and shaded once. Into four targets of half the image's size each burst writes how much
// white water stands along a line of sight, how far away, how well the sun reaches it and from which velocities it came:
//
//   0: X, X z, X spread of z, X octave       (X: white water on the line of sight, as an optical depth)
//   1: X along, X out, X up, X sunlight      (the place on the line (m) and the velocity (m/s) that the water came from)
//   2: X torn, X whole, X way out (x, z)     (torn 0..1, whole 0..1: still one piece with the sea)
//   3: X sky                                 (how much of the sky it sees, 0..1)
//
// A pass at the image's size then cuts that at the stones, tears its edge into clumps, lights it and lays it over the
// image. Nothing about it depends on the order of the bursts.
//
//   surf_burst_vs/surf_sum_fs: one burst, marched within its box
//   surf_shade_fs (a fullscreen triangle): all of them, shaded
//   surf_drop_vs/fs: the drops that have come off the water, close by, each found from its number
//
// Bindings: vertex and fragment uniform slot 0 FrameUniforms, 1 SurfUniforms. Fragment of the sums 0: the depth, 1: the
// noise. Of the shade 0: the depth, 1: the noise, 2..5: the sums, 6: the sun's shadow maps, 7: the weather's maps.
// Vertex of the drops 0: the noise.

#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"

#include "SurfUniforms.h"

cbuffer SurfBlock : QUENCH_UNIFORM(1) {
    SurfUniforms burst;
};

static const float kGravity = 9.81;
static const float kFirst = 0.1;  // s: how long the water has flown in the first octave of its clumps
static const float kOpen = 1.6;   // how far its lobes lean to each side, as a share of the fan's width
static const float kMost = 3.5;   // the white on a line of sight that counts: 3 percent of the image shine through it

// The share of its first speed that water keeps over a flight of t seconds, as a way (s), and how far it has fallen
// (m).
float2 flightOf(float drag, float t) {
    const float flown = (1.0 - exp(-drag * t)) / drag;
    return float2(flown, kGravity / drag * max(t - flown, 0.0));
}

// The same of the sheet. It comes out of the sea as if it had flown from a line some way down.
float2 sheetFlight(float t) { return flightOf(burst.air.x, t) + float2(burst.fan.w / burst.launch.x, 0.0); }

// The line does not spring at once: the crest runs along it, from one end to the other.
float startOf(float x) { return burst.air.w * (0.5 + 0.5 * x); }

// The broad lobes of the sheet, some a third of its height wide: how the fastest water at a place on the line (m from
// its middle) and in a direction (rad) compares with the fastest of all, and which way the sheet leans there
// (-0.5..0.5).
float2 lobesAt(Texture3D<float4> noise, SamplerState s, float side, float climb, float u) {
    const float number = burst.out_.w * 0.37;
    const float2 n =
        noise.SampleLevel(s, float3(burst.sea.w * side + 0.3 * number, 0.55 * climb + 0.11, 0.35 * u + number), 2.6).rg -
        0.5;
    return float2(clamp(0.74 + 2.0 * n.x + 0.8 * n.y, 0.36, 1.0), 1.25 * n.y);
}

// The noise repeats. Cut at an odd angle to its axes it does so nowhere in the image.
static const float3x3 kAskew = {0.38634, -0.18297, 0.90403,
                                0.85842, 0.42989, -0.27984,
                                -0.33744, 0.88415, 0.32315};

// The clumps of one size (m) at a place in the water, from its place on the line and the velocity it came with: a normal
// distribution with a deviation of one. They fly with the water. Left alone they would grow longer in the air and not
// along the line, and comb it: so each pattern is used while the flight doubles and hands over to one twice as fine.
// `round_`: 1 round clumps with seams between them, 0 an even grain.
float clumpsAt(Texture3D<float4> noise, SamplerState s, float3 origin, float octave, float size, float pixel, float round_,
               out float seen) {
    const float turns = 1.0 / (4.0 * size); // the noise has four cells a side
    const float first = floor(octave), share = octave - first, flown = kFirst * exp2(first);
    const float level = max(log2(pixel * turns * 64.0), 0.0);
    seen = 1.0 - smoothstep(2.6, 4.6, level);
    [branch] if (seen <= 0.0) return 0.0;
    const float3 one = mul(kAskew, float3(origin.x, origin.y * flown, origin.z * flown));
    const float3 two = mul(kAskew, float3(origin.x, 2.0 * origin.y * flown, 2.0 * origin.z * flown));
    const float2 a = noise.SampleLevel(s, one * turns + 0.19 * first, level).rg - 0.5;
    const float2 b = noise.SampleLevel(s, two * turns + 0.19 * (first + 1.0), level).rg - 0.5;
    return dot(sqrt(1.0 - share) * a + sqrt(share) * b, 6.0 * sqrt(float2(round_, 1.0 - round_)));
}

#if defined(QUENCH_ENTRY_surf_burst_vs) || defined(QUENCH_ENTRY_surf_sum_fs)
struct BurstVaryings {
    float4 position : SV_Position;
};
#endif

#if defined(QUENCH_ENTRY_surf_burst_vs)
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

#if defined(QUENCH_ENTRY_surf_sum_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture3D<float4> noiseTex : QUENCH_TEXTURE(1);
SamplerState noiseSampler : QUENCH_SAMPLER(1);

// Where water is that has flown for `f` (flightOf) and been blown `blown`, as the velocity that brought it there:
// x: -1..1 on the line, y: its speed as a share of the fastest, z: its direction (rad, 0 out to sea, a quarter turn
// straight up), w: half of what the line has widened to (m).
float4 thrownTo(float3 q, float2 f, float3 blown) {
    const float2 from = burst.fan.w * float2(cos(burst.fan.x), sin(burst.fan.x));
    const float2 v = float2(q.z - blown.z + from.x, q.y - blown.y + from.y + f.y) / f.x;
    const float speed = length(v), widened = burst.out_.z + burst.wind.w * speed * f.x;
    return float4((q.x - blown.x - burst.launch.z * speed * f.x) / widened, speed / burst.launch.x, atan2(v.y, v.x),
                  widened);
}

// What the sheet is at a place.
struct Sheet {
    float4 from;  // the velocity that the water came with (thrownTo)
    float age;    // how long it has flown (s)
    float flown;  // and how far, as a share of its speed (s)
    float torn;   // 0..1: how far it has gone to pieces
    float lobe;   // how fast the lobe's lip is (0..1)
    float wide;   // how far its directions go to each side (rad)
};

// How deep a place lies inside the sheet: 0 at its skin, near 1 in its heart, negative outside. `clumps` false: its broad
// shape alone.
float sheetAt(float3 q, bool clumps, out Sheet sheet) {
    sheet.from = 0.0;
    sheet.torn = sheet.lobe = sheet.wide = sheet.flown = 0.0;
    const float half_ = burst.out_.z, fast = burst.launch.x;
    sheet.age = burst.place.w - startOf(clamp(q.x / half_, -1.0, 1.0));
    [branch] if (sheet.age <= 0.01) return -1.0;
    const float2 f = sheetFlight(sheet.age);
    const float4 w = thrownTo(q, f, burst.wind.xyz * (0.35 * max(sheet.age - f.x, 0.0)));
    sheet.from = w;
    sheet.flown = f.x;
    const float u = w.y, wide = burst.fan.y * (1.0 - 0.28 * u);
    sheet.wide = wide;
    [branch] if (u > 1.2 || abs(w.x) > 1.1 || abs(w.z - burst.fan.x) > kOpen * burst.fan.y) return -1.0;
    const float2 lobes = lobesAt(noiseTex, noiseSampler, w.x * half_, w.z, u);
    sheet.lobe = lobes.x;
    const float off = (w.z - burst.fan.x - lobes.y * burst.fan.y) / wide, lip = u / lobes.x;
    // It thins out from the lip down.
    const float torn = smoothstep(0.35, 1.0, sheet.age / burst.fan.z);
    sheet.torn = torn;
    float g = 1.0 - off * off - 0.55 * lip * lip - smoothstep(0.45, 1.05, abs(w.x) + 0.5 * lobes.y) -
              smoothstep(kOpen - 0.35, kOpen, abs(w.z - burst.fan.x) / burst.fan.y) -
              torn * (0.30 + 0.55 * lip) - smoothstep(0.95, 1.2, u) + 0.35 * torn;
    [branch] if (clumps && burst.view.w > 0.0 && g > -0.7) {
        // Clumps stand out of it and leave gaps between them, most of all toward the lip.
        const float3 origin = float3(w.x * half_, u * fast * cos(w.z), u * fast * sin(w.z));
        float seen;
        const float n = clumpsAt(noiseTex, noiseSampler, origin, log2(f.x / kFirst), burst.drops.w, burst.view.w, 0.3, seen);
        g += seen * n * (0.12 + 0.14 * saturate(lip) + 0.10 * torn) * smoothstep(0.0, 0.2, sheet.age);
    }
    return g;
}

// How much white that puts on a metre of a line of sight (1/m). The water of a metre of the line is spread over the room
// that it has by now: most of it is slow.
float whiteOf(float g, Sheet sheet) {
    [branch] if (g <= 0.0) return 0.0;
    const float4 w = sheet.from;
    const float reach = burst.launch.x * sheet.flown;
    const float room = reach * reach * sheet.wide * sheet.lobe + 0.06;
    const float water =
        burst.launch.w * (burst.out_.z / w.w) * 3.3 * pow(saturate(1.02 - w.y * w.y), 1.2) / room;
    // A cubic metre of it is white over 290 m2 per millimetre of its drops: lumps of some centimetres at first, drops of
    // some millimetres in the end.
    const float drop = 3.0 + 9.0 * exp(-sheet.age / (0.35 * burst.fan.z));
    // It has no skin: the clumps at its rim stand ever farther apart.
    const float deep = saturate(g / (0.40 + 0.35 * sheet.torn));
    return min(water * (290.0 / drop), 40.0) * deep * deep * sqrt(deep);
}

// The same of the mist: what the blow tore so fine that the air stops it at once. It hangs where the sheet flung it,
// sinks slowly and goes with the wind.
float mistAt(float3 q) {
    const float half_ = burst.out_.z, fast = burst.launch.x;
    const float t = burst.place.w - startOf(clamp(q.x / half_, -1.0, 1.0));
    [branch] if (t <= 0.05) return 0.0;
    const float flown = flightOf(burst.air.y, t).x + burst.fan.w / fast;
    const float4 w = thrownTo(q, float2(flown, 0.35 * t), burst.wind.xyz * (t - flown));
    const float wide = 1.5 * burst.fan.y;
    [branch] if (w.y > 1.3 || abs(w.x) > 1.3 || abs(w.z - burst.fan.x) > 1.4 * wide) return 0.0;
    const float2 lobes = lobesAt(noiseTex, noiseSampler, w.x * half_, w.z, w.y);
    const float off = (w.z - burst.fan.x - 1.4 * lobes.y * burst.fan.y) / wide, lip = w.y / (1.15 * lobes.x);
    float g = 1.0 - off * off - lip * lip - smoothstep(0.35, 1.2, abs(w.x));
    [branch] if (g < -0.5) return 0.0;
    const float3 eddies = float3(0.16 * q.x, 0.13 * q.y - 0.03 * t, 0.16 * q.z) + burst.out_.w * 0.21;
    const float2 n = noiseTex.SampleLevel(noiseSampler, eddies, 1.5).rg - 0.5;
    g += 1.2 * n.y + 0.9 * n.x;
    const float reach = fast * flown;
    return burst.air.z * smoothstep(0.0, 1.1, g) * smoothstep(0.30, 0.75, w.y) * smoothstep(0.15, 0.7, t) * exp(-t / 0.9) *
           9.0 * burst.launch.w * (half_ / w.w) / (reach * reach * wide + 0.3);
}

// Cuts [from, to] to where a + b s >= 0.
void cut(float a, float b, inout float from, inout float to) {
    if (abs(b) < 1e-5) {
        if (a < 0.0) to = from - 1.0;
    } else if (b > 0.0) {
        from = max(from, -a / b);
    } else {
        to = min(to, -a / b);
    }
}

// Cuts [from, to] to the wedge of directions and the round of speeds that the water fills after the flight `f`, which
// the line has begun up to `late` seconds (as fall, m) apart.
void cutToFan(float3 eye, float3 way, float2 f, float3 blown, float wide, float reach, float late, inout float from,
              inout float to) {
    const float2 under_ = burst.fan.w * float2(cos(burst.fan.x), sin(burst.fan.x));
    const float2 p = float2(eye.z - blown.z + under_.x, eye.y - blown.y + under_.y + f.y), d = way.zy;
    const float soft = 0.5 * late + 0.1, big = reach + soft;
    const float a = max(dot(d, d), 1e-8), b = dot(p, d), under = b * b - a * (dot(p, p) - big * big);
    if (under <= 0.0) {
        to = from - 1.0;
        return;
    }
    from = max(from, (-b - sqrt(under)) / a);
    to = min(to, (-b + sqrt(under)) / a);
    const float one = burst.fan.x - wide, two = burst.fan.x + wide;
    const float2 low = float2(cos(one), sin(one)), high = float2(cos(two), sin(two));
    cut(low.x * p.y - low.y * p.x + soft, low.x * d.y - low.y * d.x, from, to);
    cut(p.x * high.y - p.y * high.x + soft, d.x * high.y - d.y * high.x, from, to);
}

struct BurstSums {
    float4 amount : SV_Target0;
    float4 origin : SV_Target1;
    float4 state : SV_Target2;
    float4 sky : SV_Target3;
};

BurstSums surf_sum_fs(BurstVaryings i) {
    BurstSums o_;
    o_.amount = 0.0;
    o_.origin = 0.0;
    o_.state = 0.0;
    o_.sky = 0.0;
    const float2 uv = i.position.xy * burst.sums.zw;
    const float3 camera = quenchFrame.cameraPos.xyz;
    const float3 sight = quenchViewRay(uv);
    const float2 o = burst.out_.xy, a = float2(-o.y, o.x);
    const float3 from = camera - burst.place.xyz;
    const float3 eye = float3(dot(from.xz, a), from.y, dot(from.xz, o));
    const float3 way = float3(dot(sight.xz, a), sight.y, dot(sight.xz, o));
    const float3 inv = 1.0 / (abs(way) > 1e-5 ? way : 1e-5);
    const float3 t0 = (burst.low.xyz - eye) * inv, t1 = (burst.high.xyz - eye) * inv;
    const float3 near3 = min(t0, t1), far3 = max(t0, t1);
    // The farthest of the pixels around: the pass that shades cuts the water at each pixel's own depth, and next to the
    // rim of a stone it needs to know of the water behind it.
    const float2 by = burst.target.zw * 1.5;
    const float depth =
        min(depthTex.SampleLevel(depthSampler, uv, 0.0),
            min(min(depthTex.SampleLevel(depthSampler, uv + by, 0.0), depthTex.SampleLevel(depthSampler, uv - by, 0.0)),
                min(depthTex.SampleLevel(depthSampler, uv + float2(by.x, -by.y), 0.0),
                    depthTex.SampleLevel(depthSampler, uv - float2(by.x, -by.y), 0.0))));
    const float ahead = max(dot(sight, quenchFrame.cameraFwd.xyz), 1e-3);
    const float solid = burst.view.x / max(depth, 1e-7) / ahead;
    const float start = max(max(max(near3.x, near3.y), near3.z), burst.view.x * 2.0);
    const float end = min(min(min(far3.x, far3.y), far3.z), solid);
    [branch] if (end <= start) return o_;

    const float fast = burst.launch.x, strength = 1.0;
    const float3 L = quenchFrame.sunDir.xyz;
    const float3 toSun = float3(dot(L.xz, a), L.y, dot(L.xz, o));
    // Drops throw most of the light on: a burst against the sun glows at its thin edges.
    const float turn = dot(sight, L), forward = min(0.45 + 0.35 * phaseHG(turn, 0.72), 1.05);
    const float spark = min(0.3 + phaseHG(turn, 0.74), 1.7);
    // Four neighbours look at four different places between two looks. The pass that shades takes them together.
    const uint2 corner = uint2(i.position.xy) & 1u;
    const float dither = 0.125 + 0.25 * float(corner.x ^ corner.y) + 0.5 * float(corner.y);

    float X = 0.0, lit = 0.0, seen = 0.0, torn = 0.0, whole = 0.0, octave = 0.0;
    float2 far = 0.0; // its mean and its mean square
    float3 launch = 0.0;
    float open_ = 0.0; // how much of the sky it sees
    float loose = 0.0, sunny = 1.0; // the drops around the body, and how much of the sun gets to them past it
    {
        const float age = burst.place.w;
        const float2 f = sheetFlight(age), f0 = sheetFlight(max(age - burst.air.w, 0.0));
        float s0 = start, s1 = end;
        cutToFan(eye, way, 0.5 * (f + f0), burst.wind.xyz * (0.35 * max(age - f.x, 0.0)), kOpen * burst.fan.y,
                 1.15 * fast * f.x, f.y - f0.y, s0, s1);
        Sheet sheet, other;
        // The fine grain is laid out on a plane through the burst that faces the eye, by the velocity that brings water
        // there. That changes smoothly and evenly over the image. Taken at the front of the water it would leap from
        // clump to clump and leave rings around each of them.
        {
            const float3 middle = float3(0.0, 0.35 * burst.high.y, 0.0), facing = normalize(eye - middle);
            const float at = dot(middle - eye, facing) / min(dot(way, facing), -0.05);
            const float3 blown = burst.wind.xyz * (0.35 * max(age - f.x, 0.0));
            const float4 w = thrownTo(eye + way * at, f, blown);
            launch = float3(w.x * burst.out_.z, w.y * fast * cos(w.z), w.y * fast * sin(w.z));
            octave = log2(f.x / kFirst);
        }
        // Where it begins on this line of sight: in steps as long as it is away, then between the last two. Found well,
        // or the steps of the looks would show on its surface.
        float entry = -1.0;
        [branch] if (s1 > s0) {
            const int tries = 4 * int(burst.low.w);
            const float thick = 0.40 * fast * f.x * burst.fan.y;
            // Next to it no longer than a clump, or it would step over those that stand out of it.
            const float least = max((s1 - s0) / float(tries), burst.view.w > 0.0 ? 0.28 * burst.drops.w : 0.15 * thick);
            float before = s0, s = s0 + 0.1 * least, next_ = -1.0, at = 0.0;
            for (int k = 0; k < tries && s < s1; ++k) {
                const float g = sheetAt(eye + way * s, true, sheet);
                [branch] if (g > 0.0) {
                    float one = before, two = s;
                    for (int n = 0; n < 5; ++n) {
                        const float middle = 0.5 * (one + two);
                        if (sheetAt(eye + way * middle, true, sheet) > 0.0)
                            two = middle;
                        else
                            one = middle;
                    }
                    entry = one;
                    break;
                }
                if (g > next_) {
                    next_ = g;
                    at = s;
                }
                before = s;
                s += max((min(-g, 1.0) - 0.2) * thick, least);
            }
            // Around the body there are still the drops that have come off it.
            const float spray = entry >= 0.0 ? 1.0 : smoothstep(-0.55, 0.0, next_);
            [branch] if (spray > 0.01) {
                const float s_ = entry >= 0.0 ? entry : at;
                sheetAt(eye + way * s_, false, sheet);
                const float t = sheet.age / burst.fan.z;
                const float x = 0.36 * spray * spray * spray * smoothstep(0.05, 0.3, t) * smoothstep(1.25, 0.8, t) *
                                smoothstep(0.25, 0.9, s_) * smoothstep(1.15, 0.9, abs(sheet.from.x));
                const float z = s_ * ahead;
                X = loose = x;
                open_ = x * 0.8;
                seen = x;
                far = x * float2(z, z * z);
                torn = x;
            }
        }
        [branch] if (entry >= 0.0) {
            // The amount: each look takes more of the way than the last.
            const int looks = int(burst.high.w);
            const float all = s1 - entry;
            float done = 0.0, front = 0.0, clumped = 0.0;
            for (int k = 0; k < looks; ++k) {
                const float share1 = (float(k) + 1.0) / float(looks), upTo = all * share1 * share1 * sqrt(share1);
                const float s = entry + 0.5 * (done + upTo), stride = upTo - done;
                done = upTo;
                const float g = sheetAt(eye + way * s, true, sheet);
                const float x = whiteOf(g, sheet) * smoothstep(0.25, 0.9, s) * stride;
                [branch] if (x <= 1e-4) continue;
                const float share = exp(-X) * (1.0 - exp(-x));
                X += x;
                const float z = s * ahead;
                far += x * float2(z, z * z);
                clumped += share;
                front += share * s;
                const float t = sheet.age / burst.fan.z;
                torn += x * (0.4 * smoothstep(0.03, 0.2, t) + 0.6 * smoothstep(0.2, 0.6, t)) *
                        (1.0 - smoothstep(0.95, 1.3, t));
                whole += x * exp(-5.0 * t) * saturate(1.0 - 1.2 * sheet.from.y);
            }
            [branch] if (clumped > 0.0) {
                // Thrown water is as white as snow and as dense: the light goes some decimetres into it and comes back
                // out. So it is lit like a body with a soft skin, by the slope of that skin.
                const float3 q = eye + way * lerp(entry, front / clumped, 0.5);
                const float h = max(0.24 * burst.drops.w, 1.5 * burst.view.w);
                const float g = sheetAt(q, true, sheet);
                const float3 slope = float3(sheetAt(q + float3(h, 0.0, 0.0), true, other) - g,
                                            sheetAt(q + float3(0.0, h, 0.0), true, other) - g,
                                            sheetAt(q + float3(0.0, 0.0, h), true, other) - g);
                const float3 N = -slope / max(length(slope), 1e-4);
                // And by that of the whole heap: one side of it lies in the shade.
                const float h2 = 0.10 * fast * sheetFlight(age).x + 0.15, g2 = sheetAt(q, false, other);
                const float3 broad = float3(g2 - sheetAt(q + float3(h2, 0.0, 0.0), false, other),
                                            g2 - sheetAt(q + float3(0.0, h2, 0.0), false, other),
                                            g2 - sheetAt(q + float3(0.0, 0.0, h2), false, other));
                const float heap = dot(broad, toSun) / max(length(broad), 1e-4);
                // What of it stands between there and the sun, and whether the place lies in a fold.
                float behind = 0.0, last = 0.0;
                for (int k = 1; k <= 3; ++k) {
                    const float s = h * (float(k * k) + 0.6);
                    const float gs = sheetAt(q + toSun * s + N * 0.5 * h, k < 3, other);
                    behind += whiteOf(gs, other) * (s - last);
                    last = s;
                }
                const float fold = smoothstep(-0.05, 0.45, sheetAt(q + N * 1.8 * h, true, other));
                const float turned = saturate((lerp(dot(N, toSun), heap, 0.4) + 0.12) / 1.02);
                // Light that has gone astray in it still comes out on the far side.
                const float body = 0.16 + 0.84 * turned * (0.10 + 0.90 * exp(-0.17 * behind));
                sunny = exp(-0.14 * behind);
                const float thin = lerp(forward, spark, exp(-2.0 * X)) * sunny;
                const float much = 1.0 - exp(-1.3 * X);
                lit += clumped * lerp(thin, body, much);
                open_ += clumped * (0.55 + 0.45 * N.y) * (1.0 - 0.72 * fold);
                seen += clumped;
            }
        }
        lit += loose * lerp(forward, spark, 0.5) * sunny;
    }
    [branch] if (burst.air.z > 0.0) {
        const float age = burst.place.w, flown = flightOf(burst.air.y, age).x + burst.fan.w / fast;
        float m0 = start, m1 = end;
        cutToFan(eye, way, float2(flown, 0.35 * age), burst.wind.xyz * (age - flown), 2.1 * burst.fan.y,
                 1.5 * fast * flown, 0.35 * burst.air.w, m0, m1);
        [branch] if (m1 > m0) {
            const int looks = int(burst.view.z);
            const float stride = (m1 - m0) / float(looks);
            for (int k = 0; k < looks; ++k) {
                const float s = m0 + (float(k) + dither) * stride;
                const float x = mistAt(eye + way * s) * strength * smoothstep(0.25, 2.4, s) * stride;
                const float share = exp(-X) * (1.0 - exp(-x)), z = s * ahead;
                lit += share * lerp(forward, spark, exp(-2.0 * X));
                open_ += share * 0.8;
                seen += share;
                X += x;
                far += x * float2(z, z * z);
            }
        }
    }
    [branch] if (X < 1e-3 || seen <= 0.0) return o_;
    // Past this nothing shines through it. Any more would only make the steps between the texels hard.
    const float kept = min(X, kMost) / X;
    const float mean = far.x / X, spread = sqrt(max(far.y / X - mean * mean, 0.0)) + 0.03;
    o_.amount = kept * float4(X, far.x, X * spread, X * octave);
    o_.origin = kept * float4(X * launch, X * lit / seen);
    o_.state = kept * float4(torn, whole, X * o);
    o_.sky = kept * X * open_ / seen;
    return o_;
}
#endif

#if defined(QUENCH_ENTRY_surf_shade_fs)
#include "quench/Clouds.hlsli"
#include "quench/Fog.hlsli"
#include "quench/Shadows.hlsli"

Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture3D<float4> noiseTex : QUENCH_TEXTURE(1);
SamplerState noiseSampler : QUENCH_SAMPLER(1);
Texture2D<float4> amountTex : QUENCH_TEXTURE(2);
SamplerState amountSampler : QUENCH_SAMPLER(2);
Texture2D<float4> originTex : QUENCH_TEXTURE(3);
SamplerState originSampler : QUENCH_SAMPLER(3);
Texture2D<float4> stateTex : QUENCH_TEXTURE(4);
SamplerState stateSampler : QUENCH_SAMPLER(4);
Texture2D<float4> skyTex : QUENCH_TEXTURE(5);
SamplerState skySampler : QUENCH_SAMPLER(5);
Texture2DArray<float> sunMap : QUENCH_TEXTURE(6);
SamplerState sunMapSampler : QUENCH_SAMPLER(6);
Texture2D<float4> weatherMaps : QUENCH_TEXTURE(7);
SamplerState weatherSampler : QUENCH_SAMPLER(7);

// The share of a normal distribution below x deviations.
float normalBelow(float x) { return 0.5 + 0.5 * tanh(0.85 * x); }

float4 surf_shade_fs(float4 position : SV_Position) : SV_Target0 {
    const float2 uv = position.xy * burst.target.zw;
    // A cubic spline through sixteen texels, in four looks: read with straight lines between them, their grid would show
    // in every edge that is torn below.
    const float2 st = uv * burst.sums.xy - 0.5, cell = floor(st), f = st - cell;
    const float2 w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0, w1 = (4.0 - 6.0 * f * f + 3.0 * f * f * f) / 6.0;
    const float2 w3 = f * f * f / 6.0, g0 = w0 + w1, g1 = 1.0 - g0;
    const float2 h0 = (cell - 0.5 + w1 / g0) * burst.sums.zw, h1 = (cell + 1.5 + w3 / g1) * burst.sums.zw;
    float4 amount = 0.0, origin = 0.0, state = 0.0;
    float sky = 0.0;
    for (int k = 0; k < 4; ++k) {
        const float2 at = float2(k & 1 ? h1.x : h0.x, k & 2 ? h1.y : h0.y);
        const float weight = (k & 1 ? g1.x : g0.x) * (k & 2 ? g1.y : g0.y);
        amount += weight * amountTex.SampleLevel(amountSampler, at, 0.0);
        origin += weight * originTex.SampleLevel(originSampler, at, 0.0);
        state += weight * stateTex.SampleLevel(stateSampler, at, 0.0);
        sky += weight * skyTex.SampleLevel(skySampler, at, 0.0).r;
    }
    float X = amount.x;
    const float per = 1.0 / max(X, 1e-4);
    amount *= per;
    origin *= per;
    state *= per;
    sky *= per;
    const float flown = kFirst * exp2(amount.w);
    // How far apart two pixels look at the water. Across the rim of a clump it jumps to other water, and a pattern drawn
    // over such a jump would be a line around the clump.
    const float3 flight = float3(1.0, flown, flown);
    const float jump = max(length(ddx(origin.xyz) * flight), length(ddy(origin.xyz) * flight));
    [branch] if (X < 2e-3) return 0.0;
    const float3 camera = quenchFrame.cameraPos.xyz;
    const float3 sight = quenchViewRay(uv);
    const float ahead = max(dot(sight, quenchFrame.cameraFwd.xyz), 1e-3);
    const float pixel = amount.y / burst.view.y; // m
    const float scene = burst.view.x / max(depthTex.SampleLevel(depthSampler, uv, 0.0), 1e-7);
    const float spread = max(amount.z, 1.5 * pixel);
    X *= normalBelow((scene - amount.y) / spread);

    // Clumps of three sizes, and the side of them that looks at the sun.
    const float2 o = normalize(state.zw + 1e-6), a = float2(-o.y, o.x);
    const float3 L = quenchFrame.sunDir.xyz;
    const float3 toSun = float3(dot(L.xz, a), dot(L.xz, o) / flown, L.y / flown);
    const float across = max(pixel, jump), size = burst.drops.w;
    float seen0 = 0.0, seen1 = 0.0, seen2 = 0.0, unused;
    const float tongue = clumpsAt(noiseTex, noiseSampler, origin.xyz + 1.9, amount.w, 0.8 * size, across, 0.45, seen0);
    const float clump = clumpsAt(noiseTex, noiseSampler, origin.xyz, amount.w, 0.24 * size, across, 0.3, seen1);
    const float crumb = clumpsAt(noiseTex, noiseSampler, origin.xyz + 3.7, amount.w, 0.08 * size, across, 0.0, seen2);
    const float beside =
        clumpsAt(noiseTex, noiseSampler, origin.xyz + 0.06 * size * toSun, amount.w, 0.24 * size, across, 0.3, unused);

    // The water gathers in clumps, threads and drops and leaves the room between them: where there is little of it, its
    // amount along neighbouring lines of sight differs many times over.
    const float thin = 1.0 - smoothstep(0.3, 2.2, X), tear = max(thin, 0.45 * state.x);
    const float3 rough = float3(seen0, seen1, seen2) * lerp(float3(0.14, 0.18, 0.18), float3(0.70, 0.95, 1.00), tear);
    const float n = dot(rough, float3(tongue, clump, crumb));
    const float cover = min((1.0 - exp(-X * exp(n - 0.25 * dot(rough, rough)))) / (1.0 - exp(-kMost)), 1.0);
    // Against the sun it is the other way round: what is thick there lies in its own shade, and the gaps glow.
    const float through = smoothstep(0.2, 0.9, dot(sight, L));
    const float relief = clamp(1.0 + lerp(0.15 * seen1 * (clump - beside) + 0.07 * seen2 * crumb,
                                          -0.09 * (seen0 * tongue + seen1 * clump + seen2 * crumb), through),
                               0.5, 1.5);
    const float fold = clamp(1.0 + 0.05 * (seen0 * tongue + seen1 * clump + seen2 * crumb), 0.8, 1.2);
    [branch] if (cover < 2e-3) return 0.0;

    const float3 P = camera + sight * (max(amount.y - 0.5 * spread, burst.view.x) / ahead);
    // The light strays some decimetres in the water, so a shadow has no sharp edge on it.
    const float3 aside = float3(a.x, 0.0, a.y) * 0.32, up = float3(0.0, 0.32, 0.0);
    float shown = quenchFrame.sunDir.w * 0.25 *
                  (shadowFactor(sunMap, sunMapSampler, P + aside + 0.5 * up, float3(0, 1, 0), 1) +
                   shadowFactor(sunMap, sunMapSampler, P - aside - 0.5 * up, float3(0, 1, 0), 1) +
                   shadowFactor(sunMap, sunMapSampler, P - 0.5 * aside + up, float3(0, 1, 0), 1) +
                   shadowFactor(sunMap, sunMapSampler, P + 0.5 * aside - up, float3(0, 1, 0), 1));
    [branch] if (quenchFrame.cloudShadow.w > 0.0) shown *= quenchCloudShadow(weatherMaps, weatherSampler, P);
    float3 color = burst.drops.z * float3(0.985, 1.0, 1.01) *
                   (quenchFrame.sunColor.rgb * (shown * origin.w * relief / QUENCH_PI) +
                    quenchFrame.skyAmbient.rgb * (sky * fold * fold));
    // At the foot it is still one mass with the sea: the farther the light goes through it, the less red comes back.
    color *= exp(-burst.sea.rgb * (1.6 * state.y * (1.0 - exp(-X))));
    const float4 fog = fogAt(P, camera);
    return float4((color * (1.0 - fog.a) + fog.rgb * fog.a) * cover, cover);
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
    // A string of the sheet, whose drops flew off with nearly one velocity: it grows longer and tears.
    const uint string_ = drop / 18u;
    const float3 F = float3(dropHash(uint3(string_, seed, 17u)) >> 8u) * (1.0 / 16777216.0);
    const float3 G = float3(dropHash(uint3(string_, seed, 53u)) >> 8u) * (1.0 / 16777216.0);
    const float3 h = float3(dropHash(uint3(drop, seed, 91u)) >> 8u) * (1.0 / 16777216.0);
    const float half_ = burst.out_.z, fast = burst.launch.x;
    const float x = clamp(1.7 * F.x - 0.85 + 0.04 * (h.y - 0.5) / half_, -1.0, 1.0);
    const float t = burst.place.w - startOf(x) - 0.03 * h.x;
    if (t < 0.03) return v;
    // They leave the sheet at its lip and its edges, and fly on a little ahead of it.
    const float lane = (G.x + G.y - 1.0) * 0.9, climb = burst.fan.x + burst.fan.y * lane;
    const float top = lobesAt(dropNoiseTex, dropNoiseSampler, x * half_, climb, 0.7).x * (1.0 - 0.45 * lane * lane);
    const float speed = fast * top * (0.55 + 0.60 * sqrt(F.y)) * (1.0 - 0.16 * h.x * h.x);
    const float thrown = climb + 0.05 * (h.y - 0.5), aside = burst.launch.z + burst.wind.w * x + 0.05 * (h.z - 0.5);
    // Small ones are held back by the air and go with the wind. Those of one string are much alike, or the air would
    // sort them apart.
    const float size = 0.0011 * exp(1.7 * pow(lerp(F.z, h.z, 0.35), 3.0)); // radius (m), 1.1 to 6 mm
    const float drag = clamp(0.0021 / size, 0.35, 1.9);
    const float down = burst.fan.w / fast;
    const float2 f = flightOf(drag, t) + float2(down, 0.0);
    const float3 go = float3(aside, sin(thrown), cos(thrown)) * speed, wind = burst.wind.xyz;
    const float3 q = float3(x * half_, -burst.fan.w * sin(burst.fan.x), -burst.fan.w * cos(burst.fan.x)) + go * f.x +
                     wind * (t + down - f.x) - float3(0.0, f.y, 0.0);
    if (q.y < -0.2) return v;
    const float kept = exp(-drag * t);
    const float3 now_ = go * kept + wind * (1.0 - kept) - float3(0.0, kGravity / drag * (1.0 - kept), 0.0);
    const float2 o = burst.out_.xy, b = float2(-o.y, o.x);
    const float3 P = burst.place.xyz + float3(b.x * q.x + o.x * q.z, q.y, b.y * q.x + o.y * q.z);
    const float3 V = float3(b.x * now_.x + o.x * now_.z, now_.y, b.y * now_.x + o.y * now_.z);
    const float4 head = mul(burst.viewProjStable, float4(P, 1.0));
    const float4 tail = mul(burst.viewProjStable, float4(P - V * burst.drops.y, 1.0));
    if (head.w < 0.3 || tail.w < 0.3) return v;
    const float2 pixels = 0.5 * burst.target.xy;
    const float2 h2 = head.xy / head.w, t2 = tail.xy / tail.w;
    float2 run = (h2 - t2) * pixels;
    const float length_ = length(run);
    run = length_ > 1e-3 ? run / length_ : float2(0.0, 1.0);
    const float radius = size * burst.view.y / head.w; // pixels
    const float shown = max(radius, 0.5);
    // Thinner than a pixel it is fainter, by the area that it covers: from afar no dot is left of it, the sheet stands
    // for it. A streak spreads what the drop hides over its way.
    const float thin = min(radius / shown, 1.0);
    const float faint = thin * thin * (2.0 * shown / (2.0 * shown + length_) * 0.6 + 0.4);
    const float2 c = float2(vid & 1u ? 1.0 : -1.0, vid & 2u ? 1.0 : -1.0);
    const float2 side = float2(-run.y, run.x);
    const float2 offset = side * (c.x * (shown + 0.5)) + run * (c.y * (0.5 * length_ + shown + 0.5));
    const float2 middle = 0.5 * (h2 + t2);
    v.position = float4(middle + offset / pixels, head.z / head.w, 1.0);
    v.at = c;
    // A drop is clear: most of what it shows stands behind it. It adds some of the sky and, against the sun, a spark.
    const float3 sight = normalize(P - quenchFrame.cameraPos.xyz);
    const float forward = min(phaseHG(dot(sight, quenchFrame.sunDir.xyz), 0.80), 9.0);
    const float3 sun = quenchFrame.sunColor.rgb * (quenchFrame.sunDir.w / QUENCH_PI);
    const float young = 1.0 - smoothstep(0.1, 0.45, t); // it still is a part of the white lip
    const float3 light = burst.drops.z * (sun * (0.45 + 0.45 * forward) + quenchFrame.skyAmbient.rgb * 0.9);
    const float4 fog = fogAt(P, quenchFrame.cameraPos.xyz);
    const float cover = saturate(faint) * lerp(0.34, 0.85, young) * smoothstep(-0.2, 0.1, q.y);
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
