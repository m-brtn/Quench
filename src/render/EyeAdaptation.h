#pragma once

// The eye that gets used to the dark (RenderSettings::eyeAdaptation; docs/render.md, "Eye adaptation"): each frame a
// look at how bright the picture is as a whole, held over about a second in a texture of one texel, which the tone
// mapping reads.

#include "shaders/PostUniforms.h"

#include <quench/gpu/CommandBuffer.h>
#include <quench/gpu/Device.h>

#include <array>
#include <cstdint>

namespace quench::render::detail {

class EyeAdaptation {
public:
    // false when the pipeline or its targets fail (logged): the exposure stays. `pipelines` counts the ones made.
    bool init(gpu::Device& device, std::uint32_t& pipelines);
    bool ready() const { return static_cast<bool>(m_pipeline); }

    // Looks at `picture` (linear HDR) shown at `exposure`; `cut`: the frames before show another scene or place.
    // Outside passes. False when nothing was drawn.
    bool look(gpu::CommandBuffer& commands, const gpu::TextureRef& picture, float exposure, float strength,
              float highlightWeight, double time, bool cut, const gpu::Sampler& linear);
    // One texel: the factor for the exposure.
    const gpu::Texture& gain() const { return m_gain[std::size_t(m_index)]; }
    // A frame without it: the next one starts over.
    void drop() { m_valid = false; }

private:
    gpu::GraphicsPipeline m_pipeline;
    std::array<gpu::Texture, 2> m_gain;
    int m_index = 0;
    bool m_valid = false;
    double m_time = 0.0;
    std::uint32_t m_frame = 0;
};

} // namespace quench::render::detail
