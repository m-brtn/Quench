#ifndef QUENCH_RAY_HIT_HLSLI
#define QUENCH_RAY_HIT_HLSLI

// What the rays of the hit passes see (raylight.hlsl, pathtrace.hlsl; ray queries, compiled by DXC): the scene's top
// level, every instance's triangles and material (RayInstanceData), the base color, metallic-roughness, normal and
// emissive textures as layers of two texture arrays (256 x 256 with mip levels), the lights and the probe grid. Hits
// are shaded with the standard surface's BRDF from the material's values (anisotropy and normal maps included), or,
// in a game's set of these entries (quench_add_ray_hits(), QUENCH_RT_SURFACES 1), by the surface function of the
// instance's surface (RayInstanceData::maps.y; the generated QuenchRaySurfaces.hlsli has them) with the same lighting.
// The shapes of area lights are in the top level for path rays only
// (QUENCH_RT_MASK_EMITTER): the other rays get the area lights' light from their shading, as the raster passes do.
//
// Bindings (fragment): uniform 0 FrameUniforms, uniform 1 RayHitUniforms, uniform 2 LightUniforms; samplers 0 the
// prepass depth, 1 the G-buffer normal and roughness, 2 the color array (sRGB: base color, emissive), 3 the linear
// array (metallic-roughness, normal maps), 4 and 5 the probe grid's irradiance and distance atlases, 6 the area lights' table
// (quench/AreaLights.hlsli), then the entry's own (QUENCH_RT_SAMPLERS in all; from 11 those of RaySea.hlsli: the sky
// cube, the water's waves, its bed and its shelter); storage buffers after them:
// RayInstanceData[], the packed vertex table and the frame's skinned vertices, the index table;
// then the acceleration structure.

#include "quench/AreaLights.hlsli"
#include "quench/Bindings.hlsli"
#include "quench/Brdf.hlsli"
#include "quench/Clouds.hlsli"
#include "quench/Probes.hlsli"
#include "quench/SceneUniforms.h"
#include "quench/Sky.hlsli"

#include "RayCommon.hlsli"
#include "RayTracingUniforms.h"

cbuffer RayHitBlock : QUENCH_UNIFORM(1) {
    RayHitUniforms rtHit;
};
cbuffer RayLightBlock : QUENCH_UNIFORM(2) {
    LightUniforms rtLights;
};

Texture2D<float> rtDepth : QUENCH_TEXTURE(0);
SamplerState rtPointSampler : QUENCH_SAMPLER(0);
Texture2D<float4> rtGbuffer : QUENCH_TEXTURE(1);
SamplerState rtGbufferSampler : QUENCH_SAMPLER(1);
Texture2DArray<float4> rtHitColor : QUENCH_TEXTURE(2);
SamplerState rtHitColorSampler : QUENCH_SAMPLER(2);
Texture2DArray<float4> rtHitLinear : QUENCH_TEXTURE(3);
SamplerState rtHitLinearSampler : QUENCH_SAMPLER(3);
#if defined(QUENCH_ENTRY_pt_fs)
Texture2D<float4> ptMarks : QUENCH_TEXTURE(4);
SamplerState ptMarksSampler : QUENCH_SAMPLER(4);
Texture2DArray<float4> ptDisplacement : QUENCH_TEXTURE(5);
SamplerState ptDisplacementSampler : QUENCH_SAMPLER(5);
#else
Texture2D<float4> rtProbeIrradiance : QUENCH_TEXTURE(4);
SamplerState rtProbeSampler : QUENCH_SAMPLER(4);
Texture2D<float4> rtProbeDistance : QUENCH_TEXTURE(5);
SamplerState rtProbeDistanceSampler : QUENCH_SAMPLER(5);
#endif
Texture2DArray<float4> rtAreaTable : QUENCH_TEXTURE(6);
SamplerState rtAreaSampler : QUENCH_SAMPLER(6);

// The width of a ray where it lands (m), set by a pass before rtSurfaceAt() so that the hit reads its textures at
// the mip level that fits it (rt_water_fs and the mirrors of rt_reflect_fs: their rays are as narrow as the pixels);
// 0: the textures' first level (indirect light and the probes, whose rays are spread and filtered).
static float rtHitFootprint = 0.0;
static float rtHitLod = 0.0; // the level rtSurfaceAt() chose for its hit

