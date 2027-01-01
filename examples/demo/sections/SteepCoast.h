#pragma once

// A coast for the surf on steep shores (docs/water.md, "Surf on rocks and walls"): a headland with gullies and two
// stacks, a mound of rubble and a quay, side by side in open water of six metres. Its face looks west, along -x. Built
// when the section first asks for it.
#include "Island.h"

#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cmath>
#include <vector>

namespace demo {

struct SteepCoast {
    using V2 = glm::vec2;
    using V3 = glm::vec3;
    using MeshData = quench::render::MeshData;

    static constexpr V2 centre{-60.f, 330.f};
    static constexpr float cell = 0.5f;
    static constexpr int cols = 221, rows = 461; // along x and z
    static constexpr float moundFrom = -16.f, moundTo = 62.f, moundTop = 1.9f, moundHalf = 2.2f;
    static constexpr float quayFrom = 72.f, quayTo = 109.f, quayBack = 18.f, quayTop = 1.5f;

    MeshData ground, stones, quay;
    std::vector<float> heights; // of whatever stands highest at the grid's corners (m over the sea)

    // `noise`: 0..1, one cell a unit. `blocks`: stones about a metre in radius.
    template <class Noise>
    SteepCoast(Noise&& noise, const std::array<MeshData, 5>& blocks) {
        const auto fbm = [&](V2 p) {
            return 0.53f * noise(p) + 0.27f * noise(p * 2.03f + 17.f) + 0.13f * noise(p * 4.1f + 5.f) +
                   0.07f * noise(p * 8.3f + 71.f);
        };
        const auto relief = [&](V2 p) {
            const float out = std::max(std::abs(p.x) / 55.f, std::abs(p.y) / 115.f);
            float h =
                (p.x < 0.f ? -6.2f : -4.6f) - 10.f * glm::smoothstep(0.72f, 1.f, out) + 0.7f * (fbm(p * 0.11f) - 0.5f);
            // The headland: a line of cliffs that the sea has cut into.
            const float land = glm::smoothstep(-8.f, -19.f, p.y) * glm::smoothstep(-114.f, -101.f, p.y);
            if (land > 0.f) {
                float line = 9.f * (noise({p.y * 0.055f, 3.1f}) - 0.5f) + 4.2f * (noise({p.y * 0.19f, 8.7f}) - 0.5f);
                for (const V2 gully : {V2(-91, 11), V2(-63, 8), V2(-37, 13)}) {
                    const float w = (p.y - gully.x - 0.16f * p.x) / 2.1f;
                    line += gully.y * std::exp(-w * w * w * w);
                }
                const float d = p.x - line + 2.6f * (fbm(p * 0.23f + 9.f) - 0.5f) + 20.f * (1.f - land);
                float cliff = glm::mix(-6.2f, 0.25f, glm::smoothstep(-7.5f, 0.6f, d)) +
                              (7.5f + 4.5f * fbm(p * 0.05f + 31.f)) * std::pow(glm::smoothstep(-0.4f, 7.f, d), 0.8f);
                // Ledges along the rock's layers, and broken ground.
                const float layer = cliff * 0.62f + 0.11f * p.y * 0.3f + 0.7f * noise(p * 0.3f);
                const float face = glm::smoothstep(-6.f, -2.f, d) * (1.f - glm::smoothstep(8.f, 14.f, d));
                cliff += face * (0.62f * (glm::smoothstep(0.25f, 0.8f, layer - std::floor(layer)) - 0.5f) +
                                 1.5f * (fbm(p * 0.52f + 3.f) - 0.5f) + 0.5f * (noise(p * 1.7f) - 0.5f));
                cliff += glm::smoothstep(8.f, 16.f, d) * 1.6f * (fbm(p * 0.14f) - 0.5f);
                h = std::max(h, glm::mix(-12.f, cliff, land));
            }
            // Stacks before it, one that stands out of every sea and one awash.
            for (const auto& s : {std::array{-25.f, -72.f, 4.6f, 4.3f}, std::array{-19.f, -47.f, 2.9f, 0.7f},
                                  std::array{-15.f, -101.f, 2.1f, 1.7f}}) {
                const V2 from = p - V2(s[0], s[1]);
                const float r = glm::length(from * V2(1.f, 0.78f)) / s[2] * (0.78f + 0.5f * fbm(p * 0.31f + 50.f));
                h = std::max(h,
                             s[3] + 0.9f * (fbm(p * 0.6f + 20.f) - 0.5f) - (s[3] + 6.5f) * std::pow(r, 2.6f) * 0.55f);
            }
            // The mound's core and the ground under the quay.
            const float along = glm::clamp(p.y, moundFrom, moundTo);
            const float off = glm::length(V2(p.x, p.y - along));
            h = std::max(h, moundTop - 0.45f - std::max(off - moundHalf, 0.f) / 1.5f);
            return h;
        };

        heights.resize(std::size_t(cols) * std::size_t(rows));
        ground.vertices.reserve(heights.size());
        const auto local = [](int i, int k) { return V2(float(i - cols / 2), float(k - rows / 2)) * cell; };
        for (int k = 0; k < rows; ++k)
            for (int i = 0; i < cols; ++i) heights[std::size_t(k * cols + i)] = relief(local(i, k));
        for (int k = 0; k < rows; ++k)
            for (int i = 0; i < cols; ++i) {
                const V2 p = local(i, k);
                const auto at = [&](int x, int z) {
                    return heights[std::size_t(std::clamp(z, 0, rows - 1) * cols + std::clamp(x, 0, cols - 1))];
                };
                const V3 n = glm::normalize(V3(at(i - 1, k) - at(i + 1, k), 2.f * cell, at(i, k - 1) - at(i, k + 1)));
                const float h = at(i, k);
                // The rock's material takes the light that a hollow gets, a shift of its scan and the stone's tint.
                const float around = 0.25f * (at(i - 2, k) + at(i + 2, k) + at(i, k - 2) + at(i, k + 2));
                const float open = glm::clamp(0.84f + 0.24f * (h - around), 0.25f, 1.f);
                ground.vertices.push_back(
                    {{p.x, h, p.y}, n, p, {open, 1.f, 0.35f + 0.5f * noise(p * 0.09f), 1.f}, {1, 0, 0, 1}});
            }
        for (int k = 0; k + 1 < rows; ++k)
            for (int i = 0; i + 1 < cols; ++i) {
                const auto a = std::uint32_t(k * cols + i), b = a + 1, c = a + std::uint32_t(cols), d = c + 1;
                for (const std::uint32_t v : {a, c, b, b, c, d}) ground.indices.push_back(v);
            }

        // Armour stones on the mound, in two loose layers.
        Random rng{40417u};
        const auto put = [&](V3 at, float size) {
            const MeshData& block = blocks[rng.next() % blocks.size()];
            const glm::quat turn = glm::normalize(glm::quat(rng.uniform(-1.f, 1.f), rng.uniform(-1.f, 1.f),
                                                            rng.uniform(-1.f, 1.f), rng.uniform(-1.f, 1.f) + 1e-3f));
            const V3 scale = size * V3(1.f, rng.uniform(0.62f, 0.95f), rng.uniform(0.75f, 1.2f));
            const auto base = std::uint32_t(stones.vertices.size());
            const float shift = 1.f + rng.uniform(0.f, 9.f), tint = rng.uniform(0.1f, 0.75f);
            for (auto v : block.vertices) {
                v.position = at + turn * (scale * v.position);
                v.normal = glm::normalize(turn * (v.normal / scale));
                v.tangent = glm::vec4(glm::normalize(turn * V3(v.tangent)), v.tangent.w);
                v.color = {glm::mix(0.4f, 1.f, glm::smoothstep(-0.7f, 0.5f, (v.position.y - at.y) / size)), shift, tint,
                           1.f};
                stones.vertices.push_back(v);
                raise({v.position.x, v.position.z}, v.position.y);
            }
            for (const std::uint32_t i : block.indices) stones.indices.push_back(base + i);
        };
        constexpr float apart = 1.5f;
        const float slope = std::sqrt(1.f + 1.f / 2.25f);
        for (float z = moundFrom; z < moundTo + 11.f; z += apart)
            for (float x = -11.f; x <= 11.f; x += apart / slope) {
                const V2 p = V2(x, z) + V2(rng.uniform(-0.4f, 0.4f), rng.uniform(-0.4f, 0.4f));
                const float h = relief(p);
                if (h < -4.6f || (p.y < moundFrom + 3.f && h > 2.4f)) continue;
                const float size = rng.uniform(0.74f, 1.12f);
                put({p.x, h + 0.1f, p.y}, size);
            }
        // Boulders that have come down from the cliffs.
        for (int i = 0; i < 260; ++i) {
            const V2 p(rng.uniform(-14.f, 9.f), rng.uniform(-106.f, -17.f));
            const float h = relief(p);
            if (h < -3.6f || h > 1.2f) continue;
            const float size = 0.35f + 1.5f * std::pow(rng.uniform(), 2.5f);
            put({p.x, h + 0.2f * size, p.y}, size);
        }

        // The quay: a closed face with a cope, in bays of six metres.
        const auto block = [&](V3 low, V3 high, float shift, float light) {
            MeshData box = quench::render::boxMesh(0.5f * (high - low));
            const auto base = std::uint32_t(quay.vertices.size());
            for (auto& v : box.vertices) {
                v.position += 0.5f * (low + high);
                v.color = {light, shift, 0.05f, 1.f};
                quay.vertices.push_back(v);
            }
            for (const std::uint32_t i : box.indices) quay.indices.push_back(base + i);
        };
        for (float z = quayFrom; z < quayTo - 0.1f; z += 6.2f) {
            const float to = std::min(z + 6.16f, quayTo);
            const float shift = 1.f + rng.uniform(0.f, 9.f);
            block({0.f, -7.f, z}, {quayBack, quayTop - 0.32f, to}, shift, 0.8f);
            block({-0.12f, quayTop - 0.32f, z}, {quayBack, quayTop, to}, shift + 1.3f, 1.f);
        }
        for (float z = quayFrom; z <= quayTo; z += 0.5f * cell)
            for (float x = 0.f; x <= quayBack; x += 0.5f * cell) raise({x, z}, quayTop);
    }

    // m over the sea, at a world xz; far below it beyond the coast.
    float height(V2 world) const {
        const V2 at = (world - centre) / cell + V2(float(cols / 2), float(rows / 2));
        if (at.x < 0.f || at.y < 0.f || at.x >= float(cols - 1) || at.y >= float(rows - 1)) return -40.f;
        const int i = int(at.x), k = int(at.y);
        const float fx = at.x - float(i), fz = at.y - float(k);
        const auto h = [&](int x, int z) { return heights[std::size_t(z * cols + x)]; };
        return glm::mix(glm::mix(h(i, k), h(i + 1, k), fx), glm::mix(h(i, k + 1), h(i + 1, k + 1), fx), fz);
    }

private:
    void raise(V2 p, float h) {
        const glm::ivec2 i(glm::round(p / cell) + V2(float(cols / 2), float(rows / 2)));
        if (i.x < 0 || i.y < 0 || i.x >= cols || i.y >= rows) return;
        float& was = heights[std::size_t(i.y * cols + i.x)];
        was = std::max(was, h);
    }
};

} // namespace demo
