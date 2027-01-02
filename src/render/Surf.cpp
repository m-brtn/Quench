#include "Surf.h"

#include <quench/core/Log.h>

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
// The drag of the water in the air (1/s). An estimate.
constexpr float kSheetDrag = 0.42f;
// How far the water fans out at the ends of its line, as a share of its speed.
constexpr float kFan = 0.22f;
// How far under the line of a blow its water is followed (m). The crest that struck stands over the trough after it,
// the higher the harder it struck: what falls is hidden by the sea itself, never by a floor over it.
float deepOf(float speed) { return 1.2f + 0.04f * speed * speed; }

// How many bursts are drawn in a frame.
std::uint32_t burstsOf(Water quality) { return quality == Water::Low ? 32u : quality == Water::High ? 128u : 64u; }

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

} // namespace

// The sheet of tongues: kAcross tongues of thrown water side by side, each in kStages rows, the top row as it leaves
// the stone, the last as it falls.
//
// A tile holds no picture of a moment but the velocities of the water: up its middle from 0 to the tongue's fastest.
// Under one drag and one gravity a drop is at (its velocity) x (one way that all have gone) - (one fall that all have
// fallen). So the tile, drawn larger and lower from frame to frame, is the flight of each of its drops, and needs no
// frames of an animation nor anything to hide the steps between them. What does change is how wide a drop is beside the
// tongue: that is what the rows are for. All of them hold the same drops at the same places, each row finer ones, and
// the shader goes from one to the next.
//
// Red: how much of the texel is white. Green and blue: which way the water there faces, across and up the tile. Alpha:
// how open it lies, dark in the clefts.
struct SurfRenderer::Sheet {
    static constexpr int kWide = 128, kHigh = 256, kAcross = 6, kStages = 4, kLevels = 5, kDrops = 9800;
    static constexpr int kDropsPerStep = 400;
    static constexpr float kVeil = 0.16f;
    // The mean radius of a drop in each row, of the tongue's height. Keep in step with surf.hlsl.
    static constexpr std::array<float, kStages> kDrop{0.0150f, 0.0092f, 0.0056f, 0.0034f};
    // What a tile holds (surf.hlsl has the same): from kLow under the foot to kTop over the tip, half as much across.
    static constexpr float kLow = 0.06f, kTop = 1.10f, kSpan = kLow + kTop;

    struct Texel {
        float white = 0.0f, front = 0.0f; // the water, and the same weighted by how near to the eye it is
        glm::vec2 face{0.0f};
        float near = 0.0f;
    };
    const Cells holes{4, 41}, lip{4, 57};
    std::array<std::vector<Texel>, kStages> tiles;
    std::array<std::vector<std::uint8_t>, kLevels> levels;
    // The grain: what the rim of the water breaks into. A square that repeats, of drops whose heights are spread evenly
    // from 0 to 1, so that as much of it lies over 1 - x as x says: first single drops, then drops that touch, then
    // white with holes.
    static constexpr int kGrain = 256, kGrainLevels = 6, kGrainCells = 24;
    std::array<std::vector<std::uint8_t>, kGrainLevels> grain;
    std::vector<float> heights = std::vector<float>(std::size_t(kGrain) * kGrain);
    int grainRow = 0;
    int tongue = 0, stage = 0, drop = 0;

    Sheet() {
        for (auto& tile : tiles) tile.resize(std::size_t(kWide) * kHigh);
        for (int l = 0; l < kLevels; ++l)
            levels[std::size_t(l)].resize(std::size_t(kWide * kAcross >> l) * std::size_t(kHigh * kStages >> l) * 4);
    }