#if QUENCH_RT_SAMPLERS == 7
StructuredBuffer<RayInstanceData> rtInstances : QUENCH_STORAGE(7);
StructuredBuffer<uint> rtVertices : QUENCH_STORAGE(8);
StructuredBuffer<float4> rtSkinned : QUENCH_STORAGE(9);
StructuredBuffer<uint> rtIndices : QUENCH_STORAGE(10);
RaytracingAccelerationStructure rtScene : QUENCH_STORAGE(11);
#elif QUENCH_RT_SAMPLERS == 11
StructuredBuffer<RayInstanceData> rtInstances : QUENCH_STORAGE(11);
StructuredBuffer<uint> rtVertices : QUENCH_STORAGE(12);
StructuredBuffer<float4> rtSkinned : QUENCH_STORAGE(13);
StructuredBuffer<uint> rtIndices : QUENCH_STORAGE(14);
RaytracingAccelerationStructure rtScene : QUENCH_STORAGE(15);
#elif QUENCH_RT_SAMPLERS == 14
StructuredBuffer<RayInstanceData> rtInstances : QUENCH_STORAGE(14);
StructuredBuffer<uint> rtVertices : QUENCH_STORAGE(15);
StructuredBuffer<float4> rtSkinned : QUENCH_STORAGE(16);
StructuredBuffer<uint> rtIndices : QUENCH_STORAGE(17);
RaytracingAccelerationStructure rtScene : QUENCH_STORAGE(18);
#else
#error "QUENCH_RT_SAMPLERS: 7, 11 or 14"
#endif

#ifndef QUENCH_RT_SURFACES
#define QUENCH_RT_SURFACES 0
#endif
#if QUENCH_RT_SURFACES
// What a game's surface function sees in a hit (quench/Surface.hlsli with QUENCH_SURFACE_HIT): the material, filled
// per hit, and its textures as their copies in the hit arrays.
#define QUENCH_SURFACE_HIT 1
static MaterialUniforms quenchMaterial;

// A material texture in a hit: its 256 x 256 copy (layer -1: none, white), at the hit's level (rtHitLod) whatever
// the call asks for.
struct QuenchHitTexture {
    float layer;
    bool fromLinear; // the linear array (textures 1 and 2), else the color one (sRGB; textures 0 and 3)
    float4 SampleLevel(SamplerState s, float2 uv, float lod) {
        if (layer < 0.0) return float4(1.0, 1.0, 1.0, 1.0);
        if (fromLinear) return rtHitLinear.SampleLevel(rtHitLinearSampler, float3(uv, layer), rtHitLod);
        return rtHitColor.SampleLevel(rtHitColorSampler, float3(uv, layer), rtHitLod);
    }
    float4 Sample(SamplerState s, float2 uv) { return SampleLevel(s, uv, 0.0); }
    float4 SampleBias(SamplerState s, float2 uv, float bias) { return SampleLevel(s, uv, 0.0); }
    float4 SampleGrad(SamplerState s, float2 uv, float2 dx, float2 dy) { return SampleLevel(s, uv, 0.0); }
};
static QuenchHitTexture quenchTexture0;
static QuenchHitTexture quenchTexture1;
static QuenchHitTexture quenchTexture2;
static QuenchHitTexture quenchTexture3;
#define quenchSampler0 rtHitColorSampler
#define quenchSampler1 rtHitLinearSampler
#define quenchSampler2 rtHitLinearSampler
#define quenchSampler3 rtHitColorSampler

#include "quench/SurfaceEntries.hlsli"
#undef QUENCH_SURFACE
// quenchRaySurface(n, input): the n-th surface of the set's list (1-based), else the standard surface.
#include "QuenchRaySurfaces.hlsli"
#endif

#include "RigidVertex.hlsli"

// A vertex's float4 n (0: position and normal.x, 1: normal.yz and uv, 2: color, 3: tangent) by its index in the
// mesh: the frame's posed vertices of a skinned instance, else the vertex table's.
float4 rtVertex(RayInstanceData d, uint vertex, uint n) {
    const uint skinned = asuint(d.geometry.z);
    if (skinned != 0u) return rtSkinned[(skinned - 1u + vertex) * 4u + n];
    return rtRigidRow(asuint(d.geometry.y), vertex, n);
}

void rtTriangle(RayInstanceData d, uint primitive, out uint v0, out uint v1, out uint v2) {
    const uint first = asuint(d.geometry.x) + primitive * 3u;
    v0 = rtIndices[first];
    v1 = rtIndices[first + 1u];
    v2 = rtIndices[first + 2u];
}

// The material's base color at a candidate hit: for the alpha test of cut-outs and the opacity of translucent ones.
float4 rtCandidateColor(RayInstanceData d, uint primitive, float2 bary) {
    uint v0, v1, v2;
    rtTriangle(d, primitive, v0, v1, v2);
    const float3 w = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
    const float2 uv = rtVertex(d, v0, 1u).zw * w.x + rtVertex(d, v1, 1u).zw * w.y + rtVertex(d, v2, 1u).zw * w.z;
    float4 c = d.color * (rtVertex(d, v0, 2u) * w.x + rtVertex(d, v1, 2u) * w.y + rtVertex(d, v2, 2u) * w.z);
    if (d.layers.x >= 0.0) c *= rtHitColor.SampleLevel(rtHitColorSampler, float3(uv, d.layers.x), 0.0);
    return c;
}

