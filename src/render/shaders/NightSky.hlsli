// Only sky and primary path rays need the catalogue. Samplers follow the
// existing textures of each pass. The sky cube contains no point sources.
#include "quench/Sky.hlsli"

#if defined(QUENCH_ENTRY_sky_fs)
Texture2D<float4> starsTex : QUENCH_TEXTURE(0);
SamplerState starsSampler : QUENCH_SAMPLER(0);
#elif defined(QUENCH_ENTRY_sky_layer_fs)
Texture2D<float4> starsTex : QUENCH_TEXTURE(2);
SamplerState starsSampler : QUENCH_SAMPLER(2);
#elif defined(QUENCH_ENTRY_sky_clouds_fs)
Texture2D<float4> starsTex : QUENCH_TEXTURE(5);
SamplerState starsSampler : QUENCH_SAMPLER(5);
#elif defined(QUENCH_ENTRY_pt_fs)
Texture2D<float4> starsTex : QUENCH_TEXTURE(8);
SamplerState starsSampler : QUENCH_SAMPLER(8);
#endif

#if defined(QUENCH_ENTRY_sky_fs) || defined(QUENCH_ENTRY_sky_layer_fs) || defined(QUENCH_ENTRY_sky_clouds_fs) || defined(QUENCH_ENTRY_pt_fs)
// Stereographic projection from the nadir. Each cell stores the subtexel
// position of a star, its apparent magnitude and B-V colour index.
float3 quenchStars(float3 dir, float pixel) {
    const float2 uv = 0.5 + 0.5 * dir.xz / (1.0 + dir.y);
    const float4 star = starsTex.SampleLevel(starsSampler, uv, 0.0);
    if (star.b == 0.0) return 0.0;
    const float2 delta = frac(uv * 384.0) - (star.rg * 255.0 - 64.0) / 128.0;
    const float2 angle = delta * ((1.0 + dir.y) / 192.0);
    const float mag = 6.4 - star.b * (255.0 / 32.0);
    const float sigma = clamp(pixel * (0.32 + 0.066 * saturate(1.0 - mag * 0.22)), 0.00013, 0.001);
    // At subpixel widths the temporal resolve clips isolated peaks. Restore
    // their energy without widening the core or increasing the star count.
    const float flux = exp2(1.35 * quenchFrame.options.z - 0.88 * mag - 0.72 * dot(angle, angle) / (sigma * sigma));
    const float3 tint = lerp(float3(0.68, 0.82, 1.0), float3(1.0, 0.7, 0.44), saturate(star.a * 1.18));
    // Horizon fog is applied again after cloud transmittance.
    return tint * flux * smoothstep(0.012, 0.16, dir.y);
}

float quenchLunarNoise(float2 p) {
    const float2 cell = floor(p);
    const float2 f = frac(p);
    const float2 w = f * f * (3.0 - 2.0 * f);
    const float4 v = frac(sin(dot(cell, float2(37.1, 91.7)) + float4(0, 37.1, 91.7, 128.8)) * 4375.3);
    return lerp(lerp(v.x, v.y, w.x), lerp(v.z, v.w, w.x), w.y);
}

float3 quenchNightSky(float3 col, float3 dir) {
    if (dir.y <= 0.0) return col;
    const float pixel = length(mul(quenchFrame.invViewProj, float4(0, 2.0 * quenchFrame.screen.w, 0, 0)).xyz);
    const float3 moon = quenchFrame.sunDir.xyz;
    const float3 ray = dir - moon;
    const float d2 = dot(ray, ray);
    const float3 light = quenchFrame.sunDisc.rgb * quenchFrame.sunDir.w * quenchFrame.sunGlow.w;
    const float lit = saturate(luminance(light));
    if (quenchFrame.skyZenith.w > 0.0)
        col += quenchStars(dir, pixel * saturate(dot(dir, quenchFrame.cameraFwd.xyz))) * (quenchFrame.skyZenith.w * (1.0 - lit * exp2(-48.0 * d2)));
    [branch] if (lit > 0.0 && d2 < 0.12) {
        const float radius = sqrt(max(1e-8, 2.0 - 2.0 * quenchFrame.sunDisc.w));
        const float r = sqrt(d2) / radius;
        const float edge = min(0.5, 0.68 * pixel / radius);
        col += light * (0.018 * exp2(-0.14 * r * r) + 0.005 * exp2(-0.012 * r * r));
        [branch] if (r < 1.0 + edge) {
            const float3 east = normalize(cross(abs(moon.y) > 0.999 ? float3(0, 0, 1) : float3(0, 1, 0), moon));
            const float2 uv = float2(dot(ray, east), dot(ray, cross(moon, east))) / radius;
            const float3 n = float3(uv, sqrt(saturate(1.0 - r * r)));
            // Oblique sunlight and dark basalt plains on the lit face.
            const float phase = saturate(dot(n, float3(0.53, 0.18, 0.828)));
            const float2 q = uv * (1.4 - 0.4 * n.z) + 3.2;
            const float sea = 0.62 * quenchLunarNoise(q * 3.1) + 0.26 * quenchLunarNoise(q * 7.5)
                            + 0.12 * quenchLunarNoise(q * 16.0);
            const float surface = 0.38 + 0.56 * smoothstep(0.35, 0.63, sea);
            const float3 disc = light * (0.008 + surface * smoothstep(0.0, 0.22, phase) * (0.57 + 0.43 * phase));
            col = lerp(col, disc, 1.0 - smoothstep(1.0 - edge, 1.0 + edge, r));
        }
    }
    return col;
}

// Only primary sky rays see the small lights. Glossy surfaces already receive
// the directional light, and the low-resolution sky cube cannot resolve stars.
float3 quenchVisibleSky(float3 col, float3 dir) {
    [branch] if (quenchFrame.sunGlow.w > 0.5 || quenchFrame.skyZenith.w > 0.0)
        col = quenchNightSky(col, dir);
    return quenchFrame.sunGlow.w > 0.5 ? col : quenchSunDisc(col, dir);
}

#endif
