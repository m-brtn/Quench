// The scene's clouds (src/render/Clouds.cpp, docs/weather.md): the weather map, the clouds' shadow on the ground, the
// raymarched clouds and their temporal accumulation, the sky with the clouds in the HDR pass, the clouds over the
// scene's surfaces after it, the 2D cloud layer (the fallback) and the faces of the sky cube for reflections.
//
// Decks start from Schneider's cloudscapes for Horizon Zero Dawn ("The real-time volumetric cloudscapes of Horizon Zero
// Dawn", SIGGRAPH 2015; "Nubis: authoring real-time volumetric cloudscapes with the Decima engine", 2017): coverage and
// type from a weather map, a height profile per type, a Perlin-Worley shape that finer noise eats into, octaves of
// multiple scattering (Wrenninge, "Oz: the great and volumetric", 2013) and two Henyey-Greenstein lobes; the scattering
// is integrated per step as in Hillaire's "Physically based sky, atmosphere and cloud rendering in Frostbite" (2016).
// Heaps are placed one by one, each with its life, and built of balls on balls (after Bouthors and Neyret, "Modeling
// clouds shape", 2004). How far a place lies inside their surface is kept in two volumes around the camera (as in
// Schneider's "Nubis Cubed", 2023), and farther out in a map of them from above. Noise adds the billows and the torn
// vapour at the surface. The layer sits on a sphere of the planet's radius, so the clouds meet the horizon. The sun's
// light and the sky's come from the scene's sky (FrameUniforms), so sunsets tint the clouds.
//
// Bindings: fragment uniform slot 0 FrameUniforms (quench/Frame.hlsli), slot 1 CloudUniforms (CloudUniforms.h), slot
// 2 WeatherUniforms (weather_map_fs and the maps of the heaps); textures per entry below.

#include "quench/Bindings.hlsli"
#include "quench/Brdf.hlsli"
#include "quench/Clouds.hlsli"
#include "quench/Common.hlsli"
#include "quench/Cube.hlsli"
#include "quench/Fog.hlsli"
#include "quench/Frame.hlsli"
#include "quench/Fullscreen.hlsli"
#include "quench/SceneUniforms.h"
#include "NightSky.hlsli"
#include "quench/WeatherField.h"

#include "CloudUniforms.h"

cbuffer CloudBlock : QUENCH_UNIFORM(1) {
    CloudUniforms cloud;
};

// ---------------------------------------------------------------- the weather map

#if defined(QUENCH_ENTRY_weather_map_fs) || defined(QUENCH_ENTRY_cloud_heaps_fs) || \
    defined(QUENCH_ENTRY_cloud_heap_solid_fs)
cbuffer WeatherBlock : QUENCH_UNIFORM(2) {
    WeatherUniforms weather;
};
#endif

#if defined(QUENCH_ENTRY_weather_map_fs)
// One texel of the weather map: the field of quench_weather at its world position (row 0 at the map's smallest z).
float4 weather_map_fs(FullscreenOut vin) : SV_Target0 {
    return quenchWeatherSample(weather, cloud.weatherMap.xy + vin.uv * cloud.weatherMap.w);
}
#endif

// ---------------------------------------------------------------- the planet's curve

// Distances (near, far) along d to the sphere at height h above the planet from a point at height y on the vertical
// of the planet's centre (the camera: x = z = 0 in its own frame); (-1, -1) without a hit. Written without the
// cancellation of |o|^2 - r^2 at a planet's radius.
float2 cloudSphere(float y, float3 d, float h) {
    const float R = cloud.layer.w;
    const float b = (y + R) * d.y;
    const float c = (y - h) * (y + 2.0 * R + h);
    const float disc = b * b - c;
    if (disc < 0.0) return float2(-1.0, -1.0);
    const float s = sqrt(disc);
    const float q = -b - (b >= 0.0 ? s : -s);
    const float t0 = q;
    const float t1 = abs(q) > 1e-6 ? c / q : 0.0;
    return float2(min(t0, t1), max(t0, t1));
}

// Height above the planet of a point at horizontal distance sqrt(r2) from the camera's vertical and height y.
float cloudAltitude(float r2, float y) {
    const float R = cloud.layer.w;
    return (r2 + y * (y + 2.0 * R)) / (sqrt(r2 + (y + R) * (y + R)) + R);
}

// ---------------------------------------------------------------- resources of the cloud entries

#if defined(QUENCH_ENTRY_cloud_march_fs) || defined(QUENCH_ENTRY_sky_cube_fs) || defined(QUENCH_ENTRY_cloud_shadow_fs)
#define QUENCH_CLOUD_VOLUME 1
#endif
// The heaps from above and in three dimensions.
#if defined(QUENCH_ENTRY_cloud_heaps_fs) || defined(QUENCH_ENTRY_cloud_heap_solid_fs)
#define QUENCH_CLOUD_HEAPS 1
#endif
#if defined(QUENCH_ENTRY_cloud_heap_solid_fs)
#define QUENCH_CLOUD_SOLID 1
#endif
// The 2D layer.
#if defined(QUENCH_ENTRY_sky_layer_fs) || defined(QUENCH_ENTRY_sky_cube_layer_fs) || \
    defined(QUENCH_ENTRY_cloud_shadow_layer_fs) || defined(QUENCH_ENTRY_clouds_over_layer_fs) ||                       \
    defined(QUENCH_ENTRY_cloud_layer_where_fs)
#define QUENCH_CLOUD_LAYER 1
#endif
// The clouds of the upper air, behind all others.
#if defined(QUENCH_ENTRY_sky_layer_fs) || defined(QUENCH_ENTRY_sky_cube_layer_fs) || \
    defined(QUENCH_ENTRY_cloud_march_fs) || defined(QUENCH_ENTRY_sky_cube_fs)
#define QUENCH_CLOUD_HIGH 1
#endif

#if defined(QUENCH_CLOUD_VOLUME) || defined(QUENCH_CLOUD_LAYER) || defined(QUENCH_CLOUD_HIGH) || \
    defined(QUENCH_CLOUD_HEAPS)
Texture2D<float4> weatherTex : QUENCH_TEXTURE(0);
SamplerState weatherSampler : QUENCH_SAMPLER(0);
#endif
#if defined(QUENCH_CLOUD_VOLUME) || defined(QUENCH_CLOUD_HEAPS)
Texture3D<float4> shapeTex : QUENCH_TEXTURE(1);
SamplerState shapeSampler : QUENCH_SAMPLER(1);
#endif
#if defined(QUENCH_CLOUD_VOLUME)
Texture3D<float4> detailTex : QUENCH_TEXTURE(2);
SamplerState detailSampler : QUENCH_SAMPLER(2);
Texture2D<float4> heapTex : QUENCH_TEXTURE(3);
SamplerState heapSampler : QUENCH_SAMPLER(3);
Texture3D<float> heapSolidTex : QUENCH_TEXTURE(4);
SamplerState heapSolidSampler : QUENCH_SAMPLER(4);
Texture3D<float> heapSolidWideTex : QUENCH_TEXTURE(5);
SamplerState heapSolidWideSampler : QUENCH_SAMPLER(5);
#elif defined(QUENCH_CLOUD_LAYER)
Texture2D<float4> layerTex : QUENCH_TEXTURE(1);
SamplerState layerSampler : QUENCH_SAMPLER(1);
#endif
#if defined(QUENCH_ENTRY_sky_cube_layer_fs)
Texture2D<float4> highTex : QUENCH_TEXTURE(2);
SamplerState highSampler : QUENCH_SAMPLER(2);
#elif defined(QUENCH_CLOUD_HIGH) && defined(QUENCH_CLOUD_VOLUME)
Texture2D<float4> highTex : QUENCH_TEXTURE(6);
SamplerState highSampler : QUENCH_SAMPLER(6);
#elif defined(QUENCH_CLOUD_HIGH)
Texture2D<float4> highTex : QUENCH_TEXTURE(3);
SamplerState highSampler : QUENCH_SAMPLER(3);
#endif

// The light of a flash in the storm's bank along a view ray. `seen`: the clouds there, premultiplied, a what they let
// through. The cloud around the stroke glows from within, its thin edges the most, and the folds of its shaded side
// show in that light. The gaps stay dark but for the high cloud beyond them (`veil`, 0..1; below 0: there is something
// of the scene behind them, and they are left out): clear air has nothing to light up. Only a stroke to the ground has
// a column of lit air under the cloud.
float3 stormFlash(float3 dir, float4 seen, float veil) {
    const float3 flash = quenchFrame.lightning.xyz;
    const float separation = max(0.0, 1.0 - dot(dir, flash));
    const float around = exp(-separation * 16.0);
    const float core = exp(-separation * 54.0);
    const float taken = 1.0 - seen.a;
    const float3 weigh = float3(0.2126, 0.7152, 0.0722);
    const float shade = dot(seen.rgb, weigh) / max(taken, 0.05);
    const float folds = 2.0 * shade / max(shade + dot(quenchFrame.overcast.rgb, weigh), 1e-6);
    const float lining = 4.0 * seen.a * taken;
    const float bank = taken * (0.032 + (0.75 * around + 3.0 * core) * lerp(0.15, 1.0, folds * folds * 0.5)) +
                       lining * (0.3 * around + 1.0 * core);
    const float gap = veil < 0.0 ? 0.0 : seen.a * (0.032 + (0.22 * around + 0.7 * core) * veil);
    float air = 0.0;
    [branch] if (quenchFrame.lightningColor.w > 0.0)
        air = exp(-length(dir.xz - flash.xz) * 9.0 - saturate(dir.y) * 3.0) * (0.12 + 0.88 * seen.a);
    return quenchFrame.lightningColor.rgb * (quenchFrame.lightning.w * (bank + gap + 1.6 * air));
}

// The fog in front of a cloud at `distance` (m) along a view ray, rgb its light, a the share of the cloud that it
// hides: as much as in front of a surface of the scene there (fogAt in quench/Fog.hlsli). With another haze than the
// land's a ridge stood out pale before the clouds behind it, and a cloud below the horizon drowned in the haze of a ray
// to infinity. The moist air is in cloudAerial, which the storm's bank does not go through.
float4 cloudFog(float3 dir, float distance) {
    const float3 eye = quenchFrame.cameraPos.xyz;
    [branch] if (cloud.ambientTop.w > 0.5) return fogAt(eye + dir * distance, eye);
    return quenchFogBefore(dir, distance);
}

// The thin cloud and the falling rain that fill the air between the towers of a storm, from just under its bases up to
// under its tops: rgb their light, a how much of the view they hide over a distance (m).
float4 stormMist(float3 dir, float distance) {
    const float eye = quenchFrame.cameraPos.y;
    // Under them, or a ray along the bases would meet the far ones without it, as dark dashes along the horizon.
    const float low = cloud.layer.x - 60.0;
    const float high = cloud.layer.y - 1500.0;
    float2 way = float2(0.0, distance);
    [branch] if (abs(dir.y) > 1e-3) {
        const float2 at = (float2(low, high) - eye) / dir.y;
        way = float2(max(min(at.x, at.y), 0.0), min(max(at.x, at.y), distance));
    } else if (eye < low || eye > high) {
        way.y = 0.0;
    }
    // Down among the towers little of the light is left: as much as there is in the air under them. Higher up the air
    // between them is clearer, and the sun is in it.
    const float up = (eye + dir.y * 0.5 * (way.x + way.y) - low) / max(high - low, 1.0);
    const float open = smoothstep(0.0, 0.42, up);
    float3 light = lerp(quenchSkyFog(dir).rgb,
                        cloud.ambientTop.rgb * float3(0.43, 0.46, 0.46) +
                            cloud.sun.rgb * (saturate(quenchFrame.sunDir.y) * 0.09 + 0.010),
                        open);
    float depth = max(way.y - way.x, 0.0) / 13000.0;
    // Once the camera is over the bank, what lies on it is a haze that thins upward, in the light of the sky behind it.
    [branch] if (cloud.noise.w < 1.0) {
        light = lerp(skyRadiance(normalize(float3(dir.x, max(dir.y, 0.03), dir.z))), light, cloud.noise.w);
        const float haze =
            fogLayer(1.0 / 50000.0, 1.0 / 900.0, float3(0.0, eye - cloud.layer.x - 1500.0, 0.0), dir, distance);
        depth = lerp(haze, depth, cloud.noise.w);
    }
    return float4(light, 1.0 - exp(-depth));
}

// In a shallow marine fog bank the sea can vanish well before the first
// cloud. Continue the same height integral into the sky and reflection cube.
float4 cloudHaze(float3 dir) {
    float4 haze = quenchSkyFog(dir);
    const float3 fog = quenchFrame.fogParams.xyz;
    // Reserve this integral for fog confined below the deck. Deep haze
    // already contributes all the way through the cloud march.
    const float shallow = smoothstep(3.0, 5.0, fog.y * (cloud.layer.x - fog.z));
    if (shallow > 0.0) {
        const float3 camera = float3(0, quenchFrame.cameraPos.y - fog.z, 0);
        const float depth = fogLayer(fog.x, fog.y, camera, float3(0, max(0.0, dir.y), 0), 5000.0);
        haze.a = max(haze.a, shallow * (1.0 - exp(-depth)));
    }
    return float4(haze.rgb, haze.a * quenchFrame.fogColor.w);
}

// What the camera would see along a ray without the clouds, as far as their thin edges need to know it: the sky
// (cloudySkyColor), or down below the sea from afar (rtSeaSeen in RaySea.hlsli without its single waves), each through
// all of the air. Where there is no sea the light that the ground sends up stands for it.
float3 cloudBehind(float3 dir) {
    [branch] if (dir.y >= 0.0) {
        const float far = quenchFrame.overcast.w * saturate(1.5 - dir.y * 10.0);
        const float3 sky = lerp(skyRadiance(dir), quenchFrame.overcast.rgb, far);
        [branch] if (quenchFrame.fogParams.x <= 0.0) return sky;
        const float4 haze = cloudHaze(dir);
        return lerp(sky, haze.rgb, haze.a);
    }
    float3 seen = cloud.ambientBottom.rgb;
    [branch] if (cloud.sea.w > 0.0) {
        const float3 V = -dir, L = quenchFrame.sunDir.xyz;
        const float NdotV = clamp(V.y, 0.04, 1.0);
        const float sigma = sqrt(0.5 * cloud.sea.w);
        // The mean reflectance of a rough water (Bruneton et al. 2010).
        const float fresnel =
            0.02 + 0.98 * pow(1.0 - NdotV, 5.0 * exp(-2.69 * sigma)) / (1.0 + 22.7 * pow(sigma, 1.5));
        const float3 up = normalize(float3(dir.x, V.y + 0.5 * sigma + 0.01, dir.z));
        const float3 mirrored = lerp(skyRadiance(up), quenchFrame.overcast.rgb, quenchFrame.overcast.w);
        float3 light = quenchFrame.skyAmbient.rgb;
        float3 shine = float3(0.0, 0.0, 0.0);
        [branch] if (quenchFrame.sunDir.w > 0.0 && L.y > 0.0) {
            const float3 E = quenchFrame.sunColor.rgb * quenchOvercastSun();
            const float3 H = normalize(L + V);
            light += E * (L.y / QUENCH_PI);
            shine = E * (ggxSpec(saturate(H.y), NdotV, L.y, sqrt(sqrt(cloud.sea.w))) * L.y *
                         fresnelSchlick(((float3)(0.02)), saturate(dot(V, H))).x);
        }
        seen = lerp(cloud.sea.rgb * light + shine, mirrored, fresnel);
    }
    const float3 eye = quenchFrame.cameraPos.xyz;
    const float4 air = fogAt(eye + dir * (max(eye.y, 1.0) / max(-dir.y, 0.005)), eye);
    return lerp(seen, air.rgb, air.a);
}

#if defined(QUENCH_CLOUD_VOLUME) || defined(QUENCH_CLOUD_LAYER) || defined(QUENCH_CLOUD_HIGH) || \
    defined(QUENCH_CLOUD_HEAPS)

static const float kInvFourPi = 0.0795775;
static const float kInvPi = 0.3183099;

// 1 inside the weather map, falling to 0 over the outer eighth of its half width: where the clouds drawn end.
float cloudEdgeFade(float2 xz) {
    const float2 e = abs((xz - cloud.weatherMap.xy) * cloud.weatherMap.z - 0.5);
    return saturate((0.5 - max(e.x, e.y)) * 16.0);
}

// The share of a closed cover that a ray meets past the weather map, where it comes to the clouds' base from above. The
// scene's sea is flat out to the horizon, while the clouds follow the earth's curve and end at the map: between the two
// the bare sea stood as a blue band under the sky. What is there takes the light of the deck's tops (cloudTops).
float cloudPast(float3 dir, out float km) {
    const float3 eye = quenchFrame.cameraPos.xyz;
    km = 90.0;
    [branch] if (dir.y >= 0.0 || eye.y <= cloud.layer.x || cloud.deck.w <= 0.0) return 0.0;
    const float hit = cloudSphere(eye.y, dir, cloud.layer.x).x;
    if (hit > 0.0) km = min(hit * 0.001, km);
    // The bases themselves hang up to a few hundred metres higher (cloudFoot): from among them there are no tops to
    // see.
    return cloud.deck.w * smoothstep(250.0, 700.0, eye.y - cloud.layer.x) *
           (1.0 - cloudEdgeFade(eye.xz + dir.xz * (hit > 0.0 ? hit : 1e6)));
}

// The weather map at a world xz (coverage, type, precipitation, cirrus); the cirrus fades out at its edges. The
// coverage does not: what is drawn of the clouds thins out there (cloudEdgeFade on the density a view ray meets, or on
// the 2D layer's coverage), while the clouds that shade them from the sun go on past the map. Fading the coverage
// instead broke a deck's rim into bits with the sun on them, a row of bright dots along the horizon.
float4 cloudWeather(float2 xz, float lod) {
    float4 w = weatherTex.SampleLevel(weatherSampler, (xz - cloud.weatherMap.xy) * cloud.weatherMap.z, lod);
    w.w *= cloudEdgeFade(xz);
    return w;
}

// The height of the cloud tops of a type (Weather::cloudTop): stratus 500 m thick, cumulus 1.5 km, towering cumulus
// 5 km, cumulonimbus up to the layer's top.
float cloudTopOf(float type) {
    const float base = cloud.layer.x;
    const float span = cloud.layer.y - base;
    const float t = saturate(type) * 3.0;
    const float big = max(span, 5000.0);
    float thick;
    if (t < 1.0)
        thick = lerp(500.0, 1500.0, t);
    else if (t < 2.0)
        thick = lerp(1500.0, 5000.0, t - 1.0);
    else
        thick = lerp(5000.0, big, t - 2.0);
    return base + min(thick, span);
}

// A blend of three values over the type scale at stratus, cumulus and cumulonimbus (towering in between).
float byType(float type, float stratus, float cumulus, float towering, float cumulonimbus) {
    const float t = saturate(type) * 3.0;
    if (t < 1.0) return lerp(stratus, cumulus, t);
    if (t < 2.0) return lerp(cumulus, towering, t - 1.0);
    return lerp(towering, cumulonimbus, t - 2.0);
}

// Two Henyey-Greenstein lobes, forward (the silver lining toward the sun) and a little backward, per steradian.
float cloudPhase(float mu, float k) {
    return lerp(phaseHG(mu, 0.8 * k), phaseHG(mu, -0.3 * k), 0.3) * kInvFourPi;
}

// The tops of an even sheet, seen at `mu` from the sun: the clear sky's light and the sun's, diffused by the cloud and
// a little toward it. Matched to what the march gives for a closed deck (cloudScatter), which it goes on from.
float3 cloudTops(float mu) {
    float3 L = cloud.ambientTop.rgb;
    if (cloud.sun.w > 0.0)
        L += cloud.sunDeep.rgb * (0.30 * saturate(quenchFrame.sunDir.y) + 0.055) +
             cloud.sun.rgb * (0.85 * cloudPhase(mu, 1.0));
    // In a storm many of them stand in the shade of its towers.
    return L * (1.0 - 0.08 * cloud.drift.z - 0.42 * cloud.noise.w);
}

// How the droplets pass the sun's light on toward the camera, by the angle between the view ray and the sun; the same
// for all of a ray. For heaps (cloudScatter). Half of what a droplet scatters goes on within a degree or two. That half
// is no loss: the sky behind a cloud and the sun show through it. cloud.shape.w is the extinction that is seen, without
// it. Whoever counts the turns of the light needs all of it.
static const float kHeapReal = 2.0; // the whole extinction of a heap over the one that is seen

struct CloudLobes {
    float mu;    // the cosine between the view ray and the way to the sun
    float first; // the light that turns once: droplets of 20 um, less the narrow needle that goes straight on
    float few;   // the light that has turned a few times: still somewhat forward
    float many;  // the light that has turned many times: nearly even
};

CloudLobes cloudLobes(float mu) {
    CloudLobes l;
    l.mu = mu;
    l.first = 0.00986 * (1.0 + 27.1 * mu * mu) / pow(1.353 - 1.188 * mu, 1.5);
    l.few = 0.42 * phaseHG(mu, 0.36);
    l.many = 1.48 * (1.0 - 0.36 * mu);
    return l;
}

// The sun's light on a cloud at a height (m). When the sun has set on the sea it still shines on what stands high over
// it, the longer the higher, and its light goes over orange into red before it leaves.
float3 cloudSunlight(float alt) {
    [branch] if (cloud.ambientBottom.w <= 0.0) return cloud.sun.rgb;
    const float over = quenchFrame.sunDir.y + sqrt(2.0 * max(alt, 0.0) / cloud.layer.w);
    const float3 last = lerp(float3(1.0, 0.50, 0.42), float3(1.0, 1.0, 1.0), smoothstep(0.004, 0.05, over));
    return cloud.sun.rgb * lerp(float3(1.0, 1.0, 1.0), last * smoothstep(-0.006, 0.020, over), cloud.ambientBottom.w);
}

// How far the sun has left a cloud at a height (m): 0 while it shines on it .. 1 in the shadow of the earth.
float cloudDusk(float alt) {
    const float over = quenchFrame.sunDir.y + sqrt(2.0 * max(alt, 0.0) / cloud.layer.w);
    return cloud.ambientBottom.w * (1.0 - smoothstep(-0.012, 0.012, over));
}

// Fades distant clouds into the sky behind them (aerial perspective; grey under a closing cover) and returns the
// premultiplied result.
float4 cloudAerial(float3 L, float T, float distance, float3 dir) {
    const float haze = 1.0 - exp(-distance / (cloud.march.w > 0.5 ? 30000.0 : 45000.0));
    const float3 sky = lerp(skyRadiance(dir), quenchFrame.overcast.rgb, quenchFrame.overcast.w);
    L = lerp(L, sky * (1.0 - T), haze * 0.34);
    // The moist air over a sea in front of them; what lies behind them is in the sky's own light.
    [branch] if (quenchFrame.seaHaze.x > 0.0) {
        // Before a dark base it is a blue veil rather than the turquoise that it has before the sky's own light.
        const float3 through = pow(quenchHazeThrough(dir, distance),
                                   lerp(float3(1.0, 1.0, 1.0), float3(0.80, 0.74, 1.10), quenchFrame.seaHaze.w));
        L = L * through + quenchHazeLight(dir) * (1.0 - through) * (1.0 - T);
    }
    [branch] if (cloud.drift.z > 0.0) {
        const float4 mist = stormMist(dir, distance);
        L = lerp(L, mist.rgb * (1.0 - T), mist.a);
    }
    return float4(L, T);
}

// The layer's 2D clouds and the cirrus read the layer noise in the air's coordinates (they drift with the wind).
float2 cloudAirXz(float2 xz) { return xz - cloud.air.xy; }

// Puts `back` behind `front` (both premultiplied radiance with transmittance).
float4 cloudOver(float4 front, float4 back) { return float4(front.rgb + front.a * back.rgb, front.a * back.a); }

// How many deviations above its mean a noise has to be to hold cloud over a share `cover` of the sky (the normal
// distribution's quantile of 1 - cover, by the logistic curve near it).
float cloudQuantile(float cover) {
    const float c = clamp(cover, 0.0005, 0.9995);
    return log((1.0 - c) / c) * 0.588;
}

#if defined(QUENCH_CLOUD_HIGH)

// A place of the world in the air's coordinates, x along the wind (m).
float2 cloudAlongWind(float2 xz) {
    const float2 air = cloudAirXz(xz);
    return float2(dot(air, cloud.air.zw), dot(air, float2(-cloud.air.w, cloud.air.z)));
}

// A slow change from place to place over about six times `size` (m), -1..1. Smooth to all its derivatives: what bends
// the lines of ice must have no corners, and those of a filtered texture do show, as broken lines.
float cloudSwell(float2 p, float size, float phase) {
    return 0.55 * sin(p.x / size + 1.6 * sin(p.y / (1.7 * size) + phase) + 2.3 * phase) +
           0.45 * sin(p.y / (0.83 * size) + 1.3 * sin(p.x / (1.45 * size) - phase) + 4.1 * phase);
}

// The patches' noise at a tile size, in deviations from its mean.
float cloudPatches(float2 p, float tile, float lod) {
    return (highTex.SampleLevel(highSampler, p / tile, lod).g - 0.5) * 7.0;
}

// The lines of the ice swing from side to side on their way downwind: along each of them y less the stray is constant
// (x: how far the line has strayed here, m; yz: its slopes along x and y). What is drawn in the coordinates (x, y -
// stray) bends with the lines, and no place is far from an origin that a turn would swing it around.
float3 cloudStray(float2 p) {
    const float2 slow = p.y / float2(64000.0, 31000.0) + float2(0.7, 2.1);
    const float2 way = p.x / float2(27000.0, 8200.0) + float2(1.3, 1.1) * sin(slow) + float2(0.9, 0.0);
    const float2 wide = float2(9000.0, 2900.0);
    const float2 c = cos(way) * wide;
    return float3(dot(sin(way), wide), dot(c, 1.0 / float2(27000.0, 8200.0)),
                  dot(c * cos(slow), float2(1.3 / 64000.0, 1.1 / 31000.0)));
}

