// The reference path tracer of quench::render::Renderer (RenderSettings::pathTracer; docs/render.md, "Path tracer"):
// one path per pixel and frame through a random point of the pixel, accumulated into a running mean until the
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
// goes on as the mirrored or the bent ray, chosen by the Fresnel reflectance, about the slope of its waves with the
// spread of those narrower than the ray. In the water the light falls off with the way, what the water scatters toward
// the eye is added from the formula of water.hlsl (no scattered paths: its colour is that of the real-time frame), and
// what lies there gets the sun bent at the surface and gathered by the waves (caustics). A wake's foam is a white,
// diffuse surface. Between two places over the water lies the frame's fog and haze.
//
// Bindings: those of RayHit.hlsli with QUENCH_RT_SAMPLERS 12 (raylight.hlsl includes it so for pt_fs); samplers 7 to 9
// those of RaySea.hlsli, 10 the accumulation so far, 11 the star catalogue; uniform 3 PathWaterUniforms.

#ifndef QUENCH_PATH_TRACE_HLSLI
#define QUENCH_PATH_TRACE_HLSLI

#include "quench/Fullscreen.hlsli"

#include "RayHit.hlsli"
#include "NightSky.hlsli"

Texture2D<float4> accumulationTex : QUENCH_TEXTURE(10);
SamplerState accumulationSampler : QUENCH_SAMPLER(10);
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

// The surface's normal at a place (up) for a ray that covers `spread` of it: the slope of the waves it resolves, and a
// random one of those it does not. `mean`: without that random part, `rough`: its mean square slope.
float3 ptWaterNormal(float2 xz, float depth, float4 spread, inout uint seed, out float3 mean, out float rough) {
    const float2 slope = rtSeaSlope(xz, depth, spread, rough);
    mean = normalize(float3(-slope.x, 1.0, -slope.y));
    const float r = sqrt(-rough * log(max(1.0 - rtRandom(seed), 1e-6)));
    const float a = 6.2831853 * rtRandom(seed);
    const float2 s = slope + r * float2(cos(a), sin(a));
    return normalize(float3(-s.x, 1.0, -s.y));
}

