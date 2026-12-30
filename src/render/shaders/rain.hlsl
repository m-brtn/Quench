// The rain and snow (src/render/Rain.cpp, docs/weather.md, "Rain" and "Snow"): the rain occlusion map and its memory
// (how deep the rain has reached lately) copied into the weather maps, the streaks and splashes of the drops and the
// snow's flakes near the camera (drawn after TAA and upscaling into the output-size image, tested against the scene's
// depth here), and the shafts of rain and snow with the rainbow (marched at half or a quarter of the render size
// after the HDR pass, smoothed there, then blended into the render-size HDR image).
//
// The streaks are procedural: a fixed set of drops in a box around the camera, each falling with the rain's velocity
// from a place of its own and wrapped around the box, so nothing is simulated or stored; the wind's gusts and eddies
// carry it off that path by their offset there (quench/Wind.hlsli) and turn its streak. A drop is drawn where the
// weather's rain there (its precipitation times the share that falls as rain) is above its own random threshold and
// the rain occlusion map lets the rain reach it. Its streak is the path it moved along past the camera during an
// exposure (a sixtieth of a second), a soft capsule as wide as the drop and the lens's blur of it, at least a pixel and a half (its
// opacity thinned by its width below that), mostly transparent, lit by the sky and the ground it refracts and the sun
// it sends forward. The splashes spread briefly along the highest surface in the rain map; a jet or satellite
// breaks off some of the impacts. The flakes are the same with the snow's velocity, a flutter of their own and the
// snowfall's share: small soft discs, drawn out a little along their motion, lit as white diffuse scatterers.
//
// Bindings: uniform slot 0 FrameUniforms (quench/Frame.hlsli), slot 1 RainUniforms (RainUniforms.h), vertex and
// fragment; rain_shafts_fs also slot 2 WeatherUniforms (quench/WeatherField.h); the drops' and the flakes' vertex
// entries also slot 2 LightUniforms (quench/SceneUniforms.h), the frame's local lights; textures per entry below.

#include "quench/Bindings.hlsli"
#include "quench/Clouds.hlsli"
#include "quench/Common.hlsli"
#include "quench/Fog.hlsli"
#include "quench/Frame.hlsli"
#include "quench/Fullscreen.hlsli"
#include "quench/Rain.hlsli"
#include "quench/SceneUniforms.h"
#include "quench/Wind.hlsli"

#include "RainUniforms.h"

cbuffer RainBlock : QUENCH_UNIFORM(1) {
    RainUniforms rain;
};

// ---------------------------------------------------------------- the occlusion map

#if defined(QUENCH_ENTRY_rain_memory_fs)
Texture2D<float> occlusionTex : QUENCH_TEXTURE(0);
SamplerState occlusionSampler : QUENCH_SAMPLER(0);
Texture2D<float> memoryTex : QUENCH_TEXTURE(1);
SamplerState memorySampler : QUENCH_SAMPLER(1);

// A world point of the occlusion map: its uv (0..1, top left 0, 0) and depth through an inverse of its view-projection.
float3 rainMapWorld(float4x4 invViewProj, float2 uv, float depth) {
    return mul(invViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0)).xyz;
}

// A texel of the memory of the occlusion map (docs/weather.md, "Rain"): the depth along the rain down to which the
// rain has reached lately. The rain wets a surface where it reaches it and leaves it wet when something comes between
// for a while: a palm's crown or an awning that sways in the gusts throws a rain shadow that moves every frame, and
// the ground under it is wet all the same. So the remembered depth goes down at once to where the rain reaches now and
// comes up toward the highest surface only slowly, where the rain no longer reaches (the surfaces there dry). The
// last frame's memory is read where this frame's highest surface lay in the last frame's map (the map moves with the
// camera and turns with the rain), and its depth is taken back to this frame's map; a ray new in the map starts at
// its highest surface.
float rain_memory_fs(FullscreenOut vin) : SV_Target0 {
    const float top = occlusionTex.SampleLevel(occlusionSampler, vin.uv, 0.0);
    [branch] if (rain.memory.x <= 0.0) return top;
    const float3 world = rainMapWorld(rain.invRainViewProj, vin.uv, top);
    const float3 before = mul(rain.previousRainViewProj, float4(world, 1.0)).xyz;
    const float2 uv = float2(before.x * 0.5 + 0.5, 0.5 - before.y * 0.5);
    [branch] if (any(uv < 0.0) || any(uv > 1.0)) return top;
    const float remembered = memoryTex.SampleLevel(memorySampler, uv, 0.0);
    const float3 reached = rainMapWorld(rain.previousInvRainViewProj, uv, remembered);
    const float deep = mul(rain.rainViewProj, float4(reached, 1.0)).z;
    return max(top, lerp(deep, top, rain.memory.y));
}
#endif

#if defined(QUENCH_ENTRY_rain_map_fs)
Texture2D<float> occlusionTex : QUENCH_TEXTURE(0);
SamplerState occlusionSampler : QUENCH_SAMPLER(0);
Texture2D<float> memoryTex : QUENCH_TEXTURE(1);
SamplerState memorySampler : QUENCH_SAMPLER(1);

// A texel of the rain occlusion map's region of the weather maps: r the depth along the rain of the highest surface,
// g the depth down to which the rain has reached lately (rain_memory_fs).
float4 rain_map_fs(FullscreenOut vin) : SV_Target0 {
    return float4(occlusionTex.SampleLevel(occlusionSampler, vin.uv, 0.0),
                  memoryTex.SampleLevel(memorySampler, vin.uv, 0.0), 0.0, 1.0);
}
#endif

// ---------------------------------------------------------------- the drops

// 0..1 from an integer (PCG).
float rainRandom(uint v) {
    const uint state = v * 747796405u + 2891336453u;
    const uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return float((word >> 22u) ^ word) * (1.0 / 4294967296.0);
}

struct RainDropOut {
    float4 position : SV_Position;
    float4 coord : TEXCOORD0; // streaks: across, along, length in radii, variation; impacts: local xy, age, kind + seed
    float4 color : TEXCOORD1; // the light it sends toward the camera, its opacity
};

// The two triangles of a quad: x -1..1, y 0..1.
static const float2 kRainCorners[6] = {float2(-1.0, 0.0), float2(1.0, 0.0), float2(-1.0, 1.0),
                                       float2(-1.0, 1.0), float2(1.0, 0.0), float2(1.0, 1.0)};

// The light of a drop at P: the sky and the ground it refracts toward the camera, and the sun it scatters forward
// where the clouds let the sun through.
float3 rainDropLight(Texture2D<float4> maps, SamplerState s, float3 P) {
    float3 light = rain.light.rgb;
    [branch] if (rain.sun.w > 0.0) {
        const float3 toCamera = normalize(quenchFrame.cameraPos.xyz - P);
        const float forward = phaseHG(dot(-toCamera, quenchFrame.sunDir.xyz), 0.7) * rain.sun.w;
        light += rain.sun.rgb * quenchCloudShadow(maps, s, P, 1.0 - quenchFrame.overcast.w) * forward;
    }
    return light;
}

RainDropOut rainCulled() {
    RainDropOut o;
    o.position = float4(-2.0, -2.0, -2.0, 1.0); // outside the clip volume: all six corners, no area
    o.coord = 0.0;
    o.color = float4(0.0, 0.0, 0.0, 0.0);
    return o;
}