// Cirrus, by the weather map's cirrus amount. Ice forms in small cells aloft and falls out of them into slower air, so
// every cell draws a tail behind it: steep under the cell, then more and more level, since the wind falls off with the
// height and the way behind the cell grows with the square of the fall. A ray meets the tails of all the cells whose
// ice has drifted across it: at each height the noise of the cells is read as far back as that ice has come. Seen from
// the side that gives hooks with long parallel hair, from below fans, and toward the horizon streaks.
static const float kIceDrop = 1500.0;   // how far the ice falls before it is gone (m)
static const float kIceDrift = 10000.0; // how far behind its cell it is then
static const float kIceTile = 42000.0;  // the cells' noise

// `pixel` is the angle between neighbouring pixels, `share` how much of its step a sample covers (1 without a jitter
// that changes from frame to frame), `reach` the mean distance. Premultiplied radiance, transmittance.
float4 marchIce(float3 dir, float pixel, float jitter, int steps, float share, out float reach) {
    const float4 none = float4(0.0, 0.0, 0.0, 1.0);
    reach = 0.0;
    const float eye = quenchFrame.cameraPos.y;
    const float top = cloud.layer.z + 0.5 * kIceDrop;
    if (dir.y <= 0.004 || eye > top - kIceDrop) return none;
    const float t0 = cloudSphere(eye, dir, top - kIceDrop).y;
    const float t1 = cloudSphere(eye, dir, top).y;
    if (t0 <= 0.0 || t0 > 250000.0) return none;
    reach = 0.5 * (t0 + t1);
    const float2 camera = quenchFrame.cameraPos.xz;
    const float2 middle = camera + dir.xz * reach;
    // Where the tallest towers can rise no farther they spread, and the wind draws their ice out for miles; a storm's
    // over all of the sky.
    const float2 tall = cloudWeather(middle, 4.0).xy;
    const float spread = max(smoothstep(0.80, 1.0, tall.y) * smoothstep(0.1, 0.5, tall.x), cloud.drift.w);
    const float amount = max(cloudWeather(middle, 1.0).w, 0.62 * spread);
    if (amount <= 0.002) return none;
    const float2 high = cloudAlongWind(camera + dir.xz * t1);
    const float2 low = cloudAlongWind(camera + dir.xz * t0);
    // The wind's shear is stronger here and weaker there, and it turns with the height: a tail leaves its cell aside
    // and swings into the wind. All of it changes slowly from place to place: a tail never winds.
    const float drift = kIceDrift * exp2(1.05 * cloudSwell(high, 18000.0, 2.9));
    const float2 mean = 0.5 * (high + low);
    const float2 hook = float2(cloudSwell(mean, 9000.0, 4.4) * 600.0, 1100.0 + 900.0 * cloudSwell(mean, 13600.0, 8.1));
    // The flocks form and dissolve: where they are moves against the cells.
    const float2 move = float2(cloud.shape.z * 1300.0, cloud.shape.z * -500.0);
    const float edge = cloudQuantile(amount * 0.85);
    const float slant = max(dir.y, 0.03);
    const float2 heading = dir.xz / max(length(dir.xz), 1e-4);
    const float2 view = float2(dot(heading, cloud.air.zw), dot(heading, float2(-cloud.air.w, cloud.air.z)));
    const float each = 1.0 / float(steps);
    float ice = 0.0;
    for (int i = 0; i < steps; ++i) {
        const float s = (float(i) + jitter) * each;
        const float2 at = lerp(high, low, s);
        const float3 stray = cloudStray(at);
        const float2 q = float2(at.x, at.y - stray.x) + hook * s - float2(drift * s * s, 0.0);
        const float2 b = q + move;
        const float patches = (cloudPatches(b, 118000.0, 1.5) +
                               cloudPatches(float2(b.x * 0.8 - b.y * 0.6, b.x * 0.6 + b.y * 0.8), 71000.0, 1.5)) *
                              0.707;
        float mask = max(patches - edge, 0.0) * 0.9;
        mask = mask * mask / (mask * mask + 0.35);
        if (mask <= 0.0) continue;
        // Everything the step passes over, and across it the pixel and the width the falling ice has spread to.
        float2 pass = low - high;
        pass = float2(pass.x, pass.y - dot(pass, stray.yz)) + hook - float2(drift * 2.0 * s, 0.0);
        pass *= each * share;
        const float far = pixel * lerp(t1, t0, s);
        const float2 ahead = float2(view.x, view.y - dot(view, stray.yz));
        pass += ahead * (dot(pass, ahead) < 0.0 ? -far : far);
        const float length2 = max(dot(pass, pass), 1.0);
        const float2 normal = float2(-pass.y, pass.x) / sqrt(length2);
        const float spread = max(16.0 + 50.0 * s * s, far * (1.0 + abs(dot(normal, ahead)) / slant));
        float cells = highTex.SampleGrad(highSampler, q / kIceTile, pass / kIceTile, normal * (spread / kIceTile)).r;
        // The same spectrum again at a seventh of the size: the hairs of the threads.
        const float hairs = highTex.SampleGrad(highSampler, q * (7.3 / kIceTile) + 0.37, pass * (7.3 / kIceTile),
                                               normal * (0.6 * spread * 7.3 / kIceTile)).r;
        cells *= pow(max(hairs * 5.0, 1e-3), 0.62);
        const float left = 1.0 - s;
        ice += mask * cells * left * sqrt(sqrt(left));
    }
    ice *= each * 4.7;
    const float veil = smoothstep(0.45, 1.0, amount) * 0.10;
    ice = (ice + veil) * smoothstep(0.004, 0.05, dir.y);
    const float T = exp(-ice / (0.35 + 0.65 * dir.y));
    // Ice scatters far forward; a faint ring 22 degrees from the sun, where hexagonal prisms bend the light. By day the
    // threads are far brighter than the blue behind them and let most of it through: denser and as bright as the sky
    // they would take its blue away and look beige.
    const float mu = dot(dir, quenchFrame.sunDir.xyz);
    const float ring = exp(-abs(mu - 0.9239) * 90.0) * smoothstep(0.3, 0.8, amount) * 0.10;
    const float3 light = cloudSunlight(cloud.layer.z) * (phaseHG(mu, 0.72) * kInvFourPi * 1.6 + 0.22 + ring) +
                         cloud.ambientTop.rgb * 0.9;
    const float4 result = cloudAerial(light * (1.0 - T), T, reach * 0.6, dir);
    // A storm's goes on past the weather map.
    const float rim = max(cloudEdgeFade(middle), cloud.drift.w);
    return float4(result.rgb * rim, lerp(1.0, result.a, rim));
}

#if !defined(QUENCH_CLOUD_VOLUME)
// Altocumulus, from a moderate cirrus amount on, halfway up to the cirrus: a thin sheet of cloud that overturns in
// cells, so that it is thick in their middles and thin or open between them. The cells are of many sizes, wide in one
// place and small in the next, waves part them into lanes, and the sheet itself closes and breaks up over kilometres;
// finer turbulence tears its edges.
static const float kSheetThick = 340.0; // m
static const float kSheetTile = 10500.0;

// What of the sheet stays the same along a ray.
struct CloudSheet {
    float2 stretch;       // the cells are wide or small here
    float large;          // the share of the large cells
    float base;           // how thick the sheet is on the whole, less what it takes to be a cloud
    float2 along, across; // the pixel's footprint (m)
};

// How thick the sheet is at a place, 0 (open) to about 1.5.
float cloudSheet(float2 q, CloudSheet sheet, bool fine) {
    float torn = 0.0;
    float2 at = q + sheet.stretch;
    [branch] if (fine) {
        const float a = highTex.SampleGrad(highSampler, q / 2900.0, sheet.along / 2900.0, sheet.across / 2900.0).g;
        const float b =
            highTex.SampleGrad(highSampler, q.yx / 830.0, sheet.along.yx / 830.0, sheet.across.yx / 830.0).g;
        torn = (a - 0.5) * 0.91 + (b - 0.5) * 0.525;
        at += (float2(a, b) - 0.5) * float2(490.0, 315.0);
    }
    const float2 t = float2(kSheetTile, kSheetTile * 1.75);
    const float small = highTex.SampleGrad(highSampler, at / t.x, sheet.along / t.x, sheet.across / t.x).b;
    const float large =
        highTex.SampleGrad(highSampler, at.yx / t.y + 0.4, sheet.along.yx / t.y, sheet.across.yx / t.y).b;
    const float s = (lerp(small, large, sheet.large) - 0.42) * 2.1 + sheet.base + torn;
    return log(1.0 + exp(min(s, 4.0) * 4.0)) * 0.25;
}

float4 marchSheet(float3 dir, float pixel, float jitter, int steps, out float reach) {
    const float4 none = float4(0.0, 0.0, 0.0, 1.0);
    const float height = lerp(cloud.layer.x, cloud.layer.z, 0.42);
    const float eye = quenchFrame.cameraPos.y;
    reach = 0.0;
    if (dir.y <= 0.012 || eye > height) return none;
    const float t0 = cloudSphere(eye, dir, height).y;
    const float t1 = cloudSphere(eye, dir, height + kSheetThick).y;
    if (t0 <= 0.0 || t0 > 90000.0) return none;
    reach = 0.5 * (t0 + t1);
    const float2 camera = quenchFrame.cameraPos.xz;
    const float2 middle = camera + dir.xz * reach;
    const float amount = cloudWeather(middle, 1.0).w;
    const float cover = smoothstep(0.24, 1.0, amount) * 0.70;
    if (cover < 0.01) return none;
    const float2 q0 = cloudAlongWind(middle) * 0.93;
    const float2 move = float2(cloud.shape.z * -900.0, cloud.shape.z * 700.0);
    CloudSheet sheet;
    sheet.stretch = float2(cloudSwell(q0, 5200.0, 1.3), cloudSwell(q0, 4700.0, 3.9)) * 1100.0;
    sheet.large = saturate(0.5 + 0.9 * cloudSwell(q0, 9000.0, 6.2));
    const float2 lanes = float2(q0.x + 0.35 * q0.y, q0.y - 0.35 * q0.x) / 16000.0;
    sheet.base = cloudPatches(q0 + move, 97000.0, 1.0) * 0.78 +
                 cloudPatches(q0.yx + move + 7000.0, 21000.0, 0.0) * 0.36 +
                 (highTex.SampleLevel(highSampler, lanes, 0.0).a - 0.5) * 0.95 - cloudQuantile(cover);
    if (sheet.base < -1.9) return none;
    const float2 wind = cloud.air.zw;
    const float2 side = float2(-wind.y, wind.x);
    const float2 heading = dir.xz / max(length(dir.xz), 1e-4);
    const float2 view = float2(dot(heading, wind), dot(heading, side));
    sheet.along = view * (pixel * reach / max(dir.y, 0.03));
    sheet.across = float2(-view.y, view.x) * (pixel * reach);
    const float3 sun = quenchFrame.sunDir.xyz;
    const float mu = dot(dir, sun);
    const float first = cloudPhase(mu, 1.0) + 0.66 * cloudPhase(mu, 0.5) + 0.44 * cloudPhase(mu, 0.25);
    // What lies toward the sun from here.
    const float2 toSun = float2(dot(sun.xz, wind), dot(sun.xz, side)) / max(sun.y, 0.2);
    const float before = cloudSheet(q0 + toSun * 210.0, sheet, false);
    const float depth = 5.2; // the optical depth of a sheet of thickness 1
    const float3 light = cloudSunlight(height);
    const float slant = depth / float(steps) * (t1 - t0) / kSheetThick;
    float T = 1.0;
    float3 L = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < steps; ++i) {
        const float h = (float(i) + jitter) / float(steps);
        const float2 q = cloudAlongWind(camera + dir.xz * lerp(t0, t1, h)) * 0.93;
        const float thick = cloudSheet(q, sheet, true);
        // Rounded above and below; the middles of the cells reach down.
        const float d = saturate((thick - abs(h - 0.42) * 1.5) * 1.8);
        if (d <= 0.003) continue;
        const float od = (0.40 * thick * (1.0 - 0.6 * h) + 0.55 * before) * depth;
        const float lit = first * (exp(-od) + 0.55 * exp(-od * 0.3)) * QUENCH_CLOUD_SUN * 0.72;
        const float down = 1.0 / (1.0 + 0.27 * od);
        const float3 S = light * (lit + 0.075 / (1.0 + 0.81 * od)) + cloud.ambientTop.rgb * (0.35 + 0.65 * down);
        const float Tr = exp(-d * slant);
        L += T * (1.0 - Tr) * S;
        T *= Tr;
    }
    const float edge = cloudEdgeFade(middle) * smoothstep(0.012, 0.05, dir.y);
    const float4 result = cloudAerial(L, T, reach, dir);
    return float4(result.rgb * edge, lerp(1.0, result.a, edge));
}
#endif

// The angle between neighbouring pixels of the view.
float cloudPixel() {
    return length(mul(quenchFrame.invViewProj, float4(0.0, 2.0 * quenchFrame.screen.w, 0.0, 0.0)).xyz);
}

#endif

#endif

// ---------------------------------------------------------------- the heaped clouds from above

#if defined(QUENCH_CLOUD_VOLUME) || defined(QUENCH_CLOUD_HEAPS)

// What the shape noises store (cloudnoise.hlsl) as deviations from the mean, and as an even 0..1.
float cloudDeviations(float v) { return (v - 0.5) * 7.0; }
float cloudEven(float v) { return 1.0 / (1.0 + exp(-1.7 * cloudDeviations(v))); }

// A wave of the height 1 and the length 1, two parabolas: a sine to look at, and a third of its price.
float2 cloudWave(float2 p) {
    const float2 x = frac(p) * 2.0 - 1.0;
    return 4.0 * x * (1.0 - abs(x));
}

// How high over the layer's base the clouds of a place stand (m): some tens of metres apart from cloud to cloud, a few
// within one.
float cloudFoot(float2 pa) {
    const float2 slow = cloudWave(pa * float2(0.000170, 0.000148) + float2(0.14, 0.37));
    const float2 mid = cloudWave(pa.yx * float2(0.00081, 0.00070) + 0.25 * slow);
    return 145.0 + dot(slow, float2(30.0, 30.0)) + dot(mid, float2(15.0, 15.0));
}

// Over the sea a closed sheet with steady precipitation loses the bright seams of individual cells.
// Stratus receives half the weather's precipitation (quenchWeatherSample). Use the whole column,
// so passing through the freezing level does not change the cloud seen from an aircraft.
float cloudWetDeck(float cover, float heaped, float rain) {
    if (cloud.march.w <= 0.1 || cloud.drift.z > 0.0) return 0.0;
    return smoothstep(0.8, 1.0, cover) * (1.0 - heaped) * smoothstep(0.0, 0.5, rain);
}

// What the weather asks for over a place: the weather map, its cover thinned and thickened by the streets of a warm
// sea, and in place of the cirrus amount the height of the clouds' base there (cloudFoot). It changes over kilometres,
// so samples near each other share one reading. `from`: the cover from which on the streets count for what is asked
// here.
float4 cloudColumn(float2 xz, float from) {
    float4 w = cloudWeather(xz, 0.0);
    w.w = cloudFoot(xz - cloud.air.xy);
    // The rain cools and moistens the air under its cloud, whose base comes down there, unevenly.
    [branch] if (cloud.march.w > 0.1 && w.z > 0.0 && cloud.drift.z <= 0.0) {
        const float2 pa = xz - cloud.air.xy;
        const float2 sunk = cloudWave(pa * float2(0.0021, 0.0017) + float2(0.61, 0.09));
        float drop = sunk.x + sunk.y;
        // Under a continuous sheet the two crossed waves would be visible all the way to the horizon.
        // Let the base descend in irregular patches carried with the air.
        const float sheet = cloudWetDeck(w.x, smoothstep(0.08, 0.26, w.y), w.z);
        [branch] if (sheet > 0.0) {
            const float3 p = float3(pa / 2730.0, 0.32 + dot(pa, float2(0.00013, -0.00017)));
            drop = lerp(drop, clamp(cloudDeviations(shapeTex.SampleLevel(shapeSampler, p, 0.0).b), -1.7, 1.7), sheet);
        }
        w.w -= saturate(w.z * 1.6) * (42.0 + 24.0 * drop);
    }
    [branch] if (cloud.march.w > 0.5 && (w.x > from || (w.x > 0.002 && w.y < 0.27))) {
        // Over a warm sea the wind draws the clouds out and lines them up in streets, with stretches of open water
        // between them.
        float2 pa = cloudAirXz(xz);
        pa -= cloud.air.zw * dot(pa, cloud.air.zw) * 0.24;
        const float bank = cloudEven(shapeTex.SampleLevel(shapeSampler, float3(pa * 0.000035, 0.51), 0.0).r);
        // A street stays a row of heaps: it closes the sky (cloudBody's `full`) only where the weather does.
        w.x = min(w.x * smoothstep(0.18, 0.68, bank) * 1.63, max(w.x, 0.8));
    }
    return w;
}

// Where a place in a heap stands on the heaps' maps, `up` metres over their base: their tops lean downwind and to
// either side, and the air bends them.
float2 cloudStood(float2 pa, float up) {
    const float3 at = float3(pa.x, up, pa.y);
    const float2 bend =
        cloudWave(float2(dot(at, float3(0.00113, 0.00132, -0.00083)), dot(at, float3(-0.00100, 0.00119, 0.00126)))) *
        38.0;
    const float2 lean = cloud.air.zw * 0.12 + 0.14 * cloudWave(pa.yx * float2(0.000132, 0.000113) + float2(0.06, 0.33));
    return pa - lean * up + bend;
}

// What folds the towers as they push through the air, in every direction: without it they would be their outline from
// above drawn out upward. In deviations.
float3 cloudFold(float2 pa, float up) {
    const float3 p = float3(pa.x, (up - cloud.shape.z * 900.0) * 1.2, pa.y) / 2600.0 + 0.29;
    return clamp(shapeTex.SampleLevel(shapeSampler, p, float(QUENCH_CLOUD_FOLD_LEVEL)).brg * 7.0 - 3.5, -1.6, 1.6);
}

// How much higher than wide a turret of a cloud of this type stands: half an ellipsoid whose height is so many times
// its radius.
float cloudStature(float type) { return byType(type, 0.7, 1.15, 1.9, 1.9); }

// The levels of the heaps' solid lie closer together by the clouds' base than at their tops. The height of a level
// (both 0..1), and the level at a height.
float heapHeight(float level) { return level * (0.45 + 0.55 * level); }
float heapLevel(float height) { return (sqrt(0.2025 + 2.2 * height) - 0.45) / 1.1; }

// The mean height over the clouds' base of the bank that lies between the towers of a storm (km).
static const float kStormBankMean = 1.05;

#endif

#if defined(QUENCH_CLOUD_HEAPS)

// Heaped clouds are things, not a noise above some level: each stands about the height at which the rising air
// condenses, and is made of a few thermals side by side, which rise and wear away in turns, with puffs on them. A noise
// cut at a level has none of that: its outlines run into each other as winding bands. Here they are drawn as seen from
// above, each with its own size and life: it grows, stands for a while and dissolves, and the next one comes up
// elsewhere. A cloud drawn as one dome over one level base is a cap: no two thermals stand equally high, and what leans
// out over the rim has a round underside of its own.
//
// Per texel: r how high the clouds' upper surface stands over their base there (km), going on below it beside a cloud,
// down to -kHeapClear; g how steep it is: the vertical part of its normal, 1 level .. 0 upright; b how far the cloud
// has come: 0 growing .. 1 dissolving; a how high its lower surface hangs over the base (km), under it in a cloud's
// middle.

// Three numbers, 0..1, for a cell, one of its lives and a turret.
float3 heapHash(int2 cell, int life, int k) {
    const uint h = quenchWeatherHashBits(cell.x, cell.y, life, uint(k) + 977u);
    return float3(float(h & 1023u), float((h >> 10) & 1023u), float((h >> 20) & 1023u)) * (1.0 / 1023.0);
}

static const float kHeapClear = 4.0;
static const int kHeapSizes = 4;
// The sizes: the cells they stand in (m), a cloud's least and greatest radius (m), its thermals.
static const float4 kHeaps[4] = {float4(6400.0, 1200.0, 2250.0, 6.0), float4(3000.0, 520.0, 1160.0, 5.0),
                                 float4(1650.0, 230.0, 500.0, 4.0), float4(880.0, 95.0, 210.0, 3.0)};
// The puffs on a thermal: three quarters of so many on its head, half on each of the balls under it.
static const int kHeapPuffs[4] = {17, 15, 11, 6};
// How many of the clouds of a size there are in fair weather, and among towers.
static const float2 kHeapShares[4] = {float2(0.0, 1.0), float2(1.0, 1.0), float2(1.0, 0.45), float2(1.0, 0.15)};
// In a storm: a few towers, and domes that lie on the bank between them.
static const float4 kStormShares = float4(0.34, 0.75, 0.6, 0.0);
// How many lives the clouds of a size live through per unit of the weather's evolution.
static const float4 kHeapLives = float4(0.35, 0.55, 0.9, 1.6);
// The share of its radius that the heap of a weather's cell fills.
static const float kCellHeap = 0.6;
// The air that folds the outlines of a size: the tile it is read from (m).
static const float4 kHeapFolds = float4(9000.0, 4300.0, 1900.0, 800.0);

// A ball of cloud over the map: its widest place, r (km), lies `waist` over the base, `cap` under its top and `keel`
// over its lowest place. Beyond its rim both surfaces go on steeply, the upper one down, the lower one up.
// x: the upper surface, y: its slope, z: the lower surface.
float3 heapBall(float2 to, float r, float waist, float cap, float keel) {
    const float d = max(length(to), 1e-4);
    const float u = d / r;
    const float round = sqrt(max(1.0 - u * u, 0.1351));
    const float steep = max(2.546 * cap / r, lerp(2.6, 4.0, cloud.drift.z * smoothstep(1.0, 2.0, waist)));
    const float past = steep * max(d - 0.93 * r, 0.0);
    return float3(waist + cap * round - past, u < 0.93 ? cap * u / (r * round) : steep, waist - keel * round + past);
}

// Joins a ball to the cloud with round valleys, above and below. A valley counts as steep as the slopes beside it: as
// level as its floor is it would stand out as a fin, for the way to the surface is measured by the slope (cloudBody).
void heapJoin(inout float3 sum, inout float age, float3 ball, float soft, float stage) {
    const float h = saturate(0.5 + 0.5 * (ball.x - sum.x) / soft);
    const float g = saturate(0.5 + 0.5 * (sum.z - ball.z) / soft);
    // How far they have come passes over a few hundred metres: from ball to ball it would be a crack through the cloud.
    age = lerp(age, stage, smoothstep(-1.0, 1.0, (ball.x - sum.x) / max(soft, 0.35)));
    sum = float3(lerp(sum.xy, ball.xy, h), lerp(sum.z, ball.z, g));
    sum.x += soft * h * (1.0 - h) * lerp(0.6, 1.0, cloud.drift.z);
    sum.z -= soft * g * (1.0 - g) * 0.6;
}

// Where a storm's bank boils (1) and where it lies calm (0), over tens of kilometres.
float stormBoils(float2 at) {
    const float where =
        cloudDeviations(shapeTex.SampleLevel(shapeSampler, float3(at.yx / 47000.0 + 0.71, 0.09), 1.0).r);
    return smoothstep(-0.5, 0.9, where);
}

// The bank of cloud that lies between the towers of a storm: how high it stands over the clouds' base (km). Long
// swells, and on them round heads with soft valleys between. The air does not boil alike everywhere: here great heads
// stand together, two kilometres wide with small ones between them, there the bank lies calm for miles. Heads of one
// size all over it would be a cobbled street from above.
float stormBank(float2 at) {
    const float2 p = float2(dot(at, cloud.air.zw) * 1.5, dot(at, float2(-cloud.air.w, cloud.air.z)));
    const float slow = cloud.shape.z * 0.03;
    const float wide = shapeTex.SampleLevel(shapeSampler, float3(p / 30000.0, 0.31 + slow), 1.0).b;
    const float less = shapeTex.SampleLevel(shapeSampler, float3(p.yx / 13000.0 + 0.4, 0.66 + slow), 1.0).b;
    const float boils = stormBoils(at);
    // Round heads with level cloud between them: whatever lies below the mean is flat.
    float2 heads = float2(
        cloudDeviations(shapeTex.SampleLevel(shapeSampler, float3(at / 19000.0 + 0.29, 0.47 - slow), 0.0).g),
        cloudDeviations(shapeTex.SampleLevel(shapeSampler, float3(at.yx / 7400.0 + 0.17, 0.83 - slow), 0.0).g));
    heads = log(1.0 + exp(2.4 * heads)) / 2.4;
    heads /= 1.0 + 0.3 * heads;
    return kStormBankMean + lerp(0.13, 0.2, boils) * cloudDeviations(wide) + 0.09 * cloudDeviations(less) +
           dot(heads - 0.25, lerp(float2(0.03, 0.03), float2(0.36, 0.13), boils));
}

// The heaps over a place, as they gather ball by ball.
struct HeapField {
#if defined(QUENCH_CLOUD_SOLID)
    float up;     // the height over the clouds' base (km)
    float inside; // how far inside the heaps' surface that is (km)
    float3 fold;  // what the air does to the towers there (cloudFold)
    float least;  // the smallest puffs that the solid's texels can hold (km)
    float grand;  // how large the heap there is (km)
#else
    float3 sum;   // the upper surface, its slope, the lower one (km)
#endif
    float age;
    float swelling; // the bank of a storm rises toward its towers (km)
};