    // One more piece of the work, about a millisecond. False when there is none left.
    bool step() {
        if (grainRow < kGrain) {
            for (const int end = grainRow + 16; grainRow < end; ++grainRow) grainLine(grainRow);
            if (grainRow == kGrain) grainDone();
            return true;
        }
        if (tongue == kAcross) return false;
        if (drop < kDrops) {
            for (const int end = std::min(drop + kDropsPerStep, kDrops); drop < end; ++drop) splash(drop);
            return true;
        }
        finish();
        if (++stage == kStages) stage = drop = 0, ++tongue;
        return true;
    }

private:
    void grainLine(int y) {
        for (int x = 0; x < kGrain; ++x) {
            float top = -1e9f;
            for (int size = 1; size <= 2; ++size) {
                const int cells = kGrainCells * size;
                const glm::vec2 p = (glm::vec2(x, y) + 0.5f) * (float(cells) / float(kGrain));
                const glm::ivec2 c(glm::floor(p));
                for (int j = -1; j <= 1; ++j)
                    for (int i = -1; i <= 1; ++i) {
                        const int a = (c.x + i + cells) % cells, b = (c.y + j + cells) % cells;
                        const glm::vec2 at =
                            glm::vec2(c.x + i, c.y + j) + glm::vec2(hash(a, b, size, 3), hash(a, b, size, 5));
                        const float big = 0.25f + 0.75f * std::pow(hash(a, b, size, 7), 1.5f);
                        top = std::max(top, (big - glm::length(p - at)) / float(size));
                    }
            }
            heights[std::size_t(y * kGrain + x)] = top;
        }
    }

    void grainDone() {
        constexpr int kBins = 4096;
        const auto [low, high] = std::minmax_element(heights.begin(), heights.end());
        const float from = *low, scale = float(kBins - 1) / std::max(*high - *low, 1e-6f);
        std::vector<int> under(kBins + 1, 0);
        for (const float h : heights) ++under[std::size_t((h - from) * scale) + 1];
        for (int i = 0; i < kBins; ++i) under[std::size_t(i) + 1] += under[std::size_t(i)];
        std::vector<float> now(heights.size());
        for (std::size_t i = 0; i < now.size(); ++i)
            now[i] = float(under[std::size_t((heights[i] - from) * scale)]) / float(now.size());
        for (int l = 0, w = kGrain;; ++l, w /= 2) {
            grain[std::size_t(l)].resize(now.size());
            for (std::size_t i = 0; i < now.size(); ++i)
                grain[std::size_t(l)][i] = std::uint8_t(now[i] * 255.0f + 0.5f);
            if (l + 1 == kGrainLevels) break;
            std::vector<float> next(now.size() / 4);
            for (int y = 0; y < w / 2; ++y)
                for (int x = 0; x < w / 2; ++x) {
                    const auto at = [&](int i, int j) { return now[std::size_t((2 * y + j) * w + 2 * x + i)]; };
                    next[std::size_t(y * (w / 2) + x)] = 0.25f * (at(0, 0) + at(1, 0) + at(0, 1) + at(1, 1));
                }
            now = std::move(next);
        }
        heights = {};
    }

    // A pull from the middle of cells `size` wide to the seams between them: holes open there, and the water between
    // them hangs in strands.
    glm::vec3 drawn(glm::vec3 at, float size, float far) const {
        const glm::vec3 p = at / (4.0f * size) + 0.19f * float(tongue);
        const auto f = [&](float x, float y, float z) { return holes.billow(p + glm::vec3(x, y, z) * 0.05f); };
        const float a = f(1, -1, -1), b = f(-1, -1, 1), c = f(-1, 1, -1), d = f(1, 1, 1);
        const glm::vec3 g(a - b - c + d, -a - b + c + d, -a + b - c + d);
        return g * (-far * size / (glm::length(g) + 0.12f));
    }