#if defined(QUENCH_ENTRY_rain_streak_vs) || defined(QUENCH_ENTRY_rain_splash_vs) || defined(QUENCH_ENTRY_rain_flake_vs)
Texture2D<float4> mapsTex : QUENCH_TEXTURE(0);
SamplerState mapsSampler : QUENCH_SAMPLER(0);

// The frame's local lights, as the surfaces have them (quench/SceneUniforms.h). Of them the point and spot lights
// light the drops and the flakes: at night rain shows where a lamp's light falls through it, brightest toward the
// lamp, and hardly anywhere else. Without shadows: a lamp behind a wall lights the rain in front of it.
cbuffer RainLightBlock : QUENCH_UNIFORM(2) {
    LightUniforms rainLights;
};

// The nearest a drop is taken to be to a lamp (m): a point's light grows without bound toward the point.
static const float kRainLampNear = 0.3;

// The light of the point and spot lights that a drop or flake at P sends toward the camera: `forward` of their
// irradiance there in the lobe the sun's light takes through a drop (Henyey-Greenstein, g 0.7), `around` of it to
// every side.
float3 rainLampLight(float3 P, float forward, float around) {
    const int lights = int(rainLights.count.x);
    float3 sum = float3(0.0, 0.0, 0.0);
    [branch] if (lights > 0 && forward + around > 0.0) {
        const float3 toCamera = normalize(quenchFrame.cameraPos.xyz - P);
        for (int k = 0; k < lights; ++k) {
            const LocalLight light = rainLights.lights[k];
            const int type = int(light.color.w);
            if (type != 1 && type != 2) continue;
            const float3 toLight = light.positionRange.xyz - P;
            const float d2 = dot(toLight, toLight);
            const float range = light.positionRange.w;
            if (d2 >= range * range) continue;
            // The window to zero at its range and a spot's cone, as the surfaces have them.
            const float r = d2 / max(range * range, 1e-6);
            const float window = saturate(1.0 - r * r);
            float share = window * window;
            const float3 from = -toLight * rsqrt(max(d2, 1e-6)); // the way its light travels here
            if (type == 2) {
                const float t = saturate((dot(from, light.direction.xyz) - light.direction.w) * light.cone.x);
                share *= t * t;
            }
            float3 arrives = light.color.rgb * (share / max(d2, kRainLampNear * kRainLampNear));
            // A lamp under the sea's level lights what is over it through the water, which takes its share on the
            // part of the straight way that is under the level (the surface's bending of the light is left out).
            const float sunk = rain.water.w - light.positionRange.y;
            [branch] if (sunk > 0.0) {
                const float rise = P.y - light.positionRange.y;
                arrives *= exp(-rain.water.rgb * (sqrt(d2) * (rise > sunk ? sunk / rise : 1.0)));
            }
            sum += arrives * (phaseHG(dot(from, toCamera), 0.7) * forward + around);
        }
    }
    return sum;
}
#endif

#if defined(QUENCH_ENTRY_rain_streak_vs)
// A streak is drawn at least this many pixels wide, its opacity thinned by its width below that (a thinner quad
// would flicker from pixel to pixel as the drop moves).
static const float kStreakMinPixels = 1.5;

RainDropOut rain_streak_vs(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    const uint id = iid * 8u;
    // The drops near the camera, which show as streaks, in a smaller box of their own, more of them in less room:
    // the rain grows denser toward the camera there and fades into the sparser, larger box around it.
    const float4 box = float(iid) < rain.streaks.x ? rain.nearBox : rain.box;
    const float side = box.w * 2.0;
    const float3 velocity = rain.fall.xyz * lerp(0.85, 1.15, rainRandom(id + 3u));
    // A fixed place in a lattice of the box's size, moved by the fall and wrapped around the box's centre.
    const float3 start = float3(rainRandom(id), rainRandom(id + 1u), rainRandom(id + 2u)) * side;
    const float3 moved = start + velocity * rain.fall.w - box.xyz;
    const float3 carried = box.xyz + (frac(moved / side) - 0.5) * side;
    // Gusts and eddies carry it off its mean path.
    const QuenchWind wind = quenchWindAt(carried);
    const float3 head = carried + wind.offset;
    const float dist = length(head - quenchFrame.cameraPos.xyz);
    float fade = saturate(1.0 - dist * dist / (box.w * box.w));
    if (fade <= 0.0) return rainCulled();
    const float4 weather = quenchWetnessAt(mapsTex, mapsSampler, head.xz);
    const float intensity = weather.b * weather.a * quenchFallReach(head.y);
    if (rainRandom(id + 4u) >= intensity) return rainCulled();
    if (quenchRainExposure(mapsTex, mapsSampler, head) < 0.5) return rainCulled();

    // A drop travels with its fall and the local gust over the shutter interval. Differencing offsets at two
    // heights also subtracts the long-term deflections of distinct air parcels, metres apart in a surface gust.
    // Seen from an aircraft or a fast boat the drops come at the lens: the camera's own way counts as well.
    const float3 tail = head - (velocity + wind.gust - rain.travel.xyz) * rain.streaks.y;
    const float4 c0 = mul(rain.viewProjStable, float4(head, 1.0));
    const float4 c1 = mul(rain.viewProjStable, float4(tail, 1.0));
    // The lens's near fade uses optical depth at both endpoints, as the projected width and length do.
    fade *= smoothstep(0.3, rain.lens.w, min(c0.w, c1.w));
    if (fade <= 0.0) return rainCulled();
    const float2 halfSize = 0.5 * rain.target.xy;
    float2 axis = (c1.xy / c1.w - c0.xy / c0.w) * halfSize;
    const float pixels = sqrt(dot(axis, axis));
    axis = pixels > 1e-3 ? axis / pixels : float2(0.0, -1.0);
    const float2 across = float2(-axis.y, axis.x);
    // In pixels: the drop (bigger in heavier rain), the lens's blur of it (focused at lens.y: drops nearer and much
    // farther are out of focus) and the width drawn. Its light spreads over the blur, and below the least width over
    // that: a near drop is a wide, faint smear, a distant one a faint thread.
    const float diameter = lerp(rain.streaks.z, rain.streaks.w, intensity) * lerp(0.7, 1.3, rainRandom(id + 5u));
    const float sharp = diameter * rain.light.w / c0.w;
    const float blur = rain.lens.x * rain.light.w * abs(1.0 / c0.w - 1.0 / rain.lens.y);
    const float drawn = max(sharp + blur, kStreakMinPixels);
    const float radius = drawn * 0.5;

    // A capsule from the head back to the tail: x across (-1..1 of its radius), y along (in radii, 0 at the head, z at
    // the tail).
    const float2 corner = kRainCorners[vid];
    const float along = lerp(-radius, pixels + radius, corner.y);
    const float2 ndc = c0.xy / c0.w + (across * (corner.x * radius) + axis * along) / halfSize;
    // In NDC with w = 1: the depth (z / w is linear along a line on the screen) between the head's and the tail's.
    const float depth = lerp(c0.z / c0.w, c1.z / c1.w, saturate(along / max(pixels, 1e-3)));

    RainDropOut o;
    o.position = float4(ndc, depth, 1.0);
    o.coord = float4(corner.x, along / radius, pixels / radius, rainRandom(id + 6u));
    // During an exposure the drop only covers a given pixel while its blurred disc sweeps past it.
    const float shutterShare = drawn / (drawn + pixels);
    const float opacity = rain.lens.z * (sharp / drawn) * shutterShare * fade;
    const float3 light = rainDropLight(mapsTex, mapsSampler, head) + rainLampLight(head, rain.lamps.x, rain.lamps.y);
    o.color = float4(light * opacity, opacity);
    return o;
}
#endif

