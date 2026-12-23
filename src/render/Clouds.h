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
    // What the device can do (before init): sample an Rgba8Unorm 3D texture, render to an Rgba8Unorm 2D array (its
    // layers are copied into the 3D noise) and to Rgba16Float targets (the volumetric clouds); render to and sample an
    // Rgba16Float cube (the sky cube).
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
    // surfaces, by the scene's `depth` (sampled).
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
    // The volumetric clouds drawn this frame along each view ray (premultiplied radiance, transmittance in a); no
    // texture without them.
    gpu::TextureSamplerBinding marched() const;
    // Frees the targets and the 3D noise (clouds off).
    void release();

private:
    bool ensureNoise(gpu::CommandBuffer& commands);
    bool ensureHigh(gpu::CommandBuffer& commands);
    // The march's size and the accumulated clouds'.
    bool ensureTargets(std::uint32_t width, std::uint32_t height, std::uint32_t fullWidth, std::uint32_t fullHeight);
    bool ensureCube(std::uint32_t size);
    bool drawHeaps(gpu::CommandBuffer& commands, const shader::WeatherUniforms& wu, glm::vec2 camXz, bool fresh);
    bool createTexture(gpu::Texture& out, const gpu::TextureDesc& desc);

    gpu::Device* m_device = nullptr;
    gpu::Sampler m_weatherSampler, m_noiseSampler, m_highSampler, m_cubeSampler, m_pointSampler, m_linearSampler;
    gpu::GraphicsPipeline m_noisePipeline, m_volumeNoisePipeline, m_heapPipeline, m_weatherPipeline, m_shadowPipeline,
        m_shadowLayerPipeline, m_marchPipeline, m_temporalPipeline, m_skyPipeline, m_skyLayerPipeline, m_overPipeline,
        m_overLayerPipeline, m_cubePipeline, m_cubeLayerPipeline;
    gpu::Texture m_layerNoise, m_highNoise, m_shapeNoise, m_detailNoise;
    bool m_noiseFailed = false;
    // The heaped clouds from above (clouds.hlsl, cloud_heaps_fs), a near map and a wide one, drawn strip by strip in
    // turns; the weather and the place in the air (m) of the last frame.
    std::array<gpu::Texture, 2> m_heapMaps;
    shader::WeatherUniforms m_heapWeather{};
    glm::vec2 m_heapCentre{0.0f};
    std::uint32_t m_heapTurn = 0;
    bool m_heapValid = false;
    gpu::Texture m_weatherMap;
    glm::vec2 m_weatherOrigin{0.0f}, m_shadowOrigin{0.0f}; // of the maps' contents
    float m_shadowHeight = 0.0f;                           // the plane the shadow map lies on
    bool m_weatherValid = false, m_shadowValid = false;
    std::uint64_t m_frame = 0; // the maps are drawn in turns
    // The march and where its clouds are along each ray (clouds.hlsl, CloudMarchOut), and both over the frames, at up
    // to twice the march's size. Once the history has built up only a corner of the march's targets is drawn.
    gpu::Texture m_march, m_marchWhere;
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
