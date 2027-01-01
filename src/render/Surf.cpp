#include "Surf.h"

#include <quench/core/Log.h>

#include <render_frame_shaders.h>
#include <render_surf_shaders.h>

#include <glm/gtc/matrix_access.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace quench::render::detail {
namespace {

constexpr ShaderStage kVertex = ShaderStage::Vertex;
constexpr ShaderStage kFragment = ShaderStage::Fragment;
constexpr float kGravity = 9.81f;
constexpr std::uint32_t kNoiseSize = 64;
constexpr gpu::TextureFormat kSumFormat = gpu::TextureFormat::Rgba16Float;
// The drag of the sheet's water and of its mist (1/s), and how long the mist is seen (s). Estimates.
constexpr float kSheetDrag = 0.42f;
constexpr float kMistDrag = 2.4f;
constexpr float kMistLife = 3.4f;
// How far the sheet fans out at its ends, as a share of its speed.
constexpr float kFan = 0.22f;

struct Detail {
    std::uint32_t bursts;    // drawn in a frame
    float looks, into, mist; // of a line of sight for the sheet's front, from there into it and into the mist, at most
    float most, drops;       // of one burst and of a frame
    float puffs;             // of one burst
};

constexpr float kDeep = 7.0f; // how deep the body of a burst is for the light, on the mean

Detail detailOf(Water quality) {
    switch (quality) {
    case Water::Low: return {16, 5.0f, 4.0f, 2.0f, 3000.0f, 20000.0f, 3000.0f};
    case Water::High: return {48, 8.0f, 6.0f, 3.0f, 50000.0f, 300000.0f, 15000.0f};
    default: return {32, 6.0f, 5.0f, 2.0f, 20000.0f, 120000.0f, 8000.0f};
    }
}

// How far a second's speed has gone after t seconds (s), and how far water has fallen (m).
glm::vec2 flightOf(float drag, float t) {
    const float flown = (1.0f - std::exp(-drag * t)) / drag;
    return {flown, kGravity / drag * std::max(t - flown, 0.0f)};
}

// A number in 0..1 for each place of a grid.
float hash(int x, int y, int z, int seed) {
    std::uint32_t h = std::uint32_t(x) * 0x8da6b343u ^ std::uint32_t(y) * 0xd8163841u ^ std::uint32_t(z) * 0xcb1ab31fu ^
                      std::uint32_t(seed) * 0x9e3779b9u;
    h = (h ^ (h >> 15)) * 0x2c1b3c6du;
    h = (h ^ (h >> 12)) * 0x297a2d39u;
    return float((h ^ (h >> 15)) & 0xffffffu) / float(0x1000000);
}

float squared(glm::vec3 v) { return glm::dot(v, v); }

// What the cells of a field hold, `count` a side: a point in each of them, or a slope.
struct Cells {
    int count;
    std::vector<glm::vec3> held;

    Cells(int count_, int seed) : count(count_) {
        held.reserve(std::size_t(count) * std::size_t(count) * std::size_t(count));
        for (int z = 0; z < count; ++z)
            for (int y = 0; y < count; ++y)
                for (int x = 0; x < count; ++x)
                    held.emplace_back(hash(x, y, z, seed), hash(y, z, x, seed + 7), hash(z, x, y, seed + 13));
    }
    // The cell `by` (each -1, 0 or 1) beside `cell`. The last ones lie beside the first.
    const glm::vec3& beside(glm::ivec3 cell, glm::ivec3 by) const {
        const auto wrap = [&](int i) { return i < 0 ? i + count : i >= count ? i - count : i; };
        return held[std::size_t((wrap(cell.z + by.z) * count + wrap(cell.y + by.y)) * count + wrap(cell.x + by.x))];
    }

    // 1 at the points, 0 a cell away from the nearest: round tops with sharp seams between them.
    float billow(glm::vec3 p) const {
        p = (p + 2.0f) * float(count); // positive, for the remainders
        const glm::ivec3 whole(p), c = whole % count;
        const glm::vec3 f = p - glm::vec3(whole), low = f * f, high = (1.0f - f) * (1.0f - f);
        float best = squared(held[std::size_t((c.z * count + c.y) * count + c.x)] - f);
        // A neighbour that begins farther off than the nearest point so far has none that is nearer.
        for (int k = -1; k <= 1; ++k) {
            const float z = k < 0 ? low.z : k > 0 ? high.z : 0.0f;
            if (z >= best) continue;
            for (int j = -1; j <= 1; ++j) {
                const float y = z + (j < 0 ? low.y : j > 0 ? high.y : 0.0f);
                if (y >= best) continue;
                for (int i = -1; i <= 1; ++i) {
                    if (y + (i < 0 ? low.x : i > 0 ? high.x : 0.0f) >= best) continue;
                    best = std::min(best, squared(glm::vec3(i, j, k) + beside(c, {i, j, k}) - f));
                }
            }
        }
        return 1.0f - std::min(best, 1.0f);
    }

