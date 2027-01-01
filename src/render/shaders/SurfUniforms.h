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
    float4 view;             // x: the near plane (m), y: a metre at one metre (pixels), z: looks through the mist, w: how
                             // wide a texel of the sums is there (m), 0: too wide for the clumps of the sheet
    float4 place;            // xyz: the middle of the line (world, m), w: how long ago it sprang (s)
    float4 out_;   // xy: the way out to the sea (world xz, unit), z: half the line (m), w: a number of its own (0..64)
    float4 launch; // x: the fastest water (m/s), y: its lean out and z: along (tangents), w: water (m^3 per m of line)
    float4 air;    // x: the sheet's drag (1/s), y: the mist's, z: how much mist (0..1), w: how long the line takes (s)
    float4 wind;   // xyz: the wind in the burst's frame (m/s), w: how far the sheet fans out (a share of its speed)
    float4 low;    // xyz: the box that holds it now, in its frame (m), w: looks for the sheet's front
    float4 high;   // w: looks into the sheet from there
    float4 look;   // x: how white the foam on the sea is, y: how wide the clumps of the sheet are (m), z: how far away the
                   // places are that the sums count from (m, the same for all bursts of a frame), w: how wide a hole of its
                   // net is (m)
    float4 fan;    // x: the middle of the directions that the water flies in (rad, 0 out to sea, a quarter turn up),
                   // y: how far they go to each side (rad), z: how long the top of the sheet is in the air (s), w: how
                   // far under the sea the line lies that it seems to come from (m)
    float4 sums;   // the targets that the bursts are added up in: width, height, 1 / width, 1 / height
    float4 net;    // its drops: x: how many, y: how wide (m), z: the white of one at its heart times its width squared (m^2),
                   // w: how much the sheet covers in the middle of its flight (m^2)
    float4 field;  // the target that the drops are added up in: width, height, 1 / width, 1 / height
    float4 sea;    // rgb: what the sea takes of the light (1/m), w: turns of the noise that lays the sheet's lobes (1/m)
};

QUENCH_SHARED_END

#endif
