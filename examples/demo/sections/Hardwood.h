#pragma once
#include "TreeFork.h"

namespace demo::island {

// Tile the furrows around the circumference. Warp them before cutting the
// fissures so they break up and rejoin along the grain. Differentiate the
// same height field across the wrap for the normal map.
inline Result<std::array<TextureId, 2>> hardwoodBark(Scene& scene) {
    constexpr int n = 512;
    std::vector<float> height(n * n), field(n * n);
    Random rng{71682u};
    for (auto& f : field) f = rng.uniform();
    const auto at = [](int x, int y) { return (x & (n - 1)) + n * (y & (n - 1)); };
    const auto noise = [&](P p, int w, int h) {
        const P q = p * P(w, h);
        const int x = int(std::floor(q.x)), y = int(std::floor(q.y));
        const P t = glm::smoothstep(P(0), P(1), glm::fract(q));
        const auto row = [&](int j) {
            return glm::mix(field[at(x & (w - 1), j & (h - 1))], field[at((x + 1) & (w - 1), j & (h - 1))], t.x);
        };
        return glm::mix(row(y), row(y + 1), t.y);
    };
    std::vector<std::byte> colour(n * n * 4), normal(n * n * 4);
    const auto put = [](std::byte* p, V v) {
        for (int i = 0; i < 3; ++i) p[i] = std::byte(int(glm::clamp(v[i], 0.f, 1.f) * 255));
        p[3] = std::byte{255};
    };
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const P p = P(x, y) / float(n);
            const float grain = field[at(x, y)];
            const float patch = noise(p, 8, 8) * 0.63f + 0.37f * noise(p, 32, 32);
            const P q =
                p + P(0.046f * noise(p, 8, 4) + 0.011f * noise(p, 32, 16) + 0.004f * noise(p, 128, 64), 0.042f * patch);
            const float f = 0.56f * noise(q, 32, 8) + 0.28f * noise(q, 64, 16) + 0.16f * noise(q, 128, 64);
            const float groove = 1 - glm::smoothstep(0.27f, 0.46f, f + 0.07f * grain);
            const float lichen = glm::smoothstep(0.66f, 0.81f, patch + 0.17f * (grain - 0.5f));
            height[at(x, y)] = f - 0.32f * groove + 0.13f * grain + 0.14f * noise(p, 256, 128);
            const float tone = 0.22f + 0.62f * f + 0.19f * grain - 0.28f * groove;
            put(&colour[4 * at(x, y)], V(tone) * V(1, 0.92f, 0.84f) + lichen * V(0.19f, 0.24f, 0.21f));
        }
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            V slope(height[at(x - 1, y)] - height[at(x + 1, y)], height[at(x, y - 1)] - height[at(x, y + 1)], 0.39f);
            put(&normal[4 * at(x, y)], glm::normalize(slope) * 0.5f + 0.5f);
        }
    auto c = scene.addTexture({.width = n, .height = n, .pixels = colour, .srgb = false, .name = "hardwood bark"});
    if (!c) return Error{c.error()};
    auto m = scene.addTexture({.width = n, .height = n, .pixels = normal, .srgb = false, .name = "hardwood relief"});
    if (!m) return Error{m.error()};
    return std::array<TextureId, 2>{*c, *m};
}

// Sweep a single tapered surface through all bends. Transport the radial
// frame and accumulate arc length to keep the bark continuous through a fork.
template <class Spine>
inline void bough(MeshData& mesh, Spine spine, float base, float tip, V colour, int steps, int sides,
                  bool trunk = false, float collar = 0.19f, const palm::Section (*profile)[7] = nullptr) {
    V prev = spine(0.f), right(1, 0, 0);
    float v = 0;
    for (int j = 0; j <= steps; ++j) {
        const float t = float(j) / steps;
        const V p = spine(t);
        const V axis = glm::normalize(spine(t + 0.002f) - spine(t - 0.002f));
        if (!j && std::abs(axis.x) > 0.88f) right = V(0, 0, 1);
        right = glm::normalize(right - axis * glm::dot(axis, right));
        v += glm::distance(p, prev) / std::max(0.42f, base * 5.4f);
        prev = p;
        const float foot = trunk ? std::exp(-std::max(p.y, 0.f) * 3.1f) : 0.f;
        const float taper = profile ? base * palm::sample(*profile, t).width : glm::mix(base, tip, t);
        const float radius = taper * (1 + 0.58f * foot + collar * std::exp(-t * 14));
        const auto start = std::uint32_t(mesh.vertices.size());
        for (int i = 0; i <= sides; ++i) {
            const float u = float(i) / sides, a = 6.283185f * u;
            const V out = right * std::cos(a) + glm::cross(axis, right) * std::sin(a);
            const float lobes = std::cos(5 * a + 1.4f * t);
            const float r = radius * (1 + 0.056f * std::sin(3 * a + 5 * t) + (0.038f + 0.22f * foot) * lobes);
            const V tone = colour * ((1 - 0.4f * foot) * (1 + 0.08f * lobes));
            mesh.vertices.push_back({p + out * r,
                                     glm::normalize(out + axis * (0.053f + 0.32f * foot)),
                                     {u, v},
                                     glm::vec4(tone, 1),
                                     glm::vec4(glm::cross(axis, out), -1)});
            if (j && i) join(mesh, start + i - sides - 2, sides + 1);
        }
    }
}

