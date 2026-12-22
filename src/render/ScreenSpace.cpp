#include "ScreenSpace.h"

#include "RayTracing.h"

#include <quench/core/Log.h>

#include <render_frame_shaders.h>
#include <render_localshadow_shaders.h>
#include <render_screenspace_shaders.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <iterator>
#include <span>

namespace quench::render::detail {
namespace {

using gpu::TextureFormat;
using gpu::TextureUsage;

constexpr ShaderStage kFragment = ShaderStage::Fragment;
constexpr TextureFormat kTermFormat = TextureFormat::Rg16Float;         // the term and its depth
constexpr TextureFormat kHistoryFormat = TextureFormat::Rgba16Float;    // the accumulated term, its depth and length
constexpr TextureFormat kMaskFormat = TextureFormat::Rgba8Unorm;        // RayTracing's mask, which it also writes into
constexpr TextureFormat kReflectionFormat = TextureFormat::Rgba16Float; // radiance and confidence

} // namespace

bool ScreenSpace::init(gpu::Device& device, std::uint32_t& pipelines, const gpu::Sampler& point,
                       const gpu::Sampler& linear) {
    m_device = &device;
    m_point = &point;
    m_linear = &linear;
    const ShaderBlob* fullscreen = shaders::render_frame.find("fullscreen_vs");
    const auto make = [&](gpu::GraphicsPipeline& out, const char* entry, const gpu::ColorTargetDesc& target,
                          const char* name) {
        const ShaderBlob* shader = shaders::render_screenspace.find(entry);
        if (!shader) shader = shaders::render_localshadow.find(entry);
        if (!shader) {
            log::error("render", "pipeline '{}': the shader is not in this build", name);
            return false;
        }
        Result<gpu::GraphicsPipeline> p = device.createPipeline(
            {.vertexShader = fullscreen, .fragmentShader = shader, .colorTargets = {&target, 1}, .name = name});
        if (!p) {
            log::error("render", "pipeline '{}': {}", name, p.error());
            return false;
        }
        out = std::move(*p);
        ++pipelines;
        return true;
    };
    gpu::ColorTargetDesc alphaOnly{kMaskFormat};
    alphaOnly.blend.writeMask = gpu::ColorWrite::A;
    if (make(m_gtaoPipeline, "ss_gtao_fs", {kTermFormat}, "render gtao") &&
        make(m_temporalPipeline, "ss_gtao_temporal_fs", {kHistoryFormat}, "render gtao temporal") &&
        make(m_blurAlphaPipeline, "ss_gtao_blur_fs", alphaOnly, "render gtao blur (alpha)") &&
        make(m_blurPipeline, "ss_gtao_blur_fs", {kMaskFormat}, "render gtao blur") &&
        make(m_reflectPipeline, "ss_reflect_fs", {kReflectionFormat}, "render ssr") &&
        make(m_resolvePipeline, "ss_reflect_resolve_fs", {kReflectionFormat}, "render ssr resolve") &&
        make(m_localPipeline, "local_shadow_fs", {kMaskFormat}, "render local shadows") &&
        make(m_localBlurPipeline, "local_shadow_blur_fs", {kMaskFormat}, "render local shadows blur"))
        return true;
    m_gtaoPipeline = {};
    m_temporalPipeline = {};
    m_blurAlphaPipeline = {};
    m_blurPipeline = {};
    m_reflectPipeline = {};
    m_resolvePipeline = {};
    m_localPipeline = {};
    m_localBlurPipeline = {};
    log::error("render", "screen-space pipelines failed (logged); no screen-space ambient occlusion or reflections, "
                         "no shadow maps of area lights");
    return false;
}

bool ScreenSpace::createTarget(gpu::Texture& out, TextureFormat format, TextureUsage usage, std::uint32_t width,
                               std::uint32_t height, const char* name) {
    Result<gpu::Texture> t =
        m_device->createTexture({.format = format, .usage = usage, .width = width, .height = height, .name = name});
    if (!t) {
        log::error("render", "target '{}' {} x {}: {}", name, width, height, t.error());
        return false;
    }
    out = std::move(*t);
    return true;
}

bool ScreenSpace::ensureTargets(const Targets& targets) {
    if (m_targets == targets && m_targets.width > 0) return true;
    releaseTargets();
    const std::uint32_t w = targets.width, h = targets.height;
    const TextureUsage target = TextureUsage::ColorTarget | TextureUsage::Sampled;
    // The terms at half resolution: one texel per 2 x 2 pixels (their top-left pixel).
    bool ok = true;
    if (targets.ownDepth)
        ok = createTarget(m_depth, targets.depthFormat, TextureUsage::DepthStencilTarget | TextureUsage::Sampled, w, h,
                          "render screen-space depth");
    if (ok && targets.occlusion)
        ok = createTarget(m_term, kTermFormat, target, (w + 1) / 2, (h + 1) / 2, "render gtao term") &&
             createTarget(m_occlusionHistory[0], kHistoryFormat, target, (w + 1) / 2, (h + 1) / 2,
                          "render gtao history 0") &&
             createTarget(m_occlusionHistory[1], kHistoryFormat, target, (w + 1) / 2, (h + 1) / 2,
                          "render gtao history 1") &&
             (!targets.ownDepth || createTarget(m_mask, kMaskFormat, target, w, h, "render screen-space mask"));
    if (ok && targets.reflections)
        ok = createTarget(m_reflectTerm, kReflectionFormat, target, (w + 1) / 2, (h + 1) / 2, "render ssr term") &&
             createTarget(m_reflections, kReflectionFormat, target, w, h, "render ssr") &&
             (!targets.ownDepth || (createTarget(m_gbufferNormal, RayTracing::gbufferNormalFormat(), target, w, h,
                                                 "render screen-space gbuffer normal") &&
                                    createTarget(m_gbufferAlbedo, RayTracing::gbufferAlbedoFormat(), target, w, h,
                                                 "render screen-space gbuffer albedo")));
    if (ok && (targets.reflections || targets.diffuse))
        ok = createTarget(m_history, targets.imageFormat, TextureUsage::Sampled, w, h, "render screen radiance");
    if (ok && targets.diffuse) {
        for (std::size_t i = 0; i < m_gather.size() && ok; ++i)
            ok = createTarget(m_gather[i], kHistoryFormat, target, (w + 1) / 2, (h + 1) / 2, "render diffuse gather") &&
                 createTarget(m_guide[i], kHistoryFormat, target, (w + 1) / 2, (h + 1) / 2, "render gather geometry");
        if (ok) ok = createTarget(m_diffuse, kHistoryFormat, target, w, h, "render screen diffuse");
    }
    if (ok && targets.localShadows)
        ok = createTarget(m_localTerm, kMaskFormat, target, (w + 1) / 2, (h + 1) / 2, "render local shadows term") &&
             createTarget(m_localShadows, kMaskFormat, target, w, h, "render local shadows");
    if (!ok) {
        releaseTargets();
        return false;
    }
    m_targets = targets;
    return true;
}

void ScreenSpace::releaseTargets() {
    m_depth = {};
    m_term = {};
    m_occlusionHistory = {};
    m_occlusionValid = false;
    m_mask = {};
    m_gbufferNormal = {};
    m_gbufferAlbedo = {};
    m_reflectTerm = {};
    m_reflections = {};
    m_history = {};
    m_diffuse = {};
    m_gather = {};
    m_guide = {};
    dropBounceHistory();
    m_localTerm = {};
    m_localShadows = {};
    m_targets = {};
    m_historyValid = false;
}

glm::mat4 ScreenSpace::occlusionHistoryViewProj(const glm::vec3& cameraPos) const {
    return m_occlusionViewProj * glm::translate(glm::mat4(1.0f), cameraPos - m_occlusionCamera);
}

void ScreenSpace::occlusion(gpu::CommandBuffer& commands, const gpu::Texture& depth, const gpu::Texture& mask,
                            gpu::TextureRef motion, bool keepRgb, const shader::ScreenSpaceUniforms& uniforms,
                            const glm::mat4& viewProj, const glm::vec3& cameraPos) {
    {
        const gpu::ColorTarget color{.texture = m_term, .load = gpu::LoadOp::DontCare, .cycle = true};
        if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
            pass.bindPipeline(m_gtaoPipeline);
            pass.bindSampler(kFragment, 0, {depth, *m_point});
            pass.pushUniforms(kFragment, 1, uniforms);
            pass.draw(3);
            pass.end();
        }
    }
    // The term through its history (without one, uniforms.occlusionParams.w is 0 and the pass copies the term).
    const gpu::Texture& accumulated = m_occlusionHistory[std::size_t(m_occlusionIndex)];
    {
        const gpu::ColorTarget color{.texture = accumulated, .load = gpu::LoadOp::DontCare};
        if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
            const gpu::TextureSamplerBinding samplers[] = {
                {m_term, *m_point},
                {m_occlusionHistory[std::size_t(1 - m_occlusionIndex)], *m_point},
                {motion, *m_point}};
            pass.bindPipeline(m_temporalPipeline);
            pass.bindSamplers(kFragment, 0, samplers);
            pass.pushUniforms(kFragment, 1, uniforms);
            pass.draw(3);
            pass.end();
        }
    }
    m_occlusionIndex = 1 - m_occlusionIndex;
    m_occlusionViewProj = viewProj;
    m_occlusionCamera = cameraPos;
    m_occlusionFrame = m_occlusionValid ? m_occlusionFrame + 1 : 1;
    m_occlusionValid = true;
    const gpu::ColorTarget color{
        .texture = mask, .load = keepRgb ? gpu::LoadOp::Load : gpu::LoadOp::DontCare, .cycle = !keepRgb};
    if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
        const gpu::TextureSamplerBinding samplers[] = {{accumulated, *m_point}, {depth, *m_point}};
        pass.bindPipeline(keepRgb ? m_blurAlphaPipeline : m_blurPipeline);
        pass.bindSamplers(kFragment, 0, samplers);
        pass.pushUniforms(kFragment, 1, uniforms);
        pass.draw(3);
        pass.end();
    }
}

