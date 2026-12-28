#ifndef QUENCH_RENDER_CLOUD_UNIFORMS_H
#define QUENCH_RENDER_CLOUD_UNIFORMS_H

// Uniform blocks of the cloud passes (src/render/shaders/clouds.hlsl), read by src/render/Clouds.cpp. The weather
// pass also reads WeatherUniforms (quench/WeatherField.h) in fragment uniform slot 2.

#include "quench/Shared.h"

QUENCH_SHARED_BEGIN

// The diffuse light in a cloud (clouds.hlsl, cloudScatter) and the ground's light under a cover (Clouds.cpp) by the
// same numbers: the share left at an optical depth tau is 1 / (1 + QUENCH_CLOUD_DIFFUSE tau), with so much optical
// depth per metre of a deck's thickness and of a heaped cloud's (which holds more than twice the water),
// QUENCH_CLOUD_DEEPEST at most: light also comes in through the sides of a tall one.
#define QUENCH_CLOUD_DIFFUSE 0.27f
#define QUENCH_CLOUD_DEPTH 0.0163f
#define QUENCH_CLOUD_DEPTH_HEAPED 0.036f
#define QUENCH_CLOUD_DEPTH_RAIN 1.6f // how much deeper a cloud is where it rains hard
#define QUENCH_CLOUD_DEEPEST 32.6f
// The gain of the sun's light that the first orders of scattering send toward the camera (cloudScatter's octaves,
// the 2D layer's lobe): with it the sunlit side of a thick cloud is about three quarters as bright as a white surface
// facing the sun (which sends back a pi-th of FrameUniforms::sunColor), and some five times its shadow side, which the
// diffuse light alone fills.
#define QUENCH_CLOUD_SUN 1.75f
// The 2D layer's density under a closed cover, on average (layerDensity).
#define QUENCH_CLOUD_LAYER_MEAN 0.6f
// The mean of the detail noise's cuts (cloudnoise.hlsl). A cloud's outline before the cuts lies this far out, so that
// they leave the cover the weather map asks for.
#define QUENCH_CLOUD_CUT 0.42f
// The heaps in three dimensions: how far from its middle a solid is read, as a share of its size (the rest of the half
// is room for the camera to move on in before the solid has followed it), its levels, and the share of the wide one's
// side that its middle has, which is drawn more often than the rest.
#define QUENCH_CLOUD_SOLID_EDGE 0.46f
#define QUENCH_CLOUD_SOLID_LEVELS 64.0f
#define QUENCH_CLOUD_SOLID_MIDDLE 0.375f
// What folds the towers (cloudFold) is broad and reads the shapes a quarter as fine a side.
#define QUENCH_CLOUD_FOLD_LEVEL 2

// Fragment uniform slot 1 of the cloud passes (slot 0 holds FrameUniforms).
struct QUENCH_ALIGN16 CloudUniforms {
    float4x4 invViewProjStable; // clip -> world without the TAA jitter: the march's rays
    float4x4 prevViewProjStable;
    float4 weatherMap; // xy: world xz of the weather map's corner (m), z: 1 / its size (1/m), w: its size (m)
    float4 shadowMap;  // xy: world xz of the cloud shadow map's corner (m), z: 1 / its size (1/m), w: its plane's y
    float4 layer;      // x: cloud base (m), y: top of the tallest clouds (m), z: cirrus height (m), w: planet radius
    float4 air;        // xy: how far the air has moved (world xz, m), zw: unit wind direction
    float4 shape;      // x: shape noise scale (1/m), y: detail noise scale (1/m), z: evolution time, w: density
    float4 march;      // x: steps, y: light steps, z: longest path through the layer (m), w: 1 for marine
                       // clouds, 0.25 for others over a sea (the bases of its showers hang in rags all the same)
    float4 target;     // xy: size of the target drawn (pixels), zw: 1 / it
    // The lights are in the scene's units: what a white surface facing them sends back.
    float4 sun;           // rgb: the sun's light at the clouds, w: 1 when there is a sun
    float4 ambientTop;    // rgb: the clear sky's light from above, w: storm deck from below
    float4 ambientBottom; // rgb: what the ground under the clouds sends up to their bases, w: how much the sun's light
                          // depends on a cloud's height (0 by day .. 1 with the sun on the horizon: cloudSunlight)
    float4 sunDeep;       // rgb: the sun's light as it goes deep into a cloud (whitened), w: the sine of its height
    float4 temporal;      // x: how many rays a pixel's history holds at most, y: 1 when the history is valid, zw: how
                          // far this frame's rows of steps are shifted, along the ray and toward the sun (0..1)
    float4 drift;         // xy: how far the air has moved since the last frame (world xz, m), z: 1 in a storm, whose
                          // clouds close over each other, w: 1 when one of them is tall enough for its ice to spread
                          // over all the sky
    float4 params;        // sky_cube_fs: x the share it takes of the face, y the face, z the cube's size; the march of
                          // the picture: x its far steps are as fine as with so many at least; all: w the highest cloud
                          // top on the map (m), the top of the march
    float4 history;       // xy: size of the accumulated clouds (pixels), zw: 1 / it
    float4 offset;        // xy: where in a pixel of the march this frame's rays pass, from its centre (pixels,
                          // -0.5..0.5), z: how many times longer each step toward the sun is than the last, w: the
                          // first (m)
    float4 heaps; // the heaps, from above and in three dimensions. xy: the middle of all of it in the air (m, world xz
                  // less `air`), z: 1 / the size of the map from above (1/m), w: how much the wide solid counts, 0
                  // until it is drawn .. 1
    float4 heapSolid; // 1 / the size (1/m) of the near solid (x) and of the wide one (y), z: how high over the clouds'
                      // base they reach (m), w: how much the near one counts
    float4 noise; // x: slice, y: slices, z: kind (0 shape 3D, 1 detail 3D, 2 layer 2D, 3 high 2D), w: how little of the
                  // blue sky a storm's clouds see: 1 with the camera under them .. 0 over their bank and without a
                  // storm. cloud_heap_solid_fs: x: the level, y: 0 the near solid, 1 the wide one, 2 the middle of the
                  // wide one, zw: where in it that begins (0..1)
    float4 deck;  // rgb: what a closed deck sends down toward the horizon, w: whether the cover around is closed, 0..1
    float4 sea;   // rgb: the share of the light that the open sea under the clouds sends back from its depth, w: the
                  // mean square slope of its waves (0: no sea there)
};

QUENCH_SHARED_END

#endif
