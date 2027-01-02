// The water (src/render/Water.cpp, docs/water.md): the waves of a sea evaluated on the GPU every frame, and the
// surface drawn from them.
//
// The waves. A cascade's spectrum (quench/WaterField.h: QuenchWaveMode, two float4 per mode) is turned into the
// spectra of its eight fields at the frame's time (water_spectrum_cs), transformed along rows and then along columns
// by a radix-2 inverse FFT in workgroup memory, one pass per axis (water_fft_cs), and written into the cascade's
// layer of three textures (water_resolve_fs), whose mips are made afterwards. Buffers hold float4 elements only, so
// their layout is the same in SPIR-V, MSL, DXIL and WGSL: two per mode or texel, every cascade one after the other.
// Without compute shaders the last buffer is filled from water::Surface instead, and the rest is the same.
//
//   displacement  xyz: where the water point resting at a texel is, relative to its rest position (world x, y, z;
//                 the choppiness applied): what the vertices read
//   derivatives   xy: the height's slope over the rest position (x, z), zw: the stretch of the horizontal motion
//                 along x and z (the choppiness applied; negative where the water gathers)
//   extra         x: the shear of the horizontal motion (dDx/dz = dDz/dx), y: the mark of folded water: the
//                 cascade's own share of how far the surface is compressed (its Jacobian minus 1), kept at its lowest
//                 and let back up slowly, so that a crest that broke leaves its foam on the water it passed
//
// The surface. Rings of a square grid around the camera, each with cells twice the size of the one inside it
// (water_vs: positions from the vertex index, moved onto the next ring's grid toward the rim so that the rings join
// without a seam, displaced by the cascades at the mip level that fits the cells), shaded per pixel from the
// derivatives at the rest position (water_fs): the normal, the roughness of the waves a pixel does not resolve, the
// sky's and the sun's reflection, and under it the scene behind the water (copies of the image and the depth made
// before the water is drawn, water_copy_fs) through the water's absorption and scattering, and the foam.
//
// Bindings. Compute: uniform slot 0 WaterSimUniforms, read storage 0 the source, read-write storage 0 the target.
// water_resolve_fs: uniform slot 1 WaterResolveUniforms, sampler 0 the previous frame's extra, storage 0 the fields.
// The draw: uniform slot 0 FrameUniforms and slot 1 WaterDrawUniforms, vertex and fragment; vertex samplers 0 the
// displacement, 1 the bed map; fragment samplers 0 the derivatives, 1 the extra, 2 and 3 the image and the depth
// behind the water, 4 the sun's shadow cascades, 5 the weather maps (the clouds' shadow, the rain's maps), 6 the sky
// cube, 7 the bed map, 8 the wake map (also vertex sampler 2), 9 the sun visibility mask, 10 the traced reflections,
// 11 the traced floor (bounded water) or 11 and 12 the image and depth without what is near the camera and 13 the
// trail map (open water). Fragment uniform slot 2 holds LightUniforms.
// water_bed_fs: sampler 0 the depth of the bed instances seen from above.
// water_wake_fs: uniform slot 1 WaterWakeUniforms, samplers 0 the wake map before the step, 1 the trail map.
// water_trail_fs: uniform slot 1 WaterTrailUniforms, samplers 0 the trail map before the step, 1 the wake map.
// water_near_fs: uniform slot 1 WaterDrawUniforms, samplers 0 the displacement, 1 the bed map, 2 the wake map, 3 the
// trail map. It fills a layer of the derivatives' texture behind the cascades (QUENCH_WATER_NEAR_LAYER), which only
// rays read.
//
// Wakes (the wake map: water_wake_fs): a local square in which the water that bodies push aside spreads
// as waves, the long ones faster than the short ones. The surface adds the map's height, slope and foam to the sea's.
// The trail map (water_trail_fs) is a square several times as wide that keeps the foam and the air in the water where
// the wake map has moved on.
//
// The shore (the bed map: the water's depth over the instances a game marks as the water's bed, in two squares
// around the camera, water_bed_fs): the waves fade over the last metres of depth, and foam washes up the shore.

#include "quench/Bindings.hlsli"

#include "WaterUniforms.h"
#include "WakeOptics.hlsli"

// ---------------------------------------------------------------- the waves

#if defined(QUENCH_ENTRY_water_spectrum_cs) || defined(QUENCH_ENTRY_water_fft_cs)
#include "quench/WaterField.h"

StructuredBuffer<float4> source : QUENCH_STORAGE(0);
RWStructuredBuffer<float4> target : QUENCH_RW_STORAGE(0);
cbuffer SimBlock : QUENCH_UNIFORM(0) {
    WaterSimUniforms sim;
};
#endif

#if defined(QUENCH_ENTRY_water_spectrum_cs)
// Every mode's fields at the frame's time.
[numthreads(QUENCH_WATER_GROUP, QUENCH_WATER_GROUP, 1)]
void water_spectrum_cs(uint3 id : SV_DispatchThreadID) {
    const uint n = uint(sim.grid.x);
    if (id.x >= n || id.y >= n) return;
    const uint e = ((id.z * n + id.y) * n + id.x) * 2u;
    QuenchWaveMode m;
    m.amplitude = source[e];
    m.wave = source[e + 1u];
    const QuenchWaveSignals s = quenchWaveSignals(m, sim.stage.x);
    target[e] = s.a;
    target[e + 1u] = s.b;
}
#endif

#if defined(QUENCH_ENTRY_water_fft_cs)
uint waterReverse(uint v, uint bits) {
    uint r = 0u;
    for (uint b = 0u; b < bits; ++b) {
        r = (r << 1) | (v & 1u);
        v >>= 1;
    }
    return r;
}

float4 waterTimes(float4 v, float2 w) {
    return float4(v.x * w.x - v.y * w.y, v.x * w.y + v.y * w.x, v.z * w.x - v.w * w.y, v.z * w.y + v.w * w.x);
}

// One group owns a complete row or column. Butterfly pairs at a given stage are disjoint.
groupshared float4 fieldA[QUENCH_WATER_FFT_LINE];
groupshared float4 fieldB[QUENCH_WATER_FFT_LINE];

[numthreads(QUENCH_WATER_GROUP, QUENCH_WATER_GROUP, 1)]
void water_fft_cs(uint3 group : SV_GroupID, uint lane : SV_GroupIndex) {
    const uint n = uint(sim.grid.x);
    const uint bits = uint(sim.grid.y);
    const uint lanes = QUENCH_WATER_GROUP * QUENCH_WATER_GROUP;
    const bool column = sim.stage.y > 0.5;
    const uint first = group.z * n * n + (column ? group.x : group.x * n);
    const uint stride = column ? n : 1u;
    for (uint j = lane; j < n; j += lanes) {
        const uint address = (first + j * stride) * 2u;
        const uint dest = waterReverse(j, bits);
        fieldA[dest] = source[address];
        fieldB[dest] = source[address + 1u];
    }
    for (uint stage = 0u; stage < bits; ++stage) {
        GroupMemoryBarrierWithGroupSync();
        const uint halfLength = 1u << stage;
        for (uint j = lane; j < n / 2u; j += lanes) {
            const uint k = j & (halfLength - 1u);
            const uint ia = (j - k) * 2u + k;
            const uint ib = ia + halfLength;
            const float angle = 6.28318531 * float(k) / float(halfLength * 2u);
            const float2 w = float2(cos(angle), sin(angle));
            const float4 a = fieldA[ia], b = fieldB[ia];
            const float4 ta = waterTimes(fieldA[ib], w), tb = waterTimes(fieldB[ib], w);
            fieldA[ia] = a + ta;
            fieldA[ib] = a - ta;
            fieldB[ia] = b + tb;
            fieldB[ib] = b - tb;
        }
    }
    GroupMemoryBarrierWithGroupSync();
    for (uint j = lane; j < n; j += lanes) {
        const uint address = (first + j * stride) * 2u;
        target[address] = fieldA[j];
        target[address + 1u] = fieldB[j];
    }
}
#endif

#if defined(QUENCH_ENTRY_water_resolve_fs)
#include "quench/Fullscreen.hlsli"

Texture2DArray<float4> historyTex : QUENCH_TEXTURE(0);
SamplerState historySampler : QUENCH_SAMPLER(0);
StructuredBuffer<float4> fields : QUENCH_STORAGE(1);
cbuffer ResolveBlock : QUENCH_UNIFORM(1) {
    WaterResolveUniforms wr;
};

struct ResolveOut {
    float4 displacement : SV_Target0;
    float4 derivatives : SV_Target1;
    float4 extra : SV_Target2;
};

ResolveOut water_resolve_fs(FullscreenOut i) {
    const uint n = uint(wr.grid.x);
    const uint2 p = min(uint2(i.position.xy), uint2(n - 1u, n - 1u));
    const uint e = ((uint(wr.grid.y) * n + p.y) * n + p.x) * 2u;
    const float4 a = fields[e];      // Dx, Dz, Dy, dDx/dz
    const float4 b = fields[e + 1u]; // dDy/dx, dDy/dz, dDx/dx, dDz/dz
    const float chop = wr.grid.z;
    const float2 stretch = b.zw * chop;
    const float shear = a.w * chop;
    // How far the cascade's own motion compresses the water here: the Jacobian of rest -> moved, minus 1.
    const float fold = (1.0 + stretch.x) * (1.0 + stretch.y) - shear * shear - 1.0;
    float mark = fold;
    [branch] if (wr.grid.w > 0.5) {
        const float3 at = float3((float2(p) + 0.5) / float(n), wr.grid.y);
        mark = min(fold, historyTex.SampleLevel(historySampler, at, 0.0).g + wr.foam.x);
    }
    ResolveOut o;
    o.displacement = float4(a.x * chop, a.z, a.y * chop, 1.0);
    o.derivatives = float4(b.x, b.y, stretch.x, stretch.y);
    o.extra = float4(shear, mark, 0.0, 1.0);
    return o;
}
#endif

// ---------------------------------------------------------------- the scene behind the water

#if defined(QUENCH_ENTRY_water_copy_fs)
#include "quench/Fullscreen.hlsli"

Texture2D<float4> colorTex : QUENCH_TEXTURE(0);
SamplerState colorSampler : QUENCH_SAMPLER(0);
Texture2D<float> depthTex : QUENCH_TEXTURE(1);
SamplerState depthSampler : QUENCH_SAMPLER(1);

struct CopyOut {
    float4 color : SV_Target0;
    float4 depth : SV_Target1;
};

CopyOut water_copy_fs(FullscreenOut i) {
    CopyOut o;
    o.color = colorTex.SampleLevel(colorSampler, i.uv, 0.0);
    o.depth = float4(depthTex.SampleLevel(depthSampler, i.uv, 0.0), 0.0, 0.0, 1.0);
    return o;
}
#endif

// ---------------------------------------------------------------- the bed map

#if defined(QUENCH_ENTRY_water_bed_fs)
#include "quench/Fullscreen.hlsli"

Texture2D<float> bedDepthTex : QUENCH_TEXTURE(0);
SamplerState bedDepthSampler : QUENCH_SAMPLER(0);

// A layer of the bed map from the depth of the bed instances seen from above (0 at QUENCH_WATER_BED_ABOVE m over the
// water's level, 1 QUENCH_WATER_BED_RANGE m below that, and where nothing was drawn): the water's depth (m), negative
// on land.
float4 water_bed_fs(FullscreenOut i) : SV_Target0 {
    const float depth = bedDepthTex.SampleLevel(bedDepthSampler, i.uv, 0.0);
    return float4(depth * QUENCH_WATER_BED_RANGE - QUENCH_WATER_BED_ABOVE, 0.0, 0.0, 1.0);
}
#endif

// What a shore is like, for the surf (waterShoreAt): over the rows, then over the columns, each a walk to both sides with
// growing steps. What they look for falls away with the square of the distance, so the two walks find it in the plane.
#if defined(QUENCH_ENTRY_water_shore_rows_fs) || defined(QUENCH_ENTRY_water_shore_fs)
#include "quench/Fullscreen.hlsli"

cbuffer WaterShoreBlock : QUENCH_UNIFORM(1) {
    WaterShoreUniforms shoreStep;
};

// Close enough together that a rock of four metres is never stepped over: it would show in some rows and not in others.
static const int kShoreTaps = 22;
static const float kShoreTap[kShoreTaps] = {1.0,  2.0,  3.0,  4.0,  6.0,  8.0,  10.0, 13.0, 16.0, 20.0, 24.0,
                                            28.0, 32.0, 36.0, 40.0, 44.0, 48.0, 54.0, 60.0, 66.0, 72.0, 80.0};
static const float kShoreFar2 = QUENCH_WATER_SHORE_FAR * QUENCH_WATER_SHORE_FAR;
#endif

#if defined(QUENCH_ENTRY_water_shore_rows_fs)
Texture2D<float> shoreDepthTex : QUENCH_TEXTURE(0);
SamplerState shoreDepthSampler : QUENCH_SAMPLER(0);

float shoreDepth(float2 uv) {
    return shoreDepthTex.SampleLevel(shoreDepthSampler, uv, 0.0) * QUENCH_WATER_BED_RANGE - QUENCH_WATER_BED_ABOVE;
}

// x: the depth (m), y: the depth felt along the row, zw: the squares of the ways along it to land and to water (m^2).
float4 water_shore_rows_fs(FullscreenOut i) : SV_Target0 {
    const float here = shoreDepth(i.uv);
    float feels = here;
    float2 way = here > 0.0 ? float2(kShoreFar2, 0.0) : float2(0.0, kShoreFar2);
    [unroll] for (int side = -1; side <= 1; side += 2) {
        float last = here, at = 0.0;
        for (int k = 0; k < kShoreTaps; ++k) {
            const float x = kShoreTap[k] * shoreStep.step.z;
            if (x > QUENCH_WATER_SHORE_FAR) break;
            const float d = shoreDepth(i.uv + shoreStep.step.xy * (float(side) * kShoreTap[k]));
            feels = max(feels, d - QUENCH_WATER_SHORE_FALL * x * x);
            [branch] if ((d > 0.0) != (last > 0.0)) {
                // Between two taps the ground may fall from a cliff: the line is found by halving.
                float2 from = float2(at, last), to = float2(x, d);
                for (int h = 0; h < 4 && to.x - from.x > 0.3 * shoreStep.step.z; ++h) {
                    const float middle = 0.5 * (from.x + to.x);
                    const float2 halfway = i.uv + shoreStep.step.xy * (float(side) * middle / shoreStep.step.z);
                    const float there = shoreDepth(halfway);
                    if ((there > 0.0) == (last > 0.0)) from = float2(middle, there);
                    else to = float2(middle, there);
                }
                const float line_ = lerp(from.x, to.x, from.y / (from.y - to.y));
                if (d > 0.0) way.y = min(way.y, line_ * line_);
                else way.x = min(way.x, line_ * line_);
            }
            last = d;
            at = x;
        }
    }
    return float4(here, feels, way);
}
#endif

#if defined(QUENCH_ENTRY_water_shore_fs)
Texture2D<float4> shoreRowsTex : QUENCH_TEXTURE(0);
SamplerState shoreRowsSampler : QUENCH_SAMPLER(0);
Texture2D<float> shoreBedTex : QUENCH_TEXTURE(1);
SamplerState shoreBedSampler : QUENCH_SAMPLER(1);

// A layer of the bed map with surf: waterShoreAt.
float4 water_shore_fs(FullscreenOut i) : SV_Target0 {
    const float4 here = shoreRowsTex.SampleLevel(shoreRowsSampler, i.uv, 0.0);
    float feels = here.y;
    float2 way = here.zw;
    [unroll] for (int side = -1; side <= 1; side += 2) {
        float last = here.x, at = 0.0;
        for (int k = 0; k < kShoreTaps; ++k) {
            const float y = kShoreTap[k] * shoreStep.step.z, y2 = y * y;
            if (y > QUENCH_WATER_SHORE_FAR) break;
            const float4 row = shoreRowsTex.SampleLevel(
                shoreRowsSampler, i.uv + shoreStep.step.xy * (float(side) * kShoreTap[k]), 0.0);
            feels = max(feels, row.y - QUENCH_WATER_SHORE_FALL * y2);
            // Straight up the column the line is found between two taps; beside it a row's own way counts.
            [branch] if ((row.x > 0.0) != (last > 0.0)) {
                float2 from = float2(at, last), to = float2(y, row.x);
                for (int h = 0; h < 4 && to.x - from.x > 0.3 * shoreStep.step.z; ++h) {
                    const float middle = 0.5 * (from.x + to.x);
                    const float2 halfway = i.uv + shoreStep.step.xy * (float(side) * middle / shoreStep.step.z);
                    const float there = shoreRowsTex.SampleLevel(shoreRowsSampler, halfway, 0.0).x;
                    if ((there > 0.0) == (last > 0.0)) from = float2(middle, there);
                    else to = float2(middle, there);
                }
                const float line_ = lerp(from.x, to.x, from.y / (from.y - to.y));
                if (row.x > 0.0) way.y = min(way.y, line_ * line_);
                else way.x = min(way.x, line_ * line_);
            }
            if (row.x > 0.0) way.x = min(way.x, row.z + y2);
            else way.y = min(way.y, row.w + y2);
            last = row.x;
            at = y;
        }
    }
    const float depth = shoreBedTex.SampleLevel(shoreBedSampler, i.uv, 0.0) * QUENCH_WATER_BED_RANGE -
                        QUENCH_WATER_BED_ABOVE;
    const float away = here.x > 0.0 ? sqrt(min(way.x, kShoreFar2)) : -sqrt(min(way.y, kShoreFar2));
    // The slope: at the waterline from the depth felt there, farther out from the way to it.
    const float bend = 2.0 * sqrt(QUENCH_WATER_SHORE_FALL * max(feels - max(here.x, 0.0), 0.0));
    const float slope = max(bend, here.x > 0.0 ? here.x / max(away, 1.5) : 0.0);
    // It fades out with the way to the line, before the walks begin to miss small rocks.
    const float steep = smoothstep(QUENCH_WATER_SHORE_GENTLE, QUENCH_WATER_SHORE_STEEP, slope) *
                        (1.0 - smoothstep(0.5, 0.92, abs(away) / QUENCH_WATER_SHORE_FAR));
    return float4(depth, feels, away, steep);
}
#endif

// ---------------------------------------------------------------- the light the waves throw back

#if defined(QUENCH_ENTRY_water_light_vs) || defined(QUENCH_ENTRY_water_light_fs)
#include "quench/WaterLight.hlsli"

cbuffer WaterLightBlock : QUENCH_UNIFORM(1) {
    WaterLightUniforms wl;
};

struct WaterLightVaryings {
    float4 position : SV_Position;
    float2 from : TEXCOORD0; // where on the patch the light left the water (in texels of the tile)
    float2 at : TEXCOORD1;   // where it goes through the water's level again, sent back along the flat water's ray
};
#endif

#if defined(QUENCH_ENTRY_water_light_vs)
Texture2DArray<float4> lightWavesTex : QUENCH_TEXTURE(0);
SamplerState lightWavesSampler : QUENCH_SAMPLER(0);

// A grid of the water's facets over a patch and a little around it, each vertex moved to where its light is after
// the way wl.way.w.
WaterLightVaryings water_light_vs(uint vid : SV_VertexID) {
    const uint side = uint(wl.grid.x) + 1u;
    const float2 g = float2(float(vid % side), float(vid / side)) / wl.grid.x;
    const float2 uv = g * (1.0 + 2.0 * wl.grid.y) - wl.grid.y;
    const float4 d = lightWavesTex.SampleLevel(lightWavesSampler, float3(uv + 0.5 * wl.patch.z, wl.patch.y), wl.patch.w);
    const float2 steep = d.xy / max(1.0 + d.zw, 0.5);
    const float3 L = wl.way.xyz;
    const float3 r = reflect(-L, normalize(float3(-steep.x, 1.0, -steep.y)));
    const float2 off = wl.way.w * (r.xz + L.xz * (r.y / L.y));
    WaterLightVaryings o;
    o.from = uv * QUENCH_WATER_LIGHT_TILE;
    o.at = o.from + off * (QUENCH_WATER_LIGHT_TILE / wl.patch.x);
    const float tile = QUENCH_WATER_LIGHT_TILE + 2.0 * QUENCH_WATER_LIGHT_BORDER;
    const float2 texel = o.at + QUENCH_WATER_LIGHT_BORDER;
    o.position = float4((texel.x + wl.grid.z * tile) / tile - 1.0, 1.0 - 2.0 * texel.y / tile, 0.5, 1.0);
    return o;
}
#endif

#if defined(QUENCH_ENTRY_water_light_fs)
// The light of a facet over the area it lands on: as many times denser as that is smaller. Facets whose light crosses
// land on one another and add up; the narrowest are held (the sun is half a degree wide).
float4 water_light_fs(WaterLightVaryings i) : SV_Target0 {
    if (any(i.at < -QUENCH_WATER_LIGHT_BORDER) || any(i.at > QUENCH_WATER_LIGHT_TILE + QUENCH_WATER_LIGHT_BORDER))
        discard;
    const float2 a = ddx(i.from), b = ddy(i.from);
    return wl.channel * min(abs(a.x * b.y - a.y * b.x), 9.0);
}
#endif

// ---------------------------------------------------------------- the wake map

#if defined(QUENCH_ENTRY_water_wake_fs)
#include "quench/Common.hlsli"
#include "quench/Fullscreen.hlsli"
#include "quench/WaterField.h"

cbuffer WaterWakeBlock : QUENCH_UNIFORM(1) {
    WaterWakeUniforms ww;
};

Texture2D<float4> wakeBeforeTex : QUENCH_TEXTURE(0);
SamplerState wakeBeforeSampler : QUENCH_SAMPLER(0);
Texture2D<float4> wakeTrailTex : QUENCH_TEXTURE(1);
SamplerState wakeTrailSampler : QUENCH_SAMPLER(1);

// The map before the step at a uv of the map as it lies now: r the water's height over the sea's (m), g its speed
// upward (m/s), b the foam's cover, a the air beaten into the water under it (0..1). Outside the map as it
// lay the water is still, with what the trail map holds of older wakes on it.
float4 wakeBefore(float2 uv) {
    const float2 at = uv + ww.step.xy;
    [branch] if (ww.step.w < 0.5 || any(at < 0.0) || any(at > 1.0)) {
        const float2 far = (ww.place.xy + (uv - 0.5) * ww.place.z - ww.trail.xy) * ww.trail.z + 0.5;
        if (ww.trail.z <= 0.0 || any(far < 0.0) || any(far > 1.0)) return float4(0.0, 0.0, 0.0, 0.0);
        return float4(0.0, 0.0, wakeTrailTex.SampleLevel(wakeTrailSampler, far, 0.0).rg);
    }
    return wakeBeforeTex.SampleLevel(wakeBeforeSampler, at, 0.0);
}

// Move a cross section of water from the keel into two diverging shoulders.
// Each raised lobe is half as wide as the central hollow. Their continuous
// areas cancel at every station, including where the two crests overlap.
// Returns signed displacement in units of draft and the breaking crest mask.
float2 bowSection(float station, float across, float width) {
    const float run = saturate(1.10 - station);
    const float centre = 0.14 + run * (1.76 - 0.63 * run);
    const float gate = smoothstep(0.0, 0.23, run) * (1.0 - smoothstep(0.39, 0.96, run));
    const float3 d = float3(across - centre, across + centre, 0.5 * across) / width;
    const float3 bell = saturate(1.0 - d * d);
    const float3 weight = bell * bell;
    const float crests = weight.x + weight.y;
    return gate * float2(crests - weight.z, saturate(crests));
}

// A screw raises a widening boil with two shallow return troughs. Each cross
// section has zero signed area before sampling. The pulse travels down the
// jet even before the hull moves. x is signed lift, y the breaking core.
float2 jetSection(float2 q, float t, float side, float minWidth, float bend, float breaker) {
    const float phase = 7.85398163 * t - 1.32 * q.x + side * 2.7 + 1.8 * bend;
    const float swell = 0.91 + 0.30 * sin(phase) + 0.16 * sin(1.5 * phase - 0.7 * q.x);
    const float width = max(minWidth, (0.90 + 0.12 * max(q.x, 0.0)) * (1.22 - 0.22 * breaker));
    const float y = (q.y - 0.24 * sin(0.5 * phase) - 0.61 * bend) / width;
    const float2 bell = saturate(1.0 - float2(1.0, 0.25) * (y * y));
    const float2 weight = bell * bell;
    const float gate = smoothstep(-1.6, 1.65, q.x) * (1.0 - smoothstep(3.0, 10.0, q.x));
    const float churn = gate * swell * (0.31 + 0.83 * breaker);
    // A steep boil spills into foam. Limit its lift smoothly across the
    // whole section while keeping the breaking peaks fully aerated.
    const float lift = 1.36 * churn / (1.0 + 0.8 * churn);
    return float2(lift * (2.0 * weight.x - weight.y), churn * weight.y);
}

// The stream function of the eddies in churned water (m2/s for an amplitude of 1 m/s).
float wakeEddies(float2 at) { return valueNoise(at * 0.47 + 3.0) + 0.42 * valueNoise(at * 1.15 + 31.0); }

// The water's height at a whole number of texels from here.
float wakeHeight(float2 uv, float x, float y) {
    const float2 at = uv + float2(x, y) * ww.place.w + ww.step.xy;
    if (ww.step.w < 0.5 || any(at < 0.0) || any(at > 1.0)) return 0.0;
    return wakeBeforeTex.SampleLevel(wakeBeforeSampler, at, 0.0).r;
}

// The mean height over the four turns of a point, and over the eight of one off the axes and diagonals.
float wakeTurns(float2 uv, float x, float y) {
    return 0.25 * (wakeHeight(uv, x, y) + wakeHeight(uv, -y, x) + wakeHeight(uv, -x, -y) + wakeHeight(uv, y, -x));
}
float wakeOrbit(float2 uv, float x, float y) { return 0.5 * (wakeTurns(uv, x, y) + wakeTurns(uv, x, -y)); }

// Water waves are pulled back by gravity times their height times their wave number, so long ones outrun short ones
// (w^2 = g k over deep water). This is that wave number applied to the map (1 / texel): each ring's weight was fitted
// so that together they follow it from waves of two texels to waves of a hundred, within a tenth on average. For one
// sine wave of height a it is a k: how steep it is.
float wakeRestoring(float2 uv, float here, float beside) {
    return 2.2501 * here - 1.5470 * beside - 0.1285 * wakeTurns(uv, 1.0, 1.0) - 0.2647 * wakeOrbit(uv, 2.0, 1.0) -
           0.0866 * wakeTurns(uv, 5.0, 0.0) - 0.0882 * wakeTurns(uv, 3.0, 3.0) - 0.0453 * wakeOrbit(uv, 9.0, 4.0) -
           0.0452 * wakeTurns(uv, 20.0, 0.0) - 0.0446 * wakeTurns(uv, 14.0, 14.0);
}

// How far a hull presses the water down, in shares of its deepest, at `q` in half lengths and half widths. `tail` is
// how far it reaches astern of the middle: a slow stern drags dead water along, and the sea closes behind both as if
// the hull went on for half its length (an estimate). Without it the water would close as an ideal fluid does and heap
// up against the transom. On the plane the water leaves the stern cleanly, and the tail is gone.
static const float kWakeTail = 2.0;
float wakePress(float2 q, float tail) {
    q.x /= q.x < 0.0 ? tail : 1.0;
    const float inside = saturate(1.0 - dot(q, q));
    return inside * inside;
}

