#ifndef QUENCH_WIND_HLSLI
#define QUENCH_WIND_HLSLI

// The weather's wind in the render module's shaders (docs/weather.md, "Wind"): the field of quench_weather with its
// gusts and eddies (quench/WeatherField.h), the same a game asks with weather::Weather::windAt, from the frame
// uniforms. quenchWindSway bends a vertex of grass, a bush or a tree's crown with it, for a surface shader's
// QUENCH_SURFACE_VERTEX function (quench/Surface.hlsli; build surface_shadow_vs too, so that the shadows sway):
//
//   #include "quench/Surface.hlsli"
//   #include "quench/Wind.hlsli"
//   void grassVertex(inout QuenchVertexIn v, InstanceData instance) {
//       quenchWindSway(v.position, v.normal, instance, 0.6, 1.0, 0.01); // 0.6 m tall, stiffness 1, a little flutter
//   }
//   #define QUENCH_SURFACE_VERTEX grassVertex
//   #include "quench/SurfaceEntries.hlsli"
//
// The plant's root is its object's origin and its stem the world's up. A vertex turns about the root, more toward
// the top (by an angle that grows with its height above the root), downwind as far as the wind at the plant's top
// pushes it: about 0.08 radians per m/s at stiffness 1 (grass), less for stiffer plants, at most 1.3 radians. Gusts
// bend it further and cross a field of it as waves; eddies shake it; its leaves shiver by `flutter` metres in a
// 10 m/s wind. Without a weather (no Scene::setWeather) or in a calm nothing moves. Heights are above y = 0, as the
// weather's wind profile is. The motion vectors and the traced effects see the plant unbent (docs/weather.md).
// quenchWindSwayAbout takes the root per vertex instead: a patch of grass in one instance, each blade turning about
// the ground below its vertex (root float3(p.x, 0, p.z)), so that a meadow is a few dozen instances, not thousands.

#include "quench/Frame.hlsli"
#include "quench/SceneUniforms.h"
#include "quench/WeatherField.h"

WindUniforms quenchFrameWind() {
    WindUniforms w;
    w.air = quenchFrame.windAir;
    w.speed = quenchFrame.windSpeed;
    w.time = quenchFrame.windTime;
    return w;
}

// The wind at a world point: mean, gust (mean + gust is the air's velocity, m/s) and the gusts' offset (m).
QuenchWind quenchWindAt(float3 p) { return quenchWeatherWind(quenchFrameWind(), p); }

// Custom tree meshes share a world-space offset from the root, a world normal and a unit wind direction.
// Apply the same angle in radians to the trunk and every attached part.
void quenchTreeStem(inout float3 offset, inout float3 n, float2 mean, float height, float angle) {
    const float bend = angle*saturate(offset.y/max(height,0.01));
    const float c = cos(bend), s = sin(bend);
    float2 along = float2(dot(offset.xz,mean),dot(n.xz,mean));
    float2 vertical = float2(offset.y,n.y);
    float2 delta = vertical*s + along*(c-1.0);
    offset.xz += mean*delta.x;
    n.xz += mean*delta.y;
    offset.y = vertical.x*c-along.x*s;
    n.y = vertical.y*c-along.y*s;
}

float quenchTreeBend(float speed, float stiffness, float gust) {
    return min(0.32, (0.006 + 0.022 * smoothstep(9.0, 20.0, speed)) * speed *
                     (1.0 + 0.29 * gust * quenchFrame.windSpeed.z) / max(0.1, stiffness));
}

// Return the phase so a leaf can flutter in time with its branch. Fade motion with detail.
float quenchTreeBranches(inout float3 offset, float2 mean, float height, float localSpeed, float phaseBase,
                         float motion) {
    const float t = quenchFrame.windTime.x;
    const float reach = saturate(length(offset.xz)/max(0.1,height*0.52));
    const float branchPhase = phaseBase + dot(offset,float3(0.87,0.45,0.72));
    const float wave = sin(6.2831853*frac(t*0.625)+branchPhase);
    const float flex = reach*reach*saturate(offset.y/max(0.1,height*0.52))*
                       saturate(localSpeed/11.0)*motion;
    // Gusts sweep through the outer branches faster than the trunk.
    // Use position rather than UVs so the catalog's bark and foliage
    // move together even on the reduced mesh.
    const float gale = smoothstep(11.0,26.0,localSpeed);
    const float whip = sin(6.2831853*frac(t*1.375)+1.4*branchPhase);
    const float swing = wave + gale*(0.85*wave+0.58*whip);
    offset.xz += mean*(height*flex*(0.012*swing+0.026*gale));
    offset.y += 0.006*height*flex*swing;
    return branchPhase;
}

// Bends p (object space) and its normal n with the wind, about `rootObject` (object space). height: the plant's height
// (m, world); stiffness: 1 grass, about 3 a bush, 8 or more a tree's crown; flutter: m.
void quenchWindSwayAbout(inout float3 p, inout float3 n, InstanceData instance, float3 rootObject, float height,
                         float stiffness, float flutter) {
    const float3 root = mul(instance.model, float4(rootObject, 1.0)).xyz;
    const float3 world = mul(instance.model, float4(p, 1.0)).xyz;
    const float above = world.y - root.y;
    if (above <= 0.0 || height <= 0.0 || quenchFrame.windSpeed.x <= 0.0) return;
    const QuenchWind w = quenchWindAt(float3(root.x, root.y + height, root.z));
    const float3 v = w.mean + w.gust;
    const float speed = length(v.xz);
    if (speed < 1e-3) return;
    const float r = saturate(above / height);
    const float2 downwind = v.xz / speed;
    const float3 rel = world - root;
    float3 moved = rel;
    float3 nw = mul((float3x3)instance.normalMatrix, n);
    const float tree = smoothstep(6.0, 8.0, stiffness);
    const float angle = min(speed * 0.08 / max(stiffness, 0.01), 1.3);
    quenchTreeStem(moved, nw, downwind, height, lerp(angle, min(0.32, angle), tree));
    if (tree > 0.0 && speed > 9.0)
        quenchTreeBranches(moved, downwind, height, speed, dot(root.xz, float2(0.37, 0.28)),
                           tree * smoothstep(9.0, 20.0, speed) * 8.0 / max(8.0, stiffness));
    // The leaves' shiver: fast, small, out of step from plant to plant (whole cycles in the wind's period, so that it
    // goes on where the period starts again); its phase changes smoothly with the root, so that the vertices of a
    // blade in a patch, whose roots differ a little, shiver together.
    const float t = quenchFrame.windTime.x;
    const float phase = dot(root.xz, float2(5.3, 3.7));
    const float shiver = flutter * saturate(speed / 10.0) * r;
    moved += float3(sin(6.2831853 * frac(t * 2.5) + phase), 0.4 * sin(6.2831853 * frac(t * 3.25) + phase * 1.7),
                    cos(6.2831853 * frac(t * 2.75) + phase * 0.6)) *
             shiver;
    // Back into object space: the inverse of the model's 3 x 3 is the transpose of the normal matrix's.
    p += mul(moved - rel, (float3x3)instance.normalMatrix);
    n = mul(transpose((float3x3)instance.model), nw);
}

// About the object's origin: one plant per instance.
void quenchWindSway(inout float3 p, inout float3 n, InstanceData instance, float height, float stiffness,
                    float flutter) {
    quenchWindSwayAbout(p, n, instance, float3(0.0, 0.0, 0.0), height, stiffness, flutter);
}

#endif
