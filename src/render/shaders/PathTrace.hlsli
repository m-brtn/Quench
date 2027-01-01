// The reference path tracer of quench::render::Renderer (RenderSettings::pathTracer; docs/render.md, "Path tracer"):
// one path per pixel and frame through the frame's jittered point of the pixel, accumulated into a running mean until the
// camera, the scene or the settings change. At each hit: the emissive light, the sun (a random point of its disc,
// with a shadow ray) and one local light chosen at random (with a shadow ray toward a point of its sphere, or of an
// area light's shape), then the next direction from the standard surface's BRDF (GGX visible normals, anisotropic
// where the surface is, or a cosine lobe, chosen by the Fresnel weight), with Russian roulette after the second
// bounce. Area lights are sampled both ways: by a point of their shape and by the BRDF's rays that hit the shape,
// weighted by multiple importance sampling (the power heuristic). Translucent surfaces are crossed with the
// probability of their transparency. The sky is seen without the sun disc after the first bounce (the sun comes by
// its shadow rays), so mirrors show no sun disc. Uses ray queries: compiled by DXC.
//
// The scene's water (RaySea.hlsli knows where it stands; it is not in the top level): a path that comes to its surface
// goes on as the mirrored or the bent ray, chosen by the Fresnel reflectance (from the eye as both, in turn), about the slope of its waves with the
// spread of those narrower than the ray. In the water the light falls off with the way, what the water scatters toward
// the eye is added from the formula of water.hlsl (no scattered paths: its colour is that of the real-time frame), and
// what lies there gets the sun bent at the surface and gathered by the waves (caustics). A wake's foam is a white,
// diffuse surface. Between two places over the water lies the frame's fog and haze.
//
// Bindings: RayHit.hlsli with QUENCH_RT_SAMPLERS 14. Slots 4 and 5 hold marks and displacement instead of probes, 7 to 10
// those of RaySea.hlsli, 11 the accumulation so far, 12 the star catalogue, 13 the albedo of the prepass, which has the first surface; uniform 3 PathWaterUniforms.

#ifndef QUENCH_PATH_TRACE_HLSLI
#define QUENCH_PATH_TRACE_HLSLI

#include "quench/Fullscreen.hlsli"

#include "RayHit.hlsli"
#include "NightSky.hlsli"

#if !defined(PT_LIVE)
Texture2D<float4> accumulationTex : QUENCH_TEXTURE(11);
SamplerState accumulationSampler : QUENCH_SAMPLER(11);
#endif
cbuffer PathWaterBlock : QUENCH_UNIFORM(3) {
    PathWaterUniforms wd;
};
#include "WaterHull.hlsli"

// Smith's masking of GGX for one direction (alpha = roughness^2).
float ptSmithG1(float NdotX, float alpha) {
    const float a2 = alpha * alpha;
    return 2.0 * NdotX / (NdotX + sqrt(a2 + (1.0 - a2) * NdotX * NdotX));
}

// The same for an anisotropic lobe (alpha.x along T, alpha.y along B).
float ptSmithG1Anisotropic(float3 N, float3 T, float3 B, float3 X, float2 alpha) {
    const float NdotX = max(dot(N, X), 1e-4);
    return 2.0 * NdotX / (NdotX + length(float3(alpha.x * dot(T, X), alpha.y * dot(B, X), NdotX)));
}

// The density (per solid angle) of the BRDF sampling below choosing L: the visible normals of the GGX lobe with
// probability `specular`, else the cosine lobe, over the other side with probability `passing`.
float ptBrdfPdf(RtSurface s, float3 V, float3 L, float specular, float passing) {
    const float3 N = s.normal;
    const float NdotL = dot(N, L);
    if (NdotL <= 0.0) return (1.0 - specular) * passing * -NdotL / QUENCH_PI;
    const float NdotV = max(dot(N, V), 1e-4);
    const float3 H = normalize(V + L);
    float D, G1;
    if (s.anisotropy > 0.0) {
        float3 T, B;
        ggxAnisotropicFrame(N, s.anisotropyDirection, T, B);
        const float2 a = ggxAnisotropicAlpha(s.roughness, s.anisotropy);
        const float a2 = a.x * a.y;
        const float3 d = float3(a.y * dot(T, H), a.x * dot(B, H), a2 * dot(N, H));
        const float w2 = a2 / max(dot(d, d), 1e-12);
        D = a2 * w2 * w2 / QUENCH_PI;
        G1 = ptSmithG1Anisotropic(N, T, B, V, a);
    } else {
        const float alpha = max(s.roughness * s.roughness, 1e-3);
        const float a2 = alpha * alpha;
        const float NdotH = saturate(dot(N, H));
        const float k = NdotH * NdotH * (a2 - 1.0) + 1.0;
        D = a2 / (QUENCH_PI * k * k);
        G1 = ptSmithG1(NdotV, alpha);
    }
    // Visible normals: G1(V) D(H) max(V.H, 0) / N.V per solid angle of H, divided by 4 V.H for L.
    return specular * G1 * D / (4.0 * NdotV) + (1.0 - specular) * (1.0 - passing) * NdotL / QUENCH_PI;
}

// Light from a local light toward P (unshadowed): the direction and irradiance on a surface facing it.
float3 ptLocalLight(LocalLight light, float3 P, out float3 L, out float distance) {
    const int type = int(light.color.w);
    L = -light.direction.xyz;
    distance = 1e4;
    if (type == 0) return light.color.rgb;
    const float3 d = light.positionRange.xyz - P;
    const float d2 = max(dot(d, d), 1e-4);
    distance = sqrt(d2);
    L = d / distance;
    const float r = d2 / max(light.positionRange.w * light.positionRange.w, 1e-6);
    const float window = saturate(1.0 - r * r);
    float attenuation = window * window / d2;
    if (type == 2) {
        const float t = saturate((dot(-L, light.direction.xyz) - light.direction.w) * light.cone.x);
        attenuation *= t * t;
    }
    return light.color.rgb * attenuation;
}

// The light of one direction that the clear layer over a surface mirrors (quenchCoatLight of quench/Surface.hlsli).
float3 ptCoatLight(RtSurface s, float3 V, float3 L, float3 E) {
    const float NdotL = saturate(dot(s.normal, L));
    if (s.coat.x <= 0.0 || NdotL <= 0.0) return float3(0.0, 0.0, 0.0);
    const float3 H = normalize(L + V);
    const float F = s.coat.z + (1.0 - s.coat.z) * pow(1.0 - saturate(dot(V, H)), 5.0);
    const float NdotV = max(dot(s.normal, V), 1e-3);
    return E * (s.coat.x * F * NdotL * ggxSpec(saturate(dot(s.normal, H)), NdotV, NdotL, s.coat.y));
}

