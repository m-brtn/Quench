#pragma once

#include "BoatBuilder.h"

namespace demo {

// 6.4 m open bowrider. The hull, cockpit liner and bow seats follow nested
// sections of the same mould. The centre aisle is open all the way to the bow.
struct Bowrider : private BoatBuilder {
    Mesh shell, trim, hardware, screen, teak, arch, wheel, needle, lever, motor, prop, lenses;
    std::array<Mesh, 2> sidelights;
    static constexpr V sidelight(float side) { return {side * 0.714f, 2.322f, 2.415f}; }
    static constexpr V lensColor(float side) { return side < 0 ? V(1, 0.012f, 0.006f) : V(0.004f, 1, 0.21f); }
    static constexpr V archLamp{0, 2.329f, 2.422f}, bowLamp{0, 0.785f, -3.202f}, sternLamp{-0.42f, -0.14f, 3.01f};
    static constexpr V right{1, 0, 0}, up{0, 1, 0}, aft{0, 0, 1};
    static V sprayRail(float t, float side) { return contour(t, side, 1.166f, 0.659f, 3.2f); }
    static constexpr V swivel{0, 0.48f, 3.396f}, shaft{0, -0.472f, 3.809f};
    static constexpr V hub{0.537f, 0.805f, -0.375f}, throttlePivot{0.816f, 0.62f, -0.202f};
    static constexpr float rake = 0.431f;
    static V wheelAxis() { return {0, std::sin(rake), std::cos(rake)}; }
    static constexpr V dials[] = {{0.444f, 0.867f, -0.649f}, {0.604f, 0.867f, -0.649f}, {0.759f, 0.867f, -0.649f}};
    Bowrider() {
        for (float side : {-1.f, 1.f}) {
            hull(side);
            windscreen(side);
            seat(side);
            tower(side);
        }
        lamps();
        cockpit();
        helm();
        outboard();
        for (auto& v : teak.vertices) v.uv = {v.position.x, v.position.z};
        for (auto& v : motor.vertices)
            v.uv = {v.position.z + 0.57f * v.position.x, v.position.y + 0.25f * v.position.x};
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
    static constexpr V pearl{0.812f, 0.788f, 0.706f}, gold{0.51f, 0.481f, 0.407f}, milk{0.93f, 0.894f, 0.783f};
    static constexpr V coal{0.017f, 0.022f, 0.024f}, pewter{0.12f, 0.127f, 0.112f}, seam{0.45f, 0.367f, 0.227f};
    static constexpr V steel{0.81f, 0.81f, 0.78f}, leather{0.474f, 0.242f, 0.112f};

    // Round at the stem and almost square aft. Below the chine the stem
    // sweeps back to meet the keel, with more deadrise in the forward sections.
    static V contour(float t, float s, float radius, float height, float run) {
        const float z = -std::cos(pi * t);
        const float fore = std::max(-z, 0.f), stern = std::max(z, 0.f);
        const float w = std::sqrt(std::max(0.f, 1.f - fore * fore * fore)) *
                        std::pow(std::max(0.f, 1.f - std::pow(stern, 19.f)), 0.245f);
        const float hullRake = std::max(0.f, 0.62f - height);
        return {s * w * radius, height + 0.112f * fore * fore - 0.035f * stern + hullRake * fore * fore * 0.39f,
                z * run + hullRake * (0.62f * fore * fore * fore - 0.11f * stern)};
    }
    void hull(float s) {
        struct Ring {
            float radius, height, run;
            V finish;
        };
        const Ring profile[] = {{0, -0.46f, 3.065f, milk},
                                {0.82f, -0.206f, 3.074f, pearl},
                                {0.98f, -0.108f, 3.085f, milk},
                                {1.003f, -0.075f, 3.092f, pearl},
                                {0.991f, -0.04f, 3.095f, milk},
                                {1.035f, 0.135f, 3.114f, pewter},
                                {1.038f, 0.149f, 3.118f, milk},
                                {1.08f, 0.311f, 3.13f, pearl},
                                {1.118f, 0.455f, 3.163f, V(0.045f, 0.096f, 0.114f)},
                                {1.134f, 0.504f, 3.176f, pearl},
                                {1.135f, 0.512f, 3.178f, seam},
                                {1.138f, 0.521f, 3.18f, gold},
                                {1.14f, 0.546f, 3.185f, pearl},
                                {1.152f, 0.592f, 3.191f, coal},
                                {1.165f, 0.643f, 3.20f, pewter},
                                {1.166f, 0.659f, 3.20f, pearl},
                                {1.15f, 0.701f, 3.18f, pearl},
                                {1.10f, 0.751f, 3.11f, pearl},
                                {1.037f, 0.768f, 3.055f, pearl},
                                {0.935f, 0.767f, 2.788f, pearl},
                                {0.901f, 0.74f, 2.756f, leather},
                                {0.869f, 0.683f, 2.717f, milk},
                                {0.846f, 0.29f, 2.678f, leather},
                                {0.826f, 0.115f, 2.641f, pewter},
                                {0, 0.115f, 2.641f, pewter}};
        for (std::size_t k = 1; k < std::size(profile); ++k) {
            const auto a = profile[k - 1], b = profile[k];
            patch(k > std::size(profile) - 5 ? trim : shell, a.finish, 96, 1, [&](float t, float v) {
                return glm::mix(contour(t, s, a.radius, a.height, a.run), contour(t, s, b.radius, b.height, b.run), v);
            });
        }
        tube(hardware, steel, 0.008f, 72, [=](float t) { return contour(t, s, 1.165f, 0.632f, 3.201f); });
        for (int j = 0; j < 3; ++j) {
            const V p = contour(0.708f + 0.016f * j, s, 1.081f, 0.311f, 3.142f);
            const V out(s, -0.26f, 0.01f);
            bezel(hardware, p, out, 0.03f, steel, false);
            bezel(trim, p, out, 0.03f, coal, true);
        }
        // Gasket, flush locker lids, catches and hinge leaves on the stern quarters.
        const V hatch(0.564f * s, 0.738f, 2.918f);
        roundPart(trim, hatch, {0.183f, 0.009f, 0.119f}, 0.008f, coal);
        roundPart(shell, hatch + up * 0.009f, {0.176f, 0.006f, 0.113f}, 0.005f, pearl);
        for (float dx : {-0.108f, 0.108f})
            solid(hardware, hatch + V(dx, 0.017f, -0.115f), {0.022f, 0.005f, 0.023f}, steel);
        disc(hardware, hatch + V(0, 0.014f, 0.073f), up, 0.021f, 0.004f, steel);
        disc(trim, hatch + V(0, 0.018f, 0.073f), up, 0.011f, 0.003f, coal);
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
        if (s < 0) roundPart(trim, {s * 0.587f, 0.786f, -0.816f}, {0.335f, 0.041f, 0.18f}, 0.04f, coal);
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
        patch(arch, pearl, 72, 16, [&](float t, float v) {
            const float theta = v * 2 * pi;
            const V axis = glm::normalize(curve(std::min(1.f, t + 0.002f)) - curve(std::max(0.f, t - 0.002f)));
            const V across = glm::normalize(glm::cross(axis, V(0, 0, 1)));
            const float chord = 0.061f + 0.104f * (1 - glm::smoothstep(0.f, 0.56f, t)) + 0.121f * std::exp(-t * 36);
            return curve(t) + across * 0.034f * std::cos(theta) + glm::cross(across, axis) * chord * std::sin(theta);
        });
        roundPart(arch, {s * 1.02f, 0.757f, 1.31f}, {0.061f, 0.027f, 0.208f}, 0.026f, steel);

        // The two fittings sit on the shoulders of the tow arch. Each pane
        // wraps from the forward face to its own side, with a solid back.
        const V p = sidelight(s);
        const auto band = [&](float lo, float hi, float r0, float r1, V tint) {
            patch(arch, tint, 24, 1, [&](float u, float v) {
                const float a = u * 2 * pi, r = glm::mix(r0, r1, v);
                return p + V(r * std::cos(a), glm::mix(lo, hi, v), -0.84f * r * std::sin(a));
            });
        };
        band(-0.049f, -0.021f, 0.064f, 0.057f, coal);
        band(-0.021f, -0.016f, 0.057f, 0.053f, steel);
        band(-0.016f, 0.016f, 0.049f, 0.049f, coal);
        band(0.016f, 0.024f, 0.056f, 0.051f, steel);
        band(0.024f, 0.031f, 0.051f, 0.f, pewter);
        const auto pane = [&](Mesh& mesh, float radius, V tint) {
            patch(mesh, tint, 12, 1, [&](float u, float v) {
                const float a = (s < 0 ? u : 1 - u) * 0.61f * pi - 0.13f;
                return p + V(s * radius * std::sin(a), (v - 0.5f) * 0.032f, -0.84f * radius * std::cos(a));
            });
        };
        pane(arch, 0.051f, lensColor(s) * 0.29f);
        pane(sidelights[s < 0 ? 0 : 1], 0.053f, V(1));
    }

    void lamps() {
        // Low-profile all-round lantern on the arch. The cap and foot screen
        // the ends of the diffuser when looking down or up at the boat.
        const auto band = [&](Mesh& mesh, V tint, float lo, float hi, float r0, float r1) {
            patch(mesh, tint, 24, 1, [&](float u, float v) {
                const float a = u * 2 * pi, r = glm::mix(r0, r1, v);
                return archLamp + V(r * std::cos(a), glm::mix(lo, hi, v), -r * std::sin(a));
            });
        };
        band(arch, coal, -0.058f, -0.024f, 0.052f, 0.046f);
        band(arch, steel, -0.024f, -0.018f, 0.046f, 0.042f);
        band(arch, pewter, -0.018f, 0.018f, 0.038f, 0.038f);
        band(lenses, milk, -0.018f, 0.018f, 0.04f, 0.04f);
        band(arch, coal, 0.018f, 0.026f, 0.044f, 0.044f);
        band(arch, steel, 0.026f, 0.034f, 0.044f, 0.f);

        // A shielded docking lamp faces forward. Only its three inset panes
        // emit light, leaving a dark gasket and a polished rim around them.
        roundPart(hardware, bowLamp + aft * 0.064f, {0.095f, 0.039f, 0.062f}, 0.019f, steel);
        roundPart(hardware, bowLamp, {0.079f, 0.029f, 0.008f}, 0.007f, coal);
        for (int i = -1; i <= 1; ++i)
            solid(lenses, bowLamp + V(i * 0.046f, 0, -0.009f), {0.020f, 0.013f, 0.002f}, milk);

        // Flush transom wash, clear of the steering leg.
        roundPart(hardware, sternLamp - aft * 0.012f, {0.079f, 0.029f, 0.021f}, 0.014f, steel);
        roundPart(hardware, sternLamp + aft * 0.008f, {0.067f, 0.021f, 0.006f}, 0.005f, coal);
        for (float side : {-1.f, 1.f})
            solid(lenses, sternLamp + V(side * 0.032f, 0, 0.015f), {0.026f, 0.009f, 0.002f}, milk);
    }

    void cockpit() {
        for (int i = -7; i <= 7; ++i) {
            const float half = std::abs(i) < 3 ? 1.77f : 1.01f;
            solid(teak, {i * 0.105f, 0.119f, 1.526f - half}, {0.0495f, 0.006f, half},
                  V(0.42f, 0.238f, 0.107f) * (0.94f + 0.14f * std::sin(i * 7.03f)));
        }
        roundPart(shell, {0, 0.23f, 1.952f}, {0.835f, 0.145f, 0.452f}, 0.056f, pearl);
        for (int k = -1; k <= 1; ++k) {
            const float x = k * 0.55f;
            roundPart(trim, {x, 0.431f, 1.882f}, {0.273f, 0.089f, 0.369f}, 0.067f, milk);
            roundPart(trim, {x, 0.567f, 2.26f}, {0.273f, 0.222f, 0.087f}, 0.072f, leather, 0.25f);
        }
        for (float s : {-1.f, 1.f}) {
            const V p(0.413f * s, 0.76f, 2.57f);
            roundPart(trim, p, {0.409f, 0.085f, 0.194f}, 0.067f, milk);
            tube(trim, seam, 0.005f, 3, [&](float t) { return p + V(0.689f * (t - 0.5f), 0.085f, 0.077f); });
        }
    }
    // The leg, cowl and steering yoke pivot together. Fixed clamps, hydraulic
    // ram and rigging stay on the transom. Metres in the hull's local frame.
    void outboard() {
        constexpr V graphite{0.027f, 0.035f, 0.044f}, black{0.007f, 0.009f, 0.012f}, alloy{0.38f, 0.42f, 0.45f};
        for (float s : {-1.f, 1.f}) {
            const float x = s * 0.153f;
            roundPart(hardware, {x, 0.426f, 3.159f}, {0.039f, 0.246f, 0.078f}, 0.023f, pewter, -0.16f);
            solid(hardware, {x, 0.529f, 3.279f}, {0.028f, 0.11f, 0.132f}, pewter);
            for (float y : {0.305f, 0.604f})
                disc(hardware, {x, y, 3.25f + 0.16f * (y - 0.426f)}, aft, 0.023f, 0.013f, steel, 6);
        }
        disc(hardware, {-0.24f, 0.555f, 3.284f}, right, 0.037f, 0.48f, steel);
        disc(hardware, {-0.142f, 0.555f, 3.284f}, right, 0.052f, 0.284f, coal);
        for (float s : {-1.f, 1.f}) {
            const V foot(s * 0.327f, 0.731f, 2.964f);
            disc(hardware, foot, up, 0.049f, 0.026f, coal);
            tube(
                trim, coal, s > 0 ? 0.026f : 0.018f, 23,
                [=](float t) {
                    const V a = glm::mix(foot, V(s * 0.36f, 1.08f, 3.012f), t);
                    const V b = glm::mix(V(s * 0.36f, 1.08f, 3.012f), V(s * 0.085f, 0.753f, 3.459f), t);
                    return glm::mix(a, b, t);
                },
                right);
        }

        // Soft rectangular waterlines with a swept shoulder and a recessed
        // air intake. Close the top with a shallow crown, leaving a polished lip.
        struct Station {
            float y, x, z, centre, rake;
        };
        static constexpr Station rings[] = {{-0.737f, 0.009f, 0.06f, 3.72f, 0},       {-0.50f, 0.018f, 0.15f, 3.633f, 0},
                                     {-0.248f, 0.050f, 0.16f, 3.61f, 0},       {-0.145f, 0.079f, 0.222f, 3.635f, 0},
                                     {0.219f, 0.108f, 0.185f, 3.599f, 0},      {0.414f, 0.126f, 0.216f, 3.59f, 0},
                                     {0.477f, 0.168f, 0.289f, 3.624f, 0.018f}, {0.56f, 0.242f, 0.362f, 3.668f, 0.043f},
                                     {0.621f, 0.254f, 0.383f, 3.678f, 0.031f}, {0.632f, 0.249f, 0.378f, 3.678f, 0.031f},
                                     {0.643f, 0.255f, 0.385f, 3.678f, 0.031f}, {0.756f, 0.276f, 0.393f, 3.679f, 0.033f},
                                     {1.033f, 0.277f, 0.384f, 3.69f, 0.016f},  {1.097f, 0.264f, 0.357f, 3.687f, 0.023f},
                                     {1.126f, 0.238f, 0.326f, 3.68f, 0.032f},  {1.168f, 0.23f, 0.305f, 3.675f, 0.039f},
                                     {1.179f, 0.25f, 0.346f, 3.69f, 0.035f},   {1.189f, 0.251f, 0.348f, 3.69f, 0.035f},
                                     {1.207f, 0.244f, 0.339f, 3.69f, 0.036f},  {1.24f, 0.19f, 0.25f, 3.71f, 0.022f},
                                     {1.253f, 0.10f, 0.146f, 3.71f, 0.011f},   {1.26f, 0.0001f, 0.0001f, 3.71f, 0}};
        const auto section = [](Station r, float t) {
            const float a = 2 * pi * t;
            const float x = std::cos(a), z = std::sin(a);
            const float k = 1.f / std::sqrt(std::sqrt(x * x * x * x + z * z * z * z));
            return V(r.x * x * k * (0.96f - 0.046f * z), r.y + z * k * r.rake, r.centre + r.z * z * k);
        };
        for (int j = 1; j < int(std::size(rings)); ++j) {
            const V paint = j == 17                                       ? alloy
                            : (j == 9 || j == 10 || (j >= 14 && j <= 16)) ? black
                            : j >= 18                                     ? graphite * 1.65f
                                                                          : graphite;
            patch(motor, paint, 1, 32,
                  [&](float u, float v) { return glm::mix(section(rings[j - 1], v), section(rings[j], v), u); });
        }
        // Pinstripes follow the rounded sides of the cowl.
        for (float s : {-1.f, 1.f}) {
            for (int stripe = 0; stripe < 2; ++stripe) {
                patch(motor, stripe ? alloy : V(0.52f, 0.108f, 0.027f), 18, 1, [&](float u, float v) {
                    const float t = (u - 0.5f) * 0.303f;
                    const float a = s > 0 ? t : 0.5f - t;
                    const float k = 0.36f + 0.364f * u + 0.088f * stripe + v * (0.086f - 0.063f * u);
                    return glm::mix(section(rings[11], a), section(rings[12], a), k) + s * 0.0028f * right;
                });
            }
        }
        for (int j = 0; j < 4; ++j)
            solid(motor, {0, 0.748f + 0.026f * j, 4.072f}, {0.108f - 0.009f * j, 0.006f, 0.006f}, black);
        roundPart(motor, {0, -0.234f, 3.68f}, {0.133f, 0.013f, 0.315f}, 0.012f, graphite);
        patch(motor, graphite, 12, 16, [](float u, float v) {
            const float r = 0.078f * std::sin(pi * 0.71f * u);
            return V(r * std::cos(2 * pi * v), -0.472f - r * std::sin(2 * pi * v), 3.29f + 0.493f * u);
        });
        disc(prop, shaft - aft * 0.068f, aft, 0.063f, 0.145f, alloy);
        disc(prop, shaft + aft * 0.077f, aft, 0.048f, 0.003f, black);
        for (int j = 0; j < 3; ++j)
            patch(prop, steel, 10, 7, [&](float u, float v) {
                const float chord = std::sin(pi * (0.22f + 0.78f * u)) * (v - 0.5f);
                const float a = 2 * pi * j / 3 + 0.69f * u + 0.87f * chord;
                const float r = 0.055f + 0.139f * u;
                return shaft + V(r * std::cos(a), r * std::sin(a), 0.041f * u + 0.103f * chord);
            });
    }

    static void disc(Mesh& dst, V c, V axis, float radius, float depth, V tint, int sides = 20) {
        const V a = glm::normalize(glm::cross(axis, std::abs(axis.y) > 0.9f ? right : up)), b = glm::cross(axis, a);
        const auto rim = [=](float t) { return radius * (a * std::cos(t * 2 * pi) + b * std::sin(t * 2 * pi)); };
        patch(dst, tint, sides, 1, [&](float u, float v) { return c + rim(u) + v * depth * axis; });
        patch(dst, tint, 1, sides, [&](float u, float v) { return c + u * rim(v) + depth * axis; });
    }
    void helm() {
        // The binnacle, dial faces, spokes and needle pivots share the same rake.
        const V axis = wheelAxis(), vertical = glm::cross(axis, right);
        roundPart(shell, {0.583f, 0.812f, -0.826f}, {0.328f, 0.145f, 0.147f}, 0.064f, pearl, -rake);
        roundPart(trim, {0.583f, 0.832f, -0.703f}, {0.308f, 0.117f, 0.043f}, 0.034f, coal, -rake);
        roundPart(trim, {0.583f, 0.953f, -0.746f}, {0.327f, 0.022f, 0.132f}, 0.019f, coal, -0.12f);
        for (int j = 0; j < 3; ++j) {
            const V c = dials[j];
            const float r = j < 2 ? 0.068f : 0.047f;
            disc(hardware, c - axis * 0.026f, axis, r, 0.022f, steel, 28);
            disc(trim, c - axis * 0.005f, axis, r - 0.007f, 0.006f, coal, 28);
            tube(
                hardware, steel, 0.003f, 28,
                [=](float t) {
                    return c + (r - 0.005f) * (right * std::cos(2 * pi * t) + vertical * std::sin(2 * pi * t));
                },
                axis);
            for (int k = 0; k <= 24; ++k) {
                const float a = pi * (1.24f - 1.48f * k / 24.f);
                const V d = right * std::cos(a) + vertical * std::sin(a);
                const V centre = c + axis * 0.002f + d * (r - 0.014f);
                const V half = glm::cross(axis, d) * (k % 4 == 0 ? 0.0022f : 0.001f);
                patch(trim, k > 20 && j == 0 ? V(0.82f, 0.108f, 0.031f) : milk, 1, 1, [=](float u, float v) {
                    return centre - d * ((1 - u) * (k % 4 == 0 ? 0.011f : 0.005f)) + half * (2 * v - 1);
                });
            }
            disc(hardware, c, axis, 0.006f, 0.009f, steel, 10);
        }
        // Fuel level on the small dial, two live pointers on the large dials.
        tube(
            trim, {0.96f, 0.128f, 0.02f}, 0.002f, 1,
            [&](float t) { return dials[2] + axis * 0.005f + t * (right * 0.023f + vertical * 0.017f); }, axis);
        solid(needle, {0.024f, 0, 0.005f}, {0.029f, 0.0021f, 0.001f}, V(0.99f, 0.098f, 0.018f));
        for (int k = 0; k < 4; ++k) {
            const V p(0.716f + k * 0.034f, 0.791f, -0.621f);
            solid(hardware, p, {0.013f, 0.018f, 0.009f}, pewter);
            solid(trim, p + aft * 0.01f, {0.009f, 0.014f, 0.005f}, coal);
            solid(trim, p + aft * 0.016f + up * 0.008f, {0.005f, 0.0015f, 0.002f}, milk);
        }
        disc(hardware, hub - axis * 0.29f, axis, 0.04f, 0.25f, pewter);
        disc(wheel, hub - axis * 0.058f, axis, 0.051f, 0.071f, steel);
        disc(wheel, hub + axis * 0.013f, axis, 0.038f, 0.009f, coal);
        disc(wheel, hub + axis * 0.022f, axis, 0.012f, 0.002f, steel, 12);
        const auto rim = [&](float t) { return right * std::cos(t) + vertical * std::sin(t); };
        tube(wheel, coal, 0.017f, 52, [&](float t) { return hub + rim(2 * pi * t) * 0.164f; }, axis);
        tube(wheel, steel, 0.0035f, 52, [&](float t) { return hub + rim(2 * pi * t) * 0.15f + axis * 0.009f; }, axis);
        for (float a : {0.15f, pi - 0.15f, 1.5f * pi}) {
            const V d = rim(a), across = glm::cross(axis, d);
            for (float s : {-1.f, 1.f})
                tube(
                    wheel, steel, 0.008f, 5,
                    [&](float t) {
                        return hub + d * (0.036f + 0.125f * t) + across * (s * (0.009f + 0.014f * t)) -
                               axis * 0.021f * (1.f - t);
                    },
                    axis);
            disc(wheel, hub + d * 0.044f + axis * 0.013f, axis, 0.0045f, 0.002f, pewter, 6);
        }
        roundPart(hardware, {0.886f, 0.603f, -0.202f}, {0.044f, 0.076f, 0.143f}, 0.036f, pewter);
        disc(hardware, {0.853f, 0.62f, -0.202f}, -right, 0.05f, 0.035f, steel);
        tube(lever, steel, 0.014f, 1, [&](float t) { return throttlePivot + V(0, t * 0.143f, -0.019f * t); }, right);
        roundPart(lever, throttlePivot + V(0, 0.148f, -0.019f), {0.036f, 0.028f, 0.051f}, 0.024f, coal);
        disc(lever, throttlePivot + V(-0.034f, 0.149f, -0.019f), -right, 0.012f, 0.004f, V(0.71f, 0.041f, 0.012f));
    }
};
} // namespace demo
