#pragma once

// Exposed limestone around the Water demo's two headlands.
#include "Island.h"
#include <array>
#include <utility>

namespace demo::island {

// Sample the upper envelope of the ledges once, in plan. This gives both
// the rock below an overhang and the ground next to it some shelter from
// the sky, including on the far side of the island outside the town map.
struct Bluff {
    static constexpr int width = 416, depth = 720;
    static constexpr float spacing = 0.25f;
    P origin;
    MeshData rock;
    std::vector<float> roof;
    explicit Bluff(float x) : origin(x, -153), roof(width * depth, -40.f) {}
    P map(V p) const { return (P(p.x, p.z) - origin) / spacing; }
    float topAt(P p) const {
        const auto q = (p - origin) / spacing;
        const int x = int(q.x + 0.5f), z = int(q.y + 0.5f);
        return (x < 0 || x >= width || z < 0 || z >= depth) ? -40.f : roof[std::size_t(z * width + x)];
    }
    // A chipped edge must agree across both faces that meet there.
    static V midpoint(V a, V b) {
        const auto p = (a + b) * 0.5f;
        const V v = glm::sin(p * V(13.71f, 7.27f, 17.92f) + p.z * 2.83f);
        return p + v * std::min(0.16f, glm::length(a - b) * 0.09f);
    }
    void triangle(V a, V b, V c, V hue, float sa, float sb, float sc, bool split) {
        if (!split) {
            face(a, b, c, hue, sa, sb, sc);
            return;
        }
        const V u = midpoint(a, b), v = midpoint(b, c), w = midpoint(c, a);
        const float x = 0.5f * (sa + sb), y = 0.5f * (sb + sc), z = 0.5f * (sc + sa);
        face(a, u, w, hue, sa, x, z);
        face(u, b, v, hue, x, sb, y);
        face(w, v, c, hue, z, y, sc);
        face(u, v, w, hue, x, y, z);
    }
    void face(V a, V b, V c, V hue, float shadeA, float shadeB, float shadeC) {
        const auto cross = glm::cross(b - a, c - a);
        if (glm::dot(cross, cross) < 1.e-12f) return;
        const V n = glm::normalize(cross);
        const auto base = std::uint32_t(rock.vertices.size());
        for (auto [p, f] : {std::pair{a, shadeA}, std::pair{b, shadeB}, std::pair{c, shadeC}})
            rock.vertices.push_back({p, n, {}, glm::vec4(f * hue, 1.f)});
        rock.indices.insert(rock.indices.end(), {base, base + 1, base + 2});
        if (n.y <= 0.01f) return;
        const P o = map(a), u = map(b) - o, v = map(c) - o;
        const P lo = glm::min(o, glm::min(o + u, o + v)), hi = glm::max(o, glm::max(o + u, o + v));
        const float det = u.x * v.y - u.y * v.x;
        if (std::abs(det) < 1.e-6f) return;
        for (int z = std::max(0, int(lo.y)); z <= std::min(depth - 1, int(hi.y)); ++z)
            for (int x = std::max(0, int(lo.x)); x <= std::min(width - 1, int(hi.x)); ++x) {
                const P d = P(x, z) - o;
                const float f = (d.x * v.y - d.y * v.x) / det, g = (u.x * d.y - u.y * d.x) / det;
                if (f < 0 || g < 0 || f + g > 1) continue;
                auto& h = roof[std::size_t(z * width + x)];
                h = std::max(h, a.y + (b.y - a.y) * f + (c.y - a.y) * g);
            }
    }
    float light(V p) const {
        const auto q = map(p);
        const int x = int(q.x + 0.5f), z = int(q.y + 0.5f);
        if (x < 12 || x >= width - 12 || z < 12 || z >= depth - 12) return 1;
        float blocked = 0;
        for (int stride : {1, -1, width, -width, width + 1, width - 1, 1 - width, -1 - width}) {
            float slope = 0.f;
            for (int i : {1, 3, 6, 12}) {
                const float delta = roof[std::size_t(z * width + x + i * stride)] - p.y;
                slope = std::max(slope, (delta - 0.09f) / (i * spacing));
            }
            blocked += slope / (0.7f + slope);
        }
        return std::max(0.17f, 1.f - 0.132f * blocked);
    }
    // A fractured plate with an inclined bedding plane. Short bevels at
    // both edges expose the dark joint below the paler upper crust.
    void plate(Random& rng, V centre, P dir, float length, float span, float half, float dip, V tint) {
        const P side(-dir.y, dir.x);
        const float shear = rng.uniform(-0.51f, 0.51f), skew = rng.uniform(-0.35f, 0.35f);
        const auto point = [&](P v, float y) {
            const auto d = length * (v.x + shear * v.y) * dir + span * v.y * side;
            return centre + V(d.x, y * half + dip * v.x * length + skew * v.y * span, d.y);
        };
        std::array<std::array<V, 4>, 10> rim;
        int n = 0;
        for (P q : {P(1, -0.46f), P(0.77f, -0.93f), P(0.19f, -1), P(-0.68f, -0.93f), P(-1, -0.58f), P(-0.96f, 0.32f),
                    P(-0.72f, 0.91f), P(0.1f, 1), P(0.75f, 0.86f), P(1.f, 0.38f)}) {
            q *= rng.uniform(0.59f, 1.24f);
            const auto r = q * rng.uniform(0.67f, 1.27f);
            auto& e = rim[n++];
            e[0] = point(r * 0.83f, -1.f);
            e[1] = point(r, rng.uniform(-0.95f, -0.41f));
            e[2] = point(q, rng.uniform(-0.09f, 0.83f));
            e[3] = point(q * rng.uniform(0.47f, 0.93f), rng.uniform(0.41f, 1.16f));
        }
        const auto top = point(P(0), 1.07f), bottom = point(P(0), -1.f);
        constexpr float shade[] = {0.31f, 0.62f, 0.88f, 1.f};
        for (int i = 0; i < n; ++i) {
            const auto& a = rim[i];
            const auto& b = rim[(i + 1) % n];
            const bool split = length > 1.45f;
            triangle(top, a[3], b[3], tint, 0.95f, 1, 1, split);
            triangle(bottom, b[0], a[0], tint, 0.27f, 0.23f, 0.23f, split);
            for (int k = 0; k < 3; ++k) {
                const float f = shade[k], g = shade[k + 1];
                triangle(a[k], b[k], a[k + 1], tint, f, f, g, split);
                triangle(a[k + 1], b[k], b[k + 1], tint, g, f, g, split);
            }
        }
    }

