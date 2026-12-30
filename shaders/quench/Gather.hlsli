#ifndef QUENCH_GATHER_HLSLI
#define QUENCH_GATHER_HLSLI

// The light that the probes on the screen's surfaces gathered (render::IndirectLight::Gather; docs/render.md, "Screen
// probes"). Each tile of QUENCH_GATHER_TILE x QUENCH_GATHER_TILE pixels has a probe on the opaque surface of one of
// its pixels. The atlas holds maps of a texel per tile, three across and two down: at the top left what the probe stands
// on (quenchGatherPack), then for red, green (below) and blue the light around it: x the mean, yzw the direction it comes
// from. The diffuse light on a surface with the normal n is x + dot(yzw, n) (irradiance / pi). The map at the top right
// knows whether the light that the waves throw up reaches the probe (quench/WaterLight.hlsli): of its rays toward the
// water that would throw it, x those that met it in the sun, y all. The one below it is the renderer's own: how the
// light there went over the last frames (gather_temporal_fs). A pass of the renderer finds for every pixel what its
// surface takes from the probes around it, once however many surfaces are drawn there: quenchGathered() reads that.

#include "quench/Common.hlsli"
#include "quench/Frame.hlsli"
#include "quench/Probes.hlsli"
#include "quench/SceneUniforms.h"

// The share of the frame's ambient occlusion in the probes' light: what stands farther off they see themselves.
#ifndef QUENCH_GATHER_CONTACT
#define QUENCH_GATHER_CONTACT 0.6
#endif

int2 quenchGatherTiles() { return (int2(quenchFrame.screen.xy) + QUENCH_GATHER_TILE - 1) / QUENCH_GATHER_TILE; }

struct QuenchGatherPlace {
    bool placed;
    float2 pixel; // the centre of its pixel
    float depth;  // view depth (m)
    float3 normal;
    bool leaf; // a thin surface that light passes through: the probe looks all around, else over its surface
};

// Whole numbers up to 2048 are exact in a half float.
float4 quenchGatherPack(int2 offset, float depth, float3 normal, bool leaf) {
    const float place = 1.0 + float(offset.x + offset.y * QUENCH_GATHER_TILE) + (leaf ? 64.0 : 0.0);
    return float4(place, depth, quenchOctEncode(normal));
}

QuenchGatherPlace quenchGatherUnpack(int2 tile, float4 m) {
    QuenchGatherPlace p;
    p.placed = m.x > 0.5;
    const uint bits = p.placed ? uint(m.x - 0.5) : 0u;
    const int offset = int(bits & 63u);
    p.pixel = float2(tile * QUENCH_GATHER_TILE + int2(offset % QUENCH_GATHER_TILE, offset / QUENCH_GATHER_TILE)) + 0.5;
    p.depth = m.y;
    p.normal = quenchOctDecode(m.zw);
    p.leaf = (bits & 64u) != 0u;
    return p;
}

// The world position at a pixel and a view depth.
float3 quenchGatherPoint(float2 pixel, float depth) {
    const float2 uv = pixel * quenchFrame.screen.zw;
    const float4 w = mul(quenchFrame.invViewProj,
                         float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, quenchFrame.cameraFwd.w / max(depth, 1e-4), 1.0));
    return w.xyz / w.w;
}

// The depth stored by a probe is half precision. Allow for its rounding and a few pixels
// of relief, but do not blend through a thin wall just because it is seen through a long lens.
float quenchGatherThickness(float z) {
    return min(0.01 * z, max(0.001 * z, 3.0 * quenchPixelWidth(z))) + 0.01;
}

// The light around a point between the probes.
struct QuenchGatherAround {
    float3 mean;
    float3 red, green, blue; // per channel: the direction the light comes from
    float2 water;            // rays toward the water that throws light here: x that met it in the sun, y all
    float found;             // 0: no probe stands on this surface, 1: enough do
};

// Irradiance / pi on a surface with the normal n there.
float3 quenchGatherToward(QuenchGatherAround g, float3 n) {
    return max(g.mean + float3(dot(g.red, n), dot(g.green, n), dot(g.blue, n)), 0.0);
}

