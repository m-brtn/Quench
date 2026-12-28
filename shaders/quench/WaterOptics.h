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
};

struct QuenchWaterOptics {
    float4 absorption;
    float4 scattering;
};

QUENCH_OPTICS_FN QuenchWaterOptics quenchWaterAt(QuenchWaterMap field, float x, float z) {
    QuenchWaterOptics result;
    result.absorption = field.absorption;
    result.scattering = field.scattering;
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
        result.absorption += w * field.patches[i].absorption;
        result.scattering += w * field.patches[i].scattering;
    }
    return result;
}

QUENCH_SHARED_END

#undef QUENCH_OPTICS_FN
#endif