// How far from a heap its distance is worked out (km).
static const float kHeapFar = 0.8;

#if defined(QUENCH_CLOUD_SOLID)
// How far apart the solids' levels lie at a height over the clouds' base (km).
float heapSpacing(float up) {
    const float share = saturate(up * 1000.0 / cloud.heapSolid.z);
    return sqrt(0.2025 + 2.2 * share) * (cloud.heapSolid.z * 0.001 / QUENCH_CLOUD_SOLID_LEVELS); // heapHeight's slope
}

// Joins a ball to the heaps with a round valley between them: the place lies `d` inside it (km).
void heapAdd(inout HeapField f, float d, float soft) {
    const float e = max(soft - abs(d - f.inside), 0.0) / soft;
    f.inside = max(d, f.inside) + e * e * soft * 0.25;
}
#else
// Adds a ball: `to` from its middle over the map, its radius and its half height, the height of its middle (km), how
// softly it joins, how far it has come, and the slope of what it stands on: a puff on a flank is no level place.
void heapAdd(inout HeapField f, float2 to, float r, float high, float heart, float soft, float stage, float flank) {
    float3 ball = heapBall(to, r, heart, high, high);
    ball.y = sqrt(ball.y * ball.y + flank * flank);
    heapJoin(f.sum, f.age, ball, soft, stage);
}
#endif

// Where the air moves the outlines of the heaps of a size at a place and a height (m), in deviations.
float2 heapBent(float2 at, float height, int s) {
    const float3 fold = float3(at, height * 1.4) / (kHeapFolds[s] * 1.7) +
                        float3(0.0, 0.0, 0.13 + 0.21 * float(s) + cloud.shape.z * 0.02);
    return float2(cloudDeviations(shapeTex.SampleLevel(shapeSampler, fold, 1.0).b),
                  cloudDeviations(shapeTex.SampleLevel(shapeSampler, fold.yzx + 0.37, 1.0).b));
}

// How far the heap of a weather's cell has grown, 0..1.
float cellHeap(int i) {
    const float4 its = weather.cells[i * 2];
    const float4 kind = weather.cells[i * 2 + 1];
    if (kind.z < QUENCH_CELL_HEAP) return 0.0;
    return its.w * smoothstep(0.42, 0.62, kind.x) * smoothstep(300.0, 1200.0, its.z);
}

void heapsAt(float2 at, inout HeapField f) {
    const float2 wind = cloud.air.zw;
    const float2 side = float2(-wind.y, wind.x);
    // A cell with towering clouds can have one heap of its own (weather::Cell::shape) that grows and shrinks with it.
    // Left to the chances of the field, a shower would now and then fall out of a few scraps.
    const int placedCells = cloud.drift.z <= 0.0 ? int(weather.layer.w) : 0;
    for (int s = 0; s < kHeapSizes; ++s) {
        const float4 size = kHeaps[s];
        const bool dome = cloud.drift.z > 0.0 && s > 0;
        const bool tower = cloud.drift.z > 0.0 && s == 0; // of a storm
#if defined(QUENCH_CLOUD_SOLID)
        if (f.up > size.z * 0.0045 + kHeapFar + (dome ? 1.6 : 0.0)) continue;
#endif
        // No heap of a cell farther away than the next reaches the place.
        const float reach = 1.15 * size.x;
        const int2 middle = int2(floor(at / size.x));
        // The air bends their outlines, otherwise from height to height: the same at all heights, flanks would stand up
        // straight as walls where it draws them together.
#if defined(QUENCH_CLOUD_SOLID)
        const float height = f.up * 1000.0;
#else
        const float height = (tower ? 1.5 : 0.3) * size.z;
#endif
        const float2 bent = heapBent(at, height, s);
        for (int c = 0; c < 9 + (s == 0 ? placedCells : 0); ++c) {
            const bool placed = c >= 9;
            int2 cell = middle + int2(c % 3 - 1, c / 3 - 1);
            float cycle = heapHash(cell, s, 0).x + cloud.shape.z * kHeapLives[s];
            int life = int(floor(cycle)) * 4 + s;
            float3 a = heapHash(cell, life, 1);
            float2 centre = (float2(cell) + 0.5 + (a.xy - 0.5) * 0.7) * size.x;
            float held = 0.0; // how far the heap of a cell has grown
            [branch] if (placed) {
                held = cellHeap(c - 9);
                if (held <= 0.02) continue;
                cell = int2(1000, int(weather.cells[(c - 9) * 2 + 1].z * 64.0));
                life = s;
                a = heapHash(cell, life, 1);
                centre = weather.cells[(c - 9) * 2].xy - cloud.air.xy;
            }
            float2 off = at - centre;
            if (dot(off, off) > reach * reach) continue;
            const float4 w = cloudColumn(centre + cloud.air.xy, 0.002);
            const float towers = smoothstep(0.42, 0.62, w.y);
            // The small ones stand in groups with open lanes between them.
            const float group = cloudEven(shapeTex.SampleLevel(shapeSampler, float3(centre / 15000.0, 0.77), 0.0).r);
            const float want = w.x / lerp(0.17, 0.33, towers) *
                               lerp(lerp(0.3, 1.7, smoothstep(0.25, 0.75, group)), 1.0, towers);
            // Only towers grow to the largest size, and few small clouds stand among them: many would be white crumbs
            // before the towers' shaded sides.
            // Out of the bank of a storm stand few of them, in groups with wide stretches of the bank between.
            const float crowd = cloudEven(shapeTex.SampleLevel(shapeSampler, float3(centre / 52000.0, 0.23), 0.0).b);
            const float used =
                min(want, 1.0) * lerp(lerp(kHeapShares[s].x, kHeapShares[s].y, towers),
                                      kStormShares[s] * (dome ? lerp(0.04, 1.6, stormBoils(centre) * smoothstep(0.2, 0.6, group))
                                                              : lerp(0.35, 1.9, smoothstep(0.35, 0.75, crowd))),
                                      cloud.drift.z);
            // Whether it lives is drawn once a life, and it lives all of it: a cloud of a thin field takes as long to
            // grow and to dissolve as any other. Where the weather leaves it, it shrinks.
            // The air that sinks around the heap of a cell keeps the small ones down there. Before its shaded side they
            // would be white crumbs.
            float still = 0.0;
            [branch] if (s >= 2)
                for (int i = 0; i < placedCells; ++i) {
                    const float4 its = weather.cells[i * 2];
                    still = max(still, cellHeap(i) *
                                           (1.0 - smoothstep(0.7, 1.4, length(centre + cloud.air.xy - its.xy) / its.z)));
                }
            const float room =
                placed ? 1.0 : saturate((used * (1.0 - still) - heapHash(cell, life, 4).x * 0.9) * 10.0);
            if (room <= 0.0) continue;
            const float old = placed ? 0.5 : frac(cycle);
            const float grown =
                placed ? held : smoothstep(0.0, 0.3, old) * (1.0 - 0.75 * smoothstep(0.68, 1.0, old));
            // It comes out of nothing and goes into nothing: so small at either end that the billows leave none of it.
            const float there =
                placed ? smoothstep(0.02, 0.3, held)
                       : smoothstep(0.0, 0.10, old) * (1.0 - smoothstep(0.88, 1.0, old)) * room;
            // The domes of a storm differ more: a few great ones, and small ones around them.
            const float girth =
                dome ? lerp(size.y, 1.45 * size.z, pow(a.z, 3.0)) : lerp(size.y, size.z, pow(a.z, 1.7));
            const float plenty = placed ? 1.0 : 1.0 + 0.95 * clamp(want - 1.0, 0.0, 0.55);
            const float whole = placed ? kCellHeap * weather.cells[max(c - 9, 0) * 2].z : 0.9 * girth;
            const float radius =
                min(whole * (0.35 + 0.65 * grown) * lerp(0.2, 1.0, there) * plenty, 0.42 * reach) * 0.001;
            const float dying = smoothstep(0.6, 0.95, old);
            const float3 k = heapHash(cell, life, 2);
            const float3 m = heapHash(cell, life, 3);
            const float tall = lerp(0.5, 1.0, smoothstep(0.15, lerp(0.75, 1.3, towers), radius));
            const float most = max(cloudTopOf(w.y) - cloud.layer.x, 1.0) * 0.001;
            float peak =
                radius * (dome ? 1.4 : (tower ? 1.2 : 1.0) * cloudStature(w.y)) * tall * lerp(0.75, 1.35, m.x) *
                (1.0 - 0.45 * dying);
            if (placed) peak *= 0.8;
            peak /= sqrt(1.0 + peak * peak / (most * most));
            const float stands = dome ? stormBank(centre) - 0.5 * radius : 0.0;
            // A tower of a storm goes with the air as a whole for the most part: drawn out by it, its head would be a
            // ridge, and seen from the side a table.
            float2 moved = bent;
#if defined(QUENCH_CLOUD_SOLID)
            const float drawnOut = 0.5;
#else
            const float drawnOut = 0.2;
#endif
            [branch] if (tower && drawnOut < 1.0) moved = lerp(heapBent(centre, height, s), bent, drawnOut);
            off = off * 0.001 + moved * (lerp(0.12, 0.17, saturate(radius)) * 0.8 * radius);
#if defined(QUENCH_CLOUD_SOLID)
            const float swing = min(0.08 * radius, 0.085) * smoothstep(0.03, 0.4, f.up);
            off += f.fold.xy * swing;
            const float high = f.up - f.fold.z * swing * 0.7 - stands;
#endif
            const float turn = (k.x + k.y - 1.0) * 2.0;
            const float2 along = wind * cos(turn) + side * sin(turn);
            const float2 across = float2(-along.y, along.x);
            const float longer = 1.0 + 0.8 * k.z + (s == 3 ? 0.5 : 0.0);
            const float summit = (m.y - 0.5) * 1.2;
            const int thermals = int(size.w);
            const float near = saturate(1.0 - dot(off, off) / (6.2 * radius * radius));
            f.swelling += (tower ? 0.08 : 0.0) * peak * near * near;
#if defined(QUENCH_CLOUD_SOLID)
            f.grand = max(f.grand, radius * saturate(2.0 * near));
#endif
            // The fewer they are, the more of the cloud each of them is, or a small cloud would be a handful of crumbs.
            const float few = saturate((6.0 - size.w) / 3.0);
#if defined(QUENCH_CLOUD_SOLID)
            // They rise out of one low body: apart, a cloud would stand on legs.
            const float plinth = 0.55 * radius;
            const float run = 0.4 * longer * radius;
            const float2 beside = off - along * clamp(dot(off, along), -run, run);
            heapAdd(f, plinth - length(float3(beside.x, high + 0.35 * plinth, beside.y)), 0.3 * plinth);
#endif
            for (int i = 0; i < thermals; ++i) {
                const float3 h = heapHash(cell, life, 8 + 12 * i);
                const float3 g = heapHash(cell, life, 9 + 12 * i);
                float place = (float(i) + h.x) / size.w * 2.0 - 1.0;
                const float wide = sqrt(max(1.0 - place * place, 0.0));
                float2 stand = (along * (place * 0.7 * longer) + across * ((h.y - 0.5) * 1.1 * wide)) * radius;
                // Many small ones, few large ones.
                float r = radius * (lerp(0.17, 0.42, h.z * h.z) + 0.12 * few) * lerp(0.75, 1.05, wide) *
                          (s == 3 ? 0.85 : 1.0);
                float share = 1.0; // of the cloud's height
                float stout = 1.0; // how much wider its lower heads are
                [branch] if (tower) {
                    // The tower of a storm is one great turret and lower ones close around it, each with a head of its
                    // own. In a row, with their heights falling to both ends, they would be a mountain.
                    const float ring = i == 0 ? 0.2 * h.x : lerp(0.65, 1.05, h.x);
                    const float about = 6.2831853 * (k.z + 0.382 * float(i) + 0.16 * (h.y - 0.5));
                    place = cos(about) * ring;
                    stand = (along * (1.2 * place) + across * (sin(about) * ring)) * radius;
                    r = radius * (i == 0 ? lerp(0.4, 0.5, h.z) : lerp(0.24, 0.42, h.z));
                    share = i == 0 ? 1.0 : lerp(0.35, 0.85, h.z) + 0.3 * (g.z - 0.5);
                    // The heads of a great one are no larger than others: it has the width in its lower parts. With
                    // heads three kilometres wide it would be a table.
                    const float slim = min(r, 0.75 * lerp(0.85, 1.15, g.y));
                    stout = 1.05 * r / slim;
                    r = slim;
                }
                const float2 to = off - stand;
                const float bound = 3.4 * r + 1.2;
                if (dot(to, to) > bound * bound) continue;
                const float turnOf = 6.2831853 * (g.x + cloud.shape.z * 2.0 * kHeapLives[s]);
                const float pulse = 0.5 + 0.5 * sin(turnOf);
                const float lee = dot(along * place, wind);
                const float worn =
                    saturate(0.35 + 0.35 * lee + 0.45 * (0.5 - 0.5 * sin(turnOf - 0.9)) + 0.3 * (g.y - 0.5));
                const float stage = max(dying, worn * 0.7);
                // The cloud rises to one summit, and the ones at its ends stay lower.
                const float away = saturate(abs(place - summit) / 1.6);
                if (!tower) share = lerp(1.0, 0.2, away * sqrt(away));
                float top = max(peak * share * lerp(0.8, 1.05, pulse), 0.9 * r);
                // Its head and the puffs on it end under the highest level of the solids: cut off there, the tallest
                // of them would be tables.
                const float highest = max(cloud.heapSolid.z * 0.001 - (tower ? 0.6 : 0.95 * r + 0.1), 0.1);
                top /= pow(1.0 + pow(top / highest, 8.0), 0.125);
                // A thermal is a chain of round heads, one under the other, as many as it is high. The lower ones are
                // wider and stand farther out: a cloud is a heap. Each is covered with puffs that stand half out of it.
                // They hang from the one on top. While the thermal rises, the next comes up out of the base and the
                // others stay what they are: shared out anew over the height, all of them would jump.
                const float crown = top - r;
                const float foot = min(-0.1 * r, crown);
                const float step = max(0.85 * r, (crown - foot) / (tower ? 7.0 : 4.0));
                const int stack = 1 + int(ceil((crown - foot) / step - 0.001));
                const float broad = tower ? stout : clamp(0.75 + 0.14 * top / r, 1.1, 1.8);
                for (int b = 0; b < stack; ++b) {
                    const float heart = crown - float(b) * step;
                    const float part = b > 0 ? saturate((heart - foot) / (crown - foot)) : 1.0;
                    const float3 v = heapHash(cell, life, 90 + 6 * i + b);
                    // None is a ball: the air has drawn it out to one side, and upward. A cloud of balls is a cap.
                    const float3 drawn = heapHash(cell, life, 700 + 6 * i + b);
                    const float2 way = float2(cos(drawn.x * 6.2831853), sin(drawn.x * 6.2831853));
                    const float low = lerp(0.72, 1.0, drawn.z); // a metre up in it counts for so much
                    const float rr = r * lerp(broad, 1.0, part) * lerp(0.8, 1.15, v.x) * (1.0 - 0.15 * drawn.y) *
                                     (1.0 - 0.55 * saturate((foot - heart) / step));
                    // Moved less to the sides, the heads of a thermal would hang under each other as icicles.
                    float2 from =
                        to - stand * ((tower ? 0.0 : 0.35) * (1.0 - part)) - (v.yz - 0.5) * ((tower ? 0.8 : 1.3) * r);
                    from -= way * (dot(from, way) * 0.36 * drawn.y);
                    // The greatest of its puffs. A turret two kilometres wide carries no larger ones than others: a
                    // single one would be a whole flank of it, smooth as a snowdrift.
                    const float greatest = min(r * lerp(1.0, rr / r, 0.4) * (tower ? 0.6 : 0.8), tower ? 0.55 : 1.0);
#if defined(QUENCH_CLOUD_SOLID)
                    const float d = rr - length(float3(from.x, (high - heart) * low, from.y));
                    // Puffs count near its surface only: beyond the greatest of them, and what it fills beside it, the
                    // ball is taken for as large as with them.
                    [branch] if (d < -(tower ? 1.6 : 1.0) * greatest - 0.05) {
                        heapAdd(f, d + 0.6 * greatest, 0.26 * r);
                        continue;
                    }
                    heapAdd(f, d, (tower ? 0.5 : 0.26) * r);
                    [branch] if (d > 0.5 * r || f.inside > 0.6 * r) continue;
#else
                    heapAdd(f, from, rr, rr / low, heart + stands, (tower ? 0.25 : 0.26) * r, stage, 0.0);
#endif
                    // Smaller puffs are left to the noise. In a solid they would come out as strata: twice as large as
                    // the way from level to level they have to be, which is long in the towers of a storm. All of a
                    // ball go by its own height: each level for itself would cut them off halfway up.
#if defined(QUENCH_CLOUD_SOLID)
                    const float least = max(f.least, 1.7 * cloud.drift.z * heapSpacing(heart + stands));
#else
                    const float least = 0.12;
#endif
                    if (greatest < least) continue;
                    // All over the head on top, around the others.
                    const bool head = b == 0;
                    // Those of a storm's tower are more, stand deeper in it and leave the pole of the head free: one
                    // right there would be a knob.
                    const int puffs = int(float(kHeapPuffs[s]) * (head ? 1.0 : 0.75) * (tower ? 1.1 : 0.75) + 0.5);
                    const float from0 = head ? (tower ? 0.9 : 1.0) : 0.8;
                    const float to0 = lerp(-0.15, -0.5, saturate((heart - foot) / step));
                    const float out0 = tower ? 0.8 * rr : rr;
                    // Its own for each ball: a place that is far from the one below has not turned it on there.
                    float angle = g.z * 41.0 + v.x * 97.0;
                    for (int j = 0; j < puffs; ++j) {
                        const float3 q = heapHash(cell, life, 100 + 100 * i + 20 * b + j);
                        angle += 2.39996 + (q.x - 0.5) * 0.8;
                        const float y = lerp(from0, to0, (float(j) + 0.15 + 0.7 * q.y) / float(puffs));
                        const float o = sqrt(max(1.0 - y * y, 0.0));
                        // Left out on a tower, a small one would leave a pit: it is made as large as the least.
                        const float own = greatest * lerp(0.525, 1.0, q.z * q.z);
                        const float small = tower ? max(own, least) : own;
                        if (small < least) continue;
                        // Those that are hardly larger lie deeper in the ball: at their full height they would come and
                        // go with a jump as the cloud grows.
                        const float deeper = small * saturate(1.0 - ((tower ? greatest : own) / least - 1.0) * 3.3);
                        const float apart = out0 - deeper;
                        const float2 on = from - float2(cos(angle), sin(angle)) * (o * apart);
#if defined(QUENCH_CLOUD_SOLID)
                        const float joint = (tower ? 0.8 : 0.26) * small;
#else
                        const float joint = (tower ? 0.6 : 0.26) * small;
#endif
#if defined(QUENCH_CLOUD_SOLID)
                        heapAdd(f, small - length(float3(on.x, (high - heart) * low - y * apart, on.y)), joint);
#else
                        heapAdd(f, on, small, small / low, heart + stands + y * apart / low, joint, stage,
                                o / max(y, 0.3));
#endif
                    }
                }
            }
        }
    }
}

#if defined(QUENCH_CLOUD_SOLID)
// A level of the heaps in three dimensions, of the near solid, of the wide one or of the middle of that: how far inside
// their surface a place is (km), down to -kHeapFar.
float cloud_heap_solid_fs(FullscreenOut vin) : SV_Target0 {
    const bool wide = cloud.noise.y > 0.5;
    const float per = wide ? cloud.heapSolid.y : cloud.heapSolid.x;
    float2 at = (cloud.noise.y > 1.5 ? cloud.noise.zw + vin.uv * QUENCH_CLOUD_SOLID_MIDDLE : vin.uv) / per;
    at += round((cloud.heaps.xy - at) * per) / per;
    const float up = heapHeight((cloud.noise.x + 0.5) / QUENCH_CLOUD_SOLID_LEVELS) * cloud.heapSolid.z;
    HeapField f;
    f.up = up * 0.001;
    f.inside = -kHeapFar;
    f.fold = cloudFold(at, up);
    f.least = wide ? 0.1 : 0.03;
    f.grand = 0.0;
    f.age = 0.0;
    f.swelling = 0.0;
    const float2 stood = cloudStood(at, up);
    heapsAt(stood, f);
    [branch] if (cloud.drift.z > 0.0) {
        const float shut = smoothstep(0.12, 0.5, cloudColumn(stood + cloud.air.xy, 0.002).x);
        [branch] if (shut > 0.0) {
            const float high = stormBank(stood) + f.swelling / (1.0 + 0.6 * f.swelling);
            heapAdd(f, max((high - f.up) * 0.9 - 2.0 * (1.0 - shut), -kHeapFar), 0.7);
        }
    }
    const float grand = saturate(f.grand / 0.7);
    // Its base: the height at which the rising air condenses. It is no floor: it hangs lower here and there, and is
    // torn (cloudDensity). Its rim is round.
    const float3 rags = float3(at / 2300.0, 0.37 + 0.05 * cloud.shape.z);
    const float hung = cloudDeviations(shapeTex.SampleLevel(shapeSampler, rags, 0.0).b);
    const float lift = 0.001 * grand * clamp(14.0 * (1.6 + hung), -20.0, 80.0);
    const float under = f.up - lift;
    const float soft = 0.09 * lerp(0.3, 1.0, grand);
    const float e = max(soft - abs(under - f.inside), 0.0) / soft;
    return max(min(under, f.inside) - e * e * soft * 0.25, -kHeapFar);
}
#else
float4 cloud_heaps_fs(FullscreenOut vin) : SV_Target0 {
    float2 at = vin.uv / cloud.heaps.z;
    at += round((cloud.heaps.xy - at) * cloud.heaps.z) / cloud.heaps.z;
    HeapField f;
    f.sum = float3(-kHeapClear, 0.0, kHeapClear);
    f.age = 0.0;
    f.swelling = 0.0;
    heapsAt(at, f);
    [branch] if (cloud.drift.z > 0.0) {
        const float shut = smoothstep(0.12, 0.5, cloudColumn(at + cloud.air.xy, 0.002).x);
        [branch] if (shut > 0.0) {
            const float high = stormBank(at) + f.swelling / (1.0 + 0.6 * f.swelling);
            const float2 slope =
                float2(stormBank(at + float2(150.0, 0.0)), stormBank(at + float2(0.0, 150.0))) - stormBank(at);
            heapJoin(f.sum, f.age, float3(high * shut - kHeapClear * (1.0 - shut), length(slope) / 0.15, -0.15), 0.8,
                     0.0);
            f.age *= 1.0 - shut;
        }
    }
    return float4(f.sum.x, 1.0 / sqrt(1.0 + f.sum.y * f.sum.y), f.age, f.sum.z);
}
#endif

#endif

// ---------------------------------------------------------------- the volumetric clouds

#if defined(QUENCH_CLOUD_VOLUME)

// The flank of a cloud that the detail cuts into, in deviations of the shape: about 300 m from the outline to where
// nothing reaches any more. One unit of CloudBody::profile is as long as that many deviations are on average.
static const float kCloudFlank = 0.85;
static const float kCloudUnit = 240.0; // m

// The clouds' large shapes at a place.
struct CloudBody {
    float low;       // the height over the cloud's own base (m), negative under it
    float profile;   // <= 0 outside, QUENCH_CLOUD_CUT on the outline the weather map asks for, 1 where no cut reaches;
                     // a unit is about kCloudUnit metres (on a heap)
    float gap;       // the clear air that can be crossed from here without passing a cloud by (m)
    float cut;       // how deep the air cuts in here (cloudCut; the mean before cloudDensity)
    float cover;     // the share of the sky the weather map asks for here
    float heaped;    // 0 a deck .. 1 heaps
    float ht;        // height in its own cloud, 0 base .. 1 the top of the tallest of its type
    float thickness; // of a cloud of its type, base to top (m)
    float over;      // the cloud above the place (m, negative over the surface), before a deck's relief (cloudAbove)
    float under;     // the cloud below it (m)
    float level;     // how level the heap's surface is there: 1 a top .. 0 an upright flank
    float solid;     // 1 where the heaps are there in three dimensions (cloudSolid) .. 0 where only from above
    float size;      // of the turret here and of its cloud, by its height (km): it carries billows to match
    float loose;     // 1 under a heap, half on an upright flank, 0 on its tops: how little a billow there is tied to it
    float broad;     // a deck's widest swells, in deviations
    float age;       // 0 growing (hard billows) .. 1 dissolving (thin wisps)
    float rain;      // the weather map's precipitation
    float column;    // the cloud from its underside to its top over this place (m)
    float reach;     // how far the billows of the turret here move its outline, in units of the profile
    float calm;      // the share of that by the base
    float torn;      // 0 round billows .. 1 torn wisps: by the base, on scraps and on a dissolving cloud
    float2 relief;   // how far they stand out of the mean outline (x) and how deep the creases go (y): beyond, cloudCut
                     // need not be asked
    float wisp;      // the torn vapour at a surface: below 0 more of it, over 0 less (cloudCut)
    float grain;     // the smaller billows on these: below 0 on one, over 0 between two (cloudFiner)
    float swell;     // the bulges large enough to be lit each for itself: below 0 on one, over 0 between two (cloudCut)
    float3 air;      // the noises' coordinates (m, moving with the wind)
};

// Half a texel of the noise either way, another at every step along the view (marchClouds): at a grazing angle the
// noise's texels would show as fine ribs.
static float3 g_cloudShift = float3(0.0, 0.0, 0.0);
// Whether the smaller billows of a storm's towers are read beyond 16 km: not on the way to the sun.
static float g_cloudAfar = 1.0;
// How far inside a cloud the camera is: 0 at its surface and outside .. 1 where nothing else is to be seen.
static float g_cloudWithin = 0.0;

