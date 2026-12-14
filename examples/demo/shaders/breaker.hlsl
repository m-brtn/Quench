// Planing spray between the hull and the foam advected in the wake map.
// custom.xyzw = clock, coverage, side seed, inverse flight time.
#define QUENCH_SURFACE_NO_RAIN
#define QUENCH_SURFACE_NO_SNOW
#include "quench/Surface.hlsli"

// Follow the same parcels in the shape and the froth. A packet travels
// out and aft while its lip stretches into fingers and falls back.
float2 parcel(float2 uv, float4 data, float seed) {
    return float2(uv.x - data.x * data.w * (1.0+0.21*seed), uv.y + data.z + 27.1*seed);
}
void liftSheet(inout QuenchVertexIn v, InstanceData instance) {
    const float2 p = parcel(v.uv,instance.custom,v.color.r);
    const float swell = valueNoise(p*float2(2.1,5.6));
    const float fingers = valueNoise(p*float2(5.4,22.0) + swell);
    const float edge = valueNoise(p*float2(11.0,41.0));
    const float lift = (swell-0.5)*1.12 + (fingers-0.5)*0.82 + (edge-0.5)*0.41;
    const float t = v.uv.x;
    const float bell = smoothstep(0.0,0.35,v.uv.y)*(1-smoothstep(0.57,1.0,v.uv.y));
    const float burst = smoothstep(0.18,0.86,swell);
    v.position.y = min(0,v.position.y) + bell * max(0,v.position.y) * (0.36+0.85*burst)
                   + bell * (4*t*(1-t))*lift*0.57;
    // Keep the thin, trailing ends from folding into bright slivers.
    // Let adjacent jets fan into one another as they leave the chine.
    const float plume = step(0.01,v.color.r);
    const float fan = plume * smoothstep(0.0,0.55,t) * (v.uv.y-0.5);
    v.position.z += 0.66*fan + t*(0.21*(fingers-0.5) + 0.46*(swell-0.5));
    v.position.x += t*(0.32*lift + 0.08*(edge-0.5));
}

#if defined(QUENCH_STAGE_FRAGMENT)
QuenchSurface spraySheet(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
    const float2 p = parcel(i.uv,i.custom,i.color.r);
    const float swell = valueNoise(p*float2(2.1,5.6));
    const float fingers = valueNoise(p*float2(5.4,22.0) + swell);
    const float2 q = p*float2(13,61) + 1.75*float2(fingers,swell);
    const float jet = valueNoise(q);
    const float bubbles = valueNoise(q*3.1 + jet);
    const float grain = valueNoise(q*7.1);
    const float cloud = 0.2*swell+0.17*fingers+0.21*jet+0.23*bubbles+0.19*grain;
    const float fringe = smoothstep(0.0,0.41,i.uv.y)*(1.0-smoothstep(0.54,1.0,i.uv.y));
    const float wash = 1.0-step(0.01,i.color.r);
    const float body = fringe*(1.0-smoothstep(0.18,0.96,i.uv.x));
    const float density = cloud + body*(0.075+0.13*wash) - 0.11*i.uv.x;
    // Feather the overlapping plumes over a longer arc, keeping the dense wash at the hull.
    const float taper = smoothstep(0.0,lerp(0.82,0.60,wash),body);
    s.opacity = i.custom.y * smoothstep(0.37,0.79,density) * taper * (0.47+0.43*wash);
    // Air in the sheet scatters light through to its lee side.
    const float3 incident = quenchFrame.skyAmbient.rgb + quenchFrame.sunColor.rgb *
        (saturate(quenchFrame.sunDir.y)*quenchFrame.sunDir.w/QUENCH_PI);
    const float3 foam = lerp(float3(0.29,0.59,0.62),float3(0.99,0.99,0.96),smoothstep(0.24,0.57,cloud));
    s.albedo = foam*0.52;
    s.emissive = foam*incident*(0.46+0.31*grain);
    s.roughness = 0.36+0.42*bubbles;
    return s;
}
#endif
#define QUENCH_SURFACE spraySheet
#define QUENCH_SURFACE_VERTEX liftSheet
#include "quench/SurfaceEntries.hlsli"
