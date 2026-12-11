#include "quench/Surface.hlsli"

// Inflatable vinyl: glossy, thin, coloured through (its colour and print are the standard surface's); translucent
// vinyl (an alpha-blended material) casts a shadow tinted in its colour.

#if defined(QUENCH_STAGE_FRAGMENT)
// Light that passes into the thin coloured shell lights it from inside: the side away from the sun glows in the
// vinyl's colour instead of going dark. The sun is taken where it falls on the float (a point toward it, past its own
// shell), dimmed by the clouds; with the sky's light.
float3 lightInside(QuenchSurface s, QuenchSurfaceInput i) {
    float3 sun = quenchFrame.sunColor.rgb * max(quenchFrame.sunDir.y, 0.0) * quenchFrame.sunDir.w;
    [branch] if (quenchFrame.cloudShadow.w > 0.0) {
        sun *= quenchCloudShadow(quenchCloudShadowMap, quenchCloudShadowSampler, i.world);
    }
#if !QUENCH_SURFACE_HIT
    [branch] if (quenchFrame.shadowParams.x > 0.5 && quenchFrame.sunDir.w > 0.0) {
        const float3 past = i.world + quenchFrame.sunDir.xyz * 0.35;
        sun *= shadowFactor(quenchShadowMap, quenchShadowSampler, past, quenchFrame.sunDir.xyz);
    }
#endif
    const float3 tint = s.albedo / max(max(s.albedo.r, max(s.albedo.g, s.albedo.b)), 1e-3);
    return tint * tint * s.albedo * (0.16 * sun + 0.3 * quenchFrame.skyAmbient.rgb) * (1.0 / 3.14159265);
}

QuenchSurface vinyl(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
#if defined(QUENCH_ENTRY_surface_transmittance_fs)
    // The sun through translucent vinyl: its opacity on the screen is how much of what lies behind it the eye loses,
    // but its thin coloured film passes about half the sun's light in its own colour, so its shadow is tinted, not dark.
    s.opacity *= 0.6;
#else
    s.emissive += lightInside(s, i);
#endif
    return s;
}
#endif

#define QUENCH_SURFACE vinyl
#include "quench/SurfaceEntries.hlsli"
