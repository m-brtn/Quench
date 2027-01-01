#ifndef QUENCH_WATER_FIELD_H
#define QUENCH_WATER_FIELD_H

// The waves of a sea (docs/water.md, "The wave field"), read by C++ (quench_water: water::Waves makes the spectrum,
// water::Surface evaluates it on the CPU for a game's queries) and by HLSL (the render module's compute passes, which
// evaluate the same spectrum on the GPU every frame, src/render/shaders/water.hlsl): one source for a mode's motion,
// so the surface a body floats on and the surface on the screen agree, up to rounding and to the short waves the
// CPU leaves out.
//
// The field is a sum of plane waves in up to QUENCH_WATER_MAX_CASCADES cascades: square patches of different sizes
// that repeat over the plane, each with the waves of its own band of lengths. A cascade's spectrum is a grid of
// modes (QuenchWaveMode) in the order of a discrete Fourier transform: index i of a side stands for the wave number
// i below half the side and i - side from there; a mode's wave vector is 2 pi / the patch's length times its two
// wave numbers. Every frequency is a whole multiple of 2 pi / QUENCH_WATER_PERIOD (Tessendorf's trick), so the field
// repeats after that many seconds and its clock wraps there: a 32-bit float keeps the phases as exact after hours
// as at the start.
//
// A mode at a time gives the spectra of eight real fields (quenchWaveSignals), packed as four complex ones whose
// inverse transforms (unnormalized, exp(+i k x)) have a field in the real and one in the imaginary part:
//   a.xy  Dx + i Dz        the horizontal displacement of the water (m, before the sea's choppiness scales it)
//   a.zw  Dy + i dDx/dz    its height (m) and the shear of the horizontal displacement
//   b.xy  dDy/dx + i dDy/dz  the slopes of the height
//   b.zw  dDx/dx + i dDz/dz  the stretch of the horizontal displacement (negative where the water gathers: crests)
// The water point that rests at (x, z) is at (x + choppiness Dx, level + Dy, z + choppiness Dz).

#include "quench/Shared.h"
#include "quench/WeatherField.h" // the C++ side's float2, float3, uint and intrinsics

#define QUENCH_WATER_MAX_CASCADES 4
// The field's clock wraps after this many seconds (and the field repeats).
#define QUENCH_WATER_PERIOD 1024.0f
// Threads per side of a group of the compute passes.
#define QUENCH_WATER_GROUP 8
// Steps of a basin's table of what the wind's run over the water leaves of each cascade (quenchWaterFetchStep).
#ifndef QUENCH_WATER_FETCH_STEPS
#define QUENCH_WATER_FETCH_STEPS 12
#endif
// Shelter (docs/water.md, "Shelter"): the squares a sea's field of shares holds at most, and the share that a texel's
// largest value stands for (more than 1 in front of a wall that sends waves back; 1 is a whole number of steps: 170).
#define QUENCH_WATER_SHELTER_MAPS 4
#define QUENCH_WATER_SHELTER_TOP 1.5f

#ifdef __cplusplus
namespace quench::shader {
#ifndef QUENCH_SHADER_TRIG
#define QUENCH_SHADER_TRIG
inline float sin(float v) { return std::sin(v); }
inline float cos(float v) { return std::cos(v); }
#endif
#ifndef QUENCH_SHADER_MIN // also quench/ParticleField.h's
#define QUENCH_SHADER_MIN
inline float min(float a, float b) { return a < b ? a : b; }
#endif
#ifndef QUENCH_SHADER_ABS
#define QUENCH_SHADER_ABS
inline float abs(float v) { return std::abs(v); }
#endif
} // namespace quench::shader

#define QUENCH_WATER_FN inline
#else
#define QUENCH_WATER_FN
#endif

QUENCH_SHARED_BEGIN

// One mode of a cascade's spectrum: two float4 in the spectrum buffer, row by row (z, then x).
struct QUENCH_ALIGN16 QuenchWaveMode {
    // xy: h0(k), the mode's complex amplitude at time 0 (m); zw: the conjugate of h0(-k), which keeps the field real
    float4 amplitude;
    // xy: the wave vector k (world xz, rad/m), z: the angular frequency in units of 2 pi / QUENCH_WATER_PERIOD (a
    // whole number), w: 1 / |k| (0 for the mode at rest)
    float4 wave;
};

