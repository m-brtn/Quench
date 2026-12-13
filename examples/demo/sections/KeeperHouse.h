#pragma once

// Exposed Gulf coast timber house. The porch faces -Z. Set the floor above
// storm water, with a braced undercroft and a stair down the west side.
#include "BoatBuilder.h"

namespace demo {
struct KeeperHouse : BoatBuilder {
    Mesh timber, hardware;
    static constexpr V up{0, 1, 0}, right{1, 0, 0}, back{0, 0, 1};
    static constexpr V pine{0.232f, 0.162f, 0.11f}, ash{0.419f, 0.381f, 0.31f}, sill{0.549f, 0.521f, 0.421f};
    static constexpr V seafoam{0.139f, 0.267f, 0.217f}, tar{0.036f, 0.032f, 0.029f}, zinc{0.142f, 0.153f, 0.147f};
    static constexpr V lamp{0.37f, 4.89f, -3.69f};
    static float weather(int i) { return 0.83f + 0.12f * std::sin(i * 35.189f + 0.75f) + 0.085f * std::sin(i * 5.47f); }
    void box(V p, V half, V tint) { solid(timber, p, half, tint); }
    // Cut square stock along a segment with the depth axis in the vertical plane.
    void beam(V a, V b, float w, float d, V tint) {
        const V axis = glm::normalize(b - a);
        const V x = glm::normalize(glm::cross(axis, std::abs(axis.y) > 0.99f ? back : up));
        const V z = glm::cross(x, axis);
        const auto first = timber.vertices.size();
        box(V(0), {w, 0.5f * glm::distance(a, b), d}, tint);
        for (auto k = first; k < timber.vertices.size(); ++k) {
            auto& v = timber.vertices[k];
            const auto rotate = [&](V p) { return x * p.x + axis * p.y + z * p.z; };
            v.position = (a + b) * 0.5f + rotate(v.position);
            v.normal = rotate(v.normal);
            v.tangent = glm::vec4(rotate(V(v.tangent)), 1);
        }
    }
    void rail(V a, V b, int bays, bool sharedStart = false, bool sharedEnd = false) {
        for (int j = 0; j <= bays; ++j) {
            const V p = glm::mix(a, b, float(j) / bays);
            if (!(j == 0 && sharedStart) && !(j == bays && sharedEnd)) {
                box(p + up * 0.49f, {0.057f, 0.58f, 0.057f}, pine * weather(j));
                box(p + up * 1.08f, {0.071f, 0.017f, 0.071f}, ash);
                for (float y : {0.17f, 0.96f}) box(p + up * y, {0.011f, 0.011f, 0.063f}, tar);
            }
            if (j == bays) break;
            for (int k = 1; k < 10; ++k) {
                const V slat = glm::mix(a, b, (j + 0.1f * k) / bays);
                const float drift = 0.082f * (weather(k + 11 * j) - 0.83f);
                beam(slat + up * 0.16f, slat + up * 0.96f + right * drift, 0.021f, 0.021f, pine * weather(10 * j + k));
            }
        }
        for (float h : {0.17f, 0.97f}) beam(a + up * h, b + up * h, 0.054f, 0.039f, pine);
    }
    // Two equal flights share an intermediate landing. The last rise in each
    // flight is the drop to the next deck, so only seven treads need cutting.
    static constexpr int rises = 8;
    static constexpr float deck = 2.77f, rise = deck / (2 * rises), run = 0.312f;
    static constexpr float outer = -5.97f, inner = -4.53f, centreX = (inner + outer) * 0.5f;
    static constexpr float start = -3.7275f, span = (rises - 1) * run, landing = start + span, leave = landing + 1.4f;
    static constexpr glm::vec2 foot{centreX, leave + span};

