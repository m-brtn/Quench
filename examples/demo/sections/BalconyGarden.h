#pragma once
#include "Hardwood.h"

namespace demo::island {

// Locally grown variants shared by the window boxes. Only the flowers take
// the pot's tint. Negative U keeps stems and petals out of the leaf scan.
struct Hibiscus {
    static constexpr unsigned variants = 7;
    MeshData mesh;
    Random rng;

    template <class Curve>
    void stem(Curve curve, float base, float tip, V colour, int steps, int sides = 4, bool bud = false) {
        const auto first = mesh.vertices.size();
        bough(mesh, curve, base, tip, colour, steps, sides, false, 0);
        for (auto i = first; i < mesh.vertices.size(); ++i) mesh.vertices[i].uv = {bud ? -3.f : -4.f, 0};
    }

    // Serein Baths' hibiscus profile, integrated along the petal. The
    // rolled outer lip is shorter at the sides than down the midrib.
    void flower(V p, V axis, float radius) {
        const V u = glm::normalize(glm::cross(up, axis)), v = glm::cross(axis, u);
        const float phase = rng.uniform(0, 6.283f);
        const V tint = glm::mix(V(1), V(1.09f, 0.68f, 0.74f), rng.uniform());
        for (int k = 0; k < 5; ++k) {
            const float a = phase + 1.256637f * k + rng.uniform(-0.06f, 0.06f);
            const V out = u * std::cos(a) + v * std::sin(a), side = glm::cross(axis, out);
            const float reach = radius * rng.uniform(1.04f, 1.18f);
            const auto first = std::uint32_t(mesh.vertices.size());
            V centre = p;
            constexpr int rows = 9, cols = 7;
            for (int j = 0; j < rows; ++j) {
                const float t = float(j) / (rows - 1), s = 0.048f + 0.952f * t;
                const float angle =
                    glm::radians(60.f - 52.f * glm::smoothstep(0.2f, 0.66f, s) - 26.f * glm::smoothstep(0.66f, 1.f, s));
                const V along = out * std::cos(angle) + axis * std::sin(angle);
                const V normal = glm::cross(along, side);
                centre += along * (reach * (j ? 0.952f / (rows - 1) : 0.048f));
                const float e = (s - 0.66f) / (s < 0.66f ? 0.66f : 0.41f);
                const float width = 0.60f * std::sqrt(1 - e * e) * (0.35f + 0.65f * s);
                const V hue = tint * glm::mix(V(0.22f, 0.014f, 0.045f), V(1), glm::smoothstep(0.12f, 0.44f, s));
                for (int i = 0; i < cols; ++i) {
                    const float x = 2.f * i / (cols - 1) - 1;
                    const float lift =
                        x * x * (0.1f * (1 - s) - 0.115f * s * s + 0.055f * s * std::sin(9 * s + 3 * x + a)) +
                        0.075f * x * s - 0.033f * (1 - x * x) * s;
                    const V at =
                        centre + radius * (side * (x * width) + normal * lift - along * (0.08f * x * x * t * t * t));
                    mesh.vertices.push_back({at, normal, {x - 1.6f, s}, glm::vec4(hue, 1)});
                }
            }
            // Derive the lighting normals from the folded sheet, including the free edge.
            for (int j = 0; j < rows; ++j)
                for (int i = 0; i < cols; ++i) {
                    const auto n = first + j * cols + i;
                    const auto pos = [&](int dx, int dy) { return mesh.vertices[n + dx + cols * dy].position; };
                    auto& vert = mesh.vertices[n];
                    vert.normal = glm::normalize(glm::cross(pos(0, j < rows - 1) - pos(0, -int(j > 0)),
                                                            pos(i < cols - 1, 0) - pos(-int(i > 0), 0)));
                    vert.tangent = glm::vec4(side, 1);
                    if (i && j) join(mesh, n - cols - 1, cols);
                }
        }
        const auto column = [&](float t) { return p + radius * t * (axis * 1.23f + u * 0.1f - up * (0.16f * t)); };
        stem(column, 0.003f, 0.0016f, {0.94f, 0.63f, 0.41f}, 5, 6);
        stem([&](float t) { return column(0.66f + t * 0.27f); }, 0.0038f, 0.0051f, {1.f, 0.65f, 0.085f}, 3, 7);
        for (int i = 0; i < 5; ++i) {
            const float a = phase + i * 1.256637f;
            const V pad = (u * std::cos(a) + v * std::sin(a) + axis) * 0.004f;
            stem([&](float t) { return column(0.984f) + pad * t; }, 0.0013f, 0.0021f, {0.52f, 0.045f, 0.032f}, 1, 4);
        }
    }