#if defined(QUENCH_ENTRY_rain_splash_vs)
RainDropOut rain_splash_vs(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    const float phase = rain.fall.w / rain.splashes.z + rainRandom(iid * 4u);
    const float age = frac(phase);
    const uint seed = iid * 9781u + uint(int(floor(phase))) * 6271u;
    const float mass = rainRandom(seed + 3u), variant = rainRandom(seed + 4u);
    // The first disc is a short-lived sheet thrown sideways along the surface. A minority of drops rebound in a
    // narrow jet or eject a satellite. Cull expired and absent parts before looking up surface or lighting.
    const uint part = vid < 6 ? 0u : (variant < 0.32 ? 1u : 2u);
    if ((part == 0u && age > 0.37 + 0.16 * mass) || (part > 0u && (age < 0.13 || variant > 0.55))) return rainCulled();
    const float side = rain.splashes.y * 2.0;
    const float2 place = float2(rainRandom(seed), rainRandom(seed + 1u));
    const float2 xz = quenchFrame.cameraPos.xz + (frac(place - quenchFrame.cameraPos.xz / side) - 0.5) * side;
    // Where the rain through that place meets the highest surface.
    const float3 m = quenchRainMapPos(float3(xz.x, quenchFrame.cameraPos.y, xz.y));
    if (any(m.xy < 0.0) || any(m.xy > 1.0)) return rainCulled();
    // Unproject a real hit at its own texel centre. Filtering depths across a palm, canopy or roof edge would
    // place the impact on an imaginary surface halfway between that object and the ground.
    const int mapSize = QUENCH_WETNESS_ROW - QUENCH_RAIN_MAP_ROW;
    const int2 cell = min(int2(m.xy * float(mapSize)), mapSize - 1);
    const int2 atlasCell = cell + int2(0, QUENCH_RAIN_MAP_ROW);
    const float top = mapsTex.Load(int3(atlasCell, 0)).r;
    if (top > 0.999) return rainCulled();
    const float2 uv = (float2(cell) + 0.5) / float(mapSize);
    const float4 h = mul(rain.invRainViewProj, float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), top, 1.0));
    float3 ground = h.xyz / h.w;
    // On continuous ground, spread impacts throughout the texel instead of stamping crowns on a 25 cm grid.
    // At a silhouette even a single corner off the surface invalidates that footprint.
    const float2 sub = m.xy * float(mapSize) - (float2(cell) + 0.5);
    const int2 neighbour = clamp(cell + int2(sign(sub)), 0, mapSize - 1);
    const int2 step = neighbour - cell;
    const float zX = mapsTex.Load(int3(atlasCell + int2(step.x, 0), 0)).r;
    const float zY = mapsTex.Load(int3(atlasCell + int2(0, step.y), 0)).r;
    const float zXY = mapsTex.Load(int3(atlasCell + step, 0)).r;
    const float2 clipStep = float2(2.0, -2.0) * float2(step) / float(mapSize);
    const float3 Px = mul(rain.invRainViewProj, float4(clipStep.x, 0.0, zX - top, 0.0)).xyz;
    const float3 Py = mul(rain.invRainViewProj, float4(0.0, clipStep.y, zY - top, 0.0)).xyz;
    const float hXY = mul(rain.invRainViewProj, float4(clipStep, zXY - top, 0.0)).y;
    const bool continuous = max(max(abs(Px.y), abs(Py.y)), abs(hXY)) <= rain.splashes.w;
    if (continuous) {
        const float z = lerp(lerp(top, zX, abs(sub.x)), lerp(zY, zXY, abs(sub.x)), abs(sub.y));
        const float4 hit = mul(rain.invRainViewProj, float4(m.x * 2.0 - 1.0, 1.0 - m.y * 2.0, z, 1.0));
        ground = hit.xyz / hit.w;
    }
    const float4 weather = quenchWetnessAt(mapsTex, mapsSampler, ground.xz);
    if (rainRandom(seed + 2u) >= weather.b * weather.a * quenchFallReach(ground.y)) return rainCulled();
    const float3 toCamera = quenchFrame.cameraPos.xyz - ground;
    const float dist = length(toCamera);
    const float fade = saturate(1.0 - dist / rain.splashes.y) * saturate(dist - 0.5);
    if (fade <= 0.0) return rainCulled();

    const float3 V = toCamera / dist;
    const float3 right = normalize(cross(float3(0.0, 1.0, 0.0), V) + float3(1e-4, 0.0, 0.0));
    const float2 corner = kRainCorners[vid % 6u];
    const float angle = 6.2831853 * rainRandom(seed + 5u);
    const float2 axis = float2(cos(angle), sin(angle)), across = float2(-axis.y, axis.x);
    float2 coord = float2(corner.x, 2.0 * corner.y - 1.0);
    float3 world = ground;
    float coverage = fade;
    if (part == 0u) {
        const float life = age / (0.37 + 0.16 * mass);
        const float width = lerp(0.010, 0.033, mass) * sqrt(max(life, 0.005));
        const float2 d = width * (axis * coord.x + across * (0.62 + 0.28 * variant) * coord.y);
        world.xz += d;
        // Keep the film on the sampled patch's tangent plane, including the slanted rain-map projection.
        const float3 N = cross(Px, Py);
        if (continuous && abs(N.y) > 0.1 * length(N)) world.y += clamp(-dot(N.xz, d) / N.y, -width, width);
        coverage *= (1.0 - life) * 0.64;
    } else if (part == 1u) {
        const float life = saturate((age - 0.13) / (0.77 - 0.20 * mass));
        const float rise = 4.0 * life * (1.0 - life);
        const float height = lerp(0.009, 0.035, mass) * rise;
        const float width = lerp(0.0025, 0.0065, mass) * (1.0 - 0.45 * life);
        world += right * (width * corner.x) + float3(0, height * corner.y, 0);
        world.xz += axis * (height * corner.y * (variant - 0.15));
        coord.y = corner.y;
        coverage *= rise;
    } else {
        const float t = max(0.0, age - 0.13) * rain.splashes.z;
        const float height = t * (lerp(0.34, 0.68, mass) - 4.905 * t);
        if (height <= 0.0) return rainCulled();
        const float radius = lerp(0.0008, 0.0022, mass);
        world.xz += t * axis * (0.18 + 0.40 * variant);
        world.y += height;
        // Fractional coverage keeps a millimetre droplet faint as its image falls below a pixel.
        const float minRadius = 0.65 * max(0.1, mul(rain.viewProjStable, float4(world, 1.0)).w) / rain.light.w;
        const float drawn = max(radius, minRadius);
        world += drawn * (right * coord.x + cross(V, right) * coord.y);
        coverage *= (radius * radius) / (drawn * drawn);
    }
    // Move toward the eye only along the sample ray to cover the map's half-float depth quantisation.
    world += V * 0.05;
    RainDropOut o;
    o.position = mul(rain.viewProjStable, float4(world, 1.0));
    o.coord = float4(coord, age, float(part) + 0.99 * rainRandom(seed + 6u));
    const float3 light = rainDropLight(mapsTex, mapsSampler, ground) + rainLampLight(ground, rain.lamps.x, rain.lamps.y);
    o.color = float4(light, coverage);
    return o;
}
#endif

