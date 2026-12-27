#ifndef QUENCH_SURFACE_HLSLI
#define QUENCH_SURFACE_HLSLI

// Surface shaders: how a material looks, written by the engine (the standard surface) or by a game, and lit by the
// engine (sun with cascaded or ray-traced shadows, local lights, sky ambient and reflections with ray-traced
// occlusion where it runs, fog). A surface shader is one HLSL file built with quench_add_shaders(... ENTRIES
// surface_vs:vertex surface_fs:fragment) and registered with quench::render::Renderer::addSurface (docs/render.md):
//
//   #include "quench/Surface.hlsli"
//   #if defined(QUENCH_STAGE_FRAGMENT) // the material, the textures and the lighting exist in the fragment stage only
//   QuenchSurface checker(QuenchSurfaceInput i) {
//       QuenchSurface s = quenchStandardSurface(i);
//       s.albedo *= fmod(floor(i.world.x) + floor(i.world.z), 2.0) == 0.0 ? 1.0 : 0.5;
//       return s;
//   }
//   #endif
//   #define QUENCH_SURFACE checker
//   #include "quench/SurfaceEntries.hlsli"
//
// Optional: QUENCH_SURFACE_VERTEX names a function `void f(inout QuenchVertexIn v, InstanceData instance)` that moves
// the vertex in object space before the transform (wind, procedural animation); then also build the entry
// surface_shadow_vs:vertex and pass it as SurfaceDesc::shadowVertexShader, so the shadows move with it.
//
// Optional: QUENCH_SURFACE_LOCAL, defined before this file is included, gives the function the point and the normal in
// the mesh's own frame and that frame's axes (QuenchSurfaceInput::local, localNormal, axes), for what sticks to a moving
// object: drops, dirt, wear. The world position is no finer than .25 mm two kilometres from the origin.
//
// Shadows of cut-out and translucent materials run the surface function too, in the cascades' passes: build
// surface_shadow_fs:fragment and surface_transmittance_fs:fragment and pass them as SurfaceDesc::shadowFragmentShader
// and transmittanceShader, so that their holes and opacity are the surface's own (without them the standard surface's
// opacity is used). There, QuenchSurfaceInput::view points toward the sun and pixel is the shadow map texel.
//
// Optional: the entry surface_basic_fs:fragment, passed as SurfaceDesc::basicFragmentShader, is surface_fs without
// the area lights and anisotropy (QUENCH_SURFACE_FULL is 0 in it); the renderer draws with it in frames without area
// lights and for materials without anisotropy, which then pay nothing for those paths.
//
// Optional: the entry surface_local_shadows_fs:fragment, passed as SurfaceDesc::localShadowFragmentShader, is
// surface_fs with the local lights' shadow maps (QUENCH_SURFACE_LOCAL_SHADOWS is 1 in it; RenderSettings::
// localShadowMapSize, where those shadows are not ray traced); the renderer draws with it in frames with such maps.
// Without it the surface's local lights stay unshadowed there, and the other variants pay nothing for the maps.
//
// Optional: the surface's function also shades its ray hits (traced reflections, indirect light, the probe grid, the
// path tracer) when the game lists the file in quench_add_ray_hits() and passes that set and the surface's number
// in it as SurfaceDesc::rayHitShaders and rayHit. There QUENCH_SURFACE_HIT is 1: the function sees the hit (view
// toward the ray's origin, pixel 0), the material and its textures as the hits' 256 x 256 copies without mip levels
// (every Sample reads level 0), and ddx, ddy and fwidth are 0. A surface that declares resources of its own keeps
// them out of the hits with #if !QUENCH_SURFACE_HIT. Without it the hits take the standard surface.
//
// With rain (RenderSettings::rain) the entries make the surface wet after its function by its material's wetness,
// puddles and water (quenchApplyRain below; not in ray hits); a file that defines QUENCH_SURFACE_NO_RAIN before
// including quench/SurfaceEntries.hlsli keeps its surface as the function makes it. With snow (RenderSettings::snow)
// they then lay the snow cover on it by its material's snow (quenchApplySnow); QUENCH_SURFACE_NO_SNOW keeps it bare.

#ifndef QUENCH_SURFACE_HIT
#define QUENCH_SURFACE_HIT 0
#endif
#if defined(QUENCH_ENTRY_surface_basic_fs)
#define QUENCH_SURFACE_FULL 0
#else
#define QUENCH_SURFACE_FULL 1
#endif
#if defined(QUENCH_ENTRY_surface_local_shadows_fs)
#define QUENCH_SURFACE_LOCAL_SHADOWS 1
#else
#define QUENCH_SURFACE_LOCAL_SHADOWS 0
#endif

#include "quench/AreaLights.hlsli"
#include "quench/Brdf.hlsli"
#include "quench/Clouds.hlsli"
#include "quench/Common.hlsli"
#include "quench/Fog.hlsli"
#include "quench/Frame.hlsli"
#include "quench/Gather.hlsli"
#include "quench/Probes.hlsli"
#include "quench/Rain.hlsli"
#include "quench/Shadows.hlsli"
#include "quench/Sky.hlsli"
#include "quench/WaterLight.hlsli"

// The engine's vertex (quench::render::Vertex): 64 bytes.
struct QuenchVertexIn {
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float4 color : TEXCOORD3;
    float4 tangent : TEXCOORD4; // xyz along +u, w: the bitangent's sign (Vertex::tangent)
};

struct QuenchVaryings {
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float4 color : TEXCOORD3;   // vertex color times InstanceDesc::color
    float4 custom : TEXCOORD4;  // InstanceDesc::custom
    float4 tangent : TEXCOORD5; // world tangent, w: the bitangent's sign (mirroring transforms included)
#if defined(QUENCH_SURFACE_LOCAL) && !QUENCH_SURFACE_HIT
    float3 local : TEXCOORD6; // the vertex as drawn (skinned, moved by QUENCH_SURFACE_VERTEX), before the transform
    nointerpolation float3 axisX : TEXCOORD7; // unit world directions of the mesh's axes
    nointerpolation float3 axisY : TEXCOORD8;
    nointerpolation float3 axisZ : TEXCOORD9;
#endif
};

// What a surface function gets for a pixel.
struct QuenchSurfaceInput {
    float3 world;   // position (m)
    float3 normal;  // unit geometric normal (interpolated), turned toward the viewer on back faces
    float4 tangent; // unit world tangent along +u, w: bitangent = w * cross(normal, tangent) (toward -v)
    float3 view;    // unit direction toward the camera
    float2 uv;
    float4 color;  // vertex color times InstanceDesc::color
    float4 custom; // InstanceDesc::custom
    float2 pixel;  // render target position (pixels)
    bool front;
#if defined(QUENCH_SURFACE_LOCAL) && !QUENCH_SURFACE_HIT
    float3 local;       // position in the mesh's own frame, in its units
    float3 localNormal; // the normal above in that frame
    float3x3 axes;      // rows: unit world directions of its x, y and z. mul(d, axes): a direction from it to the world,
                        // mul(axes, d): back, exact for transforms without shear
#endif
};

