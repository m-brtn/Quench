#include "Surf.h"

#include <quench/core/Log.h>

#include <render_frame_shaders.h>
#include <render_surf_shaders.h>

#include <glm/gtc/matrix_access.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <future>
#include <numeric>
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
    std::uint32_t bursts; // drawn in a frame
    float looks, into, mist; // of a line of sight for the sheet's front, from there into it and into the mist, at most
    float sheets, drops;     // nets behind one another at most, drops to a knot
    float knots;             // of all nets in a frame
};

Detail detailOf(Water quality) {
    switch (quality) {
    case Water::Low: return {16, 5.0f, 4.0f, 2.0f, 3.0f, 4.0f, 5000.0f};
    case Water::High: return {48, 8.0f, 6.0f, 3.0f, 5.0f, 8.0f, 24000.0f};
    default: return {32, 6.0f, 5.0f, 2.0f, 4.0f, 6.0f, 12000.0f};
    }
}

// How far a second's speed has gone after t seconds (s), and how far water has fallen (m).
glm::vec2 flightOf(float drag, float t) {
    const float flown = (1.0f - std::exp(-drag * t)) / drag;
    return {flown, kGravity / drag * std::max(t - flown, 0.0f)};
}

// The two fields of the noise, which repeat after kNoiseSize texels. Red: billows, cells with round tops and sharp seams
// at three scales (4, 8 and 16 cells a side): the clumps of thrown water. Green: a grain with no scale of its own, from 4
// to 32 waves a side. Both are spread as a normal distribution with a deviation of a sixth around one half.
std::vector<float> noiseFields() {
    constexpr int n = int(kNoiseSize);
    const auto hash = [](int x, int y, int z, int seed) {
        std::uint32_t h = std::uint32_t(x) * 0x8da6b343u ^ std::uint32_t(y) * 0xd8163841u ^
                          std::uint32_t(z) * 0xcb1ab31fu ^ std::uint32_t(seed) * 0x9e3779b9u;
        h = (h ^ (h >> 15)) * 0x2c1b3c6du;
        h = (h ^ (h >> 12)) * 0x297a2d39u;
        return float((h ^ (h >> 15)) & 0xffffffu) / float(0x1000000);
    };
    // What a cell holds, made once: a point in it, or a slope.
    struct Cells {
        int count;
        std::vector<glm::vec3> held;
        const glm::vec3& at(int x, int y, int z) const {
            return held[std::size_t((z % count) * count + y % count) * std::size_t(count) + std::size_t(x % count)];
        }
    };
    const auto cellsOf = [&](int count, int seed) {
        Cells c{count, {}};
        c.held.reserve(std::size_t(count) * std::size_t(count) * std::size_t(count));
        for (int z = 0; z < count; ++z)
            for (int y = 0; y < count; ++y)
                for (int x = 0; x < count; ++x)
                    c.held.emplace_back(hash(x, y, z, seed), hash(y, z, x, seed + 7), hash(z, x, y, seed + 13));
        return c;
    };
    const std::array<Cells, 3> points{cellsOf(4, 4), cellsOf(8, 8), cellsOf(16, 16)};
    const std::array<Cells, 5> slopes{cellsOf(5, 106), cellsOf(4, 105), cellsOf(8, 109), cellsOf(16, 117), cellsOf(32, 133)};
    const auto billow = [](const Cells& cells, glm::vec3 p) {
        p = (p + 2.0f) * float(cells.count); // positive, for the remainders
        const glm::ivec3 c(p);
        float best = 1.0f;
        for (int k = -1; k <= 1; ++k)
            for (int j = -1; j <= 1; ++j)
                for (int i = -1; i <= 1; ++i) {
                    const glm::ivec3 q = c + glm::ivec3(i, j, k);
                    const glm::vec3 d = glm::vec3(q) + cells.at(q.x, q.y, q.z) - p;
                    best = std::min(best, glm::dot(d, d));
                }
        return 1.0f - best;
    };
    const auto smooth = [](const Cells& cells, glm::vec3 p) {
        p = (p + 2.0f) * float(cells.count);
        const glm::ivec3 c(p);
        const glm::vec3 f = p - glm::vec3(c), u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
        float sum = 0.0f;
        for (int k = 0; k < 8; ++k) {
            const glm::ivec3 o(k & 1, (k >> 1) & 1, k >> 2);
            const glm::vec3 g = cells.at(c.x + o.x, c.y + o.y, c.z + o.z) - 0.5f;
            const glm::vec3 s = glm::mix(1.0f - u, u, glm::vec3(o));
            sum += s.x * s.y * s.z * glm::dot(g, f - glm::vec3(o));
        }
        return sum;
    };
    std::vector<float> fields(std::size_t(n) * n * n * 2);
    std::size_t put = 0;
    for (int z = 0; z < n; ++z)
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const glm::vec3 at = (glm::vec3(x, y, z) + 0.5f) / float(n);
                const glm::vec3 p = at + 0.16f * glm::vec3(smooth(slopes[0], at), smooth(slopes[0], at + 0.37f),
                                                           smooth(slopes[0], at + 0.71f));
                fields[put++] = 0.56f * billow(points[0], p) + 0.29f * billow(points[1], p) + 0.15f * billow(points[2], p);
                fields[put++] = smooth(slopes[1], p) + 0.75f * smooth(slopes[2], p) + 0.60f * smooth(slopes[3], at) +
                                0.50f * smooth(slopes[4], at);
            }
    // Each by its rank, so that both are spread alike.
    const std::size_t texels = fields.size() / 2;
    std::vector<std::uint32_t> order(texels);
    for (std::size_t field = 0; field < 2; ++field) {
        std::iota(order.begin(), order.end(), 0u);
        std::sort(order.begin(), order.end(), [&](std::uint32_t i, std::uint32_t j) {
            return fields[2 * std::size_t(i) + field] < fields[2 * std::size_t(j) + field];
        });
        std::vector<float> ranked(texels);
        for (std::size_t i = 0; i < texels; ++i) {
            // Deviations from the mean below which this share lies (Abramowitz and Stegun 26.2.22).
            const float share = (float(i) + 0.5f) / float(texels), tail = std::min(share, 1.0f - share);
            const float t = std::sqrt(-2.0f * std::log(tail));
            const float away = t - (2.30753f + 0.27061f * t) / (1.0f + (0.99229f + 0.04481f * t) * t);
            ranked[order[i]] = std::clamp(0.5f + (share < 0.5f ? -away : away) / 6.0f, 0.0f, 1.0f);
        }
        for (std::size_t i = 0; i < texels; ++i) fields[2 * i + field] = ranked[i];
    }
    return fields;
}

