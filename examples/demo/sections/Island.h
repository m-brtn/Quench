#pragma once

// Wind-blown coconut palms and broadleaf scrub for the island. Each species
// shares its cutout and a small set of different silhouettes across the shore.
#include "Demo.h"
#include <quench/render/MeshBuilder.h>

#include <algorithm>
#include <cmath>

namespace demo::island {
using namespace quench;
using namespace quench::render;
using V = glm::vec3;
using P = glm::vec2;
constexpr V up(0, 1, 0);
inline V radial(float a) { return {std::cos(a), 0, std::sin(a)}; }

// A pinnate frond. Bend the leaflets towards the tip, leave gaps where
// individual pinnae have torn, and keep a continuous central rib.
inline Result<TextureId> feather(Scene& scene) {
    constexpr int width = 512, height = 1024;
    std::vector<std::byte> data(width * height * 4);
    for (int j = 0; j < height; ++j) {
        const float y = (float(j) + 0.5f) / height;
        for (int i = 0; i < width; ++i) {
            const float x = std::abs((float(i) + 0.5f) / width * 2 - 1);
            const float t = y - x * (0.078f + 0.13f * y) + 0.016f * x * x;
            const float row = t * 51.f + 0.32f * std::sin(34.f * t) + (i < width / 2 ? 0.32f : 0.f);
            const float k = std::floor(row);
            const float seed = k * (i < width / 2 ? 3.17f : 1.83f);
            const float reach = std::sqrt(std::max(0.f, 4.f * t * (1 - t))) * (0.80f + 0.19f * std::sin(seed));
            const float along = x / std::max(reach, 0.001f);
            const float across = row - k - 0.5f + 0.23f * std::sin(7.4f * seed) * along;
            const float vein = std::abs(across);
            const bool spine = x < 0.043f - 0.036f * y;
            const float torn = std::sin(seed * 19.47f) > 0.86f ? 0.42f : 1.f;
            const bool leaf = t > 0.055f && along < torn && vein < 0.362f - 0.28f * along * along;
            const float light = spine ? 1.f : 0.81f + 0.11f * std::cos(seed) + 0.08f * std::cos(vein * 8.f);
            auto* p = &data[std::size_t((j * width + i) * 4)];
            // RG remaps the photograph to each curved pinna. Keep the centre rib continuous.
            p[0] = std::byte(int(255 * glm::clamp(spine ? y : along, 0.f, 1.f)));
            p[1] = std::byte(int(255 * glm::clamp(spine ? 0.5f : 0.5f + across, 0.f, 1.f)));
            p[2] = std::byte(int(255 * light));
            p[3] = spine || leaf ? std::byte{255} : std::byte{};
        }
    }
    return scene.addTexture({.width = width, .height = height, .pixels = data, .srgb = false, .name = "coconut frond"});
}

// A forked spray. RG runs along and across each blade of the scan, B is its local brightness.
// Keep gaps between the clusters even when the GPU filters many leaves per pixel.
inline Result<TextureId> spray(Scene& scene) {
    constexpr int size = 256;
    Random rng{271u};
    std::vector<std::byte> data(size * size * 4);
    for (std::size_t i = 0; i < data.size(); i += 4) {
        data[i] = data[i + 1] = std::byte{128};
        data[i + 2] = std::byte{138};
    }
    // Build forks from the centre out. Alternate leaves along each twig
    // and leave the intervening wedges open for light through the crown.
    const auto pixel = [&](int x, int y, P offset, float tone) {
        if (x < 1 || x >= size - 1 || y < 1 || y >= size - 1) return;
        auto* p = &data[std::size_t((y * size + x) * 4)];
        p[0] = std::byte(int(128 + 125 * offset.x));
        p[1] = std::byte(int(128 + 125 * offset.y));
        p[2] = std::byte(int(255 * glm::clamp(tone, 0.f, 1.f)));
        p[3] = std::byte{255};
    };
    const auto stem = [&](P a, P b) {
        const int steps = int(glm::length(b - a) * 1.6f) + 1;
        for (int j = 0; j <= steps; ++j) {
            const P c = glm::mix(a, b, float(j) / steps);
            pixel(int(c.x), int(c.y), P(0), 0.31f);
        }
    };
    const P start(128, 128);
    for (int i = 0; i < 14; ++i) {
        const float a = i * 2.4f + rng.uniform(-0.25f, 0.25f);
        const P arm(std::cos(a), std::sin(a));
        const P end = start + arm * rng.uniform(58, 103);
        stem(start, end);
        for (int j = 0; j < 5; ++j) {
            const P origin = glm::mix(start, end, 0.125f + j * 0.165f);
            const float b = a + (j % 2 ? 1.f : -1.f) * rng.uniform(0.39f, 1.42f);
            const P axis(std::cos(b), std::sin(b));
            const float reach = rng.uniform(19.f, 35.f);
            stem(origin, origin + axis * reach);
            const float tone = rng.uniform(0.345f, 0.668f);
            for (int k = 0; k < 18; ++k) {
                const float along = (k + 0.5f) / 18.f;
                const float angle = b + (k % 2 ? -1.f : 1.f) * rng.uniform(0.33f, 2.13f);
                const P d(std::cos(angle), std::sin(angle)), side(-d.y, d.x);
                const float length = rng.uniform(2.1f, 5.84f);
                const P c = origin + axis * (reach * along) + d * length;
                const P tilt = d * rng.uniform(-0.69f, 0.69f) + side * rng.uniform(-0.38f, 0.38f);
                const float light = tone * rng.uniform(0.72f, 1.13f) + along * 0.071f;
                for (int y = int(c.y) - 10; y <= int(c.y) + 10; ++y)
                    for (int x = int(c.x) - 10; x <= int(c.x) + 10; ++x) {
                        const P rel = (P(x, y) - c) / length;
                        const float u = glm::dot(rel, d), v = glm::dot(rel, side) * 2.16f;
                        if (u * u + std::abs(v) * (0.87f + 0.29f * u) > 1.f) continue;
                        const float fold = v < 0.f ? -0.22f : 0.22f;
                        pixel(x, y, P(u, glm::clamp(v, -1.f, 1.f)),
                              light * (0.93f + 0.32f * fold + 0.11f * u + 0.18f * tilt.x));
                    }
            }
        }
    }
    return scene.addTexture({.width = size, .height = size, .pixels = data, .srgb = false, .name = "coastal scrub"});
}

// A short shoot with a curved midrib and offset leaves. Encode each
// half of a leaf separately so the crease catches the light as it turns.
inline Result<TextureId> shoot(Scene& scene) {
    constexpr int size = 128;
    std::vector<std::byte> data(size * size * 4);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const P p = (P(x, y) + 0.5f) / float(size);
            float along = 0, across = 0, light = 0.46f;
            bool covered = std::abs(p.x - 0.5f) < 0.019f && p.y < 0.79f;
            for (int i = 0; i < 8; ++i) {
                const float sign = i % 2 == 0 ? 1.f : -1.f;
                const P d = i == 7
                                ? P(0.06f, 0.341f)
                                : P(sign * (0.39f - 0.083f * std::cos(i * 2.7f)), 0.239f + 0.064f * std::sin(i * 4.4f));
                const P q = p - P(0.5f, 0.043f + i * 0.087f);
                const float t = glm::dot(q, d) / glm::dot(d, d);
                if (t <= 0 || t >= 1) continue;
                const float v = (glm::dot(q, P(-d.y, d.x)) / glm::length(d) + sign * t * (1 - t) * 0.109f);
                const float width = 0.098f * std::sqrt(4 * t * (1 - t)) * (1.19f - t * 0.48f);
                if (std::abs(v) > width) continue;
                const float rib = std::abs(v) < 0.005f ? 0.116f : 0.f;
                along = 2.f * t - 1.f;
                across = v / width;
                light = 0.57f + 0.088f * std::cos(i * 4.2f) + rib + 0.099f * t - 0.073f * std::abs(v) / width;
                covered = true;
            }
            auto* pixel = &data[4 * std::size_t(y * size + x)];
            pixel[0] = std::byte(int(128 + 125 * along));
            pixel[1] = std::byte(int(128 + 125 * across));
            pixel[2] = std::byte(int(255 * light));
            pixel[3] = covered ? std::byte{255} : std::byte{};
        }
    return scene.addTexture({.width = size, .height = size, .pixels = data, .srgb = false, .name = "salt bush shoot"});
}

