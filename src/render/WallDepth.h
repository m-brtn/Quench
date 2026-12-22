#pragma once

#include <quench/render/Scene.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

namespace quench::render::detail {

// What the authored occluders (Scene::setOccluders) hide together: a small depth map drawn on the CPU, with the
// farthest depth of each square of it above. A tree behind a row of houses is hidden by no single wall, but by all of
// them. Samples hold 1 / view depth of the nearest wall there, 0 where none is, so a wall's depth is linear across it.
// A gap between two walls narrower than a sample (under 4 pixels of a 1080p image) may be missed.
class WallDepth {
public:
    static constexpr int kWidth = 512, kHeight = 288, kLevels = 6;

    bool valid() const { return m_valid; }

    void build(const glm::mat4& viewProj, float nearPlane, std::span<const Occluder> walls) {
        m_valid = false;
        m_viewProj = viewProj;
        m_near = std::max(nearPlane, 0.0f) + 0.002f;
        if (walls.empty()) return;
        if (m_z.empty()) {
            int size = 0;
            for (int level = 0; level < kLevels; ++level) {
                m_offset[std::size_t(level)] = size;
                size += (kWidth >> level) * (kHeight >> level);
            }
            m_z.resize(std::size_t(size));
        }
        std::fill_n(m_z.begin(), std::size_t(kWidth) * kHeight, 0.0f);
        for (const Occluder& wall : walls) draw(wall);
        if (!m_valid) return;
        for (int level = 1; level < kLevels; ++level) {
            const int w = kWidth >> level, h = kHeight >> level;
            const float* from = m_z.data() + m_offset[std::size_t(level - 1)];
            float* to = m_z.data() + m_offset[std::size_t(level)];
            for (int y = 0; y < h; ++y, from += 4 * w, to += w) {
                const float* below = from + 2 * w;
                for (int x = 0; x < w; ++x)
                    to[x] = std::min(std::min(from[2 * x], from[2 * x + 1]), std::min(below[2 * x], below[2 * x + 1]));
            }
        }
    }

    // A box in object space, grown by `padding` metres in the world, lies behind the walls wherever it is in view.
    bool hides(const glm::mat4& model, glm::vec3 half, glm::vec3 center, float padding = 0.0f) const {
        return m_valid &&
               hides(center, glm::abs(glm::vec3(model[0])) * half.x + glm::abs(glm::vec3(model[1])) * half.y +
                                 glm::abs(glm::vec3(model[2])) * half.z + padding);
    }