float4 water_wake_fs(FullscreenOut i) : SV_Target0 {
    const float texel = ww.place.w;
    float4 s = wakeBefore(i.uv);
    const float dt = ww.step.z;
    [branch] if (dt <= 0.0) return s;
    const float cell = ww.place.z * texel;
    const float4 l = wakeBefore(i.uv - float2(texel, 0.0)), r = wakeBefore(i.uv + float2(texel, 0.0));
    const float4 d = wakeBefore(i.uv - float2(0.0, texel)), u = wakeBefore(i.uv + float2(0.0, texel));
    const float4 around = 0.25 * (l + r + d + u);
    // Waves of every length at their own speed, so that a hull's waves fan out behind it instead of keeping the shape
    // they were made with. Water full of bubbles churns: its eddies wear the short waves down.
    const float steep = wakeRestoring(i.uv, s.r, around.r) / cell;
    const float worn = min((ww.churned.w + 0.40 * saturate(1.5 * s.a)) * dt / (cell * cell), 0.8);
    float speed = lerp(s.g, around.g, worn) - dt * ww.wave.x * steep;
    // A wave breaks when gravity cannot hold its crest any more, at about 0.44 of its height times its wave number.
    speed *= 1.0 - 3.0 * dt * smoothstep(0.25, 0.59, steep);
    speed *= ww.wave.y;
    float height = lerp(s.r, around.r, worn) + dt * speed;
    // The bodies. A hull moves the water out of its way: the surface rises where the hull arrives (its bow) and falls
    // where it leaves (its stern), and the two spread as its wake. Behind
    // its stern, as wide as the hull, its propeller and the water that closes there churn up foam and beat air
    // into the water: unevenly from place to place (a wash of white water in clumps, not a band), spreading as it
    // ages, the foam gone within seconds, the pale water under it later. Where the wave of a fast hull stands high it
    // breaks into foam (the bow wave's two lines).
    const float2 world = ww.place.xy + (i.uv - 0.5) * ww.place.z;
    float foam = lerp(s.b, around.b, ww.churned.y);
    float air = lerp(s.a, around.a, ww.churned.z);
    const float2 waterPos = world - ww.flow.xy;
    const float uneven = saturate(0.22 + 1.8 * valueNoise(waterPos * 0.9 + 7.0) * valueNoise(waterPos * 2.6 + 19.0) +
                                  0.3 * valueNoise(waterPos * 0.33 + 3.0));
    float2 drift = 0.0;
    float spray = 0.0;   // foam that lands or boils up here (1/s)
    float bubbles = 0.0; // the same for the air under it
    float dilution = 0.0;
    float entrained = 0.70;
    float hollow = 0.0; // how deep a hull holds the water down here (m), and how firmly (0..1)
    float held = 0.0;
    float clean = 0.0;
    float breaking = 0.0; // how readily a hull's waves break here (0..1)
    float covered = 0.0;  // 1: under a hull, where no crest can spill
    float narrow = 0.0;   // 1: near a wash too narrow for eddies of metres
    const int stamps = int(ww.wave.w);
    for (int k = 0; k < stamps; ++k) {
        // A fast bow can cross several texels in one rendered frame. Evaluate
        // every wake step at its own hull position, in phase with the jets.
        const float2 heading = ww.from[k].zw;
        const float2 travel = heading * ww.wash[k].z;
        const float2 offset = world - ww.from[k].xy + travel * ww.pulse.y;
        const float2 q = float2(dot(offset, heading) / ww.shape[k].x,
                                dot(offset, float2(-heading.y, heading.x)) / ww.shape[k].y);
        // A hull's waves break once it goes fast for its length: from a Froude number of about a quarter. A sailing
        // boat at three knots slides through the water with a smooth wake, however high its waves stand in this map
        // (the free waves travel at a speed close to hers and heap up around her).
        const float way = abs(ww.wash[k].z);
        const float froude = way * rsqrt(19.62 * ww.shape[k].x);
        const float reached = 3.0 * ww.shape[k].x + 3.5 * way;
        const float frothing = saturate(ww.chines[k].w);
        // The hull's foam setting controls the wash it lays down. A steep wave
        // still breaks of its own accord even when the hull leaves no froth.
        breaking = max(breaking, smoothstep(0.26, 0.55, froude) * saturate(3.0 - 2.0 * length(offset) / reached));
        covered = max(covered, saturate(4.0 - 4.0 * dot(q, q)));
        const float plane = ww.wash[k].x;
        const float chine = q.y < 0.0 ? ww.chines[k].x : ww.chines[k].y;
        const float4 transom = ww.transoms[k];
        const float2 behind = transom.xy - world - travel * ww.pulse.y;
        const float astern = dot(behind, heading), off = dot(behind, float2(-heading.y, heading.x));
        const float lengthOfHollow = max(1.5 * sqrt(max(transom.w, 0.0) / 4.905) * ww.wash[k].z, 0.5);
        // Only the water close to the transom still feels its pull. Leave a margin for
        // the sweep of the edge and the last of the returning water.
        [branch] if (transom.w > 0.0 && astern > -1.6 && astern < 3.0 * lengthOfHollow + 1.65 * max(way, 1.0) &&
                     abs(off) < 7.0 * transom.z + 1.5) {
            const float across = off;
            // Up to the edge the water lies against the bottom. Behind it gravity closes the hollow.
            const float under = quenchTransomHollow(astern, across / transom.z, transom.z, transom.w, ww.wash[k].z);
            [branch] if (under > hollow) {
                hollow = under;
                held = smoothstep(0.0, 0.06, under) * (1.0 - smoothstep(0.1, 0.6, astern));
            }
            // What the sides have thrown up did not pass under the bottom: the sheet that runs off it is clear.
            const float edge = smoothstep(-0.8, -0.4, astern) * (1.0 - smoothstep(0.0, 0.3, astern));
            const float dry = quenchTransomDry(transom.w, ww.wash[k].z);
            const float beside = abs(across) / transom.z;
            clean = max(clean, edge * (1.0 - smoothstep(0.85, 1.05, beside)) * dry);
            // Fast water leaves the edge as it ran along the bottom: a hollow as deep as the edge, and beside it the
            // water that the bottom has pushed out. Each cross section is let go once, as the edge passes over it.
            // From there on gravity closes the hollow, heaps the water up where the sides meet and sends the waves out.
            // On the plane the water already runs together as it leaves the edge. How fast was fitted to the heights
            // measured behind a model (see quenchTransomHollow): without it the hollow is half as long again, and the
            // ridge behind it a quarter lower.
            const float soft = max(0.9, 3.0 * cell);
            const float swept = smoothstep(-soft, 0.0, astern) - smoothstep(-soft, 0.0, astern - way * dt);
            [branch] if (swept * dry > 0.0) {
                // A ruffled lip lets go unevenly along the track, each side by itself.
                const float2 axis = waterPos + across * float2(-heading.y, heading.x);
                const float lip = valueNoise(axis * 0.55 + sign(across) * 29.0) - 0.5;
                const float width = max(0.9, 1.9 * cell / transom.z);
                const float shoulder = saturate(1.0 - (beside - 1.6) * (beside - 1.6) / (width * width));
                const float section = quenchTransomSection(beside);
                const float lobe = 0.519 / width * shoulder * shoulder; // on each side as much water as in the hollow's half
                // Three quarters of the hollow's water stand beside it. The rest flew off as spray.
                height += swept * dry * transom.w * (0.75 * (1.0 + lip) * lerp(1.0, chine, 0.5) * lobe - section);
                speed += swept * dry * transom.w * 0.9 * plane * sqrt(4.905 / transom.z) * (section - lobe);
            }
            // The hollow closes from the sides. The water that falls in there churns, in patches that run together
            // astern.
            const float along = astern / lengthOfHollow;
            const float on = along + 0.6 * beside * beside + 0.7 * (valueNoise(waterPos * 1.3 + 50.0) - 0.5);
            [branch] if (dry > 0.0 && on > 0.4 && on < 2.6 && beside < 1.6) {
                const float wander = 0.74 * (valueNoise(waterPos * 0.55 + 81.0) - 0.5);
                const float falls = frothing * dry * smoothstep(0.4, 1.6, on) * (1.0 - smoothstep(1.7, 2.6, on)) *
                                    (1.0 - smoothstep(0.35, 1.2, abs(across / transom.z + wander)));
                spray += 5.2 * falls * saturate(2.0 * valueNoise(waterPos * 1.35 + 67.0) - 0.50);
                bubbles += 3.2 * falls * (0.4 + uneven);
            }
        }
        // The hull presses on the water it moves over with its weight: as much as a V bottom of this draught displaces
        // that fills four tenths of the box around it. The surface takes what the step has moved of that. What left a
        // dry transom is no longer pressed.
        const float made = ww.wash[k].z * dt / ww.shape[k].x;
        const float tail = lerp(kWakeTail, 1.0, plane);
        [branch] if (q.x < 1.0 + abs(made) && q.x > -tail - abs(made) && abs(q.y) < 1.0)
            height += ww.shape[k].z * (wakePress(q, tail) - wakePress(q + float2(made, 0.0), tail));
        // With explicit screws only a little foam still comes from hull closure.
        const float radius = ww.chines[k].z;
        narrow = max(narrow, radius > 0.0 ? saturate((0.35 - radius) / 0.12) * saturate(3.0 - length(offset) / reached)
                                          : 0.0);
        const float2 stern = float2((q.x + 0.85) / 0.5, q.y / lerp(1.25, 0.34, plane));
        const float wash = sqrt(saturate(1.0 - dot(stern, stern))) * (radius > 0.0 ? 0.17 : 1.0);
        [branch] if (wash > 0.0) {
            foam += dt * ww.shape[k].w * wash * uneven * (1.0 - foam);
            air += dt * ww.shape[k].w * wash * (1.0 - air);
        }
        // Deposit each screw separately in the existing wave field. Only a
        // small patch near the transom needs the two profile evaluations.
        [branch] if (radius > 0.0) {
            const float4 jets = ww.jets[k];
            const float2 axis = jets.xy;
            const float2 lateral = float2(-axis.y, axis.x);
            const float metres = ww.place.z * texel;
            const float2 step = dt * float2(dot(travel, axis), dot(travel, lateral)) / radius;
            const float minWidth = 1.5 * metres / radius;
            const float reach = 11.0 * radius + 3.0 * metres + abs(ww.wash[k].z) * dt;
            [unroll] for (int j = 0; j < 2; ++j) {
                const float drive = j == 0 ? jets.z : jets.w;
                const float2 outlet = j == 0 ? ww.outlets[k].xy : ww.outlets[k].zw;
                const float2 delta = world - outlet + travel * ww.pulse.y;
                [branch] if (drive > 0.0 && dot(delta, delta) < reach * reach) {
                    const float2 p = float2(dot(delta, axis), dot(delta, lateral)) / radius;
                    // Sample the water's eddies on the jet axis. Across each
                    // section both troughs bend with the crest, keeping the
                    // displaced volume balanced as the boil breaks up.
                    const float2 slice = waterPos - lateral * dot(delta, lateral);
                    const float bend = 2.0 * valueNoise(slice * 0.96 + 7.5 * float(j)) - 1.0;
                    const float breaker = smoothstep(0.15, 0.80, valueNoise(slice * 1.15 + 17.4 * float(j) + 5.3));
                    const float2 here = jetSection(p, ww.pulse.x, float(j), minWidth, bend, breaker);
                    const float before = jetSection(p + step, ww.pulse.x - dt, float(j), minWidth, bend, breaker).x;
                    // Stamp the change only. No piling up on a stationary
                    // boat, and released crests spread after a turn or cut.
                    height += ww.boils[k].x * drive * min(0.43, 0.56 * radius) * (here.x - before);
                    const float churn = drive * here.y;
                    const float rate = 0.83 + 0.22 * abs(ww.wash[k].z) / radius;
                    // Its white water strays from the axis and spreads here more, there less. The more air is in it,
                    // the more it is one band without gaps.
                    const float full = saturate(0.5 * ww.boils[k].y - 0.5);
                    const float stray = (2.0 * valueNoise(slice * 0.45 + 11.0 * float(j) + 40.0) - 1.0) *
                                        lerp(2.4, 0.5, full);
                    const float burst = lerp(0.55, 0.9, full) +
                                        lerp(1.1, 0.7, full) * valueNoise(slice * 1.1 + 3.0 * float(j) + 60.0);
                    const float froth = jetSection(float2(p.x, (p.y - stray) / burst), ww.pulse.x, float(j), minWidth,
                                                   bend, lerp(breaker, max(breaker, 0.6), full)).y;
                    const float white = ww.chines[k].w * ww.boils[k].y * rate * drive * froth *
                                        lerp(0.20 + uneven, 0.70 + 0.4 * uneven, full);
                    spray += white;
                    bubbles += lerp(1.5, 3.0, full) * white;
                    // The aerated core stays in the water that passed the drive. The
                    // short surface boil and the deeper trail have different lifetimes.
                    const float planeWash = plane * smoothstep(4.0, 11.0, way) * (1.0 - ww.boils[k].x);
                    const float core = planeWash * ww.chines[k].w * saturate(ww.boils[k].y) * rate * churn;
                    spray += 0.55 * core;
                    bubbles += 3.8 * core;
                    // The aerated core runs astern, then spreads as it slows.
                    const float spread = clamp(p.y * 0.52, -1.0, 1.0);
                    const float2 jet = (axis * 2.9 + lateral * spread) * (churn / metres);
                    if (dot(jet, jet) > dot(drift, drift)) {
                        drift = jet;
                        entrained = 0.70;
                        dilution = 0.18 * churn * abs(spread);
                    }
                }
            }
        }
        // A planing hull sheds a sheet on either side forward of midships. Carry the froth
        // outwards in the map so the two arms stay behind as the hull turns. Between them the
        // propeller wash spreads more slowly. Use the strongest current where wakes cross.
        // The hull advances through this texel between wake steps. Inject
        // only the change in displacement so a crest cannot stack up here.
        // Leave the released wave in the map to propagate after a turn.
        // Scale the source only. A change of heel must not re-shape the track
        // already left behind, or change the volume displaced by the bow.
        const float bow = plane * ww.wash[k].w;
        [branch] if (bow > 0.0 && q.x > -0.5 && q.x < 1.10 && abs(q.y) < 2.5) {
            const float advance = min(0.60, dt * ww.wash[k].z / ww.shape[k].x);
            // Keep the signed shoulder and its return trough wide enough
            // to survive the transition to the second surface ring.
            const float width = clamp(2.4 * ww.place.z * texel / ww.shape[k].y, 0.45, 0.72);
            const float2 here = bowSection(q.x, q.y, width);
            const float before = bowSection(q.x + advance, q.y, width).x;
            const float draft = ww.boils[k].z;
            const float load = bow * smoothstep(1.0, 9.0, ww.wash[k].z);
            height += (here.x - before) * min(0.32, 0.62 * draft) * load;
            // Small aerated patches peel away from the rising face and join
            // the existing spray at the chines. The centreline stays dark.
            const float breaker = here.y * smoothstep(0.36, 0.78, abs(q.y));
            const float peeled =
                load * lerp(1.0, chine, smoothstep(0.30, 0.92, abs(q.y))) * ww.shape[k].w * breaker * (0.32 + uneven);
            spray += peeled;
            bubbles += peeled;
            const float outward = breaker * load * ww.wash[k].y;
            const float2 front = float2(-heading.y, heading.x) * (sign(q.y) * outward);
            if (dot(front, front) > dot(drift, drift)) {
                drift = front;
                entrained = 0.70;
                dilution = 0.0;
            }
        }
        [branch] if (plane > 0.0 && q.x < 0.85) {
            const float across = abs(q.y);
            const float age = (0.85 - q.x) * ww.shape[k].x / max(ww.wash[k].z, 1.0);
            // Beyond both the landing area and the current there is no more input.
            if ((q.x < -0.5 && age >= 5.4) || across >= 6.0 + age * 2.0) continue;
            // Pull the broken sheets away from the propeller jet. Vary the
            // current over metre-scale patches in the water, independently
            // of the fine bubbles, so the two edges curl at different rates.
            const float eddy = valueNoise(waterPos * 0.37 + 23.0);
            const float side = smoothstep(0.36, 0.94, across - age * 0.27);
            const float flow = plane * (1.0 - smoothstep(0.8, 5.4, age)) *
                               (1.0 - smoothstep(4.0, 6.0, across - age * 2.0));
            const float v = ww.wash[k].y * flow * side * (0.22 + 1.04 * eddy);
            const float2 velocity = float2(-heading.y, heading.x) * (sign(q.y) * v);
            if (dot(velocity, velocity) > dot(drift, drift)) {
                drift = velocity;
                // This outward sheet is shallow. The cloud underneath loses its
                // momentum sooner and stays on the curve described by the screws.
                entrained = lerp(0.55, 0.07, smoothstep(0.36, 0.95, age));
                // The outward current stretches the sheet where it accelerates. Lose cover there
                // instead of duplicating a full texel into every texel the moving front passes.
                const float spread = 4.0 * side * (1.0 - side);
                dilution = flow * spread * ww.wash[k].y * ww.place.z * texel / ww.shape[k].y;
                // Thin the outer sheets in patches as their outward current slows. Integrate
                // the loss here so the remaining foam stays behind when the boat turns.
                const float thinning = side * smoothstep(0.45, 1.8, age);
                dilution += flow * thinning * (0.04 + 0.14 * (1.0 - uneven));
            }
            // Farther astern only the current remains. The spray has already landed.
            if (q.x <= -0.5) continue;
            // The fan lands farther out and farther aft than its root. The root
            // stays aerated while the falling lip breaks into patchy streaks.
            const float reach = saturate(ww.wash[k].z * 0.093);
            const float along = saturate((0.79 - q.x) / 1.22);
            const float start = 0.64 + 0.46 * smoothstep(0.0, 0.63, along);
            // It comes down in fingers, some long and some short, and leaves gaps between them towards its lip.
            const float finger = 0.65 * valueNoise(waterPos * 1.7 + 47.0) + 0.35 * valueNoise(waterPos * 4.1 + 9.0);
            const float span = 0.18 + reach * (0.25 + 0.98 * along) * (0.64 + 0.36 * chine) *
                                          max(0.24, 0.54 + 1.14 * eddy + 1.1 * (finger - 0.5));
            const float radial = (across - start) / span;
            const float contact = smoothstep(0.0, 0.20, along) * (1.0 - smoothstep(0.55, 1.0, along));
            const float gaps = smoothstep(0.32, 0.60, 0.55 * valueNoise(waterPos * 2.3 + 13.0) +
                                                          0.45 * valueNoise(waterPos * 5.3 + 31.0));
            const float whole = lerp(1.0, gaps, smoothstep(0.15, 0.75, radial));
            const float sheet = saturate(1.0 - abs(radial - 0.29) * 1.45) * whole;
            const float lip = saturate(1.0 - abs(radial - 0.85) * 3.3) * whole;
            const float lands = plane * chine * ww.shape[k].w * contact *
                                (sheet * (1.35 + uneven) + lip * 2.15 * uneven);
            spray += 0.77 * lands;
            bubbles += 0.61 * lands;
            // A short hit at a chine fans out farther than the continuous sheet. Follow
            // each fan back to the patch of water the hull hit, so its fingers land together.
            [branch] if (across > 1.0 && across < 4.1 && chine > 0.0) {
                const float outboard = across - 1.0;
                const float aft = (0.24 + 0.08 * outboard) * outboard;
                const float2 sideDir = float2(-heading.y, heading.x) * sign(q.y);
                const float2 root = waterPos + (heading * aft - sideDir * outboard) * ww.shape[k].y;
                const float kick = valueNoise(root * 0.79 + 33.0) * 0.72 + valueNoise(root * 1.91 + 9.0) * 0.28;
                const float hard = smoothstep(0.26, 0.79, kick) * (0.36 + 0.72 * chine);
                const float tip = reach * (0.65 + 1.72 * hard + 0.47 * (finger - 0.5));
                const float x = q.x + (aft * ww.shape[k].y) / ww.shape[k].x - 0.27;
                const float arrives = saturate(1.0 - abs(x) / 0.19) * (1.0 - smoothstep(tip - 0.34, tip, outboard));
                const float fan = plane * chine * ww.shape[k].w * arrives * hard * (0.36 + uneven + gaps);
                spray += 4.2 * fan;
                bubbles += 1.6 * fan;
            }
        }
    }
    // Blows on the water. The middle is driven down and the ring around it up by as much water, so that the sea keeps
    // its level. The white water comes apart towards the rim in patches and streaks.
    float white = 0.0;
    const int strikes = int(ww.pulse.z);
    for (int blow = 0; blow < strikes; ++blow) {
        const float2 away = world - ww.strikeAt[blow].xy, axis = ww.strikeAt[blow].zw;
        const float4 how = ww.strikeHow[blow];
        const float out2 = length(float2(dot(away, axis) / how.x, dot(away, float2(-axis.y, axis.x)) / how.y));
        if (out2 >= 2.0) continue;
        const float pit = saturate(1.0 - out2 * out2);
        const float ring = saturate(1.0 - 4.0 * (out2 - 1.5) * (out2 - 1.5));
        speed += how.z * (0.2083 * ring * ring - pit * pit);
        const float torn = 0.42 * valueNoise(waterPos * 0.83 + 53.0) + 0.34 * valueNoise(waterPos * 2.3 + 17.0) +
                           0.24 * valueNoise(waterPos * 5.9 + 5.0);
        // The foam comes up from the middle outwards. This step adds what is new of it since the last one.
        const float2 come = ww.strikeWhen[blow].xy;
        const float2 cover = how.w * (0.55 + 0.45 * uneven) * come *
                             smoothstep(0.0, 0.42, 1.18 + 2.1 * (torn - 0.5) - 0.86 * out2 / lerp(0.4, 1.0, come));
        white += saturate((cover.y - cover.x) / max(1.0 - cover.x, 0.01)) * (1.0 - white);
    }
    // Crossed shear fields are divergence-free. Only churned water needs the extra transport.
    [branch] if (ww.flow.z > 0.0 && foam + air > 0.0001) {
        drift += ww.flow.z * (0.66 * sin(waterPos.yx * float2(0.43, -0.57)) +
                              0.34 * sin(waterPos.yx * float2(1.13, 1.37) + 1.7));
    }
    // Churned water keeps turning over. Eddies of a metre or two tear the edges of what was beaten into it and mix
    // it with the water beside. A small screw's or a jet ski's wash is a straight band: its eddies are as small as it.
    [branch] if (air > 0.02) {
        const float3 e = float3(0.15, 0.0, 0.15 * ww.place.z * texel);
        const float here = wakeEddies(waterPos);
        drift += float2(wakeEddies(waterPos + e.yx) - here, here - wakeEddies(waterPos + e.xy)) *
                 (2.4 * (1.0 - 0.9 * narrow) * saturate(1.6 * air) / e.z);
    }
    // First-order upwind transport. Limit the Courant number, including on the finest map.
    [branch] if (dot(drift, drift) > 0.0) {
        const float2 move = abs(drift) * dt;
        const float2 weights = move / max(1.0, (move.x + move.y) * 1.25);
        const float2 advected = weights.x * ((drift.x > 0.0 ? l : r).ba - s.ba) +
                                weights.y * ((drift.y > 0.0 ? d : u).ba - s.ba);
        foam += advected.x * (1.0 - ww.churned.y);
        air += entrained * advected.y * (1.0 - ww.churned.z);
        foam *= exp(-dt * dilution * 2.0);
        air *= exp(-dt * dilution * (2.14 * entrained));
    }
    height = lerp(height, -hollow, held);
    foam *= 1.0 - clean;
    air *= 1.0 - clean;
    foam += saturate(dt * spray * 1.65) * (1.0 - foam);
    air += saturate(dt * bubbles) * (1.0 - air);
    foam += white * (1.0 - foam);
    air += 0.8 * white * (1.0 - air);
    // A crest too steep to stand spills down its face: white water on it, bubbles under it.
    const float spills = breaking * (1.0 - covered) * smoothstep(0.21, 0.46, steep);
    foam += saturate(dt * 9.0 * spills * (0.35 + uneven)) * (1.0 - foam);
    air += saturate(dt * 3.0 * spills) * (1.0 - air);
    // The waves leave the map at its rim instead of coming back from it.
    const float2 rim = min(i.uv, 1.0 - i.uv);
    const float gone = 1.0 - saturate(min(rim.x, rim.y) * ww.place.z / 14.0);
    const float kept = 1.0 - 0.12 * gone * gone;
    return float4(height * kept, speed * kept, saturate(foam) * ww.wave.z, saturate(air) * ww.churned.x);
}
#endif

// ---------------------------------------------------------------- the trail map

#if defined(QUENCH_ENTRY_water_trail_fs)
#include "quench/Common.hlsli"
#include "quench/Fullscreen.hlsli"

cbuffer WaterTrailBlock : QUENCH_UNIFORM(1) {
    WaterTrailUniforms wt;
};

Texture2D<float4> trailBeforeTex : QUENCH_TEXTURE(0);
SamplerState trailBeforeSampler : QUENCH_SAMPLER(0);
Texture2D<float4> trailWakeTex : QUENCH_TEXTURE(1);
SamplerState trailWakeSampler : QUENCH_SAMPLER(1);

float2 trailBefore(float2 uv) {
    const float2 at = uv + wt.step.xy;
    if (wt.step.w < 0.5 || any(at < 0.0) || any(at > 1.0)) return float2(0.0, 0.0);
    return trailBeforeTex.SampleLevel(trailBeforeSampler, at, 0.0).rg;
}

// The foam (r) and the air in the water (g) that the wakes have left, over a square several times as wide as the wake
// map and without waves: it takes over what the wake map holds and keeps it when that map moves on with the boat.
float4 water_trail_fs(FullscreenOut i) : SV_Target0 {
    const float2 world = wt.place.xy + (i.uv - 0.5) * wt.place.z;
    const float2 near = (world - wt.wake.xy) * wt.wake.z + 0.5;
    const float reach = 0.5 * wt.place.z * wt.place.w * wt.wake.z; // half a texel here, in uv of the wake map
    [branch] if (wt.wake.z > 0.0 && all(near > reach) && all(near < 1.0 - reach)) {
        float2 sum = 0.0;
        [unroll] for (int y = 0; y < 4; ++y)
            [unroll] for (int x = 0; x < 4; ++x)
                sum += trailWakeTex
                           .SampleLevel(trailWakeSampler, near + (float2(x, y) - 1.5) * (0.5 * reach), 0.0)
                           .ba;
        return float4(sum / 16.0, 0.0, 1.0);
    }
    const float2 s = trailBefore(i.uv);
    const float2 e = float2(wt.place.w, 0.0);
    const float2 around = 0.25 * (trailBefore(i.uv - e.xy) + trailBefore(i.uv + e.xy) + trailBefore(i.uv - e.yx) +
                                  trailBefore(i.uv + e.yx));
    float2 left = lerp(s, around, wt.fade.zw) * wt.fade.xy;
    // Boats beyond the wake map draw their track straight into this one.
    const int bodies = int(wt.wake.w);
    for (int k = 0; k < bodies; ++k) {
        const float2 made = wt.from[k].zw, behind = wt.from[k].xy - world;
        const float way = length(made), wide = wt.shape[k].x;
        [branch] if (way > 0.01 && dot(behind, behind) < (way + 2.0 * wide + 2.0) * (way + 2.0 * wide + 2.0)) {
            const float2 along = made / way;
            const float astern = dot(behind, along), across = abs(dot(behind, float2(-along.y, along.x)));
            const float texel = wt.place.z * wt.place.w;
            const float on = saturate(astern / texel + 0.5) * saturate((way - astern) / texel + 0.5) *
                             (1.0 - smoothstep(0.55, 1.0, across / max(wide, texel)));
            const float patchy = 0.55 + 0.9 * (valueNoise(world * 0.33 + 3.0) - 0.5);
            left = max(left, wt.shape[k].y * on * float2(patchy, 0.8));
        }
    }
    return float4(left, 0.0, 1.0);
}
#endif

// ---------------------------------------------------------------- the surface, and the view from under it

// water_bounded_fs is water_fs for a water with an end (WaterDrawUniforms::bounds): it discards what lies outside the
// rectangle. The sea's own entry has no discard: a fragment shader with one costs a tile-based GPU its hidden surface
// removal, and the waves cover one another at a low angle (0.2 to 0.6 ms of a 1080p frame on an M4 Pro).
#if defined(QUENCH_ENTRY_water_bounded_fs)
#define QUENCH_ENTRY_water_fs 1
#define QUENCH_WATER_BOUNDED 1
#define water_fs water_bounded_fs
#elif defined(QUENCH_ENTRY_water_hull_fs)
#define QUENCH_ENTRY_water_fs 1
#define water_fs water_hull_fs
#endif
// The open sea's own entries leave a basin's walls, lee and shifted reads out: code that never runs there still costs
// each of their pixels time.
#if (defined(QUENCH_ENTRY_water_fs) && !defined(QUENCH_WATER_BOUNDED)) || defined(QUENCH_ENTRY_water_near_fs) ||    \
    defined(QUENCH_ENTRY_water_surf_fs) || defined(QUENCH_ENTRY_water_stone_fs) ||                                   \
    defined(QUENCH_ENTRY_water_motion_fs)
#define QUENCH_WATER_OPEN 1
#endif

#if defined(QUENCH_ENTRY_water_vs) || defined(QUENCH_ENTRY_water_fs) || defined(QUENCH_ENTRY_water_under_fs) ||   \
    defined(QUENCH_ENTRY_water_near_fs) || defined(QUENCH_ENTRY_water_surf_fs) ||                                     \
    defined(QUENCH_ENTRY_water_stone_fs) || defined(QUENCH_ENTRY_water_motion_fs)
#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"
#include "quench/WaterField.h"

cbuffer WaterDrawBlock : QUENCH_UNIFORM(1) {
    WaterDrawUniforms wd;
};

#define WATER_SHELTER wd.shelter
#include "WaterShelter.hlsli"

// The shore's measures at this place: WaterDrawUniforms::waves.w and y and shore.y, and in a lee (waterShoreIn) what
// is left of them: how high the washes run up, how high the sea is, how deep its surf zone.
static float waterReach = 0.0;
static float waterTall = 0.0;
static float waterZone = 0.0;
void waterShoreOpen() {
    waterReach = wd.waves.w;
    waterTall = wd.waves.y;
    waterZone = wd.shore.y;
}
// `left`: what a lee leaves of the sea's height here (waterShelterHeight). A wash is never lower than a few
// centimetres, as on a calm sea (WaterRenderer::washReach).
void waterShoreIn(float left) {
    waterReach = wd.waves.w * clamp(left, min(0.06 / max(wd.waves.w, 0.01), 1.0), 1.0);
    waterTall = wd.waves.y * left;
    waterZone = 0.25 + (wd.shore.y - 0.25) * left;
}

// Ease out the entire wake over the last 24 m, including the longer-lived aerated water.
float wakeEnvelope(float2 uv) {
    const float2 rim = min(uv, 1.0 - uv);
    return smoothstep(0.0, 0.1875, min(rim.x, rim.y)) * wd.trail.w;
}

// Where the trail map holds a world xz, in its uv (xy), and how much of it shows there (z).
float3 waterTrailAt(float2 xz) {
    const float2 uv = (xz - wd.trail.xy) * wd.trail.z + 0.5;
    const float2 rim = min(uv, 1.0 - uv);
    return float3(uv, wd.trail.z > 0.0 ? smoothstep(0.0, 0.12, min(rim.x, rim.y)) : 0.0);
}

// How much of each cascade's waves a gust leaves on a basin. Its young chop grows and fades with the wind within
// seconds (a fetch-limited sea's height goes with the wind's speed), so a gust crosses the water as a rougher patch
// of higher, steeper crests and a lull as a smoother one; the slosh and a swell do not follow it
// (WaterDrawUniforms::gusts). A sea's waves came from far away: all 1.
float4 waterBasinGusts(float gust) {
    return 1.0 + wd.gusts * (clamp(1.0 + gust, 0.35, 1.9) - 1.0);
}

// What a cat's paw makes of the wind's ripples where it lies (`paw` from -1, the smooth lane of a lull, to 1, the
// middle of a paw): they stand up to 1.6 times as high in a paw and lie down to a quarter in a lane (ripples grow
// within tenths of a second and fade more slowly, so the lanes are smoother than the paws are rough).
float waterPawGain(float paw) { return paw >= 0.0 ? 1.0 + 0.6 * paw : 1.0 + 0.75 * paw; }

// How much of each cascade's waves a basin's gusts and cat's paws leave.
float4 waterBasinFollow(float gust, float paw) {
    return waterBasinGusts(gust) * (1.0 + wd.pawShares * (waterPawGain(paw) - 1.0));
}

#include "WaterSurface.hlsli"

// The water's depth over the bed at a world xz (m), from the bed map: negative on land, the deepest where no bed is
// or the map does not reach. The finer layer takes over from the coarser one inside its square.
float waterBedOver(Texture2DArray<float4> map, SamplerState mapSampler, float2 xz, int layers) {
    float depth = QUENCH_WATER_BED_RANGE - QUENCH_WATER_BED_ABOVE;
    for (int layer = layers - 1; layer >= 0; --layer) {
        const float4 place = wd.bed[layer];
        const float2 uv = (xz - place.xy) * place.z + 0.5;
        const float2 edge = min(uv, 1.0 - uv);
        const float inside = place.z > 0.0 ? saturate(min(edge.x, edge.y) * 16.0) : 0.0;
        [branch] if (inside > 0.0) {
            depth = lerp(depth, map.SampleLevel(mapSampler, float3(uv, float(layer)), 0.0).r, inside);
        }
    }
    return depth;
}

float waterBedDepth(Texture2DArray<float4> map, SamplerState mapSampler, float2 xz) {
    return waterBedOver(map, mapSampler, xz, QUENCH_WATER_BED_SHORES);
}

#include "WaterSurf.hlsli"

// The water at a place: what is suspended there, and clearer over a deep bed.
QuenchWaterOptics waterMedium(Texture2DArray<float4> map, SamplerState mapSampler, float2 xz) {
    float depth = QUENCH_WATER_BED_RANGE - QUENCH_WATER_BED_ABOVE;
    [branch] if (wd.shore.w > 0.5 && wd.bed[QUENCH_WATER_BED_LAYERS - 1].z > 0.0)
        depth = waterBedOver(map, mapSampler, xz, QUENCH_WATER_BED_LAYERS);
    return quenchWaterAt(wd.optics, xz.x, xz.y, depth);
}

// The share of each cascade's waves left over a bed that deep: whole from the depths of WaterDrawUniforms::shoal,
// none at the waterline (waves grow no higher than about the water is deep, and the long ones give way first: a
// storm's swell ends far out over a shelf, the chop the wind raises reaches the beach; how waves steepen and turn
// toward a shore is not modelled).
float4 waterShoals(float depth) {
    return float4(quenchWaterShoal(depth, wd.shoal.x), quenchWaterShoal(depth, wd.shoal.y),
                  quenchWaterShoal(depth, wd.shoal.z), quenchWaterShoal(depth, wd.shoal.w));
}

// The basin of a water with an end (docs/water.md, "Basins"; water::Basin, whose numbers WaterDrawUniforms holds): the
// wind's waves grow with how far it has blown over the water (none at the wall it comes over), and the nearest walls
// send back a share of the waves that run into them, seen as the waves at the place's mirror image behind each wall,
// mirrored, fading as they travel back.
struct WaterBasinAt {
    float4 shares;    // per cascade: what the wind's run to here leaves of its waves
    float4 weight[3]; // per image (across the wall along x, along z, from their corner) and cascade (0: none)
    float2 at[3];     // the images' rest positions (world xz)
    float2 flip[3];   // the mirrors' signs along x and z
};

// What a run of `fetch` m over the basin leaves of each cascade's waves.
float4 waterFetchShares(float fetch) {
    const float s = quenchWaterFetchStep(fetch, wd.basin.w);
    const int i = min(int(s), QUENCH_WATER_FETCH_STEPS - 2);
    return lerp(wd.fetchShares[i], wd.fetchShares[i + 1], s - float(i));
}

WaterBasinAt waterBasinAt(float2 xz) {
    WaterBasinAt b;
    b.shares = float4(1.0, 1.0, 1.0, 1.0);
    [unroll] for (int k = 0; k < 3; ++k) {
        b.weight[k] = float4(0.0, 0.0, 0.0, 0.0);
        b.at[k] = xz;
        b.flip[k] = float2(1.0, 1.0);
    }
#if !defined(QUENCH_WATER_OPEN)
    [branch] if (wd.basin.x >= 0.0) {
        const float2 wind = wd.basin.yz;
        const float lee = wd.basin.x;
        b.shares = waterFetchShares(quenchWaterFetch(xz, wd.bounds, wind, lee));
        const QuenchWaterWalls w = quenchWaterWalls(xz, wd.bounds);
        const float4 sendX = w.sides.x > 0.0 ? wd.walls[0] : wd.walls[1];
        const float4 sendZ = w.sides.y > 0.0 ? wd.walls[2] : wd.walls[3];
        [branch] if (any(sendX + sendZ > 0.0)) {
            const float2 corner = w.lines.xy;
            b.at[0] = float2(2.0 * corner.x - xz.x, xz.y);
            b.at[1] = float2(xz.x, 2.0 * corner.y - xz.y);
            b.at[2] = 2.0 * corner - xz;
            b.flip[0] = float2(-1.0, 1.0);
            b.flip[1] = float2(1.0, -1.0);
            b.flip[2] = float2(-1.0, -1.0);
            // What reached each wall where it sent the waves back: the shares of the fetch at the wall's foot.
            // Toward the basin's middle lines the other wall takes over (w.sides.zw).
            b.weight[0] = sendX * exp(-w.lines.z * wd.echo) * w.sides.z *
                          waterFetchShares(quenchWaterFetch(float2(corner.x, xz.y), wd.bounds, wind, lee));
            b.weight[1] = sendZ * exp(-w.lines.w * wd.echo) * w.sides.w *
                          waterFetchShares(quenchWaterFetch(float2(xz.x, corner.y), wd.bounds, wind, lee));
            b.weight[2] = sendX * sendZ * exp(-(w.lines.z + w.lines.w) * wd.echo) * (w.sides.z * w.sides.w) *
                          waterFetchShares(quenchWaterFetch(corner, wd.bounds, wind, lee));
        }
    }
#endif
    return b;
}

// Where a cascade's textures are read for a rest place: once, or in a basin three times (quenchWaterTaps), shifted
// by random parts of the patch and blended, so the patch's repeats do not show in a basin's short chop.
struct WaterTaps {
    float3 uv[3];     // texture coordinates, the cascade as the layer
    float weight[3];  // 0: that read is skipped
};

