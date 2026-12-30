#ifndef QUENCH_SURFACE_ENTRIES_HLSLI
#define QUENCH_SURFACE_ENTRIES_HLSLI

// The entry points of a surface shader (quench/Surface.hlsli): surface_vs, surface_fs, surface_basic_fs,
// surface_local_shadows_fs, surface_shadow_vs, surface_shadow_fs, surface_transmittance_fs and surface_gbuffer_fs.
// Include it after the surface function; QUENCH_SURFACE names it (default: quenchStandardSurface). In a ray hit
// (QUENCH_SURFACE_HIT) it adds nothing: the trace shader calls the function itself.

#include "quench/Surface.hlsli"

#ifndef QUENCH_SURFACE
#define QUENCH_SURFACE quenchStandardSurface
#endif

#if !QUENCH_SURFACE_HIT

#if defined(QUENCH_STAGE_VERTEX)
StructuredBuffer<InstanceData> quenchInstances : QUENCH_STORAGE(0);
cbuffer QuenchDrawBlock : QUENCH_UNIFORM(1) {
    DrawUniforms quenchDraw;
};

InstanceData quenchInstance(uint instance) { return quenchInstances[uint(quenchDraw.info.x) + instance]; }
#endif

#if defined(QUENCH_ENTRY_surface_deform_cs)
#include "quench/SurfaceDeform.hlsli"
#endif

#if defined(QUENCH_ENTRY_surface_vs)
// In the cascades' passes (cut-out and translucent casters) the position is the shadow map's.
QuenchVaryings surface_vs(QuenchVertexIn v, uint instance : SV_InstanceID) {
    const InstanceData inst = quenchInstance(instance);
#ifdef QUENCH_SURFACE_VERTEX
    [branch] if (quenchDraw.info.w == 0.0) QUENCH_SURFACE_VERTEX(v, inst);
#endif
    QuenchVaryings o;
    const float4 world = mul(inst.model, float4(v.position, 1.0));
    o.position = quenchDraw.info.z > 0.5 ? mul(quenchFrame.shadowViewProj[int(quenchDraw.info.y)], world)
                                         : mul(quenchFrame.viewProj, world);
    o.world = world.xyz;
    o.normal = mul(inst.normalMatrix, float4(v.normal, 0.0)).xyz;
    o.uv = v.uv;
    o.color = v.color * inst.color;
    o.custom = inst.custom;
    // A mirroring transform (negative determinant) turns the bitangent around.
    const float3x3 basis = (float3x3)inst.model;
    const float mirrored = dot(cross(basis[0], basis[1]), basis[2]) < 0.0 ? -1.0 : 1.0;
    o.tangent = float4(mul(basis, v.tangent.xyz), (v.tangent.w < 0.0 ? -1.0 : 1.0) * mirrored);
#ifdef QUENCH_SURFACE_LOCAL
    o.local = v.position;
    o.axisX = normalize(mul(basis, float3(1.0, 0.0, 0.0)));
    o.axisY = normalize(mul(basis, float3(0.0, 1.0, 0.0)));
    o.axisZ = normalize(mul(basis, float3(0.0, 0.0, 1.0)));
#endif
    return o;
}
#endif

#if defined(QUENCH_ENTRY_surface_shadow_vs)
float4 surface_shadow_vs(QuenchVertexIn v, uint instance : SV_InstanceID) : SV_Position {
    const InstanceData inst = quenchInstance(instance);
#ifdef QUENCH_SURFACE_VERTEX
    [branch] if (quenchDraw.info.w == 0.0) QUENCH_SURFACE_VERTEX(v, inst);
#endif
    return mul(quenchFrame.shadowViewProj[int(quenchDraw.info.y)], mul(inst.model, float4(v.position, 1.0)));
}
#endif

#if defined(QUENCH_STAGE_FRAGMENT)
QuenchSurfaceInput quenchSurfaceInput(QuenchVaryings v, bool front, float3 view) {
    QuenchSurfaceInput i;
    i.world = v.world;
    i.normal = normalize(v.normal) * (front ? 1.0 : -1.0);
    const float t2 = dot(v.tangent.xyz, v.tangent.xyz);
    i.tangent = float4(t2 > 1e-12 ? v.tangent.xyz * rsqrt(t2) : float3(0.0, 0.0, 0.0), v.tangent.w < 0.0 ? -1.0 : 1.0);
    i.view = view;
    i.uv = v.uv;
    i.color = v.color;
    i.custom = v.custom;
    i.pixel = v.position.xy;
    i.front = front;
#ifdef QUENCH_SURFACE_LOCAL
    i.local = v.local;
    i.axes = float3x3(v.axisX, v.axisY, v.axisZ);
    i.localNormal = normalize(mul(i.axes, i.normal));
#endif
    return i;
}
#endif