    // Smooth waves of about a cell, between -0.5 and 0.5.
    float waves(glm::vec3 p) const {
        p = (p + 2.0f) * float(count);
        const glm::ivec3 whole(p), c = whole % count;
        const glm::vec3 f = p - glm::vec3(whole), u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
        float sum = 0.0f;
        for (int k = 0; k < 8; ++k) {
            const glm::ivec3 o(k & 1, (k >> 1) & 1, k >> 2);
            const glm::vec3 g = beside(c, o) - 0.5f;
            const glm::vec3 s = glm::mix(1.0f - u, u, glm::vec3(o));
            sum += s.x * s.y * s.z * glm::dot(g, f - glm::vec3(o));
        }
        return sum;
    }
};

// Clumps of drops, eight by four of kClump texels a side. Red: how much white water stands there, a quarter of it, 1/3 on
// the mean of a clump's circle. Green: how far that stands towards the eye, from -1 to 1 of the clump's radius.
constexpr std::uint32_t kClump = 128, kAcross = 8, kDown = 4, kClumpLevels = 6;

std::vector<std::uint8_t> clumpsOfDrops() {
    constexpr int n = int(kClump), wide = int(kClump * kAcross);
    int count = 0;
    const auto any = [&] { return hash(count++, 3, 5, 77); }; // 0..1
    std::vector<std::uint8_t> sheet(std::size_t(wide) * n * kDown * 2);
    std::vector<float> water(std::size_t(n) * n), nearer(std::size_t(n) * n);
    for (int clump = 0; clump < int(kAcross * kDown); ++clump) {
        std::fill(water.begin(), water.end(), 0.0f);
        std::fill(nearer.begin(), nearer.end(), 0.0f);
        // Most of them hang along a strand, a short bent one, as water tears. The rest lie strewn about it.
        const float heads = 6.2831853f * any(), bends = 2.6f * (any() - 0.5f), reach = glm::mix(0.45f, 0.85f, any());
        const glm::vec2 middle = 0.35f * glm::vec2(any() - 0.5f, any() - 0.5f);
        const auto strand = [&](float t) { // t from -1 to 1
            const float turn = heads + bends * t;
            return glm::vec3(middle + reach * t * glm::vec2(std::cos(turn), std::sin(turn)), 0.35f * std::sin(3.0f * t + heads));
        };
        const int drops = 44 + int(40.0f * any());
        for (int d = 0; d < drops; ++d) {
            // The finer they are the more there are of them. Some are drawn out, as they come off a thread.
            const float r = std::min(0.022f * std::pow(std::max(any(), 1e-3f), -0.66f), 0.12f);
            const float off = d % 4 == 0 ? 0.95f : 0.20f;
            glm::vec3 at = (d % 4 == 0 ? glm::vec3(0.0f) : strand(2.0f * any() - 1.0f)) +
                           off * glm::vec3(any() + any() - 1.0f, any() + any() - 1.0f, any() + any() - 1.0f);
            const float out = glm::length(glm::vec2(at)), most = 0.96f - 1.3f * r;
            if (out > most) at *= most / out;
            const float lies = 6.2831853f * any(), slim = glm::mix(0.55f, 1.0f, any());
            const glm::vec2 along(std::cos(lies), std::sin(lies));
            const float wide_ = 1.3f * r / slim;
            const auto first = [&](float v) { return std::clamp(int((v - wide_ + 1.0f) * 0.5f * float(n)), 0, n); };
            const auto last = [&](float v) { return std::clamp(int((v + wide_ + 1.0f) * 0.5f * float(n)) + 1, 0, n); };
            for (int y = first(at.y); y < last(at.y); ++y)
                for (int x = first(at.x); x < last(at.x); ++x) {
                    const glm::vec2 p = (glm::vec2(x, y) + 0.5f) * (2.0f / float(n)) - 1.0f - glm::vec2(at);
                    const glm::vec2 q(glm::dot(p, along) * slim, (p.y * along.x - p.x * along.y) / slim);
                    const float inside = 1.0f - glm::dot(q, q) / (1.69f * r * r);
                    if (inside <= 0.0f) continue;
                    const float w = inside * inside * (0.5f + 2.5f * r);
                    water[std::size_t(y) * n + x] += w;
                    nearer[std::size_t(y) * n + x] += w * (at.z + 0.8f * r * std::sqrt(inside));
                }
        }
        float all = 0.0f;
        for (const float w : water) all += w;
        const float per = float(n) * float(n) * 0.7854f / 3.0f / std::max(all, 1.0f);
        const int left = clump % int(kAcross) * n, top = clump / int(kAcross) * n;
        const auto byte = [](float v) { return std::uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const float w = water[std::size_t(y) * n + x];
                std::uint8_t* out = &sheet[(std::size_t(top + y) * wide + left + x) * 2];
                out[0] = byte(0.25f * w * per);
                out[1] = byte(0.5f + 0.5f * (w > 1e-3f ? nearer[std::size_t(y) * n + x] / w : 0.0f));
            }
    }
    return sheet;
}

} // namespace

