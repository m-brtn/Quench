// The clouds' noise, made by the GPU when clouds first appear (src/render/Clouds.cpp): one fullscreen draw per slice
// of a 3D texture, every texel a tiling function of its position, so the textures wrap without seams.
//
//   kind 0, shape (128^3): the clouds' large shapes, each about normal and stored as 0.5 + z / 7 with z in
//           deviations from the mean, so that a cover c holds cloud where z is above the normal's quantile of 1 - c and
//           a cloud's flanks rise at the same rate whatever the cover. r Perlin-Worley (Perlin fbm reshaped by Worley
//           fbm) eroded by Worley fbm at 4, 8 and 16 cells per side (Schneider, "The real-time volumetric cloudscapes
//           of Horizon Zero Dawn", SIGGRAPH 2015; "Nubis", 2017); g closed cells, the lumps and gaps of a stratocumulus
//           deck; b broad Perlin fbm: which clouds dissolve, where a deck is thick; a unused. No octave has cells under
//           8 texels: finer ones, at 4 and 2 texels a cell, are noise in a texture of this size.
//   kind 1, detail (128^3): how deep the air cuts into a cloud, 0..1 with a mean of QUENCH_CLOUD_CUT: r billows (round
//           caps on round caps, from 4 cells per side to 16, with narrow round valleys between them), g wisps (folded
//           sheets drawn out by a warp), b billows from 2 cells per side, a unused.
//   kind 2, layer (256^2, 2D): r Perlin fbm, g Worley fbm, b fine Perlin fbm, a fine Worley: the 2D cloud layer.
//   kind 3, high (1024^2, 2D, with mips): the clouds of the upper air. r how much ice forms at a place (marchIce draws
//           its fall), a fifth of its density: a smooth spectrum without a size of its own, drawn out along x, and
//           log-normal, as cirrus is: little nearly everywhere, much in a few places; g patches (as the shapes:
//           0.5 + z / 7); b the cells of altocumulus, 0 in the gaps between them and 1 at their middles; a the waves
//           that part them into rows.
//
// cloud_noise_level_fs draws a coarser level of a volume from the one over it.
//
// Bindings: fragment uniform slot 0 holds CloudUniforms (only `noise`: x slice, y slices, z kind; for a level z the one it
// is drawn from, which sampler 0 reads).

#include "quench/Bindings.hlsli"
#include "quench/Fullscreen.hlsli"

#include "CloudUniforms.h"

cbuffer CloudNoiseBlock : QUENCH_UNIFORM(0) {
    CloudUniforms cloudNoise;
};

uint quenchNoiseHash(int3 c, uint seed) {
    uint h = uint(c.x) * 0x8da6b343u;
    h ^= uint(c.y) * 0xd8163841u;
    h ^= uint(c.z) * 0xcb1ab31fu;
    h ^= seed * 0x9e3779b9u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

float3 quenchNoiseHash3(int3 c, uint seed) {
    const uint a = quenchNoiseHash(c, seed);
    const uint b = quenchNoiseHash(c, seed + 1u);
    const uint d = quenchNoiseHash(c, seed + 2u);
    return float3(float(a >> 8), float(b >> 8), float(d >> 8)) * (1.0 / 16777216.0);
}

int3 wrapCell(int3 c, int3 period) { return ((c % period) + period) % period; }
int3 wrapCell(int3 c, int period) { return wrapCell(c, int3(period, period, period)); }

// Gradient noise with a period of `period` lattice cells along each axis, about -1..1.
float tilingPerlin(float3 p, int3 period, uint seed) {
    const float3 i = floor(p);
    const float3 f = p - i;
    const float3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float corners[8];
    for (int k = 0; k < 8; ++k) {
        const int3 o = int3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        const float3 g = normalize(quenchNoiseHash3(wrapCell(int3(i) + o, period), seed) * 2.0 - 1.0 + 1e-4);
        corners[k] = dot(g, f - float3(o));
    }
    const float x0 = lerp(corners[0], corners[1], u.x);
    const float x1 = lerp(corners[2], corners[3], u.x);
    const float x2 = lerp(corners[4], corners[5], u.x);
    const float x3 = lerp(corners[6], corners[7], u.x);
    return lerp(lerp(x0, x1, u.y), lerp(x2, x3, u.y), u.z) * 1.6;
}
float tilingPerlin(float3 p, int period, uint seed) { return tilingPerlin(p, int3(period, period, period), seed); }

// 1 - the distance to the nearest of one random point per cell, `period` cells per side: 1 at the points, 0 between.
float tilingWorley(float3 p, int period, uint seed) {
    const float3 i = floor(p);
    const float3 f = p - i;
    float best = 1e9;
    for (int z = -1; z <= 1; ++z)
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                const int3 o = int3(x, y, z);
                const float3 r = float3(o) + quenchNoiseHash3(wrapCell(int3(i) + o, period), seed) - f;
                best = min(best, dot(r, r));
            }
    return 1.0 - saturate(sqrt(best));
}