#if defined(QUENCH_ENTRY_surface_fs) || defined(QUENCH_ENTRY_surface_basic_fs) ||                                     \
    defined(QUENCH_ENTRY_surface_local_shadows_fs)
#if defined(QUENCH_ENTRY_surface_fs)
#define QUENCH_SURFACE_FS surface_fs
#elif defined(QUENCH_ENTRY_surface_basic_fs)
#define QUENCH_SURFACE_FS surface_basic_fs
#else
#define QUENCH_SURFACE_FS surface_local_shadows_fs
#endif
float4 QUENCH_SURFACE_FS(QuenchVaryings v, bool front : SV_IsFrontFace) : SV_Target0 {
    const QuenchSurfaceInput i = quenchSurfaceInput(v, front, normalize(quenchFrame.cameraPos.xyz - v.world));
    QuenchSurface s = QUENCH_SURFACE(i);
#ifndef QUENCH_SOLID_SURFACE
    if (quenchMaterial.surface.z > 0.0 && s.opacity < quenchMaterial.surface.z) discard;
    // Tinted glass absorbs the part of the light that does not pass through. Only the ink
    // over the glass scatters light like paint. Keep the original opacity for compositing,
    // the coat for reflections and the unmodified colour in the shadow passes.
    const uint pane = uint(quenchMaterial.surface.w) >> 4u;
    [branch] if (pane != 0u) {
        const float clear = float(pane) / 255.0;
        const float ink = saturate((s.opacity - clear) / (1.0 - clear));
        s.albedo *= ink / max(saturate(s.opacity), 1e-4);
    }
#endif
#ifdef QUENCH_SURFACE_SOFT
    s.opacity *= quenchClearance(i, quenchMaterial.emissive.w);
#endif
#ifndef QUENCH_SURFACE_NO_RAIN
    quenchApplyRain(s, i);
#endif
#ifndef QUENCH_SURFACE_NO_SNOW
    quenchApplySnow(s, i);
#endif
    float3 glaze;
    float through;
    float3 lit = quenchShadeLayers(s, i, glaze, through);
    float cover = saturate(s.opacity);
    [branch] if (s.coat > 0.0) {
        // What a pane's clear layer mirrors does not get thinner with the opacity of the glass under it, and what lies
        // behind the pane is dimmed by what the layer sends back.
        const float whole = 1.0 - (1.0 - cover) * through;
        lit = (lit * cover + glaze) / max(whole, 1e-3);
        cover = whole;
    }
    const float4 fog = fogAt(v.world, quenchFrame.cameraPos.xyz);
    // Behind a cloud: the image that a blended surface goes over already has the scene's clouds.
    float seen = 1.0;
    [branch] if ((uint(quenchFrame.options.w) & 1024u) != 0u) {
        const float3 clouds = quenchRayLocalShadows
                                  .SampleLevel(quenchRayLocalShadowsSampler, v.position.xy * quenchFrame.screen.zw, 0.0)
                                  .rgb;
        seen -= quenchCloudsTaken(clouds, distance(v.world, quenchFrame.cameraPos.xyz));
    }
    // An additive one brings no fog of its own: the fog in front of it is in the image.
    // coat.w: 0 or 1, for an additive material -1 or 2 (over 0.5: with the light that waves throw on it).
    if (abs(quenchMaterial.coat.w - 0.5) > 1.0) return float4(lit * ((1.0 - fog.a) * seen), cover);
    return float4(lerp(lit, fog.rgb, fog.a), cover * seen);
}
#endif

#if defined(QUENCH_ENTRY_surface_gbuffer_fs)
// The ray tracing prepass with a G-buffer (ray-traced reflections and indirect light, the denoising upscaler): the
// surface's shading normal and roughness, its albedo and metallic, cut out as in the HDR pass.
struct QuenchGbuffer {
    float4 normal : SV_Target0; // xyz: unit shading normal (world), w: roughness, plus 2 where light passes through
    float4 albedo : SV_Target1; // rgb: albedo, a: metallic
};

