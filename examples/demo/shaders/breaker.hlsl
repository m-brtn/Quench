// Planing spray between the hull and the foam advected in the wake map.
// custom.xyzw = clock, coverage, side seed, inverse flight time.
#define QUENCH_SURFACE_NO_RAIN
#define QUENCH_SURFACE_NO_SNOW
#include "quench/Surface.hlsli"

// The first coordinate follows a parcel from the chine to the water.
// Keep the crest and its holes in phase as the sheet rolls outwards.
float2 parcel(float2 uv, float4 data) {
    return float2(uv.x - data.x * data.w, uv.y + data.z);
}
float crest(float2 p) {
    const float swell = valueNoise(p * float2(2.4, 4.7));
    return 0.64 * swell + 0.36 * valueNoise(p * float2(6.7, 13.4) + swell);
}
float envelope(float v) {
    return smoothstep(0.0, 0.20, v) * (1.0 - smoothstep(0.58, 1.0, v));
}
void liftSheet(inout QuenchVertexIn v, InstanceData instance) {
    const float2 p = parcel(v.uv, instance.custom);
    const float pulse = crest(p) - 0.5;
    const float rim = valueNoise(p * float2(10.0, 27.0)) - 0.5;
    const float spread = v.uv.x * (0.44 * pulse + 0.13 * rim);
    v.position.x += spread;
    v.position.z -= spread * 0.52;
    v.position.y = min(0.0, v.position.y) + max(0.0, v.position.y) *
                   envelope(v.uv.y) * (0.93 + pulse * 1.12 + rim * 0.36);
}

#if defined(QUENCH_STAGE_FRAGMENT)
QuenchSurface spraySheet(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
    const float2 p = parcel(i.uv, i.custom);
    const float pulse = crest(p);
    const float swirl = valueNoise(p * float2(10.0, 27.0));
    const float2 q = p * float2(29, 34) + 2.6 * float2(swirl, pulse);
    const float froth = valueNoise(q);
    const float bubbles = valueNoise(q * 3.1 + froth);
    const float grain = valueNoise(q * 6.7);
    // Dense at the root, torn into pockets of air over the crest.
    const float air = 0.35 * pulse + 0.22 * swirl + 0.19 * froth + 0.14 * bubbles + 0.10 * grain;
    const float v = i.uv.y + 0.21 * (swirl - 0.5) + 0.10 * (froth - 0.5);
    const float edge = envelope(v) * (1.0 - smoothstep(0.18, 0.93, i.uv.x));
    const float density = smoothstep(0.39, 0.74, air + 0.24 * edge - 0.11 * i.uv.x);
    s.opacity = i.custom.y * density * smoothstep(0.0, 0.65, edge) * 0.91;
    const float3 incident = quenchFrame.skyAmbient.rgb + quenchFrame.sunColor.rgb *
        (saturate(quenchFrame.sunDir.y) * quenchFrame.sunDir.w / QUENCH_PI);
    const float3 foam = lerp(float3(0.25, 0.54, 0.58), float3(0.98, 0.99, 0.96), smoothstep(0.28, 0.64, air));
    s.albedo = foam * 0.56;
    s.emissive = foam * incident * (0.47 + 0.28 * grain);
    s.roughness = 0.55 + 0.38 * bubbles;
    return s;
}
#endif
#define QUENCH_SURFACE spraySheet
#define QUENCH_SURFACE_VERTEX liftSheet
#include "quench/SurfaceEntries.hlsli"