    void splash(int n) {
        int count = n * 16;
        const auto any = [&] { return hash(count++, tongue, 5, 91); }; // 0..1, the same in every row
        const auto own = [&](int i) { return hash(i, tongue, 9, 23); };
        // Most of the water is slow and near the middle. What flies at the rim lags, so the tip is round, and the lip
        // is cut into fingers.
        // Water does not part into drops one by one: it tears into clots and threads, and six drops in seven stay by
        // theirs.
        const int clot = n % 7 == 0 ? kDrops + n : n / 14;
        const auto even = [&](double step_) {
            return float(std::fmod(0.5 + step_ * (clot + 1), 1.0));
        }; // (the R3 sequence)
        const float share = glm::mix(0.04f, 1.0f, std::pow(even(0.8191725134), 0.62f));
        const float rim = 0.60f * std::sqrt(-std::log(1.0f - 0.985f * even(0.6710436067)));
        const float turn = 6.2831853f * even(0.5497004779);
        const glm::vec2 outward(std::cos(turn), std::sin(turn));
        const float wide = glm::mix(0.15f, 0.21f, own(1)), bend = 0.16f * (own(2) - 0.5f);
        const glm::vec2 off = outward * (rim * (0.035f + wide * share));
        const float cut = lip.waves({0.9f * off.x / wide + 0.13f * float(tongue), 0.31f, 0.9f * off.y / wide});
        glm::vec3 at(off.x + bend * share * share, share * (1.0f - 0.16f * rim * rim) * (0.90f + 0.55f * cut), off.y);
        const glm::vec3 big = drawn(at, 0.20f, 0.52f), small = drawn(at + 0.37f, 0.075f, 0.50f);
        const float stray = any(), strays = 0.008f + 0.07f * stray * stray * stray * stray;
        at += big + small + strays * (glm::vec3(any() + any(), any() + any(), any() + any()) - 1.0f);

        const float away = std::clamp(std::max(rim - 0.35f, 1.5f * (share - 0.55f)), 0.0f, 1.0f);
        const float size = std::clamp(0.60f * std::pow(std::max(any(), 1e-3f), -0.40f), 0.5f, 2.3f);

        // Drawn out along its way, some more, some less.
        const float slim = glm::mix(0.55f, 0.95f, any());
        const glm::vec2 way = glm::normalize(glm::vec2(at.x + 0.5f * (any() - 0.5f) * at.y, at.y + 0.02f));
        if (clot < kDrops) {
            const float heads = 6.2831853f * hash(clot, tongue, 3, 17), runs = any() + any() - 1.0f;
            at += 0.055f * runs * glm::vec3(std::cos(heads), std::sin(heads), 0.0f) +
                  0.018f * (glm::vec3(any() + any(), any() + any(), any() + any()) - 1.0f);
        }
        // Which way the water faces there: out from the middle of the tongue, up at its tip, and out of the strand.
        const glm::vec3 face = 0.55f * std::min(rim, 1.0f) * glm::vec3(outward.x, 0.0f, outward.y) +
                               glm::vec3(0.0f, 0.9f * share - 0.35f, 0.0f) - 0.60f * big / (glm::length(big) + 0.012f) -
                               0.45f * small / (glm::length(small) + 0.005f);

        const float per = float(kHigh) / kSpan; // texels
        const glm::vec2 middle(0.5f * float(kWide) + at.x * per, (kTop - at.y) * per);
        for (int row = 0; row < kStages; ++row) {
            const float radius = kDrop[std::size_t(row)] * size * glm::mix(1.10f, 0.55f, away);
            // (A smaller spot than that shows the texels, as stars.)
            const float r = std::max(radius * per, 1.5f), reach = r / slim + 1.0f;
            const glm::ivec2 low = glm::max(glm::ivec2(glm::floor(middle - reach)), glm::ivec2(1));
            const glm::ivec2 high = glm::min(glm::ivec2(glm::ceil(middle + reach)), glm::ivec2(kWide - 1, kHigh - 1));
            const float white = 2.4f * (radius * per / r) * (radius * per / r);
            for (int y = low.y; y < high.y; ++y)
                for (int x = low.x; x < high.x; ++x) {
                    const glm::vec2 d = glm::vec2(x, y) + 0.5f - middle, e(d.x, -d.y);
                    const float along = glm::dot(e, way) * slim, across = (e.x * way.y - e.y * way.x) / slim;
                    const float inside = 1.0f - (along * along + across * across) / (r * r);
                    if (inside <= 0.0f) continue;
                    Texel& t = tiles[std::size_t(row)][std::size_t(y) * kWide + std::size_t(x)];
                    const float w = white * std::min(1.7f * inside, 1.0f), z = at.z + radius * std::sqrt(inside);
                    const float front = w * std::exp(22.0f * z);
                    t.white += w;
                    t.front += front;
                    t.face += front * (glm::vec2(face) + 0.55f * e / r);
                    t.near += front * z;
                }
        }
    }

