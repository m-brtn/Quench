// The scene's clouds (src/render/Clouds.cpp, docs/weather.md): the weather map, the clouds' shadow on the ground, the
// raymarched clouds and their temporal accumulation, the sky with the clouds in the HDR pass, the clouds over the
// scene's surfaces after it, the 2D cloud layer (the fallback) and the faces of the sky cube for reflections.
//
// The volumetric clouds start from Schneider's cloudscapes for Horizon Zero Dawn ("The real-time volumetric cloudscapes
// of Horizon Zero Dawn", SIGGRAPH 2015; "Nubis: authoring real-time volumetric cloudscapes with the Decima engine",
// 2017): coverage and type from a weather map, a height profile per type, a Perlin-Worley shape that finer noise eats
// into, octaves of multiple scattering (Wrenninge, "Oz: the great and volumetric", 2013) and two Henyey-Greenstein
// lobes; the scattering is integrated per step as in Hillaire's "Physically based sky, atmosphere and cloud rendering
// in Frostbite" (2016). The layer sits on a sphere of the planet's radius, so the clouds meet the horizon. The sun's
// light and the sky's come from the scene's sky (FrameUniforms), so sunsets tint the clouds.
//
// Bindings: fragment uniform slot 0 FrameUniforms (quench/Frame.hlsli), slot 1 CloudUniforms (CloudUniforms.h), slot
// 2 WeatherUniforms (weather_map_fs only); textures per entry below.

#include "quench/Bindings.hlsli"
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

#if defined(QUENCH_ENTRY_weather_map_fs)
cbuffer WeatherBlock : QUENCH_UNIFORM(2) {
    WeatherUniforms weather;
};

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
// The heaps seen from above.
#if defined(QUENCH_ENTRY_cloud_heaps_fs)
#define QUENCH_CLOUD_HEAPS 1
#endif
// The 2D layer.
#if defined(QUENCH_ENTRY_sky_layer_fs) || defined(QUENCH_ENTRY_sky_cube_layer_fs) || \
    defined(QUENCH_ENTRY_cloud_shadow_layer_fs) || defined(QUENCH_ENTRY_clouds_over_layer_fs)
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
Texture2D<float4> heapFarTex : QUENCH_TEXTURE(4);
SamplerState heapFarSampler : QUENCH_SAMPLER(4);
#elif defined(QUENCH_CLOUD_LAYER)
Texture2D<float4> layerTex : QUENCH_TEXTURE(1);
SamplerState layerSampler : QUENCH_SAMPLER(1);
#endif
#if defined(QUENCH_ENTRY_sky_cube_layer_fs)
Texture2D<float4> highTex : QUENCH_TEXTURE(2);
SamplerState highSampler : QUENCH_SAMPLER(2);
#elif defined(QUENCH_CLOUD_HIGH) && defined(QUENCH_CLOUD_VOLUME)
Texture2D<float4> highTex : QUENCH_TEXTURE(5);
SamplerState highSampler : QUENCH_SAMPLER(5);
#elif defined(QUENCH_CLOUD_HIGH)
Texture2D<float4> highTex : QUENCH_TEXTURE(3);
SamplerState highSampler : QUENCH_SAMPLER(3);
#endif

#if defined(QUENCH_CLOUD_VOLUME) || defined(QUENCH_CLOUD_LAYER) || defined(QUENCH_CLOUD_HIGH) || \
    defined(QUENCH_CLOUD_HEAPS)

static const float kInvFourPi = 0.0795775;
static const float kInvPi = 0.3183099;

// 1 inside the weather map, falling to 0 over the outer eighth of its half width: where the clouds drawn end.
float cloudEdgeFade(float2 xz) {
    const float2 e = abs((xz - cloud.weatherMap.xy) * cloud.weatherMap.z - 0.5);
    return saturate((0.5 - max(e.x, e.y)) * 16.0);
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

// A slow change from place to place over about six times `size` (m), -1..1. Smooth to all its derivatives: what bends the
// lines of ice must have no corners, and those of a filtered texture do show, as broken lines.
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
    const float amount = cloudWeather(middle, 1.0).w;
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
                               cloudPatches(float2(b.x * 0.8 - b.y * 0.6, b.x * 0.6 + b.y * 0.8), 71000.0, 1.5)) * 0.707;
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
    ice *= each * 7.5;
    const float veil = smoothstep(0.45, 1.0, amount) * 0.16;
    ice = (ice + veil) * smoothstep(0.004, 0.05, dir.y);
    const float T = exp(-ice / (0.35 + 0.65 * dir.y));
    // Ice scatters far forward; a faint ring 22 degrees from the sun, where hexagonal prisms bend the light.
    const float mu = dot(dir, quenchFrame.sunDir.xyz);
    const float ring = exp(-abs(mu - 0.9239) * 90.0) * smoothstep(0.3, 0.8, amount) * 0.10;
    const float3 light = cloudSunlight(cloud.layer.z) * (phaseHG(mu, 0.72) * kInvFourPi * 1.1 + 0.115 + ring * 0.6) +
                         cloud.ambientTop.rgb * 0.55;
    const float4 result = cloudAerial(light * (1.0 - T), T, reach * 0.6, dir);
    const float rim = cloudEdgeFade(middle);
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
    const float large = highTex.SampleGrad(highSampler, at.yx / t.y + 0.4, sheet.along.yx / t.y, sheet.across.yx / t.y).b;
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
    sheet.base = cloudPatches(q0 + move, 97000.0, 1.0) * 0.78 + cloudPatches(q0.yx + move + 7000.0, 21000.0, 0.0) * 0.36 +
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
float cloudPixel() { return length(mul(quenchFrame.invViewProj, float4(0.0, 2.0 * quenchFrame.screen.w, 0.0, 0.0)).xyz); }

#endif

#endif

// ---------------------------------------------------------------- the heaped clouds from above

#if defined(QUENCH_CLOUD_VOLUME) || defined(QUENCH_CLOUD_HEAPS)

// What the shape noises store (cloudnoise.hlsl) as deviations from the mean, and as an even 0..1.
float cloudDeviations(float v) { return (v - 0.5) * 7.0; }
float cloudEven(float v) { return 1.0 / (1.0 + exp(-1.7 * cloudDeviations(v))); }

// What the weather asks for over a place: the weather map, with how the streets of a warm sea thin and thicken its
// cover there in place of the cirrus amount (1 elsewhere). It changes over kilometres, so samples near each other
// share one reading.
float4 cloudColumn(float2 xz) {
    float4 w = cloudWeather(xz, 0.0);
    w.w = 1.0;
    [branch] if (cloud.march.w > 0.5 && w.x > 0.002) {
        // Over a warm sea the wind draws the clouds out and lines them up in streets, with stretches of open water
        // between them.
        float2 pa = cloudAirXz(xz);
        pa -= cloud.air.zw * dot(pa, cloud.air.zw) * 0.24;
        const float bank = cloudEven(shapeTex.SampleLevel(shapeSampler, float3(pa * 0.000035, 0.51), 0.0).r);
        w.w = smoothstep(0.18, 0.68, bank) * 1.63;
    }
    return w;
}

// How much higher than wide a turret of a cloud of this type stands: half an ellipsoid whose height is so many times its
// radius.
float cloudStature(float type) { return byType(type, 0.7, 1.15, 1.9, 2.5); }

#endif

#if defined(QUENCH_CLOUD_HEAPS)

// Heaped clouds are things, not a noise above some level: each stands on the height at which the rising air condenses,
// the same for all, and is a pile of round turrets, high ones in its middle and lower ones around them. A noise cut at
// a level has none of that: its outlines run into each other as winding bands. Here they are drawn as seen from above,
// each with its own size and life: it grows, stands for a while and dissolves, and the next one comes up elsewhere.
//
// Per texel, of the turret that is the highest there, beside the clouds of the nearest one (where two are about as high
// or as near, of both): r the square of the turret's height there (km^2, before cloudStature), going on below its base
// beside it as the same parabola; g its radius (km); b how far the cloud has come: 0 growing .. 1 dissolving; a how
// tall the turret is for its type: small clouds are flat, only great ones tower. Where no turret is near, one is taken
// to be kHeapClear away (km).
static const float kHeapClear = 1.1;
// The sizes: the cells they stand in (m), a cloud's least and greatest radius (m), its turrets.
static const int kHeapSizes = 4;
static const float4 kHeaps[4] = {float4(6400.0, 1150.0, 2150.0, 17.0), float4(3000.0, 480.0, 1080.0, 13.0),
                                 float4(1650.0, 200.0, 440.0, 8.0), float4(880.0, 80.0, 180.0, 5.0)};
