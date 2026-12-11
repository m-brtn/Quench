#include "quench/Surface.hlsli"

#if defined(QUENCH_STAGE_VERTEX)
#include "quench/Wind.hlsli"

struct CoverWind {
    float2 direction;
    float pressure;
    float wave;
    float flutter;
};

// All displacements are in metres in the cover's local frame. The nine radial seams sit directly
// over the rigid ribs. A valance uses that same edge position and swings below it like a short flap.
float3 coverOffset(float3 p, float hem, float radius, bool folded, CoverWind wind) {
    const float travel = dot(p.xz, wind.direction);
    if (folded) {
        const float v = saturate((2.72 - p.y) / 1.62);
        const float lower = smoothstep(.52, .97, v);
        const float upper = smoothstep(.07, .25, v) * (1.0 - smoothstep(.31, .43, v));
        const float breath = sin(wind.wave - 3.7 * v + 1.4 * travel);
        const float rustle = sin(wind.flutter - 7.0 * v + 8.0 * travel);
        const float slack = wind.pressure * (.022 * upper + .085 * lower);
        const float2 shift = wind.direction * slack * (.65 + .50 * breath + .26 * rustle);
        return float3(shift.x, slack * (.10 + .20 * rustle), shift.y);
    }

    const float r = saturate((length(p.xz) / radius - .035) / .965);
    const float angle = atan2(p.z, p.x);
    const float betweenRibs = .5 - .5 * cos(9.0 * angle);
    const float span = betweenRibs * r * (.32 + .68 * r);
    const float breathing = sin(wind.wave - 2.1 * travel + 1.05 * r);
    const float chatter = sin(wind.flutter - 4.0 * travel - 1.7 * r);
    // Pressure propagates across the cloth from the windward edge. The sewn centre and radial ribs hold
    // their positions. The middle of a bay can rise, briefly unload, then tighten at a different phase.
    const float lift = wind.pressure * span * (.034 + .074 * breathing + .029 * chatter);
    float2 shift = wind.direction * (wind.pressure * span * (.025 + .024 * breathing));
    const float swing = wind.pressure * (.67 + .51 * chatter + .26 * breathing);
    shift += wind.direction * (hem * sin(swing));
    return float3(shift.x, lift + hem * (1.0 - cos(swing)), shift.y);
}

void windInCanvas(inout QuenchVertexIn v, InstanceData inst) {
    const float radius = inst.custom.x;
    if (radius <= 0.0) return;
    const bool valance = v.color.a >= 2.0;
    const float hem = valance ? v.color.a - 2.0 : 0.0;
    v.color.a = 1.0;
    if (quenchFrame.windSpeed.x <= 0.0) return;
    const float3 hub = mul(inst.model, float4(0, 2.72, 0, 1)).xyz;
    const QuenchWind air = quenchWindAt(hub);
    const float3 velocity = air.mean + air.gust;
    const float speed = length(velocity.xz);
    if (speed < .001) return;
    CoverWind wind;
    wind.direction = normalize(mul(transpose((float3x3)inst.model), float3(velocity.x,0,velocity.z)).xz);
    wind.pressure = min(1.25, speed / 17.0);
    const float phase = dot(hub.xz, float2(.61,.37));
    wind.wave = 6.2831853 * frac(quenchFrame.windTime.x * .625) + phase;
    wind.flutter = 6.2831853 * frac(quenchFrame.windTime.x * 2.25) - .81 * phase;
    const bool folded = inst.custom.y > .5;
    const float3 displacement = coverOffset(v.position, hem, radius, folded, wind);
    // Transport the normal-map frame with the moving weave. On the valance, +B points up its drop,
    // while the U tangent follows the horizontal stitch and hence stays at the same free length.
    const float step = .003;
    const float3 T = v.tangent.xyz;
    const float3 B = normalize(cross(v.normal, T));
    const float3 Tu = T + (coverOffset(v.position + step*T, hem, radius, folded, wind) - displacement) / step;
    const float3 Bv = B + (coverOffset(v.position + step*B, hem - (valance ? step : 0.0), radius, folded, wind) - displacement) / step;
    v.position += displacement;
    v.normal = normalize(cross(Tu, Bv));
    v.tangent.xyz = normalize(Tu);
}
#endif

#if defined(QUENCH_STAGE_FRAGMENT)
QuenchSurface wovenCover(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
    const float cavity = quenchTexture1.Sample(quenchSampler1, i.uv).r;
    s.occlusion = lerp(0.58, 1.0, cavity);
    // Under an open canopy no face that looks toward the pole sees the sun: the cloth overhead is in the way, at any
    // height of the sun. The shadow maps cannot say so of the valance: it hangs right under the roof's rim, within
    // the distance behind a translucent caster that its tinted shadow leaves out (so that the cloth does not shade
    // itself), and the sun came through onto its inner face in teeth the size of the map's texels. Such a face's
    // normal is turned until the sun is behind it.
    [branch] if (i.custom.x > 0.0 && i.custom.y < 0.5) {
        const float2 toPole = i.custom.zw - i.world.xz;
        const float inward = dot(i.normal.xz, toPole) / max(length(toPole), 1e-3);
        const float under = smoothstep(0.05, 0.30, inward);
        const float3 sun = quenchFrame.sunDir.xyz;
        s.normal = normalize(s.normal - sun * ((max(dot(s.normal, sun), 0.0) + 0.02) * under));
    }
    if (quenchFrame.rain.x > 0 && quenchFrame.rain.w > 0) {
        const float stored = quenchWetnessAt(quenchCloudShadowMap, quenchCloudShadowSampler, i.world.xz).r;
        const float exposure = quenchRainExposureLately(quenchCloudShadowMap, quenchCloudShadowSampler,
                                                         i.world + i.normal * 0.22);
        // Capillary absorption darkens yarn even in shelter. Only the exposed face acquires a water film.
        const float damp = stored * lerp(0.38, 1.0, exposure) * quenchMaterial.weather.x;
        s.albedo *= lerp(1.0, 0.48 + 0.12 * cavity, damp);
        s.roughness = lerp(s.roughness, max(0.36, s.roughness * 0.78), damp);
    }
    return s;
}
#endif

#define QUENCH_SURFACE_VERTEX windInCanvas
#define QUENCH_SURFACE wovenCover
#define QUENCH_SURFACE_NO_RAIN
#include "quench/SurfaceEntries.hlsli"