// What a surface function returns; lit by quenchShade.
struct QuenchSurface {
    float3 albedo;   // linear
    float opacity;   // 0..1: alpha blended materials and their shadows; alpha tested with MaterialDesc::alphaCutoff
    float roughness; // perceptual, 0..1
    float metallic;
    float3 normal;   // unit shading normal (world)
    float3 emissive; // linear radiance, added after lighting
    float occlusion; // ambient occlusion of the indirect light, 0..1
    // Anisotropic GGX (MaterialDesc::anisotropy): 0 isotropic, up to 1 where the roughness along anisotropyDirection
    // (world, made perpendicular to the normal when lit) is 1.
    float anisotropy;
    float3 anisotropyDirection;
    // Multiplier on the albedo for the light that comes through a thin sheet. Used where the surface defines
    // QUENCH_SURFACE_BACKLIGHT, the share that passes.
    float3 backlightTint;
    // The clear layer over the surface (MaterialDesc::clearCoat): its share, 0: none, its perceptual roughness and what
    // it reflects seen straight on.
    float coat;
    float coatRoughness;
    float coatReflectance;
};

#if defined(QUENCH_STAGE_FRAGMENT)
// In a ray hit the trace shader provides quenchMaterial, quenchTexture0..3 and quenchSampler0..3 (RayHit.hlsli).
#if !QUENCH_SURFACE_HIT
cbuffer QuenchLightBlock : QUENCH_UNIFORM(1) {
    LightUniforms quenchLights;
};
cbuffer QuenchMaterialBlock : QUENCH_UNIFORM(2) {
    MaterialUniforms quenchMaterial;
};
Texture2DArray<float> quenchShadowMap : QUENCH_TEXTURE(0);
SamplerState quenchShadowSampler : QUENCH_SAMPLER(0);
Texture2D<float4> quenchTexture0 : QUENCH_TEXTURE(1);
SamplerState quenchSampler0 : QUENCH_SAMPLER(1);
Texture2D<float4> quenchTexture1 : QUENCH_TEXTURE(2);
SamplerState quenchSampler1 : QUENCH_SAMPLER(2);
Texture2D<float4> quenchTexture2 : QUENCH_TEXTURE(3);
SamplerState quenchSampler2 : QUENCH_SAMPLER(3);
Texture2D<float4> quenchTexture3 : QUENCH_TEXTURE(4);
SamplerState quenchSampler3 : QUENCH_SAMPLER(4);
Texture2DArray<float4> quenchTransmittanceMap : QUENCH_TEXTURE(5);
SamplerState quenchTransmittanceSampler : QUENCH_SAMPLER(5);
// Ray-traced sun visibility (rgb) and ambient occlusion (a) at the render size (FrameUniforms::options.w); white where
// nothing was traced (transparent surfaces, game passes that bind it so).
Texture2D<float4> quenchRayMask : QUENCH_TEXTURE(6);
SamplerState quenchRayMaskSampler : QUENCH_SAMPLER(6);
// Ray-traced (or screen-space) reflections (rgb radiance, a: weight or confidence), indirect light (rgb: irradiance /
// pi) and the shadows of up to
// four local lights (one channel each) at the render size, and the probe grid's atlases (quench/Probes.hlsli);
// FrameUniforms::options.w says which are read.
Texture2D<float4> quenchRayReflections : QUENCH_TEXTURE(7);
SamplerState quenchRayReflectionsSampler : QUENCH_SAMPLER(7);
Texture2D<float4> quenchRayIndirect : QUENCH_TEXTURE(8);
SamplerState quenchRayIndirectSampler : QUENCH_SAMPLER(8);
// The blended surfaces find something else at sampler 9: where the clouds that already lie over the image are along the
// view rays (quenchCloudsTaken in quench/Clouds.hlsli; FrameUniforms::options.w bit 10).
Texture2D<float4> quenchRayLocalShadows : QUENCH_TEXTURE(9);
SamplerState quenchRayLocalShadowsSampler : QUENCH_SAMPLER(9);
Texture2D<float4> quenchProbeIrradianceAtlas : QUENCH_TEXTURE(10);
SamplerState quenchProbeSampler : QUENCH_SAMPLER(10);
Texture2D<float4> quenchProbeDistanceAtlas : QUENCH_TEXTURE(11);
SamplerState quenchProbeDistanceSampler : QUENCH_SAMPLER(11);
// The area lights' table (quench/AreaLights.hlsli), read with Load.
Texture2DArray<float4> quenchAreaTable : QUENCH_TEXTURE(12);
SamplerState quenchAreaSampler : QUENCH_SAMPLER(12);
// The local lights' shadow maps (quenchLocalShadows), read where FrameUniforms::localShadows.x is not 0.
Texture2DArray<float> quenchLocalShadowMaps : QUENCH_TEXTURE(13);
SamplerState quenchLocalShadowSampler : QUENCH_SAMPLER(13);
// The weather maps (the clouds' shadow, the rain's maps: quench/Clouds.hlsli, quench/Rain.hlsli) and the sky cube,
// read where FrameUniforms::cloudShadow.w, rain.x and skyCube.x are not 0.
Texture2D<float4> quenchCloudShadowMap : QUENCH_TEXTURE(14);
SamplerState quenchCloudShadowSampler : QUENCH_SAMPLER(14);
TextureCube<float4> quenchSkyCube : QUENCH_TEXTURE(15);
SamplerState quenchSkyCubeSampler : QUENCH_SAMPLER(15);
#endif

// True when the material has texture n (MaterialDesc::textures); unset textures sample white.
bool quenchHasTexture(int n) { return (uint(quenchMaterial.surface.w) & (1u << uint(n))) != 0u; }

#if !QUENCH_SURFACE_HIT

// The set of lights that reach the screen tile of a pixel (LightUniforms::tiles), and whether light k is in it.
uint3 quenchLightTile(float2 pixel) {
    const float2 uv = saturate(pixel * quenchFrame.screen.zw);
    const int x = min(int(uv.x * float(QUENCH_LIGHT_TILES_X)), QUENCH_LIGHT_TILES_X - 1);
    const int y = min(int(uv.y * float(QUENCH_LIGHT_TILES_Y)), QUENCH_LIGHT_TILES_Y - 1);
    const float3 set = quenchLights.tiles[y * QUENCH_LIGHT_TILES_X + x].xyz;
    return uint3(uint(set.x), uint(set.y), uint(set.z));
}
bool quenchLightInTile(uint3 tile, int k) {
    const int word = k / QUENCH_LIGHT_TILE_BITS;
    const uint bits = word == 0 ? tile.x : (word == 1 ? tile.y : tile.z);
    return ((bits >> uint(k - word * QUENCH_LIGHT_TILE_BITS)) & 1u) != 0u;
}

