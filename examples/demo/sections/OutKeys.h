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
    // Sand tongues cut inland from both shores. Use the same opening
    // for the ground colour, the edge scrub and the trees behind it.
    float beach(P p) const {
        const P d = axis(), delta = p - centre;
        const float u = glm::dot(delta, d), v = glm::dot(delta, P(-d.y, d.x)) / radii.y;
        const float offset = 0.21f * radii.x * std::sin(centre.y * 0.071f + 0.64f * v);
        const float width = std::min(22.f, radii.x * 0.27f);
        const float along = (u - offset) / width;
        return (1.f - glm::smoothstep(0.37f, 1.24f, std::abs(along))) *
               glm::smoothstep(0.06f, 0.62f, std::abs(v) + 0.09f * std::sin(5.f * along));
    }
    float at(P p) const {
        const P d = axis(), delta = p - centre;
        return bed(P(glm::dot(delta, d), glm::dot(delta, P(-d.y, d.x))) / radii);
    }
    void build(MeshData& shelf, float (*noise)(P)) const {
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
                // Light coral sand extends inland in pockets between the stands of trees.
                const float stand = noise(p / 21.f);
                const float fleck = noise(p / 4.7f);
                const float cover = (1.f - beach(p)) *
                                    glm::smoothstep(0.82f, 1.46f, h + 1.2f * (stand - 0.5f) + 0.34f * (fleck - 0.5f));
                const V sand = glm::mix(V(0.51f, 0.394f, 0.239f), V(0.89f, 0.797f, 0.607f), fleck);
                const V litter = glm::mix(V(0.214f, 0.156f, 0.068f), V(0.096f, 0.103f, 0.037f), stand);
                shelf.vertices.push_back({{p.x, h, p.y}, n, {}, glm::vec4(glm::mix(sand, litter, cover), 1)});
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
    const V green = glm::mix(V(0.061f, 0.122f, 0.038f), V(0.196f, 0.229f, 0.064f), rng.uniform());
    const V fork = up * rng.uniform(0.78f, 2.2f);
    for (int j = 0; j < 6; ++j) {
        const V out = radial(j * 2.4f + rng.uniform(-0.43f, 0.43f));
        tree.branch(out * rng.uniform(0.43f, 1.45f) - up * 0.85f, fork, 0.089f, 0.17f, wood, 3);
        const bool low = j % 3 == 0;
        const V head = out * rng.uniform(low ? 2.95f : 0.68f, low ? 4.65f : 3.81f) +
                       up * rng.uniform(low ? 1.65f : 3.4f, low ? 3.14f : 5.94f);
        tree.branch(fork, head, 0.178f, 0.059f, wood, 4);
        for (int k = 0; k < 6; ++k) {
            const V face = radial(k * 2.4f + j);
            const V right = glm::cross(up, face);
            const V tilt = glm::normalize(up - face * rng.uniform(0.18f, 1.39f));
            const V tip = head + face * rng.uniform(0.6f, 1.69f) + up * (0.46f * std::sin(k * 2.4f + j));
            const V centre = glm::normalize(face * 0.7f + out + up * (low ? 0.31f : 0.85f));
            const auto first = std::uint32_t(tree.leaves.vertices.size());
            const float span = rng.uniform(1.62f, 2.47f);
            for (float v : {-1.f, 1.f})
                for (float u : {-1.f, 1.f}) {
                    const V p = tip + (right * u + tilt * v) * span;
                    const V n = glm::normalize(centre + right * (0.64f * u) + tilt * (0.48f * v));
                    const V hue = green * (0.35f + 0.98f * glm::smoothstep(0.9f, 6.4f, p.y));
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
// Two pressed faces on through-bolted rails. Keep them in the waterfront mesh
// so the piles get the same grain and tidal staining as the landing stages.
inline void daymark(Waterfront& town, V base, int number) {
    using Finish = Waterfront::Finish;
    const V paint = number % 2 ? V(0.016f, 0.235f, 0.117f) : V(0.59f, 0.041f, 0.017f);
    const V metal(0.249f, 0.271f, 0.269f), white(0.89f, 0.864f, 0.752f);
    const V centre = base + up * 2.83f;
    auto& mesh = town.walls;
    // The local Y axis of the cylinder runs along the fastener or the pile.
    const auto stud = [&](V start, V axis, float radius, float height, V hue, Finish finish, int sides) {
        const glm::mat3 frame(glm::cross(axis, V(0, 0, 1)), axis, V(0, 0, 1));
        const auto add = [&](const MeshData& part, float h) {
            const auto first = std::uint32_t(mesh.vertices.size());
            for (auto v : part.vertices) {
                v.position = start + frame * v.position + axis * h;
                v.normal = frame * v.normal;
                v.tangent = glm::vec4(frame * V(v.tangent), v.tangent.w);
                v.color = glm::vec4(hue, float(finish) / 8.f);
                mesh.vertices.push_back(v);
            }
            for (auto k : part.indices) mesh.indices.push_back(first + k);
        };
        add(cylinderMesh(radius, height * 0.5f, sides), height * 0.5f);
        add(diskMesh(radius, sides), height);
    };
    for (float side : {-1.f, 1.f}) {
        const V foot = base + V(0, 0, side * 0.46f);
        const float h = 3.47f + 0.023f * std::sin(base.x + side);
        stud(foot - up * 6.f, up, 0.118f, h + 6.f, Waterfront::wood * (0.68f + 0.12f * side), Finish::Timber, 14);
        stud(foot - up * 1.1f, up, 0.128f, 1.78f, Waterfront::wood, Finish::TideWall, 14);
        for (float y : {0.64f, 2.14f, h - 0.18f})
            stud(foot + up * y, up, 0.134f, 0.048f, metal * 0.41f, Finish::Fitting, 14);
        stud(foot + up * (h - 0.06f), up, 0.132f, 0.066f, metal, Finish::Fitting, 14);
    }

    // The local right vector reverses on the far face so the numeral remains legible.
    for (float side : {-1.f, 1.f}) {
        const V normal(side, 0, 0), right(0, 0, -side);
        for (float y : {-0.33f, 0.33f})
            town.box(centre + up * y + normal * 0.141f, {0.027f, 0.058f, 0.616f}, metal * 0.57f, Finish::Fitting);
        const auto point = [&](P q, float depth) { return centre + normal * depth + right * q.x + up * q.y; };
        const auto first = mesh.vertices.size();
        // Sweep outwards from the coloured field through the white keyline
        // and over the rolled rim, without stacking faces at the same depth.
        constexpr int edges = 20;
        const auto ringPoint = [&](int k, float r, float depth) {
            k %= edges;
            const int corner = k / 5;
            const float a = (corner + (k % 5) * 0.25f) * 1.57079633f;
            return point(P(corner == 1 || corner == 2 ? -0.603f : 0.603f, corner < 2 ? 0.40f : -0.40f) +
                             P(std::cos(a), std::sin(a)) * r,
                         depth);
        };
        const auto band = [&](float r0, float d0, float r1, float d1, V hue) {
            const auto begin = std::uint32_t(mesh.vertices.size());
            for (int i = 0; i <= edges; ++i) {
                const V a = ringPoint(i, r0, d0), b = ringPoint(i, r1, d1);
                const V n =
                    glm::normalize(glm::cross(b - a, ringPoint(i + 1, r0, d0) - ringPoint(i + edges - 1, r0, d0)));
                for (auto p : {a, b}) mesh.vertices.push_back({p, n, {}, glm::vec4(hue, 1)});
                if (i) join(mesh, begin + 2 * (i - 1), 2);
            }
        };
        for (int i = 0; i < edges; ++i) {
            town.face(point(P(0), 0.167f), ringPoint(i + 1, 0.12f, 0.167f), ringPoint(i, 0.12f, 0.167f), metal * 0.53f);
            town.face(point(P(0), 0.19f), ringPoint(i, 0.033f, 0.19f), ringPoint(i + 1, 0.033f, 0.19f), paint);
        }
        band(0.033f, 0.19f, 0.065f, 0.19f, white);
        band(0.065f, 0.19f, 0.095f, 0.19f, paint);
        band(0.095f, 0.19f, 0.109f, 0.196f, metal);
        band(0.109f, 0.196f, 0.12f, 0.19f, metal * 1.6f);
        band(0.12f, 0.19f, 0.12f, 0.167f, metal * 0.58f);

        // Sign painter's centre lines on a 4 by 6 grid, with mitred joins.
        constexpr const char* digits[] = {"012026",      "0110304142050646",   "01103041423323 23334445361605",
                                          "300444 3036", "400003334445361605", "403012031333444536160503"};
        const auto xy = [](const char* q) { return P((q[0] - '2') * 0.091f, ('3' - q[1]) * 0.099f); };
        const char* q = digits[number - 1];
        while (*q) {
            const char* start = q;
            for (; *q && *q != ' '; q += 2) {
                const P p = xy(q);
                const bool end = !q[2] || q[2] == ' ';
                const P before = q == start ? glm::normalize(xy(q + 2) - p) : glm::normalize(p - xy(q - 2));
                const P after = end ? before : glm::normalize(xy(q + 2) - p);
                const P dir = (before + after) / (1.f + glm::dot(before, after));
                const P edge = P(-dir.y, dir.x) * 0.052f;
                const auto k = std::uint32_t(mesh.vertices.size());
                for (P v : {p + edge, p - edge})
                    mesh.vertices.push_back({point(v, 0.194f), normal, {}, glm::vec4(white, 1)});
                if (q != start) join(mesh, k - 2, 2);
            }
            if (*q) ++q;
        }
        town.finish(first, Finish::Fitting);
        for (float y : {-0.33f, 0.33f})
            for (float z : {-0.46f, 0.46f}) {
                const auto seat = point({z, y}, 0.189f);
                stud(seat, normal, 0.039f, 0.009f, metal * 0.47f, Finish::Fitting, 12);
                stud(seat + normal * 0.009f, normal, 0.024f, 0.023f, metal * 1.61f, Finish::Fitting, 6);
            }
    }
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
            daymark(town, p, 2 * i + (side > 0 ? 1 : 2));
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