    // The mean of a tile's values in a square of 2 `reach` + 1 texels round each.
    static std::vector<float> spread(const std::vector<float>& of, int reach) {
        std::vector<float> row(of.size()), out(of.size());
        const float share = 1.0f / float(2 * reach + 1);
        const auto run = [&](const std::vector<float>& from, std::vector<float>& to, int lines, int length, int line,
                             int next) {
            for (int y = 0; y < lines; ++y) {
                const auto at = [&](int x) { return std::size_t(y * line + std::clamp(x, 0, length - 1) * next); };
                float sum = 0.0f;
                for (int x = -reach; x < reach; ++x) sum += from[at(x)];
                for (int x = 0; x < length; ++x) {
                    sum += from[at(x + reach)];
                    to[at(x)] = sum * share;
                    sum -= from[at(x - reach)];
                }
            }
        };
        run(of, row, kHigh, kWide, kWide, 1);
        run(row, out, kWide, kHigh, 1, kWide);
        return out;
    }

    // The tile goes into the sheet, and its smaller sizes after it, each tile by itself, so none shines into another.
    void finish() {
        std::vector<Texel>& tile = tiles[std::size_t(stage)];
        std::vector<glm::vec4> now(tile.size());
        std::vector<float> depth(tile.size()), white(tile.size());
        for (std::size_t i = 0; i < tile.size(); ++i) {
            depth[i] = tile[i].front > 1e-5f ? tile[i].near / tile[i].front : -0.22f;
            white[i] = 1.0f - std::exp(-tile[i].white);
        }
        // How far the water stands behind what is around it: in the small clefts and in the great ones.
        const std::vector<float> beside = spread(depth, 3), around = spread(spread(depth, 11), 11);
        // The finest spray hangs between the drops, too fine to be seen one by one.
        const std::vector<float> veil = spread(spread(spread(white, 4), 5), 4);
        // How dense it is there. The drops themselves come from the grain, as fine as the eye can see them from where
        // it is.
        const std::vector<float> dense = spread(spread(white, 1), 1);
        // The light lies on the lumps of the water, not on its drops one by one.
        std::array<std::vector<float>, 3> lump;
        for (int c = 0; c < 3; ++c) {
            std::vector<float> of(tile.size());
            for (std::size_t i = 0; i < tile.size(); ++i) {
                const float w = std::min(tile[i].front, 2.0f) / std::max(tile[i].front, 1e-5f);
                of[i] = c == 2 ? w * tile[i].front : w * tile[i].face[c];
            }
            lump[std::size_t(c)] = spread(spread(of, 2), 3);
        }
        for (std::size_t i = 0; i < tile.size(); ++i) {
            const Texel& t = tile[i];
            const glm::vec2 own = t.front > 1e-5f ? t.face / t.front : glm::vec2(0.0f);
            const glm::vec2 face =
                glm::mix(own, 2.2f * glm::vec2(lump[0][i], lump[1][i]) / std::max(lump[2][i], 1e-5f), 0.75f);
            const float open =
                std::exp(-7.0f * std::max(beside[i] - depth[i], 0.0f) - 9.0f * std::max(around[i] - depth[i], 0.0f));
            now[i] = {std::min(0.20f * white[i] + 0.72f * dense[i] + kVeil * veil[i], 1.0f),
                      glm::clamp(0.5f + 0.5f * face, 0.0f, 1.0f), open};
        }
        std::fill(tile.begin(), tile.end(), Texel{});
        for (int l = 0;; ++l) {
            const int w = kWide >> l, h = kHigh >> l, wide = (kWide * kAcross) >> l;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    std::uint8_t* out =
                        &levels[std::size_t(l)]
                               [(std::size_t(stage * h + y) * std::size_t(wide) + std::size_t(tongue * w + x)) * 4];
                    const glm::vec4& v = now[std::size_t(y * w + x)];
                    for (int c = 0; c < 4; ++c) out[c] = std::uint8_t(v[c] * 255.0f + 0.5f);
                }
            if (l + 1 == kLevels) break;
            std::vector<glm::vec4> next(std::size_t(w / 2) * std::size_t(h / 2));
            for (int y = 0; y < h / 2; ++y)
                for (int x = 0; x < w / 2; ++x) {
                    glm::vec4 sum(0.0f);
                    float all = 1e-4f;
                    for (int k = 0; k < 4; ++k) {
                        const glm::vec4& v = now[std::size_t((2 * y + (k >> 1)) * w + 2 * x + (k & 1))];
                        const float weight = v.x + 1e-4f; // what is empty has no side
                        sum += glm::vec4(0.25f * v.x, weight * glm::vec3(v.y, v.z, v.w));
                        all += weight;
                    }
                    next[std::size_t(y * (w / 2) + x)] = {sum.x, sum.y / all, sum.z / all, sum.w / all};
                }
            now = std::move(next);
        }
    }
};

