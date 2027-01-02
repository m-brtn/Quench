#ifndef QUENCH_RENDER_SURF_UNIFORMS_H
#define QUENCH_RENDER_SURF_UNIFORMS_H

// Uniform block of the water that a blow throws up (src/render/shaders/surf.hlsl), filled by src/render/Surf.cpp.

#include "quench/Shared.h"

QUENCH_SHARED_BEGIN

// Uniform slot 1 of both stages: one burst. Its own frame has x along the line it sprang from, y up and z out to the
// sea; its origin is the middle of the line.
struct QUENCH_ALIGN16 SurfUniforms {
    float4x4 viewProjStable; // world -> clip without the TAA jitter: the bursts are drawn after TAA
    float4 target;           // the image: width, height, 1 / width, 1 / height
    float4 view;             // x: the near plane (m), y: a metre at one metre (pixels)
    float4 place;            // xyz: the middle of the line (world, m), w: how long ago it sprang (s)
    float4 out_;             // xy: the way out to the sea (world xz, unit), z: half the line (m), w: a number of its own (0..64)
    float4 launch; // x: the fastest water (m/s), y: its drag (1/s), z: its lean along the line (tangent), w: how long the
                   // line takes to spring (s)
    float4 wind;   // xyz: the wind in the burst's frame (m/s), w: how far the sheet fans out (a share of its speed)
    float4 look;   // x: how white the foam on the sea is, y: how wide a hole of its net is (m), z: how many tongues it goes
                   // up in, w: where a drop ends, under the trough that follows the wave (m, from the line)
    float4 fan;    // x: the middle of the directions that the water flies in (rad, 0 out to sea, a quarter turn up),
                   // y: how far they go to each side (rad), z: how long the top of the sheet is in the air (s), w: how
                   // far under the sea the line lies that it seems to come from (m)
    float4 sums;   // the target of the puffs: width, height, 1 / width, 1 / height
    float4 net;    // what is drawn now: x: how many, y: how wide a puff or a single drop (m), z: the white of a puff times
                   // its width squared (m^2), or how wide a clump of drops is (m), w: how much the sheet covers in the middle of its flight (m^2)
    float4 field;  // x: 1 the puffs, 0 the drops, y: how many of the drops are clumps, zw: 1 / width, 1 / height of the target that they are drawn into
};

QUENCH_SHARED_END

#endif
