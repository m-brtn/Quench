// Bow spray between the hull and the foam advected in the wake map.
// custom.xyzw = travel in sheet lengths, coverage, side seed, aft sweep.
#define QUENCH_SURFACE_NO_RAIN
#define QUENCH_SURFACE_NO_SNOW
#include "quench/Surface.hlsli"

// The first coordinate follows a parcel from the chine to the water.
// Keep the crest and its holes in phase as the sheet rolls outwards.
float2 parcel(float2 uv, float4 data) {
    return float2(uv.x - data.x, uv.y + data.z);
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
    const float rim = valueNoise(p * float2(6.0, 28.0)) - 0.5;
    const float spread = v.uv.x * (0.52 * pulse + 0.29 * rim);
    v.position.x += spread;
    // Thin tongues of water trail the crest and fall back into the wake.
    v.position.z += instance.custom.w * v.uv.x - spread * 0.52;
    v.position.y = min(0.0, v.position.y) + max(0.0, v.position.y) *
                   envelope(v.uv.y) * (0.84 + pulse * 1.04 + rim * 0.69);
}

#if defined(QUENCH_STAGE_FRAGMENT)
QuenchSurface spraySheet(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
    // Mirroring the sheet reverses winding. Light the visible face on both sides of the hull.
    if (dot(s.normal, i.view) < 0.0) s.normal = -s.normal;
    const float2 p = parcel(i.uv, i.custom);
    const float pulse = crest(p);
    const float rim = valueNoise(p * float2(6.0, 28.0));
    // The thin film breaks into strands along the flow. Filter the smallest
    // pockets of air before they alias at grazing angles and in Strategy.
    const float2 q = p * float2(8, 48) + float2(1.7 * rim, 1.4 * pulse + 0.72 * rim);
    const float strand = valueNoise(q);
    const float2 fine = q * float2(7.5, 2.9) + 2.2 * strand;
    const float detail = 1.0 - smoothstep(0.8, 2.5, length(fwidth(p) * float2(60, 139)));
    const float bubbles = lerp(0.5, valueNoise(fine), detail);
    const float grain = lerp(0.5, valueNoise(fine * 2.7), detail * detail);
    const float air = 0.16 * pulse + 0.20 * rim + 0.32 * strand + 0.22 * bubbles + 0.10 * grain;
    const float v = i.uv.y + 0.09 * (rim - 0.5) + 0.05 * (strand - 0.5);
    const float apron = smoothstep(0.0, 0.075, v) * (1.0 - smoothstep(0.62, 1.0, v));
    const float u = i.uv.x;
    const float edge = apron * (1.0 - smoothstep(0.58, 0.91, u));
    const float root = 1.0 - smoothstep(0.10, 0.50, u);
    const float density = smoothstep(0.37, 0.65, air + 0.19 * root - 0.10 * u);
    const float lip = smoothstep(0.12, 0.40, u) * (1.0 - smoothstep(0.45, 0.78, u));
    const float holes = smoothstep(0.28, 0.49, air + 0.12 * root);
    s.opacity = i.custom.y * edge * (0.31 + 0.68 * density) * lerp(1.0, holes, lip);
    const float3 incident = quenchFrame.skyAmbient.rgb + quenchFrame.sunColor.rgb *
        (saturate(quenchFrame.sunDir.y) * quenchFrame.sunDir.w / QUENCH_PI);
    const float3 foam = lerp(float3(0.14, 0.40, 0.51), float3(0.94, 0.98, 1.0), smoothstep(0.21, 0.56, air));
    s.albedo = foam * 0.64;
    s.emissive = foam * incident * (0.29 + 0.28 * grain + lip * 0.27 * density);
    s.roughness = 0.36 + 0.49 * density;
    return s;
}
#endif
#define QUENCH_SURFACE spraySheet
#define QUENCH_SURFACE_VERTEX liftSheet
#include "quench/SurfaceEntries.hlsli"
