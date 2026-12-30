#include "PathTracer.h"

#include <quench/core/Log.h>

#include <glm/vec4.hpp>

#include <algorithm>

namespace quench::render::detail {
namespace {

// 32-bit floats: a mean of thousands of samples in half floats stops moving long before it converges.
constexpr gpu::TextureFormat kAccumulationFormat = gpu::TextureFormat::Rgba32Float;

} // namespace

bool PathTracer::init(gpu::Device& device, RayTracing& rays) {
    m_device = &device;
    Result<gpu::GraphicsPipeline> p = rays.hitPipeline("pt_fs", kAccumulationFormat, "render path tracer");
    Result<gpu::GraphicsPipeline> maps =
        rays.hitPipeline("pt_maps_fs", kAccumulationFormat, "render path tracer (normal maps)");
    if (!p || !maps) {
        log::error("render", "path tracer pipeline: {}", !p ? p.error() : maps.error());
        return false;
    }
    m_pipelines[0][0] = std::move(*p);
    m_pipelines[0][1] = std::move(*maps);
    return true;
}

bool PathTracer::ensureSurfacePipelines(RayTracing& rays) {
    if (m_pipelines[1][0]) return true;
    if (m_surfaceFailed) return false;
    Result<gpu::GraphicsPipeline> p =
        rays.hitPipeline("pt_fs", kAccumulationFormat, "render path tracer (surfaces)", true);
    Result<gpu::GraphicsPipeline> maps =
        rays.hitPipeline("pt_maps_fs", kAccumulationFormat, "render path tracer (surfaces, normal maps)", true);
    if (!p || !maps) {
        log::error("render", "path tracer pipeline of surfaces: {}; their hits take the standard surface",
                   !p ? p.error() : maps.error());
        m_surfaceFailed = true;
        return false;
    }
    m_pipelines[1][0] = std::move(*p);
    m_pipelines[1][1] = std::move(*maps);
    return true;
}

bool PathTracer::ensureTargets(std::uint32_t width, std::uint32_t height) {
    if (m_accumulation[0] && m_width == width && m_height == height) return true;
    release();
    for (int i = 0; i < 2; ++i) {
        Result<gpu::Texture> t =
            m_device->createTexture({.format = kAccumulationFormat,
                                     .usage = gpu::TextureUsage::ColorTarget | gpu::TextureUsage::Sampled,
                                     .width = width,
                                     .height = height,
                                     .name = "render path tracer"});
        if (!t) {
            log::error("render", "target 'render path tracer' {} x {}: {}", width, height, t.error());
            release();
            return false;
        }
        m_accumulation[std::size_t(i)] = std::move(*t);
    }
    m_width = width;
    m_height = height;
    return true;
}

void PathTracer::release() {
    m_accumulation = {};
    m_width = m_height = 0;
    m_samples = 0;
}

const gpu::Texture& PathTracer::render(gpu::CommandBuffer& commands, RayTracing& rays, shader::RayHitUniforms uniforms,
                                       const shader::LightUniforms& lights, const shader::PathWaterUniforms& water,
                                       std::uint64_t state, int bounces, int maxSamples, const gpu::Sampler& point,
                                       const gpu::Texture& stars) {
    if (state != m_state) {
        m_state = state;
        m_samples = 0;
    }
    if (m_samples >= std::uint32_t(std::max(maxSamples, 1))) return m_accumulation[std::size_t(m_index)];
    const int write = m_index ^ 1;
    uniforms.path =
        glm::vec4(float(std::clamp(bounces, 1, 16)), float(m_samples), m_samples == 0 ? 1.0f : 0.0f, uniforms.path.w);
    const bool surfaces = rays.surfaceHits() && ensureSurfacePipelines(rays);
    commands.beginTiming("path");
    const gpu::ColorTarget color{
        .texture = m_accumulation[std::size_t(write)], .load = gpu::LoadOp::DontCare, .cycle = true};
    if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
        pass.bindPipeline(m_pipelines[surfaces ? 1 : 0][rays.normalMaps() ? 1 : 0]);
        rays.bindPathHits(pass);
        if (uniforms.path.w > 0.0f) pass.bindSampler(ShaderStage::Fragment, 4, {rays.mask(), point});
        pass.bindSampler(ShaderStage::Fragment, 10, {m_accumulation[std::size_t(m_index)], point});
        pass.bindSampler(ShaderStage::Fragment, 12, {rays.gbufferAlbedo(), point});
        pass.bindSampler(ShaderStage::Fragment, 11, {stars, point});
        pass.pushUniforms(ShaderStage::Fragment, 1, uniforms);
        pass.pushUniforms(ShaderStage::Fragment, 2, lights);
        pass.pushUniforms(ShaderStage::Fragment, 3, water);
        pass.draw(3);
        pass.end();
    }
    commands.endTiming();
    m_index = write;
    ++m_samples;
    return m_accumulation[std::size_t(m_index)];
}