struct RtHit {
    bool hit;
    float t;
    uint instance;
    uint primitive;
    float2 bary;
    float3 transmission; // the nearest pane between the origin and the hit (or the sky)
#if defined(PT_LIVE)
    float paneDistance; // nearest pane in front of the hit, even on a path that passed through it
#endif
};

// Path rays (SEE_THROUGH) stop at glass with the probability of its opacity. Diffuse rays (TRANSLUCENT) take
// the tint of the nearest shadow-casting pane once, even when both faces are met. The order of candidates is
// arbitrary: only the final opaque hit tells whether the pane was in front of it.
RtHit rtTraceClosest(float3 origin, float3 direction, float tMax, uint mask, inout uint seed) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = tMax;
    float4 pane = float4(1.0, 1.0, 1.0, tMax);
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(rtScene, RAY_FLAG_NONE, mask, ray);
    while (q.Proceed()) {
        const RayInstanceData d = rtInstances[q.CandidateInstanceID()];
        // The back of a single-sided instance whose surface moves its vertices: a ray from where it is drawn can
        // start inside the mesh the rays meet.
        if (d.maps.w > 0.5 && !q.CandidateTriangleFrontFace()) continue;
        const uint mode = uint(d.geometry.w);
        if (mode != 0u) {
            const float4 c = rtCandidateColor(d, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics());
            if (mode == 1u && c.a < d.emissive.w) continue;
            if (mode == 2u && (mask & QUENCH_RT_MASK_TRANSLUCENT) != 0u) {
                const float t = q.CandidateTriangleRayT();
                if (c.a > 0.0 && c.a >= d.emissive.w && t < pane.w)
                    pane = float4(quenchTransmittanceOf(c.rgb, c.a), t);
                continue;
            }
            if (mode == 2u) {
#if defined(PT_LIVE)
                if (c.a > 0.0) pane.w = min(pane.w, q.CandidateTriangleRayT());
#endif
                if (rtRandom(seed) >= c.a) continue;
            }
        }
        q.CommitNonOpaqueTriangleHit();
    }
    RtHit h;
    h.hit = q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    h.t = h.hit ? q.CommittedRayT() : tMax;
    h.instance = h.hit ? q.CommittedInstanceID() : 0u;
    h.primitive = h.hit ? q.CommittedPrimitiveIndex() : 0u;
    h.bary = h.hit ? q.CommittedTriangleBarycentrics() : float2(0.0, 0.0);
    h.transmission = pane.w < h.t ? pane.rgb : float3(1.0, 1.0, 1.0);
#if defined(PT_LIVE)
    h.paneDistance = pane.w < tMax && pane.w <= h.t ? pane.w : 0.0;
#endif
    return h;
}

// Whether a ray met the back of a single-sided triangle, that is, started inside a closed mesh (RtSurface::back,
// without the hit's surface).
bool rtHitBack(RtHit h, float3 direction) {
    const RayInstanceData d = rtInstances[h.instance];
    uint v0, v1, v2;
    rtTriangle(d, h.primitive, v0, v1, v2);
    const float3 a0 = rtVertex(d, v0, 0u).xyz, a1 = rtVertex(d, v1, 0u).xyz, a2 = rtVertex(d, v2, 0u).xyz;
    const float3x3 normalMatrix = float3x3(d.normal0.xyz, d.normal1.xyz, d.normal2.xyz);
    return dot(mul(normalMatrix, cross(a1 - a0, a2 - a0)), direction) >= 0.0 && d.surface.w < 0.5;
}

// What stops the rays that rtVisibility() sends: an entry whose own rays are of the diffuse light sets the solid
// casters (QUENCH_RT_MASK_LIGHT_CASTER).
static uint rtCasters = QUENCH_RT_MASK_CASTER;

// The light that passes along a shadow ray: 0 behind opaque geometry and cut-out texels, the product of the
// transmittance of the translucent instances it crosses (each counted once), 1 otherwise.
float3 rtVisibility(float3 origin, float3 direction, float tMax) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0;
    ray.TMax = tMax;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(rtScene, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, rtCasters | QUENCH_RT_MASK_TRANSLUCENT, ray);
    float3 t = float3(1.0, 1.0, 1.0);
    uint seen0 = 0xffffffffu, seen1 = 0xffffffffu;
    while (q.Proceed()) {
        const uint id = q.CandidateInstanceID();
        const RayInstanceData d = rtInstances[id];
        if (d.maps.w > 0.5 && !q.CandidateTriangleFrontFace()) continue;
        const uint mode = uint(d.geometry.w);
        float4 c = float4(1.0, 1.0, 1.0, 1.0);
        if (mode != 0u) c = rtCandidateColor(d, q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics());
        if (mode == 1u && c.a < d.emissive.w) continue;
        if (mode != 2u) {
            q.CommitNonOpaqueTriangleHit();
            q.Abort();
            break;
        }
        if (id == seen0 || id == seen1) continue;
        seen1 = seen0;
        seen0 = id;
        t *= quenchTransmittanceOf(c.rgb, c.a);
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? float3(0.0, 0.0, 0.0) : t;
}

