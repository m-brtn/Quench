// The water that a blow throws into the air (Scene::burstWater; docs/water.md, "Surf on rocks and walls"): a crest that
// strikes a rock or a wall. Drawn after TAA and upscaling over the image, against the depth of the scene.
//
// Nothing is stepped. Every drop flew off at one moment with one velocity, so a place in the air belongs, at a given
// time, to the one velocity that brings water there by now: with a drag of k, after t seconds, a drop thrown with v has
// flown v (1 - exp(-k t)) / k and fallen g / k (t - (1 - exp(-k t)) / k). The sheet's shape and its clumps are laid down
// in those velocities. So they open with the sheet, tear as it grows, and fall back with it.
//
// The bursts are put together first and shaded once. Into four targets of half the image's size each burst, the farthest
// first, writes how much white water stands along a line of sight, how far away, how the light reaches it and where it
// came from:
//
//   0: X, X z, X spread of z, X octave       (X: white water on the line of sight, as an optical depth)
//   1: sunlight, sky, going to pieces, 1     (the light from 0 to 1; -1: still one piece with the sea, 1: torn)
//   2: from (x, y, z), 1                     (the place that the water sprang from)
//   3: velocity (x, y, z), 1                 (and with what velocity)
//
// The first adds up. In the others a burst covers those behind it: 1 as far as its water hides them, 2 and 3 by a weight
// that changes as softly as the bursts are wide. Mixed by the amount of water, which leaps from clump to clump, the grain
// of two bursts would be stirred into a marble of veins, and the folds of five into an even white.
//
// A pass at the image's size then cuts that at the stones, tears its edge into clumps, lights it and lays it over the
// image.
//
//   surf_burst_vs/surf_sum_fs: one burst, marched within its box
//   surf_shade_fs (a fullscreen triangle): all of them, shaded
//
// That is the milk in the middle and the light in it. What the eye knows a splash by is drawn of pieces, by the ten
// thousand: as a volume whitewater looks like smoke. The sheet tears into holes, their rims stretch into threads, which
// bead and break, and the finer a drop is the more there are of its kind, their number falling with r^-2.5 (Watanabe and
// Ingram 2016, https://doi.org/10.1098/rspa.2016.0423). A piece is a hand's width of that: short fingers that hang
// together and a hundred drops about them, one of a sheet of them that is made once. It opens as it flies, its threads
// grow thin, and in the end it goes over into loose drops. Nothing is stored of a piece: it has a number, and from that
// its place on the line and its velocity. All of them add up to a field, whose level line is the skin of the water: so
// neighbours flow together into lumps, and stand alone where they are far apart.
//
//   surf_drop_vs/surf_drop_fs: the pieces and the single drops (3 vertices each) into the field: water (1 at the heart
//                              of a drop), what is
//                              finer than a pixel (as an optical depth), and how far away both are
//
// Bindings: vertex and fragment uniform slot 0 FrameUniforms, 1 SurfUniforms. Vertex of the drops 0: the noise, and of
// their fragment 0: the depth, 1: the sheet of pieces. Fragment of the sums 0: the depth, 1: the
// noise. Of the shade 0: the depth, 1: the noise, 2..5: the sums, 6: the sun's shadow maps, 7: the weather's maps,
// 8: the field of the drops.

#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"

#include "SurfUniforms.h"

cbuffer SurfBlock : QUENCH_UNIFORM(1) {
    SurfUniforms burst;
};

static const float kGravity = 9.81;
static const float kNear = 7.0; // how much more a metre nearer to the eye counts in the field of the drops (1 / m)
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

