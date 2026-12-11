// Rain already stored in an exposed terrace does not follow the sharp silhouette of today's umbrella.
// Keep the instantaneous drop mask for the impacts. Wind-blown spray and runoff wet a broader patch of stone.
#include "quench/Surface.hlsli"
#include "ShelterVolume.h"

#if defined(QUENCH_STAGE_FRAGMENT)
// Rain depth is orthographic. A horizontal offset translates directly in all three map coordinates,
// including depth when the wind slants the rain. All samples on the horizontal disk share a cloud height.
// The stone's wetness goes by how deep the rain has reached lately; the drops on a puddle, by where it falls now.
float openStoneAt(float3 m, bool now) {
    const float2 map = quenchRainMapAt(quenchCloudShadowMap, quenchCloudShadowSampler, m.xy);
    const float roof = now ? map.r : map.g;
    const float open = saturate(1.0 - (m.z - roof) * (quenchFrame.rain.y / QUENCH_RAIN_COVER_DEPTH));
    return any(m.xy < 0.0) || any(m.xy > 1.0) || m.z < 0.0 ? 1.0 : open;
}

// The film of rain water on soaked stone. Its surface, which the falling rain keeps uneven, sets how far a lamp's
// image runs over the court as a streak, the same on every slab, and it levels most of the stone's own relief.
static const float kFilmRoughness = 0.20;
static const float kFilmLevels = 0.6;

void ripplePuddle(inout QuenchSurface s, QuenchSurfaceInput i, float puddle, float rain) {
    if (rain <= .02 || puddle <= .01) return;
    const float near = quenchRippleReach(distance(i.world, quenchFrame.cameraPos.xyz));
    if (near > 0.0) {
        const float2 slope = quenchRipples(i.world.xz, quenchFrame.cameraPos.w, rain);
        s.normal = normalize(s.normal - float3(slope.x, 0, slope.y) * (puddle * near));
    }
    s.roughness = lerp(s.roughness, max(s.roughness, quenchRippleRoughness(rain)), puddle * (1.0 - near));
}

// Moisture stored over the shower changes slowly. The aperture for drops falling this instant
// only matters when a new drop disturbs an existing puddle.
QuenchSurface shelteredFinish(QuenchSurface s, QuenchSurfaceInput i, float exposure) {
    const float4 grid = quenchWetnessAt(quenchCloudShadowMap, quenchCloudShadowSampler, i.world.xz);
    const float reach = quenchFallReach(i.world.y);
    const float up = saturate(i.normal.y);
    const float wet = saturate(grid.r * quenchMaterial.weather.x) * reach * exposure * lerp(.72, 1.0, up);
    s.albedo *= lerp(1.0, .58, wet * (1.0 - s.metallic));
    s.roughness = lerp(s.roughness, min(s.roughness, .20 + .13 * s.roughness), wet);
    if (up < .9 || wet < .001 || quenchMaterial.weather.y <= 0.0) return s;

    const float level = .42 * grid.g * quenchMaterial.weather.y * exposure * reach;
    const float hollow = quenchPuddleHeight(i.world.xz);
    const float puddle = smoothstep(hollow - .055, hollow + .055, level) * wet;
    s.normal = normalize(lerp(s.normal, i.normal, puddle));
    s.albedo *= lerp(1.0, .76, puddle);
    s.roughness = lerp(s.roughness, .045, puddle);
    if (puddle > .01) {
        // Individual drops still have to clear the roof at this instant to disturb the film.
        const float rain = grid.b * grid.a * quenchRainExposure(quenchCloudShadowMap, quenchCloudShadowSampler,
                                                               i.world + .3 * i.normal);
        ripplePuddle(s, i, puddle, rain);
    }
    return s;
}

float shelterSlice(float2 local, uint layer) {
    const uint2 tile = uint2(layer % SQUALL_SHELTER_COLUMNS, layer / SQUALL_SHELTER_COLUMNS);
    const float2 uv = (float2(tile) + local) / float2(SQUALL_SHELTER_COLUMNS, SQUALL_SHELTER_ROWS);
    return quenchTexture3.SampleLevel(quenchSampler3, uv, 0).r;
}

QuenchSurface pavilionFinish(QuenchSurface s, QuenchSurfaceInput i) {
    // Read on the air side of the masonry, so it can receive rain on its own windward face.
    const float3 air = i.world + 0.10 * i.normal;
    const float2 local = air.xz * float2(-i.custom.x, i.custom.y) + i.custom.zw;
    const uint last = SQUALL_SHELTER_COLUMNS * SQUALL_SHELTER_ROWS - 1;
    const float h = air.y / SQUALL_SHELTER_STEP;
    // The bake includes a border around the pavilion. Leave at least half a texel at the
    // edge of each tile. Other buildings sharing this material receive the usual weather.
    if (any(local < .015) || any(local > .985) || h < -1.0 || h > float(last)) {
        quenchApplyRain(s, i);
        return s;
    }
    const float layer = max(0.0, h);
    const uint below = uint(layer);
    const float coverage = lerp(shelterSlice(local, below), shelterSlice(local, min(below + 1, last)), frac(layer));
    return shelteredFinish(s, i, coverage);
}