WaterTaps waterTaps(float2 xz, int c) {
    WaterTaps t;
    t.uv[0] = float3(xz * wd.patches[c] + 0.5 / wd.place.z, float(c));
    t.uv[1] = t.uv[0];
    t.uv[2] = t.uv[0];
    t.weight[0] = 1.0;
    t.weight[1] = 0.0;
    t.weight[2] = 0.0;
#if !defined(QUENCH_WATER_OPEN)
    [branch] if (wd.basin.x >= 0.0) {
        const QuenchWaterTaps q = quenchWaterTaps(xz, 1.0 / wd.patches[c], c);
        t.uv[0].xy += q.shifts.xy;
        t.uv[1].xy += q.shifts.zw;
        t.uv[2].xy += q.shift.xy;
        t.weight[0] = q.weights.x;
        t.weight[1] = q.weights.y;
        t.weight[2] = q.weights.z;
    }
#endif
    return t;
}

float4 waterSampleLevel(Texture2DArray<float4> tex, SamplerState texSampler, float2 xz, int c, float lod) {
    const WaterTaps t = waterTaps(xz, c);
    float4 v = float4(0.0, 0.0, 0.0, 0.0);
    [unroll] for (int j = 0; j < 3; ++j) {
        [branch] if (t.weight[j] > 0.0) v += tex.SampleLevel(texSampler, t.uv[j], lod) * t.weight[j];
    }
    return v;
}

// A cascade's displacement (displacement texture: world x, y, z) at a rest place with what the basin makes of it.
float3 waterBasinDisplacement(Texture2DArray<float4> tex, SamplerState texSampler, WaterBasinAt basin, float2 xz,
                              int c, float lod) {
    float3 wave = waterSampleLevel(tex, texSampler, xz, c, lod).xyz * basin.shares[c];
    [unroll] for (int k = 0; k < 3; ++k) {
        [branch] if (basin.weight[k][c] > 1e-3) {
            const float3 e = waterSampleLevel(tex, texSampler, basin.at[k], c, lod).xyz;
            wave += float3(e.x * basin.flip[k].x, e.y, e.z * basin.flip[k].y) * basin.weight[k][c];
        }
    }
    return wave;
}

// How high the surface stands over the level at a world xz (m), as the vertices have it near the camera: the cascades'
// displacement at the rest place whose water stands there now (found in three steps), less the shore's share.
// WaterDrawUniforms::ring.z: the width it is asked for (m); shorter waves are left out.
float waterHeightOver(Texture2DArray<float4> waves, SamplerState wavesSampler, Texture2DArray<float4> bed,
                      SamplerState bedSampler, Texture2DArray<float4> shelter, SamplerState shelterSampler, float2 xz) {
    const int count = int(wd.place.y);
    const float n = wd.place.z;
    float4 shares = float4(1.0, 1.0, 1.0, 1.0);
    float3 face = float3(1.0, 1.0, 1.0);
    waterShoreOpen();
    [branch] if (wd.shelter.state.x > 0.0) {
        shares = waterShelterAt(shelter, shelterSampler, xz);
        waterShoreIn(waterShelterHeight(shares));
    }
    [branch] if (wd.surf.x > 0.5) {
        const float4 shore = waterShoreAt(bed, bedSampler, xz);
        shares *= waterShoals(waterFeels(shore));
        face = waterFaceAt(shore);
    } else if (wd.shore.w > 0.5) {
        shares *= waterShoals(waterBedDepth(bed, bedSampler, xz));
    }
    float2 rest = xz;
    float height = 0.0;
    for (int step = 0; step < 3; ++step) {
        float3 moved = float3(0.0, 0.0, 0.0);
        const WaterBasinAt basin = waterBasinAt(rest);
        for (int c = 0; c < count; ++c) {
            const float lod = log2(max(wd.ring.z * wd.patches[c] * n, 1.0));
            if (lod < wd.place.w)
                moved += waterBasinDisplacement(waves, wavesSampler, basin, rest, c, lod) * shares[c];
        }
        rest = xz - moved.xz * face.y;
        height = moved.y * waterFaceGain(face, moved.y);
    }
    return height;
}

// The wash up a shore (docs/water.md, "Shores"): the sea's waves end at the waterline, where one after the other
// runs up the shore as a thin sheet of water and drains back. The mesh stands at the height the washes can reach
// (waterReach over the level) wherever the bed is shallower than they are high, and the fragment
// shader takes from it the water that is there at the moment. How far the mesh is lifted over a bed `depth` m
// under the level (negative: land):
float waterWashLift(float depth) {
    const float reach = waterReach;
    return reach * (1.0 - smoothstep(0.5 * reach, 2.5 * reach + 0.05, depth));
}

// A wash, by the share of its turn (WaterDrawUniforms::shore.z seconds, one wash a turn): it reaches the waterline at
// 0, runs up the shore until kWaterWashUp, fast at first and ever slower (the water was thrown up the slope and
// gravity takes its speed), stands for an instant and drains back until kWaterWashDown, slowly at first: a little
// into the next turn, so the next wash meets the last of it low on the shore.
static const float kWaterWashUp = 0.38;
static const float kWaterWashDown = 1.12;
// How far the foam travels with a wash's water, as a share of the way its edge goes (the water behind the edge is
// slower than the edge: the foam falls behind it on the way up and stays behind it on the way back).
static const float kWaterWashCarried = 0.7;

// Where a wash's edge stands at the phase `p` of its turn, as a share of the height it reaches (negative once it
// has drained: under the water's own surface).
float waterWashEdge(float p) {
    const float up = 1.0 - p / kWaterWashUp;
    const float down = (p - kWaterWashUp) / (kWaterWashDown - kWaterWashUp);
    return p < kWaterWashUp ? 1.0 - up * up : 1.0 - down * down;
}

// The washes at a place: the one of this turn and the one before it, which still drains while this one runs up.
struct WaterWash {
    float level;   // the water's edge now over the water's own surface, as a share of the mesh's lift (0..1)
    float top;     // the highest the washes come here, as a share of the reach (the shore is wet up to it)
    float2 edge;   // where each wash's own edge stands over the water's own surface (m)
    float2 height; // how high over it each of them comes (m)
    float2 phase;  // where each is in its turn: 0..1 this turn's, 1..2 the last one's
    float2 turn;   // the count of each one's turn
};

float waterWashOwn(float turn) { return 0.66 + 0.34 * frac(sin(turn * 12.9898 + 4.1) * 43758.5453); }

// The count of the washes' turns at a world xz and a time: its whole part is the wash under way, its fraction that
// wash's phase. Along a shore the washes arrive out of step, over tens of metres only: the water's level then
// slopes far less than a beach does, so its edge stays one line (a level that changed within metres would leave
// pools and islands on a flat shore).
float waterWashTurns(float2 xz, float t) {
    return t / wd.shore.z + valueNoise(xz * 0.031 + 3.7) * 1.5 + valueNoise(xz * 0.085 + 11.3) * 0.2;
}

// The washes at a world xz and a time. Each wash comes its own height up the shore and has its own lobes along it,
// and it runs up while the one before it still drains: the water's edge is never the bed's contour and seldom
// stands at the level.
WaterWash waterWash(float2 xz, float t) {
    const float u = waterWashTurns(xz, t);
    WaterWash w;
    w.turn = float2(floor(u), floor(u) - 1.0);
    w.phase = float2(u - w.turn.x, u - w.turn.y);
    w.top = 0.45 + 0.3 * valueNoise(xz * 0.083 + 23.0);
    // Lobes of a metre or two along the front, other ones for every wash.
    const float2 seeds = frac(w.turn * 0.618) * 97.0;
    const float2 lobes = 0.74 +
                         0.18 * float2(valueNoise(xz * 0.45 + seeds.x), valueNoise(xz * 0.45 + seeds.y)) +
                         0.08 * float2(valueNoise(xz * 1.3 + seeds.x + 31.0), valueNoise(xz * 1.3 + seeds.y + 31.0));
    w.height = waterReach * w.top * lobes * float2(waterWashOwn(w.turn.x), waterWashOwn(w.turn.y));
    w.edge = w.height * float2(waterWashEdge(w.phase.x), waterWashEdge(w.phase.y));
    w.level = saturate(max(w.edge.x, w.edge.y) / max(waterReach, 1e-4));
    return w;
}

// The foam one wash carries where the ground stands `over` m over the water's own surface (negative: under it), by
// the wash's edge (m over that surface), its phase, how high it comes (m) and the count of its turn. x: the foam's
// cover; y: where the wash's edge stood when the foam here last travelled with its water (m over the water's own
// surface: what its bubbles are placed by). The front that runs up the shore is a dense line of foam with a ragged
// band behind it, and the sheet of water behind that is covered with what the front leaves, thinner the farther
// behind. At the top the front's foam is left on the ground where it stood and is gone within a second; the sheet's
// foam slides back with the water and thins out, and what the edge leaves behind on its way down dries at once.
// Nothing comes at once: a wash's foam starts at the waterline with its front.
float2 waterWashFoam(float over, float edge, float phase, float height, float2 xz, float turn) {
    const float reach = waterReach;
    const float ragged = valueNoise(xz * 1.3 + frac(turn * 0.618) * 71.0);
    float behind = edge - over; // under this wash's water, by the height of the ground (m)
    float when = phase;         // the phase at which the foam here was last on the wash's water
    float kept = 1.0;
    float carried = edge;
    [branch] if (behind < 0.0) {
        [branch] if (phase > kWaterWashUp && over > 0.0 && over < height) {
            // Ground the wash has left: the foam that lay on its edge then, drying.
            when = kWaterWashUp + (kWaterWashDown - kWaterWashUp) * sqrt(1.0 - over / height);
            kept = exp(-(phase - when) / 0.1);
            carried = over;
        } else {
            // Just over a front that runs up: a little of its foam ahead of it.
            kept = exp(behind / (0.03 * reach + 0.001));
        }
        behind = 0.0;
    }
    const float front = smoothstep(0.0, 0.04, when) * (1.0 - smoothstep(kWaterWashUp, kWaterWashUp + 0.2, when));
    const float sheet = smoothstep(0.0, 0.1, when) * exp(-max(when - kWaterWashUp, 0.0) / 0.5) *
                        (1.0 - smoothstep(kWaterWashDown, kWaterWashDown + 0.2, when));
    const float cover = front * (0.9 * exp(-behind / (0.03 * reach + 0.002)) +
                                 (0.35 + 0.35 * ragged) * exp(-behind / ((0.08 + 0.16 * ragged) * reach + 0.004))) +
                        sheet * 0.45 * exp(-behind / (0.6 * reach + 0.01));
    const float strength = 0.55 + 0.45 * saturate(height / (0.6 * reach));
    // Islands of bubbles survive between the draining rivulets. Break up
    // the saturated lip before the subpixel lace is filtered to its mean.
    const float gaps = smoothstep(0.28, 0.72, ragged * 0.58 + 0.42 * valueNoise(xz * 4.7 + turn));
    return float2(kept * strength * min(cover, 0.86) * (0.50 + 0.50 * gaps), carried);
}

// How wet a wash has left ground that stands `over` m over the water's own surface: 1 the moment its edge has gone
// back past it, less as the film of water soaks into the ground.
float waterWashLeft(float over, float phase, float height) {
    [branch] if (over <= 0.0 || over >= height) return 0.0;
    const float bared = kWaterWashUp + (kWaterWashDown - kWaterWashUp) * sqrt(1.0 - over / height);
    return phase < bared ? 0.0 : exp(-(phase - bared) / 0.3) * (1.0 - smoothstep(1.2, 1.5, phase));
}

// What the ground of a shore is higher or lower than it was drawn, to the water that runs up it (m): the sand's own
// small relief, which the water's edge follows in bends of a hand to an arm's length.
float waterShoreRelief(float2 xz) {
    return (0.014 * (valueNoise(xz * 1.6 + 8.0) - 0.5) + 0.007 * (valueNoise(xz * 5.1 + 3.0) - 0.5)) *
           min(waterReach / 0.2, 1.0);
}

// How much longer the sun's light travels in the water than straight down (it enters bent toward the normal).
float waterSunSlant() {
    const float y = quenchFrame.sunDir.y;
    return 1.0 / sqrt(1.0 - (1.0 - y * y) / 1.777);
}

// The water between an eye under the surface and what it looks at `distance` m away along `ray` (unit): `kept`, what
// the water leaves of that light, and `added`, the light the water itself scatters toward the eye on the way. The
// sun's light (`sun`: on a face that faces it, above the water) and the sky's (`ambient`) fall off with the depth
// under the level, so the water is bright toward the surface and dark toward the deep; the sum along the line is
// exact for a flat sea. It is brighter toward where the sun stands (the water scatters most light forward).
struct WaterVeil {
    float3 kept;
    float3 added;
};
// The analytic veil assumes a uniform column. Sample the middle of the visible part for submerged rays.
// Very long rays see mostly the water nearest the lens, even with no geometry in front of them.
QuenchWaterOptics waterAlong(Texture2DArray<float4> map, SamplerState mapSampler, float3 origin, float3 ray,
                             float distance) {
    const float2 mid = origin.xz + ray.xz * min(0.5 * distance, 10.0);
    return waterMedium(map, mapSampler, mid);
}

WaterVeil waterVeil(float3 eye, float3 ray, float distance, float3 sun, float3 ambient, QuenchWaterOptics medium) {
    const float3 extinction = medium.absorption.rgb + medium.scattering.rgb;
    const float3 deep = 0.33 * medium.scattering.rgb / max(extinction, 1e-6);
    const float3 L = quenchFrame.sunDir.xyz;
    const float slant = waterSunSlant();
    const float depth = max(wd.place.x - eye.y, 0.0);
    // The depth along the line is depth - ray.y s: each light's share of the sum is an exponential in s.
    const float sunRate = max(1.0 - slant * ray.y, 0.08), skyRate = max(1.0 - ray.y, 0.08);
    const float3 sunBent = normalize(float3(L.x / 1.333, sqrt(1.0 - (1.0 - L.y * L.y) / 1.777), L.z / 1.333));
    const float forward = 1.0 + 2.5 * pow(saturate(dot(ray, sunBent)), 6.0);
    const float3 sunIn = sun * (saturate(L.y) / QUENCH_PI) * forward;
    WaterVeil o;
    o.kept = exp(-extinction * distance);
    o.added = deep * (sunIn * exp(-extinction * (slant * depth)) * (1.0 - exp(-extinction * (sunRate * distance))) /
                          sunRate +
                      ambient * exp(-extinction * depth) * (1.0 - exp(-extinction * (skyRate * distance))) / skyRate);
    // Seen from within, the water also shows the light it scattered more than once, which `deep` (what leaves a
    // deep sea upward) holds only in part.
    o.added *= 1.8;
    return o;
}

// Caustics: the waves over a bed bend the sun's light, gathering it into bright lines and spreading it between
// them. A ray that enters the water at q where the surface's slope is s lands on the bed g s to the side of
// where it would under flat water (g: its way down times 1 - 1 / 1.333), so the light of a patch of the surface
// falls on a patch of the bed det(1 + g H) as large (H: how the slope changes from place to place, from the
// cascades' slopes around q): its brightness is one over that. Taken at the q straight up the sun's ray from the
// bed (not at the q whose bent ray lands there), with the waves about a twentieth of the depth long and longer:
// the light of shorter ones has crossed and run together above the bed. `bed`: the lit point, `below` m under the
// surface; `footprint`: the pixel's size there (m); `left`: what is left of each cascade's waves there; `strength`:
// the caustics' strength. Returns the sun's light there over what flat water would give it.
float waterCaustics(Texture2DArray<float4> slopes, SamplerState slopesSampler, float3 bed, float below,
                    float footprint, float4 left, float strength) {
    const float3 L = quenchFrame.sunDir.xyz;
    const float slant = waterSunSlant();
    const int count = int(wd.place.y);
    const float n = wd.place.z;
    const float2 at = bed.xz + L.xz * (below * slant / 1.333);
    const float across = max(0.05 * below, footprint);
    float hxx = 0.0, hzz = 0.0, hxz = 0.0;
    // A sea's first cascade holds waves of tens of metres and more, too gently curved to matter; a basin's holds its
    // own short waves (a pool's stir among them).
    for (int c = wd.basin.x >= 0.0 ? 0 : 1; c < count; ++c) {
        const float texels = wd.patches[c] * n;
        const float lod = log2(max(across * texels, 1.0));
        [branch] if (lod < wd.place.w) {
            const float step = exp2(lod) / texels; // m
            const float2 o = float2(step * wd.patches[c], 0.0);
            const WaterTaps t = waterTaps(at, c);
            float2 x1 = float2(0.0, 0.0), x0 = x1, z1 = x1, z0 = x1;
            [unroll] for (int j = 0; j < 3; ++j) {
                [branch] if (t.weight[j] > 0.0) {
                    const float3 q = t.uv[j];
                    const float w = t.weight[j];
                    x1 += slopes.SampleLevel(slopesSampler, float3(q.xy + o.xy, q.z), lod).xy * w;
                    x0 += slopes.SampleLevel(slopesSampler, float3(q.xy - o.xy, q.z), lod).xy * w;
                    z1 += slopes.SampleLevel(slopesSampler, float3(q.xy + o.yx, q.z), lod).xy * w;
                    z0 += slopes.SampleLevel(slopesSampler, float3(q.xy - o.yx, q.z), lod).xy * w;
                }
            }
            const float scale = 0.5 / step * left[c];
            hxx += (x1.x - x0.x) * scale;
            hzz += (z1.y - z0.y) * scale;
            hxz += 0.5 * ((x1.y - x0.y) + (z1.x - z0.x)) * scale;
        }
    }
    const float g = 0.25 * below * slant * strength;
    const float spread = (1.0 + g * hxx) * (1.0 + g * hzz) - g * g * hxz * hxz;
    return min(1.0 / max(abs(spread), 0.15), 5.0);
}
#endif

#if defined(QUENCH_ENTRY_water_vs)
#include "quench/Wind.hlsli"

// The gust of the weather's wind a couple of metres over the water along its mean wind, as a share of the mean
// speed (gusts are tens of metres wide: per vertex).
float waterGustAt(float2 xz) {
    float gust = 0.0;
    [branch] if (wd.effects.w > 0.5) {
        const QuenchWind wind = quenchWindAt(float3(xz.x, wd.place.x + 2.0, xz.y));
        gust = dot(wind.gust.xz, wind.mean.xz) / max(dot(wind.mean.xz, wind.mean.xz), 1.0);
    }
    return gust;
}

// The cat's paw of a basin at a place (WaterDrawUniforms::paws): the eddies of the air in a court come down on the
// water as patches of ripples drawn out along the wind, which travel with the air over the water (paws.w of the
// wind's speed) and change within a second or two, with smooth lanes between them. Two noises, the finer one fraying
// the patches' edges; the middle of the range is stretched so that most of the water lies in a paw or in a lane.
float waterPawAt(float2 xz) {
    float paw = 0.0;
    [branch] if (wd.effects.w > 0.5 && wd.paws.x > 0.0) {
        const WindUniforms w = quenchFrameWind();
        const float2 dir = w.air.zw;
        const float2 a = (xz - w.air.xy * wd.paws.w) * wd.paws.x;
        const float along = dot(a, dir) * wd.paws.z;
        const float across = a.y * dir.x - a.x * dir.y;
        const uint seed = uint(w.time.y);
        // The time wraps at 4096 s: each noise's period in its own steps is that many of them.
        const float wide = quenchWindNoise2(along, across, w.time.x * 0.5, seed + 31u, 2048).x - 1.0;
        const float fine = quenchWindNoise2(along * 2.7, across * 2.3, w.time.x, seed + 33u, 4096).x - 1.0;
        paw = clamp((wide + 0.35 * fine) * 3.2, -1.0, 1.0) * wd.paws.y;
    }
    return paw;
}

Texture2DArray<float4> displacementTex : QUENCH_TEXTURE(0);
SamplerState displacementSampler : QUENCH_SAMPLER(0);
Texture2DArray<float4> vertexBedTex : QUENCH_TEXTURE(1);
SamplerState vertexBedSampler : QUENCH_SAMPLER(1);
Texture2D<float4> vertexWakeTex : QUENCH_TEXTURE(2);
SamplerState vertexWakeSampler : QUENCH_SAMPLER(2);
Texture2DArray<float4> vertexShelterTex : QUENCH_TEXTURE(3);
SamplerState vertexShelterSampler : QUENCH_SAMPLER(3);

WaterVaryings water_vs(uint vid : SV_VertexID) {
    const float cells = wd.ring.w;
    const uint side = uint(cells) + 1u;
    const float2 index = float2(float(vid % side), float(vid / side));
    float2 xz;
    float3 moved = float3(0.0, 0.0, 0.0);
    float left = 0.0;
    float open = 0.0;
    float lift = 0.0;
    float gust = 0.0;
    float paw = 0.0;
    if (wd.morph.w > 1.5) {
        // The skirt: 3 x 3 cells whose middle one (not drawn) is the last ring; the outer vertices are far away.
        const float2 d = index - 1.5;
        xz = wd.ring.xy + sign(d) * float2(abs(d.x) > 1.0 ? wd.morph.x : wd.ring.z,
                                           abs(d.y) > 1.0 ? wd.morph.x : wd.ring.z);
        gust = waterGustAt(xz);
    } else {
        const float2 cell = index - 0.5 * cells;
        xz = wd.ring.xy + cell * wd.ring.z;
        const float2 off = abs(xz - quenchFrame.cameraPos.xz);
        const float morph = saturate((max(max(off.x, off.y), wd.morph.z) - wd.morph.x) * wd.morph.y);
        // The vertices at odd places move onto the even ones below them: the next ring's grid.
        xz -= frac(cell * 0.5) * (2.0 * wd.ring.z * morph);
        const float spacing = wd.ring.z * (1.0 + morph);
        left = 1.0;
        if (wd.morph.w > 0.5) {
            const float2 fromCentre = abs(xz - wd.ring.xy) / (0.5 * cells * wd.ring.z);
            left = 1.0 - smoothstep(0.7, 0.95, max(fromCentre.x, fromCentre.y));
        }
        // What a shore's bed leaves of each cascade's waves here.
        float4 shares = float4(1.0, 1.0, 1.0, 1.0);
        // And what a headland or a breakwater lets through to here (`open` without the bed's share).
        float4 lee = float4(1.0, 1.0, 1.0, 1.0);
        waterShoreOpen();
        [branch] if (wd.shelter.state.x > 0.0) {
            lee = waterShelterAt(vertexShelterTex, vertexShelterSampler, xz);
            waterShoreIn(waterShelterHeight(lee));
        }
        float3 face = float3(1.0, 1.0, 1.0);
        float beaten = 0.0; // the white water before stone: it stands in heaps
        [branch] if (wd.surf.x > 0.5) {
            const float4 shore = waterShoreAt(vertexBedTex, vertexBedSampler, xz);
            shares = waterShoals(waterFeels(shore));
            lift = waterWashLift(shore.x) * (1.0 - shore.w);
            face = waterFaceAt(shore);
            [branch] if (shore.w > 0.002 && shore.z < 30.0) beaten = waterCollar(shore, waterTall, xz, quenchFrame.cameraPos.w);
        } else if (wd.shore.w > 0.5) {
            const float depth = waterBedDepth(vertexBedTex, vertexBedSampler, xz);
            shares = waterShoals(depth);
            lift = waterWashLift(depth);
        }
        const WaterBasinAt basin = waterBasinAt(xz);
        const int count = int(wd.place.y);
        const float n = wd.place.z;
        gust = waterGustAt(xz);
        paw = waterPawAt(xz);
        const float4 follow = waterBasinFollow(gust, paw);
        for (int c = 0; c < count; ++c) {
            // The level whose texels are as large as the cells: waves the grid cannot show are not in it.
            const float lod = log2(max(spacing * wd.patches[c] * n, 1.0));
            if (lod < wd.place.w) {
                const float3 wave =
                    waterBasinDisplacement(displacementTex, displacementSampler, basin, xz, c, lod) * follow[c] * lee[c];
                open += wave.y;
                moved += wave * shares[c];
            }
        }
        open *= left;
        moved *= left;
        [branch] if (wd.surf.x > 0.5) {
            moved *= float3(face.y, waterFaceGain(face, moved.y), face.y);
            const float finer = saturate(2.0 - spacing);
            [branch] if (beaten * finer > 0.01) moved.y += beaten * finer * waterBoils(xz, waterTall, quenchFrame.cameraPos.w);
        }
        moved.y += lift;
        // The wakes' waves, where the grid is fine enough to show them.
        [branch] if (wd.wake.z > 0.0 && spacing < 4.0 * wd.wake.w) {
            // Match the world-space sample used by the normal and foam after horizontal swell.
            const float2 uv = (xz + moved.xz - wd.wake.xy) * wd.wake.z + 0.5;
            const float envelope = wakeEnvelope(uv);
            [branch] if (envelope > 0.0) {
                // Integrate over the surface cell as it grows across a ring.
                // Four bilinear taps on a rotated square keep a narrow crest
                // from alternating between one high vertex and a flat face.
                const float2 axis = float2(0.52, 0.21);
                const float2 a = axis * (spacing * wd.wake.z);
                const float2 b = float2(-a.y, a.x);
                const float3 posA = vertexWakeTex.SampleLevel(vertexWakeSampler, uv + a, 0.0).rgb;
                const float3 negA = vertexWakeTex.SampleLevel(vertexWakeSampler, uv - a, 0.0).rgb;
                const float3 posB = vertexWakeTex.SampleLevel(vertexWakeSampler, uv + b, 0.0).rgb;
                const float3 negB = vertexWakeTex.SampleLevel(vertexWakeSampler, uv - b, 0.0).rgb;
                const float3 mean = 0.25 * (posA + negA + posB + negB);
                // Air lifts the foam. Short splashes along a breaking crest give its
                // lip a ragged silhouette. Fade them before the grid undersamples them.
                const float shown = envelope * saturate(2.0 - spacing / (2.0 * wd.wake.w));
                const float foam = saturate(wd.foam.w) * mean.b * mean.b;
                const float rough = shown * smoothstep(0.04, 0.20, mean.r) * saturate(1.5 - 4.0 * spacing);
                moved.y += shown * (mean.r + 0.14 * foam);
                [branch] if (rough * foam > 0.001) {
                    const float2 place = xz - wd.wakeTravel.xy;
                    const float noise = valueNoise(place * 2.65 + quenchFrame.cameraPos.w * float2(1.17, -0.81));
                    const float torn = smoothstep(0.30, 0.81, noise);
                    moved.y += rough * foam * (0.23 * torn - 0.09);
                    // The sign of dh/dt tells which way the slope is running. Tip
                    // the breaking lip a few centimetres forward over that face.
                    const float2 slope = ((posA.r - negA.r) * axis + (posB.r - negB.r) * float2(-axis.y, axis.x)) /
                                         (2.0 * dot(axis, axis) * spacing);
                    const float travel = -mean.g / (0.8 + abs(mean.g));
                    moved.xz += slope * rsqrt(1.0 + dot(slope, slope)) *
                                (travel * rough * foam * (0.08 + 0.09 * torn));
                }
            }
        }
    }
    WaterVaryings o;
    o.world = float3(xz.x + moved.x, wd.place.x + moved.y, xz.y + moved.z);
    o.rest = float4(xz, left, gust);
    o.open = float3(open, lift, paw);
    o.position = mul(quenchFrame.viewProj, float4(o.world, 1.0));
    return o;
}
#endif

#if defined(QUENCH_ENTRY_water_fs)
#include "quench/Brdf.hlsli"
#include "quench/Clouds.hlsli"
#include "quench/Fog.hlsli"
#include "quench/Rain.hlsli"
#include "quench/WeatherField.h"
#include "quench/Shadows.hlsli"

#include "FoamField.hlsli"
#include "WaterWind.hlsli"

Texture2DArray<float4> derivativesTex : QUENCH_TEXTURE(0);
SamplerState derivativesSampler : QUENCH_SAMPLER(0);
Texture2DArray<float4> extraTex : QUENCH_TEXTURE(1);
SamplerState extraSampler : QUENCH_SAMPLER(1);
Texture2D<float4> behindTex : QUENCH_TEXTURE(2);
SamplerState behindSampler : QUENCH_SAMPLER(2);
Texture2D<float> behindDepthTex : QUENCH_TEXTURE(3);
SamplerState behindDepthSampler : QUENCH_SAMPLER(3);
Texture2DArray<float> waterShadowMap : QUENCH_TEXTURE(4);
SamplerState waterShadowSampler : QUENCH_SAMPLER(4);
Texture2D<float4> waterWeatherMaps : QUENCH_TEXTURE(5);
SamplerState waterWeatherSampler : QUENCH_SAMPLER(5);
TextureCube<float4> waterSkyCube : QUENCH_TEXTURE(6);
SamplerState waterSkyCubeSampler : QUENCH_SAMPLER(6);
Texture2DArray<float4> bedTex : QUENCH_TEXTURE(7);
SamplerState bedSampler : QUENCH_SAMPLER(7);
Texture2D<float4> wakeTex : QUENCH_TEXTURE(8);
SamplerState wakeSampler : QUENCH_SAMPLER(8);
Texture2D<float4> waterSunMask : QUENCH_TEXTURE(9);
SamplerState waterSunSampler : QUENCH_SAMPLER(9);
Texture2D<float4> waterMirror : QUENCH_TEXTURE(10);
SamplerState waterMirrorSampler : QUENCH_SAMPLER(10);

// Decode the point-sampled mask of rt_water_shadow_fs. Average one full set of sky directions
// on the same wave. The finite sun uses a tent, a hard sun only the centre sample.
float4 waterUnpackLight(float3 packed) {
    const uint3 rgb = uint3(round(packed * 255.0));
    const uint3 bits = rgb & 1u;
    return float4(float3(rgb >> 1u) / 127.0, float(bits.x + 2u * bits.y + 4u * bits.z) / 7.0);
}
float4 waterVisibility(float2 uv) {
    const float4 centre = waterSunMask.SampleLevel(waterSunSampler, uv, 0.0);
    if (centre.a == 0.0) return 1.0;
    const float4 here = waterUnpackLight(centre.rgb);
    if (wd.lens.w < 1.5 && centre.a > (log2(80.0) + 7.0) / 24.0) return here;
    float3 sum = here.rgb * 4.0;
    float weight = 4.0;
    float sky = here.a, count = 1.0;
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int k = -1; k <= 1; ++k) {
            if (j == 0 && k == 0) continue;
            const float4 tap = waterSunMask.SampleLevel(waterSunSampler, uv + float2(k, j) * quenchFrame.screen.zw, 0.0);
            const float same = abs(tap.a - centre.a) < 1.5 / 255.0 && tap.a > 0.0 ? 1.0 : 0.0;
            const float4 light = waterUnpackLight(tap.rgb);
            const float w = same * (j * k == 0 ? 2.0 : 1.0);
            sky += light.a * same;
            count += same;
            sum += light.rgb * w;
            weight += w;
        }
    }
    return float4(wd.lens.w < 1.5 ? here.rgb : sum / weight, sky / count);
}

#if defined(QUENCH_WATER_BOUNDED)
// The floor seen along rays bent at the water's level (rt_water_fs of raylight.hlsl; read with wd.shore.x == 2): rgb:
// the light from where each pixel's ray landed, a: its way through the water (m; 0: none).
Texture2D<float4> floorTex : QUENCH_TEXTURE(11);
SamplerState floorSampler : QUENCH_SAMPLER(11);
#else
// The image and its depth before what is near the camera was drawn (wd.mirror.x).
Texture2D<float4> farTex : QUENCH_TEXTURE(11);
SamplerState farSampler : QUENCH_SAMPLER(11);
Texture2D<float> farDepthTex : QUENCH_TEXTURE(12);
SamplerState farDepthSampler : QUENCH_SAMPLER(12);
Texture2D<float4> trailTex : QUENCH_TEXTURE(13);
SamplerState trailSampler : QUENCH_SAMPLER(13);
Texture2DArray<float4> shelterTex : QUENCH_TEXTURE(14);
SamplerState shelterSampler : QUENCH_SAMPLER(14);
#if !defined(QUENCH_WATER_BOUNDED)
Texture2D<float4> surfTex : QUENCH_TEXTURE(15);
SamplerState surfSampler : QUENCH_SAMPLER(15);
#endif
#endif

// The frame's local lights and the screen tiles they reach, as the surfaces have them (quench/Surface.hlsli). Of
// them the point and spot lights light the water: a glint on the surface, the foam, and the water itself, which
// scatters their light toward the viewer (a lamp under the water glows in the water's colour).
cbuffer WaterLightBlock : QUENCH_UNIFORM(2) {
    LightUniforms waterLights;
};

// Samples of a light's glow along the line through the water.
static const int kWaterGlowSteps = 5;
// The nearest the line is taken to pass a light (m): a point's glow grows without bound toward the point.
static const float kWaterGlowNear = 0.12;
// The least a place on the line counts as under the surface (m), so that the share of a lamp's way to it that is in
// the water stays defined where the line runs level or upward.
static const float kWaterGlowSunk = 0.05;
// The share of the scattered light that goes one way (1/sr). WaterLook::scattering is what a metre of water sends
// back: spread over the back hemisphere. (The sun's light from deep water, a third of scattering / extinction of
// what enters, over pi, is within a third of what this gives for it.)
static const float kWaterGlowPhase = 0.159;

