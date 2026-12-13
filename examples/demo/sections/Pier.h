#pragma once

#include "BoatBuilder.h"
#include "Demo.h"

#include <tuple>
#include <vector>

namespace demo {

// Metres from the beach, along -Z. The deck surface is at local y = 0.
// One opaque mesh. Vertex alpha selects the finish in sand.hlsl.
struct Pier : private BoatBuilder {
    static constexpr float length = 60.f, halfWidth = 1.2f;
    Mesh mesh;
    std::vector<V> lanterns;

    void mainPier() {
        deck();
        for (int j = 0; j <= bays; ++j) {
            const float z = station(j);
            // The transverse bearers sit below the stringers and into both piles.
            solid(mesh, {0, -0.36f, z}, {1.38f, 0.102f, 0.085f}, timber * 0.64f);
            mark(Beam);
            for (float side : {-1.f, 1.f}) pile(side, j);
        }
        // Keep the berthing edge clear and leave the last bay open for the ladder.
        for (int j = 0; j < bays - 1; ++j) {
            const V a = eyes[j], b = eyes[j + 1];
            const float sag = rng.uniform(0.26f, 0.39f);
            pipe(Rope, hemp, 0.026f, 16, up, [=](float t) { return glm::mix(a, b, t) - up * (4 * t * (1 - t) * sag); });
        }
        for (float side : {-1.f, 1.f}) {
            for (int j : {2, 5, 8, 9}) cleat({side * 0.973f, 0.f, station(j) - 1.24f});
            for (int j : {3, 5, 7, 8, 9}) fender(side, station(j), 1.31f, 0.16f);
        }
        ladder({-0.48f, 0, -length});
        ring({0.7f, 0, -length});
        coil({-0.8f, 0, -length + 1.48f});
        serviceBay();
        fishingSpot();
        diveGear({-0.82f, 0, -56.71f});
        bucket({0.91f, 0, -52.97f});
        // A loose bight runs back from the last pile along the deck.
        const V pileTop(1.31f, 0.19f, station(9));
        pipe(Rope, hemp * 0.71f, 0.015f, 12, along,
             [=](float t) { return pileTop + V(-0.15f - 0.35f * t, -0.17f * (2 * t - t * t), -0.56f * t); });
        pipe(Rope, hemp * 0.71f, 0.015f, 76, up, [=](float t) {
            const float a = 2 * pi * t;
            return pileTop + V(-0.82f + 0.32f * std::cos(a) - 0.25f * t, -0.17f + 0.032f * std::pow(t, 12.f),
                               -0.56f - 0.535f * std::sin(a));
        });
        pipe(Rope, hemp * 0.71f, 0.015f, 30, up, [=](float t) {
            return pileTop + V(-0.75f + 0.28f * std::sin(2 * pi * t), -0.17f + 0.032f * std::max(0.f, 1.f - 8 * t),
                               -0.56f - 1.77f * t);
        });
    }