// How much rarer cloud is at a height of its own (0 base .. 1 top) than where it is widest, in deviations of a deck's
// shape: x under its flat base, y the flanks' lean toward the top and its cap.
float2 cloudRise(float ht, float type) {
    const float under = 1.0 - saturate(ht / byType(type, 0.32, 0.06, 0.03, 0.025));
    const float start = byType(type, 0.45, 0.5, 0.6, 0.82);
    const float cap = saturate((ht - start) / (1.0 - start));
    return float2(under * under * byType(type, 1.8, 3.0, 3.0, 3.0),
                  ht * byType(type, 0.0, 1.9, 1.7, 0.5) + cap * cap * byType(type, 2.6, 3.0, 3.2, 3.6));
}

static const float kCloudRags = 45.0; // how far under it rags of cloud hang (m)

// The cover on the weather map from which on the gaps between the heaps fill up (cloudBody's `full`). The heaps hold
// the streets of a warm sea already; on the way through the clouds they count from here on, and in a deck.
float cloudCloses() { return lerp(0.52, 0.33, cloud.drift.z); }

// The heaps from above at a place in the air (cloud_heaps_fs).
float4 cloudHeap(float2 air) { return heapTex.SampleLevel(heapSampler, air * cloud.heaps.z, 0.0); }

// The heaps in three dimensions at a place in the air and a height over the clouds' base (m): x: how far inside their
// surface it is (m), y: how much that counts, 1 .. 0 by the wide solid's edge. A solid that is not drawn yet does not
// count (CloudRenderer::drawHeaps).
float2 cloudSolid(float2 air, float up) {
    const float2 off = abs(air - cloud.heaps.xy);
    const float far = max(off.x, off.y);
    const float near = cloud.heapSolid.w * (1.0 - smoothstep(0.34, QUENCH_CLOUD_SOLID_EDGE, far * cloud.heapSolid.x));
    const float wide =
        (1.0 - near) * cloud.heaps.w * (1.0 - smoothstep(0.36, QUENCH_CLOUD_SOLID_EDGE, far * cloud.heapSolid.y));
    const float share = near + wide;
    [branch] if (share <= 0.0) return float2(0.0, 0.0);
    const float edge = 0.5 / QUENCH_CLOUD_SOLID_LEVELS;
    const float level = clamp(heapLevel(up / cloud.heapSolid.z), edge, 1.0 - edge);
    float inside = 0.0;
    [branch] if (wide > 0.0)
        inside = wide * heapSolidWideTex.SampleLevel(heapSolidWideSampler, float3(air * cloud.heapSolid.y, level), 0.0);
    [branch] if (near > 0.0)
        inside += near * heapSolidTex.SampleLevel(heapSolidSampler, float3(air * cloud.heapSolid.x, level), 0.0);
    return float2(inside / share * 1000.0 - max(up - cloud.heapSolid.z, 0.0), share);
}

// The body of the clouds at a place whose column (cloudColumn) is `w`.
CloudBody cloudBody(float2 xz, float alt, float4 w) {
    CloudBody b;
    b.profile = -4.0;
    b.gap = 600.0;
    b.cut = QUENCH_CLOUD_CUT;
    b.cover = 0.0;
    b.heaped = 1.0;
    b.ht = 0.0;
    b.thickness = 1.0;
    b.over = 0.0;
    b.under = 0.0;
    b.level = 1.0;
    b.solid = 0.0;
    b.size = 1.0;
    b.loose = 0.0;
    b.broad = 0.0;
    b.age = 0.0;
    b.rain = 0.0;
    b.wisp = 0.0;
    b.grain = 0.0;
    b.swell = 0.0;
    b.reach = 1.0;
    b.calm = 1.0;
    b.torn = 0.0;
    b.relief = float2(0.5, 0.62);
    b.column = 1000.0;
    b.low = 0.0;
    b.air = float3(0.0, 0.0, 0.0);
    const float base = cloud.layer.x;
    if (alt < base || alt > cloud.params.w) return b;
    const float type = w.y;
    // The air's coordinates.
    const float2 pa = float2(xz.x - cloud.air.x, xz.y - cloud.air.y);
    // Over the cloud's own base; negative under it, where only rags hang.
    const float over = alt - base - w.w;
    if (over < -kCloudRags) {
        b.gap = max(-over - kCloudRags, 15.0);
        return b;
    }
    const float up = max(over, 0.0);
    b.low = over;
    b.thickness = max(cloudTopOf(type) - base, 1.0);
    b.ht = up / b.thickness;
    b.under = min(up, b.thickness);
    b.rain = w.z;
    b.heaped = smoothstep(0.08, 0.26, type);
    b.cover = w.x;
    b.air = float3(pa.x, alt, pa.y);

    // A heap: how far inside its surface the place is (m).
    [branch] if (b.heaped > 0.0) {
        const float2 found = cloudSolid(pa, up);
        // Far from all of them there is nothing more to ask.
        [branch] if (found.y >= 1.0 && found.x < -150.0 && b.heaped >= 1.0 &&
                     (b.cover <= 0.55 || cloud.drift.z > 0.0)) {
            b.gap = -0.8 * (found.x + 80.0);
            return b;
        }
        float2 stood = cloudStood(pa, up);
        // The map knows a tower from above alone: drawn out from there it would be a pillar with smooth sides. The air
        // folds it into heads that lie over each other, as they do in the solids.
        [branch] if (cloud.drift.z > 0.0 && found.y < 1.0 && up > 900.0)
            stood += cloudFold(pa * 0.75, up * 0.75).xy * (170.0 * (1.0 - found.y) * smoothstep(900.0, 2000.0, up));
        const float4 heap = cloudHeap(stood);
        float top = heap.r;
        float level = heap.g;
        const float full = smoothstep(lerp(0.86, 0.3, cloud.drift.z), lerp(1.0, 0.85, cloud.drift.z), b.cover);
        float among = -600.0; // how far inside the bank between the heaps (m)
        [branch] if (b.cover > 0.8 && cloud.drift.z <= 0.0) {
            // Under a sky that closes the gaps between the heaps fill up, all but the widest, with a low bank, and the
            // heads of the heaps stand out of it. In a storm it has its own (stormBank).
            const float most = b.thickness * 0.001;
            float high = cloudStature(type) * lerp(0.8, 0.4, smoothstep(0.4, 0.7, type)) *
                         (1.0 - saturate(-heap.r * 0.55));
            high /= sqrt(1.0 + high * high / (most * most));
            // It ends where the cover does: with a slope, by which the way to its surface is measured. By its height
            // alone the end would be an upright wall, and the billows would hardly mark it.
            const float2 there = stood + cloud.air.xy;
            const float3 shut =
                smoothstep(0.86, 1.0,
                           float3(cloudWeather(there, 0.0).x, cloudWeather(there + float2(250.0, 0.0), 0.0).x,
                                  cloudWeather(there + float2(0.0, 250.0), 0.0).x));
            const float bank = lerp(-1.5, high, shut.x);
            const float2 rise = (shut.yz - shut.x) * ((high + 1.5) / 0.25);
            const float slope = min(rsqrt(1.0 + dot(rise, rise)), 0.85);
            const float h = saturate(0.5 + 0.5 * (heap.r - bank) / 0.4);
            top = lerp(bank, heap.r, h) + 0.4 * h * (1.0 - h);
            level = lerp(slope, heap.g, h);
            among = min((bank * 1000.0 - up) * slope, up);
        }
        const float above = top * 1000.0 - up;
        // The higher, the greater the turrets and their billows.
        b.size = max(0.06 + 0.55 * max(top, up * 0.001), full);
        float way = above * level;
        [flatten] if (above < 0.0) {
            // From outside the way to a round top is that to a ball. By the slope alone, which is right for a plane,
            // the billows would raise the rim of a turret above its middle: into horns.
            const float ball = 70.0 * b.size;
            const float off = above / ball;
            way = ball * (1.0 - sqrt(1.0 - 2.0 * level * off + off * off));
        }
        // Up to some 25 km from the camera the heaps are there in three dimensions, with round heads on all their
        // sides.
        const float solid = found.y;
        const float joint = saturate(1.0 - abs(found.x - among) / 250.0);
        const float body = max(found.x, among) + 62.0 * joint * joint;
        b.solid = solid;
        // Its underside. In the middle that is the height at which the rising air condenses: level. Toward the rim, and
        // under the thermals that lean out, it is round like the rest.
        float hang = heap.a * 1000.0;
        [flatten] if (hang > 0.0) {
            // The feet of its thermals are one base: what lies open between them under much cloud is filled up, or the
            // cloud would stand on legs. What hangs out farther keeps an underside of its own.
            const float thick = top * 1000.0 - hang;
            const float open = saturate(hang / max(1.5 * thick, 1.0));
            hang *= lerp(1.0, open * open, smoothstep(220.0, 540.0, thick));
        }
        const float worn = saturate(heap.b);
        const float lifted = 110.0 * worn * worn + 35.0 * smoothstep(0.5, 1.6, top);
        // Its rim is round: the air that cuts the flanks back takes the edge of the base with it.
        const float girth = min(b.size, 0.5);
        // The billows are as high as round ones of their width (cloudCut reads finer ones on a small cloud). Higher
        // ones would be fingers on its top, and come off it as balls.
        const float reach = lerp(1.0, 0.85 * lerp(0.8, 1.0, smoothstep(0.15, 0.6, b.size)), solid) *
                            lerp(1.35, 2.4, smoothstep(0.20, 0.55, b.size) * (1.0 - solid)) *
                            smoothstep(-0.03, 0.2, b.size);
        const float rim = 1.0 - saturate((way - 38.0 * reach) / (80.0 + 320.0 * girth));
        const float bottom = max(hang * (1.0 - full), lifted) + 240.0 * girth * rim * rim;
        const float early = 60.0 * saturate(b.size * 1.5 - 0.5);
        // Under it a metre of height counts as several, or as its slope has it where it is round.
        const float drawn =
            lerp(1.2 + 1.44 * reach, max(level, 0.4), smoothstep(-70.0 - early, 30.0 - early, hang) * (1.0 - full));
        const float lower = (over - bottom) * drawn;
        // The underside carries billows of its own: read at the upper surface they would be drawn out into upright
        // folds.
        const float beneath = smoothstep(-80.0, 40.0, way - lower);
        b.loose = lerp(max(beneath, 0.55 * (1.0 - smoothstep(0.3, 0.7, level))) * (1.0 - full),
                       1.0 - smoothstep(40.0, 220.0, up), solid);
        const float wide = 90.0 + 90.0 * saturate(b.size * 2.0);
        const float round = max(wide - abs(way - lower), 0.0);
        const float inside = lerp(min(way, lower) - round * round * (0.25 / wide), body, solid);
        // The billows stand out of the map's outline, and the creases between them are shallow. Carved out of it
        // instead, round tops would wear down to points.
        const float swelled = 0.12 * reach;
        b.profile = inside / kCloudUnit + QUENCH_CLOUD_CUT + swelled;
        // Toward its base a cloud's billows are less: the base is level, and the lower flanks are calm and soft. A
        // small cloud has them whole from lower down. The valleys in the bank of a storm are calm: with billows of one
        // size all over it from above it would be a field of cobbles.
        const float calm =
            lerp(0.8, 1.0, smoothstep(40.0 * min(b.size, 0.7), 40.0 + 320.0 * min(b.size, 0.7), up)) *
            lerp(1.0, lerp(0.25, 1.0, smoothstep(0.0, 0.85, top - kStormBankMean)),
                 lerp(0.75, 1.0, solid) * cloud.drift.z);
        b.age = saturate(heap.b) * lerp(0.85, 0.35, smoothstep(0.3, 1.0, b.size));
        b.torn = saturate(max(max(1.0 - up / 170.0, 1.0 - smoothstep(0.06, 0.32, b.size)) * 0.7, 1.7 * b.age - 0.4));
        const float2 most = lerp(float2(lerp(0.42, 0.30, solid), 0.30), float2(0.46, 0.69), b.torn);
        b.relief = lerp(b.relief, (most * reach + float2(0.11, 0.17)) * calm + float2(0.0, 0.7), b.heaped);
        b.reach = lerp(1.0, reach, b.heaped);
        b.calm = lerp(1.0, calm, b.heaped);
        // Half of the way to the surface over this place: a thinner turret may stand nearer beside it, and a longer
        // stride leaps over it in some rays and not in others. Then it falls apart into white scraps.
        b.gap = max((QUENCH_CLOUD_CUT - b.relief.x - b.profile) * kCloudUnit * lerp(0.5, 0.85, solid), 0.0) /
                (lower < way && solid < 0.5 ? max(drawn, 1.0) : 1.0);
        b.column = lerp(max(top * 1000.0 - bottom, 0.0), max(top * 1000.0, up + max(body, 0.0)), solid);
        // The map's slopes are too coarse for the round heads of the solid: high up they are taken for tops.
        level = lerp(level, lerp(0.35, 1.0, smoothstep(0.2, 0.8, up / max(b.column, 150.0))), solid);
        b.over = above + swelled * kCloudUnit / max(level, 0.3);
        b.under = max(up - lerp(bottom, 60.0, solid), 0.0);
        b.level = max(level, 0.3);
    }
    [branch] if (b.heaped < 1.0 && b.cover > 0.002) {
        // A deck: the shapes rise slowly (it boils as it evolves) and lean a little.
        const float3 q = float3(pa.x + cloud.air.z * up * 0.15,
                                (alt - cloud.shape.z * 1500.0) * byType(type, 0.8, 0.62, 0.7, 0.8),
                                pa.y + cloud.air.w * up * 0.15) * cloud.shape.x;
        const float4 n = shapeTex.SampleLevel(shapeSampler, q, 0.0);
        // It breaks into closed cells rather than into heaps.
        float z = cloudDeviations(lerp(n.r, n.g, 0.55 * saturate(1.0 - type * 4.0)));
        const float2 rise = cloudRise(min(b.ht, 1.0), type);
        // From a cover of 0.8 on the gaps close (an overcast deck has no holes). A closed deck ends where the noise has
        // it, in swells of a kilometre and more with small waves on them. Cut off at one height it would be a white
        // floor. No swell goes down to the base: that would be a crack.
        const float whole = smoothstep(0.8, 1.0, b.cover) * saturate(1.0 - type * 5.0);
        z = lerp(z, z / (1.0 + 0.5 * abs(z)), whole);
        const float high = max(b.ht - 0.9, 0.0);
        const float swells = 5.0 * max(b.ht - 0.02 - 0.06 * cloudDeviations(n.b), 0.0) + 400.0 * high * high;
        const float need = cloudQuantile(b.cover) - 1.4 * smoothstep(0.8, 1.0, b.cover) + lerp(rise.y, swells, whole) +
                           (b.ht < 1.0 ? 0.0 : 100.0);
        b.relief = lerp(b.relief, float2(0.6, 0.8), whole * (1.0 - b.heaped));
        const float inner = (z - need) / kCloudFlank + QUENCH_CLOUD_CUT;
        b.broad = cloudDeviations(n.b);
        b.profile = lerp(inner - rise.x / kCloudFlank, b.profile, b.heaped);
        b.gap = lerp(max(-inner, 0.0) * 200.0, b.gap, b.heaped);
        // Going up from here the cloud ends where its flanks have leaned in this far.
        const float over = min(1.0 - saturate(b.ht),
                               max(z - need, 0.0) / max(lerp(byType(type, 0.3, 1.9, 1.7, 0.6), 5.0, whole), 0.3)) *
                           b.thickness;
        b.over = lerp(over, b.over, b.heaped);
        b.age = lerp(smoothstep(0.5, 1.9, b.broad) * saturate(1.6 - 1.8 * b.cover), b.age, b.heaped);
    }
    return b;
}

// The cloud above a place in a deck. Dry rolls have thin, bright seams. In rain the light comes
// through broad banks of different depths with smaller, softer variations under them.
float cloudAbove(CloudBody b) {
    const float deck = saturate((1.0 - b.heaped) * 1.25);
    [branch] if (deck <= 0.0) return max(b.over, 0.0);
    const float2 wind = cloud.air.zw;
    const float2 r = float2(dot(b.air.xz, wind), dot(b.air.xz, float2(-wind.y, wind.x)) * 0.72) +
                     b.broad * float2(310.0, -240.0);
    const float wet = cloudWetDeck(b.cover, b.heaped, b.rain);
    const float3 bank = shapeTex.SampleLevel(shapeSampler, float3(r / 15500.0, 0.21), 0.0).rgb;
    const float3 low = shapeTex.SampleLevel(shapeSampler, float3(r.yx / 5900.0 + 0.43, 0.64), 0.0).rgb;
    const float large = cloudDeviations(lerp(bank.g, bank.b, wet));
    const float small = cloudDeviations(lerp(low.g, low.r, wet));
    const float relief = lerp(0.52 * large + 0.26 * small + 0.40 * b.broad,
                              0.39 * large + 0.16 * small + 0.14 * b.broad, wet);
    return max(b.over, 0.0) * lerp(1.0, clamp(exp2(relief * 1.15), 0.28, 3.2), deck);
}

// How deep under a heap's surface its vapour is thin (m): on a top that grows, and on its flanks and underneath.
float cloudVeil(CloudBody b) {
    return lerp(85.0, 52.0, saturate(b.level * 1.6 - 0.5) * (1.0 - 0.8 * b.age) * (1.0 - b.loose)) *
           lerp(0.4, 1.0, smoothstep(0.1, 0.6, b.size)) * (1.0 + 0.9 * cloud.drift.z);
}

// The finer readings of the noise on a cut (cloudCut) at the noise's place `q`: smaller billows on the larger ones, and
// close by wisps of a few metres. They count only near the surface: farther in or out than they can reach, all is cloud
// or clear air whatever they say. `skin` is the depth over which the density grows, `small` the smaller billows'
// height, `large` the coarser reading there.
float cloudFiner(inout CloudBody b, float3 q, float cut, float skin, float small, float torn, float3 large, float grand,
                 float distance) {
    const float into = b.profile - QUENCH_CLOUD_CUT;
    small *= 1.0 - smoothstep(6000.0, 16000.0, distance);
    // Whole at the surface, they fade out toward the limits: ended at once they would draw a second outline inside it.
    const float near = (0.3 * small + 0.5 * skin - abs(into - cut - 0.5 * skin)) / max(0.3 * small, 1e-4);
    [branch] if (small <= 0.0 || near <= 0.0) return cut;
    // The larger billows bend the smaller ones and draw them out, and a third of them is torn: round ones of one size
    // would cover a heap like popcorn.
    const float4 m = detailTex.SampleLevel(detailSampler, q * 4.3 + 0.19 + g_cloudShift + 0.5 * b.heaped * large, 0.0) -
                     QUENCH_CLOUD_CUT;
    const float turned = clamp(lerp(lerp(m.r, m.b, grand), m.g, max(torn, 0.35 * b.heaped)), -0.3, 0.3);
    cut += turned * small * min(near, 1.0);
    b.grain = turned * min(near, 1.0) * saturate(small * 4.0) * lerp(0.4, 1.0, smoothstep(3000.0, 8000.0, distance));
    b.wisp += 0.6 * m.g * min(near, 1.0);
    const float close = min((0.06 + 0.5 * skin - abs(into - cut - 0.5 * skin)) / 0.06, 1.0) *
                        (1.0 - smoothstep(600.0, 2400.0, distance));
    [branch] if (close <= 0.0 || b.heaped <= 0.0) return cut;
    const float w = detailTex.SampleLevel(detailSampler, q * 13.3 + 0.41 + g_cloudShift, 0.0).g - QUENCH_CLOUD_CUT;
    b.wisp += 0.5 * w * close;
    return cut + 0.08 * clamp(w, -0.3, 0.3) * b.heaped * close;
}

// How deep the air has cut into the cloud's flank here: round billows with creases between them on a growing cloud,
// torn wisps under its base, on scraps and all over a dissolving one.
float cloudCut(inout CloudBody b, float distance) {
    const float tau = cloud.shape.z;
    const float3 q = (b.air + float3(tau * 400.0, -tau * 1100.0, -tau * 300.0)) *
                     (cloud.shape.y * lerp(1.1, 0.55, cloud.drift.z));
    const float4 n = detailTex.SampleLevel(detailSampler, q + g_cloudShift, 0.0) - QUENCH_CLOUD_CUT;
    // Torn cloud ends in points where the noise's cells meet. A great cloud would carry them as horns.
    const float rags = n.g < 0.0 ? n.g / (1.0 - n.g / 0.12) : n.g;
    const float low = saturate(1.0 - b.ht * b.thickness / 170.0);
    const float skin = lerp(0.15 + 1.2 * saturate(2.0 * b.age + low), 0.5 * cloudVeil(b) / kCloudUnit, b.heaped);
    b.wisp = n.g;
    const float heap = smoothstep(0.8, 1.0, b.heaped); // how much of the cut is a heap's
    float cut = 0.0;
    [branch] if (heap < 1.0) {
        // A deck, or half of one.
        const float great = b.heaped * smoothstep(0.20, 0.55, b.size);
        const float torn = saturate(lerp(max(low * 0.7, b.age), max(low * 0.7, 1.7 * b.age - 0.4), b.heaped));
        const float lumps = lerp(n.r, n.b, great);
        cut = lerp(lumps, lerp(n.g, rags, b.heaped), torn) * b.reach * lerp(1.3, 0.7, b.heaped);
        b.swell = cut * b.heaped;
        const float far = smoothstep(24000.0, 50000.0, distance);
        // The top of a closed deck: broad waves, few small ones.
        const float upper = smoothstep(0.35, 0.65, b.ht) * smoothstep(0.8, 1.0, b.cover) * (1.0 - b.heaped);
        [branch] if (far + upper > 0.0) {
            const float hills =
                detailTex.SampleLevel(detailSampler, q * 0.37 + float3(0.31, 0.07, 0.55), 0.0).r - QUENCH_CLOUD_CUT;
            cut = lerp(cut, 0.4 * cut + 1.5 * hills, upper);
            b.swell += upper * 0.8 * cut;
            [branch] if (far > 0.0) {
                const float large =
                    detailTex.SampleLevel(detailSampler, q * 0.21 + float3(0.71, 0.43, 0.13), 0.0).r - QUENCH_CLOUD_CUT;
                cut = lerp(cut, 0.8 * hills + large, far);
            }
        }
        cut *= b.calm;
        cut = cloudFiner(b, q, cut, skin, lerp(lerp(0.8, 0.3, upper), 0.54 * b.reach * b.calm, b.heaped), torn, n.gbr,
                         0.0, distance);
    }
    // Great heaps stand on puffs of half a kilometre with smaller ones on them, small ones and decks have finer ones.
    // Torn by the base, on scraps and on a dissolving cloud.
    [branch] if (heap > 0.0) {
        const float3 deck = float3(cut, b.swell, b.wisp);
        b.wisp = n.g;
        // In three dimensions the smaller billows sit on larger ones, which are calm between them: all alike and
        // everywhere they would make a rock of it.
        const float lumps = lerp(lerp(n.r, n.b, smoothstep(0.20, 0.55, b.size)),
                                 0.6 * n.b + n.r * lerp(1.0, 0.4, smoothstep(-0.12, 0.12, n.b)), b.solid);
        cut = lerp(max(lumps, lerp(-1.0, -0.3, b.solid)), rags, b.torn) * b.reach;
        // The billows of a storm are twice as large, and with these alone its towers would be as smooth as melting
        // snow. The bank between them needs less of the smaller ones, and towers close by do too: there they would be
        // berries.
        const float afar = smoothstep(3000.0, 8000.0, distance);
        const float turret = g_cloudAfar * smoothstep(1.0, 1.5, b.size);
        const float reaches = lerp(1.0 - smoothstep(6000.0, 16000.0, distance),
                                   1.0 - smoothstep(20000.0, 45000.0, distance), turret);
        [branch] if (cloud.drift.z > 0.0 && reaches > 0.0) {
            const float4 m =
                detailTex.SampleLevel(detailSampler, q * 3.1 + 0.27 + g_cloudShift, 0.0) - QUENCH_CLOUD_CUT;
            cut += lerp(turret, 1.0, b.solid) * b.reach *
                   clamp(0.6 * m.b + m.r * lerp(1.0, 0.4, smoothstep(-0.12, 0.12, m.b)), -0.3, 0.3) *
                   lerp(1.0, lerp(0.45, 0.4, smoothstep(0.9, 1.4, b.size)), afar) *
                   reaches;
        }
        const float little = b.solid * (1.0 - smoothstep(0.18, 0.36, b.size));
        [branch] if (little > 0.0 && distance < 16000.0) {
            // They are nearly as large as a small cloud itself and would leave it a ball: finer ones tear it.
            const float4 m =
                detailTex.SampleLevel(detailSampler, q * 2.3 + 0.61 + g_cloudShift, 0.0) - QUENCH_CLOUD_CUT;
            cut = lerp(cut, 0.6 * cut + 1.2 * b.reach * clamp(0.5 * (m.r + m.g), -0.3, 0.3),
                       little * (1.0 - smoothstep(9000.0, 16000.0, distance)));
        }
        [branch] if (distance > 45000.0) {
            // Far away, where these are too small to draw, turrets the size of a hill, or a tower on the horizon would
            // be a smooth block.
            const float hills =
                detailTex.SampleLevel(detailSampler, q * 0.37 + float3(0.31, 0.07, 0.55), 0.0).r - QUENCH_CLOUD_CUT;
            cut = lerp(cut, 2.2 * hills * saturate(0.2 + b.size), smoothstep(45000.0, 80000.0, distance));
        }
        // Where creases of both sizes meet, a tower would have a pit, and where crests do, a flat face at the end of
        // their reach (cloudDensity).
        cut /= 1.0 + max(cut, 0.0) * cloud.drift.z * 0.8;
        const float crest = max(-cut - 0.2, 0.0) * cloud.drift.z;
        cut += crest - crest / (1.0 + crest * 4.0);
        // The bulges are large enough to be lit each for itself.
        b.swell = cut > 0.0 ? cut / (1.0 + cut / 0.3) : cut;
        b.over -= heap * b.swell * (kCloudUnit / b.level);
        // The air carves in as much as the billows stand out. Held back all round, they would leave the map's outline
        // as smooth as clay. Only underneath and on upright flanks, where they cannot be read at the surface, they are:
        // their tips would come out of it by themselves, and lit by the sun before the shade behind them they look like
        // pebbles.
        if (cut < 0.0) cut *= 1.0 - 0.5 * b.loose;
        // Round billows with shallow creases between them.
        cut *= b.calm * (cut > 0.0 ? lerp(0.54, 1.0, b.torn) : 1.0);
        const float grand = smoothstep(0.6, 1.4, b.size);
        const float small = lerp(lerp(0.2, 0.28, b.solid), lerp(0.35, 0.6, cloud.drift.z * afar), grand) * b.calm;
        cut = cloudFiner(b, q, cut, skin, small, b.torn, n.gbr, grand, distance);
        cut = lerp(deck.x, cut, heap);
        b.swell = lerp(deck.y, b.swell, heap);
        b.wisp = lerp(deck.z, b.wisp, heap);
    }
    return QUENCH_CLOUD_CUT + cut;
}

