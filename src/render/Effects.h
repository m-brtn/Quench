#pragma once

// The choice of effects from the settings and what the device supports (gpu::Caps and format queries): a pure
// function, so the fallbacks are tested without a device.

#include <quench/render/Renderer.h>

namespace quench::render::detail {

struct DeviceSupport {
    bool shadowArray = false;        // a depth Texture2DArray that can be sampled and rendered to
    bool depthClamp = false;         // gpu::Caps::depthClamp
    bool sampledDepth = false;       // the scene depth format can be sampled (motion vectors, TAA)
    bool velocityTarget = false;     // Rg16Float can be rendered to and sampled
    bool transmittanceArray = false; // an Rgba16Float Texture2DArray that can be rendered to and sampled
    bool rayTracing = false;         // gpu::Caps::rayTracing and the ray query shaders in the build
    bool rayLighting = false;        // also the reflection, indirect light and path tracer shaders
    bool screenSpace = false;        // sampledDepth, 16-bit float targets and the screen-space effects' pipelines
    bool screenBounce = true;        // depends on screenSpace, disabled on failure of either gather pipeline
    bool spatialUpscaling = false;   // gpu::Caps::spatialUpscaling
    bool temporalUpscaling = false;  // gpu::Caps::temporalUpscaling
    bool denoisedUpscaling = false;  // gpu::Caps::denoisedUpscaling
    bool cloudLayer = false;         // the cloud pipelines (the 2D layer)
    bool cloudVolume = false;        // also Rgb10a2Unorm and R16Float 3D textures and the volumetric pipelines
    bool skyCube = false;            // an Rgba16Float cube that can be rendered to and sampled
    bool rain = false;      // Rgba16Float targets and a 2D depth texture that can be sampled, and the rain's pipelines
    bool particles = false; // sampledDepth and the particles' draw pipelines
    bool particleCompute = false; // gpu::Caps::computeShaders and the particles' step pipeline
    bool water = false;           // sampledDepth, the water's texture formats as targets and its draw pipelines
    bool waterCompute = false;    // gpu::Caps::computeShaders and the waves' compute pipelines
};

ActiveEffects selectEffects(const RenderSettings& settings, const DeviceSupport& support);

} // namespace quench::render::detail
