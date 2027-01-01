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

// How far the foremost of the puffs at a place stands out towards the eye (m). The drops have no say in it: they would
// pit the body.
float skinAt(float2 uv) { return log(amountTex.SampleLevel(amountSampler, uv, 0.0).z + 2e-3) / kNear; }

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
                 amountTex.SampleLevel(amountSampler, float2(k & 1 ? h1.x : h0.x, k & 2 ? h1.y : h0.y), 0.0);
    const float4 drops = fieldTex.SampleLevel(fieldSampler, uv, 0.0);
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
    // Against the sun it is the other way round: what is thick there lies in its own shade, and the gaps glow.
    const float through = smoothstep(0.2, 0.9, dot(sight, L));
    const float2 step_ = burst.field.zw;
    // Its relief at four sizes: a drop, a piece, a clump and a fold of them. Each is lit on the side of the sun and dark in its hollows.
    const float here = skinAt(uv), metre = burst.view.y / max(field.w / field.x, 0.5); // pixels
    const float4 reach = max(float4(0.03, 0.10, 0.28, 0.75) * metre, float4(1.5, 4.0, 10.0, 24.0));
    float2 lean = 0.0;
    float hollow = 0.0;
    for (int i = 0; i < 4; ++i) {
        const float turn = i & 1 ? 0.7071 : 0.0, r = reach[i];
        const float2 u = float2(i & 1 ? 0.7071 : 1.0, turn), w = float2(-u.y, u.x);
        const float a = skinAt(uv + u * r * step_), b = skinAt(uv - u * r * step_);
        const float c = skinAt(uv + w * r * step_), d = skinAt(uv - w * r * step_);
        const float wide = r / metre;
        lean += float4(0.05, 0.16, 0.45, 0.70)[i] * clamp((u * (b - a) + w * (d - c)) / (2.0 * wide), -2.5, 2.5);
        hollow += float4(0.04, 0.12, 0.35, 0.60)[i] * clamp((0.25 * (a + b + c + d) - here) / wide, -1.0, 1.0);
    }
    const float3 forward = quenchFrame.cameraFwd.xyz;
    const float3 right = normalize(cross(forward, float3(0.0, 1.0, 0.0)) + float3(1e-5, 0.0, 0.0)), top = cross(right, forward);
    const float3 N = normalize(right * lean.x - top * lean.y - 0.8 * forward);
    const float deep = exp(-0.5 * max(hollow, 0.0)) * (1.0 + 0.10 * saturate(-hollow));
    // Light that strays in the foam wraps round a clump. Against the sun its thin places glow.
    const float facing = saturate((dot(N, L) + 0.45) / 1.45);
    const float heap = field.y / max(field.z, 1e-5);
    const float lump = heap * lerp(0.56 + 0.80 * facing, 0.72 + 0.55 * exp(-0.35 * field.x) + 0.25 * facing, through) * deep;
    const float above = lerp(0.66, 1.05, saturate(0.5 + 0.5 * N.y)) * deep * deep;
    const float light = lump, open = above;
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
    nointerpolation float4 tile : TEXCOORD2; // xy: its tile in the sheet of drops, z: 1: a clump of them, 0: one alone or a
                                             // puff, w: over what depth it goes into what stands behind it (m)
    nointerpolation float2 turn : TEXCOORD3; // of its tile, the cosine and the sine; its length: how deep it is (m)
};
#endif

#if defined(QUENCH_ENTRY_surf_drop_vs)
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