    // The same for a box along the world's axes.
    bool hides(glm::vec3 center, glm::vec3 half) const {
        if (!m_valid) return false;
        const glm::vec4 c = m_viewProj * glm::vec4(center, 1.0f);
        const glm::vec4 x = m_viewProj[0] * half.x, y = m_viewProj[1] * half.y, z = m_viewProj[2] * half.z;
        if (c.w - std::abs(x.w) - std::abs(y.w) - std::abs(z.w) <= m_near) return false;
        glm::vec2 lo(1e9f), hi(-1e9f);
        float front = 0.0f; // 1 / the depth of the nearest corner
        for (int i = 0; i < 8; ++i) {
            const glm::vec4 p = c + (i & 1 ? x : -x) + (i & 2 ? y : -y) + (i & 4 ? z : -z);
            const float inverse = 1.0f / p.w;
            const glm::vec2 at = glm::vec2(p) * inverse;
            lo = glm::min(lo, at);
            hi = glm::max(hi, at);
            front = std::max(front, inverse);
        }
        // One sample more on each side: the edges of the walls are known no better.
        const glm::vec2 scale(0.5f * kWidth, 0.5f * kHeight);
        const glm::vec2 a = glm::max((lo + 1.0f) * scale - 1.0f, 0.0f);
        const glm::vec2 b = glm::min((hi + 1.0f) * scale + 1.0f, glm::vec2(kWidth, kHeight) - 1.0f);
        if (!(a.x <= b.x && a.y <= b.y)) return false; // beside the image: for the view volume to say
        int x0 = int(a.x), y0 = int(a.y), x1 = int(b.x), y1 = int(b.y), level = 0;
        while (level + 1 < kLevels && (x1 - x0 > 7 || y1 - y0 > 7)) {
            x0 >>= 1, y0 >>= 1, x1 >>= 1, y1 >>= 1;
            ++level;
        }
        const int w = kWidth >> level;
        const float* row = m_z.data() + m_offset[std::size_t(level)] + y0 * w;
        for (int r = y0; r <= y1; ++r, row += w)
            for (int k = x0; k <= x1; ++k)
                if (!(row[k] > front * 1.0005f)) return false;
        return true;
    }

private:
    void draw(const Occluder& wall) {
        glm::vec3 p[4]; // samples from the lower left, 1 / depth
        glm::vec2 lo(1e9f), hi(-1e9f);
        for (int i = 0; i < 4; ++i) {
            const glm::vec3 at =
                wall.center + (i == 1 || i == 2 ? wall.halfU : -wall.halfU) + (i >= 2 ? wall.halfV : -wall.halfV);
            const glm::vec4 h = m_viewProj * glm::vec4(at, 1.0f);
            if (!(h.w > m_near)) return; // a clipped wall guarantees no cover
            const float inverse = 1.0f / h.w;
            p[i] = {(h.x * inverse + 1.0f) * 0.5f * kWidth - 0.5f, (h.y * inverse + 1.0f) * 0.5f * kHeight - 0.5f,
                    inverse};
            lo = glm::min(lo, glm::vec2(p[i]));
            hi = glm::max(hi, glm::vec2(p[i]));
        }
        if (hi.x < 0.0f || hi.y < 0.0f || lo.x > kWidth - 1 || lo.y > kHeight - 1) return;
        // 1 / depth is a plane over the image: from two edges of the wall.
        const glm::vec3 u = p[1] - p[0], v = p[3] - p[0];
        const float area = u.x * v.y - u.y * v.x;
        if (std::abs(area) < 0.25f) return;
        const float dx = (u.z * v.y - u.y * v.z) / area, dy = (u.x * v.z - u.z * v.x) / area;
        const int first = std::max(int(std::ceil(lo.y - 1e-3f)), 0),
                  last = std::min(int(std::floor(hi.y + 1e-3f)), kHeight - 1);
        for (int y = first; y <= last; ++y) {
            float left = 1e9f, right = -1e9f;
            for (int i = 0; i < 4; ++i) {
                const glm::vec3 &a = p[i], &b = p[(i + 1) % 4];
                const float low = std::min(a.y, b.y), high = std::max(a.y, b.y);
                if (float(y) < low - 1e-3f || float(y) > high + 1e-3f) continue;
                if (high - low < 1e-3f) {
                    left = std::min({left, a.x, b.x});
                    right = std::max({right, a.x, b.x});
                    continue;
                }
                const float x = a.x + (b.x - a.x) * std::clamp((float(y) - a.y) / (b.y - a.y), 0.0f, 1.0f);
                left = std::min(left, x);
                right = std::max(right, x);
            }
            const int from = std::max(int(std::ceil(left - 1e-3f)), 0);
            const int to = std::min(int(std::floor(right + 1e-3f)), kWidth - 1);
            if (from > to) continue;
            m_valid = true;
            // The farther side of the sample's own area.
            const float inverse =
                p[0].z + dx * (float(from) - p[0].x) + dy * (float(y) - p[0].y) - 0.5f * (std::abs(dx) + std::abs(dy));
            float* row = m_z.data() + y * kWidth;
            for (int x = from; x <= to; ++x) row[x] = std::max(row[x], inverse + dx * float(x - from));
        }
    }

    glm::mat4 m_viewProj{1.0f};
    float m_near = 0.0f;
    bool m_valid = false;
    std::array<int, kLevels> m_offset{};
    std::vector<float> m_z; // all levels, the finest first
};

} // namespace quench::render::detail