// A hit point with the material's values.
struct RtSurface {
    float3 position;
    float3 face;   // triangle normal for starting a shadow ray, independent of the normal map
    float3 normal; // shading normal (interpolated), toward the ray's origin
    bool back;     // the ray hit the back of a single-sided triangle (the inside of a closed mesh)
    float3 albedo;
    float3 through; // of the light on the other side: what comes through a thin surface (0: none)
    float opacity;
    float roughness;
    float metallic;
    float3 emissive;
    float anisotropy; // 0: isotropic
    float3 anisotropyDirection;
    float3 coat; // the clear layer over it: its share, roughness and reflectance (the path tracer)
    int light; // the shape of an area light: 1 + its id (LocalLight::shape.w), else 0
};

RtSurface rtSurfaceAt(RtHit h, float3 origin, float3 direction) {
    const RayInstanceData d = rtInstances[h.instance];
    uint v0, v1, v2;
    rtTriangle(d, h.primitive, v0, v1, v2);
    const float3 w = float3(1.0 - h.bary.x - h.bary.y, h.bary.x, h.bary.y);
    const float4 a0 = rtVertex(d, v0, 0u), a1 = rtVertex(d, v1, 0u), a2 = rtVertex(d, v2, 0u);
    const float4 b0 = rtVertex(d, v0, 1u), b1 = rtVertex(d, v1, 1u), b2 = rtVertex(d, v2, 1u);
    const float3x3 normalMatrix = float3x3(d.normal0.xyz, d.normal1.xyz, d.normal2.xyz);
    const float3 geometric = mul(normalMatrix, cross(a1.xyz - a0.xyz, a2.xyz - a0.xyz));
    float3 n = mul(normalMatrix, float3(a0.w, b0.x, b0.y) * w.x + float3(a1.w, b1.x, b1.y) * w.y +
                                     float3(a2.w, b2.x, b2.y) * w.z);
    n = dot(n, n) > 1e-12 ? normalize(n) : normalize(geometric);
    const float3 interpolated = n;
    const bool facing = dot(geometric, direction) < 0.0; // counter-clockwise front faces
    const float2 uv = b0.zw * w.x + b1.zw * w.y + b2.zw * w.z;
    rtHitLod = 0.0;
    [branch] if (rtHitFootprint > 0.0) {
        // The texels of the hit textures under the ray's width: by the triangle's area in uv over its area in the
        // world (the object's area vector turned by the cofactor matrix, which is the normal matrix over its
        // determinant), and wider where the ray lands at a slant.
        const float2 e1 = b1.zw - b0.zw, e2 = b2.zw - b0.zw;
        const float uvArea = abs(e1.x * e2.y - e1.y * e2.x);
        const float worldArea = length(geometric) / max(abs(determinant(normalMatrix)), 1e-12);
        const float slant = max(abs(dot(normalize(geometric), direction)), 0.1);
        const float texels =
            rtHitFootprint * rsqrt(slant) * sqrt(uvArea / max(worldArea, 1e-12)) * QUENCH_RT_HIT_TEXTURE_SIZE;
        rtHitLod = max(log2(max(texels, 1e-6)), 0.0);
    }
    // The anisotropy direction: the vertex tangent turned by the material's rotation (the normal matrix keeps the
    // tangent's direction under rotations and uniform scales).
    const float anisotropy = d.normal0.w;
    float3 anisotropyDirection = float3(1.0, 0.0, 0.0);
    if (anisotropy > 0.0) {
        const float4 t0 = rtVertex(d, v0, 3u), t1 = rtVertex(d, v1, 3u), t2 = rtVertex(d, v2, 3u);
        const float3 T = mul(normalMatrix, t0.xyz * w.x + t1.xyz * w.y + t2.xyz * w.z);
        const float3 B = cross(n, T) * (t0.w < 0.0 ? -1.0 : 1.0);
        anisotropyDirection = T * d.normal1.w + B * d.normal2.w;
    }
    float3 shading = dot(n, direction) > 0.0 ? -n : n;
#if defined(QUENCH_RT_NORMAL_MAPS)
    // The normal map in the frame of the raster's quenchNormalFromMap: the interpolated normal turned to the side the
    // ray hit, the tangent made perpendicular to it, the bitangent's sign turned by a mirroring transform. A mapped
    // normal that faces away from the ray's origin is not used.
    [branch] if (d.maps.x >= 0.0) {
        const float4 t0 = rtVertex(d, v0, 3u), t1 = rtVertex(d, v1, 3u), t2 = rtVertex(d, v2, 3u);
        const float3 T = mul(normalMatrix, t0.xyz * w.x + t1.xyz * w.y + t2.xyz * w.z);
        const float3 side = facing ? n : -n;
        const float3 t = T - side * dot(side, T);
        if (dot(t, t) > 1e-12) {
            const float handedness = t0.w < 0.0 ? -1.0 : 1.0;
            const float mirrored = dot(cross(d.normal0.xyz, d.normal1.xyz), d.normal2.xyz) < 0.0 ? -1.0 : 1.0;
            const float3 c =
                rtHitLinear.SampleLevel(rtHitLinearSampler, float3(uv, d.maps.x), rtHitLod).rgb * 2.0 - 1.0;
            const float3 Tn = normalize(t);
            const float3 mapped = Tn * c.x + cross(side, Tn) * (handedness * mirrored) * c.y + side * c.z;
            if (dot(mapped, mapped) > 1e-8 && dot(mapped, direction) < 0.0) shading = normalize(mapped);
        }
    }
#endif
    n = shading;
    const float4 vc = rtVertex(d, v0, 2u) * w.x + rtVertex(d, v1, 2u) * w.y + rtVertex(d, v2, 2u) * w.z;
    float4 base = d.color * vc;
    if (d.layers.x >= 0.0) base *= rtHitColor.SampleLevel(rtHitColorSampler, float3(uv, d.layers.x), rtHitLod);
    float4 mr = float4(1.0, 1.0, 1.0, 1.0);
    if (d.layers.y >= 0.0) mr = rtHitLinear.SampleLevel(rtHitLinearSampler, float3(uv, d.layers.y), rtHitLod);
    float3 emissive = d.emissive.rgb;
    if (d.layers.z >= 0.0)
        emissive *= rtHitColor.SampleLevel(rtHitColorSampler, float3(uv, d.layers.z), rtHitLod).rgb;
    RtSurface s;
    s.position = origin + direction * h.t;
    s.face = dot(geometric, geometric) > 1e-18 ? normalize(geometric) : n;
    s.normal = n;
    s.back = !facing && d.surface.w < 0.5;
    s.albedo = base.rgb;
    s.through = float3(0.0, 0.0, 0.0);
    s.opacity = base.a;
    s.roughness = saturate(d.surface.x * mr.g);
    s.metallic = saturate(d.surface.y * mr.b);
    s.emissive = emissive;
    s.anisotropy = anisotropy;
    s.anisotropyDirection = anisotropyDirection;
    s.coat = d.coat.xyz;
    s.light = int(d.layers.w);
#if QUENCH_RT_SURFACES
    // The surface's own function, with the input its raster entries would build for this point.
    const uint surface = uint(d.maps.y);
    [branch] if (surface != 0u) {
        const float4 t0 = rtVertex(d, v0, 3u), t1 = rtVertex(d, v1, 3u), t2 = rtVertex(d, v2, 3u);
        const float3 T = mul(normalMatrix, t0.xyz * w.x + t1.xyz * w.y + t2.xyz * w.z);
        const float T2 = dot(T, T);
        const float mirrored = dot(cross(d.normal0.xyz, d.normal1.xyz), d.normal2.xyz) < 0.0 ? -1.0 : 1.0;
        QuenchSurfaceInput i;
        i.world = s.position;
        i.normal = facing ? interpolated : -interpolated;
        i.tangent = float4(T2 > 1e-12 ? T * rsqrt(T2) : float3(0.0, 0.0, 0.0), (t0.w < 0.0 ? -1.0 : 1.0) * mirrored);
        i.view = -direction;
        i.uv = uv;
        i.color = vc * d.tint;
        i.custom = d.custom;
        i.pixel = float2(0.0, 0.0);
        i.front = facing;
        quenchMaterial.baseColor = d.base;
        quenchMaterial.emissive = float4(d.emissive.rgb, 0.0);
        quenchMaterial.surface = float4(d.surface.x, d.surface.y, d.emissive.w, d.maps.z);
        quenchMaterial.params[0] = d.params[0];
        quenchMaterial.params[1] = d.params[1];
        quenchMaterial.params[2] = d.params[2];
        quenchMaterial.params[3] = d.params[3];
        quenchMaterial.shading = float4(d.normal0.w, d.normal1.w, d.normal2.w, 0.0);
        quenchMaterial.coat = float4(d.coat.xyz, 0.0);
        quenchTexture0.layer = d.layers.x;
        quenchTexture0.fromLinear = false;
        quenchTexture1.layer = d.layers.y;
        quenchTexture1.fromLinear = true;
        quenchTexture2.layer = d.maps.x;
        quenchTexture2.fromLinear = true;
        quenchTexture3.layer = d.layers.z;
        quenchTexture3.fromLinear = false;
        const QuenchSurface c = quenchRaySurface(surface, i, s.through);
        s.albedo = c.albedo;
        s.opacity = c.opacity;
        s.roughness = saturate(c.roughness);
        s.metallic = saturate(c.metallic);
        s.emissive = c.emissive;
        s.anisotropy = saturate(c.anisotropy);
        s.anisotropyDirection = c.anisotropyDirection;
        s.coat = float3(c.coat, c.coatRoughness, c.coatReflectance);
        // A shading normal that faces away from the ray's origin is not used (as a mapped one above).
        if (dot(c.normal, c.normal) > 1e-8 && dot(c.normal, direction) < 0.0) s.normal = normalize(c.normal);
    }
#endif
    return s;
}