    // A T landing. The same layout serves the village and the longer
    // boardwalks in the sound, including the offset heads under the shelters.
    void landing(float reach, float offset, float span, float depth, bool village, std::uint32_t seed) {
        rng.state = seed;
        const V c = timber * rng.uniform(0.64f, 1.02f) + V(0.035f, 0.038f, 0.043f);
        const float width = village ? 1.09f : 1.12f;
        const float walk = reach - depth;
        run(width, walk, c);
        const int intervals = std::max(1, int(std::ceil((walk - 1.42f) / 4.3f)));
        const float railSide = seed % 2 ? -1.f : 1.f;
        V previous{};
        for (int j = 0; j <= intervals; ++j) {
            const float z = -0.76f - (walk - 1.42f) * j / intervals;
            bearer(width, z, c);
            for (float side : {-1.f, 1.f}) {
                const V foot(side * (width + 0.081f), 0, z);
                const V head = post(foot, c, rng.uniform(0.62f, 0.81f), !village);
                if (side != railSide) continue;
                const V eye = head - 0.128f * up;
                if (j > 0) {
                    const float slack = rng.uniform(0.16f, 0.31f);
                    pipe(
                        Rope, hemp * 0.87f, 0.021f, village ? 12 : 6, up,
                        [=](float t) { return glm::mix(previous, eye, t) - up * (4 * t * (1 - t) * slack); }, 5);
                }
                previous = eye;
            }
        }
        // Keep the walk clear of the posts at the inner edge of the T.
        const V origin(offset + span, 0, -reach);
        const auto first = mesh.vertices.size();
        run(depth, 2 * span, c * 0.93f);
        const int baysAcross = std::max(2, int(std::ceil(2 * span / 4.f)));
        for (int j = 0; j <= baysAcross; ++j) {
            const float z = -0.21f - (2 * span - 0.42f) * j / baysAcross;
            bearer(depth, z, c);
            for (float side : {-1.f, 1.f}) {
                const bool low = side < 0 || (j > 0 && j < baysAcross);
                const V foot(side * (depth - 0.093f), 0, z);
                const V head = post(foot, c, low ? -0.26f : rng.uniform(0.58f, 0.72f), !village);
                if (!low && village) lantern(head);
                if (side > 0 && village) bolt({depth + 0.005f, -0.18f, z}, across, 0.025f);
            }
        }
        for (float s : {-1.f, 1.f}) {
            const float z = -span + s * (span - 0.71f);
            cleat({depth - 0.19f, 0, z});
            if (village || s == railSide) fender(1.f, -span + s * (span - 0.21f), depth - 0.093f, 0.128f);
        }
        turn(first, origin);
        for (auto& socket : lanterns) socket = origin + V(socket.z, socket.y, -socket.x);
        const float front = -reach - depth;
        if (village || seed % 3 == 0) ladder({offset + railSide * 0.31f, 0, front});
        if (village || seed % 4 == 0) ring({offset - railSide * (span - 1.02f), 0, front});
        if (village && span > 3.f) coil({offset + railSide * 1.35f, 0, front + 1.04f});
    }

    void terrace() {
        // Two courses of shorter planks joined over the centre bearer.
        constexpr float half = 11.3f;
        for (float side : {-1.f, 1.f}) {
            const auto first = mesh.vertices.size();
            run(1.32f, 2 * half, timber * (side < 0 ? 0.86f : 0.91f));
            turn(first, {half, 0, side * 1.32f});
        }
        for (int j = -4; j <= 4; ++j) {
            const float x = 2.72f * j;
            solid(mesh, {x, -0.353f, 0}, {0.081f, 0.087f, 2.77f}, timber * 0.48f);
            mark(Stringer);
            post({x, 0, -2.61f}, timber, rng.uniform(0.47f, 0.65f), false);
            post({x, 0, 0}, timber, -0.26f, true);
            bolt({x, -0.35f, -2.77f}, -along, 0.03f);
        }
        const auto first = mesh.vertices.size();
        for (float x : {-10.88f, -5.44f, 8.16f}) fender(1, x, 2.61f, 0.128f);
        turn(first, {});
        ring({-2.1f, 0, -2.64f});
        ladder({3.75f, 0, -2.64f});
        coil({-6.12f, 0, -1.98f});
        diveGear({-9.76f, 0, -1.89f});
        bucket({-5.06f, 0, -2.14f});
    }

private:
    static constexpr int bays = 10;
    static constexpr V up{0, 1, 0}, across{1, 0, 0}, along{0, 0, 1};
    static constexpr V timber{0.33f, 0.228f, 0.141f}, bronze{0.133f, 0.086f, 0.043f}, iron{0.062f, 0.072f, 0.076f},
        zinc{0.40f, 0.434f, 0.445f}, hemp{0.41f, 0.302f, 0.174f}, rubber{0.024f, 0.028f, 0.031f};
    enum Finish { Board, Beam, Stringer, Piling, Metal, Rope, Rubber, Enamel };
    Random rng{0x9137u};
    std::array<V, bays> eyes{};
    std::size_t next = 0;
    static float station(int j) { return -1.f - (length - 1.42f) * float(j) / bays; }
    static V radial(float a) { return V(std::cos(a), 0, std::sin(a)); }
    void mark(Finish finish) {
        while (next < mesh.vertices.size()) {
            auto& v = mesh.vertices[next++];
            v.color.a = (float(finish) + 0.5f) / 8.f;
            const auto p = v.position;
            if (finish == Piling) v.uv = {p.y, p.x + 0.69f * p.z};
            if (finish == Stringer) v.uv = {p.z, p.y + 0.56f * p.x};
            if (finish == Beam) v.uv = {p.x, p.y + 0.56f * p.z};
        }
    }
    // Turn the guards, hoods and pile sleeves about the pile axis.
    void course(Finish finish, V p, V tint, float bottom, float top, float r, float end, int sides = 16) {
        patch(mesh, tint, 1, sides, [=](float u, float v) {
            return p + up * glm::mix(bottom, top, u) + radial(2 * pi * v) * glm::mix(r, end, u);
        });
        mark(finish);
    }
    template <class Path>
    void pipe(Finish finish, V tint, float radius, int steps, V guide, Path at, int sides = 7) {
        const auto first = mesh.vertices.size();
        patch(mesh, tint, steps, sides, [=](float t, float v) {
            const V axis = glm::normalize(at(std::min(1.f, t + 0.001f)) - at(std::max(0.f, t - 0.001f)));
            const V a = glm::normalize(glm::cross(guide, axis)), b = glm::cross(a, axis);
            return at(t) + radius * (a * std::cos(v * 2 * pi) + b * std::sin(v * 2 * pi));
        });
        if (finish == Rope) {
            float arc = 0;
            for (int j = 0; j <= steps; ++j) {
                if (j) arc += glm::length(at(float(j) / steps) - at(float(j - 1) / steps));
                for (int k = 0; k <= sides; ++k) mesh.vertices[first + k * (steps + 1) + j].uv.x = arc;
            }
        }
        mark(finish);
    }
    void rod(V a, V b, float r, V tint) {
        pipe(
            Metal, tint, r, 1, std::abs(a.y - b.y) > 0.01f ? across : up, [=](float t) { return glm::mix(a, b, t); },
            10);
    }
    void bolt(V centre, V out, float radius) {
        const auto start = mesh.vertices.size();
        // A washer and the hexagonal head standing proud of it.
        for (auto [r, t, h, n] : {std::tuple{radius, 0.f, 0.005f, 10}, std::tuple{radius * 0.61f, 0.005f, 0.019f, 6}}) {
            course(Metal, {}, zinc * 0.75f, t, h, r, r, n);
            course(Metal, {}, zinc, h, h, r, 0.0001f, n);
        }
        const V axis = std::abs(out.y) > 0.5f ? across : up;
        const glm::mat3 frame(axis, out, glm::cross(axis, out));
        for (auto i = start; i < mesh.vertices.size(); ++i) {
            auto& v = mesh.vertices[i];
            v.position = centre + frame * v.position;
            v.normal = frame * v.normal;
            v.tangent = glm::vec4(frame * V(v.tangent), 1);
        }
    }