uint3 waterLightTile(float2 uv) {
    const float2 at = saturate(uv);
    const int x = min(int(at.x * float(QUENCH_LIGHT_TILES_X)), QUENCH_LIGHT_TILES_X - 1);
    const int y = min(int(at.y * float(QUENCH_LIGHT_TILES_Y)), QUENCH_LIGHT_TILES_Y - 1);
    const float3 set = waterLights.tiles[y * QUENCH_LIGHT_TILES_X + x].xyz;
    return uint3(uint(set.x), uint(set.y), uint(set.z));
}
bool waterLightInTile(uint3 tile, int k) {
    const int word = k / QUENCH_LIGHT_TILE_BITS;
    const uint bits = word == 0 ? tile.x : (word == 1 ? tile.y : tile.z);
    return ((bits >> uint(k - word * QUENCH_LIGHT_TILE_BITS)) & 1u) != 0u;
}

// How much of a point or spot light's intensity arrives at a place, times the square of the distance: the window to
// zero at its range and a spot's cone, as the surfaces have them. `toLight`: from the place to the light, `d2`: its
// length squared.
float waterLightWindow(LocalLight light, float3 toLight, float d2) {
    const float r = d2 / max(light.positionRange.w * light.positionRange.w, 1e-6);
    const float window = saturate(1.0 - r * r);
    float share = window * window;
    if (int(light.color.w) == 2) {
        const float t = saturate((dot(-toLight * rsqrt(d2), light.direction.xyz) - light.direction.w) * light.cone.x);
        share *= t * t;
    }
    return share;
}

// The anisotropy of the waves' samplers (src/render/Water.cpp): a pixel's footprint is filtered along its long axis
// up to this many times its short one.
#define kWaterAnisotropy wd.surface.x
// Where the folded water's mark (the surface's Jacobian minus 1, kept low for a while) starts to show as foam and
// where the foam is closed: the water breaks where the waves have pressed it to about half its width, which is
// what leaves the share of whitecaps a wind of that speed has at sea (some thousandths in a breeze, some hundredths
// in a gale).
static const float kWaterFoamStart = -0.36;
static const float kWaterFoamFull = -0.66;

// How foam of a cover (0..1) lies on the water at a place that travels with it: closed where the cover is full; as
// it thins, round bubbles open in it, large ones with a froth of small ones in them, and what is left between them
// are soft flakes and bent strands, in patches, that fade before they go. `footprint`: the pixel's size (m).
float waterFoamLace(float2 at, float cover, float footprint) {
    const float2 warp = float2(valueNoise(at * 0.9), valueNoise(at * 0.9 + 37.0)) - 0.5;
    // Thicker and thinner patches of it, a metre and more across.
    const float clump = 0.6 * valueNoise(at * 0.37 + 5.0) + 0.4 * valueNoise(at * 1.3 + warp * 0.8 + 19.0);
    // The skin between the large bubbles (their rims bent out of round), and the froth of small ones.
    const float2 bend = float2(valueNoise(at * 3.3 + 3.0), valueNoise(at * 3.3 + 71.0)) - 0.5;
    const float wide = smoothstep(0.7, 1.25, waterBubbles(at * 1.1 + warp * 0.9 + bend * 0.4 + 11.0));
    float fine = smoothstep(0.55, 1.25, waterBubbles(at * 5.3 + warp * 1.7 + bend * 0.9)) *
                 (0.5 + 0.5 * valueNoise(at * 2.3 + 29.0));
    fine = lerp(fine, 0.22, saturate(footprint * 8.0 - 0.3));
    float lace = max(wide, 0.7 * fine);
    // From close by, the smallest bubbles as pinholes in it.
    [branch] if (footprint < 0.03) {
        const float holes = 1.0 - smoothstep(0.45, 0.95, waterBubbles(at * 12.3 + warp * 3.1 + 5.0));
        lace *= 1.0 - 0.3 * holes * saturate(2.0 - footprint / 0.015);
    }
    lace = saturate(lace * (0.55 + 0.9 * clump));
    // Bubbles smaller than the pixel are their mean.
    lace = lerp(lace, 0.4, saturate(footprint * 2.0 - 0.3));
    return saturate(cover * 2.1 - (1.0 - lace) * 1.05 * (1.0 - cover * cover));
}

// The sheet of water that runs off a planing hull's bottom. Bubbles that its strakes and drives draw in are a pale veil
// at the transom, combed by the flow; they come up as froth as fine as sand, dense beside the drives' wash and sparse
// farther out. `p`: across the hull and along the way it has made (m), `astern`: behind the transom (m), `froth`: the
// foam the wake map holds here, `footprint`: the pixel's size (m). x: the froth's cover, y: the veil, z: the sheet's
// slope across.
float3 waterSheet(float2 p, float astern, float froth, float footprint) {
    p.x += 0.12 * valueNoise(p * float2(0.9, 0.7) + 3.0) + 0.04 * valueNoise(p * float2(2.6, 1.9) + 9.0);
    const float2 q = p * float2(9.0, 1.7) + 31.0;
    const float comb = valueNoise(q), beside = valueNoise(q + float2(0.6, 0.0));
    const float veil = smoothstep(0.25, 1.1, 0.62 * valueNoise(p * float2(1.9, 0.5) + 11.0) + 0.38 * comb);
    const float patches = valueNoise(p * float2(2.7, 1.3) + 57.0);
    const float dense = saturate(1.25 * froth + 0.30 * veil * patches);
    const float sharp = 1.0 - smoothstep(0.010, 0.034, footprint);
    // Two nets of points at an angle to each other, so that neither shows.
    const float2 g = float2(p.x, 0.68 * p.y), aslant = float2(0.79 * g.x - 0.61 * g.y, 0.61 * g.x + 0.79 * g.y);
    const float small = lerp(valueNoise(aslant * 91.0), 0.5, smoothstep(0.004, 0.012, footprint));
    const float grain = lerp(small, 0.5 * valueNoise(g * 43.0 + 5.0) + 0.5 * valueNoise(aslant * 37.0 + 71.0),
                             0.45 + 0.35 * dense);
    const float rest = lerp(0.80, 0.28, dense);
    const float cover = lerp(dense * (0.35 + 0.65 * dense), smoothstep(rest, rest + 0.13, grain), sharp);
    return float3(0.52 * cover, veil * exp(-0.55 * max(astern, 0.0)), 0.12 * (comb - beside) * sharp);
}

// White water that a hull or a drive has thrown up. Fresh, it lies thick, in heaps of half a metre and less. As it
// thins, bubbles of three sizes open in it, the small ones first: a net is left, then threads and flecks, and eddies
// wind all of it. `body`: how much of it the wake left here (0..1). `at`: a place that travels with the water (m).
// `level`: the y of the surface's normal. `footprint`: the pixel's size (m). x: the cover; y: how much of the light
// around reaches it (creases are darker); zw: the slope of its relief.
float4 waterFroth(float2 at, float body, float level, float footprint, float time) {
    const float2 wide = at * 0.8, bent = at * 2.7;
    float2 q = at + 0.50 * float2(waterCurls(wide + float2(0.11 * time, 0.0)),
                                  waterCurls(wide + float2(41.0, 41.0 - 0.10 * time))) +
               0.20 * float2(waterCurls(bent + float2(7.0, 7.0 + 0.2 * time)),
                             waterCurls(bent + float2(57.0 - 0.2 * time, 57.0)));
    const float near = saturate(1.6 - footprint * 14.0);
    [branch] if (near > 0.0) q += 0.06 * near * float2(waterCurls(at * 7.1 + 3.0), waterCurls(at * 7.1 + 77.0));
    // It never lies evenly.
    const float broad = 0.6 * valueNoise(at * 0.55 + 9.0) + 0.4 * valueNoise(q * 1.7 + 3.0);
    const float left = saturate(body * (0.28 + 1.07 * broad)), hold = pow(left, 0.75);
    const float rough = near > 0.0 ? 0.22 * near * waterCurls(q * 19.0 + 5.0) : 0.0;
    // How far into the foam from the nearest bubble's rim (m). Bubbles smaller than the pixel thin all of it.
    const float3 often = float3(1.3, 3.3, 8.2);
    const float3 open = max(lerp(float3(1.28, 1.14, 0.98), float3(-0.30, -0.15, 0.0), hold),
                            float3(0.06, 0.16, 0.24));
    const float3 unseen = smoothstep(float3(0.25, 0.10, 0.035), float3(0.50, 0.20, 0.080), footprint);
    float inside = 9.0, thin = 1.0;
    [unroll] for (int k = 0; k < 3; ++k) {
        [branch] if (unseen[k] < 1.0) {
            const float torn = open[k] > 0.0 ? rough : 0.0;
            const float rim = waterBubbles(q * often[k] + float(k * k + 5) * 6.2) - open[k] + torn;
            inside = min(inside, 0.6 * rim / often[k] + 0.5 * unseen[k]);
        }
        thin *= lerp(1.0, waterBetween(open[k]), unseen[k]);
    }
    // Along the rims it is a film that the water shows through.
    const float film = lerp(lerp(0.60, 0.86, unseen.z), 1.0, saturate(inside / 0.035));
    const float cover =
        saturate(0.5 * inside / max(footprint, 0.008) + 0.5) * film * thin * smoothstep(0.015, 0.07, body);
    float light = 0.94;
    float2 slope = float2(0.0, 0.0);
    const float thick = smoothstep(0.22, 0.75, left) * saturate(1.5 - footprint * 5.0);
    [branch] if (thick > 0.0) {
        const float2 lies = 0.5 * (q + at);
        const float3 large = waterHeaps(lies * 1.45 + 3.0), middle = waterHeaps(lies * 3.9 + 17.0);
        float3 small = float3(0.0, 0.0, 0.45), clots = small;
        [branch] if (near > 0.0) small = lerp(small, waterHeaps(lerp(at, q, 0.35) * 10.5 + 29.0), near);
        // From some metres away the heaps are rough with clots a few centimetres across, no two of a size, high where
        // the water boils and flat where it has come to rest. The eddies that wind the foam into threads would draw
        // them out into a grain of wood. At arm's length the heaps are soft and grainy with the bubbles themselves.
        // The shapes lie on the map: on the steep side of a wave the finest would be drawn out into fur.
        const float flat = smoothstep(0.78, 0.94, level), close = saturate(1.7 - footprint * 110.0);
        const float grains = saturate(1.6 - footprint * 330.0);
        float boils = 0.0, grain = 0.0, holes = 0.0;
        [branch] if (close > 0.0) {
            const float2 twist = at * 6.1;
            const float2 p = lerp(at, q, 0.12) + 0.075 * float2(waterCurls(twist + 11.0), waterCurls(twist + 47.0));
            clots = lerp(clots, waterHeaps(p * 27.0 + 41.0), close);
            boils = lerp(0.45, 1.0, smoothstep(0.25, 0.70, 0.55 * valueNoise(at * 1.9 + 61.0) +
                                                               0.45 * valueNoise(at * 5.1 + 23.0)));
            [branch] if (grains > 0.0) {
                const float bubble = waterBubbles(p * 73.0 + 19.0), finer = waterBubbles(p * 171.0 + 53.0);
                grain = flat * grains * (0.55 * (min(bubble, 1.5) - 0.82) + 0.45 * (min(finer, 1.5) - 0.82));
                holes = flat * grains * (1.0 - smoothstep(0.18, 0.62, bubble)) * (1.0 - boils);
            }
            boils *= close * lerp(1.0, 0.30, grains) * lerp(0.4, 1.0, flat);
        }
        slope = thick * (0.23 * large.xy + 0.20 * middle.xy + 0.21 * near * small.xy + 0.26 * boils * clots.xy);
        light = lerp(light, saturate(0.58 + 0.21 * large.z + 0.21 * middle.z + 0.32 * (small.z - 0.45) +
                                     0.44 * boils * (clots.z - 0.45) + 0.34 * grain), thick);
        // The water shows through the pits between them.
        const float pits = 0.30 * near * (1.0 - smoothstep(0.04, 0.30, small.z)) +
                           0.60 * boils * (1.0 - smoothstep(0.02, 0.26, clots.z)) + 0.8 * holes;
        return float4(cover * (1.0 - thick * saturate(pits)), light, slope);
    }
    return float4(cover, light, slope);
}

#if !defined(QUENCH_WATER_BOUNDED)
// A gale's white water. The long waves break at their crests, in ragged fronts across the wind; what they leave is drawn
// out into thin strands along it, over water that the bubbles make paler. The short waves fold all the time and
// everywhere: foam by their marks is an even scatter of white spots. `rest`: a place that travels with the water (m),
// `heave`: how far the long waves press the water together now, `lately`: how far they did in the last seconds, `open`:
// how much a shore leaves of them (0..1). x: the cover, y: the bubbles under and around it, z: how much of the light
// around reaches it.
static const float kWaterGaleBreaks = 0.235;

float3 waterGaleFoam(float2 rest, float footprint, float heave, float lately, float open, float level, float time) {
    const float2 wind = quenchFrame.windAir.zw;
    // Drift with the accumulated wind displacement, including when time is paused.
    const float2 p = rest - quenchFrame.windAir.xy * (0.035 * quenchWindProfile(10.0, quenchFrame.windSpeed.y));
    float2 q = float2(dot(p, wind), dot(p, float2(-wind.y, wind.x)));
    q.y += 2.6 * (valueNoise(q * float2(0.031, 0.060)) - 0.5) + 0.7 * (valueNoise(q * float2(0.13, 0.27) + 11.0) - 0.5);
    // The front of a breaker, torn along the wind.
    const float small = lerp(valueNoise(q * float2(2.4, 4.6) + 83.0), 0.5, smoothstep(0.06, 0.25, footprint));
    const float middle = lerp(valueNoise(q * float2(0.7, 1.7) + 47.0), 0.5, smoothstep(0.25, 0.9, footprint));
    const float broad = lerp(valueNoise(q * float2(0.22, 0.50) + 3.0), 0.5, smoothstep(0.8, 2.6, footprint));
    const float tear = 0.50 * broad + 0.32 * middle + 0.18 * small;
    // Not every crest breaks: they do in groups, some of them hard, and between the groups the sea stays dark.
    const float group = valueNoise(p * 0.0125 + 17.0) + 0.6 * valueNoise(p * 0.034 + 51.0) - 0.8;
    const float front = heave - kWaterGaleBreaks + (0.34 * (tear - 0.5) + 0.20 * group) * open;
    const float soft = 0.05 + 0.10 * saturate(footprint);
    const float breaker = smoothstep(-soft, 0.08 + soft, front) * (0.62 + 0.38 * smoothstep(0.3, 0.7, tear));
    // The strands: lines where a noise that the wind has drawn out crosses its mean, broken here and there.
    const float left = smoothstep(0.05, 0.28, lately + 0.16 * group);
    // None is a ruled line: they wind, swell and tear, stand close here and far apart there, and few of them are white.
    const float2 bent = float2(valueNoise(q * float2(0.045, 0.085) + 29.0), valueNoise(q * float2(0.30, 0.55) + 43.0));
    const float apart = smoothstep(0.15, 0.6, footprint);
    q.y += 5.0 * (bent.x - 0.5) + lerp(0.9, 0.0, apart) * (bent.y - 0.5);
    const float swell = lerp(valueNoise(q * float2(0.075, 0.21) + 13.0), 0.5, smoothstep(0.8, 2.4, footprint));
    const float wide = 1.0 - abs(2.0 * valueNoise(q * float2(0.034, 0.30) + 5.0) - 1.0);
    const float a = lerp(smoothstep(0.72, 0.96, wide), 0.22, smoothstep(0.35, 1.3, footprint)) * (0.25 + 1.5 * swell);
    // Old foam gathers in long rows downwind, over crest and trough alike: from the air they show where the wind blows.
    const float2 along = float2(q.x * 0.0065, (q.y + 9.0 * (valueNoise(p * 0.011 + 7.0) - 0.5)) * 0.075);
    const float row = 1.0 - abs(2.0 * valueNoise(along + 61.0) - 1.0);
    const float rows = lerp(smoothstep(0.62, 0.97, row), 0.25, smoothstep(1.2, 4.0, footprint)) *
                       smoothstep(-0.25, 0.25, group + 0.6 * (middle - 0.5)) * (0.25 + 0.75 * tear);
    float strands = 0.42 * rows * (0.4 + 0.9 * a) * open;
    [branch] if (left > 0.0) {
        const float thin = 1.0 - abs(2.0 * valueNoise(q * float2(0.095, 0.85) + 71.0) - 1.0);
        const float hair = 1.0 - abs(2.0 * valueNoise(q * float2(0.34, 2.60) + 23.0) - 1.0);
        const float gaps = smoothstep(0.30, 0.62, 0.5 * valueNoise(q * float2(0.05, 0.16) + 35.0) + 0.3 * middle + 0.2 * swell);
        const float b = lerp(smoothstep(0.86 - 0.32 * swell, 1.04 - 0.16 * swell, thin), 0.22, smoothstep(0.10, 0.45, footprint));
        const float c = lerp(smoothstep(0.86 - 0.32 * swell, 1.06 - 0.16 * swell, hair), 0.22, smoothstep(0.03, 0.14, footprint));
        strands = max(strands, left * gaps * saturate(0.85 * a + 0.62 * b + 0.34 * c));
    }
    float cover = max(breaker, 0.62 * strands);
    float light = 1.0;
    // From close by all of it is froth: heaps in the breaker, nets of bubbles in the strands.
    [branch] if (cover > 0.01 && footprint < 0.4) {
        // Of a thin body the froth covers little. With this one it covers as much on average as the pattern farther out.
        const float body = saturate(max(0.95 * breaker, strands > 0.0 ? 0.74 * pow(strands, 0.45) : 0.0));
        const float4 froth = waterFroth(rest, body, level, footprint, time);
        const float far = smoothstep(0.12, 0.4, footprint);
        cover = lerp(froth.x, cover, far);
        light = lerp(0.35 + 0.65 * froth.y, 1.0, far);
    }
    return float3(cover, max(0.8 * smoothstep(-0.12, 0.06, front), 0.36 * left * (0.4 + tear)), light);
}
#endif

// The mean square slope of the waves that a mip level of a cascade's textures does not show.
float waterHidden(int cascade, float lod) {
    const float l = clamp(lod, 0.0, float(QUENCH_WATER_SLOPE_LEVELS - 1));
    const int k = int(l);
    const int next = min(k + 1, QUENCH_WATER_SLOPE_LEVELS - 1);
    return lerp(wd.slopes[k][cascade], wd.slopes[next][cascade], l - float(k));
}

// The ripples shorter than the last cascade's waves, near the eye: that cascade's own slopes twice more, as many
// times shorter as kWaterRippleRatios says and turned by the angles whose cosines and sines are in kWaterRippleTurns
// (short waves run at a wide angle to the wind on both sides of it, and the two patches together do not show their
// repeats). They drift downwind by what waves that short run faster than the shrunk image of longer ones. `share`:
// how much of the variance of the sub-cascade slopes (wd.waves.x) they hold at this pixel's size.
static const float2 kWaterRippleRatios = float2(4.23, 6.71);
static const float4 kWaterRippleTurns = float4(0.829, 0.559, 0.743, -0.669);
static const float kWaterRippleShare = 0.78;

float2 waterRipples(float2 rest, float2 dx, float2 dy, float shortSide, float longSide, float2 longer,
                    out float share) {
    const int c = int(wd.place.y) - 1;
    const float all = wd.slopes[QUENCH_WATER_SLOPE_LEVELS - 1][c];
    const float2 wind = wd.basin.yz;
    // The wind raises ripples on the faces it presses on and on the crests' lee, few in the troughs.
    const float seat = clamp(1.0 - 1.7 * dot(longer, wind), 0.45, 1.6);
    float2 sum = float2(0.0, 0.0);
    share = 0.0;
    [unroll] for (int k = 0; k < 2; ++k) {
        const float side = wd.patches[c] * kWaterRippleRatios[k];
        const float texels = side * wd.place.z;
        const float across = log2(max(max(shortSide, longSide / kWaterAnisotropy) * texels, 1e-6));
        [branch] if (across < 4.0) {
            const float2 t = k == 0 ? kWaterRippleTurns.xy : kWaterRippleTurns.zw;
            const float2 at = rest - wind * (0.17 * quenchFrame.cameraPos.w);
            const float2 p = float2(t.x * at.x + t.y * at.y, t.x * at.y - t.y * at.x) * side + 0.37 * float(k + 1);
            const float2 gx = float2(t.x * dx.x + t.y * dx.y, t.x * dx.y - t.y * dx.x) * side;
            const float2 gy = float2(t.x * dy.x + t.y * dy.y, t.x * dy.y - t.y * dy.x) * side;
            const float2 d = derivativesTex.SampleGrad(derivativesSampler, float3(p, float(c)), gx, gy).xy;
            sum += float2(t.x * d.x - t.y * d.y, t.y * d.x + t.x * d.y);
            const float left = 1.0 - 0.5 * (waterHidden(c, across) +
                                            waterHidden(c, log2(max(longSide * texels, 1e-6)))) / all;
            share += 0.5 * kWaterRippleShare * saturate(left);
        }
    }
    return sum * (seat * sqrt(0.5 * kWaterRippleShare * wd.waves.x / all));
}

// What ground that the water has just left keeps of its colour: wet sand and stone are darker than dry (the water
// between the grains keeps light in).
static const float3 kWaterWetGround = float3(0.58, 0.56, 0.53);

// The view distance (along the camera's axis, m) of what was drawn before the water at a uv; very far for the sky.
float waterBehindDepth(float2 uv) {
    return wd.lens.z / max(behindDepthTex.SampleLevel(behindDepthSampler, uv, 0.0), 1e-7);
}

// The foam of the surf over a bed `depth` m under the water's level, at a world xz and a time, where the open sea's
// waves stand `crest` m over the level. A crest breaks where it is higher than about 0.4 of the depth (it cannot
// stand in less water), so the sea's own crests carry foam across a reef and up a beach; in the shallower half of the
// surf zone (waterZone) lines of foam travel toward the shore one after the other, not along the
// depth's contours (the depth they follow is bent from place to place) and in pieces, their foam thickest right
// behind each front; and patches of old foam drift between them. A line is a wash on its way in: it reaches the
// waterline as its wash starts up the shore (waterWashTurns), and from there on the foam is the wash's
// (waterWashFoam). 0 in deeper water and over the waterline.
float waterSurf(float depth, float2 xz, float t, float crest) {
    const float zone = waterZone;
    [branch] if (depth >= 3.0 * zone || depth < -0.3) return 0.0;
    // A crest breaks or it does not: the foam is dense where it does, and patchy (the breaking is not the same all
    // along a crest).
    const float patchy = 0.3 + 0.7 * smoothstep(0.25, 0.7, valueNoise(xz * 0.45 + 17.0));
    // The higher the crest stands over what the depth can carry, the more of it has broken: a crest that just
    // breaks carries a line of foam, one over a reef flat a sheet of it with water showing through.
    // A crest that has broken is spent before the waterline: what whitens the water's edge is the wash.
    const float breaking = smoothstep(0.36, 0.95, crest / max(depth, 0.05)) * saturate(3.0 - depth / zone) * patchy *
                           smoothstep(0.03, 0.4, depth / zone);
    // Dense along the top of a crest that breaks, flakes of what it has left over the rest of it.
    const float ridge = smoothstep(0.45, 0.9, crest / max(0.55 * waterTall, 0.05));
    const float into = saturate(1.0 - depth / zone);
    // Bent and out of step out in the surf; at the waterline every line arrives with its wash.
    const float out_ = smoothstep(0.0, 0.5 * zone, depth);
    const float bent = depth + zone * out_ *
                                   (0.55 * (valueNoise(xz * 0.093 + 31.0) - 0.5) + 0.22 * (valueNoise(xz * 0.31 + 2.0) - 0.5));
    const float f = frac(bent / (0.42 * zone) + waterWashTurns(xz, t) + 0.45 * out_ * valueNoise(xz * 0.31 + 5.3) +
                         0.07 * (valueNoise(xz * 1.9 + 13.0) - 0.5));
    const float pieces = smoothstep(0.32, 0.6, valueNoise(xz * 0.17 + float2(0.11, 0.04) * t + 41.0));
    const float wash = smoothstep(0.0, 0.05, f) * exp(-9.0 * f) * smoothstep(0.15, 0.5, into) * pieces;
    const float old = smoothstep(0.58, 0.86, valueNoise(xz * 0.29 + float2(0.04, -0.07) * t + 9.0)) * into;
    // Seldom closed: the water shows through the surf's foam except right behind a front.
    return min(breaking * (0.2 + 0.24 * ridge) + into * (0.04 * into + 0.8 * wash) + 0.16 * old, 0.9) *
           smoothstep(-0.1 * waterReach, 0.1 * waterReach, depth);
}

// Where a pixel's march starts within its first step (0..1). The steps are far apart, so something thin (a pier's
// deck seen edge-on, a mast) is met by some pixels' marches and missed by their neighbours': with the temporal
// anti-aliasing on, the starts change from frame to frame and it resolves them into the share that is met; without
// it they stay, a fixed stipple instead of one that crawls.
float waterMarchDither(float2 pixel) {
    const float phase = quenchFrame.options.z > 0.5 ? float(uint(quenchFrame.options.y) & 15u) * 5.588238 : 0.0;
    return ign(pixel + phase);
}

// The scene's reflection in the water: a march from a point of the surface along the reflected direction through the
// depth of what was drawn before the water, in `steps` steps that grow with the distance and a few long ones after
// them, then a few halvings to the place where the ray goes behind something. rgb: what the copy of the image shows
// there, a: how much of it there is (0: the ray left the screen, went behind something much nearer than itself, or
// met nothing: the sky's reflection stays). `dither` (0..1) moves the steps from pixel to pixel. `met`: how far along
// the ray that place is (m; 1e9: none). The glowing shape of a lamp that shows as its own image
// (LightUniforms::lamps) is passed: a few pixels of it are dots in a surface whose normals change from pixel to
// pixel, and the lamp's glint is drawn in their place. `through`: a point on the camera's line through the pixel the
// ray ended at, `seen`: the view depth of what the image shows there. The march takes a ray that passes well behind
// something thin for a hit, so the place the ray reached says little: the lamp is what the pixel shows.
bool waterLampAt(float3 through, float seen) {
    const int lamps = int(waterLights.images.w);
    if (lamps == 0) return false;
    const float3 camera = quenchFrame.cameraPos.xyz;
    const float3 sight = normalize(through - camera);
    for (int k = 0; k < lamps; ++k) {
        const float3 c = waterLights.lamps[k].xyz - camera;
        const float along = dot(c, sight);
        const float3 off = c - sight * along;
        const float r = waterLights.lamps[k].w;
        if (along > 0.0 && dot(off, off) < r * r && seen > quenchViewDepth(waterLights.lamps[k].xyz) - 2.0 * r)
            return true;
    }
    return false;
}

// A shore a few hundred metres off is wide and deep, a mountain behind a bay some kilometres off: long steps find them
// where the fine ones end. Without them a shore's image ended on a line across the water, a dark pool of trees before
// the beach. What stands farther than kWaterFarthest is mirrored nowhere, also not where something near hides it.
static const int kWaterFarSteps = 8;
static const float kWaterFarGrowth = 1.8;
static const float kWaterFineReach = 900.0;
static const float kWaterFarthest = 6000.0;

// A shore runs on past the sides of the image. Still water mirrors a place in its own column, and only the waves' tilt
// takes a ray over the side: there it meets the outermost column. Without that a dark hill's image ended in two upright
// bands of bright sky. What is near and stands at the side (a rail, a mooring post) still fades out before it.
static const float kWaterBeside = 0.3;
bool waterOffImage(float2 at) { return at.y < 0.0 || at.y > 1.0 || abs(at.x - 0.5) > 0.5 + kWaterBeside; }
float2 waterOnImage(float2 at) {
    const float texel = 0.5 * quenchFrame.screen.z;
    return float2(clamp(at.x, texel, 1.0 - texel), at.y);
}
// How much of the image counts at a place, `depth` m deep in the view.
float waterShownAt(float2 at, float depth) {
    const float side = min(at.x, 1.0 - at.x);
    const float far = smoothstep(25.0, 60.0, depth);
    return saturate(min(at.y, 1.0 - at.y) * 12.0) * lerp(saturate(side * 12.0), saturate((side + kWaterBeside) * 8.0), far);
}

// The frame's image, or with `far` the sea's second one, without what is near the camera.
float waterImageDepth(float2 uv, bool far) {
#if !defined(QUENCH_WATER_BOUNDED)
    [branch] if (far) return wd.lens.z / max(farDepthTex.SampleLevel(farDepthSampler, uv, 0.0), 1e-7);
#endif
    return waterBehindDepth(uv);
}
float3 waterImage(float2 uv, bool far) {
#if !defined(QUENCH_WATER_BOUNDED)
    [branch] if (far) return farTex.SampleLevel(farSampler, uv, 0.0).rgb;
#endif
    return behindTex.SampleLevel(behindSampler, uv, 0.0).rgb;
}

// How deep in the view the image shows something at a place, for a ray that is `depth` m deep there. Behind something
// near the camera, by more than `through`, the ray goes on in the sea's second image (far).
float waterSeenDepth(float2 uv, float depth, float through, out bool far) {
    far = false;
    float seen = waterBehindDepth(uv);
#if !defined(QUENCH_WATER_BOUNDED)
    [branch] if (wd.mirror.x > 0.5 && depth - seen > through) {
        const float beyond = waterImageDepth(uv, true);
        far = beyond > seen + 0.5;
        if (far) seen = beyond;
    }
#endif
    return seen;
}

// cone: spread of a filtered hit in pixels at unit ray length / view depth. Zero under the surface.
// lost: where the march ended behind something nearer (a wing across the far waterline), how deep in the view the ray
// was when the image last showed it (m), so that the caller can look for what stands behind that; 0 where the image
// showed the ray to its end.
float4 waterReflectScene(float3 P, float3 R, int steps, float dither, float cone, out float met, out float lost) {
    met = 1e9;
    lost = 0.0;
    // Project the starting point and the direction once. Up to the perspective divide the ray is
    // linear in t in both clip space and view depth, including the five refinements at a hit.
    const float4 base = mul(quenchFrame.viewProj, float4(P, 1.0));
    const float4 delta = mul(quenchFrame.viewProj, float4(R, 0.0));
    const float start = quenchViewDepth(P);
    const float advance = dot(R, quenchFrame.cameraFwd.xyz);
    const float reach = clamp(2.0 * start + 30.0, 30.0, kWaterFineReach);
    // No new hit above the highest opaque object. Keep the original spacing and the first sample
    // above that bound to bracket the last possible intersection. The ray from below points down.
    int end = steps;
    float farthest = R.y > 0.0 ? kWaterFarthest : 0.0;
    [branch] if (wd.under.w > 0.0 && R.y > 0.0) {
        const float rise = wd.place.x + wd.under.w - P.y;
        const float limit = sqrt(saturate(rise / max(reach * R.y, 1e-4)));
        end = min(steps, int(ceil(limit * float(steps))) + 1);
        farthest = min(farthest, rise / max(R.y, 1e-4));
    }
    if (farthest > reach) end = steps + kWaterFarSteps;
    float before = 0.0;
    for (int k = 0; k < end; ++k) {
        const bool fine = k < steps;
        const float s = (float(k) + 0.35 + 0.65 * dither) / float(steps);
        const float t = fine ? reach * s * s : min(before * kWaterFarGrowth, farthest);
        [branch] if (t <= before) break;
        const float4 clip = base + delta * t;
        [branch] if (clip.w <= 0.0) break;
        const float2 at = float2(0.5 + 0.5 * clip.x / clip.w, 0.5 - 0.5 * clip.y / clip.w);
        [branch] if (waterOffImage(at)) break;
        const float depth = start + advance * t;
        // How far the ray went into the depth in this step bounds how far behind a surface it can be if it went
        // through that surface in this step; farther behind, it passes behind something in front of it.
        const float stride = abs(advance) * (t - before);
        const float through = (fine ? 1.5 : 1.0) * stride + 0.4 + 0.02 * depth;
        bool far;
        const float behind = depth - waterSeenDepth(waterOnImage(at), depth, through, far);
        [branch] if (behind > 0.0) {
            [branch] if (behind > through) {
                if (lost <= 0.0) lost = max(start + advance * before, 1e-3);
                before = t;
                continue;
            }
            float lo = before, hi = t;
            float2 hu = at;
            for (int h = 0; h < 5; ++h) {
                const float mid = 0.5 * (lo + hi);
                const float4 mc = base + delta * mid;
                const float2 mu = float2(0.5 + 0.5 * mc.x / mc.w, 0.5 - 0.5 * mc.y / mc.w);
                const float deep = start + advance * mid;
                bool layer;
                const float past = deep - waterSeenDepth(waterOnImage(mu), deep, through, layer);
                // A ray that comes out from behind something nearer met nothing there: the hit lies after it.
                if (past > 0.0 && (lost <= 0.0 || past < through)) {
                    hi = mid;
                    hu = mu;
                    far = layer;
                } else {
                    lo = mid;
                }
            }
            const float3 H = P + R * hi;
            const float shown = waterShownAt(hu, start + advance * hi);
            hu = waterOnImage(hu);
            [branch] if (waterLampAt(H, waterImageDepth(hu, far))) {
                before = t;
                continue;
            }
            lost = 0.0;
            // A ray that comes out from behind something, or a long step, can meet a hill's image far past the hill.
            // It stands where its depth says.
            const float stood = (waterImageDepth(hu, far) - start) / max(advance, 1e-3);
            met = advance > 0.05 && stood > 0.0 ? min(hi, stood) : hi;
            // Keep a footprint on the image of the far bank. A single bilinear tap can pick one leaf or a
            // gap to the sky even when a whole tree is in the reflected lobe. Keep contact at the waterline
            // sharp and bound the taps so colour from in front of the hit does not spread across the water.
            const float radius = min(2.4, cone * hi / max(0.5, base.w + delta.w * hi));
            [branch] if (radius > 0.25) {
                const float2 extent = quenchFrame.screen.zw * radius;
                const float2 a = float2(0.84, 0.38) * extent;
                float3 pair = waterImage(hu - a, far) +
                              waterImage(hu + a, far);
                [branch] if (steps > 12) {
                    const float2 b = float2(-0.38, 0.84) * extent;
                    pair += waterImage(hu - b, far) +
                            waterImage(hu + b, far);
                    return float4(0.25 * pair, shown);
                }
                return float4(0.5 * pair, shown);
            }
            return float4(waterImage(hu, far), shown);
        }
        lost = 0.0;
        before = t;
    }
    return float4(0.0, 0.0, 0.0, 0.0);
}

