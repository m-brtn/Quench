// Bow spray between the hull and the foam advected in the wake map.
// custom.xyzw = travel in sheet lengths, coverage, side seed, the length of the water's flight at full speed (m).
#define QUENCH_SURFACE_NO_RAIN
#define QUENCH_SURFACE_NO_SNOW
// Froth passes light on, so a sheet against the sun is not grey.
#define QUENCH_SURFACE_BACKLIGHT 0.55
#include "quench/Surface.hlsli"

#include "FoamField.hlsli"

static const float kSweep = 0.80; // kSpraySweep in BowSpray.cpp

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
// From a boat (0), whose hull throws fans of drops, to a ship (1), by the length of the flight (m).
float ofShip(float flight) { return smoothstep(5.2, 6.6, flight); }
// The transverse arc (sprayArc in BowSpray.cpp) with its crests. Thin tongues of water trail them and fall back into
// the wake.
float3 lifted(float2 uv, float4 custom, float ship) {
    const float2 p = parcel(uv, custom);
    const float pulse = crest(p * lerp((float2)1.0, float2(1.6, 2.4), ship)) - 0.5;
    const float rim = valueNoise(p * float2(6.0, 28.0)) - 0.5;
    const float spread = uv.x * lerp(0.52 * pulse + 0.10 * rim, 0.34 * pulse + 0.12 * rim, ship);
    const float height = 3.73 * uv.x * (1.0 - uv.x) - 0.07 - 0.56 * uv.x * uv.x;
    const float raised =
        envelope(uv.y) * lerp(0.84 + pulse * 0.90 + rim * 0.14, 0.96 + pulse * 0.70 + rim * 0.20, ship);
    return float3(0.52 * uv.y + (1.94 - 0.72 * uv.y) * uv.x + spread, min(0.0, height) + max(0.0, height) * raised,
                  3.65 * uv.y + (2.6 + 0.75 * uv.y) * uv.x + kSweep * uv.x - 0.52 * spread);
}
void liftSheet(inout QuenchVertexIn v, InstanceData instance) {
    const float ship = ofShip(instance.custom.w);
    v.position = lifted(v.uv, instance.custom, ship);
    // Its size along the flight and along the hull (m), for a pattern of the same scale on every hull, how high the
    // place flies (1: as high as the middle of a crest), and how squarely it is seen (0: from its edge).
    const float2 step = 0.5 / float2(40.0, 64.0); // half a cell of makeSheet's mesh
    const float3 u = lifted(v.uv + float2(step.x, 0.0), instance.custom, ship) -
                     lifted(v.uv - float2(step.x, 0.0), instance.custom, ship);
    const float3 w = lifted(v.uv + float2(0.0, step.y), instance.custom, ship) -
                     lifted(v.uv - float2(0.0, step.y), instance.custom, ship);
    const float3 across = mul(instance.normalMatrix, float4(cross(u, w), 0.0)).xyz;
    const float3 toEye = quenchFrame.cameraPos.xyz - mul(instance.model, float4(v.position, 1.0)).xyz;
    const float3x3 axes = (float3x3)instance.model;
    v.color = float4(instance.custom.w, 3.65 * length(float3(axes[0][2], axes[1][2], axes[2][2])),
                     1.28 * v.position.y, dot(across, toEye) / max(length(across) * length(toEye), 1e-6));
}

#if defined(QUENCH_STAGE_FRAGMENT)
// A cloud of drops: discs scattered `often` to a metre that hide `share` of what is behind them on average.
float sprayDrops(float2 p, float often, float share, float footprint) {
    const float unseen = smoothstep(0.30 / often, 0.70 / often, footprint);
    [branch] if (unseen >= 1.0 || share <= 0.002) return share;
    // The bubbles of waterBubbles grown to `size` leave waterBetween(size) of it open.
    const float deep = -log(max(1.0 - share, 1e-3));
    const float size = sqrt(max((sqrt(2.262 + 1.708 * deep) - 1.504) / 0.854, 0.0));
    const float inside = 0.6 * (size - waterBubbles(p * often)) / often;
    return lerp(saturate(inside / max(footprint, 1e-4) + 0.5), share, unseen);
}

