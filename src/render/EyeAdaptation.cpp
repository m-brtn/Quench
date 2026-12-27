#include "EyeAdaptation.h"

#include <quench/core/Log.h>

#include <render_frame_shaders.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace quench::render::detail {
namespace {

using gpu::TextureFormat;
using gpu::TextureUsage;

constexpr ShaderStage kFragment = ShaderStage::Fragment;
// Time constants (s): the pupil opens slowly and closes fast.
constexpr double kOpen = 0.9;
constexpr double kClose = 0.35;

} // namespace

bool EyeAdaptation::init(gpu::Device& device, std::uint32_t& pipelines) {
    const gpu::ColorTargetDesc target{TextureFormat::Rgba16Float};
    Result<gpu::GraphicsPipeline> p =
        device.createPipeline({.vertexShader = shaders::render_frame.find("fullscreen_vs"),
                               .fragmentShader = shaders::render_frame.find("eye_fs"),
                               .colorTargets = {&target, 1},
                               .name = "render eye adaptation"});
    if (!p) {
        log::error("render", "pipeline 'render eye adaptation': {}", p.error());
        return false;
    }
    for (gpu::Texture& texture : m_gain) {
        Result<gpu::Texture> t = device.createTexture({.format = TextureFormat::Rgba16Float,
                                                       .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                                       .width = 1,
                                                       .height = 1,
                                                       .name = "render eye adaptation"});
        if (!t) {
            log::error("render", "eye adaptation target: {}", t.error());
            return false;
        }
        texture = std::move(*t);
    }
    m_pipeline = std::move(*p);
    ++pipelines;
    m_valid = false;
    return true;
}

bool EyeAdaptation::look(gpu::CommandBuffer& commands, const gpu::TextureRef& picture, float exposure, float strength,
                         float highlightWeight, double time, bool cut, const gpu::Sampler& linear) {
    if (!ready()) return false;
    const double step = std::clamp(std::abs(time - m_time), 1.0 / 240.0, 0.25);
    m_time = time;
    const bool held = m_valid && !cut;
    shader::PostUniforms uniforms{};
    uniforms.params =
        glm::vec4(held ? float(1.0 - std::exp(-step / kOpen)) : 1.0f,
                  held ? float(1.0 - std::exp(-step / kClose)) : 1.0f, exposure, std::clamp(strength, 0.0f, 1.0f));
    uniforms.params2.x = float(m_frame++ % 1024u);
    uniforms.params2.y = 1.0f - std::clamp(highlightWeight, 0.0f, 1.0f);
    const int next = m_index ^ 1;
    const gpu::ColorTarget color{.texture = m_gain[std::size_t(next)], .load = gpu::LoadOp::DontCare};
    gpu::RenderPass pass = commands.beginRenderPass(color);
    if (!pass) return false;
    const gpu::TextureSamplerBinding textures[] = {{picture, linear}, {m_gain[std::size_t(m_index)], linear}};
    pass.bindPipeline(m_pipeline);
    pass.bindSamplers(kFragment, 0, textures);
    pass.pushUniforms(kFragment, 1, uniforms);
    pass.draw(3);
    pass.end();
    m_index = next;
    m_valid = true;
    return true;
}

} // namespace quench::render::detail