QuenchSurface wetStone(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
    if (quenchFrame.rain.x <= 0.0 || quenchFrame.rain.w <= 0.0) return s;
    if (i.custom.x < 0.0) return pavilionFinish(s, i);
    if (i.custom.x > 0.0) {
        const float2 uv = i.world.xz * i.custom.xy + i.custom.zw;
        return shelteredFinish(s, i, quenchTexture3.Sample(quenchSampler3, uv).r);
    }
    if (quenchMaterial.weather.y == 0.0) {
        // The narrow coping slopes into the overflow. A film of water darkens the stone and broadens
        // the sky reflection over its pores. The metre-scale depressions of the level deck end at the drain.
        const float stored = quenchWetnessAt(quenchCloudShadowMap, quenchCloudShadowSampler, i.world.xz).r;
        const float wet = saturate(stored * quenchFallReach(i.world.y) * quenchMaterial.weather.x);
        s.albedo *= lerp(1.0, 0.61, wet);
        s.roughness = lerp(s.roughness, 0.25 + 0.18 * s.roughness, wet);
        return s;
    }
    if (i.normal.y < 0.85) {
        quenchApplyRain(s, i);
        return s;
    }
    const float3 p = i.world + i.normal * 0.3;
    const float4 grid = quenchWetnessAt(quenchCloudShadowMap, quenchCloudShadowSampler, i.world.xz);
    const float reach = quenchFallReach(p.y);
    const float3 m = quenchRainMapPos(p);
    const float3 scale = float3(0.5, -0.5, 1);
    const float3 dx = mul(quenchFrame.rainViewProj, float4(2.4, 0, 0, 0)).xyz * scale;
    const float3 dz = mul(quenchFrame.rainViewProj, float4(0, 0, 2.4, 0)).xyz * scale;
    const float central = openStoneAt(m, false);
    // Check four sides of the original disk first. Fully exposed ground saturates this finish even
    // if one or two of its inner sites sit under thin twigs. At a shelter use all twelve sample sites.
    static const float2 taps[] = {float2(-0.23, -0.74), float2(0.73, 0.38), float2(-0.84, 0.24), float2(0.19, 0.96),
                                  float2(0.19, 0.11), float2(-0.31, 0.17), float2(0.15, -0.43), float2(0.12, 0.52),
                                  float2(-0.51, -0.28), float2(0.63, -0.12), float2(-0.30, 0.64), float2(0.49, -0.79)};
    float sum = 0.0;
    [unroll] for (int tap = 0; tap < 4; ++tap) sum += openStoneAt(m + taps[tap].x * dx + taps[tap].y * dz, false);
    float exposure = 1.0;
    [branch] if (sum + central < 5.0) {
        [unroll] for (int tap = 4; tap < 12; ++tap) sum += openStoneAt(m + taps[tap].x * dx + taps[tap].y * dz, false);
        exposure = sum / 12.0;
    }
    const float surrounding = smoothstep(0.0, 0.83, exposure * reach);
    // This material is the outdoor stone court: even its sheltered patches retain the coastal storm's dampness.
    const float soaked = saturate(grid.r * reach) * lerp(0.68, 1.0, surrounding);
    const float finish = s.roughness;
    s.albedo *= lerp(1.0, 0.58, soaked);
    s.roughness = lerp(finish, min(finish, kFilmRoughness), soaked);
    s.normal = normalize(lerp(s.normal, i.normal, kFilmLevels * soaked));
    const float level = 0.46 * grid.g * reach * lerp(0.64, 1.0, surrounding);
    const float hollow = quenchPuddleHeight(i.world.xz);
    const float puddle = smoothstep(hollow - 0.065, hollow + 0.065, level) * soaked;
    s.albedo *= lerp(1.0, 0.76, puddle);
    s.normal = normalize(lerp(s.normal, i.normal, puddle));
    s.roughness = lerp(s.roughness, 0.045, puddle);
    ripplePuddle(s, i, puddle, grid.b * grid.a * openStoneAt(m, true) * reach);
    return s;
}
#endif

#define QUENCH_SURFACE wetStone
#define QUENCH_SURFACE_NO_RAIN
#include "quench/SurfaceEntries.hlsli"
