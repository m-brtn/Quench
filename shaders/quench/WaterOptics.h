#ifndef QUENCH_WATER_OPTICS_H
#define QUENCH_WATER_OPTICS_H

#include "quench/Shared.h"

#ifdef __cplusplus
#define QUENCH_OPTICS_FN inline
#else
#define QUENCH_OPTICS_FN
#endif

#define QUENCH_WATER_PATCHES 6

QUENCH_SHARED_BEGIN

// A small analytic map of suspended matter. Patches contribute independently, with zero slope at the rim.
// World coordinates keep a bank of silt in place as the camera moves or the wave grid recentres.
struct QUENCH_ALIGN16 QuenchWaterPatch {
    float4 ellipse; // xy: centre in world xz, zw: inverse radii (1/m)
    float4 absorption;
    float4 scattering;
};

struct QUENCH_ALIGN16 QuenchWaterMap {
    float4 absorption; // rgb: base absorption per metre, w: active patch count
    float4 scattering; // rgb: base backscatter per metre, w: whitecap scale
    QuenchWaterPatch patches[QUENCH_WATER_PATCHES];
    // Water clears away from the shallows, where waves stir the bed: what is left of the absorption and scattering
    // over a deep bed (rgb; 1: the same everywhere), w: the depth it starts at, and 1 / the way to the full change.
    float4 deepAbsorption;
    float4 deepScattering;
};

struct QuenchWaterOptics {
    float4 absorption;
    float4 scattering;
};

// `depth`: the water's depth over its bed at that place (m).
QUENCH_OPTICS_FN QuenchWaterOptics quenchWaterAt(QuenchWaterMap field, float x, float z, float depth) {
    QuenchWaterOptics result;
    result.absorption = field.absorption;
    result.scattering = field.scattering;
    float clear = (depth - field.deepAbsorption.w) * field.deepScattering.w;
    clear = clear < 0.0f ? 0.0f : (clear > 1.0f ? 1.0f : clear);
    clear = clear * clear * (3.0f - 2.0f * clear);
    const float4 a =
        float4(1.0f + clear * (field.deepAbsorption.x - 1.0f), 1.0f + clear * (field.deepAbsorption.y - 1.0f),
               1.0f + clear * (field.deepAbsorption.z - 1.0f), 1.0f);
    const float4 s =
        float4(1.0f + clear * (field.deepScattering.x - 1.0f), 1.0f + clear * (field.deepScattering.y - 1.0f),
               1.0f + clear * (field.deepScattering.z - 1.0f), 1.0f);
    result.absorption.x *= a.x;
    result.absorption.y *= a.y;
    result.absorption.z *= a.z;
    result.scattering.x *= s.x;
    result.scattering.y *= s.y;
    result.scattering.z *= s.z;
    // Each inactive slot has zero coefficients. Fixed indices let Metal fold the local array away.
    if (field.absorption.w < 1.0f) return result;
#ifndef __cplusplus
    [unroll]
#endif
        for (int i = 0; i < QUENCH_WATER_PATCHES; ++i) {
        const float4 e = field.patches[i].ellipse;
        const float dx = (x - e.x) * e.z;
        const float dz = (z - e.y) * e.w;
        const float radial = 1.0f - dx * dx - dz * dz;
        const float w = radial > 0.0f ? radial * radial : 0.0f;
        // What a patch adds floats over any depth. What it takes away is a share of the matter that is there.
        const float4 more = field.patches[i].absorption, back = field.patches[i].scattering;
        result.absorption.x += w * more.x * (more.x < 0.0f ? a.x : 1.0f);
        result.absorption.y += w * more.y * (more.y < 0.0f ? a.y : 1.0f);
        result.absorption.z += w * more.z * (more.z < 0.0f ? a.z : 1.0f);
        result.scattering.x += w * back.x * (back.x < 0.0f ? s.x : 1.0f);
        result.scattering.y += w * back.y * (back.y < 0.0f ? s.y : 1.0f);
        result.scattering.z += w * back.z * (back.z < 0.0f ? s.z : 1.0f);
    }
    // A patch may also take matter away (negative coefficients), down to clear water.
    result.absorption.x = result.absorption.x > 0.0f ? result.absorption.x : 0.0f;
    result.absorption.y = result.absorption.y > 0.0f ? result.absorption.y : 0.0f;
    result.absorption.z = result.absorption.z > 0.0f ? result.absorption.z : 0.0f;
    result.scattering.x = result.scattering.x > 0.0f ? result.scattering.x : 0.0f;
    result.scattering.y = result.scattering.y > 0.0f ? result.scattering.y : 0.0f;
    result.scattering.z = result.scattering.z > 0.0f ? result.scattering.z : 0.0f;
    return result;
}

QUENCH_SHARED_END

#undef QUENCH_OPTICS_FN
#endif