    void stair() {
        for (float x : {inner, outer}) {
            const V a{x, deck, start}, b{x, deck * 0.5f, landing}, c{x, deck * 0.5f, leave}, d{x, 0, foot.y};
            for (V head : {a, c}) {
                const V toe = head + back * span - up * (rises * rise);
                beam(head - up * 0.218f, toe - up * 0.045f, 0.072f, 0.132f, ash * 0.87f);
            }
            rail(a, b, 2, true);
            rail(b, c, 1, true, true);
            rail(c, d, 2);
            beam(b - up * 0.172f, c - up * 0.172f, 0.087f, 0.11f, ash);
            for (V p : {b, c}) box(p - up * 0.96f, {0.102f, 0.705f, 0.102f}, ash * 0.77f);
        }
        for (int i = 0; i < 8; ++i)
            box({centreX, deck * 0.5f - 0.032f, landing + 0.175f * (i + 0.5f)}, {0.78f, 0.032f, 0.085f},
                pine * weather(i));
        for (int j = 0; j < 2; ++j) {
            const float top = deck - j * rises * rise, z = j == 0 ? start : leave;
            for (int i = 0; i < rises - 1; ++i) {
                const float y = top - rise * (i + 1);
                for (float s : {0.25f, 0.75f})
                    box({centreX, y - 0.036f, z + run * (i + s)}, {0.775f, 0.036f, run * 0.245f},
                        pine * weather(i + 7 * j) * 1.21f);
            }
        }
        // Diagonal lattice between the posts below the landing.
        for (float side : {-1.f, 1.f})
            for (int j = -5; j <= 5; ++j) {
                const float mid = 0.186f * j, lo = std::max(-0.49f, mid - 0.59f), hi = std::min(0.49f, mid + 0.59f);
                const auto corner = [&](float t) {
                    return V(outer + 0.015f * side, 0.58f + t, landing + 0.7f + side * (t - mid));
                };
                beam(corner(lo), corner(hi), 0.013f, 0.022f, ash * weather(j));
            }
    }