float ptPowerHeuristic(float a, float b) { return a * a / max(a * a + b * b, 1e-30); }

// ---------------------------------------------------------------- the water

static const float kPtWaterIndex = 1.333;

// How much longer the sun's light travels in the water than straight down.
float ptSunSlant() {
    const float y = quenchFrame.sunDir.y;
    return 1.0 / sqrt(1.0 - (1.0 - y * y) / 1.777);
}

// The surface's height at a place (world y).
float ptSeaHeight(float2 xz) { return rtHit.sea.x + rtSeaNear(xz, 0.0).x; }

// Fresnel's reflectance of the surface for light that comes from one side of it. `eta`: the index of the side it comes
// from over that of the other. `cosine`: of the angle it comes in at. `bent`: the cosine on the other side.
float ptWaterFresnel(float cosine, float eta, out float bent) {
    const float k = 1.0 - eta * eta * (1.0 - cosine * cosine);
    bent = sqrt(max(k, 0.0));
    if (k <= 0.0) return 1.0;
    const float a = (eta * cosine - bent) / (eta * cosine + bent), b = (cosine - eta * bent) / (cosine + eta * bent);
    return 0.5 * (a * a + b * b);
}

// The ripples shorter than the last cascade's waves (waterRipples() of water.hlsl, which has the reasons for the numbers):
// their slope, and in `share` how much of the variance of those short waves the ray sees one by one.
float2 ptRipples(float2 xz, float4 spread, float2 longer, out float share) {
    share = 0.0;
    float2 sum = float2(0.0, 0.0);
    const int c = int(rtHit.sea.y) - 1;
    if (c < 1 || rtHit.sea.z <= 0.0 || rtHit.seaSlopes[c] <= 0.0) return sum;
    const float2 wind = wd.view.zw;
    const float2 sides = float2(length(spread.xy), length(spread.zw));
    const float longSide = max(sides.x, sides.y), shortSide = max(min(sides.x, sides.y), longSide / 8.0);
    const float modes = rtHit.seaGrid.x;
    [unroll] for (int k = 0; k < 2; ++k) {
        const float side = rtHit.seaPatches[c] * (k == 0 ? 4.23 : 6.71);
        const float2 lod = log2(max(float2(shortSide, longSide) * (side * modes), 1.0));
        [branch] if (lod.x < 4.0) {
            const float2 t = k == 0 ? float2(0.829, 0.559) : float2(0.743, -0.669);
            const float2 at = xz - wind * (0.17 * quenchFrame.cameraPos.w);
            const float2 uv = float2(t.x * at.x + t.y * at.y, t.x * at.y - t.y * at.x) * side + 0.37 * float(k + 1);
            const float2 gx = float2(t.x * spread.x + t.y * spread.y, t.x * spread.y - t.y * spread.x) * side;
            const float2 gy = float2(t.x * spread.z + t.y * spread.w, t.x * spread.w - t.y * spread.z) * side;
            const float2 d = rtWaves.SampleGrad(rtWavesSampler, float3(uv, float(c)), gx, gy).xy;
            sum += float2(t.x * d.x - t.y * d.y, t.y * d.x + t.x * d.y);
            const float2 seen = saturate(1.0 - lod / log2(modes));
            share += 0.25 * 0.78 * (seen.x + seen.y);
        }
    }
    const float seat = clamp(1.0 - 1.7 * dot(longer, wind), 0.45, 1.6);
    return sum * (seat * sqrt(0.5 * 0.78 * rtHit.sea.z / rtHit.seaSlopes[c]));
}

// The surface's normal at a place (up) for a ray that covers `spread` of it: the slope of the waves it resolves, and a
// random one of those it does not. `mean`: without that random part, `rough`: its mean square slope.
float3 ptWaterNormal(float2 xz, float depth, float4 spread, float3 V, inout uint seed, out float3 mean,
                     out float rough, out float2 imageSlope) {
    const float2 sides = float2(length(spread.xy), length(spread.zw));
    const float longSide = max(sides.x, sides.y);
    const float imageSpan = waterImageSpan(min(sides.x, sides.y), longSide);
    float blown = 0.0;
    [branch] if (wd.windPatch.x > 0.0)
        blown = waterWindPatch(xz, longSide, wd.view.zw, wd.windPatch.y) * wd.windPatch.x;
    float2 slope = rtSeaSlope(xz, depth, spread, 0.7 * blown, imageSpan, rough, imageSlope);
    float share;
    const float2 ripples = ptRipples(xz, spread, slope, share);
    slope += ripples;
    const int last = max(int(rtHit.sea.y) - 1, 0);
    imageSlope += ripples * waterImageKeep(rtHit.seaPatches[last] * 4.23, imageSpan);
    // rtSeaSlope() keeps 1e-4 for the filtered reflections. A path needs none of it: still water is a mirror.
    rough = max((rough - 1e-4 - rtHit.sea.z * share) * waterWindRuffle(blown), 1e-8);
    mean = normalize(float3(-slope.x, 1.0, -slope.y));
    // The viewer sees a slope by the area it turns to them, and none that faces away: a few are drawn, and one of them
    // is kept by that area. Turned to the edge instead, those that face away would all mirror the foot of the shore.
    float2 kept = slope;
    float sum = 0.0;
    [loop] for (int i = 0; i < 6; ++i) {
        const float r = sqrt(-rough * log(max(1.0 - rtRandom(seed), 1e-6)));
        const float a = 6.2831853 * rtRandom(seed);
        const float2 s = slope + r * float2(cos(a), sin(a));
        const float area = max(V.y - s.x * V.x - s.y * V.z, 0.0);
        sum += area;
        if (area > 0.0 && rtRandom(seed) * sum <= area) kept = s;
    }
    return normalize(float3(-kept.x, 1.0, -kept.y));
}