// The two fields of the noise, which repeat after kNoiseSize texels. Red: billows, cells with round tops and sharp
// seams at three scales (4, 8 and 16 cells a side): the clumps of thrown water. Green: a grain with no scale of its
// own, from 4 to 32 waves a side. Both are spread as a normal distribution with a deviation of a sixth around one half.
// All of it takes a tenth of a second of one thread, so it is made in steps of about a millisecond
// (SurfRenderer::prepare).
struct SurfRenderer::Noise {
    static constexpr int kSide = int(kNoiseSize), kRowsPerStep = 48, kBins = 1 << 14;
    static constexpr std::size_t kTexels = std::size_t(kSide) * std::size_t(kSide) * std::size_t(kSide);
    // Every value of the fields lies between these.
    static constexpr glm::vec2 kLeast{0.0f, -1.5f}, kMost{1.0f, 1.5f};

    const std::array<Cells, 3> points{Cells(4, 4), Cells(8, 8), Cells(16, 16)};
    const std::array<Cells, 5> slopes{Cells(5, 106), Cells(4, 105), Cells(8, 109), Cells(16, 117), Cells(32, 133)};
    std::vector<float> level = std::vector<float>(2 * kTexels); // of the mip level that is made next
    std::array<std::vector<std::uint32_t>, 2> bins{std::vector<std::uint32_t>(kBins),
                                                   std::vector<std::uint32_t>(kBins)};
    std::vector<std::uint8_t> texels; // the levels that are finished, one behind the other
    int row = 0;                      // of the first level
    std::uint32_t side = kNoiseSize;  // of `level`; 0: all levels are finished
    bool ranked = false;

    // One more piece of the work. False when there is none left.
    bool step() {
        if (side == 0) return false;
        if (row < kSide * kSide) {
            for (const int end = std::min(row + kRowsPerStep, kSide * kSide); row < end; ++row)
                fill(row % kSide, row / kSide);
        } else if (!ranked) {
            rank();
            ranked = true;
        } else {
            finishLevel();
        }
        return true;
    }

private:
    static float binOf(float value, std::size_t field) {
        return std::clamp((value - kLeast[int(field)]) / (kMost[int(field)] - kLeast[int(field)]), 0.0f, 0.999999f) *
               float(kBins);
    }

    void fill(int y, int z) {
        float* put = level.data() + 2 * (std::size_t(z) * kSide + std::size_t(y)) * kSide;
        for (int x = 0; x < kSide; ++x) {
            const glm::vec3 at = (glm::vec3(x, y, z) + 0.5f) / float(kSide);
            const glm::vec3 p =
                at + 0.16f * glm::vec3(slopes[0].waves(at), slopes[0].waves(at + 0.37f), slopes[0].waves(at + 0.71f));
            put[0] = 0.56f * points[0].billow(p) + 0.29f * points[1].billow(p) + 0.15f * points[2].billow(p);
            put[1] = slopes[1].waves(p) + 0.75f * slopes[2].waves(p) + 0.60f * slopes[3].waves(at) +
                     0.50f * slopes[4].waves(at);
            for (std::size_t field = 0; field < 2; ++field) ++bins[field][std::size_t(binOf(*put++, field))];
        }
    }

    // Each value by the share of all that lies below it, so that both fields are spread alike.
    void rank() {
        for (std::size_t field = 0; field < 2; ++field) {
            std::vector<float> spread(std::size_t(kBins) + 1);
            std::size_t below = 0;
            for (int i = 0; i <= kBins; ++i) {
                // Deviations from the mean below which this share lies (Abramowitz and Stegun 26.2.22).
                const float share =
                    std::clamp(float(below) / float(kTexels), 0.5f / float(kTexels), 1.0f - 0.5f / float(kTexels));
                const float t = std::sqrt(-2.0f * std::log(std::min(share, 1.0f - share)));
                const float away = t - (2.30753f + 0.27061f * t) / (1.0f + (0.99229f + 0.04481f * t) * t);
                spread[std::size_t(i)] = std::clamp(0.5f + (share < 0.5f ? -away : away) / 6.0f, 0.0f, 1.0f);
                if (i < kBins) below += bins[field][std::size_t(i)];
            }
            for (std::size_t i = field; i < level.size(); i += 2) {
                const float bin = binOf(level[i], field);
                const auto k = std::size_t(bin);
                level[i] = glm::mix(spread[k], spread[k + 1], bin - float(k));
            }
        }
    }