// Build each blade along its midrib. Roll the two margins independently
// of the bend from petiole to tip. UV.x follows the scan along the vein.
// A positive tangent sign carries 1 + the rest length on individual leaves.
// plantSway uses it to bend from the petiole without moving the supporting twig.
inline void blade(MeshData& mesh, V root, V direction, float length, Random& seed, V tint,
                  const palm::Section* shape = palm::laurel, palm::BladeDetail detail = palm::BladeDetail::Full,
                  int index = 0) {
    const bool middle = detail != palm::BladeDetail::Full, caster = detail == palm::BladeDetail::Shadow;
    const V lateral = glm::normalize(glm::cross(up, direction));
    const float roll = seed.uniform(-0.88f, 0.88f);
    const V side = lateral * std::cos(roll) + glm::cross(direction, lateral) * std::sin(roll);
    const V normal = glm::cross(direction, side);
    const float breadth = seed.uniform(1.02f, 1.46f);
    const float curl = seed.uniform(-0.15f, 0.27f);
    const float fold = seed.uniform(0.12f, 0.44f);
    const float twist = seed.uniform(-0.54f, 0.54f);
    // Thin only after sampling the shape so that subsequent buds keep their positions.
    if (caster && index % 3 != 1) return;
    // Start with a slim petiole. The two sides share a raised midrib
    // and turn at different rates as the tip rolls away from the sky.
    const auto first = std::uint32_t(mesh.vertices.size());
    for (int j : {0, 2, 3, 4, 5, 6}) {
        if (middle && j != 0 && j != 3 && j != 6) continue;
        const auto row = shape[j];
        const float t = row.ahead;
        const auto prev = shape[std::max(0, j - 1)], next = shape[std::min(6, j + 1)];
        const float slope = curl * (1 - 2 * t) + (next.rise - prev.rise) / (next.ahead - prev.ahead);
        const V axis = glm::normalize(direction + normal * slope);
        const V spine = root + length * (direction * t + side * row.span + normal * (row.rise + curl * t * (1 - t)));
        for (float u : {-1.f, 0.f, 1.f}) {
            if ((j == 0 || j == 6) ? u != 0 : (j == 2 || j == 5) && u == 0) continue;
            if (middle && j == 3 && u == 0) continue;
            const float pitch = fold * u + twist * (t - 0.42f);
            const V n = glm::normalize(glm::cross(axis, side + normal * pitch));
            const float width = length * row.width * breadth * (caster ? 2.85f : middle ? 1.33f : 1.f);
            const V point = spine + width * u * (side + normal * pitch);
            const V pigment = tint * ((0.62f + 0.51f * t) * (u == 0 ? 1.13f : 0.96f));
            mesh.vertices.push_back(
                {point, n, {t, 0.5f + 0.5f * u}, glm::vec4(pigment, 1), glm::vec4(axis, 1.f + length)});
        }
    }
    if (middle) {
        for (unsigned i : {0u, 1u, 2u, 1u, 3u, 2u}) mesh.indices.push_back(first + i);
        return;
    }
    // A single petiole and tip, with two extra ridge vertices at the widest rows.
    for (unsigned i : {0u, 1u, 2u, 1u, 3u, 4u, 1u, 4u, 2u, 2u, 4u, 5u,  3u, 6u,  4u, 4u, 6u,  7u,
                       4u, 7u, 5u, 5u, 7u, 8u, 6u, 9u, 7u, 7u, 9u, 10u, 7u, 10u, 8u, 9u, 11u, 10u})
        mesh.indices.push_back(first + i);
}

