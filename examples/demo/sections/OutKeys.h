#pragma once
#include "Waterfront.h"

namespace demo::island {
// Each patch has a local grid. A sand tongue can be narrower than a single
// deep-water grid cell. Keep a continuous surface for boat grounding too.
struct Key {
    P centre, radii;
    float angle, crest;
    P axis() const { return {std::cos(angle), std::sin(angle)}; }
    P world(P uv) const {
        const P d = axis();
        return centre + d * (uv.x * radii.x) + P(-d.y, d.x) * (uv.y * radii.y);
    }
    float bed(P q) const {
        const float phase = centre.x * 0.077f;
        q.y += 0.167f * std::sin(4.f * q.x + phase) + 0.068f * std::sin(10.f * q.x + phase);
        const float a = std::atan2(q.y, q.x);
        const float edge = 0.92f + 0.086f * std::sin(a * 5 + phase) + 0.054f * std::cos(a * 9 - phase) +
                           0.038f * std::sin(a * 17 + 2 * phase) + 0.019f * std::sin(a * 31);
        const float t = edge - glm::length(q);
        const float wash = std::min(t, 0.f);
        return crest * glm::smoothstep(-0.035f, 0.41f, t) * (0.91f + 0.12f * std::cos(q.x * 13 + q.y * 4 + phase)) -
               0.072f + wash * (4.7f + 160.f * wash * wash);
    }
    float at(P p) const {
        const P d = axis(), delta = p - centre;
        return bed(P(glm::dot(delta, d), glm::dot(delta, P(-d.y, d.x))) / radii);
    }
    void build(MeshData& shelf) const {
        constexpr int nx = 84, nz = 50;
        const auto first = std::uint32_t(shelf.vertices.size());
        for (int j = 0; j <= nz; ++j)
            for (int i = 0; i <= nx; ++i) {
                const P q(3.2f * i / nx - 1.6f, 3.6f * j / nz - 1.8f);
                const P p = world(q);
                const float h = bed(q);
                const auto point = [&](P v) {
                    const P w = world(v);
                    return V(w.x, bed(v), w.y);
                };
                const P x(0.018f, 0), z(0, 0.024f);
                const V n = glm::normalize(glm::cross(point(q + z) - point(q - z), point(q + x) - point(q - x)));
                const float streak =
                    0.51f + 0.26f * std::sin(p.x * 0.84f + p.y) + 0.23f * std::sin(p.y * 0.67f - p.x * 0.38f);
                const V sand = glm::mix(V(0.24f, 0.205f, 0.136f), V(0.71f, 0.657f, 0.513f), 0.38f + 0.51f * streak);
                const V peat = glm::mix(V(0.044f, 0.057f, 0.024f), V(0.136f, 0.154f, 0.063f), streak);
                const V tint = glm::mix(sand, peat, glm::smoothstep(0.21f, 0.89f, h + 0.31f * streak));
                shelf.vertices.push_back({{p.x, h, p.y}, n, {}, glm::vec4(tint, 1)});
                if (i && j) {
                    const auto k = first + std::uint32_t((j - 1) * (nx + 1) + i - 1);
                    shelf.indices.insert(shelf.indices.end(), {k, k + nx + 1, k + 1, k + 1, k + nx + 1, k + nx + 2});
                }
            }
    }
};

// A sound across the south of town. The eastern crossing connects the first two
// banks. Leave the west passage and the open-water course to the south clear.
constexpr Key banks[] = {{{447, -49}, {148, 72}, 0.81f, 3.3f},   {{530, -510}, {193, 83}, -0.64f, 3.1f},
                         {{283, -388}, {56, 23}, -0.36f, 1.52f}, {{216, -367}, {17, 11}, 0.53f, 1.27f},
                         {{-131, -449}, {93, 35}, 0.35f, 2.1f},  {{-25, -417}, {27, 12}, -0.17f, 1.31f},
                         {{159, -696}, {186, 50}, 0.5f, 2.8f},   {{-377, -776}, {290, 82}, -0.25f, 3.9f},
                         {{-512, -165}, {141, 54}, 1.26f, 2.6f}, {{-493, 63}, {65, 32}, 1.05f, 1.8f},
                         {{-756, 364}, {339, 81}, 1.21f, 3.4f},  {{-363, 857}, {177, 51}, -0.67f, 2.8f},
                         {{49, 1510}, {323, 92}, 0.19f, 3.7f},   {{721, 1590}, {191, 53}, -0.6f, 3.2f},
                         {{921, 573}, {257, 81}, 1.24f, 2.7f},   {{1107, -72}, {327, 71}, 0.97f, 3.5f},
                         {{1038, -713}, {248, 61}, 0.48f, 3.1f}, {{-1096, -411}, {354, 83}, -0.81f, 3.9f},
                         {{-305, 454}, {58, 31}, -0.77f, 1.7f},  {{-359, 531}, {25, 13}, -0.89f, 1.41f},
                         {{345, -151}, {39, 15}, 0.81f, 1.71f},  {{182, -182}, {13, 7}, 0.47f, 1.25f},
                         {{697, -328}, {61, 23}, 0.63f, 1.87f},  {{-698, -569}, {89, 37}, 0.43f, 2.1f},
                         {{1734, -361}, {365, 68}, 1.42f, 3.8f}, {{1625, 135}, {166, 59}, -0.98f, 3.3f}};
inline float seabed(P p, float height) {
    for (const auto& key : banks) {
        const P delta = glm::abs(p - key.centre);
        if (std::max(delta.x, delta.y) < key.radii.x * 1.65f) height = std::max(height, key.at(p));
    }
    return height;
}

// Broad sprays on low crooked forks. The wind shader shares the same root,
// load and individual lean with the more detailed garden trees.
inline Plant mangrove(Random& rng) {
    Plant tree;
    const V wood(0.095f, 0.074f, 0.053f);
    const V green = glm::mix(V(0.043f, 0.086f, 0.043f), V(0.142f, 0.179f, 0.053f), rng.uniform());
    const V fork = up * rng.uniform(0.78f, 2.2f);
    for (int j = 0; j < 6; ++j) {
        const V out = radial(j * 2.4f + rng.uniform(-0.43f, 0.43f));
        tree.branch(out * rng.uniform(0.43f, 1.45f) - up * 0.85f, fork, 0.089f, 0.17f, wood, 3);
        const bool low = j == 0 || j == 3;
        const V head = out * rng.uniform(low ? 2.95f : 0.68f, low ? 4.65f : 3.81f) +
                       up * rng.uniform(low ? 1.65f : 3.4f, low ? 3.14f : 6.6f);
        tree.branch(fork, head, 0.178f, 0.059f, wood, 4);
        for (int k = 0; k < 6; ++k) {
            const V face = radial(k * 2.4f + j);
            const V right = glm::cross(up, face);
            const V tilt = glm::normalize(up - face * rng.uniform(0.18f, 1.39f));
            const V tip = head + face * rng.uniform(0.6f, 1.69f);
            const auto first = std::uint32_t(tree.leaves.vertices.size());
            const float span = rng.uniform(1.47f, 2.28f);
            for (float v : {-1.f, 1.f})
                for (float u : {-1.f, 1.f}) {
                    const V p = tip + (right * u + tilt * v) * span;
                    const V n = glm::normalize(face + up * 0.78f + right * u + tilt * v * 0.62f);
                    const V hue = green * (0.24f + 0.92f * glm::smoothstep(2.f, 8.f, p.y));
                    tree.leaves.vertices.push_back({p, n, {u * 0.5f + 0.5f, v * 0.5f + 0.5f}, glm::vec4(hue, 1)});
                }
            join(tree.leaves, first, 2);
        }
    }
    return tree;
}

inline bool approach(P p) {
    const P d = banks[1].centre - banks[0].centre;
    const float t = glm::clamp(glm::dot(p - banks[0].centre, d) / glm::dot(d, d), -0.065f, 1.065f);
    return glm::length(p - banks[0].centre - t * d) < 11.f;
}
inline void crossing(Waterfront& town, MeshData& mesh) {
    constexpr int spans = 16;
    const auto at = [](int i) {
        const float t = float(i) / spans;
        const P p = glm::mix(banks[0].centre, banks[1].centre, t);
        return V(p.x, 2.49f + 10.9f * std::sin(t * 3.141593f), p.y);
    };
    const V across = glm::normalize(glm::cross(up, at(spans) - at(0)));
    const float yaw = Waterfront::bearing(across) - 1.570796f;
    const V concrete(0.327f, 0.319f, 0.284f), steel(0.113f, 0.129f, 0.134f);
    const auto beam = [&](V a, V b, float height, float width, V tint) {
        const V delta = b - a;
        town.part(mesh, (a + b) * 0.5f, {glm::length(delta) * 0.5f + 0.017f, height, width}, tint,
                  Waterfront::bearing(delta) - 1.570796f, std::asin(delta.y / glm::length(delta)));
    };
    // Paired timber daymarks stand outside the boat course.
    for (float side : {-1.f, 1.f})
        for (int i = 0; i < 3; ++i) {
            const V p(147.f + 121.f * i + side * (37.f - 19.f * i), 0, -254.f + 4.f * i + side * (48.f - 7.f * i));
            for (float sign : {-1.f, 1.f}) {
                const V foot = p + V(0, 0, sign * 0.49f);
                town.part(mesh, foot + up * 0.3f, {0.11f, 2.83f, 0.11f}, Waterfront::wood * 0.48f);
                town.part(mesh, foot, {0.118f, 0.72f, 0.118f}, Waterfront::dark);
            }
            town.part(mesh, p + up * 2.83f, {0.13f, 0.47f, 0.75f}, Waterfront::cream);
            town.part(mesh, p + up * 2.83f, {0.15f, 0.29f, 0.58f},
                      side > 0 ? V(0.026f, 0.245f, 0.141f) : V(0.61f, 0.054f, 0.018f));
        }
    for (int i = 0; i <= spans; ++i) {
        const V a = at(i);
        if (i % 2 == 0) {
            const V pole = a + across * 6.23f;
            town.part(mesh, pole + up * 5.2f, {0.094f, 5.2f, 0.094f}, steel);
            const V bar = pole + up * 9.79f;
            beam(bar - across * 1.58f, bar + across * 1.58f, 0.096f, 0.09f, steel);
            for (float x : {-1.33f, 0.f, 1.33f})
                town.part(mesh, bar + across * x + up * 0.136f, {0.068f, 0.14f, 0.068f}, concrete);
            if (i)
                for (float x : {-1.33f, 0.f, 1.33f}) {
                    V last = at(i - 2) + across * (6.23f + x) + up * 10.f;
                    for (int j = 1; j <= 10; ++j) {
                        const float t = j * 0.1f;
                        const V next =
                            glm::mix(at(i - 2), a, t) + across * (6.23f + x) + up * (10.f - 6.f * t * (1 - t));
                        beam(last, next, 0.032f, 0.032f, steel);
                        last = next;
                    }
                }
        }
        if (i == spans) break;
        const V b = at(i + 1);
        beam(a, b, 0.465f, 6.46f, concrete);
        beam(a + up * 0.48f, b + up * 0.48f, 0.035f, 6.16f, V(0.084f, 0.083f, 0.075f));
        for (float sign : {-1.f, 1.f}) {
            const V curb = across * (6.22f * sign) + up * 0.93f;
            beam(a + curb, b + curb, 0.45f, 0.23f, concrete);
            for (float offset : {1.54f, 5.32f}) {
                const V girder = across * (offset * sign) - up * 0.91f;
                beam(a + girder, b + girder, 0.53f, 0.32f, steel);
            }
            if (i) {
                const V post = a + across * (sign * 3.16f);
                town.part(mesh, post - up * (a.y * 0.5f + 2.2f), {0.87f, a.y * 0.5f + 0.86f, 1.18f}, concrete, yaw);
                town.part(mesh, {post.x, 0.f, post.z}, {0.92f, 0.63f, 1.21f}, steel, yaw);
            }
        }
        if (i) town.part(mesh, a - up * 1.91f, {5.93f, 0.56f, 1.31f}, concrete, yaw);
    }
}
} // namespace demo::island
