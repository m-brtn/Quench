#include "Surf.h"

#include <quench/core/Log.h>

#include <render_surf_shaders.h>

#include <glm/gtc/matrix_access.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace quench::render::detail {
namespace {

constexpr ShaderStage kVertex = ShaderStage::Vertex;
constexpr ShaderStage kFragment = ShaderStage::Fragment;
constexpr float kGravity = 9.81f;
constexpr std::uint32_t kNoiseSize = 64;
// The drag of the sheet's water and of its mist (1/s), and how long the mist is seen (s). Estimates.
constexpr float kSheetDrag = 0.38f;
constexpr float kMistDrag = 2.1f;
constexpr float kMistLife = 4.2f;
// How far the sheet fans out at its ends, as a share of its speed upward.
constexpr float kFan = 0.20f;

struct Detail {
    std::uint32_t bursts; // drawn in a frame
    float steps;          // of the march, at most
    float drops;          // of a burst close by
};

Detail detailOf(Water quality) {
    switch (quality) {
    case Water::Low: return {10, 9.0f, 2000.0f};
    case Water::High: return {40, 30.0f, 26000.0f};
    default: return {22, 18.0f, 9000.0f};
    }
}

// How far a second's speed has gone after t seconds (s), and how far water has fallen (m).
glm::vec2 flightOf(float drag, float t) {
    const float flown = (1.0f - std::exp(-drag * t)) / drag;
    return {flown, kGravity / drag * std::max(t - flown, 0.0f)};
}

// Value noise that repeats after `period` cells.
struct Lattice {
    std::uint32_t period;
    std::vector<float> values;
    Lattice(std::uint32_t cells, std::uint32_t seed) : period(cells), values(std::size_t(cells) * cells * cells) {
        std::uint32_t state = seed * 747796405u + 2891336453u;
        for (float& v : values) {
            state = state * 747796405u + 2891336453u;
            const std::uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
            v = float((word >> 22u) ^ word) * (1.0f / 4294967296.0f);
        }
    }
    float at(std::uint32_t x, std::uint32_t y, std::uint32_t z) const {
        return values[((z % period) * period + y % period) * period + x % period];
    }
};

} // namespace

float SurfRenderer::lifeOf(const WaterBurst& burst) {
    return std::max(2.0f * burst.speed / kGravity + 0.6f, burst.speed > 4.0f ? kMistLife : 0.0f);
}

bool SurfRenderer::init(gpu::Device& device, gpu::TextureFormat hdrFormat, std::uint32_t& pipelines) {
    m_device = &device;
    const auto& set = shaders::render_surf;
    gpu::BlendState over = gpu::BlendState::premultiplied();
    over.writeMask = gpu::ColorWrite::R | gpu::ColorWrite::G | gpu::ColorWrite::B;
    const gpu::ColorTargetDesc target{hdrFormat, over};
    const auto make = [&](gpu::GraphicsPipeline& out, gpu::GraphicsPipelineDesc desc) {
        if (!desc.vertexShader || !desc.fragmentShader) {
            log::error("render", "pipeline '{}': the shader is not in this build", desc.name);
            return false;
        }
        Result<gpu::GraphicsPipeline> p = device.createPipeline(desc);
        if (!p) {
            log::error("render", "pipeline '{}': {}", desc.name, p.error());
            return false;
        }
        out = std::move(*p);
        ++pipelines;
        return true;
    };
    Result<gpu::Sampler> sampler = device.createSampler({.name = "render surf noise"});
    if (!sampler ||
        !device.supportsFormat(gpu::TextureFormat::Rg8Unorm, gpu::TextureType::Texture3D, gpu::TextureUsage::Sampled) ||
        !make(m_burstPipeline, {.vertexShader = set.find("surf_burst_vs"),
                                .fragmentShader = set.find("surf_burst_fs"),
                                .rasterizer = {.cull = gpu::CullMode::None},
                                .colorTargets = {&target, 1},
                                .name = "render surf burst"}) ||
        !make(m_dropPipeline, {.vertexShader = set.find("surf_drop_vs"),
                               .fragmentShader = set.find("surf_drop_fs"),
                               .primitive = gpu::PrimitiveType::TriangleStrip,
                               .rasterizer = {.cull = gpu::CullMode::None},
                               .colorTargets = {&target, 1},
                               .name = "render surf drops"})) {
        m_burstPipeline = {};
        log::warning("render", "blows throw up no water (logged)");
        return false;
    }
    m_sampler = std::move(*sampler);
    return true;
}