    // Build the head along local -Z and turn it across the approach. This
    // gives the cross deck its own board ends, bearer axes and mooring face.
    void turn(std::size_t first, V origin) {
        const glm::mat3 frame(-along, up, across);
        for (auto i = first; i < mesh.vertices.size(); ++i) {
            auto& v = mesh.vertices[i];
            v.position = origin + frame * v.position;
            v.normal = frame * v.normal;
            v.tangent = glm::vec4(frame * V(v.tangent), v.tangent.w);
        }
    }

    // Smaller landings omit the milled chamfer. The texture still follows each board.
    void run(float width, float span, V color) {
        const int count = std::max(1, int(std::round(span / 0.19f)));
        const float pitch = span / count;
        for (int i = 0; i < count; ++i) {
            const float z = -(i + 0.5f) * pitch;
            const float w = width + rng.uniform(-0.009f, 0.008f);
            const float h = pitch * 0.5f - rng.uniform(0.002f, 0.005f);
            const float y = rng.uniform(-0.003f, 0.003f);
            const V c = color * rng.uniform(0.74f, 1.21f);
            solid(mesh, {0, y - 0.032f, z}, {w, 0.032f, h}, c);
            for (auto k = next; k < mesh.vertices.size(); ++k) {
                auto& v = mesh.vertices[k];
                v.uv = {v.position.x * halfWidth / width, v.position.z - z};
                if (v.normal.y < 0.5f) v.color *= 0.69f;
            }
            mark(Board);
        }
        for (float side : {-1.f, 1.f}) {
            solid(mesh, {side * (width - 0.13f), -0.167f, -span * 0.5f}, {0.066f, 0.103f, span * 0.5f}, color * 0.61f);
            solid(mesh, {side * (width - 0.022f), -0.164f, -span * 0.5f}, {0.027f, 0.10f, span * 0.5f}, color * 0.73f);
            solid(mesh, {side * (width + 0.008f), -0.108f, -span * 0.5f}, {0.012f, 0.032f, span * 0.5f}, color * 0.48f);
            solid(mesh, {side * width * 0.3f, -0.167f, -span * 0.5f}, {0.053f, 0.103f, span * 0.5f}, color * 0.58f);
        }
        mark(Stringer);
    }

