#ifndef QUENCH_PROBES_HLSLI
#define QUENCH_PROBES_HLSLI

// The irradiance probe grid of quench::render::Renderer (IndirectLight::Probes and RayTraced; FrameUniforms
// probeGrid, probeCounts, probeAtlas): probes on a world-aligned grid around the camera, each an octahedral map of
// the light arriving from every direction (cosine-weighted, stored as irradiance / pi, so color += value * albedo as
// with the sky ambient) and one of the distance to the surfaces around it (mean and mean square), which keeps light
// from leaking through walls (Majercik et al. 2019, "Dynamic Diffuse Global Illumination with Ray-Traced Irradiance
// Fields"). Cascades (RenderSettings::probeCascades): grids of the same counts around the same point, each twice the
// spacing of the one before; a point takes the finest cascade whose probes surround it, blended into the next one
// over the last cell before its edge. A probe's maps are one tile of each atlas: its slot is its cell modulo the
// counts (a cascade scrolls with the camera without moving data), tile x = slot.x + slot.y * counts.x, tile y =
// slot.z + cascade * counts.z; tiles have a one-texel border copied from the opposite edge for bilinear filtering.
// The irradiance alpha is 1 where a probe has a value and 0 where it has none (a probe that came into the grid and
// waits for its turn to be traced, or one left out by classification). With relocation or classification
// (probeAtlas.w) the irradiance atlas has rows of data below the tiles, a texel per probe (quenchProbeDataTexel):
// xyz the probe's offset from the middle of its cell (m), w its state (raylight.hlsl, rt_probe_data_fs).

#include "quench/Frame.hlsli"

// Diffuse irradiance from the sky hemisphere, blended with the ground bounce by the normal.
float3 quenchAmbient(float3 N) {
    return lerp(quenchFrame.groundAmbient.rgb, quenchFrame.skyAmbient.rgb, N.y * 0.5 + 0.5);
}

static const uint kQuenchProbeRelocation = 1u;
static const uint kQuenchProbeClassification = 2u;

float quenchSignNotZero(float v) { return v >= 0.0 ? 1.0 : -1.0; }

// Octahedral map of the unit sphere onto [-1, 1]^2, +y at the center.
float2 quenchOctEncode(float3 n) {
    const float3 a = n / max(abs(n.x) + abs(n.y) + abs(n.z), 1e-6);
    float2 e = a.xz;
    if (a.y < 0.0) e = (1.0 - abs(a.zx)) * float2(quenchSignNotZero(a.x), quenchSignNotZero(a.z));
    return e;
}

float3 quenchOctDecode(float2 e) {
    float3 n = float3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    if (n.y < 0.0) n.xz = (1.0 - abs(n.zx)) * float2(quenchSignNotZero(n.x), quenchSignNotZero(n.z));
    return normalize(n);
}

// For a moving grid the lookup, history, ray directions and relocation offsets all live in
// the same rigid frame. Only the rays themselves and their hit lighting are evaluated in world space.
float3 quenchProbeOrigin() {
    return float3(quenchFrame.probeX.w, quenchFrame.probeY.w, quenchFrame.probeZ.w);
}

float3 quenchProbeWorldDirection(float3 d) {
    return d.x * quenchFrame.probeX.xyz + d.y * quenchFrame.probeY.xyz + d.z * quenchFrame.probeZ.xyz;
}

float3 quenchProbeLocalDirection(float3 d) {
    return float3(dot(d, quenchFrame.probeX.xyz), dot(d, quenchFrame.probeY.xyz), dot(d, quenchFrame.probeZ.xyz));
}

int3 quenchProbeCounts() { return int3(quenchFrame.probeCounts.xyz); }
int quenchProbeCascades() { return clamp(int(quenchFrame.probeAtlas.z), 1, QUENCH_MAX_PROBE_CASCADES); }
uint quenchProbeFlags() { return uint(quenchFrame.probeAtlas.w); }
int3 quenchProbeFirst(int cascade) { return int3(quenchFrame.probeGrid[cascade].xyz); }
float quenchProbeSpacing(int cascade) { return quenchFrame.probeGrid[cascade].w; }

// A probe sits in the middle of its cell, off the planes at whole multiples of the spacing (floors at y = 0).
float3 quenchProbePosition(int3 cell, int cascade) { return (float3(cell) + 0.5) * quenchProbeSpacing(cascade); }

// The storage slot of a world cell.
int3 quenchProbeSlot(int3 cell) {
    const int3 c = quenchProbeCounts();
    return ((cell % c) + c) % c;
}

// A probe's tile (in tiles) in both atlases.
int2 quenchProbeTile(int3 slot, int cascade) {
    const int3 c = quenchProbeCounts();
    return int2(slot.x + slot.y * c.x, slot.z + cascade * c.z);
}

// The rows of probe data below the irradiance atlas's tiles (0 without relocation and classification).
float quenchProbeDataRows() {
    return quenchProbeFlags() != 0u ? float(quenchProbeCounts().z * quenchProbeCascades()) : 0.0;
}

