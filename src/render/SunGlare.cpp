#include "SunGlare.h"

#include <quench/core/Log.h>

#include <render_frame_shaders.h>
#include <render_glare_shaders.h>

#include <glm/matrix.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace quench::render::detail {
namespace {

using gpu::TextureFormat;
using gpu::TextureUsage;

constexpr ShaderStage kFragment = ShaderStage::Fragment;
constexpr TextureFormat kVisibleFormat = TextureFormat::Rgba16Float;
// The glare follows what hides the sun with this time constant (s): the lens is quick, an eye that looks at leaves
// passing over the sun is not.
constexpr double kHold = 0.055;

} // namespace

bool SunGlare::init(gpu::Device& device, TextureFormat hdrFormat, std::uint32_t& pipelines) {
    const auto make = [&](gpu::GraphicsPipeline& out, const char* entry, const gpu::ColorTargetDesc& target,
                          const char* name) {
        Result<gpu::GraphicsPipeline> p =
            device.createPipeline({.vertexShader = shaders::render_frame.find("fullscreen_vs"),
                                   .fragmentShader = shaders::render_glare.find(entry),
                                   .colorTargets = {&target, 1},
                                   .name = name});
        if (!p) {
            log::error("render", "pipeline '{}': {}", name, p.error());
            return false;
        }
        out = std::move(*p);
        ++pipelines;
        return true;
    };
    bool ok = make(m_visiblePipeline, "glare_visible_fs", {kVisibleFormat}, "render sun visible") &&
              make(m_glarePipeline, "glare_fs", {hdrFormat, gpu::BlendState::additive()}, "render sun glare");
    for (gpu::Texture& texture : m_visible) {
        if (!ok) break;
        Result<gpu::Texture> t = device.createTexture({.format = kVisibleFormat,
                                                       .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                                       .width = 1,
                                                       .height = 1,
                                                       .name = "render sun visible"});
        if (!t) {
            log::error("render", "sun glare target: {}", t.error());
            ok = false;
            break;
        }
        texture = std::move(*t);
    }
    if (!ok) *this = SunGlare{};
    m_valid = false;
    return ok;
}

bool SunGlare::draw(gpu::CommandBuffer& commands, const Frame& frame, const shader::FrameUniforms& fu,
                    const gpu::Sampler& linear) {
    if (!ready()) return false;
    const glm::vec3 sun = glm::mat3(frame.view) * frame.towardSun;
    const glm::vec2 lens(1.0f / std::max(std::abs(frame.proj[0][0]), 1e-4f),
                         1.0f / std::max(std::abs(frame.proj[1][1]), 1e-4f));
    if (frame.cut) m_valid = false;
    if (sun.z >= -0.05f) return false;
    // How far outside the picture the sun is, in halves of its height.
    const glm::vec2 at = glm::vec2(sun.x, sun.y) / -sun.z / lens;
    const float outside = std::max((std::abs(at.x) - 1.0f) * lens.x / lens.y, std::abs(at.y) - 1.0f);
    const float left = 1.0f - glm::smoothstep(0.03f, 0.5f, outside);
    if (left <= 0.0f) return false;

    const double step = std::clamp(std::abs(frame.time - m_time), 1.0 / 240.0, 0.25);
    m_time = frame.time;
    const float weight = m_valid ? float(1.0 - std::exp(-step / kHold)) : 1.0f;
    const auto size = glm::vec2(float(frame.picture.desc.width), float(frame.picture.desc.height));
    const shader::GlareUniforms uniforms{glm::vec4(sun.x, sun.y, -sun.z, frame.angularRadius),
                                         glm::vec4(lens, std::max(frame.ghosts, 0.0f), left),
                                         glm::vec4(glm::max(frame.light, glm::vec3(0.0f)), weight),
                                         glm::vec4(1.0f / glm::max(size, glm::vec2(1.0f)), 0.0f, 0.0f)};
    const int next = m_index ^ 1;
    {
        const gpu::ColorTarget color{.texture = m_visible[std::size_t(next)], .load = gpu::LoadOp::DontCare};
        gpu::RenderPass pass = commands.beginRenderPass(color);
        if (!pass) return false;
        const gpu::TextureSamplerBinding textures[] = {{frame.picture, linear},
                                                       {m_visible[std::size_t(m_index)], linear}};
        pass.bindPipeline(m_visiblePipeline);
        pass.bindSamplers(kFragment, 0, textures);
        pass.pushUniforms(kFragment, 0, fu);
        pass.pushUniforms(kFragment, 1, uniforms);
        pass.draw(3);
        pass.end();
    }
    m_index = next;
    m_valid = true;
    const gpu::ColorTarget color{.texture = frame.bloom, .load = gpu::LoadOp::Load};
    gpu::RenderPass pass = commands.beginRenderPass(color);
    if (!pass) return false;
    pass.bindPipeline(m_glarePipeline);
    pass.bindSampler(kFragment, 0, {m_visible[std::size_t(m_index)], linear});
    pass.pushUniforms(kFragment, 0, fu);
    pass.pushUniforms(kFragment, 1, uniforms);
    pass.draw(3);
    pass.end();
    return true;
}

} // namespace quench::render::detail
