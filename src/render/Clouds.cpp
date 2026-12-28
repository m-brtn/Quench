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
constexpr TextureFormat kSolidFormat = TextureFormat::R16Float;
// The noise (cloudnoise.hlsl): the shapes, what the air cuts into them, the 2D layer's and the high clouds'.
constexpr std::uint32_t kShapeSize = 128;
constexpr std::uint32_t kDetailSize = 128;
constexpr std::uint32_t kLayerSize = 256;
constexpr std::uint32_t kHighSize = 1024;
// The weather map: 250 m texels over 128 km around the camera (clouds farther away fade out; a cloud base at 1.5 km
// meets the horizon at about 140 km); the shadow map, the first region of the weather maps: about 47 m texels over
// 24 km (farther away counts the cover's share of the sun).
constexpr std::uint32_t kWeatherMapSize = 512;
constexpr float kWeatherExtent = 128000.0f;
// The heaps from above (cloud_heaps_fs): texels of 129 m over a little more than the weather map around the camera. The
// map lies in the air and goes with it. Clouds grow within minutes and are drawn in turns, a strip now and then: so
// much of the weather's evolution (WeatherUniforms::shape.y) may pass from the first strip to the last.
constexpr std::uint32_t kHeapMapSize = 1024;
constexpr float kHeapExtent = 132000.0f;
constexpr std::uint32_t kHeapStrips = 256;
constexpr float kHeapPace = 0.02f;
// The heaps in three dimensions (cloud_heap_solid_fs): a near solid with texels of 35 m and a wide one with texels of
// 117 m, both with so many levels over their height, 8 and 34 MB. What a cloud has grown between one round of them and
// the next comes with a jump. So the rounds are short where a camera sees that: the middle of the wide solid, 22 km of
// it, is drawn by itself as often as the near one.
struct SolidSize {
    std::uint32_t texels; // a side
    float extent;         // m
    std::uint32_t strips; // of a level
    float pace;
};
constexpr std::array<SolidSize, 2> kSolids{{{256, 9000.0f, 8, 0.005f}, {512, 60000.0f, 16, 0.02f}}};
constexpr std::uint32_t kSolidLevels = std::uint32_t(QUENCH_CLOUD_SOLID_LEVELS);
constexpr std::uint32_t kMiddleTexels = std::uint32_t(QUENCH_CLOUD_SOLID_MIDDLE * float(kSolids[1].texels));
constexpr std::uint32_t kMiddleStrips = 4;
constexpr float kMiddlePace = 0.005f;
constexpr float kSolidHeight = 4800.0f; // m over the clouds' base at most
constexpr float kStormHeight = 6600.0f; // in a storm
// Other weather needs all 21 million texels of them anew. At once that would be a tenth of a second: so many a frame
// are drawn, the near solid's first. Until a solid is whole the heaps have the shape that the map from above gives
// them, and then it comes in over so many frames.
constexpr std::uint32_t kSolidTexelsPerFrame = 1u << 19;
// The rounds go by the weather's clock: some 60 000 texels in a frame of 17 ms. Where a game lets it run ten times as
// fast they take no more than so many of a frame (the near solid, the wide one and its middle, by what each needs),
// fall behind and catch up when it slows down. What the camera's way over the air and a gradual change of the weather
// make due does not wait: the solids wrap around, and a level that lags behind the camera holds clouds from the far
// side.
constexpr std::array<std::uint32_t, 3> kRoundTexelsPerFrame{52000, 52000, 28000};
constexpr float kSolidFrames = 10.0f;
constexpr std::uint32_t kShadowMapSize = QUENCH_RAIN_MAP_ROW;
constexpr float kShadowExtent = 24000.0f;
constexpr float kPlanetRadius = 6360000.0f;
// One tile of the shape noise over 6 km (cells of 1.5 km: cumulus 0.5 to 2 km across), of the detail over 1.2 km
// (billows from 300 m down to 75 m); the extinction at density 1 (a mean free path of 18 m: a billow's edge is a few
// metres to some tens of metres thick, and light does not cross it).
constexpr float kShapeScale = 1.0f / 6000.0f;
constexpr float kDetailScale = 1.0f / 1200.0f;
constexpr float kExtinction = 0.055f;
constexpr float kLongestPath = 92000.0f; // m of a ray inside the layer: from the camera to the map's corners
// The accumulation: how many rays right through a pixel its history holds at most, and over how many places of a pixel
// of the march the rays go round.
constexpr float kRaysHeld = 7.0f;
constexpr int kRayPlaces = 24;
// A sky without a history (the first frames, a camera cut, other weather) is marched at the full share of the render
// size for so many frames, and from then on with this share of it a side: a quarter of the rays keep the picture that
// has built up as it drifts, changes and turns with the camera.
constexpr std::uint32_t kFreshFrames = 10;
constexpr float kSettledShare = 0.5f;
// Clouds::Relief: the steps of its march at most.
constexpr int kReliefSteps = 24;
// Its far steps are as fine as with so many.
constexpr float kReliefFar = 40.0f;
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
// How much of its hue the light keeps on its way through a closed deck.
constexpr float kOvercastHue = 0.25f;
// How high over its base a storm's bank closes: from there on up single towers stand out of it (m).
constexpr float kStormBank = 1800.0f;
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

// The largest change among the components of a vector.
template <typename Vector>
float most(const Vector& change) {
    float m = 0.0f;
    for (int i = 0; i < change.length(); ++i) m = std::max(m, std::abs(change[i]));
    return m;
}