glm::mat4 ScreenSpace::historyViewProj(const glm::vec3& cameraPos) const {
    // The history's matrix takes positions relative to its own camera: shifted by how far the camera moved.
    return m_historyViewProj * glm::translate(glm::mat4(1.0f), cameraPos - m_historyCamera);
}

void ScreenSpace::keepHistory(gpu::CommandBuffer& commands, const gpu::Texture& image, const glm::mat4& viewProj,
                              const glm::vec3& cameraPos) {
    {
        gpu::CopyPass copy = commands.beginCopyPass();
        copy.copy({.texture = image}, {.texture = m_history}, true);
    }
    m_historyViewProj = viewProj;
    m_historyCamera = cameraPos;
    m_historyValid = true;
}

void ScreenSpace::reflect(gpu::CommandBuffer& commands, const gpu::Texture& depth, const gpu::Texture& normal,
                          const shader::ScreenSpaceUniforms& uniforms, const shader::LightUniforms& lights) {
    {
        const gpu::ColorTarget color{.texture = m_reflectTerm, .load = gpu::LoadOp::DontCare, .cycle = true};
        if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
            const gpu::TextureSamplerBinding samplers[] = {
                {depth, *m_point}, {normal, *m_point}, {m_history, *m_linear}};
            pass.bindPipeline(m_reflectPipeline);
            pass.bindSamplers(kFragment, 0, samplers);
            pass.pushUniforms(kFragment, 1, uniforms);
            // The lamps a ray passes (LightDesc::highlightRange).
            shader::ScreenSpaceLamps lamps{};
            static_assert(std::size(lamps.lamps) == QUENCH_MAX_LAMPS);
            lamps.count = glm::vec4(lights.images.w, 0.0f, 0.0f, 0.0f);
            lamps.low = lights.lampLow;
            lamps.high = lights.lampHigh;
            std::copy(std::begin(lights.lamps), std::end(lights.lamps), std::begin(lamps.lamps));
            pass.pushUniforms(kFragment, 2, lamps);
            pass.draw(3);
            pass.end();
        }
    }
    const gpu::ColorTarget color{.texture = m_reflections, .load = gpu::LoadOp::DontCare, .cycle = true};
    if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
        const gpu::TextureSamplerBinding samplers[] = {
            {m_reflectTerm, *m_point}, {depth, *m_point}, {normal, *m_point}};
        pass.bindPipeline(m_resolvePipeline);
        pass.bindSamplers(kFragment, 0, samplers);
        pass.pushUniforms(kFragment, 1, uniforms);
        pass.draw(3);
        pass.end();
    }
}

