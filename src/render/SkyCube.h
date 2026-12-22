#pragma once

// The sky that surfaces and the water reflect where the clouds draw no cube of it (CloudRenderer): the sky without
// its clouds, in a cube that is drawn again when the sky changes. Pixels read it in place of the whole sky's formulas,
// which cost every surface shader time even in frames that never ran them.

#include <quench/SceneUniforms.h>
#include <quench/gpu/CommandBuffer.h>
#include <quench/gpu/Device.h>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>

namespace quench::render::detail {

class SkyCube {
public:
    // false when the device cannot draw one or something fails (logged): surfaces reflect the sky's gradient alone.
    // `pipelines` counts the ones made.
    bool init(gpu::Device& device, std::uint32_t& pipelines);
    bool ready() const { return static_cast<bool>(m_pipeline); }

    // Outside passes, with everything else of `fu` that the sky is made of set: draws the faces when that has changed
    // and sets fu.skyCube. Returns how many were drawn.
    std::uint32_t draw(gpu::CommandBuffer& commands, shader::FrameUniforms& fu);
    gpu::TextureSamplerBinding binding() const { return {m_cube, m_sampler}; }

private:
    // What skyRadiance and quenchCloudySky (quench/Sky.hlsli, quench/Clouds.hlsli) read of the frame.
    struct Sky {
        std::array<glm::vec4, 11> light{};
        std::array<glm::vec4, QUENCH_HAZE_RING> ring{};
        bool operator==(const Sky&) const = default;
    };

    gpu::GraphicsPipeline m_pipeline;
    gpu::Sampler m_sampler;
    gpu::Texture m_cube;
    Sky m_drawn;
    bool m_valid = false;
};

} // namespace quench::render::detail