#if defined(QUENCH_ENTRY_rain_flake_vs)
// Flakes are drawn out along their motion over this long (s), and at least this many pixels across.
static const float kFlakeExposure = 0.012;
static const float kFlakeMinPixels = 1.5;

RainDropOut rain_flake_vs(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    const uint id = iid * 16u + 2654435769u;
    const float extent = rain.flakes.y;
    const float side = extent * 2.0;
    const float3 centre = quenchFrame.cameraPos.xyz + float3(0.0, extent * 0.3, 0.0);
    // Each flake falls at a speed of its own with the wind, and flutters on a small loop as it falls.
    const float t = rain.fall.w;
    const float3 velocity =
        float3(rain.snowFall.x, rain.snowFall.y * lerp(0.7, 1.3, rainRandom(id + 3u)), rain.snowFall.z);
    const float rate = lerp(1.2, 2.6, rainRandom(id + 5u));
    const float phase = rainRandom(id + 6u) * 6.2831853;
    const float reach = lerp(0.08, 0.3, rainRandom(id + 7u));
    const float3 flutter = float3(sin(t * rate + phase), 0.0, cos(t * rate * 0.8 + phase * 1.3)) * reach;
    const float3 start = float3(rainRandom(id), rainRandom(id + 1u), rainRandom(id + 2u)) * side;
    const float3 moved = start + velocity * t + flutter - centre;
    const float3 carried = centre + (frac(moved / side) - 0.5) * side;
    const QuenchWind wind = quenchWindAt(carried);
    const float3 P = carried + wind.offset;
    const float dist = length(P - quenchFrame.cameraPos.xyz);
    // A flake right before the lens is a faint blur, not a bar across the picture.
    const float fade = saturate(1.0 - dist * dist / (extent * extent)) * saturate((dist - 0.35) * 1.1);
    if (fade <= 0.0) return rainCulled();
    const float4 weather = quenchWetnessAt(mapsTex, mapsSampler, P.xz);
    if (rainRandom(id + 4u) >= weather.b * (1.0 - weather.a) * quenchFallReach(P.y)) return rainCulled();
    if (quenchRainExposure(mapsTex, mapsSampler, P) < 0.5) return rainCulled();

    // Its motion now (the fall, the wind with its gusts and the flutter's) past the camera over the exposure, in pixels
    // on the screen.
    const float3 now = velocity + wind.gust +
                       float3(cos(t * rate + phase), 0.0, -0.8 * sin(t * rate * 0.8 + phase * 1.3)) * (reach * rate);
    const float4 c0 = mul(rain.viewProjStable, float4(P, 1.0));
    const float4 c1 = mul(rain.viewProjStable, float4(P - (now - rain.travel.xyz) * kFlakeExposure, 1.0));
    if (c0.w < 0.1 || c1.w < 0.1) return rainCulled();
    const float2 halfSize = 0.5 * rain.target.xy;
    float2 axis = (c1.xy / c1.w - c0.xy / c0.w) * halfSize;
    const float streak = sqrt(dot(axis, axis));
    axis = streak > 1e-3 ? axis / streak : float2(0.0, -1.0);
    const float2 across = float2(-axis.y, axis.x);
    const float pixels = rain.flakes.z * lerp(0.6, 1.4, rainRandom(id + 8u)) * rain.light.w / sqrt(c0.w * c1.w);
    const float radius = max(pixels, kFlakeMinPixels) * 0.5;

    // A capsule from the flake back along its motion: x across (-1..1 of its radius), y along (in radii, 0 at the
    // flake, z at the end of its motion).
    const float2 corner = kRainCorners[vid];
    const float along = lerp(-radius, streak + radius, corner.y);
    // Its depth runs from end to end, as a rain streak's does: past a fast camera the ends lie a metre apart.
    const float2 ndc = c0.xy / c0.w + (across * (corner.x * radius) + axis * along) / halfSize;
    const float depth = lerp(c0.z / c0.w, c1.z / c1.w, saturate(along / max(streak, 1e-3)));
    RainDropOut o;
    o.position = float4(ndc, depth, 1.0);
    o.coord = float4(corner.x, along / radius, streak / radius, 0.0);
    // Opaque, thinned below its least size by its area and spread along its motion.
    const float small = min(pixels / kFlakeMinPixels, 1.0);
    const float spread = sqrt(2.0 * radius / (2.0 * radius + streak));
    const float opacity = 0.9 * small * small * spread * fade;
    float3 light = rain.flakeLight.rgb;
    [branch] if (rain.sun.w > 0.0) light += rain.sun.rgb * quenchCloudShadow(mapsTex, mapsSampler, P, 1.0 - quenchFrame.overcast.w) * rain.flakes.w;
    // A flake is a white diffuse scatterer for a lamp's light as for the sun's.
    light += rainLampLight(P, 0.0, rain.flakes.w);
    o.color = float4(light * opacity, opacity);
    return o;
}
#endif

#if defined(QUENCH_ENTRY_rain_streak_fs) || defined(QUENCH_ENTRY_rain_splash_fs) || defined(QUENCH_ENTRY_rain_flake_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);

// Whether the scene is in front of a fragment (reversed depth: nearer is greater).
bool rainHidden(float4 position) {
    return depthTex.SampleLevel(depthSampler, position.xy * rain.target.zw, 0.0) > position.z;
}
#endif

#if defined(QUENCH_ENTRY_rain_streak_fs) || defined(QUENCH_ENTRY_rain_splash_fs)
Texture2D<float4> behindTex : QUENCH_TEXTURE(1);
SamplerState behindSampler : QUENCH_SAMPLER(1);

// Clear water over the image: a drop bends the light from behind and around it toward the camera. Where what is
// behind it is about as bright as the light around (the sky by day), the drop shows its own light in its place: a
// faint line, darker or brighter. Where it is much brighter than that (a lamp's glow in the water at night, a lit
// window, the sun's glitter), most of what the drop gathers is that light: it takes from what is behind it at most as
// much as it sends itself, so a drop in the dark draws no dark line over a light. `color`: the light it sends toward
// the camera times its opacity, and that opacity.
float4 rainOver(float4 position, float4 color) {
    const float3 behind = behindTex.SampleLevel(behindSampler, position.xy * rain.target.zw, 0.0).rgb;
    return float4(max(color.rgb, behind * color.a - color.rgb), color.a);
}
#endif