// What the water between two places leaves of the light, and what it scatters toward `origin` on the way (waterVeil()
// of water.hlsl, which has the derivation).
void ptVeil(float3 origin, float3 ray, float distance, bool within, inout float3 throughput, inout float3 radiance) {
    const float2 mid = origin.xz + ray.xz * min(0.5 * distance, 10.0);
    const QuenchWaterOptics medium = quenchWaterAt(rtHit.seaOptics, mid.x, mid.y);
    const float3 extinction = medium.absorption.rgb + medium.scattering.rgb;
    const float3 deep = 0.33 * medium.scattering.rgb / max(extinction, 1e-6);
    const float3 L = quenchFrame.sunDir.xyz;
    const float slant = ptSunSlant();
    const float depth = max(rtHit.sea.x - origin.y, 0.0);
    const float sunRate = max(1.0 - slant * ray.y, 0.08), skyRate = max(1.0 - ray.y, 0.08);
    float3 sun = float3(0.0, 0.0, 0.0);
    [branch] if (quenchFrame.sunDir.w > 0.0 && L.y > 0.0) {
        const float3 bent = normalize(float3(L.x / kPtWaterIndex, 1.0 / slant, L.z / kPtWaterIndex));
        // The shadow of what stands over the water: where the ray's light comes from, not far under the surface.
        const float3 from = float3(mid.x, rtHit.sea.x + 0.03, mid.y);
        sun = quenchFrame.sunColor.rgb * quenchOvercastSun(from) * rtVisibility(from, L, 1e4) * (L.y / QUENCH_PI) *
              (within ? 1.0 + 2.5 * pow(saturate(dot(ray, bent)), 6.0) : 1.0);
    }
    float3 added = deep * (sun * exp(-extinction * (slant * depth)) * (1.0 - exp(-extinction * (sunRate * distance))) /
                               sunRate +
                           quenchFrame.skyAmbient.rgb * exp(-extinction * depth) *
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
            const float share = rtHit.seaGrid.y > 0.5 ? quenchWaterShoal(depth, rtHit.seaShoal[c]) : 1.0;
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
    const QuenchWaterOptics medium = quenchWaterAt(rtHit.seaOptics, P.x, P.z);
    const float3 kept = exp(-(medium.absorption.rgb + medium.scattering.rgb) * way);
    float3 light = quenchFrame.sunColor.rgb * quenchOvercastSun(surface) * kept *
                   (enters * sun.y / L.y * ptCaustics(P, below, slant));
    light *= rtVisibility(P, L, way);
    return light * rtVisibility(surface + float3(0.0, 0.01, 0.0), sun, 1e4);
}

float4 pt_fs(FullscreenOut vin) : SV_Target0 {
    const int2 p = int2(vin.position.xy);
    uint seed = rtSeed(uint2(p), uint(rtHit.path.y), 0x7f4au);
    const float2 pixel = vin.position.xy - 0.5 + float2(rtRandom(seed), rtRandom(seed));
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
                surface = rtSeaMet(origin, dir, bounce == 0, way) && !waterInHull(origin + dir * way);
                if (!surface) way = 1e5;
            }
        }
        const RtHit hit = rtTraceClosest(origin, dir, inWater ? min(way, 1e4) : way,
                                         QUENCH_RT_MASK_VISIBLE | QUENCH_RT_MASK_SEE_THROUGH | QUENCH_RT_MASK_EMITTER,
                                         seed);
        const float went = hit.hit ? hit.t : surface ? way : 1e4;
        [branch] if (inWater) {
            ptVeil(origin, dir, went, within, throughput, radiance);
            if (!hit.hit && !surface) break; // the deep
        } else if (hit.hit || surface) {
            const float4 air = fogAt(origin + dir * went, origin);
            radiance += throughput * air.rgb * air.a;
            throughput *= 1.0 - air.a;
        }
        [branch] if (!hit.hit && surface) {
            const float3 P = origin + dir * way;
            travelled += way;
            const float width = cone * travelled;
            // The piece of the water that the ray covers: longer along it.
            const float2 along = dir.xz / max(length(dir.xz), 1e-4);
            const float4 spread = float4(along * (width / max(abs(dir.y), 0.03)), float2(-along.y, along.x) * width);
            float3 mean;
            float rough;
            float3 n = ptWaterNormal(P.xz, rtSeaDepth(P.xz), spread, seed, mean, rough);
            const float3 V = -dir;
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
            if (dot(n, V) < 0.02) n = normalize(n + V * (0.02 - dot(n, V)));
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
            if (rtRandom(seed) < F) {
                dir = reflect(dir, n);
                dir.y = side * max(side * dir.y, 0.005);
            } else {
                dir = eta * dir + (eta * cosine - bent) * n;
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
        if (!hit.hit) {
            const float3 sky = quenchCloudySky(dir);
            radiance += throughput * (bounce == 0 ? quenchVisibleSky(sky, dir) : sky);
            break;
        }
        const RtSurface s = rtSurfaceAt(hit, origin, dir);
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
        const float3 P = s.position + N * (0.0005 * max(hit.t, 1.0));
        const float NdotV = max(dot(N, V), 1e-4);
        const float3 F0 = lerp(((float3)(0.04)), s.albedo, s.metallic);
        const float3 Fv = fresnelSchlick(F0, NdotV);
        const float specular = clamp(lerp(luminance(Fv), 1.0, s.metallic), 0.05, 0.95);
        // A thin surface: the light that comes through it, by its share of what leaves the surface.
        const float passing = luminance(s.through) / max(luminance(s.through) + luminance(s.albedo), 1e-6);
        const float3 far = s.position - N * (0.0005 * max(hit.t, 1.0));

        [branch] if (inWater && quenchFrame.sunDir.w > 0.0) {
            float3 L;
            const float3 sunLight = ptSunUnderWater(P, L);
            if (dot(N, L) > 0.0) radiance += throughput * rtDirectLight(s, V, L, sunLight);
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
                const float3 sunLight = quenchFrame.sunColor.rgb * quenchOvercastSun();
                radiance += throughput * rtDirectLight(s, V, L, sunLight * rtVisibility(P, L, 1e4));
            } else if (passing > 0.0) {
                const float3 sunLight = quenchFrame.sunColor.rgb * quenchOvercastSun();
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
                }
            }
        }

        // The next direction: GGX visible normals or the cosine lobe, for a thin surface also over its other side.
        float3 next;
        origin = P;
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
    radiance = min(radiance, (float3)1e4);
    const float n = rtHit.path.y;
    if (rtHit.path.z > 0.5) return float4(radiance, 1.0);
    const float3 previous = accumulationTex.Load(int3(p, 0)).rgb;
    return float4(lerp(previous, radiance, 1.0 / (n + 1.0)), 1.0);
}
#endif
