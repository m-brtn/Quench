// The sun's glare (RenderSettings::sunGlare; docs/render.md, "The sun's glare"): what a camera's lens makes of a sun in
// the picture. Light scattered in the glass whitens the picture around the sun and falls off with the angle; the edges of
// the aperture's blades draw a star; light sent back and forth between the lenses leaves ghosts on the line through the
// middle of the picture.
//
// The veil is the CIE's glare spread function for an eye or a lens (Vos and van den Berg 1999, its first terms): the
// radiance at an angle a (degrees) from a source that gives the lens an irradiance E is E (10 / a^3 + 5 / a^2) in
// candela and lux, and the same ratio in this engine's units. The star and the ghosts are drawn to look like a camera's.
//
// Bindings: fragment uniform slot 0 holds FrameUniforms, slot 1 GlareUniforms; the inputs are textures from slot 0.

#include "quench/Bindings.hlsli"
#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"
#include "quench/Fullscreen.hlsli"
#include "quench/Sky.hlsli"

#include "GlareUniforms.h"

cbuffer GlareBlock : QUENCH_UNIFORM(1) {
    GlareUniforms glare;
};

// The place in the picture (uv) of a direction in the camera's axes.
float2 glarePlace(float3 d) {
    return float2(0.5 + 0.5 * d.x / (max(d.z, 1e-4) * glare.lens.x), 0.5 - 0.5 * d.y / (max(d.z, 1e-4) * glare.lens.y));
}

// The lens's own axes across a direction in the camera's: x to the right, y up.
void glareAxes(float3 z, out float3 x, out float3 y) {
    x = normalize(float3(z.z, 0.0, -z.x));
    y = cross(z, x);
}

#if defined(QUENCH_ENTRY_glare_visible_fs)
Texture2D<float4> pictureTex : QUENCH_TEXTURE(0);
SamplerState pictureSampler : QUENCH_SAMPLER(0);
Texture2D<float4> beforeTex : QUENCH_TEXTURE(1);
SamplerState beforeSampler : QUENCH_SAMPLER(1);

// How much of the sun's disc the picture shows: its brightness there against the disc's own, so whatever stands or
// drifts before the sun dims the glare by as much as it hides, a palm's leaves as well as thin cloud. yz: the middle of
// what shows, from the middle of the disc, in its radii: of a sun half set the light comes from over the horizon.
float4 glare_visible_fs(FullscreenOut vin) : SV_Target0 {
    const float3 z = glare.sun.xyz;
    float3 x, y;
    glareAxes(z, x, y);
    const float3 sun = quenchFrame.sunDir.xyz;
    const float bare = luminance(skyRadiance(sun));
    const float full = max(luminance(quenchSunDisc(((float3)(0.0)), sun)) * 0.8, 1e-4);
    float seen = 0.0;
    float2 middle = float2(0.0, 0.0);
    float inside = 0.0;
    const int taps = 28;
    for (int i = 0; i < taps; ++i) {
        const float r = sqrt((float(i) + 0.5) / float(taps)) * 0.86 * glare.sun.w;
        const float a = float(i) * 2.399963;
        const float2 uv = glarePlace(z + (x * cos(a) + y * sin(a)) * tan(r));
        if (any(uv < 0.0) || any(uv > 1.0)) continue;
        inside += 1.0;
        const float shows =
            saturate((luminance(pictureTex.SampleLevel(pictureSampler, uv, 0.0).rgb) - 1.6 * bare) / full);
        seen += shows;
        middle += shows * float2(cos(a), sin(a)) * r / glare.sun.w;
    }
    const float3 last = beforeTex.SampleLevel(beforeSampler, float2(0.5, 0.5), 0.0).rgb;
    // Off the picture's edge nothing tells whether the sun still shines: the last look holds.
    const bool fresh = glare.light.w >= 1.0;
    const float3 before = fresh && inside < 1.0 ? float3(last.r, 0.0, 0.0) : last;
    const float3 now = float3(inside > 0.0 ? seen / inside : before.r, seen > 0.02 ? middle / seen : before.yz);
    const float weight = fresh ? 1.0 : glare.light.w * inside / float(taps);
    return float4(lerp(before, now, weight), 1.0);
}
#endif

#if defined(QUENCH_ENTRY_glare_fs)
Texture2D<float4> visibleTex : QUENCH_TEXTURE(0);
SamplerState visibleSampler : QUENCH_SAMPLER(0);

float glareHash(float n) { return frac(sin(n * 91.7) * 43758.5453); }

// A soft round ghost of radius `r` at `at` (units of half the picture's height), a little brighter at its rim.
float ghostDisc(float2 p, float2 at, float r, float rim) {
    const float d = length(p - at) / r;
    return (1.0 - smoothstep(0.82, 1.06, d)) * lerp(1.0, saturate(d * d), rim);
}

// The same with the aperture's eight sides.
float ghostIris(float2 p, float2 at, float r, float rim) {
    const float2 q = abs(p - at) / r;
    const float d = max(max(q.x, q.y), (q.x + q.y) * 0.7071);
    return (1.0 - smoothstep(0.86, 1.02, d)) * lerp(1.0, saturate(d * d * d), rim);
}