    // Puts the level away and makes the next one: the means of eight texels, spread again as widely as the first. So
    // from afar the water is as rough as close by, only the details finer than a pixel are gone from it.
    void finishLevel() {
        for (const float value : level) texels.push_back(std::uint8_t(value * 255.0f + 0.5f));
        const std::uint32_t half = side / 2;
        std::vector<float> next(std::size_t(half) * half * half * 2, 0.0f);
        for (std::uint32_t z = 0; z < 2 * half; ++z)
            for (std::uint32_t y = 0; y < 2 * half; ++y)
                for (std::uint32_t x = 0; x < 2 * half; ++x)
                    for (std::size_t c = 0; c < 2; ++c)
                        next[((std::size_t(z / 2) * half + y / 2) * half + x / 2) * 2 + c] +=
                            0.125f * level[((std::size_t(z) * side + y) * side + x) * 2 + c];
        const std::size_t left = next.size() / 2;
        for (std::size_t c = 0; c < 2 && left > 1; ++c) {
            double mean = 0.0, square = 0.0;
            for (std::size_t i = 0; i < left; ++i) mean += double(next[2 * i + c]);
            mean /= double(left);
            for (std::size_t i = 0; i < left; ++i)
                square += (double(next[2 * i + c]) - mean) * (double(next[2 * i + c]) - mean);
            const float wider = float(1.0 / (6.0 * std::max(std::sqrt(square / double(left)), 1e-4)));
            for (std::size_t i = 0; i < left; ++i)
                next[2 * i + c] = std::clamp(0.5f + (next[2 * i + c] - float(mean)) * wider, 0.0f, 1.0f);
        }
        level = std::move(next);
        side = half;
    }
};

SurfRenderer::SurfRenderer() = default;
SurfRenderer::~SurfRenderer() = default;
SurfRenderer::SurfRenderer(SurfRenderer&&) noexcept = default;
SurfRenderer& SurfRenderer::operator=(SurfRenderer&&) noexcept = default;

float SurfRenderer::lifeOf(const WaterBurst& burst) {
    return std::max(2.5f * burst.speed / kGravity + 1.0f, burst.speed > 4.0f ? kMistLife : 0.0f);
}

bool SurfRenderer::init(gpu::Device& device, gpu::TextureFormat hdrFormat, std::uint32_t& pipelines) {
    m_device = &device;
    const auto& set = shaders::render_surf;
    gpu::BlendState over = gpu::BlendState::premultiplied();
    over.writeMask = gpu::ColorWrite::R | gpu::ColorWrite::G | gpu::ColorWrite::B;
    const gpu::ColorTargetDesc target{hdrFormat, over};
    const gpu::BlendState add{true,
                              gpu::BlendFactor::One,
                              gpu::BlendFactor::One,
                              gpu::BlendOp::Add,
                              gpu::BlendFactor::One,
                              gpu::BlendFactor::One,
                              gpu::BlendOp::Add};
    // The amount of water adds up, in all else a burst covers those behind it.
    const gpu::BlendState cover = gpu::BlendState::premultiplied();
    const gpu::ColorTargetDesc sums[] = {{kSumFormat, add}, {kSumFormat, cover}, {kSumFormat, cover}, {kSumFormat, cover}};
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
    Result<gpu::Sampler> clamp = device.createSampler({.addressU = gpu::AddressMode::ClampToEdge,
                                                       .addressV = gpu::AddressMode::ClampToEdge,
                                                       .addressW = gpu::AddressMode::ClampToEdge,
                                                       .name = "render surf sums"});
    if (!sampler || !clamp ||
        !device.supportsFormat(gpu::TextureFormat::Rg8Unorm, gpu::TextureType::Texture3D, gpu::TextureUsage::Sampled) ||
        !make(m_sumPipeline, {.vertexShader = set.find("surf_burst_vs"),
                              .fragmentShader = set.find("surf_sum_fs"),
                              .rasterizer = {.cull = gpu::CullMode::Front}, // its far faces
                              .colorTargets = sums,
                              .name = "render surf sums"}) ||
        !make(m_shadePipeline, {.vertexShader = shaders::render_frame.find("fullscreen_vs"),
                                .fragmentShader = set.find("surf_shade_fs"),
                                .colorTargets = {&target, 1},
                                .name = "render surf shade"}) ||
        !make(m_dropPipeline, {.vertexShader = set.find("surf_drop_vs"),
                               .fragmentShader = set.find("surf_drop_fs"),
                               .colorTargets = {sums, 1},
                               .name = "render surf drops"})) {
        m_sumPipeline = {};
        log::warning("render", "blows throw up no water (logged)");
        return false;
    }
    m_sampler = std::move(*sampler);
    m_clamp = std::move(*clamp);
    return true;
}

