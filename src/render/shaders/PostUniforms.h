#ifndef QUENCH_RENDER_POST_UNIFORMS_H
#define QUENCH_RENDER_POST_UNIFORMS_H

// Uniform blocks of the render module's own passes (src/render/shaders/frame.hlsl and skin.hlsl), read by
// Renderer.cpp.

#include "quench/Shared.h"

QUENCH_SHARED_BEGIN

// Fragment uniform slot 1 of the fullscreen passes (slot 0 holds FrameUniforms).
struct QUENCH_ALIGN16 PostUniforms {
    float4 texel;   // xy: 1 / source size (pixels), zw: per pass (taa: the source size)
    float4 params;  // per pass (frame.hlsl)
    float4 params2; // per pass
    float4 params3; // per pass
    float4 focus;   // near / range, start / range, depth buffer width and height
    float4 grade;   // tone mapping only, RGB shadow gain and saturation
    float4 sky;     // x: how much of the distant scenery blur to skip on sky pixels
};

// One entry of the storage buffer of velocity_obj_vs: an instance that moved since the previous frame.
struct QUENCH_ALIGN16 VelocityInstance {
    float4x4 model;
    float4x4 prevModel;
};

// Uniform slot 0 of skin_cs: one skinned instance (whole numbers, exact as floats below 2^24).
struct QUENCH_ALIGN16 SkinUniforms {
    float4 counts; // x: vertices, y: the instance's first joint row in the palette buffer (three per joint), z: its
                   // first output vertex, w: 1 for dual quaternion skinning (the palette's rows are dual
                   // quaternions), 0 for linear
    float4 morph;  // x: blend shapes with a weight other than 0, y: the row of the first (target, weight) in the
                   // palette buffer, z: 1 when the mesh is skinned (0: the morphed vertices are written as they are)
};

QUENCH_SHARED_END

#endif
