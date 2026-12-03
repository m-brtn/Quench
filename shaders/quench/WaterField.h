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

#ifdef __cplusplus
namespace quench::shader {
#ifndef QUENCH_SHADER_TRIG
#define QUENCH_SHADER_TRIG
inline float sin(float v) { return std::sin(v); }
inline float cos(float v) { return std::cos(v); }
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

QUENCH_SHARED_END

#endif