void SurfRenderer::prepare(gpu::CommandBuffer& commands) {
    if (!ready() || m_noise || m_noiseFailed) return;
    if (!m_making) m_making = std::make_unique<Noise>();
    if (!m_making->step()) upload(commands);
}

// Water that flies before the noise is finished has the rest of it made at once.
bool SurfRenderer::makeNoise(gpu::CommandBuffer& commands) {
    if (m_noise) return true;
    if (m_noiseFailed) return false;
    if (!m_making) m_making = std::make_unique<Noise>();
    while (m_making->step()) {}
    return upload(commands);
}

bool SurfRenderer::upload(gpu::CommandBuffer& commands) {
    constexpr std::uint32_t n = kNoiseSize, levels = 7;
    static_assert(n >> (levels - 1) == 1);
    const std::unique_ptr<Noise> made = std::move(m_making);
    const std::size_t bytes = made->texels.size();
    Result<gpu::Texture> noise = m_device->createTexture({.type = gpu::TextureType::Texture3D,
                                                          .format = gpu::TextureFormat::Rg8Unorm,
                                                          .usage = gpu::TextureUsage::Sampled,
                                                          .width = n,
                                                          .height = n,
                                                          .layers = n,
                                                          .mipLevels = levels,
                                                          .name = "render surf noise"});
    Result<gpu::TransferBuffer> transfer =
        m_device->createTransferBuffer({.size = std::uint32_t(bytes), .name = "render surf noise"});
    if (!noise || !transfer) {
        log::error("render", "the surf's noise: {}; blows throw up no water", noise ? transfer.error() : noise.error());
        m_noiseFailed = true;
        return false;
    }
    const std::span<std::byte> mapped = transfer->map();
    if (mapped.size() < bytes) {
        m_noiseFailed = true;
        return false;
    }
    std::memcpy(mapped.data(), made->texels.data(), bytes);
    transfer->unmap();
    gpu::CopyPass copy = commands.beginCopyPass();
    if (!copy) return false;
    std::uint32_t from = 0;
    for (std::uint32_t level = 0, m = n; level < levels; ++level, m /= 2)
        for (std::uint32_t z = 0; z < m; ++z, from += m * m * 2)
            copy.upload(*transfer, from, {.texture = *noise, .mipLevel = level, .z = z, .width = m, .height = m});
    copy.end();
    m_noise = std::move(*noise);
    return true;
}

bool SurfRenderer::makeClumps(gpu::CommandBuffer& commands) {
    if (m_clumps) return true;
    if (m_noiseFailed) return false;
    constexpr std::uint32_t w = kClump * kAcross, h = kClump * kDown;
    std::size_t bytes = 0;
    for (std::uint32_t level = 0; level < kClumpLevels; ++level) bytes += std::size_t(w >> level) * (h >> level) * 2;
    Result<gpu::Texture> sheet = m_device->createTexture({.format = gpu::TextureFormat::Rg8Unorm,
                                                          .usage = gpu::TextureUsage::Sampled,
                                                          .width = w,
                                                          .height = h,
                                                          .mipLevels = kClumpLevels,
                                                          .name = "render surf clumps"});
    Result<gpu::TransferBuffer> transfer =
        m_device->createTransferBuffer({.size = std::uint32_t(bytes), .name = "render surf clumps"});
    const std::span<std::byte> mapped = sheet && transfer ? transfer->map() : std::span<std::byte>{};
    if (mapped.size() < bytes) {
        log::error("render", "the surf's drops: no room for their sheet; blows throw up no water");
        m_noiseFailed = true;
        return false;
    }
    std::vector<std::uint8_t> texels = clumpsOfDrops();
    std::size_t put = 0;
    for (std::uint32_t level = 0; level < kClumpLevels; ++level) {
        std::memcpy(mapped.data() + put, texels.data(), texels.size());
        put += texels.size();
        const std::size_t wide = w >> level, half = wide / 2, high = (h >> level) / 2;
        std::vector<std::uint8_t> next(half * high * 2);
        for (std::size_t y = 0; y < high; ++y)
            for (std::size_t x = 0; x < half; ++x)
                for (std::size_t c = 0; c < 2; ++c) {
                    const std::size_t at = (2 * y * wide + 2 * x) * 2 + c;
                    next[(y * half + x) * 2 + c] = std::uint8_t(
                        (texels[at] + texels[at + 2] + texels[at + wide * 2] + texels[at + wide * 2 + 2] + 2) / 4);
                }
        texels = std::move(next);
    }
    transfer->unmap();
    gpu::CopyPass copy = commands.beginCopyPass();
    if (!copy) return false;
    std::uint32_t from = 0;
    for (std::uint32_t level = 0; level < kClumpLevels; ++level) {
        copy.upload(*transfer, from, {.texture = *sheet, .mipLevel = level, .width = w >> level, .height = h >> level});
        from += (w >> level) * (h >> level) * 2;
    }
    copy.end();
    m_clumps = std::move(*sheet);
    return true;
}

