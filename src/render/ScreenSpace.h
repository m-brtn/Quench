#pragma once

// The renderer's screen-space effects: what the surfaces read in place of a traced effect where the device cannot
// trace (RenderSettings::screenSpaceFallbacks) or where a game asks for them. Ambient occlusion: GTAO from the depth
// of the opaque surfaces (the ray tracing prepass's, or a depth prepass of its own where nothing is traced), blurred
// into alpha of the mask the surfaces read. Reflections: rays marched through that depth with the G-buffer's normal
// and roughness, their hits' color from the previous frame's image (kept here). docs/render.md, "Screen-space
// effects". Local lights' shadow maps in frames where an area light has them: read per 2 x 2 pixels at that depth and
// blurred into a target the surfaces read as traced local shadows (docs/render.md, "Local light shadow maps").

#include "shaders/ScreenSpaceUniforms.h"

#include <quench/SceneUniforms.h>
#include <quench/gpu/CommandBuffer.h>
#include <quench/gpu/Device.h>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>

namespace quench::render::detail {

class ScreenSpace {
public:
    // false when a pipeline fails (logged): the effects are left out. `pipelines` counts the ones made.
    bool init(gpu::Device& device, std::uint32_t& pipelines, const gpu::Sampler& point, const gpu::Sampler& linear);
    bool ready() const { return static_cast<bool>(m_resolvePipeline); }

    struct Targets {
        std::uint32_t width = 0, height = 0; // the render size
        gpu::TextureFormat depthFormat = gpu::TextureFormat::Invalid;
        gpu::TextureFormat imageFormat = gpu::TextureFormat::Invalid; // the HDR image's (the reflections' history)
        bool ownDepth = false; // a depth prepass of its own (frames where nothing is traced), and its G-buffer
        bool occlusion = false;
        bool reflections = false;
        bool diffuse = false;
        bool localShadows = false;
        friend bool operator==(const Targets&, const Targets&) = default;
    };
    bool ensureTargets(const Targets& targets);
    void releaseTargets();
    const gpu::Texture& depth() const { return m_depth; }
    const gpu::Texture& mask() const { return m_mask; }
    // The own prepass's G-buffer (with ownDepth and reflections), in RayTracing's formats.
    const gpu::Texture& gbufferNormal() const { return m_gbufferNormal; }
    const gpu::Texture& gbufferAlbedo() const { return m_gbufferAlbedo; }
    const gpu::Texture& reflections() const { return m_reflections; }
    const gpu::Texture& diffuse() const { return m_diffuse; }
    const gpu::Texture& localShadows() const { return m_localShadows; }

    // GTAO from `depth` (at half resolution), accumulated over frames, into alpha of `mask` (an Rgba8Unorm target of
    // the render size, blurred and upsampled): rgb 1, or kept with keepRgb (the traced sun's visibility). `viewProj`
    // is this frame's camera-relative view-projection without the TAA jitter (ScreenSpaceUniforms::
    // occlusionViewProj), kept with `cameraPos` for the next frame's look into this one. `motion`: the frame's motion
    // vectors, read with rayOrigin.w (else any texture).
    void occlusion(gpu::CommandBuffer& commands, const gpu::Texture& depth, const gpu::Texture& mask,
                   gpu::TextureRef motion, bool keepRgb, const shader::ScreenSpaceUniforms& uniforms,
                   const glm::mat4& viewProj, const glm::vec3& cameraPos);
    // The accumulated occlusion of the last frame: valid when that frame ran occlusion() at this size.
    bool occlusionHistoryValid() const { return m_occlusionValid; }
    // Its view-projection for camera-relative positions of a frame whose camera is at `cameraPos`.
    glm::mat4 occlusionHistoryViewProj(const glm::vec3& cameraPos) const;
    // The frames accumulated without a break, the next frame's noise: 0 without a history, so a frame that starts
    // over is the same image whatever came before it.
    std::uint32_t occlusionFrame() const { return m_occlusionValid ? m_occlusionFrame : 0; }
    // A frame without occlusion(), or a cut: the next one starts over.
    void dropOcclusionHistory() { m_occlusionValid = false; }