// The density (0..1) of a body. `distance` from the camera (m); without `detail` the cloud as its mean outline has it.
// Notes the cut and the clear air that can be crossed from here in the body.
float cloudDensity(inout CloudBody b, bool detail, float distance) {
    if (b.profile <= QUENCH_CLOUD_CUT - b.relief.x) return 0.0;
    float d = 1.0;
    [branch] if (b.profile < QUENCH_CLOUD_CUT + b.relief.y) {
        if (detail) b.cut = cloudCut(b, distance);
        const float into = b.profile - b.cut;
        b.gap = max(b.gap, into * lerp(-75.0, -130.0, b.solid));
        if (into <= 0.0) return 0.0;
        // From the surface to full density within some 40 m on a growing cloud, over the whole flank on a dissolving
        // one. Harder edges make a stone of it.
        const float low = b.heaped * (1.0 - saturate(b.ht * b.thickness / 130.0));
        // Hard on the tops that grow, softer on the flanks, soft all over a cloud that dissolves, and by the base,
        // where a metre of height counts as three and more.
        const float crisp =
            lerp(4.8,
                 lerp(5.9, 10.8, saturate(b.level * 1.6 - 0.5)) * lerp(1.9, 1.0, smoothstep(0.15, 0.6, b.size)) *
                     lerp(0.6, 0.4, smoothstep(0.3, 1.2, b.size)),
                 b.heaped);
        const float sharp = detail ? lerp(lerp(crisp, 1.8, b.age), 1.8, 0.9 * low) : 1.56;
        const float skin = lerp(1.0, 0.7, b.age);
        const float flesh = lerp(9.0, 1.1, b.age) * lerp(1.9, 1.0, saturate(b.size * 3.0));
        d = saturate(into * sharp) * lerp(1.0, lerp(skin, 1.0, saturate(into * flesh)), b.heaped);
        // The vapour of a heap thins out toward its surface (cloudVeil), and the air has torn it there: it ends in
        // wisps and lets light through.
        [branch] if (b.heaped > 0.0 && (detail || b.solid > 0.0)) {
            const float deep = into * kCloudUnit;
            const float shown = saturate(deep / cloudVeil(b));
            const float torn = 0.5 * (1.0 - shown) * saturate(0.5 + 2.2 * b.wisp);
            const float left = saturate((shown - torn) / (1.0 - torn));
            d = lerp(d, left * lerp(0.6, 1.0, saturate(deep / (1.6 * cloudVeil(b)))), b.heaped);
        }
        // What stands out farthest is thinner, and at the end of the billows' reach (relief) nothing is left of it: cut
        // off there it would have a flat face.
        const float past = b.profile - QUENCH_CLOUD_CUT;
        d *= lerp(1.0,
                  lerp(lerp(0.6, 0.9, b.solid) - 0.35 * b.loose, 1.0, saturate(1.0 + past / (0.3 * b.reach))) *
                      saturate((past + b.relief.x) * 6.0),
                  b.heaped);
    }
    // A scrap of cloud a hundred metres high holds little water: one looks through it. As dense as a heap it would be a
    // crumb, white and solid before the shaded cloud behind it.
    d *= lerp(1.0,
              lerp(lerp(0.12, 1.0, smoothstep(30.0, 350.0, b.column * b.level)),
                   lerp(0.3, 1.0, smoothstep(20.0, 260.0, b.column)), b.solid),
              b.heaped);
    // The air mixes into a small cloud from all sides and dries it: it holds a third of the water of a great one. In
    // the shade before a bright sky it is a wisp then and no dark ball.
    d *= lerp(1.0, lerp(0.35, 1.0, smoothstep(0.12, 0.7, b.size)), b.solid);
    // Droplets grow as the air rises: thinner at the base, but who has come fifty metres into it sees the ground no
    // more. Its billows hang down unevenly, and it begins with nothing: seen from its own height an even base is a cut.
    // Over a shower it is looser still: the rain has washed the level edge away, and shreds hang into it.
    const float rains = cloud.march.w > 0.1 ? (1.0 - cloud.drift.z) * saturate(b.rain * 1.6) : 0.0;
    const float hangs = lerp(200.0, 380.0, rains) * (b.swell + 0.28);
    const float wet = lerp(lerp(0.65 * b.heaped, 1.0, saturate(b.ht * b.thickness / 160.0)),
                           pow(saturate((b.low + kCloudRags - hangs) / lerp(150.0, 430.0, rains)), 1.2), b.solid);
    return d * wet * (1.0 - 0.6 * b.age);
}

// The way to the sun from a point in the clouds. The first steps are as fine as the billows, whose lit and shaded sides
// are what a cloud looks like; each is several times the last, and all reach about 1.4 km. Each is read at `jitter` of
// its length, so the frames average what lies along the way. A step of hundreds of metres reads one place for all its
// length, a cloud or none, and the light at the sample would be all or nothing from frame to frame (grain that the
// accumulation does not take out). Such a step reads the clouds with wide edges instead, as blurred over its length,
// and takes what it reads for the share of its length that is in a cloud: it lets through 1 - share, the mean of all
// and nothing, whatever the order of scattering. Where the last step is in a cloud, the cloud is taken to go on from
// there up to its top the same way: under a deck and a low sun the way out is tens of kilometres long, and the steps
// alone would let the sun's colour through to the bases.
struct SunWay {
    float depth;   // the optical depth over the short steps
    float through; // the share of the light that the long steps let through
    float metres;  // the cloud on the whole way (m at full density)
    float body;    // the optical depth of the whole way through the clouds' bodies, without the billows on them
};

// `swell` is the bulge that the sample is on (CloudBody::swell), `firm` how sharp the edges of the bodies on the way
// are.
SunWay cloudSunWay(float2 xz, float alt, float4 column, float3 sun, int steps, float jitter, bool detail,
                   float distance, float swell, float firm) {
    const float sigma = cloud.shape.w;
    SunWay w;
    w.depth = 0.0;
    w.through = 1.0;
    w.metres = 0.0;
    w.body = 0.0;
    float way = 0.0;
    float stride = cloud.offset.w;
    float grow = cloud.offset.z;
    // Far away the march's own steps are longer than the first two of these: four take their place, over the same way.
    // The change is spread over kilometres, by the frames.
    if (steps > 4 && distance * (0.8 + 0.4 * jitter) > 13000.0) {
        steps = 4;
        stride = 28.0;
        grow = 3.272;
    }
    float mid = 0.0;
    float d = 0.0;
    float up = 0.0;
    bool last = false; // the last step was read from the solid alone
    CloudBody b;
    for (int i = 0; i < steps; ++i) {
        // Hundreds of metres long, a step is in a cloud or beside it. Read anywhere along its length it would be all or
        // nothing from frame to frame: grain, like sand over the shaded flanks.
        mid = way + stride * (i < 3 ? jitter : 0.35 + 0.3 * jitter);
        const float2 at = xz + sun.xz * mid;
        const float bulge = swell * (1.0 - smoothstep(100.0, 500.0, mid));
        // The short steps stay under the sample's own weather.
        if (stride >= 400.0) column = cloudColumn(at, cloudCloses());
        // Past the billows only the heaps' body counts, and that is all in the solid.
        [branch] if (i >= 2 && column.y > 0.26 && (column.x <= 0.55 || cloud.drift.z > 0.0)) {
            up = alt + sun.y * mid - cloud.layer.x - column.w;
            const float2 found = up > 0.0 ? cloudSolid(at - cloud.air.xy, up) : float2(-600.0, 1.0);
            [branch] if (found.y >= 1.0) {
                const float into = found.x / kCloudUnit + 0.17 - bulge;
                const float share = clamp(420.0 / stride, 0.45, 2.6);
                d = saturate(0.34 + into * min(share, 2.0));
                w.through *= 1.0 - d * (1.0 - exp(-sigma * stride));
                w.body +=
                    saturate((stride < 90.0 ? 0.3 : 0.5) + (into + bulge) * min(share, firm)) *
                    lerp(0.5, 1.0, saturate(up / 260.0)) * (sigma * stride);
                w.metres += d * stride;
                way += stride;
                stride *= grow;
                last = true;
                continue;
            }
        }
        last = false;
        b = cloudBody(at, alt + sun.y * mid, column);
        // The billows count on the first two steps alone: what they shade farther on, scattered light fills.
        const bool fine = detail && i < 2;
        // The longer steps do not read the bulges. The one that the sample is on goes with them, or the light would
        // come through a hill or miss one.
        if (!fine) b.profile -= bulge;
        [branch] if (stride < 190.0) {
            g_cloudAfar = 0.0;
            d = cloudDensity(b, fine, max(distance, 17000.0));
            g_cloudAfar = 1.0;
            w.depth += d * sigma * stride;
        } else {
            d = saturate(lerp(0.5, 0.34, b.heaped) +
                         (b.profile - QUENCH_CLOUD_CUT) * clamp(420.0 / stride, 0.45, 2.0)) *
                (b.heaped > 0.0 || b.profile > 0.001 ? 1.0 : 0.0);
            w.through *= 1.0 - d * (1.0 - exp(-sigma * stride));
        }
        w.body += saturate((stride < 90.0 ? 0.3 : 0.5) +
                           (b.profile - (fine ? b.swell : -bulge) - QUENCH_CLOUD_CUT) *
                               clamp(420.0 / stride, min(0.45, firm), firm)) *
                  lerp(0.5, 1.0, saturate(b.ht * b.thickness / 260.0)) * (sigma * stride);
        w.metres += d * stride;
        way += stride;
        stride *= grow;
    }
    float above = 0.0;
    [branch] if (d > 0.0) {
        const float over =
            last ? cloudHeap(cloudStood(xz + sun.xz * mid - cloud.air.xy, up)).r * 1000.0 - up : cloudAbove(b);
        above = max(over - sun.y * (way - mid), 0.0) / max(sun.y, 0.05);
    }
    w.through *= 1.0 - d * (1.0 - exp(-sigma * above));
    w.metres += d * above;
    w.body += d * above * sigma;
    return w;
}

// The share of the light falling on one side of a cloud that is left, as diffuse light, at an optical depth tau
// into it: droplets absorb nothing and scatter mostly forward, so light is lost only by turning back, slowly (the
// two-stream solution of a layer that scatters without loss, 1 / (1 + (1 - g) tau 3/4) with g near 0.85, here a
// little steeper: a stratus deck of optical depth 8 passes a third, as the ground's light under a closed cover
// assumes, a cumulonimbus a tenth).
float cloudDiffuse(float tau) { return 1.0 / (1.0 + QUENCH_CLOUD_DIFFUSE * tau); }

// The light a cloud sample scatters toward the camera (per unit of extinction), in the scene's units (what a white
// surface would send back), and in `more` the light that has turned many times in a heap (marchClouds weighs it).
//
// A heap. The light that has turned once knows every billow: it gives the bright rims toward the sun, and little else.
// All the other light has lost its way within a hundred metres or two. It comes out of the cloud's body, by how much of
// that lies toward the sun, and lights a crease between two billows as much as the billows: with each of them lit and
// shaded for itself, and the creases dark, a cloud looks like a rock. Small clouds let much of the light go through
// their sides and are greyer than great ones. The sky's light and the ground's fill the rest between them: together
// they are always one, since the droplets take nothing, more of the sky's near the top and more of the ground's near
// the base. The numbers come from published phase functions of droplets and from a small path tracer; the light that
// turned a few times and many times was then set by photographs of cumulus from the ground and from the air
// (docs/weather.md).
//
// A deck. The first orders of the sun's light through the octaves of multiple scattering. The light that has gone
// deeper comes down through all of the deck, and its base is as bright as the light it lets through to the ground
// (Clouds.cpp has the same numbers). Heaps that close over the sky pass their light on in the same way. After sunset
// the sky is as bright near the horizon as overhead, so its light comes from the sides as well: every cloud is one soft
// dark body.
float3 cloudScatter(CloudBody b, float density, float2 xz, float alt, float4 column, CloudLobes lobes, int lightSteps,
                    float jitter, bool detail, float distance, out float3 more) {
    more = float3(0.0, 0.0, 0.0);
    const float dusk = cloudDusk(alt);
    const float perMetre = lerp(QUENCH_CLOUD_DEPTH, QUENCH_CLOUD_DEPTH_HEAPED, b.heaped * (1.0 - 0.5 * dusk));
    const float closed = smoothstep(0.5, 0.95, b.cover);
    // The folds under a deck: what hangs lower has more cloud above it than the hollows between.
    float fold = 1.0;
    [branch] if (detail && closed * (1.0 - b.heaped) > 0.0) {
        const float wet = cloudWetDeck(b.cover, b.heaped, b.rain);
        float3 p = b.air * cloud.shape.y * float3(0.62, 0.4, 0.62);
        float hang = 0.0;
        [branch] if (wet < 1.0) {
            const float2 rolls = QUENCH_CLOUD_CUT - detailTex.SampleLevel(detailSampler, p, 0.0).bg;
            hang = 0.75 * rolls.x + 0.35 * rolls.y;
        }
        // The wisps read as long streaks overhead. Keep them on the far banks and let
        // smaller, rounder folds show nearby. Slanted slices avoid a visible repeat.
        // Blend the readings so neither the camera nor the weather slides the folds.
        [branch] if (wet > 0.0) {
            const float farBank = smoothstep(3350.0, 6200.0, distance);
            float folds = 0.0;
            [branch] if (farBank < 1.0) {
                float3 q = p * float3(2.83, 0.72, 2.83);
                q.y += dot(q.xz, float2(0.37, -0.53));
                const float2 body = shapeTex.SampleLevel(shapeSampler, q, 0.0).br;
                folds = 0.057 * cloudDeviations(lerp(body.x, body.y, 0.45));
            }
            p.y += dot(p.xz, float2(0.37, -0.53)) + 0.12 * b.broad;
            const float2 wisps = QUENCH_CLOUD_CUT - detailTex.SampleLevel(detailSampler, p, 0.0).rg;
            hang = lerp(hang, lerp(folds, 0.14 * wisps.x + 0.22 * wisps.y, 0.2 + 0.8 * farBank), wet);
        }
        fold = exp2(3.4 * hang * closed * (1.0 - b.heaped) * (1.0 - smoothstep(9000.0, 30000.0, distance)));
    }
    const float above = cloudAbove(b);
    const float below = b.under;
    // What rains is deeper than the layer it is drawn in, but not at its top.
    const float rains = QUENCH_CLOUD_DEPTH_RAIN * b.rain * smoothstep(0.0, 500.0, above);
    const float over = min(above * perMetre * fold * (1.0 + rains), QUENCH_CLOUD_DEEPEST);
    const float under = min(below * perMetre, QUENCH_CLOUD_DEEPEST);
    const float down = cloudDiffuse(over);
    // The cloud under and over the place in units of the way on which light forgets where it came from: some 80 m.
    const float whole = kHeapReal * (1.0 + QUENCH_CLOUD_DEPTH_RAIN * b.rain);
    const float turn = 0.118 * cloud.shape.w * whole;
    const float u = turn * below;
    const float v = turn * above;
    // A heap is lit as a heap in a full sky too: its tops and flanks have the sky before them. Only to the bases of
    // heaps that have closed over each other the light comes down as through a deck.
    const float deep = (1.0 - smoothstep(150.0, 600.0, below)) * smoothstep(200.0, 600.0, above);
    const float shut = deep * lerp(smoothstep(0.8, 1.0, b.cover), closed, cloud.drift.z);
    const float heap = b.heaped * (1.0 - dusk) * (1.0 - shut * cloud.drift.z);
    // Over the bank of a storm it is that white sheet that lights the towers from below.
    const float3 ground =
        lerp(cloud.ambientBottom.rgb, cloud.ambientTop.rgb * 0.7 + cloud.sunDeep.rgb * (cloud.sunDeep.w * 0.24),
             cloud.drift.z * smoothstep(0.0, 900.0, alt - cloud.layer.x));
    // Farther inside a heap than the eye reaches from without, the light has come from all around and mixed: the shade
    // is blue on a flank alone. In the bank of a storm little of it is left there.
    float inner = b.heaped * smoothstep(110.0, 300.0, (b.profile - QUENCH_CLOUD_CUT) * kCloudUnit) *
                        (1.0 - smoothstep(300.0, 1500.0, distance));
    // So it has around a camera in the cloud: a grey fog, and no deep blue.
    inner = max(inner, b.heaped * g_cloudWithin * (1.0 - smoothstep(300.0, 1500.0, distance)));

    // Light that has turned often leaves the blue of the sky in the shade of a cloud. With the sun low the sky is
    // brightest in a wide band over the horizon, which has little blue in it and shines on the flanks. At night the
    // light has all the blue already that it is to have.
    const float moon = quenchFrame.sunGlow.w;
    const float evening = (1.0 - moon) * (1.0 - smoothstep(0.1, 0.42, quenchFrame.sunDir.y));
    const float3 keeps =
        lerp(float3(0.57, 0.80, 1.17), float3(0.80, 0.86, 0.96), max(0.8 * evening, moon)) * (1.0 + 0.5 * evening);

    // The sky's light and the ground's.
    float3 S = float3(0.0, 0.0, 0.0);
    [branch] if (heap > 0.0) {
        // Together always one: droplets take nothing, and a hollow is as bright as a bulge.
        const float top = 0.5 + 0.34 * (u - v) / (u + v + 3.4);
        float told = 1.0 - lerp(0.2, 0.3, cloud.drift.z) * clamp(b.swell, -0.5, 0.8);
        [branch] if (cloud.drift.z > 0.0 && b.solid > 0.0) {
            // The towers of a storm show their billows in the shade too: the crests and what faces up are brighter.
            const float2 air = xz - cloud.air.xy;
            const float up = alt - cloud.layer.x - column.w;
            const float faces = clamp((cloudSolid(air, up).x - cloudSolid(air, up + 180.0).x) / 180.0, -1.0, 1.0);
            told *= (1.0 - 0.8 * lerp(1.0, 0.4, evening) * b.grain) * (1.0 + 0.15 * b.solid * (faces - 0.3));
        }
        S = (cloud.ambientTop.rgb * (top * lerp(1.0, down, shut)) + ground * (1.0 - top)) * (heap * told) * keeps;
        S = lerp(S, dot(S, float3(0.2126, 0.7152, 0.0722)) * lerp(1.0, down, cloud.drift.z) * float3(0.94, 0.99, 1.08),
                 inner);
        // Over the bank of a storm all the white around that lies in the sun lights the shade: by day a shadow is pale
        // and nearly grey there. With blue ones the bank would be snow.
        S = lerp(S, dot(S, float3(0.2126, 0.7152, 0.0722)) * float3(0.96, 1.0, 1.06),
                 0.42 * cloud.drift.z * (1.0 - evening) * (1.0 - moon));
        S += cloud.sunDeep.rgb *
             (cloud.sunDeep.w * kInvPi * 0.23 * heap * cloud.drift.z * smoothstep(300.0, 1500.0, alt - cloud.layer.x));
    }
    [branch] if (heap < 1.0) {
        const float seen = 1.0 - 0.3 * clamp(b.swell, -0.5, 0.8);
        const float open = 1.0 - 0.5 * (1.0 - dusk) * saturate((b.profile - 0.12) * 1.15);
        const float dome = lerp(down, 0.25 + 0.42 * down, dusk);
        // The sky over a cloud is a deeper blue than the mean of the dome, which holds the pale horizon. What comes
        // down through a closed deck by day has mixed with the sun's light. With the sun low, or by the moon, it keeps
        // the colour of the sky: a grey one in the hollows of the deck would be brown between blue waves.
        const float light = dot(cloud.ambientTop.rgb, float3(0.2126, 0.7152, 0.0722));
        const float3 deep = light * lerp(float3(0.40, 0.95, 2.27), float3(0.90, 0.97, 1.10), cloud.noise.w);
        const float mixed = closed * (1.0 - dusk) * (1.0 - down);
        const float3 come = lerp(light * float3(0.93, 0.96, 1.0), cloud.ambientTop.rgb, max(evening, moon));
        const float3 blue = lerp(lerp(cloud.ambientTop.rgb, deep, 0.4 * (1.0 - moon)), come, mixed) * 0.9;
        S += (blue * (dome * seen * lerp(open, 1.0, closed * saturate(over * 0.12))) +
              (cloud.ambientBottom.rgb + blue * (0.45 * lerp(1.0, down, mixed))) * (0.4 * cloudDiffuse(under) * open)) *
             (1.0 - heap);
    }
    S *= 1.0 + 0.7 * inner * (1.0 - cloud.drift.z);
    more = S * b.heaped;
    S *= 1.0 - b.heaped;
    [branch] if (cloud.sun.w > 0.0) {
        SunWay way;
        way.depth = 60.0;
        way.through = 0.0;
        way.metres = 1000.0;
        way.body = 60.0;
        // Deep under the top of a closed deck none of the sun's light arrives straight: there is nothing to follow.
        const float grazes = quenchFrame.sunDir.y + sqrt(2.0 * max(alt, 0.0) / cloud.layer.w);
        const float3 sun = cloudSunlight(alt);
        // A low sun shines out of a wide glow: the shades of the billows are softer.
        const float low = 1.0 - smoothstep(0.03, 0.3, grazes);
        [branch] if (b.heaped > 0.0 || closed < 0.99 || above < 120.0 + 260.0 * quenchFrame.sunDir.y)
            way = cloudSunWay(xz, alt, column, quenchFrame.sunDir.xyz, lightSteps, jitter, detail, distance, b.swell,
                              lerp(1.2, 0.7, low));
        // From the top of a deck comes back what has gone into its depth.
        const float shown = closed * (1.0 - b.heaped) * saturate(1.5 * u - 0.5 * v);
        const float deck = cloud.sunDeep.w * kInvPi * down * max(1.0 - exp(-0.5 * over), 0.8 * shown);
        // What has gone through a cloud's depth has mixed with the sky's light on the way.
        const float3 deckLight =
            cloud.sunDeep.rgb * lerp(float3(0.74, 0.93, 1.24), float3(1.0, 1.0, 1.0), saturate(deck * 8.0));
        [branch] if (b.heaped > 0.0) {
            const float3 white = sun * (kInvPi * 1.6);
            const float3 stained =
                lerp(float3(1.0, 1.0, 1.0), float3(0.74, 0.93, 1.24),
                     0.8 * (1.0 - moon) * (1.0 - 0.8 * inner) * (1.0 - 1.0 / (1.0 + 0.135 * way.body * whole)));
            // Small clouds let light out through their sides. So does the last of any cloud under its surface, and more
            // of it in a hollow than on a bulge.
            const float size = (u + v) / (u + v + 5.0) * ((13.0 + 5.0) / 22.0);
            const float shell =
                saturate(0.53 + 0.69 * lerp(1.0, lerp(2.4, 1.0, smoothstep(0.1, 0.6, b.size)), b.solid) *
                                    (b.profile - QUENCH_CLOUD_CUT - 0.8 * b.swell));
            // Light goes round a thin body as well as through it: what is narrower than some 50 m hardly shades light
            // that has turned a few times, or the hollows between two billows would be small dark pits. A low sun's
            // light comes from the side, and no such way is short.
            const float thin = 1.0 - low;
            const float body = way.body * way.body * whole / (way.body + 2.0 * thin + 0.001);
            const float round = way.body * way.body * whole / (way.body + 3.0 * thin + 0.001);
            // The long steps let a little through where the bodies close the way.
            S += white * (b.heaped * lobes.first * lerp(1.0, 0.6, low) *
                          min(exp(-way.depth) * way.through, exp(1.9 - way.body)));
            const float few =
                2.2 * lobes.few * exp(-0.075 * lerp(body, way.depth * whole * 2.0, lerp(0.25, 0.05, low)));
            const float many = 0.72 * lobes.many * size / (1.0 + 0.125 * round);
            more += (white * (shell * (few + many * stained * (1.0 - shut))) + deckLight * (deck * shut)) * b.heaped *
                    (1.0 - 0.9 * cloud.drift.z * lerp(1.0, 0.4, evening) * b.grain);
        }
        [branch] if (b.heaped < 1.0) {
            const float open = 1.0 - 0.5 * (1.0 - dusk) * saturate((b.profile - 0.12) * 1.15);
            float ms = 0.0;
            float a = 1.0;
            float k = 1.0;
            float e = 1.0;
            for (int i = 0; i < 4; ++i) {
                ms += a * cloudPhase(lobes.mu, k) * exp(-way.depth * e) * (i == 0 ? 0.7 : 1.0);
                a *= 0.66;
                e *= 0.36;
                k *= 0.5;
            }
            // Light that has not yet scattered toward the camera: the thin rims away from the sun are darker.
            const float powder = 1.0 - 0.45 * exp(-1.6 * (way.depth + density * 1.2));
            // Alone in the sky a cloud is lit through and through: a droplet turns light aside by a few degrees, so
            // hundreds of metres of cloud let a third of it pass (the two-stream solution, (2/3 + cos) / (4/3 + 0.15
            // tau)).
            const float metres = way.metres * 0.045;
            const float single = 0.2 * (1.0 - exp(-0.25 * metres)) / (1.0 + 0.12 * metres) * lerp(1.0, open, 0.35);
            const float3 singleLight =
                cloud.sunDeep.rgb * lerp(float3(0.74, 0.93, 1.24), float3(1.0, 1.0, 1.0), saturate(single * 9.0));
            // It has lost most of its hue there.
            const float3 toned = lerp(sun, cloud.sunDeep.rgb, shown);
            S += (toned *
                      (ms * way.through * lerp(powder, 1.0, saturate(lobes.mu * 0.5 + 0.5)) * QUENCH_CLOUD_SUN * 0.9) +
                  lerp(singleLight * single, deckLight * deck, closed)) *
                 (1.0 - b.heaped);
        }
    }
    return S;
}