bool ScreenSpace::initBounce(std::uint32_t& pipelines) {
    // Defer both extra pipelines until a game requests diffuse light.
    const ShaderBlob* fullscreen = shaders::render_frame.find("fullscreen_vs");
    const auto make = [&](gpu::GraphicsPipeline& out, const char* entry, std::size_t count) {
        const ShaderBlob* shader = shaders::render_screenspace.find(entry);
        if (!shader) {
            log::error("render", "pipeline '{}': the shader is not in this build", entry);
            return false;
        }
        const gpu::ColorTargetDesc outputs[] = {{kHistoryFormat}, {kHistoryFormat}};
        auto p = m_device->createPipeline(
            {.vertexShader = fullscreen, .fragmentShader = shader, .colorTargets = {outputs, count}, .name = entry});
        if (!p) {
            log::error("render", "pipeline '{}': {}", entry, p.error());
            return false;
        }
        out = std::move(*p);
        ++pipelines;
        return true;
    };
    return make(m_gatherPipeline, "ss_bounce_fs", 2) && make(m_upsamplePipeline, "ss_bounce_resolve_fs", 1);
}

void ScreenSpace::bounce(gpu::CommandBuffer& commands, const gpu::Texture& depth, shader::ScreenSpaceUniforms params,
                         const glm::vec3& cameraPos, const std::optional<glm::mat4>& frame, float radius) {
    const bool history = bounceHistory(frame);
    if (!history) m_bounceFrames = 0;
    params.bounce = glm::vec4(std::clamp(radius, 0.1f, 10.0f), float(m_bounceFrames % 64),
                              float(std::min(m_bounceFrames, 2u)), float(std::min(m_bounceFrames, 8u)));
    glm::mat4 motion(1.0f);
    if (history) {
        if (frame) {
            // current camera-relative world -> local -> previous camera-relative world. Subtract the
            // origins before rotating, so the precision of small motions survives a large world.
            const glm::mat3 rotation = glm::mat3(*m_bounceFrame) * glm::transpose(glm::mat3(*frame));
            motion = glm::mat4(rotation);
            motion[3] = glm::vec4(rotation * (cameraPos - glm::vec3((*frame)[3])) +
                                      (glm::vec3((*m_bounceFrame)[3]) - m_historyCamera),
                                  1.0f);
        } else {
            motion[3] = glm::vec4(cameraPos - m_historyCamera, 1.0f);
        }
    }
    params.bounceTransform = motion;
    params.bounceViewProj = m_historyViewProj * motion;
    const auto next = m_gatherIndex;
    const auto prior = 1 - next;
    const gpu::ColorTarget outputs[] = {{.texture = m_gather[next], .load = gpu::LoadOp::DontCare},
                                        {.texture = m_guide[next], .load = gpu::LoadOp::DontCare}};
    if (gpu::RenderPass pass = commands.beginRenderPass(outputs, nullptr)) {
        const gpu::TextureSamplerBinding samplers[] = {
            {depth, *m_point}, {m_history, *m_linear}, {m_guide[prior], *m_point}, {m_gather[prior], *m_point}};
        pass.bindPipeline(m_gatherPipeline);
        pass.bindSamplers(kFragment, 0, samplers);
        pass.pushUniforms(kFragment, 1, params);
        pass.draw(3);
        pass.end();
    }
    if (history) {
        const gpu::ColorTarget color{.texture = m_diffuse, .load = gpu::LoadOp::DontCare, .cycle = true};
        if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
            const gpu::TextureSamplerBinding samplers[] = {
                {depth, *m_point}, {m_guide[next], *m_point}, {m_gather[next], *m_point}};
            pass.bindPipeline(m_upsamplePipeline);
            pass.bindSamplers(kFragment, 0, samplers);
            pass.pushUniforms(kFragment, 1, params);
            pass.draw(3);
            pass.end();
        }
    }
    m_gatherIndex = prior;
    m_bounceFrame = frame;
    ++m_bounceFrames;
}

void ScreenSpace::resolveLocalShadows(gpu::CommandBuffer& commands, const gpu::Texture& depth, const gpu::Texture& maps,
                                      const gpu::Sampler& mapSampler, const shader::LightUniforms& lights) {
    {
        const gpu::ColorTarget color{.texture = m_localTerm, .load = gpu::LoadOp::DontCare, .cycle = true};
        if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
            const gpu::TextureSamplerBinding samplers[] = {{depth, *m_point}, {maps, mapSampler}};
            pass.bindPipeline(m_localPipeline);
            pass.bindSamplers(kFragment, 0, samplers);
            pass.pushUniforms(kFragment, 1, lights);
            pass.draw(3);
            pass.end();
        }
    }
    const gpu::ColorTarget color{.texture = m_localShadows, .load = gpu::LoadOp::DontCare, .cycle = true};
    if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
        const gpu::TextureSamplerBinding samplers[] = {{m_localTerm, *m_point}, {depth, *m_point}};
        pass.bindPipeline(m_localBlurPipeline);
        pass.bindSamplers(kFragment, 0, samplers);
        pass.draw(3);
        pass.end();
    }
}

} // namespace quench::render::detail
