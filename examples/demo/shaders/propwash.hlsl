// A parcel of aerated water. Its unit sphere is stretched along the propeller axis.
// custom = swirl angle, age in seconds, length/radius, entrained air.
#define QUENCH_SURFACE_NO_RAIN
#define QUENCH_SURFACE_NO_SNOW
#include "quench/Surface.hlsli"

void washFrame(inout QuenchVertexIn v, InstanceData instance) {
    v.color = float4(v.position, 1);
    v.normal = float3(0, 0, 1);
    v.tangent = float4(1, 0, 0, 1);
}

#if defined(QUENCH_STAGE_FRAGMENT)
// Interpolate adjacent lattice slices so grazing views cannot collapse the
// fine bubbles into lines. Only the high-frequency grain needs both slices.
float bubbleGrain(float3 p) {
    float z = floor(p.z);
    float f = frac(p.z);
    float2 shift = float2(37.0, 17.0);
    return lerp(valueNoise(p.xy + z * shift), valueNoise(p.xy + (z + 1.0) * shift), f * f * (3.0 - 2.0 * f));
}

// Project two oblique slices through the eddy. The advected coordinates stay attached
// to the water when the boat steers or the camera orbits.
float airDensity(float3 p, float age, float phase) {
    float a = phase + 1.25 * p.z;
    float2 spoke = float2(cos(a), sin(a));
    float2 q = float2(dot(p.xy, spoke), dot(p.xy, float2(-spoke.y, spoke.x)));
    q.x -= 0.21;
    float2 uv = q + p.z * float2(0.39, -0.54);
    float2 curl = float2(valueNoise(uv * 2.4 + age), valueNoise((q.yx - p.z * 0.41) * 3.2 - age)) - 0.5;
    float2 streak = (uv + 0.42 * curl) * float2(7.5, 10.0);
    float fine = valueNoise(streak) + 0.55 * valueNoise(streak * 2.9 + curl);
    float3 offset = float3(q + curl * 0.6, p.z);
    float density = 1.0 - dot(offset, offset) * 1.65 + 1.16 * (fine - 0.80);
    return saturate(density) * (0.32 + 0.85 * fine);
}

QuenchSurface propWash(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
    const float3 axis = i.normal;
    const float3 right = i.tangent.xyz;
    const float3 view = normalize(float3(dot(i.view, right), dot(i.view, cross(axis, right)),
                                        dot(i.view, axis) / i.custom.z));
    // Integrate three samples across the chord inside the ellipsoid.
    float3 mid = i.color.xyz - view * dot(i.color.xyz, view);
    float path = saturate(1.0 - dot(mid, mid));
    float3 stepRay = view * (sqrt(path) * 0.47);
    float density = airDensity(mid, i.custom.y, i.custom.x) * 0.46
                  + airDensity(mid + stepRay, i.custom.y, i.custom.x) * 0.27
                  + airDensity(mid - stepRay, i.custom.y, i.custom.x) * 0.27;
    float grain = bubbleGrain(mid * 62.0);
    float air = density * path * i.custom.w * (0.06 + grain * 1.36);
    float3 incident = quenchFrame.skyAmbient.rgb + quenchFrame.sunColor.rgb *
        (saturate(quenchFrame.sunDir.y) * quenchFrame.sunDir.w / QUENCH_PI);
    float3 scatter = lerp(float3(0.09, 0.35, 0.47), float3(0.59, 0.89, 0.94), saturate(air + 0.27 * grain));
    s.normal = i.view;
    s.albedo = scatter * 0.18;
    s.emissive = scatter * incident * (0.26 + 0.47 * grain);
    s.roughness = 1;
    s.opacity = saturate(air);
    return s;
}
#endif
#define QUENCH_SURFACE propWash
#define QUENCH_SURFACE_VERTEX washFrame
#include "quench/SurfaceEntries.hlsli"
