#pragma once

// The sun's glare in the lens (RenderSettings::sunGlare; docs/render.md, "The sun's glare"): each frame a look at how
// much of the sun's disc the picture shows, held over a few frames in a texture of one texel, and the glare that goes
// with it, added to the bloom.

#include "shaders/GlareUniforms.h"

#include <quench/SceneUniforms.h>
#include <quench/gpu/CommandBuffer.h>
#include <quench/gpu/Device.h>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>

namespace quench::render::detail {

class SunGlare {
public:
    // false when a pipeline fails (logged): no glare. `pipelines` counts the ones made.
    bool init(gpu::Device& device, gpu::TextureFormat hdrFormat, std::uint32_t& pipelines);
    bool ready() const { return static_cast<bool>(m_glarePipeline); }

    struct Frame {
        gpu::TextureRef picture; // the HDR image, with everything in it that can stand before the sun
        gpu::TextureRef bloom;   // where the glare is added
        glm::mat4 view{1.0f};
        glm::mat4 proj{1.0f};
        glm::vec3 towardSun{0.0f, 1.0f, 0.0f};
        float angularRadius = 0.0f;
        glm::vec3 light{0.0f}; // the sun's irradiance times the strength, in the bloom's units
        float ghosts = 1.0f;
        double time = 0.0;
        bool cut = false; // the frames before show another scene or place
    };
    // Outside passes. False when nothing was drawn (the sun is behind the camera or far outside the picture).
    bool draw(gpu::CommandBuffer& commands, const Frame& frame, const shader::FrameUniforms& fu,
              const gpu::Sampler& linear);
    // A frame without the glare: the next one starts over.
    void drop() { m_valid = false; }

private:
    gpu::GraphicsPipeline m_visiblePipeline;
    gpu::GraphicsPipeline m_glarePipeline;
    std::array<gpu::Texture, 2> m_visible;
    int m_index = 0;
    bool m_valid = false;
    double m_time = 0.0;
};

} // namespace quench::render::detail