// Lambert diffuse and GGX specular from one direction L with irradiance E (quench/Surface.hlsli's quenchDirectLight).
float3 rtDirectLight(RtSurface s, float3 V, float3 L, float3 E) {
    const float3 N = s.normal;
    const float NdotL = saturate(dot(N, L));
    if (NdotL <= 0.0) return float3(0.0, 0.0, 0.0);
    const float3 H = normalize(L + V);
    const float NdotV = max(dot(N, V), 1e-3);
    const float NdotH = saturate(dot(N, H));
    const float3 F0 = lerp(((float3)(0.04)), s.albedo, s.metallic);
    const float3 F = fresnelSchlick(F0, saturate(dot(V, H)));
    const float3 kd = (1.0 - F) * (1.0 - s.metallic);
    if (s.anisotropy > 0.0) {
        float3 T, B;
        ggxAnisotropicFrame(N, s.anisotropyDirection, T, B);
        const float spec = ggxSpecAnisotropic(N, T, B, V, L, ggxAnisotropicAlpha(s.roughness, s.anisotropy));
        return (kd * s.albedo / QUENCH_PI + F * spec) * E * NdotL;
    }
    return (kd * s.albedo / QUENCH_PI + F * ggxSpec(NdotH, NdotV, NdotL, s.roughness)) * E * NdotL;
}