SurfRenderer::SurfRenderer() = default;
SurfRenderer::~SurfRenderer() = default;
SurfRenderer::SurfRenderer(SurfRenderer&&) noexcept = default;
SurfRenderer& SurfRenderer::operator=(SurfRenderer&&) noexcept = default;

float SurfRenderer::lifeOf(const WaterBurst& burst) { return 3.2f * burst.speed / kGravity + 1.2f; }

bool SurfRenderer::init(gpu::Device& device, gpu::TextureFormat hdrFormat, std::uint32_t& pipelines) {
    m_device = &device;
    const auto& set = shaders::render_surf;
    gpu::BlendState over = gpu::BlendState::premultiplied();
    over.writeMask = gpu::ColorWrite::R | gpu::ColorWrite::G | gpu::ColorWrite::B;
    const gpu::ColorTargetDesc targets[] = {{hdrFormat, over},
                                            {gpu::TextureFormat::R8Unorm, gpu::BlendState::premultiplied()}};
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
    Result<gpu::Sampler> clamp = device.createSampler({.addressU = gpu::AddressMode::ClampToEdge,
                                                       .addressV = gpu::AddressMode::ClampToEdge,
                                                       .addressW = gpu::AddressMode::ClampToEdge,
                                                       .name = "render surf sheet"});
    Result<gpu::Sampler> repeat = device.createSampler({.name = "render surf grain"});
    if (!clamp || !repeat ||
        !make(m_pipeline, {.vertexShader = set.find("surf_card_vs"),
                           .fragmentShader = set.find("surf_card_fs"),
                           .colorTargets = targets,
                           .name = "render surf"})) {
        m_pipeline = {};
        log::warning("render", "blows throw up no water (logged)");
        return false;
    }
    m_clamp = std::move(*clamp);
    m_repeat = std::move(*repeat);
    return true;
}

void SurfRenderer::prepare(gpu::CommandBuffer& commands) {
    if (!ready() || m_failed || m_sheet) return;
    if (!m_making) m_making = std::make_unique<Sheet>();
    if (!m_making->step()) upload(commands);
}

// Water that flies before the sheet is finished has the rest of it made at once.
bool SurfRenderer::makeSheet(gpu::CommandBuffer& commands) {
    if (m_sheet) return true;
    if (m_failed) return false;
    if (!m_making) m_making = std::make_unique<Sheet>();
    while (m_making->step()) {}
    return upload(commands);
}