// In a frame with local light shadow maps (FrameUniforms::localShadows.x is not 0): the shadows of the point and spot
// lights that have them, in their channels (LocalLight::cone.y = channel + 1), 1 = lit. Area lights' maps are read in
// a screen-space pass (src/render/shaders/localshadow.hlsl), which opaque surfaces read as traced shadows; here they
// are lit.
float4 quenchLocalShadows(Texture2DArray<float> maps, SamplerState s, float3 P, float3 N) {
    float4 lit = float4(1.0, 1.0, 1.0, 1.0);
    const int lights = int(quenchLights.count.x);
    for (int k = 0; k < lights; ++k) {
        const LocalLight light = quenchLights.lights[k];
        if (light.cone.y <= 0.0 || int(light.color.w) >= QUENCH_LIGHT_RECT) continue;
        const int c = int(light.cone.y) - 1;
        const float v = quenchLocalShadow(maps, s, light, P, N);
        lit = min(lit, float4(c == 0 ? v : 1.0, c == 1 ? v : 1.0, c == 2 ? v : 1.0, c == 3 ? v : 1.0));
    }
    return lit;
}
#endif

// The shading normal of a tangent-space normal map texel (glTF's encoding: xyz * 0.5 + 0.5, +y toward -v) in the
// frame of the input's normal and tangent; the geometric normal where the tangent gives no frame.
float3 quenchNormalFromMap(QuenchSurfaceInput i, float3 texel) {
    const float3 n = texel * 2.0 - 1.0;
    const float3 t = i.tangent.xyz - i.normal * dot(i.normal, i.tangent.xyz);
    const float t2 = dot(t, t);
    if (t2 < 1e-8) return i.normal;
    const float3 T = t * rsqrt(t2);
    const float3 B = cross(i.normal, T) * i.tangent.w;
    const float3 N = T * n.x + B * n.y + i.normal * n.z;
    const float n2 = dot(N, N);
    return n2 > 1e-8 ? N * rsqrt(n2) : i.normal;
}

// The share of the surroundings' light that a bake leaves a surface (a leaf inside a crown, the ground under it), for
// its occlusion: all of the bake's shade where nothing else knows what stands around, little of it where the frame's
// rays see that themselves (the screen's probes within their range, or a ray's own hit).
float quenchBakedShade(float share, float3 world) {
#if QUENCH_SURFACE_HIT
    return 1.0;
#else
    const bool seen = (uint(quenchFrame.options.w) & 512u) != 0u;
    return seen ? lerp(share, 1.0, 0.85 * quenchGatherNear(world)) : share;
#endif
}

// The standard surface: base color times texture 0 (sRGB) and the vertex color, roughness and metallic times the
// green and blue channels of texture 1 (glTF's metallic-roughness layout), the normal map of texture 2 (tangent
// space), emissive times texture 3 (sRGB); the material's anisotropy along the vertex tangent turned by its rotation.
QuenchSurface quenchStandardSurface(QuenchSurfaceInput i) {
    QuenchSurface s;
    const float4 base = quenchMaterial.baseColor * quenchTexture0.Sample(quenchSampler0, i.uv) * i.color;
    const float4 mr = quenchTexture1.Sample(quenchSampler1, i.uv);
    s.albedo = base.rgb;
    s.opacity = base.a;
    s.roughness = saturate(quenchMaterial.surface.x * mr.g);
    s.metallic = saturate(quenchMaterial.surface.y * mr.b);
    s.normal = i.normal;
    [branch] if (quenchHasTexture(2)) {
        s.normal = quenchNormalFromMap(i, quenchTexture2.Sample(quenchSampler2, i.uv).rgb);
    }
    s.emissive = quenchMaterial.emissive.rgb * quenchTexture3.Sample(quenchSampler3, i.uv).rgb;
    s.occlusion = 1.0;
    s.backlightTint = float3(1.0, 1.0, 1.0);
    s.anisotropyDirection = i.tangent.xyz;
#if QUENCH_SURFACE_FULL
    s.anisotropy = quenchMaterial.shading.x;
    [branch] if (s.anisotropy > 0.0) {
        const float3 B = cross(i.normal, i.tangent.xyz) * i.tangent.w;
        s.anisotropyDirection = i.tangent.xyz * quenchMaterial.shading.y + B * quenchMaterial.shading.z;
    }
#else
    s.anisotropy = 0.0;
#endif
    s.coat = quenchMaterial.coat.x;
    s.coatRoughness = quenchMaterial.coat.y;
    s.coatReflectance = quenchMaterial.coat.z;
    return s;
}

// The sun's light a translucent caster lets through (quenchTransmittanceOf).
float3 quenchTransmittance(QuenchSurface s) { return quenchTransmittanceOf(s.albedo, s.opacity); }

#if !QUENCH_SURFACE_HIT

// How far a blended surface with a MaterialDesc::softness lies in front of what stands behind it, as a share of `metres`
// along the view: 0 where it touches it, 1 from there on. 1 too where the frame has no copy of the depth.
float quenchClearance(QuenchSurfaceInput i, float metres) {
    [branch] if (quenchMaterial.emissive.w <= 0.0) return 1.0;
    // The transparent surfaces find that copy where the opaque ones have their traced indirect light.
    const float z = quenchRayIndirect.Load(int3(int2(i.pixel), 0)).r;
    const float here = dot(i.world - quenchFrame.cameraPos.xyz, quenchFrame.cameraFwd.xyz);
    const float there = z > 0.0 ? quenchFrame.cameraFwd.w / z : 1e9;
    return smoothstep(0.0, max(metres, 1e-3), there - here);
}

