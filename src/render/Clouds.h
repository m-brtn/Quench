#pragma once

// The scene's clouds (RenderSettings::clouds, docs/weather.md): every frame with a weather, before the HDR pass, the
// weather map around the camera (quench_weather's field, drawn by the GPU), the clouds' shadow on the ground, the
// volumetric march at a share of the render size with its accumulation over frames, and the faces of the sky cube
// that surfaces reflect; in the HDR pass the sky with the clouds over it. The 2D cloud layer is the fallback where
// the device cannot render to a 3D texture, and the cheap setting.

#include "shaders/CloudUniforms.h"

#include <quench/SceneUniforms.h>
#include <quench/gpu/CommandBuffer.h>
#include <quench/gpu/Device.h>
#include <quench/render/Renderer.h>
#include <quench/weather/Weather.h>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <vector>

namespace quench::render::detail {

class CloudRenderer {
public:
    // Pipelines, samplers and the 2D layer's noise; false when one fails (logged): no clouds. `pipelines` counts the
    // ones made. The 3D noise is made when volumetric clouds are first drawn, the high clouds' with the first clouds.
    bool init(gpu::Device& device, gpu::TextureFormat hdrFormat, gpu::TextureFormat depthFormat,
              std::uint32_t& pipelines);
    bool ready() const { return static_cast<bool>(m_skyLayerPipeline); }
    // What the device can do (before init). The volumetric clouds: sample 3D textures of Rgb10a2Unorm (the noise) and
    // R16Float (the heaps), render to what is copied into them, an Rgb10a2Unorm 2D array and R16Float targets, and to
    // Rgba16Float targets. The sky cube: render to and sample an Rgba16Float cube.
    static bool volumeSupported(gpu::Device& device);
    static bool cubeSupported(gpu::Device& device);

    struct Frame {
        const weather::Weather* weather = nullptr;
        Clouds mode = Clouds::Off;
        bool cube = false;
        std::uint32_t renderWidth = 0, renderHeight = 0;
        glm::mat4 viewProjStable{1.0f};
        glm::mat4 prevViewProjStable{1.0f};
        bool cut = false;
        std::uint64_t sequence = 0; // frames since the last cut
        // The weather maps (Rain.h, kWeatherMapsFormat): the shadow is drawn into their first region; null: none.
        const gpu::Texture* maps = nullptr;
        glm::vec4 sea{0.0f}; // CloudUniforms::sea: WaterRenderer::fromAfar() of the scene's open sea
    };
    // Outside passes, before the HDR pass: the cloud passes with `fu` in fragment slot 0 (pushed here), then the
    // cloud fields of `fu` (cloudShadow, skyCube, overcast) and the light under the clouds (its ambient and fog
    // colors) for the rest of the frame. Fills the clouds' numbers of `stats`.
    void render(gpu::CommandBuffer& commands, const RenderSettings& settings, const Frame& frame,
                shader::FrameUniforms& fu, RenderStats& stats);
    // In the HDR pass in place of the plain sky (after render() drew this frame's clouds).
    bool drawsSky() const { return m_skyMode != Clouds::Off; }
    void drawSky(gpu::RenderPass& pass, const gpu::TextureSamplerBinding& stars);
    // Whether this frame's clouds can lie in front of the scene's surfaces: a camera at `cameraHeight` (m) over the
    // cloud base, or surfaces up to `sceneTop` (m) that reach it.
    bool drawsOver(float cameraHeight, float sceneTop) const;
    // After the HDR pass's opaque surfaces and sky, in a pass of its own over `hdr`: the clouds in front of the
    // surfaces, by the scene's `depth` (sampled). For the 2D layer also the map that where() and through() give.
    void drawOver(gpu::CommandBuffer& commands, const gpu::Texture& hdr, const gpu::Texture& depth,
                  const shader::FrameUniforms& fu);
    // This frame's shadow is in the weather maps (surface sampler 14).
    bool shadows() const { return m_shadows; }
    // How much longer this frame is exposed for the light that the clouds over the camera take away
    // (RenderSettings::cloudAdaptation; 1 without clouds).
    float exposure() const { return m_exposure; }
    // Surface sampler 15 (the sky cube); a placeholder when there is none.
    gpu::TextureSamplerBinding cubeBinding(const gpu::Texture& noCube, const gpu::Sampler& sampler) const;
    // The weather map of this frame (precipitation in b, with mips; the rain's shafts) and where it is: xy its corner
    // (world xz, m), z 1 / its size (1/m), w its texels per metre; the cloud base (m).
    gpu::TextureSamplerBinding weatherMap() const { return {m_weatherMap, m_weatherSampler}; }
    glm::vec4 weatherMapPlace() const;
    float cloudBase() const { return m_uniforms.layer.x; }
    // The height (m) at which the rain leaves the clouds: over the base where each cloud stands on a foot of its own
    // (cloudFoot in clouds.hlsl), or there would be a gap between a shower and its cloud.
    float rainTop() const { return m_uniforms.layer.x + (m_uniforms.march.w > 0.1f ? 260.0f : 0.0f); }
    // How high the clouds stand over each place, from above (r: km over their base, below 0 beside them), and where it
    // is read: xy how far the air has moved (m), z 1 / its size (1/m), 0 without it (Clouds::Layer).
    gpu::TextureSamplerBinding heapMap() const { return {m_heapMap, m_noiseSampler}; }
    glm::vec4 heapPlace() const;
    // For what is drawn after drawOver() (no texture without it, but for the volumetric clouds): the clouds along each
    // view ray. marched(): the volumetric ones' light (premultiplied radiance, transmittance in a; none for a storm's
    // bank from below, which stormSky lights). where(): at what distances they are (quenchCloudsTaken in
    // quench/Clouds.hlsli). through(): in a what they let through.
    gpu::TextureSamplerBinding marched() const;
    gpu::TextureSamplerBinding where() const;
    gpu::TextureSamplerBinding through() const;
    // Frees the targets and the 3D noise (clouds off).
    void release();

private:
    bool ensureNoise(gpu::CommandBuffer& commands);
    bool ensureHigh(gpu::CommandBuffer& commands);
    // The march's size and the accumulated clouds'.
    bool ensureTargets(std::uint32_t width, std::uint32_t height, std::uint32_t fullWidth, std::uint32_t fullHeight);
    bool ensureCube(std::uint32_t size);
    bool ensureHeaps(bool solids);
    // `tallest`: the height (m) that the highest of them can reach.
    bool drawHeaps(gpu::CommandBuffer& commands, const shader::WeatherUniforms& wu, glm::vec2 camXz, float tallest);
    bool createTexture(gpu::Texture& out, const gpu::TextureDesc& desc);