float4 waterReflectScene(float3 P, float3 R, int steps, float dither, float cone, out float met) {
    float lost;
    return waterReflectScene(P, R, steps, dither, cone, met, lost);
}

float4 waterReflectScene(float3 P, float3 R, int steps, float dither) {
    float met;
    return waterReflectScene(P, R, steps, dither, 0.0, met);
}

#if !defined(QUENCH_WATER_BOUNDED)
// What stands behind something nearer that hides its foot: a shore under the wing of an aircraft, over the rail of a
// boat. The ray went out of sight `lost` m deep in the view. Up the spread of the reflected directions (tangents over
// the horizon from `low` to `high`), the first place where the image shows something farther than that stands there,
// unless the sky comes first. Where the near thing hides all of the spread, the search goes on up to its edge: what
// shows there reaches down behind it (`above`). A place far along a direction shows where the direction itself does in
// the image. rgb: its light, a: how much of it counts, `met`: how far along the lowest ray it stands (m).
static const float kWaterOverTilts[6] = {0.02, 0.045, 0.08, 0.13, 0.20, 0.30};
float4 waterReflectOver(float3 P, float3 ahead, float low, float high, float lost, inout float met, out bool above) {
    above = false;
    const float4 level = mul(quenchFrame.viewProj, float4(ahead, 0.0));
    const float4 up = mul(quenchFrame.viewProj, float4(0.0, 1.0, 0.0, 0.0));
    const float start = quenchViewDepth(P);
    const float along = dot(ahead, quenchFrame.cameraFwd.xyz);
    const int kPlaces = 8;
    [branch] if (along <= 0.05) return float4(0.0, 0.0, 0.0, 0.0);
    [loop] for (int k = 1; k <= kPlaces + 6; ++k) {
        const float s = float(k) / float(kPlaces);
        const float tilt = k <= kPlaces ? lerp(low, high, s * s) : high + kWaterOverTilts[k - kPlaces - 1];
        const float4 clip = level + up * tilt;
        [branch] if (clip.w <= 0.0) break;
        const float2 at = float2(0.5 + 0.5 * clip.x / clip.w, 0.5 - 0.5 * clip.y / clip.w);
        [branch] if (waterOffImage(at)) break;
        const float2 seen = waterOnImage(at);
        const float depth = waterBehindDepth(seen);
        [branch] if (depth > 2e4) break;
        [branch] if (depth <= max(lost, start)) continue;
        [branch] if (depth - start > along * kWaterFarthest) break;
        above = k > kPlaces;
        met = (depth - start) / along * sqrt(1.0 + low * low);
        return float4(behindTex.SampleLevel(behindSampler, seen, 0.0).rgb, waterShownAt(at, depth));
    }
    return float4(0.0, 0.0, 0.0, 0.0);
}

// The image of what stands on the open sea in waves finer than the pixels: their slopes draw it out up and down (the
// long streaks under a mast or a quay), far more than sideways. A march along the lowest ray of that spread finds what
// stands there; places up its front, as high as the other rays reach at that distance, make the mean. `loose`: the
// spread of the reflected directions (one standard deviation, rad). rgb: the scene's light, a: the share of the
// spread that meets the scene (the rest sees the sky).
float4 waterReflectBank(float3 P, float3 R, int steps, float dither, float loose, out float met) {
    const float flat = max(length(R.xz), 1e-3);
    const float rise = R.y / flat;
    const float low = max(rise - 1.35 * loose, min(rise, 0.004));
    const float high = rise + 1.35 * loose;
    const float3 ahead = float3(R.x / flat, 0.0, R.z / flat);
    float lost;
    bool above = false; // found over something near that hides the whole spread
    float4 first = waterReflectScene(P, normalize(ahead + float3(0.0, low, 0.0)), steps, dither, 0.0, met, lost);
    [branch] if (first.a <= 0.0 && lost > 0.0) first = waterReflectOver(P, ahead, low, high, lost, met, above);
    [branch] if (first.a <= 0.0 || loose * met < 0.01) return first;
    const float away = met * rsqrt(1.0 + low * low);
    const float4 base = mul(quenchFrame.viewProj, float4(P + ahead * away, 1.0));
    const float4 up = mul(quenchFrame.viewProj, float4(0.0, away, 0.0, 0.0));
    const float expected = base.w;
    float3 light = float3(0.0, 0.0, 0.0), over = above ? first.rgb : float3(0.0, 0.0, 0.0);
    float hit = 0.0, all = 0.0;
    bool stands = above;
    const int kPlaces = 7;
    [loop] for (int k = kPlaces - 1; k >= 0; --k) {
        const float s = (float(k) + 0.2 + 0.6 * dither) / float(kPlaces);
        const float tilt = lerp(low, high, s);
        const float off = (tilt - rise) / max(loose, 1e-4);
        const float w = exp(-0.5 * off * off);
        const float4 clip = base + up * tilt;
        const float2 place = float2(0.5 + 0.5 * clip.x / clip.w, 0.5 - 0.5 * clip.y / clip.w);
        const float2 at = waterOnImage(place);
        const bool beside = waterOffImage(place);
        float depth = beside ? 1e9 : waterBehindDepth(at);
        const bool far = wd.mirror.x > 0.5 && !beside && depth < 0.6 * expected - 2.0;
        [branch] if (far) depth = waterImageDepth(at, true);
        [branch] if (depth < 0.6 * expected - 2.0) {
            // Something nearer hides this place. What the image shows over it reaches down here too, as it stands on
            // the water. With only the sky over it nothing is known of the place, and it does not count.
            if (!stands) continue;
        } else {
            // Something stands there, or the sky shows behind it.
            stands = depth < 2e4;
            if (stands) over = waterImage(at, far);
        }
        all += w;
        if (stands) {
            light += over * w;
            hit += w;
        }
    }
    [branch] if (hit <= 0.0) return float4(first.rgb, 0.0);
    return float4(light / hit, first.a * hit / all);
}
#endif

#if defined(QUENCH_WATER_BOUNDED)
// What the line of sight meets under contained water once the surface has bent it: a march from a point of the
// surface along the refracted direction through the depth of what was drawn before the water, in `steps` even steps
// over `reach` m, then a few halvings to the place where the ray goes behind something. A clear pool's bed seen at a
// low angle lies much nearer along the bent line than along the straight one (77 degrees from the vertical bend to
// 47 under the surface): straight on, the eye looks through metres of water at the far wall, which a slight shift of
// the image cannot turn into the floor that the bent line meets. true with the uv of that place and how far down the
// ray it is (m); false where the ray leaves the screen or goes behind something much nearer than itself (the near
// coping hides the bed under it from the camera), and the caller keeps the image straight behind the surface.
bool waterRefractScene(float3 P, float3 T, float reach, int steps, float dither, out float2 hu, out float met) {
    hu = float2(0.0, 0.0);
    met = 0.0;
    float before = 0.0;
    for (int k = 0; k < steps; ++k) {
        const float t = reach * (float(k) + 0.35 + 0.65 * dither) / float(steps);
        const float3 Q = P + T * t;
        const float4 clip = mul(quenchFrame.viewProj, float4(Q, 1.0));
        [branch] if (clip.w <= 0.0) return false;
        const float2 at = float2(0.5 + 0.5 * clip.x / clip.w, 0.5 - 0.5 * clip.y / clip.w);
        [branch] if (any(at < 0.0) || any(at > 1.0)) return false;
        const float depth = quenchViewDepth(Q);
        const float behind = depth - waterBehindDepth(at);
        [branch] if (behind > 0.0) {
            const float stride = abs(depth - quenchViewDepth(P + T * before));
            [branch] if (behind > 1.5 * stride + 0.25 + 0.02 * depth) return false;
            float lo = before, hi = t;
            for (int h = 0; h < 5; ++h) {
                const float mid = 0.5 * (lo + hi);
                const float3 M = P + T * mid;
                const float4 mc = mul(quenchFrame.viewProj, float4(M, 1.0));
                const float2 mu = float2(0.5 + 0.5 * mc.x / mc.w, 0.5 - 0.5 * mc.y / mc.w);
                if (quenchViewDepth(M) > waterBehindDepth(mu)) hi = mid;
                else lo = mid;
            }
            const float4 hc = mul(quenchFrame.viewProj, float4(P + T * hi, 1.0));
            hu = float2(0.5 + 0.5 * hc.x / hc.w, 0.5 - 0.5 * hc.y / hc.w);
            met = hi;
            return true;
        }
        before = t;
    }
    return false;
}

// Whether the copy of the image at `at` shows a place under the water (deeper than 10 cm under its level).
bool waterImageUnder(float2 at) {
    const float3 r = quenchViewRay(at);
    const float3 seen =
        quenchFrame.cameraPos.xyz + r * (waterBehindDepth(at) / max(dot(r, quenchFrame.cameraFwd.xyz), 1e-3));
    return seen.y < wd.place.x - 0.1;
}

// Where the bent line of sight from P along T meets the bed of the bed map within `reach` m (the place where it is
// as deep under the level as the bed is there), or, without a bed map, the level `floorDepth` m under the water's
// level. false where it meets none.
bool waterRefractBed(float3 P, float3 T, float reach, float floorDepth, out float3 H) {
    H = P;
    const int kSteps = 16;
    float before = 0.0;
    for (int k = 1; k <= kSteps; ++k) {
        const float t = reach * float(k) / float(kSteps);
        const float3 Q = P + T * t;
        const float bed = wd.shore.w > 0.5 ? waterBedDepth(bedTex, bedSampler, Q.xz) : floorDepth;
        [branch] if (wd.place.x - Q.y >= bed) {
            float lo = before, hi = t;
            for (int h = 0; h < 5; ++h) {
                const float mid = 0.5 * (lo + hi);
                const float3 M = P + T * mid;
                const float b = wd.shore.w > 0.5 ? waterBedDepth(bedTex, bedSampler, M.xz) : floorDepth;
                if (wd.place.x - M.y >= b) hi = mid;
                else lo = mid;
            }
            H = P + T * hi;
            return true;
        }
        before = t;
    }
    return false;
}

#endif

#if defined(QUENCH_WATER_BOUNDED)
// The rain's drops on contained water: each leaves a train of capillary rings that spreads at about a quarter of a
// metre a second and is gone within half a second, some 10 cm out, its crests about 2 cm apart; heavy rain covers the
// water with them (about a hundred a second on a square metre in the heaviest; a real downpour's drops are many more
// and most of them too small to leave rings one can tell apart). Followed in metres on the moving water. A pixel
// looking along a crest can resolve it even when the same pixel looking across one cannot: filter along each wave's
// radial direction.
float2 waterImpactSlopes(float2 xz, float t, float rain, float2 dx, float2 dy, out float splash) {
    // One drop at a time in each 20 cm of the water; its rings spread for 0.4 to 0.8 s, to 11 to 19 cm from where
    // it fell (a front that lives longer would leave its own cell's neighbours, which is as far as a place looks).
    const float cell = 0.2;
    const float2 p = xz / cell;
    const float2 tile = floor(p);
    float2 slopes = float2(0.0, 0.0);
    splash = 0.0;
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int k = -1; k <= 1; ++k) {
            const float2 id = tile + float2(k, j);
            const float2 clock = hash22(id + 4.31);
            const float interval = 0.42 + 0.3 * clock.x;
            const float event = t / interval + clock.y;
            const float2 seed = id + float2(5.73, 17.21) * floor(event);
            const float2 own = hash22(seed + 32.7);
            const float size = lerp(0.72, 1.29, own.x);
            const float age = frac(event) * interval;
            const float life = 0.6 * size;
            if (age >= life || own.y > rain) continue;

            // A drop is seeded inside the cell. Its front cannot reach beyond the eight neighbouring cells.
            const float2 centre = 0.10 + 0.80 * hash22(seed * 1.47 + 1.2);
            const float2 d = (p - (id + centre)) * cell;
            const float r = length(d);
            const float2 radial = d / max(r, 1e-4);
            const float footprint = max(abs(dot(dx, radial)), abs(dot(dy, radial)));
            const float wavelength = 0.024 * size;
            const float front = 0.006 * size + 0.24 * age;
            const float behind = (front - r) / wavelength;
            if (behind < -0.80 || behind > 4.5) continue;

            // The leading wave arrives first, followed by two or three weaker, wider crests. Their outward
            // slopes bend the same reflected and refracted rays as the FFT waves. Neither is painted white.
            const float phase = behind / (1.0 + 0.061 * max(0.0, behind));
            const float envelope = exp(-0.37 * (behind - 0.78) * (behind - 0.78));
            const float projected = 1.0 - smoothstep(0.26, 0.85, footprint / wavelength);
            const float decay = 1.0 - smoothstep(0.52, 1.0, age / life);
            const float gain = smoothstep(0.0, 0.03, age) * decay * sqrt(0.03 / (r + 0.03));
            slopes -= radial * (0.5 * size * gain * envelope * sin(6.2831853 * phase) * projected);

            // Only the fresh impact aerates a spot of water. A tiny crown and then its collapsing jet occupy
            // part of a pixel at most distances. Preserve their area when filtering that close glint.
            if (age < 0.16) {
                const float halfWidth = 0.004 * size;
                const float filter = max(halfWidth, footprint * 0.75);
                const float crown = saturate(1.0 - abs(r - (0.008 * size + age * 0.14)) / filter) * halfWidth / filter;
                const float jet = saturate(1.0 - r / (0.012 * size + filter)) * halfWidth / filter;
                splash = max(splash, 0.55 * max(crown * (1.0 - smoothstep(0.025, 0.105, age)),
                                                jet * smoothstep(0.045, 0.09, age) * (1.0 - smoothstep(0.09, 0.16, age))));
            }
        }
    }
    return slopes;
}
#endif