#if defined(QUENCH_ENTRY_rain_streak_fs)
// The defocused disc, integrated along its short exposure. Changing orientation as it falls gives a weak
// glint within the trail, with the strongest refraction near one end instead of a uniformly painted segment.
float4 rain_streak_fs(RainDropOut vin) : SV_Target0 {
    if (rainHidden(vin.position)) discard;
    const float y = vin.coord.y;
    const float dy = y < 0.0 ? y : max(y - vin.coord.z, 0.0);
    const float t = saturate(y / max(vin.coord.z, 1e-3));
    const float glint = 1.0 - abs(t - (0.18 + 0.64 * vin.coord.w));
    const float d = saturate(1.0 - (vin.coord.x * vin.coord.x + dy * dy));
    return rainOver(vin.position, vin.color * (d * d * (0.40 + 0.60 * glint * glint)));
}
#endif

#if defined(QUENCH_ENTRY_rain_splash_fs)
float4 rain_splash_fs(RainDropOut vin) : SV_Target0 {
    if (rainHidden(vin.position)) discard;
    const float2 p = vin.coord.xy;
    const int kind = int(vin.coord.w);
    const float seed = frac(vin.coord.w);
    float cover, reflection;
    float2 refractOffset;
    if (kind == 0) {
        // The low sheet rolls out unevenly. It distorts the underlying finish and briefly shades its centre.
        const float2 warped = p + 0.13 * float2(p.y * p.y, p.x * p.y) * (2.0 * seed - 1.0);
        const float r2 = dot(warped, warped);
        cover = saturate((1.0 - r2) * 1.8);
        reflection = 0.025 + 0.11 * saturate(r2);
        refractOffset = warped * 1.4;
    } else if (kind == 1) {
        const float width = lerp(1.0, 0.23 + seed * 0.22, p.y);
        const float x = p.x / width;
        cover = saturate(1.0 - x * x) * saturate((1.0 - p.y) * 3.0);
        reflection = 0.055 + 0.25 * saturate(x * x);
        refractOffset = float2(x, p.y) * 1.6;
    } else {
        const float r2 = dot(p, p);
        cover = saturate(1.0 - r2);
        reflection = 0.24 + 0.24 * saturate(r2);
        refractOffset = p;
    }
    const float3 behind = behindTex.SampleLevel(behindSampler, vin.position.xy * rain.target.zw, 0.0).rgb;
    const float3 through = behindTex.SampleLevel(behindSampler, (vin.position.xy + refractOffset) * rain.target.zw, 0.0).rgb;
    const float opacity = vin.color.a * cover;
    // Most light is transmitted from the surface under the impact. Fresnel adds the local sky or lamp to the
    // film and the sides of the jet. Keep a bright emitter shining through a transparent impact in the dark.
    const float3 transmitted = lerp(behind, through, 0.45) * lerp(0.93, 0.78, cover);
    const float3 seen = max(lerp(transmitted, vin.color.rgb, reflection), behind - vin.color.rgb);
    return float4(seen * opacity, opacity);
}
#endif

#if defined(QUENCH_ENTRY_rain_flake_fs)
// A soft disc drawn out into a capsule along the flake's motion.
float4 rain_flake_fs(RainDropOut vin) : SV_Target0 {
    if (rainHidden(vin.position)) discard;
    const float y = vin.coord.y;
    const float dy = y < 0.0 ? y : max(y - vin.coord.z, 0.0);
    const float d = saturate(1.0 - sqrt(vin.coord.x * vin.coord.x + dy * dy));
    return vin.color * (d * d * (3.0 - 2.0 * d));
}
#endif

// ---------------------------------------------------------------- the shafts and the rainbow

#if defined(QUENCH_ENTRY_rain_shafts_fs) || defined(QUENCH_ENTRY_rain_shafts_blur_fs) || defined(QUENCH_ENTRY_rain_shafts_up_fs)
Texture2D<float> depthTex : QUENCH_TEXTURE(0);
SamplerState depthSampler : QUENCH_SAMPLER(0);

// The target pixel (its centre) a shaft texel is marched for: the one at its block's centre, inside the target.
float2 shaftPixel(float2 texel) {
    const float scale = rain.rainbow.w;
    return min(texel * scale + floor(scale * 0.5), rain.target.xy - 1.0) + 0.5;
}

// The farthest the shafts are marched (m).
static const float kShaftFar = 30000.0;

// The distance (m) from the camera to the scene at a target uv along dir. A ray that misses the scene ends where it
// meets the weather's ground (y = 0), as the sky draws ground below the horizon: past the scene's far edge the veil
// grows on from the edge's instead of jumping to the whole distance there.
float shaftDistance(float2 uv, float3 dir) {
    const float depth = depthTex.SampleLevel(depthSampler, uv, 0.0);
    if (depth <= 0.0) return dir.y < -1e-4 ? min(max(quenchFrame.cameraPos.y, 0.0) / -dir.y, kShaftFar) : kShaftFar;
    const float4 w = mul(quenchFrame.invViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0));
    return min(length(w.xyz / w.w - quenchFrame.cameraPos.xyz), kShaftFar);
}
#endif

#if defined(QUENCH_ENTRY_rain_shafts_fs)
#include "quench/WeatherField.h"

Texture2D<float4> weatherTex : QUENCH_TEXTURE(1);
SamplerState weatherSampler : QUENCH_SAMPLER(1);
Texture2D<float4> mapsTex : QUENCH_TEXTURE(2);
SamplerState mapsSampler : QUENCH_SAMPLER(2);
Texture2D<float4> cloudMapTex : QUENCH_TEXTURE(3);
SamplerState cloudMapSampler : QUENCH_SAMPLER(3);
cbuffer WeatherBlock : QUENCH_UNIFORM(2) {
    WeatherUniforms field;
};

// quenchWeatherSnow read from the block in place: passed to it by value, the field is copied whole in every step,
// which makes the march about three times slower. Keep the two the same.
float shaftSnow(float3 P) {
    const float t = field.climate.x - field.climate.y * max(P.y, 0.0);
    float snow = saturate((QUENCH_RAIN_ABOVE - t) / (QUENCH_RAIN_ABOVE - QUENCH_SNOW_BELOW));
    [branch] if (field.climate.z > 0.0) {
        const int count = int(field.layer.w);
        for (int i = 0; i < count; ++i) {
            const float4 a = field.cells[i * 2];
            const float own = field.cells[i * 2 + 1].w;
            if (own < 0.0) continue;
            const float2 d = (P.xz - a.xy) / a.z;
            snow = lerp(snow, own, 1.0 - smoothstep(0.35, 1.0, sqrt(dot(d, d))));
        }
    }
    return snow;
}

// How bright a bow is `inward` degrees inside its own angle for one color. Each color has its greatest angle, beyond
// which no drop sends any of it, and piles up just inside that. The sun's disc of half a degree blurs the edge.
float3 rainbowBand(float3 inward, float width) {
    return smoothstep(-0.3, 0.2, inward) * exp(-max(inward - 0.1, 0.0) / width);
}

