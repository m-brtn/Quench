#pragma once
#include "Island.h"

namespace demo::island {

// Screen print in the head's side elevation, wrapped onto both cheeks.
inline Result<TextureId> flamingoPrint(Scene& scene) {
    constexpr int n = 512;
    std::vector<std::byte> data(n * n * 4);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const P p = P(x, y) / float(n) * P(0.94f, 0.82f) + P(0.42f, 0.73f);
            const V ink(0.017f, 0.012f, 0.025f), milk(1.f, 0.968f, 0.855f);
            V c(1.f, 0.147f, 0.489f);
            const P eye(0.876f, 1.207f);
            const P delta = p - eye;
            const float d = glm::length(delta);
            const auto stroke = [&](P a, P b, float width) {
                const P axis = b - a;
                return glm::length(p - a - axis * glm::clamp(glm::dot(p - a, axis) / glm::dot(axis, axis), 0.f, 1.f)) <
                       width;
            };
            const float cheek = 0.895f + 0.096f * glm::smoothstep(0.f, 0.12f, std::abs(p.y - 1.199f));
            if (p.x > cheek || d < 0.047f) c = milk;
            if (p.x > 1.097f + 0.46f * (p.y - 1.024f) && p.y < 1.17f) c = ink;
            if (p.x > 0.904f && p.y > 0.992f && p.y < 1.2f &&
                std::abs(p.y - (1.056f + 2.96f * (p.x - 1.104f) * (p.x - 1.104f))) < 0.004f)
                c = ink;
            for (int i = 0; i < 3; ++i) {
                const P dir(-std::cos(0.24f + i * 0.39f), std::sin(0.24f + i * 0.39f));
                if (stroke(eye + dir * 0.033f, eye + dir * 0.055f, 0.003f)) c = ink;
            }
            if (d < 0.038f) c = ink;
            if (d < 0.033f) c = V(0.568f, 0.654f, 0.305f);
            if (glm::length(delta - P(0.007f, 0)) < 0.024f) c = ink;
            if (glm::length(delta - P(0.019f, 0.01f)) < 0.0065f) c = V(1);
            auto pixel = &data[4 * (y * n + x)];
            for (int i = 0; i < 3; ++i) pixel[i] = std::byte(int(c[i] * 255));
            pixel[3] = std::byte{255};
        }
    return scene.addTexture({.width = n, .height = n, .pixels = data, .srgb = false, .name = "flamingo print"});
}