// Two noises that repeat after 64 texels: the sheet's fingers and clots, and its threads. Made once, when water first
// flies.
bool SurfRenderer::makeNoise(gpu::CommandBuffer& commands) {
    if (m_noise) return true;
    if (m_noiseFailed) return false;
    constexpr std::uint32_t n = kNoiseSize;
    constexpr std::size_t texels = std::size_t(n) * n * n;
    Result<gpu::Texture> noise = m_device->createTexture({.type = gpu::TextureType::Texture3D,
                                                          .format = gpu::TextureFormat::Rg8Unorm,
                                                          .usage = gpu::TextureUsage::Sampled,
                                                          .width = n,
                                                          .height = n,
                                                          .layers = n,
                                                          .name = "render surf noise"});
    Result<gpu::TransferBuffer> transfer =
        m_device->createTransferBuffer({.size = std::uint32_t(texels * 2), .name = "render surf noise"});
    if (!noise || !transfer) {
        log::error("render", "the surf's noise: {}; blows throw up no water", noise ? transfer.error() : noise.error());
        m_noiseFailed = true;
        return false;
    }
    std::vector<float> sum(texels * 2, 0.0f);
    struct Octave {
        std::uint32_t cells;
        float amount;
        int channel;
    };
    std::uint32_t seed = 11;
    for (const Octave octave : {Octave{6, 0.56f, 0}, Octave{13, 0.29f, 0}, Octave{27, 0.15f, 0}, Octave{9, 0.50f, 1},
                                Octave{19, 0.31f, 1}, Octave{32, 0.19f, 1}}) {
        const Lattice lattice(octave.cells, seed++);
        std::array<std::uint32_t, n> cell{};
        std::array<float, n> weight{};
        for (std::uint32_t i = 0; i < n; ++i) {
            const float at = float(i) * float(octave.cells) / float(n);
            cell[i] = std::uint32_t(at);
            const float f = at - std::floor(at);
            weight[i] = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
        }
        for (std::uint32_t z = 0; z < n; ++z)
            for (std::uint32_t y = 0; y < n; ++y)
                for (std::uint32_t x = 0; x < n; ++x) {
                    const auto row = [&](std::uint32_t dy, std::uint32_t dz) {
                        return glm::mix(lattice.at(cell[x], cell[y] + dy, cell[z] + dz),
                                        lattice.at(cell[x] + 1, cell[y] + dy, cell[z] + dz), weight[x]);
                    };
                    sum[((std::size_t(z) * n + y) * n + x) * 2 + std::size_t(octave.channel)] +=
                        octave.amount * glm::mix(glm::mix(row(0, 0), row(1, 0), weight[y]),
                                                 glm::mix(row(0, 1), row(1, 1), weight[y]), weight[z]);
                }
    }
    {
        const std::span<std::byte> mapped = transfer->map();
        if (mapped.size() < texels * 2) {
            m_noiseFailed = true;
            return false;
        }
        // Drawn out to most of the range: a sum of noises stays close to its mean.
        for (std::size_t i = 0; i < sum.size(); ++i)
            mapped[i] = std::byte(std::uint8_t(std::clamp(0.5f + 1.75f * (sum[i] - 0.5f), 0.0f, 1.0f) * 255.0f + 0.5f));
        transfer->unmap();
    }
    gpu::CopyPass copy = commands.beginCopyPass();
    if (!copy) return false;
    for (std::uint32_t z = 0; z < n; ++z)
        copy.upload(*transfer, z * n * n * 2, {.texture = *noise, .z = z, .width = n, .height = n});
    copy.end();
    m_noise = std::move(*noise);
    return true;
}