    V post(V foot, V color, float height, bool simple) {
        const float r = rng.uniform(0.106f, 0.128f);
        const V head = foot + up * height;
        const int sides = simple ? 8 : 12;
        course(Piling, foot, color * rng.uniform(0.53f, 0.86f), -6.f, height, r * 1.12f, r, sides);
        course(Metal, head, iron, -0.057f, 0, r + 0.008f, r + 0.008f, sides);
        course(Metal, head, iron * 1.4f, 0, 0.018f, r + 0.008f, 0.0001f, sides);
        if (height > 0.38f) {
            if (simple)
                course(Rope, foot, hemp * 0.69f, 0.19f, 0.267f, r + 0.009f, r + 0.009f, sides);
            else
                pipe(
                    Rope, hemp * rng.uniform(0.57f, 0.88f), 0.015f, 35, up,
                    [=](float t) { return foot + up * (0.133f + 0.094f * t) + radial(6 * pi * t) * (r + 0.015f); }, 5);
        }
        return head;
    }
    void bearer(float width, float z, V c) {
        solid(mesh, {0, -0.353f, z}, {width + 0.116f, 0.087f, 0.085f}, c * 0.54f);
        mark(Beam);
    }

    void deck() {
        // Break the upper arrises with a small chamfer. Keep the end grain
        // visible outside the fascia. UVs are in metres from each board centre.
        constexpr int count = 320;
        constexpr float pitch = length / count;
        for (int i = 0; i < count; ++i) {
            const float z = -(i + 0.5f) * pitch;
            const float y = rng.uniform(-0.004f, 0.003f);
            const float w = halfWidth + rng.uniform(-0.011f, 0.009f);
            const float h = pitch * 0.5f - rng.uniform(0.003f, 0.006f);
            const float bevel = rng.uniform(0.004f, 0.009f);
            V c = timber * rng.uniform(0.78f, 1.19f) + V(0.045f, 0.057f, 0.065f);
            if (i % 53 == 7 || i == 289 || i == 301) c = V(0.62f, 0.426f, 0.241f);
            const V centre(0, y, z);
            const auto first = mesh.vertices.size();
            solid(mesh, centre - up * 0.036f, {w, 0.028f, h}, c * 0.68f);
            patch(mesh, c, 1, 1, [&](float u, float v) {
                return centre + V((v * 2 - 1) * (w - bevel), 0, (u * 2 - 1) * (h - bevel));
            });
            for (float side : {-1.f, 1.f}) {
                patch(mesh, c * 0.91f, 1, 1, [&](float u, float v) {
                    return centre + V(side * (2 * u - 1) * (w - v * bevel), 0.008f * (v - 1), side * (h - v * bevel));
                });
                patch(mesh, c * 0.87f, 1, 1, [&](float u, float v) {
                    return centre + V(side * (w - v * bevel), 0.008f * (v - 1), side * (1 - 2 * u) * (h - v * bevel));
                });
            }
            for (auto k = first; k < mesh.vertices.size(); ++k) {
                auto& v = mesh.vertices[k];
                v.uv = {v.position.x, v.position.z - z};
            }
            mark(Board);
        }
        for (float x : {-1.06f, -0.36f, 0.36f, 1.06f})
            solid(mesh, {x, -0.161f, -length * 0.5f}, {0.067f, 0.097f, length * 0.5f - 0.072f}, timber * 0.66f);
        for (float side : {-1.f, 1.f}) {
            for (int j = 0; j < bays; ++j) {
                const float z = -(j + 0.5f) * length / bays;
                solid(mesh, {side * 1.145f, -0.176f, z}, {0.041f, 0.112f, length / (2 * bays) - 0.005f},
                      timber * rng.uniform(0.67f, 0.98f));
                solid(mesh, {side * 1.19f, -0.101f, z}, {0.017f, 0.032f, length / (2 * bays) - 0.005f}, timber * 0.61f);
            }
        }
        mark(Stringer);
        solid(mesh, {0, -0.186f, -length + 0.036f}, {halfWidth, 0.122f, 0.036f}, timber);
        solid(mesh, {0, -0.303f, -length + 0.038f}, {halfWidth, 0.014f, 0.047f}, timber * 0.53f);
        mark(Beam);
        for (float x : {-1.06f, -0.36f, 0.36f, 1.06f})
            for (float y : {-0.113f, -0.22f}) bolt({x, y, -length}, -along, 0.029f);
    }