// Lay overlapping tapered blades into a seamless patch. R stores height,
// B dried straw and A the light caught by a blade. Keep roughness (G) at one.
inline Result<TextureId> sward(Scene& scene) {
    constexpr int size = 512;
    std::vector<std::byte> texels(size * size * 4);
    Random seed{153482u};
    for (std::size_t k = 0; k < texels.size(); k += 4) {
        texels[k + 1] = std::byte{255};
        texels[k + 3] = std::byte(32 + seed.next() % 36);
    }
    for (int clump = 0; clump < 2760; ++clump) {
        const P root(seed.uniform(0, size), seed.uniform(0, size));
        const float fan = seed.uniform(0, 6.28f);
        const float dry = seed.uniform();
        for (int blade = 0; blade < 9; ++blade) {
            const float a = fan + seed.uniform(-1.95f, 1.95f);
            const P d(std::cos(a), std::sin(a)), side(-d.y, d.x);
            const float bend = seed.uniform(-4, 4);
            const float light = seed.uniform(0.52f, 1.f);
            const float straw = glm::smoothstep(0.68f, 1.16f, dry + seed.uniform(-0.15f, 0.28f));
            const int length = 7 + int(seed.next() % 21);
            for (int j = 0; j <= length; ++j) {
                const float t = float(j) / length;
                const P mid = root + d * float(j) + side * (t * t * bend);
                for (int l = -1; l <= 1; ++l) {
                    const P p = mid + side * (l * (1.f - t * t));
                    auto* pixel = texels.data() + 4 * ((int(p.y + size) % size) * size + int(p.x + size) % size);
                    const int high = int(221.f * light * (0.39f + t * (1.52f - t)));
                    if (high < std::to_integer<int>(pixel[0])) continue;
                    pixel[0] = std::byte(high);
                    pixel[2] = std::byte(int(straw * 255));
                    pixel[3] = std::byte(int((174.f + 31.f * l) * light * (0.44f + 0.79f * t)));
                }
            }
        }
    }
    return scene.addTexture({.width = size, .height = size, .pixels = texels, .srgb = false, .name = "dune grass"});
}