// A sheet of torn water, kAcross by kDown pieces of kPiece texels a side: fingers that hang together with drops about
// them, and in the last row loose drops. Red: the field of their water, whose level line at 0.42 / 2.5 is its skin. Green:
// how far it stands towards the eye, from -1 to 1 of the piece's radius. Blue: whether there is any.
constexpr std::uint32_t kPiece = 128, kAcross = 8, kDown = 4, kPieceLevels = 5;

std::vector<std::uint8_t> tornPieces() {
    constexpr int n = int(kPiece), wide = int(kPiece * kAcross);
    std::uint32_t state = 0x2545f491u;
    const auto any = [&] { // 0..1
        state = state * 1664525u + 1013904223u;
        const std::uint32_t v = (state ^ (state >> 16)) * 0x45d9f3bu;
        return float((v ^ (v >> 16)) & 0xffffffu) / float(0x1000000);
    };
    const auto normal = [&] {
        const float r = std::sqrt(-2.0f * std::log(std::max(1.0f - any(), 1e-6f)));
        return r * std::cos(6.2831853f * any());
    };
    const auto about = [&](float far) {
        const float x = normal(), y = normal(), z = normal();
        return far * glm::vec3(x, y, z);
    };
    std::vector<std::uint8_t> sheet(std::size_t(wide) * n * kDown * 4);
    std::vector<glm::vec4> drops;
    std::vector<glm::vec3> along;
    std::vector<float> water(std::size_t(n) * n), nearer(std::size_t(n) * n);
    for (int piece = 0; piece < int(kAcross * kDown); ++piece) {
        const bool loose = piece >= int(kAcross * (kDown - 1));
        drops.clear();
        along.clear();
        const int fingers = loose ? 5 : 3 + int(3.0f * any());
        for (int f = 0; f < fingers; ++f) {
            glm::vec3 at = about(loose ? 0.22f : 0.10f);
            const float length = glm::mix(0.25f, 0.75f, any()), thick = glm::mix(0.040f, 0.080f, any()), lean = 0.5f * normal();
            const float bends = 1.2f * normal();
            float heading = 6.2831853f * any();
            for (float gone = 0.0f; gone < length;) {
                const float t = gone / length;
                const float r = std::max(thick * (1.0f - 0.65f * t) * (1.0f + 0.35f * std::sin(1.1f * gone / thick + 2.1f * float(f))), 0.016f);
                along.push_back(at);
                if (!loose) drops.emplace_back(at, r);
                const float step = 0.55f * r;
                heading += bends * 2.0f * step + 0.10f * normal();
                at += step * glm::vec3(std::cos(heading), std::sin(heading), lean);
                gone += step;
            }
            if (!loose && any() < 0.6f) drops.emplace_back(at + about(0.03f), thick * glm::mix(0.6f, 1.0f, any()));
        }
        const int lumps = loose ? 0 : 2 + int(3.0f * any());
        for (int l = 0; l < lumps; ++l) {
            const glm::vec3 middle = about(0.16f);
            const int parts = 3 + int(5.0f * any());
            for (int k = 0; k < parts; ++k) {
                const glm::vec3 at = middle + about(0.06f);
                drops.emplace_back(at, glm::mix(0.03f, 0.085f, any()));
            }
        }
        for (int d = 0; d < (loose ? 620 : 230); ++d) {
            const glm::vec3 from = along[std::min(std::size_t(any() * float(along.size())), along.size() - 1)];
            const float far = any();
            const glm::vec3 at = from + about(loose ? 0.04f + 0.26f * far * far : 0.05f + 0.30f * far * far);
            const float r = (loose ? 0.0085f : 0.0090f) * std::pow(std::max(1.0f - any(), 1e-4f), -1.0f / 1.5f);
            drops.emplace_back(at, std::min(r, loose ? 0.036f : 0.050f));
        }
        std::fill(water.begin(), water.end(), 0.0f);
        std::fill(nearer.begin(), nearer.end(), 0.0f);
        for (const glm::vec4& d : drops) {
            const float rim = std::max(1.75f * d.w, 2.6f / float(n)), much = std::min((1.75f * d.w / rim) * (1.75f * d.w / rim), 1.0f);
            if (glm::length(glm::vec2(d)) + rim > 0.97f) continue;
            const auto texel = [&](float v) { return std::clamp(int((v * 0.5f + 0.5f) * float(n)), 0, n - 1); };
            for (int y = texel(d.y - rim); y <= texel(d.y + rim); ++y)
                for (int x = texel(d.x - rim); x <= texel(d.x + rim); ++x) {
                    const glm::vec2 p = (glm::vec2(x, y) + 0.5f) * (2.0f / float(n)) - 1.0f - glm::vec2(d);
                    const float inside = 1.0f - glm::dot(p, p) / (rim * rim);
                    if (inside <= 0.0f) continue;
                    const float w = much * inside * inside;
                    water[std::size_t(y) * n + x] += w;
                    nearer[std::size_t(y) * n + x] += w * std::exp(6.0f * (d.z + d.w * std::sqrt(inside)));
                }
        }
        const int left = piece % int(kAcross) * n, top = piece / int(kAcross) * n;
        const auto byte = [](float v) { return std::uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const float w = water[std::size_t(y) * n + x];
                const float stands = w > 1e-3f ? std::log(nearer[std::size_t(y) * n + x] / w) / 6.0f : 0.0f;
                std::uint8_t* out = &sheet[(std::size_t(top + y) * wide + left + x) * 4];
                out[0] = byte(w / 2.5f);
                out[1] = byte(0.5f + 0.5f * stands);
                out[2] = byte((w - 0.42f) / 0.2f + 0.5f);
                out[3] = 255;
            }
    }
    return sheet;
}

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
#ifndef __EMSCRIPTEN__
    m_fields = std::async(std::launch::async, noiseFields);