// How far the heaps of two weathers differ, but for how far they have evolved and drifted: below 1 heaps of both can
// stand side by side for a while, from there on it is another sky. What falls from them does not change them.
float heapsApart(const shader::WeatherUniforms& now, const shader::WeatherUniforms& was) {
    if (now.shape.x != was.shape.x || now.shape.w != was.shape.w || now.layer.w != was.layer.w) return 1e6f;
    float apart = std::max({most(glm::vec3(now.field) - glm::vec3(was.field)) / 0.04f,
                            most(glm::vec2(now.air.z, now.air.w) - glm::vec2(was.air.z, was.air.w)) / 0.1f,
                            std::abs((now.layer.y - now.layer.x) - (was.layer.y - was.layer.x)) / 200.0f});
    for (int i = 0; i < 2 * int(now.layer.w); i += 2) {
        const glm::vec4 place = now.cells[i] - was.cells[i], kind = now.cells[i + 1] - was.cells[i + 1];
        apart = std::max({apart, most(glm::vec2(place) - glm::vec2(now.air - was.air)) / 200.0f,
                          std::abs(place.z) / 200.0f, std::abs(place.w) / 0.04f, std::abs(kind.x) / 0.04f});
        // Another shape (weather::Cell::shape): of a cell without a cloud nobody sees it change.
        if (now.cells[i].w > 0.0f || was.cells[i].w > 0.0f) apart = std::max(apart, std::abs(kind.z) / 0.04f);
    }
    return apart;
}

