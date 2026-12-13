#pragma once

#include "BoatBuilder.h"

namespace demo {

// 6.4 m open bowrider. The hull, cockpit liner and bow seats follow nested
// sections of the same mould. The centre aisle is open all the way to the bow.
struct Bowrider : private BoatBuilder {
    Mesh shell, trim, hardware, screen;
    Bowrider() {
        for (float side : {-1.f, 1.f}) {
            hull(side);
            windscreen(side);
            seat(side);
            tower(side);
        }
        cockpit();
        // Keep the finish in hull space, including when a boat rolls or steers.
        for (auto& vertex : shell.vertices) {
            const V p = vertex.position;
            vertex.uv = {p.z + 0.39f * p.x, p.y + p.x * 0.57f};
            // Recesses under the rub rail and the damp lower strakes.
            const float dry = glm::smoothstep(-0.09f, 0.24f, p.y);
            vertex.color *= glm::vec4(glm::mix(V(0.39f, 0.51f, 0.53f), V(1.0f), dry), 1);
        }
        for (auto& vertex : trim.vertices) {
            const V p = vertex.position;
            vertex.uv = {p.x * 1.78f + 0.63f * p.z, p.z * 1.61f - p.y * 1.92f};
            const float light = glm::smoothstep(0.13f, 0.65f, p.y);
            vertex.color *= glm::vec4(V(0.58f + light * 0.42f), 1);
        }
    }

private:
    static constexpr V pearl{0.87f, 0.765f, 0.527f}, gold{0.629f, 0.516f, 0.324f}, milk{0.93f, 0.894f, 0.783f};
    static constexpr V coal{0.017f, 0.022f, 0.024f}, pewter{0.12f, 0.127f, 0.112f}, seam{0.45f, 0.367f, 0.227f};
    static constexpr V steel{0.81f, 0.81f, 0.78f}, leather{0.754f, 0.707f, 0.619f};

    // Round at the stem and almost square aft. Below the chine the stem
    // sweeps back to meet the keel, with more deadrise in the forward sections.
    static V contour(float t, float s, float radius, float height, float run) {
        const float z = -std::cos(pi * t);
        const float fore = std::max(-z, 0.f), aft = std::max(z, 0.f);
        const float w = std::sqrt(std::max(0.f, 1.f - fore * fore * fore)) *
                        std::pow(std::max(0.f, 1.f - std::pow(aft, 14.f)), 0.29f);
        const float rake = std::max(0.f, 0.62f - height);
        return {s * w * radius, height + 0.112f * fore * fore - 0.035f * aft + rake * fore * fore * 0.39f,
                z * run + rake * (0.62f * fore * fore * fore - 0.11f * aft)};
    }
    void hull(float s) {
        struct Ring {
            float radius, height, run;
            V finish;
        };
        const Ring profile[] = {
            {0, -0.46f, 3.065f, milk},        {0.82f, -0.206f, 3.074f, pearl},  {0.98f, -0.108f, 3.085f, milk},
            {1.003f, -0.075f, 3.092f, pearl}, {0.991f, -0.04f, 3.095f, milk},   {1.035f, 0.135f, 3.114f, seam},
            {1.038f, 0.149f, 3.118f, milk},   {1.08f, 0.311f, 3.13f, gold},     {1.14f, 0.546f, 3.185f, gold},
            {1.152f, 0.592f, 3.191f, pearl},  {1.165f, 0.643f, 3.20f, pewter},  {1.166f, 0.659f, 3.20f, pearl},
            {1.15f, 0.701f, 3.18f, pearl},    {1.10f, 0.751f, 3.11f, pearl},    {1.037f, 0.768f, 3.055f, pearl},
            {0.935f, 0.767f, 2.788f, pearl},  {0.901f, 0.74f, 2.756f, leather}, {0.869f, 0.683f, 2.717f, milk},
            {0.846f, 0.29f, 2.678f, leather}, {0.826f, 0.115f, 2.641f, pewter}, {0, 0.115f, 2.641f, pewter}};
        for (std::size_t k = 1; k < std::size(profile); ++k) {
            const auto a = profile[k - 1], b = profile[k];
            patch(k > 16 ? trim : shell, a.finish, 96, 1, [&](float t, float v) {
                return glm::mix(contour(t, s, a.radius, a.height, a.run), contour(t, s, b.radius, b.height, b.run), v);
            });
        }
        // Curved forward lounge, bolster, welt and stainless grab handle.
        const auto cushion = [s](float t, float v) {
            const V outside = contour(t * 0.348f, s, 0.864f, 0.37f, 2.691f);
            const V inside(s * 0.27f * std::sin(t * pi * 0.5f), 0.37f, -2.046f + 0.834f * t * t);
            const V p = glm::mix(outside, inside, v);
            return V(p.x, 0.367f + 0.036f * std::sin(v * pi), p.z);
        };
        patch(trim, milk, 36, 6, cushion);
        patch(trim, leather, 36, 4, [&](float t, float v) { return cushion(t, 1) - V(0, v * 0.252f, 0); });
        tube(trim, seam, 0.006f, 36, [&](float t) { return cushion(t, 1); });
        tube(trim, leather, 0.006f, 12, [&](float t) { return cushion(0.60f, t); });
        for (float h : {0.42f, 0.692f})
            tube(trim, seam, 0.009f, 32, [&](float t) { return contour(t * 0.365f, s, 0.853f, h, 2.692f); });
        tube(hardware, steel, 0.016f, 18, [&](float t) {
            return contour(0.224f + t * 0.10f, s, 1.012f, 0.761f + 0.066f * std::sin(pi * t), 2.949f);
        });
        for (float z : {-1.34f, 2.57f}) {
            const V p(s * 1.024f, 0.771f - 0.012f * z, z);
            for (float dz : {-0.047f, 0.047f}) solid(hardware, p + V(0, 0.016f, dz), {0.015f, 0.023f, 0.015f}, steel);
            roundPart(hardware, p + V(0, 0.038f, 0), {0.021f, 0.014f, 0.097f}, 0.011f, steel);
        }
        // Alongside the aft seat, a pair of recessed cup wells with rolled rims.
        for (float z : {1.74f, 2.03f}) {
            const V centre(s * 0.974f, 0.772f - 0.012f * z, z);
            tube(hardware, steel, 0.008f, 24,
                 [&](float t) { return centre + 0.051f * V(std::cos(2 * pi * t), 0, std::sin(2 * pi * t)); });
            patch(trim, coal, 24, 1, [&](float t, float v) {
                return centre + (0.048f * v) * V(std::cos(2 * pi * t), 0, std::sin(2 * pi * t));
            });
        }
        // Recessed navigation light and polished bezel.
        const V p(s * 0.57f, 0.572f, -2.83f);
        roundPart(hardware, p, {0.057f, 0.045f, 0.083f}, 0.043f, steel);
        roundPart(trim, p + V(s * 0.041f, 0, -0.024f), {0.022f, 0.031f, 0.049f}, 0.019f,
                  s > 0 ? V(0.013f, 0.305f, 0.095f) : V(0.51f, 0.027f, 0.014f));
    }

