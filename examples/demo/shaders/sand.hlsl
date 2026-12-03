// The Water section's island (sections/WaterSection.cpp), lit by the engine's standard shading. Its colour texture
// holds what a metre of the ground looks like: sand, and under the water sand, seagrass and rock; its alpha how much
// grass grows there. This surface adds what is finer than a texel: the sand's grain and mottle, ripple marks where the
// sea reaches, the band the tide left damp with a line of wrack at its top, shells, and the grass's ragged edge.
// MaterialDesc::params[0]: xy the island's middle (xz, m), z how much longer the island is along x, w the water's
// level (m).

#include "quench/Surface.hlsli"

#if defined(QUENCH_STAGE_FRAGMENT)
// 1 where a pattern of this size (m) shows at a pixel that covers w (m) of the ground, 0 where it would alias.
float sandShows(float size, float w) { return 1.0 - smoothstep(0.3 * size, 0.8 * size, w); }

// The ripple marks' height, 0..1: ridges 0.4 m apart that follow the coast, bent and in patches.
float sandRipples(float2 xz) {
    const float2 fromMiddle = (xz - quenchMaterial.params[0].xy) / float2(max(quenchMaterial.params[0].z, 1e-3), 1.0);
    const float bend = valueNoise(xz * 0.31) * 2.9 + valueNoise(xz * 1.25 + 7.0) * 0.6;
    const float ridge = 0.5 + 0.5 * sin(6.2831853 * (length(fromMiddle) / 0.4 + bend));
    return ridge * ridge * (3.0 - 2.0 * ridge);
}

QuenchSurface sand(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
    const float grassy = s.opacity;
    s.opacity = 1.0;
    const float2 xz = i.world.xz;
    const float h = i.world.y - quenchMaterial.params[0].w;
    const float w = length(max(abs(ddx(xz)), abs(ddy(xz)))) + 1e-5;

    // Sand: mottle, grain, a few shells and pebbles.
    float3 albedo = s.albedo * (1.0 + 0.1 * (valueNoise(xz * 0.37 + 3.0) - 0.5) +
                                0.12 * (valueNoise(xz * 1.9 + 11.0) - 0.5) * sandShows(1.0, w) +
                                0.16 * (valueNoise(xz * 19.0) - 0.5) * sandShows(0.11, w) +
                                0.2 * (valueNoise(xz * 71.0 + 5.0) - 0.5) * sandShows(0.03, w));
    const float bit = valueNoise(xz * 47.0 + 41.0);
    const float bits = smoothstep(0.86, 0.9, bit) * smoothstep(0.45, 0.7, valueNoise(xz * 0.9 + 17.0)) *
                       sandShows(0.045, w) * (1.0 - smoothstep(1.2, 2.0, h));
    albedo = lerp(albedo, hash12(floor(xz * 47.0 + 41.0)) > 0.45 ? float3(0.66, 0.62, 0.54) : float3(0.2, 0.17, 0.14),
                  0.6 * bits);

    // Ripple marks, from a little above the water down into the shallows; a bump for the light and, under the
    // water, where the light is even, a shade.
    const float marked = (1.0 - smoothstep(0.05, 0.3, h)) * smoothstep(0.3, 0.6, valueNoise(xz * 0.09 + 13.0)) *
                         sandShows(0.4, w);
    float3 normal = s.normal;
    [branch] if (marked > 0.0) {
        const float e = 0.03;
        const float here = sandRipples(xz);
        const float2 slope = float2(sandRipples(xz + float2(e, 0.0)) - here, sandRipples(xz + float2(0.0, e)) - here) / e;
        normal = normalize(normal - 0.02 * marked * float3(slope.x, 0.0, slope.y));
        albedo *= 1.0 + 0.16 * marked * (here - 0.5) * saturate(-h * 4.0 + 0.3);
    }

    // What the tide left damp: darker and smoother up to a ragged line, bits of wrack along it.
    const float tide = 0.3 + 0.24 * (valueNoise(xz * 0.17 + 3.0) - 0.5) + 0.1 * (valueNoise(xz * 0.9 + 9.0) - 0.5);
    // (The bed's colours are those of sand under water: the darkening ends in the first hand of depth.)
    const float damp = (1.0 - smoothstep(-0.06, 0.04, h - tide)) * (1.0 - smoothstep(0.0, 0.2, -h));
    albedo *= lerp(float3(1.0, 1.0, 1.0), float3(0.58, 0.55, 0.5), damp);
    float roughness = lerp(s.roughness, 0.5, damp);
    const float along = exp(-pow((h - tide - 0.02) / 0.016, 2.0));
    const float wrack = along * smoothstep(0.62, 0.8, valueNoise(xz * 31.0 + 4.0)) *
                        smoothstep(0.35, 0.65, valueNoise(xz * 1.7 + 31.0)) * sandShows(0.07, w);
    albedo = lerp(albedo, float3(0.1, 0.08, 0.05), 0.35 * wrack);

    // Grass: its edge ragged within the band the texture blends over, tufts lighter and darker.
    const float edge = smoothstep(0.0, 0.2, grassy) * (1.0 - smoothstep(0.8, 1.0, grassy));
    const float ragged = grassy + edge * (0.5 * (valueNoise(xz * 0.31 + 5.0) - 0.5) +
                                          0.34 * (valueNoise(xz * 1.3) - 0.5) * sandShows(1.5, w) +
                                          0.3 * (valueNoise(xz * 6.1 + 2.0) - 0.5) * sandShows(0.33, w));
    const float grown = smoothstep(0.43, 0.57, ragged);
    const float3 grass = lerp(float3(0.06, 0.11, 0.03), float3(0.17, 0.22, 0.07), valueNoise(xz * 0.12 + 21.0)) *
                         (0.85 + 0.3 * valueNoise(xz * 1.7 + 2.0) * sandShows(1.2, w) +
                          0.35 * (valueNoise(xz * 27.0) - 0.5) * sandShows(0.08, w));
    s.albedo = lerp(albedo, grass * i.color.rgb, grown);
    s.roughness = lerp(roughness, 0.85, grown);
    s.normal = normalize(lerp(normal, s.normal, grown));
    return s;
}
#endif

#define QUENCH_SURFACE sand
#include "quench/SurfaceEntries.hlsli"