// The rain on a surface (docs/weather.md, "Wetness and puddles"), where the rain has reached it lately (the rain
// occlusion map's memory: quenchRainExposureLately) and by its material's MaterialUniforms::weather: wet surfaces
// darker (less where metallic) and glossier, standing water in the hollows of up-facing materials with puddles
// (quenchPuddleHeight), and on it and on water the rings of the drops falling now. The surface entries call it after
// the surface function (also for the G-buffer, so traced and screen-space reflections see the wet surface); a surface
// file that defines QUENCH_SURFACE_NO_RAIN before including quench/SurfaceEntries.hlsli keeps its surface as it is,
// and one that calls it itself may change what it gets.
void quenchApplyRain(inout QuenchSurface s, QuenchSurfaceInput i) {
    [branch] if (quenchFrame.rain.x <= 0.0 || quenchFrame.rain.w <= 0.0 || quenchMaterial.shading.w > 0.5) return;
    const float3 m = quenchMaterial.weather.xyz;
    [branch] if (m.x <= 0.0 && m.y <= 0.0 && m.z <= 0.0) return;
    const float3 lookup = i.world + i.normal * 0.3;
    const float exposed = quenchRainExposureLately(quenchCloudShadowMap, quenchCloudShadowSampler, lookup);
    const float4 w = quenchWetnessAt(quenchCloudShadowMap, quenchCloudShadowSampler, i.world.xz);
    const float up = saturate(i.normal.y);
    float water = 0.0;
    if (m.z > 0.5) {
        water = 1.0;
    } else {
        const float porous = 1.0 - s.metallic;
        const float wet = saturate(w.r * m.x) * exposed * lerp(0.6, 1.0, up);
        s.albedo *= lerp(1.0, 0.55, wet * porous);
        s.roughness = lerp(s.roughness, min(s.roughness, max(0.12, s.roughness * 0.4)), wet);
        [branch] if (m.y > 0.0 && up > 0.9) {
            const float level = 0.42 * saturate(w.g * m.y) * exposed;
            const float h = quenchPuddleHeight(i.world.xz);
            water = smoothstep(h - 0.02, h + 0.02, level) * smoothstep(0.9, 0.98, up);
            s.albedo *= lerp(1.0, 0.7, water * porous);
            s.roughness = lerp(s.roughness, 0.02, water);
            s.metallic = lerp(s.metallic, 0.0, water);
            s.normal = normalize(lerp(s.normal, i.normal, water));
        }
    }
    // The drops that fall now: what reaches the point at this moment.
    const float rain = water > 0.0 ? w.b * w.a * quenchRainExposure(quenchCloudShadowMap, quenchCloudShadowSampler, lookup)
                                   : 0.0;
    [branch] if (water > 0.0 && rain > 0.02) {
        // The drops' rings near the camera; farther away, where they are finer than the pixels, a duller mirror.
        const float reach = quenchRippleReach(distance(i.world, quenchFrame.cameraPos.xyz));
        [branch] if (reach > 0.0) {
            const float2 slope = quenchRipples(i.world.xz, quenchFrame.cameraPos.w, rain) * (water * reach);
            s.normal = normalize(s.normal - float3(slope.x, 0.0, slope.y));
        }
        s.roughness = lerp(s.roughness, max(s.roughness, quenchRippleRoughness(rain)), water * (1.0 - reach));
    }
}

// The snow on a surface (docs/weather.md, "Snow"): the weather's snow cover where the snow has reached it lately (the
// rain occlusion map's memory) on its up-facing parts (quenchSnowAmount, by its geometric normal), by its material's
// MaterialUniforms::weather.w: white, rough and matte, its normal map and emission hidden. Water takes none. The
// surface entries call it after quenchApplyRain (also for the G-buffer); a surface file that defines
// QUENCH_SURFACE_NO_SNOW before including quench/SurfaceEntries.hlsli keeps its surface as it is, and one that calls it
// itself may change what it gets.
void quenchApplySnow(inout QuenchSurface s, QuenchSurfaceInput i) {
    [branch] if (quenchFrame.snow.x <= 0.0 || quenchMaterial.shading.w > 0.5) return;
    const float m = quenchMaterial.weather.w;
    [branch] if (m <= 0.0) return;
    const float cover = quenchSnowAt(quenchCloudShadowMap, quenchCloudShadowSampler, i.world.xz) * m;
    [branch] if (cover <= 0.0) return;
    const float exposed =
        quenchRainExposureLately(quenchCloudShadowMap, quenchCloudShadowSampler, i.world + i.normal * 0.3);
    const float amount =
        quenchSnowAmount(i.world, i.normal, cover * exposed, distance(i.world, quenchFrame.cameraPos.xyz));
    [branch] if (amount <= 0.0) return;
    s.albedo = lerp(s.albedo, float3(0.82, 0.85, 0.9), amount);
    s.roughness = lerp(s.roughness, 0.7, amount);
    s.metallic = lerp(s.metallic, 0.0, amount);
    s.normal = normalize(lerp(s.normal, i.normal, amount));
    s.emissive *= 1.0 - amount;
    s.anisotropy *= 1.0 - amount;
}

#ifdef QUENCH_SURFACE_BACKLIGHT
float3 quenchBacklight(QuenchSurface s) {
    return saturate(s.albedo * s.backlightTint * saturate(QUENCH_SURFACE_BACKLIGHT));
}
#endif

// What a surface reflects seen straight on. A pigment or a tinted glass under a clear layer has about the layer's own
// refractive index: nothing is reflected where they meet, and the layer's highlight is the only one.
float3 quenchReflectance(QuenchSurface s) {
    return lerp((float3)(0.04 * (1.0 - s.coat)), s.albedo, s.metallic);
}

// Light from one direction L with irradiance E on a surface facing it (GGX specular, anisotropic where the surface
// is, Lambert diffuse).
float3 quenchDirectLight(QuenchSurface s, float3 V, float3 L, float3 E) {
    const float3 N = s.normal;
    const float NdotL = saturate(dot(N, L));
#ifdef QUENCH_SURFACE_BACKLIGHT
    // Thin leaves transmit light from the far side. E already includes
    // the light's visibility, including cloud and tinted caster shadows.
    if (NdotL <= 0.0) {
        const float forward = saturate(-dot(L, V));
        const float phase = 0.56 + 1.36 * forward * forward * forward;
        return E * quenchBacklight(s) * (saturate(-dot(N, L)) * phase / QUENCH_PI);
    }
#else
    if (NdotL <= 0.0) return float3(0.0, 0.0, 0.0);
#endif
    const float3 H = normalize(L + V);
    const float NdotV = max(dot(N, V), 1e-3);
    const float NdotH = saturate(dot(N, H));
    const float3 F0 = quenchReflectance(s);
    const float3 F = fresnelSchlick(F0, saturate(dot(V, H)));
    const float3 kd = (1.0 - F) * (1.0 - s.metallic);
#if QUENCH_SURFACE_FULL
    [branch] if (s.anisotropy > 0.0) {
        float3 T, B;
        ggxAnisotropicFrame(N, s.anisotropyDirection, T, B);
        const float spec = ggxSpecAnisotropic(N, T, B, V, L, ggxAnisotropicAlpha(s.roughness, s.anisotropy));
        return (kd * s.albedo / QUENCH_PI + F * spec) * E * NdotL;
    }
#endif
    return (kd * s.albedo / QUENCH_PI + F * ggxSpec(NdotH, NdotV, NdotL, s.roughness)) * E * NdotL;
}