float4 water_fs(WaterVaryings i, bool front : SV_IsFrontFace) : SV_Target0 {
#if defined(QUENCH_WATER_BOUNDED)
    if (waterOutside(i.world.xz) || waterInHull(i.world)) discard;
#elif defined(QUENCH_ENTRY_water_hull_fs)
    if (waterInHull(i.world)) discard;
#endif
    const float3 camera = quenchFrame.cameraPos.xyz;
    const float3 toCamera = camera - i.world;
    const float3 V = toCamera / max(length(toCamera), 1e-4);
    const float2 uv = i.position.xy * quenchFrame.screen.zw;
    const int count = int(wd.place.y);
    const float n = wd.place.z;

    // The pixel's footprint on the water at rest (m): its long and its short side.
    const float2 rx = ddx(i.rest.xy), ry = ddy(i.rest.xy);
    const float lx = dot(rx, rx), ly = dot(ry, ry);
    const float longSide = sqrt(max(lx, ly)), shortSide = sqrt(min(lx, ly));
    // With a temporal upscaler the waves are read as fine as its target shows them.
    const float2 wx = rx * wd.surface.y, wy = ry * wd.surface.y;
    const float waveLong = longSide * wd.surface.y, waveShort = shortSide * wd.surface.y;

    // The waves the pixel resolves, from the cascades' textures, and the mean square slope of those it does not:
    // the sampler filters along the long side, which hides the waves across it up to its length.
    // The bed under this water (the bed map) and what it leaves of each cascade's waves here.
    float bedUnder = QUENCH_WATER_BED_RANGE - QUENCH_WATER_BED_ABOVE;
    float4 shares = float4(1.0, 1.0, 1.0, 1.0);
#if !defined(QUENCH_WATER_BOUNDED)
    float4 stone = float4(bedUnder, bedUnder, QUENCH_WATER_SHORE_FAR, 0.0); // waterShoreAt, with surf
    [branch] if (wd.surf.x > 0.5) {
        stone = waterShoreAt(bedTex, bedSampler, i.world.xz);
        bedUnder = stone.x;
        shares = waterShoals(waterFeels(stone));
    } else
#endif
    [branch] if (wd.shore.w > 0.5) {
        bedUnder = waterBedDepth(bedTex, bedSampler, i.world.xz);
        shares = waterShoals(bedUnder);
    }
    waterShoreOpen();
#if !defined(QUENCH_WATER_BOUNDED)
    // What a headland or a breakwater lets through to here (docs/water.md, "Shelter"), and of the sea's height.
    float4 lee = float4(1.0, 1.0, 1.0, 1.0);
    float leeHeight = 1.0;
    [branch] if (wd.shelter.state.x > 0.0) {
        lee = waterShelterAt(shelterTex, shelterSampler, i.rest.xy);
        leeHeight = waterShelterHeight(lee);
        shares *= lee;
        waterShoreIn(leeHeight);
    }
    [branch] if (stone.w > 0.0) shares *= waterFaceGain(waterFaceAt(stone), i.open.x);
#endif
    // In a basin: what the wind's run to here leaves of each cascade, and what the nearest walls send back.
    const WaterBasinAt basin = waterBasinAt(i.rest.xy);
    const float4 follow = waterBasinFollow(i.rest.w, i.open.z);
    // A passing gust steepens the small wind waves and strips more foam from breaking crests.
    // Leave swell and buoyancy alone. Basins already respond through their fetch model.
    float squall = 0.0;
#if !defined(QUENCH_WATER_BOUNDED)
    if (wd.waves.z > 0.0) squall = clamp(i.rest.w, -0.65, 0.85);
#endif
    float blown = 0.0;
#if !defined(QUENCH_WATER_BOUNDED)
    [branch] if (wd.surface.z > 0.0) {
        blown = waterWindPatch(i.rest.xy, longSide, wd.basin.yz, wd.surface.w) * wd.surface.z;
        squall = clamp(squall + 0.7 * blown, -0.9, 1.1);
    }
#endif
    float2 slope = float2(0.0, 0.0);
    float3 stretch = float3(0.0, 0.0, 0.0); // along x, along z, shear
    float mark = 0.0;
    float heave = 0.0, lately = 0.0; // of the waves of some metres and more alone, now and in the last seconds
    float hidden = 0.0;
    // A water with an end whose floor the frame traced (wd.shore.x == 2; read below, "Seen to the floor"): the floor
    // under the level along this pixel's own ray, and how far a slope of the surface moves the place on the floor
    // that the eye sees (m per unit of slope, in the plane of the line of sight: a tilt d of the surface turns the
    // bent line by d (1 - cos i / (n cos t)), and the line meets the floor after depth / cos t at the angle t; a
    // quarter of the depth seen from straight above, about the depth at 60 degrees from the vertical).
    // The waves that bend the view of the floor are those the screen shows as shapes (`calm`: a dozen pixels or
    // more to a wave). The slopes of shorter ones would move the floor's picture by many pixels from one pixel to the
    // next and tear its lines into dashes: they blur it instead, by the spread of their slopes (`ruffled`).
    float4 floorOwn = float4(0.0, 0.0, 0.0, 0.0);
    float floorUnder = 0.0;
    float floorLever = 0.0;
    float floorCosT = 1.0;
    float2 calm = float2(0.0, 0.0);
#if defined(QUENCH_WATER_BOUNDED)
    const bool filterImage = false;
#else
    // One ray per pixel cannot resolve the image in waves of a few pixels. Leave them out of the slope that looks up
    // the scene (from the wavelength imageSpan down, m) and spread the image over their slopes instead (imageLoose,
    // waterReflectBank). Longer ones break it up as they break up the sky's.
    const bool filterImage = wd.under.w > 0.0;
    const float imageSpan = waterImageSpan(shortSide, longSide);
    float2 imageSlope = float2(0.0, 0.0);
    float imageLoose = 0.0;
#endif
    float ruffled = 0.0;
#if defined(QUENCH_WATER_BOUNDED)
    [branch] if (wd.shore.x > 1.5 && i.open.y <= 1e-4 && camera.y > wd.place.x) {
        const float3 sight = quenchViewRay(uv);
        [branch] if (sight.y < -1e-4) {
            floorOwn = floorTex.SampleLevel(floorSampler, uv, 0.0);
            const float cosI = -sight.y;
            floorCosT = sqrt(1.0 - (1.0 - cosI * cosI) / (1.333 * 1.333));
            floorUnder = floorOwn.a * floorCosT;
            floorLever = floorUnder * (1.0 - cosI / (1.333 * floorCosT)) / (floorCosT * floorCosT);
        }
    }
#endif
    // A cat's paw's ripples that the pixel does not resolve roughen it as much more as they stand higher there.
    const float pawGain = waterPawGain(i.open.z);
    float4 pawRuffle = 1.0 + wd.pawShares * (pawGain - 1.0);
    pawRuffle *= pawRuffle;
    for (int c = 0; c < count; ++c) {
        const float2 slopeBefore = slope;
        const float texels = wd.patches[c] * n; // per metre
        const float lod = log2(max(max(waveShort, waveLong / kWaterAnisotropy) * texels, 1e-6));
        // The waves a pixel does not resolve roughen it; a shore's shallows and a basin's lee smooth them, but never
        // to a mirror.
        const float here = shares[c] * min(basin.shares[c], 1.0);
        hidden += lerp(0.3, 1.0, here) * pawRuffle[c] * 0.5 *
                  (waterHidden(c, lod) + waterHidden(c, log2(max(waveLong * texels, 1e-6))));
        [branch] if (lod < wd.place.w) {
            const float2 gx = wx * wd.patches[c], gy = wy * wd.patches[c];
            const WaterTaps t = waterTaps(i.rest.xy, c);
            float4 d = float4(0.0, 0.0, 0.0, 0.0), e = d;
            [unroll] for (int j = 0; j < 3; ++j) {
                [branch] if (t.weight[j] > 0.0) {
                    d += derivativesTex.SampleGrad(derivativesSampler, t.uv[j], gx, gy) * t.weight[j];
                    e += extraTex.SampleGrad(extraSampler, t.uv[j], gx, gy) * t.weight[j];
                }
            }
            const float own = shares[c] * basin.shares[c] * follow[c];
#if !defined(QUENCH_WATER_BOUNDED)
            d.xy = waterLeeSlope(derivativesTex, derivativesSampler, d.xy, i.rest.xy, wd.patches[c],
                                 t.uv[0], gx, gy, leeHeight);
#endif
            // Fade in over the fine bands (spacing below half a metre).
            slope += d.xy * own * waterWindSlope(squall, texels);
            stretch += float3(d.z, d.w, e.x) * own;
            mark += e.y * own;
#if !defined(QUENCH_WATER_BOUNDED)
            const float large = smoothstep(1.0, 13.0, 1.0 / (13.2 * wd.patches[c])) * own;
            heave -= (d.z + d.w) * large;
            lately -= e.y * large;
#endif
#if !defined(QUENCH_WATER_OPEN)
            // The walls' waves: a slope across a wall changes its sign in the mirror, and with both the shear.
            [unroll] for (int k = 0; k < 3; ++k) {
                const float w = basin.weight[k][c] * shares[c] * follow[c];
                [branch] if (w > 1e-3) {
                    const float2 f = basin.flip[k];
                    const WaterTaps tm = waterTaps(basin.at[k], c);
                    float4 dm = float4(0.0, 0.0, 0.0, 0.0), em = dm;
                    [unroll] for (int j = 0; j < 3; ++j) {
                        [branch] if (tm.weight[j] > 0.0) {
                            dm += derivativesTex.SampleGrad(derivativesSampler, tm.uv[j], gx * f, gy * f) * tm.weight[j];
                            em += extraTex.SampleGrad(extraSampler, tm.uv[j], gx * f, gy * f) * tm.weight[j];
                        }
                    }
                    slope += dm.xy * f * w;
                    stretch += float3(dm.z, dm.w, em.x * f.x * f.y) * w;
                    mark += em.y * w;
                }
            }
#endif
        }
#if !defined(QUENCH_WATER_BOUNDED)
        [branch] if (filterImage) {
            const float keep = waterImageKeep(wd.patches[c], imageSpan);
            imageSlope += (slope - slopeBefore) * keep;
            const float drawn = max(wd.slopes[QUENCH_WATER_SLOPE_LEVELS - 1][c] - waterHidden(c, lod), 0.0);
            imageLoose += drawn * shares[c] * shares[c] * (1.0 - keep) * (1.0 - keep);
        }
#endif
        // Of this cascade's waves (from a sixth of its patch down to kCascadeRatio times shorter; 13.2 of their
        // middle length fit into the patch): what bends the view of the floor and what blurs it, by the pixels'
        // longer side on the water over that length.
#if defined(QUENCH_WATER_BOUNDED)
        [branch] if (floorOwn.a > 0.0) {
            const float left = shares[c] * basin.shares[c] * follow[c] * i.rest.z;
            const float mss = wd.slopes[QUENCH_WATER_SLOPE_LEVELS - 1][c] * left * left;
            const float keep = smoothstep(4.0, 12.0, 1.0 / (13.2 * wd.patches[c] * max(longSide, 1e-5)));
            calm += (slope - slopeBefore) * (i.rest.z * keep);
            ruffled += mss * (1.0 - keep * keep);
        }
#endif
    }
    // The ripples too short for any cascade: about a third of a light wind's slopes, from a hand's width down to a
    // couple of centimetres. Near the eye they are drawn, and there the reflection of a cloud's edge breaks up as it
    // does on the sea instead of lying on the water in flat scraps; farther away they stay a part of the roughness.
    float drawnRipples = 0.0;
#if !defined(QUENCH_WATER_BOUNDED)
    [branch] if (count > 1 && wd.waves.x > 0.0 && wd.slopes[QUENCH_WATER_SLOPE_LEVELS - 1][count - 1] > 0.0) {
        const float2 ripples = waterRipples(i.rest.xy, wx, wy, waveShort, waveLong, slope, drawnRipples);
        const float2 slopeBefore = slope;
        slope += ripples * lerp(0.3, 1.0, shares.w) * sqrt(clamp(1.0 + 1.8 * i.rest.w, 0.4, 2.6));
        [branch] if (filterImage) {
            const float keep = waterImageKeep(wd.patches[count - 1] * kWaterRippleRatios.x, imageSpan);
            imageSlope += (slope - slopeBefore) * keep;
            imageLoose += wd.waves.x * drawnRipples * (1.0 - keep) * (1.0 - keep);
        }
    }
#endif
    const float wavesLeft = i.rest.z;
    slope *= wavesLeft;
    stretch *= wavesLeft;
    mark *= wavesLeft;
    const float resolvable = dot(wd.slopes[QUENCH_WATER_SLOPE_LEVELS - 1], float4(1.0, 1.0, 1.0, 1.0));
    const float hiddenShare = saturate(hidden / max(resolvable, 1e-6));
    // The short waves the pixel does not resolve are the wind's own: a gust roughens them (a darker patch that
    // crosses the water), a lull smooths them; those no texture holds are shorter than the last cascade's and reach
    // a shore as far as its waves do.
    const float ruffle = clamp(1.0 + 1.8 * i.rest.w, 0.4, 2.6) * waterWindRuffle(blown);
    float variance =
        (hidden + wd.waves.x * (1.0 - drawnRipples) * lerp(0.3, 1.0, shares.w * min(basin.shares.w, 1.0)) * pawGain *
                      pawGain) *
        ruffle;

    // The normal: the height's slope over the moved water (through the inverse of rest -> moved, as
    // water::Surface::normal).
    const float jxx = 1.0 + stretch.x, jzz = 1.0 + stretch.y, jxz = stretch.z;
    const float det = max(jxx * jzz - jxz * jxz, 0.2);
    float2 steep = float2(jzz * slope.x - jxz * slope.y, jxx * slope.y - jxz * slope.x) / det;
    const float2 windSlope = steep;
    // The rings of the rain's drops where it rains on this water (the weather's precipitation here, and nothing
    // over it: the rain occlusion map), near the camera; farther away, where they are finer than the pixels, a
    // little more roughness. With them the drops' splashes: white water for an instant where a drop fell.
    float splashes = 0.0;
    [branch] if (wd.effects.z > 0.5 && quenchFrame.rain.x > 0.0 && quenchFrame.rain.w > 0.0) {
        const float4 wet = quenchWetnessAt(waterWeatherMaps, waterWeatherSampler, i.world.xz);
        const float rain = wet.b * wet.a *
                           quenchRainExposure(waterWeatherMaps, waterWeatherSampler, i.world + float3(0.0, 0.3, 0.0));
        [branch] if (rain > 0.02) {
#if defined(QUENCH_WATER_BOUNDED)
            // The short side of the footprint is a lower bound. The actual ring normal determines the
            // projected wavelength inside waterImpactSlopes. Unresolved impacts become surface roughness.
            const float reach = 1.0 - smoothstep(0.008, 0.02, shortSide);
            [branch] if (reach > 0.0) {
                steep += waterImpactSlopes(i.rest.xy, quenchFrame.cameraPos.w, rain, rx, ry, splashes) * reach;
                splashes *= reach;
            }
            variance += 0.004 * rain * (1.0 - reach);
#else
            const float reach = quenchRippleReach(length(toCamera));
            // On open water a drop's waves are larger than on the film of a puddle.
            [branch] if (reach > 0.0) {
                float fell;
                const float pixel = length(toCamera) * quenchFrame.screen.w;
                steep += quenchRipplesAt(i.world.xz, quenchFrame.cameraPos.w, rain, pixel, fell) * (2.5 * reach);
                splashes = fell * reach;
            }
            variance += 0.004 * saturate(rain) * (1.0 - reach);
#endif
        }
    }
    // The wakes of the bodies in the water: the slope of their waves, the foam they left and the air they beat
    // into the water (churned water is smoother than the sea around it: the short waves die in it).
    float wakeFoam = 0.0;
    float wakeAir = 0.0;
    float grains = 0.0;
    float wakeCrest = 0.0;
    [branch] if (wd.trail.z > 0.0) {
        const float2 at = (i.world.xz - wd.wake.xy) * wd.wake.z + 0.5;
        const float envelope = wd.wake.z > 0.0 ? wakeEnvelope(at) : 0.0;
        // What older wakes have left beyond the map of the waves.
        float2 trail = float2(0.0, 0.0);
#if !defined(QUENCH_WATER_BOUNDED)
        const float3 far = waterTrailAt(i.world.xz);
        [branch] if (envelope < 1.0 && far.z > 0.0)
            trail = (1.0 - envelope) * far.z * trailTex.SampleLevel(trailSampler, far.xy, 0.0).rg;
#endif
        float2 churned = trail;
        float2 concentration = float2(1.0, 1.0);
        [branch] if (envelope > 0.0) {
            const float texel = wd.wake.w * wd.wake.z; // uv
            const float2 e = float2(texel, 0.0);
            const float4 left = wakeTex.SampleLevel(wakeSampler, at - e.xy, 0.0);
            const float4 right = wakeTex.SampleLevel(wakeSampler, at + e.xy, 0.0);
            const float4 down = wakeTex.SampleLevel(wakeSampler, at - e.yx, 0.0);
            const float4 up = wakeTex.SampleLevel(wakeSampler, at + e.yx, 0.0);
            // Waves finer than the pixel leave the reflection alone (they would flicker).
            const float shown = envelope * saturate(1.5 - longSide / (2.0 * wd.wake.w));
            const float2 slope = float2(right.r - left.r, up.r - down.r);
            // The sheet that shoots out from under a hull is as smooth as its bottom.
            const float sunk = -(left.r + right.r + down.r + up.r);
            const float pressed =
                saturate(min(1.7 * sunk - 0.1, 0.0) + max(1.7 * sunk - 0.3, 1.4 * length(slope) / wd.wake.w - 0.5)) *
                envelope;
            steep *= 1.0 - 0.52 * pressed;
            variance *= 1.0 - 0.58 * pressed;
            // The flow ruffles its steep sides: a sheen there, not a few blinding patches of the sun.
            variance += 0.025 * envelope * saturate(8.0 * sunk) * smoothstep(0.08, 0.40, 0.5 * length(slope) / wd.wake.w);
            const float2 froth = float2(right.b * right.b - left.b * left.b, up.b * up.b - down.b * down.b);
            steep += (slope + 0.17 * saturate(wd.foam.w) * froth) * (0.5 / wd.wake.w) * shown;
            const float4 local = wakeTex.SampleLevel(wakeSampler, at, 0.0);
            churned += envelope * local.ba;
            // A narrow lip spans only a few cells on the coarse map. Include the
            // centre sample to keep the foam on the crest, clear of the trough.
            const float relief = lerp(-0.25 * sunk, local.r, saturate(1.7 * wd.wake.w));
            concentration = wakeConcentration(relief, shown);
            wakeCrest = shown * smoothstep(0.064, 0.216, relief);
        }
        wakeFoam = churned.x * concentration.x;
        // Fine bubbles hang some decimetres under the foam: a pale veil, here denser, there thinner.
        [branch] if (churned.y > 0.01) {
            const float2 p = i.world.xz - wd.wakeTravel.xy - V.xz * (0.35 / max(V.y, 0.25));
            const float2 bent = p + 0.75 * float2(waterCurls(p * 0.7), waterCurls(p * 0.7 + 23.0));
            const float puff = 0.62 * waterCurls(bent * 0.95 + 5.0) + 0.45 * waterCurls(bent * 2.1 + 13.0);
            // Its edges billow.
            const float dense = saturate(churned.y + 1.05 * puff * churned.y * (1.0 - churned.y));
            wakeAir = saturate(wakeCloud(dense) * (1.0 + 0.20 * puff)) * concentration.y;
        }
        variance *= 1.0 - 0.5 * saturate(wakeAir);
        [branch] if (envelope > 0.0) {
            [branch] if (wd.sheet.z > 0.0) {
                const float2 behind = wd.sheetEdge.xy - i.world.xz;
                const float astern = dot(behind, wd.sheetEdge.zw), on = astern * wd.sheet.y;
                const float across = dot(behind, float2(-wd.sheetEdge.w, wd.sheetEdge.z)), rim = abs(across) * wd.sheet.x;
                [branch] if (rim < 1.0 && astern > -0.5 && on < 1.2) {
                    // They run together where the hollow closes.
                    const float narrow = 1.0 - 0.4 * saturate(on) * saturate(on);
                    const float3 sheet = waterSheet(float2(across / narrow, wd.sheet.w - astern), astern, wakeFoam,
                                                    longSide) *
                                         (wd.sheet.z * (1.0 - smoothstep(0.6, 1.2, on)) *
                                          (1.0 - smoothstep(0.80, 1.0, rim)));
                    grains = sheet.x;
                    wakeAir = max(wakeAir, 0.62 * sheet.y);
                    steep += float2(-wd.sheetEdge.w, wd.sheetEdge.z) * sheet.z;
                }
            }
        }
    }
#if !defined(QUENCH_WATER_BOUNDED)
    float surfCover = 0.0;
    // The size of a pixel for the foam before stone. Seen from a boat a pixel is many times as long as it is wide. By its
    // length all of the pattern would be finer than the pixel and the white water one smooth icing, so it counts for a
    // third. What is too fine then the jitter of the temporal filter evens out.
    const float foamSide = lerp(longSide, max(shortSide, 0.33 * longSide), stone.w);
    float2 boiled = float2(0.0, 0.0);
    // Surf on a steep shore: what the surf map holds of it, and beyond the map what lies there on average.
    [branch] if (wd.surf.x > 0.5) {
        const float3 at = waterSurfPlace(i.rest.xy);
        float2 surf = float2(0.0, 0.0);
        [branch] if (at.z > 0.0) surf = surfTex.SampleLevel(surfSampler, at.xy, 0.0).rg * at.z;
        [branch] if (at.z < 1.0 && stone.w > 0.002 && stone.z < 0.98 * QUENCH_WATER_SHORE_FAR) {
            const float2 away = waterSeaward(bedTex, bedSampler, i.world.xz, max(1.0, 0.5 * longSide));
            const float tall = waterTall * waterExposed(away);
            const float lies = waterCollar(stone, tall, i.rest.xy, quenchFrame.cameraPos.w) *
                               saturate(0.50 + 0.9 * i.open.x / (0.5 * waterTall + 0.1));
            surf += (1.0 - at.z) * lies * float2(0.85, 0.30);
        }
        // The foam of a wake opens its bubbles early: below a half of it little is white. Here half of it covers half.
        wakeFoam += pow(saturate(1.02 * surf.x - 0.02), 0.45) * wd.surf.z;
        // Where its pattern is finer than the pixel, what it covers on average.
        surfCover = saturate(0.92 * surf.x) * wd.surf.z * smoothstep(0.35, 1.2, foamSide);
        wakeCrest = max(wakeCrest, smoothstep(0.55, 0.92, surf.x)); // what has just broken closes up
        wakeAir = max(wakeAir, saturate(surf.y * wd.surf.z));
        variance *= 1.0 - 0.5 * saturate(surf.x);
        // The heaps that the white water stands in (water_vs) take the light.
        const float heaped = stone.w * smoothstep(0.15, 0.7, surf.x) * saturate(1.6 - 2.0 * foamSide);
        [branch] if (heaped > 0.01) {
            const float t = quenchFrame.cameraPos.w, e = max(0.18, foamSide);
            const float h = waterBoils(i.rest.xy, waterTall, t);
            boiled = heaped * float2(waterBoils(i.rest.xy + float2(e, 0.0), waterTall, t) - h,
                                     waterBoils(i.rest.xy + float2(0.0, e), waterTall, t) - h) / e;
        }
    }
#endif
    variance = clamp(variance, 1e-5, 0.6);
    float3 N = normalize(float3(-steep.x, 1.0, -steep.y));

    const QuenchWaterOptics medium = waterMedium(bedTex, bedSampler, i.world.xz);

    // The surface from below, for an eye in the water. Light leaves the water only within about 48.6 degrees of the
    // surface's normal (Snell's window): there the eye sees the sky and what stands over the water, bent together
    // into that cone; outside it the surface mirrors the water under it. Then the water between the surface and the
    // eye (waterVeil).
    [branch] if (wd.under.x > 0.5 && front == (wd.under.y > 0.5)) {
        const float3 inward = -N; // the normal on the eye's side
        const float cosIn = saturate(dot(inward, V));
        const float sinOut2 = 1.777 * (1.0 - cosIn * cosIn);
        float3 sunAbove = quenchFrame.sunColor.rgb * quenchFrame.sunDir.w;
        float4 visible = 1.0;
        [branch] if (wd.lens.w != 0.0) visible = waterVisibility(uv);
        sunAbove *= visible.rgb;
        [branch] if (quenchFrame.cloudShadow.w > 0.0) {
            sunAbove *= quenchCloudShadow(waterWeatherMaps, waterWeatherSampler, i.world);
        }
        const float3 skyLight = quenchFrame.skyAmbient.rgb * visible.a;
        const float3 sunWay = quenchFrame.sunDir.xyz;
        float3 window = float3(0.0, 0.0, 0.0);
        float mirrored = 1.0;
        [branch] if (sinOut2 < 1.0) {
            const float cosOut = sqrt(1.0 - sinOut2);
            mirrored = 0.02 + 0.98 * pow(1.0 - cosOut, 5.0);
            float3 out_ = refract(-V, inward, 1.333);
            out_ = normalize(float3(out_.x, abs(out_.y) + 0.02, out_.z));
            window = quenchSkyReflection(waterSkyCube, waterSkyCubeSampler, out_, sqrt(sqrt(variance))) * visible.a;
            // The sun through the waves: its disc, drawn out by the slopes the pixel does not resolve.
            const float toSun = saturate(dot(out_, sunWay));
            window += sunAbove * (40.0 * pow(toSun, 1.0 / max(variance * 0.25, 4e-4)) + 0.5 * pow(toSun, 32.0));
            // What stands over the water (a hull, a pier, a shore) from the copy of the image, bent a little.
            const float2 bentUp =
                clamp(uv + inward.xz * 0.04, quenchFrame.screen.zw, 1.0 - quenchFrame.screen.zw);
            [branch] if (waterBehindDepth(bentUp) < 2e4) {
                window = behindTex.SampleLevel(behindSampler, bentUp, 0.0).rgb;
            }
        }
        float3 down = reflect(-V, inward);
        down = normalize(float3(down.x, -abs(down.y) - 0.02, down.z));
        float3 depths = waterVeil(i.world, down, 1e4, sunAbove, skyLight, medium).added;
        // Where the mirrored line meets something in the image (the bed of a shallow, a post), the surface mirrors
        // it: lit through the water over it and seen through the water on the way down and back up.
        [branch] if (wd.effects.x > 0.5) {
            const float4 met = waterReflectScene(i.world, down, int(wd.effects.x), waterMarchDither(i.position.xy));
            [branch] if (met.a > 0.0) {
                const float deepHere = clamp(bedUnder, 0.0, 200.0);
                const float3 extinction = medium.absorption.rgb + medium.scattering.rgb;
                const WaterVeil back = waterVeil(i.world, down, deepHere / max(-down.y, 0.05), sunAbove, skyLight, medium);
                depths = lerp(depths, met.rgb * exp(-extinction * (deepHere * waterSunSlant())) * back.kept + back.added,
                              met.a);
            }
        }
        float3 seen = lerp(window, depths, mirrored);
        const WaterVeil veil = waterVeil(camera, -V, length(toCamera), sunAbove, skyLight,
                                         waterAlong(bedTex, bedSampler, camera, -V, length(toCamera)));
        seen = seen * veil.kept + veil.added;
        return float4(seen, 1.0);
    }
    // A slope that faces away from the viewer (the far side of a crest between two vertices) is turned to the edge.
    const float facing = dot(N, V);
    if (facing < 0.03) N = normalize(N + V * (0.03 - facing));
    const float NdotV = saturate(dot(N, V));

    // The unresolved waves as a roughness (GGX alpha^2 = their mean square slope), and the mean Fresnel reflectance
    // of a surface that rough (Bruneton, Neyret and Holzschuch 2010, "Real-time realistic ocean lighting using
    // seamless transitions from geometry to BRDF", their fit): a rough sea reflects much less at the horizon than a
    // mirror would.
    const float alpha = sqrt(variance);
    const float rough = sqrt(alpha);
    const float sigma = sqrt(0.5 * variance);
    const float fresnel =
        0.02 + 0.98 * pow(1.0 - NdotV, 5.0 * exp(-2.69 * sigma)) / (1.0 + 22.7 * pow(sigma, 1.5));

    // The sky's reflection. Of the waves the pixel does not resolve, the viewer sees more of the slopes that face
    // them, the more the flatter they look across the water: on average the surface leans toward the viewer (by the
    // slopes' variance times the tangent of the view's angle from the normal, at most 1.25 standard deviations),
    // and the sea shows the sky from higher up than a mirror would: darker and bluer than the horizon behind it.
    // A slope that would reflect the water itself reflects the sky above it.
    const float3 across = V - N * NdotV;
    const float lean = sigma * sigma * length(across) / max(NdotV, 1e-3);
    const float leaning = lean / sqrt(1.0 + lean * lean / (1.57 * sigma * sigma));
    const float3 seen = normalize(N + across * (leaning / max(length(across), 1e-4)));
    float3 R = reflect(-V, seen);
    R = normalize(float3(R.x, abs(R.y) + 0.02, R.z));
    // The sky lobe leans away from the horizon. For the image of a low shoreline, reflect the actual
    // line of sight about the longer waves instead. Keep some of the disturbance from rain and wakes.
    float3 imageRay = R;
#if !defined(QUENCH_WATER_BOUNDED)
    [branch] if (filterImage) {
        imageSlope = imageSlope * wavesLeft + 0.72 * (steep - windSlope);
        float3 imageNormal = normalize(float3(-imageSlope.x, 1.0, -imageSlope.y));
        // Level water far away is seen at less than that. Turned up too it would mirror one height all along.
        const float imageFacing = dot(imageNormal, V), imageLeast = clamp(V.y, 1e-3, 0.03);
        if (imageFacing < imageLeast) imageNormal = normalize(imageNormal + V * (imageLeast - imageFacing));
        // Of the waves left out here too the viewer sees more of the slopes that face them (`leaning` above). Without
        // it the crests all mirror the foot of the shore, as a bright thread.
        const float imageCos = saturate(dot(imageNormal, V));
        const float loose2 = 0.5 * kWaterImageSpread * kWaterImageSpread *
                             (variance + imageLoose * wavesLeft * wavesLeft);
        const float3 aside = V - imageNormal * imageCos;
        const float tilt = loose2 * length(aside) / max(imageCos, 1e-3);
        const float tilted = tilt / sqrt(1.0 + tilt * tilt / max(1.57 * loose2, 1e-8));
        imageRay = reflect(-V, normalize(imageNormal + aside * (tilted / max(length(aside), 1e-4))));
        imageRay.y = abs(imageRay.y);
    }
#endif
    // Directions and eye distance only for visible nearby waves. Leave the underside to Snell's window.
    [branch] if (wd.under.z < 0.0) {
        const float reach = length(toCamera);
        return (reach < 64.0 && (reach < 16.0 || fresnel > 0.03)) ? float4(imageRay, reach) : float4(0, 0, 0, 0);
    }

    // The sun on the surface, under the clouds and the scene's shadows.
    const float3 L = quenchFrame.sunDir.xyz;
    float3 sun = quenchFrame.sunColor.rgb * quenchFrame.sunDir.w;
    [branch] if (quenchFrame.cloudShadow.w > 0.0) {
        sun *= quenchCloudShadow(waterWeatherMaps, waterWeatherSampler, i.world);
    }
    float4 visible = 1.0;
    [branch] if (wd.lens.w != 0.0) visible = waterVisibility(uv);
    [branch] if (wd.lens.w > 0.0) {
        sun *= visible.rgb;
    } else if (quenchFrame.sunDir.w > 0.0 && quenchFrame.shadowParams.x > 0.0) {
        sun *= shadowFactor(waterShadowMap, waterShadowSampler, i.world, float3(0.0, 1.0, 0.0), 1);
    }
    const float3 ambient = quenchFrame.skyAmbient.rgb * visible.a;

    // What is behind the water, seen bent by the surface's slope and through the water between: the copy of the
    // image at a uv moved against the slope, by more the deeper the water is there.
    const float surfaceDepth = quenchViewDepth(i.world);
    const float behindDepth = waterBehindDepth(uv);
    float straight = max(behindDepth - surfaceDepth, 0.0);
    // The wash up a shore (waterWash). This fragment is on the mesh, which stands as high as the washes reach here
    // (i.open.y over the water's own surface); the water that is there now ends `sunk` m under it. What is behind
    // the pixel lies under `film` m of water or, where that is negative, out of it: wet from the last wash, up to
    // the line the washes reach. The wash is taken at the place of what is behind the pixel, so the water's edge
    // stays where it is on the ground when the camera moves.
    float sunk = 0.0;
    float film = 1e3;
    float over = -1e3; // the ground behind the pixel over the water's own surface (m)
    WaterWash wash;
    wash.level = 0.0;
    wash.top = 0.0;
    wash.edge = float2(0.0, 0.0);
    wash.height = float2(0.0, 0.0);
    wash.phase = float2(0.0, 0.0);
    wash.turn = float2(0.0, 0.0);
    float3 ground = i.world;
    [branch] if (i.open.y > 1e-4) {
        const float3 sight = quenchViewRay(uv);
        ground = camera + sight * (min(behindDepth, 1e5) / max(dot(sight, quenchFrame.cameraFwd.xyz), 1e-3));
        wash = waterWash(ground.xz, quenchFrame.cameraPos.w);
        sunk = i.open.y * (1.0 - wash.level);
        over = ground.y + waterShoreRelief(ground.xz) - (i.world.y - i.open.y);
        film = i.open.y * wash.level - over;
        // Of the line from the fragment to what is behind it, the part in the water.
        straight *= saturate(film / max(i.world.y - ground.y, 1e-4));
    }
    const float3 tilt = mul(quenchFrame.view, float4(N.x, 0.0, N.z, 0.0)).xyz;
    const float2 bend = float2(-tilt.x, tilt.y) * wd.lens.xy * (0.3 * min(straight, 3.0) / max(surfaceDepth, 0.05));
    float2 bentUv = clamp(uv + bend, quenchFrame.screen.zw, 1.0 - quenchFrame.screen.zw);
    float bedDepth = waterBehindDepth(bentUv);
    if (bedDepth < surfaceDepth) {
        // The bent line would show something in front of the water.
        bentUv = uv;
        bedDepth = surfaceDepth + straight;
    }
    const float3 ray = quenchViewRay(bentUv);
    float3 bed = camera + ray * (min(bedDepth, 1e5) / max(dot(ray, quenchFrame.cameraFwd.xyz), 1e-3));
    float path = distance(bed, i.world); // through the water toward the viewer (m)
    float3 behind = behindTex.SampleLevel(behindSampler, bentUv, 0.0).rgb;
#if defined(QUENCH_WATER_BOUNDED)
    // Contained water is often clear to its bed: there the line of sight bent at the surface is followed down to what
    // it meets, at Medium and High. Straight on, the eye looks across a clear pool at the foot of its far wall through
    // metres of water, where the bent line meets the floor (77 degrees from the vertical bend to 47 under the
    // surface). The line is followed through the copy of the depth (waterRefractScene)
    // and, where that loses it (off the screen, or behind a float or a ladder over the water), through the bed map.
    // It does not depend on the scene's reflection (RenderSettings::waterReflections): without the bend a clear pool
    // shows its floor and steps where they would lie with no water in it.
    // What it meets near the camera lies off the bottom of the screen, where the image holds nothing: there the bend
    // is taken only so far that what the pixel shows stays on the screen, by less the nearer the pixel is to the edge
    // (kWaterRefractGive), so that every place of the bed shows once (no second shadow of a float under the near
    // water, no streaks of the image's last rows). Behind something over the water the pixel shows the nearest part of
    // the image on the way back to its own that lies under the water. The bent line is never longer than the straight
    // one to what is behind the pixel.
    //
    // Where the frame traces rays (wd.shore.x == 2, WaterRefraction::RayTraced) none of these limits hold: floorTex
    // has, for every pixel, what a ray bent by flat water at the level meets in the scene and the light from there,
    // whether the image shows that place or not. The waves only choose which pixel's ray to read: the line bent at
    // this fragment by its own slope lands on the floor at a place F, and the pixel is taken whose flat-water ray
    // lands there too (F carried back up to the level along that ray, twice: the depth at the first place found
    // corrects the second).
    bool tracedFloor = false;
    [branch] if (floorOwn.a > 0.0) {
        const float kWaterIndex = 1.0 / 1.333;
        const float3 up = float3(0.0, 1.0, 0.0);
        float4 seen = floorOwn;
        const float3 T = refract(-V, normalize(float3(-calm.x, 1.0, -calm.y)), kWaterIndex);
        float3 sight = quenchViewRay(uv);
        [branch] if (T.y < -0.05) {
            float3 level = camera + sight * ((wd.place.x - camera.y) / sight.y);
            float3 flat = refract(sight, up, kWaterIndex);
            float2 at = uv;
            for (int k = 0; k < 2; ++k) {
                const float depth = seen.a * -flat.y; // the floor under the level (m)
                const float3 F = i.world + T * ((i.world.y - wd.place.x + depth) / -T.y);
                const float4 pc = mul(quenchFrame.viewProj, float4(F + flat * (depth / flat.y), 1.0));
                if (pc.w <= 1e-4) break;
                const float2 pu = clamp(float2(0.5 + 0.5 * pc.x / pc.w, 0.5 - 0.5 * pc.y / pc.w), quenchFrame.screen.zw,
                                        1.0 - quenchFrame.screen.zw);
                const float3 r = quenchViewRay(pu);
                const float4 there = floorTex.SampleLevel(floorSampler, pu, 0.0);
                if (there.a <= 0.0 || r.y > -1e-4) break;
                seen = there;
                sight = r;
                at = pu;
                level = camera + r * ((wd.place.x - camera.y) / r.y);
                flat = refract(r, up, kWaterIndex);
            }
            bed = level + flat * seen.a;
            path = distance(bed, i.world);
            behind = seen.rgb;
            // The short waves' blur: the spread of the place seen on the floor (the lever times the spread of their
            // slopes; across the line of sight by cos t less), as wide on the screen as that length at the level
            // under the pixel: the picture's mip level of that width. Of the whole spread 0.4 is taken, a value
            // chosen by eye: with all of it the nosings of steps under 0.3 m of water are gone from 4 m away on a
            // day of 2 m/s, which pools do not show (the short waves of a light air are steeper here than on real
            // pools).
            [branch] if (ruffled > 1e-7) {
                const float spread = 0.4 * floorLever * sqrt(ruffled);
                const float2 along = normalize(sight.xz + float2(1e-6, 0.0));
                const float4 c0 = mul(quenchFrame.viewProj, float4(level, 1.0));
                const float4 c1 = mul(quenchFrame.viewProj, float4(level + float3(along.x, 0.0, along.y) * spread, 1.0));
                const float4 c2 =
                    mul(quenchFrame.viewProj, float4(level + float3(-along.y, 0.0, along.x) * (spread * floorCosT), 1.0));
                [branch] if (min(c0.w, min(c1.w, c2.w)) > 1e-4) {
                    const float2 pixels = 0.5 * quenchFrame.screen.xy;
                    const float a = length((c1.xy / c1.w - c0.xy / c0.w) * pixels);
                    const float b = length((c2.xy / c2.w - c0.xy / c0.w) * pixels);
                    const float lod = log2(max(2.0 * sqrt(a * b), 1.0));
                    if (lod > 0.05) behind = floorTex.SampleLevel(floorSampler, at, lod).rgb;
                }
            }
            tracedFloor = true;
        }
    }
    [branch] if (!tracedFloor && wd.shore.x > 0.5 && i.open.y <= 1e-4 && behindDepth < 2e4) {
        const float3 T = refract(-V, N, 1.0 / 1.333);
        const float reach = min(path + 0.2, 16.0);
        [branch] if (T.y < -0.05 && reach > 0.05) {
            float2 hu;
            float met;
            float3 H;
            bool found = false;
            [branch] if (waterRefractScene(i.world, T, reach, 14, waterMarchDither(i.position.xy), hu, met)) {
                found = true;
            } else [branch] if (waterRefractBed(i.world, T, reach, wd.place.x - bed.y, H)) {
                const float4 hc = mul(quenchFrame.viewProj, float4(H, 1.0));
                hu = hc.w > 1e-4 ? float2(0.5 + 0.5 * hc.x / hc.w, 0.5 - 0.5 * hc.y / hc.w) : uv;
                found = true;
            }
            [branch] if (found) {
                // Where the full bend would leave the screen, the share of it that is taken falls toward the edge
                // at 1 / kWaterRefractGive of the pixels' own pace, so neighbouring pixels never swap what they show.
                const float kWaterRefractGive = 2.5;
                const float kWaterRefractRim = 0.01;
                const float2 offset = hu - uv;
                float k = 1.0;
                [unroll] for (int a = 0; a < 2; ++a) {
                    if (offset[a] > 1e-5) k = min(k, (1.0 - kWaterRefractRim - uv[a]) / (kWaterRefractGive * offset[a]));
                    else if (offset[a] < -1e-5) k = min(k, (uv[a] - kWaterRefractRim) / (kWaterRefractGive * -offset[a]));
                }
                // What the bent line meets may be hidden from the camera by something out of the water: seen low
                // across a pool from its deck, the near wall's coping hides the floor and the steps under the water
                // that the bent line reaches beyond it. The image ends there as it ends at the screen's edge, and the
                // bend is taken as it is there: toward the last place under the water on the way back from the full
                // bend (`lastUnder`, a share of the offset), at 1 / kWaterRefractGive of the pixels' own pace.
                // Stepping back to such a place in a few jumps let neighbouring pixels show different rows of the
                // image (the steps' nosings broken into dashes).
                const float onScreen = min(k * kWaterRefractGive, 1.0);
                [branch] if (!waterImageUnder(uv + onScreen * offset)) {
                    float lastUnder = 0.0, firstOut = onScreen;
                    [loop] for (int step = 1; step <= 8; ++step) {
                        const float share = onScreen * (1.0 - float(step) / 8.0);
                        if (waterImageUnder(uv + share * offset)) {
                            lastUnder = share;
                            break;
                        }
                        firstOut = share;
                    }
                    for (int halving = 0; halving < 4; ++halving) {
                        const float mid = 0.5 * (lastUnder + firstOut);
                        if (waterImageUnder(uv + mid * offset)) lastUnder = mid;
                        else firstOut = mid;
                    }
                    k = min(k, lastUnder / kWaterRefractGive);
                }
                // The share of the bend not taken keeps the small shift by the waves' slope (bentUv), so the bed
                // still wavers near the edge.
                float2 at = uv + saturate(k) * offset + (1.0 - saturate(k)) * (bentUv - uv);
                // The first place on the way back to the pixel's own that the image shows under the water.
                for (int k = 0; k < 4; ++k) {
                    const float3 r = quenchViewRay(at);
                    const float3 seen =
                        camera + r * (waterBehindDepth(at) / max(dot(r, quenchFrame.cameraFwd.xyz), 1e-3));
                    if (seen.y < wd.place.x - 0.1) break;
                    at = lerp(at, uv, 1.0 / float(4 - k));
                }
                at = clamp(at, quenchFrame.screen.zw, 1.0 - quenchFrame.screen.zw);
                // The place the image shows there is what the water is seen through and what the caustics fall on.
                const float3 shownRay = quenchViewRay(at);
                bed = camera + shownRay * (max(waterBehindDepth(at), surfaceDepth) /
                                           max(dot(shownRay, quenchFrame.cameraFwd.xyz), 1e-3));
                path = distance(bed, i.world);
                behind = behindTex.SampleLevel(behindSampler, at, 0.0).rgb;
            }
        }
    }
#endif
    const float below = max(i.world.y - sunk - bed.y, 0.0); // the bed under the surface (m)
    if (sunk > 0.0) path *= saturate(below / max(i.world.y - bed.y, 1e-4));
    const float3 extinction = medium.absorption.rgb + medium.scattering.rgb;
    // The sun's light went down to the bed along its refracted direction before it came up along the view.
    const float sunSlant = waterSunSlant();
    const float3 through = exp(-extinction * (path + below * sunSlant));
    // Under the first of a wash's water the ground is as dark as the wet ground beside it (no line between them);
    // deeper down it is what was drawn (a game draws its beds as they look under water).
    [branch] if (i.open.y > 1e-4) {
        behind *= lerp(kWaterWetGround, float3(1.0, 1.0, 1.0), saturate(film / (0.7 * i.open.y)));
    }
    // Caustics on what lies under the water (waterCaustics), by the share of its light that is the sun's.
    [branch] if (wd.effects.y > 0.0 && below > 0.03 && quenchFrame.sunDir.w > 0.0 && L.y > 0.05) {
        const float3 direct = sun * (saturate(L.y) / QUENCH_PI);
        const float sunShare = luminance(direct) / max(luminance(direct + ambient), 1e-6);
        [branch] if (sunShare > 0.02) {
            const float gathered = waterCaustics(derivativesTex, derivativesSampler, bed, below, longSide,
                                                 shares * waterBasinAt(bed.xz).shares,
                                                 wavesLeft * wd.effects.y);
            behind *= lerp(1.0, 0.92 * gathered, sunShare * saturate(below / 0.15));
        }
    }
    float3 under = behind * through;
    // The water's own colour: the light it scatters back, all of it where no bed shows (the reflectance of deep
    // water, a third of scattering / extinction, times the light that enters).
    const float3 deep = 0.33 * medium.scattering.rgb / max(extinction, 1e-6);
    float3 entering = sun * (saturate(L.y) / QUENCH_PI) + ambient;
#if !defined(QUENCH_WATER_BOUNDED)
    // Seen from high up hardly any sky is mirrored, and light that enters a level sea alike everywhere is one flat
    // colour. The face of a wave turned to the sun takes in more of it than its back, and where the wind breaks the
    // small crests the air in the water sends a little more back. Shares by eye, with the wind's patches only.
    [branch] if (wd.surface.z > 0.0) {
        const float facet = clamp(dot(N, L), 0.0, 1.6 * saturate(L.y)) - saturate(L.y);
        entering += sun * (1.4 * wd.surface.z * facet / QUENCH_PI);
        entering *= 1.0 + 0.08 * blown;
    }
#endif
    under += deep * entering * (1.0 - exp(-extinction * (path + below)));
    // The sun through a crest between it and the viewer: thin water lit from behind glows in the water's colour.
    const float crest = saturate((i.world.y - i.open.y - wd.place.x) / max(wd.waves.y, 0.05) * 1.6 + 0.15);
    const float back = pow(saturate(dot(L, -V)), 4.0) * pow(saturate(0.5 - 0.5 * dot(L, N)), 2.0);
    const float3 tint = medium.scattering.rgb / max(max(medium.scattering.r, max(medium.scattering.g, medium.scattering.b)), 1e-6);
    under += tint * exp(-medium.absorption.rgb * 1.5) * sun * (crest * back * 0.35);

    // The point and spot lights that reach this pixel's tile of the screen. On the surface: their glint and their
    // light on the foam, for the lights on its outer side (no shadows). In the water: the light it scatters toward
    // the viewer along the line to what is behind it, which also lights the foam from below. A point's light falls
    // with the square of the distance, so the
    // line is sampled at equal angles as seen from the light (Kulla and Fajardo 2012, "Importance sampling techniques
    // for path tracing in participating media"), where the samples weigh the same; the water takes its share of the
    // light on the way from the lamp (for a lamp over the water: the part of the way under the level) and on the way
    // up to the surface.
    float3 localGlint = float3(0.0, 0.0, 0.0);
    float3 localLit = float3(0.0, 0.0, 0.0);
    const int lights = int(waterLights.count.x);
    [branch] if (lights > 0) {
        float3 glow = float3(0.0, 0.0, 0.0);
        const float3 into = (bed - i.world) / max(path, 1e-4);
        const uint3 lightTile = waterLightTile(uv);
        for (int k = 0; k < lights; ++k) {
            if (!waterLightInTile(lightTile, k)) continue;
            const LocalLight light = waterLights.lights[k];
            const int type = int(light.color.w);
            if (type != 1 && type != 2) continue;
            const float3 toLight = light.positionRange.xyz - i.world;
            const float range = light.positionRange.w;
            const float d2 = max(dot(toLight, toLight), 1e-4);
            const float facingLight = dot(N, toLight) * rsqrt(d2);
            [branch] if (facingLight > 0.0 && d2 < range * range) {
                const float3 Ll = toLight * rsqrt(d2);
                const float nl = saturate(facingLight);
                const float3 Hl = normalize(Ll + V);
                const float3 arrives = light.color.rgb * (waterLightWindow(light, toLight, d2) / d2);
                const float f = 0.02 + 0.98 * pow(1.0 - saturate(dot(V, Hl)), 5.0);
                // A lamp that shows as its image (cone.w) has its glint below, as bright as the lamp glows.
                if (light.cone.w <= 0.0)
                    localGlint += arrives * (ggxSpec(saturate(dot(N, Hl)), max(NdotV, 1e-3), nl, rough) * nl * f);
                // The foam's light is wrapped as the sun's (0.25 + 0.75 cos); the wrapped part fades out toward the
                // surface's plane, so that a lamp passing under that plane leaves no step.
                localLit += arrives * ((0.25 * saturate(nl * 8.0) + 0.75 * nl) / QUENCH_PI);
            }
            // The part of the line inside the light's range.
            const float along = dot(toLight, into);
            const float h2 = max(d2 - along * along, 0.0);
            [branch] if (h2 < range * range) {
                const float half = sqrt(range * range - h2);
                const float t0 = max(along - half, 0.0), t1 = min(along + half, path);
                [branch] if (t1 > t0) {
                    const float h = max(sqrt(h2), max(kWaterGlowNear, light.cone.z));
                    const float a0 = atan((t0 - along) / h), a1 = atan((t1 - along) / h);
                    float3 sum = float3(0.0, 0.0, 0.0);
                    for (int s = 0; s < kWaterGlowSteps; ++s) {
                        const float t = along + h * tan(lerp(a0, a1, (float(s) + 0.5) / float(kWaterGlowSteps)));
                        const float3 at = i.world + into * t;
                        const float3 d = light.positionRange.xyz - at;
                        const float dd = max(dot(d, d), 1e-4);
                        // The share of the way from the lamp that is in the water, with the surface level where the
                        // line enters it: all of it for a lamp under that level, else the part under it. (The
                        // water's rest level instead cut the glow into steps along the waves' level lines wherever
                        // a lamp rode over that level under a crest.)
                        const float sunk = max(i.world.y - at.y, kWaterGlowSunk);
                        const float wet = sunk / max(d.y, sunk);
                        sum += exp(-extinction * (sqrt(dd) * wet + t)) * waterLightWindow(light, d, dd);
                    }
                    glow += light.color.rgb * sum * ((a1 - a0) / (h * float(kWaterGlowSteps)));
                }
            }
        }
        const float3 upwelling = glow * medium.scattering.rgb * kWaterGlowPhase;
        under += upwelling;
        // Foam over water that glows is lit from below: about half of that light comes through it.
        localLit += 0.5 * upwelling;
    }

    // Only the fallback sky is occluded. A resolved reflection already contains the hull or pier.
    float3 sky = quenchSkyReflection(waterSkyCube, waterSkyCubeSampler, R, rough) * visible.a;
    // A transient column of light, too narrow and short-lived for the sky cube.
    // The resolved slopes break up its image and the missing slopes broaden it.
    [branch] if (quenchFrame.lightning.w > 0.0 && quenchFrame.lightningColor.w != 0.0) {
        const float3 strike = quenchFrame.lightning.xyz;
        const float2 axis = strike.xz / max(0.01, length(strike.xz));
        const float azimuth = dot(R.xz, float2(-axis.y, axis.x));
        const float excess = max(0.0, R.y - strike.y);
        // A flash that stays in the cloud is a wide glow without a column.
        const bool within = quenchFrame.lightningColor.w < 0.0;
        const float spread = (within ? 0.22 : 0.038) + 0.56 * sigma;
        const float glint = exp(-(azimuth * azimuth + excess * excess * 0.074) / (spread * spread));
        sky += quenchFrame.lightningColor.rgb * (quenchFrame.lightning.w * glint *
                                                saturate(dot(R.xz, axis)) * (within ? 1.2 : 1.34 / spread));
    }
    float mirrorMet = 1e9, mirrorShown = 0.0;
    // What stands over the water is mirrored in it: where the reflected ray meets something drawn before the water.
    // Not where the water reflects next to nothing (seen from steeply above).
#if defined(QUENCH_WATER_BOUNDED)
    // One ray a pixel shows the scene's image only where the water is a mirror. Where the waves a pixel does not
    // resolve spread its reflection widely, or the waves it does resolve turn the ray by much from one pixel to the
    // next (a storm's chop a few pixels long), each pixel's ray meets a palm or misses it by chance and the image
    // breaks into a grain all over the water: there the water shows the sky's light, which is filtered by the
    // roughness, as water that rough does. The slopes' spread is their variance; the turn from pixel to pixel adds
    // to it.
    const float2 turn = fwidth(steep);
    const float mirrorLike = 1.0 - smoothstep(0.03, 0.10, variance + dot(turn, turn));
#else
    const float mirrorLike = 1.0;
#endif
    const float3 environment = sky;
    float4 traced = float4(0, 0, 0, 0);
    float weight = 0.0;
    [branch] if (wd.under.z > 0.0) {
        traced = waterMirror.Load(int3(int2(i.position.xy), 0));
        if (traced.a > 0.0)
            weight = 1.0 - smoothstep(44.0, 64.0, max(length(toCamera), traced.a));
    }
    [branch] if (weight < 1.0 && wd.effects.x > 0.5 && fresnel > 0.03 && mirrorLike > 0.0) {
        // A short basin has an edge and several thin reflectors in almost every march. A smoothly varying
        // start avoids a per-pixel salt-and-pepper mask through every reflected palm or chair leg.
#if defined(QUENCH_WATER_BOUNDED)
        const float dither = lerp(0.4, 0.6, valueNoise(i.rest.xy * 1.7));
#else
        const float dither = filterImage ? lerp(0.4, 0.6, valueNoise(i.rest.xy * 1.7)) : waterMarchDither(i.position.xy);
#endif
        float4 mirrored;
#if !defined(QUENCH_WATER_BOUNDED)
        [branch] if (filterImage) {
            const float loose = kWaterImageSpread * sqrt(variance + imageLoose * wavesLeft * wavesLeft);
            mirrored = waterReflectBank(i.world, imageRay, int(wd.effects.x), dither, loose, mirrorMet);
        } else
#endif
            mirrored = waterReflectScene(i.world, imageRay, int(wd.effects.x), dither, 0.0, mirrorMet);
        mirrorShown = mirrored.a * mirrorLike;
        sky = lerp(sky, mirrored.rgb, mirrorShown);
    }
    if (weight > 0.0) {
        sky = lerp(sky, traced.rgb, weight * mirrorLike);
        mirrorShown = lerp(mirrorShown, mirrorLike, weight);
        mirrorMet = traced.a;
    }
    // The lamps that show as their image (LightDesc::highlightRange): the glint of a sphere that glows as the lamp
    // does, as far as the image's range, over the roughness of the waves the pixel does not resolve (the
    // representative point of quenchLampHighlight). What the mirrored ray met nearer than a lamp hides the lamp.
    [branch] if (waterLights.images.x + waterLights.images.y + waterLights.images.z > 0.0) {
        const uint3 imageSet =
            uint3(uint(waterLights.images.x), uint(waterLights.images.y), uint(waterLights.images.z));
        const float3 mirror = reflect(-V, N);
        const float lobe = max(alpha, 0.002);
        const float imageCos = cos(min(2.0 * atan(8.0 * lobe) + 0.1, 3.0));
        const float imageFade = 1.0 / max(0.25 * (1.0 - imageCos), 1e-4);
        for (int k = 0; k < lights; ++k) {
            if (!waterLightInTile(imageSet, k)) continue;
            const LocalLight light = waterLights.lights[k];
            const float3 d = light.positionRange.xyz - i.world;
            const float d2 = max(dot(d, d), 1e-4);
            const float toward = dot(d, mirror) * rsqrt(d2);
            if (toward <= imageCos || d2 >= light.cone.w * light.cone.w) continue;
            const float h = d2 / (light.cone.w * light.cone.w);
            const float far = saturate(1.0 - h * h);
            float show = far * far * saturate((toward - imageCos) * imageFade);
            if (int(light.color.w) == 2) {
                const float t = saturate((dot(-d * rsqrt(d2), light.direction.xyz) - light.direction.w) * light.cone.x);
                show *= t * t;
            }
            if (mirrorMet * mirrorMet < 0.81 * d2) show *= 1.0 - mirrorShown;
            const float3 toRay = dot(d, mirror) * mirror - d;
            const float3 nearest = d + toRay * saturate(light.cone.z * rsqrt(max(dot(toRay, toRay), 1e-8)));
            const float3 Ll = normalize(nearest);
            const float nl = saturate(dot(N, Ll));
            if (nl <= 0.0 || show <= 0.0) continue;
            const float3 Hl = normalize(Ll + V);
            const float keep = lobe / min(lobe + 0.5 * light.cone.z * rsqrt(d2), 1.0);
            const float f = 0.02 + 0.98 * pow(1.0 - saturate(dot(V, Hl)), 5.0);
            localGlint += light.image.rgb * (show * keep * keep / d2) *
                          (ggxSpec(saturate(dot(N, Hl)), max(NdotV, 1e-3), nl, rough) * nl * f);
        }
    }
    const float3 H = normalize(L + V);
    const float NdotL = saturate(dot(N, L));
    const float glintF = 0.02 + 0.98 * pow(1.0 - saturate(dot(V, H)), 5.0);
    const float3 glint =
        sun * (ggxSpec(saturate(dot(N, H)), max(NdotV, 1e-3), NdotL, rough) * NdotL * glintF) + localGlint;

    // Submerged streams scatter light before the surface reflects the sky.
    // Use the same bent sightline and opaque depth as the visible rotors.
    [branch] if (wd.wakeTravel.z > 0.0 && wd.foam.w > 0.0 && below > 0.01 && surfaceDepth < wd.wakeTravel.w) {
        const float3 entry = camera + ray * (surfaceDepth / max(dot(ray, quenchFrame.cameraFwd.xyz), 1e-3));
        for (int j = 0; j < int(wd.wakeTravel.z); ++j) {
            const float4 hub = wd.jetStart[j];
            const float4 flow = wd.jetFlow[j];
            const float3 origin = hub.xyz - entry;
            // Keep the first bubbles at shaft depth, then bring them up to the boil.
            const float3 span = float3(flow.x, max(0.0, -origin.y - 0.18 * hub.w), flow.y);
            const float3 across = span - ray * dot(ray, span);
            const float t = saturate(-dot(origin, across) / max(dot(across, across), 1e-5));
            const float3 axis = origin + span * t;
            const float along = dot(axis, ray);
            const float travel = clamp(along, 0.0, path);
            const float3 radial = ray * travel - axis;
            const float width = hub.w * (0.49 + 0.58 * t);
            const float r2 = dot(radial, radial) / (width * width);
            [branch] if (r2 < 1.0 && travel > 0.0) {
                // Advect grain along the shaft in its own frame so turning the
                // drive does not swing a time-dependent offset across the plume.
                const float2 dir = normalize(flow.xy);
                const float2 p = (ray.xz * travel - origin.xz) / hub.w;
                const float2 q = float2(dot(p, dir) - quenchFrame.cameraPos.w * 5.5,
                                        dot(p, float2(-dir.y, dir.x)) + float(j) * 7.3);
                const float eddy = valueNoise(q * 2.3) + 0.57 * valueNoise(q * 10.5);
                const float seen = smoothstep(-width, width, path - along);
                const float air = saturate((1.0 - r2) * (0.12 + eddy) * flow.z) * seen;
                const float3 scattered = (0.48 * tint + 0.42) * wd.foam.rgb * (entering + localLit);
                under = lerp(under, scattered * exp(-extinction * travel), 0.52 * air * (1.0 - 0.62 * t));
            }
        }
    }
    const float3 lit = sun * ((0.25 + 0.75 * NdotL) / QUENCH_PI) + ambient + localLit;
    [branch] if (wd.foam.w > 0.0 && wakeAir > 0.01)
        under = wakeScatter(under, medium.absorption.rgb, wd.foam.rgb * lit, wakeAir, V.y);
    float3 color = lerp(under, sky, saturate(fresnel)) + glint;

    // The foam: where the surface is, or lately was, folded (the mark), broken up by bubbles that travel with the
    // water; where the pixel no longer resolves the waves that break, the share of the sea they whiten on average.
    const float amount = wd.foam.w;
    const float caps = amount * wd.optics.scattering.w * (1.0 + 0.31 * squall);
    const float compression = -mark * min(caps, 4.0);
    float broken = saturate((kWaterFoamStart + compression) / (kWaterFoamStart - kWaterFoamFull));
#if !defined(QUENCH_WATER_BOUNDED)
    // Against steep stone the waves do not spill, they stand up and strike: its white water is the surf's.
    [branch] if (stone.w > 0.0) broken *= 1.0 - stone.w * exp(-max(stone.z, 0.0) / (2.0 + 2.5 * waterTall));
#endif
    float gale = 0.0;
#if !defined(QUENCH_WATER_BOUNDED)
    [branch] if (wd.effects.w > 0.5 && wd.waves.z > 0.0)
        // A sea of short waves alone, on a lake or in the lee of a coast, keeps the foam of the marks.
        gale = smoothstep(13.5, 19.0, quenchFrame.windSpeed.x * quenchWindProfile(10.0, quenchFrame.windSpeed.y)) *
               saturate(4.0 * caps) * smoothstep(0.5, 1.5, wd.waves.y);
#endif
    float surf = 0.0;
    [branch] if (wd.shore.w > 0.5 && amount > 0.0) {
        surf = waterSurf(bedUnder, i.world.xz, quenchFrame.cameraPos.w, i.open.x) * min(amount, 1.5);
#if !defined(QUENCH_WATER_BOUNDED)
        surf *= 1.0 - stone.w; // a steep shore has surf of its own
#endif
    }
    // White water (the foam, the rain's splashes) is lit as a rough white surface: the sun's light wrapped around
    // it, the sky's, the lamps'.
    [branch] if (amount > 0.0 &&
                 (broken > 0.0 || gale > 0.0 || hiddenShare > 0.35 || surf > 0.0 || wakeFoam > 0.01 ||
                  grains > 0.0)) {
        // Air under the surface around the foam, and in water a body has churned: the water is paler and greener
        // there.
        float aerated = saturate(broken * 1.5), relief = 1.0;
        float cover = broken > 0.0 && gale < 1.0 ? waterFoamLace(i.rest.xy, broken, longSide) : 0.0;
#if !defined(QUENCH_WATER_BOUNDED)
        [branch] if (gale > 0.0) {
            const float gain = pow(min(caps, 4.0), 0.35) * wavesLeft;
            const float3 torn = waterGaleFoam(i.rest.xy, longSide, heave * gain, lately * gain,
                                              saturate(shares[0]) * wavesLeft, N.y, quenchFrame.cameraPos.w);
            cover = lerp(cover, torn.x, gale);
            relief = lerp(1.0, torn.z, gale);
            aerated = lerp(aerated, torn.y, gale);
        }
#endif
        aerated *= 1.0 - smoothstep(0.35, 0.9, hiddenShare);
        color = lerp(color, (0.55 * tint + 0.25) * wd.foam.rgb * lit, 0.45 * aerated);
        float whitens = wd.waves.z * min(caps, 2.0);
#if !defined(QUENCH_WATER_BOUNDED)
        // Lower waves of the same length are less steep: few of them break in a lee.
        whitens *= leeHeight * leeHeight * leeHeight;
#endif
        cover = lerp(cover, whitens, smoothstep(0.35, 0.9, hiddenShare));
        // The surf's foam lies on water that the waves hardly move: its bubbles are the world's.
        [branch] if (surf > 0.0) cover = max(cover, waterFoamLace(i.world.xz * 1.4 + 3.7, surf, longSide));
        color = lerp(color, wd.foam.rgb * lit * relief, saturate(max(cover, grains * min(amount, 1.2))));
        // What a hull and its drives throw up stands over the water: it has a relief of its own.
        [branch] if (wakeFoam > 0.01) {
            const float2 p = lerp(i.world.xz, i.rest.xy, 0.33) - wd.wakeTravel.xy;
            const float body = saturate(wakeFoam * min(amount, 1.5));
            const float t = quenchFrame.cameraPos.w;
            #if defined(QUENCH_WATER_BOUNDED)
            const float foamSide = longSide;
#endif
            float4 froth = waterFroth(p, body, N.y, foamSide, t);
            const float net_ = froth.x;
            // Thin foam lies as silk: soft strands that the water shines through.
            const float2 curl = float2(valueNoise(p * 1.8 + t * 0.53), valueNoise(p * 2.1 - t * 0.46)) - 0.5;
            const float2 q = p + 0.39 * curl;
            const float wisps = valueNoise(q * 15.8 + 0.26 * t);
            const float strewn = 0.22 + 0.44 * valueNoise(q * 2.9 + 3.1) + 0.58 * wisps;
            const float clumps = body * lerp(strewn - 0.12, 0.60, smoothstep(0.18, 0.55, foamSide));
            const float film = body * (0.17 - 0.09 * body);
            // Strands gather into islands. Where they have gathered, keep the windows in the
            // bubble net open instead of filling every one again with the same fine film.
            const float weave = 0.62 - 0.38 * smoothstep(0.55, 1.0, body);
            const float silk = film + weave * waterFoamLace(q * 3.8 + 9.1, min(clumps, 0.78), foamSide);
            // Only the thickest patches hide the water. Leave gaps even in a freshly broken sheet.
            const float net = froth.x * lerp(0.32, 0.86, smoothstep(0.30, 0.95, clumps));
            const float breaking = wakeCrest * smoothstep(0.38, 0.91, body) * smoothstep(0.46, 0.85, strewn);
            froth.x = max(silk, lerp(net, 0.98, breaking * (0.32 + 0.68 * froth.x)));
            froth.y = saturate(froth.y + breaking * (wisps - 0.46) * 0.38);
#if !defined(QUENCH_WATER_BOUNDED)
            // What the surf beats up is thick: a closed sheet with a hard rim to every window in it, and threads between
            // the windows, no silk.
            froth.x = lerp(froth.x, saturate(net_ * 0.97 + 0.16 * body * (1.0 - net_)), stone.w);
            // A thin sheet over the stone is clear, and where it ends its foam ends in shreds, not at a cut.
            froth.x = max(froth.x, surfCover * min(amount, 1.1));
            [branch] if (stone.w > 0.0) {
                // By the water that stands there, or by what the eye looks through: the bed map has no joints as narrow as
                // those of the stones, and from a low eye a deep sea is thin before a stone.
                const float deep_ = max(stone.x + i.world.y - wd.place.x, straight * max(abs(V.y), 0.35));
                froth.x *= lerp(1.0, smoothstep(0.0, 0.03 + 0.14 * strewn, deep_), stone.w);
            }
#endif
#if !defined(QUENCH_WATER_BOUNDED)
            froth.zw += boiled;
#endif
            const float3 out_ = normalize(float3(N.x - froth.z, N.y, N.z - froth.w));
            const float toSun = dot(out_, quenchFrame.sunDir.xyz);
            // Out of the sun the sky alone gives it its shape: the side of a heap that faces the glow over the
            // horizon takes that light, the other side the blue above, and the hollows lie darker.
            float3 sky = ambient;
            float open = 0.35 + 0.65 * froth.y;
            const float3 seen = float3(0.2126, 0.7152, 0.0722);
            const float dim = 1.0 - saturate(0.5 * dot(sun, seen) / max(dot(ambient, seen), 1e-5));
            [branch] if (dim > 0.0 && quenchFrame.skyCube.x > 0.0) {
                const float3 faces = normalize(float3(N.x - 1.5 * froth.z, N.y, N.z - 1.5 * froth.w));
                const float3 there = quenchSkyReflection(waterSkyCube, waterSkyCubeSampler, faces, 1.0);
                const float3 above = quenchSkyReflection(waterSkyCube, waterSkyCubeSampler, float3(0, 1, 0), 1.0);
                const float3 share = clamp(there / max(above, 1e-5), 0.45, 2.0);
                sky *= lerp(float3(1, 1, 1), lerp(dot(share, seen).xxx, share, 0.7), dim);
                open = lerp(open, froth.y * froth.y, 0.6 * dim);
            }
            const float3 white = wd.foam.rgb * (sun * ((0.18 + 0.82 * saturate(toSun)) * froth.y / QUENCH_PI) +
                                                sky * open + localLit * (0.35 + 0.65 * froth.y));
            color = lerp(color, white, froth.x);
        }
    }
    // The splashes of the rain's drops (quenchRipplesAt), whatever the foam's amount.
    color = lerp(color, wd.foam.rgb * lit, saturate(splashes));
#if !defined(QUENCH_WATER_BOUNDED)
    // A look at the field itself: over the water's own light and shade, so that the waves still show.
    [branch] if (wd.shelter.state.x > 0.0 && wd.shelter.state.w > 0.5)
        color = waterShelterPaint(lee) * (sun * ((0.1 + 0.9 * NdotL) / QUENCH_PI) + ambient);
#endif

    const float4 fog = fogAt(i.world, camera);
    color = lerp(color, fog.rgb, fog.a);
    // The water's edge on a shore: the first centimetres of depth fade in over what is behind. Over stone they are fewer: on
    // the gentle side of a boulder the white water there lay as a wide veil.
#if defined(QUENCH_WATER_BOUNDED)
    const float edge = saturate(straight * 12.0);
#else
    const float edge = saturate(straight * lerp(12.0, 50.0, stone.w));
#endif
    float3 shore = behindTex.SampleLevel(behindSampler, uv, 0.0).rgb;
    // What the washes leave wet: the ground between the water's edge and the line they reach is darker (the water
    // in it keeps the light), the more the nearer the edge, and right behind a wash that drains a film of water
    // still lies on it and mirrors the sky; some of the front's foam stays behind for a moment.
    [branch] if (i.open.y > 1e-4 && edge < 1.0) {
        const float high = ground.y - (i.world.y - i.open.y); // over the water's own surface (m)
        // Wet up to the line the washes reach, damp a little higher (the mesh ends where the reach does).
        const float damp = 1.0 - smoothstep(wash.top, min(wash.top + 0.18, 1.0), high / i.open.y);
        const float out_ = max(-film, 0.0); // over the water's edge now (m)
        // The film a wash leaves behind its edge as it drains, and a little of one right at the water's edge.
        const float left = max(waterWashLeft(over, wash.phase.x, wash.height.x),
                               waterWashLeft(over, wash.phase.y, wash.height.y));
        const float sheet = damp * saturate(0.25 * saturate(1.0 - out_ / (0.3 * i.open.y)) + left);
        // The opaque pass already added airlight. Darken only the ground's transmitted
        // radiance, or the wet strip stays black through even fully opaque fog.
        const float3 transmitted = max(shore - fog.rgb * fog.a, 0.0);
        shore -= transmitted * (1.0 - kWaterWetGround) * damp;
        const float3 up = reflect(-V, float3(0.0, 1.0, 0.0));
        const float3 mirror = quenchSkyReflection(waterSkyCube, waterSkyCubeSampler,
                                                  normalize(float3(up.x, abs(up.y) + 0.02, up.z)), 0.3);
        shore = lerp(shore, lerp(mirror, fog.rgb, fog.a), min(0.02 + 0.98 * pow(1.0 - saturate(V.y), 5.0), 0.6) * sheet);
    }
    color = lerp(shore, color, edge);
    // The washes' foam, on their water and stranded at its edge. It travels with the water: up the shore behind a
    // front and back down as the wash drains (along the bed's slope, from the bed map).
    [branch] if (i.open.y > 1e-4 && amount > 0.0 && wd.shore.w > 0.5) {
        const float2 now_ =
            waterWashFoam(over, wash.edge.x, wash.phase.x, wash.height.x, ground.xz, wash.turn.x);
        const float2 last =
            waterWashFoam(over, wash.edge.y, wash.phase.y, wash.height.y, ground.xz, wash.turn.y);
        const float2 density = min(amount, 1.5) * float2(now_.x, last.x);
        [branch] if (max(density.x, density.y) > 0.01) {
            const float span = 0.6;
            const float2 fall = float2(waterBedDepth(bedTex, bedSampler, i.world.xz + float2(span, 0.0)) - bedUnder,
                                       waterBedDepth(bedTex, bedSampler, i.world.xz + float2(0.0, span)) - bedUnder) /
                                span;
            const float steepness = length(fall);
            // m along the ground for a metre of height; nothing on a flat, where the slope has no direction.
            const float2 along = -fall * (smoothstep(0.008, 0.03, steepness) / max(steepness * steepness, 0.0009));
            float cover = 0.0;
            [branch] if (density.x > 0.01) {
                const float2 at = ground.xz - along * (kWaterWashCarried * now_.y);
                cover = waterFoamLace(at * 1.9 + frac(wash.turn.x * 0.381) * 53.0, min(density.x, 0.95), longSide);
            }
            [branch] if (density.y > 0.01) {
                const float2 at = ground.xz - along * (kWaterWashCarried * last.y);
                cover = max(cover, waterFoamLace(at * 1.9 + frac(wash.turn.y * 0.381) * 53.0, min(density.y, 0.95),
                                                 longSide));
            }
            color = lerp(color, lerp(wd.foam.rgb * lit, fog.rgb, fog.a), saturate(cover));
        }
    }
    return float4(color, 1.0);
}
#endif