// Where the water of a sheet draws together: away from the middle of the cells of one size (m) and to the seams between
// them, no farther than `far` of that size. So holes open in it, and what was between them are the strands of a net.
float3 drawn(float3 at, float size, float far) {
    const float3 p = mul(kAskew, at) / (4.0 * size) + 0.173 * burst.out_.w;
    const float h = 1.0 / 16.0;
    const float3 g = float3(noiseTex.SampleLevel(noiseSampler, p + float3(h, 0.0, 0.0), 2.0).r -
                                noiseTex.SampleLevel(noiseSampler, p - float3(h, 0.0, 0.0), 2.0).r,
                            noiseTex.SampleLevel(noiseSampler, p + float3(0.0, h, 0.0), 2.0).r -
                                noiseTex.SampleLevel(noiseSampler, p - float3(0.0, h, 0.0), 2.0).r,
                            noiseTex.SampleLevel(noiseSampler, p + float3(0.0, 0.0, h), 2.0).r -
                                noiseTex.SampleLevel(noiseSampler, p - float3(0.0, 0.0, h), 2.0).r);
    return mul(g, kAskew) * (-far * size / (length(g) + 0.10));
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
    // Puffs of spray too fine for the eye make the body. Clumps of some dozen drops stand at its rim, and every second
    // of those is a drop that has come off the rest.
    const bool puff = burst.field.x > 0.5, single = !puff && (iid & 1u) == 1u;

    const float line_ = 2.0 * q.x - 1.0, across = 2.0 * q.z - 1.0;
    const float up = single ? sqrt(q.y) : puff ? 0.84 * q.y : pow(q.y, 0.6);
    // The sheet has broad lobes, and its lip has points, each drawn out of the water below it.
    const float2 lobes = lobesAt(noiseTex, noiseSampler, line_ * half_, burst.fan.x + across * burst.fan.y, 0.7);
    const float point_ = noiseTex.SampleLevel(noiseSampler,
        mul(kAskew, float3(line_ * half_, 0.6 * across, 3.1)) / (4.0 * burst.look.w) + 0.31 * burst.out_.w, 2.0).r - 0.5;
    const float lip = lerp(0.05, 1.0, pow(up, 0.85));
    float speed = 1.10 * burst.launch.x * lobes.x * lip * (1.0 - 0.18 * across * across) * (1.0 - 0.35 * line_ * line_ * line_ * line_);
    speed *= 1.0 + 1.1 * point_ * up * up;
    const float angle = burst.fan.x + burst.fan.y * (lobes.y + 0.8 * across * (1.0 - 0.25 * lip));
    const float3 way = float3(0.0, sin(angle), cos(angle));
    // It leaves the stone over a while, the fastest first.
    const float age = time - startOf(line_) - 0.10 * life * (1.0 - up);
    if (age < 0.0) return v;
    const float2 f = sheetFlight(age), g = sheetFlight(max(age - kShutter, 0.0));
    const float t = age / life;

    // The net is laid out where the water is in the middle of its flight, and it opens as the sheet grows.
    const float far_ = sheetFlight(0.45 * life).x;
    const float3 there = float3(line_ * (half_ + burst.wind.w * speed * far_), 0.0, 0.0) + way * (speed * far_);
    const float size = burst.look.w;
    float3 own = drawn(there, size, 0.34) + drawn(there + 7.7, 0.36 * size, 0.30);
    const float3 stray = (e.xyz + chance(iid + 77777u).xyz - 1.0);
    // The air takes the finest apart.
    own += stray * size * (single ? 0.40 : puff ? 0.10 + 0.40 * smoothstep(0.25, 1.1, t) : 0.06);
    const float opens = f.x / far_;
    const float light = puff ? 0.6 * e.w * e.w : single ? 0.0 : 0.15 * e.w;
    const float3 foot = burst.fan.w * float3(0.0, sin(burst.fan.x), cos(burst.fan.x));
    const float3 blown = burst.wind.xyz * (lerp(0.35, 1.0, light) * max(age - f.x, 0.0));
    const float3 d0 = float3(line_ * burst.wind.w, 0.0, 0.0) + way + float3(burst.launch.z, 0.0, 0.0);
    float3 at = float3(line_ * half_, 0.0, 0.0) + d0 * (speed * f.x) - foot + blown + own * opens;
    at.y -= f.y * (1.0 - 0.5 * light);
    float3 gone = (d0 * speed + own / far_) * (f.x - g.x);
    gone.y -= (f.y - g.y) * (1.0 - 0.5 * light);
    if (at.y < -1.2) return v;

    const float2 o = burst.out_.xy;
    const float3 P = burst.place.xyz + float3(-o.y * at.x + o.x * at.z, at.y, o.x * at.x + o.y * at.z);
    const float3 forward = quenchFrame.cameraFwd.xyz, sight = P - quenchFrame.cameraPos.xyz;
    const float ahead = dot(sight, forward), pixel = ahead / burst.view.y;
    if (ahead < 0.4) return v;
    // How wide it is, and how white for that. A puff grows, and never hides what is behind it alone: no ball is seen.
    const float mean = burst.net.y, pull = smoothstep(0.0, 0.7, t);
    float radius = mean * (0.45 + 0.95 * e.w * e.w) * lerp(0.8, 1.2, pull), much;
    if (puff) radius = mean * (0.6 + 0.9 * e.w) * lerp(0.7, 2.1, pull) * lerp(1.15, 0.5, up * up);
    if (single) radius = min(0.005 * pow(max(e.w, 1e-2), -0.6), 0.028);
    const float rim = max(radius, 1.1 * pixel);
    if (puff) much = min(burst.net.z / (rim * rim), 0.22) * smoothstep(1.0, 4.0, ahead);
    else if (single) much = 2.5 * min(radius * radius / (rim * rim), 1.0);
    else much = 1.5 * radius * radius / (rim * rim);
    // The spray is gone before the last drops are down.
    much *= (puff ? 1.0 - smoothstep(0.55, 1.25, t) : 1.0) * smoothstep(0.0, 0.03, age);
    v.tile = float4(floor(float2(8.0 * e.x, 4.0 * e.y)), puff ? -1.0 : single ? 0.0 : 1.0, puff ? 0.5 * rim + 0.05 : 0.04);
    sincos(2.0 * QUENCH_PI * e.z, v.turn.y, v.turn.x);
    v.turn *= radius;
    // Against the middle of the sheet at its height.
    const float middle = cos(burst.fan.x) * (0.55 * burst.launch.x * f.x - burst.fan.w);
    const float nearer = (at.z - middle) * -dot(float3(o.x, 0.0, o.y), forward) ;
    // The side of the whole heap that looks at the sun.
    const float3 L = quenchFrame.sunDir.xyz, toSun = float3(-o.y * L.x + o.x * L.z, L.y, o.x * L.x + o.y * L.z);
    const float3 heap = float3(0.8 * line_, lip - 0.35, 0.9 * across * 0.8);
    v.much = float4(much, saturate(0.62 + 0.42 * dot(heap, toSun)), ahead, nearer);
    const float3 right = normalize(cross(forward, float3(0.0, 1.0, 0.0)) + float3(1e-5, 0.0, 0.0)), top = cross(right, forward);
    // Drawn out along its way for as long as a shutter stands open.
    const float3 d = float3(-o.y * gone.x + o.x * gone.z, gone.y, o.x * gone.x + o.y * gone.z);
    float2 w = float2(dot(d, right), dot(d, top));
    const float way_ = length(w), stretch = puff ? 0.0 : min(way_ / (2.0 * rim), 3.0);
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
    const float scene =
        burst.view.x / max(depthTex.SampleLevel(depthSampler, v.position.xy * burst.field.zw, 0.0), 1e-7);
    float much = inside * inside, nearer = v.much.w;
    [branch] if (v.tile.z > 0.0) {
        const float deep = length(v.turn);
        const float2 c = v.turn / deep, at = float2(v.at.x * c.x - v.at.y * c.y, v.at.x * c.y + v.at.y * c.x);
        const float level = log2(max(max(length(ddx(v.at)), length(ddy(v.at))) * 63.0, 1.0));
        const float2 drops = dropTex.SampleLevel(
            dropSampler, (v.tile.xy + 0.5 + at * (0.5 * 126.0 / 128.0)) * float2(1.0 / 8.0, 1.0 / 4.0), min(level, 5.0)).rg;
        much = drops.x * 4.0;
        nearer += deep * (2.0 * drops.y - 1.0);
    }
    const float white = v.much.x * much *
                        (saturate((scene - v.much.z) / v.tile.w + 0.5) * smoothstep(0.4, 1.4, v.much.z));
    // A puff has no face of its own: what is thin there must not stand for what lies behind it.
    const float front = white * exp(clamp(kNear * (v.tile.z < 0.0 ? 0.3 : 1.0) * nearer - 1.5, -9.0, 5.5));
    return float4(white, front * v.much.y, front, white * v.much.z);
}
#endif
