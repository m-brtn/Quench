#include "SkyCube.h"

#include "shaders/PostUniforms.h"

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
constexpr TextureFormat kFormat = TextureFormat::Rgba16Float;
constexpr TextureUsage kUsage = TextureUsage::ColorTarget | TextureUsage::Sampled;
// Texels per side. The sky is smooth but for the first degree over the horizon.
constexpr std::uint32_t kSize = 128;

} // namespace

bool SkyCube::init(gpu::Device& device, std::uint32_t& pipelines) {
    *this = SkyCube{};
    if (!device.supportsFormat(kFormat, gpu::TextureType::Cube, kUsage)) {
        log::warning("render", "sky cube: no Rgba16Float cube to render to; surfaces reflect the sky's gradient");
        return false;
    }
    const gpu::ColorTargetDesc target{kFormat};
    Result<gpu::GraphicsPipeline> pipeline =
        device.createPipeline({.vertexShader = shaders::render_frame.find("fullscreen_vs"),
                               .fragmentShader = shaders::render_frame.find("sky_face_fs"),
                               .colorTargets = {&target, 1},
                               .name = "render sky face"});
    Result<gpu::Sampler> sampler = device.createSampler({.addressU = gpu::AddressMode::ClampToEdge,
                                                         .addressV = gpu::AddressMode::ClampToEdge,
                                                         .addressW = gpu::AddressMode::ClampToEdge,
                                                         .name = "render clear sky"});
    Result<gpu::Texture> cube = device.createTexture({.type = gpu::TextureType::Cube,
                                                      .format = kFormat,
                                                      .usage = kUsage,
                                                      .width = kSize,
                                                      .height = kSize,
                                                      .layers = 6,
                                                      .name = "render clear sky cube"});
    if (!pipeline || !sampler || !cube) {
        log::error("render", "sky cube: {}", !pipeline ? pipeline.error() : !sampler ? sampler.error() : cube.error());
        return false;
    }
    m_pipeline = std::move(*pipeline);
    m_sampler = std::move(*sampler);
    m_cube = std::move(*cube);
    ++pipelines;
    return true;
}

std::uint32_t SkyCube::draw(gpu::CommandBuffer& commands, shader::FrameUniforms& fu) {
    if (!ready()) return 0;
    // The camera's height counts in the moist air over a sea only (quenchHazeDepth).
    const float above = fu.seaHaze.x > 0.0f ? std::max(fu.cameraPos.y - fu.fogParams.z, 0.0f) : 0.0f;
    // The horizon sinks with it too (quenchSkyAir), by a few degrees at most: drawn again for every third of a texel.
    const float sunk = std::round(std::sqrt(std::max(fu.cameraPos.y, 0.0f) * (2.0f / 6.36e6f)) / 0.004f);
    Sky sky{.light = {fu.sunDir, fu.skyZenith, fu.skyHorizon, fu.skyGround, fu.sunGlow, fu.fogColor, fu.seaHaze,
                      fu.seaHazeColor, fu.overcast, glm::vec4(fu.skyAmbient.w, fu.groundAmbient.w, above, sunk)}};
    std::copy(std::begin(fu.hazeRing), std::end(fu.hazeRing), sky.ring.begin());
    std::uint32_t faces = 0;
    if (!m_valid || sky != m_drawn) {
        commands.beginTiming("sky_cube");
        for (std::uint32_t face = 0; face < 6; ++face) {
            gpu::RenderPass pass = commands.beginRenderPass(
                gpu::ColorTarget{.texture = m_cube, .layer = face, .load = gpu::LoadOp::DontCare});
            if (!pass) continue;
            shader::PostUniforms post{};
            post.params.x = float(face);
            pass.bindPipeline(m_pipeline);
            pass.pushUniforms(kFragment, 0, fu);
            pass.pushUniforms(kFragment, 1, post);
            pass.draw(3);
            pass.end();
            ++faces;
        }
        commands.endTiming();
        m_drawn = sky;
        m_valid = faces == 6;
    }
    // One level: rough surfaces read the sky as sharp as smooth ones do.
    if (m_valid) fu.skyCube = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
    return faces;
}

} // namespace quench::render::detail
