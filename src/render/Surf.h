#pragma once

// The water that blows throw into the air (Scene::burstWater, Scene::setWaterSurf; docs/water.md, "Surf on rocks and
// walls"): some dozen cards a burst, each a tongue of water out of a sheet that is made once from thousands of drops.
// Where they are follows from the burst's age alone. Drawn after TAA and upscaling, before the rain.

#include "shaders/SurfUniforms.h"

#include <quench/SceneUniforms.h>
#include <quench/gpu/CommandBuffer.h>
#include <quench/gpu/Device.h>
#include <quench/render/Renderer.h>
#include <quench/render/Scene.h>

#include <glm/glm.hpp>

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

    // How long a burst is in the air (s): up and down again.
    static float lifeOf(const WaterBurst& burst);

    // False when a pipeline could not be made (logged): no bursts.
    bool init(gpu::Device& device, gpu::TextureFormat hdrFormat, std::uint32_t& pipelines);
    bool ready() const { return static_cast<bool>(m_pipeline); }
    // Every frame while a surf is in reach or water in the air, outside passes: a piece of the bursts' sheet, about a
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
        glm::vec3 wind{0.0f}; // m/s, some metres over the water
        float white = 0.9f;   // of the foam on the sea
        Water quality = Water::Medium;
        gpu::TextureSamplerBinding shadowMap, weatherMaps;
        const gpu::Sampler* pointClamp = nullptr;
        glm::mat4 view{1.0f};
    };
    // Outside passes: the bursts in view. Returns the image that holds them.
    gpu::TextureRef draw(gpu::CommandBuffer& commands, const Frame& frame, std::span<const WaterBurst> bursts,
                         const shader::FrameUniforms& fu, RenderStats& stats);
    // How much of the image the water of the last draw leaves open (1: all of it, the image's size). What softens far
    // scenery by its depth has to leave the water before it alone.
    gpu::TextureRef open() const { return m_open; }
    void release() { m_image = {}, m_open = {}; }

private:
    struct Sheet;
    bool makeSheet(gpu::CommandBuffer& commands);
    bool upload(gpu::CommandBuffer& commands);

    gpu::Device* m_device = nullptr;
    gpu::GraphicsPipeline m_pipeline;
    gpu::Sampler m_clamp, m_repeat;  // trilinear
    gpu::Texture m_sheet;            // the tongues, from the stone to the fall
    gpu::Texture m_grain;            // what the rim of the water breaks into
    gpu::Texture m_image;            // the frame, when TAA keeps its own
    gpu::Texture m_open;             // open()
    std::unique_ptr<Sheet> m_making; // until it is uploaded
    bool m_failed = false;
};

} // namespace quench::render::detail