// How many lives the clouds of a size live through per unit of the weather's evolution.
static const float4 kHeapLives = float4(0.55, 0.9, 1.5, 2.6);
// How sharp the creases between the turrets of a size are.
static const float4 kHeapCreases = float4(11.0, 36.0, 200.0, 1000.0);

// Three numbers, 0..1, for a cell, one of its lives and a turret.
float3 heapHash(int2 cell, int life, int k) {
    const uint h = quenchWeatherHashBits(cell.x, cell.y, life, uint(k) + 977u);
    return float3(float(h & 1023u), float((h >> 10) & 1023u), float((h >> 20) & 1023u)) * (1.0 / 1023.0);
}

float4 cloud_heaps_fs(FullscreenOut vin) : SV_Target0 {
    // The map repeats over the air: a texel holds the one of its places that is nearest to the middle.
    const float4 square = cloud.noise.x > 0.5 ? cloud.heapFar : cloud.heapNear;
    float2 at = vin.uv * square.w;
    at += round((square.xy - at) * square.z) * square.w;
    const float2 wind = cloud.air.zw;
    const float2 side = float2(-wind.y, wind.x);
    float highest = -kHeapClear;
    float4 sum = float4(-kHeapClear * (0.4 + kHeapClear) * 0.36, 0.2, 0.0, 0.6);
    float2 weights = float2(1.0, 1.0); // y: of the age, which changes slowly from cloud to cloud
    for (int s = 0; s < kHeapSizes; ++s) {
        const float4 size = kHeaps[s];
        const int2 middle = int2(floor(at / size.x));
        for (int c = 0; c < 9; ++c) {
            const int2 cell = middle + int2(c % 3 - 1, c / 3 - 1);
            // The place in its cycle of lives, and what this life is like.
            const float cycle = heapHash(cell, s, 0).x + cloud.shape.z * kHeapLives[s];
            const int life = int(floor(cycle)) * 4 + s;
            const float3 a = heapHash(cell, life, 1);
            const float2 centre = (float2(cell) + 0.5 + (a.xy - 0.5) * 0.7) * size.x;
            const float2 off = at - centre;
            const float reach = 2.0 * size.z * 1.5 + 1100.0;
            if (dot(off, off) > reach * reach) continue;
            const float4 w = cloudColumn(centre + cloud.air.xy);
            const float tower = smoothstep(0.42, 0.62, w.y);
            // Where the sky is fuller there are more of them, and once every cell has one they grow.
            const float want = w.x * w.w / lerp(0.30, 0.42, tower);
            const float used = min(want, 1.0) * (s == 0 ? tower : 1.0);
            const float phase = frac(cycle);
            if (phase >= used) continue;
            const float age = phase / used;
            const float grown = smoothstep(0.0, 0.3, age) * (1.0 - 0.75 * smoothstep(0.68, 1.0, age));
            const float radius = lerp(size.y, size.z, pow(a.z, 1.7)) * (0.35 + 0.65 * grown) *
                                 (1.0 + 0.62 * clamp(want - 1.0, 0.0, 0.8));
            const float dying = smoothstep(0.6, 0.95, age);
            const float tall = lerp(0.5, 1.0, smoothstep(0.15, lerp(0.75, 1.3, tower), radius * 0.001));
            const int turrets = int(size.w);
            const int inner = 1 + (turrets - 1) / 2;
            float angle = heapHash(cell, life, 2).x * 6.2831853;
            for (int i = 0; i < turrets; ++i) {
                const float3 h = heapHash(cell, life, 3 + 2 * i);
                const float3 g = heapHash(cell, life, 4 + 2 * i);
                float2 stand; // from the cloud's middle, in its radii: along the wind, across it
                float r;
                if (i == 0) {
                    stand = (h.xy - 0.5) * 0.7;
                    r = 0.62;
                } else {
                    angle += 2.39996 + (h.x - 0.5) * 1.3;
                    const bool foot = i >= inner;
                    const float away = foot ? 0.72 + 0.50 * h.y : 0.30 + 0.42 * h.y;
                    stand = float2(cos(angle), sin(angle)) * float2(1.25, 0.92) * away;
                    r = foot ? 0.20 + 0.24 * h.z * h.z : 0.34 + 0.26 * h.z;
                }
                // The turrets rise and sink, and one stands higher than another of its width.
                r *= radius * (1.0 + 0.12 * sin(6.2831853 * (g.x + cloud.shape.z * 3.0 * kHeapLives[s])));
                const float stature = tall * (i == 0 ? 1.10 : i < inner ? 0.62 + 0.60 * g.y : 0.55 + 0.35 * g.y);
                const float2 to = (off - (wind * stand.x + side * stand.y) * radius) * 0.001;
                const float inside = r * 0.001 - length(to);
                const float square = inside * (r * 0.002 - inside) * stature * stature;
                const float top = inside > 0.0 ? square : inside;
                const float2 share = exp(float2(-1.0, -0.12) * (kHeapCreases[s] * abs(top - highest)));
                const float4 turret = float4(square, r * 0.001, dying, stature);
                if (top > highest) {
                    highest = top;
                    sum = sum * share.xxyx + turret;
                    weights = weights * share + 1.0;
                } else {
                    sum += turret * share.xxyx;
                    weights += share;
                }
            }
        }
    }
    return sum / weights.xxyx;
}

#endif

// ---------------------------------------------------------------- the volumetric clouds

#if defined(QUENCH_CLOUD_VOLUME)

// The flank of a cloud that the detail cuts into, in deviations of the shape: about 300 m from the outline to where
// nothing reaches any more. One unit of CloudBody::profile is as long as that many deviations are on average.
static const float kCloudFlank = 0.85;
static const float kCloudUnit = 240.0; // m

// The clouds' large shapes at a place.
struct CloudBody {
    float profile;   // <= 0 outside, QUENCH_CLOUD_CUT on the outline the weather map asks for, 1 where no cut reaches;
                     // a unit is about kCloudUnit metres (on a heap)
    float gap;       // the clear air that can be crossed from here without passing a cloud by (m)
    float cut;       // how deep the air cuts in here (cloudCut; the mean before cloudDensity)
    float cover;     // the share of the sky the weather map asks for here
    float heaped;    // 0 a deck .. 1 heaps
    float ht;        // height in its own cloud, 0 base .. 1 the top of the tallest of its type
    float thickness; // of a cloud of its type, base to top (m)
    float over;      // the cloud above the place (m), before a deck's relief (cloudAbove)
    float size;      // the radius of the turret that stands here (km): it carries billows to match
    float rise;      // up to the turret's surface from here, for a place in it; down to it from outside (m, negative)
    float tall;      // 0 a cloud up to a heap .. 1 a tower of kilometres
    float broad;     // the shape's widest swells, in deviations
    float age;       // 0 growing (hard billows) .. 1 dissolving (thin wisps)
    float rain;      // the weather map's precipitation
    float3 air;      // the noises' coordinates (m, moving with the wind)
};

// How much the billows of a cloud move its mean outline, in units of the profile: from half as much out of it to 0.62
// into it. Those of a small cloud are small, or it would be all billows.
float cloudRelief(CloudBody b) {
    return lerp(1.0, 2.2 * saturate(0.25 + b.size) + 1.2 * b.tall * smoothstep(0.4, 1.2, b.size),
                b.heaped);
}