// What the water between two places leaves of the light, and what it scatters toward `origin` on the way (waterVeil()
// of water.hlsl, which has the derivation).
void ptVeil(float3 origin, float3 ray, float distance, bool within, inout uint seed, inout float3 throughput,
            inout float3 radiance) {
    const float2 mid = origin.xz + ray.xz * min(0.5 * distance, 10.0);
    const QuenchWaterOptics medium = quenchWaterAt(rtHit.seaOptics, mid.x, mid.y, rtSeaDepth(mid, QUENCH_WATER_BED_LAYERS));
    const float3 extinction = medium.absorption.rgb + medium.scattering.rgb;
    const float3 deep = 0.33 * medium.scattering.rgb / max(extinction, 1e-6);
    const float3 L = quenchFrame.sunDir.xyz;
    const float slant = ptSunSlant();
    const float depth = max(rtHit.sea.x - origin.y, 0.0);
    const float sunRate = max(1.0 - slant * ray.y, 0.08), skyRate = max(1.0 - ray.y, 0.08);
    float3 sun = float3(0.0, 0.0, 0.0);
    [branch] if (quenchFrame.sunDir.w > 0.0 && L.y > 0.0) {
        const float3 bent = normalize(float3(L.x / kPtWaterIndex, 1.0 / slant, L.z / kPtWaterIndex));
        // The shadow in the water of what stands in it and over it: whether the sun reaches one place on the ray, chosen
        // as often as light comes from there. One place for all three colours (a partial shadow's hue is approximate).
        const float rate = max(dot(extinction, float3(0.3333, 0.3333, 0.3333)) * sunRate, 1e-4);
        const float at = -log(max(1.0 - rtRandom(seed) * (1.0 - exp(-rate * distance)), 1e-6)) / rate;
        const float3 place = origin + ray * min(at, distance);
        const float up = max(ptSeaHeight(place.xz) - place.y, 0.0) / max(bent.y, 0.1);
        const float3 from = place + bent * up + float3(0.0, 0.01, 0.0);
        sun = quenchFrame.sunColor.rgb * quenchOvercastSun(from) * rtVisibility(place, bent, up) *
              rtVisibility(from, L, 1e4) * (L.y / QUENCH_PI) *
              (within ? 1.0 + 2.5 * pow(saturate(dot(ray, bent)), 6.0) : 1.0);
    }
    // At the entry point a nearby hull can hide the sky as well as the sun. Sample the
    // cosine hemisphere independently of the following bounces, with the same reach as rtSeaSeen.
    float3 sky = quenchFrame.skyAmbient.rgb;
    const float far = smoothstep(60.0, 80.0, length(origin - quenchFrame.cameraPos.xyz));
    [branch] if (!within && ray.y < 0.0 && far < 1.0 && any(sky > 0.0)) {
        uint skySeed = rtHash(seed ^ 0xf139u);
        const float3 up = rtCosineDirection(float3(0, 1, 0), float2(rtRandom(skySeed), rtRandom(skySeed)));
        sky *= lerp(rtVisibility(origin, up, 8.0), float3(1, 1, 1), far);
    }
    float3 added = deep * (sun * exp(-extinction * (slant * depth)) * (1.0 - exp(-extinction * (sunRate * distance))) /
                               sunRate +
                           sky * exp(-extinction * depth) *
                               (1.0 - exp(-extinction * (skyRate * distance))) / skyRate);
    // `deep` is what leaves a deep sea upward, light scattered more than once included. The sums above have half of it for
    // a ray from the air, whose light goes down and comes back; from within as waterVeil().
    added *= within ? 1.8 : 2.0;
    radiance += throughput * added;
    throughput *= exp(-extinction * distance);
}

// The sun's light on what lies `below` m under the surface, over what flat water would give it (waterCaustics() of
// water.hlsl for the open sea).
float ptCaustics(float3 bed, float below, float slant) {
    if (wd.view.y <= 0.0 || below < 0.03 || quenchFrame.sunDir.y < 0.05) return 1.0;
    const float2 at = bed.xz + quenchFrame.sunDir.xz * (below * slant / kPtWaterIndex);
    const float depth = rtSeaDepth(at), modes = rtHit.seaGrid.x;
    float hxx = 0.0, hzz = 0.0, hxz = 0.0;
    const float4 lee = rtSeaLee(at);
    for (int c = rtHit.seaBounds.z > 0.0 ? 0 : 1; c < int(rtHit.sea.y); ++c) {
        const float texels = rtHit.seaPatches[c] * modes;
        const float lod = log2(max(0.05 * below * texels, 1.0));
        [branch] if (texels > 0.0 && lod < log2(modes) - 1.0) {
            const float step = exp2(lod) / texels;
            const float2 uv = at * rtHit.seaPatches[c] + 0.5 / modes, o = float2(step * rtHit.seaPatches[c], 0.0);
            const float2 x1 = rtWaves.SampleLevel(rtWavesSampler, float3(uv + o.xy, float(c)), lod).xy;
            const float2 x0 = rtWaves.SampleLevel(rtWavesSampler, float3(uv - o.xy, float(c)), lod).xy;
            const float2 z1 = rtWaves.SampleLevel(rtWavesSampler, float3(uv + o.yx, float(c)), lod).xy;
            const float2 z0 = rtWaves.SampleLevel(rtWavesSampler, float3(uv - o.yx, float(c)), lod).xy;
            const float share =
                (rtHit.seaGrid.y > 0.5 ? quenchWaterShoal(depth, rtHit.seaShoal[c]) : 1.0) * lee[c];
            const float scale = 0.5 / step * share;
            hxx += (x1.x - x0.x) * scale;
            hzz += (z1.y - z0.y) * scale;
            hxz += 0.5 * ((x1.y - x0.y) + (z1.x - z0.x)) * scale;
        }
    }
    const float g = 0.25 * below * slant * wd.view.y;
    const float spread = (1.0 + g * hxx) * (1.0 + g * hzz) - g * g * hxz * hxz;
    return lerp(1.0, 0.92 * min(1.0 / max(abs(spread), 0.15), 5.0), saturate(below / 0.15));
}