bool SurfRenderer::upload(gpu::CommandBuffer& commands) {
    const std::unique_ptr<Sheet> made = std::move(m_making);
    constexpr std::uint32_t w = Sheet::kWide * Sheet::kAcross, h = Sheet::kHigh * Sheet::kStages, g = Sheet::kGrain;
    std::size_t bytes = 0;
    for (const auto& level : made->levels) bytes += level.size();
    for (const auto& level : made->grain) bytes += level.size();
    Result<gpu::Texture> sheet = m_device->createTexture({.format = gpu::TextureFormat::Rgba8Unorm,
                                                          .usage = gpu::TextureUsage::Sampled,
                                                          .width = w,
                                                          .height = h,
                                                          .mipLevels = Sheet::kLevels,
                                                          .name = "render surf sheet"});
    Result<gpu::Texture> grain = m_device->createTexture({.format = gpu::TextureFormat::R8Unorm,
                                                          .usage = gpu::TextureUsage::Sampled,
                                                          .width = g,
                                                          .height = g,
                                                          .mipLevels = Sheet::kGrainLevels,
                                                          .name = "render surf grain"});
    Result<gpu::TransferBuffer> transfer =
        m_device->createTransferBuffer({.size = std::uint32_t(bytes), .name = "render surf sheet"});
    const std::span<std::byte> mapped = sheet && grain && transfer ? transfer->map() : std::span<std::byte>{};
    if (mapped.size() < bytes) {
        log::error("render", "the surf's sheet of {} bytes cannot be made; blows throw up no water", bytes);
        m_failed = true;
        return false;
    }
    std::size_t put = 0;
    const auto write = [&](const auto& levels) {
        for (const auto& level : levels) {
            std::memcpy(mapped.data() + put, level.data(), level.size());
            put += level.size();
        }
    };
    write(made->levels);
    write(made->grain);
    transfer->unmap();
    gpu::CopyPass copy = commands.beginCopyPass();
    if (!copy) return false;
    std::uint32_t from = 0;
    for (std::uint32_t l = 0; l < std::uint32_t(Sheet::kLevels); ++l) {
        copy.upload(*transfer, from, {.texture = *sheet, .mipLevel = l, .width = w >> l, .height = h >> l});
        from += (w >> l) * (h >> l) * 4;
    }
    for (std::uint32_t l = 0; l < std::uint32_t(Sheet::kGrainLevels); ++l) {
        copy.upload(*transfer, from, {.texture = *grain, .mipLevel = l, .width = g >> l, .height = g >> l});
        from += (g >> l) * (g >> l);
    }
    copy.end();
    m_sheet = std::move(*sheet);
    m_grain = std::move(*grain);
    return true;
}