// The specular part of quenchDirectLight alone.
float3 quenchDirectSpecular(QuenchSurface s, float3 V, float3 L, float3 E) {
    const float3 N = s.normal;
    const float NdotL = saturate(dot(N, L));
    if (NdotL <= 0.0) return float3(0.0, 0.0, 0.0);
    const float3 H = normalize(L + V);
    const float NdotV = max(dot(N, V), 1e-3);
    const float3 F0 = quenchReflectance(s);
    const float3 F = fresnelSchlick(F0, saturate(dot(V, H)));
#if QUENCH_SURFACE_FULL
    [branch] if (s.anisotropy > 0.0) {
        float3 T, B;
        ggxAnisotropicFrame(N, s.anisotropyDirection, T, B);
        return F * ggxSpecAnisotropic(N, T, B, V, L, ggxAnisotropicAlpha(s.roughness, s.anisotropy)) * E * NdotL;
    }
#endif
    return F * ggxSpec(saturate(dot(N, H)), NdotV, NdotL, s.roughness) * E * NdotL;
}

// The highlight of a light in the clear layer over a surface (quenchDirectLight's arguments).
float3 quenchCoatLight(QuenchSurface s, float3 V, float3 L, float3 E) {
    const float NdotL = saturate(dot(s.normal, L));
    if (NdotL <= 0.0) return float3(0.0, 0.0, 0.0);
    const float3 H = normalize(L + V);
    const float F = s.coatReflectance + (1.0 - s.coatReflectance) * pow(1.0 - saturate(dot(V, H)), 5.0);
    const float NdotV = max(dot(s.normal, V), 1e-3);
    return E * (s.coat * F * NdotL * ggxSpec(saturate(dot(s.normal, H)), NdotV, NdotL, s.coatRoughness));
}

// Surfaces rougher than this show no lamp's image (LightDesc::highlightRange), smoother ones more of it, all of it
// from 0.08 below.
#define QUENCH_LAMP_IMAGE_ROUGHNESS 0.3

// The image of a lamp in a surface: the GGX highlight of a sphere of `radius` at `toLamp` from the surface that
// sends the intensity I (irradiance at 1 m) toward it. The light comes from the sphere's point nearest the mirror
// direction, and the peak is lowered by how much wider the sphere makes the lobe, so that the light it reflects
// stays (the representative point of Karis 2013; a half vector turns half as far as the light's direction). A
// mirror shows the lamp's disc, a wet floor a streak toward the viewer. No diffuse light.
float3 quenchLampHighlight(QuenchSurface s, float3 V, float3 toLamp, float radius, float3 I) {
    const float3 N = s.normal;
    const float3 R = reflect(-V, N);
    const float3 toRay = dot(toLamp, R) * R - toLamp;
    const float3 nearest = toLamp + toRay * saturate(radius * rsqrt(max(dot(toRay, toRay), 1e-8)));
    const float3 L = normalize(nearest);
    const float NdotL = saturate(dot(N, L));
    if (NdotL <= 0.0) return float3(0.0, 0.0, 0.0);
    const float3 H = normalize(L + V);
    const float NdotV = max(dot(N, V), 1e-3);
    const float d2 = max(dot(toLamp, toLamp), 1e-4);
    const float alpha = max(s.roughness * s.roughness, 0.002);
    const float keep = alpha / min(alpha + 0.5 * radius * rsqrt(d2), 1.0);
    const float3 F0 = quenchReflectance(s);
    const float3 F = fresnelSchlick(F0, saturate(dot(V, H)));
    return F * ggxSpec(saturate(dot(N, H)), NdotV, NdotL, s.roughness) * (I * (keep * keep * NdotL / d2));
}

#ifdef QUENCH_SURFACE_SUN_FILTER
// A material can filter the sun's visibility on a receiver, e.g. under a layer of water.
float QUENCH_SURFACE_SUN_FILTER(QuenchSurfaceInput i, float visibility);
#endif

#ifdef QUENCH_SURFACE_TRACED_SUN
// The same for the sunlight that rays let through. They start at the depth of the image and give none to what faces
// away from the sun there: a picture of a tree that turns to the camera decides for itself how it is lit.
float3 QUENCH_SURFACE_TRACED_SUN(QuenchSurfaceInput i, float3 visibility);
#endif

#ifdef QUENCH_SURFACE_ENVIRONMENT
// A local environment returns incoming specular radiance and its weight. Adjust the low-frequency
// diffuse field in place. Local occlusion, screen hits and traced reflection confidence still apply.
float4 QUENCH_SURFACE_ENVIRONMENT(QuenchSurfaceInput i, QuenchSurface s, float3 R, float roughness,
                                  float3 sunlight, inout float3 ambient);
#endif