// The cells with a heap of their own (cellHeap in clouds.hlsl) alone: most skies have none, and each texel of the heaps
// asks for them.
shader::WeatherUniforms heapCells(const shader::WeatherUniforms& wu) {
    shader::WeatherUniforms own = wu;
    int count = 0;
    for (int i = 0; i < 2 * int(wu.layer.w); i += 2) {
        if (wu.cells[i + 1].z < QUENCH_CELL_HEAP || wu.cells[i].w <= 0.0f || wu.cells[i].z <= 300.0f) continue;
        own.cells[2 * count] = wu.cells[i];
        own.cells[2 * count + 1] = wu.cells[i + 1];
        ++count;
    }
    own.layer.w = float(count);
    return own;
}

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
           device.supportsFormat(kSolidFormat, TextureType::Texture3D, TextureUsage::Sampled) &&
           device.supportsFormat(kSolidFormat, TextureType::Texture2D, TextureUsage::ColorTarget) &&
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
        {&m_noiseSampler, {.mipmapMode = gpu::MipmapMode::Nearest, .name = "render clouds noise"}},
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
        solidTarget{kSolidFormat}, hdrTarget{hdrFormat};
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
             "render cloud layer over the scene") &&
        make(m_layerWherePipeline, clouds, "cloud_layer_where_fs", {&cloudTarget, 1}, false,
             "render cloud layer distances");
    if (ok && volume)
        ok =
            make(m_volumeNoisePipeline, shaders::render_cloudnoise, "cloud_noise_fs", {&volumeTarget, 1}, false,
                 "render cloud noise (3D)") &&
            make(m_noiseLevelPipeline, shaders::render_cloudnoise, "cloud_noise_level_fs", {&volumeTarget, 1}, false,
                 "render cloud noise levels") &&
            make(m_heapPipeline, clouds, "cloud_heaps_fs", {&cloudTarget, 1}, false, "render cloud heaps") &&
            make(m_solidPipeline, clouds, "cloud_heap_solid_fs", {&solidTarget, 1}, false, "render cloud heaps (3D)") &&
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
        log::info("render", "clouds: the device lacks {} or {} 3D textures or targets; the 2D cloud layer only",
                  gpu::formatInfo(kVolumeNoiseFormat).name, gpu::formatInfo(kSolidFormat).name);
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
    const auto make = [&](gpu::Texture& out, TextureType type, std::uint32_t size, std::uint32_t levels,
                          const char* name) {
        return createTexture(
            out, {.type = type,
                  .format = kVolumeNoiseFormat,
                  .usage = type == TextureType::Texture3D ? TextureUsage::Sampled : TextureUsage::ColorTarget,
                  .width = size,
                  .height = size,
                  .layers = size,
                  .mipLevels = levels,
                  .name = name});
    };
    // Dropped once the copies are recorded (gpu/Resources.h).
    gpu::Texture shapeLayers, detailLayers;
    std::array<gpu::Texture, QUENCH_CLOUD_FOLD_LEVEL> coarser;
    bool made = make(m_shapeNoise, TextureType::Texture3D, kShapeSize, 1 + QUENCH_CLOUD_FOLD_LEVEL,
                     "render cloud shape noise") &&
                make(m_detailNoise, TextureType::Texture3D, kDetailSize, 1, "render cloud detail noise") &&
                make(shapeLayers, TextureType::Texture2DArray, kShapeSize, 1, "render cloud shape noise layers") &&
                make(detailLayers, TextureType::Texture2DArray, kDetailSize, 1, "render cloud detail noise layers");
    for (std::uint32_t i = 0; i < coarser.size(); ++i)
        made = made && make(coarser[i], TextureType::Texture2DArray, kShapeSize >> (i + 1), 1,
                            "render cloud shape noise level layers");
    if (!made) {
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
    // The coarser levels of the shapes, a texel the mean of the eight over it (generateMipmaps() does not halve the
    // slices of a 3D texture on every backend).
    for (std::uint32_t i = 0; i < coarser.size(); ++i) {
        const std::uint32_t size = kShapeSize >> (i + 1);
        for (std::uint32_t z = 0; z < size; ++z) {
            gpu::RenderPass pass = commands.beginRenderPass(
                gpu::ColorTarget{.texture = coarser[i], .layer = z, .load = gpu::LoadOp::DontCare});
            if (!pass) continue;
            shader::CloudUniforms u{};
            u.noise = glm::vec4(float(z), float(size), float(i), 0.0f);
            pass.bindPipeline(m_noiseLevelPipeline);
            pass.bindSampler(kFragment, 0, {m_shapeNoise, m_noiseSampler});
            pass.pushUniforms(kFragment, 0, u);
            pass.draw(3);
            pass.end();
        }
        if (gpu::CopyPass copy = commands.beginCopyPass())
            for (std::uint32_t z = 0; z < size; ++z)
                copy.copy({.texture = coarser[i], .layer = z}, {.texture = m_shapeNoise, .mipLevel = i + 1, .z = z});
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
    m_heapMap = {};
    m_heapSolids = {};
    m_heapMiddle = {};
    m_heapValid = false;
    m_weatherMap = {};
    m_march = {};
    m_marchWhere = {};
    m_layerWhere = {};
    m_layerPlaced = false;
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

// The textures that the heaps are drawn into. Where the device has no room for the solids the map from above alone
// stands for them (Clouds::Relief), and without that the 2D layer.
bool CloudRenderer::ensureHeaps(bool solids) {
    if (m_heapsFailed || (solids && m_solidsFailed)) return false;
    if (!solids && m_heapMiddle.level) {
        // The map from above is enough: 42 MB less.
        m_heapSolids = {};
        m_heapMiddle = {};
        m_heapValid = false;
    }
    if (m_heapMap && (!solids || m_heapMiddle.level)) return true;
    m_heapValid = false;
    if (!m_heapMap && !createTexture(m_heapMap, {.format = kCloudFormat,
                                                 .usage = kTargetSampled,
                                                 .width = kHeapMapSize,
                                                 .height = kHeapMapSize,
                                                 .name = "render cloud heaps"})) {
        m_heapMap = {};
        m_heapsFailed = true;
        log::error("render", "marched clouds: no texture for the heaps (logged); the 2D cloud layer");
        return false;
    }
    bool made = true;
    for (std::size_t i = 0; solids && i < kSolids.size(); ++i) {
        HeapSolid& solid = m_heapSolids[i];
        const std::uint32_t texels = kSolids[i].texels;
        made = made &&
               createTexture(solid.volume, {.type = TextureType::Texture3D,
                                            .format = kSolidFormat,
                                            .usage = TextureUsage::Sampled,
                                            .width = texels,
                                            .height = texels,
                                            .layers = kSolidLevels,
                                            .name = "render cloud heaps (3D)"}) &&
               createTexture(solid.level, {.format = kSolidFormat,
                                           .usage = TextureUsage::ColorTarget,
                                           .width = texels,
                                           .height = texels,
                                           .name = "render cloud heaps (3D) level"});
    }
    made = made && (!solids || createTexture(m_heapMiddle.level, {.format = kSolidFormat,
                                                                  .usage = TextureUsage::ColorTarget,
                                                                  .width = kMiddleTexels,
                                                                  .height = kMiddleTexels,
                                                                  .name = "render cloud heaps (3D) middle"}));
    if (made) return true;
    m_heapSolids = {};
    m_heapMiddle = {};
    m_solidsFailed = true;
    log::error("render", "volumetric clouds: no textures for the heaps in 3D (logged); the clouds in relief");
    return false;
}

// Draws what is due of the heaps: a strip of their map from above and of a level of each solid, more while the weather
// or the camera moves fast. What a change of the weather or a jump of the camera has made useless is drawn anew.
bool CloudRenderer::drawHeaps(gpu::CommandBuffer& commands, const shader::WeatherUniforms& wu, glm::vec2 camXz,
                              float tallest) {
    shader::CloudUniforms& u = m_uniforms;
    const glm::vec2 centre = camXz - glm::vec2(wu.air);
    const bool storm = u.drift.z > 0.0f;
    // In steps: a height that followed the weather would have all of it drawn again every frame.
    const float height =
        std::clamp(std::ceil((tallest - wu.layer.x) / 600.0f) * 600.0f, 600.0f, storm ? kStormHeight : kSolidHeight);
    u.heaps = glm::vec4(centre, 1.0f / kHeapExtent, 0.0f);
    u.heapSolid = glm::vec4(1.0f / kSolids[0].extent, 1.0f / kSolids[1].extent, height, 0.0f);
    // How far the heaps have changed since the last frame, as a share of what may lie between the first strip of them
    // and the last.
    const float changed = heapsApart(wu, m_heapWeather);
    const shader::WeatherUniforms own = heapCells(wu);
    const glm::vec2 kind(u.march.w, u.drift.z);
    const bool other = !m_heapValid || !(changed < 1.0f) || kind != m_heapKind || height != m_heapHeight;
    const float went = most(centre - m_heapCentre), evolved = std::abs(wu.shape.y - m_heapWeather.shape.y);
    m_heapWeather = wu;
    m_heapKind = kind;
    m_heapCentre = centre;
    m_heapHeight = height;
    m_heapValid = false;
    const gpu::TextureSamplerBinding bindings[] = {{m_weatherMap, m_weatherSampler}, {m_shapeNoise, m_noiseSampler}};
    // From above.
    bool whole = other;
    {
        const float rush = std::max({changed, evolved / kHeapPace, went / (0.2f * (kHeapExtent - kWeatherExtent))});
        whole = other || !(rush < 1.0f);
        if (whole) m_heapStrip = 0;
        m_heapOwed = whole ? float(kHeapStrips) : m_heapOwed + rush * float(kHeapStrips);
        const std::uint32_t strips = std::min(std::uint32_t(m_heapOwed), kHeapStrips);
        m_heapOwed -= float(strips);
        if (strips > 0) {
            gpu::RenderPass pass = commands.beginRenderPass(gpu::ColorTarget{
                .texture = m_heapMap, .load = whole ? gpu::LoadOp::DontCare : gpu::LoadOp::Load, .cycle = whole});
            if (!pass) return false;
            pass.setViewport({0.0f, 0.0f, float(kHeapMapSize), float(kHeapMapSize)});
            pass.bindPipeline(m_heapPipeline);
            pass.bindSamplers(kFragment, 0, bindings);
            pass.pushUniforms(kFragment, 1, u);
            pass.pushUniforms(kFragment, 2, own);
            // Past the last row they go on at the first.
            constexpr std::uint32_t rows = kHeapMapSize / kHeapStrips;
            const std::uint32_t before = std::min(strips, kHeapStrips - m_heapStrip);
            for (const auto& [from, count] : {std::pair{m_heapStrip, before}, std::pair{0u, strips - before}}) {
                if (count == 0) continue;
                pass.setScissor({0, int(from * rows), int(kHeapMapSize), int(count * rows)});
                pass.draw(3);
            }
            pass.end();
            m_heapStrip = (m_heapStrip + strips) % kHeapStrips;
        }
    }
    if (!m_heapMiddle.level) {
        m_heapValid = true;
        return true;
    }
    // In three dimensions, level by level: `count` strips from the strip `first` on, `rows` high.
    const glm::vec4 noise = u.noise;
    const auto drawLevel = [&](const gpu::Texture& target, std::uint32_t size, std::uint32_t rows, std::uint32_t first,
                               std::uint32_t count) {
        gpu::RenderPass pass = commands.beginRenderPass(gpu::ColorTarget{
            .texture = target, .load = count * rows == size ? gpu::LoadOp::DontCare : gpu::LoadOp::Load});
        if (!pass) return false;
        pass.setViewport({0.0f, 0.0f, float(size), float(size)});
        pass.setScissor({0, int(first * rows), int(size), int(count * rows)});
        pass.bindPipeline(m_solidPipeline);
        pass.bindSamplers(kFragment, 0, bindings);
        pass.pushUniforms(kFragment, 1, u);
        pass.pushUniforms(kFragment, 2, own);
        pass.draw(3);
        pass.end();
        return true;
    };
    std::array<float, kSolids.size()> rushes{};
    bool missing = false;
    for (std::size_t i = 0; i < kSolids.size(); ++i) {
        const SolidSize& size = kSolids[i];
        HeapSolid& solid = m_heapSolids[i];
        const float turns = float(size.strips * kSolidLevels);
        const float urgent = std::max(changed, went / (0.4f * (0.5f - QUENCH_CLOUD_SOLID_EDGE) * size.extent));
        rushes[i] = std::max(urgent, evolved / size.pace);
        solid.hurry = std::min(solid.hurry + urgent * turns, turns);
        if (other || !(rushes[i] < 1.0f)) {
            solid.turn = 0;
            solid.hurry = 0.0f;
            solid.missing = size.strips * kSolidLevels;
            solid.share = 0.0f;
        }
        missing = missing || solid.missing > 0;
    }
    // A frame that has drawn the whole map from above has done enough.
    std::uint32_t texels = whole ? 0 : kSolidTexelsPerFrame;
    for (std::size_t i = 0; i < kSolids.size(); ++i) {
        const SolidSize& size = kSolids[i];
        HeapSolid& solid = m_heapSolids[i];
        const std::uint32_t turns = size.strips * kSolidLevels;
        const std::uint32_t rows = size.texels / size.strips;
        // One round of it is all that can be owed: when the weather runs faster than it can be drawn, it lags behind.
        solid.owed = solid.missing > 0
                         ? float(solid.missing)
                         : std::min(std::max(solid.owed + rushes[i] * float(turns), solid.hurry), float(turns));
        const std::uint32_t swift =
            std::min(std::uint32_t(std::ceil(solid.hurry)) * size.texels * rows, kSolidTexelsPerFrame);
        // While anything is missing, the near solid leaves a quarter of the frame's texels to the wide one.
        const std::uint32_t room = !missing ? std::max(kRoundTexelsPerFrame[i], swift)
                                   : i == 0 ? texels / 4 * 3
                                            : texels;
        const std::uint32_t due = std::min(std::uint32_t(solid.owed), std::max(room / (size.texels * rows), 1u));
        solid.owed -= float(due);
        if (solid.missing == 0) solid.hurry = std::max(solid.hurry - float(due), 0.0f);
        for (std::uint32_t left = due; left > 0;) {
            const std::uint32_t level = solid.turn / size.strips;
            const std::uint32_t first = solid.turn % size.strips;
            const std::uint32_t count = std::min(left, size.strips - first);
            u.noise = glm::vec4(float(level), float(i), 0.0f, 0.0f);
            if (!drawLevel(solid.level, size.texels, rows, first, count)) return false;
            if (first + count == size.strips)
                if (gpu::CopyPass copy = commands.beginCopyPass())
                    copy.copy({.texture = solid.level}, {.texture = solid.volume, .z = level});
            solid.turn = (solid.turn + count) % turns;
            left -= count;
        }
        texels -= std::min(texels, due * size.texels * rows);
        solid.missing -= std::min(solid.missing, due);
        if (solid.missing == 0) solid.share = std::min(solid.share + 1.0f / kSolidFrames, 1.0f);
    }
    // The middle of the wide solid in between.
    const HeapSolid& wide = m_heapSolids[1];
    if (wide.missing > 0) {
        m_heapMiddle.turn = 0;
        m_heapMiddle.owed = 0.0f;
    } else {
        constexpr std::uint32_t turns = kMiddleStrips * kSolidLevels, rows = kMiddleTexels / kMiddleStrips;
        m_heapMiddle.owed =
            std::min(m_heapMiddle.owed + std::max(changed, evolved / kMiddlePace) * float(turns), float(turns));
        const std::uint32_t due =
            std::min(std::uint32_t(m_heapMiddle.owed), kRoundTexelsPerFrame[2] / (kMiddleTexels * rows));
        m_heapMiddle.owed -= float(due);
        for (std::uint32_t left = due; left > 0;) {
            const std::uint32_t level = m_heapMiddle.turn / kMiddleStrips;
            const std::uint32_t first = m_heapMiddle.turn % kMiddleStrips;
            const std::uint32_t count = std::min(left, kMiddleStrips - first);
            const std::uint32_t side = kSolids[1].texels;
            glm::uvec2& corner = m_heapMiddle.corner;
            if (first == 0)
                corner = (glm::uvec2(glm::fract(centre / kSolids[1].extent) * float(side)) + side - kMiddleTexels / 2) %
                         side;
            u.noise = glm::vec4(float(level), 2.0f, glm::vec2(corner) / float(side));
            if (!drawLevel(m_heapMiddle.level, kMiddleTexels, rows, first, count)) return false;
            if (first + count == kMiddleStrips) {
                // Past the volume's edge it goes on at the other side.
                const glm::uvec2 before = glm::min(side - corner, glm::uvec2(kMiddleTexels));
                if (gpu::CopyPass copy = commands.beginCopyPass())
                    for (int part = 0; part < 4; ++part) {
                        const glm::uvec2 past(part & 1, part >> 1);
                        const glm::uvec2 from = past * before,
                                         extent = glm::mix(before, kMiddleTexels - before, glm::bvec2(past));
                        const glm::uvec2 to = (corner + from) % side;
                        if (extent.x == 0 || extent.y == 0) continue;
                        copy.copy({.texture = m_heapMiddle.level,
                                   .x = from.x,
                                   .y = from.y,
                                   .width = extent.x,
                                   .height = extent.y},
                                  {.texture = wide.volume, .x = to.x, .y = to.y, .z = level});
                    }
            }
            m_heapMiddle.turn = (m_heapMiddle.turn + count) % turns;
            left -= count;
        }
    }
    u.noise = noise;
    u.heapSolid.w = m_heapSolids[0].share;
    u.heaps.w = m_heapSolids[1].share;
    m_heapValid = true;
    return true;
}

void CloudRenderer::render(gpu::CommandBuffer& commands, const RenderSettings& settings, const Frame& frame,
                           shader::FrameUniforms& fu, RenderStats& stats) {
    m_skyMode = Clouds::Off;
    m_shadows = false;
    m_layerPlaced = false;
    m_exposure = 1.0f;
    if (!frame.weather || frame.mode == Clouds::Off || !ready()) {
        if (m_lastMode != Clouds::Off) release();
        return;
    }
    const weather::Weather& weather = *frame.weather;
    const shader::WeatherUniforms& wu = weather.uniforms();
    Clouds mode = frame.mode;
    if (!ensureHigh(commands)) return;
    if (marchedClouds(mode) && !ensureNoise(commands)) mode = Clouds::Layer;
    if (mode == Clouds::Volumetric && !ensureHeaps(true)) mode = Clouds::Relief;
    if (mode == Clouds::Relief && !ensureHeaps(false)) mode = Clouds::Layer;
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
    // The light on the clouds from above: the clear sky's, of which they see the whole dome and mostly its blue (the
    // palette's ambient light at a low sun is the warm glow at the horizon, which lights walls, not cloud tops: with
    // it the shadow sides of sunset clouds went brown). In a storm no blue is left under the towers, which close over
    // each other, and what comes down between them is grey. Whoever climbs through their bank comes out under the sky.
    // The two-dimensional layer has no bank: it is a sheet 400 m over the base.
    const float past = mode == Clouds::Layer ? glm::smoothstep(wu.layer.x + 350.0f, wu.layer.x + 700.0f, cam.y)
                                             : glm::smoothstep(wu.layer.x, wu.layer.x + kStormBank, cam.y);
    const float gloom = settings.stormSky ? 1.0f - past : 0.0f;
    // After sunset the red of the twilight's arch is in it: the shade of the clouds is mauve.
    const float arch = fu.sunDir.w > 0.0f
                           ? std::min(3.0f * fu.skyHorizon.w, 1.0f) * (1.0f - glm::smoothstep(0.0f, 0.16f, fu.sunDir.y))
                           : 0.0f;
    const glm::vec3 clear = glm::mix(glm::vec3(0.66f, 0.92f, 1.34f), glm::vec3(1.06f, 0.84f, 1.30f), arch);
    const glm::vec3 dome = glm::mix(clear, glm::vec3(0.92f, 0.99f, 1.10f), gloom) * luminance(skyAmbient);
    const glm::vec3 domeLight = glm::mix(skyAmbient, dome, kDomeShare);
    // Only the clouds above the camera dim its light: over the tops the sun and the clear sky are back.
    // Over the bank of a storm only its few towers still do.
    const float cover =
        weather.coverAbove(cam, kCoverRadius) * (settings.stormSky ? glm::mix(0.12f, 1.0f, gloom) : 1.0f);
    // A closed deck passes a share of the light above it, the sun's and the sky's together, all of it diffuse and grey:
    // many scatterings leave little of its hue (kOvercastHue), and a low red sun hardly shines on a deck at all, which
    // the blue sky lights then. That is the light on the ground under it, and the sky's ambient light moves toward it
    // as the cover closes. The share is what the march gives the base of the clouds over the camera (cloudScatter in
    // clouds.hlsl, the same numbers): about a third under stratus, a tenth under a storm, whose bases are dark and
    // whose ground is dim.
    //
    // The scene's lights are in the units of what a white surface sends back: its ambient term is its albedo times the
    // sky's ambient light, and it sends back a pi-th of the sun's (FrameUniforms::sunColor is an irradiance). So a sky
    // of one radiance all over lights the ground with that radiance, and the base of a closed deck is as bright as the
    // ground's light under it. That is a third of a clear day's light under stratus, a tenth under a storm: the
    // exposure follows it a part of the way, as an eye and a camera do (RenderSettings::cloudAdaptation).
    const glm::vec3 onDeck = domeLight + sunColor * (sinSun / std::numbers::pi_v<float>);
    const glm::vec3 hue = glm::mix(glm::vec3(1.0f), onDeck / std::max(luminance(onDeck), 1e-6f), kOvercastHue);
    const weather::Sample above = weather.sample(camXz);
    const float type = above.type;
    const float thickness = std::max(weather.cloudTop(type) - wu.layer.x, 0.0f);
    const float perMetre = glm::mix(QUENCH_CLOUD_DEPTH, QUENCH_CLOUD_DEPTH_HEAPED, std::clamp(type * 3.0f, 0.0f, 1.0f));
    // Over the bank of a storm there are only single towers and their ice above the camera.
    const float bank = glm::smoothstep(0.8f, 1.0f, type) * past;
    const float depth =
        std::min(thickness * perMetre * (1.0f + QUENCH_CLOUD_DEPTH_RAIN * above.precipitation), QUENCH_CLOUD_DEEPEST) *
        glm::mix(1.0f, 0.25f, bank);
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
    // Close under its base the bank passes into the deck that the camera flies into there (stormSky in clouds.hlsl).
    const float closed =
        stormSky && marchedClouds(mode) ? 1.0f - glm::smoothstep(8.0f, 170.0f, wu.layer.x - cam.y) : 1.0f;
    if (closed > 0.0f) {
        const glm::vec3 fog(fu.fogColor);
        const glm::vec3 grey =
            overcastLight * std::min(luminance(fog) * 0.85f / std::max(luminance(overcastLight), 1e-5f), 1.1f);
        fu.fogColor = glm::vec4(glm::mix(fog, grey, closing * 0.96f * closed), fu.fogColor.w);
    }

    shader::CloudUniforms& u = m_uniforms;
    const bool marine = settings.marineClouds && !settings.stormSky && marchedClouds(mode);
    const bool changeSky =
        stormSky != (u.ambientTop.w > 0.5f) || marine != (u.march.w > 0.5f) || settings.stormSky != (u.drift.z > 0.5f);
    u = {};
    u.invViewProjStable = glm::inverse(frame.viewProjStable);
    u.prevViewProjStable = frame.prevViewProjStable;
    // The weather and shadow maps change slowly: each is drawn every other frame, in turns, and at once when it has
    // moved with the camera, after a cut or a change of mode, or when it is not there yet. The heaps are drawn from the
    // weather map: another sky is drawn into it first.
    const bool fresh = frame.cut || changeSky || mode != m_lastMode;
    const bool turn = (m_frame++ & 1u) == 0;
    const glm::vec2 mapOrigin = snapped(camXz, kWeatherExtent, kWeatherMapSize);
    const bool other = !(heapsApart(wu, m_mapWeather) < 1.0f) ||
                       std::abs(wu.shape.y - m_mapWeather.shape.y) > kHeapPace ||
                       most(glm::vec2(wu.air) - glm::vec2(m_mapWeather.air)) > 200.0f;
    const bool drawWeather = !m_weatherValid || fresh || turn || other || mapOrigin != m_weatherOrigin;
    if (drawWeather) {
        m_weatherOrigin = mapOrigin;
        m_mapWeather = wu;
    }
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
    // The march ends over the highest top on the map (a stratus deck is marched through its few hundred metres, not
    // through the layer's 7.5 km): each cloud stands on a base of its own (cloudFoot), and the heads of a heap rise
    // over its height. A cumulonimbus reaches the layer's top.
    const float highest = weather.highestType();
    const auto topOf = [&](float type) {
        const float heads = glm::mix(250.0f, 600.0f, glm::smoothstep(0.08f, 0.26f, type));
        return type > 0.8f ? wu.layer.y : std::min(weather.cloudTop(type) + heads, wu.layer.y);
    };
    u.params.w = topOf(highest);
    // The solids have room for every placed cell from the start, also for one that has no cover yet. Another height has
    // all of them drawn again, and the whole sky would show it when a shower begins to grow.
    float tallestType = highest;
    for (int i = 0; i < int(wu.layer.w); ++i) tallestType = std::max(tallestType, wu.cells[2 * i + 1].x);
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
        byHeight = std::min(8.0f * twilight.r, 1.0f) * (1.0f - glm::smoothstep(0.0f, 0.10f, towardSun.y));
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
        const float direct = std::max({sunColor.r, sunColor.g, sunColor.b, std::min(0.86f, fu.sunGlow.r) * exposed});
        edgeLight = glm::mix(sunColor, tint * direct, low);
        horizonFill = horizon * (0.32f * low);
    }
    u.sun = glm::vec4(edgeLight, fu.sunDir.w > 0.0f ? 1.0f : 0.0f);
    // From above the clouds have the dome's light, and the sun's on a level top, which goes deep into a cloud as
    // diffuse light and loses some of its hue to the sky's on the way. The bases see the ground, lit by the sun where
    // the clouds let it through.
    u.drift.z = settings.stormSky ? 1.0f : 0.0f;
    u.noise.w = gloom;
    u.drift.w = settings.stormSky && highest > 0.94f ? 1.0f : 0.0f;
    u.ambientTop = glm::vec4(domeLight, stormSky ? 1.0f : 0.0f);
    u.sunDeep = glm::vec4(glm::mix(glm::vec3(luminance(sunColor)), sunColor, kDeepHue * (1.0f - closing)), sinSun);
    u.ambientBottom = glm::vec4(groundLight * glm::mix(kGroundAlbedo, kSnowAlbedo, snowCover) + horizonFill, byHeight);
    // What a closed deck sends down toward the horizon, as this mode draws its base. The moist air over a sea sends on
    // that light: with the colour of a clear day its far end stood as a blue band under the deck, darker than the hills
    // before it.
    glm::vec3 deck = overcastLight;
    if (mode == Clouds::Layer) {
        // cloudLayerAlone in clouds.hlsl, at a mean density and across the sun's bearing.
        const float t = std::clamp(type, 0.0f, 1.0f) * 3.0f;
        const float layer = t < 1.0f   ? glm::mix(300.0f, 1200.0f, t)
                            : t < 2.0f ? glm::mix(1200.0f, 2500.0f, t - 1.0f)
                                       : glm::mix(2500.0f, 4000.0f, t - 2.0f);
        const float od = QUENCH_CLOUD_LAYER_MEAN * layer * kExtinction * 0.18f;
        const float toSun = od * glm::mix(1.6f, 0.6f, std::min(sinSun * 2.0f, 1.0f));
        const float down = sinSun * (1.0f - std::exp(-1.2f * od)) / std::numbers::pi_v<float>;
        deck = (glm::vec3(u.ambientTop) + glm::vec3(u.sunDeep) * down) / (1.0f + QUENCH_CLOUD_DIFFUSE * od * 2.4f) +
               glm::vec3(u.ambientBottom) * 0.5f +
               glm::vec3(u.sun) * (u.sun.w * QUENCH_CLOUD_SUN *
                                   (0.0286f * std::exp(-0.5f * toSun) + 0.06f * std::exp(-0.08f * toSun)));
    }
    // How far the cover around closes over the map's edge, wherever the camera is: over the clouds it has none above
    // it.
    const float around = weather.coverAbove(glm::vec3(cam.x, std::min(cam.y, wu.layer.x - 1.0f), cam.z), kCoverRadius);
    // The bank between a storm's towers closes the sky from a lesser cover on (cloudBody).
    u.deck = glm::vec4(deck,
                       settings.stormSky ? glm::smoothstep(0.3f, 0.7f, around) : glm::smoothstep(0.55f, 0.95f, around));
    fu.seaHazeColor = glm::vec4(glm::mix(glm::vec3(fu.seaHazeColor), deck, closing * 0.9f), fu.seaHazeColor.w);
    const int steps = std::clamp(settings.cloudSteps, 8, mode == Clouds::Relief ? kReliefSteps : 256);
    const int lightSteps = steps >= 64 ? 6 : steps >= 40 ? 5 : 4;
    u.march = glm::vec4(float(steps), float(lightSteps), kLongestPath,
                        marine                ? 1.0f
                        : fu.seaHaze.x > 0.0f ? 0.25f
                                              : 0.0f);
    u.params.x = mode == Clouds::Relief ? kReliefFar : 0.0f;
    u.offset = glm::vec4(0.0f, 0.0f, lightStride(lightSteps));
    u.sea = frame.sea;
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
    if (marchedClouds(mode) && !drawHeaps(commands, wu, camXz, topOf(tallestType))) mode = Clouds::Layer;
    const bool solids = mode == Clouds::Volumetric; // without them nothing is read there (cloudSolid)
    // What the volumetric clouds are read from, for the march, the sky cube and, without the high clouds, their shadow.
    const gpu::TextureSamplerBinding volume[] = {weatherBinding,
                                                 {m_shapeNoise, m_noiseSampler},
                                                 {m_detailNoise, m_noiseSampler},
                                                 {m_heapMap, m_noiseSampler},
                                                 {solids ? m_heapSolids[0].volume : m_shapeNoise, m_noiseSampler},
                                                 {solids ? m_heapSolids[1].volume : m_shapeNoise, m_noiseSampler},
                                                 {m_highNoise, m_highSampler}};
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
            if (marchedClouds(mode)) {
                pass.bindPipeline(m_shadowPipeline);
                pass.bindSamplers(kFragment, 0, std::span(volume).first(6));
            } else {
                const gpu::TextureSamplerBinding bindings[] = {weatherBinding, {m_layerNoise, m_noiseSampler}};
                pass.bindPipeline(m_shadowLayerPipeline);
                pass.bindSamplers(kFragment, 0, bindings);
            }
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
    if (marchedClouds(mode)) {
        const float share = std::clamp(settings.cloudResolution, 0.25f, 1.0f);
        const auto w = std::max(16u, std::uint32_t(std::lround(float(frame.renderWidth) * share)));
        const auto h = std::max(16u, std::uint32_t(std::lround(float(frame.renderHeight) * share)));
        // The accumulation has finer pixels than the march, each of which a ray meets every few frames. In relief it
        // stays at the march's size: at the picture's own it would cost as much as the march.
        const float finer = settings.cloudTemporal && mode != Clouds::Relief ? std::min(1.0f, 2.0f * share) : share;
        const auto fullW = std::max(w, std::uint32_t(std::lround(float(frame.renderWidth) * finer)));
        const auto fullH = std::max(h, std::uint32_t(std::lround(float(frame.renderHeight) * finer)));
        if (ensureTargets(w, h, fullW, fullH)) {
            commands.beginTiming("clouds");
            // The clouds go with the air: the history is read where they were in it. A jump of it is other weather.
            const glm::vec2 air(u.air);
            const glm::vec2 drift = air - m_air;
            m_air = air;
            const bool valid = settings.cloudTemporal && m_historyValid && !changeSky && !frame.cut &&
                               m_lastMode == mode && glm::dot(drift, drift) < 1e4f;
            u.drift = glm::vec4(drift, u.drift.z, u.drift.w);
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
                pass.setViewport({0.0f, 0.0f, float(marchW), float(marchH)});
                pass.setScissor({0, 0, int(marchW), int(marchH)});
                pass.bindPipeline(m_marchPipeline);
                pass.bindSamplers(kFragment, 0, volume);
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
        if (redraw) m_cubeFacesDrawn = 0;
        for (std::uint32_t i = 0; i < faces; ++i) {
            const auto face = std::uint32_t(m_cubeFace);
            // How many times this face has been drawn since the sky last changed at once.
            const int rounds = m_cubeFacesDrawn / 6;
            const bool over = marchedClouds(mode) && rounds > 0;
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
            if (marchedClouds(mode)) {
                pass.bindPipeline(m_cubePipeline);
                pass.bindSamplers(kFragment, 0, volume);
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
            const weather::Stroke stroke = weather::Weather::stroke(s, now);
            const float flash = stroke.light;
            if (flash <= 0.0f) continue;
            ++stats.lightningFlashes;
            const float distance = glm::length(stroke.position - camXz);
            light += flash / (1.0f + distance * distance / (kFlashNear * kFlashNear));
            const float glow = flash / (1.0f + distance * distance / (kGlowNear * kGlowNear));
            if (glow > brightest) {
                brightest = glow;
                // The channel's own number, and in its fraction how much its side branches glow.
                // Below 0: the flash stays in the cloud.
                channel = 0.0f;
                if (stormSky && marchedClouds(mode)) {
                    double key = std::fmod(std::floor(s.time * 64.0) + 1543.0 * stroke.channel, 8192.0);
                    if (key < 0.0) key += 8192.0;
                    channel = stroke.channel < 0 ? -1.0f : 1.0f + float(key) + 0.95f * stroke.branches;
                }
                toward =
                    glm::normalize(glm::vec3(stroke.position.x, wu.layer.x + kFlashAboveBase, stroke.position.y) - cam);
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
    if (marchedClouds(m_skyMode)) {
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
    if (marchedClouds(m_skyMode)) {
        const bool blended = m_historyValid;
        const gpu::TextureSamplerBinding bindings[] = {
            {blended ? m_history[std::size_t(m_historyIndex)] : m_march, m_linearSampler},
            {blended ? m_whereHistory[std::size_t(m_historyIndex)] : m_marchWhere, m_linearSampler},
            {depth, m_pointSampler},
            {m_shapeNoise, m_noiseSampler},
            {m_detailNoise, m_noiseSampler}};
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
    if (marchedClouds(m_skyMode)) return;
    const std::uint32_t w = std::max(1u, hdr.desc().width / 2), h = std::max(1u, hdr.desc().height / 2);
    if (!m_layerWhere || m_layerWhere.desc().width != w || m_layerWhere.desc().height != h) {
        m_layerWhere = {};
        if (!createTexture(m_layerWhere, {.format = kCloudFormat,
                                          .usage = kTargetSampled,
                                          .width = w,
                                          .height = h,
                                          .name = "render cloud layer distances"}))
            return;
    }
    pass = commands.beginRenderPass(
        gpu::ColorTarget{.texture = m_layerWhere, .load = gpu::LoadOp::DontCare, .cycle = true});
    if (!pass) return;
    const gpu::TextureSamplerBinding bindings[] = {{m_weatherMap, m_weatherSampler}, {m_layerNoise, m_noiseSampler}};
    pass.bindPipeline(m_layerWherePipeline);
    pass.bindSamplers(kFragment, 0, bindings);
    pass.pushUniforms(kFragment, 0, fu);
    pass.pushUniforms(kFragment, 1, m_uniforms);
    pass.draw(3);
    pass.end();
    m_layerPlaced = true;
}

gpu::TextureSamplerBinding CloudRenderer::marched() const {
    if (!marchedClouds(m_skyMode) || m_uniforms.ambientTop.w > 0.5f) return {};
    return {m_historyValid ? m_history[std::size_t(m_historyIndex)] : m_march, m_linearSampler};
}

gpu::TextureSamplerBinding CloudRenderer::where() const {
    if (marchedClouds(m_skyMode))
        return {m_historyValid ? m_whereHistory[std::size_t(m_historyIndex)] : m_marchWhere, m_linearSampler};
    return m_layerPlaced ? gpu::TextureSamplerBinding{m_layerWhere, m_linearSampler} : gpu::TextureSamplerBinding{};
}

gpu::TextureSamplerBinding CloudRenderer::through() const {
    if (!marchedClouds(m_skyMode)) return where();
    return {m_historyValid ? m_history[std::size_t(m_historyIndex)] : m_march, m_linearSampler};
}

glm::vec4 CloudRenderer::heapPlace() const {
    return glm::vec4(m_uniforms.air.x, m_uniforms.air.y,
                     m_heapMap && marchedClouds(m_lastMode) ? m_uniforms.heaps.z : 0.0f, 0.0f);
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