#endif
    return true;
}

// The noise of the lumps and the lobes, uploaded when water first flies. init() has begun it on another thread.
bool SurfRenderer::makeNoise(gpu::CommandBuffer& commands) {
    if (m_noise) return true;
    if (m_noiseFailed) return false;
    constexpr std::uint32_t n = kNoiseSize, levels = 7;
    static_assert(n >> (levels - 1) == 1);
    constexpr std::size_t texels = std::size_t(n) * n * n;
    std::size_t bytes = 0;
    for (std::uint32_t level = 0; level < levels; ++level) bytes += 2 * (texels >> (3 * level));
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
    std::vector<float> sum = m_fields.valid() ? m_fields.get() : noiseFields();
    {
        const std::span<std::byte> mapped = transfer->map();
        if (mapped.size() < bytes) {
            m_noiseFailed = true;
            return false;
        }
        // Each level holds the means of eight texels of the one before it, spread again as widely as the first: from afar
        // the water is as rough as close by, only the details finer than a pixel are gone from it.
        std::size_t put = 0;
        for (std::uint32_t level = 0, m = n; level < levels; ++level, m /= 2) {
            const std::size_t count = std::size_t(m) * m * m * 2;
            for (std::size_t i = 0; i < count; ++i) mapped[put + i] = std::byte(std::uint8_t(sum[i] * 255.0f + 0.5f));
            put += count;
            const std::uint32_t half = m / 2;
            std::vector<float> next(std::size_t(half) * half * half * 2, 0.0f);
            for (std::uint32_t z = 0; z < 2 * half; ++z)
                for (std::uint32_t y = 0; y < 2 * half; ++y)
                    for (std::uint32_t x = 0; x < 2 * half; ++x)
                        for (std::size_t c = 0; c < 2; ++c)
                            next[((std::size_t(z / 2) * half + y / 2) * half + x / 2) * 2 + c] +=
                                0.125f * sum[((std::size_t(z) * m + y) * m + x) * 2 + c];
            const std::size_t left = next.size() / 2;
            for (std::size_t c = 0; c < 2 && left > 1; ++c) {
                double mean = 0.0, square = 0.0;
                for (std::size_t i = 0; i < left; ++i) mean += double(next[2 * i + c]);
                mean /= double(left);
                for (std::size_t i = 0; i < left; ++i) square += (double(next[2 * i + c]) - mean) * (double(next[2 * i + c]) - mean);
                const float wider = float(1.0 / (6.0 * std::max(std::sqrt(square / double(left)), 1e-4)));
                for (std::size_t i = 0; i < left; ++i)
                    next[2 * i + c] = std::clamp(0.5f + (next[2 * i + c] - float(mean)) * wider, 0.0f, 1.0f);
            }
            sum = std::move(next);
        }
        transfer->unmap();
    }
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

bool SurfRenderer::makePieces(gpu::CommandBuffer& commands) {
    if (m_pieces) return true;
    if (m_noiseFailed) return false;
    constexpr std::uint32_t w = kPiece * kAcross, h = kPiece * kDown;
    std::size_t bytes = 0;
    for (std::uint32_t level = 0; level < kPieceLevels; ++level) bytes += std::size_t(w >> level) * (h >> level) * 4;
    Result<gpu::Texture> sheet = m_device->createTexture({.format = gpu::TextureFormat::Rgba8Unorm,
                                                          .usage = gpu::TextureUsage::Sampled,
                                                          .width = w,
                                                          .height = h,
                                                          .mipLevels = kPieceLevels,
                                                          .name = "render surf pieces"});
    Result<gpu::TransferBuffer> transfer =
        m_device->createTransferBuffer({.size = std::uint32_t(bytes), .name = "render surf pieces"});
    const std::span<std::byte> mapped = sheet && transfer ? transfer->map() : std::span<std::byte>{};
    if (mapped.size() < bytes) {
        log::error("render", "the surf's torn water: no room for its sheet; blows throw up no water");
        m_noiseFailed = true;
        return false;
    }
    std::vector<std::uint8_t> texels = tornPieces();
    std::size_t put = 0;
    for (std::uint32_t level = 0; level < kPieceLevels; ++level) {
        std::memcpy(mapped.data() + put, texels.data(), texels.size());
        put += texels.size();
        const std::size_t wide = w >> level, half = wide / 2, high = (h >> level) / 2;
        std::vector<std::uint8_t> next(half * high * 4);
        for (std::size_t y = 0; y < high; ++y)
            for (std::size_t x = 0; x < half; ++x)
                for (std::size_t c = 0; c < 4; ++c) {
                    const std::size_t at = (2 * y * wide + 2 * x) * 4 + c;
                    next[(y * half + x) * 4 + c] =
                        std::uint8_t((texels[at] + texels[at + 4] + texels[at + wide * 4] + texels[at + wide * 4 + 4] + 2) / 4);
                }
        texels = std::move(next);
    }
    transfer->unmap();
    gpu::CopyPass copy = commands.beginCopyPass();
    if (!copy) return false;
    std::uint32_t from = 0;
    for (std::uint32_t level = 0; level < kPieceLevels; ++level) {
        copy.upload(*transfer, from, {.texture = *sheet, .mipLevel = level, .width = w >> level, .height = h >> level});
        from += (w >> level) * (h >> level) * 4;
    }
    copy.end();
    m_pieces = std::move(*sheet);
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
                const glm::vec3 tip = from + blown + glm::vec3(leanAlong * reach, std::sin(at) * reach - fallen,
                                                               std::cos(at) * reach);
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
            const glm::vec4 clip = frame.viewProjStable *
                                   glm::vec4(burst.position + glm::vec3(along.x * q.x + out.x * q.z, q.y,
                                                                        along.y * q.x + out.y * q.z),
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
        // The net: its holes are one to two hands wide, and from afar no narrower than some pixels.
        const float stood = fast * flightOf(kSheetDrag, 0.5f * life).x;
        const float hole = std::max(std::clamp(0.12f + 0.020f * stood, 0.14f, 0.26f), 5.0f * 0.5f * texel);
        const glm::vec3 net = glm::clamp(glm::round(glm::vec3((2.0f * half + 2.0f * kFan * stood) / hole, 1.0f * stood / hole,
                                                              2.0f * spread * stood * 0.5f / hole)),
                                         glm::vec3(3.0f, 3.0f, 1.0f), glm::vec3(128.0f, 40.0f, detail.sheets));
        u.net = glm::vec4(net, 0.0f);
        u.field = u.target;
        u.look.w = hole;
        drawn.push_back(d);
    }
    if (drawn.empty() || !makeNoise(commands) || !makePieces(commands)) return image;
    // The biggest on the screen first when there are too many, then from the far ones to the near ones.
    if (drawn.size() > detail.bursts) {
        std::partial_sort(drawn.begin(), drawn.begin() + detail.bursts, drawn.end(),
                          [](const Drawn& a, const Drawn& b) { return a.big > b.big; });
        drawn.resize(detail.bursts);
    }
    std::sort(drawn.begin(), drawn.end(), [](const Drawn& a, const Drawn& b) { return a.away > b.away; });
    // Too many threads for a frame: wider holes in the nets, and the farther ones first.
    float left = detail.knots;
    for (auto it = drawn.rbegin(); it != drawn.rend(); ++it) {
        Drawn& d = *it;
        const float knots = d.u.net.x * d.u.net.y * d.u.net.z, may = std::max(0.6f * left, 64.0f);
        const float wider = std::sqrt(std::max(knots / may, 1.0f));
        d.u.look.w *= wider;
        d.u.net.x = std::max(std::round(d.u.net.x / wider), 3.0f);
        d.u.net.y = std::max(std::round(d.u.net.y / wider), 3.0f);
        left = std::max(left - d.u.net.x * d.u.net.y * d.u.net.z, 0.0f);
    }
    for (Drawn& d : drawn) {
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
    const gpu::ColorTarget sums[] = {{.texture = m_sums[0], .clear = none, .cycle = true},
                                     {.texture = m_sums[1], .clear = none, .cycle = true},
                                     {.texture = m_sums[2], .clear = none, .cycle = true},
                                     {.texture = m_sums[3], .clear = none, .cycle = true}};
    if (gpu::RenderPass pass = commands.beginRenderPass(sums)) {
        pass.pushUniforms(kVertex, 0, fu);
        pass.pushUniforms(kFragment, 0, fu);
        const gpu::TextureSamplerBinding seen[] = {depth, noise};
        pass.bindPipeline(m_sumPipeline);
        pass.bindSamplers(kFragment, 0, seen);
        for (const Drawn& d : drawn) {
            pass.pushUniforms(kVertex, 1, d.u);
            pass.pushUniforms(kFragment, 1, d.u);
            pass.draw(36);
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
        const gpu::TextureSamplerBinding read[] = {depth, {m_pieces, m_clamp}};
        pass.bindSamplers(kFragment, 0, read);
        for (const Drawn& d : drawn) {
            pass.pushUniforms(kVertex, 1, d.u);
            pass.pushUniforms(kFragment, 1, d.u);
            pass.draw(3, std::uint32_t((1.0f + detail.drops) * d.u.net.x * d.u.net.y * d.u.net.z));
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
