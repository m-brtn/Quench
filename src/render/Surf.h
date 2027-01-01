#pragma once

// The water that blows throw into the air (Scene::burstWater, Scene::setWaterSurf; docs/water.md, "Surf on rocks and
// walls"): each burst is a march through a box around it, found from the burst's age alone. They are added up in
// targets of half the image's size and shaded once. Drawn after TAA and upscaling, before the rain.

#include "shaders/SurfUniforms.h"

#include <quench/SceneUniforms.h>
#include <quench/gpu/CommandBuffer.h>
#include <quench/gpu/Device.h>
#include <quench/render/Renderer.h>
#include <quench/render/Scene.h>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace quench::render::detail {

class SurfRenderer {
public:
    SurfRenderer();
    ~SurfRenderer();
    SurfRenderer(SurfRenderer&&) noexcept;
    SurfRenderer& operator=(SurfRenderer&&) noexcept;

    // How long a burst is in the air (s): up and down again, and its mist until the wind has taken it.
    static float lifeOf(const WaterBurst& burst);

    // False when a pipeline could not be made (logged): no bursts.
    bool init(gpu::Device& device, gpu::TextureFormat hdrFormat, std::uint32_t& pipelines);
    bool ready() const { return static_cast<bool>(m_sumPipeline); }
    // Every frame while a surf is in reach or water in the air, outside passes: a piece of the bursts' noise, about a
    // millisecond of work, until all of it is there. So it is as a rule ready before the first crest strikes.
    void prepare(gpu::CommandBuffer& commands);

    struct Frame {
        gpu::TextureRef image{}; // the frame after TAA and upscaling
        bool keepImage = false;  // it is TAA's history: drawn into a copy
        const gpu::Texture* depth = nullptr;
        glm::mat4 viewProjStable{1.0f};
        glm::mat4 proj{1.0f}; // without the jitter
        float nearPlane = 0.1f;
        glm::vec3 camera{0.0f};
        double time = 0.0;
        glm::vec3 wind{0.0f};                        // m/s, some metres over the water
        float white = 0.9f;                          // of the foam on the sea
        glm::vec3 absorption{0.42f, 0.063f, 0.019f}; // of the sea's water (1/m)
        float strength = 1.0f;
        Water quality = Water::Medium;
        gpu::TextureSamplerBinding shadowMap, weatherMaps;
        const gpu::Sampler* pointClamp = nullptr;
        // Half the view's angles as tangents, for what lies outside it.
        glm::mat4 view{1.0f};
    };
    // Outside passes: the bursts in view, the far ones first. Returns the image that holds them.
    gpu::TextureRef draw(gpu::CommandBuffer& commands, const Frame& frame, std::span<const WaterBurst> bursts,
                         const shader::FrameUniforms& fu, RenderStats& stats);
    void release() {
        m_image = {};
        m_sums = {};
        m_field = {};
    }

private:
    struct Noise;
    bool makeNoise(gpu::CommandBuffer& commands);
    bool upload(gpu::CommandBuffer& commands);
    bool makeClumps(gpu::CommandBuffer& commands);

    gpu::Device* m_device = nullptr;
    gpu::GraphicsPipeline m_sumPipeline, m_shadePipeline, m_dropPipeline;
    gpu::Sampler m_sampler, m_clamp; // trilinear, repeating and clamped
    gpu::Texture m_noise, m_clumps; // m_clumps: a dozen drops each, eight by four
    gpu::Texture m_image;               // the frame, when TAA keeps its own
    std::array<gpu::Texture, 4> m_sums; // the bursts added up, at half the image's size
    gpu::Texture m_field;               // and their drops, at its full size
    std::unique_ptr<Noise> m_making;    // until it is uploaded
    bool m_noiseFailed = false;
};

} // namespace quench::render::detail