gpu::TextureRef SurfRenderer::draw(gpu::CommandBuffer& commands, const Frame& frame, std::span<const WaterBurst> bursts,
                                   const shader::FrameUniforms& fu, RenderStats& stats) {
    gpu::TextureRef image = frame.image;
    if (!ready() || bursts.empty() || !frame.depth || !frame.pointClamp || !image || frame.strength <= 0.0f)
        return image;
    const Detail detail = detailOf(frame.quality);
    const std::uint32_t w = image.desc.width, h = image.desc.height;
    const float focal = frame.proj[1][1] * float(h) * 0.5f; // pixels

    struct Drawn {
        shader::SurfUniforms u;
        std::uint32_t drops;
        float away, big; // m, pixels
    };
    std::vector<Drawn> drawn;
    drawn.reserve(bursts.size());
    for (const WaterBurst& burst : bursts) {
        const float age = float(frame.time - burst.time);
        if (age < 0.0f || age > lifeOf(burst) || burst.speed < 0.5f) continue;
        Drawn d{};
        shader::SurfUniforms& u = d.u;
        const glm::vec2 out = burst.out, along(-out.y, out.x);
        const float half = std::max(burst.halfLength, 0.3f), fast = burst.speed;
        const float perMetre = std::clamp(burst.volume / (2.0f * half), 0.005f, 6.0f);
        const float rise = std::max(burst.way.y, 0.25f);
        const float leanOut = std::clamp(glm::dot(glm::vec2(burst.way.x, burst.way.z), out) / rise, -1.2f, 1.2f);
        const float leanAlong = std::clamp(glm::dot(glm::vec2(burst.way.x, burst.way.z), along) / rise, -1.2f, 1.2f);
        const float number = float(burst.seed % 4096u) / 64.0f;
        // A fast blow tears more of its water fine.
        const float mist = glm::smoothstep(6.0f, 16.0f, fast);
        const float takes = std::min(0.06f + 0.05f * half, 0.55f);
        const glm::vec3 wind(glm::dot(glm::vec2(frame.wind.x, frame.wind.z), along), 0.0f,
                             glm::dot(glm::vec2(frame.wind.x, frame.wind.z), out));
        u.viewProjStable = frame.viewProjStable;
        u.target = glm::vec4(float(w), float(h), 1.0f / float(w), 1.0f / float(h));
        u.view = glm::vec4(frame.nearPlane, focal, 0.0f, 0.0f);
        u.place = glm::vec4(burst.position, age);
        u.out_ = glm::vec4(out, half, number);
        u.launch = glm::vec4(fast, leanOut, leanAlong, perMetre);
        u.air = glm::vec4(kSheetDrag, kMistDrag, mist, takes);
        u.wind = glm::vec4(wind, kFan);

        // The box: the sheet between its slowest and its fastest water, and the mist.
        const glm::vec2 f = flightOf(kSheetDrag, age);
        glm::vec3 low(1e9f), high(-1e9f);
        const auto add = [&](glm::vec3 at, glm::vec3 around) {
            low = glm::min(low, at - around);
            high = glm::max(high, at + around);
        };
        const float top = fast * f.x - f.y;
        const float width = 2.4f * (0.10f + 0.05f * perMetre + fast * 0.13f * f.x);
        const glm::vec3 blown = wind * (0.35f * (age - f.x));
        if (top > -0.5f) {
            const float wide = half + kFan * fast * f.x;
            add({0.0f, 0.0f, 0.0f}, {half, 0.35f, width});
            add({blown.x + leanAlong * fast * f.x, std::max(top, 0.0f) + 0.15f, blown.z + leanOut * fast * f.x},
                {wide, 0.2f, width});
            add({blown.x, 0.0f, blown.z}, {wide, 0.3f, width});
        }
        if (mist > 0.0f && age < kMistLife) {
            const glm::vec2 m = flightOf(kMistDrag, age);
            const float deep = 0.35f + 0.11f * fast * m.x + 0.35f * std::sqrt(age);
            const float over = std::max(0.62f * fast * m.x - 0.35f * std::max(age - 0.5f, 0.0f), 0.0f) + 0.35f;
            const glm::vec3 goes = wind * std::max(age - m.x, 0.0f);
            add(goes + glm::vec3(0.0f, 0.55f * over, leanOut * 0.3f * fast * m.x),
                {1.15f * (half + 0.5f * deep), 0.75f * over, 2.2f * deep});
        }
        if (low.x > high.x) continue;
        low.y = std::max(low.y, -0.5f);

        // In view?
        const glm::vec3 centre = 0.5f * (low + high), reach = 0.5f * (high - low);
        const glm::vec3 middle = burst.position + glm::vec3(along.x * centre.x + out.x * centre.z, centre.y,
                                                            along.y * centre.x + out.y * centre.z);
        const float radius = glm::length(reach);
        const glm::vec3 eye = glm::vec3(frame.view * glm::vec4(middle, 1.0f));
        const float ahead = -eye.z;
        const float sideX = std::sqrt(1.0f + 1.0f / (frame.proj[0][0] * frame.proj[0][0]));
        const float sideY = std::sqrt(1.0f + 1.0f / (frame.proj[1][1] * frame.proj[1][1]));
        if (ahead < -radius || std::abs(eye.x) > ahead / frame.proj[0][0] + radius * sideX ||
            std::abs(eye.y) > ahead / frame.proj[1][1] + radius * sideY)
            continue;
        d.away = glm::distance(frame.camera, middle);
        d.big = radius * focal / std::max(d.away - radius, 1.0f);
        if (d.big < 0.7f) continue;
        const float steps = std::clamp(5.0f + 0.10f * d.big, 6.0f, detail.steps);
        u.low = glm::vec4(low, std::round(steps));
        u.high = glm::vec4(high, std::min(frame.strength, 1.0f));
        // Drops while they are some pixels of their own, as many as the water makes.
        const float close = glm::smoothstep(150.0f, 25.0f, d.away - radius);
        const float wet = std::clamp(0.25f + perMetre * half * 0.35f, 0.25f, 1.0f);
        d.drops = top > -0.5f ? std::uint32_t(detail.drops * close * wet) : 0u;
        // With fewer of them each stands for more.
        const float stands = std::clamp(150000.0f * wet / std::max(float(d.drops), 1.0f), 4.0f, 16.0f);
        u.drops = glm::vec4(float(d.drops), 1.0f / 160.0f, frame.white, stands);
        drawn.push_back(d);
    }
    if (drawn.empty() || !makeNoise(commands)) return image;
    // The biggest on the screen first when there are too many, then from the far ones to the near ones.
    if (drawn.size() > detail.bursts) {
        std::partial_sort(drawn.begin(), drawn.begin() + detail.bursts, drawn.end(),
                          [](const Drawn& a, const Drawn& b) { return a.big > b.big; });
        drawn.resize(detail.bursts);
    }
    std::sort(drawn.begin(), drawn.end(), [](const Drawn& a, const Drawn& b) { return a.away > b.away; });

    if (frame.keepImage) {
        if (!m_image || m_image.desc().width != w || m_image.desc().height != h ||
            m_image.desc().format != image.desc.format) {
            m_image = {};
            Result<gpu::Texture> copy =
                m_device->createTexture({.format = image.desc.format,
                                         .usage = gpu::TextureUsage::ColorTarget | gpu::TextureUsage::Sampled,
                                         .width = w,
                                         .height = h,
                                         .name = "render surf image"});
            if (!copy) {
                log::error("render", "surf image {} x {}: {}; no bursts", w, h, copy.error());
                return image;
            }
            m_image = std::move(*copy);
        }
        gpu::CopyPass copy = commands.beginCopyPass();
        copy.copy({.texture = image}, {.texture = m_image});
        copy.end();
        image = m_image;
    }
    gpu::RenderPass pass = commands.beginRenderPass(gpu::ColorTarget{.texture = image, .load = gpu::LoadOp::Load});
    if (!pass) return image;
    pass.pushUniforms(kVertex, 0, fu);
    pass.pushUniforms(kFragment, 0, fu);
    const gpu::TextureSamplerBinding noise{m_noise, m_sampler}, depth{*frame.depth, *frame.pointClamp};
    const gpu::TextureSamplerBinding seen[] = {depth, noise, frame.shadowMap, frame.weatherMaps};
    for (const Drawn& d : drawn) {
        pass.pushUniforms(kVertex, 1, d.u);
        pass.pushUniforms(kFragment, 1, d.u);
        pass.bindPipeline(m_burstPipeline);
        pass.bindSamplers(kFragment, 0, seen);
        pass.draw(36);
        ++stats.waterBursts;
        if (d.drops > 0) {
            pass.bindPipeline(m_dropPipeline);
            pass.bindSampler(kVertex, 0, noise);
            pass.bindSampler(kFragment, 0, depth);
            pass.draw(4, d.drops);
            stats.waterBurstDrops += d.drops;
        }
    }
    pass.end();
    return image;
}

} // namespace quench::render::detail
