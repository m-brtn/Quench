#ifndef QUENCH_FOG_HLSLI
#define QUENCH_FOG_HLSLI

// Analytic height fog: density falling off exponentially above a base height, with sun scattering in its color.
// fogLayer was identical in TrailForge and Ashfall; fogAt and applyFog are TrailForge's without its valley layer.

#include "quench/Frame.hlsli"
#include "quench/Sky.hlsli"

// Optical depth of an exponential height layer (density a at y = 0, falloff b) along a ray from camPos.
float fogLayer(float a, float b, float3 camPos, float3 rd, float dist) {
    // Integrate from the denser endpoint. Looking down from above a thin bank
    // otherwise multiplies an underflowed camera density by an overflowing exponential.
    const float delta = b * rd.y * dist;
    const float span = abs(delta);
    // A ray that goes on far below the ground would overflow it all the same: no light comes through that much fog.
    const float dense = exp(min(-b * camPos.y - min(delta, 0.0), 40.0));
    const float mean = span < 1e-3 ? 1.0 - 0.5 * span : (1.0 - exp(-span)) / span;
    return a * dense * dist * mean;
}

// What the moist air over a sea (quench/Sky.hlsli) leaves of the light over a distance from the camera.
float3 quenchHazeThrough(float3 rd, float dist) {
    const float above = quenchFrame.cameraPos.y - quenchFrame.fogParams.z;
    const float depth = fogLayer(quenchFrame.seaHaze.x, quenchFrame.seaHaze.y, float3(0.0, above, 0.0), rd, dist);
    return exp(-quenchHazeDeep(max(depth, 0.0)) * quenchHazeSpectrum());
}

// The height fog over the sky along a direction: rgb its light, a the share of the sky it hides (before the scene's
// limit, fogColor.w). With the moist air over a sea it is the fog's own depth, as on the water below the horizon, seen
// through that air, so that no line parts the sky from the water; else a band of haze above the horizon.
float4 quenchSkyFog(float3 dir) {
    float4 fog = float4(hazeColor(dir), pow(1.0 - saturate(abs(dir.y)), 6.0) * 0.6);
    [branch] if (quenchFrame.seaHaze.x > 0.0) {
        const float above = max(quenchFrame.cameraPos.y - quenchFrame.fogParams.z, 0.0);
        const float falloff = max(quenchFrame.fogParams.y, 1e-4);
        const float depth = quenchFrame.fogParams.x * exp(-above * falloff) / (falloff * (max(dir.y, 0.0) + 0.0105));
        const float3 through = exp(-quenchHazeDepth(dir) * quenchHazeSpectrum());
        const float4 ring = quenchHazeRing(dir);
        const float4 air =
            float4(lerp(quenchHazeLight(dir, ring.w), hazeColor(dir, ring), through), 1.0 - exp(-depth));
        // Moist air that is hardly there yet takes the place of the band little by little.
        fog = lerp(fog, air, saturate(quenchFrame.seaHaze.x * 1e5));
    }
    return fog;
}

// rgb: fog color along the ray to worldPos, a: amount (0: clear). With the moist air over a sea both, the fog behind the
// air that lies in front of it: their light, and the share of the green light that they take.
float4 fogAt(float3 worldPos, float3 camPos) {
    const float3 d = worldPos - camPos;
    const float dist = length(d);
    const float density = quenchFrame.fogParams.x;
    if (dist < 1e-3 || density + quenchFrame.seaHaze.x <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
    const float3 rd = d / dist;
    const float4 ring = quenchHazeRing(rd);
    float4 fog = float4(0.0, 0.0, 0.0, 0.0);
    if (density > 0.0) {
        const float3 c = float3(camPos.x, camPos.y - quenchFrame.fogParams.z, camPos.z);
        const float optical = fogLayer(density, quenchFrame.fogParams.y, c, rd, dist);
        fog = float4(hazeColor(rd, ring), (1.0 - exp(-max(optical, 0.0))) * quenchFrame.fogColor.w);
    }
    [branch] if (quenchFrame.seaHaze.x > 0.0) {
        const float3 through = quenchHazeThrough(rd, dist);
        const float3 light = quenchHazeLight(rd, ring.w) * (1.0 - through) + through * fog.rgb * fog.a;
        const float taken = 1.0 - through.g * (1.0 - fog.a);
        fog = float4(light / max(taken, 1e-4), taken);
    }
    return fog;
}

// The height fog alone along a view ray, for light that has the moist air over a sea in it already, as the marched
// clouds' has: rgb its light, seen through that air, a the share of what lies behind it that it hides.
float4 quenchFogBefore(float3 dir, float distance) {
    const float3 eye = quenchFrame.cameraPos.xyz;
    const float3 fog = quenchFrame.fogParams.xyz;
    const float depth = fogLayer(fog.x, fog.y, float3(0.0, eye.y - fog.z, 0.0), dir, distance);
    const float4 ring = quenchHazeRing(dir);
    float3 light = hazeColor(dir, ring);
    [branch] if (quenchFrame.seaHaze.x > 0.0)
        light = lerp(quenchHazeLight(dir, ring.w), light, quenchHazeThrough(dir, distance));
    return float4(light, (1.0 - exp(-max(depth, 0.0))) * quenchFrame.fogColor.w);
}

float3 applyFog(float3 color, float3 worldPos) {
    const float4 fog = fogAt(worldPos, quenchFrame.cameraPos.xyz);
    return lerp(color, fog.rgb, fog.a);
}

#endif
