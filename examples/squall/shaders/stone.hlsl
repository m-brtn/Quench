// Rain already stored in an exposed terrace does not follow the sharp silhouette of today's umbrella.
// Keep the instantaneous drop mask for the impacts. Wind-blown spray and runoff wet a broader patch of stone.
#include "quench/Surface.hlsli"
#include "ShelterVolume.h"
#include "GardenBeds.h"
#include "CourtLevels.h"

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

// The court is not new. Where something stands on the paving (a wall, a step, a column, a planting bed, a palm's
// well) dust gathers in the joint: in most places a thin, broken line, in some stretches a film beside it too. By a
// planting there is more of it and it is soil: silt and bark fines washed out with the watering, a faint green cast
// on stone that stays damp, soil splashed up the foot of a bed's or a planter's wall, a few runs down from under
// its cap. How much lies where changes over metres, and long stretches are nearly clean. Everything is a function
// of the place in the world (the contact map, GardenBeds.h) and of the height over the court's floor there
// (CourtLevels.h), so the rays' hits shade it the same on every level.

// Three octaves of value noise, each turned against the last so that no rows of cells show.
float grimeNoise(float2 p) {
    const float2 q = float2(0.8 * p.x - 0.6 * p.y, 0.6 * p.x + 0.8 * p.y) * 2.03 + 17.0;
    const float2 r = float2(0.28 * q.x - 0.96 * q.y, 0.96 * q.x + 0.28 * q.y) * 2.11 + 5.0;
    return saturate((valueNoise(p) * 0.5 + valueNoise(q) * 0.3 + valueNoise(r) * 0.2 - 0.2) / 0.6);
}

static const float3 kSilt = float3(0.085, 0.066, 0.045);
static const float3 kDriedSilt = float3(0.62, 0.50, 0.36); // tints, over the stone
static const float3 kDust = float3(0.60, 0.57, 0.52);
static const float3 kAlgae = float3(0.74, 0.80, 0.60);