    template <class Height>
    void build(bool west, Height height) {
        Random rng{west ? 97132u : 65932u};
        // Jointed rock shelves thin out offshore. The exposed cliff face
        // behind them follows the contour of the bluff above the beach.
        const auto ledge = [&](P a, P b, float radius, float thickness) {
            const P along = glm::normalize(b - a), across(-along.y, along.x);
            const float fall = rng.uniform(-0.16f, -0.05f);
            const auto tint = glm::mix(V(0.21f, 0.186f, 0.159f), V(0.38f, 0.323f, 0.234f), rng.uniform());
            for (int j = 0; j < 10; ++j) {
                const float t = rng.uniform();
                const auto p = glm::mix(a, b, t) + across * radius * rng.uniform(-0.88f, 0.88f);
                const float r = radius * rng.uniform(0.28f, 0.86f) * (1.f - 0.52f * t);
                const auto dir = glm::normalize(along + across * rng.uniform(-0.39f, 0.39f));
                const float h = height(p);
                if (h < -0.5f * r || h > 6.7f || glm::distance(p, P(-125, -48)) < r + 6.f) continue;
                const float d = rng.uniform(0.21f, 0.39f) * r * thickness;
                const float breadth = rng.uniform(0.51f, 0.92f) * r;
                const int layers = 1 + int(rng.next() % 3);
                for (int l = 0; l < layers; ++l) {
                    const float k = 1.f - l * 0.13f;
                    plate(rng, {p.x, h + d * (1.25f * l - 0.71f), p.y}, dir, k * r, k * breadth, d,
                          fall + rng.uniform(-0.19f, 0.13f), tint * rng.uniform(0.64f, 1.03f));
                }
            }
        };
        if (west) {
            ledge({-108, -116}, {-114, -137}, 4.6f, 0.91f);
            ledge({-121, -117}, {-131, -135}, 5.7f, 0.77f);
            ledge({-130, -87}, {-164, -98}, 6.6f, 0.83f);
            ledge({-142, -80}, {-161, -78}, 4.2f, 0.68f);
            ledge({-136, -50}, {-169, -40}, 6.5f, 0.71f);
            ledge({-132, -35}, {-150, -24}, 4.4f, 0.81f);
            ledge({-118, -12}, {-137, -8}, 3.5f, 0.68f);
            for (float z = -115; z < -26; z += rng.uniform(2.3f, 5.2f)) {
                const float y = rng.uniform(1.75f, 4.6f);
                float x = -165;
                while (x < -119 && height({x, z}) < y) x += 1.25f;
                if (x > -124 || glm::distance(P(x, z), P(-125, -48)) < 9.f) continue;
                ledge({x + 1, z}, {x - rng.uniform(2, 7), z + 2}, rng.uniform(2.1f, 4.5f), 1.11f);
            }
        } else {
            ledge({94, -106}, {99, -116}, 2.8f, 0.82f);
            ledge({144, -74}, {166, -84}, 4.8f, 0.75f);
            ledge({152, -37}, {172, -34}, 3.6f, 0.61f);
        }
        // Scree is concentrated near a footwall and in short runnels.
        for (int i = 0; i < (west ? 760 : 290); ++i) {
            const P p{(west ? -1.f : 1.f) * rng.uniform(100, 164), rng.uniform(-136, -30)};
            const float h = height(p);
            if (h < -0.42f || h > 2.8f || light({p.x, h, p.y}) > 0.94f) continue;
            for (int j = 0; j < 8; ++j) {
                const P q = p + P(rng.uniform(-2, 2), rng.uniform(-2, 2));
                const float r = 0.063f + 0.47f * std::pow(rng.uniform(), 3.f);
                const float angle = rng.uniform(0, 6.28f);
                plate(rng, {q.x, height(q), q.y}, {std::cos(angle), std::sin(angle)}, r, r * 0.67f, r * 0.54f, 0.16f,
                      V(0.28f, 0.244f, 0.19f) * rng.uniform(0.42f, 1.21f));
            }
        }
        for (auto& v : rock.vertices) v.color *= glm::vec4(V(light(v.position)), 1.f);
    }
};
} // namespace demo::island