// The same with round tops, 1 - the squared distance: a cap over every point, creases where the caps meet.
float tilingBillow(float3 p, int period, uint seed) {
    const float d = 1.0 - tilingWorley(p, period, seed);
    return 1.0 - d * d;
}

// Round caps, one per cell, all as round but of unequal height: the high ones swallow what stands close to them. Where
// two meet, the crease is a narrow round valley.
float tilingPuffs(float3 p, int period, uint seed) {
    const float3 i = floor(p);
    const float3 f = p - i;
    float best = -1.0;
    for (int z = -1; z <= 1; ++z)
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                const int3 cell = wrapCell(int3(i) + int3(x, y, z), period);
                const float3 to = float3(int3(x, y, z)) + quenchNoiseHash3(cell, seed) - f;
                const float high = float(quenchNoiseHash(cell, seed + 5u) >> 8) * (1.0 / 16777216.0);
                const float v = lerp(0.55, 1.0, high) - dot(to, to);
                const float k = max(0.090 - abs(v - best), 0.0);
                best = max(best, v) + k * k * 2.7778;
            }
    return best;
}

// Billows on billows from `cells` per side: each octave stands on the crests of the one before and is half as high in
// its creases, which stay smooth.
float puffFbm(float3 uvw, int cells, int octaves, uint seed) {
    float sum = 0.0;
    float amplitude = 1.0;
    float stand = 1.0;
    int period = cells;
    for (int i = 0; i < octaves; ++i) {
        const float v = tilingPuffs(uvw * float(period), period, seed + uint(i) * 13u);
        sum += v * amplitude * stand;
        stand = 0.5 + 0.5 * smoothstep(0.25, 0.75, v);
        amplitude *= 0.42;
        period *= 2;
    }
    return sum;
}

// Three octaves of Worley noise from `cells` per side of the tile (uvw in 0..1).
float worleyFbm(float3 uvw, int cells, uint seed) {
    return tilingWorley(uvw * float(cells), cells, seed) * 0.625 +
           tilingWorley(uvw * float(cells * 2), cells * 2, seed + 11u) * 0.25 +
           tilingWorley(uvw * float(cells * 4), cells * 4, seed + 23u) * 0.125;
}

float perlinFbm(float3 uvw, int cells, int octaves, uint seed) {
    float sum = 0.0;
    float amplitude = 1.0;
    float norm = 0.0;
    int period = cells;
    for (int i = 0; i < octaves; ++i) {
        sum += tilingPerlin(uvw * float(period), period, seed + uint(i) * 7u) * amplitude;
        norm += amplitude;
        amplitude *= 0.5;
        period *= 2;
    }
    return sum / norm;
}

float remapClamped(float v, float lo, float hi, float newLo, float newHi) {
    return saturate(newLo + (v - lo) / max(hi - lo, 1e-5) * (newHi - newLo));
}

// Folded sheets of cloud, drawn out by a warp: high along thin curved filaments, low between them.
float wispFbm(float3 uvw, int cells, uint seed) {
    const float3 warp = float3(perlinFbm(uvw, cells, 2, seed), perlinFbm(uvw, cells, 2, seed + 41u),
                               perlinFbm(uvw, cells, 2, seed + 83u));
    const float3 q = uvw + warp * (0.9 / float(cells));
    float sum = 0.0;
    float amplitude = 0.5;
    int period = cells;
    for (int i = 0; i < 3; ++i) {
        const float ridge = 1.0 - abs(tilingPerlin(q * float(period), period, seed + 131u + uint(i) * 7u));
        sum += ridge * ridge * amplitude;
        amplitude *= 0.55;
        period *= 2;
    }
    return sum;
}

float stored(float z) { return saturate(0.5 + z / 7.0); }

// Cells that fill the plane, `period` per side of the tile: 0 on the borders between them, 1 well inside. Their points
// keep some distance from each other, as the cells of a cloud field do.
float closedCells(float2 uv, int period, uint seed) {
    const float2 p = uv * float(period);
    const float2 i = floor(p);
    const float2 f = p - i;
    float first = 1e9;
    float second = 1e9;
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x) {
            const float3 r = quenchNoiseHash3(wrapCell(int3(int(i.x) + x, int(i.y) + y, 0), period), seed);
            const float2 to = float2(float(x), float(y)) + 0.5 + (r.xy - 0.5) * 0.78 - f;
            const float d = length(to) * lerp(0.86, 1.16, r.z);
            if (d < first) {
                second = first;
                first = d;
            } else {
                second = min(second, d);
            }
        }
    return saturate((second - first) * 1.35);
}

