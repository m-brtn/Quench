#pragma once

// The scene's water (Scene::setWater, RenderSettings::water, docs/water.md): the waves of its sea evaluated every
// frame into the cascades' textures (compute passes where the device has them: the spectrum at the frame's time and
// an inverse FFT between two buffers; else water::Surface on the CPU, uploaded), and the surface drawn from them
// in the HDR pass after the opaque surfaces and the sky: rings of a grid around the camera that take their place
// and their light from those textures, over copies of the image and the depth made just before.

#include <quench/SceneUniforms.h>
#include <quench/gpu/CommandBuffer.h>
#include <quench/gpu/Device.h>
#include <quench/render/Renderer.h>
#include <quench/water/Water.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace quench::render::detail {

class WaterRenderer {
public:
    // The cascades' textures and the copies can be rendered to and sampled.
    static bool supported(const gpu::Device& device);
    // The pipelines (false when one of the draws' fails, logged: no water); computes() is false when the waves'
    // compute pipelines fail or the device has no compute shaders (the waves on the CPU). `pipelines` counts the
    // ones made.
    bool init(gpu::Device& device, gpu::TextureFormat hdrFormat, gpu::TextureFormat depthFormat,
              std::uint32_t& pipelines);
    bool ready() const { return static_cast<bool>(m_drawPipeline); }
    bool computes() const { return static_cast<bool>(m_fftPipeline); }

    struct Frame {
        Water quality = Water::Medium;
        bool compute = true; // the waves on the GPU (where computes())
        double time = 0.0;   // View::time
    };
    // Outside passes: the waves at the frame's time into the cascades' textures. False when something could not be
    // made (logged): no water this frame.
    bool simulate(gpu::CommandBuffer& commands, const water::WaterDesc& desc, const Frame& frame,
                  const gpu::Sampler& pointClamp, RenderStats& stats);
    // Outside passes, after the opaque surfaces and the sky: the copies of the image and the depth the surface shows
    // behind it. False when they could not be made (logged).
    bool copyBehind(gpu::CommandBuffer& commands, const gpu::Texture& hdr, const gpu::Texture& depth,
                    const gpu::Sampler& pointClamp);

    struct Draw {
        glm::vec3 camera{0.0f};
        glm::mat4 proj{1.0f}; // without the jitter
        float nearPlane = 0.1f;
        gpu::TextureSamplerBinding shadowMap;   // the sun's cascades (or the renderer's dummy)
        gpu::TextureSamplerBinding weatherMaps; // the clouds' shadow
        gpu::TextureSamplerBinding skyCube;
        // The frame's local lights and their tiles: the point and spot lights among them light the water.
        const shader::LightUniforms* lights = nullptr;
        const gpu::Sampler* linearClamp = nullptr;
        const gpu::Sampler* pointClamp = nullptr;
    };
    // In the HDR pass (color and depth, depth written), after simulate and copyBehind of this frame. The frame's
    // uniforms are in slot 0 of both stages; it leaves its own in slot 1, the lights in the fragment's slot 2 and its
    // textures in the fragment samplers 0 to 6.
    void draw(gpu::RenderPass& pass, const water::WaterDesc& desc, const Draw& draw, RenderStats& stats);

    // Frees the textures and buffers (the scene has no water, or the water is off).
    void release();

private:
    bool ensureWaves(const water::SeaState& sea, int modes);
    bool ensureTextures(int modes);
    bool ensureBuffers(int modes, bool compute);
    bool ensureMesh(int cells);
    bool evaluateOnGpu(gpu::CommandBuffer& commands, float turn);
    bool evaluateOnCpu(gpu::CommandBuffer& commands, double time);

    gpu::Device* m_device = nullptr;
    gpu::TextureFormat m_hdrFormat = gpu::TextureFormat::Invalid;
    gpu::GraphicsPipeline m_drawPipeline, m_resolvePipeline, m_copyPipeline;
    gpu::ComputePipeline m_spectrumPipeline, m_fftPipeline;
    gpu::Sampler m_wavesSampler;  // repeat, trilinear, anisotropic: the pixels'
    gpu::Sampler m_vertexSampler; // repeat, trilinear: the vertices'

    // The sea the textures hold: its waves, and their spectrum on the GPU.
    water::Waves m_waves;
    water::SeaState m_sea{};
    bool m_wavesMade = false;
    bool m_spectrumUploaded = false;
    water::Surface m_surface; // the waves on the CPU (no compute)
    gpu::Buffer m_spectrum;
    gpu::Buffer m_work[2]; // the transform's two buffers; the fields end in the first
    bool m_workComputes = false;
    gpu::TransferBuffer m_transfer;
    std::uint32_t m_transferSize = 0;

    gpu::Texture m_displacement, m_derivatives;
    gpu::Texture m_extra[2]; // this frame's and the one before (the folded water's mark is kept)
    int m_extraIndex = 0;
    bool m_history = false;
    double m_lastTime = 0.0;
    int m_modes = 0;

    gpu::Texture m_behind, m_behindDepth;

    // The grid of a ring: every cell (the innermost ring), the cells around the hole the finer ring fills, and the
    // skirt's eight cells.
    gpu::Buffer m_fullIndices, m_ringIndices, m_skirtIndices;
    std::uint32_t m_fullCount = 0, m_ringCount = 0;
    int m_cells = 0;
    float m_firstCell = 0.25f; // the innermost ring's cell at the water's level (m)
};

} // namespace quench::render::detail