inline void leafShoots(Plant& plant, Random& buds, V tip, float a, float span, V tint, bool fine = false,
                       int form = 0) {
    const bool middle = plant.detail != palm::BladeDetail::Full, caster = plant.detail == palm::BladeDetail::Shadow;
    const bool shore = form >= 6;
    const auto* shape = shore || form == 3 ? palm::button : form == 2 || form == 5 ? palm::lance : palm::laurel;
    if (plant.distant) {
        // Fold the distant spray along its shoot. A tapered side turned
        // towards the sky keeps the canopy visible from above and below.
        const V dir = radial(a + buds.uniform(-0.83f, 0.83f));
        const V right = glm::cross(up, dir), axis = glm::normalize(dir - up * buds.uniform(0.35f, 1.56f));
        const V normal = glm::cross(axis, right);
        const auto first = std::uint32_t(plant.leaves.vertices.size());
        for (float t : {0.f, 1.f})
            for (float u : {-1.f, 0.f, 1.f}) {
                const float f = std::abs(u);
                const V p = tip + span * (right * (u * (0.78f + 0.33f * t)) + axis * (2 * t - 1) +
                                          normal * (0.19f - 0.54f * f));
                const V n = glm::normalize(normal + 0.66f * u * right + axis * (t - 0.41f));
                plant.leaves.vertices.push_back(
                    {p, n, {0.5f * u + 0.5f, t}, glm::vec4(tint * (1.09f - 0.23f * f), 1), glm::vec4(right, -1)});
            }
        join(plant.leaves, first, 3);
        join(plant.leaves, first + 1, 3);
        return;
    }
    // Short, alternating laterals give the street trees a dense interior
    // and a ragged silhouette. Give each small leaf a folded midrib with
    // fewer vertices than the larger leaves on the open shoreline.
    if (fine) {
        const int shoots = span < 1.f ? 3 : 6;
        for (int s = 0; s < shoots; ++s) {
            const V out = radial(a + 2.39996f * s + buds.uniform(-0.49f, 0.49f));
            const V side = glm::cross(up, out);
            const V dir = glm::normalize(out + up * buds.uniform(-0.64f, 1.31f));
            const V bend = up * buds.uniform(-0.19f, 0.73f) + side * buds.uniform(-0.44f, 0.44f);
            const float length = span * buds.uniform(0.55f, 0.92f);
            const auto twig = [&](float t) { return tip + length * t * (dir + (1 - t) * bend); };
            const V wood(0.104f, 0.085f, 0.046f);
            bough(plant.stem, twig, 0.011f, 0.002f, wood, middle ? 2 : 5, middle ? 3 : 4);
            const V hue = tint * glm::mix(V(0.66f, 0.81f, 0.74f), V(1.43f, 1.3f, 0.81f), buds.uniform());
            const int fans = 5 + int(buds.next() % 3);
            for (int j = 0; j < fans; ++j) {
                const float f = 0.16f + 0.84f * (j + 1) / fans;
                const V origin = twig(f);
                const V aim =
                    glm::normalize(dir * 0.52f + side * (j % 2 ? 0.74f : -0.74f) + up * buds.uniform(-0.59f, 0.87f));
                const V cross = glm::normalize(glm::cross(up, aim));
                const float reach = buds.uniform(0.26f, 0.53f) * std::min(span, 1.19f);
                const float hook = buds.uniform(-0.28f, 0.84f);
                const auto bud = [&](float t) { return origin + reach * t * (aim + up * (hook * (1 - t))); };
                if (!middle) bough(plant.stem, bud, 0.0039f, 0.001f, wood, 2, 3);
                const int count = 6 + int(buds.next() % 4);
                const float size = buds.uniform(0.129f, 0.219f) * glm::clamp(span, 0.72f, 1.12f);
                for (int k = 0; k < count; ++k) {
                    const float t = (k + 1.f) / count, sign = k % 2 ? 1.f : -1.f;
                    const V root = bud(t);
                    const V ray = glm::normalize(aim * (0.39f + t * 0.53f) + cross * (sign * (1.1f - 0.64f * t)) +
                                                 up * buds.uniform(-0.79f, 0.32f));
                    const float roll = buds.uniform(-0.75f, 0.75f);
                    const V across = glm::normalize(glm::cross(up, ray) + up * roll);
                    const V normal = glm::normalize(glm::cross(ray, across));
                    const float l = size * buds.uniform(0.74f, 1.17f);
                    const float w = l * buds.uniform(0.19f, 0.31f);
                    const V pigment = hue * ((0.43f + 0.41f * f + 0.37f * t) * buds.uniform(0.72f, 1.3f));
                    const V crown = glm::normalize(root - tip + up * 0.43f);
                    if (caster && (j + k) % 3 != 0) continue;
                    if (middle && !caster && k < count / 2 && k % 2) continue;
                    auto& mesh = plant.leaves;
                    const auto first = std::uint32_t(mesh.vertices.size());
                    const auto put = [&](float u, float v) {
                        const auto row = shape[u < 0.4f ? 2 : 5];
                        const float width = w * row.width * 5.45f;
                        const float curve = 4 * u * (1 - u);
                        const V p = root + ray * (u * l) + across * (v * width + curve * l * row.span) +
                                    normal * (curve * l * row.rise) +
                                    normal * (w * (0.25f * std::abs(v) - u * u * 0.55f));
                        const V n = glm::normalize(normal + 0.45f * crown - 0.33f * v * across + 0.25f * u * ray);
                        mesh.vertices.push_back({p,
                                                 n,
                                                 {u, 0.5f + 0.5f * v},
                                                 glm::vec4(pigment * (0.72f + 0.43f * u), 1),
                                                 glm::vec4(ray, 1.f + l)});
                    };
                    put(0, 0);
                    if (middle) {
                        const float spread = caster ? 3.1f : 1.5f;
                        put(0.49f, -spread);
                        put(0.49f, spread);
                        put(1, 0);
                        for (unsigned i : {0u, 1u, 2u, 1u, 3u, 2u}) mesh.indices.push_back(first + i);
                        continue;
                    }
                    put(0.23f, -1);
                    put(0.23f, 1);
                    put(0.52f, 0);
                    put(0.76f, -0.85f);
                    put(0.76f, 0.85f);
                    put(1, 0);
                    for (unsigned i : {0u, 1u, 3u, 0u, 3u, 2u, 1u, 4u, 3u, 2u, 3u, 5u, 3u, 4u, 6u, 3u, 6u, 5u})
                        mesh.indices.push_back(first + i);
                }
            }
        }
        return;
    }
    const int count = span < 1.f ? 3 : (shore ? 5 : 6);
    for (int s = 0; s < count; ++s) {
        const V out = radial(a + 2.39996f * s + buds.uniform(-0.4f, 0.4f));
        const V side = glm::cross(up, out);
        const V dir = glm::normalize(out + up * buds.uniform(-0.69f, 1.43f));
        const V bend = up * buds.uniform(-0.28f, 0.55f) + side * buds.uniform(-0.41f, 0.41f);
        const float reach = span * buds.uniform(0.61f, 0.93f);
        const auto twig = [&](float t) { return tip + reach * t * (dir + (1 - t) * bend); };
        bough(plant.stem, twig, 0.008f, 0.0017f, V(0.17f, 0.119f, 0.052f), middle ? 2 : 4, 3);
        const V hue = tint * glm::mix(V(0.73f, 0.84f, 0.92f), V(1.34f, 1.22f, 0.77f), buds.uniform());
        const int leaves = 9 + int(buds.next() % 6);
        for (int j = 0; j < leaves; ++j) {
            // Paired, leathery blades along the mangrove shoots.
            const float t = shore ? (2 * (j / 2) + 1.f) / (leaves + 1.f) : (j + 1.f) / leaves;
            const float sign = j % 2 ? 1.f : -1.f;
            const V along = dir + (1 - 2 * t) * bend;
            const V aim = along * buds.uniform(0.34f, 0.94f) + side * (sign * buds.uniform(0.48f, 1.24f)) +
                          up * buds.uniform(-0.69f, 0.72f);
            const float length = glm::clamp(span, 0.57f, 1.56f) * buds.uniform(0.17f, 0.266f);
            const V pigment = hue * (0.73f + 0.45f * t) * buds.uniform(0.74f, 1.26f);
            blade(plant.leaves, twig(t), glm::normalize(aim), length, buds, pigment, shape, plant.detail, j);
        }
    }
}

