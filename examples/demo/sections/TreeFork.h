#pragma once
#include "Island.h"

namespace demo::island {

// Build one skin across the root flares, bole and shoulder of each major
// limb. Only the shared, close meshes need this field. Smaller shoots and
// the lengths beyond the collars are cheaper as ordinary sweeps.
struct TreeFork {
    struct Segment {
        V a, ab;
        float start, change, invLength2, blend;
    };
    std::vector<Segment> limbs;
    template <class Path>
    void trace(Path path, int count, float base, float tip, float blend) {
        V last = path(0.f);
        float radius = base;
        for (int i = 1; i <= count; ++i) {
            const float t = float(i) / count;
            const V p = path(t), delta = p - last;
            const float next = glm::mix(base, tip, t);
            limbs.push_back({last, delta, radius, next - radius, 1.f / std::max(1e-8f, glm::dot(delta, delta)),
                             i == 1 ? blend : 0.f});
            last = p;
            radius = next;
        }
    }

    void skin(MeshData& wood, float step, V colour) const {
        V lo(1e4f), hi(-1e4f);
        for (const auto& l : limbs) {
            const V margin(l.start + l.blend + 3 * step);
            lo = glm::min(lo, glm::min(l.a, l.a + l.ab) - margin);
            hi = glm::max(hi, glm::max(l.a, l.a + l.ab) + margin);
        }
        using I = glm::ivec3;
        const I dim = I(glm::ceil((hi - lo) / step)) + 1;
        const int stride[] = {1, dim.x, dim.x * dim.y};
        const int n = dim.z * stride[2];
        std::vector<float> field(n, 1e3f), stroke(n, 1e3f);
        const auto index = [&](I p) { return p.x + dim.x * p.y + stride[2] * p.z; };
        // Merge a whole stroke at a time. Blending each short segment into
        // its neighbours separately would leave beads along every curve.
        for (std::size_t i = 0; i < limbs.size();) {
            const float k = limbs[i].blend;
            I begin = dim, end(0);
            do {
                const auto& l = limbs[i++];
                const V margin(l.start + k + step * 2);
                const I a = glm::max(I(0), I((glm::min(l.a, l.a + l.ab) - margin - lo) / step));
                const I b = glm::min(dim, I((glm::max(l.a, l.a + l.ab) + margin - lo) / step) + 1);
                begin = glm::min(begin, a);
                end = glm::max(end, b);
                for (int z = a.z; z < b.z; z++)
                    for (int y = a.y; y < b.y; y++)
                        for (int x = a.x; x < b.x; x++) {
                            const int j = index({x, y, z});
                            const V d = lo + V(x, y, z) * step - l.a;
                            const float t = glm::clamp(glm::dot(d, l.ab) * l.invLength2, 0.f, 1.f);
                            stroke[j] = std::min(stroke[j], glm::length(d - t * l.ab) - l.start - t * l.change);
                        }
            } while (i < limbs.size() && limbs[i].blend == 0);
            for (int z = begin.z; z < end.z; z++)
                for (int y = begin.y; y < end.y; y++)
                    for (int x = begin.x; x < end.x; x++) {
                        const int j = index({x, y, z});
                        const float f = std::max(0.f, k - std::abs(field[j] - stroke[j]));
                        field[j] = std::min(field[j], stroke[j]) - 0.25f * f * f / k;
                        stroke[j] = 1e3f;
                    }
        }
        // Surface nets. A single shared vertex per crossed cell makes
        // the normals continuous even on the inside of a branch crotch.
        std::vector<std::uint32_t> ids(n);
        const int offsets[] = {
            0, 1, dim.x, dim.x + 1, stride[2], stride[2] + 1, stride[2] + dim.x, stride[2] + dim.x + 1};
        for (int z = 1; z < dim.z - 1; z++)
            for (int y = 1; y < dim.y - 1; y++)
                for (int x = 1; x < dim.x - 1; x++) {
                    const int j = index({x, y, z});
                    const bool inside = field[j] < 0;
                    int bits = 0;
                    for (int c = 0; c < 8; c++)
                        if ((field[j + offsets[c]] < 0) != inside) bits |= 1 << c;
                    if (!bits) continue;
                    V sum(0), normal(0);
                    int hits = 0;
                    for (int c = 0; c < 8; c++) {
                        const float a = field[j + offsets[c]];
                        for (int d = 0; d < 3; d++) {
                            if (c & (1 << d)) continue;
                            const float b = field[j + offsets[c] + stride[d]];
                            normal[d] += b - a;
                            if ((a < 0) == (b < 0)) continue;
                            sum += V(c & 1, (c >> 1) & 1, (c >> 2) & 1);
                            sum[d] += a / (a - b);
                            ++hits;
                        }
                    }
                    const V p = lo + (V(x, y, z) + sum / float(hits)) * step;
                    const V axis = glm::dot(normal, normal) > 1e-12f ? glm::normalize(normal) : up;
                    const float moss = 1.f - glm::smoothstep(0.06f, 0.65f, p.y);
                    const V tint = colour * glm::mix(V(1), V(0.54f, 0.71f, 0.42f), moss) * (1 + 0.18f * axis.y);
                    ids[j] = std::uint32_t(wood.vertices.size());
                    // Negative U selects the three planar bark projections.
                    wood.vertices.push_back({p, axis, {-2.f, 0.f}, glm::vec4(tint, 1)});
                    for (int d = 0; d < 3; d++) {
                        if (!(bits & (1 << (1 << d)))) continue;
                        const int u = stride[(d + 1) % 3], v = stride[(d + 2) % 3];
                        const auto a = ids[j], b = ids[j - (inside ? u : v)], c = ids[j - u - v],
                                   e = ids[j - (inside ? v : u)];
                        wood.indices.insert(wood.indices.end(), {a, b, c, a, c, e});
                    }
                }
    }
};
} // namespace demo::island
