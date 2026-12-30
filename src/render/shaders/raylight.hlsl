// Ray-traced reflections, indirect light, the probe grid, the screen's probes, the path tracer and the floor of a
// bounded water of quench::render::Renderer (docs/render.md, "Ray-traced lighting"). The tracing entries
// (rt_reflect_fs, rt_indirect_fs, rt_probe_trace_fs, rt_gather_fs, rt_water_fs, pt_fs in PathTrace.hlsli) use ray
// queries and are compiled by DXC (RayHit.hlsli has their bindings); the probe updates (rt_probe_data_fs,
// rt_probe_irradiance_fs, rt_probe_distance_fs), the marks for mirror rays (rt_mirror_mask_fs) and the fill between
// the panes' rays (rt_pane_fill_fs) by glslang. Each tracing entry has a _maps
// variant whose hits read normal maps (QUENCH_RT_NORMAL_MAPS), used while an instance in the top level has one: the
// tangent frame costs the path tracer a few percent even where no hit reads a map.

#include "quench/Bindings.hlsli"
#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"
#include "quench/Fullscreen.hlsli"
#include "quench/Probes.hlsli"
#include "quench/SceneUniforms.h"

#include "RayTracingUniforms.h"

// Radiance above this is clipped: a rare bright hit seen by one pixel would otherwise stay as a speck for the whole
// history of the denoiser.
static const float kMaxRayRadiance = 64.0;

float3 rtClampRadiance(float3 c) {
    const float l = max(max(c.r, c.g), c.b);
    return l > kMaxRayRadiance ? c * (kMaxRayRadiance / l) : c;
}

// The probe rays' directions: a spherical Fibonacci set turned by the frame's rotation.
float3 rtProbeRay(uint i, uint rays, float4x4 rotation) {
    const float n = float(rays);
    const float phi = 6.2831853 * frac(float(i) * 0.6180340);
    const float cosTheta = 1.0 - (2.0 * float(i) + 1.0) / n;
    const float sinTheta = sqrt(saturate(1.0 - cosTheta * cosTheta));
    return normalize(mul((float3x3)rotation, float3(cos(phi) * sinTheta, cosTheta, sin(phi) * sinTheta)));
}

// The world cell whose probe a slot holds, for a grid starting at `first`.
int3 rtProbeCell(int3 slot, int3 first) {
    const int3 c = quenchProbeCounts();
    return first + (((slot - first) % c) + c) % c;
}

// The probes of one cascade: its rows in the probe ray target (the cascades' rows follow each other).
uint rtProbesPerCascade() {
    const int3 c = quenchProbeCounts();
    return uint(c.x * c.y * c.z);
}

// A probe's state in its data texel (rt_probe_data_fs, w): the updates in a row whose rays found no surface near it
// or found it inside geometry, up to kProbeIdle, when classification leaves it out: its rays are a quarter of the set
// (every fourth) and it is not shaded with; plus 16 where this update traced only that quarter.
static const float kProbeIdle = 8.0;
static const float kProbeQuarter = 16.0;

bool rtProbeLeftOut(float state) {
    return (quenchProbeFlags() & kQuenchProbeClassification) != 0u &&
           (state >= kProbeQuarter ? state - kProbeQuarter : state) >= kProbeIdle;
}

// Probes traced in turns (RenderSettings::probeUpdatePeriod; n = rtHit.probeTurns.x of 1, 2, 4 or 8): a probe's turn
// is a sub-lattice of the grid, from its slot's bits: bit 0 the parity of x + y + z, bit 1 that of x, bit 2 that of y
// (two turns: a 3D checkerboard; eight: every other probe along each axis); its turn is those bits modulo n. The rows
// of the probe ray target are ordered by turn, so one turn's rays are one band of rows; with one turn the row is the
// slot's index. The counts are even.
uint rtProbeTurnBits(int3 slot) {
    return uint((slot.x + slot.y + slot.z) & 1) | (uint(slot.x & 1) << 1) | (uint(slot.y & 1) << 2);
}

uint rtProbeRow(int3 slot, uint turns) {
    const int3 c = quenchProbeCounts();
    if (turns <= 1u) return uint(slot.x + slot.y * c.x + slot.z * c.x * c.y);
    const int3 h = c / 2;
    const uint bits = rtProbeTurnBits(slot);
    const uint index = uint((slot.x >> 1) + (slot.y >> 1) * h.x + (slot.z >> 1) * h.x * h.y);
    const uint band = uint(c.x * c.y * c.z) / turns;
    return (bits & (turns - 1u)) * band + index * (8u / turns) + bits / turns;
}

int3 rtProbeSlotOfRow(uint row, uint turns) {
    const int3 c = quenchProbeCounts();
    if (turns <= 1u) return int3(int(row) % c.x, (int(row) / c.x) % c.y, int(row) / (c.x * c.y));
    const int3 h = c / 2;
    const uint band = uint(c.x * c.y * c.z) / turns, per = 8u / turns;
    const uint turn = row / band, i = row % band;
    const uint bits = turn + (i % per) * turns;
    const int index = int(i / per);
    const int bx = int(bits >> 1u) & 1, by = int(bits >> 2u) & 1;
    const int bz = int(bits & 1u) ^ bx ^ by;
    return int3(index % h.x, (index / h.x) % h.y, index / (h.x * h.y)) * 2 + int3(bx, by, bz);
}

#if defined(QUENCH_ENTRY_rt_reflect_maps_fs)
#define QUENCH_ENTRY_rt_reflect_fs
#define rt_reflect_fs rt_reflect_maps_fs
#endif
#if defined(QUENCH_ENTRY_rt_indirect_maps_fs)
#define QUENCH_ENTRY_rt_indirect_fs
#define rt_indirect_fs rt_indirect_maps_fs
#endif
#if defined(QUENCH_ENTRY_rt_probe_trace_maps_fs)
#define QUENCH_ENTRY_rt_probe_trace_fs
#define rt_probe_trace_fs rt_probe_trace_maps_fs
#endif
#if defined(QUENCH_ENTRY_pt_live_maps_fs)
#define QUENCH_ENTRY_pt_live_fs
#define pt_live_fs pt_live_maps_fs
#endif
#if defined(QUENCH_ENTRY_pt_live_fs)
#define PT_LIVE
#define QUENCH_ENTRY_pt_fs
#endif
#if defined(QUENCH_ENTRY_pt_maps_fs)
#define QUENCH_ENTRY_pt_fs
#define pt_fs pt_maps_fs
#endif
#if defined(QUENCH_ENTRY_rt_water_maps_fs)
#define QUENCH_ENTRY_rt_water_fs
#define rt_water_fs rt_water_maps_fs
#endif
#if defined(QUENCH_ENTRY_rt_gather_maps_fs)
#define QUENCH_ENTRY_rt_gather_fs
#define rt_gather_fs rt_gather_maps_fs
#endif
#if defined(QUENCH_ENTRY_rt_reflect_maps_fs) || defined(QUENCH_ENTRY_rt_indirect_maps_fs) ||                         \
    defined(QUENCH_ENTRY_rt_probe_trace_maps_fs) || defined(QUENCH_ENTRY_pt_maps_fs) ||                              \
    defined(QUENCH_ENTRY_pt_live_maps_fs) ||                                                                          \
    defined(QUENCH_ENTRY_rt_water_maps_fs) || defined(QUENCH_ENTRY_rt_gather_maps_fs)