// The four probes around a pixel, each by how well it stands on the same surface: in its plane and turned like it, or
// for a leaf near it.
QuenchGatherAround quenchGather(Texture2D<float4> atlas, float2 pixel, float3 P, float3 N, bool leaf) {
    QuenchGatherAround g;
    g.mean = g.red = g.green = g.blue = float3(0.0, 0.0, 0.0);
    g.water = float2(0.0, 0.0);
    g.found = 0.0;
    const int2 tiles = quenchGatherTiles();
    const float2 at = pixel / float(QUENCH_GATHER_TILE) - 0.5;
    const int2 base = int2(floor(at));
    const float2 f = at - float2(base);
    const float z = max(quenchViewDepth(P), 1e-3);
    float total = 0.0;
    [unroll] for (int k = 0; k < 4; ++k) {
        const int2 o = int2(k & 1, k >> 1);
        const int2 tile = clamp(base + o, int2(0, 0), tiles - 1);
        const float4 m = atlas.Load(int3(tile, 0));
        if (m.x < 0.5) continue;
        const QuenchGatherPlace p = quenchGatherUnpack(tile, m);
        const float3 d = quenchGatherPoint(p.pixel, p.depth) - P;
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y) + 0.01;
        if (leaf) {
            // The light among leaves changes from one spray to the next, not from leaf to leaf.
            const float away = dot(d, d) / ((0.05 * z + 0.5) * (0.05 * z + 0.5));
            w *= (p.leaf ? 1.0 : 0.1) / (1.0 + away * away);
        } else {
            // A bump turns the normal: the plane it stands for opens with the distance.
            const float plane = abs(dot(d, N)) / (quenchGatherThickness(z) + 0.2 * length(d));
            const float turned = p.leaf ? 0.35 : saturate(dot(p.normal, N));
            w *= saturate(1.0 - plane * plane) * turned * turned;
        }
        if (w <= 1e-5) continue;
        const float4 r = atlas.Load(int3(tile.x + tiles.x, tile.y, 0));
        const float4 gr = atlas.Load(int3(tile.x, tile.y + tiles.y, 0));
        const float4 b = atlas.Load(int3(tile + tiles, 0));
        g.mean += float3(r.x, gr.x, b.x) * w;
        g.red += r.yzw * w;
        g.green += gr.yzw * w;
        g.blue += b.yzw * w;
        g.water += atlas.Load(int3(tile.x + 2 * tiles.x, tile.y, 0)).xy * w;
        total += w;
    }
    const float scale = total > 0.0 ? 1.0 / total : 0.0;
    g.mean *= scale;
    g.red *= scale;
    g.green *= scale;
    g.blue *= scale;
    g.water *= scale;
    g.found = saturate(total * 40.0);
    return g;
}

// Where none of the four fits, in the narrow strips along a seam or behind an edge: like probes one tile farther out, and
// then what stands close by, whichever way it is turned. That light went through the same gap. The probe grid stands
// farther apart than a wall is thick and would bring in the light from behind it.
QuenchGatherAround quenchGatherClose(Texture2D<float4> atlas, float2 pixel, float3 P, float3 N) {
    QuenchGatherAround g;
    g.mean = g.red = g.green = g.blue = float3(0.0, 0.0, 0.0);
    g.water = float2(0.0, 0.0);
    const int2 tiles = quenchGatherTiles();
    const float2 at = pixel / float(QUENCH_GATHER_TILE) - 0.5;
    const int2 base = int2(floor(at));
    const float z = max(quenchViewDepth(P), 1e-3);
    const float reach = min(0.05 * z + 0.2, 0.2 + 3.0 * QUENCH_GATHER_TILE * quenchPixelWidth(z));
    float total = 0.0;
    [loop] for (int k = 0; k < 16; ++k) {
        const int2 tile = base + int2(k & 3, k >> 2) - 1;
        if (any(tile < 0) || any(tile >= tiles)) continue;
        const float4 m = atlas.Load(int3(tile, 0));
        if (m.x < 0.5) continue;
        const QuenchGatherPlace p = quenchGatherUnpack(tile, m);
        if (p.leaf) continue;
        const float3 d = quenchGatherPoint(p.pixel, p.depth) - P;
        const float2 off = (float2(tile) - at) * 0.5;
        const float plane = abs(dot(d, N)) / (quenchGatherThickness(z) + 0.2 * length(d));
        const float turned = saturate(dot(p.normal, N));
        const float like = saturate(1.0 - plane * plane) * turned * turned;
        const float w = (like + 0.05) * saturate(1.0 - dot(d, d) / (reach * reach)) * exp2(-2.0 * dot(off, off));
        if (w <= 1e-5) continue;
        const float4 r = atlas.Load(int3(tile.x + tiles.x, tile.y, 0));
        const float4 gr = atlas.Load(int3(tile.x, tile.y + tiles.y, 0));
        const float4 b = atlas.Load(int3(tile + tiles, 0));
        g.mean += float3(r.x, gr.x, b.x) * w;
        g.red += r.yzw * w;
        g.green += gr.yzw * w;
        g.blue += b.yzw * w;
        g.water += atlas.Load(int3(tile.x + 2 * tiles.x, tile.y, 0)).xy * w;
        total += w;
    }
    const float scale = total > 0.0 ? 1.0 / total : 0.0;
    g.mean *= scale;
    g.red *= scale;
    g.green *= scale;
    g.blue *= scale;
    g.water *= scale;
    g.found = saturate(total * 100.0);
    return g;
}

// How far a place is within the range of the screen's probes (RenderSettings::indirectRange): 0 beyond it.
float quenchGatherNear(float3 P) {
    return saturate(5.0 - 5.0 * quenchFrame.rayLighting.z * length(P - quenchFrame.cameraPos.xyz));
}

// The light on the surface that the screen shows at a pixel (irradiance / pi).
struct QuenchGathered {
    float3 front; // on its face toward the eye
    float3 other; // on the far face of a leaf; for other surfaces what a rough one sees in the mirrored direction
    float water;  // how much of the light that the waves throw up in the sun reaches it (0: a hull or a quay hides it)
    float found;  // 0: no surface of the frame's prepass is there
};

QuenchGathered quenchGathered(Texture2D<float4> map, float2 pixel) {
    const int2 p = int2(pixel);
    const float4 front = map.Load(int3(p, 0));
    QuenchGathered g;
    g.front = front.rgb;
    const float4 other = map.Load(int3(p.x + int(quenchFrame.screen.x), p.y, 0));
    g.other = other.rgb;
    g.water = other.a;
    g.found = saturate(front.a); // what it has above 1 counts the frames in the light (gather_resolve_fs)
    return g;
}

#endif
