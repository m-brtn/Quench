#include "Clouds.h"

#include "Rain.h"
#include "SkyAir.h"

#include <quench/core/Log.h>

#include <render_cloudnoise_shaders.h>
#include <render_clouds_shaders.h>
#include <render_frame_shaders.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>

namespace quench::render::detail {
namespace {

using gpu::TextureFormat;
using gpu::TextureType;
using gpu::TextureUsage;

constexpr ShaderStage kFragment = ShaderStage::Fragment;
constexpr TextureUsage kTargetSampled = TextureUsage::ColorTarget | TextureUsage::Sampled;
constexpr TextureFormat kNoiseFormat = TextureFormat::Rgba8Unorm;
// The 3D noise moves a cloud's surface by hundreds of metres: with 8 bits its steps of metres showed as fine lines
// around steep flanks.
constexpr TextureFormat kVolumeNoiseFormat = TextureFormat::Rgb10a2Unorm;
constexpr TextureFormat kWeatherFormat = TextureFormat::Rgba8Unorm;
constexpr TextureFormat kCloudFormat = TextureFormat::Rgba16Float; // premultiplied radiance and transmittance
// The noise (cloudnoise.hlsl): the shapes, what the air cuts into them, the 2D layer's and the high clouds'.
constexpr std::uint32_t kShapeSize = 128;
constexpr std::uint32_t kDetailSize = 128;
constexpr std::uint32_t kLayerSize = 256;
constexpr std::uint32_t kHighSize = 1024;
// The weather map: 250 m texels over 128 km around the camera (clouds farther away fade out; a cloud base at 1.5 km
// meets the horizon at about 140 km); the shadow map, the first region of the weather maps: about 47 m texels over
// 24 km (shadows farther away take its edge).
constexpr std::uint32_t kWeatherMapSize = 512;
constexpr float kWeatherExtent = 128000.0f;
// The heaps' maps (cloud_heaps_fs): 1024 texels a side over 40 km around the camera, 39 m each, and as many over 132
// km. They lie in the air and go with it. Clouds grow within minutes: a strip of one map a frame, all of both within 2
// * kHeapStrips frames, keeps up with them and with the camera.
constexpr std::uint32_t kHeapMapSize = 1024;
constexpr std::array<float, 2> kHeapExtent{40000.0f, 132000.0f};
constexpr std::uint32_t kHeapStrips = 64;
constexpr std::uint32_t kShadowMapSize = QUENCH_RAIN_MAP_ROW;
constexpr float kShadowExtent = 24000.0f;
constexpr float kPlanetRadius = 6360000.0f;
// One tile of the shape noise over 6 km (cells of 1.5 km: cumulus 0.5 to 2 km across), of the detail over 1.2 km
// (billows from 300 m down to 40 m); the extinction at density 1 (a mean free path of 18 m: a billow's edge is a few
// metres to some tens of metres thick, and light does not cross it).
constexpr float kShapeScale = 1.0f / 6000.0f;
constexpr float kDetailScale = 1.0f / 1200.0f;
constexpr float kExtinction = 0.055f;
constexpr float kLongestPath = 60000.0f; // m of a ray inside the layer
// The accumulation: how many rays right through a pixel its history holds at most, and over how many places of a pixel
// of the march the rays go round.
constexpr float kRaysHeld = 7.0f;
constexpr int kRayPlaces = 24;
// A sky without a history (the first frames, a camera cut, other weather) is marched at the full share of the render
// size for so many frames, and from then on with this share of it a side: under a third of the rays keep the picture
// that has built up as it drifts, changes and turns with the camera.
constexpr std::uint32_t kFreshFrames = 10;
constexpr float kSettledShare = 0.56f;
constexpr int kCubeSteps = 24;
constexpr int kCubeLightSteps = 4;
// A face of the sky cube that is drawn again takes this share of the new picture at least (the first few times more:
// the mean of all so far): the rounds hide the noise of its few steps, and it still follows the drifting clouds.
constexpr float kCubeShare = 0.2f;
// How overcast it is: the mean coverage within this distance of the camera.
constexpr float kCoverRadius = 6000.0f;
// The share of the light above a closed cloud deck that reaches the ground, all of it diffuse, follows the deck's
// thickness over the camera by the march's own numbers (QUENCH_CLOUD_DIFFUSE and QUENCH_CLOUD_DEPTH in
// CloudUniforms.h): a stratus deck 500 m thick passes 0.31 of the light above it, a storm's 2 km and more 0.10.
// How much of the sun's hue the light under a closed deck keeps.
constexpr float kOvercastHue = 0.1f;
// How much of the light on the clouds from above is the dome's blue rather than the scene's ambient color.
constexpr float kDomeShare = 0.75f;
// How much of the sun's hue its light keeps deep inside a cloud.
constexpr float kDeepHue = 0.35f;
// What the ground sends back up to the clouds' bases: grass and earth, and snow where it lies.
constexpr float kGroundAlbedo = 0.15f;
constexpr float kSnowAlbedo = 0.8f;
// The lightning (RenderSettings::lightning): flashes within this distance of the camera are lit; a flash's light on
// the scene halves at kFlashNear, its glow in the clouds at kGlowNear; the glow sits this far above the cloud base.
// Its light on the scene, as irradiance from the sky at a flash of 1: a fixed amount and a share of the light under
// the clouds; its glow's radiance: a fixed amount and a share of the cloud base's.
constexpr float kLightningRadius = 30000.0f;
constexpr float kFlashNear = 2000.0f;
constexpr float kGlowNear = 6000.0f;
constexpr float kFlashAboveBase = 800.0f;
constexpr float kFlashIrradiance = 0.6f;
constexpr float kGlowRadiance = 0.3f;
const glm::vec3 kLightningColor{0.85f, 0.9f, 1.0f};

// The corner of a map of `extent` around `centre`, on its texel grid (the map does not swim as the camera moves).
glm::vec2 snapped(glm::vec2 centre, float extent, std::uint32_t size) {
    const float texel = extent / float(size);
    return glm::floor((centre - extent * 0.5f) / texel) * texel;
}

float luminance(const glm::vec3& c) { return glm::dot(c, glm::vec3(0.2126f, 0.7152f, 0.0722f)); }

// The index-th number of the Halton sequence (from 1) in a base, 0..1.
float halton(int index, int base) {
    float value = 0.0f;
    float digit = 1.0f;
    for (int i = index; i > 0; i /= base) {
        digit /= float(base);
        value += digit * float(i % base);
    }
    return value;
}

// The steps from a cloud sample toward the sun: the first a billow's thickness, each several times the last, together
// about 1.4 km (x: how much longer each step is than the one before, y: the first, m).
glm::vec2 lightStride(int steps) {
    constexpr float reach = 1400.0f;
    const float first = steps >= 6 ? 18.0f : steps >= 5 ? 22.0f : 28.0f;
    float low = 1.2f, high = 12.0f;
    for (int i = 0; i < 24; ++i) {
        const float ratio = 0.5f * (low + high);
        const float sum = first * (std::pow(ratio, float(steps)) - 1.0f) / (ratio - 1.0f);
        (sum < reach ? low : high) = ratio;
    }
    return {low, first};
}

} // namespace

// The 3D noise is drawn into the layers of a 2D array and copied into the slices of a 3D texture: rendering into a 3D
// texture's slices needs 2D views of it, which MoltenVK does not have (its portability subset).
bool CloudRenderer::volumeSupported(gpu::Device& device) {
    return device.supportsFormat(kVolumeNoiseFormat, TextureType::Texture3D, TextureUsage::Sampled) &&
           device.supportsFormat(kVolumeNoiseFormat, TextureType::Texture2DArray, TextureUsage::ColorTarget) &&
           device.supportsFormat(kCloudFormat, TextureType::Texture2D, kTargetSampled);
}

bool CloudRenderer::cubeSupported(gpu::Device& device) {
    return device.supportsFormat(kCloudFormat, TextureType::Cube, kTargetSampled);
}

bool CloudRenderer::createTexture(gpu::Texture& out, const gpu::TextureDesc& desc) {
    Result<gpu::Texture> t = m_device->createTexture(desc);
    if (!t) {
        log::error("render", "texture '{}' {} x {} x {}: {}", desc.name, desc.width, desc.height, desc.layers,
                   t.error());
        return false;
    }
    out = std::move(*t);
    return true;
}

bool CloudRenderer::init(gpu::Device& device, TextureFormat hdrFormat, TextureFormat sceneDepthFormat,
                         std::uint32_t& pipelines) {
    m_device = &device;
    const bool volume = volumeSupported(device);

    struct SamplerSpec {
        gpu::Sampler* out;
        gpu::SamplerDesc desc;
    };
    const SamplerSpec samplers[] = {
        {&m_weatherSampler,
         {.addressU = gpu::AddressMode::ClampToEdge,
          .addressV = gpu::AddressMode::ClampToEdge,
          .addressW = gpu::AddressMode::ClampToEdge,
          .name = "render clouds weather"}},
        {&m_noiseSampler, {.mipmapMode = gpu::MipmapMode::Nearest, .maxLod = 0.0f, .name = "render clouds noise"}},
        // The high clouds lie flat overhead: seen toward the horizon a pixel covers many times more of them along the
        // view than across it.
        {&m_highSampler, {.maxAnisotropy = 8.0f, .name = "render high clouds"}},
        {&m_cubeSampler,
         {.addressU = gpu::AddressMode::ClampToEdge,
          .addressV = gpu::AddressMode::ClampToEdge,
          .addressW = gpu::AddressMode::ClampToEdge,
          .name = "render sky cube"}},
        {&m_pointSampler,
         {.minFilter = gpu::Filter::Nearest,
          .magFilter = gpu::Filter::Nearest,
          .mipmapMode = gpu::MipmapMode::Nearest,
          .addressU = gpu::AddressMode::ClampToEdge,
          .addressV = gpu::AddressMode::ClampToEdge,
          .addressW = gpu::AddressMode::ClampToEdge,
          .maxLod = 0.0f,
          .name = "render clouds point"}},
        {&m_linearSampler,
         {.mipmapMode = gpu::MipmapMode::Nearest,
          .addressU = gpu::AddressMode::ClampToEdge,
          .addressV = gpu::AddressMode::ClampToEdge,
          .addressW = gpu::AddressMode::ClampToEdge,
          .maxLod = 0.0f,
          .name = "render clouds linear"}},
    };
    for (const SamplerSpec& s : samplers) {
        Result<gpu::Sampler> sampler = device.createSampler(s.desc);
        if (!sampler) {
            log::error("render", "sampler '{}': {}; no clouds", s.desc.name, sampler.error());
            return false;
        }
        *s.out = std::move(*sampler);
    }

    const ShaderBlob* fullscreen = shaders::render_frame.find("fullscreen_vs");
    const auto make = [&](gpu::GraphicsPipeline& out, const ShaderTable& set, const char* entry,
                          std::span<const gpu::ColorTargetDesc> targets, bool sky, const char* name) {
        const ShaderBlob* shader = set.find(entry);
        if (!shader) {
            log::error("render", "pipeline '{}': the shader is not in this build", name);
            return false;
        }
        gpu::GraphicsPipelineDesc desc{
            .vertexShader = fullscreen, .fragmentShader = shader, .colorTargets = targets, .name = name};
        if (sky) {
            desc.depth = {.test = true, .write = false};
            desc.depthFormat = sceneDepthFormat;
        }
        Result<gpu::GraphicsPipeline> p = device.createPipeline(desc);
        if (!p) {
            log::error("render", "pipeline '{}': {}", name, p.error());
            return false;
        }
        out = std::move(*p);
        ++pipelines;
        return true;
    };
    const auto& clouds = shaders::render_clouds;
    const gpu::ColorTargetDesc noiseTarget{kNoiseFormat}, volumeTarget{kVolumeNoiseFormat},
        weatherTarget{kWeatherFormat}, shadowTarget{kWeatherMapsFormat}, cloudTarget{kCloudFormat},
        hdrTarget{hdrFormat};
    const gpu::ColorTargetDesc marchTargets[] = {{kCloudFormat}, {kCloudFormat}};
    // A face of the sky cube over the one drawn before it, by the shader's alpha.
    const gpu::ColorTargetDesc cubeTarget{kCloudFormat,
                                          {true, gpu::BlendFactor::SrcAlpha, gpu::BlendFactor::OneMinusSrcAlpha,
                                           gpu::BlendOp::Add, gpu::BlendFactor::One, gpu::BlendFactor::Zero,
                                           gpu::BlendOp::Add}};
    // The clouds over the scene's surfaces: color + destination * transmittance, the image's alpha as it is.
    const gpu::ColorTargetDesc overTarget{hdrFormat,
                                          {true, gpu::BlendFactor::One, gpu::BlendFactor::SrcAlpha, gpu::BlendOp::Add,
                                           gpu::BlendFactor::Zero, gpu::BlendFactor::One, gpu::BlendOp::Add,
                                           gpu::ColorWrite::R | gpu::ColorWrite::G | gpu::ColorWrite::B}};
    bool ok =
        make(m_noisePipeline, shaders::render_cloudnoise, "cloud_noise_fs", {&noiseTarget, 1}, false,
             "render cloud noise") &&
        make(m_weatherPipeline, clouds, "weather_map_fs", {&weatherTarget, 1}, false, "render weather map") &&
        make(m_shadowLayerPipeline, clouds, "cloud_shadow_layer_fs", {&shadowTarget, 1}, false,
             "render cloud shadows (layer)") &&
        make(m_cubeLayerPipeline, clouds, "sky_cube_layer_fs", {&cloudTarget, 1}, false, "render sky cube (layer)") &&
        make(m_skyLayerPipeline, clouds, "sky_layer_fs", {&hdrTarget, 1}, true, "render sky (cloud layer)") &&
        make(m_overLayerPipeline, clouds, "clouds_over_layer_fs", {&overTarget, 1}, false,
             "render cloud layer over the scene");
    if (ok && volume)
        ok = make(m_volumeNoisePipeline, shaders::render_cloudnoise, "cloud_noise_fs", {&volumeTarget, 1}, false,
                  "render cloud noise (3D)") &&
             make(m_heapPipeline, clouds, "cloud_heaps_fs", {&cloudTarget, 1}, false, "render cloud heaps") &&
             make(m_shadowPipeline, clouds, "cloud_shadow_fs", {&shadowTarget, 1}, false, "render cloud shadows") &&
             make(m_marchPipeline, clouds, "cloud_march_fs", marchTargets, false, "render clouds") &&
             make(m_temporalPipeline, clouds, "cloud_temporal_fs", marchTargets, false, "render clouds accumulation") &&
             make(m_overPipeline, clouds, "clouds_over_fs", {&overTarget, 1}, false, "render clouds over the scene") &&
             make(m_cubePipeline, clouds, "sky_cube_fs", {&cubeTarget, 1}, false, "render sky cube") &&
             make(m_skyPipeline, clouds, "sky_clouds_fs", {&hdrTarget, 1}, true, "render sky (clouds)");
    // The 2D noise of the layer, drawn once.
    ok = ok && createTexture(m_layerNoise, {.format = kNoiseFormat,
                                            .usage = kTargetSampled,
                                            .width = kLayerSize,
                                            .height = kLayerSize,
                                            .name = "render cloud layer noise"});
    if (ok) {
        gpu::CommandBuffer commands = device.acquireCommandBuffer();
        if (gpu::RenderPass pass =
                commands.beginRenderPass(gpu::ColorTarget{.texture = m_layerNoise, .load = gpu::LoadOp::DontCare})) {
            shader::CloudUniforms u{};
            u.noise = glm::vec4(0.0f, 1.0f, 2.0f, 0.0f);
            pass.bindPipeline(m_noisePipeline);
            pass.pushUniforms(kFragment, 0, u);
            pass.draw(3);
            pass.end();
        }
        if (Result<void> r = commands.submit(); !r) {
            log::error("render", "cloud layer noise: {}", r.error());
            ok = false;
        }
    }
    if (!ok) {
        *this = CloudRenderer{};
        log::error("render", "cloud pipelines or textures failed (logged); no clouds");
        return false;
    }
    if (!volume)
        log::info("render", "clouds: the device cannot render to an {} 3D texture; the 2D cloud layer only",
                  gpu::formatInfo(kVolumeNoiseFormat).name);
    return true;
}

bool CloudRenderer::ensureHigh(gpu::CommandBuffer& commands) {
    if (m_highNoise) return true;
    if (!createTexture(m_highNoise, {.format = kNoiseFormat,
                                     .usage = kTargetSampled,
                                     .width = kHighSize,
                                     .height = kHighSize,
                                     .mipLevels = gpu::fullMipCount(kHighSize, kHighSize),
                                     .name = "render high cloud noise"}))
        return false;
    commands.beginTiming("cloud_noise");
    gpu::RenderPass pass =
        commands.beginRenderPass(gpu::ColorTarget{.texture = m_highNoise, .load = gpu::LoadOp::DontCare});
    if (pass) {
        shader::CloudUniforms u{};
        u.noise = glm::vec4(0.0f, 1.0f, 3.0f, 0.0f);
        pass.bindPipeline(m_noisePipeline);
        pass.pushUniforms(kFragment, 0, u);
        pass.draw(3);
        pass.end();
        commands.generateMipmaps(m_highNoise);
    } else {
        m_highNoise = {};
    }
    commands.endTiming();
    return static_cast<bool>(m_highNoise);
}

bool CloudRenderer::ensureNoise(gpu::CommandBuffer& commands) {
    if (m_shapeNoise) return true;
    if (m_noiseFailed || !m_marchPipeline) return false;
    const auto make = [&](gpu::Texture& out, TextureType type, TextureUsage usage, std::uint32_t size,
                          const char* name) {
        return createTexture(out, {.type = type,
                                   .format = kVolumeNoiseFormat,
                                   .usage = usage,
                                   .width = size,
                                   .height = size,
                                   .layers = size,
                                   .name = name});
    };
    gpu::Texture shapeLayers, detailLayers; // dropped once the copies are recorded (gpu/Resources.h)
    if (!make(m_shapeNoise, TextureType::Texture3D, TextureUsage::Sampled, kShapeSize, "render cloud shape noise") ||
        !make(m_detailNoise, TextureType::Texture3D, TextureUsage::Sampled, kDetailSize, "render cloud detail noise") ||
        !make(shapeLayers, TextureType::Texture2DArray, TextureUsage::ColorTarget, kShapeSize,
              "render cloud shape noise layers") ||
        !make(detailLayers, TextureType::Texture2DArray, TextureUsage::ColorTarget, kDetailSize,
              "render cloud detail noise layers")) {
        m_shapeNoise = {};
        m_detailNoise = {};
        m_noiseFailed = true;
        log::error("render", "volumetric clouds: no 3D noise (logged); the 2D cloud layer");
        return false;
    }
    commands.beginTiming("cloud_noise");
    const auto draw = [&](const gpu::Texture& layers, std::uint32_t size, float kind) {
        for (std::uint32_t z = 0; z < size; ++z) {
            gpu::RenderPass pass = commands.beginRenderPass(
                gpu::ColorTarget{.texture = layers, .layer = z, .load = gpu::LoadOp::DontCare});
            if (!pass) continue;
            shader::CloudUniforms u{};
            u.noise = glm::vec4(float(z), float(size), kind, 0.0f);
            pass.bindPipeline(m_volumeNoisePipeline);
            pass.pushUniforms(kFragment, 0, u);
            pass.draw(3);
            pass.end();
        }
    };
    draw(shapeLayers, kShapeSize, 0.0f);
    draw(detailLayers, kDetailSize, 1.0f);
    if (gpu::CopyPass copy = commands.beginCopyPass()) {
        for (std::uint32_t z = 0; z < kShapeSize; ++z)
            copy.copy({.texture = shapeLayers, .layer = z}, {.texture = m_shapeNoise, .z = z});
        for (std::uint32_t z = 0; z < kDetailSize; ++z)
            copy.copy({.texture = detailLayers, .layer = z}, {.texture = m_detailNoise, .z = z});
    }
    commands.endTiming();
    log::info("render", "clouds: 3D noise {}^3 and {}^3 drawn", kShapeSize, kDetailSize);
    return true;
}

bool CloudRenderer::ensureTargets(std::uint32_t width, std::uint32_t height, std::uint32_t fullWidth,
                                  std::uint32_t fullHeight) {
    if (m_march && m_width == width && m_height == height && m_fullWidth == fullWidth && m_fullHeight == fullHeight)
        return true;
    m_march = {};
    m_marchWhere = {};
    m_history = {};
    m_whereHistory = {};
    m_historyValid = false;
    m_width = m_height = m_fullWidth = m_fullHeight = 0;
    const auto target = [&](gpu::Texture& out, bool full, const char* name) {
        return createTexture(out, {.format = kCloudFormat,
                                   .usage = kTargetSampled,
                                   .width = full ? fullWidth : width,
                                   .height = full ? fullHeight : height,
                                   .name = name});
    };
    if (!target(m_march, false, "render clouds") || !target(m_marchWhere, false, "render clouds where") ||
        !target(m_history[0], true, "render clouds history 0") ||
        !target(m_history[1], true, "render clouds history 1") ||
        !target(m_whereHistory[0], true, "render clouds where history 0") ||
        !target(m_whereHistory[1], true, "render clouds where history 1")) {
        m_march = {};
        m_marchWhere = {};
        m_history = {};
        m_whereHistory = {};
        return false;
    }
    m_width = width;
    m_height = height;
    m_fullWidth = fullWidth;
    m_fullHeight = fullHeight;
    return true;
}

bool CloudRenderer::ensureCube(std::uint32_t size) {
    if (m_cube && m_cubeSize == size) return true;
    m_cube = {};
    m_cubeSize = 0;
    m_cubeFacesDrawn = 0;
    m_cubeFace = 0;
    if (!createTexture(m_cube, {.type = TextureType::Cube,
                                .format = kCloudFormat,
                                .usage = kTargetSampled,
                                .width = size,
                                .height = size,
                                .layers = 6,
                                .mipLevels = gpu::fullMipCount(size, size),
                                .name = "render sky cube"}))
        return false;
    m_cubeSize = size;
    return true;
}

void CloudRenderer::release() {
    m_shapeNoise = {};
    m_detailNoise = {};
    m_heapMaps = {};
    m_heapValid = false;
    m_weatherMap = {};
    m_march = {};
    m_marchWhere = {};
    m_history = {};
    m_whereHistory = {};
    m_historyValid = false;
    m_width = m_height = m_fullWidth = m_fullHeight = 0;
    m_cube = {};
    m_cubeSize = 0;
    m_cubeFacesDrawn = 0;
    m_skyMode = m_lastMode = Clouds::Off;
    m_shadows = m_weatherValid = m_shadowValid = false;
}

// Draws what is due of the heaps' maps: a strip of one of them, more of them while the weather or the camera moves
// fast, and all when they are new or either has jumped.
bool CloudRenderer::drawHeaps(gpu::CommandBuffer& commands, const shader::WeatherUniforms& wu, glm::vec2 camXz,
                              bool fresh) {
    for (gpu::Texture& map : m_heapMaps) {
        if (map) continue;
        m_heapValid = false;
        if (!createTexture(map, {.format = kCloudFormat,
                                 .usage = kTargetSampled,
                                 .width = kHeapMapSize,
                                 .height = kHeapMapSize,
                                 .name = "render cloud heaps"}))
            return false;
    }
    shader::CloudUniforms& u = m_uniforms;
    const glm::vec2 centre = camXz - glm::vec2(wu.air);
    u.heapNear = glm::vec4(centre, 1.0f / kHeapExtent[0], kHeapExtent[0]);
    u.heapFar = glm::vec4(centre, 1.0f / kHeapExtent[1], kHeapExtent[1]);
    // How far all that shows in the maps has moved on since the last frame, as a share of what may lie between their
    // first strip and their last.
    const shader::WeatherUniforms& was = m_heapWeather;
    const auto most = [](const auto& change) {
        float m = 0.0f;
        for (int i = 0; i < change.length(); ++i) m = std::max(m, std::abs(change[i]));
        return m;
    };
    float moved = std::max({most(wu.field - was.field) / 0.04f, std::abs(wu.shape.y - was.shape.y) / 0.01f,
                            most(glm::vec2(wu.air.z, wu.air.w) - glm::vec2(was.air.z, was.air.w)) / 0.1f,
                            most(centre - m_heapCentre) / (0.4f * (0.5f - QUENCH_CLOUD_HEAPS_NEAR) * kHeapExtent[0])});
    for (int i = 0; i < 2 * int(wu.layer.w); i += 2) {
        const glm::vec4 place = wu.cells[i] - was.cells[i];
        moved =
            std::max({moved, most(glm::vec2(place) - glm::vec2(wu.air - was.air)) / 200.0f, std::abs(place.z) / 200.0f,
                      std::abs(place.w) / 0.04f, most(wu.cells[i + 1] - was.cells[i + 1]) / 0.04f});
    }
    const bool all = !m_heapValid || fresh || !(moved < 1.0f) || wu.shape.x != was.shape.x ||
                     wu.shape.w != was.shape.w || wu.layer.w != was.layer.w;
    m_heapWeather = wu;
    m_heapCentre = centre;
    constexpr std::uint32_t turns = 2 * kHeapStrips;
    constexpr std::uint32_t rows = kHeapMapSize / kHeapStrips;
    const std::uint32_t due = all ? turns : 1 + std::uint32_t(moved * float(turns - 1));
    for (std::uint32_t map = 0; map < 2; ++map) {
        // The turns alternate between the maps, so the strips of each follow each other.
        const std::uint32_t skipped = (m_heapTurn + map) % 2;
        const std::uint32_t strips = (due + 1 - skipped) / 2;
        if (strips == 0) continue;
        const std::uint32_t first = all ? 0 : (m_heapTurn + skipped) % turns / 2;
        gpu::RenderPass pass = commands.beginRenderPass(gpu::ColorTarget{
            .texture = m_heapMaps[map], .load = all ? gpu::LoadOp::DontCare : gpu::LoadOp::Load, .cycle = all});
        if (!pass) return m_heapValid;
        pass.setViewport({0.0f, 0.0f, float(kHeapMapSize), float(kHeapMapSize)});
        pass.bindPipeline(m_heapPipeline);
        const gpu::TextureSamplerBinding bindings[] = {{m_weatherMap, m_weatherSampler},
                                                       {m_shapeNoise, m_noiseSampler}};
        pass.bindSamplers(kFragment, 0, bindings);
        u.noise.x = float(map);
        pass.pushUniforms(kFragment, 1, u);
        // Past the last row they go on at the first.
        const std::uint32_t before = std::min(strips, kHeapStrips - first);
        for (const auto& [from, count] : {std::pair{first, before}, std::pair{0u, strips - before}}) {
            if (count == 0) continue;
            pass.setScissor({0, int(from * rows), int(kHeapMapSize), int(count * rows)});
            pass.draw(3);
        }
        pass.end();
    }
    u.noise.x = 0.0f;
    m_heapTurn = all ? 0 : (m_heapTurn + due) % turns;
    m_heapValid = true;
    return true;
}

void CloudRenderer::render(gpu::CommandBuffer& commands, const RenderSettings& settings, const Frame& frame,
                           shader::FrameUniforms& fu, RenderStats& stats) {
    m_skyMode = Clouds::Off;
    m_shadows = false;
    m_exposure = 1.0f;
    if (!frame.weather || frame.mode == Clouds::Off || !ready()) {
        if (m_lastMode != Clouds::Off) release();
        return;
    }
    const weather::Weather& weather = *frame.weather;
    const shader::WeatherUniforms& wu = weather.uniforms();
    Clouds mode = frame.mode;
    if (!ensureHigh(commands)) return;
    if (mode == Clouds::Volumetric && !ensureNoise(commands)) mode = Clouds::Layer;
    if (!m_weatherMap && !createTexture(m_weatherMap, {.format = kWeatherFormat,
                                                       .usage = kTargetSampled,
                                                       .width = kWeatherMapSize,
                                                       .height = kWeatherMapSize,
                                                       .mipLevels = gpu::fullMipCount(kWeatherMapSize, kWeatherMapSize),
                                                       .name = "render weather map"}))
        return;

    const glm::vec3 cam(fu.cameraPos);
    const glm::vec2 camXz(cam.x, cam.z);
    const glm::vec3 sunColor = fu.sunDir.w > 0.0f ? glm::vec3(fu.sunColor) : glm::vec3(0.0f);
    const float sinSun = std::max(fu.sunDir.y, 0.0f);
    const glm::vec3 skyAmbient(fu.skyAmbient);
    // Only the clouds above the camera dim its light: over the tops the sun and the clear sky are back.
    const float cover = weather.coverAbove(cam, kCoverRadius);
    // A closed deck passes a share of the light above it, all of it diffuse and grey: many scatterings leave little
    // of the sun's hue, and a low sun hardly gets into a deck at all (kOvercastHue of it is kept). That is the
    // light on the ground under it, and the sky's ambient light moves toward it as the cover closes. The share is
    // what the march gives the base of the clouds over the camera (cloudScatter in clouds.hlsl, the same numbers):
    // about a third under stratus, a tenth under a storm, whose bases are dark and whose ground is dim.
    //
    // The scene's lights are in the units of what a white surface sends back: its ambient term is its albedo times the
    // sky's ambient light, and it sends back a pi-th of the sun's (FrameUniforms::sunColor is an irradiance). So a sky
    // of one radiance all over lights the ground with that radiance, and the base of a closed deck is as bright as the
    // ground's light under it. That is a third of a clear day's light under stratus, a tenth under a storm: the
    // exposure follows it a part of the way, as an eye and a camera do (RenderSettings::cloudAdaptation).
    const float sunPeak = std::max({sunColor.r, sunColor.g, sunColor.b});
    const glm::vec3 hue =
        sunPeak > 0.0f ? glm::mix(glm::vec3(1.0f), sunColor / sunPeak, kOvercastHue) : glm::vec3(1.0f);
    const weather::Sample above = weather.sample(camXz);
    const float type = above.type;
    const float thickness = std::max(weather.cloudTop(type) - wu.layer.x, 0.0f);
    const float perMetre = glm::mix(QUENCH_CLOUD_DEPTH, QUENCH_CLOUD_DEPTH_HEAPED, std::clamp(type * 3.0f, 0.0f, 1.0f));
    const float depth =
        std::min(thickness * perMetre * (1.0f + QUENCH_CLOUD_DEPTH_RAIN * above.precipitation), QUENCH_CLOUD_DEEPEST);
    const float through = 1.0f / (1.0f + QUENCH_CLOUD_DIFFUSE * depth);
    const float clearLight = luminance(sunColor) * sinSun / std::numbers::pi_v<float> + luminance(skyAmbient);
    const glm::vec3 overcastLight = glm::vec3(0.93f, 0.96f, 1.0f) * hue * through * clearLight;
    const float closing = std::pow(std::clamp(cover, 0.0f, 1.0f), 1.2f);
    m_exposure = std::pow(1.0f - closing * (1.0f - through), -std::clamp(settings.cloudAdaptation, 0.0f, 1.0f));
    const glm::vec3 ambient = glm::mix(skyAmbient, overcastLight, closing);
    // The light under the clouds for the rest of the frame (and the cloud passes' haze): set before the passes.
    fu.overcast = glm::vec4(overcastLight, cover);
    fu.skyAmbient = glm::vec4(ambient, fu.skyAmbient.w);
    glm::vec3 groundAmbient = glm::vec3(fu.groundAmbient) * glm::mix(1.0f, through, closing);
    // Snow on the ground sends most of the light back up: the undersides of things, the falling snow and the clouds'
    // bases are lit from below by it (where the snow is drawn: RainRenderer::prepare has set FrameUniforms::snow).
    const float snowCover = fu.snow.x > 0.0f ? weather.wetness(camXz).snow : 0.0f;
    const glm::vec3 groundLight = sunColor * (sinSun * (1.0f - cover) / std::numbers::pi_v<float>)+ambient;
    groundAmbient = glm::mix(groundAmbient, groundLight * kSnowAlbedo, snowCover);
    fu.groundAmbient = glm::vec4(groundAmbient, fu.groundAmbient.w);
    const bool stormSky = settings.stormSky && cam.y < wu.layer.x;
    // The storm bank has its own gaps and lighting. Its weather map can be
    // completely overcast even in moonlight. Preserve the scene's mist tint
    // there so the sky and the sea converge to the same coloured haze.
    if (!stormSky || mode != Clouds::Volumetric) {
        const glm::vec3 fog(fu.fogColor);
        const glm::vec3 grey =
            overcastLight * std::min(luminance(fog) * 0.85f / std::max(luminance(overcastLight), 1e-5f), 1.1f);
        fu.fogColor = glm::vec4(glm::mix(fog, grey, cover * 0.85f), fu.fogColor.w);
    }

    shader::CloudUniforms& u = m_uniforms;
    const bool marine = settings.marineClouds && !stormSky && mode == Clouds::Volumetric;
    const bool changeSky = stormSky != (u.ambientTop.w > 0.5f) || marine != (u.march.w > 0.5f);
    u = {};
    u.invViewProjStable = glm::inverse(frame.viewProjStable);
    u.prevViewProjStable = frame.prevViewProjStable;
    // The weather and shadow maps change slowly: each is drawn every other frame, in turns, and at once when it has
    // moved with the camera, after a cut or a change of mode, or when it is not there yet.
    const bool fresh = frame.cut || changeSky || mode != m_lastMode;
    const bool turn = (m_frame++ & 1u) == 0;
    const glm::vec2 mapOrigin = snapped(camXz, kWeatherExtent, kWeatherMapSize);
    const bool drawWeather = !m_weatherValid || fresh || turn || mapOrigin != m_weatherOrigin;
    if (drawWeather) m_weatherOrigin = mapOrigin;
    u.weatherMap = glm::vec4(m_weatherOrigin, 1.0f / kWeatherExtent, kWeatherExtent);
    // The shadow map lies on the plane y = cloudShadowHeight, centred under the camera.
    const glm::vec3 towardSun(fu.sunDir);
    const float sunSlope = std::max(towardSun.y, 0.05f);
    const float shadowHeight = settings.cloudShadowHeight;
    const glm::vec2 sunXz(towardSun.x, towardSun.z);
    const glm::vec2 shadowOrigin = snapped(camXz, kShadowExtent, kShadowMapSize);
    const bool drawShadow =
        !m_shadowValid || fresh || !turn || shadowOrigin != m_shadowOrigin || shadowHeight != m_shadowHeight;
    u.layer = glm::vec4(wu.layer.x, wu.layer.y, wu.layer.z, kPlanetRadius);
    // The march ends at the highest top on the map (a stratus deck is marched through its few hundred metres, not
    // through the layer's 7.5 km); a cumulonimbus's anvil reaches the layer's top.
    const float highest = weather.highestType();
    u.params.w = highest > 0.8f ? wu.layer.y : weather.cloudTop(highest);
    u.air = wu.air;
    u.shape = glm::vec4(kShapeScale, kDetailScale, wu.shape.y, kExtinction);
    // A marine cloud still sees the setting sun after it drops below the waterline.
    // Approximate the horizon dip at the middle of the deck. Use the same light in
    // the camera march and the reflection cube, without relighting the sea surface.
    glm::vec3 edgeLight = sunColor;
    glm::vec3 horizonFill(0.f);
    float byHeight = 0.0f;
    const glm::vec3 twilight(fu.skyHorizon.w, fu.skyAmbient.w, fu.groundAmbient.w);
    if (twilight.r > 0.0f && fu.sunDir.w > 0.0f && !stormSky) {
        // Each cloud by its own height (cloudSunlight in clouds.hlsl), in the colour that the horizon has under the
        // sun, and all of them from the side and below by the glow over it.
        const glm::vec3 glow = glm::vec3(1.02f, 0.427f, 0.142f) * twilight;
        byHeight = 1.0f - glm::smoothstep(0.0f, 0.10f, towardSun.y);
        edgeLight = glm::mix(sunColor, glm::max(sunColor, glow * (1.0f - cover)), byHeight);
        horizonFill = glow * (0.10f * byHeight * (1.0f - cover));
    } else if (marine && fu.sunDir.w > 0.f && towardSun.y < 0.12f) {
        const glm::vec3 horizon(fu.skyHorizon);
        const float warmth = glm::smoothstep(0.f, 0.24f, horizon.r - horizon.b);
        const float low = warmth * (1.f - glm::smoothstep(0.01f, 0.12f, towardSun.y)) * (1.f - cover);
        const float height = std::max(0.f, 0.5f * (wu.layer.x + u.params.w));
        const float dip = std::sqrt(2.f * height / kPlanetRadius);
        const float exposed = glm::smoothstep(-dip - 0.009f, -dip + 0.009f, towardSun.y);
        const glm::vec3 glow = horizon + 0.35f * glm::vec3(fu.sunGlow);
        const glm::vec3 tint = glow / std::max(0.01f, glow.r);
        const float direct = std::max(sunPeak, std::min(0.86f, fu.sunGlow.r) * exposed);
        edgeLight = glm::mix(sunColor, tint * direct, low);
        horizonFill = horizon * (0.32f * low);
    }
    u.sun = glm::vec4(edgeLight, fu.sunDir.w > 0.0f ? 1.0f : 0.0f);
    // The light on the clouds from above: the clear sky's, of which they see the whole dome and mostly its blue (the
    // palette's ambient light at a low sun is the warm glow at the horizon, which lights walls, not cloud tops: with
    // it the shadow sides of sunset clouds went brown), and the sun's light on a level top, which goes deep into a
    // cloud as diffuse light and loses some of its hue to the sky's on the way. The bases see the ground, lit by
    // the sun where the clouds let it through.
    const float skyLuminance = luminance(skyAmbient);
    const glm::vec3 dome = glm::vec3(0.66f, 0.92f, 1.34f) * skyLuminance;
    u.ambientTop = glm::vec4(glm::mix(skyAmbient, dome, kDomeShare), stormSky ? 1.0f : 0.0f);
    u.sunDeep = glm::vec4(glm::mix(glm::vec3(luminance(sunColor)), sunColor, kDeepHue), sinSun);
    u.ambientBottom = glm::vec4(groundLight * glm::mix(kGroundAlbedo, kSnowAlbedo, snowCover) + horizonFill, byHeight);
    const int steps = std::clamp(settings.cloudSteps, 8, 256);
    const int lightSteps = steps >= 64 ? 6 : steps >= 40 ? 5 : 4;
    u.march = glm::vec4(float(steps), float(lightSteps), kLongestPath, marine ? 1.0f : 0.0f);
    u.offset = glm::vec4(0.0f, 0.0f, lightStride(lightSteps));
    // Where the march's rows of steps begin moves on by the golden ratio with every ray that passes through the same
    // place of a pixel, so that the few rays a pixel's history holds are spread evenly over a step.
    const auto place = double(frame.sequence % std::uint64_t(kRayPlaces));
    const auto lap = double(frame.sequence / std::uint64_t(kRayPlaces));
    u.temporal = glm::vec4(kRaysHeld, 0.0f, float(std::fmod((place + lap) * 0.6180339887, 1.0)),
                           float(std::fmod(place * 0.7548776662 + lap * 0.6180339887, 1.0)));

    updateSkyAir(fu); // the light under the clouds is in the air as well
    commands.pushUniforms(kFragment, 0, fu);
    const gpu::TextureSamplerBinding weatherBinding{m_weatherMap, m_weatherSampler};

    // ---- The weather map and the clouds' shadow
    commands.beginTiming("weather");
    if (drawWeather) {
        if (gpu::RenderPass pass = commands.beginRenderPass(
                gpu::ColorTarget{.texture = m_weatherMap, .load = gpu::LoadOp::DontCare, .cycle = true})) {
            pass.bindPipeline(m_weatherPipeline);
            pass.pushUniforms(kFragment, 1, u);
            pass.pushUniforms(kFragment, 2, wu);
            pass.draw(3);
            pass.end();
        }
        commands.generateMipmaps(m_weatherMap);
        m_weatherValid = true;
    }
    if (mode == Clouds::Volumetric && !drawHeaps(commands, wu, camXz, fresh)) mode = Clouds::Layer;
    const bool shadows = settings.cloudShadows && fu.sunDir.w > 0.0f && fu.sunDir.y > 0.0f && frame.maps;
    if (shadows && drawShadow) {
        m_shadowOrigin = shadowOrigin;
        m_shadowHeight = shadowHeight;
        u.shadowMap = glm::vec4(m_shadowOrigin, 1.0f / kShadowExtent, m_shadowHeight);
        // Its region only: the rest of the weather maps stays.
        if (gpu::RenderPass pass =
                commands.beginRenderPass(gpu::ColorTarget{.texture = *frame.maps, .load = gpu::LoadOp::Load})) {
            pass.setViewport({0.0f, 0.0f, float(kShadowMapSize), float(kShadowMapSize)});
            pass.setScissor({0, 0, int(kShadowMapSize), int(kShadowMapSize)});
            const bool volume = mode == Clouds::Volumetric;
            const gpu::TextureSamplerBinding second{volume ? m_shapeNoise : m_layerNoise, m_noiseSampler};
            // The marine profile bends the low banks with the detail volume on shadow rays too.
            const gpu::TextureSamplerBinding bindings[] = {weatherBinding,
                                                           second,
                                                           {m_detailNoise, m_noiseSampler},
                                                           {m_heapMaps[0], m_noiseSampler},
                                                           {m_heapMaps[1], m_noiseSampler}};
            pass.bindPipeline(volume ? m_shadowPipeline : m_shadowLayerPipeline);
            pass.bindSamplers(kFragment, 0, std::span(bindings).first(volume ? 5 : 2));
            pass.pushUniforms(kFragment, 1, u);
            pass.draw(3);
            pass.end();
        }
        m_shadowValid = true;
    }
    if (!shadows) m_shadowValid = false;
    m_shadows = m_shadowValid;
    u.shadowMap = glm::vec4(m_shadowOrigin, 1.0f / kShadowExtent, m_shadowHeight);
    commands.endTiming();

    // ---- The volumetric march at a share of the render size, accumulated over frames
    bool marched = false;
    if (mode == Clouds::Volumetric) {
        const float share = std::clamp(settings.cloudResolution, 0.25f, 1.0f);
        const auto w = std::max(16u, std::uint32_t(std::lround(float(frame.renderWidth) * share)));
        const auto h = std::max(16u, std::uint32_t(std::lround(float(frame.renderHeight) * share)));
        // The accumulation has finer pixels than the march, each of which a ray meets every few frames.
        const float finer = settings.cloudTemporal ? std::min(1.0f, 2.0f * share) : share;
        const auto fullW = std::max(w, std::uint32_t(std::lround(float(frame.renderWidth) * finer)));
        const auto fullH = std::max(h, std::uint32_t(std::lround(float(frame.renderHeight) * finer)));
        if (ensureTargets(w, h, fullW, fullH)) {
            commands.beginTiming("clouds");
            // The clouds go with the air: the history is read where they were in it. A jump of it is other weather.
            const glm::vec2 air(u.air);
            const glm::vec2 drift = air - m_air;
            m_air = air;
            const bool valid = settings.cloudTemporal && m_historyValid && !changeSky && !frame.cut &&
                               m_lastMode == Clouds::Volumetric && glm::dot(drift, drift) < 1e4f;
            u.drift = glm::vec4(drift, 0.0f, 0.0f);
            if (!valid) m_historyFrames = 0;
            const float rays = m_historyFrames >= kFreshFrames ? kSettledShare : 1.0f;
            const auto marchW = std::max(16u, std::uint32_t(std::lround(float(w) * rays)));
            const auto marchH = std::max(16u, std::uint32_t(std::lround(float(h) * rays)));
            u.target = glm::vec4(float(marchW), float(marchH), 1.0f / float(marchW), 1.0f / float(marchH));
            u.history = glm::vec4(float(fullW), float(fullH), 1.0f / float(fullW), 1.0f / float(fullH));
            if (settings.cloudTemporal) {
                u.offset.x = halton(1 + int(place), 2) - 0.5f;
                u.offset.y = halton(1 + int(place), 3) - 0.5f;
            }
            const gpu::ColorTarget colors[] = {{.texture = m_march, .load = gpu::LoadOp::DontCare, .cycle = true},
                                               {.texture = m_marchWhere, .load = gpu::LoadOp::DontCare, .cycle = true}};
            if (gpu::RenderPass pass = commands.beginRenderPass(colors)) {
                const gpu::TextureSamplerBinding bindings[] = {weatherBinding,
                                                               {m_shapeNoise, m_noiseSampler},
                                                               {m_detailNoise, m_noiseSampler},
                                                               {m_heapMaps[0], m_noiseSampler},
                                                               {m_heapMaps[1], m_noiseSampler},
                                                               {m_highNoise, m_highSampler}};
                pass.setViewport({0.0f, 0.0f, float(marchW), float(marchH)});
                pass.setScissor({0, 0, int(marchW), int(marchH)});
                pass.bindPipeline(m_marchPipeline);
                pass.bindSamplers(kFragment, 0, bindings);
                pass.pushUniforms(kFragment, 1, u);
                pass.draw(3);
                pass.end();
            }
            if (settings.cloudTemporal) {
                u.temporal.y = valid ? 1.0f : 0.0f;
                const int next = m_historyIndex ^ 1;
                const gpu::ColorTarget blended[] = {
                    {.texture = m_history[std::size_t(next)], .load = gpu::LoadOp::DontCare, .cycle = true},
                    {.texture = m_whereHistory[std::size_t(next)], .load = gpu::LoadOp::DontCare, .cycle = true}};
                if (gpu::RenderPass pass = commands.beginRenderPass(blended)) {
                    const gpu::TextureSamplerBinding bindings[] = {
                        {m_march, m_pointSampler},
                        {m_marchWhere, m_pointSampler},
                        {m_history[std::size_t(m_historyIndex)], m_linearSampler},
                        {m_whereHistory[std::size_t(m_historyIndex)], m_linearSampler}};
                    pass.bindPipeline(m_temporalPipeline);
                    pass.bindSamplers(kFragment, 0, bindings);
                    pass.pushUniforms(kFragment, 1, u);
                    pass.draw(3);
                    pass.end();
                }
                m_historyIndex = next;
                m_historyValid = true;
                ++m_historyFrames;
            } else {
                m_historyValid = false;
            }
            commands.endTiming();
            marched = true;
            stats.cloudWidth = w;
            stats.cloudHeight = h;
        }
        if (!marched) mode = Clouds::Layer;
    }

    // ---- The sky cube: the sky and its clouds for the surfaces' reflections, a few faces per frame
    std::uint32_t faces = 0;
    if (frame.cube && ensureCube(std::clamp(settings.skyCubeSize, 16u, 512u))) {
        const bool redraw = m_cubeFacesDrawn < 6 || changeSky || mode != m_lastMode || frame.cut;
        faces = redraw ? 6u : std::uint32_t(std::clamp(settings.skyCubeFacesPerFrame, 1, 6));
        commands.beginTiming("sky_cube");
        shader::CloudUniforms cu = u;
        cu.march.x = float(kCubeSteps);
        cu.march.y = float(kCubeLightSteps);
        cu.offset = glm::vec4(0.0f, 0.0f, lightStride(kCubeLightSteps));
        const bool volume = mode == Clouds::Volumetric;
        if (redraw) m_cubeFacesDrawn = 0;
        for (std::uint32_t i = 0; i < faces; ++i) {
            const auto face = std::uint32_t(m_cubeFace);
            // How many times this face has been drawn since the sky last changed at once.
            const int rounds = m_cubeFacesDrawn / 6;
            const bool over = volume && rounds > 0;
            cu.params = glm::vec4(over ? std::max(1.0f / float(rounds + 1), kCubeShare) : 1.0f, float(face),
                                  float(m_cubeSize), u.params.w);
            cu.temporal.z = glm::fract(float(rounds % 1024) * 0.618034f);
            cu.temporal.w = glm::fract(float(rounds % 1024) * 0.754878f);
            cu.offset.x = over ? glm::fract(float(rounds % 1024) * 0.569840f) - 0.5f : 0.0f;
            cu.offset.y = over ? cu.temporal.w - 0.5f : 0.0f;
            gpu::RenderPass pass = commands.beginRenderPass(gpu::ColorTarget{
                .texture = m_cube, .layer = face, .load = over ? gpu::LoadOp::Load : gpu::LoadOp::DontCare});
            m_cubeFace = (m_cubeFace + 1) % 6;
            if (!pass) continue;
            if (++m_cubeFacesDrawn >= 6 * 2048) m_cubeFacesDrawn -= 6 * 1024; // the rows of steps go round in 1024
            if (volume) {
                const gpu::TextureSamplerBinding bindings[] = {weatherBinding,
                                                               {m_shapeNoise, m_noiseSampler},
                                                               {m_detailNoise, m_noiseSampler},
                                                               {m_heapMaps[0], m_noiseSampler},
                                                               {m_heapMaps[1], m_noiseSampler},
                                                               {m_highNoise, m_highSampler}};
                pass.bindPipeline(m_cubePipeline);
                pass.bindSamplers(kFragment, 0, bindings);
            } else {
                const gpu::TextureSamplerBinding bindings[] = {
                    weatherBinding, {m_layerNoise, m_noiseSampler}, {m_highNoise, m_highSampler}};
                pass.bindPipeline(m_cubeLayerPipeline);
                pass.bindSamplers(kFragment, 0, bindings);
            }
            pass.pushUniforms(kFragment, 1, cu);
            pass.draw(3);
            pass.end();
        }
        commands.generateMipmaps(m_cube);
        commands.endTiming();
        fu.skyCube = glm::vec4(1.0f, float(gpu::fullMipCount(m_cubeSize, m_cubeSize) - 1), 0.0f, 0.0f);
    } else {
        m_cube = {};
        m_cubeSize = 0;
        m_cubeFacesDrawn = 0;
    }

    // ---- The rest of the frame: the clouds' shadow on the sun's light. Surfaces follow their line toward the sun to
    // y = 0 (quenchCloudShadow): the corner moved along it from the map's plane down to there.
    fu.cloudShadow = m_shadows
                         ? glm::vec4(m_shadowOrigin - sunXz * (m_shadowHeight / sunSlope), 1.0f / kShadowExtent, 1.0f)
                         : glm::vec4(0.0f);

    // ---- The lightning: the flashes of the last kFlashLength light the scene (by their distance) and glow in the
    // clouds (the brightest one now). Not in the sky cube, whose faces are drawn in turns.
    fu.lightning = glm::vec4(0.0f);
    if (settings.lightning) {
        const double now = weather.time();
        weather.strikes(camXz, kLightningRadius, now - weather::Weather::kFlashLength, now, m_strikes);
        float light = 0.0f, brightest = 0.0f, channel = 0.0f;
        glm::vec3 toward(0.0f, 1.0f, 0.0f);
        for (const weather::Strike& s : m_strikes) {
            const float flash = weather::Weather::flash(s, now);
            if (flash <= 0.0f) continue;
            ++stats.lightningFlashes;
            const float distance = glm::length(s.position - camXz);
            light += flash / (1.0f + distance * distance / (kFlashNear * kFlashNear));
            const float glow = flash / (1.0f + distance * distance / (kGlowNear * kGlowNear));
            if (glow > brightest) {
                brightest = glow;
                if (stormSky && mode == Clouds::Volumetric) channel = 4097.0f + float(std::fmod(s.time, 4096.0));
                toward = glm::normalize(glm::vec3(s.position.x, wu.layer.x + kFlashAboveBase, s.position.y) - cam);
            }
        }
        if (brightest > 0.0f) {
            const glm::vec3 irradiance = kLightningColor * (light * (kFlashIrradiance + 1.5f * luminance(ambient)));
            fu.skyAmbient += glm::vec4(irradiance, 0.0f);
            fu.groundAmbient += glm::vec4(irradiance * 0.3f, 0.0f);
            fu.lightning = glm::vec4(toward, brightest);
            fu.lightningColor = glm::vec4(kLightningColor * (kGlowRadiance + 3.0f * luminance(overcastLight)), channel);
        }
        stats.lightning = light;
    }

    stats.clouds = mode;
    stats.cloudCover = cover;
    stats.skyCubeFaces = faces;
    m_skyMode = mode;
    m_lastMode = mode;
}

void CloudRenderer::drawSky(gpu::RenderPass& pass, const gpu::TextureSamplerBinding& stars) {
    if (m_skyMode == Clouds::Volumetric) {
        const gpu::Texture& result = m_historyValid ? m_history[std::size_t(m_historyIndex)] : m_march;
        const gpu::TextureSamplerBinding bindings[] = {
            {result, m_linearSampler},
            {m_shapeNoise, m_noiseSampler},
            {m_detailNoise, m_noiseSampler},
            stars,
            {m_historyValid ? m_whereHistory[std::size_t(m_historyIndex)] : m_marchWhere, m_linearSampler}};
        pass.bindPipeline(m_skyPipeline);
        pass.bindSamplers(kFragment, 0, bindings);
    } else {
        const gpu::TextureSamplerBinding bindings[] = {
            {m_weatherMap, m_weatherSampler}, {m_layerNoise, m_noiseSampler}, stars, {m_highNoise, m_highSampler}};
        pass.bindPipeline(m_skyLayerPipeline);
        pass.bindSamplers(kFragment, 0, bindings);
    }
    pass.pushUniforms(kFragment, 1, m_uniforms);
    pass.draw(3);
}

bool CloudRenderer::drawsOver(float cameraHeight, float sceneTop) const {
    if (m_skyMode == Clouds::Off) return false;
    return std::max(cameraHeight, sceneTop) >= m_uniforms.layer.x;
}

void CloudRenderer::drawOver(gpu::CommandBuffer& commands, const gpu::Texture& hdr, const gpu::Texture& depth,
                             const shader::FrameUniforms& fu) {
    gpu::RenderPass pass = commands.beginRenderPass(gpu::ColorTarget{.texture = hdr, .load = gpu::LoadOp::Load});
    if (!pass) return;
    if (m_skyMode == Clouds::Volumetric) {
        const bool blended = m_historyValid;
        const gpu::TextureSamplerBinding bindings[] = {
            {blended ? m_history[std::size_t(m_historyIndex)] : m_march, m_linearSampler},
            {blended ? m_whereHistory[std::size_t(m_historyIndex)] : m_marchWhere, m_linearSampler},
            {depth, m_pointSampler}};
        pass.bindPipeline(m_overPipeline);
        pass.bindSamplers(kFragment, 0, bindings);
    } else {
        const gpu::TextureSamplerBinding bindings[] = {
            {m_weatherMap, m_weatherSampler}, {m_layerNoise, m_noiseSampler}, {depth, m_pointSampler}};
        pass.bindPipeline(m_overLayerPipeline);
        pass.bindSamplers(kFragment, 0, bindings);
    }
    pass.pushUniforms(kFragment, 0, fu);
    pass.pushUniforms(kFragment, 1, m_uniforms);
    pass.draw(3);
    pass.end();
}

gpu::TextureSamplerBinding CloudRenderer::marched() const {
    if (m_skyMode != Clouds::Volumetric) return {};
    return {m_historyValid ? m_history[std::size_t(m_historyIndex)] : m_march, m_linearSampler};
}

glm::vec4 CloudRenderer::weatherMapPlace() const {
    const glm::vec4 u = m_uniforms.weatherMap;
    return {u.x, u.y, u.z, float(kWeatherMapSize) * u.z};
}

gpu::TextureSamplerBinding CloudRenderer::cubeBinding(const gpu::Texture& noCube, const gpu::Sampler& sampler) const {
    if (m_cube && m_cubeFacesDrawn >= 6 && m_skyMode != Clouds::Off) return {m_cube, m_cubeSampler};
    return {noCube, sampler};
}

} // namespace quench::render::detail