// The sun on something under the water: its direction there, and its light on a face that turns to it.
float3 ptSunUnderWater(float3 P, out float3 L) {
    const float3 sun = quenchFrame.sunDir.xyz;
    L = sun;
    if (sun.y < 0.02) return float3(0.0, 0.0, 0.0);
    const float slant = ptSunSlant();
    L = normalize(float3(sun.x / kPtWaterIndex, 1.0 / slant, sun.z / kPtWaterIndex));
    const float below = max(ptSeaHeight(P.xz) - P.y, 0.0), way = below * slant;
    const float3 surface = P + L * way;
    float bent;
    const float enters = 1.0 - ptWaterFresnel(sun.y, 1.0 / kPtWaterIndex, bent);
    const QuenchWaterOptics medium = quenchWaterAt(rtHit.seaOptics, P.x, P.z,
                                                   rtSeaDepth(P.xz, QUENCH_WATER_BED_LAYERS));
    const float3 kept = exp(-(medium.absorption.rgb + medium.scattering.rgb) * way);
    float3 light = quenchFrame.sunColor.rgb * quenchOvercastSun(surface) * kept *
                   (enters * sun.y / L.y * ptCaustics(P, below, slant));
    light *= rtVisibility(P, L, way);
    return light * rtVisibility(surface + float3(0.0, 0.01, 0.0), sun, 1e4);
}

// The albedo and metallic of the prepass, whose depth, normal and roughness RayHit.hlsli has.
Texture2D<float4> firstAlbedoTex : QUENCH_TEXTURE(13);
SamplerState firstAlbedoSampler : QUENCH_SAMPLER(13);

// G-buffer tags in SurfaceEntries.hlsli: plain, backlit, or backlit with a crown filter.
float ptRoughness(float tagged) { return saturate(tagged - (tagged > 3.5 ? 4.0 : tagged > 1.5 ? 2.0 : 0.0)); }

// What a path met first, for the denoiser.
struct PtFirst {
    float3 position;
    bool sky;
    float3 normal;
    float roughness;
    float3 diffuse;  // its diffuse albedo
    float3 specular; // the share of the light from around that it mirrors
};

// A ray sees a longer stretch of water along its direction than across it.
float4 ptWaveSpread(float3 dir, float width) {
    const float2 along = dir.xz / max(length(dir.xz), 1e-4);
    return float4(along * (width / max(abs(dir.y), 0.03)), float2(-along.y, along.x) * width);
}

#if defined(PT_LIVE)
// Match the water body in rtSeaSeen, including the colour of the bed in shallow water.
PtFirst ptWaterGuide(float3 P, float3 V, float3 mean, float rough, bool inside) {
    const float bed = max(rtSeaDepth(P.xz, QUENCH_WATER_BED_LAYERS), 0.0);
    const QuenchWaterOptics medium = quenchWaterAt(rtHit.seaOptics, P.x, P.z, bed);
    const float3 ext = max(medium.absorption.rgb + medium.scattering.rgb, 1e-6);
    const float3 body = lerp(0.33 * medium.scattering.rgb / ext, float3(0.40, 0.36, 0.27),
                             exp(-2.0 * ext * bed));
    float unused;
    const float F = ptWaterFresnel(saturate(abs(dot(mean, V))), inside ? kPtWaterIndex : 1.0 / kPtWaterIndex, unused);
    PtFirst first;
    first.position = P;
    first.sky = false;
    first.normal = inside ? -mean : mean;
    first.roughness = sqrt(sqrt(rough));
    first.diffuse = (1.0 - F) * body;
    first.specular = F.xxx;
    return first;
}
#endif