// How much rarer cloud is at a height of its own (0 base .. 1 top) than where it is widest, in deviations of a deck's
// shape: x under its flat base, y the flanks' lean toward the top and its cap.
float2 cloudRise(float ht, float type) {
    const float under = 1.0 - saturate(ht / byType(type, 0.32, 0.06, 0.03, 0.025));
    const float start = byType(type, 0.45, 0.5, 0.6, 0.82);
    const float cap = saturate((ht - start) / (1.0 - start));
    return float2(under * under * byType(type, 1.8, 3.0, 3.0, 3.0),
                  ht * byType(type, 0.0, 1.9, 1.7, 0.5) + cap * cap * byType(type, 2.6, 3.0, 3.2, 3.6));
}

// Where in a texel of the heaps' maps this ray reads them, -0.5..0.5: over the rays the texels melt into each other.
static float2 g_heapPlace = float2(0.0, 0.0);

// The heaps (cloud_heaps_fs) at a place of the air: the near map, the wide one beyond it.
float4 cloudHeap(float2 air) {
    air += g_heapPlace * 39.0;
    const float2 off = abs(air - cloud.heapNear.xy);
    [branch] if (max(off.x, off.y) < QUENCH_CLOUD_HEAPS_NEAR * cloud.heapNear.w)
        return heapTex.SampleLevel(heapSampler, air * cloud.heapNear.z, 0.0);
    return heapFarTex.SampleLevel(heapFarSampler, air * cloud.heapFar.z, 0.0);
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
    b.size = 1.0;
    b.rise = 0.0;
    b.tall = 0.0;
    b.broad = 0.0;
    b.age = 0.0;
    b.rain = 0.0;
    b.air = float3(0.0, 0.0, 0.0);
    const float base = cloud.layer.x;
    if (alt < base || alt > cloud.params.w) return b;
    const float type = w.y;
    const float up = alt - base;
    b.thickness = max(cloudTopOf(type) - base, 1.0);
    b.ht = up / b.thickness;
    b.rain = w.z;
    b.heaped = smoothstep(0.08, 0.26, type);
    b.tall = smoothstep(0.42, 0.8, type);
    b.cover = w.x * w.w;
    // The air's coordinates.
    const float2 pa = float2(xz.x - cloud.air.x, xz.y - cloud.air.y);
    b.air = float3(pa.x, alt, pa.y);

    // A heap: the turret that stands here, half an ellipsoid on the base, and how far inside it the place is (m). Its
    // top leans downwind.
    [branch] if (b.heaped > 0.0 && b.ht < 1.0) {
        // Its flanks wind a little on the way up.
        const float2 bend = sin(float2(up, up) * float2(0.0071, 0.0058) + pa.yx * float2(0.0023, 0.0019)) * 60.0;
        const float4 heap = cloudHeap(pa - cloud.air.zw * (up * 0.16) + bend);
        const float radius = max(heap.g, 0.03);
        // None grows out of the top of its type: a wide one is flatter.
        const float tall = heap.a * heap.a;
        float lift = cloudStature(type);
        const float most = b.thickness * 0.001 / (lift * heap.a);
        lift /= sqrt(1.0 + radius * radius / (most * most));
        const float stature = lift * heap.a;
        // The square of the height of the ellipsoid over the place (below its base beside it), before `lift`. A full
        // sky closes over the gaps between them.
        const float full = smoothstep(0.55, 1.0, b.cover);
        const float square = heap.r + 1.3 * full * tall;
        const float raised = up * 0.001 / lift;
        // The same with the ellipsoid squeezed to a ball.
        const float high = square / tall;
        const float level = raised / heap.a;
        const float aside = max(radius * radius - high, 0.0);
        const float centre = sqrt(aside + level * level) + 1e-4;
        const float inside = (square - raised * raised) / (tall * (radius + centre));
        // The ellipsoid's distance is stretched with its height.
        const float slope = level / stature;
        const float steep = max(sqrt(aside + slope * slope) / centre, 1.0 / stature);
        const float way = inside * 1000.0 / steep;
        b.size = max(radius, full);
        b.rise = way * slope / (centre * steep) * (1.0 - heap.b) * smoothstep(0.1, 0.5, radius);
        // The base is flat, its rim round.
        const float under = 1.0 - saturate(up / 70.0);
        b.profile = way / kCloudUnit + QUENCH_CLOUD_CUT - under * under * 0.55;
        b.gap = max(-way * 0.75 - cloudRelief(b) * 0.4 * kCloudUnit, 0.0);
        b.over = max(sqrt(max(high, 0.0)) * stature * 1000.0 - up, 0.0);
        b.age = heap.b * lerp(0.85, 0.35, smoothstep(0.3, 1.0, b.size));
    }
    [branch] if (b.heaped < 1.0 && b.cover > 0.002) {
        // A deck: the shapes rise slowly (it boils as it evolves) and lean a little.
        const float3 q = float3(pa.x + cloud.air.z * up * 0.15,
                                (alt + cloud.shape.z * 1500.0) * byType(type, 0.8, 0.62, 0.7, 0.8),
                                pa.y + cloud.air.w * up * 0.15) * cloud.shape.x;
        const float4 n = shapeTex.SampleLevel(shapeSampler, q, 0.0);
        // It breaks into closed cells rather than into heaps.
        const float z = cloudDeviations(lerp(n.r, n.g, 0.55 * saturate(1.0 - type * 4.0)));
        const float2 rise = cloudRise(min(b.ht, 1.0), type);
        // From a cover of 0.8 on the gaps close (an overcast deck has no holes).
        const float need =
            cloudQuantile(b.cover) - 1.4 * smoothstep(0.8, 1.0, b.cover) + rise.y + (b.ht < 1.0 ? 0.0 : 100.0);
        const float inner = (z - need) / kCloudFlank + QUENCH_CLOUD_CUT;
        b.broad = cloudDeviations(n.b);
        b.profile = lerp(inner - rise.x / kCloudFlank, b.profile, b.heaped);
        b.gap = lerp(max(-inner, 0.0) * 200.0, b.gap, b.heaped);
        // Going up from here the cloud ends where its flanks have leaned in this far.
        const float over = min(1.0 - saturate(b.ht), max(z - need, 0.0) / max(byType(type, 0.3, 1.9, 1.7, 0.6), 0.3)) *
                           b.thickness;
        b.over = lerp(over, b.over, b.heaped);
        b.age = lerp(smoothstep(0.5, 1.9, b.broad) * saturate(1.6 - 1.8 * b.cover), b.age, b.heaped);
    }
    // The anvil: near the layer's top a cumulonimbus spreads over the blurred map (a wider footprint).
    [branch] if (alt > cloud.layer.y - 1800.0) {
        const float4 wide = cloudWeather(xz, 3.0);
        const float band = smoothstep(cloud.layer.y - 1800.0, cloud.layer.y - 900.0, alt) *
                           (1.0 - smoothstep(cloud.layer.y - 350.0, cloud.layer.y, alt));
        const float anvil = smoothstep(0.8, 1.0, wide.y) * saturate(wide.x * 1.6) * band;
        [branch] if (anvil > 0.002) {
            const float4 n = shapeTex.SampleLevel(shapeSampler, b.air * float3(1.0, 0.8, 1.0) * cloud.shape.x, 0.0);
            const float inner = (cloudDeviations(n.r) - cloudQuantile(anvil)) / kCloudFlank + QUENCH_CLOUD_CUT;
            if (inner > b.profile) {
                b.profile = inner;
                b.size = 1.0;
                b.rise = 0.0;
                b.over = max(b.over, 400.0);
            }
            b.gap = min(b.gap, max(-inner, 0.0) * 200.0);
            b.cover = max(b.cover, anvil);
        }
    }
    return b;
}

// The cloud above a place in a deck: a deck is a field of cells and rolls, a kilometre or two across with smaller ones
// among them, thick and dark in their middles, thin along the seams between them, thicker here and thinner there over
// kilometres. Its shade shows that from below.
float cloudAbove(CloudBody b) {
    const float deck = saturate((1.0 - b.heaped) * 1.25);
    [branch] if (deck <= 0.0) return b.over;
    const float2 wind = cloud.air.zw;
    const float2 r = float2(dot(b.air.xz, wind), dot(b.air.xz, float2(-wind.y, wind.x)) * 0.72) +
                     b.broad * float2(310.0, -240.0);
    const float large = cloudDeviations(shapeTex.SampleLevel(shapeSampler, float3(r / 15500.0, 0.21), 0.0).g);
    const float small = cloudDeviations(shapeTex.SampleLevel(shapeSampler, float3(r.yx / 5900.0 + 0.43, 0.64), 0.0).g);
    const float relief = 0.52 * large + 0.26 * small + 0.40 * b.broad;
    return b.over * lerp(1.0, clamp(exp2(relief * 1.15), 0.28, 3.2), deck);
}