gpu::TextureRef SurfRenderer::draw(gpu::CommandBuffer& commands, const Frame& frame, std::span<const WaterBurst> bursts,
                                   const shader::FrameUniforms& fu, RenderStats& stats) {
    gpu::TextureRef image = frame.image;
    if (!ready() || bursts.empty() || !frame.depth || !frame.pointClamp || !image) return image;
    const std::uint32_t w = image.desc.width, h = image.desc.height;
    const float focal = frame.proj[1][1] * float(h) * 0.5f; // pixels

    struct Drawn {
        shader::SurfUniforms u;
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
        const float leanAlong = std::clamp(glm::dot(glm::vec2(burst.way.x, burst.way.z), along) / rise, -1.2f, 1.2f);
        const float number = float(burst.seed % 4096u) / 64.0f;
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
        u.launch = glm::vec4(fast, kSheetDrag, leanAlong, takes);
        u.wind = glm::vec4(wind, kFan);
        // It tears while it falls: its life is the time that the top of its tongues is in the air.
        const float life = std::clamp(2.0f * 0.85f * fast * std::max(std::sin(climbs), 0.3f) / kGravity, 0.45f, 4.5f);
        u.fan = glm::vec4(climbs, spread, life, under);

        // The box: the fan that the water fills by now.
        const glm::vec2 f = flightOf(kSheetDrag, age) + glm::vec2(under / fast, 0.0f);
        const glm::vec3 from = -under * glm::vec3(0.0f, std::sin(climbs), std::cos(climbs));
        glm::vec3 low(1e9f), high(-1e9f);
        const auto add = [&](glm::vec3 blown, float reach, float fallen, float wide, float along_) {
            for (int i = -2; i <= 2; ++i) {
                const float at = climbs + 0.5f * float(i) * wide;
                const glm::vec3 tip =
                    from + blown + glm::vec3(leanAlong * reach, std::sin(at) * reach - fallen, std::cos(at) * reach);
                const glm::vec3 around(along_, 0.5f, 0.5f);
                low = glm::min(low, tip - around);
                high = glm::max(high, tip + around);
            }
            low = glm::min(low, from + blown - glm::vec3(along_, 0.0f, 0.5f));
            high = glm::max(high, from + blown + glm::vec3(along_, 0.5f, 0.5f));
        };
        const float reach_ = 1.4f * fast * f.x, top = reach_ - f.y;
        if (top > -deepOf(fast))
            add(wind * (0.1f * (age - flightOf(kSheetDrag, age).x)), reach_, f.y, 1.6f * spread,
                1.1f * (half + kFan * reach_));
        if (low.x > high.x) continue;
        low.y = std::max(low.y, -deepOf(fast));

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
        // Its tongues stand side by side and over each other. Between and before them the crest slops.
        const float stood = fast * flightOf(kSheetDrag, 0.5f * life).x;
        const float tongues =
            std::clamp(std::round((2.0f * half + 0.6f * stood) / (0.17f * stood + 0.10f)), 5.0f, 18.0f);
        const float slops = std::clamp(std::round(2.0f * half / (0.16f * stood + 0.10f)), 3.0f, 12.0f);
        // How wide its drops are (m), on the mean. An estimate by photographs: a great burst has coarser ones.
        u.look = glm::vec4(frame.white, 0.004f + 0.0022f * stood, tongues, -deepOf(fast));
        u.cards = glm::vec4(tongues + slops, 0.0f, 0.0f, 0.0f);
        drawn.push_back(d);
    }
    if (drawn.empty() || !makeSheet(commands)) return image;
    // The biggest on the screen first when there are too many, and then from the farthest to the nearest.
    if (const std::uint32_t most = burstsOf(frame.quality); drawn.size() > most) {
        std::partial_sort(drawn.begin(), drawn.begin() + most, drawn.end(),
                          [](const Drawn& a, const Drawn& b) { return a.big > b.big; });
        drawn.resize(most);
    }
    std::sort(drawn.begin(), drawn.end(), [](const Drawn& a, const Drawn& b) { return a.away > b.away; });

    if (!m_open || m_open.desc().width != w || m_open.desc().height != h) {
        m_open = {};
        Result<gpu::Texture> open =
            m_device->createTexture({.format = gpu::TextureFormat::R8Unorm,
                                     .usage = gpu::TextureUsage::ColorTarget | gpu::TextureUsage::Sampled,
                                     .width = w,
                                     .height = h,
                                     .name = "render surf open"});
        if (!open) {
            log::error("render", "surf open {} x {}: {}; no bursts", w, h, open.error());
            return image;
        }
        m_open = std::move(*open);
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
    const gpu::ColorTarget targets[] = {
        {.texture = image, .load = gpu::LoadOp::Load},
        {.texture = m_open, .load = gpu::LoadOp::Clear, .clear = {1.0f, 1.0f, 1.0f, 1.0f}}};
    gpu::RenderPass pass = commands.beginRenderPass(targets);
    if (!pass) return image;
    pass.pushUniforms(kVertex, 0, fu);
    pass.pushUniforms(kFragment, 0, fu);
    pass.bindPipeline(m_pipeline);
    const gpu::TextureSamplerBinding read[] = {
        {*frame.depth, *frame.pointClamp}, {m_sheet, m_clamp}, frame.shadowMap, frame.weatherMaps, {m_grain, m_repeat}};
    pass.bindSamplers(kFragment, 0, read);
    for (const Drawn& d : drawn) {
        pass.pushUniforms(kVertex, 1, d.u);
        pass.pushUniforms(kFragment, 1, d.u);
        pass.draw(6, std::uint32_t(d.u.cards.x));
        ++stats.waterBursts;
    }
    pass.end();
    return image;
}

} // namespace quench::render::detail