// The light along the camera's ray through a place on the screen (pixels).
float3 ptPath(float2 pixel, int2 p, inout uint seed, out PtFirst first) {
    first.position = float3(0.0, 0.0, 0.0);
    first.sky = true;
    first.normal = float3(0.0, 1.0, 0.0);
    first.roughness = 1.0;
    first.diffuse = float3(1.0, 1.0, 1.0);
    first.specular = float3(0.0, 0.0, 0.0);
    float4 mark = float4(0, 0, 0, 0);
    bool looking = true;                        // nothing met yet
    float3 seen = float3(0.0, 0.0, 0.0);        // the light of the first surface itself
    const float2 ndc = float2(pixel.x * quenchFrame.screen.z * 2.0 - 1.0, 1.0 - pixel.y * quenchFrame.screen.w * 2.0);
    const float4 away = mul(quenchFrame.invViewProj, float4(ndc, 1e-6, 1.0));
    float3 origin = quenchFrame.cameraPos.xyz;
    float3 dir = normalize(away.xyz / away.w - origin);
    float3 throughput = float3(1.0, 1.0, 1.0);
    float3 radiance = float3(0.0, 0.0, 0.0);
    float brdfPdf = 0.0; // the density the last bounce chose `dir` with (0: the camera ray)
    const int bounces = int(rtHit.path.x);
    const int lights = int(rtLights.count.z); // the nearest, as the ray hits
    const float sunCos = quenchFrame.sunDisc.w;
    const bool sea = rtHit.sea.w > 0.0;
    bool inWater = sea && origin.y < ptSeaHeight(origin.xz) && !waterInHull(origin) &&
                   (rtHit.seaBounds.z <= 0.0 || all(abs(origin.xz - rtHit.seaBounds.xy) < rtHit.seaBounds.zw));
    const bool within = inWater; // the eye is in the water
    float cone = wd.view.x;      // how fast the ray widens (radians)
    float travelled = 0.0;       // from the eye (m)
    int bounce = 0;
    // Water that the eye sees from the air: both what it mirrors and what lies in it are followed, one after the other.
    // Chance alone would hide the waves in noise.
    bool split = false;
    float3 deepOrigin = float3(0.0, 0.0, 0.0), deepDir = deepOrigin, deepThroughput = deepOrigin;
    float deepCone = 0.0, deepTravelled = 0.0;
    for (int part = 0; part < 2; ++part) {
    if (part == 1) {
        if (!split) break;
        origin = deepOrigin;
        dir = deepDir;
        throughput = deepThroughput;
        cone = deepCone;
        travelled = deepTravelled;
        inWater = true;
        brdfPdf = 0.0;
        bounce = 0;
    }
    // The water's surface is crossed besides the bounces: a pool's floor would be black with few of them.
    for (int step = 0; step <= bounces + 6 && bounce <= bounces; ++step) {
        // How far the water's surface is: from the air down to it, or from the water up.
        float way = 1e5;
        bool surface = false;
        [branch] if (sea) {
            if (inWater) {
                surface = dir.y > 1e-3;
                if (surface) {
                    way = max(ptSeaHeight(origin.xz) - origin.y, 0.0) / dir.y;
                    way = min(max(ptSeaHeight(origin.xz + dir.xz * min(way, 100.0)) - origin.y, 0.0) / dir.y, 1e4);
                }
            } else {
                surface = rtSeaMet(origin, dir, bounce == 0, way);
                [branch] if (looking && surface) way = ptFarWater(origin, dir, way, cone, p);
                surface = surface && !waterInHull(origin + dir * way);
                if (!surface) way = 1e5;
            }
        }
        RtHit hit = rtTraceClosest(origin, dir, inWater ? min(way, 1e4) : way,
                                         QUENCH_RT_MASK_VISIBLE | QUENCH_RT_MASK_SEE_THROUGH | QUENCH_RT_MASK_EMITTER,
                                         seed);
        // The prepass knows the first surface better than the rays: its textures at their full size, what the vertex
        // shader moved, and what no ray meets (InstanceDesc::rayTraced). `own`: 1 the surface the ray met, 2 another one
        // in front of it.
        int own = 0;
        bool opaqueBehind = false;
        float3 drawn = float3(0.0, 0.0, 0.0);
        [branch] if (looking) {
            const float z = rtDepth.Load(int3(p, 0));
            [branch] if (z > 0.0) {
                drawn = rtWorldAt(pixel, z);
                const float there = length(drawn - origin), slack = 0.02 + 0.006 * there;
                opaqueBehind = there <= way;
                if (hit.hit && abs(there - hit.t) < slack) {
                    const RayInstanceData d = rtInstances[hit.instance];
                    // A close pane is absent from the opaque prepass, even inside the tolerance.
                    own = d.coat.w > 0.5 || uint(d.geometry.w) == 2u ? 0 : 1;
                } else if (there < hit.t - slack && there < way) {
                    own = 2;
                    hit.t = there;
                }
            }
        }
#if defined(PT_LIVE)
        // The denoiser skips pixels at infinity. When a window opens onto the sky
        // use the nearest pane's depth even on paths that made it through the pane.
        if (looking && !surface && !opaqueBehind && hit.paneDistance > 0.0) {
            first.sky = false;
            first.position = origin + dir * hit.paneDistance;
            first.normal = -dir;
        }
#endif
        const bool met = hit.hit || own == 2;
        const float went = met ? hit.t : surface ? way : 1e4;
        [branch] if (inWater) {
            ptVeil(origin, dir, went, within, seed, throughput, radiance);
            if (!met && !surface) break; // the deep
        } else if (met || surface) {
            const float4 air = fogAt(origin + dir * went, origin);
            radiance += throughput * air.rgb * air.a;
            throughput *= 1.0 - air.a;
        }
        [branch] if (!met && surface) {
            const float3 P = origin + dir * way;
            travelled += way;
            const float width = cone * travelled;
            const float4 footprint = ptWaveSpread(dir, width);
            float4 spread = footprint;
#if defined(PT_LIVE)
            // Beyond the sampler's anisotropy the mip choice would blur *across* the view as
            // well. Preserve the resolved cross-wave detail that the live filter can track.
            if (looking && !inWater && rtHit.seaBounds.z <= 0.0) {
                // Let the temporal filter combine narrower samples along the view.
                // Keep the full footprint for the transition to the filtered mirror ray.
                const float along = length(spread.xy);
                const float samples = lerp(1.0, 0.5, smoothstep(0.35, 1.5, along));
                spread.xy *= min(1.0, kRtSeaAnisotropy * width * samples / max(along, 1e-6));
            }
#endif
            float3 mean;
            float rough;
            float2 imageSlope;
            float3 n = ptWaterNormal(P.xz, rtSeaDepth(P.xz), spread, inWater ? dir : -dir, seed, mean, rough, imageSlope);
#if defined(PT_LIVE)
            const bool primarySea = looking && !inWater && rtHit.seaBounds.z <= 0.0;
#endif
            const float3 V = -dir;
            if (looking) {
#if defined(PT_LIVE)
                first = ptWaterGuide(P, V, mean, rough, inWater);
                // One sample per frame cannot separate a random subpixel slope from a
                // moving reflection. Keep the resolved waves and ripples in the primary ray.
                // As the footprint grows along the surface, more of the slopes fall
                // inside one pixel. Restore their spread gradually in the distance.
                if (!inWater) n = normalize(lerp(mean, n, smoothstep(0.10, 0.40, length(spread.xy))));
#endif
                looking = false;
            }
            // The foam of a wake, and the bubbles under it, which send back light as milk does.
            const float3 near = rtSeaNear(P.xz, width);
            const float white = saturate(near.y + (1.0 - near.y) * near.z * (0.46 - 0.08 * near.z));
            [branch] if (!inWater && rtRandom(seed) < white) {
                const float3 albedo = 0.94 * rtHit.seaFoam.rgb;
                [branch] if (quenchFrame.sunDir.w > 0.0 && quenchFrame.sunDir.y > 0.0) {
                    const float3 from = P + float3(0.0, 0.03, 0.0);
                    radiance += throughput * albedo * quenchFrame.sunColor.rgb * quenchOvercastSun(P) *
                                rtVisibility(from, quenchFrame.sunDir.xyz, 1e4) *
                                (saturate(dot(mean, quenchFrame.sunDir.xyz)) / QUENCH_PI);
                }
                throughput *= albedo;
                dir = rtCosineDirection(mean, float2(rtRandom(seed), rtRandom(seed)));
                dir.y = max(dir.y, 0.01);
                origin = P + float3(0.0, 0.01, 0.0);
                brdfPdf = max(dir.y, 0.0) / QUENCH_PI;
                cone = max(cone, 0.35);
                ++bounce;
                continue;
            }
            // The normal on the side the light comes from.
            const float side = inWater ? -1.0 : 1.0;
            n *= side;
            mean *= side;
            // Level water far away is seen at less than 0.02. Turned up too it would mirror one height all along.
            const float least = clamp(abs(V.y), 1e-3, 0.02);
            if (dot(n, V) < least) n = normalize(n + V * (least - dot(n, V)));
            const float cosine = saturate(dot(n, V)), eta = inWater ? kPtWaterIndex : 1.0 / kPtWaterIndex;
            float bent;
            const float F = ptWaterFresnel(cosine, eta, bent);
            // The sun's glitter: the mirrored paths find no disc in the sky.
            [branch] if (!inWater && quenchFrame.sunDir.w > 0.0 && quenchFrame.sunDir.y > 0.0) {
                const float3 L = quenchFrame.sunDir.xyz, H = normalize(L + V);
                const float NdotL = saturate(dot(mean, L)), NdotV = clamp(dot(mean, V), 0.04, 1.0);
                const float glint = ggxSpec(saturate(dot(mean, H)), NdotV, NdotL, sqrt(sqrt(rough + 0.0008))) * NdotL;
                [branch] if (glint > 1e-5) {
                    float unused;
                    radiance += throughput * quenchFrame.sunColor.rgb * quenchOvercastSun(P) *
                                (glint * ptWaterFresnel(saturate(dot(V, H)), eta, unused)) *
                                rtVisibility(P + float3(0.0, 0.03, 0.0), L, 1e4);
                }
            }
            const float3 through = eta * dir + (eta * cosine - bent) * n;
            const bool both = !split && bounce == 0 && !inWater;
            [branch] if (both) {
                split = true;
                deepOrigin = P;
                deepDir = normalize(float3(through.x, min(through.y, -0.005), through.z));
                deepThroughput = throughput * (1.0 - F);
                deepCone = cone + sqrt(0.5 * rough);
                deepTravelled = travelled;
                throughput *= F;
            }
            if (both || rtRandom(seed) < F) {
                float3 mirror = n;
#if defined(PT_LIVE)
                // At a grazing angle a pixel can cover metres of waves. As in the open-sea pass, steer the
                // reflected image with the longer waves. Narrow only the unresolved spread of that image.
                // Keep the full slope for Fresnel, refraction, sun glitter and the reference mean.
                if (primarySea) {
                    const float filtered = smoothstep(0.10, 0.65, length(footprint.xy)) *
                                           (1.0 - smoothstep(0.12, 0.40, V.y));
                    const float3 broad = normalize(float3(-imageSlope.x, 1.0, -imageSlope.y));
                    // An unresolved slope wider than the angle to the horizon loses a low
                    // shore in a single sample. Limit its angular width smoothly at grazing
                    // incidence. The mean keeps the full distribution as a reference.
                    const float sigma = kWaterImageSpread * sqrt(rough);
                    const float horizon = max(0.20 * V.y, 0.002);
                    const float narrow = horizon * rsqrt(horizon * horizon + sigma * sigma);
                    const float3 wave = lerp(broad, mean, 0.40) +
                                        (n - mean) * (kWaterImageSpread * 0.707107 * narrow);
                    mirror = normalize(lerp(n, wave, filtered));
                    first.roughness *= lerp(1.0, sqrt(narrow), filtered);
                    const float facing = dot(mirror, V);
                    if (facing < least) mirror = normalize(mirror + V * (least - facing));
                }
#endif
                dir = reflect(dir, mirror);
                // What would go down meets the next wave, which sends it up.
                dir.y = side * max(abs(dir.y), 0.0005);
            } else {
                dir = through;
                dir.y = -side * max(-side * dir.y, 0.005);
                inWater = !inWater;
            }
            dir = normalize(dir);
            origin = P;
            brdfPdf = 0.0; // the lamps' shapes are met as the camera meets them
            cone += sqrt(0.5 * rough);
            continue;
        }
        travelled += hit.t;
        if (!met) {
            const float3 sky = quenchCloudySky(dir);
            radiance += throughput * (bounce == 0 ? quenchVisibleSky(sky, dir) : sky);
            break;
        }
        float leafSun = 1.0, leafSky = 1.0;
        RtSurface s;
        if (own == 2) {
            s.position = drawn;
            s.face = float3(0.0, 0.0, 0.0);
            s.back = false;
            s.opacity = 1.0;
            s.emissive = float3(0.0, 0.0, 0.0);
            s.anisotropy = 0.0;
            s.anisotropyDirection = float3(1.0, 0.0, 0.0);
            s.coat = float3(0.0, 0.0, 0.0);
            s.through = float3(0.0, 0.0, 0.0);
            s.light = 0;
        } else {
            s = rtSurfaceAt(hit, origin, dir);
        }
        [branch] if (own > 0 && s.light == 0) {
            const float4 g = rtGbuffer.Load(int3(p, 0));
            const float4 a = firstAlbedoTex.Load(int3(p, 0));
            // Slot 4 is free of probes in both path modes. This layer has already passed
            // the opaque depth test. Water and panes in front must not acquire its marks.
            [branch] if (rtHit.path.w > 0.5) mark = ptMarks.Load(int3(p, 0));
            const bool leaf = g.w > 1.5;
            s.normal = normalize(g.xyz);
            s.albedo = a.rgb;
            // A cutout can have its own crown visibility even when rays see no individual leaves.
            const bool shadedLeaf = g.w > 3.5;
            if (shadedLeaf) {
                leafSun = a.a;
                leafSky = saturate(length(g.xyz) - 1.0);
            }
            s.metallic = shadedLeaf ? 0.0 : a.a;
            // Under a clear layer the prepass has the layer's roughness.
            if (own == 2 || s.coat.x <= 0.05) s.roughness = ptRoughness(g.w);
            if (own == 2 && leaf) s.through = 0.35 * a.rgb;
            if (dot(s.normal, dir) > -1e-3) s.normal = normalize(s.normal - dir * (dot(s.normal, dir) + 2e-2));
        }
#if defined(PT_LIVE)
        // A nearby reflection carries the colour of the surface it met. Once a lobe
        // covers a broad patch, a single hit cannot stand for its whole footprint.
        if (split && part == 0 && bounce == 0 && s.opacity >= 1.0) {
            const float radius = hit.t * first.roughness * first.roughness;
            const float resolved = 1.0 - smoothstep(0.1, 0.8, radius);
            first.specular *= lerp(float3(1, 1, 1), saturate(s.albedo), resolved * 0.65);
        }
#endif
        if (looking) {
#if defined(PT_LIVE)
            // Stochastic transmission changes which side of a window a path reaches.
            // Keep the denoiser guides on the surface behind the glass in both cases.
            // A pane against the sky already has its guide from the camera ray.
            const bool pane = own == 0 && uint(rtInstances[hit.instance].geometry.w) == 2u;
            [branch] if (pane && surface && !opaqueBehind) {
                const float3 at = origin + dir * way;
                float3 mean;
                float rough;
                float2 unusedSlope;
                uint waveSeed = seed;
                ptWaterNormal(at.xz, rtSeaDepth(at.xz), ptWaveSpread(dir, cone * way),
                              inWater ? dir : -dir, waveSeed, mean, rough, unusedSlope);
                first = ptWaterGuide(at, -dir, mean, rough, inWater);
            } else if (!pane || opaqueBehind) {
                float3 base = s.albedo;
                float metal = s.metallic;
                first.position = own > 0 ? drawn : s.position;
                first.sky = false;
                first.normal = s.normal;
                first.roughness = s.coat.x > 0.05 ? s.coat.y : s.roughness;
                if (pane) {
                    const float4 g = rtGbuffer.Load(int3(p, 0));
                    const float4 a = firstAlbedoTex.Load(int3(p, 0));
                    first.position = drawn;
                    first.normal = normalize(g.xyz);
                    first.roughness = ptRoughness(g.w);
                    base = a.rgb;
                    metal = g.w > 3.5 ? 0.0 : a.a;
                }
                first.diffuse = base * (1.0 - metal);
                first.specular = envBRDFApprox(lerp((float3)(0.04), base, metal), first.roughness,
                                               saturate(-dot(first.normal, dir)));
            }
#endif
            seen = s.emissive;
            looking = false;
        }
        // The shape of an area light: its radiance as the camera sees it, or weighted against the light's sampling
        // (and with its range window, as its light) after a bounce. Shapes reflect nothing.
        if (s.light > 0) {
            if (s.back) break;
            if (bounce == 0 || brdfPdf <= 0.0) {
                radiance += throughput * s.emissive;
                break;
            }
            for (int k = 0; k < lights; ++k) {
                const LocalLight light = rtLights.lights[k];
                if (int(light.shape.w) != s.light) continue;
                const float cosLight = max(dot(s.normal, -dir), 1e-4);
                const float lightPdf = hit.t * hit.t / (cosLight * rtAreaOf(light)) / float(lights);
                radiance += throughput * s.emissive * quenchAreaWindow(light, origin) *
                            ptPowerHeuristic(brdfPdf, lightPdf);
                break;
            }
            break;
        }
        radiance += throughput * s.emissive;
        if (bounce == bounces) break;
        const float3 V = -dir;
        const float3 N = s.normal;
        // Keep the origin close to fine fittings even with a long lens. Offset along
        // the geometric normal so that a normal map cannot move the ray through the face.
        const float3 face = own == 2 ? N : (dot(s.face, dir) > 0.0 ? -s.face : s.face);
        const float bias = rtSurfaceBias(s.position, min(hit.t, max(quenchViewDepth(s.position), 0.0)));
        const float3 P = s.position + face * bias;
        const float NdotV = max(dot(N, V), 1e-4);
        // The clear layer over the surface: it mirrors by its own Fresnel reflectance, and what it lets through meets the
        // surface under it. One of the two is followed; lamps with a shape are met by the mirrored path alone.
        const float coated = s.coat.x * (s.coat.z + (1.0 - s.coat.z) * pow(1.0 - saturate(NdotV), 5.0));
        const float glaze = coated > 0.0 ? clamp(coated, 0.1, 0.9) : 0.0;
        float3 above = throughput;
        throughput *= 1.0 - coated;
        const float3 F0 = lerp(((float3)(0.04 * (1.0 - s.coat.x))), s.albedo, s.metallic);
        const float3 Fv = fresnelSchlick(F0, NdotV);
        const float specular = clamp(lerp(luminance(Fv), 1.0, s.metallic), 0.05, 0.95);
        // A thin surface: the light that comes through it, by its share of what leaves the surface.
        const float passing = luminance(s.through) / max(luminance(s.through) + luminance(s.albedo), 1e-6);
        const float3 far = s.position - face * bias;

        [branch] if (inWater && quenchFrame.sunDir.w > 0.0) {
            float3 L;
            const float3 sunLight = ptSunUnderWater(P, L);
            if (dot(N, L) > 0.0) {
                radiance += throughput * rtDirectLight(s, V, L, sunLight);
                radiance += above * ptCoatLight(s, V, L, sunLight);
            }
        }
        // The sun: a random point of its disc.
        if (!inWater && quenchFrame.sunDir.w > 0.0) {
            const float3 sun = quenchFrame.sunDir.xyz;
            const float3 T = rtPerpendicular(sun);
            const float3 B = cross(sun, T);
            const float r = sqrt(rtRandom(seed)) * sqrt(max(1.0 - sunCos * sunCos, 0.0)) / max(sunCos, 1e-3);
            const float a = 6.2831853 * rtRandom(seed);
            const float3 L = normalize(sun + (T * cos(a) + B * sin(a)) * r);
            if (dot(N, L) > 0.0) {
                const float3 sunLight = quenchFrame.sunColor.rgb * quenchOvercastSun() * leafSun;
                const float3 arrives = sunLight * rtVisibility(P, L, 1e4);
                radiance += throughput * rtDirectLight(s, V, L, arrives);
                radiance += above * ptCoatLight(s, V, L, arrives);
            } else if (passing > 0.0) {
                const float3 sunLight = quenchFrame.sunColor.rgb * quenchOvercastSun() * leafSun;
                radiance += throughput * s.through * sunLight * rtVisibility(far, L, 1e4) * (-dot(N, L) / QUENCH_PI);
            }
        }
        // One local light, chosen uniformly (its contribution times the count).
        if (lights > 0) {
            const int k = min(int(rtRandom(seed) * float(lights)), lights - 1);
            const LocalLight light = rtLights.lights[k];
            if (int(light.color.w) >= QUENCH_LIGHT_RECT) {
                float3 normal;
                const float3 target = rtAreaPoint(light, P, seed, normal);
                const float3 d = target - P;
                const float d2 = max(dot(d, d), 1e-8);
                const float distance = sqrt(d2);
                const float3 L = d / distance;
                const float cosLight = dot(normal, -L);
                const float window = quenchAreaWindow(light, P);
                if (cosLight > 0.0 && dot(N, L) > 0.0 && window > 0.0) {
                    const float lightPdf = d2 / (cosLight * rtAreaOf(light)) / float(lights);
                    const float weight = ptPowerHeuristic(lightPdf, ptBrdfPdf(s, V, L, specular, passing)) / lightPdf;
                    const float3 visible = rtVisibility(P, L, distance * 0.999);
                    radiance += throughput * rtDirectLight(s, V, L, light.color.rgb * window * visible) * weight;
                }
            } else {
                float3 L;
                float distance;
                const float3 E = ptLocalLight(light, P, L, distance);
                if (dot(N, L) > 0.0 && max(max(E.r, E.g), E.b) > 0.0) {
                    float3 toward = L;
                    float reach = distance;
                    if (int(light.color.w) != 0 && light.cone.z > 0.0) {
                        const float z = rtRandom(seed) * 2.0 - 1.0;
                        const float b = 6.2831853 * rtRandom(seed);
                        const float rr = sqrt(max(1.0 - z * z, 0.0));
                        const float3 target =
                            light.positionRange.xyz + float3(rr * cos(b), z, rr * sin(b)) * light.cone.z;
                        reach = length(target - P);
                        toward = (target - P) / max(reach, 1e-4);
                    }
                    const float3 visible = rtVisibility(P, toward, max(reach - light.cone.z, 0.0));
                    radiance += throughput * float(lights) * rtDirectLight(s, V, L, E * visible);
                    radiance += above * float(lights) * ptCoatLight(s, V, L, E * visible);
                }
            }
        }

        // Only indirect light loses the part of the hemisphere hidden inside the crown.
        throughput *= leafSky;
        above *= leafSky;
        // The next direction: GGX visible normals or the cosine lobe, for a thin surface also over its other side.
        float3 next;
        origin = P;
        [branch] if (glaze > 0.0) {
            if (rtRandom(seed) < glaze) {
                const float alpha = max(s.coat.y * s.coat.y, 1e-3);
                const float3 H = rtGgxVisibleNormal(N, V, alpha, float2(rtRandom(seed), rtRandom(seed)));
                next = reflect(-V, H);
                const float NdotL = dot(N, next);
                if (NdotL <= 0.0) break;
                const float F = s.coat.z + (1.0 - s.coat.z) * pow(1.0 - saturate(dot(V, H)), 5.0);
                throughput = above * (s.coat.x * F * ptSmithG1(NdotL, alpha) / glaze);
                cone = max(cone, alpha);
                brdfPdf = 0.0;
                dir = next;
                ++bounce;
                continue;
            }
            throughput /= 1.0 - glaze;
        }
        const bool mirrored = rtRandom(seed) < specular;
        if (mirrored) {
            const float2 u = float2(rtRandom(seed), rtRandom(seed));
            if (s.anisotropy > 0.0) {
                float3 T, B;
                ggxAnisotropicFrame(N, s.anisotropyDirection, T, B);
                const float2 a = ggxAnisotropicAlpha(s.roughness, s.anisotropy);
                const float3 H = rtGgxVisibleNormalAnisotropic(N, T, B, V, a, u);
                next = reflect(-V, H);
                if (dot(N, next) <= 0.0) break;
                throughput *= fresnelSchlick(F0, saturate(dot(V, H))) * ptSmithG1Anisotropic(N, T, B, next, a) /
                              specular;
            } else {
                const float alpha = max(s.roughness * s.roughness, 1e-3);
                const float3 H = rtGgxVisibleNormal(N, V, alpha, u);
                next = reflect(-V, H);
                const float NdotL = dot(N, next);
                if (NdotL <= 0.0) break;
                throughput *= fresnelSchlick(F0, saturate(dot(V, H))) * ptSmithG1(NdotL, alpha) / specular;
            }
        } else {
            next = rtCosineDirection(N, float2(rtRandom(seed), rtRandom(seed)));
            if (passing > 0.0 && rtRandom(seed) < passing) {
                next = -next;
                origin = far;
                throughput *= s.through / (passing * (1.0 - specular));
            } else {
                throughput *= (1.0 - Fv) * (1.0 - s.metallic) * s.albedo / ((1.0 - passing) * (1.0 - specular));
            }
        }
        brdfPdf = ptBrdfPdf(s, V, next, specular, passing);
        if (bounce >= 2) {
            const float survive = clamp(max(max(throughput.r, throughput.g), throughput.b), 0.05, 0.95);
            if (rtRandom(seed) > survive) break;
            throughput /= survive;
        }
        cone = max(cone, mirrored ? s.roughness * s.roughness : 0.35);
        dir = next;
        ++bounce;
    }
    }
    // A rare, very bright path would stay in the picture as a spark: in the denoiser's, for which a frame is one path, and
    // in a mean of some hundred. The bound rises with the samples, so the mean still goes where it should.
    const float3 rest = max(radiance - seen, 0.0);
    const float most = 12.0 * luminance(quenchFrame.sunColor.rgb * quenchFrame.sunDir.w / QUENCH_PI +
                                        quenchFrame.skyAmbient.rgb) + 0.5;
#if defined(PT_LIVE)
    const float bound = most;
#else
    const float bound = most * sqrt(rtHit.path.y + 1.0);
#endif
    radiance = radiance - rest + rest * min(1.0, bound / max(luminance(rest), 1e-6));
    // The projected layer is premultiplied and already has the fog up to the receiver.
    return min(mark.rgb + (1.0 - mark.a) * radiance, (float3)1e4);
}