// The spectra of a mode's eight fields at a time (see above).
struct QUENCH_ALIGN16 QuenchWaveSignals {
    float4 a;
    float4 b;
};

// `turn` is the time in periods: time / QUENCH_WATER_PERIOD, 0..1. A wave with the wave vector k moves along +k.
QUENCH_WATER_FN QuenchWaveSignals quenchWaveSignals(QuenchWaveMode m, float turn) {
    const float turns = m.wave.z * turn;
    const float phase = (turns - floor(turns)) * 6.28318531f;
    const float c = cos(phase);
    const float s = sin(phase);
    // h = h0(k) exp(-i phase) + conj(h0(-k)) exp(+i phase)
    const float hr = (m.amplitude.x + m.amplitude.z) * c + (m.amplitude.y - m.amplitude.w) * s;
    const float hi = (m.amplitude.y + m.amplitude.w) * c - (m.amplitude.x - m.amplitude.z) * s;
    const float kx = m.wave.x;
    const float kz = m.wave.y;
    const float ux = kx * m.wave.w; // the unit wave vector
    const float uz = kz * m.wave.w;
    // The horizontal displacement is +i k / |k| h (toward the crests, which makes them sharp); a derivative along x
    // or z multiplies a spectrum by i kx or i kz; a field in the imaginary part multiplies its spectrum by i.
    QuenchWaveSignals o;
    o.a = float4(-ux * hi - uz * hr, ux * hr - uz * hi, hr + kz * ux * hi, hi - kz * ux * hr);
    o.b = float4(-kx * hi - kz * hr, kx * hr - kz * hi, -kx * ux * hr + kz * uz * hi, -kx * ux * hi - kz * uz * hr);
    return o;
}

// The shore (docs/water.md, "Shores"). Waves are no higher than about 0.8 of the water's depth (they break), and the
// long ones give way first: the short waves the wind raises on the spot ride on what is left. So the waves of a
// cascade are whole from a depth of about 1.25 of the height of the sea that they and every shorter wave make, and
// are lost from there to the waterline: a storm's swell ends far out over a shelf, its chop reaches the beach. The
// depth (m) from which waves are whole, for the significant height of that sea:
QUENCH_WATER_FN float quenchWaterWholeDepth(float significantHeight) { return 1.25f * significantHeight + 0.25f; }

// The share of such waves' height and motion left over a bed `depth` m under the water's level (negative: land),
// with 1 / their quenchWaterWholeDepth in `perWholeDepth`: 1 from the whole depth on, 0 at the waterline and on
// land. How waves steepen and turn toward a shore is not modelled.
QUENCH_WATER_FN float quenchWaterShoal(float depth, float perWholeDepth) {
    const float s = saturate(depth * perWholeDepth);
    return s * s * (3.0f - 2.0f * s);
}

// Shelter (docs/water.md, "Shelter"): how much a square of the field of shares counts at a place of its, `uv` (0..1
// inside): wholly in the middle, not at all at its edge, so that a fine square lies in a coarse one without a seam and
// the field ends in the open sea.
QUENCH_WATER_FN float quenchWaterShelterWeight(float2 uv) {
    const float x = min(uv.x, 1.0f - uv.x);
    const float y = min(uv.y, 1.0f - uv.y);
    return saturate(min(x, y) * 16.0f);
}

