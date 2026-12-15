#pragma once

#include "Demo.h"
#include "PalmProfiles.h"

#include <algorithm>
#include <cmath>

namespace demo::island::palm {
using V = glm::vec3;
using quench::render::MeshData;
constexpr V vertical(0, 1, 0);

// Cubic interpolation keeps bark continuous between the sampled Blender sections.
inline Section sample(const Section (&curve)[7], float t) {
    const float x = glm::clamp(t, 0.f, 1.f) * 6;
    const int i = std::min(int(x), 5);
    const auto at = [&](float Section::* field) {
        const float a = curve[std::max(i - 1, 0)].*field, b = curve[i].*field;
        const float c = curve[i + 1].*field, d = curve[std::min(i + 2, 6)].*field;
        const float u = x - i;
        return b + 0.5f * u * (c - a + u * (2 * a - 5 * b + 4 * c - d + u * (3 * (b - c) + d - a)));
    };
    return {at(&Section::ahead), at(&Section::span), at(&Section::rise), at(&Section::width)};
}

// Sweep a shallow, folded sheath around the stem. The rolled edge returns
// into the trunk so a camera under the crown never sees an open tube.
inline void sheath(MeshData& mesh, V centre, V out, float radius, float age, float skew) {
    const V side = glm::cross(out, vertical);
    constexpr int cols = 9;
    for (int j = 0; j < int(std::size(boot)) + 1; ++j) {
        const bool inside = j == int(std::size(boot));
        const auto row = boot[inside ? j - 1 : j];
        for (int i = 0; i < cols; ++i) {
            const float s = i * 0.25f - 1.f;
            const float x = s * row.width;
            const float flare = (row.ahead - 1) * (1.f - 0.67f * age);
            const float r = inside ? 0.79f : 1 + flare - 0.69f * x * x + 0.032f * std::cos(11 * x);
            const float lip = j >= 5 ? (0.067f * std::sin(12 * s + skew) + skew * s * 0.17f) : 0.f;
            const V p = out * r + side * (x + skew * 0.12f * row.rise) + vertical * (row.rise + 0.36f * x * x + lip);
            const V n = inside ? vertical
                               : glm::normalize(out + side * (1.4f * x + 0.18f * std::sin(11 * x)) - vertical * 0.34f);
            const V tint = glm::mix(V(0.44f, 0.27f, 0.103f), V(0.15f, 0.084f, 0.042f), age) *
                           (0.92f + 0.28f * s + 0.33f * row.rise);
            const auto idx = std::uint32_t(mesh.vertices.size());
            mesh.vertices.push_back({centre + radius * p,
                                     n,
                                     {skew + 0.16f * s, age + 0.32f * row.rise},
                                     glm::vec4(tint, 1),
                                     glm::vec4(side, -1)});
            if (i && j)
                mesh.indices.insert(mesh.indices.end(),
                                    {idx - cols - 1, idx - 1, idx - cols, idx - cols, idx - 1, idx});
        }
    }
}

// Frayed strips peel away from the seam between two old leaf bases.
inline void fibre(MeshData& mesh, V centre, V out, float radius, float offset, float length) {
    const V side = glm::cross(out, vertical);
    const V n = glm::normalize(out + side * offset);
    for (int j = 0; j <= 5; ++j) {
        const float u = j * 0.2f;
        const V p = centre +
                    radius * (out * (1.12f + 0.45f * std::sin(u * 2.7f) + 0.29f * u) +
                              side * (offset * u + 0.12f * std::sin(u * 6.f))) -
                    vertical * (length * u * u);
        const auto idx = std::uint32_t(mesh.vertices.size());
        for (float sign : {-1.f, 1.f}) {
            mesh.vertices.push_back({p + side * (sign * radius * (0.059f - 0.053f * u)),
                                     n,
                                     {offset + sign * 0.019f, 0.73f - u * 0.24f},
                                     glm::vec4(V(0.52f, 0.27f, 0.084f) * (0.71f + u * 0.46f), 1),
                                     glm::vec4(side, -1)});
        }
        if (j) mesh.indices.insert(mesh.indices.end(), {idx - 2, idx - 1, idx, idx, idx - 1, idx + 1});
    }
}

enum class BladeDetail { Full, Middle, Shadow };

struct Frond {
    V base, out, side, drift, hue;
    float angle, arc, length, width, roll, age, end;

    V centre(float t) const {
        const float bend = angle - arc * t;
        return base + drift * (t * t) +
               (out * (std::sin(angle) - std::sin(bend)) + vertical * (std::cos(bend) - std::cos(angle))) *
                   (length / arc);
    }