// The texel of a probe's data in the irradiance atlas.
int2 quenchProbeDataTexel(int3 slot, int cascade) {
    const int3 c = quenchProbeCounts();
    const int tiles = c.z * quenchProbeCascades() * int(quenchFrame.probeCounts.w);
    return int2(slot.x + slot.y * c.x, tiles + cascade * c.z + slot.z);
}

// Atlas size in texels for tiles of `tile` texels per side, with `rows` of data below them.
float2 quenchProbeAtlasSize(float tile, float rows) {
    const int3 c = quenchProbeCounts();
    return float2(float(c.x * c.y), float(c.z * quenchProbeCascades())) * tile + float2(0.0, rows);
}

// The uv of a direction in a probe's tile.
float2 quenchProbeUv(int3 slot, int cascade, float3 dir, float tile, float rows) {
    const float2 origin = float2(quenchProbeTile(slot, cascade)) * tile;
    const float2 oct = quenchOctEncode(dir) * 0.5 + 0.5;
    return (origin + 1.0 + oct * (tile - 2.0)) / quenchProbeAtlasSize(tile, rows);
}

// The 8 probes of one cascade around the biased point: the sum of their weighted values (`weights` the sum of the
// weights), each weighted by trilinear position, by whether the surface faces it, by whether it can see the probe (a
// Chebyshev test against the probe's distances) and by whether the probe has a value.
float3 quenchProbeCascadeLight(Texture2D<float4> irradiance, Texture2D<float4> distances, SamplerState s,
                               int cascade, float3 P, float3 N, float3 biased, out float weights) {
    const float spacing = quenchProbeSpacing(cascade);
    const int3 first = quenchProbeFirst(cascade);
    const int3 counts = quenchProbeCounts();
    const float irradianceTile = quenchFrame.probeCounts.w, distanceTile = quenchFrame.probeAtlas.x;
    const float rows = quenchProbeDataRows();
    const bool relocated = (quenchProbeFlags() & kQuenchProbeRelocation) != 0u;
    const float3 g = biased / spacing - 0.5;
    const int3 base = int3(floor(g));
    const float3 alpha = g - float3(base);
    float3 sum = float3(0.0, 0.0, 0.0);
    weights = 0.0;
    for (int i = 0; i < 8; ++i) {
        const int3 offset = int3(i & 1, (i >> 1) & 1, (i >> 2) & 1);
        const int3 cell = base + offset;
        if (any(cell < first) || any(cell >= first + counts)) continue;
        const int3 slot = quenchProbeSlot(cell);
        float3 probe = quenchProbePosition(cell, cascade);
        if (relocated) probe += irradiance.Load(int3(quenchProbeDataTexel(slot, cascade), 0)).xyz;
        const float3 trilinear = lerp(1.0 - alpha, alpha, float3(offset));
        const float3 toProbe = normalize(probe - P);
        const float facing = (dot(toProbe, N) + 1.0) * 0.5;
        float w = facing * facing + 0.2;
        const float3 fromProbe = biased - probe;
        const float d = length(fromProbe);
        const float2 m =
            distances.SampleLevel(s, quenchProbeUv(slot, cascade, fromProbe / max(d, 1e-4), distanceTile, 0.0), 0.0)
                .xy;
        if (d > m.x) {
            const float variance = abs(m.y - m.x * m.x);
            const float diff = d - m.x;
            const float chebyshev = variance / max(variance + diff * diff, 1e-6);
            w *= max(chebyshev * chebyshev * chebyshev, 0.05);
        }
        w = max(w, 1e-6);
        if (w < 0.2) w *= w * w / 0.04; // small weights fall off faster: less light through thin walls
        const float4 e = irradiance.SampleLevel(s, quenchProbeUv(slot, cascade, N, irradianceTile, rows), 0.0);
        w *= trilinear.x * trilinear.y * trilinear.z * e.a;
        sum += w * e.rgb;
        weights += w;
    }
    return sum;
}

// Clearance in cells to the unsnapped footprint. Normalising a partial
// set of probes cancels the last row's falloff. Fading against the integer
// first cell instead would move that edge by a whole cell on every scroll.
float quenchProbeEdge(float3 biased, int cascade) {
    const float3 offset = abs(biased - quenchFrame.probeCenter.xyz) / quenchProbeSpacing(cascade);
    const float3 inside = 0.5 * float3(quenchProbeCounts()) - offset;
    return min(min(inside.x, inside.y), inside.z);
}