    // Raked split screen with a continuous curved return on each side.
    static V pane(float s, float t, float v) {
        const float f = std::min(t * 1.65f, 1.f);
        const float a = f * pi * 0.5f;
        const float tail = std::max(0.f, t * 1.65f - 1.f) / 0.65f;
        const float drop = 1.f - glm::smoothstep(0.f, 1.05f, tail);
        return {s * (0.232f + (0.784f - 0.038f * v) * std::sin(a)), 0.78f + v * (0.43f - 0.053f * f) * drop,
                -1.241f + 0.59f * (1.f - std::cos(a)) + 1.94f * tail + 0.394f * v * drop};
    }
    void windscreen(float s) {
        patch(screen, {0.057f, 0.095f, 0.103f}, 44, 5, [&](float t, float v) { return pane(s, t, v); });
        for (float v : {0.f, 1.f}) tube(hardware, pewter, 0.018f, 50, [&](float t) { return pane(s, t, v); });
        for (float t : {0.f, 0.477f})
            tube(hardware, coal, 0.022f, 6, [&](float v) { return pane(s, t, v); }, V(1, 0, 0));
        roundPart(shell, {s * 0.584f, 0.47f, -0.972f}, {0.365f, 0.345f, 0.314f}, 0.075f, pearl);
        roundPart(trim, {s * 0.587f, 0.786f, -0.816f}, {0.335f, 0.041f, 0.18f}, 0.04f, coal);
        roundPart(trim, {s * 0.57f, 0.647f, -0.657f}, {0.281f, 0.115f, 0.045f}, 0.037f, pewter, 0.21f);
    }

    void seat(float s) {
        const float x = s * 0.519f;
        roundPart(hardware, {x, 0.261f, 0.29f}, {0.119f, 0.158f, 0.125f}, 0.058f, steel);
        roundPart(trim, {x, 0.448f, 0.26f}, {0.295f, 0.078f, 0.312f}, 0.07f, leather);
        roundPart(trim, {x, 0.768f, 0.517f}, {0.288f, 0.369f, 0.093f}, 0.086f, coal, 0.226f);
        roundPart(trim, {x, 0.815f, 0.445f}, {0.206f, 0.308f, 0.058f}, 0.054f, milk, 0.226f);
        for (float h : {0.649f, 0.744f, 0.839f, 0.934f})
            roundPart(trim, {x, h, 0.387f + (h - 0.82f) * 0.229f}, {0.153f, 0.004f, 0.003f}, 0.002f, leather);
        // Welt along the outside of each seat back.
        for (float dir : {-1.f, 1.f}) {
            tube(
                trim, seam, 0.005f, 12,
                [&](float t) { return V(x + dir * 0.171f, 0.565f + 0.491f * t, 0.333f + 0.113f * t); }, V(1, 0, 0));
            roundPart(trim, {x + dir * 0.237f, 0.51f, 0.271f}, {0.064f, 0.093f, 0.252f}, 0.059f, coal);
            roundPart(trim, {x + dir * 0.226f, 0.751f, 0.414f}, {0.055f, 0.274f, 0.076f}, 0.054f, pewter, 0.23f);
        }
    }