// ---------------------------------------------------------------- the surf map

#if defined(QUENCH_ENTRY_water_surf_fs)
#include "quench/Fullscreen.hlsli"

cbuffer WaterSurfBlock : QUENCH_UNIFORM(2) {
    WaterSurfUniforms ws;
};

Texture2DArray<float4> surfWavesTex : QUENCH_TEXTURE(0);
SamplerState surfWavesSampler : QUENCH_SAMPLER(0);
Texture2DArray<float4> surfBedTex : QUENCH_TEXTURE(1);
SamplerState surfBedSampler : QUENCH_SAMPLER(1);
Texture2DArray<float4> surfShelterTex : QUENCH_TEXTURE(2);
SamplerState surfShelterSampler : QUENCH_SAMPLER(2);
Texture2D<float4> surfLastTex : QUENCH_TEXTURE(3);
SamplerState surfLastSampler : QUENCH_SAMPLER(3);

// One step of what the sea leaves at a steep shore (WaterSurfUniforms). White water comes where a wave stands up against
// the stone and where a blow throws it, runs back off the stone as the wave falls, and lies on the sea around in
// eddies until its bubbles have gone. The sheet on the stone follows a rising wave at once and runs down slower.
float4 water_surf_fs(FullscreenOut i) : SV_Target0 {
    const float2 uv = i.position.xy * (wd.surfMap.w * wd.surfMap.z);
    const float2 xz = wd.surfMap.xy + (uv - 0.5) / wd.surfMap.z;
    const float time = ws.drift.z, dt = ws.step.z;
    const float4 shore = waterShoreAt(surfBedTex, surfBedSampler, xz);
    float4 lee = float4(1.0, 1.0, 1.0, 1.0);
    waterShoreOpen();
    [branch] if (wd.shelter.state.x > 0.0) {
        lee = waterShelterAt(surfShelterTex, surfShelterSampler, xz);
        waterShoreIn(waterShelterHeight(lee));
    }
    const bool near = shore.w > 0.002;
    float2 away = float2(0.0, 0.0);
    float tall = 0.0, high = 0.0, lies = 0.0;
    [branch] if (near) {
        away = waterSeaward(surfBedTex, surfBedSampler, xz, max(1.0, 1.5 * wd.surfMap.w));
        tall = waterTall * waterExposed(away);
        // The wave that stands here now, also over the stone that it would reach.
        const float4 shares = waterShoals(waterFeels(shore)) * lee;
        [unroll] for (int c = 0; c < QUENCH_WATER_NEAR_LAYER; ++c) {
            [branch] if (c < int(wd.place.y)) {
                const float lod = log2(max(wd.surfMap.w * wd.patches[c] * wd.place.z, 1.0));
                if (lod < wd.place.w)
                    high += surfWavesTex
                                .SampleLevel(surfWavesSampler, float3(xz * wd.patches[c] + 0.5 / wd.place.z, float(c)),
                                             lod)
                                .y *
                            shares[c];
            }
        }
        high = high * waterFaceGain(waterFaceAt(shore), high) - waterInlandLoss(shore, xz);
        lies = waterCollar(shore, tall, xz, time);
    }
    const float root = sqrt(max(tall, 0.0));
    const float big = smoothstep(1.2, 4.2, tall); // a sea whose foam does not get the time to go

    // The blows: the water they throw at the stone, what they whiten at once, and what falls back.
    float thrown = -1e3, white = 0.0;
    for (int b = 0; b < int(ws.drift.w); ++b) {
        const float2 d = xz - ws.blowAt[b].xy, out_ = ws.blowHow[b].xy;
        const float across = dot(d, out_), along = abs(dot(d, float2(-out_.y, out_.x)));
        const float half_ = ws.blowAt[b].z, age = ws.blowAt[b].w, speed = ws.blowHow[b].z;
        const float reach = 0.35 * speed;
        [branch] if (along < half_ + 2.0 + reach && abs(across) < 2.0 + reach) {
            const float flight = 0.17 * speed;
            const float torn = valueNoise(xz * 1.3 + float(b) * 7.3), clumps = valueNoise(xz * 2.9 + float(b) * 3.1);
            const float beside = 1.0 - smoothstep(0.55 * half_, half_ + 0.8, along + 1.1 * (torn - 0.5));
            const float rise = 0.5 * speed * (0.7 + 0.6 * torn);
            // It thins out towards the ends and behind the edge of a quay, in tongues.
            const float lands = beside * (1.0 - smoothstep(0.7, 1.5, across)) *
                                (1.0 - smoothstep(0.1, 1.0, (1.6 * (clumps - 0.5) - across) / (1.0 + reach)));
            thrown = max(thrown, (rise * age - 2.6 * age * age) * lands - 0.8 * (1.0 - lands));
            // What the blow beats white in front of the stone.
            const float wide = 0.5 + 0.10 * speed + 0.9 * min(age, 0.6) * sqrt(speed);
            white = max(white, beside * exp(-across * across / (wide * wide)) * saturate(1.25 - age / 0.55) *
                                   saturate(0.55 + 0.35 * ws.blowHow[b].w));
            // And the drops that come down, in clumps, some time after.
            const float fell = age / max(flight, 0.1), far = 0.6 + 0.16 * speed * min(age, flight);
            const float off = (across - 0.07 * speed * age) / far;
            const float sides = 1.0 - smoothstep(half_, half_ + far, along);
            white = max(white, sides * exp(-off * off) * smoothstep(0.55, 0.8, fell) *
                                   (1.0 - smoothstep(1.2, 1.5, fell)) *
                                   smoothstep(0.30, 0.75, clumps) * saturate(0.35 + 0.3 * ws.blowHow[b].w));
        }
    }
    // It breaks up in clumps, which the water then draws out: in a high sea into broad ones, with dark water between.
    const float clumped = 0.60 * valueNoise(xz * 0.72 + float2(0.19 * time, 0.31 * time)) +
                          0.40 * valueNoise(xz * 1.9 - float2(0.43 * time, 0.27 * time));
    const float heaps = 0.65 * valueNoise(xz * 0.17 + float2(0.07 * time, 5.3)) +
                        0.35 * valueNoise(xz * 0.37 - float2(2.9, 0.11 * time));
    const float from_ = max(shore.z, 0.0) / (0.8 + 1.6 * tall); // how far off the stone, in waves
    lies *= smoothstep(0.16, 0.66, clumped) *
            lerp(1.0, smoothstep(0.22, 0.68, heaps), smoothstep(0.4, 1.8, from_) * smoothstep(0.3, 1.2, tall));
    white *= smoothstep(0.05, 0.55, clumped) * smoothstep(-6.5, -2.0, shore.z + 3.0 * (clumped - 0.5));

    // How the foam goes: with the wind, back off the stone while the sheet on it runs down and slowly on to the open, along
    // the shore where the sea runs aslant to it, and round in eddies.
    const float4 was = surfLastTex.SampleLevel(surfLastSampler, uv + ws.step.xy, 0.0);
    float2 flow = ws.drift.xy;
    [branch] if (near) {
        const float off = max(shore.z, 0.0);
        const float drains = saturate((was.b - high) / (0.25 * tall + 0.05));
        flow += away * (root * lerp(0.10, 1.15, drains) * exp(-off / (2.0 * tall + 1.2)) * shore.w +
                        0.16 * root * exp(-off / (9.0 * tall + 4.0)));
        const float2 beside = float2(-away.y, away.x);
        flow += beside * (0.45 * root * dot(beside, wd.basin.yz) * exp(-off / (4.0 * tall + 3.0)) * shore.w);
        const float2 e = float2(0.9, 0.0), p = xz + float2(0.11, -0.07) * time;
        const float2 curl = float2(valueNoise((p + e.yx) * 0.23) - valueNoise((p - e.yx) * 0.23),
                                   valueNoise((p - e.xy) * 0.23) - valueNoise((p + e.xy) * 0.23));
        flow += curl * (1.6 * root * exp(-off / (6.0 * tall + 4.0)));
    }
    const float2 from = uv + ws.step.xy - flow * (dt * wd.surfMap.z);
    const bool known = ws.step.w > 0.5 && all(from > 0.0) && all(from < 1.0);
    float2 foam = float2(0.8, 0.22) * lies;
    float sheet = high, wet = near ? 0.75 * tall + 0.1 - waterInlandLoss(shore, xz) : 0.0;
    [branch] if (known) {
        foam = surfLastTex.SampleLevel(surfLastSampler, from, 0.0).rg *
               float2(pow(ws.keep.x, 1.0 - 0.35 * big), ws.keep.y);
        // A thick head of it falls together at once, the last lace lies for long.
        foam.x -= lerp(0.60, 0.42, big) * dt * max(foam.x - lerp(0.26, 0.40, big), 0.0);
        sheet = was.b;
        wet = was.a;
    }
    // The foam comes with the crest, and the more the faster it climbs over what still runs down.
    const float risen = max(high - sheet, 0.0) / max(dt, 1e-3);
    float comes = lies * clamp(lerp(0.42, 0.95, big) + lerp(1.0, 0.45, big) * high / (0.5 * tall + 0.08) +
                                         0.40 * risen / (0.4 + 1.6 * root),
                                     0.0, 1.15);
    // What runs down bared stone has no depth to keep its bubbles: it is clear within half a second, and white only
    // where a blow lands on it.
    const float bared = near ? smoothstep(0.02, 0.30, -shore.x - high) : 0.0;
    foam.x *= 1.0 - saturate(dt * 4.5) * bared;
    comes *= 1.0 - bared;
    foam.x = max(foam.x, max(comes, white));
    foam.y = max(foam.y, max(0.42 * comes * smoothstep(0.20, 1.5, tall), 0.50 * white));
    // What was thrown far up comes down faster than what the wave has carried there, and a steep face drains in falls for
    // two or three seconds.
    const float clings = near ? waterUpright(shore) : 0.0;
    sheet = max(max(high, thrown), sheet - dt * lerp(0.9 + 0.55 * root + 0.55 * max(sheet - high - 0.5 * tall, 0.0),
                                                     0.10 + 0.14 * root + 0.45 * max(sheet - high - 1.1 * tall, 0.0), clings));
    wet = max(wet * (1.0 - dt * ws.keep.z), sheet + 0.05 * tall);
    [branch] if (!near) {
        sheet = 0.0;
        wet = 0.0;
    }
    return float4(foam, sheet, wet);
}
#endif

// ---------------------------------------------------------------- the surface's own motion