bool PathTracer::renderLive(gpu::CommandBuffer& commands, RayTracing& rays, shader::RayHitUniforms uniforms,
                            const shader::LightUniforms& lights, const shader::PathWaterUniforms& water, int bounces,
                            std::uint32_t frame, const gpu::Texture& image, gpu::TextureFormat imageFormat,
                            const gpu::Texture& depth, gpu::TextureFormat depthFormat, const gpu::Sampler& point,
                            const gpu::Texture& stars) {
    m_samples = 0; // the mean, when it is asked for again, starts anew
    const auto ready = [&](std::size_t set) {
        if (m_live[set][0]) return true;
        if (m_liveFailed[set]) return false;
        const auto formats = RayTracing::pathFormats(imageFormat);
        const char* const entries[] = {"pt_live_fs", "pt_live_maps_fs"};
        for (std::size_t maps = 0; maps < 2; ++maps) {
            Result<gpu::GraphicsPipeline> p =
                rays.hitPipeline(entries[maps], formats, depthFormat, "render path tracer (live)", set == 1);
            if (!p) {
                log::error("render", "path tracer pipeline '{}': {}", entries[maps], p.error());
                m_live[set] = {};
                m_liveFailed[set] = true;
                return false;
            }
            m_live[set][maps] = std::move(*p);
        }
        return true;
    };
    const std::size_t set = rays.surfaceHits() && ready(1) ? 1 : 0;
    if (!ready(set)) return false;
    uniforms.path = glm::vec4(float(std::clamp(bounces, 1, 16)), float(frame), 0.0f, uniforms.path.w);
    const gpu::ColorTarget colors[] = {{.texture = image, .load = gpu::LoadOp::DontCare, .cycle = true},
                                       {.texture = rays.diffuseAlbedo(), .load = gpu::LoadOp::DontCare, .cycle = true},
                                       {.texture = rays.specularAlbedo(), .load = gpu::LoadOp::DontCare, .cycle = true},
                                       {.texture = rays.roughness(), .load = gpu::LoadOp::DontCare, .cycle = true},
                                       {.texture = rays.pathNormal(), .load = gpu::LoadOp::DontCare, .cycle = true}};
    const gpu::DepthTarget target{.texture = depth, .store = gpu::StoreOp::Store, .clearDepth = 0.0f, .cycle = true};
    commands.beginTiming("path");
    gpu::RenderPass pass = commands.beginRenderPass(colors, &target);
    if (pass) {
        pass.bindPipeline(m_live[set][rays.normalMaps() ? 1 : 0]);
        rays.bindPathHits(pass);
        if (uniforms.path.w > 0.0f) pass.bindSampler(ShaderStage::Fragment, 4, {rays.mask(), point});
        pass.bindSampler(ShaderStage::Fragment, 10, {stars, point}); // the mean's place
        pass.bindSampler(ShaderStage::Fragment, 12, {rays.gbufferAlbedo(), point});
        pass.bindSampler(ShaderStage::Fragment, 11, {stars, point});
        pass.pushUniforms(ShaderStage::Fragment, 1, uniforms);
        pass.pushUniforms(ShaderStage::Fragment, 2, lights);
        pass.pushUniforms(ShaderStage::Fragment, 3, water);
        pass.draw(3);
        pass.end();
    }
    commands.endTiming();
    return true;
}

} // namespace quench::render::detail