// All parts share a single draw. Derive normals from the inflated surfaces,
// including the recessed welds and short puckers near the seams.
inline MeshData flamingo() {
    MeshData mesh;
    constexpr float tau = 6.2831853f;
    const auto surface = [&](int rows, int sides, auto point, auto decorate) {
        for (int j = 0; j <= rows; ++j) {
            const float t = float(j) / rows;
            const auto first = std::uint32_t(mesh.vertices.size());
            for (int i = 0; i <= sides; ++i) {
                const float a = tau * i / sides;
                const V p = point(t, a);
                const V across = point(t, a + 0.016f) - point(t, a - 0.016f);
                const V along = point(std::min(t + 0.002f, 1.f), a) - point(std::max(t - 0.002f, 0.f), a);
                const V n = glm::normalize(glm::cross(across, along));
                auto [uv, colour] = decorate(t, a, p);
                mesh.vertices.push_back({p, n, uv, glm::vec4(colour, 1), glm::vec4(glm::normalize(across), 1)});
                if (i && j) join(mesh, first + i - sides - 2, sides + 1);
            }
        }
    };
    const auto pinch = [](float x) { return std::exp(-x * x); };
    surface(
        256, 48,
        [&](float t, float a) {
            const V dir = radial(t * tau);
            const float b = std::sin(a), c = std::cos(a);
            const float phase = t * tau * 51 + 4 * std::sin(t * tau * 11) + 1.2f * b;
            const float pleat =
                pinch(2.4f * std::sin(phase)) * pinch(b * 2.7f) * (0.58f + 0.42f * std::cos(37 * t * tau));
            const float r = 0.231f - 0.009f * pinch(b * 22) - 0.011f * pleat + 0.003f * std::cos(t * tau * 9);
            return (dir * (0.593f + r * c)) * V(1.11f, 1, 1) + up * (0.109f + 0.92f * r * b);
        },
        [&](float, float a, V) {
            const float shade = 0.97f - 0.17f * pinch(22 * std::sin(a)) + 0.075f * std::sin(a);
            return std::pair{P(0.1f), V(shade)};
        });

    // Smooth interpolants through centre, side radius and thickness. The
    // neck, crown and hooked bill are one continuous piece of vinyl.
    const auto tube = [&](const auto& path, float z, bool head, bool wing) {
        const int last = int(path.size()) - 1;
        const auto sample = [&](float t) {
            const float u = glm::clamp(t, 0.f, 1.f) * last;
            const int i = std::min(int(u), last - 1);
            const auto a = path[std::max(0, i - 1)], b = path[i], c = path[i + 1], d = path[std::min(i + 2, last)];
            const float f = u - i;
            return b + 0.5f * f * ((c - a) + f * ((2.f * a - 5.f * b + 4.f * c - d) + f * (3.f * (b - c) + d - a)));
        };
        surface(
            last * 9, 48,
            [&](float t, float a) {
                const auto p = sample(t);
                const P axis = glm::normalize(P(sample(t + 0.002f) - sample(t - 0.002f)));
                const V across(axis.y, -axis.x, 0);
                const float b = std::sin(a), c = std::cos(a);
                const float crease = pinch(1.81f * std::sin(t * 57.f + 1.23f * std::sin(23 * t) + 0.34f * b));
                const float seam = pinch(19 * b);
                const float r = 1 - 0.031f * seam - (head ? 0.035f : 0.022f) * crease * pinch(1.69f * b) -
                                0.012f * std::sin(17 * a + 2 * t) * pinch(8 * t);
                return V(p.x, p.y, z) + r * (across * (c * p.z) - V(0, 0, b * p.w));
            },
            [&](float t, float a, V p) {
                P uv(0.1f);
                if (head && t > 0.33f) uv = glm::clamp((P(p) - P(0.42f, 0.73f)) / P(0.94f, 0.82f), P(0.01f), P(0.99f));
                V tint(1.f - 0.13f * pinch(19 * std::sin(a)));
                if (wing && ((t > 0.52f && t < 0.60f) || (t > 0.73f && t < 0.82f))) tint *= V(0.86f, 6.1f, 1.92f);
                return std::pair{uv, tint};
            });
    };
    using Knot = glm::vec4;
    tube(std::array<Knot, 14>{{{0.648f, 0.192f, 0.216f, 0.191f},
                               {0.68f, 0.38f, 0.187f, 0.166f},
                               {0.64f, 0.517f, 0.147f, 0.135f},
                               {0.51f, 0.665f, 0.116f, 0.119f},
                               {0.411f, 0.814f, 0.104f, 0.108f},
                               {0.404f, 0.973f, 0.113f, 0.121f},
                               {0.474f, 1.118f, 0.13f, 0.132f},
                               {0.606f, 1.204f, 0.143f, 0.152f},
                               {0.759f, 1.218f, 0.148f, 0.161f},
                               {0.901f, 1.182f, 0.132f, 0.139f},
                               {1.017f, 1.117f, 0.112f, 0.118f},
                               {1.095f, 1.029f, 0.092f, 0.097f},
                               {1.128f, 0.944f, 0.069f, 0.071f},
                               {1.123f, 0.896f, 0.002f, 0.002f}}},
         0, true, false);
    for (float side : {-1.f, 1.f})
        tube(std::array<Knot, 6>{{{0.39f, 0.224f, 0.006f, 0.004f},
                                  {0.262f, 0.276f, 0.096f, 0.102f},
                                  {0.062f, 0.311f, 0.131f, 0.127f},
                                  {-0.157f, 0.328f, 0.109f, 0.113f},
                                  {-0.316f, 0.381f, 0.074f, 0.082f},
                                  {-0.385f, 0.436f, 0.002f, 0.003f}}},
             0.589f * side, false, true);
    tube(std::array<Knot, 5>{{{-0.55f, 0.157f, 0.14f, 0.152f},
                              {-0.703f, 0.272f, 0.135f, 0.139f},
                              {-0.869f, 0.372f, 0.106f, 0.105f},
                              {-0.969f, 0.462f, 0.072f, 0.075f},
                              {-0.985f, 0.526f, 0.002f, 0.002f}}},
         0, false, false);
    return mesh;
}
} // namespace demo::island