#define QUENCH_RT_NORMAL_MAPS
#endif

#if defined(QUENCH_ENTRY_rt_reflect_fs) || defined(QUENCH_ENTRY_rt_indirect_fs) ||                                   \
    defined(QUENCH_ENTRY_rt_probe_trace_fs)
#define QUENCH_RT_SAMPLERS 10
#include "RayHit.hlsli"
#endif
#if defined(QUENCH_ENTRY_rt_gather_fs)
#define QUENCH_RT_SAMPLERS 13
#include "RayHit.hlsli"

#include "GatherRays.hlsli"
#endif
#if defined(QUENCH_ENTRY_rt_water_fs)
#define QUENCH_RT_SAMPLERS 7
#include "RayHit.hlsli"
#endif

#if defined(QUENCH_ENTRY_pt_fs)
#define QUENCH_RT_SAMPLERS 13
#include "PathTrace.hlsli"
#endif

#if defined(QUENCH_ENTRY_rt_mirror_mask_fs) || defined(QUENCH_ENTRY_rt_pane_fill_fs)
#include "RayCommon.hlsli"

cbuffer RayHitBlock : QUENCH_UNIFORM(1) {
    RayHitUniforms rtHit;
};
Texture2D<float> depthTex : QUENCH_TEXTURE(0); // the prepass's, or the panes'
SamplerState depthSampler : QUENCH_SAMPLER(0);
Texture2D<float4> normalTex : QUENCH_TEXTURE(1); // the normals and roughness with it
SamplerState normalSampler : QUENCH_SAMPLER(1);
Texture2D<float4> otherTex : QUENCH_TEXTURE(2); // the albedo and metallic; for panes the depth of the opaque scene
SamplerState otherSampler : QUENCH_SAMPLER(2);

struct RtMirrorMask {
    float4 light : SV_Target0;
    float depth : SV_Depth;
};
#endif

#if defined(QUENCH_ENTRY_rt_mirror_mask_fs) || defined(QUENCH_ENTRY_rt_pane_fill_fs) || defined(QUENCH_ENTRY_rt_reflect_fs)
// The pixel of its 2 x 2 that a texel of the panes' picture of half the size stands for: another one every frame, and
// in every row and column both of a pair in turns, so that no line in a mirror image falls between all the samples.
int2 rtPanePixel(int2 texel) {
    const uint k = (uint(quenchFrame.options.y) + uint(texel.x) + 2u * uint(texel.y)) & 3u;
    return min(texel * 2 + int2(k == 1u || k == 2u ? 1 : 0, k == 1u || k == 3u ? 1 : 0), int2(quenchFrame.screen.xy) - 1);
}
#endif

#if defined(QUENCH_ENTRY_rt_mirror_mask_fs) || defined(QUENCH_ENTRY_rt_reflect_fs)
// How long a history and how wide a filter a reflection takes (its alpha): by how rough the surface is, up to 0.5. Not
// by the roughness cutoff alone: with a high one the same surface would keep less of both and show its rays' grain.
float rtMirrorWeight(float roughness, float cutoff) {
    return clamp(roughness / min(cutoff, 0.5), 0.02, 1.0);
}
#endif

#if defined(QUENCH_ENTRY_rt_mirror_mask_fs)

// The pixels that get a mirror ray, drawn into the target of rt_reflect_fs before it: depth 1 lets it run there. Most
// of an image mirrors nothing, and a shader that can trace is slow to start even where it returns at once.
// Where the reflections have a history (RayHitUniforms::path.z) every other block of 2 x 2 pixels of what is not metal
// waits for the next frame: what lacquer or glass mirrors adds a few percent of light to a surface, and the history and
// the neighbours stand in for it. A GPU shades whole blocks: with single pixels left out nothing is saved. Such a pixel
// leaves the negative of the alpha it would have had.
RtMirrorMask rt_mirror_mask_fs(FullscreenOut vin) {
    RtMirrorMask o;
    o.light = float4(0.0, 0.0, 0.0, 0.0);
    o.depth = 0.0;
    int2 p = int2(vin.position.xy);
    if (rtHit.path.w > 0.5) p = rtPanePixel(p);
    const float d = depthTex.Load(int3(p, 0));
    if (d <= 0.0) return o;
    const float roughness = normalTex.Load(int3(p, 0)).w;
    const float cutoff = rtHit.params.x;
    if (roughness >= cutoff) return o;
    const float3 P = rtWorldAt(float2(p) + 0.5, d);
    if (length(quenchFrame.cameraPos.xyz - P) * quenchFrame.rayLighting.w >= 1.0) return o;
    const float4 other = otherTex.Load(int3(p, 0));
    if (rtHit.path.w > 0.5) {
        // The panes were drawn on top of the opaque scene's depth: where it is unchanged there is none.
        if (other.x >= d) return o;
    } else if (rtHit.path.z > 0.5 && other.a < 0.5 &&
               (((p.x >> 1) + (p.y >> 1) + int(quenchFrame.options.y)) & 1) != 0) {
        o.light.a = -rtMirrorWeight(roughness, cutoff);
        return o;
    }
    o.depth = 1.0;
    return o;
}
#endif

#if defined(QUENCH_ENTRY_rt_pane_fill_fs)
Texture2D<float4> halfTex : QUENCH_TEXTURE(3); // the panes' picture of half the size
SamplerState halfSampler : QUENCH_SAMPLER(3);