// The light the grid gives a surface at P with normal N seen from V (irradiance / pi): from the finest cascade
// whose probes surround the point (a cell of overlap with the next), fading to `fallback` over the final
// cascade's outermost cell.
float3 quenchProbeIrradiance(Texture2D<float4> irradiance, Texture2D<float4> distances, SamplerState s, float3 P,
                             float3 N, float3 V, float3 fallback) {
    [branch] if (quenchFrame.rayLighting.y > 0.5) {
        P = quenchProbeLocalDirection(P - quenchProbeOrigin());
        N = quenchProbeLocalDirection(N);
        V = quenchProbeLocalDirection(V);
    }
    const int cascades = quenchProbeCascades();
    const float3 shift = N * 0.2 + V * 0.8;
    float bias = quenchFrame.probeAtlas.y;
    if (cascades == 1) {
        const float3 biased = P + shift * bias;
        const float blend = smoothstep(0.0, 1.0, quenchProbeEdge(biased, 0));
        [branch] if (blend <= 0.0) return fallback;
        float weights;
        const float3 sum = quenchProbeCascadeLight(irradiance, distances, s, 0, P, N, biased, weights);
        return weights > 1e-5 ? lerp(fallback, sum / weights, blend) : fallback;
    }
    float3 light = float3(0.0, 0.0, 0.0);
    float left = 1.0;
    for (int c = 0; c < cascades; ++c, bias *= 2.0) {
        const float3 biased = P + shift * bias;
        const float edge = quenchProbeEdge(biased, c);
        const float blend = c + 1 < cascades ? saturate(edge - 1.0) : smoothstep(0.0, 1.0, edge);
        if (blend <= 0.0) continue;
        float weights;
        const float3 sum = quenchProbeCascadeLight(irradiance, distances, s, c, P, N, biased, weights);
        if (weights > 1e-5) {
            light += left * blend * (sum / weights);
            left *= 1.0 - blend;
        }
        if (left <= 0.0) break;
    }
    return light + left * fallback;
}

// The same for one ray among many (a hit of a ray whose light is averaged with others): of the eight probes and the
// cascades two are drawn, by their share, in place of all. `at`: three numbers in 0..1; `light` of the normal N and
// `behind` of -N.
void quenchProbeDrawn(Texture2D<float4> irradiance, Texture2D<float4> distances, SamplerState s, float3 P, float3 N,
                      float3 V, float3 at, inout float3 light, inout float3 behind) {
    [branch] if (quenchFrame.rayLighting.y > 0.5) {
        P = quenchProbeLocalDirection(P - quenchProbeOrigin());
        N = quenchProbeLocalDirection(N);
        V = quenchProbeLocalDirection(V);
    }
    const int cascades = quenchProbeCascades();
    const float3 shift = N * 0.2 + V * 0.8;
    float bias = quenchFrame.probeAtlas.y;
    int cascade = -1;
    float3 biased = P;
    for (int c = 0; c < cascades && cascade < 0; ++c, bias *= 2.0) {
        biased = P + shift * bias;
        const float edge = quenchProbeEdge(biased, c);
        const float blend = c + 1 < cascades ? saturate(edge - 1.0) : smoothstep(0.0, 1.0, edge);
        if (frac(at.x + at.y * 7.0) < blend) cascade = c;
    }
    if (cascade < 0) return;
    const float spacing = quenchProbeSpacing(cascade);
    const int3 first = quenchProbeFirst(cascade);
    const int3 counts = quenchProbeCounts();
    const float irradianceTile = quenchFrame.probeCounts.w, distanceTile = quenchFrame.probeAtlas.x;
    const float rows = quenchProbeDataRows();
    const float3 g = biased / spacing - 0.5;
    const int3 base = int3(floor(g));
    const float3 alpha = g - float3(base);
    float3 sum = float3(0.0, 0.0, 0.0), sumBehind = float3(0.0, 0.0, 0.0);
    float weights = 0.0;
    [loop] for (int i = 0; i < 2; ++i) {
        const float3 u = i == 0 ? at : 1.0 - at;
        const int3 cell = base + int3(u.x < alpha.x, u.y < alpha.y, u.z < alpha.z);
        if (any(cell < first) || any(cell >= first + counts)) continue;
        const int3 slot = quenchProbeSlot(cell);
        const float3 probe = quenchProbePosition(cell, cascade);
        const float3 fromProbe = biased - probe;
        const float d = length(fromProbe);
        const float2 m =
            distances.SampleLevel(s, quenchProbeUv(slot, cascade, fromProbe / max(d, 1e-4), distanceTile, 0.0), 0.0)
                .xy;
        float w = 1.0;
        if (d > m.x) {
            const float variance = abs(m.y - m.x * m.x);
            const float chebyshev = variance / max(variance + (d - m.x) * (d - m.x), 1e-6);
            w = max(chebyshev * chebyshev * chebyshev, 0.02);
        }
        const float4 e = irradiance.SampleLevel(s, quenchProbeUv(slot, cascade, N, irradianceTile, rows), 0.0);
        w *= e.a;
        sum += e.rgb * w;
        sumBehind += irradiance.SampleLevel(s, quenchProbeUv(slot, cascade, -N, irradianceTile, rows), 0.0).rgb * w;
        weights += w;
    }
    if (weights <= 1e-5) return;
    light = sum / weights;
    behind = sumBehind / weights;
}

#endif