    void pile(float side, int j) {
        const V foot(side * 1.31f, 0, station(j));
        const float h = rng.uniform(0.75f, 0.87f);
        const float radius = rng.uniform(0.146f, 0.16f);
        const V head = foot + h * up;
        course(Piling, foot, timber * rng.uniform(0.58f, 0.88f), -6, h, radius * 1.08f, radius, 20);
        course(Metal, head, iron, -0.085f, 0, radius + 0.008f, radius + 0.008f);
        course(Metal, head, iron * 1.4f, 0, 0.021f, radius + 0.008f, 0.0001f);
        course(Metal, foot, iron, -0.229f, -0.118f, radius + 0.01f, radius + 0.01f);
        bolt(foot - 0.173f * up + across * (side * (radius + 0.008f)), across * side, 0.036f);
        // Uneven turns of dock line, wound as one continuous helix.
        const float turns = rng.uniform(3.2f, 4.35f);
        pipe(
            Rope, hemp * rng.uniform(0.7f, 1.f), 0.018f, 58, up,
            [=](float t) {
                return foot + up * (0.14f + turns * t * 0.036f) + radial(2 * pi * turns * t) * (radius + 0.016f);
            },
            5);
        if (side < 0 && j < bays) {
            eyes[j] = head - 0.19f * up;
            course(Metal, eyes[j], bronze, -0.042f, 0.042f, radius + 0.006f, radius + 0.006f);
        }
        if (j % 3 == 1) lantern(head);
    }
    void lantern(V head) {
        const V c = head + up * 0.151f;
        lanterns.push_back(c);
        course(Metal, c, bronze, -0.14f, -0.091f, 0.126f, 0.103f);
        course(Metal, c, bronze, -0.091f, -0.091f, 0.103f, 0.001f);
        course(Enamel, c, V(0.44f, 0.389f, 0.266f), -0.091f, 0.091f, 0.074f, 0.074f);
        for (int i = 0; i < 4; i++) {
            const V p = c + 0.1f * radial(i * 0.5f * pi + 0.25f * pi);
            rod(p - 0.091f * up, p + 0.091f * up, 0.008f, bronze);
        }
        course(Metal, c, bronze, 0.09f, 0.09f, 0.001f, 0.148f);
        course(Metal, c, bronze, 0.09f, 0.108f, 0.148f, 0.148f);
        course(Metal, c, bronze * 1.4f, 0.108f, 0.165f, 0.148f, 0.039f);
        course(Metal, c, bronze, 0.165f, 0.18f, 0.039f, 0.0001f);
    }
    void cleat(V p) {
        solid(mesh, p + up * 0.015f, {0.063f, 0.015f, 0.145f}, iron);
        mark(Metal);
        for (float s : {-1.f, 1.f}) {
            rod(p + along * (0.059f * s), p + up * 0.096f + along * (0.081f * s), 0.025f, zinc);
            bolt(p + along * (s * 0.11f) + up * 0.03f, up, 0.014f);
        }
        pipe(Metal, zinc, 0.026f, 10, across, [=](float t) {
            const float a = 2 * t - 1;
            return p + up * (0.095f + 0.033f * a * a) + along * (a * 0.199f);
        });
    }

