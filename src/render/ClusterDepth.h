#pragma once

#include <quench/render/Scene.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace quench::render::detail {

// Current camera, linear view depth. Only fully covered cells can occlude. A hole
// propagates all the way to the root, so a coarse query can only lose culls.
struct ClusterDepth {
    static constexpr unsigned side = 64;
    static constexpr float empty = 1.e30f;
    glm::mat4 vp{};
    glm::vec2 rowLength{};
    std::array<float, (side * side * 4 + 2) / 3> z;
    bool valid = false;

    void build(const glm::mat4& projection, float nearPlane, std::span<const Occluder> walls) {
        valid = false;
        vp = projection;
        z.fill(empty);
        const auto rows = glm::transpose(vp);
        rowLength = {glm::length(glm::vec3(rows[0])), glm::length(glm::vec3(rows[1]))};
        for (const auto& wall : walls) {
            glm::vec2 p[4], lo(side), hi(0);
            float farthest = 0;
            bool clipped = false;
            for (int i = 0; i < 4; ++i) {
                const auto point =
                    wall.center + (i == 1 || i == 2 ? wall.halfU : -wall.halfU) + (i >= 2 ? wall.halfV : -wall.halfV);
                const auto h = vp * glm::vec4(point, 1);
                if (!(h.w > nearPlane + .002f)) {
                    clipped = true;
                    break;
                }
                farthest = std::max(farthest, h.w);
                p[i] = (glm::vec2(h) / h.w + 1.f) * (.5f * side);
                lo = glm::min(lo, p[i]);
                hi = glm::max(hi, p[i]);
            }
            if (clipped || !(hi.x > 0 && hi.y > 0 && lo.x < side && lo.y < side)) continue;
            const auto first = glm::ivec2(glm::clamp(glm::ceil(lo), 0.f, float(side)));
            const auto end = glm::ivec2(glm::clamp(glm::floor(hi), 0.f, float(side)));
            if (first.x >= end.x || first.y >= end.y) continue;
            const glm::vec2 center = (p[0] + p[1] + p[2] + p[3]) * .25f;
            glm::vec3 edges[4];
            for (int i = 0; i < 4; ++i) {
                const auto d = p[(i + 1) % 4] - p[i];
                auto n = glm::vec2(-d.y, d.x);
                if (glm::dot(n, center - p[i]) < 0) n = -n;
                // Support of a half-cell plus a rounding margin against each edge.
                edges[i] = {n, -glm::dot(n, p[i]) - .501f * (std::abs(n.x) + std::abs(n.y))};
            }
            for (int y = first.y; y < end.y; ++y)
                for (int x = first.x; x < end.x; ++x) {
                    const glm::vec3 cell(x + .5f, y + .5f, 1.f);
                    if (std::all_of(edges, edges + 4, [&](auto e) { return glm::dot(e, cell) > 0; })) {
                        auto& depth = z[y * side + x];
                        depth = std::min(depth, farthest);
                        valid = true;
                    }
                }
        }
        if (!valid) return;
        unsigned offset = 0;
        for (unsigned w = side; w > 1; w /= 2) {
            const unsigned next = offset + w * w;
            for (unsigned y = 0; y < w; y += 2)
                for (unsigned x = 0; x < w; x += 2) {
                    const auto i = offset + y * w + x;
                    z[next + (y / 2) * (w / 2) + x / 2] = std::max({z[i], z[i + 1], z[i + w], z[i + w + 1]});
                }
            offset = next;
        }
    }

    bool hidden(glm::vec3 center, float radius) const {
        if (!valid) return false;
        const auto h = vp * glm::vec4(center, 1);
        const auto front = h.w - radius;
        if (!(front > .002f)) return false;
        const auto a = glm::vec2(h) - radius * rowLength, b = glm::vec2(h) + radius * rowLength;
        const auto lo = glm::min(a / front, a / (h.w + radius));
        const auto hi = glm::max(b / front, b / (h.w + radius));
        if (lo.x <= -1 || lo.y <= -1 || hi.x >= 1 || hi.y >= 1) return false;
        auto l = glm::uvec2(glm::clamp((lo + 1.f) * (.5f * side) - .001f, 0.f, float(side - 1)));
        auto r = glm::uvec2(glm::clamp((hi + 1.f) * (.5f * side) + .001f, 0.f, float(side - 1)));
        unsigned w = side, offset = 0;
        while (r.x - l.x > 1 || r.y - l.y > 1) {
            l /= 2u;
            r /= 2u;
            offset += w * w;
            w /= 2;
        }
        return front > .002f + std::max({z[offset + l.y * w + l.x], z[offset + l.y * w + r.x],
                                         z[offset + r.y * w + l.x], z[offset + r.y * w + r.x]});
    }
};
} // namespace quench::render::detail