// The light the drops send toward the camera from the sun at an angle theta (radians) from the antisolar point: the
// primary bow with red outside at 42.4 degrees and blue inside at 40.7, and the secondary, wider, fainter and reversed,
// with red at 50.3 and blue at 53.4. Where their bands overlap they mix to orange, yellow and cyan.
float3 rainbow(float theta) {
    const float deg = theta * (180.0 / QUENCH_PI);
    const float3 primary = rainbowBand(float3(42.4, 41.65, 40.85) - deg, 0.55) * float3(1.2, 1.0, 1.2);
    const float3 secondary = rainbowBand(deg - float3(50.4, 51.6, 53.0), 0.95) * 0.2;
    // Inside the primary the drops send some light of every colour back, and between the two bows none.
    const float inside = 0.1 * smoothstep(41.5, 38.0, deg) * smoothstep(8.0, 34.0, deg);
    // Over a sea the sun shines on a whole shower and the air behind it is dark. There a bow stands out more.
    return (primary + secondary + inside) * rain.rainbow.y * (quenchFrame.seaHaze.x > 0.0 ? 1.2 : 1.0);
}

// The veil of the rain and snow falling under the clouds, marched from rain.shafts.w metres to the scene or the cloud
// base: single scattering of the sky's and the ground's light (and the sun's, with the rainbow where it is on) by the
// precipitation of the clouds' weather map. Snow (its share by the field's temperature at each step) hides more than
// rain does (a heavy snowfall's visibility is about 800 m against the rain's 2.5 km), falls in smoother curtains and
// sends more of the sun's light toward the camera; the part of the precipitation whose kind is not drawn (rain or
// snow off) is left out. Drawn at a reduced size (rain.rainbow.w target pixels per texel), each texel for the target
// pixel at its block's centre; rain_shafts_blur_fs smooths it and rain_shafts_up_fs blends it as color + destination
// * transmittance.
//
// Over a sea (quenchFrame.seaHaze) a shower is seen from outside, against bright air. Its drops throw nearly all of the
// light on ahead, so the curtain shows the air behind and beside it, dimmed by the cloud over it: pale and grey, darker
// toward the cloud's base and the middle than low over the water. It leans, for the wind is weaker below than in the cloud
// that carries it, and hangs in strands. Where it meets the water the drops beat that to a pale, matt grey.
static const float kShaftLean = -0.22; // metres downwind per metre of height at which a strand hangs, an estimate

// Where the strand through a place reaches the water.
float2 showerFoot(float3 P) { return P.xz - field.air.zw * (kShaftLean * P.y); }

// How much rain falls through the column that ends at a place on the water and for which the weather asks for p. In
// photographs a shower is one broad, nearly even body. Only its outskirts are uneven, where the rain thins out, and
// inside it is a little heavier here and lighter there. It falls out of the towers of its cloud: drops grow large
// enough where the cloud is deep. Its low flanks stay dry, and under a gap there is nothing. `up` is the height, 0 on
// the water .. 1 at the cloud: light rain dries up on its way down, so at its edge a shower hangs under the cloud as a
// fringe and only its middle reaches the water.
float showerColumn(float2 foot, float p, float up, int turn) {
    const float2 at = (foot - field.air.xy) / 760.0;
    const float bundle = lerp(valueNoise(at * 1.4 + 3.1), 0.5, 0.15);
    p = saturate(p - lerp(0.62, 0.04, saturate(up)) * (1.0 - p) * (0.35 + bundle)) * (0.8 + 0.4 * bundle);
    [branch] if (rain.cloudMap.z > 0.0 && field.field.w <= 0.0 && p > 0.0) {
        const float2 above = foot + field.air.zw * (kShaftLean * rain.shafts.y);
        // The cloud as a whole, not the turret right above: its rain is as wide as the towers around it.
        float deep = 0.0;
        // Two of the four places around it, the other two at the next step.
        const float2 beside = (turn & 1) != 0 ? float2(350.0, 148.0) : float2(-148.0, 350.0);
        for (int i = 0; i < 2; ++i) {
            const float2 aside = i == 0 ? beside : -beside;
            const float high =
                cloudMapTex.SampleLevel(cloudMapSampler, (above + aside - rain.cloudMap.xy) * rain.cloudMap.z, 0.0).r;
            deep += 0.5 * saturate(high + 0.35);
        }
        p *= smoothstep(0.05, 0.6, deep);
    }
    return p;
}

