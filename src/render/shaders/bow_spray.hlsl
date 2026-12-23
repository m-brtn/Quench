// Bow spray between the hull and the foam advected in the wake map.
// custom.xyzw = travel in sheet lengths, coverage, side seed, aft sweep.
#define QUENCH_SURFACE_NO_RAIN
#define QUENCH_SURFACE_NO_SNOW
// Froth passes light on, so a sheet against the sun is not grey.
#define QUENCH_SURFACE_BACKLIGHT 0.55
#include "quench/Surface.hlsli"

#include "FoamField.hlsli"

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
    // Its size out from the hull and along it (m), for a pattern of the same scale on every hull.
    const float3x3 axes = (float3x3)instance.model;
    v.color = float4(1.94 * length(float3(axes[0][0], axes[1][0], axes[2][0])),
                     3.65 * length(float3(axes[0][2], axes[1][2], axes[2][2])), 1.0, 1.0);
}

#if defined(QUENCH_STAGE_FRAGMENT)
// White water like that of the wake it falls into (waterFroth in water.hlsl): closed where it leaves the hull, then
// bubbles open in it, drawn out along its flight, and its lip tears into fingers.
QuenchSurface spraySheet(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
    // Mirroring the sheet reverses winding. Light the visible face on both sides of the hull.
    if (dot(s.normal, i.view) < 0.0) s.normal = -s.normal;
    const float2 laid = i.uv * i.color.xy;
    const float footprint = max(length(ddx(laid)), length(ddy(laid)));
    // A place that flies with the water (m).
    const float2 p = float2(laid.x - i.custom.x * i.color.x, laid.y + i.custom.z) * float2(0.55, 1.0);
    const float near = saturate(1.6 - footprint * 14.0);
    const float2 q = p + 0.20 * float2(waterCurls(p * 1.7 + 3.0), waterCurls(p * 1.7 + 41.0)) +
                     0.055 * near * float2(waterCurls(p * 6.1 + 9.0), waterCurls(p * 6.1 + 53.0));
    // Fingers along the lip, and puffs of more and of less water.
    const float fingers = valueNoise(float2(1.1 * p.x, 5.3 * q.y) + 13.0) +
                          0.45 * valueNoise(float2(2.9 * p.x, 14.0 * q.y)) - 0.72;
    const float puff = valueNoise(p * 1.35 + 21.0) - 0.5;
    const float u = i.uv.x + 0.30 * fingers, v = i.uv.y + 0.12 * puff + 0.07 * fingers;
    const float ends = smoothstep(0.0, 0.16, v) * (1.0 - smoothstep(0.58, 0.98, v));
    const float left = saturate(i.custom.y * ends * (1.18 - 1.05 * smoothstep(0.10, 0.92, u) + 0.55 * puff));
    const float hold = pow(left, 0.65), rough = 0.22 * near * waterCurls(q * 23.0 + 5.0);
    const float3 often = float3(2.4, 6.1, 14.5);
    const float3 open = max(lerp(float3(1.28, 1.14, 0.98), float3(-0.30, -0.12, 0.10), hold), 0.0);
    const float3 unseen = smoothstep(0.32 / often, 0.66 / often, footprint);
    float inside = 9.0, thin = 1.0;
    [unroll] for (int k = 0; k < 3; ++k) {
        [branch] if (unseen[k] < 1.0) {
            const float torn = open[k] > 0.0 ? rough : 0.0;
            const float rim = waterBubbles(q * often[k] + float(k * k + 5) * 6.2) - open[k] + torn;
            inside = min(inside, 0.6 * rim / often[k] + 0.5 * unseen[k]);
        }
        thin *= lerp(1.0, waterBetween(open[k]), unseen[k]);
    }
    const float film = lerp(lerp(0.55, 0.86, unseen.z), 1.0, saturate(inside / 0.030));
    const float whole =
        saturate(0.5 * inside / max(footprint, 0.006) + 0.5) * film * thin * smoothstep(0.02, 0.12, left);
    // Between the threads a skin of water with fine bubbles in it holds on for a while.
    const float skin = 0.34 * smoothstep(0.25, 0.85, left);
    s.opacity = max(whole, skin);

    // Heaps of froth on it.
    const float3 large = waterHeaps(q * 3.1 + 3.0);
    float3 small = float3(0.0, 0.0, 0.45);
    [branch] if (near > 0.0) small = lerp(small, waterHeaps(q * 9.7 + 17.0), near);
    const float3 along = normalize(i.tangent.xyz), beside = -i.tangent.w * cross(i.normal, along);
    const float2 slope = 0.24 * large.xy + 0.22 * near * small.xy;
    s.normal = normalize(s.normal - along * (0.55 * slope.x) - beside * slope.y);
    const float light = saturate(0.66 + 0.20 * large.z + 0.26 * (small.z - 0.45));
    // Glassy for a hand's breadth at the hull, and in the skin.
    const float white = smoothstep(0.02, 0.12, i.uv.x + 0.10 * fingers) * saturate(whole / max(s.opacity, 0.01));
    s.albedo = lerp(float3(0.36, 0.58, 0.60), float3(0.92, 0.95, 0.96), white) * light;
    s.backlightTint = (float3)1.0;
    // The sky lights it as it lights the foam on the sea (water.hlsl), so that the one runs into the other without a
    // step in brightness in any weather.
    s.occlusion = 0.0;
    s.emissive = s.albedo * quenchFrame.skyAmbient.rgb;
    s.roughness = 0.80;
    return s;
}
#endif
#define QUENCH_SURFACE spraySheet
#define QUENCH_SURFACE_VERTEX liftSheet
#include "quench/SurfaceEntries.hlsli"