#if defined(QUENCH_ENTRY_water_motion_fs)
#include "quench/Fullscreen.hlsli"

Texture2D<float> motionDepthTex : QUENCH_TEXTURE(0);
SamplerState motionDepthSampler : QUENCH_SAMPLER(0);
Texture2D<float> motionBehindTex : QUENCH_TEXTURE(1);
SamplerState motionBehindSampler : QUENCH_SAMPLER(1);
Texture2DArray<float4> motionWavesTex : QUENCH_TEXTURE(2);
SamplerState motionWavesSampler : QUENCH_SAMPLER(2);
Texture2DArray<float4> motionBeforeTex : QUENCH_TEXTURE(3);
SamplerState motionBeforeSampler : QUENCH_SAMPLER(3);
Texture2DArray<float4> motionBedTex : QUENCH_TEXTURE(4);
SamplerState motionBedSampler : QUENCH_SAMPLER(4);
Texture2DArray<float4> motionShelterTex : QUENCH_TEXTURE(5);
SamplerState motionShelterSampler : QUENCH_SAMPLER(5);

// How the water under each pixel has moved across the image since the frame before (velocity_fs has only the camera's
// motion). A wave carries its foam up and down at metres a second: taken for still, the temporal filter draws it out
// into upright strokes. The waves below a few centimetres are left out.
float4 water_motion_fs(FullscreenOut i) : SV_Target0 {
    const int3 p = int3(i.position.xy, 0);
    const float d = motionDepthTex.Load(p);
    if (d <= motionBehindTex.Load(p) * 1.00001) discard; // no water in front there; reversed depth
    const float4 seen = mul(quenchFrame.invViewProj, float4(i.uv.x * 2.0 - 1.0, 1.0 - i.uv.y * 2.0, d, 1.0));
    const float3 P = seen.xyz / seen.w;
    const float off = distance(P, quenchFrame.cameraPos.xyz);
    if (off > wd.lens.w) discard; // less than a part of a pixel there

    float4 shares = float4(1.0, 1.0, 1.0, 1.0);
    float3 face = float3(1.0, 1.0, 1.0);
    waterShoreOpen();
    [branch] if (wd.shelter.state.x > 0.0) {
        shares = waterShelterAt(motionShelterTex, motionShelterSampler, P.xz);
        waterShoreIn(waterShelterHeight(shares));
    }
    [branch] if (wd.surf.x > 0.5) {
        const float4 shore = waterShoreAt(motionBedTex, motionBedSampler, P.xz);
        shares *= waterShoals(waterFeels(shore));
        face = waterFaceAt(shore);
    } else if (wd.shore.w > 0.5) {
        shares *= waterShoals(waterBedDepth(motionBedTex, motionBedSampler, P.xz));
    }
    const int count = min(int(wd.place.y), 3);
    const float wide = max(0.3, 2.0 * off * quenchFrame.screen.w / wd.lens.y); // m, a few pixels
    float2 rest = P.xz;
    float3 now = float3(0.0, 0.0, 0.0), before = float3(0.0, 0.0, 0.0);
    [unroll] for (int step = 0; step < 3; ++step) {
        float3 moved = float3(0.0, 0.0, 0.0);
        [unroll] for (int c = 0; c < 3; ++c) {
            const float lod = log2(max(wide * wd.patches[c] * wd.place.z, 1.0));
            [branch] if (c < count && lod < wd.place.w) {
                const float3 at = float3(rest * wd.patches[c] + 0.5 / wd.place.z, float(c));
                moved += shares[c] * (step < 2 ? motionWavesTex.SampleLevel(motionWavesSampler, at, lod).xyz
                                               : motionBeforeTex.SampleLevel(motionBeforeSampler, at, lod).xyz);
            }
        }
        moved *= float3(face.y, waterFaceGain(face, moved.y), face.y);
        if (step < 2) {
            now = moved;
            if (step == 0) rest = P.xz - moved.xz;
        } else {
            before = moved;
        }
    }
    const float4 to = mul(quenchFrame.viewProjStable, float4(P, 1.0));
    const float4 from = mul(quenchFrame.prevViewProj, float4(P + before - now, 1.0));
    const float2 v = (to.xy / to.w - from.xy / from.w) * float2(0.5, -0.5);
    return float4(from.w > 1e-3 ? v : float2(0.0, 0.0), 0.0, 1.0);
}
#endif

// ---------------------------------------------------------------- the stone that the surf wets

#if defined(QUENCH_ENTRY_water_stone_fs)
#include "quench/Brdf.hlsli"
#include "quench/Clouds.hlsli"
#include "quench/Fog.hlsli"
#include "quench/Fullscreen.hlsli"
#include "quench/Shadows.hlsli"

Texture2D<float> stoneDepthTex : QUENCH_TEXTURE(0);
SamplerState stoneDepthSampler : QUENCH_SAMPLER(0);
Texture2DArray<float4> stoneBedTex : QUENCH_TEXTURE(1);
SamplerState stoneBedSampler : QUENCH_SAMPLER(1);
Texture2D<float4> stoneSurfTex : QUENCH_TEXTURE(2);
SamplerState stoneSurfSampler : QUENCH_SAMPLER(2);
Texture2DArray<float> stoneShadowMap : QUENCH_TEXTURE(3);
SamplerState stoneShadowSampler : QUENCH_SAMPLER(3);
Texture2D<float4> stoneWeatherMaps : QUENCH_TEXTURE(4);
SamplerState stoneWeatherSampler : QUENCH_SAMPLER(4);
TextureCube<float4> stoneSkyCube : QUENCH_TEXTURE(5);
SamplerState stoneSkySampler : QUENCH_SAMPLER(5);
Texture2DArray<float4> stoneShelterTex : QUENCH_TEXTURE(6);
SamplerState stoneShelterSampler : QUENCH_SAMPLER(6);
Texture2D<float4> stoneNormalTex : QUENCH_TEXTURE(7); // the prepass's, where wd.surf.x is 2
SamplerState stoneNormalSampler : QUENCH_SAMPLER(7);
Texture2DArray<float4> stoneWavesTex : QUENCH_TEXTURE(8);
SamplerState stoneWavesSampler : QUENCH_SAMPLER(8);
Texture3D<float> stoneNoiseTex : QUENCH_TEXTURE(9); // a number in every texel, 64 a side
SamplerState stoneNoiseSampler : QUENCH_SAMPLER(9);

float3 stoneAt(float2 uv) {
    const float away = wd.lens.z / max(stoneDepthTex.SampleLevel(stoneDepthSampler, uv, 0.0), 1e-7);
    const float3 sight = quenchViewRay(uv);
    return quenchFrame.cameraPos.xyz + sight * (min(away, 1e5) / max(dot(sight, quenchFrame.cameraFwd.xyz), 1e-3));
}

// Smooth noise with a cell of one. A look each: of thirty of them a pixel, out of eight hashes each, the whole pass was
// made.
float stoneNoise(float3 p) {
    const float3 i = floor(p), f = p - i;
    return stoneNoiseTex.SampleLevel(stoneNoiseSampler, (i + f * f * (3.0 - 2.0 * f) + 0.5) * (1.0 / 64.0), 0.0);
}

// The grain that a film of water follows, as a slope. What is finer than the pixel is left out, grain: what is left.
float3 stoneGrain(float3 p, float pixel, out float grain) {
    float3 slope = float3(0.0, 0.0, 0.0);
    grain = 0.0;
    [unroll] for (int k = 0; k < 2; ++k) {
        const float turns = k == 0 ? 7.0 : 23.0;
        const float seen = 1.0 - smoothstep(0.15, 0.5, pixel * turns);
        [branch] if (seen > 0.0) {
            const float3 q = p * turns + 19.0 * float(k);
            const float here = stoneNoise(q);
            slope += seen * float3(stoneNoise(q + float3(0.4, 0, 0)) - here, stoneNoise(q + float3(0, 0.4, 0)) - here,
                                   stoneNoise(q + float3(0, 0, 0.4)) - here) * (k == 0 ? 0.45 : 0.60);
            grain += 0.5 * seen;
        }
    }
    return slope;
}

// The stone of the sea's bed over the water, as the surf leaves it: dark and shining as high as it was wet, and under the
// sheet that climbs it torn white water, which is clear as soon as the wave drops away. Over the image of what has been
// drawn so far, whatever shader drew it: rgb is added, a is what stays of the image.
float4 water_stone_fs(FullscreenOut i) : SV_Target0 {
    const float2 texel = quenchFrame.screen.zw;
    const float3 P = stoneAt(i.uv);
    const float3 camera = quenchFrame.cameraPos.xyz;
    // A blow wets it higher than the waves stand, also one that the game makes in a calm.
    const float high = P.y - wd.place.x;
    if (high > 24.0 || high < -1.0 - 3.0 * wd.waves.y) discard;
    const float4 shore = waterShoreAt(stoneBedTex, stoneBedSampler, P.xz);
    if (shore.w < 0.01 || shore.z > 2.0) discard;
    waterShoreOpen();
    [branch] if (wd.shelter.state.x > 0.0)
        waterShoreIn(waterShelterHeight(waterShelterAt(stoneShelterTex, stoneShelterSampler, P.xz)));
    const float3 at = waterSurfPlace(P.xz);
    float4 left = float4(0.0, 0.0, 0.0, 0.75 * waterTall + 0.1 - waterInlandLoss(shore, P.xz));
    [branch] if (at.z > 0.0) left = lerp(left, stoneSurfTex.SampleLevel(stoneSurfSampler, at.xy, 0.0), at.z);
    // Most of a mound is dry, and here it can be left alone for three looks.
    const float off = distance(P, camera);
    if (high > left.a + 0.5 * (0.20 + 0.75 * max(left.a, 0.0)) + 0.06 + 0.10 * max(left.a, 0.0) + 0.01 * off) discard;
    // Is it the bed at all, and not a hull beside it or someone on the quay? The bed map knows how high it stands here.
    const float span = wd.bed[0].z > 0.0 ? max(0.25, 1.2 / (wd.bed[0].z * wd.surf.w)) : 2.0;
    float low = -shore.x, top = low;
    // Around it in two rings: a joint in a quay is no wider than a texel.
    static const float2 kAround[8] = {float2(1, 0),      float2(-1, 0),    float2(0, 1),       float2(0, -1),
                                      float2(1.7, 1.7),  float2(-1.7, 1.7), float2(1.7, -1.7), float2(-1.7, -1.7)};
    float2 falls = float2(0.0, 0.0); // how the ground falls away there, over the facets of its stones
    float around = 0.0;              // and how high it stands there on average
    [unroll] for (int k = 0; k < 8; ++k) {
        const float h = -waterBedDepth(stoneBedTex, stoneBedSampler, P.xz + span * kAround[k]);
        low = min(low, h);
        top = max(top, h);
        around += 0.125 * h;
        if (k < 4) falls -= kAround[k] * (h * 0.5 / span);
    }
    const float slack = 0.15 + 0.3 * span + 0.004 * off;
    if (high > top + slack || high < low - slack) discard;

    // What a pixel covers of it, from the depths around, on each axis from the side that lies nearer in depth.
    const float3 r = stoneAt(i.uv + float2(texel.x, 0)) - P, l = P - stoneAt(i.uv - float2(texel.x, 0));
    const float3 u = stoneAt(i.uv - float2(0, texel.y)) - P, d = P - stoneAt(i.uv + float2(0, texel.y));
    const float3 x = dot(r, r) < dot(l, l) ? r : l, y = dot(u, u) < dot(d, d) ? u : d;
    const float3 V = (camera - P) / max(off, 1e-3);
    const float pixel = sqrt(max(dot(x, x), dot(y, y)));
    // Its normal is the prepass's, or else the slope of the bed map: one from the depths is the same over a whole
    // triangle, and then single triangles flash like mirrors. That one knows less of the stone, and the film shines less.
    float3 N = normalize(float3(falls.x, 1.0, falls.y));
    N = normalize(N + V * max(0.05 - dot(N, V), 0.0));
    float film = 0.5, strewn = 0.0;
    [branch] if (wd.surf.x > 1.5) {
        const float3 own = stoneNormalTex.SampleLevel(stoneNormalSampler, i.uv, 0.0).xyz;
        if (dot(own, own) > 0.25) {
            N = normalize(own);
            film = 1.0;
            // Where the normals around it look every way, the pixel holds more facets than it can show. Each alone would
            // mirror another bit of the sky, and the rock glitter like crumpled foil.
            // And the water fills the finest of them.
            static const float2 kOver[8] = {float2(1.4, 0.5), float2(-0.5, 1.4), float2(-1.4, -0.5), float2(0.5, -1.4),
                                            float2(1.9, 2.7), float2(-2.7, 1.9), float2(-1.9, -2.7), float2(2.7, -1.9)};
            float3 all = N;
            [unroll] for (int k = 0; k < 8; ++k)
                all += (k < 4 ? 0.9 : 0.5) * stoneNormalTex.SampleLevel(stoneNormalSampler, i.uv + texel * kOver[k], 0.0).xyz;
            strewn = saturate(1.0 - length(all) / 6.6);
            N = normalize(lerp(N, normalize(all), smoothstep(0.005, 0.08, strewn)));
        }
    }

    // On a sheer face the film is thicker than the relief of the ground's surface is deep. That relief ends under the level
    // besides, where the prepass writes the plain mesh for the floor of the sea: a trough bared its edge as a level line.
    const float sheer = smoothstep(0.25, 0.60, 1.0 - rsqrt(1.0 + dot(falls, falls)));
    N = normalize(lerp(N, normalize(float3(falls.x, 1.0, falls.y)), sheer));
    strewn *= 1.0 - sheer;

    // The film lies over the grain of the stone, and its mirror breaks into many small ones.
    float grain;
    const float3 slope = stoneGrain(P, pixel, grain), even_ = N;
    N = normalize(N - (slope - N * dot(N, slope)));

    // The line the water reached is as uneven as the stone.
    const float broad = stoneNoise(P * 0.55 + 3.0), fine = stoneNoise(P * 2.7 + 11.0);
    const float ragged = (0.6 * broad + 0.4 * fine - 0.5) * (0.20 + 0.75 * max(left.a, 0.0));
    const float soft = 0.06 + 0.10 * max(left.a, 0.0) + pixel;
    // Below the troughs the stone keeps the look that its material has under water.
    const float bared = (1.0 - smoothstep(0.3 + 0.6 * waterTall, 1.5 + 1.5 * waterTall, -high)) *
                        (1.0 - smoothstep(0.8, 2.0, shore.z));
    const float wet = (1.0 - smoothstep(-soft, soft, high + ragged - left.a)) * shore.w * bared;
    if (wet <= 0.003) discard;
    // Under the sea there is no film on it, nor foam that runs down.
    const float sea = waterHeightOver(stoneWavesTex, stoneWavesSampler, stoneBedTex, stoneBedSampler, stoneShelterTex,
                                      stoneShelterSampler, P.xz);
    // The surface's mesh is coarser than its waves: from afar it leaves a strip of stone to be seen under their height,
    // which would stand along each crest as a dark line.
    const float bare = smoothstep(-0.10 - 0.008 * off, 0.02, high - sea);
    // The upper edge of the sheet is the more torn the longer it has run down since the wave left it there.
    const float hangs = max(left.b - sea, 0.0);
    const float torn_ = (0.6 * broad + 0.4 * fine - 0.5) * (0.30 + 0.75 * hangs);
    const float sheet = (1.0 - smoothstep(-0.05 - pixel, 0.05 + 0.25 * min(hangs, 0.5) + pixel, high + torn_ - left.b)) *
                        shore.w * bare;

    // White water on it: a torn sheet as long as the wave stands there, and then what still drains out of the joints.
    // Both run down, in two turns that take over from each other.
    float white = 0.0, thick = 1.0;
    [branch] if (bare > 0.01 && left.r > 0.02) {
        const float3 down = normalize(float3(falls.x, -dot(falls, falls) - 0.05, falls.y));
        const float turn = 0.55 * quenchFrame.cameraPos.w, seen = 1.0 - smoothstep(0.05, 0.16, pixel);
        // On a steep face it climbs as one torn body. As soon as the wave drops away from under it, the white breaks into a
        // few threads and is gone: what still runs down is clear.
        const float steep = smoothstep(0.30, 0.72, 1.0 - rsqrt(1.0 + dot(falls, falls)));
        const float left_ = smoothstep(0.0, 0.22, hangs / (0.35 + 0.30 * waterTall)), clears = steep * left_;
        const float3 drawn = float3(1.0, lerp(1.0, lerp(0.75, 0.30, clears), steep), 1.0);
        // What is finer than the pixel stands for its mean.
        const float3 shown = 1.0 - smoothstep(0.25, 0.60, pixel * float3(2.3, 6.1, 16.0));
        float torn = 0.0, web = 0.0, even = 0.0;
        [unroll] for (int j = 0; j < 2; ++j) {
            const float phase = frac(turn + 0.5 * float(j)), part = 1.0 - abs(2.0 * phase - 1.0);
            const float3 p = (P - down * (lerp(1.3, 3.2, steep) * (phase - 0.5))) * drawn +
                             float3(0.0, 0.0, 5.7 * float(j) + 3.1 * fmod(floor(turn + 0.5 * float(j)), 16.0));
            torn += part * (0.48 * shown.x * (stoneNoise(p * 2.3) - 0.5) + 0.32 * shown.y * (stoneNoise(p * 6.1 + 7.0) - 0.5));
            [branch] if (shown.z > 0.0) torn += part * 0.26 * shown.z * (stoneNoise(p * 16.0 + 3.0) - 0.5);
            even += part * part;
            // Lace: the lines along which a noise changes its side.
            [branch] if (seen > 0.0 && steep < 1.0)
                web += part * (1.0 - smoothstep(0.03, 0.15, abs(stoneNoise(p * 4.7 + 13.0) - 0.5))) *
                       (0.45 + 0.55 * stoneNoise(p * 12.0 + 3.0));
        }
        torn *= rsqrt(even); // as rough halfway between two turns as in the middle of one
        torn += 0.5;
        web = lerp(0.22, web, seen) * (1.0 - steep);
        // Lower than the stones around it: a joint.
        const float joint = smoothstep(0.03, 0.40, around - high);
        const float under = saturate((left.b - high) / (0.25 + 0.6 * max(left.b, 0.0)));
        const float body = saturate(left.r) * (0.45 + 0.55 * under) *
                               lerp(0.60 + 0.40 * saturate(N.y), 1.15 * (1.0 - clears), steep) +
                           0.30 * joint * (1.0 - steep) * (1.0 - left_);
        const float from = lerp(0.98 - 0.95 * body, 0.73 - 0.60 * body + 0.30 * clears, steep);
        const float over = lerp(1.30 - 0.90 * body, from + 0.20 + 0.15 * smoothstep(0.03, 0.20, pixel), steep);
        const float thrown = smoothstep(from, over, torn + 0.30 * web);
        // On whatever slopes it is white only where the sea still beats against it: a few torn bits higher up look like paint.
        // Only on a flat top some stays.
        const float slopes = smoothstep(0.08, 0.35, 1.0 - rsqrt(1.0 + dot(falls, falls)));
        const float beats = 1.0 - lerp(0.55, 1.0, slopes) * smoothstep(0.02, 0.22, high - sea);
        white = saturate(sheet * max(thrown, 0.55 * web * saturate(1.6 * left.r))) * lerp(0.90, 0.45, left_) * beats;
        thick = lerp(lerp(0.62, 1.10, smoothstep(0.30, 0.66, torn)), lerp(0.50, 1.06, smoothstep(from, from + 0.38, torn)), steep);
    }
    // The clear water on it runs down in folds of its own, drawn out along its way, and gathers where the rock leads it. The
    // stone shows through.
    const float leaves = sheet * smoothstep(0.02, 0.25, hangs);
    const float runs = leaves * (1.0 - white) * (1.0 - smoothstep(0.03, 0.10, pixel));
    const float3 down = normalize(float3(falls.x, -dot(falls, falls) - 0.05, falls.y));
    [branch] if (runs > 0.01) {
        const float turn = 0.62 * quenchFrame.cameraPos.w;
        const float leads = stoneNoise(P * float3(1.7, 0.22, 1.7) + 61.0);
        float3 folds = float3(0.0, 0.0, 0.0);
        [unroll] for (int j = 0; j < 2; ++j) {
            const float phase = frac(turn + 0.5 * float(j)), part = 1.0 - abs(2.0 * phase - 1.0);
            const float3 q = (P - down * (3.0 * (phase - 0.5))) * float3(5.5, 0.30, 5.5) +
                             float3(0.0, 0.0, 9.1 * float(j) + 3.7 * fmod(floor(turn + 0.5 * float(j)), 16.0));
            const float here = stoneNoise(q);
            folds += part * float3(stoneNoise(q + float3(0.4, 0, 0)) - here, 0.4 * (stoneNoise(q + float3(0, 0.4, 0)) - here),
                                   stoneNoise(q + float3(0, 0, 0.4)) - here);
        }
        // The sheet is thicker than the grain under it is deep: that would break the sun into pale dashes all over a cliff.
        N = normalize(lerp(N, even_, 0.9 * runs));
        folds *= 0.9 * runs * smoothstep(0.42, 0.80, leads);
        N = normalize(N - (folds - N * dot(N, folds)));
    }
    // White water has folds of its own. The stone's do not show through it.
    const float3 face = normalize(lerp(N, normalize(float3(falls.x, 1.0, falls.y)), 0.75));

    const float4 fog = fogAt(P, camera);
    const float3 L = quenchFrame.sunDir.xyz;
    const float NdotL = saturate(dot(N, L));
    float3 sun = quenchFrame.sunColor.rgb * quenchFrame.sunDir.w;
    [branch] if (NdotL > 0.0 || white > 0.0) {
        sun *= shadowFactor(stoneShadowMap, stoneShadowSampler, P, N, 2.0);
        [branch] if (quenchFrame.cloudShadow.w > 0.0)
            sun *= quenchCloudShadow(stoneWeatherMaps, stoneWeatherSampler, P);
    }
    const float3 ambient = quenchFrame.skyAmbient.rgb;
    // Water in the grain keeps the light in, a film on it mirrors the sky and the sun.
    const float keeps = lerp(1.0, 0.44, wet);
    const float3 R = reflect(-V, N);
    // Full shine only under the sheet: what has run off leaves damp stone. The grain that is not seen makes it duller.
    const float polish = lerp(lerp(0.68, lerp(0.50, 0.22, sheet), grain), 0.30, runs);
    const float rough = sqrt(sqrt(min(polish * polish * polish * polish + 2.5 * strewn, 1.0)));
    film *= lerp(0.40, 1.0, sheet) * (1.0 - 0.70 * smoothstep(0.005, 0.06, strewn) * (1.0 - runs));
    const float fresnel = 0.02 + 0.98 * pow(1.0 - saturate(dot(N, V)), 5.0);
    // What lies flat mirrors the sky. A face or an edge that looks along the ground mirrors stone and water, and its rim
    // must not shine like a drawn line. The bed map says how flat: the normals of a coarse mesh are bent round its
    // corners, and its faces would each have a shine of their own.
    const float lies = min(N.y, rsqrt(1.0 + dot(falls, falls)));
    const float open = lerp(lerp(0.10, 0.45, runs), 1.0, smoothstep(0.0, 0.7, R.y) * smoothstep(0.15, 0.7, lies));
    const float3 up = normalize(float3(R.x, abs(R.y) + 0.05, R.z));
    float3 shine = quenchSkyReflection(stoneSkyCube, stoneSkySampler, up, rough) * (min(fresnel, 0.34) * open * film);
    const float3 H = normalize(L + V);
    const float a2 = rough * rough * rough * rough, nh = saturate(dot(N, H)), q = nh * nh * (a2 - 1.0) + 1.0;
    // A sheer face has the normals of the bed map, and whole facets of it would flash at once as pale upright patches.
    shine += sun * ((1.0 - 0.92 * sheer) * NdotL * min(a2 / (QUENCH_PI * q * q), lerp(lerp(12.0, 4.0, smoothstep(0.005, 0.06, strewn)), 2.0, runs)) * 0.02 * film * film);
    const float3 froth =
        wd.foam.rgb * ((sun * ((0.28 + 0.74 * saturate(dot(face, L))) / QUENCH_PI) + ambient) * thick);
    const float cover = saturate(white * min(wd.foam.w, 1.2));
    const float stays = keeps * (1.0 - cover);
    float3 added = shine * (wet * bare * (1.0 - cover)) + froth * cover;
    // The image already has the air between: only the light of the stone itself is taken.
    added = added * (1.0 - fog.a) + fog.rgb * fog.a * (1.0 - stays);
    return float4(added, stays);
}
#endif

// ---------------------------------------------------------------- the water close to the camera, for the rays

// The surface is not in the structures the rays are traced through: a ray that comes down to the water ends at its
// level (RaySea.hlsli). For what stands in the waves that is not enough. In a trough the lower part of a hull lies under
// the level, and its rays looked through the water at the sea's bed. A square around the camera holds what they need to
// know of the water there: x: how high it stands over its level (m), y: the share of it that a wake's foam covers,
// z: the air that a hull and its drives have beaten into it (0..1).
#if defined(QUENCH_ENTRY_water_near_fs)
#include "quench/Fullscreen.hlsli"

Texture2DArray<float4> nearWavesTex : QUENCH_TEXTURE(0);
SamplerState nearWavesSampler : QUENCH_SAMPLER(0);
Texture2DArray<float4> nearBedTex : QUENCH_TEXTURE(1);
SamplerState nearBedSampler : QUENCH_SAMPLER(1);
Texture2D<float4> nearWakeTex : QUENCH_TEXTURE(2);
SamplerState nearWakeSampler : QUENCH_SAMPLER(2);
Texture2D<float4> nearTrailTex : QUENCH_TEXTURE(3);
SamplerState nearTrailSampler : QUENCH_SAMPLER(3);
Texture2DArray<float4> nearShelterTex : QUENCH_TEXTURE(4);
SamplerState nearShelterSampler : QUENCH_SAMPLER(4);

float4 water_near_fs(FullscreenOut i) : SV_Target0 {
    // ring: xy: the square's centre, z: its texel (m).
    const float2 xz = wd.ring.xy + (i.position.xy - 0.5 * wd.place.z) * wd.ring.z;
    float height = waterHeightOver(nearWavesTex, nearWavesSampler, nearBedTex, nearBedSampler, nearShelterTex,
                                   nearShelterSampler, xz);
    float2 churned = float2(0.0, 0.0);
    [branch] if (wd.trail.z > 0.0) {
        const float2 at = (xz - wd.wake.xy) * wd.wake.z + 0.5;
        const float envelope = wd.wake.z > 0.0 ? wakeEnvelope(at) : 0.0;
        const float3 far = waterTrailAt(xz);
        churned = (1.0 - envelope) * far.z * nearTrailTex.SampleLevel(nearTrailSampler, far.xy, 0.0).rg;
        [branch] if (envelope > 0.0) {
            // A texel here is some of the wake map's.
            const float2 a = float2(0.25, 0.25) * (wd.ring.z * wd.wake.z);
            const float2 b = float2(-a.x, a.y);
            const float4 mean = 0.25 * (nearWakeTex.SampleLevel(nearWakeSampler, at + a, 0.0) +
                                        nearWakeTex.SampleLevel(nearWakeSampler, at - a, 0.0) +
                                        nearWakeTex.SampleLevel(nearWakeSampler, at + b, 0.0) +
                                        nearWakeTex.SampleLevel(nearWakeSampler, at - b, 0.0));
            height += envelope * (mean.r + 0.14 * saturate(wd.foam.w) * mean.b * mean.b);
            churned += envelope * mean.ba * wakeConcentration(mean.r, envelope);
        }
    }
    // What waterFroth() and its silk cover on average.
    const float body = saturate(churned.x * min(wd.foam.w, 1.5));
    const float cover = lerp(0.40 * body, 0.62, smoothstep(0.40, 1.0, body));
    const float air = wd.foam.w > 0.0 ? wakeCloud(churned.y) : 0.0;
    return float4(height, cover, air, 1.0);
}
#endif

// The view from under the surface: over the image before the water is drawn, every pixel whose place on the lens (the
// near plane) is in the water takes the water between the eye and what it shows; the surface's own pixels are drawn
// over it afterwards (water_fs, from below). The lens can stand half in the water: the pixels over the waterline on
// it are left as they are.
#if defined(QUENCH_ENTRY_water_under_fs)
#include "quench/Clouds.hlsli"
#include "quench/Fullscreen.hlsli"

Texture2D<float4> underBehindTex : QUENCH_TEXTURE(0);
SamplerState underBehindSampler : QUENCH_SAMPLER(0);
Texture2D<float> underDepthTex : QUENCH_TEXTURE(1);
SamplerState underDepthSampler : QUENCH_SAMPLER(1);
Texture2DArray<float4> underDisplacementTex : QUENCH_TEXTURE(2);
SamplerState underDisplacementSampler : QUENCH_SAMPLER(2);
Texture2DArray<float4> underDerivativesTex : QUENCH_TEXTURE(3);
SamplerState underDerivativesSampler : QUENCH_SAMPLER(3);
Texture2DArray<float4> underBedTex : QUENCH_TEXTURE(4);
SamplerState underBedSampler : QUENCH_SAMPLER(4);
Texture2D<float4> underWeatherMaps : QUENCH_TEXTURE(5);
SamplerState underWeatherSampler : QUENCH_SAMPLER(5);
Texture2DArray<float4> underShelterTex : QUENCH_TEXTURE(6);
SamplerState underShelterSampler : QUENCH_SAMPLER(6);

// The surface's height (world y) over a world xz.
float waterSurfaceOver(float2 xz) {
    return wd.place.x +
           waterHeightOver(underDisplacementTex, underDisplacementSampler, underBedTex, underBedSampler, underShelterTex,
                           underShelterSampler, xz);
}

float4 water_under_fs(FullscreenOut i) : SV_Target0 {
    const float3 camera = quenchFrame.cameraPos.xyz;
    const float3 ray = quenchViewRay(i.uv);
    const float cosine = max(dot(ray, quenchFrame.cameraFwd.xyz), 1e-3);
    const float3 lens = camera + ray * (wd.lens.z / cosine);
    const float over = waterSurfaceOver(lens.xz) - lens.y; // the water over this place of the lens (m)
    if (over <= 0.0 || waterOutside(lens.xz) || waterInHull(lens)) discard;

    float3 sun = quenchFrame.sunColor.rgb * quenchFrame.sunDir.w;
    [branch] if (quenchFrame.cloudShadow.w > 0.0) {
        sun *= quenchCloudShadow(underWeatherMaps, underWeatherSampler, float3(camera.x, wd.place.x, camera.z));
    }
    const float3 ambient = quenchFrame.skyAmbient.rgb;
    const float3 L = quenchFrame.sunDir.xyz;
    const float depth = wd.lens.z / max(underDepthTex.SampleLevel(underDepthSampler, i.uv, 0.0), 1e-7);
    const float distance = min(depth, 2e4) / cosine;
    const float3 P = camera + ray * distance;
    const QuenchWaterOptics medium = waterAlong(underBedTex, underBedSampler, camera, ray, distance);
    const float3 extinction = medium.absorption.rgb + medium.scattering.rgb;
    float3 color = underBehindTex.SampleLevel(underBehindSampler, i.uv, 0.0).rgb;
    // What lies under the water was lit as in air: the water over it took its share of the sun's light on the way
    // down, and the waves gathered the rest into caustics.
    const float below = max(wd.place.x - P.y, 0.0);
    [branch] if (depth < 2e4 && below > 0.0) {
        const float3 direct = sun * (saturate(L.y) / QUENCH_PI);
        const float sunShare = luminance(direct) / max(luminance(direct + ambient), 1e-6);
        float light = 1.0;
        [branch] if (wd.effects.y > 0.0 && below > 0.03 && quenchFrame.sunDir.w > 0.0 && L.y > 0.05) {
            float4 shares = float4(1.0, 1.0, 1.0, 1.0);
            [branch] if (wd.shore.w > 0.5) shares = waterShoals(waterBedDepth(underBedTex, underBedSampler, P.xz));
            [branch] if (wd.shelter.state.x > 0.0) shares *= waterShelterAt(underShelterTex, underShelterSampler, P.xz);
            // The pixel's size at the place it shows.
            const float footprint = distance * quenchFrame.screen.w / max(wd.lens.y, 1e-6);
            const float gathered = waterCaustics(underDerivativesTex, underDerivativesSampler, P, below, footprint,
                                                 shares * waterBasinAt(P.xz).shares, wd.effects.y);
            light = lerp(1.0, 0.92 * gathered, sunShare * saturate(below / 0.15));
        }
        color *= light * exp(-extinction * (below * waterSunSlant()));
    }
    const WaterVeil veil = waterVeil(camera, ray, distance, sun, ambient, medium);
    color = color * veil.kept + veil.added;
    // The waterline on the lens: a dark rim a few pixels wide where the water's skin clings to it.
    const float pixel = wd.lens.z * quenchFrame.screen.w / max(wd.lens.y, 1e-6);
    color *= lerp(0.45, 1.0, saturate(over / (3.0 * pixel)));
    return float4(color, 1.0);
}
#endif