// The normal and roughness of the lobe that reflects the sky and the area lights (quenchShade's).
void rtLobe(RtSurface s, float3 V, out float3 normal, out float roughness) {
    normal = s.normal;
    roughness = s.roughness;
    if (s.anisotropy > 0.0) {
        float3 T, B;
        ggxAnisotropicFrame(s.normal, s.anisotropyDirection, T, B);
        normal = ggxAnisotropicNormal(s.normal, B, V, s.roughness, s.anisotropy);
        const float2 alpha = ggxAnisotropicAlpha(s.roughness, s.anisotropy);
        roughness = sqrt(sqrt(alpha.x * alpha.y));
    }
}

// The diffuse light of the hit's surroundings (irradiance / pi): the probe grid, or the sky's ambient.
float3 rtIndirectAt(RtSurface s, float3 V) {
    const float3 ambient = lerp(quenchFrame.groundAmbient.rgb, quenchFrame.skyAmbient.rgb, s.normal.y * 0.5 + 0.5);
#if !defined(QUENCH_ENTRY_pt_fs)
    if (rtHit.params.w > 0.5)
        return quenchProbeIrradiance(rtProbeIrradiance, rtProbeDistance, rtProbeSampler, s.position, s.normal, V,
                                     ambient);
#endif
    return ambient;
}

// The light of the point, spot and directional lights a surface sends back toward V, without shadows. `indirectRay`: see
// rtShadeLit.
float3 rtPunctualLights(RtSurface s, float3 V, bool indirectRay, int lights) {
    float3 color = float3(0.0, 0.0, 0.0);
    for (int k = 0; k < lights; ++k) {
        const LocalLight light = rtLights.lights[k];
        const int type = int(light.color.w);
        if (type >= QUENCH_LIGHT_RECT) continue;
        float3 L = -light.direction.xyz;
        float attenuation = 1.0;
        if (type != 0) {
            const float3 d = light.positionRange.xyz - s.position;
            const float d2 = max(dot(d, d), 1e-4);
            // In a ray of the indirect light a hit on the light's own lamp (within twice its source radius, as
            // rtOnLampOfLight) is not lit by it: the light that leaves the lamp is the light itself, and the lamp's
            // glass or lens, centimetres from the light's centre, takes thousands of times the light of a surface a
            // metre away. A probe ray that met such a lens (rarely: it is small) brought that into the grid as one
            // clipped, very bright sample, and the probe lit the surfaces around it for seconds.
            if (indirectRay && light.cone.z > 0.0 && d2 < 4.0 * light.cone.z * light.cone.z) continue;
            L = d * rsqrt(d2);
            const float r = d2 / max(light.positionRange.w * light.positionRange.w, 1e-6);
            const float window = saturate(1.0 - r * r);
            attenuation = window * window / d2;
            if (type == 2) {
                const float t = saturate((dot(-L, light.direction.xyz) - light.direction.w) * light.cone.x);
                attenuation *= t * t;
            }
        }
        if (attenuation > 0.0) color += rtDirectLight(s, V, L, light.color.rgb * attenuation);
    }
    return color;
}