// The panes' mirror images at the whole size, before rt_reflect_fs. Glass mirrors a twentieth of the light where it is
// not seen at a slant, so most of that picture is as good from one ray in four: the samples around a pixel that lie on
// its pane, weighted by their distance. Where they differ by more than the eye would miss in what the glass adds (an
// edge, a line, a glint), the pixel gets a ray of its own.
RtMirrorMask rt_pane_fill_fs(FullscreenOut vin) {
    RtMirrorMask o;
    o.light = float4(0.0, 0.0, 0.0, 0.0);
    o.depth = 0.0;
    const int2 p = int2(vin.position.xy);
    const float d = depthTex.Load(int3(p, 0));
    if (d <= 0.0 || otherTex.Load(int3(p, 0)).x >= d) return o;
    const float4 normal = normalTex.Load(int3(p, 0));
    if (normal.w >= rtHit.params.x) return o;
    const float3 P = rtWorldAt(vin.position.xy, d);
    const float3 toEye = quenchFrame.cameraPos.xyz - P;
    if (length(toEye) * quenchFrame.rayLighting.w >= 1.0) return o;
    const float away = quenchViewDepth(P);
    const float slack = 0.01 * away + 0.02; // the samples lie up to three pixels off
    const int2 last = (int2(quenchFrame.screen.xy) + 1) / 2 - 1;
    float3 sum = float3(0.0, 0.0, 0.0), low = float3(1e9, 1e9, 1e9), high = float3(0.0, 0.0, 0.0);
    float weight = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y)
        [unroll] for (int x = -1; x <= 1; ++x) {
            const int2 texel = clamp((p >> 1) + int2(x, y), int2(0, 0), last);
            const float4 s = halfTex.Load(int3(texel, 0));
            if (abs(s.a - away) > slack) continue;
            const float2 off = abs(float2(rtPanePixel(texel) - p));
            const float w = max(2.5 - off.x, 0.1) * max(2.5 - off.y, 0.1);
            sum += s.rgb * w;
            weight += w;
            low = min(low, s.rgb);
            high = max(high, s.rgb);
        }
    const float facing = saturate(abs(dot(normalize(normal.xyz), normalize(toEye))));
    const float share = 0.04 + 0.96 * pow(1.0 - facing, 5.0); // Schlick's, for glass
    if (weight > 0.0 && share * luminance(high - low) * quenchFrame.options.x < 0.015)
        o.light = float4(sum / weight, away);
    else
        o.depth = 1.0;
    return o;
}
#endif

#if defined(QUENCH_ENTRY_rt_reflect_fs)
// How a mirror's picture goes on from the pixel p, whose ray starts at P and is mirrored into M, to the next one along
// `step`: how far on that ray starts, and how much its way turns. By the surface that is drawn beside p, or as a flat
// mirror where that is another one. A curved pane or a flared bow holds much of the world in a few pixels.
void rtMirrorBeside(int2 p, int2 step, float d, float3 P, float3 N, float3 M, out float3 along, out float3 turn) {
    const float3 eye = quenchFrame.cameraPos.xyz;
    const float3 level = rtWorldAt(float2(p + step) + 0.5, d);
    along = level - P;
    turn = reflect(normalize(level - eye), N) - M;
    // Two pixels apart, for the few bits of the stored normals.
    [loop] for (int side = 2; side >= -2; side -= 4) {
        const int2 q = p + step * side;
        if (any(q < 0) || any(q >= int2(quenchFrame.screen.xy))) continue;
        const float beside = rtDepth.Load(int3(q, 0));
        if (beside <= 0.0) continue;
        const float3 n = normalize(rtGbuffer.Load(int3(q, 0)).xyz);
        const float3 off = rtWorldAt(float2(q) + 0.5, beside) - P;
        if (dot(n, N) < 0.9 || abs(dot(off, N)) > 0.25 * length(off)) continue;
        along = off / float(side);
        turn = (reflect(normalize(P + off - eye), n) - M) / float(side);
        return;
    }
}