    void porch() {
        for (float x : {-4.45f, 0.f, 4.45f}) {
            for (float z : {-5.62f, -3.27f, 0.f, 3.27f}) {
                const V p{x, 2.52f, z};
                box(p - up * 2.08f, {0.142f, 2.08f, 0.142f}, ash * 0.78f);
                for (float s : {-1.f, 1.f})
                    if (std::abs(x + s) < 4.5f)
                        beam(p - up * 1.23f, p + right * s * 1.06f - up * 0.13f, 0.085f, 0.09f, ash * 0.74f);
            }
            box({x, 2.42f, -1.16f}, {0.135f, 0.142f, 4.97f}, pine);
        }
        // The narrow side walk ends at the stair head. Keep the floor and
        // joists clear of both flights and carry the outer corner on a pile.
        for (int j = 0; j <= 13; ++j) box({j * 0.72f - 4.32f, 2.625f, -1.18f}, {0.045f, 0.085f, 5.f}, pine * 0.72f);
        for (float x : {outer, -5.18f}) box({x, 2.625f, -4.95f}, {0.054f, 0.085f, 1.22f}, pine);
        for (int j = 0; j < 57; ++j) {
            const float left = j < 14 ? outer - 0.09f : -4.37f;
            box({(left + 5.22f) * 0.5f, 2.74f, -6.09f + 0.175f * j}, {(5.22f - left) * 0.5f, 0.03f, 0.084f},
                pine * weather(j));
        }
        for (float z : {start - 0.11f, -6.1f}) {
            box({outer, 0.98f, z}, {0.137f, 1.46f, 0.137f}, ash * 0.8f);
            box({outer + 0.8f, 2.45f, z}, {0.92f, 0.123f, 0.13f}, ash);
            beam({outer, 1.43f, z}, {outer + 0.91f, 2.41f, z}, 0.079f, 0.078f, ash);
        }
        box({outer, 2.48f, -4.96f}, {0.114f, 0.13f, 1.24f}, ash);
        box({-0.42f, 2.58f, -6.18f}, {5.65f, 0.153f, 0.056f}, pine);
        rail({outer, deck, -6.1f}, {5.13f, deck, -6.1f}, 7);
        rail({outer, deck, -6.1f}, {outer, deck, start}, 2, true);
        box({inner, deck + 0.47f, start}, {0.062f, 0.58f, 0.062f}, pine);
        rail({5.13f, deck, -6.1f}, {5.13f, deck, 3.74f}, 6, true);
        rail({-4.27f, deck, 3.74f}, {5.13f, deck, 3.74f}, 6, false, true);
        stair();
    }
    void window(V p, V n) {
        const V t = glm::cross(n, up);
        const auto part = [&](float x, float y, float inset, float w, float h, float depth, V tint) {
            box(p + x * t + y * up + inset * n, glm::abs(t) * w + up * h + glm::abs(n) * depth, tint);
        };
        part(0, 0, 0.029f, 0.752f, 0.825f, 0.048f, tar);
        part(0, 0, 0.082f, 0.69f, 0.768f, 0.01f, {0.023f, 0.044f, 0.051f});
        for (float sign : {-1.f, 1.f}) {
            part(sign * 0.742f, 0, 0.115f, 0.047f, 0.84f, 0.045f, sill);
            part(0, sign * 0.798f, 0.112f, 0.714f, 0.044f, 0.054f, sill);
        }
        part(0, -0.847f, 0.146f, 0.856f, 0.036f, 0.127f, ash);
        part(0, 0.051f, 0.136f, 0.707f, 0.035f, 0.033f, ash);
        part(0, 0.403f, 0.122f, 0.017f, 0.36f, 0.021f, sill);
        for (int j = 0; j < 6; ++j) part(0, 0.696f - 0.073f * j, 0.099f, 0.671f, 0.028f, 0.013f, ash * 0.64f);
    }
    void siding() {
        box({0, 4.26f, 0}, {4.24f, 1.49f, 3.37f}, tar);
        for (float s : {-1.f, 1.f}) {
            for (int j = -22; j <= 22; ++j) {
                const float x = j * 0.19f, h = 0.5f * (3.04f + (4.28f - std::abs(x)) * 0.32f);
                box({x, 2.77f + h, 3.389f * s}, {0.093f, h, 0.039f + 0.009f * weather(5 * j)}, seafoam * weather(j));
            }
            for (int j = -17; j <= 17; ++j)
                box({4.247f * s, 4.29f, j * 0.195f}, {0.042f, 1.522f, 0.096f}, seafoam * weather(j + 6));
            for (float z : {-1.83f, 1.37f}) window({4.29f * s, 4.31f, z}, s * right);
            for (float z : {-3.41f, 3.41f}) box({4.254f * s, 4.287f, z}, {0.078f, 1.522f, 0.072f}, ash);
            window({2.71f * s, 4.2f, -3.44f}, -back);
            window({2.09f * s, 4.23f, 3.44f}, back);
            // Standing seams and a slightly uneven edge to the zinc sheets.
            const V ridge{0, 7.23f, 0}, edge{s * 4.82f, 5.69f, 0};
            const auto sheet = [&](float z, float w, float d, V tint) {
                beam(ridge + back * z, edge + back * z, w, d, tint);
            };
            for (int j = -10; j <= 10; ++j) {
                sheet(j * 0.38f, 0.192f, 0.058f, zinc * (0.78f + 0.23f * weather(j)));
                sheet(j * 0.38f - 0.19f, 0.013f, 0.089f, zinc * 0.73f);
            }
            for (float z : {-3.99f, 3.99f}) sheet(z, 0.046f, 0.113f, ash);
            box(edge - up * 0.044f, {0.047f, 0.106f, 4.03f}, ash);
        }
        box({0, 7.231f, 0}, {0.126f, 0.081f, 4.04f}, zinc);
        box({-0.49f, 3.94f, -3.49f}, {0.684f, 1.17f, 0.067f}, sill);
        box({-0.49f, 3.92f, -3.57f}, {0.585f, 1.15f, 0.034f}, tar);
        box({-0.37f, 3.91f, -3.622f}, {0.456f, 1.13f, 0.024f}, seafoam * 0.46f);
        box({-0.36f, 4.39f, -3.652f}, {0.341f, 0.496f, 0.015f}, tar);
        box(lamp + back * 0.12f, {0.074f, 0.174f, 0.16f}, tar);
        box(lamp + up * 0.113f, {0.146f, 0.033f, 0.143f}, zinc);
    }
    void fitOut() {
        // Breaker box, drip loop, conduit and vent slats under the gable.
        box({0.91f, 4.14f, -3.53f}, {0.24f, 0.341f, 0.124f}, zinc);
        box({0.91f, 4.14f, -3.66f}, {0.209f, 0.31f, 0.016f}, ash * 0.54f);
        box({0.76f, 4.16f, -3.691f}, {0.021f, 0.063f, 0.021f}, tar);
        box({0.97f, 5.47f, -3.504f}, {0.024f, 1.04f, 0.024f}, zinc);
        box({0.93f, 3.22f, -3.51f}, {0.027f, 0.59f, 0.027f}, zinc);
        tube(hardware, tar, 0.016f, 18, [](float t) {
            return V(glm::mix(0.97f, 4.24f, t), 6.49f - 0.91f * t - 0.26f * std::sin(t * pi), -3.54f);
        });
        box({0, 6.12f, -3.48f}, {0.39f, 0.36f, 0.039f}, tar);
        for (int j = 0; j < 7; ++j) box({0, 5.82f + 0.098f * j, -3.54f}, {0.37f, 0.031f, 0.052f}, zinc);
        // Receiving dish clamped outside the upper newel.
        const V axis = glm::normalize(V(-0.84f, 0.42f, -0.52f)), a = glm::normalize(glm::cross(up, axis)),
                b = glm::cross(axis, a);
        const V centre{outer - 0.32f, deck + 0.47f, start + 0.19f};
        beam({outer, deck + 0.45f, start}, centre, 0.038f, 0.042f, zinc);
        for (float side : {-1.f, 1.f})
            patch(hardware, side > 0 ? sill : zinc, 6, 36, [=](float u, float v) {
                const float r = 0.004f + 0.474f * u;
                return centre + (0.49f * r * r + side * 0.008f) * axis +
                       r * (a * std::cos(v * 2 * pi) + b * side * std::sin(v * 2 * pi));
            });
        beam(centre - 0.408f * b + 0.094f * axis, centre + axis * 0.39f, 0.012f, 0.012f, zinc);
        box(centre + axis * 0.39f, V(0.048f), tar);
        const V post{7.7f, 6.59f, -7.3f};
        box(post - up * 3.48f, {0.09f, 3.54f, 0.093f}, pine * 0.53f);
        box(post - up * 0.18f, {0.56f, 0.073f, 0.083f}, ash);
        for (float s : {-1.f, 1.f}) {
            const V start = post + right * s * 0.46f, end{4.27f, 5.74f, -2.f + s * 0.34f};
            box(start - up * 0.033f, {0.044f, 0.127f, 0.044f}, tar);
            tube(hardware, tar, 0.013f, 18,
                 [=](float t) { return glm::mix(start, end, t) - up * t * (1 - t) * (1.77f + s * 0.32f); });
        }
        // Split the cloth at each woven stripe. The bottom edge hangs
        // unevenly on either side of the cap rail.
        for (int j = 0; j < 2; ++j)
            for (int k = 0; k < 11; ++k) {
                const V tint = k % 3 == 0 ? sill : (j ? V(0.082f, 0.197f, 0.147f) : V(0.053f, 0.105f, 0.158f));
                patch(timber, tint, 4, 16, [=](float u, float v) {
                    const float t = (k + u) / 11;
                    const float fold = std::sin(t * 22 + v * 1.7f + j) * 0.024f;
                    const float q = glm::clamp((v - 0.5f) * 9.f, -1.f, 1.f);
                    return V((j ? 2.03f : -2.96f) + t * 0.962f + v * 0.052f,
                             3.84f - std::abs(v - 0.5f) * (v > 0.5f ? 1.49f : 0.79f) + fold * 0.56f,
                             -6.1f - q * (0.104f + fold));
                });
            }
        for (float x : {-3.54f, 1.49f}) {
            for (float s : {-1.f, 1.f}) {
                box({x + s * 0.29f, 3.01f, -4.82f}, {0.029f, 0.245f, 0.032f}, ash);
                beam({x + s * 0.29f, 2.77f, -4.32f}, {x + s * 0.29f, 3.82f, -4.19f}, 0.033f, 0.031f, ash);
            }
            for (int j = 0; j < 6; ++j) {
                box({x, 3.23f, -4.31f - j * 0.1f}, {0.347f, 0.03f, 0.046f}, pine);
                box({x, 3.33f + j * 0.089f, -4.285f + j * 0.012f}, {0.323f, 0.039f, 0.02f}, ash);
            }
        }
        // Slatted store under the sheltered end.
        for (int i = 0; i < 36; ++i)
            box({-4.28f + i * 0.117f, 1.1f, -3.37f}, {0.042f, 1.26f, 0.032f}, pine * weather(i) * 0.46f);
    }
    KeeperHouse() {
        porch();
        siding();
        fitOut();
    }
};
} // namespace demo