float4 rain_shafts_fs(FullscreenOut vin) : SV_Target0 {
    const float2 pixel = shaftPixel(floor(vin.position.xy));
    const float2 uv = pixel * rain.target.zw;
    const float3 camera = quenchFrame.cameraPos.xyz;
    const float3 dir = quenchViewRay(uv);
    const float sceneDistance = shaftDistance(uv, dir);
    // The part of the ray below the cloud base.
    const float base = rain.shafts.y;
    float t0 = rain.shafts.w, t1 = sceneDistance;
    if (camera.y < base) {
        if (dir.y > 1e-4) t1 = min(t1, (base - camera.y) / dir.y);
    } else {
        if (dir.y >= -1e-4) return float4(0.0, 0.0, 0.0, 1.0);
        t0 = max(t0, (base - camera.y) / dir.y);
    }
    if (t1 <= t0) return float4(0.0, 0.0, 0.0, 1.0);

    // Over a sea a shower stands by itself, kilometres away. It is looked for first, so that all of the steps fall into
    // it: with a few of them its curtains ran together into one even slab.
    // Snow falls as over land.
    const bool snowy = field.climate.z > 0.0 || field.climate.x - field.climate.y * base < QUENCH_RAIN_ABOVE;
    const bool marine = quenchFrame.seaHaze.x > 0.0 && !snowy;
    const float3 air = marine ? quenchHazeLight(dir) : float3(0.0, 0.0, 0.0);
    float sea = 0.0; // the rain on the water where the ray meets it
    // Looked down on, the drops have the dark sea behind them instead of the bright air, and are a thin veil over it.
    const float down = smoothstep(0.02, 0.45, -dir.y);
    const float thin = lerp(0.8, 0.45, down);
    const float3 sky = quenchFrame.skyAmbient.rgb;
    const float3 grey = lerp(float3(1.0, 1.0, 1.0), sky / max(dot(sky, float3(0.2126, 0.7152, 0.0722)), 1e-5), 0.55);
    const float3 blue = sky / max(dot(sky, float3(0.2126, 0.7152, 0.0722)), 1e-5);
    float apart = 0.0; // 1: the shower stands far away, and even steps through it serve it best
    const float3 around = air * lerp(1.0, 0.45, down);
    [branch] if (marine) {
        // By the height of what the ray meets: a wave, not a quay or a hill. It sets in with the distance, for close by
        // the rings and the splashes show the rain.
        const float high = camera.y + dir.y * sceneDistance - rain.behind.y;
        const float met = (1.0 - smoothstep(1.2, 3.0, abs(high))) * smoothstep(rain.shafts.w, 300.0, sceneDistance) *
                          rain.flakeLight.w * saturate(rain.shafts.z * (1.0 / 0.0012));
        [branch] if (met > 0.0 && sceneDistance < kShaftFar) {
            const float2 there = camera.xz + dir.xz * sceneDistance;
            const float2 at = (there - rain.weatherMap.xy) * rain.weatherMap.z;
            sea = weatherTex.SampleLevel(weatherSampler, at, 1.0).b;
            sea = 0.5 * (showerColumn(there, sea, 0.0, 0) + showerColumn(there, sea, 0.0, 1));
            sea = met * smoothstep(0.05, 0.7, sea);
        }
        const int looks = 14;
        const float every = (t1 - t0) / float(looks);
        const float level = max(log2(every * rain.weatherMap.w) - 1.0, 0.0);
        float first = t1, last = t0;
        for (int i = 0; i < looks; ++i) {
            const float t = t0 + (float(i) + 0.5) * every;
            const float3 P = camera + dir * t;
            const float2 at = (showerFoot(P) - rain.weatherMap.xy) * rain.weatherMap.z;
            if (weatherTex.SampleLevel(weatherSampler, at, level).b > 0.004) {
                first = min(first, t - every);
                last = max(last, t + every);
            }
        }
        if (last <= first) return float4(0.0, 0.0, 0.0, 1.0);
        t0 = max(t0, first);
        t1 = min(t1, last);
        apart = 1.0 - smoothstep(1.0, 4.0, (t1 - t0) / max(t0, 1.0));
    }
    // With fewer of them the dark middle of a curtain is grainy.
    const int steps = int(rain.shafts.x * (marine ? 1.6 : 1.0));
    // The march's noise read at a place of its own every frame: TAA then averages frames whose patterns do not line
    // up (one pattern shifted a little each frame lines up with itself along the camera's motion).
    const float2 noiseAt = floor(frac(rain.rainbow.z * float2(0.7548776662, 0.5698402910)) * 256.0);
    const float jitter = ign(vin.position.xy + noiseAt);
    const float2 aside =
        // For the beams below. Without a pattern of its own: with that of the steps' places it made a hatch.
        float2(hash12(vin.position.xy + noiseAt.yx), hash12(vin.position.yx + noiseAt + 91.7));
    const bool sun = rain.sun.w > 0.0;
    float3 bow = float3(0.0, 0.0, 0.0);
    if (sun && rain.rainbow.x > 0.0) bow = rainbow(acos(clamp(dot(dir, -quenchFrame.sunDir.xyz), -1.0, 1.0)));
    // Looked down on, the thin veil over a sea has the land behind it, and a bow on that looks painted.
    if (marine) bow *= smoothstep(-0.3, -0.04, dir.y);
    // A shower's own cloud shades some of its drops, and they add nothing to the bow. Taken as it is, that breaks the
    // arc where it crosses the cloud's underside, as if the cloud stood before it. Over a sea most of that shade is left
    // out, a simplification: the arc pales there and goes on. Under a closed sky there is no bow to keep whole.
    float whole = 0.0;
    [branch] if (marine && sun && rain.rainbow.x > 0.0) {
        const float2 amid = camera.xz + dir.xz * (0.5 * (t0 + t1));
        const float around8 = weatherTex.SampleLevel(weatherSampler, (amid - rain.weatherMap.xy) * rain.weatherMap.z,
                                                     log2(max(8000.0 * rain.weatherMap.w, 1.0))).r;
        whole = 0.65 * (1.0 - smoothstep(0.5, 0.8, around8));
    }
    const float sunShare = 1.0 / (4.0 * QUENCH_PI);
    // The sky's light under a cloud is dimmer than in the open: rain.light is the camera's, scaled by how much of the
    // sky the clouds above each step hide against how much they hide above the camera.
    const float openHere =
        1.0 - 0.65 * weatherTex.SampleLevel(weatherSampler, (camera.xz - rain.weatherMap.xy) * rain.weatherMap.z, 2.0).r;
    float3 color = float3(0.0, 0.0, 0.0);
    float T = 1.0;
    float away = 0.0; // how far the veil is (m), by how much of it is there
    float previous = t0;
    for (int i = 0; i < steps; ++i) {
        // Steps growing with the distance (with the square of the step's number): the rain near the camera in
        // more detail, still a few steps through a shaft kilometres away.
        const float u = (float(i) + jitter) / float(steps), uEnd = (float(i) + 1.0) / float(steps);
        const float t = t0 + (t1 - t0) * lerp(u * u, u, apart);
        const float tEnd = t0 + (t1 - t0) * lerp(uEnd * uEnd, uEnd, apart);
        const float dt = tEnd - previous;
        previous = tEnd;
        const float3 P = camera + dir * t;
        const float2 from = marine ? showerFoot(P) : P.xz;
        const float2 uv = (from - rain.weatherMap.xy) * rain.weatherMap.z;
        // The precipitation over a part of the step's length (the map's mips): far steps are long, a point would miss
        // a shaft; the jitter over frames covers the rest.
        const float4 weather =
            weatherTex.SampleLevel(weatherSampler, uv, max(log2(max(dt * rain.weatherMap.w, 1.0)) - 1.0, 0.0));
        float p = weather.b;
        if (p <= 0.01) continue;
        // The weather map sets the extent of the shower. Move the variation within
        // it with the air. A step longer than a curtain crosses several and sees their mean (a point would
        // pick one at random from step to step and pixel to pixel: noise in the distance).
        const float largeMean = saturate(dt * (1.0 / 330.0) - (1.0 / 3.0));
        float snow = 0.0;
        [branch] if (snowy) snow = shaftSnow(P);
        // Keep the wider snow field intact. Rain leans downwind. The finer
        // variation falls through the broad shafts as the weather evolves.
        float density = 4.0;
        [branch] if (snow > 0.0 && largeMean < 1.0)
            density = lerp(3.0, 5.0, lerp(valueNoise(P.xz / 220.0), 0.5, largeMean));
        [branch] if (snow < 1.0) {
            const float2 column = (marine ? from : P.xz + field.air.zw * (P.y * 0.21)) - field.air.xy;
            float large = 0.5;
            [branch] if (largeMean < 1.0) large = lerp(valueNoise(column / 220.0), 0.5, largeMean);
            const float fineMean = saturate(marine ? dt * (1.0 / 160.0) - 0.45 : dt * (1.0 / 105.0) - (1.0 / 3.0));
            float fine = 0.5;
            const float fall = P.y + 4800.0 * field.shape.y;
            [branch] if (fineMean < 1.0)
                fine = lerp(valueNoise(column / 70.0 + 7.3 + float2(0.003, -0.005) * fall), 0.5, fineMean);
            const float streaks = marine ? large * 0.35 + fine * 0.65 : large * 0.65 + fine * 0.35;
            // Over a sea a shower stands far away and is seen through its whole width: faint strands in an even veil.
            const float falls = marine ? lerp(0.55 + 0.9 * smoothstep(0.25, 0.75, streaks), 1.0, largeMean)
                                       : lerp(0.25, 1.75, streaks);
            density = lerp(falls, density, snow);
        }
        [branch] if (marine) p = showerColumn(from, p, P.y / base, i) * thin;
        const float3 phase = lerp(sunShare + (marine ? float3(0.0, 0.0, 0.0) : bow), (float3)(sunShare * 1.5), snow);
        p *= lerp(rain.flakeLight.w, rain.snowFall.w, snow);
        const float sigma = rain.shafts.z * p * density * saturate((base - P.y) / 150.0);
        float3 light = rain.light.rgb * ((1.0 - 0.65 * weather.r) / openHere);
        if (marine) {
            const float low = saturate(1.0 - P.y / base);
            light = 0.45 * light + around * lerp(0.55, lerp(0.15, 0.38, low), weather.r);
        }
        float bowed = 0.0; // how much of the bow the sun leaves here
        [branch] if (sun) {
            // The clouds' shadow at the step's point, on short steps only: a step longer than the shadows' gaps
            // catches a sunlit gap in one pixel and misses it in the next (dotted rays), so long steps, and the air
            // past the shadow map (the shafts reach farther), take the share of the sun the weather's cover there
            // lets through.
            const float mean = 1.0 - weather.r;
            float shadow = mean;
            const float detail = saturate((1.0 / 0.75) - dt * (1.0 / 900.0));
            [branch] if (detail > 0.0) {
                // Rain hands the light on from drop to drop, so a beam in it has no edge.
                const float2 side =
                    marine ? 520.0 * (frac(aside + float(i) * float2(0.7548776662, 0.5698402910)) - 0.5)
                           : float2(0.0, 0.0);
                const float3 lit = P + float3(side.x, 0.0, side.y);
                shadow = lerp(mean, quenchCloudShadow(mapsTex, mapsSampler, lit, mean), detail);
            }
            light += rain.sun.rgb * (shadow * phase);
            bowed = lerp(shadow, 1.0, whole);
        }
        // The light has gone from drop to drop and is nearly grey, with a breath of the sky's own colour. The bow's has
        // met one drop alone.
        if (marine)
            light = lerp(light, dot(light, float3(0.2126, 0.7152, 0.0722)) * lerp(blue, grey, saturate(1.0 - P.y / base)),
                         0.7) +
                    rain.sun.rgb * (bowed * bow);
        const float stepT = exp(-sigma * dt);
        color += T * light * (1.0 - stepT);
        away += T * t * (1.0 - stepT);
        T *= stepT;
        // Beyond this the rest adds less than one part in 200 (a heavy snowfall's veil is opaque within kilometres):
        // taken to go on as it is here. Left open, that part came and went with the step the march stopped at: faint
        // level lines across an even veil.
        if (T < (marine ? 0.03 : 0.005)) {
            color += T * light;
            away += T * t;
            T = 0.0;
            break;
        }
    }
    [branch] if (sea > 0.0) {
        const float beaten = lerp(0.3, 0.16, down) * sea;
        color += T * beaten * around * 0.7;
        away += T * beaten * sceneDistance;
        T *= 1.0 - beaten;
    }
    // The moist air over a sea lies in front of a shower as it does in front of the land behind it. Without it a
    // shower some kilometres off was a dark slab before pale hills.
    [branch] if (marine && T < 1.0) {
        const float3 through = quenchHazeThrough(dir, away / (1.0 - T));
        color = color * through + air * (1.0 - through) * (1.0 - T);
    }
    return float4(color, T);
}
#endif