QuenchGbuffer surface_gbuffer_fs(QuenchVaryings v, bool front : SV_IsFrontFace) {
    // Beyond the reach of all that starts on the prepass, and deep under an open sea, the surface's own function is not
    // worth a second run: its mesh says which way it faces. What the function discards by itself is in
    // QUENCH_SURFACE_CUT(i), a call that does just that.
    [branch] if (quenchMaterial.surface.z <= 0.0 &&
                 (v.world.y < quenchFrame.shadowTransmittance.w ||
                  length(v.world - quenchFrame.cameraPos.xyz) * quenchFrame.shadowTransmittance.z >= 1.0)) {
#ifdef QUENCH_SURFACE_CUT
        QuenchSurfaceInput cut = quenchSurfaceInput(v, front, normalize(quenchFrame.cameraPos.xyz - v.world));
        QUENCH_SURFACE_CUT(cut);
#endif
        QuenchGbuffer far;
        far.normal = float4(normalize(v.normal) * (front ? 1.0 : -1.0), 1.0);
        far.albedo = float4(0.0, 0.0, 0.0, 0.0);
        return far;
    }
    const QuenchSurfaceInput i = quenchSurfaceInput(v, front, normalize(quenchFrame.cameraPos.xyz - v.world));
    QuenchSurface s = QUENCH_SURFACE(i);
    if (quenchMaterial.surface.z > 0.0 && s.opacity < quenchMaterial.surface.z) discard;
#ifndef QUENCH_SURFACE_NO_RAIN
    quenchApplyRain(s, i);
#endif
#ifndef QUENCH_SURFACE_NO_SNOW
    quenchApplySnow(s, i);
#endif
    QuenchGbuffer o;
    // The rays and the screen's reflections follow the lobe on top.
    o.normal = float4(s.normal, saturate(s.coat > 0.05 ? s.coatRoughness : s.roughness));
#ifdef QUENCH_SURFACE_BACKLIGHT
    // A leaf is lit from both sides and has no mirror image of its own.
    if (QUENCH_SURFACE_BACKLIGHT > 0.0) o.normal.w += 2.0;
#endif
    o.albedo = float4(saturate(s.albedo), saturate(s.metallic));
#if defined(QUENCH_SURFACE_TRACED_SUN) && defined(QUENCH_SURFACE_BACKLIGHT)
    // A nonmetallic cutout can represent an entire crown. During path tracing, carry its sun exposure
    // in the unused metallic channel and sky exposure in the normal length. The tag is local to this
    // prepass, so ordinary reflections, shadow maps and temporal upscaling still see the usual layout.
    if ((uint(quenchFrame.options.w) & 2048u) != 0u && o.normal.w > 1.5 && s.metallic == 0.0 &&
        quenchMaterial.surface.z > 0.0) {
        o.normal.w += 2.0;
        o.normal.xyz = normalize(s.normal) * (1.0 + saturate(s.occlusion));
        o.albedo.a = saturate(luminance(QUENCH_SURFACE_TRACED_SUN(i, float3(1.0, 1.0, 1.0))));
    }
#endif
    return o;
}
#endif

#if defined(QUENCH_ENTRY_surface_shadow_fs)
// The depth pass of a cascade for cut-out casters: no depth where the surface is cut out (MaterialDesc::alphaCutoff),
// and for translucent casters dithered into the depth map (MaterialUniforms::emissive.w), where the ordered dither
// is above the opacity.
void surface_shadow_fs(QuenchVaryings v, bool front : SV_IsFrontFace) {
    const QuenchSurface s = QUENCH_SURFACE(quenchSurfaceInput(v, front, quenchFrame.sunDir.xyz));
    if (quenchMaterial.surface.z > 0.0 && s.opacity < quenchMaterial.surface.z) discard;
    if (quenchMaterial.emissive.w > 0.5 && saturate(s.opacity) <= bayer4(v.position.xy)) discard;
}
#endif

#if defined(QUENCH_ENTRY_surface_transmittance_fs)
// The transmittance map of a cascade, blended by multiplying rgb and keeping the largest alpha: the light the
// surface lets through (quenchTransmittance) and 1 - its depth.
float4 surface_transmittance_fs(QuenchVaryings v, bool front : SV_IsFrontFace) : SV_Target0 {
    const QuenchSurface s = QUENCH_SURFACE(quenchSurfaceInput(v, front, quenchFrame.sunDir.xyz));
    if (quenchMaterial.surface.z > 0.0 && s.opacity < quenchMaterial.surface.z) discard;
    return float4(quenchTransmittance(s), saturate(1.0 - v.position.z));
}
#endif

#endif
#endif