gpu::TextureRef SurfRenderer::draw(gpu::CommandBuffer& commands, const Frame& frame, std::span<const WaterBurst> bursts,
                                   const shader::FrameUniforms& fu, RenderStats& stats) {
    gpu::TextureRef image = frame.image;
    if (!ready() || bursts.empty() || !frame.depth || !frame.pointClamp || !image || frame.strength <= 0.0f)
        return image;
    const Detail detail = detailOf(frame.quality);
    const std::uint32_t w = image.desc.width, h = image.desc.height;
    const glm::uvec2 half_((w + 1) / 2, (h + 1) / 2);
    const float focal = frame.proj[1][1] * float(h) * 0.5f; // pixels

    struct Drawn {
        shader::SurfUniforms u;
        float away, big;    // m, pixels
        glm::vec2 from, to; // what it covers of the image (pixels)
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
        const float mist = glm::smoothstep(7.0f, 15.0f, fast);
        const float climbs = std::atan2(rise, glm::dot(glm::vec2(burst.way.x, burst.way.z), out));
        const float spread = std::clamp(burst.spread, 0.08f, 0.7f);
        // At the water it is as wide as the water that it takes along.
        const float under = std::clamp((0.10f + 0.9f * perMetre) / 0.42f, 0.25f, 1.8f);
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

        u.sums = glm::vec4(float(half_.x), float(half_.y), 1.0f / float(half_.x), 1.0f / float(half_.y));
        // The lobes are some a third of the sheet's height wide.
        u.sea = glm::vec4(frame.absorption, std::clamp(0.71f * 2.0f * kGravity / (fast * fast), 0.045f, 0.75f));

        // It tears while it falls: its life is the time that the top of its lobes is in the air.
        const float life = std::clamp(2.0f * 0.85f * fast * std::max(std::sin(climbs), 0.3f) / kGravity, 0.45f, 4.5f);
        u.fan = glm::vec4(climbs, spread, life, under);

        // The box: the fan that the sheet fills by now, and that of its mist.
        const glm::vec2 f = flightOf(kSheetDrag, age) + glm::vec2(under / fast, 0.0f);
        const glm::vec3 from = -under * glm::vec3(0.0f, std::sin(climbs), std::cos(climbs));
        glm::vec3 low(1e9f), high(-1e9f);
        const auto add = [&](glm::vec3 blown, float reach, float fallen, float wide, float along_) {
            for (int i = -2; i <= 2; ++i) {
                const float at = climbs + 0.5f * float(i) * wide;
                const glm::vec3 tip =
                    from + blown + glm::vec3(leanAlong * reach, std::sin(at) * reach - fallen, std::cos(at) * reach);
                const glm::vec3 around(along_, 0.15f, 0.15f);
                low = glm::min(low, tip - around);
                high = glm::max(high, tip + around);
            }
            low = glm::min(low, from + blown - glm::vec3(along_, 0.0f, 0.15f));
            high = glm::max(high, from + blown + glm::vec3(along_, 0.1f, 0.15f));
        };
        const float reach_ = 1.15f * fast * f.x, top = reach_ - f.y;
        if (top > -0.3f)
            add(wind * (0.35f * std::max(age - f.x, 0.0f)), reach_, f.y, 1.6f * spread, 1.1f * (half + kFan * reach_));
        if (mist > 0.0f && age < kMistLife) {
            const float flown = flightOf(kMistDrag, age).x + under / fast, far = 1.5f * fast * flown;
            add(wind * (age - flown), far, 0.35f * age, 2.1f * spread, 1.3f * (half + kFan * far));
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
        d.from = glm::vec2(1e9f);
        d.to = glm::vec2(-1e9f);
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 q(i & 1 ? high.x : low.x, i & 2 ? high.y : low.y, i & 4 ? high.z : low.z);
            const glm::vec4 clip =
                frame.viewProjStable *
                glm::vec4(burst.position + glm::vec3(along.x * q.x + out.x * q.z, q.y, along.y * q.x + out.y * q.z),
                          1.0f);
            if (clip.w < frame.nearPlane) { // it reaches behind the eye
                d.from = glm::vec2(0.0f);
                d.to = glm::vec2(float(w), float(h));
                break;
            }
            const glm::vec2 at = (glm::vec2(clip.x, -clip.y) / clip.w * 0.5f + 0.5f) * glm::vec2(float(w), float(h));
            d.from = glm::min(d.from, at);
            d.to = glm::max(d.to, at);
        }
        // Fewer looks at what is only some pixels big, and no clumps that no texel shows.
        const float much = glm::smoothstep(10.0f, 120.0f, d.big);
        u.low = glm::vec4(low, std::round(glm::mix(5.0f, detail.looks, much)));
        u.view.z = std::round(glm::mix(2.0f, detail.mist, much));
        u.high = glm::vec4(high, std::round(glm::mix(4.0f, detail.into, much)));
        // Clumps of a hand's width in a slop, of half a metre and more in a big sheet.
        const float clump = std::clamp(0.21f * fast * fast / (2.0f * kGravity), 0.18f, 1.2f);
        u.look = glm::vec4(frame.white, clump, 0.0f, 0.0f);
        const float texel = 2.0f * std::max(d.away - radius, 1.0f) / focal;
        u.view.w = texel < 0.4f * clump ? texel : 0.0f;
        // Its water, drop by drop: as many as pixels that it will cover need, and as wide as to cover them some times over.
        const float stood = fast * flightOf(kSheetDrag, 0.5f * life).x;
        const float covers = (2.0f * half + 2.0f * kFan * stood) * std::max(1.3f * stood * std::max(std::sin(climbs), 0.4f), 0.3f);
        const float metre = focal / std::max(d.away, 1.0f);
        u.net.x = glm::clamp(0.20f * covers * metre * metre, 200.0f, detail.most);
        u.net.w = covers;
        u.field = u.target;
        // The cells of its net: some to the height of the sheet.
        u.look.w = std::clamp(0.30f * stood, 0.25f, 1.1f);
        drawn.push_back(d);
    }
    if (drawn.empty() || !makeNoise(commands) || !makeClumps(commands)) return image;
    // The biggest on the screen first when there are too many, then from the far ones to the near ones.
    if (drawn.size() > detail.bursts) {
        std::partial_sort(drawn.begin(), drawn.begin() + detail.bursts, drawn.end(),
                          [](const Drawn& a, const Drawn& b) { return a.big > b.big; });
        drawn.resize(detail.bursts);
    }
    std::sort(drawn.begin(), drawn.end(), [](const Drawn& a, const Drawn& b) { return a.away > b.away; });
    float all = 0.0f;
    for (const Drawn& d : drawn) all += d.u.net.x;
    const float share = std::min(detail.drops / all, 1.0f);
    for (Drawn& d : drawn) {
        // Too many for a frame: fewer of all.
        d.u.net.x = std::max(std::floor(d.u.net.x * share), 64.0f);
        d.u.look.z = drawn.back().away;
    }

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
    for (std::size_t i = 0; i < m_sums.size(); ++i) {
        gpu::Texture& sum = m_sums[i];
        if (sum && sum.desc().width == half_.x && sum.desc().height == half_.y) continue;
        sum = {};
        Result<gpu::Texture> made =
            m_device->createTexture({.format = kSumFormat,
                                     .usage = gpu::TextureUsage::ColorTarget | gpu::TextureUsage::Sampled,
                                     .width = half_.x,
                                     .height = half_.y,
                                     .name = "render surf sums"});
        if (!made) {
            log::error("render", "surf sums {} x {}: {}; no bursts", half_.x, half_.y, made.error());
            m_sums = {};
            return image;
        }
        sum = std::move(*made);
    }
    if (!m_field || m_field.desc().width != w || m_field.desc().height != h) {
        m_field = {};
        Result<gpu::Texture> made =
            m_device->createTexture({.format = kSumFormat,
                                     .usage = gpu::TextureUsage::ColorTarget | gpu::TextureUsage::Sampled,
                                     .width = w,
                                     .height = h,
                                     .name = "render surf drops"});
        if (!made) {
            log::error("render", "surf drops {} x {}: {}; no bursts", w, h, made.error());
            return image;
        }
        m_field = std::move(*made);
    }
    // Only what the bursts cover of the image, and a texel of the sums around it.
    glm::vec2 from(1e9f), to(-1e9f);
    for (const Drawn& d : drawn) {
        from = glm::min(from, d.from);
        to = glm::max(to, d.to);
    }
    const glm::ivec2 low = glm::clamp(glm::ivec2(glm::floor((from - 4.0f) * 0.5f)), glm::ivec2(0), glm::ivec2(half_));
    const glm::ivec2 high = glm::clamp(glm::ivec2(glm::ceil((to + 4.0f) * 0.5f)), low, glm::ivec2(half_));
    const glm::ivec2 size = high - low;
    if (size.x <= 0 || size.y <= 0) return image;
    const gpu::TextureSamplerBinding noise{m_noise, m_sampler}, depth{*frame.depth, *frame.pointClamp};

    const gpu::Color none{0.0f, 0.0f, 0.0f, 0.0f};
    const gpu::ColorTarget sums{.texture = m_sums[0], .clear = none, .cycle = true};
    if (gpu::RenderPass pass = commands.beginRenderPass(sums)) {
        pass.pushUniforms(kVertex, 0, fu);
        pass.pushUniforms(kFragment, 0, fu);
        const gpu::TextureSamplerBinding read[] = {depth, {m_clumps, m_clamp}};
        pass.bindPipeline(m_dropPipeline);
        pass.bindSamplers(kVertex, 0, std::span(&noise, 1));
        pass.bindSamplers(kFragment, 0, read);
        for (const Drawn& d : drawn) {
            shader::SurfUniforms u = d.u;
            const float metre = 0.5f * focal / std::max(d.away, 1.0f);
            u.net.x = std::floor(glm::clamp(0.5f * u.net.w * metre * metre, 200.0f, detail.puffs));
            u.net.y = std::max(0.15f, 1.2f / metre);
            u.net.z = kDeep * 3.0f * u.net.w / (u.net.x * 3.14159f);
            u.field = {1.0f, 0.0f, u.sums.z, u.sums.w};
            u.view.y = 0.5f * focal;
            pass.pushUniforms(kVertex, 1, u);
            pass.pushUniforms(kFragment, 1, u);
            pass.draw(3, std::uint32_t(u.net.x));
            ++stats.waterBursts;
        }
        pass.end();
    } else {
        return image;
    }
    if (gpu::RenderPass pass =
            commands.beginRenderPass(gpu::ColorTarget{.texture = m_field, .clear = none, .cycle = true})) {
        pass.pushUniforms(kVertex, 0, fu);
        pass.pushUniforms(kFragment, 0, fu);
        pass.bindPipeline(m_dropPipeline);
        pass.bindSamplers(kVertex, 0, std::span(&noise, 1));
        const gpu::TextureSamplerBinding read[] = {depth, {m_clumps, m_clamp}};
        pass.bindSamplers(kFragment, 0, read);
        for (const Drawn& d : drawn) {
            shader::SurfUniforms u = d.u;
            u.net.y = 0.075f;
            u.field.x = 0.0f;
            pass.pushUniforms(kVertex, 1, u);
            pass.pushUniforms(kFragment, 1, u);
            pass.draw(3, std::uint32_t(u.net.x));
        }
        pass.end();
    } else {
        return image;
    }
    gpu::RenderPass pass = commands.beginRenderPass(gpu::ColorTarget{.texture = image, .load = gpu::LoadOp::Load});
    if (!pass) return image;
    pass.pushUniforms(kVertex, 0, fu);
    pass.pushUniforms(kFragment, 0, fu);
    {
        const gpu::TextureSamplerBinding seen[] = {depth,
                                                   noise,
                                                   {m_sums[0], m_clamp},
                                                   {m_sums[1], m_clamp},
                                                   {m_sums[2], m_clamp},
                                                   {m_sums[3], m_clamp},
                                                   frame.shadowMap,
                                                   frame.weatherMaps,
                                                   {m_field, m_clamp}};
        pass.bindPipeline(m_shadePipeline);
        pass.pushUniforms(kFragment, 1, drawn.front().u); // what all of them share
        pass.bindSamplers(kFragment, 0, seen);
        const glm::ivec2 corner = low * 2, rest = glm::ivec2(int(w), int(h)) - corner;
        pass.setScissor({corner.x, corner.y, std::min(size.x * 2, rest.x), std::min(size.y * 2, rest.y)});
        pass.draw(3);
    }
    pass.end();
    return image;
}

} // namespace quench::render::detail