// Only the close meshes on the open banks carry understorey. Break up
// the line where the bole meets the ground with bent blades and saplings.
inline void understorey(Plant& plant, Random seed) {
    auto& m = plant.stem;
    const int patches = 27 + int(seed.next() % 18);
    for (int j = 0; j < patches; ++j) {
        const V out = radial(seed.uniform(0, 6.28f));
        const V p = out * seed.uniform(0.36f, 2.74f);
        const float reach = seed.uniform(0.12f, 0.34f);
        const V hue = glm::mix(V(0.247f, 0.32f, 0.092f), V(0.45f, 0.33f, 0.138f), seed.uniform() * seed.uniform());
        for (int k = 0; k < 11; ++k) {
            const V dir = radial(seed.uniform(0, 6.28f)), right = glm::cross(up, dir);
            const V foot = p + dir * seed.uniform(0, 0.12f);
            const float length = reach * seed.uniform(0.84f, 1.82f);
            const float bend = seed.uniform(0.65f, 2.77f);
            const float width = seed.uniform(0.003f, 0.011f);
            for (int i = 0; i <= 5; ++i) {
                const float t = i * 0.2f;
                const V spine = foot + (length / bend) * (up * std::sin(bend * t) + dir * (1 - std::cos(bend * t))) -
                                up * (i ? 0.f : 0.22f);
                const V normal = up * std::sin(bend * t) - dir * std::cos(bend * t);
                const auto idx = std::uint32_t(m.vertices.size());
                for (float sign : {-1.f, 1.f}) {
                    const V position = spine + right * (width * sign * (1 - 0.98f * t * t));
                    m.vertices.push_back(
                        {position, normal, {0.29f + sign * 0.03f, t}, glm::vec4(hue * (0.21f + 1.23f * t), 1)});
                }
                if (i) join(m, idx - 2, 2);
            }
        }
        if (j % 13 == 1) {
            const auto stem = [&](float t) { return p + out * (0.32f * t * t) + up * (t * reach * 1.93f - 0.18f); };
            bough(m, stem, 0.024f, 0.004f, V(0.146f, 0.113f, 0.062f), 5, 5);
            for (int k = 0; k < 3; ++k)
                leafShoots(plant, seed, stem(1 - 0.21f * k), float(j + k), reach * 1.62f, V(0.125f, 0.218f, 0.054f));
        }
    }
}