// The clumps of one size (m) in the water that sprang from a place (m) with a velocity (m/s): a normal distribution with
// a deviation of one. They fly with the water. Left alone they would grow longer in the air and not
// along the line, and comb it: so each pattern is used while the flight doubles and hands over to one twice as fine.
// `round_`: 1 round clumps with seams between them, 0 an even grain.
float clumpsAt(Texture3D<float4> noise, SamplerState s, float3 line_, float3 velocity, float octave, float size, float pixel,
               float round_, out float seen) {
    const float turns = 1.0 / (4.0 * size); // the noise has four cells a side
    const float first = floor(octave), share = octave - first, flown = kFirst * exp2(first);
    // Its finest grain is two pixels wide: dots of single pixels would glitter.
    const float level = max(log2(pixel * turns * 64.0) + 0.5, 0.0);
    seen = 1.0 - smoothstep(3.1, 5.1, level);
    [branch] if (seen <= 0.0) return 0.0;
    const float3 one = mul(kAskew, line_ + velocity * flown), two = mul(kAskew, line_ + velocity * (2.0 * flown));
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
#elif defined(QUENCH_ENTRY_surf_drop_vs)
Texture3D<float4> noiseTex : QUENCH_TEXTURE(0);
SamplerState noiseSampler : QUENCH_SAMPLER(0);
#endif

#if defined(QUENCH_ENTRY_surf_sum_fs) || defined(QUENCH_ENTRY_surf_drop_vs)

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
    const float3 blown = burst.wind.xyz * (0.35 * max(sheet.age - f.x, 0.0));
    const float4 w = thrownTo(q, f, blown);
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
        const float line_ = w.x * half_;
        const float3 velocity = float3((q.x - blown.x - line_) / f.x, u * fast * sin(w.z), u * fast * cos(w.z));
        float seen;
        const float n = clumpsAt(noiseTex, noiseSampler, float3(line_ + 1.7 * burst.out_.w, 0.0, 0.0), velocity,
                                 log2(f.x / kFirst), burst.look.y, burst.view.w, 0.3, seen);
        g += seen * n * (0.07 + 0.10 * saturate(lip) + 0.05 * torn) * smoothstep(0.0, 0.2, sheet.age);
    }
    return g;
}

#endif

#if defined(QUENCH_ENTRY_surf_sum_fs)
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
    float4 state : SV_Target1;
    float4 line_ : SV_Target2;
    float4 flight : SV_Target3;
};