#if defined(QUENCH_ENTRY_cloud_noise_fs)
float4 cloud_noise_fs(FullscreenOut vin) : SV_Target0 {
    const float slices = max(cloudNoise.noise.y, 1.0);
    const float3 uvw = float3(vin.uv, (cloudNoise.noise.x + 0.5) / slices);
    const int kind = int(cloudNoise.noise.z);
    [branch] if (kind == 0) {
        const float worley4 = tilingWorley(uvw * 4.0, 4, 2u);
        const float worley8 = tilingWorley(uvw * 8.0, 8, 13u);
        const float worley16 = tilingWorley(uvw * 16.0, 16, 25u);
        const float worley = worley4 * 0.625 + worley8 * 0.25 + worley16 * 0.125;
        const float finer = tilingWorley(uvw * 8.0, 8, 3u) * 0.7 + tilingWorley(uvw * 16.0, 16, 14u) * 0.3;
        const float finest = tilingWorley(uvw * 16.0, 16, 4u);
        const float perlin = perlinFbm(uvw, 4, 3, 1u) * 0.5 + 0.5;
        const float perlinWorley = remapClamped(perlin, worley - 1.0, 1.0, 0.0, 1.0);
        const float fbm = worley * 0.625 + finer * 0.25 + finest * 0.125;
        const float shape = remapClamped(perlinWorley, fbm - 1.0, 1.0, 0.0, 1.0);
        const float cells = tilingBillow(uvw * 7.0, 7, 51u) * 0.8 + tilingBillow(uvw * 14.0, 14, 52u) * 0.2;
        const float broad = perlinFbm(uvw, 3, 3, 61u);
        // The means and deviations are measured over the tile.
        return float4(stored((shape - 0.780) / 0.053), stored((cells - 0.702) / 0.148), stored(broad / 0.208), 1.0);
    }
    [branch] if (kind == 1) {
        const float cut = QUENCH_CLOUD_CUT;
        return saturate(float4(cut - (puffFbm(uvw, 4, 3, 5u) - 0.730) * 0.790, cut - (wispFbm(uvw, 4, 90u) - 0.560) * 1.5,
                               cut - (puffFbm(uvw, 2, 4, 17u) - 0.855) * 0.898, 1.0));
    }
    const float3 p = float3(vin.uv, 0.0);
    [branch] if (kind == 3) {
        float sum = 0.0;
        float amplitude = 1.0;
        float power = 0.0;
        for (int i = 0; i < 6; ++i) {
            const int3 cellsOf = int3(4 << i, 13 << i, 1);
            sum += tilingPerlin(p * float3(cellsOf), cellsOf, 34u + uint(i) * 7u) * amplitude;
            power += amplitude * amplitude;
            amplitude *= 0.74;
        }
        // The deviation of one octave is measured; the mean of the exponential is 1.
        const float ice = exp(sum / (sqrt(power) * 0.282) * 0.95 - 0.45);
        // Closed cells: how far a place is from the gap round its cell. Each carries a few lumps.
        const float2 bend = float2(tilingPerlin(p * 7.0, 7, 36u), tilingPerlin(p * 7.0, 7, 37u)) * 0.018 +
                            float2(tilingPerlin(p * 61.0, 61, 58u), tilingPerlin(p * 61.0, 61, 59u)) * 0.0022;
        const float2 b = vin.uv + bend;
        const float cells = closedCells(b, 44, 38u) * 0.80 + closedCells(b, 101, 39u) * 0.20;
        const float rows = tilingPerlin(float3(b, 0.0) * float3(9.0, 25.0, 1.0), int3(9, 25, 1), 44u);
        return float4(saturate(ice * 0.2), stored(perlinFbm(p, 4, 5, 42u) / 0.180), saturate(cells),
                      saturate(0.5 + rows * 0.8));
    }
    return float4(perlinFbm(p, 4, 5, 8u) * 0.5 + 0.5, worleyFbm(p, 6, 9u), perlinFbm(p, 16, 3, 10u) * 0.5 + 0.5,
                  worleyFbm(p, 24, 11u));
}
#endif

#if defined(QUENCH_ENTRY_cloud_noise_level_fs)
Texture3D<float4> finerTex : QUENCH_TEXTURE(0);
SamplerState finerSampler : QUENCH_SAMPLER(0);

// The middle of a texel is the corner between eight of the finer level: one filtered reading is their mean.
float4 cloud_noise_level_fs(FullscreenOut vin) : SV_Target0 {
    const float z = (cloudNoise.noise.x + 0.5) / cloudNoise.noise.y;
    return finerTex.SampleLevel(finerSampler, float3(vin.uv, z), cloudNoise.noise.z);
}
#endif