// Follow the centre line of the host. Both leaves and stems use its wind transform.
template <class Path>
inline void creeper(MeshData& vines, Path host, float height, float base, float tip, Random& seed) {
    for (int j = 0; j < 6; ++j) {
        const float length = height * seed.uniform(0.52f, 1.f);
        const float angle = j * 2.4f, turn = seed.uniform(-2.3f, 3.6f);
        const auto stem = [&](float t) {
            const float a = angle + turn * t + 0.32f * std::sin(12 * t + angle);
            const float h = t * length;
            return host(h) + radial(a) * (glm::mix(base, tip, h / height) + 0.009f * std::cos(24 * t));
        };
        bough(vines, stem, 0.013f, 0.003f, V(0.081f, 0.048f, 0.019f), 36, 5);
        for (float t = 0.018f; t < 0.99f; t += seed.uniform(0.075f, 0.19f) / length) {
            const V root = stem(t);
            const V n = glm::normalize(root - host(length * t));
            const V sweep = n * seed.uniform(0.064f, 0.226f) + glm::cross(up, n) * seed.uniform(-0.15f, 0.15f);
            const float fall = seed.uniform(0.043f, 0.28f) * glm::smoothstep(0.f, 0.16f, t);
            const auto shoot = [&](float u) { return root + sweep * u + up * u * (0.12f - fall * u); };
            bough(vines, shoot, 0.004f, 0.001f, V(0.105f, 0.083f, 0.026f), 3, 3);
            const V tint = glm::mix(V(0.047f, 0.086f, 0.012f), V(0.236f, 0.211f, 0.043f), seed.uniform());
            for (int k = 1; k <= 6; ++k) {
                const V d = n * 0.55f + glm::cross(up, n) * (k % 2 ? 0.73f : -0.73f) + up * seed.uniform(-1.3f, 0.25f);
                blade(vines, shoot(k / 6.f), glm::normalize(d), seed.uniform(0.086f, 0.174f), seed,
                      tint * seed.uniform(0.61f, 1.17f));
            }
        }
    }
}