    // Hang the tyre against the outside of its own pile, with the bottom
    // shoulder at the water. Each turn passes through the centre and over
    // the tread before returning to the dock line wound round the timber.
    void fender(float side, float z, float x, float radius) {
        const V out = side * across, foot = out * x + along * z;
        const V c = foot + out * (radius + 0.125f) - up * rng.uniform(0.51f, 0.59f);
        const auto axis = [](float u) { return V(0, std::cos(2 * pi * u), std::sin(2 * pi * u)); };
        // Crown, shoulder, two moulded cheeks and inner bead.
        const auto first = mesh.vertices.size();
        patch(mesh, rubber, 40, 6, [&](float u, float v) {
            const float a = 2 * v - 1;
            return c + axis(u) * (0.366f - 0.01f * a * a) + across * (0.092f * a);
        });
        mark(Rubber);
        for (auto i = first; i < mesh.vertices.size(); ++i) mesh.vertices[i].color.a = 0.79f;
        for (float sign : {-1.f, 1.f}) {
            patch(mesh, rubber * 0.81f, 40, 7, [&](float u, float v) {
                const float a = pi * v;
                return c + axis(u * sign) * (0.275f + 0.081f * std::cos(a)) +
                       across * sign * (0.092f + 0.023f * std::sin(a));
            });
            mark(Rubber);
        }
        patch(mesh, rubber * 0.44f, 40, 1,
              [&](float u, float v) { return c + axis(u) * 0.194f + across * ((1 - 2 * v) * 0.092f); });
        mark(Rubber);
        for (float sign : {-1.f, 1.f}) {
            const V knot = foot + up * (0.204f + 0.019f * sign) + out * radius + along * sign * 0.054f;
            const V loop = c + along * sign * 0.029f + up * 0.272f;
            pipe(Rope, hemp, 0.015f, 28, along, [&](float t) {
                const float angle = 2 * pi * t;
                const auto round = [](float x) { return std::copysign(std::sqrt(std::abs(x)), x); };
                return loop + out * 0.136f * round(std::sin(angle)) + up * 0.114f * round(std::cos(angle));
            });
            pipe(Rope, hemp, 0.016f, 6, along,
                 [&](float t) { return glm::mix(knot, loop + up * 0.114f, t) - up * (0.008f * std::sin(pi * t)); });
        }
    }

    void ladder(V at) {
        const float x = at.x, z = at.z - 0.21f;
        for (float side : {-1.f, 1.f}) {
            const V edge(x + side * 0.298f, 0, z);
            const V mount = edge + along * 0.52f;
            course(Metal, mount, zinc, 0, 0.032f, 0.081f, 0.081f);
            course(Metal, mount, zinc, 0.032f, 0.032f, 0.081f, 0.015f);
            for (float s : {-1.f, 1.f}) bolt(mount + V(s * 0.054f, 0.032f, 0), up, 0.012f);
            rod(mount, mount + up * 0.48f, 0.026f, zinc);
            pipe(
                Metal, zinc, 0.026f, 20, across,
                [=](float t) { return edge + V(0, 0.48f + 0.26f * std::sin(t * pi), 0.26f * (1 + std::cos(t * pi))); },
                12);
            rod(edge + up * 0.48f, edge - up * 1.66f, 0.026f, zinc);
            rod(edge - up * 0.17f, edge + V(0, -0.17f, 0.22f), 0.024f, zinc);
            solid(mesh, edge + V(0, -0.17f, 0.201f), {0.06f, 0.075f, 0.009f}, zinc);
            mark(Metal);
        }
        for (int j = 1; j <= 6; ++j) {
            const V p(x, -0.262f * j, z);
            solid(mesh, p, {0.299f, 0.019f, 0.065f}, zinc);
            mark(Metal);
            solid(mesh, p + up * 0.022f, {0.232f, 0.006f, 0.048f}, rubber);
            mark(Rubber);
        }
    }