    gpu::Device* m_device = nullptr;
    gpu::Sampler m_weatherSampler, m_noiseSampler, m_highSampler, m_cubeSampler, m_pointSampler, m_linearSampler;
    gpu::GraphicsPipeline m_noisePipeline, m_volumeNoisePipeline, m_noiseLevelPipeline, m_heapPipeline, m_solidPipeline,
        m_weatherPipeline, m_shadowPipeline, m_shadowLayerPipeline, m_marchPipeline, m_temporalPipeline, m_skyPipeline,
        m_skyLayerPipeline, m_overPipeline, m_overLayerPipeline, m_layerWherePipeline, m_cubePipeline,
        m_cubeLayerPipeline;
    gpu::Texture m_layerNoise, m_highNoise, m_shapeNoise, m_detailNoise;
    bool m_noiseFailed = false;
    // The heaped clouds (clouds.hlsl): a map of them from above (cloud_heaps_fs) and two solids, a near one and a wide
    // one (cloud_heap_solid_fs), all drawn strip by strip in turns. A solid's level is drawn into a 2D texture and
    // copied into the volume when it is whole.
    struct HeapSolid {
        gpu::Texture volume, level;
        std::uint32_t turn = 0;    // the next strip
        std::uint32_t missing = 0; // the strips to draw before it holds the clouds of this weather
        float owed = 0.0f;         // the strips that are due, with the part of one
        float hurry = 0.0f;        // of those, what the camera's way or other weather made due: they do not wait
        float share = 0.0f;        // how much it counts
    };
    gpu::Texture m_heapMap;
    std::uint32_t m_heapStrip = 0; // the next one
    float m_heapOwed = 0.0f;       // the strips that are due
    bool m_heapValid = false;
    bool m_heapsFailed = false, m_solidsFailed = false;
    std::array<HeapSolid, 2> m_heapSolids;
    // The middle of the wide solid, which is drawn more often than the rest of it.
    struct HeapMiddle {
        gpu::Texture level;
        glm::uvec2 corner{0};   // where this level of it begins in the volume (texels)
        std::uint32_t turn = 0; // the next strip
        float owed = 0.0f;      // the strips that are due, with the part of one
    } m_heapMiddle;
    // Of the last frame: the weather, whether it was a storm and a marine sky, the place in the air (m), how high the
    // solids reach (m).
    shader::WeatherUniforms m_heapWeather{};
    glm::vec2 m_heapKind{0.0f};
    glm::vec2 m_heapCentre{0.0f};
    float m_heapHeight = 0.0f;
    gpu::Texture m_weatherMap;
    shader::WeatherUniforms m_mapWeather{};                // what it was last drawn from
    glm::vec2 m_weatherOrigin{0.0f}, m_shadowOrigin{0.0f}; // of the maps' contents
    float m_shadowHeight = 0.0f;                           // the plane the shadow map lies on
    bool m_weatherValid = false, m_shadowValid = false;
    std::uint64_t m_frame = 0; // the maps are drawn in turns
    // The march and where its clouds are along each ray (clouds.hlsl, CloudMarchOut), and both over the frames, at up
    // to twice the march's size. Once the history has built up only a corner of the march's targets is drawn.
    gpu::Texture m_march, m_marchWhere;
    gpu::Texture m_layerWhere; // the 2D layer's, at half the render size; `m_layerPlaced`: this frame's
    bool m_layerPlaced = false;
    std::array<gpu::Texture, 2> m_history, m_whereHistory;
    int m_historyIndex = 0;
    bool m_historyValid = false;
    std::uint32_t m_historyFrames = 0; // blended into the history since it began
    glm::vec2 m_air{0.0f};             // how far the air had moved in the last frame
    std::uint32_t m_width = 0, m_height = 0, m_fullWidth = 0, m_fullHeight = 0;
    gpu::Texture m_cube;
    std::uint32_t m_cubeSize = 0;
    int m_cubeFace = 0;              // the next face to draw
    int m_cubeFacesDrawn = 0;        // since the cube was made or the sky changed at once: valid at 6
    Clouds m_skyMode = Clouds::Off;  // what drawSky draws this frame
    Clouds m_lastMode = Clouds::Off; // last frame's (the history and cube belong to it)
    bool m_shadows = false;
    float m_exposure = 1.0f;
    shader::CloudUniforms m_uniforms{};
    std::vector<weather::Strike> m_strikes; // the lightning's of this frame
};

} // namespace quench::render::detail