    // Tapered composite arch. Sweep a flattened oval up each side and
    // round it into half the crossbar, with a broad foot at the gunwale.
    void tower(float s) {
        const auto curve = [&](float t) {
            const V foot(s * 1.032f, 0.726f, 1.29f), corner(s * 0.851f, 2.261f, 2.422f);
            const V top(s * 0.706f, corner.y, corner.z);
            const V shoulder = glm::mix(foot, corner, 0.90f);
            if (t <= 0.55f) return glm::mix(foot, shoulder, t / 0.55f);
            if (t >= 0.69f) return glm::mix(top, V(0, top.y, top.z), (t - 0.69f) / 0.31f);
            const float a = (t - 0.55f) / 0.14f;
            return glm::mix(glm::mix(shoulder, corner, a), glm::mix(corner, top, a), a);
        };
        patch(shell, pearl, 72, 16, [&](float t, float v) {
            const float theta = v * 2 * pi;
            const V axis = glm::normalize(curve(std::min(1.f, t + 0.002f)) - curve(std::max(0.f, t - 0.002f)));
            const V across = glm::normalize(glm::cross(axis, V(0, 0, 1)));
            const float chord = 0.061f + 0.104f * (1 - glm::smoothstep(0.f, 0.56f, t)) + 0.121f * std::exp(-t * 36);
            return curve(t) + across * 0.034f * std::cos(theta) + glm::cross(across, axis) * chord * std::sin(theta);
        });
        roundPart(hardware, {s * 1.02f, 0.757f, 1.31f}, {0.061f, 0.027f, 0.208f}, 0.026f, steel);
    }

    void cockpit() {
        for (int i = -7; i <= 7; ++i) {
            const float half = std::abs(i) < 3 ? 1.77f : 1.01f;
            solid(trim, {i * 0.105f, 0.119f, 1.526f - half}, {0.0495f, 0.006f, half}, V(0.42f, 0.261f, 0.149f));
        }
        roundPart(shell, {0, 0.23f, 1.952f}, {0.835f, 0.145f, 0.452f}, 0.056f, pearl);
        for (int k = -1; k <= 1; ++k) {
            const float x = k * 0.55f;
            roundPart(trim, {x, 0.431f, 1.882f}, {0.273f, 0.089f, 0.369f}, 0.067f, milk);
            roundPart(trim, {x, 0.567f, 2.26f}, {0.273f, 0.222f, 0.087f}, 0.072f, leather, 0.25f);
        }
        roundPart(trim, {0, 0.76f, 2.579f}, {0.849f, 0.089f, 0.259f}, 0.084f, milk);
        const V hub(0.521f, 0.677f, -0.426f);
        auto rim = [&](float t) { return hub + V(0.164f * std::cos(t), 0.151f * std::sin(t), -0.064f * std::sin(t)); };
        tube(trim, coal, 0.017f, 40, [&](float t) { return rim(t * 2 * pi); }, V(0, 0, 1));
        for (int i = 0; i < 3; ++i)
            tube(
                hardware, steel, 0.011f, 1, [&](float t) { return glm::mix(hub, rim(0.38f + i * 2 * pi / 3), t); },
                V(0, 0, 1));
        roundPart(hardware, hub - V(0, 0.022f, 0.097f), {0.038f, 0.038f, 0.129f}, 0.031f, pewter, -0.24f);
        for (int i = -1; i <= 1; ++i) {
            const V centre(0.551f + i * 0.136f, 0.67f, -0.608f);
            tube(
                hardware, steel, 0.006f, 22,
                [&](float t) { return centre + 0.046f * V(std::cos(t * 2 * pi), std::sin(t * 2 * pi), 0); },
                V(0, 0, 1));
            roundPart(trim, centre, {0.046f, 0.046f, 0.009f}, 0.008f, coal);
            for (int tick = 0; tick <= 8; ++tick) {
                const float a = -0.65f + 0.55f * tick;
                const V mark = centre + V(0.036f * std::cos(a), 0.036f * std::sin(a), 0.011f);
                solid(trim, mark, {0.0025f, 0.0025f, 0.001f}, milk);
            }
            tube(
                trim, V(0.95f, 0.27f, 0.065f), 0.0025f, 1,
                [&](float t) { return centre + V(0.028f * t * float(i), 0.023f * t, 0.012f); }, V(0, 0, 1));
        }
    }
};
} // namespace demo