void courtGrime(inout QuenchSurface s, QuenchSurfaceInput i) {
    const float2 xz = i.world.xz;
    // The height over the floor: of a floor's stone over its own level, of a wall over the floor it stands on,
    // which is the one in front of it.
    const bool flat = i.normal.y > 0.85;
    const float2 out2 = i.normal.xz / max(length(i.normal.xz), 1e-4);
    const float ground = squallFloor(flat ? xz : xz + 0.06 * out2);
    const float h = i.world.y - ground;
    if (flat ? abs(h) > 0.02 : h < -0.02) return;
    // A wall that looks out of the court stands in the garden's soil, which the contact map does not have: soil
    // lies at its foot all along it.
    const bool outer = !flat && ground == SQUALL_LEVEL_GARDEN;
    float2 contact = float2(0.0, 0.0);
    if (!outer) {
        const float2 uv = (xz - float2(SQUALL_CONTACT_ORIGIN)) / SQUALL_CONTACT_SIDE;
        if (any(uv < 0.0) || any(uv > 1.0)) return;
        contact = quenchTexture3.SampleLevel(quenchSampler3, uv, 0).rg * SQUALL_CONTACT_REACH;
    }
    const float d = contact.r;
    if (d > 0.6) return;
    const float soil = 1.0 - smoothstep(0.03, 0.5, contact.g);
    // Where it gathers at all (tens of metres clean, then a stretch that is not), how much within such a stretch,
    // the outline over decimetres, and the grains.
    const float place = smoothstep(0.36, 0.72, valueNoise(xz * 0.23 + 31.0));
    const float stretch = valueNoise(xz * 0.9 + 7.3);
    const float edge = grimeNoise(xz * 4.0);
    const float grainy = grimeNoise(xz * 38.0 + 3.1);
    const float amount = smoothstep(0.3, 0.85, stretch) * lerp(place, max(place, 0.55), soil);
    if (flat) {
        // The line in the joint: one to four centimetres, with gaps. (Between two texels of the map the distance
        // does not come down to zero at the wall itself: about a centimetre is left.)
        const float kept = smoothstep(0.25, 0.6, edge + 0.5 * amount + 0.25 * soil);
        const float seam = (1.0 - smoothstep(0.016, 0.032 + 0.03 * amount, d + 0.016 * (edge - 0.5))) * kept;
        // The film beside it, thinning outward, with loose grains on it by a planting.
        const float width = lerp(0.04, 0.24, amount);
        float film = (1.0 - smoothstep(0.0, width, d + 0.6 * width * (edge - 0.5))) * amount;
        film *= film;
        const float loose = soil * film * smoothstep(0.5, 0.85, grainy + 0.35 * film) * 0.7;
        const float damp = soil * amount * (1.0 - smoothstep(0.0, lerp(0.1, 0.45, stretch), d)) * lerp(0.1, 0.5, edge);
        const float3 tint = lerp(kDust, kDriedSilt, soil);
        const float3 stained = s.albedo * lerp(float3(1, 1, 1), kAlgae, damp) *
                               lerp(float3(1, 1, 1), tint, 0.75 * film * lerp(0.4, 0.9, grainy));
        const float3 packed = lerp(s.albedo * kDust * 0.55, kSilt, soil) * (0.7 + 0.6 * grainy);
        const float cover = saturate(max(seam * lerp(0.45, 0.85, max(amount, soil)), loose));
        s.albedo = lerp(stained, packed, cover);
        s.roughness = lerp(s.roughness, 0.96, max(cover, max(0.6 * film, 0.4 * damp)));
    } else if (abs(i.normal.y) < 0.4 && contact.g < 0.05) {
        // Splashed soil: a stain at the foot and specks above it, as high as the rain throws them.
        const float gathered = quenchMaterial.params[0].z; // MaterialDesc::params[0].z, of the runs below
        // The specks are grains on the wall's face, by the face's own coordinates (metres along it and under its
        // cap), which also go round a curved wall. (Grains of the place alone are the same all the way up a wall,
        // which rules its foot with fine upright lines; the beds' walls keep those.)
        const float speck = lerp(grainy, grimeNoise(i.uv * (38.0 * quenchMaterial.params[0].x) + 3.1), gathered);
        const float reach = lerp(0.06, 0.17, stretch);
        const float foot = (1.0 - smoothstep(0.045, reach, h + 0.04 * (edge - 0.5))) * lerp(0.25, 1.0, amount);
        const float specks = foot * smoothstep(0.5, 0.9, speck + 0.4 * foot);
        // Runs from under the cap, where it drips: one here and there, some centimetres wide, of its own length.
        // Where the material asks for it (MaterialDesc::params[0].z: gathered) they come a few together with clean
        // wall between the groups, and none stands a fixed step from the next: along a wall the cells of one noise
        // would rule it like a barcode.
        const float2 drift = float2(valueNoise(xz * 2.9 + 3.0), valueNoise(xz * 2.9 + 41.0)) - 0.5;
        const float group = lerp(1.0, smoothstep(0.5, 0.72, valueNoise(xz * 1.7 + 23.0)), gathered);
        const float run = smoothstep(0.72, 0.9, valueNoise(xz * 14.0 + 11.0 + 3.0 * gathered * drift)) * amount * group;
        const float longer = valueNoise(xz * 3.1 + 2.0);
        // How far under the cap: the face's v gives it (MaterialDesc::params[0]: metres to a unit of v, and the
        // depth at v = 0).
        const float under = i.uv.y * quenchMaterial.params[0].x + quenchMaterial.params[0].y;
        // A face lower than half a metre has fewer of them and one of a hand's height none (as gathered).
        const float tall = lerp(1.0, smoothstep(0.25, 0.5, h + under), gathered);
        const float fall = (1.0 - smoothstep(0.0, lerp(0.05, 0.24, longer), under)) * tall;
        const float stain = 0.3 * run * fall * (0.6 + 0.4 * grainy);
        const float green = 0.3 * foot * edge + 0.3 * stain;
        s.albedo = lerp(s.albedo * lerp(float3(1, 1, 1), kAlgae, green) * (1.0 - 0.4 * stain) *
                            lerp(float3(1, 1, 1), kDriedSilt, 0.4 * foot),
                        kSilt * (0.8 + 0.5 * speck), 0.5 * specks);
        s.roughness = lerp(s.roughness, 0.95, max(0.5 * specks, stain));
    }
}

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
    // The court's paving, of which the beds' walls are built too, and the rendered walls of its planters. Their
    // fourth texture is the contact map (the other finishes of this surface have their rain coordinates there, or
    // no puddles).
    if (i.custom.x == 0.0 && quenchMaterial.weather.y > 0.0) courtGrime(s, i);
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
        const float finish = s.roughness;
        quenchApplyRain(s, i);
        // Rain runs down a wall and soaks into its render: the wall darkens, and stays too rough to mirror what
        // stands beside it. The film of water is for the faces that look up.
        if (abs(i.normal.y) < 0.4) s.roughness = max(s.roughness, min(finish, 0.55));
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