#if defined(QUENCH_ENTRY_rain_shafts_blur_fs) || defined(QUENCH_ENTRY_rain_shafts_up_fs)
Texture2D<float4> shaftsTex : QUENCH_TEXTURE(1);
SamplerState shaftsSampler : QUENCH_SAMPLER(1);

// How much a shaft texel marched for the depth there counts at a pixel or texel of the depth here: less the farther
// the two are apart (so that a near edge does not take the veil of the distance behind it). The reversed depth is
// near / view depth, so the depths' ratio is the view depths' inverse ratio.
float shaftDepthWeight(float here, float2 texel) {
    const float there = max(depthTex.SampleLevel(depthSampler, shaftPixel(texel) * rain.target.zw, 0.0), 1e-7);
    return 1.0 / (1e-3 + abs(here / there - 1.0));
}
#endif

#if defined(QUENCH_ENTRY_rain_shafts_blur_fs)
// The shafts smoothed at their reduced size: a 3x3 tent over the texels, weighed by their depths. Each texel's march
// has a jitter of its own; TAA averages it over frames when the view holds still, but in motion it keeps less of its
// history and the noise, upsampled into blocks of the target, reads as a screen-door over the rays.
float4 rain_shafts_blur_fs(FullscreenOut vin) : SV_Target0 {
    const float2 shaftSize = ceil(rain.target.xy / rain.rainbow.w);
    const float2 texel = floor(vin.position.xy);
    const float here = max(depthTex.SampleLevel(depthSampler, shaftPixel(texel) * rain.target.zw, 0.0), 1e-7);
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float weights = 0.0;
    // A curtain over a sea stands large and even before a bright sky, where the least grain shows: 5x5 there, nearly
    // flat, since the steps' places are spread evenly over any few texels side by side.
    const int reach = quenchFrame.seaHaze.x > 0.0 ? 2 : 1;
    for (int y = -reach; y <= reach; ++y) {
        for (int x = -reach; x <= reach; ++x) {
            const float2 at = clamp(texel + float2(float(x), float(y)), 0.0, shaftSize - 1.0);
            const float2 off = abs(float2(float(x), float(y)));
            const float2 tent = reach == 2 ? 1.0 - 0.5 * step(1.5, off) : 2.0 - off;
            const float w = tent.x * tent.y * shaftDepthWeight(here, at);
            sum += shaftsTex.SampleLevel(shaftsSampler, (at + 0.5) / shaftSize, 0.0) * w;
            weights += w;
        }
    }
    return sum / weights;
}
#endif

#if defined(QUENCH_ENTRY_rain_shafts_up_fs)
Texture2D<float4> cloudsTex : QUENCH_TEXTURE(2);
SamplerState cloudsSampler : QUENCH_SAMPLER(2);

// The shafts at the target's size: the four nearest shaft texels, bilinear, each weighed by its depth. Blended as
// color + destination * transmittance. The rain falls under the cloud base: seen from the height where it leaves them or
// from above it lies behind the clouds along the ray, whose transmittance (the volumetric clouds' march, a) dims it;
// without that the rain under a closed deck veiled the deck from above. Over a sea the clouds' feet reach below that
// height: a camera that climbs in one has the shafts dimmed by and by (rain.behind.x).
float4 rain_shafts_up_fs(FullscreenOut vin) : SV_Target0 {
    const float scale = rain.rainbow.w;
    const float2 shaftSize = ceil(rain.target.xy / scale);
    const float here = max(depthTex.SampleLevel(depthSampler, vin.uv, 0.0), 1e-7);
    const float2 q = (vin.position.xy - floor(scale * 0.5) - 0.5) / scale;
    const float2 base = floor(q), f = q - base;
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float weights = 0.0;
    [unroll] for (int i = 0; i < 4; ++i) {
        const float2 texel = clamp(base + float2(float(i & 1), float(i >> 1)), 0.0, shaftSize - 1.0);
        const float2 b = float2((i & 1) != 0 ? f.x : 1.0 - f.x, (i >> 1) != 0 ? f.y : 1.0 - f.y);
        const float w = b.x * b.y * shaftDepthWeight(here, texel);
        sum += shaftsTex.SampleLevel(shaftsSampler, (texel + 0.5) / shaftSize, 0.0) * w;
        weights += w;
    }
    float4 shafts = weights > 0.0 ? sum / weights : float4(0.0, 0.0, 0.0, 1.0);
    [branch] if (rain.behind.x > 0.0) {
        const float through = lerp(1.0, cloudsTex.SampleLevel(cloudsSampler, vin.uv, 0.0).a, rain.behind.x);
        shafts = float4(shafts.rgb * through, 1.0 - (1.0 - shafts.a) * through);
    }
    return shafts;
}
#endif
