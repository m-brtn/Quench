#pragma once

// Shared construction of the two launches, in metres above the waterline.
#include <glm/glm.hpp>
#include <quench/render/MeshBuilder.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace demo {

struct BoatBuilder {
    using Mesh = quench::render::MeshData;
    using V = glm::vec3;
    static constexpr float pi = 3.14159265f;

    // Evaluate the derivatives of a patch on both sides of each interior vertex.
    // The paint then catches a continuous streak of light all along each chine.
    template <class Surface>
    static void patch(Mesh& dst, V color, int nu, int nv, Surface at) {
        const auto first = std::uint32_t(dst.vertices.size());
        for (int j = 0; j <= nv; ++j) {
            for (int i = 0; i <= nu; ++i) {
                const float u = float(i) / float(nu), v = float(j) / float(nv);
                const V du = at(std::min(u + 0.001f, 1.f), v) - at(std::max(u - 0.001f, 0.f), v);
                const V dv = at(u, std::min(v + 0.001f, 1.f)) - at(u, std::max(v - 0.001f, 0.f));
                const V p = at(u, v);
                const V cross = glm::cross(du, dv);
                // The two halves meet at the keel. Use the end cap's plane at the collapsed corner.
                const V n = glm::dot(cross, cross) > 0 ? glm::normalize(cross) : V(0, 0, 1);
                const V tangent = glm::dot(du, du) > 0 ? glm::normalize(du) : V(1, 0, 0);
                dst.vertices.push_back({p, n, {u, v}, glm::vec4(color, 1), glm::vec4(tangent, -1)});
                if (i == nu || j == nv) continue;
                const auto a = first + std::uint32_t(j * (nu + 1) + i), b = a + std::uint32_t(nu + 1);
                dst.indices.insert(dst.indices.end(), {a, a + 1, b, b, a + 1, b + 1});
            }
        }
    }

    // Rolled stainless lip, dark inner reveal and recessed face. Seat the
    // skirt below the skin so a curved topside cannot leave a daylight gap.
    static void bezel(Mesh& dst, V centre, V outward, float r, V tint, bool face) {
        const V n = glm::normalize(outward);
        const V x = glm::normalize(glm::cross(V(0, 1, 0), n)), y = glm::cross(n, x);
        const int steps = r > 0.07f ? 32 : 16;
        patch(dst, tint, steps, face ? 1 : 5, [&](float u, float v) {
            const float a = u * 2 * pi, b = v * pi;
            const float radius = face ? 0.811f * (1.f - v) : 0.90f + 0.10f * std::cos(b);
            const float depth = face ? 0.054f : 0.16f * std::sin(b) - 0.085f * (1.f - v);
            return centre + r * (radius * (x * std::cos(a) + y * std::sin(a)) + depth * n);
        });
    }

    // Fillet all twelve edges, concentrating vertices near each radius. The corners
    // of adjacent faces map to the same part of a sphere. Used for joinery and soft trim.
    static void roundPart(Mesh& dst, V p, V half, float r, V color, float tilt = 0) {
        const V inner = half - V(r);
        const auto axis = [](float s, float h, float inset) {
            return s <= 0.4f   ? glm::mix(-h, -inset, s * 2.5f)
                   : s >= 0.6f ? glm::mix(inset, h, (s - 0.6f) * 2.5f)
                               : (s - 0.5f) * 10 * inset;
        };
        for (int k = 0; k < 3; ++k)
            for (float side : {-1.f, 1.f}) {
                patch(dst, color, 5, 5, [&](float u, float v) {
                    const int i = (k + 1) % 3, j = (k + 2) % 3;
                    V q{};
                    q[k] = half[k] * side;
                    q[i] = axis(u, half[i], inner[i]);
                    q[j] = axis(v, half[j], inner[j]) * side;
                    const V centre = glm::clamp(q, -inner, inner);
                    const V a = centre + r * glm::normalize(q - centre);
                    return p + V(a.x, a.y * std::cos(tilt) - a.z * std::sin(tilt),
                                 a.y * std::sin(tilt) + a.z * std::cos(tilt));
                });
            }
    }

    template <class Curve>
    static void tube(Mesh& dst, V color, float radius, int steps, Curve path, V guide = V(0, 1, 0)) {
        patch(dst, color, steps, 10, [&](float t, float v) {
            const V axis = glm::normalize(path(std::min(t + 0.002f, 1.f)) - path(std::max(t - 0.002f, 0.f)));
            const V a = glm::normalize(glm::cross(guide, axis)), b = glm::cross(a, axis);
            return path(t) + radius * (a * std::cos(2 * pi * v) + b * std::sin(2 * pi * v));
        });
    }
    static void solid(Mesh& dst, V p, V half, V color) {
        const auto first = std::uint32_t(dst.vertices.size());
        const auto part = quench::render::boxMesh(half);
        for (auto v : part.vertices) {
            v.position += p;
            v.color = glm::vec4(color, 1);
            dst.vertices.push_back(v);
        }
        for (auto i : part.indices) dst.indices.push_back(first + i);
    }
};
} // namespace demo