inline void join(MeshData& mesh, std::uint32_t a, std::uint32_t stride) {
    const auto b = a + 1, c = a + stride;
    mesh.indices.insert(mesh.indices.end(), {a, b, c, c, b, c + 1});
}

struct Plant {
    MeshData stem, leaves;
    // Keep every random draw in the same order in both meshes. The same
    // tree must keep its branch tips and leaf age across a detail change.
    bool distant = false;
    void branch(V from, V to, float base, float tip, V bark, int sides, bool stipe = false) {
        if (distant) {
            if (base < 0.04f) return;
            sides = std::min(sides, 4);
        }
        const V axis = glm::normalize(to - from);
        const V u = glm::normalize(glm::cross(axis, V(0, 0, 1)));
        for (int i = 0; i <= sides; ++i) {
            const float a = 6.283185f * float(i) / float(sides);
            const V n = u * std::cos(a) + glm::cross(u, axis) * std::sin(a);
            const auto idx = std::uint32_t(stem.vertices.size());
            const float u = stipe ? float(i) / sides : 0.f;
            const glm::vec4 tangent(glm::cross(n, axis), 1);
            stem.vertices.push_back({from + base * n, n, {u, 0}, glm::vec4(bark * 0.68f, 1), tangent});
            stem.vertices.push_back(
                {to + tip * n, n, {u, stipe ? glm::length(to - from) : 0.f}, glm::vec4(bark, 1), tangent});
            if (i) join(stem, idx - 2, 2);
        }
    }

