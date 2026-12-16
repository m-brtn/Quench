#ifndef QUENCH_RAY_TRACING_UNIFORMS_H
#define QUENCH_RAY_TRACING_UNIFORMS_H

// Uniform and storage structs of the renderer's ray-traced passes (raytrace.hlsl, raylight.hlsl, raydenoise.hlsl,
// pathtrace.hlsl), read by src/render/RayTracing.cpp and the classes around it.

#include "quench/SceneUniforms.h"
#include "quench/Shared.h"

#define QUENCH_RT_ALPHA_TEXTURES 8
#define QUENCH_RT_LOCAL_SHADOWS 4

// Instance masks of the top level.
#define QUENCH_RT_MASK_CASTER 1u      // casts opaque or cut-out shadows
#define QUENCH_RT_MASK_TRANSLUCENT 2u // casts translucent shadows (tints the light)
#define QUENCH_RT_MASK_VISIBLE 4u     // seen by reflection, indirect light and path rays (opaque and cut-out)
#define QUENCH_RT_MASK_SEE_THROUGH 8u // translucent, seen by path rays
#define QUENCH_RT_MASK_EMITTER 16u    // the shape of an area light, seen by path rays

QUENCH_SHARED_BEGIN

struct QUENCH_ALIGN16 RayTracingUniforms {
    // x: rays per pixel toward the sun (0: no sun rays), y: tan of the sun cone's half angle, z: ray length (m),
    // w: origin offset along the normal per meter of view distance
    float4 shadow;
    // x: rays per pixel of ambient occlusion (0: none), y: occlusion radius (m), z: strength (0..1), w: unused
    float4 occlusion;
    // Denoise: x: radius of the sun's visibility (rgb) in pixels (0: as traced), y: depth tolerance (relative to
    // the view depth), z: radius of the ambient occlusion (a) in pixels, w: unused
    float4 denoise;
    // x: channels of the local lights' ray-traced shadows in use (LocalLight::cone.y = channel + 1, and the lamps'
    // images' LightUniforms::lampLow.w), y: 1 when they are hard and written without denoising, zw: unused
    float4 local;
};

// The side of the copies of the material textures that hits read (the hit texture arrays, with every mip level).
#define QUENCH_RT_HIT_TEXTURE_SIZE 256

// Every instance in the top level, at its instance id: where its triangles are in the tables and what a hit reads.
// The geometry indices are asuint() of the floats.
struct QUENCH_ALIGN16 RayInstanceData {
    // x: first index in the index table, y: first vertex in the vertex table (the bind pose), z: 0, or 1 + the first
    // vertex in the frame's skinned vertex buffer (the pose: hit shading reads it), w: mode (0 opaque, 1 cut-out,
    // 2 translucent)
    float4 geometry;
    float4 color;    // base color times the instance color (opacity in a)
    float4 emissive; // rgb: emissive radiance, w: alpha cutoff (0: none)
    // x: roughness, y: metallic, z: alpha texture slot of the shadow pass (-1: none), w: 1 when double-sided
    float4 surface;
    // Layers of the hit texture arrays (-1: none): x base color, y metallic-roughness (linear array), z emissive;
    // w: the shape of an area light: 1 + the light's id (LocalLight::shape.w), else 0
    float4 layers;
    // xyz: rows of the normal matrix (inverse transpose of the instance's 3 x 3); w: anisotropy (normal0), the cos
    // and sin of its rotation (normal1, normal2)
    float4 normal0;
    float4 normal1;
    float4 normal2;
    // x: layer of the normal map in the linear hit texture array (-1: none), y: the surface whose own function shades
    // the hits (SurfaceDesc::rayHit; 0: the standard surface from the values above), z: the material's textures (bit
    // n: texture n), w: 1 when rays pass the back of its triangles (a single-sided instance of a surface that moves
    // its vertices: its hits are candidates, opaque or not)
    float4 maps;
    // For a surface's own function (maps.y > 0; else not filled): the material's base color and params, the
    // instance's color and custom vector.
    float4 base;
    float4 tint;
    float4 custom;
    float4 params[4];
};

// The passes that shade what rays hit (reflections, indirect light, probes, the path tracer).
struct QUENCH_ALIGN16 RayHitUniforms {
    // x: reflection roughness cutoff, y: origin offset along the normal per meter of view distance, z: ray length
    // (m), w: 1 when hits read the probe grid for their indirect light (else the sky's ambient)
    float4 params;
    // Probe rays: x: rays per probe, y: the longest distance the distance maps keep in cascade 0 (m; it doubles with
    // the spacing), z: hysteresis (0..1), w: 1 to restart the grid (no history)
    float4 probes;
    // Probe update, per cascade: xyz: the cell of its first probe in the previous frame, w: unused
    float4 previousGrid[QUENCH_MAX_PROBE_CASCADES];
    // x: the probes are traced in this many turns (1, 2, 4 or 8), y: this frame's turn, z: 1 where a probe can have
    // no value (this or the previous frame in turns, or classification), w: unused
    float4 probeTurns;
    // The path tracer: x: bounces, y: samples so far, z: 1 on the first sample, w: unused
    float4 path;
    float4x4 rotation; // a random rotation of the probe rays, new every frame
    // The floor of a water with an end, seen through its level (rt_water_fs): x: the level (world y, m), y: 1 / the
    // water's index of refraction, z: maximum ray length (m), w: 1 for surface reflections instead of the floor
    float4 water;
    // Its rectangle: xy: the centre (world xz, m), zw: the half extents (m)
    float4 waterBounds;
};

// The temporal denoiser (raydenoise.hlsl).
struct QUENCH_ALIGN16 RayDenoiseUniforms {
    // x: the longest history (frames), y: depth tolerance (relative), z: 1: the history scales with the signal's
    // alpha (reflections: rough ones keep more), w: 1: no history (a camera cut, a new target)
    float4 temporal;
    // x: step of this a-trous pass (pixels), y: plane distance tolerance (relative to the view depth), z: 1: the
    // radius scales with the signal's alpha, w: unused
    float4 filter;
};

QUENCH_SHARED_END

#endif