float4 glare_fs(FullscreenOut vin) : SV_Target0 {
    const float3 visible = visibleTex.SampleLevel(visibleSampler, float2(0.5, 0.5), 0.0).rgb;
    const float share = smoothstep(0.0, 0.9, visible.r) * glare.lens.w;
    if (share <= 0.002) return float4(0.0, 0.0, 0.0, 0.0);
    const float2 ndc = float2(vin.uv.x * 2.0 - 1.0, 1.0 - vin.uv.y * 2.0);
    const float3 ray = normalize(float3(ndc * glare.lens.xy, 1.0));
    // Around the middle of the part of the disc that shows.
    float3 x, y;
    glareAxes(glare.sun.xyz, x, y);
    const float3 z = normalize(glare.sun.xyz + (x * visible.y + y * visible.z) * glare.sun.w);
    glareAxes(z, x, y);
    const float angle = 2.0 * asin(saturate(length(ray - z) * 0.5)) * 57.29578;
    const float2 around = float2(dot(ray, x), dot(ray, y));
    const float phi = atan2(around.y, around.x);

    // ---- the veil: red light scatters widest. Its heart is round: a flat one of the disc's size would show as a second
    // disc in front of the sea or the cloud that hides a part of the first.
    const float3 wide = float3(0.93, 1.0, 1.24);
    const float3 a = max(angle, 0.05) * wide;
    const float3 core = 0.45 * wide;
    const float3 peak = 10.0 / (core * core * core) + 5.0 / (core * core);
    float3 light = 10.0 / (a * a * a) + 5.0 / (a * a) * exp(-a / 32.0);
    light = light * peak / (light + peak);

    // ---- the star: eight soft rays of unequal length, each a bundle of finer ones
    const float spread = 0.785398; // 45 degrees
    const float turn = phi + 0.21;
    const float nearest = floor(turn / spread + 0.5);
    float star = 0.0;
    for (int i = -1; i <= 1; ++i) {
        const float ray8 = nearest + float(i);
        const float id = ray8 - 8.0 * floor(ray8 / 8.0);
        const float off = turn - ray8 * spread - (glareHash(id + 3.0) - 0.5) * 0.17;
        const float length8 = lerp(11.0, 19.0, glareHash(id + 17.0));
        const float width = lerp(1.15, 0.34, saturate((angle - 2.0) / length8)) * lerp(0.8, 1.25, glareHash(id + 29.0));
        const float side = angle * sin(clamp(off, -1.5, 1.5)) / width;
        const float along = saturate(1.0 - angle / length8);
        star += exp(-side * side) * along * along * lerp(0.75, 1.2, glareHash(id + 41.0));
    }
    const float fibres = 0.82 + 0.18 * sin(phi * 47.0 + 1.3 * sin(phi * 13.0)) * smoothstep(3.0, 7.0, angle);
    const float3 starFall = 1.0 / (pow(a, ((float3)(1.55))) * 0.55 + 4.0);
    light += star * fibres * starFall * 11.0;

    // ---- the ghosts, on the line from the sun through the middle of the picture
    float3 ghosts = ((float3)(0.0));
    [branch] if (glare.lens.z > 0.0) {
        const float aspect = glare.lens.x / glare.lens.y;
        const float2 p = float2(ndc.x * aspect, ndc.y);
        const float2 s = float2(z.x / (z.z * glare.lens.y), z.y / (z.z * glare.lens.y));
        const float away = length(s);
        const float2 axis = s / max(away, 1e-3);
        ghosts += float3(1.0, 0.98, 0.86) * ghostDisc(p, s * -0.36, 0.012, 0.2) * 0.26;
        ghosts += float3(0.86, 1.0, 0.92) * ghostDisc(p, s * -0.52, 0.016, 0.2) * 0.20;
        ghosts += float3(1.0, 0.8, 0.5) * ghostDisc(p, s * 0.42, 0.024, 0.4) * 0.040;
        ghosts += float3(0.45, 0.7, 1.0) * ghostIris(p, s * -0.20, 0.085, 0.75) * 0.011;
        ghosts += float3(0.5, 1.0, 0.62) * ghostIris(p, s * -1.28, 0.19, 0.8) * 0.011;
        ghosts += float3(1.0, 0.62, 0.5) * ghostIris(p, s * 0.66, 0.13, 0.85) * 0.008;
        // A fan of colours: light that left the barrel split, green at its tip, red and violet at its far end.
        const float2 q = p - s * -0.74;
        const float along = dot(q, -axis);
        const float over = dot(q, float2(-axis.y, axis.x));
        const float reach = 0.34;
        const float u = along / reach;
        if (u > 0.0 && u < 1.0) {
            const float half8 = 0.012 + along * 0.44;
            const float w = over / half8;
            const float body = exp(-w * w * 1.8) * smoothstep(0.0, 0.10, u) * (1.0 - smoothstep(0.35, 1.0, u));
            const float hue = u + 0.12 * w;
            const float3 tint = saturate(float3(smoothstep(0.18, 0.55, hue) + 0.10, 1.05 - abs(hue - 0.22) * 2.6,
                                                0.55 - hue * 1.7 + smoothstep(0.62, 0.95, hue) * 0.9));
            ghosts += tint * body * 0.105;
        }
        // They fade where the sun nears the middle (all would pile up on it) and where it leaves the picture.
        ghosts *= smoothstep(0.10, 0.42, away) * glare.lens.z;
    }
    // The coatings of the lenses give the ghosts their colours; of the sun's own hue a low one keeps but half.
    const float3 sent = lerp(((float3)(dot(glare.light.rgb, float3(0.2126, 0.7152, 0.0722)))), glare.light.rgb, 0.45);
    return float4((light * glare.light.rgb + ghosts * sent) * share, 0.0);
}
#endif