    void palm(Random& rng, int form) {
        // Vary whole growth habits. A tall open crown, a spreading canopy,
        // a wind-combed crown and a dense young palm read differently in silhouette.
        struct Habit {
            float height, girth, lean, pitch, spread, arch, reach, width, sweep;
            int leaves;
        };
        constexpr Habit habits[] = {{13.1f, 0.88f, 1.36f, 1.51f, 2.12f, 1.45f, 0.97f, 0.94f, 0.16f, 15},
                                    {10.5f, 1.07f, 2.82f, 1.25f, 1.43f, 1.18f, 1.10f, 1.18f, 0.23f, 21},
                                    {11.7f, 0.95f, 3.78f, 1.37f, 2.07f, 1.33f, 1.04f, 1.02f, 0.91f, 16},
                                    {8.52f, 1.19f, 0.81f, 1.76f, 2.03f, 1.02f, 0.82f, 1.28f, 0.11f, 25},
                                    {12.2f, 1.11f, 2.17f, 1.48f, 2.28f, 1.71f, 1.02f, 1.11f, 0.35f, 21},
                                    {9.45f, 1.13f, 1.48f, 1.62f, 1.71f, 1.19f, 0.93f, 1.16f, 0.52f, 18}};
        const auto& habit = habits[form];
        const float lean = habit.lean * rng.uniform(0.65f, 1.15f);
        const float height = habit.height * rng.uniform(0.94f, 1.06f);
        const float crook = rng.uniform(-0.74f, 0.84f);
        const float recovery = rng.uniform(0.37f, 1.28f);
        const auto trunk = [=](float t) {
            return V(lean * t * (1.f + recovery * (1.f - t)), height * t - 0.56f, crook * std::sin(3.14f * t) * t);
        };
        const auto radius = [&](float t) {
            return habit.girth * (0.131f + 0.16f * std::exp(-t * 15.f) + 0.12f * t * t * t * t);
        };
        // A continuous taper. Store the height before bending so the leaf scars stay attached to the stem.
        const int sides = distant ? 5 : 9;
        for (int i = 0; i <= 24; ++i) {
            const float t = float(i) / 24.f;
            const V axis = glm::normalize(trunk(t + 0.01f) - trunk(t - 0.01f));
            const V u = glm::normalize(glm::cross(axis, V(0, 0, 1)));
            const float tint = i < 24 ? rng.uniform(0.73f, 1.07f) : 0.66f;
            if (distant && i % 4) continue;
            for (int k = 0; k <= sides; ++k) {
                const float a = 6.283185f * float(k) / sides;
                const V n = u * std::cos(a) + glm::cross(axis, u) * std::sin(a);
                const auto idx = std::uint32_t(stem.vertices.size());
                const float swell = 1.f + 0.043f * std::sin(3.f * a + 0.56f * i + lean);
                const V bark = V(0.238f, 0.181f, 0.125f) * tint;
                stem.vertices.push_back({trunk(t) + n * (radius(t) * swell),
                                         n,
                                         {float(k) / sides, t * height},
                                         glm::vec4(bark, 1),
                                         glm::vec4(glm::cross(axis, n), -1)});
                if (i && k) join(stem, idx - sides - 2, sides + 1);
            }
        }
        const V crown = trunk(1);
        // Stubs of old frond bases overlap in a rough collar under the crown.
        for (int j = 0; !distant && j < 19; ++j) {
            const V out = radial(j * 2.4f + lean);
            const float age = j / 18.f;
            const V heel = trunk(0.99f - 0.057f * age) + out * 0.13f;
            branch(heel, heel + out * (0.24f + 0.067f * std::sin(j * 4.1f)) + up * (0.21f - 0.38f * age), 0.118f,
                   0.062f, V(0.211f, 0.116f, 0.044f) * (1.27f - age * 0.68f), 5);
        }
        // Save relative leaf age in alpha for plantSway. The oldest
        // ranks lose segments and bend under their own weight.
        const int count = habit.leaves + int(rng.next() % 5);
        const float spread = habit.spread + rng.uniform(-0.14f, 0.14f);
        const float phase = rng.uniform(0, 6.283f);
        const V sweep = radial(crook) * habit.sweep;
        for (int i = 0; i < count; ++i) {
            const float rank = float(i) / float(count - 1);
            const float a = phase + float(i) * 2.39996f + rng.uniform(-0.31f, 0.31f);
            const V out = radial(a), side = glm::cross(out, up);
            const float angle = habit.pitch - spread * rank + 0.29f * std::sin(i * 3.42f + lean);
            const float age = glm::clamp(rank + rng.uniform(-0.11f, 0.09f), 0.f, 1.f);
            const float broken = age > 0.67f && rng.uniform() < 0.31f ? rng.uniform(0.52f, 0.86f) : 1.f;
            const float reach = habit.reach * rng.uniform(3.64f, 6.14f);
            const float split = std::sin(lean * 31.f + i * 7.13f);
            const float roll = rng.uniform(-0.47f, 0.47f);
            // Leaves of one flush share their pigment. Young blades open pale, old
            // ones lose their green from the outside in (plantSway).
            const float flush = 0.5f + 0.5f * std::sin(i * 2.67f + lean * 14.f);
            const V spear = glm::mix(V(0.274f, 0.372f, 0.084f), V(0.418f, 0.449f, 0.142f), flush);
            const V mature = glm::mix(V(0.052f, 0.128f, 0.053f), V(0.137f, 0.192f, 0.049f), flush);
            const V hue = glm::mix(spear, mature, glm::smoothstep(0.f, 0.64f, rank));
            const auto first = std::uint32_t(leaves.vertices.size());
            const int ribs = distant ? 3 : 7;
            for (int j = 0; j <= ribs; ++j) {
                const float t = broken * float(j) / ribs;
                const float arc = habit.arch + 0.38f * std::cos(i * 4.3f + lean);
                const float bend = angle - arc * t;
                const V mid = crown + sweep * (1.9f * t * t) + side * (0.62f * split * t * t) +
                              (out * (std::sin(angle) - std::sin(bend)) + up * (std::cos(bend) - std::cos(angle))) *
                                  (reach / arc);
                const V n = up * std::cos(bend) - out * std::sin(bend);
                for (int k = -1; k <= 1; ++k) {
                    const float s = float(k);
                    const float width =
                        0.54f + 0.09f * std::sin(a * 5.f) + 0.083f * std::cos((7.f * j / ribs) * 3.73f + a);
                    const V p =
                        mid + side * (s * width * habit.width) + n * (s * roll - std::abs(s) * (0.29f + 0.31f * t));
                    leaves.vertices.push_back({p,
                                               glm::normalize(n + side * (s * 0.65f - roll)),
                                               {0.5f + s * 0.5f, t},
                                               glm::vec4(hue * (0.62f + 0.74f * t), age * 0.94f),
                                               glm::vec4(side, 1)});
                    if (j && k >= 0) join(leaves, first + std::uint32_t((j - 1) * 3 + k), 3);
                }
            }
        }
    }