    // UV.y stays the distance down the rachis for both clearance and wind.
    // UV.x selects a bank (2,4) or the rib (6). The tangent sign picks the
    // side of the pinna scan. plantSway unpacks them before interpolation.
    void grow(MeshData& mesh, Random rng, bool compact = false, BladeDetail detail = BladeDetail::Full) const {
        const bool middle = detail != BladeDetail::Full, caster = detail == BladeDetail::Shadow;
        const int segments = middle ? 7 : compact ? 10 : 16, facets = middle ? 3 : compact ? 5 : 8;
        static_assert(std::size(open) == std::size(rising) && std::size(open) == std::size(weeping) &&
                      std::size(open) == std::size(torn));
        const auto frame = [&](float t) {
            const float bend = angle - arc * t;
            const V axis = glm::normalize(out * std::cos(bend) + vertical * std::sin(bend) + drift * (2 * t / length));
            const V top = glm::normalize(glm::cross(side, axis));
            const float twist = roll * (0.43f + 1.6f * t);
            const V lateral = glm::cross(axis, top) * std::cos(twist) + top * std::sin(twist);
            return glm::mat3(axis, lateral, glm::cross(lateral, axis));
        };
        // Closed section with a broad foot, narrowing to the terminal rib.
        for (int j = 0; j <= segments; ++j) {
            const float t = end * j / segments;
            const auto f = frame(t);
            const float radius =
                (compact ? 0.46f : 1.f) * (0.004f + 0.029f * (1 - t) + (0.084f + 0.026f * age) * std::exp(-t * 14));
            const V vein = glm::mix(glm::mix(V(0.23f, 0.31f, 0.071f), V(0.32f, 0.204f, 0.058f), age), hue * 1.14f, t);
            for (int k = 0; k < facets; ++k) {
                const float a = k * (6.283185f / facets);
                const V n = f[1] * std::cos(a) - f[2] * std::sin(a);
                const V p = centre(t) + radius * (n + f[1] * (0.39f * std::cos(a)));
                const auto idx = std::uint32_t(mesh.vertices.size());
                mesh.vertices.push_back(
                    {p,
                     n,
                     {6 + t, t},
                     glm::vec4(vein * (0.85f - 0.21f * std::sin(a) + 0.15f * std::cos(2 * a)), age * 0.94f),
                     glm::vec4(side, std::cos(a))});
                if (j) {
                    const auto prev = k ? idx - 1 : idx + facets - 1;
                    mesh.indices.insert(mesh.indices.end(),
                                        {prev - facets, idx - facets, prev, prev, idx - facets, idx});
                }
            }
        }
        // Alternate the insertions. Neighbouring blades share a gradual
        // change of pitch, with occasional gaps, tears and folded tips.
        const int rows = compact ? int(length * 10.f) : std::clamp(int(length * 9.8f), 29, 55);
        const float spacing = 0.85f / rows;
        for (float bank : {-1.f, 1.f}) {
            const float phase = rng.uniform(0, 6.28f);
            for (int j = 0; j < rows; ++j) {
                const float t = 0.12f + (j + 0.39f + 0.25f * bank + rng.uniform(-0.15f, 0.15f)) * spacing;
                if (t > end || rng.uniform() < 0.009f + 0.108f * age * age) continue;
                const auto f = frame(t);
                const float wave = std::sin(phase + 0.64f * j);
                const float lift = 0.22f * wave + rng.uniform(-0.19f, 0.19f);
                const float tear = rng.uniform();
                const auto* shape = tear < 0.007f + 0.078f * age * age ? torn
                                    : age + 0.35f * t - lift > 0.86f   ? weeping
                                    : age - lift < 0.24f               ? rising
                                                                       : open;
                const float extent = width * (0.43f + 0.55f * glm::smoothstep(0.105f, 0.35f, t)) *
                                     (1.f - 0.71f * glm::smoothstep(0.61f, 1.f, t)) * rng.uniform(0.85f, 1.08f);
                const float sweep = 0.57f + 0.91f * t + 0.15f * wave + rng.uniform(-0.16f, 0.16f);
                const float pitch = rng.uniform(-0.41f, 0.41f) + 0.36f * wave;
                const float breadth = length * spacing * 12.7f * rng.uniform(0.83f, 1.18f) * (1.f - 0.44f * t * t);
                const V tint = hue * rng.uniform(0.59f, 0.96f) * (0.79f + 0.31f * t);
                // Keep every blade on screen. In coarse cascades a wider strip represents
                // neighbouring pinnae, with the original gaps and bank-specific flutter.
                if (caster && j % 3 != 1) continue;
                const V root = centre(t);
                // The outer half hangs down even when the rib itself has
                // curled below horizontal. Following its local normal there
                // would curl the tips back into the crown.
                const float hanging = glm::smoothstep(0.08f, 0.84f, -f[0].y);
                const V down = glm::mix(f[2], vertical, hanging);
                const auto path = [&](Section s) {
                    return root + extent * (f[0] * (s.ahead * sweep) + bank * f[1] * s.span + down * s.rise +
                                            f[2] * (lift * s.span) -
                                            vertical * (s.span * s.span * (0.16f + 0.35f * age + hanging * 0.42f)));
                };
                constexpr int last = int(std::size(open)) - 1;
                for (int k = 0; k <= last; ++k) {
                    if (middle && k != 0 && k != last && k != 3 && (caster || k != 5)) continue;
                    const float u = float(k) / last;
                    const V along =
                        glm::normalize(path(shape[std::min(last, k + 1)]) - path(shape[std::max(0, k - 1)]));
                    V across = -bank * f[0] + f[2] * (pitch * (0.28f + u));
                    across = glm::normalize(across - along * glm::dot(along, across));
                    const V n = glm::cross(across, along);
                    const V p = path(shape[k]);
                    const auto idx = std::uint32_t(mesh.vertices.size());
                    for (float sign : {-1.f, 1.f}) {
                        const float split = k == last && shape == torn ? 0.074f * sign * wave : 0.f;
                        const float radius = shape[k].width * breadth * (caster ? 2.65f : middle ? 1.07f : 1.f);
                        const V pos = p + across * (sign * radius) + along * split;
                        mesh.vertices.push_back({pos,
                                                 n,
                                                 {(bank < 0 ? 2.f : 4.f) + u, t},
                                                 glm::vec4(tint * (0.74f + 0.39f * u), age * 0.94f),
                                                 glm::vec4(side, sign)});
                    }
                    if (k) mesh.indices.insert(mesh.indices.end(), {idx - 2, idx - 1, idx, idx, idx - 1, idx + 1});
                }
            }
        }
    }
};
} // namespace demo::island::palm