// How deep the air has cut into the cloud's flank here: round billows with creases between them on a growing cloud,
// torn wisps under its base and all over a dissolving one. Fades to the mean far away, where it would only alias;
// close by, a second reading adds the bumps on the bumps.
float cloudCut(CloudBody b, float distance) {
    const float tau = cloud.shape.z;
    // Read at the heap's surface, the billows stand on it. Read at the place itself, many would float in front of it as
    // balls of their own.
    const float3 q = (b.air + float3(tau * 400.0, tau * 1100.0 + b.rise * b.heaped * 0.6, -tau * 300.0)) * cloud.shape.y;
    const float4 n = detailTex.SampleLevel(detailSampler, q, 0.0) - QUENCH_CLOUD_CUT;
    // Great heaps stand on puffs of half a kilometre with smaller ones on them, small ones and decks have finer ones.
    const float great = b.heaped * smoothstep(0.25, 0.7, b.size);
    const float reach = lerp(1.0, 2.2 * saturate(0.25 + b.size), b.heaped);
    const float torn = max(saturate(1.0 - b.ht * b.thickness / 150.0) * 0.6, b.age);
    float cut = lerp(lerp(n.r * lerp(1.0, 0.75, b.heaped), n.b, great), n.g, torn) * reach;
    // The creases between them go deeper than they stand out, and by the base they hardly stand out at all.
    const float foot = saturate(b.ht * b.thickness / 350.0);
    cut *= lerp(1.0, cut < 0.0 ? 0.25 + 0.45 * foot : 1.25, b.heaped);
    [branch] if (b.tall > 0.0) {
        // Turrets the size of a hill with the billows on them.
        const float turrets = detailTex.SampleLevel(detailSampler, q * 0.37 + float3(0.31, 0.07, 0.55), 0.0).r;
        cut += 1.2 * (turrets - QUENCH_CLOUD_CUT) * b.tall * smoothstep(0.4, 1.2, b.size);
    }
    [branch] if (distance < 16000.0) {
        const float4 m = detailTex.SampleLevel(detailSampler, q * 4.3 + 0.19, 0.0) - QUENCH_CLOUD_CUT;
        cut += lerp(lerp(m.r, m.b, great), m.g, torn) * 0.6 *
               (1.0 - smoothstep(6000.0, 16000.0, distance));
    }
    // Far away the billows are too small to draw. The hills that they stand on stay, or a tower on the horizon would be
    // a smooth block.
    const float far = smoothstep(24000.0, 50000.0, distance);
    [branch] if (far > 0.0) {
        const float hills = detailTex.SampleLevel(detailSampler, q * 0.37 + float3(0.31, 0.07, 0.55), 0.0).r;
        const float large = detailTex.SampleLevel(detailSampler, q * 0.21 + float3(0.71, 0.43, 0.13), 0.0).r;
        cut = lerp(cut, (0.8 * (hills - QUENCH_CLOUD_CUT) + 1.0 * (large - QUENCH_CLOUD_CUT)) * saturate(0.2 + b.size), far);
    }
    return QUENCH_CLOUD_CUT + cut;
}

// The density (0..1) of a body. `distance` from the camera (m); without `detail` the cloud as its mean outline has it.
// Notes the cut and the clear air that can be crossed from here in the body.
float cloudDensity(inout CloudBody b, bool detail, float distance) {
    const float relief = cloudRelief(b);
    if (b.profile <= QUENCH_CLOUD_CUT - 0.5 * relief) return 0.0;
    float d = 1.0;
    [branch] if (b.profile < QUENCH_CLOUD_CUT + 0.62 * relief) {
        if (detail) b.cut = cloudCut(b, distance);
        b.gap = max(b.gap, (b.cut - b.profile) * 90.0);
        // From the surface to full density within some 40 m on a growing cloud, over the whole flank on a dissolving
        // one.
        const float sharp = detail ? lerp(8.0, 1.8, b.age) : 2.6;
        d = saturate((b.profile - b.cut) * sharp);
    }
    // Droplets grow as the air rises: thin at the base.
    return d * lerp(0.5, 1.0, saturate(b.ht * b.thickness / 260.0)) * (1.0 - 0.6 * b.age);
}

// The way to the sun from a point in the clouds: x the optical depth over the short steps, y the share of the light
// that the long steps let through, z the cloud on the whole way (m at full density). The first steps are as fine as the
// billows, whose lit and shaded sides are what a cloud looks like; each is several times the last, and all reach about
// 1.4 km. Each is read at `jitter` of its length, so the frames average what lies along the way. A step of hundreds of
// metres reads one place for all its length, a cloud or none, and the light at the sample would be all or nothing from
// frame to frame (grain that the accumulation does not take out). Such a step reads the clouds with wide edges
// instead, as blurred over its length, and takes what it reads for the share of its length that is in a cloud: it lets
// through 1 - share, the mean of all and nothing, whatever the order of scattering. Where the last step is in a cloud,
// the cloud is taken to go on from there up to its top the same way: under a deck and a low sun the way out is tens of
// kilometres long, and the steps alone would let the sun's colour through to the bases.
struct SunWay {
    float depth;   // the optical depth over the short steps
    float through; // the share of the light that the long steps let through
    float metres;  // the cloud on the whole way (m at full density)
    float facing;  // how squarely the cloud's surface here faces the sun: 1 toward it, 0 along its light, -1 away
};

SunWay cloudSunWay(CloudBody here, float2 xz, float alt, float4 column, float3 sun, int steps, float jitter, bool detail,
                   float distance) {
    const float sigma = cloud.shape.w;
    SunWay w;
    w.depth = 0.0;
    w.through = 1.0;
    w.metres = 0.0;
    w.facing = 0.0;
    float weighed = 0.0;
    float way = 0.0;
    float stride = cloud.offset.w;
    float mid = 0.0;
    float d = 0.0;
    CloudBody b;
    for (int i = 0; i < steps; ++i) {
        mid = way + stride * jitter;
        const float2 at = xz + sun.xz * mid;
        // The short steps stay under the sample's own weather.
        if (stride >= 190.0) column = cloudColumn(at);
        b = cloudBody(at, alt + sun.y * mid, column);
        const bool fine = detail && stride < 90.0;
        [branch] if (stride < 190.0) {
            d = cloudDensity(b, fine, distance);
            w.depth += d * sigma * stride;
        } else {
            d = saturate(0.5 + (b.profile - QUENCH_CLOUD_CUT) * clamp(420.0 / stride, 0.45, 2.0)) *
                (b.heaped > 0.0 || b.profile > 0.001 ? 1.0 : 0.0);
            w.through *= 1.0 - d * (1.0 - exp(-sigma * stride));
        }
        // How much nearer the outline that place is than this one.
        const float inside = fine ? here.profile - here.cut : here.profile - QUENCH_CLOUD_CUT;
        const float there = b.cover > 0.0 ? b.profile - (fine ? b.cut : QUENCH_CLOUD_CUT) : -4.0;
        const float share = mid > 16.0 ? (fine ? 1.0 : 0.7) : 0.0;
        w.facing += share * clamp((inside - there) * kCloudUnit / max(mid, 1.0), -1.0, 1.0);
        weighed += share;
        w.metres += d * stride;
        way += stride;
        stride *= cloud.offset.z;
    }
    float above = 0.0;
    [branch] if (d > 0.0) above = max(cloudAbove(b) - sun.y * (way - mid), 0.0) / max(sun.y, 0.05);
    w.through *= 1.0 - d * (1.0 - exp(-sigma * above));
    w.metres += d * above;
    w.facing /= max(weighed, 1.0);
    return w;
}