// Whether a point is on the mesh of a lamp whose light the frame has: within twice the source radius of one of its
// point or spot lights (LightDesc::sourceRadius; all the frame's local lights, which the raster pass shades with).
bool rtOnLampOfLight(float3 position) {
    const int lights = int(rtLights.count.x);
    for (int k = 0; k < lights; ++k) {
        const LocalLight light = rtLights.lights[k];
        const int type = int(light.color.w);
        if ((type != 1 && type != 2) || light.cone.z <= 0.0) continue;
        const float3 d = position - light.positionRange.xyz;
        const float r = 2.0 * light.cone.z;
        if (dot(d, d) < r * r) return true;
    }
    return false;
}

// The diffuse light of a hit of a ray whose light is one of many (rt_gather_fs): the sun with a shadow ray and what the
// probe grid holds there, for a leaf on both faces; the lamps without shadows. No highlights: they are toward the eye of
// the ray, and each would be a spark in the mean.
float3 rtShadeDiffuse(RtSurface s, float3 V, float3 at) {
    [branch] if (any(s.emissive > 0.0) && rtOnLampOfLight(s.position)) s.emissive = float3(0.0, 0.0, 0.0);
    const float3 body = s.albedo * (1.0 - s.metallic);
    const float offset = rtSurfaceBias(s.position, max(quenchViewDepth(s.position), 0.0));
    const float sunSide = dot(s.normal, quenchFrame.sunDir.xyz);
    const float3 sent = sunSide > 0.0 ? body : s.through;
    float3 color = s.emissive;
    [branch] if (quenchFrame.sunDir.w > 0.0 && any(sent > 0.0)) {
        const float3 from = s.position + s.face * (dot(s.face, quenchFrame.sunDir.xyz) > 0.0 ? offset : -offset);
        color += sent * quenchFrame.sunColor.rgb * quenchOvercastSun(s.position) *
                 rtVisibility(from, quenchFrame.sunDir.xyz, rtHit.params.z) * (abs(sunSide) / QUENCH_PI);
    }
    [branch] if (rtLights.count.z > 0.0) color += rtPunctualLights(s, V, true, int(rtLights.count.z));
    [branch] if (rtLights.count.y > 0.0) {
        const QuenchLtc ltc = quenchLtcAt(rtAreaTable, s.normal, s.normal, V, 1.0, body, 0.0);
        for (int k = 0; k < int(rtLights.count.z); ++k) {
            const LocalLight light = rtLights.lights[k];
            if (int(light.color.w) < QUENCH_LIGHT_RECT) continue;
            const float a = quenchAreaWindow(light, s.position);
            if (a > 0.0) color += quenchAreaLight(light, s.position, ltc) * a;
        }
    }
    float3 front = quenchAmbient(s.normal), behind = quenchAmbient(-s.normal);
#if !defined(QUENCH_ENTRY_pt_fs)
    if (rtHit.params.w > 0.5)
        quenchProbeDrawn(rtProbeIrradiance, rtProbeDistance, rtProbeSampler, s.position, s.normal, V, at, front, behind);
#endif
    // A metal has no body: what it mirrors is as bright as what lies around it.
    return color + front * lerp(body, s.albedo, s.metallic) + behind * s.through;
}