#if !defined(PT_LIVE)
float4 pt_fs(FullscreenOut vin) : SV_Target0 {
    const int2 p = int2(vin.position.xy);
    uint seed = rtSeed(uint2(p), uint(rtHit.path.y), 0x7f4au);
    PtFirst first;
    const float3 radiance =
        ptPath(vin.position.xy, p, seed, first);
    const float n = rtHit.path.y;
    if (rtHit.path.z > 0.5) return float4(radiance, 1.0);
    const float3 previous = accumulationTex.Load(int3(p, 0)).rgb;
    return float4(lerp(previous, radiance, 1.0 / (n + 1.0)), 1.0);
}
#else
// One path of a frame that a denoiser finishes (Upscaling::TemporalDenoised), through the frame's jittered pixel, with
// what it needs to know of the first surface. The depth goes to the frame's own.
struct PtLive {
    float4 color : SV_Target0;
    float4 diffuse : SV_Target1;
    float4 specular : SV_Target2;
    float4 roughness : SV_Target3;
    float4 normal : SV_Target4;
    float depth : SV_Depth;
};
PtLive pt_live_fs(FullscreenOut vin) {
    const int2 p = int2(vin.position.xy);
    uint seed = rtSeed(uint2(p), uint(rtHit.path.y), 0x7f4au);
    PtFirst first;
    const float3 radiance = ptPath(vin.position.xy, p, seed, first);
    const float4 clip = mul(quenchFrame.viewProj, float4(first.position, 1.0));
    PtLive o;
    o.color = float4(radiance, 1.0);
    o.diffuse = float4(first.diffuse, 1.0);
    o.specular = float4(first.specular, 1.0);
    o.roughness = float4(first.roughness, 0.0, 0.0, 0.0);
    o.normal = float4(first.normal, 1.0);
    o.depth = first.sky ? 0.0 : saturate(clip.z / max(clip.w, 1e-6));
    return o;
}
#endif
#endif