// Basins (docs/water.md, "Basins"): a water with an end, its rectangle `bounds` (xy: the centre, zw: the half
// extents; world xz, m) and the wind over it (`wind`: a unit vector of world xz, the way the air moves). The wind's
// waves grow with the distance it has blown over the water (none at the wall it comes over), and the walls send back
// a share of the waves that run into them.
//
// How far the wind has blown over the water to a point of it (m): back against the wind to the rectangle's edge, less
// the `lee` (m) in which the water lies sheltered behind that edge.
QUENCH_WATER_FN float quenchWaterFetch(float2 xz, float4 bounds, float2 wind, float lee) {
    const float px = xz.x - bounds.x;
    const float pz = xz.y - bounds.y;
    float run = 1.0e9f;
    if (abs(wind.x) > 1.0e-4f) run = min(run, (bounds.z + (wind.x > 0.0f ? px : -px)) / abs(wind.x));
    if (abs(wind.y) > 1.0e-4f) run = min(run, (bounds.w + (wind.y > 0.0f ? pz : -pz)) / abs(wind.y));
    return max(run - lee, 0.0f);
}

// Where a fetch falls in a basin's table (0 .. QUENCH_WATER_FETCH_STEPS - 1), with 1 / the longest fetch the table
// holds in `perLongest`: the steps lie closer together at the short end, where the waves change fastest.
QUENCH_WATER_FN float quenchWaterFetchStep(float fetch, float perLongest) {
    return sqrt(saturate(fetch * perLongest)) * float(QUENCH_WATER_FETCH_STEPS - 1);
}

// The walls of a basin nearest a point, one across x and one across z. A wall sends waves back as if they came from
// the point's mirror image behind it: across x at (2 lines.x - x, z), across z at (x, 2 lines.y - z), and from the
// corner at both.
struct QUENCH_ALIGN16 QuenchWaterWalls {
    // xy: the nearer wall across x (its world x) and across z (its world z), zw: the distances to them (m; 0 on a
    // wall and outside the rectangle)
    float4 lines;
    // xy: +1 where that wall is the one at the centre plus the half extent, -1 where it is the other; zw: what is
    // left of that wall's waves here: all of them over the half of the way to the basin's middle line, none on that
    // line, where the other wall takes over (waves that fade slowly would show the change as a seam)
    float4 sides;
};

QUENCH_WATER_FN QuenchWaterWalls quenchWaterWalls(float2 xz, float4 bounds) {
    const float sx = xz.x >= bounds.x ? 1.0f : -1.0f;
    const float sz = xz.y >= bounds.y ? 1.0f : -1.0f;
    QuenchWaterWalls w;
    w.lines = float4(bounds.x + sx * bounds.z, bounds.y + sz * bounds.w, max(bounds.z - abs(xz.x - bounds.x), 0.0f),
                     max(bounds.w - abs(xz.y - bounds.y), 0.0f));
    const float tx = min(max(2.0f * w.lines.z / max(bounds.z, 1.0e-6f) - 1.0f, 0.0f), 1.0f);
    const float tz = min(max(2.0f * w.lines.w / max(bounds.w, 1.0e-6f) - 1.0f, 0.0f), 1.0f);
    w.sides = float4(sx, sz, 1.0f - tx * tx * (3.0f - 2.0f * tx), 1.0f - tz * tz * (3.0f - 2.0f * tz));
    return w;
}

// A basin's cascades without their repeats: a cascade's patch repeats along both axes, and a basin's chop is short
// and even enough for the repeats to show. Its field at a place is three reads of the patch, each shifted by a
// random part of it, from the corners of the triangle of an even triangular grid (edges of half the patch) the place
// lies in, weighted by how near the place is to each corner (variance-preserving blending of Gaussian textures:
// Heitz and Neyret 2018); the weights' squares sum to 1, so the waves' height and slopes are the spectrum's
// everywhere, and the water a patch away is other water. A read fades out where its corner's weight falls to a
// quarter and is then skipped: about 1.7 reads a place on average.
struct QUENCH_ALIGN16 QuenchWaterTaps {
    float4 shifts;  // xy: the first read's shift (parts of the patch), zw: the second's
    float4 shift;   // xy: the third's; zw: unused
    float4 weights; // xyz: the reads' weights; w: unused
};

QUENCH_WATER_FN float2 quenchWaterTapShift(int x, int z, uint seed) {
    return float2(quenchWeatherHash(x, z, 0, seed), quenchWeatherHash(x, z, 1, seed));
}