inline void hardwood(Plant& plant, Random& rng, int form, bool fine = false) {
    struct Habit {
        float height, radius, fork, caliper;
        int limbs;
        V hue;
    };
    constexpr Habit types[] = {{7.7f, 3.8f, 0.27f, 0.246f, 9, {0.108f, 0.182f, 0.052f}},
                               {6.1f, 4.6f, 0.22f, 0.243f, 8, {0.138f, 0.19f, 0.055f}},
                               {10.5f, 2.95f, 0.32f, 0.204f, 9, {0.065f, 0.148f, 0.064f}},
                               {4.8f, 3.38f, 0.106f, 0.176f, 7, {0.072f, 0.164f, 0.088f}},
                               {8.4f, 5.1f, 0.42f, 0.295f, 8, {0.157f, 0.193f, 0.063f}},
                               {9.3f, 4.2f, 0.24f, 0.316f, 11, {0.077f, 0.143f, 0.038f}},
                               {6.35f, 3.28f, 0.36f, 0.21f, 7, {0.142f, 0.212f, 0.053f}},
                               {7.05f, 2.71f, 0.45f, 0.176f, 7, {0.115f, 0.192f, 0.062f}},
                               {5.62f, 3.62f, 0.29f, 0.243f, 6, {0.139f, 0.194f, 0.043f}},
                               {4.73f, 3.45f, 0.25f, 0.188f, 6, {0.115f, 0.154f, 0.048f}}};
    const auto& habit = types[form];
    const bool middle = plant.detail != palm::BladeDetail::Full;
    const bool far = plant.distant || middle;
    const float h = habit.height * rng.uniform(0.91f, 1.08f), r = habit.radius * rng.uniform(0.83f, 1.14f);
    const float phase = rng.uniform(0, 6.28f), caliper = habit.caliper * rng.uniform(0.81f, 1.16f);
    const V grain = V(0.258f, 0.219f, 0.182f) * rng.uniform(0.79f, 1.31f);
    const V lean = radial(phase) * rng.uniform(0.36f, 1.61f), crook = radial(phase + 1.71f) * rng.uniform(0.14f, 0.43f);
    const auto trunk = [&](float t) {
        return up * ((h + 0.41f) * t - 0.41f) + lean * (t * t + 0.095f * std::sin(t * 12)) +
               crook * (std::sin(8 * t) + 0.23f * std::sin(t * 19));
    };
    TreeFork forkSkin;
    const float split = habit.fork * (0.85f + 0.28f * std::sin(phase * 3.7f));
    const float shoulder = split + 0.185f;
    if (far) {
        bough(plant.stem, trunk, caliper, 0.025f, grain, middle ? 12 : 6, middle ? 9 : 6, true);
    } else {
        const float neck = caliper * (1 - 0.81f * shoulder);
        forkSkin.trace([&](float t) { return trunk(t * shoulder); }, 18, caliper * 1.14f, neck, caliper * 0.49f);
        const auto leader = [&](float t) { return trunk(glm::mix(shoulder - 0.023f, 1.f, t)); };
        bough(plant.stem, leader, neck * 0.99f, 0.018f, grain, 24, 14, false, 0);
        Random roots{rng.state};
        // Swollen scars from shed branches interrupt the long smooth bole.
        for (int i = 0; i < 3; ++i) {
            const float level = roots.uniform(0.13f, split + 0.07f);
            const V axis = radial(roots.uniform(0, 6.28f));
            const V offset = (axis + up * roots.uniform(0.22f, 0.8f)) * caliper * (1 - level);
            forkSkin.trace([&](float t) { return trunk(level) + offset * t; }, 1, caliper * 0.49f, caliper * 0.29f,
                           caliper * 0.45f);
        }
        const int flutes = 5 + int(roots.next() % 4);
        for (int j = 0; j < flutes; ++j) {
            const V out = radial(phase + j * 6.283185f / flutes + roots.uniform(-0.19f, 0.19f));
            const float length = caliper * roots.uniform(1.91f, 3.64f);
            const float anchor = roots.uniform(0.78f, 1.32f) / (h + 0.41f);
            const V bend = glm::cross(up, out) * roots.uniform(-0.14f, 0.14f);
            const auto root = [&](float t) {
                const float f = 1 - t;
                return trunk(anchor * f * f * f + 0.438f / (h + 0.41f) * (1 - f * f * f)) + out * (length * t) +
                       bend * std::sin(3.14f * t) - up * (0.17f * t * t * t);
            };
            forkSkin.trace(root, 8, caliper * 0.77f, caliper * 0.125f, caliper * 0.54f);
        }
    }
    if (form >= 6) {
        // Arching prop roots brace the windward trees. Fork the arches
        // above the mud and carry the large roots through the LOD switch.
        Random roots{rng.state};
        const int props = 4 + int(roots.next() % 5);
        for (int j = 0; j < props; ++j) {
            const V out = radial(phase + j * 6.283185f / props + roots.uniform(-.45f, .45f));
            const V side = glm::cross(up, out);
            const float altitude = roots.uniform(.36f, form == 9 ? 1.54f : 1.04f);
            const V start = trunk((altitude + .41f) / (h + .41f));
            const float reach = roots.uniform(.43f, 1.02f) + altitude * .51f;
            const float girth = caliper * roots.uniform(.46f, .81f);
            const float turn = roots.uniform(-1.8f, 1.8f);
            const auto prop = [&](float t) {
                const auto row = palm::sample(palm::propRoot, t);
                const float drift = row.span * turn + .047f * std::sin(12 * t + turn) * t;
                const float drop = (row.rise - 1) * altitude - .31f * t * t;
                return start + reach * (out * row.ahead + side * drift) + up * drop;
            };
            // Carry the root collar into the continuous trunk skin. Only
            // the portion clear of the trunk needs its own ring sweep.
            if (!far)
                forkSkin.trace([&](float t) { return prop(.32f * t); }, 5, girth * 1.12f, girth * .66f, girth * .58f);
            bough(plant.stem, prop, girth, girth * .45f, grain * .72f, far ? 3 : 16, far ? 3 : 9, false, .3f,
                  &palm::propRoot);
            if (!far && altitude > .64f) {
                const V fork = prop(.46f + .11f * std::sin(j * 4.82f));
                const auto toe = [&](float t) {
                    const auto row = palm::sample(palm::propRoot, t);
                    return fork + (side * (j % 2 ? .54f : -.54f) + out * .19f) * row.ahead +
                           up * (fork.y * (row.rise - 1) - .23f * t);
                };
                bough(plant.stem, toe, girth * .51f, girth * .17f, grain * .65f, 10, 6);
            }
        }
    }
    if (!far && (form == 2 || (form == 4 && phase < 3.14f))) {
        Random buds{unsigned(phase * 10000) + 177u};
        const float reach = (h + 0.41f) * shoulder - 0.41f;
        const auto host = [&](float y) { return trunk((y + 0.41f) / (h + 0.41f)); };
        creeper(plant.leaves, host, reach, caliper * 1.08f, caliper * (1 - 0.81f * shoulder), buds);
    }
    const int count = habit.limbs + int(rng.next() % 3);
    for (int j = 0; j < count; ++j) {
        const float rank = float(j) / (count - 1);
        const float a = phase + j * 2.39996f + rng.uniform(-0.49f, 0.49f);
        const V out = radial(a), side = glm::cross(out, up);
        const float attach = glm::mix(split, 0.78f, rank * rank * 0.63f + 0.37f * rank);
        const V base = trunk(attach);
        const float width = r * rng.uniform(0.71f, 1.16f) * std::sqrt(1 - 0.89f * rank * rank);
        const float rise = h * (glm::mix(form == 4 ? 0.79f : 0.62f, 1.f, rank) + rng.uniform(-0.09f, 0.06f)) - base.y;
        const float hook = rng.uniform(-0.41f, 0.41f);
        // A leader grows up out of the fork, spreads towards the light,
        // then turns up again at the outside of the crown.
        const auto limb = [&](float t) {
            const auto section = palm::sample(palm::leader, t);
            const float swing = hook * std::sin(5.5f * t) * t * (1 - t);
            return base + out * (width * section.ahead) + up * (rise * section.rise + 2.4f * swing) +
                   side * (section.span * width + hook * std::sin(t * 4.3f) + 0.06f * std::sin(12 * t) * t);
        };
        const float radius = caliper * (0.66f - 0.46f * rank);
        if (!far && attach < shoulder - 0.015f) {
            const float start = glm::clamp(0.74f / glm::length(limb(1) - base), 0.1f, 0.39f);
            const float joint = radius * (1 - 0.82f * start);
            forkSkin.trace([&](float t) { return limb(t * start); }, 8, radius, joint, radius * 0.87f);
            bough(
                plant.stem, [&](float t) { return limb(glm::mix(start - 0.019f, 1.f, t)); }, joint * 0.98f, 0.012f,
                grain, 24, 14, false, 0);
        } else {
            bough(plant.stem, limb, radius, 0.012f, grain, far ? 5 : 22, far ? 5 : 13);
        }
        const int forks = 4 + int(rng.next() % 3);
        for (int k = 0; k < forks; ++k) {
            const float f = float(k) / (forks - 1);
            const V start = limb(0.32f + 0.68f * f);
            const float sign = k % 2 ? 1.f : -1.f;
            const V delta = side * (sign * rng.uniform(0.43f, 1.47f)) + out * rng.uniform(0.07f, 0.69f) +
                            up * rng.uniform(-0.32f, 1.27f);
            // Bend across the shoot, keeping growth along it monotonic
            // even for the short, nearly horizontal laterals.
            const V end = delta - out * 0.21f;
            const V axis = glm::normalize(end);
            const V arc = out * (0.54f + 0.24f * hook) - up * 0.26f;
            const V bend = (arc - axis * glm::dot(arc, axis)) * std::min(1.f, glm::length(end));
            const auto fork = [&](float t) { return start + end * t + bend * (t * (1 - t)); };
            if (!plant.distant)
                bough(plant.stem, fork, 0.032f - 0.019f * f, 0.004f, grain, middle ? 3 : 10, middle ? 3 : 8, false,
                      .47f);
            const V tip = fork(1);
            const float span = rng.uniform(1.13f, 1.71f);
            const V tint =
                habit.hue * rng.uniform(0.79f, 1.21f) *
                glm::mix(V(0.58f, 0.65f, 0.75f), V(1.39f, 1.28f, 1.09f), glm::smoothstep(0.3f, 1.08f, tip.y / h));
            // The distant clump covers the same group of shoots. Give the
            // fine shoots a private stream so the next branch cannot move.
            Random buds{rng.next()};
            leafShoots(plant, buds, tip, a, span, tint, fine, form);
            if (!plant.distant && k % 2 == 0) {
                const V knot = fork(buds.uniform(0.27f, 0.64f));
                const V turn = side * (-sign * 0.48f) + up * buds.uniform(0.11f, 0.7f) + out * 0.34f;
                const auto shoot = [&](float t) { return knot + turn * t - up * (0.32f * t * (1 - t)); };
                bough(plant.stem, shoot, 0.012f, 0.002f, grain, middle ? 2 : 7, middle ? 3 : 6);
                leafShoots(plant, buds, shoot(1), a + 1.9f, span * 0.57f, tint * 0.8f, fine, form);
            }
        }
    }
    if (!far && form >= 6) understorey(plant, rng);
    if (!far) forkSkin.skin(plant.stem, std::max(0.035f, caliper * 0.197f), grain);
}
// A clump of cordylines. Follow the first Pachira blade on the CC0
// sheet from petiole to tip. Fold the two margins at the midrib.
inline MeshData borderPlant(Random& seed, int variety) {
    constexpr V pigment[] = {{1.3f, 1.31f, 1.29f}, {3.92f, 0.27f, 1.86f}, {2.36f, 1.43f, 0.78f}};
    MeshData mesh;
    const P axis(-43.5f, -163.5f), edge(-axis.y, axis.x);
    for (int j = 0; j < 21; ++j) {
        const V out = radial(j * 2.39996f + seed.uniform(-0.26f, 0.26f)), right = glm::cross(up, out);
        const float reach = seed.uniform(0.79f, 1.25f), rank = j / 20.f;
        const float arch = 0.46f + rank * 1.94f;
        const float wide = seed.uniform(0.061f, 0.124f);
        const V tint = pigment[variety] * seed.uniform(0.71f, 1.39f);
        for (int i = 0; i <= 8; ++i) {
            const float t = i / 8.f;
            const float a = arch * t + 0.12f;
            const V spine = (up * (std::sin(a) - 0.12f) + out * (0.996f - std::cos(a))) * (reach / arch);
            const V normal = up * std::sin(a) - out * std::cos(a);
            const float w = 0.012f + std::sin(3.14f * t) * wide;
            const auto first = std::uint32_t(mesh.vertices.size());
            for (float sign : {-1.f, 0.f, 1.f}) {
                const V p = spine + right * (w * sign) + normal * (w * 0.32f * std::abs(sign));
                const P uv =
                    (P(143, 188) + axis * (0.09f + t * 0.82f) + edge * (sign * 0.069f * 4 * t * (1 - t))) / 500.f;
                const V tone = tint * (0.27f + 0.79f * t) * (sign == 0 ? 1.32f : 1.f);
                mesh.vertices.push_back(
                    {p, glm::normalize(normal - right * (sign * 0.36f)), uv, glm::vec4(tone, 1), glm::vec4(right, 1)});
            }
            if (i) {
                join(mesh, first - 3, 3);
                join(mesh, first - 2, 3);
            }
        }
    }
    return mesh;
}
} // namespace demo::island