    void ring(V at) {
        const V c = at + V(0, 0.59f, 0.163f);
        solid(mesh, c + V(0, -0.092f, 0.124f), {0.047f, 0.503f, 0.047f}, timber);
        mark(Piling);
        solid(mesh, c + V(0, 0.286f, 0.076f), {0.185f, 0.028f, 0.044f}, iron);
        solid(mesh, c + V(0, -0.569f, 0.124f), {0.106f, 0.021f, 0.102f}, iron);
        mark(Metal);
        for (float s : {-1.f, 1.f}) {
            bolt(c + V(s * 0.076f, -0.546f, 0.124f), up, 0.018f);
            rod(c + V(s * 0.107f, 0.2f, 0.11f), c + V(s * 0.107f, 0.2f, -0.068f), 0.013f, iron);
        }
        const auto dir = [](float a) { return V(std::cos(a), std::sin(a), 0); };
        for (int k = 0; k < 4; ++k) {
            const float start = k * 0.5f * pi;
            for (int j = 0; j < 2; ++j) {
                const V tint = j ? V(0.85f, 0.095f, 0.021f) : V(0.87f, 0.821f, 0.681f);
                pipe(
                    Enamel, tint, 0.074f, j ? 12 : 4, along,
                    [=](float t) {
                        return c + 0.263f * dir(start + (j ? 0.19f + (pi * 0.5f - 0.38f) * t : 0.38f * t - 0.19f));
                    },
                    12);
            }
            pipe(Rope, hemp, 0.009f, 12, along, [=](float t) {
                return c + (0.329f + 0.045f * std::sin(pi * t)) * dir(start + t * pi * 0.5f) -
                       up * (0.014f * std::sin(pi * t));
            });
        }
    }
    void bucket(V p) {
        course(Metal, p, zinc, 0, 0.294f, 0.124f, 0.158f);
        course(Metal, p, zinc * 0.66f, 0.294f, 0.016f, 0.154f, 0.12f);
        course(Metal, p, zinc, 0.294f, 0.294f, 0.163f, 0.154f);
        course(Metal, p, iron, 0.018f, 0.018f, 0.001f, 0.124f);
        course(Metal, p, zinc, 0.278f, 0.294f, 0.163f, 0.163f);
        pipe(Metal, iron, 0.006f, 16, along,
             [&](float t) { return p + V(0.161f * std::cos(pi * t), 0.226f + 0.187f * std::sin(pi * t), 0); });
    }

    void serviceBay() {
        const V hose(0.024f, 0.095f, 0.056f), blue(0.022f, 0.073f, 0.31f);
        for (float z : {-37.56f, -38.22f}) {
            const V p(-0.826f, 0, z);
            course(Enamel, p, blue, 0, 0.776f, 0.257f, 0.281f, 24);
            for (float y : {0.09f, 0.57f, 0.755f}) course(Enamel, p, blue * 1.24f, y, y + 0.031f, 0.289f, 0.289f, 24);
            course(Enamel, p, blue, 0.786f, 0.786f, 0.289f, 0.269f, 24);
            course(Enamel, p, blue * 0.61f, 0.786f, 0.71f, 0.269f, 0.268f, 24);
            course(Rubber, p, rubber, 0.715f, 0.715f, 0.281f, 0.001f);
            pipe(Rope, hemp * 0.68f, 0.018f, 98, up, [=](float t) {
                return p + radial(10 * pi * t) * (0.065f + 0.174f * t) + up * (0.74f + 0.016f * std::sin(12 * pi * t));
            });
        }
        pipe(Rubber, hose, 0.021f, 104, up, [](float t) {
            const float a = 4 * pi * t;
            return V(-0.43f + 0.41f * std::cos(a) + 0.124f * t, 0.027f + 0.044f * std::pow(std::sin(a * 0.5f), 8.f),
                     -39.24f + 0.51f * std::sin(a) - 0.25f * t);
        });
        pipe(Rubber, hose, 0.021f, 28, up,
             [](float t) { return V(0.104f - 0.69f * t + 0.23f * std::sin(t * pi * 2), 0.025f, -39.49f - 1.65f * t); });
        rod({-0.586f, 0.03f, -41.14f}, {-0.65f, 0.03f, -41.21f}, 0.032f, bronze);
    }