QUENCH_WATER_FN QuenchWaterTaps quenchWaterTaps(float2 xz, float patch, int cascade) {
    // The grid's own coordinates (its corners at whole numbers), shifted for each cascade.
    const float edge = 0.5f * patch;
    const float px = xz.x / edge + 0.37f * float(cascade);
    const float pz = xz.y / edge + 0.71f * float(cascade);
    const float sx = px - pz * 0.57735027f;
    const float sz = pz * 1.15470054f;
    const float bx = floor(sx);
    const float bz = floor(sz);
    const float fx = sx - bx;
    const float fz = sz - bz;
    const int ix = int(bx);
    const int iz = int(bz);
    const uint seed = 0x5EA1u + uint(cascade) * 0x9E37u;
    float3 w;
    QuenchWaterTaps taps;
    if (fx + fz < 1.0f) {
        w = float3(1.0f - fx - fz, fx, fz);
        taps.shifts = float4(quenchWaterTapShift(ix, iz, seed), quenchWaterTapShift(ix + 1, iz, seed));
        taps.shift = float4(quenchWaterTapShift(ix, iz + 1, seed), 0.0f, 0.0f);
    } else {
        w = float3(fx + fz - 1.0f, 1.0f - fx, 1.0f - fz);
        taps.shifts = float4(quenchWaterTapShift(ix + 1, iz + 1, seed), quenchWaterTapShift(ix, iz + 1, seed));
        taps.shift = float4(quenchWaterTapShift(ix + 1, iz, seed), 0.0f, 0.0f);
    }
    // Near a corner its read alone, between two corners two, all three only around the triangle's middle.
    w = float3(w.x > 0.25f ? w.x - 0.25f : 0.0f, w.y > 0.25f ? w.y - 0.25f : 0.0f, w.z > 0.25f ? w.z - 0.25f : 0.0f);
    const float r = 1.0f / sqrt(w.x * w.x + w.y * w.y + w.z * w.z);
    taps.weights = float4(w.x * r, w.y * r, w.z * r, 0.0f);
    return taps;
}

// How deep the bottom of a boat reaches at her transom, in shares of the keel's depth. `across`: from the keel line in
// half widths. A V bottom is deepest at the keel, a little rounded there, and comes up to the level at the chines.
QUENCH_WATER_FN float quenchTransomSection(float across) {
    if (across * across >= 1.0f) return 0.0f;
    const float keel = 0.15f; // the radius of the rounding
    return 1.0f - (sqrt(across * across + keel * keel) - keel) / (sqrt(1.0f + keel * keel) - keel);
}

// How dry a transom stands (0..1) whose lower edge lies `depth` metres under the sea at `speed` m/s. Water that leaves
// the edge fast enough does not close against it: from about 1.6 to 3.2 times sqrt(g x depth).
QUENCH_WATER_FN float quenchTransomDry(float depth, float speed) {
    if (depth <= 0.0f || speed <= 0.0f) return 0.0f;
    return smoothstep(1.6f, 3.2f, speed / sqrt(9.81f * depth));
}

// The hollow behind a hull at speed (Scene::setWakeTransom): how far the water lies under the sea there (m). Gravity
// closes it in a time that goes with the hull's width: 0.61 sqrt(beam / g), as measured behind a model on the plane
// (Gray-Stephens et al. 2020, doi 10.3390/jmse8070516, figures A2 to A4). `astern`: metres behind the edge, `across`:
// from the keel line in half widths, `halfWidth` and `depth`: of the edge (m), `speed`: the hull's (m/s).
QUENCH_WATER_FN float quenchTransomHollow(float astern, float across, float halfWidth, float depth, float speed) {
    if (depth <= 0.0f || speed <= 0.0f || across * across >= 1.0f) return 0.0f;
    const float closes = 0.61f * sqrt(halfWidth / 4.905f) * speed; // m
    const float past = astern < 0.0f ? 0.0f : astern < closes ? astern / closes : 1.0f;
    const float along = smoothstep(-0.9f, -0.3f, astern) * (1.0f - past * (0.75f + 0.25f * past * past));
    return depth * quenchTransomDry(depth, speed) * along * quenchTransomSection(across);
}

QUENCH_SHARED_END

#endif