// The light a hit sends back along the ray: emissive, the sun (with a shadow ray), the local and area lights
// (without shadows) and the indirect light; its own reflections are the sky's. `indirectRay`: a ray of the indirect
// light (rtShadeIndirect), where a hit on a lamp takes no light from that lamp.
// `mirror`: the share of the sky's and the surroundings' image in a smooth surface that the hit sends back (1 in
// air; 0 for a hit under water, see rtShadeUnderWater). `lights`: how many of the frame's lights, nearest the camera
// first (rtLights.count.z: a hit is not in a screen tile; .x: all of them).
float3 rtShadeLit(RtSurface s, float3 V, bool indirectRay, float mirror, int lights) {
    float3 color = s.emissive;
    const float offset = rtSurfaceBias(s.position, max(quenchViewDepth(s.position), 0.0));
    const bool thin = any(s.through > 0.0);
    const float sunSide = dot(s.normal, quenchFrame.sunDir.xyz);
    if (quenchFrame.sunDir.w > 0.0 && (sunSide > 0.0 || thin)) {
        const float3 from = s.position + s.face * (dot(s.face, quenchFrame.sunDir.xyz) > 0.0 ? offset : -offset);
        const float3 visibility = rtVisibility(from, quenchFrame.sunDir.xyz, rtHit.params.z);
        const float3 sunLight = quenchFrame.sunColor.rgb * quenchOvercastSun(s.position);
        color += sunSide > 0.0 ? rtDirectLight(s, V, quenchFrame.sunDir.xyz, sunLight * visibility)
                               : s.through * sunLight * visibility * (-sunSide / QUENCH_PI);
    }
    float3 lobeNormal;
    float lobeRoughness;
    rtLobe(s, V, lobeNormal, lobeRoughness);
    QuenchLtc ltc = quenchNoLtc();
    if (rtLights.count.y > 0.0)
        ltc = quenchLtcAt(rtAreaTable, s.normal, lobeNormal, V, lobeRoughness, s.albedo, s.metallic);
    [branch] if (rtLights.count.y > 0.0) {
        for (int k = 0; k < lights; ++k) {
            const LocalLight light = rtLights.lights[k];
            if (int(light.color.w) < QUENCH_LIGHT_RECT) continue;
            const float a = quenchAreaWindow(light, s.position);
            if (a > 0.0) color += quenchAreaLight(light, s.position, ltc) * a;
        }
    }
    color += rtPunctualLights(s, V, indirectRay, lights);
    const float3 indirect = rtIndirectAt(s, V);
    color += indirect * s.albedo * (1.0 - s.metallic);
    [branch] if (thin) {
        RtSurface other = s;
        other.normal = -s.normal;
        color += rtIndirectAt(other, -V) * s.through;
    }
    const float3 F0 = lerp(((float3)(0.04)), s.albedo, s.metallic);
    const float NdotV = max(dot(s.normal, V), 1e-3);
    const float3 R = reflect(-V, lobeNormal);
    const float3 specular = lerp(quenchCloudySky(R), indirect, saturate(lobeRoughness * 1.2));
    color += specular * envBRDFApprox(F0, lobeRoughness, NdotV) * mirror;
    return color;
}

float3 rtShade(RtSurface s, float3 V) { return rtShadeLit(s, V, false, 1.0, int(rtLights.count.z)); }

// A hit under water, seen through the water: no image of the sky in it. A glaze in water mirrors a tenth of what it
// does in air (its index against the water's 1.33, not the air's), and what it would mirror is the pool, not the
// sky: a tiled wall seen steeply from above glowed with the sky's colour along its whole length.
//
// It takes every light of the frame, not the ones nearest the camera: the floor fills the picture and the lamps that
// light it are in the basin, behind the lamps of the deck the camera stands on. With the nearest 16 a pool lamp was
// in or out by where the court's swinging bulbs were that frame, and its patch of the floor went dark and came back.
float3 rtShadeUnderWater(RtSurface s, float3 V) { return rtShadeLit(s, V, false, 0.0, int(rtLights.count.x)); }

// The light a hit sends back along a ray of the indirect light (the probe rays, the per-pixel rays). The glow of a
// lamp's own mesh is its light's: a point or spot light with a source radius stands for the lamp it is in and lights
// the surfaces itself. A ray that saw that glow would count the lamp's light once more, and as a rare bright hit: a
// small lamp is found by one probe ray in many, and the probe that finds it flares and fades for as long as its
// history lasts, a patch of light that comes and goes on the floor under it. So a hit on a lamp's mesh
// (rtOnLampOfLight) sends no glow and takes no light from its lamp (rtShadeLit); a glow with no light in it (a sign, a
// screen) is kept.
float3 rtShadeIndirect(RtSurface s, float3 V) {
    [branch] if (any(s.emissive > 0.0) && rtOnLampOfLight(s.position)) s.emissive = float3(0.0, 0.0, 0.0);
    return rtShadeLit(s, V, true, 1.0, int(rtLights.count.z));
}

#if QUENCH_RT_SAMPLERS >= 11
#include "RaySea.hlsli"

// Radiance along a ray of the indirect light: the hit's (rtShadeIndirect), the water's, or the sky's with its clouds and
// without the sun disc. For a ray that ends in the water hit.t is the way to it.
float3 rtRadiance(float3 origin, float3 direction, float tMax, inout uint seed, out RtHit hit) {
    float way;
    const bool sea = rtSeaMet(origin, direction, false, way);
    hit = rtTraceClosest(origin, direction, sea ? min(tMax, way) : tMax,
                         QUENCH_RT_MASK_VISIBLE | QUENCH_RT_MASK_TRANSLUCENT, seed);
    [branch] if (hit.hit) return hit.transmission * rtShadeIndirect(rtSurfaceAt(hit, origin, direction), -direction);
    [branch] if (sea) {
        hit.t = way;
        return hit.transmission * rtSeaRadiance(origin + direction * way, direction, 0.35 * way, int(rtLights.count.z));
    }
    return hit.transmission * rtSkyAt(direction, 0.45);
}
#endif

#endif