    void fishingSpot() {
        const V green(0.059f, 0.133f, 0.084f);
        for (float z : {-48.97f, -50.51f}) {
            const V p(-0.77f, 0, z);
            for (float sign : {-1.f, 1.f}) {
                const V a = p + along * (0.254f * sign);
                for (float s : {-1.f, 1.f})
                    rod(a + across * (s * 0.235f), a + up * 0.448f - across * (s * 0.235f), 0.012f, zinc);
                bolt(a + up * 0.224f, along * sign, 0.016f);
                rod(a + V(-0.223f, 0.41f, 0), a + V(-0.31f, 0.93f, 0), 0.013f, iron);
                rod(a + V(0.193f, 0.4f, 0), a + V(0.193f, 0.613f, 0), 0.011f, zinc);
                solid(mesh, a + V(-0.03f, 0.608f, 0), {0.236f, 0.012f, 0.039f}, green);
                mark(Rubber);
            }
            // The fabric can be seen from both sides of the landing.
            for (float face : {-1.f, 1.f}) {
                patch(mesh, green, 5, 8, [=](float u, float v) {
                    return p + V(0.47f * (u - 0.5f), 0.45f - 0.051f * std::sin(pi * v) * std::sin(pi * u),
                                 face * 0.52f * (v - 0.5f));
                });
                patch(mesh, green * 1.22f, 4, 8, [=](float u, float v) {
                    return p + V(-0.255f - 0.055f * u - 0.041f * std::sin(pi * v),
                                 0.594f + 0.338f * u - 0.027f * std::sin(pi * v), face * 0.52f * (v - 0.5f));
                });
            }
            mark(Rubber);
        }
        const V p(-0.758f, 0, -49.73f);
        roundPart(mesh, p + up * 0.159f, {0.179f, 0.158f, 0.24f}, 0.032f, V(0.762f, 0.717f, 0.582f));
        roundPart(mesh, p + up * 0.339f, {0.191f, 0.039f, 0.251f}, 0.022f, V(0.642f, 0.051f, 0.025f));
        solid(mesh, p + V(0.194f, 0.309f, 0), {0.01f, 0.042f, 0.058f}, iron);
        mark(Enamel);
    }

    void diveGear(V p) {
        // A slatted crate, two banded cylinders and a folded buoyancy vest.
        solid(mesh, p + up * 0.023f, {0.257f, 0.021f, 0.305f}, iron);
        for (float s : {-1.f, 1.f}) {
            for (int j = -4; j <= 4; ++j) {
                solid(mesh, p + V(s * 0.248f, 0.162f, j * 0.071f), {0.01f, 0.128f, 0.012f}, iron);
                solid(mesh, p + V(j * 0.062f, 0.162f, s * 0.295f), {0.012f, 0.128f, 0.01f}, iron);
            }
            for (float y : {0.142f, 0.249f, 0.29f}) {
                solid(mesh, p + V(s * 0.25f, y, 0), {0.012f, 0.014f, 0.306f}, iron);
                solid(mesh, p + V(0, y, s * 0.295f), {0.256f, 0.014f, 0.012f}, iron);
            }
        }
        mark(Rubber);
        for (float s : {-1.f, 1.f}) {
            const V a = p + V(-0.068f, 0.044f, s * 0.137f);
            const V gold(0.88f, 0.512f, 0.028f);
            course(Enamel, a, gold, 0, 0.602f, 0.105f, 0.105f);
            course(Rubber, a, rubber, 0.347f, 0.387f, 0.107f, 0.107f);
            course(Enamel, a, gold, 0.602f, 0.656f, 0.105f, 0.076f);
            course(Enamel, a, gold, 0.656f, 0.682f, 0.076f, 0.031f);
            rod(a + up * 0.678f, a + up * 0.763f, 0.029f, zinc);
            rod(a + up * 0.742f, a + V(0.076f, 0.742f, 0), 0.017f, zinc);
            bolt(a + V(0.064f, 0.742f, 0), across, 0.036f);
        }
        const V b = p + along * 0.636f;
        for (float s : {-1.f, 1.f}) {
            roundPart(mesh, b + V(0, 0.056f, s * 0.097f), {0.255f, 0.052f, 0.094f}, 0.036f, V(0.81f, 0.187f, 0.028f));
            solid(mesh, b + V(-0.171f, 0.11f, s * 0.097f), {0.03f, 0.004f, 0.061f}, zinc);
        }
        mark(Enamel);
        for (float x : {-0.063f, 0.113f}) {
            solid(mesh, b + V(x, 0.111f, 0), {0.018f, 0.005f, 0.19f}, iron);
            solid(mesh, b + V(x, 0.121f, 0), {0.031f, 0.009f, 0.026f}, rubber);
        }
        mark(Rubber);
    }
    void coil(V at) {
        const V c = at + up * 0.018f;
        pipe(Rope, hemp, 0.015f, 144, up, [=](float t) {
            const float a = 12 * pi * t;
            return c + V(0.84f * std::cos(a), 0, std::sin(a)) * (0.078f + 0.218f * t) + up * (0.003f * std::cos(3 * a));
        });
        pipe(Rope, hemp, 0.015f, 22, up,
             [=](float t) { return c + V(0.249f + 0.121f * std::sin(pi * t), 0, t * 0.726f); });
    }
};
} // namespace demo