// The ray's distances inside the cloud layer from the camera: (start, end); end <= start: none.
float2 cloudSegment(float3 dir) {
    const float y = quenchFrame.cameraPos.y;
    const float base = cloud.layer.x;
    const float top = cloud.params.w;
    const float2 inner = cloudSphere(y, dir, base);
    const float2 outer = cloudSphere(y, dir, top);
    float2 seg = float2(0.0, -1.0);
    if (y < base) {
        // Below the clouds: from the base to the top; rays below the horizon meet the ground first.
        if (dir.y < -0.01) return seg;
        seg = float2(inner.y, outer.y);
    } else if (y < top) {
        seg = float2(0.0, inner.x > 0.0 ? inner.x : outer.y);
    } else if (outer.x >= 0.0) {
        seg = float2(outer.x, inner.x > 0.0 ? inner.x : outer.y);
    }
    seg.x = max(seg.x, 0.0);
    seg.y = min(seg.y, seg.x + cloud.march.z);
    return seg;
}

// Altocumulus, by the weather map's cirrus amount: fields of small rounded heaps in rows, a few hundred metres thick,
// halfway up to the cirrus. The way through them behind the low clouds: premultiplied radiance and transmittance.
static const float kUpperThickness = 420.0;

float cloudUpperHeight() { return lerp(cloud.layer.x, cloud.layer.z, 0.42); }

// Their density at a place of the air (x along the wind, m) and a height in the layer (0..1); `field` says how far
// into a field the place is (<= 0 outside).
float cloudUpper(float2 q, float h, float field, bool detail) {
    // Small heaps leaning downwind, in rows that bend.
    const float3 a = float3(q.x + h * 130.0, h * 420.0, q.y);
    const float cells = cloudDeviations(shapeTex.SampleLevel(shapeSampler, a * float3(1.0, 0.8, 0.78) / 1750.0, 0.0).g);
    const float rows =
        cloudDeviations(shapeTex.SampleLevel(shapeSampler, a.xzy * float3(1.0, 0.24, 1.0) / 4700.0 + 0.61, 0.0).r);
    const float up = 2.0 * h - 0.7;
    // Toward the edge of a field its heaps thin out into the sky. Shrunk alone, they would end as crumbs strewn around
    // it.
    float body = max(field, -0.1) + 0.30 * cells + 0.26 * rows - 0.36 - (up > 0.0 ? 0.55 : 1.3) * up * up;
    [branch] if (detail && body > -0.25)
        body -= (detailTex.SampleLevel(detailSampler, a / 760.0, 0.0).g - QUENCH_CLOUD_CUT) * 0.6;
    return saturate(body * 1.6) * smoothstep(-0.38, 0.2, field);
}

float4 marchUpper(float3 dir, float jitter, float lightJitter, out float reach) {
    const float4 none = float4(0.0, 0.0, 0.0, 1.0);
    const float height = cloudUpperHeight();
    const float eye = quenchFrame.cameraPos.y;
    reach = 0.0;
    if (dir.y <= 0.012 || eye > height) return none;
    const float t0 = cloudSphere(eye, dir, height).y;
    const float t1 = cloudSphere(eye, dir, height + kUpperThickness).y;
    if (t0 <= 0.0 || t0 > 90000.0) return none;
    reach = t0;
    const float2 xz0 = quenchFrame.cameraPos.xz + dir.xz * (0.5 * (t0 + t1));
    const float amount = cloudWeather(xz0, 1.0).w;
    const float cover = smoothstep(0.3, 1.0, amount) * 0.42;
    if (cover < 0.01) return none;
    const float2 wind = cloud.air.zw;
    const float2 side = float2(-wind.y, wind.x);
    // Where the fields are: tens of kilometres across. Toward their edges the heaps shrink and stand farther apart.
    const float2 air0 = cloudAirXz(xz0) * 0.93;
    const float2 q0 = float2(dot(air0, wind), dot(air0, side));
    const float wide = cloudDeviations(shapeTex.SampleLevel(shapeSampler, float3(q0 / 71000.0, 0.37), 0.0).r);
    const float mid = cloudDeviations(shapeTex.SampleLevel(shapeSampler, float3(q0.yx / 23000.0, 0.83), 0.0).b);
    const float field = min((wide * 0.82 + mid * 0.5 - cloudQuantile(cover)) * 0.44, 0.5);
    if (field < -0.38) return none;
    const int steps = 10;
    const float dt = (t1 - t0) / float(steps);
    const float3 sun = quenchFrame.sunDir.xyz;
    const float mu = dot(dir, sun);
    const float sigma = 0.017;
    const float3 sunWay = float3(dot(sun.xz, wind), max(sun.y, 0.06), dot(sun.xz, side));
    const float3 light = cloudSunlight(height);
    const float first = cloudPhase(mu, 1.0) + 0.66 * cloudPhase(mu, 0.5) + 0.44 * cloudPhase(mu, 0.25);
    float T = 1.0;
    float3 L = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < steps && T > 0.02; ++i) {
        const float t = t0 + dt * (float(i) + jitter);
        const float h = (float(i) + jitter) / float(steps);
        const float2 air = cloudAirXz(quenchFrame.cameraPos.xz + dir.xz * t) * 0.93;
        const float2 q = float2(dot(air, wind), dot(air, side));
        const float d = cloudUpper(q, h, field, true);
        if (d <= 0.004) continue;
        // Two steps toward the sun, a heap's radius and across it.
        float od = 0.0;
        for (int k = 0; k < 2; ++k) {
            const float s = (k == 0 ? 55.0 : 190.0) * (0.5 + lightJitter);
            const float up = h + sunWay.y * s / kUpperThickness;
            if (up < 1.0) od += cloudUpper(q + sunWay.xz * s, up, field, false) * (k == 0 ? 90.0 : 230.0);
        }
        od *= sigma;
        const float lit = first * (exp(-od) + 0.55 * exp(-od * 0.3)) * QUENCH_CLOUD_SUN * 0.72;
        const float down = cloudDiffuse((1.0 - h) * d * kUpperThickness * 0.03);
        const float3 S = light * (lit + 0.075 * cloudDiffuse(od * 3.0)) + cloud.ambientTop.rgb * (0.35 + 0.65 * down);
        const float Tr = exp(-d * sigma * dt);
        L += T * (1.0 - Tr) * S;
        T *= Tr;
    }
    const float edge = cloudEdgeFade(xz0) * smoothstep(0.012, 0.05, dir.y);
    const float4 result = cloudAerial(L, T, t0, dir);
    return float4(result.rgb * edge, lerp(1.0, result.a, edge));
}

// The row of the march's fine steps: short ones where the camera is in the vapour itself, then `finest` metres long,
// and from `finest` / `rate` on a constant share of the distance. x: the step at a distance (m), y: its length there.
static const float kFirstSteps = 12.0; // the short ones, over the first 140 m
static const float kFirstStep = 0.25;  // the first of all, in lengths of `finest`
float2 cloudRow(float t, float finest, float rate) {
    const float grows = finest * (1.0 - kFirstStep) / kFirstSteps;
    const float first = finest * kFirstStep;
    const float extra = 0.5 * kFirstSteps * (1.0 - kFirstStep);
    if (t < 0.5 * kFirstSteps * (first + finest)) {
        const float length = sqrt(first * first + 2.0 * grows * t);
        return float2((length - first) / grows, length);
    }
    return float2(extra + (t * rate < finest ? t / finest : (1.0 + log(t * rate / finest)) / rate),
                  max(finest, t * rate));
}

// The distance (m) of a step of the row.
float cloudRowAt(float step, float finest, float rate) {
    if (step < kFirstSteps) return finest * step * (kFirstStep + 0.5 * step * (1.0 - kFirstStep) / kFirstSteps);
    step -= 0.5 * kFirstSteps * (1.0 - kFirstStep);
    return step * rate < 1.0 ? step * finest : finest / rate * exp(step * rate - 1.0);
}

// The places of a cloud that the ray has left stand together for what it took from the ray, `weight`: the last `own` of
// all `found`, or `place` if it has none yet.
void cloudPlaced(inout float4 places, inout float4 parts, inout int found, int own, float place, float weight) {
    if (own > 0) {
        const float4 its = float4(1.0, own > 1 ? 1.0 : 0.0, own > 2 ? 1.0 : 0.0, own > 3 ? 1.0 : 0.0);
        parts *= lerp(float4(1.0, 1.0, 1.0, 1.0), weight / max(dot(parts, its), 1e-4), its);
    } else if (found < 4) {
        places = float4(place, places.xyz);
        parts = float4(weight, parts.xyz);
        ++found;
    } else {
        parts.x += weight;
    }
}

// Marches the clouds along a view ray: premultiplied radiance and transmittance, without the high clouds behind them.
// `where` says where along the ray they are, by the light each step takes out of the ray: x the mean distance (km), y
// the deviation about it (km; a step's share spread evenly over its length), z the weight (1 - transmittance). The
// scene's surfaces take the share of the clouds in front of them from it (quenchCloudsFront). `steady` is what the
// reprojection follows, a mean distance (km) times its weight and the weight: the vapour around the camera hardly
// counts there. It has no shape of its own, and behind it stand clouds that have one: with the picture following the
// vapour, it broke into streaks and squares on the way out of a cloud. Without `detail` the shapes keep their mean
// outline.
//
// Inside a cloud the steps are about as long as light gets there before it scatters, so near billows keep their shape,
// and a small constant share of the distance farther out (at 64 steps 0.56 %: 56 m at 10 km). Clear air is crossed in
// strides, as long as the shapes around say that nothing is near; where one lands in a cloud all the same, the march
// goes back over it and on in fine steps. The jitter moves the whole row along the ray, not each sample inside a cell
// that stays where it is: with fixed cells the light of the first sample inside a cloud depends on where the cloud's
// surface lies in its cell, which no number of frames averages out (fine lines like a map's contours over the clouds,
// each the shell of one step).
float4 marchClouds(float3 dir, float jitter, float lightJitter, int steps, int lightSteps, bool detail,
                   out float3 where, out float2 steady) {
    const float2 seg = cloudSegment(dir);
    float kPast;
    const float past = cloudPast(dir, kPast);
    where = float3(kPast, 3.0, past);
    steady = float2(kPast, 1.0) * past;
    if (seg.y <= seg.x)
        return cloudAerial(cloudTops(dot(dir, quenchFrame.sunDir.xyz)) * past, 1.0 - past, kPast * 1000.0, dir);
    // In relief, with few steps, the far ones are no longer than with 40, or towers on the horizon would be sliced.
    const float rate = 0.36 / max(float(steps), cloud.params.x);
    const float finest = 1200.0 / float(steps);
    const CloudLobes lobes = cloudLobes(dot(dir, quenchFrame.sunDir.xyz));
    const float sigma = cloud.shape.w;
    const float3 cam = quenchFrame.cameraPos.xyz;
    float T = 1.0;
    float3 L = float3(0.0, 0.0, 0.0);
    float3 many = float3(0.0, 0.0, 0.0); // the light that has turned many times in the heaps
    float depthSum = 0.0;
    float squareSum = 0.0;
    float weight = 0.0;
    steady = float2(0.0, 0.0);
    // The places from which the light is followed after the way, and how much of the picture each stands for. Followed
    // on the way itself, neighbouring rays, which run in step, would wait for each other at every step where one does
    // it. They stand where a cloud has taken so many thirds of the ray's light, and a part of a third that differs from
    // ray to ray. Each cloud with clear air before and behind it has one at least: the thin vapour around the camera
    // lies in the sun while the cloud behind it is in the shade, and rays that chose between the two would be specks.
    const float kPart = 1.0 / 3.0;
    float4 places = float4(0.0, 0.0, 0.0, 0.0);
    float4 parts = float4(0.0, 0.0, 0.0, 0.0);
    int found = 0;
    int own = 0;        // of these in the cloud that the ray is in
    float begun = 0.0;  // the weight before that cloud
    float left = 0.0;   // where the last step in a cloud ended (m)
    float place = 0.0;  // anywhere in the cloud, by how much each step has taken: for one so thin that it has none
    float ahead = kPart * frac(lightJitter * 7.31 + jitter); // the weight at the next place
    // From within the layer the first place is the camera's own, the same for all rays, as far as the row's first step.
    const bool within = seg.x <= 0.0;
    float t = within ? 0.0 : seg.x + jitter * max(finest * 4.0, seg.x * rate * 6.0);
    float slow = 0.0;  // up to here in fine steps: a stride has met a cloud there
    float strode = 0.0; // the length of the stride that led here (0: a fine step)
    // Few rays need so many: those that pass close by a great cloud. With fewer, what stands far behind it would end
    // before its outline.
    const int limit = 4 * steps + 16;
    // The fine steps stand in one row from the camera on (cloudRow). The jitter moves all of it. The strides end
    // anywhere, and the march falls in with the row again before a cloud: so the first step inside it lies anywhere
    // behind its surface, evenly over the frames. Where the strides close in on a surface all rays would otherwise
    // stand at one depth before it, and the steps' shells would be drawn as lines.
    const float closes = cloudCloses();
    for (int i = 0; i < limit; ++i) {
        // Nothing shows through the last fortieth; the cloud behind it is taken to go on as it is here (left open, a
        // hundredth of the sun's disc shone through a closed deck).
        if (T < 0.025) {
            T = 0.0;
            break;
        }
        if (t >= seg.y) break;
        // A ray that grazes many clouds takes longer steps in the end, or it would stop before the last ones.
        const float tired = 4.0 * saturate(float(i - steps) / float(steps));
        const float fine = cloudRow(t, finest, rate).y * (1.0 + tired);
        // A wisp close by fills much of the picture: rays that pass over it and rays that take it for thicker than it
        // is would be specks there. Farther out the frames even them out.
        const float afar = smoothstep(200.0, 1200.0, t);
        const float2 off = dir.xz * t;
        const float alt = cloudAltitude(dot(off, off), cam.y + dir.y * t);
        const float2 xz = cam.xz + off;
        // What is drawn thins out toward the map's edge and ends there (nothing is read past it).
        const float drawn = cloudEdgeFade(xz);
        if (drawn <= 0.0) break;
        // Read anew at every step: held over some, each new reading would be a step in the cloud's surface, a rib all
        // around it.
        const float4 column = cloudColumn(xz, closes);
        g_cloudShift =
            (frac(jitter * float3(1.0, 5.7, 11.3) + float(i) * float3(0.8191725, 0.6710436, 0.5497005)) - 0.5) / 128.0;
        CloudBody b = cloudBody(xz, alt, column);
        // What stands behind three quarters of the cloud needs none of its billows.
        const float d =
            drawn * cloudDensity(b, detail && (T > 0.25 || b.solid < 1.0), min(t / max(T, 0.15), max(t, 16000.0)));
        g_cloudShift = float3(0.0, 0.0, 0.0);
        if (within && i == 0) g_cloudWithin = smoothstep(5.0, 60.0, (b.profile - QUENCH_CLOUD_CUT) * kCloudUnit);
        [branch] if (d <= 0.002 || strode > 0.0) {
            float stride = 0.0;
            if (d <= 0.002) {
                const float least = lerp(1.0, 2.2, b.solid * afar) * fine;
                stride = t < slow ? fine : clamp(b.gap, least, max(least, 1000.0));
                // Down onto a deck, only a few hundred metres thick: not past its middle, or steep rays would leap over
                // it.
                if (b.ht >= 1.0 && b.heaped < 1.0 && dir.y < 0.0)
                    stride = min(stride, max((b.ht - 0.65) * b.thickness / -dir.y, fine));
                strode = stride > 1.5 * fine ? stride : 0.0;
            } else {
                // Back over the stride that has met a cloud.
                slow = t;
                t -= strode;
                strode = 0.0;
            }
            if (strode > 0.0) {
                t += stride;
            } else {
                // On to the row's next step.
                t = cloudRowAt(floor(cloudRow(t, finest, rate).x - jitter + 1.01 + tired) + jitter, finest, rate);
            }
            continue;
        }
        // Thinner cloud, longer steps.
        const float dt = within && i == 0 ? cloudRowAt(jitter, finest, rate)
                                          : clamp(0.7 / (sigma * d), fine, lerp(1.0, 3.0, afar) * fine);
        const float Tr = exp(-d * sigma * dt);
        const float absorbed = T * (1.0 - Tr);
        const float km = t * 0.001;
        const float stepKm = dt * 0.001;
        depthSum += km * absorbed;
        squareSum += (km * km + stepKm * stepKm / 12.0) * absorbed;
        [branch] if (weight - begun > 0.004 && t - left > 60.0 + 0.03 * t) {
            cloudPlaced(places, parts, found, own, place, weight - begun);
            begun = weight;
            own = 0;
            ahead = weight + kPart * frac(lightJitter * 7.31 + jitter);
        }
        weight += absorbed;
        left = t + dt;
        if (frac(lightJitter + float(i) * 0.618034) * (weight - begun) <= absorbed) place = t;
        [branch] if (weight > ahead && found < 4) {
            const float part = floor((weight - ahead) / kPart) + 1.0;
            ahead += kPart * part;
            places = float4(t, places.xyz);
            parts = float4(kPart * part, parts.xyz);
            ++found;
            ++own;
        }
        steady += float2(km, 1.0) * (absorbed * km * km / (km * km + 0.16));
        T *= Tr;
        t += dt;
    }
    if (weight > begun) cloudPlaced(places, parts, found, own, place, weight - begun);
    // The light.
    float sum = 0.0;
    float heaps = 0.0; // the share of them that stands in heaps
    for (int k = 0; k < 4; ++k) {
        if (parts.x <= 0.0) break;
        const float2 off = dir.xz * places.x;
        const float alt = cloudAltitude(dot(off, off), cam.y + dir.y * places.x);
        const float2 xz = cam.xz + off;
        const float4 column = cloudColumn(xz, 0.3);
        CloudBody b = cloudBody(xz, alt, column);
        const float d = cloudDensity(b, detail, places.x);
        float3 turned;
        L += parts.x * cloudScatter(b, d, xz, alt, column, lobes, lightSteps,
                                    0.15 + 0.7 * frac(lightJitter + 0.618034 * float(k + 1)), detail, places.x, turned);
        many += parts.x * turned;
        sum += parts.x;
        heaps += parts.x * b.heaped;
        places = places.yzwx;
        parts = float4(parts.yzw, 0.0);
    }
    if (sum > 0.0) {
        L *= (1.0 - T) / sum;
        many *= (1.0 - T) / sum;
        heaps /= sum;
    }
    [branch] if (past * T > 0.0) {
        const float rest = past * T;
        L += cloudTops(dot(dir, quenchFrame.sunDir.xyz)) * rest;
        depthSum += kPast * rest;
        squareSum += kPast * kPast * rest;
        weight += rest;
        steady += float2(kPast, 1.0) * rest;
        T -= rest;
    }
    const float mean = weight > 1e-4 ? depthSum / weight : seg.y * 0.001;
    const float deviation = weight > 1e-4 ? sqrt(max(squareSum / weight - mean * mean, 0.0)) : 0.0;
    // The droplets turn light by a few degrees each time. What comes through a thick cloud has been turned so often
    // that no outline is left in it: a fifth of the ray still draws what is behind, a twentieth is the cloud's own
    // light.
    const float straight = T * smoothstep(0.0, 0.22, T);
    const float all = (1.0 - straight) / max(1.0 - T, 1e-4);
    L *= all;
    many *= all;
    T = straight;
    // A closed deck far below passes into what stands for it past the map: its waves would be drawn as lines there.
    [branch] if (cloud.deck.w > 0.0 && heaps < 1.0 && mean > 20.0) {
        const float even = cloud.deck.w * (1.0 - heaps) * smoothstep(20.0, 42.0, mean) *
                           smoothstep(0.0, 400.0, cam.y - cloud.layer.x - 500.0);
        L = lerp(L, cloudTops(lobes.mu) * (1.0 - T), even);
    }
    // Where the ray sees through, light does not stay to turn many times: it leaves by the far side. What reaches the
    // camera from there has mostly come from behind and been turned a little. So a thin edge is a veil that has the
    // colour of what is behind it and lights up toward the sun alone: it draws no line around the cloud, neither white
    // nor grey. The thinnest shows it as it is. Farther in the outlines go first (above), and what is left is the
    // colour of the sky there, or of the sea. It ends slowly: with an edge of its own there would be a second outline
    // inside the first. Down in a storm the light comes from all around.
    float3 behind = float3(0.0, 0.0, 0.0);
    float held = 0.0;
    [branch] if (heaps > 0.0 && cloud.noise.w < 1.0) {
        const float veil = 0.85 * (1.0 - cloud.noise.w) * heaps * sqrt(T) * smoothstep(0.0, 0.45, T);
        const float shown = smoothstep(0.35, 0.95, T);
        many *= 1.0 - veil;
        T += (1.0 - T) * veil * shown;
        held = (1.0 - T) * veil * (1.0 - shown) / (1.0 - veil * shown);
        [branch] if (held > 0.002) {
            // It has the air of the whole way in it already. Take out what is laid over the clouds later (cloudsSeen).
            behind = cloudBehind(dir);
            [branch] if (quenchFrame.fogParams.x > 0.0) {
                const float4 air = cloudFog(dir, mean * 1000.0);
                behind = max(behind - air.rgb * air.a, 0.0) / max(1.0 - air.a, 0.05);
            }
        }
    }
    where = float3(mean, deviation, 1.0 - T);
    const float4 seen = cloudAerial(L + many, T + held, mean * 1000.0, dir);
    return float4(seen.rgb + behind * held, T);
}

#endif

#if defined(QUENCH_CLOUD_HIGH)
// The clouds of the upper air behind the others: altocumulus over cirrus. All thin enough to let the sun through,
// brightest around it. `reach` is their mean distance.
float4 cloudHigh(float3 dir, float pixel, float jitter, float lightJitter, int iceSteps, float share, out float reach) {
    float iceReach, sheetReach;
#if defined(QUENCH_CLOUD_VOLUME)
    const float4 sheet = marchUpper(dir, jitter, lightJitter, sheetReach);
#else
    const float4 sheet = marchSheet(dir, pixel, jitter, 5, sheetReach);
#endif
    float4 ice = float4(0.0, 0.0, 0.0, 1.0);
    iceReach = sheetReach;
    [branch] if (sheet.a > 0.01) ice = marchIce(dir, pixel, jitter, iceSteps, share, iceReach);
    const float near = 1.0 - sheet.a;
    const float far = sheet.a * (1.0 - ice.a);
    reach = near + far > 1e-4 ? (sheetReach * near + iceReach * far) / (near + far) : max(iceReach, sheetReach);
    return cloudOver(sheet, ice);
}

#endif

// ---------------------------------------------------------------- the 2D layer (the fallback)

#if defined(QUENCH_CLOUD_LAYER)

static const float kLayerHeight = 400.0; // above the cloud base

// The layer at a world xz under the weather map's coverage: x its density, y how thick the cloud is there, which grows
// from 0 at its edge to 1 in its middle more slowly: light knows that and not the edge, whose rim would be a bright
// line.
float2 layerDensity(float2 xz, float4 w) {
    if (w.x <= 0.002) return float2(0.0, 0.0);
    const float2 pa = cloudAirXz(xz);
    const float tau = cloud.shape.z;
    const float4 n = layerTex.SampleLevel(layerSampler, pa / 9000.0 + float2(tau * 0.05, 0.0), 0.0);
    const float4 m = layerTex.SampleLevel(layerSampler, pa / 2300.0 - float2(0.0, tau * 0.11), 0.0);
    // About normal with mean 0.486 and deviation 0.058 (measured over the tile), spread evenly over 0..1 like the
    // volume's shape: the share above 1 - coverage holds cloud; the fine Worley noise frays the edges.
    const float shape = n.r * 0.5 + n.g * 0.3 + m.g * 0.2;
    const float even = 1.0 / (1.0 + exp(-(shape - 0.486) * 29.2));
    const float inner = even - (1.0 - w.x) + 0.12 * smoothstep(0.8, 1.0, w.x) - (1.0 - m.a) * 0.075;
    // Through the gaps of a sky that is all but closed, and in a storm, more cloud shows, not the light over it all.
    const float veil = max(0.3 * smoothstep(0.75, 0.9, w.x), 0.5 * cloud.drift.z * smoothstep(0.2, 0.6, w.x));
    const float shallow = 1.0 - saturate(inner / max(w.x, 0.3));
    return max(float2(1.0 - exp(-4.5 * max(inner, 0.0)), 1.0 - shallow * shallow), veil);
}

