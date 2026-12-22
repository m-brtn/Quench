#pragma once

// The filter of one traced signal (raydenoise.hlsl): with RayDenoiser::Temporal a history reprojected by the motion
// vectors, then a-trous passes weighted by the surface's plane; without history the a-trous passes only.
// docs/render.md, "Denoising".

#include "shaders/RayTracingUniforms.h"

#include <quench/gpu/CommandBuffer.h>
#include <quench/gpu/Device.h>

#include <array>
#include <cstdint>

namespace quench::render::detail {

struct FilterParams {
    float maxHistory = 32.0f; // frames
    float clampGamma = 2.0f;  // the history is clamped to mean +- gamma sigma of the new samples (0: no clamp)
    bool alphaScale = false;  // history and radius scale with the signal's alpha (reflections)
    // Some pixels have no sample in this frame and take their history: with alphaScale the ones with the negative
    // of their alpha, else the ones with alpha 0 (the signal's alpha is 1 elsewhere).
    bool holes = false;
    int steps = 2;                // a-trous passes: 1 to 3 (steps 1, 2 and 4)
    float planeTolerance = 0.02f; // relative to the view depth
    float depthTolerance = 0.05f; // relative: a reprojected depth further off is another surface
};

struct FilterInputs {
    gpu::TextureRef depth;         // this frame's prepass depth
    gpu::TextureRef previousDepth; // the previous frame's
    gpu::TextureRef velocity;      // motion vectors (this frame's uv minus the previous frame's)
    bool reset = false;            // no history (a camera cut)
    gpu::Rect area{};              // the pixels that hold the signal (0 wide: all of them); the rest is cleared
};

class TemporalFilter {
public:
    // false when a pipeline fails (logged); `pipelines` counts the ones made. deviation: the history also keeps each
    // pixel's standard deviation, and the clamp and anti-lag use no less than it (rt_temporal_deviation_fs).
    bool init(gpu::Device& device, gpu::TextureFormat format, const char* name, std::uint32_t& pipelines,
              bool deviation = false);
    bool ready() const { return static_cast<bool>(m_atrous); }
    bool ensureTargets(std::uint32_t width, std::uint32_t height);
    void release();
    // A frame without run(): the next run starts without history.
    void invalidate() { m_valid = false; }
    bool hasHistory() const { return m_valid; }
    const gpu::Texture& history() const { return m_history[std::size_t(m_index)]; } // of the last run

    // Filters `signal` into `output` (render size, the filter's format); temporal: through the history first.
    void run(gpu::CommandBuffer& commands, const gpu::Texture& signal, const gpu::Texture& output,
             const FilterInputs& inputs, const FilterParams& params, bool temporal, const gpu::Sampler& point,
             const gpu::Sampler& linear);

private:
    gpu::Device* m_device = nullptr;
    gpu::TextureFormat m_format = gpu::TextureFormat::Invalid;
    const char* m_name = "";
    gpu::GraphicsPipeline m_temporal, m_atrous;
    std::uint32_t m_width = 0, m_height = 0;
    std::array<gpu::Texture, 2> m_history, m_length, m_deviation; // m_deviation only with m_deviationFloor
    gpu::Texture m_scratch;
    int m_index = 0;
    bool m_valid = false; // the history holds a previous frame
    bool m_deviationFloor = false;
};

} // namespace quench::render::detail