    // The previous frame's image: valid when the last frame kept one at this size.
    bool historyValid() const { return m_historyValid; }
    // Its view-projection for camera-relative positions of a frame whose camera is at `cameraPos`.
    glm::mat4 historyViewProj(const glm::vec3& cameraPos) const;
    // Copies this frame's HDR image (the render size, imageFormat) as the next frame's history; `viewProj` is the
    // camera-relative view-projection it was drawn with.
    void keepHistory(gpu::CommandBuffer& commands, const gpu::Texture& image, const glm::mat4& viewProj,
                     const glm::vec3& cameraPos);
    void dropHistory() { m_historyValid = false; }
    // Reflections from `depth` and the G-buffer's `normal` (at half resolution, hits from the history) into
    // reflections(): rgb radiance, a confidence. `lights`: the frame's, for the lamps a ray passes.
    void reflect(gpu::CommandBuffer& commands, const gpu::Texture& depth, const gpu::Texture& normal,
                 const shader::ScreenSpaceUniforms& uniforms, const shader::LightUniforms& lights);

    // Keep the half-resolution geometry even on a cut. The next frame needs it to reject hidden light
    // sources. Normal and depth come from the same depth prepass as GTAO. No G-buffer is needed.
    bool initBounce(std::uint32_t& pipelines);
    bool bounceReady() const { return static_cast<bool>(m_gatherPipeline) && static_cast<bool>(m_upsamplePipeline); }
    void dropBounceHistory() { m_bounceFrames = 0; }
    bool bounceHistory(const std::optional<glm::mat4>& frame) const {
        return m_bounceFrames > 0 && m_historyValid && frame.has_value() == m_bounceFrame.has_value();
    }
    void bounce(gpu::CommandBuffer& commands, const gpu::Texture& depth, shader::ScreenSpaceUniforms params,
                const glm::vec3& cameraPos, const std::optional<glm::mat4>& frame, float radius);

    // The shadows of the lights with shadow maps (LocalLight::cone.y = channel + 1) from `depth` (at half resolution,
    // the shadow maps through `mapSampler`) into localShadows() (Rgba8Unorm, the render size, blurred and upsampled).
    void resolveLocalShadows(gpu::CommandBuffer& commands, const gpu::Texture& depth, const gpu::Texture& maps,
                             const gpu::Sampler& mapSampler, const shader::LightUniforms& lights);

private:
    bool createTarget(gpu::Texture& out, gpu::TextureFormat format, gpu::TextureUsage usage, std::uint32_t width,
                      std::uint32_t height, const char* name);

    gpu::Device* m_device = nullptr;
    const gpu::Sampler* m_point = nullptr;
    const gpu::Sampler* m_linear = nullptr;
    gpu::GraphicsPipeline m_gtaoPipeline;
    gpu::GraphicsPipeline m_temporalPipeline;
    gpu::GraphicsPipeline m_blurPipeline;      // writes the mask's rgb (1) and alpha
    gpu::GraphicsPipeline m_blurAlphaPipeline; // writes its alpha only
    gpu::GraphicsPipeline m_reflectPipeline;
    gpu::GraphicsPipeline m_resolvePipeline;
    gpu::GraphicsPipeline m_gatherPipeline;
    gpu::GraphicsPipeline m_upsamplePipeline;
    gpu::GraphicsPipeline m_localPipeline;
    gpu::GraphicsPipeline m_localBlurPipeline;
    gpu::Texture m_depth, m_term, m_mask, m_localTerm, m_localShadows;
    std::array<gpu::Texture, 2> m_occlusionHistory; // the accumulated term: this frame's and the last one's
    int m_occlusionIndex = 0;                       // the one this frame writes
    glm::mat4 m_occlusionViewProj{1.0f};
    glm::vec3 m_occlusionCamera{0.0f};
    bool m_occlusionValid = false;
    std::uint32_t m_occlusionFrame = 0;
    gpu::Texture m_gbufferNormal, m_gbufferAlbedo, m_reflectTerm, m_reflections, m_history;
    std::array<gpu::Texture, 2> m_gather;
    std::array<gpu::Texture, 2> m_guide;
    gpu::Texture m_diffuse;
    std::optional<glm::mat4> m_bounceFrame;
    std::uint32_t m_bounceFrames = 0;
    std::size_t m_gatherIndex = 0;
    Targets m_targets{};
    glm::mat4 m_historyViewProj{1.0f};
    glm::vec3 m_historyCamera{0.0f};
    bool m_historyValid = false;
};

} // namespace quench::render::detail