// The layer along a view ray without the cirrus behind it, and its distance `t` (m; <= 0: the ray does not meet it).
float4 cloudLayerAlone(float3 dir, out float t) {
    // Seen from under the layer above the horizon; from over it (a camera flying over a sea of clouds) below it,
    // lit on its tops.
    const float height = cloud.layer.x + kLayerHeight;
    const bool over = quenchFrame.cameraPos.y > height;
    const float4 none = float4(0.0, 0.0, 0.0, 1.0);
    t = 0.0;
    if (over ? dir.y >= 0.0 : dir.y < 0.0) return none;
    float km;
    const float past = cloudPast(dir, km);
    const float mu = dot(dir, quenchFrame.sunDir.xyz);
    const float4 rest = past > 0.0 ? float4(cloudTops(mu) * past, 1.0 - past) : none;
    const float2 hit = cloudSphere(quenchFrame.cameraPos.y, dir, height);
    t = over ? hit.x : hit.y;
    if (t <= 0.0) {
        t = past > 0.0 ? 9e4 : 0.0;
        return rest;
    }
    const float2 xz = quenchFrame.cameraPos.xz + dir.xz * t;
    const float4 w = cloudWeather(xz, 0.0);
    // It thins out as a whole toward the edge of the map: with less and less coverage its rim broke into a ragged line
    // like a coast. A closed cover goes on past the map as an even grey.
    const float even = cloud.deck.w * smoothstep(20000.0, 50000.0, t);
    const float drawn = cloudEdgeFade(xz) * (1.0 - even);
    const float2 here = layerDensity(xz, w);
    const float d = here.x * drawn + QUENCH_CLOUD_LAYER_MEAN * even;
    if (d <= 0.002) return rest;
    const float thickness = byType(w.y, 300.0, 1200.0, 2500.0, 4000.0);
    // A cloud thickens from its edge: cut off at full depth it would be a piece of paper.
    const float whole = thickness * cloud.shape.w * 0.18;
    const float od = d * lerp(d, 1.0, smoothstep(0.1, 0.6, d)) * whole;
    const float thick = lerp(here.y, QUENCH_CLOUD_LAYER_MEAN, even) * whole;
    // One more reading toward the sun gives it relief: the sides that rise toward it are lit, the others shaded.
    float relief = 0.0;
    [branch] if (cloud.sun.w > 0.0) {
        const float2 sun = quenchFrame.sunDir.xz / max(length(quenchFrame.sunDir.xz), 0.15);
        relief = clamp((here.y - layerDensity(xz + sun * 260.0, w).y) * byType(w.y, 0.8, 2.6, 3.0, 2.0), -1.0, 1.0) *
                 (drawn * (1.0 - smoothstep(9000.0, 26000.0, t)));
    }
    const float T = exp(-od);
    // The base: the light the layer lets through from above (as the volume's clouds do) and the ground's.
    const float deep = 1.0 / (1.0 + QUENCH_CLOUD_DIFFUSE * thick * 2.4);
    float3 S =
        (cloud.ambientTop.rgb + cloud.sunDeep.rgb * (cloud.sunDeep.w * kInvPi * (1.0 - exp(-1.2 * thick)))) * deep +
        cloud.ambientBottom.rgb * 0.5;
    if (over) {
        S = cloudTops(mu);
    } else if (cloud.sun.w > 0.0) {
        const float lightOd = thick * lerp(1.6, 0.6, saturate(quenchFrame.sunDir.y * 2.0));
        S += cloud.sun.rgb * (cloudPhase(mu, 1.0) * exp(-lightOd * 0.5) + 0.06 * exp(-lightOd * 0.08)) *
             QUENCH_CLOUD_SUN;
    }
    S *= 1.0 + relief * (over ? 0.32 : 0.22);
    S = lerp(S, cloud.deck.rgb, over ? 0.0 : even);
    return cloudOver(cloudAerial(S * (1.0 - T), T, t, dir), rest);
}

#if defined(QUENCH_CLOUD_HIGH)
// `distance` is the layer's (m), `high` the share of what the clouds take that is the high clouds'.
float4 cloudLayer(float3 dir, float pixel, out float distance, out float high) {
    const float4 layer = cloudLayerAlone(dir, distance);
    float reach;
    const float4 all = cloudOver(layer, cloudHigh(dir, pixel, 0.5, 0.5, 10, 1.0, reach));
    high = saturate((layer.a - all.a) / max(1.0 - all.a, 1e-3));
    return all;
}
#endif

#endif

// ---------------------------------------------------------------- cloud shadows

// The transmittance of the cloud layer above a point of the map's plane along the sun's direction, and at what
// height those clouds are: g their mean height and b its deviation (km, by their optical depth), both times
// 1 - transmittance so that texels blend by it. A surface above the plane takes the share of them that is above it
// (quenchCloudShadow in quench/Clouds.hlsli): a summit over the clouds stands in the sun.
#if defined(QUENCH_ENTRY_cloud_shadow_fs) || defined(QUENCH_ENTRY_cloud_shadow_layer_fs)
float4 cloudShadowTexel(float2 uv) {
    // The texel's point on the map's plane (y = shadowMap.w); only the clouds above it count.
    const float plane = cloud.shadowMap.w;
    const float2 xz = cloud.shadowMap.xy + uv / cloud.shadowMap.z;
    const float3 sun = quenchFrame.sunDir.xyz;
    if (quenchFrame.sunDir.w <= 0.0 || sun.y <= 0.0) return float4(1.0, 0.0, 0.0, 1.0);
    const float sy = max(sun.y, 0.05);
    const float2 slope = sun.xz / sy; // xz per metre of height
#if defined(QUENCH_ENTRY_cloud_shadow_fs)
    const float base = max(cloud.layer.x, plane);
    const float top = cloud.params.w;
    if (top <= base) return float4(1.0, 0.0, 0.0, 1.0);
    // Close together by the base, where all the clouds are: spread evenly up to the top of the tallest tower they would
    // pass over the small ones. The lower the sun, the longer its way through the clouds and the more places on it are
    // read, but for those that lie in air known to be clear.
    const int steps = int(clamp(8.0 / sy, 16.0, 40.0));
    float clear = 0.0; // m along the way
    float od = 0.0;
    float heightSum = 0.0;
    float squareSum = 0.0;
    for (int i = 0; i < steps; ++i) {
        const float part = (float(i) + 0.5) / float(steps);
        const float h = base + (top - base) * part * lerp(1.0, part, 0.7);
        const float way = (h - base) / sy;
        if (way < clear) continue;
        const float dh = (top - base) * (1.0 + 0.7 * (2.0 * part - 1.0)) / float(steps);
        const float2 at = xz + slope * (h - plane);
        CloudBody b = cloudBody(at, h, cloudColumn(at, cloudCloses()));
        const float d = cloudDensity(b, false, 0.0) * dh / sy;
        [branch] if (d <= 0.0) {
            clear = way + b.gap;
            continue;
        }
        od += d;
        heightSum += d * h * 0.001;
        squareSum += d * (h * h + dh * dh / 12.0) * 1e-6;
    }
    const float T = exp(-od * cloud.shape.w);
    const float mean = od > 0.0 ? heightSum / od : base * 0.001;
    const float deviation = od > 0.0 ? sqrt(max(squareSum / od - mean * mean, 0.0)) : 0.0;
#else
    const float h = cloud.layer.x + kLayerHeight;
    if (h <= plane) return float4(1.0, 0.0, 0.0, 1.0);
    const float2 p = xz + slope * (h - plane);
    const float4 w = cloudWeather(p, 0.0);
    const float d = layerDensity(p, w).x;
    const float T = exp(-d * byType(w.y, 300.0, 1200.0, 2500.0, 4000.0) * cloud.shape.w * 0.18 / sy);
    const float mean = h * 0.001;
    const float deviation = 0.1;
#endif
    return float4(T, mean * (1.0 - T), deviation * (1.0 - T), 1.0);
}
#endif

#if defined(QUENCH_ENTRY_cloud_shadow_fs)
float4 cloud_shadow_fs(FullscreenOut vin) : SV_Target0 { return cloudShadowTexel(vin.uv); }
#endif
#if defined(QUENCH_ENTRY_cloud_shadow_layer_fs)
float4 cloud_shadow_layer_fs(FullscreenOut vin) : SV_Target0 { return cloudShadowTexel(vin.uv); }
#endif

#if defined(QUENCH_ENTRY_sky_clouds_fs)
Texture3D<float4> shapeTex : QUENCH_TEXTURE(1);
SamplerState shapeSampler : QUENCH_SAMPLER(1);
Texture3D<float4> detailTex : QUENCH_TEXTURE(2);
SamplerState detailSampler : QUENCH_SAMPLER(2);
#elif defined(QUENCH_ENTRY_clouds_over_fs)
Texture3D<float4> shapeTex : QUENCH_TEXTURE(3);
SamplerState shapeSampler : QUENCH_SAMPLER(3);
Texture3D<float4> detailTex : QUENCH_TEXTURE(4);
SamplerState detailSampler : QUENCH_SAMPLER(4);
#endif
#if defined(QUENCH_ENTRY_cloud_march_fs) || defined(QUENCH_ENTRY_sky_cube_fs) || \
    defined(QUENCH_ENTRY_sky_clouds_fs) || defined(QUENCH_ENTRY_clouds_over_fs)
// Wind-space coordinates in km, y measured from the base. A shallow ragged deck,
// eroded below by updrafts, with deeper banks where the larger masses overlap.
// There is no light direction in the density function.
float stormDensity(float3 p, bool fine) {
    const float stored = shapeTex.SampleLevel(shapeSampler, p * float3(0.093, 0.145, 0.093), 0.0).r;
    const float mass = 1.0 / (1.0 + exp(-11.9 * (stored - 0.5)));
    // Billows in, torn sheets between them.
    const float4 folds = QUENCH_CLOUD_CUT - detailTex.SampleLevel(detailSampler, p * 0.52, 0.0);
    float billows = dot(folds, float4(0.26, 0.10, 0.44, 0.0));
    const float edge = abs(p.y - 0.43) * 1.1;
    // The fine folds add at most a quarter: nothing to read where that cannot make a cloud.
    [branch] if (fine && mass + billows - edge - 0.45 > -0.24) {
        const float4 small = QUENCH_CLOUD_CUT - detailTex.SampleLevel(detailSampler, p * 2.71, 0.0);
        billows += (QUENCH_CLOUD_CUT - detailTex.SampleLevel(detailSampler, p * 9.1, 0.0).b) * 0.10;
        billows += dot(small, float4(0.16, 0.07, 0.24, 0.0));
    }
    return saturate((mass + billows - edge - 0.45) * (fine ? 6.0 : 4.5));
}

float4 marchStorm(float3 dir, float jitter, int steps, bool fine, out float3 where) {
    const float3 sun = quenchFrame.sunDir.xyz;
    const float base = (cloud.layer.x - quenchFrame.cameraPos.y) * 0.001;
    const float2 wind = (quenchFrame.cameraPos.xz - cloud.air.xy) * 0.001;
    const float3 start = float3(wind.x, -base, wind.y);
    const float h = max(0.001, dir.y);
    const float nearT = max(0.0, (base - 0.32) / h);
    const float farT = min(23.0, (base + 1.25) / h);
    float T = 1.0;
    float3 L = 0.0;
    float distance = 0.0;
    // Steps of some 45 m overhead, where the way through is short, longer ones toward the horizon.
    const int count = clamp(int((farT - nearT) * 22.0) + 1, min(steps, 24), steps);
    const float dt = max(0.0, (farT - nearT) / float(count));
    const float angle = max(0.0, 1.0 - dot(dir, sun));
    const float forward = exp(-angle * 8.0);
    const float silver = exp(-angle * 31.0);
    const float3 dark = quenchFrame.skyZenith.rgb;
    const float3 light = cloud.sun.rgb;
    float od = 0.0;
    float pending = 1.0; // the share of the picture since the light was last followed
    [branch] if (dt > 0.0) {
        for (int n = 0; n < count; ++n) {
            const float t = nearT + dt * (float(n) + jitter);
            const float3 p = start + dir * t;
            const float d = stormDensity(p, fine);
            if (d < 0.001) continue;
            const float absorbed = T * (1.0 - exp(-d * dt * 9.0 * (1.0 - smoothstep(13.0, 23.0, t))));
            pending += absorbed;
            // Optical depth along the light, with shorter steps close to the visible surface, as far as any light
            // comes through; what the next few hundredths of the picture show lies as deep.
            [branch] if (pending > 0.025) {
                pending = 0.0;
                od = d * 0.012;
                float ds = 0.036;
                float s = ds * 0.61;
                for (int k = 0; k < (fine ? 6 : 3) && od < 2.6; ++k) {
                    od += stormDensity(p + sun * s, false) * ds;
                    ds *= 1.91;
                    s += ds;
                }
            }
            const float edge = exp(-od * 11.0);
            const float diffuse = exp(-od * 1.65);
            const float source = (0.009 + forward * 0.059) * diffuse +
                                 (0.009 + forward * 0.085 + silver * 0.62) * edge;
            // Less skylight penetrates the thick cores. Thin edges still receive diffuse light
            // from the overcast when the sun is behind the viewer.
            const float3 fill = dark * (0.17 + 0.12 * d + 1.04 * diffuse * diffuse + 0.40 * edge);
            const float3 lit = fill + light * (source + forward * 0.046 * smoothstep(5.0, 13.0, t));
            L += lit * absorbed;
            distance += t * absorbed;
            T -= absorbed;
            if (T < 0.004) break;
        }
    }
    const float mean = distance / max(1.0 - T, 0.0001);
    where = float3(T < 0.999 ? mean : 24.0, 0.15, 1.0 - T);
    return float4(L, T);
}
#endif

#if defined(QUENCH_ENTRY_sky_clouds_fs)
// Stagger the bends between channels. The seed belongs to the strike, so
// return strokes retrace the same paths even when the camera turns.
float channelBend(float y, float seed) {
    float x = 0.0;
    const float2 phase = hash22(float2(seed, 19.5));
    float scale = 3.2 + 1.8 * phase.x;
    float amplitude = 0.13;
    for (int i = 0; i < 6; ++i) {
        const float t = y * scale + phase.y * (i + 1);
        const float2 a = float2(floor(t), seed + i);
        x += (lerp(hash12(a), hash12(a + float2(1, 0)), frac(t)) - 0.5) * amplitude;
        scale *= 2.67;
        amplitude *= 0.44;
    }
    return x;
}

// Tangent plane of the flash. Heights and lateral offsets in units of its
// height above the horizon.
float stormBolt(float3 dir, float transmission) {
    const float3 flash = quenchFrame.lightning.xyz;
    const float width = length(flash.xz);
    if (dir.y < 0.0 || width < 0.01 || dot(dir.xz, flash.xz) <= 0.0) return 0.0;
    if (quenchFrame.lightningColor.w <= 0.0) return 0.0; // it stays in the cloud
    const float2 axis = flash.xz / width;
    const float x = dot(dir.xz, float2(-axis.y, axis.x));
    const float y = dir.y / max(0.01, flash.y);
    if (abs(x) > 0.65 * flash.y || y > 1.15) return 0.0;
    const float key = floor(quenchFrame.lightningColor.w);
    const float branches = frac(quenchFrame.lightningColor.w) / 0.95;
    // A subpixel core filtered by the pixel footprint. Keep scattered light
    // separate so that increasing flash energy barely widens the white line.
    const float footprint = quenchFrame.screen.w * 0.41;
    const float sigma = sqrt(footprint * footprint + 0.00019 * 0.00019);
    // One channel. Another one beside it belongs to a later stroke (Weather::stroke), when this one is dark.
    const float lean = (hash12(float2(key, 0.27)) - 0.5) * 0.24;
    const float lateral = x - lean * y * flash.y;
    const float d = abs(lateral - channelBend(y, key) * flash.y);
    const float r = d / sigma;
    float glow = exp(-0.5 * r * r) + 0.024 * exp(-d * 285.0) + 0.0026 * exp(-d * 57.0);
    // The leader that found the way to the ground had tried others. They light up with the first stroke only.
    [branch] if (branches > 0.01) {
        for (int j = 0; j < 6; ++j) {
            const float2 split = hash22(float2(key, float(j) + 0.43));
            const float root = 0.085 + (float(j) + split.x) * 0.126;
            const float t = root - y;
            const float reach = 0.055 + 0.17 * split.y;
            if (t <= 0.0 || t >= reach) continue;
            const float slope = (j % 2 == 0 ? 1.0 : -1.0) * (0.27 + split.x * 1.12);
            const float twig = channelBend(root, key) + t * slope +
                               channelBend(t * 3.7, key + 41.0 + j) * (0.38 * saturate(t * 70.0));
            const float dist = (lateral - twig * flash.y) / sigma;
            const float taper = 1.0 - t / reach;
            glow += branches * (0.082 * exp(-0.82 * dist * dist) + 0.004 * exp(-0.38 * abs(dist))) * taper * taper;
        }
    }
    // A low shelf in front hides the channel. Below the base the cloud
    // image belongs to the storm *behind* the stroke.
    const float visible = lerp(1.0, transmission * transmission, smoothstep(0.29, 0.58, y));
    return glow * visible * (1.0 - smoothstep(0.76, 1.15, y));
}
#endif

#if defined(QUENCH_ENTRY_sky_cube_fs) || defined(QUENCH_ENTRY_sky_clouds_fs) || defined(QUENCH_ENTRY_clouds_over_fs)
// The high cloud and mist seen through and under the lower bank. Integrate the
// illumination along the direction to the light, through the actual gaps in the
// accumulated cloud image. The sky cube gets the same deck without screen effects.
float3 stormSky(float3 dir, float4 bank, float shafts, float distance) {
    const float3 sun = quenchFrame.sunDir.xyz;
    const float angle = max(0.0, 1.0 - dot(dir, sun));
    const float h = saturate(dir.y);
    const float2 high = (dir.xz * (7.5 / (h + 0.12)) + (quenchFrame.cameraPos.xz - cloud.air.xy) * 0.001);
    const float veil = 0.55 + 0.25 * valueNoise(high * 0.46) + 0.2 * valueNoise(high * 1.55);
    float3 beyond = quenchFrame.skyZenith.rgb * 1.3 +
                          cloud.sun.rgb * (0.046 * exp(-angle * 6.0) + 0.88 * veil * exp(-angle * 23.0));
#if defined(QUENCH_ENTRY_sky_clouds_fs)
    if (quenchFrame.sunGlow.w > 0.5 || quenchFrame.skyZenith.w > 0.0)
        beyond = quenchNightSky(beyond, dir);
#endif
    float3 col = bank.rgb + bank.a * beyond;
    // A grazing ray through the thin edge picks up much more forward scatter than
    // either clear air or the thick core. The thickness is the march's optical depth.
    const float lining = 4.0 * bank.a * (1.0 - bank.a);
    col += cloud.sun.rgb * (shafts + 0.24 * lining * lining * exp(-angle * 26.0) * smoothstep(0.55, 0.9, veil));
    // Integrate a veil under the actual low bank. Keep the shower footprint
    // in the bank's frame. Wind sliding a tilted noise mask up a fixed view
    // used to look like smoke rising from the sea.
    const float base = cloud.layer.x * 0.001;
    const float eye = quenchFrame.cameraPos.y * 0.001;
    float rain = 0.0;
    [branch] if (h < 0.47 && eye < base) {
        const float2 wind = (quenchFrame.cameraPos.xz - cloud.air.xy) * 0.001;
        // The fall has its own vertical coordinate, independent of wind
        // direction. One unit of evolution takes 600 s at the default rate.
        const float descent = 4.8 * cloud.shape.z;
        [unroll] for (int j = 0; j < 3; ++j) {
            const float distanceKm = 2.2 + float(j) * (1.7 + 0.45 * float(j));
            const float2 xz = wind + dir.xz * distanceKm;
            const float y = eye + h * distanceKm;
            const float below = 1.0 - smoothstep(base - 0.23, base + 0.12, y);
            // Backtrack a tilted curtain to its source at cloud base. The falling drops
            // lag the translating bank as they enter slower air. Use the same path in the cube.
            const float shear = min(0.85, quenchFrame.windSpeed.x * 0.018);
            const float2 sourceXZ = xz + cloud.air.zw * (shear * max(base - y, 0.0));
            const float source = stormDensity(float3(sourceXZ.x, 0.36, sourceXZ.y), false);
            const float3 uv = float3(sourceXZ.x, y + descent, sourceXZ.y);
            const float ripple = detailTex.SampleLevel(detailSampler, uv * float3(1.7, 0.42, 1.7), 0.0).b;
            const float curtain = 1.0 - smoothstep(0.02, 0.84, ripple);
            rain += below * (0.07 + 0.93 * source) * (0.44 + 1.12 * curtain);
        }
        rain = saturate(rain / 3.0) * (1.0 - smoothstep(0.31, 0.47, h));
    }
    // None of it before the cloud that the camera is in.
    const float haze = exp(-h * (11.0 - 4.2 * rain)) * (1.0 - exp(-distance * 0.0006));
    const float glow = exp(-angle * 8.0);
    // Extinction softens the view through rain. Only the backlit part
    // picks up appreciable light. No luminous columns under a dark shelf.
    const float3 mist = quenchFrame.skyHorizon.rgb * 0.81 + cloud.sun.rgb * (glow * 0.026);
    col = lerp(col, mist * 0.36, 1.0 - exp(-rain * 1.55));
    const float seaFog = saturate(quenchFrame.fogParams.x * 1000.0) * quenchFrame.fogColor.w *
                         (1.0 - smoothstep(0.0, 0.058, h));
    const float3 horizon = lerp(mist, hazeColor(dir), seaFog);
    // The bank stands behind as much air as the land under it: what is farther is paler. The mist above and the fog are
    // the same air, so the thicker of the two counts, not both.
    const float4 fog = cloudFog(dir, distance);
    const float air = max(haze, fog.a);
    col = lerp(
        col, lerp(horizon * (1.0 - 0.42 * rain * smoothstep(0.0, 0.060, h)), fog.rgb, fog.a / max(haze + fog.a, 1e-4)),
        air);
    // Close under the base the scud that hangs from it shuts out the gaps, and the sky passes into the grey deck that
    // the camera flies into there, paler toward the horizon like the sea below it.
    const float4 along = quenchSkyFog(dir);
    const float3 shut = lerp(quenchFrame.overcast.rgb + cloud.ambientBottom.rgb * 0.5, along.rgb,
                             along.a * quenchFrame.fogColor.w);
    col = lerp(col, shut, 1.0 - smoothstep(8.0, 170.0, cloud.layer.x - quenchFrame.cameraPos.y));
#if !defined(QUENCH_ENTRY_sky_cube_fs)
    // Add the transient light after cloud accumulation. No stroke in a cached
    // cube face or lingering in the density history on the next frame.
    [branch] if (quenchFrame.lightning.w > 0.0) {
        col += stormFlash(dir, bank, veil);
#if defined(QUENCH_ENTRY_sky_clouds_fs)
        col += float3(1.0, 0.92, 0.97) * (stormBolt(dir, bank.a) * quenchFrame.lightning.w * 52.0);
#endif
    }
#endif
    return col;
}
#endif
// ---------------------------------------------------------------- the march, its accumulation and the sky

// A view ray without the TAA jitter through a uv of the target (top left 0, 0), read at depth 0 as quenchViewRay is.
float3 cloudViewRay(float2 uv) {
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    return normalize(mul(cloud.invViewProjStable, float4(ndc, 0.0, 1.0)).xyz);
}

#if defined(QUENCH_ENTRY_cloud_march_fs)
// Where the clouds are along the ray (marchClouds' `where`), premultiplied by the weight so that texels blend by it
// (in space and over the frames): r the mean distance times the weight, g the deviation times the weight, b the
// weight, a the mean distance itself (km; the reprojection's, also where the ray meets no cloud).
struct CloudMarchOut {
    float4 color : SV_Target0; // premultiplied radiance, transmittance
    float4 where : SV_Target1;
};

CloudMarchOut cloud_march_fs(FullscreenOut vin) {
    // The rays pass through another place of their pixels in every frame: the accumulation has finer pixels.
    const float3 dir = cloudViewRay(vin.uv + cloud.offset.xy * cloud.target.zw);
    // The row of steps starts elsewhere for every pixel and frame: the temporal accumulation averages them. White noise
    // over the pixels, and even spacing over the rays that pass through one place of a pixel: a view at rest converges
    // with a few of them, and on a turning camera, where a pixel's history comes from its neighbours, no speed of the
    // turn lets a pattern repeat along that path (ordered noise did, in stripes that moved with the view).
    const float jitter = frac(hash12(vin.position.xy) + cloud.temporal.z);
    // The light's steps from a noise of their own: tied to the march's, where the light's samples lie depended on how
    // far behind the cloud's surface the march's first sample fell, differently for every place of the surface in
    // the row of steps, and the frames' mean kept the steps' shells as level lines over the clouds (2026-11-10).
    const float lightJitter = frac(hash12(vin.position.yx + 71.7) + cloud.temporal.w);
    float3 where; // of the clouds that the scene's surfaces can stand behind
    float2 steady; // of all the clouds on the ray, for the reprojection
    CloudMarchOut o;
    [branch] if (cloud.ambientTop.w > 0.5) {
        o.color = marchStorm(dir, jitter, int(cloud.march.x), true, where);
        steady = float2(where.x, 1.0) * where.z;
    } else {
        o.color = marchClouds(dir, jitter, lightJitter, int(cloud.march.x), int(cloud.march.y), true, where, steady);
        [branch] if (o.color.a > 0.01) {
            float reach;
            const float4 upper = cloudHigh(dir, 2.0 * cloudPixel(), jitter, lightJitter, 20, 0.3, reach);
            if (upper.a < 0.999) {
                o.color = cloudOver(o.color, upper);
                steady += float2(reach * 0.001, 1.0) * ((1.0 - where.z) * (1.0 - upper.a));
            }
        }
    }
    o.where = float4(where.x * where.z, where.y * where.z, where.z, steady.y > 1e-5 ? steady.x / steady.y : where.x);
    return o;
}
#endif