    // A basal rosette for the understory. Outer ribs arch down to the
    // soil while the central spears are still opening.
    void rosette(Random& rng) {
        branch(-up * 0.22f, up * 0.43f, 0.17f, 0.24f, V(0.138f, 0.089f, 0.042f), 7);
        const int count = 15 + int(rng.next() % 8);
        for (int i = 0; i < count; ++i) {
            const float rank = float(i) / (count - 1);
            const V axis = radial(2.4f * i + rng.uniform(-0.15f, 0.15f));
            const V side = glm::cross(up, axis);
            const float len = rng.uniform(1.33f, 2.13f);
            const float start = 1.48f - 0.82f * rank;
            const V tint = glm::mix(V(0.262f, 0.352f, 0.064f), V(0.037f, 0.093f, 0.029f), rank);
            const auto first = std::uint32_t(leaves.vertices.size());
            for (int j = 0; j <= 8; ++j) {
                const float t = j / 8.f, angle = start - 1.28f * t;
                const V centre = up * 0.4f + (axis * (std::sin(start) - std::sin(angle)) +
                                              up * (std::cos(angle) - std::cos(start))) *
                                                 (len / 1.28f);
                const V normal = up * std::cos(angle) - axis * std::sin(angle);
                for (int k = -1; k <= 1; ++k) {
                    const V p = centre + side * (0.39f * k) - normal * (0.17f * std::abs(k));
                    leaves.vertices.push_back({p,
                                               glm::normalize(normal + 0.69f * float(k) * side),
                                               {0.5f + 0.5f * k, t},
                                               glm::vec4(tint * (0.51f + 0.84f * t), 0.72f * rank),
                                               glm::vec4(side, 1)});
                    if (j && k >= 0) join(leaves, first + std::uint32_t((j - 1) * 3 + k), 3);
                }
            }
        }
    }

    // Short, stockier fan palms. Each blade folds about a rib and splits away from its neighbours
    // halfway along the fan. UV.y is the distance from the stem for the same wind response as a coconut.
    void fanPalm(Random& rng, int form) {
        const float openness = float(form % 3) * 0.5f;
        const int blades = 30 - int(8 * openness);
        const float radius = rng.uniform(0.91f, 1.11f) * (1.08f - 0.15f * openness);
        const V crown(rng.uniform(-0.74f, 1.14f), rng.uniform(7.43f, 9.34f), rng.uniform(-0.83f, 0.71f));
        branch(-up * 0.53f, crown, 0.32f, 0.23f, {0.146f, 0.099f, 0.046f}, 9, true);
        branch(crown - up * 1.23f, crown, 0.24f, 0.52f, {0.117f, 0.077f, 0.043f}, 9, true);
        for (int j = 0; j < blades; ++j) {
            const V out = radial(j * 2.4f + rng.uniform(-0.33f, 0.33f));
            const V side = glm::cross(out, up);
            const float rank = float(j) / (blades - 1);
            const float angle =
                1.54f - 0.32f * openness - (2.54f - 0.86f * openness) * rank + 0.13f * std::sin(j * 3.71f + crown.x);
            const V normal = up * std::cos(angle) - out * std::sin(angle);
            const V axis = out * std::cos(angle) + up * std::sin(angle);
            const V hub = crown + axis * (rng.uniform(0.84f, 1.48f) + 0.51f * openness);
            const V hue = V(0.112f, 0.19f, 0.117f) * rng.uniform(0.56f, 1.3f);
            const float age = glm::clamp(0.79f * rank + rng.uniform(-0.11f, 0.06f), 0.f, 1.f);
            const auto stalk = std::uint32_t(leaves.vertices.size());
            for (float t : {0.f, 1.f})
                for (float s : {-1.f, 1.f})
                    leaves.vertices.push_back({glm::mix(crown, hub, t) + side * s * 0.047f,
                                               normal,
                                               {-1.5f, t * 0.43f},
                                               glm::vec4(hue, age * 0.94f),
                                               glm::vec4(side, 1)});
            join(leaves, stalk, 2);
            for (int i = -12; i <= 12; ++i) {
                if (age > 0.68f && rng.uniform() < 0.13f) continue;
                const float len = radius * rng.uniform(1.46f, 2.01f) * (age > 0.76f ? rng.uniform(0.63f, 1.f) : 1.f);
                if (distant && i % 2) continue;
                const auto first = std::uint32_t(leaves.vertices.size());
                for (float t : {0.f, 0.51f, 0.79f, 1.f}) {
                    if (distant && t == 0.79f) continue;
                    for (float s : {-1.f, 1.f}) {
                        const float halfWidth =
                            distant ? (t > 0.9f ? 0.18f : 0.98f) : (t > 0.9f ? 0.031f : (t > 0.71f ? 0.34f : 0.493f));
                        const float a = 0.096f * (i + s * halfWidth);
                        const V ray = side * std::sin(a) + axis * std::cos(a);
                        const float crease = std::sin(1.84f * i + j * 4.65f);
                        const V p = hub + ray * (len * t) - up * ((0.51f + crease * 0.26f) * t * t * t) +
                                    normal * (s * 0.051f * t * (1.f - t * t * t) + crease * 0.064f * t);
                        const V n = glm::normalize(normal + axis * (t * t * 0.91f) + side * (0.38f * s));
                        leaves.vertices.push_back({p,
                                                   n,
                                                   {-1.5f + 0.5f * s, 0.43f + 0.57f * t},
                                                   glm::vec4(hue * (0.62f + 0.51f * t + 0.22f * crease), age * 0.94f),
                                                   glm::vec4(side, 1)});
                    }
                }
                join(leaves, first, 2);
                join(leaves, first + 2, 2);
                if (!distant) join(leaves, first + 4, 2);
            }
        }
    }

