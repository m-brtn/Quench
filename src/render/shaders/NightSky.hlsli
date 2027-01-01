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
Texture2D<float4> starsTex : QUENCH_TEXTURE(3);
SamplerState starsSampler : QUENCH_SAMPLER(3);
#elif defined(QUENCH_ENTRY_pt_fs)
Texture2D<float4> starsTex : QUENCH_TEXTURE(12);
SamplerState starsSampler : QUENCH_SAMPLER(12);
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

// The four corners of the stereographic sky hold the near side of the Moon.
// Local +x points left on screen and +y up. The lookup is north-up, west left.
float quenchLunarAlbedo(float2 uv) {
    const float2 p = clamp((0.5 - 0.5 * uv) * 96.0 - 0.5, 0.0, 94.999);
    const float2 cell = floor(p);
    const float2 texel = cell + step(48.0, cell) * 288.0;
    const float4 taps = starsTex.SampleLevel(starsSampler, (texel + 0.5) / 384.0, 0.0);
    const float2 f = frac(p);
    const float2 row = lerp(taps.xy, taps.zw, f.y);
    return lerp(row.x, row.y, f.x);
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
        col += quenchStars(dir, pixel * saturate(dot(dir, quenchFrame.cameraFwd.xyz))) *
               (quenchFrame.skyZenith.w * (1.0 - lit * exp2(-48.0 * d2)));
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
            const float surface = 0.035 + 1.39 * quenchLunarAlbedo(uv);
            const float illum = smoothstep(0.0, 0.18, phase) * (0.76 + 0.24 * phase);
            // Airglow and scattered light are in front of the Moon, even on its dark side.
            const float coverage = 1.0 - smoothstep(1.0 - edge, 1.0 + edge, r);
            col += light * (surface * illum * coverage);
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