#if defined(QUENCH_ENTRY_cloud_temporal_fs)
Texture2D<float4> currentTex : QUENCH_TEXTURE(0);
SamplerState currentSampler : QUENCH_SAMPLER(0);
Texture2D<float4> whereTex : QUENCH_TEXTURE(1);
SamplerState whereSampler : QUENCH_SAMPLER(1);
Texture2D<float4> historyTex : QUENCH_TEXTURE(2);
SamplerState historySampler : QUENCH_SAMPLER(2);
Texture2D<float4> whereHistoryTex : QUENCH_TEXTURE(3);
SamplerState whereHistorySampler : QUENCH_SAMPLER(3);

struct CloudTemporalOut {
    float4 color : SV_Target0;
    float4 where : SV_Target1; // rgb as the march's (CloudMarchOut), a: how many rays the pixel's history holds
};

// The history at a uv, Catmull-Rom filtered from nine bilinear reads, so that it stays sharp when the view moves:
// a bilinear read blurs the history a little in every frame it moves by a fraction of a texel, and the blur builds up
// over the frames the history lasts (the clouds smear while the camera turns).
float4 cloudHistoryAt(float2 uv) {
    const float2 size = cloud.history.xy;
    const float2 centre = floor(uv * size - 0.5) + 0.5;
    const float2 f = uv * size - centre;
    const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    const float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    const float2 w3 = f * f * (-0.5 + 0.5 * f);
    const float2 w12 = w1 + w2;
    const float2 t0 = (centre - 1.0) * cloud.history.zw;
    const float2 t12 = (centre + w2 / w12) * cloud.history.zw;
    const float2 t3 = (centre + 2.0) * cloud.history.zw;
    float4 sum = historyTex.SampleLevel(historySampler, float2(t0.x, t0.y), 0.0) * (w0.x * w0.y);
    sum += historyTex.SampleLevel(historySampler, float2(t12.x, t0.y), 0.0) * (w12.x * w0.y);
    sum += historyTex.SampleLevel(historySampler, float2(t3.x, t0.y), 0.0) * (w3.x * w0.y);
    sum += historyTex.SampleLevel(historySampler, float2(t0.x, t12.y), 0.0) * (w0.x * w12.y);
    sum += historyTex.SampleLevel(historySampler, float2(t12.x, t12.y), 0.0) * (w12.x * w12.y);
    sum += historyTex.SampleLevel(historySampler, float2(t3.x, t12.y), 0.0) * (w3.x * w12.y);
    sum += historyTex.SampleLevel(historySampler, float2(t0.x, t3.y), 0.0) * (w0.x * w3.y);
    sum += historyTex.SampleLevel(historySampler, float2(t12.x, t3.y), 0.0) * (w12.x * w3.y);
    sum += historyTex.SampleLevel(historySampler, float2(t3.x, t3.y), 0.0) * (w3.x * w3.y);
    return max(sum, 0.0);
}

// The march reprojected over the frames, at two to four times its size each way: its rays pass through another place
// of their pixels in every frame, and each pixel here takes the rays that come near its centre, all of them alike up to
// as many as the history holds (`where`.a counts them). The history is read where the clouds were last frame (by the
// nearer clouds around, so that an outline moves with its cloud, and back by the air's drift) and kept within the range
// of this frame's rays around; what lay far outside it counts less. Where no ray has come through yet (the edge a
// turning view reveals, the first frame) a wide filter over the rays stands in. Where the clouds are along the ray is
// blended over the frames the same way, without the range: each frame's row of steps lies elsewhere along the ray, and
// the frames' mean places a cloud's front finer than a step.
CloudTemporalOut cloud_temporal_fs(FullscreenOut vin) {
    const float2 size = cloud.target.xy;
    const float2 at = vin.uv * size - 0.5 - cloud.offset.xy;
    const int2 p = int2(floor(at + 0.5));
    const int2 last = int2(size) - 1;
    const float2 scale = cloud.history.xy * cloud.target.zw; // pixels here per pixel of the march
    // The weights of the nine rays around, by column and row: `close` for what a pixel takes of them, `broad` to stand
    // in for it. `counted`: how much a ray counts for the range and for the distance, down to nothing where the next
    // pixel leaves it out, or every ray that differs from the others would draw the square of its nine.
    const float3 dx = float3(-1.0, 0.0, 1.0) + (float(p.x) - at.x);
    const float3 dy = float3(-1.0, 0.0, 1.0) + (float(p.y) - at.y);
    const float3 closeX = exp(-1.7 * scale.x * scale.x * dx * dx), closeY = exp(-1.7 * scale.y * scale.y * dy * dy);
    const float3 broadX = exp(-1.6 * dx * dx), broadY = exp(-1.6 * dy * dy);
    const float3 countedX = saturate((1.5 - abs(dx)) * 1.6), countedY = saturate((1.5 - abs(dy)) * 1.6);
    const float4 nearest = currentTex.Load(int3(clamp(p, int2(0, 0), last), 0));
    float4 lo = nearest;
    float4 hi = nearest;
    float4 sharp = float4(0.0, 0.0, 0.0, 0.0);
    float4 wide = float4(0.0, 0.0, 0.0, 0.0);
    float near = 1e-5;
    float all = 1e-5;
    float4 where = float4(0.0, 0.0, 0.0, 0.0);
    float4 whereSharp = float4(0.0, 0.0, 0.0, 0.0);
    float2 passing = float2(0.0, 0.0);
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x) {
            const int3 k = int3(clamp(p + int2(x, y) - 1, int2(0, 0), last), 0);
            const float4 n = currentTex.Load(k);
            const float4 w = whereTex.Load(k);
            const float counted = countedX[x] * countedY[y];
            const float4 pulled = nearest + (n - nearest) * counted;
            lo = min(lo, pulled);
            hi = max(hi, pulled);
            // Beyond the picture's edge there is no ray: the one at the edge stands in there for the wide filter only.
            const bool there = k.x == p.x + x - 1 && k.y == p.y + y - 1;
            const float own = there ? closeX[x] * closeY[y] : 0.0;
            const float broad = broadX[x] * broadY[y];
            sharp += n * own;
            near += own;
            wide += n * broad;
            where += w * broad;
            whereSharp += w * own;
            all += broad;
            passing += w.a > 0.0 ? float2(w.a, 1.0) * (counted * max(w.b, 0.002) / (w.a * w.a)) : float2(0.0, 0.0);
        }
    wide /= all;
    where /= all;
    // The distance that the history is followed at: of all the clouds around, the nearer the more. The nearest alone
    // changes with every row of steps and from one pixel to the next: in thin cloud the history then moved to and fro
    // along the view's motion and drew hatching there, and squares where vapour near the camera ends. No nearer than
    // 150 m: vapour before the camera is a blur in any case, and followed there it would come from outside the picture.
    const float distance = max(passing.y > 0.0 ? passing.x / passing.y : 50.0, 0.15) * 1000.0;
    // Vapour close by has no detail as fine as the way from ray to ray, but its rays differ most: one ends in a lit wisp
    // and the next one in the shade behind it. The range of nine of them is as noisy as they are, and a history kept
    // within it was drawn to each frame's noise: a grain that stayed however many rays a pixel held or steps a ray had.
    // There the history goes by its own, twice as long, read smoothly (read sharply, its noise would be sharpened in
    // every frame), and a pixel takes all nine rays. Over a sea only, whose heaps an aircraft flies among.
    const float close = quenchFrame.seaHaze.x > 0.0 ? 1.0 - smoothstep(500.0, 1500.0, distance) : 0.0;
    const float share = lerp(saturate(near), 0.7, close);
    const float4 direct = lerp(sharp / near, wide, close);
    const float4 whereDirect = lerp(whereSharp / near, where, close);
    CloudTemporalOut o;
    o.color = lerp(wide, direct, share);
    o.where = float4(lerp(where, whereDirect, share).rgb, share);
    if (cloud.temporal.y <= 0.0) return o;
    const float3 world = quenchFrame.cameraPos.xyz + cloudViewRay(vin.uv) * distance;
    const float4 clip = mul(cloud.prevViewProjStable, float4(world - float3(cloud.drift.x, 0.0, cloud.drift.y), 1.0));
    const float2 ndc = clip.xy / max(clip.w, 1e-6);
    const float2 prevUv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    if (clip.w <= 0.0 || any(prevUv < 0.0) || any(prevUv > 1.0)) return o;
    // Where all the rays say the same, as in a clear sky, so does the history.
    float4 history = lo;
    float beyond = 0.0;
    [branch] if (any(hi - lo > 0.0004)) {
        float4 before = cloudHistoryAt(prevUv);
        [branch] if (close > 0.0) before = lerp(before, historyTex.SampleLevel(historySampler, prevUv, 0.0), close);
        history = lerp(clamp(before, lo, hi), before, close);
        const float4 off = abs(before - history) / (hi - lo + 0.03);
        beyond = max(max(off.r, off.g), max(off.b, off.a));
    }
    const float4 whereBefore = whereHistoryTex.SampleLevel(whereHistorySampler, prevUv, 0.0);
    const float held = whereBefore.a / (1.0 + 3.0 * beyond);
    // Until a ray has come through, the ones beside the pixel say roughly what is there.
    const float beside = 0.06 * saturate(1.0 - held);
    const float sum = held + share + beside;
    o.color = (history * held + direct * share + wide * beside) / sum;
    o.where = float4((whereBefore.rgb * held + whereDirect.rgb * share + where.rgb * beside) / sum,
                     min(sum, cloud.temporal.x * (1.0 + close)));
    return o;
}
#endif

// The sky `sky` along a ray as it shows beside the clouds and behind them, with the haze before it. Within a few
// degrees of the horizon, beyond the clouds of the weather map, it turns toward the cloud bases' grey as the cover
// closes (the clouds go on past the map): all of it below about 3 degrees, where the map's clouds end, or a low sun's
// glow would show in the gap under a closed deck and, through the sky cube's blur, colour every wet surface.
float3 cloudBackdrop(float3 dir, float3 sky, float4 haze) {
    float3 col = lerp(sky, quenchFrame.overcast.rgb, quenchFrame.overcast.w * saturate(1.5 - abs(dir.y) * 10.0));
    // A flash lights the air a little everywhere. Under the cloud base the clouds are above the horizon; over it (a
    // camera flying over a sea of clouds) below it too.
    if (dir.y > -0.02 || quenchFrame.cameraPos.y > cloud.layer.x)
        col += quenchFrame.lightningColor.rgb * (quenchFrame.lightning.w * 0.1);
    col = lerp(col, haze.rgb, haze.a);
    [branch] if (cloud.drift.z > 0.0) {
        const float4 mist = stormMist(dir, 1e5);
        col = lerp(col, mist.rgb, mist.a);
        // The same light and the same air as on the farthest clouds and before them (cloudsSeen), or what shows of it
        // between them would stand there as a dark strip.
        col += quenchCloudFlash(dir) * mist.a;
        const float4 air = cloudFog(dir, 60000.0);
        col = lerp(col, air.rgb, air.a * mist.a);
    }
    return col;
}

// What of the clouds along a ray (premultiplied, a what they let through) reaches the camera from `distance` (m): with
// a flash of lightning in them, which lights the clouds around it from within, and the fog in front of them. `high`:
// the share of them that is high clouds, behind all of the fog.
float3 cloudsSeen(float4 clouds, float3 dir, float distance, float high, float4 haze) {
    const float taken = 1.0 - clouds.a;
    float3 L = clouds.rgb;
    [branch] if (quenchFrame.lightning.w > 0.0)
        L += cloud.ambientTop.w > 0.5 ? stormFlash(dir, clouds, -1.0) : quenchCloudFlash(dir) * taken;
    [branch] if (quenchFrame.fogParams.x > 0.0) {
        const float4 fog = lerp(cloudFog(dir, distance), haze, high);
        L = lerp(L, fog.rgb * taken, fog.a);
    }
    // Seen from over the clouds the farthest tops, a hundred kilometres off, melt into the sky at the horizon.
    const float melt = smoothstep(45000.0, 90000.0, distance) * (1.0 - high) *
                       smoothstep(300.0, 1200.0, quenchFrame.cameraPos.y - cloud.layer.x);
    [branch] if (melt > 0.0) {
        const float3 level = normalize(float3(dir.x, max(dir.y, 0.0), dir.z));
        const float4 air = quenchFrame.fogParams.x > 0.0 ? cloudHaze(level) : float4(0.0, 0.0, 0.0, 0.0);
        L = lerp(L, cloudBackdrop(level, quenchSkyAir(dir), air) * taken, melt);
    }
    return L;
}

// The sky behind the clouds with its haze, as sky_fs draws it (quench/Sky.hlsli), and over it the clouds (cloudsSeen).
float3 cloudySkyColor(float3 dir, float4 clouds, float distance, float high) {
    float3 sky = skyRadiance(dir);
#if defined(QUENCH_ENTRY_sky_clouds_fs) || defined(QUENCH_ENTRY_sky_layer_fs)
    sky = quenchVisibleSky(sky, dir);
#endif
    const float4 haze = quenchFrame.fogParams.x > 0.0 ? cloudHaze(dir) : float4(0.0, 0.0, 0.0, 0.0);
    const float3 col = cloudBackdrop(dir, sky, haze);
    if (dir.y <= -0.02 && quenchFrame.cameraPos.y <= cloud.layer.x) return col;
    return col * clouds.a + cloudsSeen(clouds, dir, distance, high, haze);
}

#if defined(QUENCH_ENTRY_sky_clouds_fs)
Texture2D<float4> cloudTex : QUENCH_TEXTURE(0);
SamplerState cloudSampler : QUENCH_SAMPLER(0);
Texture2D<float4> whereTex : QUENCH_TEXTURE(4);
SamplerState whereSampler : QUENCH_SAMPLER(4);

// The sky pass with the volumetric clouds: their accumulated march, upsampled.
float4 sky_clouds_fs(FullscreenOut vin) : SV_Target0 {
    const float3 dir = quenchViewRay(vin.uv);
    [branch] if (cloud.ambientTop.w > 0.5) {
        const float4 bank = cloudTex.SampleLevel(cloudSampler, vin.uv, 0.0);
        const float3 sun = quenchFrame.sunDir.xyz;
        float rays = 0.0;
        // Walk the mist under the bank. For each point follow the same parallel
        // light direction back to the cloud base. In units of the base height,
        // the intersection is t * dir + (1 - t * dir.y) * sun / sun.y.
        // Project the endpoints once and interpolate in homogeneous coordinates.
        const float facing = dot(dir, sun);
        const float below = sun.y * facing - dir.y;
        const float side = dir.x * sun.z - dir.z * sun.x;
        const float falloff = smoothstep(0.0, 0.105, below - 0.37 * abs(side));
        [branch] if (falloff > 0.0 && sun.y > 0.0 && dir.y > 0.0 && facing > 0.66) {
            const float4 start = mul(quenchFrame.viewProjStable, float4(sun, 0.0));
            const float4 end = mul(quenchFrame.viewProjStable, float4(dir, 0.0));
            const float range = min(7.0, 1.0 / dir.y);
            const float base = (cloud.layer.x - quenchFrame.cameraPos.y) * 0.001;
            const float2 wind = (quenchFrame.cameraPos.xz - cloud.air.xy) * 0.001;
            const float2 light = sun.xz / sun.y;
            const float2 origin = wind + base * light;
            const float2 stepXZ = base * (dir.xz - dir.y * light);
            for (int k = 0; k < 18; ++k) {
                const float t = range * ((float(k) + 0.5) / 18.0);
                const float4 hit = start * (1.0 - t * dir.y) + end * (t * sun.y);
                const float2 at = hit.xy / max(hit.w, 0.001) * float2(0.5, -0.5) + 0.5;
                const float2 edge = min(at, 1.0 - at);
                const float gap = saturate(cloudTex.SampleLevel(cloudSampler, at, 0.0).a * 1.6);
                const float filaments = smoothstep(0.18, 0.81, valueNoise((origin + t * stepXZ) * 2.4));
                rays += gap * smoothstep(0.0, 0.06, min(edge.x, edge.y)) * exp(-0.21 * t) * (0.18 + filaments);
            }
            const float forward = smoothstep(0.66, 0.8, facing) * exp((facing - 1.0) * 12.0);
            rays *= (0.43 / 18.0) * range * falloff * smoothstep(0.0, 0.065, dir.y) * forward;
        }
        const float4 at = whereTex.SampleLevel(whereSampler, vin.uv, 0.0);
        return float4(stormSky(dir, bank, rays, at.b > 0.002 ? at.r / at.b * 1000.0 : 24000.0), 1.0);
    }
    const float4 clouds = cloudTex.SampleLevel(cloudSampler, vin.uv, 0.0);
    const float4 where = whereTex.SampleLevel(whereSampler, vin.uv, 0.0);
    const float distance = where.b > 0.002 ? where.r / where.b * 1000.0 : 1e5;
    return float4(cloudySkyColor(dir, clouds, distance, 1.0 - saturate(1.5 * where.b / max(1.0 - clouds.a, 1e-3))),
                  1.0);
}
#endif

// ---------------------------------------------------------------- the clouds over the scene

// The clouds in front of the scene's surfaces, drawn over the HDR image after the opaque surfaces and the sky (the
// sky's own pixels have their clouds already) as color + destination * alpha: a mountain stands in its clouds, a
// camera above the layer sees the ground through the gaps only.
#if defined(QUENCH_ENTRY_clouds_over_fs) || defined(QUENCH_ENTRY_clouds_over_layer_fs)
Texture2D<float> sceneDepthTex : QUENCH_TEXTURE(2);
SamplerState sceneDepthSampler : QUENCH_SAMPLER(2);

// The scene's surface at a uv: xyz the way from the camera to it (m), w its distance (0: none, the sky).
float4 cloudScenePoint(float2 uv) {
    const float depth = sceneDepthTex.SampleLevel(sceneDepthSampler, uv, 0.0);
    if (depth <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
    const float4 w = mul(quenchFrame.invViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0));
    const float3 way = w.xyz / w.w - quenchFrame.cameraPos.xyz;
    return float4(way, length(way));
}

// The share `front` of the clouds `c` along a ray (at `distance`, m), for the blend, as the sky pass draws them
// (cloudySkyColor), so that a cloud looks the same before a ridge and beside it.
float4 cloudsOverScene(float4 c, float front, float3 dir, float distance) {
    const float4 part = float4(c.rgb * front, 1.0 - (1.0 - c.a) * front);
    return float4(cloudsSeen(part, dir, distance, 0.0, float4(0.0, 0.0, 0.0, 0.0)), part.a);
}
#endif

#if defined(QUENCH_ENTRY_clouds_over_fs)
Texture2D<float4> cloudTex : QUENCH_TEXTURE(0);
SamplerState cloudSampler : QUENCH_SAMPLER(0);
Texture2D<float4> whereTex : QUENCH_TEXTURE(1);
SamplerState whereSampler : QUENCH_SAMPLER(1);

// The volumetric clouds: the march does not know the scene (it runs before it, and its history would have to follow
// every moving silhouette), so a surface takes the share of the ray's clouds in front of it from where they are
// along the ray (CloudMarchOut::where, quenchCloudsFront). A surface inside a cloud fades into it over about a step of
// the march.
float4 clouds_over_fs(FullscreenOut vin) : SV_Target0 {
    const float4 scene = cloudScenePoint(vin.uv);
    if (scene.w <= 0.0) discard;
    // Nothing of the layer between the camera and the surface: most of a scene seen from the ground. The scene's sea is
    // flat out to the horizon, where the clouds follow the earth's curve down to it and under it: land and water take
    // no more of that curve than 30 km of it.
    const float y = quenchFrame.cameraPos.y;
    const float alt = cloudAltitude(min(dot(scene.xz, scene.xz), 9e8), y + scene.y);
    [branch] if (cloud.ambientTop.w > 0.5) {
        // A slope goes up into the ragged underside of the storm and takes on what the sky shows beside it. Laid over
        // it by where the bank is along the ray, a peak stood out of the cloud pale and cut off level, as if snow lay
        // on it.
        if (alt < cloud.layer.x - 190.0) discard;
        const float2 air = quenchFrame.cameraPos.xz + scene.xz - cloud.air.xy;
        const float rags = 90.0 * valueNoise(air * 0.0047) + 50.0 * valueNoise(air * 0.0131 + 7.3) - 120.0;
        const float into = smoothstep(-70.0, 70.0, alt - cloud.layer.x - rags) * (1.0 - exp(-scene.w / 160.0));
        if (into <= 0.0) discard;
        const float4 at = whereTex.SampleLevel(whereSampler, vin.uv, 0.0);
        const float3 sky = stormSky(scene.xyz / scene.w, cloudTex.SampleLevel(cloudSampler, vin.uv, 0.0), 0.0,
                                    at.b > 0.002 ? at.r / at.b * 1000.0 : 24000.0);
        return float4(sky * into, 1.0 - into);
    }
    if (max(y, alt) < cloud.layer.x || min(y, alt) > cloud.params.w) discard;
    const float4 where = whereTex.SampleLevel(whereSampler, vin.uv, 0.0);
    const float front = quenchCloudsFront(where.rgb, scene.w);
    if (front <= 0.0) discard;
    const float4 clouds = cloudTex.SampleLevel(cloudSampler, vin.uv, 0.0);
    // Behind these the ray may meet high clouds, which lie behind every surface as well.
    // A ray that ends in the low ones has a little less than all of it from them, and the sea would shine through the
    // rest: a cloud around the camera would be cut by a line at the horizon.
    const float low = saturate(1.05 * where.b / max(1.0 - clouds.a, 1e-3));
    return cloudsOverScene(clouds, front * low, scene.xyz / scene.w, where.r / where.b * 1000.0);
}
#endif

#if defined(QUENCH_ENTRY_clouds_over_layer_fs)
// The 2D layer: where a ray meets it before the surface, fading in over the 200 m behind it.
float4 clouds_over_layer_fs(FullscreenOut vin) : SV_Target0 {
    const float4 scene = cloudScenePoint(vin.uv);
    if (scene.w <= 0.0) discard;
    const float3 dir = scene.xyz / scene.w;
    float t;
    const float4 layer = cloudLayerAlone(dir, t);
    const float front = saturate((scene.w - t) / 200.0);
    if (t <= 0.0 || front <= 0.0 || layer.a >= 0.998) discard;
    return cloudsOverScene(layer, front, dir, t);
}
#endif

#if defined(QUENCH_ENTRY_cloud_layer_where_fs)
// Where the 2D layer is along each view ray, in the terms of the volume's accumulation (CloudMarchOut::where), for what
// is blended over the scene after the layer has been laid on it: from the layer on, over 200 m. a: what it lets
// through.
float4 cloud_layer_where_fs(FullscreenOut vin) : SV_Target0 {
    float t;
    const float4 layer = cloudLayerAlone(quenchViewRay(vin.uv), t);
    const float taken = t > 0.0 ? 1.0 - layer.a : 0.0;
    return float4((t + 100.0) * 0.001 * taken, 0.0577 * taken, taken, 1.0 - taken);
}
#endif

#if defined(QUENCH_ENTRY_sky_layer_fs)
// The sky pass with the 2D cloud layer.
float4 sky_layer_fs(FullscreenOut vin) : SV_Target0 {
    const float3 dir = quenchViewRay(vin.uv);
    float distance, high;
    const float4 clouds = cloudLayer(dir, cloudPixel(), distance, high);
    return float4(cloudySkyColor(dir, clouds, distance, high), 1.0);
}
#endif

#if defined(QUENCH_ENTRY_sky_cube_fs)
// A face of the sky cube: the sky and the volumetric clouds without the sun disc (surfaces add the sun themselves). A
// face that is drawn over itself takes a share of the new one, whose rays start elsewhere in every texel and round
// (cloud_march_fs).
float4 sky_cube_fs(FullscreenOut vin) : SV_Target0 {
    const float3 dir = quenchCubeDirection(int(cloud.params.y), vin.uv + cloud.offset.xy / cloud.params.z);
    const float share = cloud.params.x;
    const float2 texel = vin.position.xy + 191.0 * cloud.params.y;
    const float jitter = share < 1.0 ? frac(hash12(texel) + cloud.temporal.z) : 0.5;
    const float lightJitter = share < 1.0 ? frac(hash12(texel.yx + 71.7) + cloud.temporal.w) : 0.5;
    float3 where;
    [branch] if (cloud.ambientTop.w > 0.5) {
        const float4 bank = marchStorm(dir, jitter, int(cloud.march.x), false, where);
        return float4(stormSky(dir, bank, 0.0, where.x * 1000.0), share);
    }
    float2 steady;
    float4 clouds = marchClouds(dir, jitter, lightJitter, int(cloud.march.x), int(cloud.march.y), true, where, steady);
    [branch] if (clouds.a > 0.01 && dir.y > 0.0) {
        float reach;
        clouds = cloudOver(clouds, cloudHigh(dir, 2.0 / cloud.params.z, jitter, lightJitter, 8, 1.0, reach));
    }
    const float high = 1.0 - saturate(where.z / max(1.0 - clouds.a, 1e-3));
    return float4(cloudySkyColor(dir, clouds, where.x * 1000.0, high), share);
}
#endif

#if defined(QUENCH_ENTRY_sky_cube_layer_fs)
float4 sky_cube_layer_fs(FullscreenOut vin) : SV_Target0 {
    const float3 dir = quenchCubeDirection(int(cloud.params.y), vin.uv);
    float distance, high;
    const float4 clouds = cloudLayer(dir, 2.0 / cloud.params.z, distance, high);
    return float4(cloudySkyColor(dir, clouds, distance, high), 1.0);
}
#endif