// The engine's lighting of a surface: the sun with its shadows, the local and area lights, the sky as ambient and as
// a reflection blurred toward the ambient with roughness (TrailForge's shadeSplitEnv without its game terms). The
// shape of an area light (MaterialUniforms::shading.w) shows its radiance only, on its emitting faces.
//
// In two layers: the result is the surface's light as it comes through the clear layer over it (all of it without
// one), `glaze` what that layer reflects itself and `through` the share of the light that passes it.
float3 quenchShadeLayers(QuenchSurface s, QuenchSurfaceInput i, out float3 glaze, out float through) {
    glaze = float3(0.0, 0.0, 0.0);
    through = 1.0;
#if QUENCH_SURFACE_FULL
    [branch] if (quenchMaterial.shading.w > 0.5) return i.front || quenchMaterial.shading.w > 1.5 ? s.emissive : 0.0;
#endif
    const float3 V = i.view;
    const float3 N = s.normal;
    const float NdotV = max(dot(N, V), 1e-3);
    // An anisotropic lobe reflects the sky and the area lights around its bent normal, with the mean roughness.
    float3 lobeNormal = N;
    float lobeRoughness = s.roughness;
#if QUENCH_SURFACE_FULL
    [branch] if (s.anisotropy > 0.0) {
        float3 T, B;
        ggxAnisotropicFrame(N, s.anisotropyDirection, T, B);
        lobeNormal = ggxAnisotropicNormal(N, B, V, s.roughness, s.anisotropy);
        const float2 alpha = ggxAnisotropicAlpha(s.roughness, s.anisotropy);
        lobeRoughness = sqrt(sqrt(alpha.x * alpha.y));
    }
#endif
    const bool coated = s.coat > 0.0;
    const float3 du = ddx(N), dv = ddy(N);
#if !QUENCH_SURFACE_HIT
    const float3 across = abs(ddx(i.world)) + abs(ddy(i.world));
    const float footprint = max(across.x, max(across.y, across.z)); // of the pixel on the surface (m)
#endif
    // What a smooth lobe on top shows: the surface itself, or the clear layer.
    QuenchSurface top = s;
    [branch] if (coated) {
        // Where the normal turns within the pixel, the sharp lobe is as wide as the turn (Tokuyoshi and Kaplanyan 2019):
        // else the sun's image on rails and edges flickers from frame to frame.
        const float a = s.coatRoughness * s.coatRoughness;
        const float turned = min(0.5 * (dot(du, du) + dot(dv, dv)), 0.18);
        s.coatRoughness = sqrt(sqrt(saturate(a * a + turned)));
        top.roughness = s.coatRoughness;
        top.metallic = 0.0;
        top.coat = 0.0;
    }
    float shadow = 1.0;
    float3 color = float3(0.0, 0.0, 0.0);
    const uint rayTraced = uint(quenchFrame.options.w);
    float4 rayMask = float4(1.0, 1.0, 1.0, 1.0);
    [branch] if (rayTraced != 0u) {
        rayMask = quenchRayMask.SampleLevel(quenchRayMaskSampler, i.pixel * quenchFrame.screen.zw, 0.0);
    }
    // The sun's light under the clouds' shadow, with either kind of shadows below.
    float3 sun = quenchFrame.sunColor.rgb;
    [branch] if (quenchFrame.cloudShadow.w > 0.0) {
        sun *= quenchCloudShadow(quenchCloudShadowMap, quenchCloudShadowSampler, i.world);
    }
    [branch] if (quenchFrame.sunDir.w > 0.0 && (rayTraced & 1u) != 0u) {
#ifdef QUENCH_SURFACE_TRACED_SUN
        rayMask.rgb = saturate(QUENCH_SURFACE_TRACED_SUN(i, rayMask.rgb));
#endif
        color += quenchDirectLight(s, V, quenchFrame.sunDir.xyz, sun * rayMask.rgb);
        [branch] if (coated) glaze += quenchCoatLight(s, V, quenchFrame.sunDir.xyz, sun * rayMask.rgb);
        shadow = luminance(rayMask.rgb);
    } else if (quenchFrame.sunDir.w > 0.0) {
        float3 receiver = i.normal;
#ifdef QUENCH_SURFACE_BACKLIGHT
        // Bias a thin receiver towards the incident side. Offsetting towards the viewer
        // instead can put the lookup behind the very leaf we want to light.
        if (QUENCH_SURFACE_BACKLIGHT > 0.0)
            receiver *= clamp(4.0 * dot(receiver, quenchFrame.sunDir.xyz), -1.0, 1.0);
#endif
        shadow = shadowFactor(quenchShadowMap, quenchShadowSampler, i.world, receiver);
#ifdef QUENCH_SURFACE_SUN_FILTER
        shadow = saturate(QUENCH_SURFACE_SUN_FILTER(i, shadow));
#endif
        // Two calls, not one with a tinted radiance: merged, the compiler orders the products differently and frames
        // without translucent casters change by a few levels.
        [branch] if (shadow > 0.0 && quenchFrame.shadowTransmittance.x > 0.0) {
            const float3 t = shadowTransmittance(quenchTransmittanceMap, quenchTransmittanceSampler, i.world, receiver);
            color += quenchDirectLight(s, V, quenchFrame.sunDir.xyz, sun * shadow * t);
            shadow *= luminance(t);
        } else {
            color += quenchDirectLight(s, V, quenchFrame.sunDir.xyz, sun * shadow);
        }
        [branch] if (coated) glaze += quenchCoatLight(s, V, quenchFrame.sunDir.xyz, sun * shadow);
    }
    const int lights = int(quenchLights.count.x);
    // The local lights' shadows, traced or (surface_local_shadows_fs) from shadow maps: a channel each
    // (LocalLight::cone.y = channel + 1).
#if QUENCH_SURFACE_LOCAL_SHADOWS
    const bool localChannels = true;
    float4 localShadows = quenchLocalShadows(quenchLocalShadowMaps, quenchLocalShadowSampler, i.world, i.normal);
#else
    const bool localChannels = (rayTraced & 4u) != 0u;
    float4 localShadows = float4(1.0, 1.0, 1.0, 1.0);
    [branch] if (localChannels) {
        localShadows = quenchRayLocalShadows.SampleLevel(quenchRayLocalShadowsSampler, i.pixel * quenchFrame.screen.zw,
                                                         0.0);
    }
#endif
    // Only the lights that reach this pixel's tile of the screen.
    const uint3 lightTile = quenchLightTile(i.pixel);
    for (int k = 0; k < lights; ++k) {
        if (!quenchLightInTile(lightTile, k)) continue;
        const LocalLight light = quenchLights.lights[k];
        const int type = int(light.color.w);
#if QUENCH_SURFACE_FULL
        if (type >= QUENCH_LIGHT_RECT) continue;
#endif
        float3 L = -light.direction.xyz;
        float attenuation = 1.0;
        if (type != 0) {
            const float3 d = light.positionRange.xyz - i.world;
            const float d2 = max(dot(d, d), 1e-4);
            L = d * rsqrt(d2);
            // Inverse square with a smooth window to zero at the range (Karis 2013).
            const float r = d2 / max(light.positionRange.w * light.positionRange.w, 1e-6);
            const float window = saturate(1.0 - r * r);
            attenuation = window * window / d2;
            if (type == 2) {
                const float t = saturate((dot(-L, light.direction.xyz) - light.direction.w) * light.cone.x);
                attenuation *= t * t;
            }
            // A light with shadows: its channel (LocalLight::cone.y = channel + 1).
            if (localChannels && light.cone.y > 0.0) {
                const int c = int(light.cone.y) - 1;
                attenuation *= dot(localShadows, float4(c == 0, c == 1, c == 2, c == 3));
            }
        }
        if (attenuation > 0.0) {
            color += quenchDirectLight(s, V, L, light.color.rgb * attenuation);
            [branch] if (coated) glaze += quenchCoatLight(s, V, L, light.color.rgb * attenuation);
        }
    }
    // The lamps that show as their own image (LightUniforms::images), in a loop of their own that a frame without
    // such a lamp skips, and a rough surface: it would spread each into a sheen, of every lamp around and without
    // their shadows. A smooth surface shows the image in place of the light's own highlight, at any distance: the
    // reflection of a sphere that glows as the lamp does, not as brightly as its light is strong. What hides the
    // lamp hides its image in a frame that traces rays (a channel of the local lights' shadows); beyond the light's
    // range the image also has the surface's ambient occlusion, dark at the foot of what stands on it.
    const float smooth = saturate((QUENCH_LAMP_IMAGE_ROUGHNESS - top.roughness) * 12.5);
    [branch] if (smooth > 0.0 && quenchLights.images.x + quenchLights.images.y + quenchLights.images.z > 0.0) {
        const uint3 imageSet =
            uint3(uint(quenchLights.images.x), uint(quenchLights.images.y), uint(quenchLights.images.z));
        const float lampOcclusion = (rayTraced & 2u) != 0u ? s.occlusion * rayMask.a : s.occlusion;
        const float3 mirror = reflect(-V, N);
        // A lamp farther from the mirror direction than this (the cosine) leaves no image worth drawing: a half
        // vector 8 alpha from the normal, where GGX is a 4000th of its peak, turns the light's direction twice as
        // far at most.
        const float alpha = max(top.roughness * top.roughness, 0.002);
        const float imageCos = cos(min(2.0 * atan(8.0 * alpha) + 0.1, 3.0));
        const float imageFade = 1.0 / max(0.25 * (1.0 - imageCos), 1e-4);
        for (int k = 0; k < lights; ++k) {
            if (!quenchLightInTile(imageSet, k)) continue;
            const LocalLight light = quenchLights.lights[k];
            const float3 d = light.positionRange.xyz - i.world;
            const float d2 = max(dot(d, d), 1e-4);
            const float3 L = d * rsqrt(d2);
            const float toward = dot(L, mirror);
            if (toward <= imageCos) continue;
            // The image fades out toward the bound of the mirror direction and toward its own range.
            const float h = d2 / (light.cone.w * light.cone.w);
            const float far = saturate(1.0 - h * h);
            float show = saturate((toward - imageCos) * imageFade) * smooth;
            if (int(light.color.w) == 2) {
                const float t = saturate((dot(-L, light.direction.xyz) - light.direction.w) * light.cone.x);
                show *= t * t;
            }
            // The light's own shadow, or the one the lamps' images share (what hides the lamp nearest the mirror
            // direction).
            const float channel = light.cone.y > 0.0 ? light.cone.y : quenchLights.lampLow.w;
            if (localChannels && channel > 0.0) {
                const int c = int(channel) - 1;
                show *= dot(localShadows, float4(c == 0, c == 1, c == 2, c == 3));
            }
            if (show <= 0.0) continue;
            const float r = d2 / max(light.positionRange.w * light.positionRange.w, 1e-6);
            const float window = saturate(1.0 - r * r);
            const float3 image = quenchLampHighlight(
                top, V, d, light.cone.z, light.image.rgb * (far * far * show * lerp(lampOcclusion, 1.0, window)));
            const float3 own = light.color.rgb * (window * window / d2 * show);
            // Within the light's range its own highlight, which the tile's loop added, goes as the image comes.
            [branch] if (coated) {
                glaze += image * (s.coat * s.coatReflectance / 0.04);
                if (window > 0.0) glaze -= quenchCoatLight(s, V, L, own);
            } else {
                color += image;
                if (window > 0.0) color -= quenchDirectSpecular(s, V, L, own);
            }
        }
    }
    // The area lights in a loop of their own, so that the LTC state does not add to the registers of the punctual loop.
#if QUENCH_SURFACE_FULL
    [branch] if (quenchLights.count.y > 0.0) {
        const QuenchLtc ltc = quenchLtcAt(quenchAreaTable, N, lobeNormal, V, lobeRoughness, s.albedo, s.metallic);
        for (int k = 0; k < lights; ++k) {
            if (!quenchLightInTile(lightTile, k)) continue;
            const LocalLight light = quenchLights.lights[k];
            if (int(light.color.w) < QUENCH_LIGHT_RECT) continue;
            float a = quenchAreaWindow(light, i.world);
            if (localChannels && light.cone.y > 0.0) {
                const int c = int(light.cone.y) - 1;
                a *= dot(localShadows, float4(c == 0, c == 1, c == 2, c == 3));
            }
            if (a > 0.0) color += quenchAreaLight(light, i.world, ltc) * a;
        }
    }
#endif
    const float3 F0 = quenchReflectance(s);
    const float2 screenUv = i.pixel * quenchFrame.screen.zw;
    // The indirect light: traced per pixel (it has its own occlusion), the probe grid, or the sky's ambient.
    const bool tracedIndirect = (rayTraced & 16u) != 0u;
    float3 ambient = quenchAmbient(N);
    // What the screen's probes found for the pixel.
    QuenchGathered around = (QuenchGathered)0;
    [branch] if ((rayTraced & 512u) != 0u) {
        around = quenchGathered(quenchRayIndirect, i.pixel);
        around.found *= quenchGatherNear(i.world);
    }
    [branch] if (!tracedIndirect && (rayTraced & 32u) != 0u && around.found < 1.0) {
        const float range = saturate(5.0 - 5.0 * quenchFrame.rayLighting.z * length(i.world - quenchFrame.cameraPos.xyz));
        [branch] if (range > 0.0) {
            const float3 field = quenchProbeIrradiance(quenchProbeIrradianceAtlas, quenchProbeDistanceAtlas,
                                                      quenchProbeSampler, i.world, N, V, ambient);
            ambient = lerp(ambient, field, range);
        }
    }
    const float3 R = reflect(-V, lobeNormal);
#ifdef QUENCH_SURFACE_ENVIRONMENT
    const float4 localLight = QUENCH_SURFACE_ENVIRONMENT(i, s, R, coated ? s.coatRoughness : lobeRoughness, sun, ambient);
#endif
    const float visible = (rayTraced & 2u) != 0u && !tracedIndirect ? rayMask.a : 1.0;
    const float occlusion = s.occlusion * visible;
    // Both paths share the irradiance binding. Screen AO and the covered solid angle
    // overlap. Remove only the uncovered part of the former from the coarse lighting.
    float3 indirect = ambient * visible;
    [branch] if ((rayTraced & 144u) != 0u) {
        const float4 bounce = quenchRayIndirect.SampleLevel(quenchRayIndirectSampler, screenUv, 0.0);
        const float hidden = saturate(visible + bounce.a - 1.0);
        const float local = (rayTraced & 32u) != 0u ? 0.58 : 1.0;
        indirect = tracedIndirect ? bounce.rgb : indirect + (bounce.rgb - ambient * hidden) * local;
    }
    // The probes stand too far apart for what a crease or a foot on the ground hides: that is the occlusion's.
    const float contact = lerp(1.0, visible, QUENCH_GATHER_CONTACT);
    [branch] if (around.found > 0.0) indirect = lerp(indirect, around.front * contact, around.found);
    color += indirect * s.albedo * (1.0 - s.metallic) * s.occlusion;
#ifdef QUENCH_SURFACE_BACKLIGHT
    // A thin leaf also passes on the diffuse light that falls on its far side: without it a crown under a closed
    // cover, or seen from its shaded side, is nearly black against the sky. The far side has the shelter of the
    // visible one, and where the indirect light is traced its share of the open sky.
    float3 behind = quenchAmbient(-N) * visible;
    if ((rayTraced & 48u) != 0u) behind *= saturate(luminance(indirect) / max(luminance(quenchAmbient(N)), 1e-4));
    [branch] if (around.found > 0.0)
        behind = lerp(behind, (QUENCH_SURFACE_BACKLIGHT > 0.0 ? around.other : around.front) * contact, around.found);
    color += behind * quenchBacklight(s) * s.occlusion;
#endif
    // Sun-shadowed areas see less of the bright sky in their reflection.
    const float3 sky = quenchSkyReflection(quenchSkyCube, quenchSkyCubeSampler, R, lobeRoughness);
    float3 env = lerp(sky, ambient, saturate(lobeRoughness * 1.2)) * lerp(0.35, 1.0, shadow);
    float envOcclusion = occlusion;
    float skyShare = lerp(0.35, 1.0, shadow);
    // What the probes see that way hides the sky from a rough surface.
    [branch] if (around.found > 0.0) {
#ifdef QUENCH_SURFACE_BACKLIGHT
        const float3 seen = QUENCH_SURFACE_BACKLIGHT > 0.0 ? around.front : around.other;
#else
        const float3 seen = around.other;
#endif
        const float open = saturate(luminance(seen) / max(luminance(quenchAmbient(R)), 1e-4));
        env = lerp(env, lerp(sky * open, seen, saturate(lobeRoughness * 1.2)), around.found);
        envOcclusion = lerp(occlusion, s.occlusion * contact, around.found);
        skyShare = lerp(skyShare, open, around.found);
    }
#ifdef QUENCH_SURFACE_ENVIRONMENT
    env = lerp(env, localLight.rgb, saturate(localLight.w));
#endif
    float3 mirror = float3(0.0, 0.0, 0.0);
    [branch] if (coated) {
        mirror = quenchSkyReflection(quenchSkyCube, quenchSkyCubeSampler, R, s.coatRoughness) * skyShare;
#ifdef QUENCH_SURFACE_ENVIRONMENT
        mirror = lerp(mirror, localLight.rgb, saturate(localLight.w));
#endif
    }
    // Traced reflections up to the roughness cutoff, faded into the sky's over its last quarter; screen-space ones
    // (bit 6) also by their confidence in alpha.
    [branch] if ((rayTraced & 72u) != 0u) {
        const float4 traced = quenchRayReflections.SampleLevel(quenchRayReflectionsSampler, screenUv, 0.0);
        const float cutoff = quenchFrame.rayLighting.x;
        const float near = saturate(5.0 - 5.0 * quenchFrame.rayLighting.w * length(i.world - quenchFrame.cameraPos.xyz));
        const float fade = saturate((cutoff - top.roughness) / max(cutoff * 0.25, 1e-3)) * near;
        const float w = (rayTraced & 64u) != 0u ? fade * saturate(traced.a) : traced.a > 0.0 ? fade : 0.0;
        env = lerp(env, traced.rgb, w);
        mirror = lerp(mirror, traced.rgb, w);
        envOcclusion = lerp(occlusion, 1.0, w);
    } else if ((rayTraced & 256u) != 0u) {
        // The nearest pane of each pixel has a ray of its own; alpha: how far away that pane is.
        const float4 traced = quenchRayReflections.SampleLevel(quenchRayReflectionsSampler, screenUv, 0.0);
        const float away = quenchViewDepth(i.world);
        const float near = saturate(5.0 - 5.0 * quenchFrame.rayLighting.w * length(i.world - quenchFrame.cameraPos.xyz));
        const float w = coated && abs(traced.a - away) < 0.01 * away + 0.02 ? near : 0.0;
        mirror = lerp(mirror, traced.rgb, w);
        envOcclusion = lerp(occlusion, 1.0, w);
    }
    color += env * envBRDFApprox(F0, lobeRoughness, NdotV) * envOcclusion;
    [branch] if (coated) {
        const float F = envBRDFApprox((float3)s.coatReflectance, s.coatRoughness, NdotV).x * s.coat;
        glaze += mirror * (F * envOcclusion);
        through = 1.0 - F;
    }
#if !QUENCH_SURFACE_HIT
    // The sun's image in the waves of the open sea, thrown at what stands over them (MaterialDesc::waterLight).
    [branch] if (quenchMaterial.coat.w > 0.5 && quenchFrame.sunDir.w > 0.0 && N.y < 0.8) {
        const float over = i.world.y - quenchMaterial.params[3].w;
        [branch] if (over > -0.1 && over < 6.5) {
            const float3 L = quenchFrame.sunDir.xyz;
            float2 from;
            float net = quenchWaterLightNet(quenchTexture3, quenchSampler3, quenchMaterial.params[3], i.world, L, from);
            // Threads finer than the pixels are their mean.
            net = lerp(net, 1.0, smoothstep(0.03, 0.14, footprint));
            float3 lit = quenchFrame.sunColor.rgb * (quenchFrame.sunDir.w / QUENCH_PI);
            const float3 source = float3(from.x, quenchMaterial.params[3].w + 0.05, from.y);
            [branch] if (quenchFrame.cloudShadow.w > 0.0) {
                lit *= quenchCloudShadow(quenchCloudShadowMap, quenchCloudShadowSampler, source);
            }
            // The water it came from has to lie in the sun, with nothing on the way from there: none inside a hull or on
            // the side that shades its water. The screen's probes know. Beyond their range the shadow maps say what
            // lies in the sun; traced shadows without the probes leave nothing to ask, and the light out.
            float open = (rayTraced & 512u) != 0u ? 1.0 : 0.0;
            [branch] if (around.found < 1.0 && (rayTraced & 1u) == 0u) {
                open = shadowFactor(quenchShadowMap, quenchShadowSampler, source, float3(0.0, 1.0, 0.0));
            }
            lit *= lerp(open, around.water, around.found);
            color += lit * s.albedo * ((1.0 - s.metallic) * s.occlusion * quenchWaterLightShare(N, L) * net *
                                       smoothstep(-0.1, 0.05, over) * (1.0 - smoothstep(3.0, 6.5, over)));
        }
    }
#endif
    return (color + s.emissive) * through;
}

float3 quenchShade(QuenchSurface s, QuenchSurfaceInput i) {
    float3 glaze;
    float through;
    const float3 body = quenchShadeLayers(s, i, glaze, through);
    return body + glaze;
}
#endif
#endif

#endif