    // Sea oats grow from a few close-set crowns. The old outer blades
    // fold back onto the sand, younger ones shelter the flowering stems.
    void tuft(Random& rng, float straw) {
        const V seed(0.44f, 0.317f, 0.151f);
        const V green = glm::mix(V(0.058f, 0.106f, 0.039f), V(0.227f, 0.208f, 0.073f), straw);
        for (int j = 0; j < 7; ++j) {
            const V root = radial(j * 2.4f) * rng.uniform(0, 0.88f) - 0.11f * up;
            const float size = rng.uniform(0.49f, 1.06f);
            const V lean = radial(0.41f) * rng.uniform(0.06f, 0.37f);
            for (int k = 0; k < 9; ++k) {
                const bool flowering = k == 0 && j % 5 == 0;
                const V d = radial(k * 2.4f + j);
                const float arch = k * 0.104f;
                const V side = glm::cross(d, up);
                const float len = size * (flowering ? 1.38f : rng.uniform(0.71f, 1.22f));
                const float width = flowering ? 0.006f : rng.uniform(0.009f, 0.024f);
                const V tint =
                    glm::mix(green, seed, flowering ? 0.8f : arch * arch * straw) * rng.uniform(0.67f, 1.21f);
                const auto first = std::uint32_t(leaves.vertices.size());
                const int steps = flowering || arch > 0.52f ? 3 : 2;
                for (int l = 0; l <= steps; ++l) {
                    const float t = float(l) / float(steps);
                    const V p = root + len * t * (up * (1.f - t * arch) + lean + t * d * (0.1f + 0.72f * arch));
                    const V n = glm::normalize(up * (0.55f + t * arch) - d + side * (0.5f - t));
                    const V w =
                        (side + d * (t - 0.4f)) * width * (flowering ? (l == 2 ? 2.9f : 1.f) : 1.f - 0.96f * t * t);
                    V hue = glm::mix(tint, seed, t * t * t * straw * 0.68f) * (0.16f + 0.98f * t);
                    for (float sign : {-1.f, 1.f}) leaves.vertices.push_back({p + w * sign, n, {}, glm::vec4(hue, 1)});
                    if (l) join(leaves, first + 2 * (l - 1), 2);
                }
            }
        }
    }

    // Low woody scrub. Each spray grows out from a real fork, with pairs
    // of cupped leaves alternating up the shoot and some bare, dead ends.
    void brush(Random& rng, int form) {
        const V wood(0.12f, 0.081f, 0.052f);
        const V green = form == 0   ? V(0.071f, 0.119f, 0.055f)
                        : form == 1 ? V(0.12f, 0.151f, 0.053f)
                                    : V(0.087f, 0.142f, 0.098f);
        const V bias = radial(0.44f) * rng.uniform(0.11f, 0.38f);
        for (int j = 0; j < 8; ++j) {
            const V dir = radial(j * 2.4f);
            const float reach = rng.uniform(0.25f, 1.17f);
            const V fork = (dir * reach + bias) * 0.63f + up * rng.uniform(0.17f, 0.47f);
            branch(-up * 0.23f, fork, 0.023f, 0.01f, wood, 4);
            for (int k = 0; k < 5; ++k) {
                const V out = radial(k * 2.4f + j);
                const V tip = dir * reach + bias + out * rng.uniform(0.12f, 0.47f) +
                              up * (rng.uniform(0.73f, 1.35f) - 0.41f * reach);
                const V axis = glm::normalize(tip - fork);
                const V side = glm::normalize(glm::cross(axis, up));
                branch(fork, tip, 0.009f, 0.002f, wood, 3);
                if (rng.uniform() < 0.075f) continue;
                const V shade = green * rng.uniform(0.61f, 1.26f);
                for (int i = 0; i < 6; ++i) {
                    const float t = 0.16f + 0.163f * i;
                    const V base = glm::mix(fork, tip, t);
                    const float angle = i * 2.4f + k;
                    const V ray = side * std::cos(angle) + glm::cross(side, axis) * std::sin(angle);
                    const V forward = glm::normalize(axis * 0.86f + ray + up * 0.33f);
                    const V across = glm::normalize(glm::cross(forward, up));
                    const float len = rng.uniform(0.206f, 0.388f);
                    const V w = across * len * (form == 1 ? 0.32f : 0.45f);

                    const V n = glm::normalize(up + ray * 0.63f);
                    const V hue = (rng.uniform() < 0.039f ? V(0.19f, 0.122f, 0.058f) : shade) *
                                  glm::clamp(base.y * 1.22f, 0.19f, 1.17f) * rng.uniform(0.65f, 1.25f);
                    const auto a = std::uint32_t(leaves.vertices.size());
                    for (float v : {0.f, 0.53f, 1.f}) {
                        const V p = base + forward * (len * v) - up * (v * v * len * 0.33f);
                        for (float sign : {-1.f, 1.f})
                            leaves.vertices.push_back({p + sign * w,
                                                       glm::normalize(n + sign * across * 0.42f + forward * v * 0.56f),
                                                       {sign * 0.5f + 0.5f, v},
                                                       glm::vec4(hue * (0.67f + 0.62f * v), 1)});
                    }
                    join(leaves, a, 2);
                    join(leaves, a + 2, 2);
                }
            }
        }
    }