    explicit Hibiscus(unsigned variant) : rng{38177u + variant * 7919u} {
        const V olive(0.087f, 0.132f, 0.026f);
        const float roll = rng.uniform(-0.26f, 0.26f);
        for (int b = 0; b < 13; ++b) {
            const float a = roll + b * 2.39996f;
            const V out = radial(a), side = glm::cross(up, out);
            const float t = (b + 0.5f) / 13.f;
            const V crown =
                up * (0.086f + 0.267f * t + rng.uniform(-0.027f, 0.026f)) + out * (0.202f * std::sqrt(1 - t));
            const auto cane = [&](float f) { return crown * f + out * (0.073f * f * (1 - f)); };
            stem(cane, 0.0054f, 0.0023f, olive * 0.65f, 4);
            for (int j = -1; j <= 1; ++j) {
                const V start = cane(0.44f + rng.uniform(0, 0.24f));
                const V end = crown + side * (0.073f * j) + up * rng.uniform(-0.048f, 0.041f);
                const V dir = glm::normalize(end - start);
                const auto twig = [&](float f) { return glm::mix(start, end, f) + up * (0.068f * f * (1 - f)); };
                stem(twig, 0.0026f, 0.0011f, olive, 4, 3);
                const V left = glm::normalize(glm::cross(dir, side)), right = glm::cross(dir, left);
                float turn = rng.uniform(0, 6.283f);
                for (int i = 0; i < 9; ++i) {
                    const bool tip = i >= 6;
                    const float f = tip ? 1.f : 0.14f + 0.136f * i;
                    const V around = left * std::cos(turn) + right * std::sin(turn);
                    turn += tip ? 2.0944f : 2.39996f;
                    const V heading = glm::normalize(dir * (tip ? 0.9f : 0.42f) + around * 0.73f + up * 0.09f);
                    const V green = glm::mix(V(0.017f, 0.056f, 0.012f), V(0.117f, 0.233f, 0.033f),
                                             f * f * rng.uniform(0.22f, 0.94f));
                    blade(mesh, twig(f), heading, rng.uniform(0.081f, 0.145f) * (tip ? 0.8f : 1.f), rng,
                          green * (0.71f + 0.41f * t));
                }
            }
            const V facing = glm::normalize(out + up * (1.72f * t - 0.29f) + side * rng.uniform(-0.26f, 0.26f));
            const V foot = crown + facing * 0.085f;
            stem([&](float f) { return glm::mix(crown, foot, f); }, 0.0027f, 0.0041f, olive, 3);
            if (b % 3 == 1 || (b + variant) % 5 == 0)
                flower(foot, facing, rng.uniform(0.066f, 0.088f));
            else {
                const V calyx = foot + facing * 0.017f;
                stem([&](float f) { return glm::mix(foot, calyx, f); }, 0.004f, 0.013f, olive, 2, 6);
                const V bud = calyx + facing * 0.012f;
                stem([&](float f) { return glm::mix(calyx, bud, f); }, 0.013f, 0.01f, olive, 2, 6);
                stem([&](float f) { return bud + facing * (0.012f * f); }, 0.01f, 0.002f, V(0.72f), 2, 6, true);
            }
        }
    }
};
} // namespace demo::island