// One ray per pixel in a direction of the GGX lobe of the G-buffer's normal and roughness, for surfaces below the
// roughness cutoff: rgb the radiance it brings, a its weight in the filter (rtMirrorWeight; 0: not traced). For the
// panes of glass in front of the scene (RayHitUniforms::path.w) the depth and the normals are the panes', the ray the
// mirror's and a the pane's view depth: the blended draws take it where they draw that pane.
float4 rt_reflect_fs(FullscreenOut vin) : SV_Target0 {
    int2 p = int2(vin.position.xy);
    if (rtHit.path.w > 0.5 && rtHit.path.z > 0.5) p = rtPanePixel(p);
    const float2 centre = float2(p) + 0.5;
    const float d = rtDepth.Load(int3(p, 0));
    if (d <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
    const bool pane = rtHit.path.w > 0.5;
    const float4 g = rtGbuffer.Load(int3(p, 0));
    const float cutoff = rtHit.params.x;
    if (g.w >= cutoff) return float4(0.0, 0.0, 0.0, 0.0);
    const float3 P = rtWorldAt(centre, d);
    const float3 V = normalize(quenchFrame.cameraPos.xyz - P);
    const float3 N = normalize(g.xyz);
    uint seed = rtSeed(uint2(p), uint(quenchFrame.options.y), 0x9e37u);
    const float2 u = float2(rtRandom(seed), rtRandom(seed));
    // Lacquer and polished metal are mirrors to the eye. Their narrow lobe would only leave grain on the edges in the
    // image, more than the few frames of history they keep can take out.
    const float alpha = max(g.w * g.w * smoothstep(0.04, 0.10, g.w), 1e-5);
    const float3 M = reflect(-V, N);
    float3 R = pane ? M : reflect(-V, rtGgxVisibleNormal(N, V, alpha, u));
    if (dot(R, N) <= 0.0) R = M;
    const float3 origin = P + N * (rtHit.params.y * max(quenchViewDepth(P), 1.0));
    // The water ends the rays that come down to it.
    float way;
    const bool sea = rtSeaMet(origin, R, true, way);
    const float reach = sea ? min(rtHit.params.z, way) : rtHit.params.z;
    // A lamp that draws its own image (LightDesc::highlightRange) is not seen a second time: a ray that ends in one
    // goes on from behind it, once.
    float3 from = origin;
    // A leaf in a window far away is a pixel or two: solid leaves do there, and the rays pass a tree much sooner.
    const bool far = pane && quenchViewDepth(P) > rtHit.path.y;
    const uint seen = far ? QUENCH_RT_MASK_LIGHT : QUENCH_RT_MASK_VISIBLE;
    if (far) rtCasters = QUENCH_RT_MASK_LIGHT_CASTER;
    RtHit hit = rtTraceClosest(origin, R, reach, seen, seed);
    [branch] if (hit.hit && rtLights.images.w > 0.0) {
        const float3 at = origin + R * hit.t;
        [branch] if (all(at > rtLights.lampLow.xyz) && all(at < rtLights.lampHigh.xyz)) {
            const int lamps = int(rtLights.images.w);
            float behind = 0.0;
            for (int k = 0; k < lamps; ++k)
                if (rtInLamp(rtLights.lamps[k], at)) behind = hit.t + 2.0 * rtLights.lamps[k].w;
            [branch] if (behind > 0.0) {
                from = origin + R * behind;
                hit = rtTraceClosest(from, R, max(reach - behind, 0.0), seen, seed);
            }
        }
    }
    float3 radiance;
    [branch] if (hit.hit || sea) {
        // The ray stands for what its pixel shows of the world, and part of the lobe: the rest of it is the filter's.
        float3 alongX, alongY, turnX, turnY;
        rtMirrorBeside(p, int2(1, 0), d, P, N, M, alongX, turnX);
        rtMirrorBeside(p, int2(0, 1), d, P, N, M, alongY, turnY);
        const float t = hit.hit ? length(from - origin) + hit.t : way;
        const float3 x = alongX + turnX * t, y = alongY + turnY * t;
        const float2 lobe = 1.0 + 0.6 * alpha * t / max(float2(length(x), length(y)), 1e-5);
        const float3 at = origin + R * t;
        [branch] if (hit.hit) {
            const float2 wide = float2(length(x), length(y)) * lobe;
            rtHitFootprint = max(sqrt(wide.x * wide.y), 0.25 * max(wide.x, wide.y));
            radiance = rtShade(rtSurfaceAt(hit, from, R), -R);
        } else {
            // Those rays come down to the water at the same height, not after the same way.
            const float4 spread = float4((x.xz - R.xz * (x.y / R.y)) * lobe.x, (y.xz - R.xz * (y.y / R.y)) * lobe.y);
            float sunlit;
            radiance = rtSeaSeen(at, R, spread, int(rtLights.count.z), false, sunlit);
        }
        if (t > 40.0) radiance = rtThroughAir(radiance, at, origin);
    } else {
        radiance = rtSkyAt(R, 0.6 * g.w);
    }
    return float4(rtClampRadiance(radiance), pane ? quenchViewDepth(P) : rtMirrorWeight(g.w, cutoff));
}
#endif

#if defined(QUENCH_ENTRY_rt_water_fs)
// What lies under a water with an end, as the eye sees it through the water (docs/water.md, "Seen to the floor"):
// the line of sight of each pixel is bent at the water's level as flat water bends it (Snell's law) and followed to
// what it meets in the scene, whether the image shows that place or not (the floor behind the wall the viewer stands
// at, under a float, below the screen's edge). rgb: the light that comes back along it, before the water takes its
// share; a: the way through the water (m; 0: no water under the pixel, or nothing met). The waves' slopes move the
// place the water's draw reads (water.hlsl).
float4 rt_water_fs(FullscreenOut vin) : SV_Target0 {
    const float3 eye = quenchFrame.cameraPos.xyz;
    const float3 ray = normalize(rtWorldAt(vin.position.xy, 0.5) - eye);
    // For reflections the displaced grid supplies the direction and distance at this exact pixel.
    // Zero alpha leaves the screen-space / sky path intact, including on an empty horizon.
    [branch] if (rtHit.water.w > 0.5) {
        const float4 wave = rtGbuffer.Load(int3(int2(vin.position.xy), 0));
        if (wave.w <= 0.0) return float4(0, 0, 0, 0);
        const float3 direction = normalize(wave.xyz);
        const float3 origin = eye + ray * wave.w + direction * 0.002;
        uint state = rtSeed(uint2(vin.position.xy), uint(quenchFrame.options.y), 0x57adu);
        const RtHit mirrorHit = rtTraceClosest(origin, direction, rtHit.water.z, QUENCH_RT_MASK_VISIBLE, state);
        if (!mirrorHit.hit) return float4(0, 0, 0, 0);
        const float3 next = normalize(rtWorldAt(vin.position.xy + float2(1.0, 0.0), 0.5) - eye);
        rtHitFootprint = length(next - ray) * (wave.w + mirrorHit.t);
        const RtSurface surface = rtSurfaceAt(mirrorHit, origin, direction);
        return float4(rtClampRadiance(rtShade(surface, -direction)), max(0.001, mirrorHit.t));
    }
    const float level = rtHit.water.x;
    if (ray.y > -1e-4 || eye.y <= level) return float4(0.0, 0.0, 0.0, 0.0);
    const float reach = (level - eye.y) / ray.y;
    float3 P = eye + ray * reach;
    // A wave that stands over the level at the water's far edge shows water where the line of sight meets the level
    // beyond the edge: such a pixel takes the edge's ray (what is seen there is the wall under the waterline).
    const float kWaterRayMargin = 0.75;
    const float kWaterRayInset = 0.004;
    const float2 outside = abs(P.xz - rtHit.waterBounds.xy) - rtHit.waterBounds.zw;
    if (max(outside.x, outside.y) > kWaterRayMargin) return float4(0.0, 0.0, 0.0, 0.0);
    P.xz = clamp(P.xz, rtHit.waterBounds.xy - rtHit.waterBounds.zw + kWaterRayInset,
                 rtHit.waterBounds.xy + rtHit.waterBounds.zw - kWaterRayInset);
    // Where the scene stands in front of that place, the ray starts in open water all the same. Where the line of
    // sight meets the level under a roof within kWaterRayClear (inside a wall or under the deck behind it: a wave
    // over the level before the far wall, or the rectangle reaching under the coping), it starts at the level right
    // before what the pixel shows, if that is over the water: from inside the wall it brought back the light of the
    // stone's far side, a pale band in the water along the wall. Otherwise it starts where the line of sight meets
    // the level: behind a rail or a float that stands in the water, and by the near wall for a pixel of the near
    // coping. (A start at the foot of what the pixel shows gave every pixel of a ladder's rail the steel at its
    // waterline, and put the rays of the near coping under the deck behind the wall, whose back the pool's lamps
    // light without shadows: bright patches that the waves moved about in the water around the ladder.)
    const float kWaterRayClear = 0.5;
    uint seed = rtSeed(uint2(vin.position.xy), uint(quenchFrame.options.y), 0x51edu);
    const float d = rtDepth.Load(int3(vin.position.xy, 0));
    if (d > 0.0) {
        const float3 S = rtWorldAt(vin.position.xy, d);
        if (dot(S - eye, ray) < reach - 0.002 && S.y > level - 0.02) {
            if (S.y > level + 1.0) return float4(0.0, 0.0, 0.0, 0.0);
            const float2 back = normalize(ray.xz + float2(1e-6, 0.0)) * 0.01;
            const float3 foot = float3(S.x - back.x, level, S.z - back.y);
            const float2 past = abs(foot.xz - rtHit.waterBounds.xy) - rtHit.waterBounds.zw;
            if (max(past.x, past.y) < 0.0 &&
                rtTraceClosest(P, float3(0.0, 1.0, 0.0), kWaterRayClear, QUENCH_RT_MASK_VISIBLE, seed).hit)
                P = foot;
        }
    }
    const float3 T = refract(ray, float3(0.0, 1.0, 0.0), rtHit.water.y);
    RtHit hit = rtTraceClosest(P, T, rtHit.water.z, QUENCH_RT_MASK_VISIBLE, seed);
    // A start inside a wall (the rectangle reaches into the near wall under its coping) leaves the wall first: the
    // back of a closed mesh within kWaterRayShell is passed.
    const float kWaterRayShell = 0.5;
    float walked = 0.0;
    for (int k = 0; k < 2 && hit.hit && hit.t < kWaterRayShell && rtHitBack(hit, T); ++k) {
        P += T * (hit.t + 0.002);
        walked += hit.t + 0.002;
        hit = rtTraceClosest(P, T, rtHit.water.z, QUENCH_RT_MASK_VISIBLE, seed);
    }
    if (!hit.hit) return float4(0.0, 0.0, 0.0, 0.0);
    // As wide as the pixel where it lands: the hit's textures at the level that fits it.
    const float3 beside = normalize(rtWorldAt(vin.position.xy + float2(1.0, 0.0), 0.5) - eye);
    rtHitFootprint = length(beside - ray) * (reach + walked + hit.t);
    const float3 radiance = rtShadeUnderWater(rtSurfaceAt(hit, P, T), -T);
    return float4(rtClampRadiance(radiance), max(walked + hit.t, 1e-3));
}
#endif

#if defined(QUENCH_ENTRY_rt_indirect_fs)
// One cosine-weighted ray per pixel over the hemisphere of the G-buffer's normal: the radiance it brings, whose mean
// is the irradiance / pi the surface reflects (the hits read the probe grid for further bounces).
float4 rt_indirect_fs(FullscreenOut vin) : SV_Target0 {
    const int2 p = int2(vin.position.xy);
    const float d = rtDepth.Load(int3(p, 0));
    if (d <= 0.0) return float4(0.0, 0.0, 0.0, 1.0);
    const float3 P = rtWorldAt(vin.position.xy, d);
    const float3 N = normalize(rtGbuffer.Load(int3(p, 0)).xyz);
    uint seed = rtSeed(uint2(p), uint(quenchFrame.options.y), 0x51edu);
    const float3 dir = rtCosineDirection(N, float2(rtRandom(seed), rtRandom(seed)));
    const float3 origin = P + N * (rtHit.params.y * max(quenchViewDepth(P), 1.0));
    RtHit hit;
    const float3 radiance = rtRadiance(origin, dir, rtHit.params.z, seed, hit);
    return float4(rtClampRadiance(radiance), 1.0);
}
#endif

#if defined(QUENCH_ENTRY_rt_gather_fs)
Texture2D<float4> rtImage : QUENCH_TEXTURE(10); // the last frame's image, before its tone curve
SamplerState rtImageSampler : QUENCH_SAMPLER(10);
Texture2D<float4> rtMotion : QUENCH_TEXTURE(11);
SamplerState rtMotionSampler : QUENCH_SAMPLER(11);
Texture2D<float4> rtPlaces : QUENCH_TEXTURE(12);
SamplerState rtPlacesSampler : QUENCH_SAMPLER(12);

// The light of a place that the screen shows, from the side the ray comes from: what the last frame drew there, with
// every light on it and all the bounces before.
bool rtOnScreen(float3 at, float3 direction, out float3 light) {
    light = float3(0.0, 0.0, 0.0);
    const float4 c = mul(quenchFrame.viewProj, float4(at, 1.0));
    if (c.w <= quenchFrame.cameraFwd.w) return false;
    const float2 uv = 0.5 + float2(0.5, -0.5) * c.xy / c.w;
    if (any(uv <= 0.002) || any(uv >= 0.998)) return false;
    const int2 p = int2(uv * quenchFrame.screen.xy);
    const float d = rtDepth.Load(int3(p, 0));
    if (d <= 0.0 || abs(rtViewDepth(d) - c.w) > quenchGatherThickness(c.w)) return false;
    if (dot(rtGbuffer.Load(int3(p, 0)).xyz, direction) > 0.15) return false;
    const float2 was = uv - rtMotion.Load(int3(p, 0)).xy;
    if (any(was <= 0.002) || any(was >= 0.998)) return false;
    light = max(rtImage.SampleLevel(rtImageSampler, was, 0.0).rgb, 0.0);
    // A glint toward the eye is not light for the scene.
    light *= 6.0 / max(6.0, max(light.x, max(light.y, light.z)));
    return true;
}

// The rays of the screen's probes (quench/Gather.hlsli), QUENCH_GATHER_RAYS x QUENCH_GATHER_RAYS texels each: rgb the
// light a ray brings, a how much of the sun shines on the water that it met (0: it met something else).
float4 rt_gather_fs(FullscreenOut vin) : SV_Target0 {
    const int2 texel = int2(vin.position.xy);
    const int2 tile = texel / QUENCH_GATHER_RAYS;
    const float4 m = rtPlaces.Load(int3(tile, 0));
    if (m.x < 0.5) return float4(0.0, 0.0, 0.0, 0.0);
    const QuenchGatherPlace p = quenchGatherUnpack(tile, m);
    const float d = rtDepth.Load(int3(int2(p.pixel), 0));
    const float3 P = rtWorldAt(p.pixel, d);
    const float3 dir = rtGatherRay(tile, texel - tile * QUENCH_GATHER_RAYS, p);
    // A leaf is drawn where the wind has it and met where it rests: its rays start a little way off.
    const float3 origin =
        p.leaf ? P + dir * max(0.03, 0.002 * p.depth) : P + p.normal * rtSurfaceBias(P, p.depth);
    uint seed = rtSeed(uint2(texel), uint(quenchFrame.options.y), 0x1f83u);
    rtCasters = QUENCH_RT_MASK_LIGHT_CASTER;
    float way;
    const bool sea = rtSeaMet(origin, dir, false, way);
    const float reach = sea ? min(rtHit.gather.y, way) : rtHit.gather.y;
    const uint mask = QUENCH_RT_MASK_LIGHT | QUENCH_RT_MASK_TRANSLUCENT;
    RtHit hit = rtTraceClosest(origin, dir, reach, mask, seed);
    // A trunk in the wind is drawn beside the one the rays meet: a ray that starts inside that one passes its far wall.
    [branch] if (hit.hit && hit.t < 2.0 && rtHitBack(hit, dir)) {
        const float inside = hit.t + 0.002;
        const float3 before = hit.transmission;
        hit = rtTraceClosest(origin + dir * inside, dir, max(reach - inside, 0.0), mask, seed);
        if (any(before < 1.0)) hit.transmission = before;
        hit.t += inside;
    }
    float3 light;
    float sunlit = 0.0;
    [branch] if (hit.hit) {
        bool shown = false;
        // The last image may already show this hit through the glass.
        [branch] if (rtHit.gather.x > 0.5 && all(hit.transmission == 1.0))
            shown = rtOnScreen(origin + dir * hit.t, dir, light);
        [branch] if (!shown) {
            const float3 at = float3(rtRandom(seed), rtRandom(seed), rtRandom(seed));
            light = rtShadeDiffuse(rtSurfaceAt(hit, origin, dir), -dir, at);
        }
    } else if (sea) {
        light = rtSeaRadiance(origin + dir * way, dir, 0.35 * way, int(rtLights.count.z), sunlit);
    } else {
        light = rtSkyAt(dir, 0.45);
    }
    light *= hit.transmission;
    light *= 16.0 / max(16.0, max(light.x, max(light.y, light.z)));
    return float4(light, sunlit * luminance(hit.transmission));
}
#endif

#if defined(QUENCH_ENTRY_rt_probe_trace_fs)
// The probe rays, one texel each (x: ray, y: the cascade's rows, then the probe's row in them, rtProbeRow; drawn for
// this frame's turn): rgb the radiance, a the hit distance (-0.2 times it where the ray hit the back of a surface:
// the probe is inside geometry; the longest distance on a miss). A probe starts at its offset and a probe left out
// traces every fourth ray (its data from the last update, in the irradiance atlas; none after a restart or for a
// probe new in the grid).
float4 rt_probe_trace_fs(FullscreenOut vin) : SV_Target0 {
    const uint ray = uint(vin.position.x), row = uint(vin.position.y);
    const uint perCascade = rtProbesPerCascade();
    const int cascade = int(row / perCascade);
    const int3 slot = rtProbeSlotOfRow(row % perCascade, uint(rtHit.probeTurns.x));
    const int3 first = quenchProbeFirst(cascade);
    const int3 cell = rtProbeCell(slot, first);
    float3 origin = quenchProbePosition(cell, cascade);
    const uint flags = quenchProbeFlags();
    if (flags != 0u && rtHit.probes.w < 0.5 && all(cell == rtProbeCell(slot, int3(rtHit.previousGrid[cascade].xyz)))) {
        const float4 data = rtProbeIrradiance.Load(int3(quenchProbeDataTexel(slot, cascade), 0));
        origin += data.xyz;
        if (rtProbeLeftOut(data.w) && (ray & 3u) != 0u) return float4(0.0, 0.0, 0.0, 0.0);
    }
    float3 dir = rtProbeRay(ray, uint(rtHit.probes.x), rtHit.rotation);
    [branch] if (quenchFrame.rayLighting.y > 0.5) {
        origin = quenchProbeOrigin() + quenchProbeWorldDirection(origin);
        dir = quenchProbeWorldDirection(dir);
    }
    uint seed = rtSeed(uint2(ray, row), uint(quenchFrame.options.y), 0x2545u);
    float way;
    const bool sea = rtSeaMet(origin, dir, false, way);
    rtCasters = QUENCH_RT_MASK_LIGHT_CASTER;
    const RtHit hit = rtTraceClosest(origin, dir, sea ? min(rtHit.params.z, way) : rtHit.params.z,
                                     QUENCH_RT_MASK_LIGHT | QUENCH_RT_MASK_TRANSLUCENT, seed);
    [branch] if (!hit.hit) {
        if (!sea) return float4(rtClampRadiance(hit.transmission * rtSkyAt(dir, 0.45)), rtHit.params.z);
        const float3 water = rtSeaRadiance(origin + dir * way, dir, 0.35 * way, int(rtLights.count.z));
        return float4(rtClampRadiance(hit.transmission * water), min(way, rtHit.params.z));
    }
    const RtSurface s = rtSurfaceAt(hit, origin, dir);
    if (s.back) return float4(0.0, 0.0, 0.0, -0.2 * hit.t);
    return float4(rtClampRadiance(hit.transmission * rtShadeIndirect(s, -dir)), hit.t);
}
#endif

#if defined(QUENCH_ENTRY_rt_probe_data_fs) || defined(QUENCH_ENTRY_rt_probe_irradiance_fs) ||                       \
    defined(QUENCH_ENTRY_rt_probe_distance_fs)
cbuffer RayHitBlock : QUENCH_UNIFORM(1) {
    RayHitUniforms rtHit;
};
Texture2D<float4> rayTex : QUENCH_TEXTURE(0);
SamplerState raySampler : QUENCH_SAMPLER(0);
Texture2D<float4> previousTex : QUENCH_TEXTURE(1);
SamplerState previousSampler : QUENCH_SAMPLER(1);

// What becomes of a probe's texels this frame: traced (blended with the previous value), kept (not the probe's turn:
// the previous value) or emptied (the probe came into the grid this frame and it is not its turn: no value, its
// irradiance alpha 0 leaves it out of the shading until its turn).
static const int kProbeTraced = 0;
static const int kProbeKept = 1;
static const int kProbeEmptied = 2;

struct RtProbe {
    int3 slot;
    int cascade;
    uint row;   // of its rays
    bool fresh; // no history: a restart, or the probe came into the grid this frame
    int state;
};

// The probe of a tile (in tiles: the texel of the data target).
RtProbe rtProbeAt(int2 tile) {
    const int3 counts = quenchProbeCounts();
    RtProbe p;
    p.cascade = tile.y / counts.z;
    p.slot = int3(tile.x % counts.x, tile.x / counts.x, tile.y % counts.z);
    const uint turns = uint(rtHit.probeTurns.x);
    p.row = uint(p.cascade) * rtProbesPerCascade() + rtProbeRow(p.slot, turns);
    const int3 now = rtProbeCell(p.slot, quenchProbeFirst(p.cascade));
    const int3 before = rtProbeCell(p.slot, int3(rtHit.previousGrid[p.cascade].xyz));
    p.fresh = rtHit.probes.w > 0.5 || any(now != before);
    p.state = (rtProbeTurnBits(p.slot) & (turns - 1u)) == uint(rtHit.probeTurns.y) ? kProbeTraced
              : p.fresh                                                           ? kProbeEmptied
                                                                                  : kProbeKept;
    return p;
}
#endif

#if defined(QUENCH_ENTRY_rt_probe_irradiance_fs) || defined(QUENCH_ENTRY_rt_probe_distance_fs)
// This update's probe data (rt_probe_data_fs; a placeholder without relocation and classification). The distance
// update also reads the previous irradiance: its alpha says which probes have a value.
#if defined(QUENCH_ENTRY_rt_probe_irradiance_fs)
Texture2D<float4> probeDataTex : QUENCH_TEXTURE(2);
SamplerState probeDataSampler : QUENCH_SAMPLER(2);
#else
Texture2D<float4> previousLightTex : QUENCH_TEXTURE(2);
SamplerState previousLightSampler : QUENCH_SAMPLER(2);
Texture2D<float4> probeDataTex : QUENCH_TEXTURE(3);
SamplerState probeDataSampler : QUENCH_SAMPLER(3);
#endif

// The interior texel a border texel of a tile copies (the tile's opposite edge, mirrored), so bilinear filtering
// across the border continues the octahedral map.
int2 rtProbeInterior(int2 t, int tile) {
    const int last = tile - 1;
    int2 s = t;
    if (t.y == 0) s = int2(last - t.x, 1);
    if (t.y == last) s = int2(last - t.x, last - 1);
    if (t.x == 0) s = int2(1, last - t.y);
    if (t.x == last) s = int2(last - 1, last - t.y);
    if (t.x == 0 && t.y == 0) s = int2(last - 1, last - 1);
    if (t.x == last && t.y == 0) s = int2(1, last - 1);
    if (t.x == 0 && t.y == last) s = int2(last - 1, 1);
    if (t.x == last && t.y == last) s = int2(1, 1);
    return s;
}

// A texel of an atlas with tiles of `tile` texels: its probe and the direction it stores.
RtProbe rtProbeTexel(int2 texel, int tile, out float3 dir) {
    const int2 tileIndex = texel / tile;
    const int2 local = rtProbeInterior(texel - tileIndex * tile, tile);
    const float2 oct = (float2(local - 1) + 0.5) / float(tile - 2) * 2.0 - 1.0;
    dir = quenchOctDecode(oct);
    return rtProbeAt(tileIndex);
}

// The stride over a traced probe's rays (4 where it traced a quarter of them); 0 where classification leaves it out.
uint rtProbeStride(RtProbe p) {
    if (quenchProbeFlags() == 0u) return 1u;
    const float state = probeDataTex.Load(int3(quenchProbeTile(p.slot, p.cascade), 0)).w;
    if (rtProbeLeftOut(state)) return 0u;
    return state >= kProbeQuarter ? 4u : 1u;
}
#endif

#if defined(QUENCH_ENTRY_rt_probe_data_fs)
// Relocation (Majercik et al. 2021, "Scaling Probe-Based Real-Time Dynamic Global Illumination for Production"):
// a probe whose rays see more than kProbeInside back faces is inside geometry and moves through the nearest one; a
// probe nearer than kProbeMinFront spacings to a surface moves away from it; else it moves back toward the middle of
// its cell, never nearer than that to a surface. A move that would take it further than kProbeMaxOffset spacings
// from the middle is not made. Classification: a probe is near a surface when a ray hits one within kProbeNear
// spacings of the middle along every axis (the surfaces that can be shaded with it).
static const float kProbeInside = 0.25;
static const float kProbeMinFront = 0.2;
static const float kProbeMaxOffset = 0.45;
static const float kProbeNear = 1.5;
// The share of its way back that a probe goes in one update: its few rays, other ones every time, miss the nearest
// thing now and then.
static const float kProbeReturn = 0.05;

// A traced probe's data (xyz: offset from the middle of its cell, m; w: state) from its rays and its last data.
float4 rtProbeUpdate(RtProbe p, float4 previous) {
    const uint flags = quenchProbeFlags();
    const float spacing = quenchProbeSpacing(p.cascade);
    const uint rays = uint(rtHit.probes.x);
    const bool quarter = rtProbeLeftOut(previous.w);
    uint count = 0u, backfaces = 0u;
    bool near = false;
    float closestBack = 1e30, closestFront = 1e30;
    float3 backDir = float3(0.0, 0.0, 0.0), frontDir = float3(0.0, 0.0, 0.0);
    for (uint r = 0u; r < rays; r += quarter ? 4u : 1u) {
        const float a = rayTex.Load(int3(int(r), int(p.row), 0)).a;
        const float3 dir = rtProbeRay(r, rays, rtHit.rotation);
        ++count;
        if (a < 0.0) {
            ++backfaces;
            if (-5.0 * a < closestBack) {
                closestBack = -5.0 * a;
                backDir = dir;
            }
        } else if (a < rtHit.params.z) {
            if (a < closestFront) {
                closestFront = a;
                frontDir = dir;
            }
            if (all(abs(previous.xyz + dir * a) < kProbeNear * spacing)) near = true;
        }
    }
    const bool inside = float(backfaces) > kProbeInside * float(count);
    const float idle = previous.w >= kProbeQuarter ? previous.w - kProbeQuarter : previous.w;
    const float state = (near && !inside ? 0.0 : min(idle + 1.0, kProbeIdle)) + (quarter ? kProbeQuarter : 0.0);
    float3 offset = float3(0.0, 0.0, 0.0);
    if ((flags & kQuenchProbeRelocation) != 0u) {
        offset = previous.xyz;
        const float minFront = kProbeMinFront * spacing;
        float3 moved = offset;
        if (inside) {
            moved += backDir * (closestBack + 0.5 * minFront);
        } else {
            // In a gap narrower than twice that distance it stands in the middle. Pushed off one side by all of it, it
            // is pushed off the other in its next update, and the light around it comes and goes for good.
            float behind = 1e30;
            for (uint k = 0u; k < rays; k += quarter ? 4u : 1u) {
                const float a = rayTex.Load(int3(int(k), int(p.row), 0)).a;
                const float along = -dot(rtProbeRay(k, rays, rtHit.rotation), frontDir);
                if (a > 0.0 && along > 0.5) behind = min(behind, a * along);
            }
            const float away = min(minFront, 0.5 * (closestFront + behind));
            const float l = length(offset);
            if (closestFront < away)
                moved -= frontDir * (0.5 * (away - closestFront));
            else if (l > 0.0)
                moved -= offset * (kProbeReturn * min(closestFront - away, l) / l);
        }
        if (dot(moved, moved) < kProbeMaxOffset * kProbeMaxOffset * spacing * spacing) offset = moved;
    }
    return float4(offset, state);
}

// A probe's data this update, a texel per probe (target: counts.x * counts.y by counts.z * cascades): traced probes
// updated from their rays, kept ones as they were, new ones at the middle of their cells.
float4 rt_probe_data_fs(FullscreenOut vin) : SV_Target0 {
    const int2 texel = int2(vin.position.xy);
    const RtProbe p = rtProbeAt(texel);
    if (p.state == kProbeEmptied) return float4(0.0, 0.0, 0.0, 0.0);
    const float4 previous = p.fresh ? float4(0.0, 0.0, 0.0, 0.0) : previousTex.Load(int3(texel, 0));
    if (p.state == kProbeKept) return previous;
    return rtProbeUpdate(p, previous);
}
#endif

#if defined(QUENCH_ENTRY_rt_probe_irradiance_fs)
// The cosine-weighted mean of the probe's rays around the texel's direction (irradiance / pi), blended with the
// previous value by the hysteresis; alpha 1 where the probe has a value. Below the tiles (with relocation or
// classification) a copy of this update's probe data, which the shading and the next frame's rays read.
float4 rt_probe_irradiance_fs(FullscreenOut vin) : SV_Target0 {
    const int2 texel = int2(vin.position.xy);
    const int tile = int(quenchFrame.probeCounts.w);
    const int3 counts = quenchProbeCounts();
    const int tiles = counts.z * quenchProbeCascades() * tile;
    if (texel.y >= tiles) {
        const int2 at = int2(texel.x, texel.y - tiles);
        return at.x < counts.x * counts.y ? probeDataTex.Load(int3(at, 0)) : float4(0.0, 0.0, 0.0, 0.0);
    }
    const float4 previous = previousTex.Load(int3(texel, 0));
    float3 dir;
    const RtProbe p = rtProbeTexel(texel, tile, dir);
    if (p.state == kProbeKept) return previous;
    if (p.state == kProbeEmptied) return float4(0.0, 0.0, 0.0, 0.0);
    const uint stride = rtProbeStride(p);
    if (stride == 0u) return float4(0.0, 0.0, 0.0, 0.0);
    const float keep = p.fresh || previous.a <= 0.5 ? 0.0 : rtHit.probes.z;
    const uint rays = uint(rtHit.probes.x);
    float3 sum = float3(0.0, 0.0, 0.0);
    float weights = 0.0;
    for (uint r = 0u; r < rays; r += stride) {
        const float w = max(dot(dir, rtProbeRay(r, rays, rtHit.rotation)), 0.0);
        if (w <= 0.0) continue;
        const float4 s = rayTex.Load(int3(int(r), int(p.row), 0));
        if (s.a > 0.0) sum += s.rgb * w; // back faces bring no light
        weights += w;
    }
    const float3 value = weights > 0.0 ? sum / weights : float3(0.0, 0.0, 0.0);
    // Not lerp with keep 0: the previous atlas starts uninitialized (NaN times 0 stays NaN).
    if (keep <= 0.0) return float4(value, 1.0);
    return float4(lerp(value, previous.rgb, keep), 1.0);
}
#endif

#if defined(QUENCH_ENTRY_rt_probe_distance_fs)
// The mean and mean square distance of the probe's rays in a narrow cone around the texel's direction.
float4 rt_probe_distance_fs(FullscreenOut vin) : SV_Target0 {
    const int2 texel = int2(vin.position.xy);
    const int tile = int(quenchFrame.probeAtlas.x);
    // The probe's previous irradiance alpha, from an interior texel of its irradiance tile (only where a probe can
    // have none: after a frame in turns, or with classification).
    const int2 lightTexel = texel / tile * int(quenchFrame.probeCounts.w) + 1;
    const bool hadValue = rtHit.probeTurns.z < 0.5 || previousLightTex.Load(int3(lightTexel, 0)).a > 0.5;
    float3 dir;
    const RtProbe p = rtProbeTexel(texel, tile, dir);
    const float longest = rtHit.probes.y * float(1 << p.cascade);
    if (p.state == kProbeKept) return previousTex.Load(int3(texel, 0));
    if (p.state == kProbeEmptied) return float4(longest, longest * longest, 0.0, 1.0);
    const uint stride = rtProbeStride(p);
    if (stride == 0u) return float4(longest, longest * longest, 0.0, 1.0);
    const float keep = p.fresh || !hadValue ? 0.0 : rtHit.probes.z;
    const uint rays = uint(rtHit.probes.x);
    float2 sum = float2(0.0, 0.0);
    float weights = 0.0;
    for (uint r = 0u; r < rays; r += stride) {
        const float c = max(dot(dir, rtProbeRay(r, rays, rtHit.rotation)), 0.0);
        if (c <= 0.0) continue;
        const float w = pow(c, 50.0);
        const float d = min(abs(rayTex.Load(int3(int(r), int(p.row), 0)).a), longest);
        sum += float2(d, d * d) * w;
        weights += w;
    }
    const float2 value = weights > 1e-6 ? sum / weights : float2(longest, longest * longest);
    if (keep <= 0.0) return float4(value, 0.0, 1.0);
    return float4(lerp(value, previousTex.Load(int3(texel, 0)).xy, keep), 0.0, 1.0);
}
#endif