// The share of the light falling on one side of a cloud that is left, as diffuse light, at an optical depth tau
// into it: droplets absorb nothing and scatter mostly forward, so light is lost only by turning back, slowly (the
// two-stream solution of a layer that scatters without loss, 1 / (1 + (1 - g) tau 3/4) with g near 0.85, here a
// little steeper: a stratus deck of optical depth 8 passes a third, as the ground's light under a closed cover
// assumes, a cumulonimbus a tenth).
float cloudDiffuse(float tau) { return 1.0 / (1.0 + QUENCH_CLOUD_DIFFUSE * tau); }

// The light a cloud sample scatters toward the camera (per unit of extinction), in the scene's units (what a white
// surface would send back):
//
// The first orders of the sun's light, which shape the lit billows, through the octaves of multiple scattering.
//
// The sun's light that has scattered on through the cloud, by all the cloud on the way: it fills the shaded sides and
// falls off slowly, so a small cloud's body is half as bright as its lit side and a great one's a sixth. Under a closed
// cover it comes down through the deck, and the base is as bright as the light it lets through to the ground
// (Clouds.cpp has the same numbers); from a cloud standing alone much of it is lost through the sides.
//
// The sky's light by the cloud above, and what the ground sends up. Every billow hides a part of the sky from the
// crease beside it: the deeper in the flank a sample lies, the less of that light arrives. After sunset the sky
// is as bright near the horizon as overhead, so its light comes from the sides as well, and the billows light each
// other's creases: the cloud is one soft dark body.
float3 cloudScatter(CloudBody b, float density, float2 xz, float alt, float4 column, float mu, int lightSteps,
                    float jitter, bool detail, float distance) {
    const float perMetre = lerp(QUENCH_CLOUD_DEPTH, QUENCH_CLOUD_DEPTH_HEAPED, b.heaped);
    const float closed = smoothstep(0.5, 0.95, b.cover);
    // The folds under a deck: what hangs lower has more cloud above it than the hollows between.
    float fold = 1.0;
    [branch] if (detail && closed * (1.0 - b.heaped) > 0.0) {
        const float4 bellies = detailTex.SampleLevel(detailSampler, b.air * cloud.shape.y * float3(0.62, 0.4, 0.62), 0.0);
        const float hang = (QUENCH_CLOUD_CUT - bellies.b) * 0.75 + (QUENCH_CLOUD_CUT - bellies.g) * 0.35;
        fold = exp2(3.4 * hang * closed * (1.0 - b.heaped) * (1.0 - smoothstep(9000.0, 30000.0, distance)));
    }
    // What rains is deeper than the layer it is drawn in.
    const float over = min(cloudAbove(b) * perMetre * fold * (1.0 + QUENCH_CLOUD_DEPTH_RAIN * b.rain),
                           QUENCH_CLOUD_DEEPEST);
    const float under = min(saturate(b.ht) * b.thickness * perMetre, QUENCH_CLOUD_DEEPEST);
    const float crease = saturate((b.profile - 0.12) * 1.15);
    const float dusk = cloudDusk(alt);
    const float open = 1.0 - 0.5 * (1.0 - dusk) * crease;
    const float down = cloudDiffuse(over);
    const float dome = lerp(down, 0.25 + 0.42 * down, dusk);
    // The sky over a cloud is a deeper blue than the mean of the dome, which holds the pale horizon.
    const float3 deep = dot(cloud.ambientTop.rgb, float3(0.2126, 0.7152, 0.0722)) * float3(0.40, 0.95, 2.27);
    const float3 blue = lerp(cloud.ambientTop.rgb, deep, 0.4) * 0.9;
    float3 S = blue * (dome * lerp(open, 1.0, closed * saturate(over * 0.12))) +
               (cloud.ambientBottom.rgb + blue * 0.45) * (0.4 * cloudDiffuse(under) * open);
    [branch] if (cloud.sun.w > 0.0) {
        const SunWay way =
            cloudSunWay(b, xz, alt, column, quenchFrame.sunDir.xyz, lightSteps, jitter, detail, distance);
        // What has scattered more than once comes back out of the side it went in by, as from a wall: the more
        // squarely that faces the sun, the more of it.
        const float wall = lerp(1.0, 1.5 * pow(smoothstep(-0.7, 1.0, way.facing), 1.6), b.heaped);
        float ms = 0.0;
        float a = 1.0;
        float k = 1.0;
        float e = 1.0;
        for (int i = 0; i < 4; ++i) {
            ms += a * cloudPhase(mu, k) * exp(-way.depth * e) * (i == 0 ? 0.7 : wall);
            a *= 0.66;
            e *= 0.36;
            k *= 0.5;
        }
        // Light that has not yet scattered toward the camera: the thin rims away from the sun are darker.
        const float powder = 1.0 - 0.45 * exp(-1.6 * (way.depth + density * 1.2));
        S += cloudSunlight(alt) *
             (ms * way.through * lerp(powder, 1.0, saturate(mu * 0.5 + 0.5)) * QUENCH_CLOUD_SUN * 0.9);
        const float alone = 0.08 * cloudDiffuse(way.metres * perMetre) * lerp(1.0, open, 0.6);
        const float deck = cloud.sunDeep.w * kInvPi * down * (1.0 - exp(-0.5 * over));
        const float share = lerp(alone, deck, closed);
        // What has gone through a cloud's depth has mixed with the sky's light on the way.
        const float direct = saturate(share * lerp(13.0, 8.0, closed));
        S += cloud.sunDeep.rgb * lerp(float3(0.74, 0.93, 1.24), float3(1.0, 1.0, 1.0), direct) * share;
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
    } else if (outer.x > 0.0) {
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
    float body = field + 0.30 * cells + 0.26 * rows - 0.36 - (up > 0.0 ? 0.55 : 1.3) * up * up;
    [branch] if (detail && body > -0.25)
        body -= (detailTex.SampleLevel(detailSampler, a / 760.0, 0.0).g - QUENCH_CLOUD_CUT) * 0.9;
    return saturate(body * 1.6);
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
    if (field < -0.85) return none;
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

// Marches the clouds along a view ray: premultiplied radiance and transmittance, without the high clouds behind them.
// `where` says where along the ray they are, by the light each step takes out of the ray: x the mean distance (km),
// y the deviation about it (km; a step's share spread evenly over its length), z the weight (1 - transmittance).
// The reprojection follows the mean, and the scene's surfaces take the share of the clouds in front of them from it
// (cloudsInFront). Without `detail` the shapes keep their mean outline (the sky cube's blurred reflections).
//
// Inside a cloud the steps are about as long as light gets there before it scatters, so near billows keep their
// shape, and a small constant share of the distance farther out (at 64 steps 0.45 %: 45 m at 10 km). Clear air is
// crossed in strides, as long as the shapes around say that nothing is near; where one lands in a cloud all the same,
// the march goes back over it and on in fine steps. The jitter moves the whole row along the ray, not each sample
// inside a cell that stays where it is: with fixed cells the light of the first sample inside a cloud depends on where
// the cloud's surface lies in its cell, which no number of frames averages out (fine lines like a map's contours over
// the clouds, each the shell of one step).
float4 marchClouds(float3 dir, float jitter, float lightJitter, int steps, int lightSteps, bool detail,
                   out float3 where) {
    const float2 seg = cloudSegment(dir);
    where = float3(60.0, 0.0, 0.0);
    if (seg.y <= seg.x) return float4(0.0, 0.0, 0.0, 1.0);
    const float rate = 0.288 / float(steps);
    const float finest = 900.0 / float(steps);
    const float mu = dot(dir, quenchFrame.sunDir.xyz);
    const float sigma = cloud.shape.w;
    const float3 cam = quenchFrame.cameraPos.xyz;
    float T = 1.0;
    float3 L = float3(0.0, 0.0, 0.0);
    float depthSum = 0.0;
    float squareSum = 0.0;
    float weight = 0.0;
    float3 last = float3(0.0, 0.0, 0.0);
    float t = seg.x + jitter * max(finest * 4.0, seg.x * rate * 6.0);
    float slow = 0.0;  // up to here in fine steps: a stride has met a cloud there
    float strode = 0.0; // the length of the stride that led here (0: a fine step)
    const int limit = 2 * steps + 16;
    // The weather over the ray, read every kColumnWay and even in between: read in jumps, each one would be a step in
    // the cloud's surface, a rib all around it.
    const float kColumnWay = 180.0;
    float4 first = float4(0.0, 0.0, 0.0, 1.0), next = first, column = first;
    float read = -1e9;     // where along the ray `first` was read; `next` is that far behind it
    bool between = false;  // `next` is read
    float pending = 1.0; // the share of the picture since the light was last followed
    for (int i = 0; i < limit; ++i) {
        // Nothing shows through the last hundredth; the cloud behind it is taken to go on as it is here (left open,
        // that hundredth of the sun's disc shone through a closed deck).
        if (T < 0.01) {
            L += T * last;
            T = 0.0;
            break;
        }
        if (t >= seg.y) break;
        // A ray that grazes many clouds takes longer steps in the end, or it would stop before the last ones.
        const float fine = max(finest, t * rate) * (1.0 + 4.0 * saturate(float(i - steps) / float(steps)));
        const float2 off = dir.xz * t;
        const float alt = cloudAltitude(dot(off, off), cam.y + dir.y * t);
        const float2 xz = cam.xz + off;
        // What is drawn thins out toward the map's edge and ends there (nothing is read past it).
        const float drawn = cloudEdgeFade(xz);
        if (drawn <= 0.0) break;
        [branch] if (t < read || t >= read + kColumnWay) {
            [branch] if (between && t >= read && t < read + 2.0 * kColumnWay) {
                first = next;
                read += kColumnWay;
            } else {
                first = cloudColumn(xz);
                read = t;
            }
            between = false;
        }
        [branch] if (!between && t > read) {
            next = cloudColumn(cam.xz + dir.xz * (read + kColumnWay));
            between = true;
        }
        column = between ? lerp(first, next, (t - read) / kColumnWay) : first;
        CloudBody b = cloudBody(xz, alt, column);
        const float d = drawn * cloudDensity(b, detail, t);
        if (d <= 0.002) {
            const float stride = t < slow ? fine : clamp(b.gap, fine, 1000.0);
            strode = stride > 1.5 * fine ? stride : 0.0;
            t += stride;
            continue;
        }
        if (strode > 0.0) {
            slow = t;
            t -= strode - fine;
            strode = 0.0;
            continue;
        }
        // Thinner cloud, longer steps.
        const float dt = clamp(0.7 / (sigma * d), fine, 3.0 * fine);
        const float Tr = exp(-d * sigma * dt);
        const float absorbed = T * (1.0 - Tr);
        // The light's steps at a place of their own in every step of the march. What the next few hundredths of the
        // picture show is lit alike.
        pending += absorbed;
        [branch] if (pending > 0.03) {
            pending = 0.0;
            last = cloudScatter(b, d, xz, alt, column, mu, lightSteps,
                                0.15 + 0.7 * frac(lightJitter + 0.618034 * float(i + 1)), detail, t);
        }
        L += absorbed * last;
        const float km = t * 0.001;
        const float stepKm = dt * 0.001;
        depthSum += km * absorbed;
        squareSum += (km * km + stepKm * stepKm / 12.0) * absorbed;
        weight += absorbed;
        T *= Tr;
        t += dt;
    }
    const float mean = weight > 1e-4 ? depthSum / weight : seg.y * 0.001;
    const float deviation = weight > 1e-4 ? sqrt(max(squareSum / weight - mean * mean, 0.0)) : 0.0;
    where = float3(mean, deviation, 1.0 - T);
    return cloudAerial(L, T, mean * 1000.0, dir);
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

// The layer's density at a world xz under the weather map's coverage.
float layerDensity(float2 xz, float4 w) {
    if (w.x <= 0.002) return 0.0;
    const float2 pa = cloudAirXz(xz);
    const float tau = cloud.shape.z;
    const float4 n = layerTex.SampleLevel(layerSampler, pa / 9000.0 + float2(tau * 0.05, 0.0), 0.0);
    const float4 m = layerTex.SampleLevel(layerSampler, pa / 2300.0 - float2(0.0, tau * 0.11), 0.0);
    // About normal with mean 0.486 and deviation 0.058 (measured over the tile), spread evenly over 0..1 like the
    // volume's shape: the share above 1 - coverage holds cloud; the fine Worley noise frays the edges.
    const float shape = n.r * 0.5 + n.g * 0.3 + m.g * 0.2;
    const float even = 1.0 / (1.0 + exp(-(shape - 0.486) * 29.2));
    const float c = saturate((even - (1.0 - w.x) + 0.12 * smoothstep(0.8, 1.0, w.x)) * 4.0);
    const float fray = (1.0 - m.a) * 0.3;
    return saturate((c - fray) / (1.0 - fray));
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
    const float2 hit = cloudSphere(quenchFrame.cameraPos.y, dir, height);
    t = over ? hit.x : hit.y;
    if (t <= 0.0) return none;
    const float2 xz = quenchFrame.cameraPos.xz + dir.xz * t;
    float4 w = cloudWeather(xz, 0.0);
    w.x *= cloudEdgeFade(xz);
    const float d = layerDensity(xz, w);
    if (d <= 0.002) return none;
    const float thickness = byType(w.y, 300.0, 1200.0, 2500.0, 4000.0);
    const float od = d * thickness * cloud.shape.w * 0.18;
    const float T = exp(-od);
    const float mu = dot(dir, quenchFrame.sunDir.xyz);
    // The base: the light the layer lets through from above (as the volume's clouds do) and the ground's.
    const float deep = 1.0 / (1.0 + QUENCH_CLOUD_DIFFUSE * od * 2.4);
    float3 S = (cloud.ambientTop.rgb + cloud.sunDeep.rgb * (cloud.sunDeep.w * kInvPi * (1.0 - exp(-1.2 * od)))) * deep +
               cloud.ambientBottom.rgb * 0.5;
    if (over) {
        // The tops: the clear sky's light and the sun's, diffused by the cloud and a little toward it.
        S = cloud.ambientTop.rgb;
        if (cloud.sun.w > 0.0)
            S += cloud.sun.rgb * (saturate(quenchFrame.sunDir.y) * 0.25 + 0.03 + cloudPhase(mu, 1.0) * 0.6);
    } else if (cloud.sun.w > 0.0) {
        const float lightOd = od * lerp(1.6, 0.6, saturate(quenchFrame.sunDir.y * 2.0));
        S += cloud.sun.rgb * (cloudPhase(mu, 1.0) * exp(-lightOd * 0.5) + 0.06 * exp(-lightOd * 0.08)) *
             QUENCH_CLOUD_SUN;
    }
    return cloudAerial(S * (1.0 - T), T, t, dir);
}

#if defined(QUENCH_CLOUD_HIGH)
float4 cloudLayer(float3 dir, float pixel) {
    float t;
    const float4 layer = cloudLayerAlone(dir, t);
    float reach;
    return cloudOver(layer, cloudHigh(dir, pixel, 0.5, 0.5, 10, 1.0, reach));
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
    const int steps = 16;
    const float dh = (top - base) / float(steps);
    float od = 0.0;
    float heightSum = 0.0;
    float squareSum = 0.0;
    for (int i = 0; i < steps; ++i) {
        const float h = base + (float(i) + 0.5) * dh;
        const float2 at = xz + slope * (h - plane);
        CloudBody b = cloudBody(at, h, cloudColumn(at));
        const float d = cloudDensity(b, false, 0.0) * dh / sy;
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
    const float d = layerDensity(p, w);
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
#endif
#if defined(QUENCH_ENTRY_cloud_march_fs) || defined(QUENCH_ENTRY_sky_cube_fs) || defined(QUENCH_ENTRY_sky_clouds_fs)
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
// height above the horizon. Close forks are bright, failed leaders taper off.
float stormBolt(float3 dir, float transmission) {
    const float3 flash = quenchFrame.lightning.xyz;
    const float width = length(flash.xz);
    if (dir.y < 0.0 || width < 0.01 || dot(dir.xz, flash.xz) <= 0.0) return 0.0;
    const float2 axis = flash.xz / width;
    const float x = dot(dir.xz, float2(-axis.y, axis.x));
    const float y = dir.y / max(0.01, flash.y);
    if (abs(x) > 0.65 * flash.y || y > 1.15) return 0.0;
    const float seed = quenchFrame.lightningColor.w;
    // A subpixel core filtered by the pixel footprint. Keep scattered light
    // separate so that increasing flash energy barely widens the white line.
    const float footprint = quenchFrame.screen.w * 0.41;
    const float sigma = sqrt(footprint * footprint + 0.00019 * 0.00019);
    const float multi = hash12(float2(seed, 8.0));
    float glow = 0.0;
    for (int k = 0; k < 3; ++k) {
        if ((k == 1 && multi < 0.35) || (k == 2 && multi < 0.69)) break;
        const float key = seed + float(k) * 67.0;
        const float2 shape = hash22(float2(key, 0.27));
        const float offset = (k == 0 ? 0.0 : (k == 1 ? 1.0 : -1.0)) * (0.13 + 0.16 * shape.x);
        const float lean = (shape.y - 0.5) * 0.24;
        const float bend = channelBend(y, key);
        const float lateral = x - (offset + lean * y) * flash.y;
        const float d = abs(lateral - bend * flash.y);
        const float r = d / sigma;
        float stroke = exp(-0.5 * r * r) + 0.024 * exp(-d * 285.0) + 0.0026 * exp(-d * 57.0);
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
            stroke += (0.082 * exp(-0.82 * dist * dist) + 0.004 * exp(-0.38 * abs(dist))) * taper * taper;
        }
        glow += stroke * (k == 0 ? 1.0 : (k == 1 ? 0.58 : 0.34));
    }
    // A low shelf in front hides the channel. Below the base the cloud
    // image belongs to the storm *behind* the stroke.
    const float visible = lerp(1.0, transmission * transmission, smoothstep(0.29, 0.58, y));
    return glow * visible * (1.0 - smoothstep(0.76, 1.15, y));
}
#endif

#if defined(QUENCH_ENTRY_sky_cube_fs) || defined(QUENCH_ENTRY_sky_clouds_fs)
// The high cloud and mist seen through and under the lower bank. Integrate the
// illumination along the direction to the light, through the actual gaps in the
// accumulated cloud image. The sky cube gets the same deck without screen effects.
float3 stormSky(float3 dir, float4 bank, float shafts) {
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
    const float haze = exp(-h * (11.0 - 4.2 * rain));
    const float glow = exp(-angle * 8.0);
    // Extinction softens the view through rain. Only the backlit part
    // picks up appreciable light. No luminous columns under a dark shelf.
    const float3 mist = quenchFrame.skyHorizon.rgb * 0.81 + cloud.sun.rgb * (glow * 0.026);
    col = lerp(col, mist * 0.36, 1.0 - exp(-rain * 1.55));
    const float seaFog = saturate(quenchFrame.fogParams.x * 1000.0) * quenchFrame.fogColor.w *
                         (1.0 - smoothstep(0.0, 0.058, h));
    const float3 horizon = lerp(mist, hazeColor(dir), seaFog);
    col = lerp(col, horizon * (1.0 - 0.42 * rain * smoothstep(0.0, 0.060, h)), haze);
#if defined(QUENCH_ENTRY_sky_clouds_fs)
    // Add the transient light after cloud accumulation. No stroke in a cached
    // cube face or lingering in the density history on the next frame.
    [branch] if (quenchFrame.lightning.w > 0.0) {
        const float3 flash = quenchFrame.lightning.xyz;
        const float strength = quenchFrame.lightning.w;
        const float separation = max(0.0, 1.0 - dot(dir, flash));
        const float around = exp(-separation * 16.0);
        const float inside = exp(-separation * 54.0) * (0.045 + 1.55 * bank.a + 0.86 * lining);
        const float column = length(dir.xz - flash.xz);
        const float air = exp(-column * 9.0 - h * 3.0) * (0.38 + 0.62 * bank.a);
        col += quenchFrame.lightningColor.rgb * strength *
               (0.032 + around * (0.26 + bank.a) + 3.2 * inside + 3.0 * air);
        col += float3(1.0, 0.92, 0.97) * (stormBolt(dir, bank.a) * strength * 52.0);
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
    float3 where;
    CloudMarchOut o;
    g_heapPlace = frac(float2(hash12(vin.position.xy + 13.1) + cloud.temporal.z * 5.0,
                              hash12(vin.position.yx + 3.7) + cloud.temporal.w * 3.0)) - 0.5;
    [branch] if (cloud.ambientTop.w > 0.5)
        o.color = marchStorm(dir, jitter, int(cloud.march.x), true, where);
    else {
        o.color = marchClouds(dir, jitter, lightJitter, int(cloud.march.x), int(cloud.march.y), true, where);
        [branch] if (o.color.a > 0.01) {
            float reach;
            const float4 upper = cloudHigh(dir, 2.0 * cloudPixel(), jitter, lightJitter, 20, 0.3, reach);
            if (upper.a < 0.999) {
                o.color = cloudOver(o.color, upper);
                const float share = (1.0 - where.z) * (1.0 - upper.a);
                const float all = where.z + share;
                where = float3((where.x * where.z + reach * 0.001 * share) / max(all, 1e-4), where.y, all);
            }
        }
    }
    o.where = float4(where.x * where.z, where.y * where.z, where.z, where.x);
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
// nearest cloud around, so that an outline moves with its cloud, and back by the air's drift) and kept within the range
// of this frame's rays around; what lay far outside it counts less. Where no ray has come through yet (the edge a
// turning view reveals, the first frame) a wide filter over the rays stands in. Where the clouds are along the ray is
// blended over the frames the same way, without the range: each frame's row of steps lies elsewhere along the ray, and
// the frames' mean places a cloud's front finer than a step.
CloudTemporalOut cloud_temporal_fs(FullscreenOut vin) {
    const float2 size = cloud.target.xy;
    const float2 at = vin.uv * size - 0.5 - cloud.offset.xy;
    const int2 p = int2(floor(at + 0.5));
    const float2 scale = cloud.history.xy * cloud.target.zw; // pixels here per pixel of the march
    float4 lo = float4(1e9, 1e9, 1e9, 1e9);
    float4 hi = float4(-1e9, -1e9, -1e9, -1e9);
    float4 sharp = float4(0.0, 0.0, 0.0, 0.0);
    float4 wide = float4(0.0, 0.0, 0.0, 0.0);
    float near = 1e-5;
    float all = 1e-5;
    float4 where = float4(0.0, 0.0, 0.0, 0.0);
    float km = 1e9;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            const int3 k = int3(clamp(p + int2(x, y), int2(0, 0), int2(size) - 1), 0);
            const float4 n = currentTex.Load(k);
            const float4 w = whereTex.Load(k);
            lo = min(lo, n);
            hi = max(hi, n);
            const float2 d = float2(p + int2(x, y)) - at;
            const float2 e = d * scale;
            const float close = exp(-1.7 * dot(e, e));
            const float broad = exp(-1.6 * dot(d, d));
            sharp += n * close;
            near += close;
            wide += n * broad;
            where += w * broad;
            all += broad;
            if (w.b > 0.05) km = min(km, w.a);
        }
    wide /= all;
    where /= all;
    const float share = saturate(near);
    const float4 direct = sharp / near;
    CloudTemporalOut o;
    o.color = lerp(wide, direct, share);
    o.where = float4(where.rgb, share);
    if (cloud.temporal.y <= 0.0) return o;
    const float distance = (km < 1e8 ? km : where.a) * 1000.0;
    const float3 world = quenchFrame.cameraPos.xyz + cloudViewRay(vin.uv) * distance;
    const float4 clip = mul(cloud.prevViewProjStable, float4(world - float3(cloud.drift.x, 0.0, cloud.drift.y), 1.0));
    const float2 ndc = clip.xy / max(clip.w, 1e-6);
    const float2 prevUv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    if (clip.w <= 0.0 || any(prevUv < 0.0) || any(prevUv > 1.0)) return o;
    const float4 before = cloudHistoryAt(prevUv);
    const float4 history = clamp(before, lo, hi);
    const float4 whereBefore = whereHistoryTex.SampleLevel(whereHistorySampler, prevUv, 0.0);
    const float4 beyond = abs(before - history) / (hi - lo + 0.03);
    const float held = whereBefore.a / (1.0 + 3.0 * max(max(beyond.r, beyond.g), max(beyond.b, beyond.a)));
    // Until a ray has come through, the ones beside the pixel say roughly what is there.
    const float beside = 0.06 * saturate(1.0 - held);
    const float sum = held + share + beside;
    o.color = (history * held + direct * share + wide * beside) / sum;
    o.where = float4((whereBefore.rgb * held + where.rgb * (share + beside)) / sum, min(sum, cloud.temporal.x));
    return o;
}
#endif

// In a shallow marine fog bank the sea can vanish well before the first
// cloud. Continue the same height integral into the sky and reflection cube.
float4 cloudHaze(float3 dir) {
    float4 haze = quenchSkyFog(dir);
    const float3 fog = quenchFrame.fogParams.xyz;
    // Reserve this integral for fog confined below the deck. Deep haze
    // already contributes all the way through the cloud march.
    const float shallow = smoothstep(3.0, 5.0, fog.y * (cloud.layer.x - fog.z));
    if (cloud.march.w > 0.5 && shallow > 0.0) {
        const float3 camera = float3(0, quenchFrame.cameraPos.y - fog.z, 0);
        const float depth = fogLayer(fog.x, fog.y, camera, float3(0, max(0.0, dir.y), 0), 5000.0);
        haze.a = max(haze.a, shallow * (1.0 - exp(-depth)));
    }
    return float4(haze.rgb, haze.a * quenchFrame.fogColor.w);
}

// How much of the horizon's haze lies in front of a cloud at this distance (m): all of it far away, where the clouds
// meet the fog, none in front of the cloud that the camera is in.
float cloudBehindHaze(float distance) { return 1.0 - exp(-distance * 0.0006); }

// The sky behind the clouds, as sky_fs draws it (quench/Sky.hlsli), with the clouds over it (at `distance`, m) and the
// horizon haze after them, so that distant clouds meet the fog. Within a few degrees of the horizon, beyond the clouds of the
// weather map, the sky turns toward the cloud bases' grey as the cover closes (the clouds go on past the map): all of
// it below about 3 degrees, where the map's clouds end, or a low sun's glow would show in the gap under a closed deck
// and, through the sky cube's blur, colour every wet surface.
float3 cloudySkyColor(float3 dir, float4 clouds, float distance) {
    float3 col = skyRadiance(dir);
#if defined(QUENCH_ENTRY_sky_clouds_fs) || defined(QUENCH_ENTRY_sky_layer_fs)
    col = quenchVisibleSky(col, dir);
#endif
    col = lerp(col, quenchFrame.overcast.rgb, quenchFrame.overcast.w * saturate(1.5 - abs(dir.y) * 10.0));
    // Under the cloud base the clouds are above the horizon; over it (a camera flying over a sea of clouds) below it
    // too.
    const bool seen = dir.y > -0.02 || quenchFrame.cameraPos.y > cloud.layer.x;
    if (seen) col = col * clouds.a + clouds.rgb;
    // A flash of lightning lights the clouds around it from within, and the air a little everywhere.
    [branch] if (quenchFrame.lightning.w > 0.0 && seen) {
        const float around = exp((dot(dir, quenchFrame.lightning.xyz) - 1.0) * 6.0);
        col += quenchFrame.lightningColor.rgb * (quenchFrame.lightning.w * (around * (1.0 - clouds.a) + 0.1));
    }
    if (quenchFrame.fogParams.x > 0.0) {
        const float4 haze = cloudHaze(dir);
        col = lerp(col, haze.rgb, haze.a * (seen ? lerp(cloudBehindHaze(distance), 1.0, clouds.a) : 1.0));
    }
    return col;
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
        return float4(stormSky(dir, bank, rays), 1.0);
    }
    const float4 where = whereTex.SampleLevel(whereSampler, vin.uv, 0.0);
    const float distance = where.b > 0.002 ? where.r / where.b * 1000.0 : 1e6;
    return float4(cloudySkyColor(dir, cloudTex.SampleLevel(cloudSampler, vin.uv, 0.0), distance), 1.0);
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

// The share `front` of the clouds `c` along a ray (at `distance`, m), for the blend, with the horizon's haze as the sky
// pass lays it over its clouds (cloudySkyColor), so that a cloud looks the same before a ridge and beside it.
float4 cloudsOverScene(float4 c, float front, float3 dir, float distance) {
    const float taken = (1.0 - c.a) * front;
    float3 L = c.rgb * front;
    if (quenchFrame.fogParams.x > 0.0) {
        const float4 haze = cloudHaze(dir);
        L = lerp(L, haze.rgb * taken, haze.a * cloudBehindHaze(distance));
    }
    return float4(L, 1.0 - taken);
}
#endif

#if defined(QUENCH_ENTRY_clouds_over_fs)
Texture2D<float4> cloudTex : QUENCH_TEXTURE(0);
SamplerState cloudSampler : QUENCH_SAMPLER(0);
Texture2D<float4> whereTex : QUENCH_TEXTURE(1);
SamplerState whereSampler : QUENCH_SAMPLER(1);

// The volumetric clouds: the march does not know the scene (it runs before it, and its history would have to follow
// every moving silhouette), so a surface takes the share of the ray's clouds in front of it from where they are
// along the ray (CloudMarchOut::where): none before mean - 1.73 deviations, all past mean + 1.73 (the ends of an
// even spread with that mean and deviation), in proportion between. Right where the ray's clouds lie together, in
// front of the surface or behind it; where a thin cloud before a ridge and a thick one far behind it share a ray,
// the near one is drawn thinner than it is. A surface inside a cloud fades into it over about a step of the march.
float4 clouds_over_fs(FullscreenOut vin) : SV_Target0 {
    const float4 scene = cloudScenePoint(vin.uv);
    if (scene.w <= 0.0) discard;
    // Nothing of the layer between the camera and the surface: most of a scene seen from the ground.
    const float y = quenchFrame.cameraPos.y;
    const float alt = cloudAltitude(dot(scene.xz, scene.xz), y + scene.y);
    if (max(y, alt) < cloud.layer.x || min(y, alt) > cloud.params.w) discard;
    const float4 where = whereTex.SampleLevel(whereSampler, vin.uv, 0.0);
    if (where.b <= 0.002) discard;
    const float mean = where.r / where.b;
    const float spread = max(where.g / where.b, 0.005) * 1.73;
    const float front = saturate((scene.w * 0.001 - (mean - spread)) / (2.0 * spread));
    if (front <= 0.0) discard;
    return cloudsOverScene(cloudTex.SampleLevel(cloudSampler, vin.uv, 0.0), front, scene.xyz / scene.w, mean * 1000.0);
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

#if defined(QUENCH_ENTRY_sky_layer_fs)
// The sky pass with the 2D cloud layer.
float4 sky_layer_fs(FullscreenOut vin) : SV_Target0 {
    const float3 dir = quenchViewRay(vin.uv);
    return float4(cloudySkyColor(dir, cloudLayer(dir, cloudPixel()), 1e6), 1.0);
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
        return float4(stormSky(dir, bank, 0.0), share);
    }
    float4 clouds = marchClouds(dir, jitter, lightJitter, int(cloud.march.x), int(cloud.march.y), true, where);
    [branch] if (clouds.a > 0.01 && dir.y > 0.0) {
        float reach;
        clouds = cloudOver(clouds, cloudHigh(dir, 2.0 / cloud.params.z, jitter, lightJitter, 8, 1.0, reach));
    }
    return float4(cloudySkyColor(dir, clouds, where.x * 1000.0), share);
}
#endif

#if defined(QUENCH_ENTRY_sky_cube_layer_fs)
float4 sky_cube_layer_fs(FullscreenOut vin) : SV_Target0 {
    const float3 dir = quenchCubeDirection(int(cloud.params.y), vin.uv);
    return float4(cloudySkyColor(dir, cloudLayer(dir, 2.0 / cloud.params.z), 1e6), 1.0);
}
#endif