// White water thrown aside by the hull: closed where it leaves the chine, then a cloud of drops, denser in the streaks
// of its flight, that thins out to single ones towards its lip and over its crests. A ship pushes a roller of white
// water instead: heaps of the same height all the way to a lip torn into short tufts.
QuenchSurface spraySheet(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
    // Mirroring the sheet reverses winding. Light the visible face on both sides of the hull.
    if (dot(s.normal, i.view) < 0.0) s.normal = -s.normal;
    const float2 laid = i.uv * i.color.xy;
    const float footprint = max(length(ddx(laid)), length(ddy(laid)));
    // A place that flies with the water (m).
    const float2 flown = float2(laid.x - i.custom.x * i.color.x, laid.y + i.custom.z);
    const float2 p = flown * float2(0.38, 1.0);
    const float near = saturate(1.6 - footprint * 14.0);
    const float2 q = p + 0.20 * float2(waterCurls(p * 1.7 + 3.0), waterCurls(p * 1.7 + 41.0)) +
                     0.055 * near * float2(waterCurls(p * 6.1 + 9.0), waterCurls(p * 6.1 + 53.0));
    const float ship = ofShip(i.color.x);
    // Fingers along the lip, and puffs of more and of less water.
    const float fingers = valueNoise(float2(flown.x, q.y) * lerp(float2(0.42, 5.3), float2(0.80, 2.4), ship) + 13.0) +
                          0.45 * valueNoise(float2(flown.x, q.y) * lerp(float2(1.1, 14.0), float2(2.1, 6.5), ship)) -
                          0.72;
    const float puff = valueNoise(p * 1.35 + 21.0) - 0.5;
    const float u = i.uv.x + lerp(0.30, 0.11, ship) * fingers, v = i.uv.y + 0.12 * puff + 0.07 * fingers;
    const float ends = smoothstep(0.0, 0.16, v) * (1.0 - smoothstep(0.58, 0.98, v));
    const float thinner = smoothstep(lerp(0.10, 0.55, ship), lerp(0.92, 1.00, ship), u);
    float left = saturate(i.custom.y * ends * (1.18 - 1.05 * thinner + 0.55 * puff)) *
                 (1.0 - smoothstep(0.84, 1.0, i.uv.x));
    [branch] if (ship > 0.0) {
        // Its drops are too small to be seen from where a whole ship is. The roller comes apart in tufts.
        const float2 torn = flown + 0.16 * float2(waterCurls(flown * 2.3 + 11.0), waterCurls(flown * 2.3 + 37.0));
        const float tufts = 0.50 * valueNoise(torn * float2(1.3, 2.3) + 5.0) + 0.30 * valueNoise(torn * 5.3 + 17.0) +
                            0.20 * valueNoise(torn * 12.7 + 29.0);
        left = lerp(left, left * smoothstep(0.30, 0.62, left + 1.1 * (tufts - 0.5)), ship);
    }

    // How many drops lie one behind the other. Seen edge on the cloud has no rim: it frays there as over its crests.
    const float streak = valueNoise(float2(flown.x, q.y) * lerp(float2(1.3, 9.0), float2(1.5, 3.4), ship) + 7.0);
    const float edge = abs(i.color.w);
    const float crown = smoothstep(0.70, 1.45, i.color.z + 0.35 * (streak - 0.5));
    const float deep = lerp(3.6, 10.0, ship) * pow(left, 1.5) * (0.45 + 1.1 * streak) * smoothstep(0.04, 0.55, edge) *
                       (1.0 - 0.85 * crown);
    const float3 share = 1.0 - exp(-deep * float3(0.42, 0.32, 0.26));
    const float2 drift = flown * float2(0.6, 1.0);
    s.opacity = 1.0 - (1.0 - share.x) * (1.0 - sprayDrops(drift + 5.0, 27.0, share.y, footprint)) *
                          (1.0 - sprayDrops(drift + 31.0, 71.0, share.z, footprint));
    // Its folds show no outline, and it melts into the water it falls back to: a sheet of drops over some decimetres, a
    // ship's dense roller sooner.
    s.opacity *= smoothstep(0.06, lerp(0.75, 0.40, ship), edge) *
                 quenchClearance(i, lerp(0.09 * i.color.x, 0.15, ship));

    // Soft heaps in it.
    const float3 large = waterHeaps(q * lerp(3.1, 1.7, ship) + 3.0);
    const float3 along = normalize(i.tangent.xyz), beside = -i.tangent.w * cross(i.normal, along);
    s.normal = normalize(s.normal - lerp(1.0, 2.6, ship) * (along * (0.07 * large.x) + beside * (0.12 * large.y)));
    // Glassy for a hand's breadth at the hull.
    const float white = smoothstep(0.02, 0.12, i.uv.x + 0.10 * fingers);
    s.albedo = lerp(float3(0.36, 0.58, 0.60), float3(0.92, 0.95, 0.96), white) *
               lerp(0.74 + 0.12 * large.z, 0.64 + 0.24 * large.z, ship);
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