BurstSums surf_sum_fs(BurstVaryings i) {
    BurstSums o_;
    o_.amount = 0.0;
    o_.state = 0.0;
    o_.line_ = 0.0;
    o_.flight = 0.0;
    const float2 uv = i.position.xy * burst.sums.zw;
    const float3 camera = quenchFrame.cameraPos.xyz;
    const float3 sight = quenchViewRay(uv);
    const float2 o = burst.out_.xy, a = float2(-o.y, o.x);
    const float3 from = camera - burst.place.xyz;
    const float3 eye = float3(dot(from.xz, a), from.y, dot(from.xz, o));
    const float3 way = float3(dot(sight.xz, a), sight.y, dot(sight.xz, o));
    const float fast = burst.launch.x;
    {
        // The grain is laid out on a plane through the burst that faces the eye, by the velocity that brings water there.
        // That changes smoothly and evenly over the image. Taken at the front of the water it would leap from clump to
        // clump and leave rings around each of them. Written also where a stone hides the burst.
        const float age = burst.place.w;
        const float2 f = sheetFlight(age);
        const float3 middle = float3(0.0, 0.35 * burst.high.y, 0.0), facing = normalize(eye - middle);
        const float3 q = eye + way * (dot(middle - eye, facing) / min(dot(way, facing), -0.05));
        const float3 blown = burst.wind.xyz * (0.35 * max(age - f.x, 0.0));
        const float4 w = thrownTo(q, f, blown);
        const float sprang = w.x * burst.out_.z;
        const float3 v = float3((q.x - blown.x - sprang) / f.x, w.y * fast * sin(w.z), w.y * fast * cos(w.z));
        const float3 line_ = burst.place.xyz + float3(a.x * sprang, 0.0, a.y * sprang) -
                             burst.fan.w * float3(o.x * cos(burst.fan.x), sin(burst.fan.x), o.y * cos(burst.fan.x));
        const float bump = (1.0 - smoothstep(0.5, 1.25, w.y)) * (1.0 - smoothstep(0.5, 1.25, abs(w.x))) *
                                 (1.0 - 0.9 * smoothstep(0.8, 1.2, age / burst.fan.z)) +
                             0.02;
        // One far behind has no say in the grain of a near one, not even through its soft edge.
        const float nearer = clamp(burst.look.z / max(length(from), 1.0), 0.18, 1.0);
        const float weight = bump * nearer * nearer * nearer * nearer;
        // From a place that both passes know: half floats hold no more than some metres to the millimetre.
        o_.line_ = weight * float4(line_ - camera - sight * burst.look.z, 1.0);
        o_.flight = weight * float4(a.x * v.x + o.x * v.z, v.y, a.y * v.x + o.y * v.z, 1.0);
    }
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

    const float3 L = quenchFrame.sunDir.xyz;
    const float3 toSun = float3(dot(L.xz, a), L.y, dot(L.xz, o));
    // Drops throw most of the light on: a burst against the sun glows at its thin edges.
    const float turn = dot(sight, L), forward = min(0.45 + 0.35 * phaseHG(turn, 0.72), 1.05);
    const float spark = min(0.3 + phaseHG(turn, 0.74), 1.7);

    float X = 0.0, lit = 0.0, seen = 0.0, torn = 0.0, whole = 0.0;
    float2 far = 0.0; // its mean and its mean square
    float open_ = 0.0; // how much of the sky it sees
    float loose = 0.0, sunny = 1.0; // the drops around the body, and how much of the sun gets to them past it
    {
        const float age = burst.place.w;
        const float2 f = sheetFlight(age), f0 = sheetFlight(max(age - burst.air.w, 0.0));
        float s0 = start, s1 = end;
        cutToFan(eye, way, 0.5 * (f + f0), burst.wind.xyz * (0.35 * max(age - f.x, 0.0)), kOpen * burst.fan.y,
                 1.15 * fast * f.x, f.y - f0.y, s0, s1);
        Sheet sheet, other;
        // Where it begins on this line of sight: in steps as long as it is away, then between the last two. Found well,
        // or the steps of the looks would show on its surface.
        float entry = -1.0;
        [branch] if (s1 > s0) {
            const int tries = 4 * int(burst.low.w);
            const float thick = 0.40 * fast * f.x * burst.fan.y;
            // Next to it no longer than a clump, or it would step over those that stand out of it.
            const float least = max((s1 - s0) / float(tries), burst.view.w > 0.0 ? 0.28 * burst.look.y : 0.15 * thick);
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
                const float h = max(0.24 * burst.look.y, 1.5 * burst.view.w);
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
                const float s = m0 + (float(k) + 0.5) * stride;
                const float x = mistAt(eye + way * s) * smoothstep(0.25, 2.4, s) * stride;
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
    const float hides = 1.0 - exp(-X);
    o_.amount = kept * float4(X, far.x, X * spread, X * log2(sheetFlight(burst.place.w).x / kFirst));
    o_.state = hides * float4(lit / seen, open_ / seen, (torn - whole) / X, 1.0);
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
Texture2D<float4> stateTex : QUENCH_TEXTURE(3);
SamplerState stateSampler : QUENCH_SAMPLER(3);
Texture2D<float4> lineTex : QUENCH_TEXTURE(4);
SamplerState lineSampler : QUENCH_SAMPLER(4);
Texture2D<float4> flightTex : QUENCH_TEXTURE(5);
SamplerState flightSampler : QUENCH_SAMPLER(5);
Texture2DArray<float> sunMap : QUENCH_TEXTURE(6);
SamplerState sunMapSampler : QUENCH_SAMPLER(6);
Texture2D<float4> weatherMaps : QUENCH_TEXTURE(7);
SamplerState weatherSampler : QUENCH_SAMPLER(7);
Texture2D<float4> fieldTex : QUENCH_TEXTURE(8);
SamplerState fieldSampler : QUENCH_SAMPLER(8);

// How far the foremost water at a place stands out towards the eye, from the sum of exp(kNear * nearness) of its drops (m).
float skinAt(float2 uv) { return log(fieldTex.SampleLevel(fieldSampler, uv, 0.0).z + 2e-3) / kNear; }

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
    float4 amount = 0.0, state = 0.0, from = 0.0, flight = 0.0;
    for (int k = 0; k < 4; ++k) {
        const float2 at = float2(k & 1 ? h1.x : h0.x, k & 2 ? h1.y : h0.y);
        const float weight = (k & 1 ? g1.x : g0.x) * (k & 2 ? g1.y : g0.y);
        amount += weight * amountTex.SampleLevel(amountSampler, at, 0.0);
        state += weight * stateTex.SampleLevel(stateSampler, at, 0.0);
        from += weight * lineTex.SampleLevel(lineSampler, at, 0.0);
        flight += weight * flightTex.SampleLevel(flightSampler, at, 0.0);
    }
    float X = amount.x;
    const float per = 1.0 / max(X, 1e-4);
    amount *= per;
    const float hides = state.w;
    state /= max(state.w, 1e-4);
    flight /= max(from.w, 1e-5);
    const float torn = max(state.z, 0.0), whole = max(-state.z, 0.0), octave = amount.w;
    const float3 camera = quenchFrame.cameraPos.xyz;
    const float3 sight = quenchViewRay(uv);
    float3 line_ = from.xyz / max(from.w, 1e-5) + sight * burst.look.z;
    // How far apart two pixels look at the water: farther than they are wide where its pattern is pressed together.
    const float flown = kFirst * exp2(octave);
    const float jump = max(length(ddx(line_) + ddx(flight.xyz) * flown), length(ddy(line_) + ddy(flight.xyz) * flown));
    line_ += camera;
    const float4 field = fieldTex.SampleLevel(fieldSampler, uv, 0.0);
    [branch] if (X < 2e-3 && field.x + field.y < 2e-3) return 0.0;
    const float ahead = max(dot(sight, quenchFrame.cameraFwd.xyz), 1e-3);
    const float pixel = amount.y / burst.view.y; // m
    // The farthest of the pixels around: the image below has passed its temporal filter, whose soft rims reach a pixel
    // beyond the depth. Cut at that, the water would leave a dark line along the crest before its foot.
    const float2 rim = 0.85 * burst.target.zw;
    const float away = min(min(depthTex.SampleLevel(depthSampler, uv + float2(0.0, rim.y), 0.0),
                               depthTex.SampleLevel(depthSampler, uv - float2(0.0, rim.y), 0.0)),
                           min(depthTex.SampleLevel(depthSampler, uv + float2(rim.x, 0.0), 0.0),
                               depthTex.SampleLevel(depthSampler, uv - float2(rim.x, 0.0), 0.0)));
    const float scene = burst.view.x / max(away, 1e-7);
    const float spread = max(amount.z, 1.5 * pixel);
    // Of water that lies behind the crest of a wave nothing shows through it.
    X *= normalBelow((scene - amount.y) / clamp(spread, 1.5 * pixel, max(0.12, 1.5 * pixel)) - 0.5);

    // Broad folds and the side of them that looks at the sun. What is finer is drawn as threads and drops.
    const float3 L = quenchFrame.sunDir.xyz;
    const float across = max(pixel, jump), size = burst.look.y;
    float seen0 = 0.0, seen1 = 0.0, unused;
    const float tongue = clumpsAt(noiseTex, noiseSampler, line_ + 1.9, flight.xyz, octave, 1.1 * size, across, 0.45, seen0);
    const float beside =
        clumpsAt(noiseTex, noiseSampler, line_ + 1.9 + 0.28 * size * L, flight.xyz, octave, 1.1 * size, across, 0.45, unused);
    const float grain = clumpsAt(noiseTex, noiseSampler, line_, flight.xyz, octave, 0.2 * size, across, 0.0, seen1);

    // The milk has no rim of its own: where it is thin the drops are all there is, and some mist.
    X *= lerp(0.06, 0.6, smoothstep(0.8, 3.0, X));
    const float thin = 1.0 - smoothstep(0.3, 2.2, X), tear = max(thin, 0.45 * torn);
    const float2 rough = float2(seen0, seen1) * lerp(float2(0.12, 0.05), float2(0.32, 0.20), tear);
    const float n = dot(rough, float2(tongue, grain));
    const float cover = min((1.0 - exp(-X * exp(n - 0.25 * dot(rough, rough)))) / (1.0 - exp(-kMost)), 1.0);
    // Against the sun it is the other way round: what is thick there lies in its own shade, and the gaps glow.
    const float through = smoothstep(0.2, 0.9, dot(sight, L));
    const float relief =
        clamp(1.0 + seen0 * lerp(0.20 * (tongue - beside), -0.09 * tongue, through), 0.6, 1.4);
    // What lies between two clumps sees less of the light from all sides.
    const float fold = clamp(0.95 + 0.12 * seen0 * tongue + 0.03 * seen1 * grain, 0.6, 1.15);
    // The skin of the drops: closed where the field is as strong as at the rim of a single one.
    const float2 step_ = burst.field.zw;
    const float2 slope = float2(fieldTex.SampleLevel(fieldSampler, uv + float2(0.7 * step_.x, 0.0), 0.0).x -
                                    fieldTex.SampleLevel(fieldSampler, uv - float2(0.7 * step_.x, 0.0), 0.0).x,
                                fieldTex.SampleLevel(fieldSampler, uv + float2(0.0, 0.7 * step_.y), 0.0).x -
                                    fieldTex.SampleLevel(fieldSampler, uv - float2(0.0, 0.7 * step_.y), 0.0).x);
    const float skin = saturate((field.x - 0.42) / max(0.9 * length(slope), 0.10) + 0.5);
    const float fine = 1.0 - exp(-field.y);
    const float drops = 1.0 - (1.0 - skin) * (1.0 - fine);
    const float whole_ = 1.0 - (1.0 - drops) * (1.0 - cover);
    [branch] if (whole_ < 2e-3) return 0.0;
    // Its relief at four sizes: a drop, a piece, a clump and a fold of them. Each is lit on the side of the sun and dark in its hollows.
    const float here = skinAt(uv), metre = burst.view.y / max(field.w / max(field.x + field.y, 1e-4), 0.5); // pixels
    const float4 reach = max(float4(0.012, 0.045, 0.15, 0.45) * metre, float4(1.0, 2.5, 6.0, 15.0));
    float2 lean = 0.0;
    float hollow = 0.0;
    for (int i = 0; i < 4; ++i) {
        const float turn = i & 1 ? 0.7071 : 0.0, r = reach[i];
        const float2 u = float2(i & 1 ? 0.7071 : 1.0, turn), w = float2(-u.y, u.x);
        const float a = skinAt(uv + u * r * step_), b = skinAt(uv - u * r * step_);
        const float c = skinAt(uv + w * r * step_), d = skinAt(uv - w * r * step_);
        const float wide = r / metre;
        lean += float4(0.14, 0.24, 0.45, 0.60)[i] * clamp((u * (b - a) + w * (d - c)) / (2.0 * wide), -2.5, 2.5);
        hollow += float4(0.10, 0.22, 0.45, 0.65)[i] * clamp((0.25 * (a + b + c + d) - here) / wide, -1.0, 1.0);
    }
    const float3 forward = quenchFrame.cameraFwd.xyz;
    const float3 right = normalize(cross(forward, float3(0.0, 1.0, 0.0)) + float3(1e-5, 0.0, 0.0)), top = cross(right, forward);
    const float3 N = normalize(right * lean.x - top * lean.y - 0.8 * forward);
    const float deep = exp(-0.5 * max(hollow, 0.0)) * (1.0 + 0.10 * saturate(-hollow));
    // Light that strays in the foam wraps round a clump. Against the sun its thin places glow.
    const float facing = saturate((dot(N, L) + 0.45) / 1.45);
    const float lump = lerp(0.46 + 0.70 * facing, 0.62 + 0.55 * exp(-0.35 * field.x) + 0.25 * facing, through) * deep;
    const float above = lerp(0.66, 1.05, saturate(0.5 + 0.5 * N.y)) * deep * deep;
    const float drawn = drops / whole_;
    const float inMilk = saturate(3.0 * hides);
    const float light = lerp(relief * lerp(fold, 1.0, through), lump, drawn) * lerp(0.85, state.x, inMilk);
    const float open = lerp(fold * fold, above, drawn) * lerp(0.92, state.y, inMilk);
    amount.y = lerp(amount.y, field.w / max(field.x + field.y, 1e-4), field.x + field.y > 1e-3 ? max(drawn, X < 2e-2 ? 1.0 : 0.0) : 0.0);
    const float3 P = camera + sight * (max(amount.y - 0.5 * spread, burst.view.x) / ahead);
    // The light strays some decimetres in the water, so a shadow has no sharp edge on it.
    const float3 aside = normalize(float3(-sight.z, 0.0, sight.x) + float3(1e-4, 0.0, 0.0)) * 0.32, up = float3(0.0, 0.32, 0.0);
    float shown = quenchFrame.sunDir.w * 0.25 *
                  (shadowFactor(sunMap, sunMapSampler, P + aside + 0.5 * up, float3(0, 1, 0), 1) +
                   shadowFactor(sunMap, sunMapSampler, P - aside - 0.5 * up, float3(0, 1, 0), 1) +
                   shadowFactor(sunMap, sunMapSampler, P - 0.5 * aside + up, float3(0, 1, 0), 1) +
                   shadowFactor(sunMap, sunMapSampler, P + 0.5 * aside - up, float3(0, 1, 0), 1));
    [branch] if (quenchFrame.cloudShadow.w > 0.0) shown *= quenchCloudShadow(weatherMaps, weatherSampler, P);
    float3 color = burst.look.x * float3(0.985, 1.0, 1.01) *
                   (quenchFrame.sunColor.rgb * (shown * light / QUENCH_PI) +
                    quenchFrame.skyAmbient.rgb * open);
    const float3 H = normalize(L - sight / max(length(sight), 1e-4));
    color += quenchFrame.sunColor.rgb * (shown * 0.10 * skin * pow(saturate(dot(N, H)), 60.0));
    // At the foot it is still one mass with the sea: the farther the light goes through it, the less red comes back.
    color *= exp(-burst.sea.rgb * (1.6 * whole * (1.0 - exp(-X))));
    const float4 fog = fogAt(P, camera);
    return float4((color * (1.0 - fog.a) + fog.rgb * fog.a) * whole_, whole_);
}
#endif

#if defined(QUENCH_ENTRY_surf_drop_vs) || defined(QUENCH_ENTRY_surf_drop_fs)
struct DropVaryings {
    float4 position : SV_Position;
    float2 at : TEXCOORD0;                    // from its middle to its rim (1)
    nointerpolation float4 much : TEXCOORD1;  // x: water at its heart, y: the same of what is finer than a pixel, z: how
                                              // far ahead of the eye (m), w: how near to the eye it is for its place (m)
    nointerpolation float4 tiles : TEXCOORD2; // of a piece: xy: its tile in the sheet, zw: that of the drops it ends as
    nointerpolation float3 piece : TEXCOORD3; // x: how much of the one, y: of the other, z: how deep it is (m), 0 for a
                                              // single drop
};
#endif

#if defined(QUENCH_ENTRY_surf_drop_vs)
// Four numbers from 0 to 1 that belong to three others.
float4 chance(int a, int b, int c) {
    uint4 v = uint4(uint(a + 4096), uint(b + 4096), uint(c + 4096), uint(burst.out_.w * 64.0 + 0.5)) * 1664525u + 1013904223u;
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

// Water that flies by itself: its place on the line (-1..1), its speed (m/s) and direction (rad), and what it has of its
// own besides (m/s).
struct Flying {
    float x, speed, angle;
    float3 own;
    float light; // 0: falls as a stone does, 1: so fine that the air holds it up
};

float3 placeOf(Flying w, float time) {
    const float age = max(time - startOf(clamp(w.x, -1.0, 1.0)), 0.0);
    const float2 f = sheetFlight(age);
    const float3 blown = burst.wind.xyz * (0.35 * max(age - f.x, 0.0));
    const float2 from = burst.fan.w * float2(cos(burst.fan.x), sin(burst.fan.x));
    const float way = w.speed * f.x;
    return float3(w.x * (burst.out_.z + burst.wind.w * way) + burst.launch.z * way, sin(w.angle) * way - from.y - f.y * (1.0 - 0.35 * w.light),
                  cos(w.angle) * way - from.x) +
           blown + w.own * f.x;
}

// The knots of the net: `i` along the line, `j` from the middle of the sheet to its lip and beyond, `k` from sheet to
// sheet across the fan.
Flying knotOf(int i, int j, int k) {
    const float4 h = chance(i, j, k), e = chance(i, j, k + 31);
    // A dozen of them fly as one clump, which draws away from the others: there the sheet opens first.
    const int row = j / 3, at = i + 2 * (row & 1);
    const float4 c = chance(at / 4, row, k + 409);
    const float2 place = lerp(float2(i, j), float2(4 * (at / 4) - 2 * (row & 1) + 1.5, 3 * row + 1), 0.38);
    Flying w;
    w.x = -1.06 + 2.12 * (place.x + 0.5 + 0.9 * (h.x - 0.5) + 0.37 * float(k)) / burst.net.x;
    const float up = saturate((place.y + 0.9 * h.y) / max(burst.net.y - 1.0, 1.0));
    const float across = (float(k) + 0.5 + 0.9 * (h.z - 0.5)) / burst.net.z * 2.0 - 1.0;
    const float2 lobes = lobesAt(noiseTex, noiseSampler, w.x * burst.out_.z, burst.fan.x + across * burst.fan.y, 0.7);
    const float lip = lerp(0.03, 1.02, pow(up, 0.85)) + 0.16 * h.w * h.w * h.w * up;
    w.speed = burst.launch.x * lobes.x * lip * (1.0 - 0.22 * across * across);
    w.angle = burst.fan.x + burst.fan.y * (lobes.y + 0.85 * across * (1.0 - 0.25 * lip));
    w.own = ((e.xyz - 0.5) * 0.08 + (c.xyz - 0.5) * float3(0.14, 0.10, 0.26)) * burst.launch.x;
    w.light = 0.0;
    return w;
}

static const float kShutter = 0.010; // s
DropVaryings surf_drop_vs(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    DropVaryings v;
    v.position = float4(0.0, 0.0, -2.0, 1.0);
    v.at = 0.0;
    v.much = 0.0;
    v.tiles = 0.0;
    v.piece = 0.0;
    const int3 net = int3(burst.net.xyz);
    const int id = int(iid), pieces = net.x * net.y * net.z;
    const float time = burst.place.w, life = burst.fan.z;
    // Where there are too many they are fewer and larger, but only as far as nobody can tell their size.
    const float finest = length(burst.place.xyz - quenchFrame.cameraPos.xyz) / burst.view.y;
    const float coarse = clamp(burst.look.w / 0.16, 1.0, max(1.5, finest / 0.008));
    float3 q, before;
    float radius, x;
    float2 turn = float2(0.0, 1.0);
    [branch] if (id < pieces) {
        const int i = id % net.x, j = (id / net.x) % net.y, k = id / (net.x * net.y);
        const float4 h = chance(i, j, k + 61), e = chance(i, j, k + 97);
        Flying w = knotOf(i, j, k);
        w.light = e.w * e.w;
        x = w.x;
        q = placeOf(w, time);
        before = placeOf(w, time - kShutter);
        const float age = max(time - startOf(clamp(x, -1.0, 1.0)), 0.0), t = age / life;
        // It opens as it flies, and there is no more water in it for that.
        const float first = burst.look.w * lerp(0.35, 0.75, h.x * h.x);
        radius = first + (0.010 + 0.020 * h.y) * burst.launch.x * sheetFlight(age).x;
        const float thin = first / radius, breaks = lerp(0.18, 0.62, h.z);
        // It ends where it falls into the sea or among the stones. Of the rest one after another is too fine to be seen.
        const float ends = lerp(0.72, 1.75, e.w * e.w), left = 1.0 - smoothstep(ends, ends + 0.25, t);
        v.piece.x = 1.7 * pow(thin, 1.1) * (1.0 - smoothstep(breaks, breaks + 0.22, t)) * left;
        v.piece.y = lerp(1.5, 0.75, w.light) * pow(thin, 0.7) * smoothstep(breaks - 0.08, breaks + 0.16, t) * left;
        v.piece.z = radius;
        v.tiles = floor(float4(8.0 * e.x, 3.0 * e.y, 8.0 * e.z, 3.0));
        sincos(2.0 * QUENCH_PI * h.w, turn.x, turn.y);
    } else {
        const int drop = id - pieces;
        const float4 h = chance(drop, 7, 211), e = chance(drop, 11, 223), m = chance(drop, 13, 227);
        const int i = min(int(h.x * burst.net.x), net.x - 1), k = min(int(h.z * burst.net.z), net.z - 1);
        Flying w = knotOf(i, min(int(sqrt(h.y) * burst.net.y), net.y - 1), k);
        // Most stay together in a clump about their knot, and the finer and faster they are the farther they have left it.
        const float3 off = float3(e.xyz + m.xyz) - 1.0;
        const float loose = m.w * m.w * m.w;
        w.speed *= lerp(0.985, 1.18, e.w * e.w * e.w * loose);
        w.own += off * ((0.008 + 0.14 * loose) * burst.launch.x);
        w.light = loose;
        x = w.x;
        q = placeOf(w, time) + float3(off.y, off.z, off.x) * (0.45 * burst.look.w);
        before = q - (placeOf(w, time) - placeOf(w, time - kShutter));
        // Their number falls with r^-2.5.
        radius = coarse * min(0.0021 * pow(max(h.w, 1e-3), -0.667), 0.0100);
    }
    const float age = time - startOf(clamp(x, -1.0, 1.0));
    if (age < 0.02 || abs(x) > 1.0) return v;
    const bool single_ = id >= pieces;
    radius *= smoothstep(0.0, 0.12, age);

    const float2 o = burst.out_.xy;
    const float3 P = burst.place.xyz + float3(-o.y * q.x + o.x * q.z, q.y, o.x * q.x + o.y * q.z);
    const float3 forward = quenchFrame.cameraFwd.xyz, sight = P - quenchFrame.cameraPos.xyz;
    const float ahead = dot(sight, forward), pixel = ahead / burst.view.y;
    if (ahead < 0.4) return v;
    // A drop narrower than a pixel is a part of its white.
    const float single = smoothstep(0.45, 0.95, radius / pixel);
    const float rim = single_ ? max(1.75 * radius, 1.3 * pixel) : radius;
    // Against the middle of the sheet at its height.
    const float f = sheetFlight(max(age, 0.0)).x;
    const float middle = cos(burst.fan.x) * (0.55 * burst.launch.x * f - burst.fan.w);
    const float nearer = (q.z - middle) * -dot(float3(o.x, 0.0, o.y), forward);
    v.much = float4(single, (1.0 - single) * 3.0 * radius * radius / (rim * rim), ahead, nearer);
    const float3 right = normalize(cross(forward, float3(0.0, 1.0, 0.0)) + float3(1e-5, 0.0, 0.0)), top = cross(right, forward);
    // Drawn out along its way for as long as a shutter stands open.
    const float3 d = q - before, gone = float3(-o.y * d.x + o.x * d.z, d.y, o.x * d.x + o.y * d.z);
    float2 way = float2(dot(gone, right), dot(gone, top));
    const float far_ = length(way), stretch = min(far_ / (2.0 * rim), 3.0);
    way = far_ > 1e-5 ? way / far_ : float2(0.0, 1.0);
    v.much.xy *= 1.0 / (1.0 + 0.45 * stretch);
    const float2 corner = vid == 0u ? float2(0.0, 2.0) : float2(vid == 1u ? -1.7321 : 1.7321, -1.0);
    const float2 to = way * (corner.y * (1.0 + stretch)) + float2(way.y, -way.x) * corner.x;
    v.at = float2(corner.x * turn.y - corner.y * turn.x, corner.x * turn.x + corner.y * turn.y);
    v.position = mul(burst.viewProjStable, float4(P + (right * to.x + top * to.y) * rim, 1.0));
    return v;
}
#endif

#if defined(QUENCH_ENTRY_surf_drop_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture2D<float4> pieceTex : QUENCH_TEXTURE(1);
SamplerState pieceSampler : QUENCH_SAMPLER(1);

float4 surf_drop_fs(DropVaryings v) : SV_Target0 {
    const float inside = 1.0 - dot(v.at, v.at);
    [branch] if (inside <= 0.0) discard;
    const float scene =
        burst.view.x / max(depthTex.SampleLevel(depthSampler, v.position.xy * burst.field.zw, 0.0), 1e-7);
    float2 water = v.much.xy * (inside * inside);
    float stands = v.much.w;
    [branch] if (v.piece.z > 0.0) {
        // One of eight by four, whose drops are single ones until the sheet is read too coarsely for that.
        const float2 at = v.at * (0.5 * 126.0 / 128.0) + 0.5;
        const float level = log2(max(max(length(ddx(v.at)), length(ddy(v.at))) * 63.0, 1.0));
        const float4 one = pieceTex.SampleLevel(pieceSampler, (v.tiles.xy + at) * float2(0.125, 0.25), min(level, 4.0));
        const float4 two = pieceTex.SampleLevel(pieceSampler, (v.tiles.zw + at) * float2(0.125, 0.25), min(level, 4.0));
        const float fine = smoothstep(1.2, 3.2, level);
        const float2 sum = 2.5 * float2(v.piece.x * one.x, v.piece.y * two.x);
        water = float2((sum.x + sum.y) * (1.0 - fine), 1.3 * fine * (v.piece.x * one.z + v.piece.y * two.z));
        stands += v.piece.z * (2.0 * (sum.x * one.y + sum.y * two.y) / max(sum.x + sum.y, 1e-4) - 1.0);
    }
    water *= (saturate((scene - v.much.z) / 0.06 + 0.5) * smoothstep(0.4, 1.4, v.much.z));
    const float all = water.x + water.y;
    return float4(water, all * exp(clamp(kNear * stands - 1.5, -9.0, 5.5)), all * v.much.z);
}
#endif