    void tree(Random& rng, int form = 0) {
        // A low spreading buttonwood, a narrow upright tree, multi-stemmed
        // sea grape, open umbrella and dense shade crown grow differently.
        const V wood = V(0.133f, 0.091f, 0.059f) * rng.uniform(0.68f, 1.32f);
        const float split = form == 3 ? 0.48f : form == 1 ? 1.36f : form == 4 ? 3.64f : 2.67f;
        const V fork =
            up * (split * rng.uniform(0.8f, 1.17f)) + radial(rng.uniform(0, 6.28f)) * rng.uniform(0.19f, 0.83f);
        const float caliper = rng.uniform(0.21f, 0.38f);
        branch(-up * 0.72f, fork, caliper, caliper * 0.59f, wood, 7);
        // Pair each growth habit with a family of leaf colours. Keep hue
        // variation coherent across a bough, even on distant mip levels.
        constexpr V mature[] = {{0.078f, 0.143f, 0.055f}, {0.116f, 0.143f, 0.055f}, {0.059f, 0.125f, 0.081f},
                                {0.102f, 0.164f, 0.101f}, {0.159f, 0.168f, 0.072f}, {0.072f, 0.126f, 0.053f}};
        constexpr V fresh[] = {{0.172f, 0.244f, 0.072f}, {0.226f, 0.239f, 0.089f}, {0.122f, 0.203f, 0.129f},
                               {0.199f, 0.269f, 0.142f}, {0.265f, 0.239f, 0.098f}, {0.142f, 0.198f, 0.092f}};
        const float season = rng.uniform(0.04f, 0.73f);
        const int limbs = (form == 4 ? 7 : form == 5 ? 13 : 9) + int(rng.next() % 4);
        const float phase = rng.uniform(0, 6.28f);
        const float spread = rng.uniform(0.83f, 1.22f);
        for (int j = 0; j < limbs; ++j) {
            const V axis = radial(phase + float(j) * 2.4f + rng.uniform(-0.49f, 0.49f));
            const float r = rng.uniform(0.59f, 3.78f);
            V centre = axis * r * spread + up * (7.94f - r * 0.74f + rng.uniform(-0.88f, 0.94f));
            if (form == 1) centre = axis * (r * 1.45f) + up * (5.71f - r * 0.33f + rng.uniform(-0.55f, 0.36f));
            if (form == 2) centre = axis * (r * 0.62f) + up * (10.72f - r * 1.56f) + V(0.78f, 0, 0.16f);
            if (form == 3) centre = axis * (r * 1.02f) + up * (4.48f - r * 0.38f + rng.uniform(-0.74f, 0.54f));
            if (form == 4) centre = axis * (r * 1.52f) + up * (8.4f - r * 0.36f);
            if (form == 5) centre = axis * (r * 1.2f) + up * (9.6f - r * 1.22f);
            // A windward shoulder and longer, lower boughs on the lee side.
            centre += V(0.21f, -0.23f, 0.08f) * (centre.x + r * 0.4f);
            centre.y += 0.47f * std::sin(centre.z + fork.x);
            const V elbow =
                glm::mix(fork, centre, 0.46f) + axis * 0.53f + glm::cross(up, axis) * (0.52f * std::sin(j * 3.79f));
            const V root = fork * rng.uniform(0.48f, 1.f);
            const V knee = glm::mix(root, elbow, 0.53f) + glm::cross(up, axis) * rng.uniform(-0.41f, 0.41f);
            if (distant) {
                // Keep both attachment points. The two bends are below the
                // width of a leaf cluster by the time this mesh takes over.
                branch(root, centre, 0.125f, 0.025f, wood, 3);
            } else {
                branch(root, knee, 0.125f, 0.08f, wood, 5);
                branch(knee, elbow, 0.08f, 0.054f, wood, 5);
                branch(elbow, centre, 0.063f, 0.022f, wood, 4);
            }
            const int twigs = 4 + int(rng.next() % 3);
            for (int k = 0; k < twigs; ++k) {
                const V d = radial(float(k) * 2.4f + float(j) + phase);
                const V across = glm::cross(up, d);
                const V tip = centre + d * rng.uniform(0.55f, 1.47f) + up * rng.uniform(-0.85f, 1.28f);
                const V twig = glm::mix(elbow, centre, 0.42f + 0.082f * k);
                branch(twig, tip, 0.035f, 0.008f, wood, 3);
                const float extent = rng.uniform(0.84f, 1.53f) * (form == 4 ? 0.79f : 1.f);
                const float flush = std::sin(phase * 1.72f + j * 4.3f + 0.38f * k);
                const float exposure = glm::smoothstep(-0.88f, 1.26f, tip.y - centre.y);
                const float age = glm::clamp(season + 0.33f * flush + 0.37f * exposure - 0.18f, 0.f, 1.f);
                V hue = glm::mix(mature[form], fresh[form], age) * rng.uniform(0.68f, 1.29f);
                // Sun-scorched outer clusters leave a few russet patches.
                const float dry = glm::smoothstep(0.91f, 1.f, std::cos(phase * 6.4f + 3.72f * j + 1.12f * k));
                hue = glm::mix(hue, V(0.233f, 0.129f, 0.049f), dry * exposure * 0.68f);
                // A thinner fork protrudes beyond some clumps. A few have shed
                // all their leaves. Keep the main branch layout deterministic.
                const float habit = std::sin(k * 13.42f + j * 7.7f + phase);
                if (!distant && habit > 0.26f) {
                    const V spur = tip + extent * (d * 0.85f + across * (0.67f * habit) + up * (0.42f + habit * 0.37f));
                    branch(tip, spur, 0.019f, 0.005f, wood, 3);
                    const V bud = spur + (up * 0.34f + axis * 0.22f - across * 0.31f);
                    branch(spur, bud, 0.008f, 0.001f, wood, 3);
                    if (habit < 0.98f) {
                        const V n = glm::normalize(axis + up * (1.1f - habit) + across * 0.61f);
                        const V right = glm::normalize(glm::cross(up, n));
                        const auto first = std::uint32_t(leaves.vertices.size());
                        for (float v : {-1.f, 1.f})
                            for (float u : {-1.f, 1.f}) {
                                const V offset = right * u * 0.69f + glm::cross(n, right) * v;
                                leaves.vertices.push_back({spur + offset * (extent * 0.55f),
                                                           glm::normalize(n + 0.79f * offset),
                                                           {u * 0.5f + 0.5f, v * 0.5f + 0.5f},
                                                           glm::vec4(hue * V(1.26f, 1.08f, 0.86f), 1),
                                                           glm::vec4(right, 1)});
                            }
                        join(leaves, first, 2);
                    }
                }
                // Fold two sprays about each twig with different inclinations.
                for (float side : {-1.f, 1.f}) {
                    const V normal = glm::normalize(d + up * rng.uniform(0.25f, 1.75f) + side * across * 1.09f);
                    // Preserve one spray per tip. Alternate its inclination
                    // and widen it slightly to retain projected coverage.
                    if (distant && side != ((k + j) % 2 ? -1.f : 1.f)) continue;
                    const V right = glm::normalize(glm::cross(up, normal));
                    const V vertical = glm::cross(normal, right);
                    const auto first = std::uint32_t(leaves.vertices.size());
                    // The middle ridge meets the twig. The two wings curl back,
                    // breaking up both the outline and the cast shadow.
                    const float curl = 0.21f + 0.15f * std::sin(j * 3.19f + k + phase);
                    for (float v : {-1.f, 1.f})
                        for (float u : {-1.f, 0.f, 1.f}) {
                            if (distant && u == 0.f) continue;
                            const V p = tip + (right * u + vertical * v * 0.91f - normal * (curl * u * u)) * extent *
                                                  (distant ? 1.24f : 1.f);
                            const float sun = glm::smoothstep(2.4f, form == 3 ? 5.2f : form == 1 ? 7.3f : 8.9f, p.y);
                            const V light = glm::mix(V(0.53f, 0.61f, 0.74f), V(1.34f, 1.29f, 1.15f), sun);
                            const V n = glm::normalize(normal + right * u * (2.f * curl) + vertical * v * 0.59f);
                            leaves.vertices.push_back({p,
                                                       n,
                                                       {u * 0.5f + 0.5f, v * 0.5f + 0.5f},
                                                       glm::vec4(hue * light, 1),
                                                       glm::vec4(right, 1)});
                        }
                    join(leaves, first, distant ? 2 : 3);
                    if (!distant) join(leaves, first + 1, 3);
                }
            }
        }
    }
};
} // namespace demo::island
