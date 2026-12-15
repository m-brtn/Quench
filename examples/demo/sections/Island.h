#pragma once

// Wind-blown coconut palms and broadleaf scrub for the island. Each species
// shares its cutout and a small set of different silhouettes across the shore.
#include "Demo.h"
#include "Palm.h"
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
            const float reach = std::sqrt(std::max(0.f, 4.f * t * (1 - t))) * (0.83f + 0.13f * std::sin(seed * 4.32f)) *
                                (1.f - 0.78f * glm::smoothstep(0.68f, 1.f, t));
            const float along = x / std::max(reach, 0.001f);
            const float across = row - k - 0.5f + (0.13f + 0.41f * along) * std::sin(7.4f * seed) * along;
            const float vein = std::abs(across);
            const bool spine = x < 0.043f - 0.036f * y;
            const float torn = std::sin(seed * 19.47f) > 0.86f ? 0.42f : 1.f;
            const bool leaf = t > 0.076f && along < torn && vein < 0.428f - 0.31f * along * along;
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
    // The intermediate mesh and its shadow keep the close tree's branch seed.
    palm::BladeDetail detail = palm::BladeDetail::Full;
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
            const float texU = stipe ? float(i) / sides : 0.f;
            const glm::vec4 tangent(glm::cross(n, axis), 1);
            stem.vertices.push_back({from + base * n, n, {texU, 0}, glm::vec4(bark * 0.68f, 1), tangent});
            stem.vertices.push_back(
                {to + tip * n, n, {texU, stipe ? glm::length(to - from) : 0.f}, glm::vec4(bark, 1), tangent});
            if (i) join(stem, idx - 2, 2);
        }
    }

    void palm(Random& rng, int form) {
        const bool middle = detail != palm::BladeDetail::Full;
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
                                    {9.45f, 1.13f, 1.48f, 1.62f, 1.71f, 1.19f, 0.93f, 1.16f, 0.52f, 18},
                                    {4.81f, 1.01f, 0.29f, 1.63f, 1.56f, 1.18f, 0.61f, 0.83f, 0.039f, 28},
                                    {5.42f, 0.87f, 0.46f, 1.49f, 1.55f, 1.01f, 0.71f, 0.91f, 0.06f, 24}};
        const bool datePalm = form >= 6;
        const auto& habit = habits[form];
        const float lean = habit.lean * rng.uniform(0.65f, 1.15f);
        const float height = habit.height * rng.uniform(0.94f, 1.06f);
        const float crook = rng.uniform(-0.74f, 0.84f);
        const float recovery = rng.uniform(0.37f, 1.28f);
        const auto trunk = [=](float t) {
            return V(lean * t * (1.f + recovery * (1.f - t)), height * t - 0.56f,
                     crook * std::sin(3.14f * t) * t * (datePalm ? 0.32f : 1.f));
        };
        const auto radius = [&](float t) {
            if (datePalm) return habit.girth * (0.255f + 0.34f * std::exp(-t * 3.86f) + 0.089f * t * t * t * t);
            return habit.girth * (0.131f + 0.16f * std::exp(-t * 15.f) + 0.12f * t * t * t * t);
        };
        // A continuous taper. Store the height before bending so the leaf scars stay attached to the stem.
        const int sides = distant ? 5 : middle ? 9 : datePalm ? 24 : 13;
        for (int i = 0; i <= 24; ++i) {
            const float t = float(i) / 24.f;
            const V axis = glm::normalize(trunk(t + 0.01f) - trunk(t - 0.01f));
            const V u = glm::normalize(glm::cross(axis, V(0, 0, 1)));
            const float tint = i < 24 ? rng.uniform(0.73f, 1.07f) : 0.66f;
            if ((distant && i % 4) || (middle && i % 2)) continue;
            // Stagger the heels left by cut fronds in alternating rows.
            const int rings = datePalm && !distant && !middle && i < 24 ? 3 : 1;
            for (int row = 0; row < rings; ++row) {
                const float f = t + float(row) / 72.f;
                for (int k = 0; k <= sides; ++k) {
                    const float a = 6.283185f * float(k) / sides;
                    const V n = u * std::cos(a) + glm::cross(axis, u) * std::sin(a);
                    const auto idx = std::uint32_t(stem.vertices.size());
                    const float swell = 1.f + 0.043f * std::sin(3.f * a + 0.56f * i + lean);
                    const float heel = 0.5f + 0.5f * std::cos(a * 8.f + i * 3.141593f);
                    const float rim = rings > 1 ? (row == 1 ? 0.046f : row == 2 ? 0.013f : 0.f) * heel : 0.f;
                    const float lift = rings > 1 ? 0.036f * heel : 0.f;
                    const V bark = (datePalm ? V(0.134f, 0.091f, 0.048f) : V(0.238f, 0.181f, 0.125f)) * tint;
                    const V normal = glm::normalize(n + up * ((row == 1 ? -0.29f : 0.46f) * rim * 23));
                    stem.vertices.push_back({trunk(f) + n * (radius(f) * swell + rim) + up * lift,
                                             normal,
                                             {float(k) / sides, f * height},
                                             glm::vec4(bark * (1 + rim * 6), 1),
                                             glm::vec4(glm::cross(axis, n), -1)});
                    if ((i || row) && k) join(stem, idx - sides - 2, sides + 1);
                }
            }
        }
        const V crown = trunk(1);
        auto fibres = rng;
        for (int j = 0; !distant && !middle && j < 24; ++j) {
            const float age = j / 23.f;
            const float f = 1.f - (0.10f + 0.79f * age) / height;
            const float a = j * 2.4f + lean;
            palm::sheath(stem, trunk(f), radial(a), radius(f), age, std::sin(j * 4.1f));
            if (j < 11 && fibres.uniform() < 0.73f) {
                for (int k = 0; k < 4; ++k) {
                    const V out = radial(a + fibres.uniform(-0.15f, 0.15f));
                    const float offset = fibres.uniform(-0.64f, 0.64f);
                    palm::fibre(stem, trunk(f), out, radius(f), offset, fibres.uniform(0.19f, 0.73f));
                }
            }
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
            const float age = glm::clamp(rank + rng.uniform(-0.11f, 0.09f), 0.f, 1.f) * (datePalm ? 0.68f : 1.f);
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
            const V foot = crown + out * (radius(1) * 0.60f) - up * (0.18f * rank);
            const palm::Frond frond{foot,
                                    out,
                                    side,
                                    sweep * 1.9f + side * (0.62f * split),
                                    hue,
                                    angle + 0.48f * rank * rank,
                                    habit.arch + 0.38f * std::cos(i * 4.3f + lean) + 0.83f * rank * rank,
                                    reach,
                                    habit.width,
                                    roll,
                                    age,
                                    broken};
            if (!distant) {
                frond.grow(leaves, rng, false, detail);
                continue;
            }
            distantFrond(frond, a);
        }
    }

    void distantFrond(const palm::Frond& frond, float a) {
        const auto first = std::uint32_t(leaves.vertices.size());
        constexpr int ribs = 5;
        for (int j = 0; j <= ribs; ++j) {
            const float t = frond.end * float(j) / ribs;
            const float bend = frond.angle - frond.arc * t;
            const V mid = frond.centre(t);
            const V n = up * std::cos(bend) - frond.out * std::sin(bend);
            for (int k = -1; k <= 1; ++k) {
                const float s = float(k);
                const float width = 0.68f + 0.07f * std::sin(a * 5.f) + 0.083f * std::cos((7.f * j / ribs) * 3.73f + a);
                const V p = mid + ((0.07f + 0.93f * glm::smoothstep(0.f, 0.22f, t)) *
                                   (1 - 0.64f * glm::smoothstep(0.66f, 1.f, t))) *
                                      (frond.side * (s * width * frond.width) +
                                       n * (frond.width * (s * frond.roll - std::abs(s) * (0.24f + 0.21f * t))));
                leaves.vertices.push_back({p,
                                           glm::normalize(n + frond.side * (s * 0.65f - frond.roll)),
                                           {0.5f + s * 0.5f, t},
                                           glm::vec4(frond.hue * (0.62f + 0.74f * t), frond.age * 0.94f),
                                           glm::vec4(frond.side, 1)});
                if (j && k >= 0) join(leaves, first + std::uint32_t((j - 1) * 3 + k), 3);
            }
        }
    }

    // The small palms have a compact crown tucked inside the old leaf bases.
    void rosette(Random& rng) {
        branch(-up * 0.22f, up * 0.43f, 0.17f, 0.20f, V(0.138f, 0.089f, 0.042f), 14, true);
        const int count = 15 + int(rng.next() % 8);
        for (int i = 0; i < count; ++i) {
            const float rank = float(i) / (count - 1);
            const float a = 2.4f * i + rng.uniform(-0.15f, 0.15f);
            const V out = radial(a), side = glm::cross(out, up);
            const float len = rng.uniform(1.33f, 2.13f);
            const float start = 1.49f - 0.89f * rank;
            const V tint = glm::mix(V(0.282f, 0.372f, 0.084f), V(0.053f, 0.119f, 0.039f), rank);
            const float skew = std::sin(a * 3.47f);
            const V base = up * (0.405f - 0.113f * rank) + out * (0.13f * rank);
            const palm::Frond frond{base,
                                    out,
                                    side,
                                    side * (0.13f * skew),
                                    tint,
                                    start,
                                    0.93f + 0.52f * rank + 0.15f * skew,
                                    len,
                                    0.48f + 0.06f * skew,
                                    0.23f * skew,
                                    rank * 0.76f,
                                    1.f};
            if (distant)
                distantFrond(frond, a);
            else {
                palm::sheath(stem, up * (0.086f + 0.23f * rank), out, 0.188f, 1 - rank, skew);
                frond.grow(leaves, rng, true);
            }
        }
    }

    // The fan carries a connected, pleated web out to the point where
    // individual fingers part. Their tips fold down under their own weight.
    void fanPalm(Random& rng, int form) {
        const bool middle = detail != palm::BladeDetail::Full;
        const float openness = float(form % 3) * 0.5f;
        const int blades = 33 - int(5 * openness);
        const float radius = rng.uniform(0.91f, 1.11f) * (1.08f - 0.15f * openness);
        const V crown(rng.uniform(-0.74f, 1.14f), rng.uniform(7.43f, 9.34f), rng.uniform(-0.83f, 0.71f));
        const int levels = distant ? 6 : middle ? 14 : 38, sides = distant ? 7 : middle ? 10 : 22;
        const auto spine = [&](float t) {
            return glm::mix(-up * .53f, crown, t) + radial(crown.y) * (.31f * std::sin(t * 3.141593f));
        };
        const auto girth = [](float t) {
            return .228f + .119f * std::exp(-t * 11) + .16f * glm::smoothstep(.77f, 1.f, t);
        };
        for (int j = 0; j <= levels; ++j) {
            const float t = float(j) / levels;
            const V p = spine(t);
            const auto first = std::uint32_t(stem.vertices.size());
            for (int k = 0; k <= sides; ++k) {
                const float f = float(k) / sides, a = f * 6.283185f;
                const V n = radial(a);
                const float r = girth(t) * (1 + .024f * std::sin(5 * a + 3 * t) + .019f * std::sin(j * 3.45f));
                stem.vertices.push_back({p + n * r,
                                         n,
                                         {f, p.y * .82f},
                                         glm::vec4(V(.18f, .146f, .094f) * (.86f + .12f * std::cos(j * 3.45f)), 1),
                                         glm::vec4(glm::cross(n, up), 1)});
                if (j && k) join(stem, first + k - sides - 2, sides + 1);
            }
        }
        if (!distant && !middle)
            for (int j = 0; j < 39; ++j) {
                const float age = j / 38.f, t = .995f - .247f * age;
                const V out = radial(j * 2.39996f);
                palm::sheath(stem, spine(t), out, girth(t), age, .53f * std::sin(j * 1.35f));
                if (j % 3 == 0) palm::fibre(stem, spine(t), out, girth(t), .27f, .32f + age * .49f);
            }
        for (int j = 0; j < blades; ++j) {
            const V out = radial(j * 2.4f + rng.uniform(-.33f, .33f)), side = glm::cross(out, up);
            const float rank = float(j) / (blades - 1);
            const float angle =
                1.54f - .32f * openness - (2.54f - .86f * openness) * rank + .13f * std::sin(j * 3.71f + crown.x);
            const V normal = up * std::cos(angle) - out * std::sin(angle),
                    axis = out * std::cos(angle) + up * std::sin(angle);
            const V base = crown + out * .19f - up * (rank * .26f);
            const float length = rng.uniform(.68f, 1.31f) + .29f * openness;
            const V hub = base + axis * length;
            const V hue = glm::mix(V(.239f, .291f, .078f), V(.059f, .136f, .061f), rank) * rng.uniform(.78f, 1.23f);
            const float age = glm::clamp(.83f * rank + rng.uniform(-.11f, .06f), 0.f, 1.f);
            const auto vertex = [&](V p, V n, float s, float t, float tone) {
                leaves.vertices.push_back({p,
                                           glm::normalize(n),
                                           {-1.5f + .5f * s, t},
                                           glm::vec4(hue * tone, age * .94f),
                                           glm::vec4(side, 1)});
            };
            const int rings = distant ? 1 : middle ? 2 : 6, facets = distant ? 3 : middle ? 4 : 7;
            for (int k = 0; k <= rings; ++k) {
                const float t = float(k) / rings, r = .028f + .054f * (1 - t) * (1 - t);
                const V centre = glm::mix(base, hub, t) + normal * (.36f * t * (1 - t));
                const auto first = std::uint32_t(leaves.vertices.size());
                for (int l = 0; l <= facets; ++l) {
                    const float a = l * 6.283185f / facets;
                    const V n = side * std::cos(a) + normal * std::sin(a);
                    vertex(centre + n * r, n, 0, t * .43f, .85f + .31f * t);
                    if (k && l) join(leaves, first + l - facets - 2, facets + 1);
                }
            }
            const int rays = distant ? 12 : middle ? 22 : 32;
            const float arc = (2.51f - .43f * openness) * (.68f + .32f * glm::smoothstep(0.f, .22f, rank));
            const float span = radius * (1.79f + .23f * std::sin(2.17f * j)) * (1 - .18f * age * age);
            const int cols = distant || middle ? 2 : 3;
            for (int i = 0; i < rays; ++i) {
                const float crease = std::sin(1.84f * i + j * 4.65f);
                const bool broken = age > .56f && std::sin(i * 18.57f + j * 7.75f) > .73f;
                const int last = broken ? 4 : 6;
                for (int k = 0; k <= last; ++k) {
                    if ((distant || middle) && k != 0 && k != 3 && k != last && !(middle && k == 5)) continue;
                    const auto row = palm::fanRay[k];
                    const float split = glm::smoothstep(.51f, .93f, row.ahead);
                    const float t = float(k) / 6;
                    const auto first = std::uint32_t(leaves.vertices.size());
                    for (int l = 0; l < cols; ++l) {
                        const float s = 2.f * l / (cols - 1) - 1;
                        const float w = k <= 3 ? .5f : .5f * row.width / row.ahead;
                        const float a = arc * ((i + .5f + s * w) / rays - .5f);
                        const V ray = side * std::sin(a) + axis * std::cos(a);
                        const V across = side * std::cos(a) - axis * std::sin(a);
                        const float pleat = (1 - std::abs(s)) * (1 - split) * .045f;
                        const float fall = age * .58f + .63f + .36f * crease;
                        // Cup the connected web. Its side margins curl back
                        // and the free ends droop by different amounts.
                        const float edge = std::sin(a);
                        const float cup = .22f * edge * edge + .084f * std::sin(j * 3.1f) * edge;
                        const float twist = .15f * std::sin(3 * a + j * 2.7f);
                        const float reach =
                            row.ahead * (1 - .23f * edge * edge + .078f * std::sin(j + 4 * a) + .14f * split * crease);
                        const float curve = (twist - cup) * reach * reach;
                        const V p = hub + span * (ray * reach + normal * (pleat * row.ahead + curve + row.rise * .38f) +
                                                  side * (row.span * crease) +
                                                  up * (std::min(0.f, row.rise) * fall - .12f * reach * reach));
                        const V n =
                            normal + across * (s * .63f + edge * .4f) + ray * (split * fall * 1.66f - 2 * curve);
                        vertex(p, n, s, .43f + .57f * t, (.69f + .46f * t + .11f * crease) * (1 + pleat * 6));
                        if (k && l) join(leaves, first + l - cols - 1, cols);
                    }
                }
            }
        }
    }

    // Narrow, rolled blades emerge from several closely spaced tillers.
    // The dry leaves lie down first. Only the youngest blades stand upright.
    void tuft(Random& rng, float straw) {
        const V seed(.56f, .395f, .155f);
        const V green = glm::mix(V(.106f, .182f, .034f), V(.31f, .27f, .077f), straw);
        const V wind = radial(rng.uniform(0, 6.28f)) * rng.uniform(.06f, .29f);
        for (int j = 0; j < 5; ++j) {
            const V root = radial(j * 2.4f) * rng.uniform(.02f, .36f) - .054f * up;
            const float size = rng.uniform(.49f, 1.08f);
            for (int k = 0; k < 15; ++k) {
                const V d = radial(k * 2.4f + j + rng.uniform(-.31f, .31f)), side = glm::cross(d, up);
                const float arch = k / 15.f;
                const float len = size * rng.uniform(.46f, 1.03f);
                const float width = rng.uniform(.005f, .014f);
                const float curl = rng.uniform(-.51f, .51f);
                const V tint = glm::mix(green, seed, arch * arch * rng.uniform(.29f, 1.f)) * rng.uniform(.71f, 1.23f);
                const auto first = std::uint32_t(leaves.vertices.size());
                for (int l = 0; l <= 4; ++l) {
                    const float t = l * .25f;
                    const V p = root + len * t *
                                           (up * (1.f - t * t * arch * .91f) + wind * t +
                                            d * (.06f + arch * (.36f + .54f * t)) + side * curl * t * t);
                    const V across = side + curl * d * (t - .37f);
                    const V n = glm::normalize(up * (.48f + 2.2f * t * arch) - d + side * (.4f - t));
                    const V hue = glm::mix(tint, seed, t * t * t * straw * .74f) * (.31f + .91f * t);
                    for (float sign : {-1.f, 1.f})
                        leaves.vertices.push_back({p + sign * width * (1.f - .997f * t * t) * across,
                                                   glm::normalize(n + .4f * sign * side),
                                                   {},
                                                   glm::vec4(hue, 1)});
                    if (l) join(leaves, first + 2 * (l - 1), 2);
                }
            }
            if (j != 0 || rng.uniform() > .65f) continue;
            const V lean = wind + radial(j + 1.f) * .14f;
            const auto stalk = [&](float t) { return root + size * t * (up * (1.46f - .14f * t * t) + lean * t); };
            // A thin culm and a nodding panicle of paired, flattened spikelets.
            for (int k = 0; k <= 6; ++k) {
                const auto a = std::uint32_t(leaves.vertices.size());
                for (float s : {-1.f, 1.f})
                    leaves.vertices.push_back(
                        {stalk(k / 6.f) + s * .003f * radial(.5f), up, {}, glm::vec4(seed * .74f, 1)});
                if (k) join(leaves, a - 2, 2);
            }
            for (int k = 0; k < 10; ++k) {
                const V p = stalk(.8f + k * .02f);
                const V d = radial(2.4f * k), w = glm::cross(up, d) * .008f * size;
                const V v = (up * .044f + .028f * d + .054f * lean) * size;
                const auto a = std::uint32_t(leaves.vertices.size());
                for (V q : {p, p + .38f * v + w, p + .5f * v - w, p + v})
                    leaves.vertices.push_back({q, glm::normalize(up + d), {}, glm::vec4(seed, 1)});
                join(leaves, a, 2);
            }
        }
    }

    // Salt spray prunes the outer shoots. Each fork carries paired leaves of
    // different ages. Both detail levels share the axes, stems and leaf tips.
    void brush(Random& rng, int form, MeshData& distantLeaves) {
        const V wood(.156f, .094f, .043f);
        const V green = form == 0   ? V(.073f, .142f, .035f)
                        : form == 1 ? V(.147f, .179f, .041f)
                                    : V(.064f, .132f, .061f);
        const V bias = radial(rng.uniform(0, 6.28f)) * rng.uniform(.08f, .27f);
        for (int j = 0; j < 9; ++j) {
            const V dir = radial(j * 2.4f + rng.uniform(-.28f, .28f));
            const float reach = rng.uniform(.21f, 1.03f);
            const float height = (1.24f - .69f * reach) * rng.uniform(.69f, 1.2f);
            const V knee = dir * reach * .22f + up * height * .22f;
            const V fork = (dir * reach + bias) * .58f + up * height * .42f;
            branch(-up * .16f, knee, .031f, .019f, wood, 5);
            branch(knee, fork, .021f, .012f, wood, 5);
            for (int k = 0; k < 5; ++k) {
                const V out = radial(k * 2.4f + j);
                const V base = k == 0 ? knee : fork;
                const V tip =
                    dir * reach + bias + out * rng.uniform(.09f, .41f) + up * height * rng.uniform(.51f, 1.29f);
                const V elbow = glm::mix(base, tip, .52f) + .067f * out - .053f * up;
                branch(base, elbow, .011f, .006f, wood, 4);
                branch(elbow, tip, .006f, .002f, wood, 3);
                const V shade = green * rng.uniform(.68f, 1.29f);
                const float start = rng.uniform(-.6f, .6f);
                for (int i = 0; i < 6; ++i) {
                    const float age = i / 5.f, t = .07f + age * .925f;
                    const V bud = t < .5f ? glm::mix(base, elbow, 2 * t) : glm::mix(elbow, tip, 2 * t - 1);
                    const V axis = glm::normalize(t < .5f ? elbow - base : tip - elbow);
                    for (float flip : {-1.f, 1.f}) {
                        if (rng.uniform() < .06f) continue;
                        const V ray = flip * radial(start + i * 1.52f + j + rng.uniform(-.24f, .24f));
                        const V f = glm::normalize(ray + .48f * axis + up * (age * .68f + rng.uniform(-.42f, .26f)));
                        const V side = glm::normalize(glm::cross(f, up));
                        const V n = glm::cross(side, f);
                        const float len = rng.uniform(.108f, .216f) * (1.12f - .32f * age);
                        const float width = len * (form == 1 ? .18f : form == 2 ? .29f : .245f);
                        const float curl = rng.uniform(-.14f, .22f);
                        const float droop = rng.uniform(.13f, .54f);
                        const V hue =
                            (rng.uniform() < .035f ? wood * 1.42f
                                                   : glm::mix(shade, V(.265f, .291f, .052f), age * age * .37f)) *
                            glm::clamp(.47f + bud.y * .76f, .4f, 1.14f) * rng.uniform(.73f, 1.17f);
                        const auto emit = [&](MeshData& mesh, int rows, int cols) {
                            for (int l = 0; l <= rows; ++l) {
                                const float t = float(l) / rows;
                                const V p = bud + len * t * (f + t * (curl * side - droop * up));
                                const float span = .009f + 4 * t * (1 - t) * (.79f + .46f * t);
                                const auto a = std::uint32_t(mesh.vertices.size());
                                for (int m = 0; m < cols; ++m) {
                                    const float s = 2.f * m / (cols - 1) - 1;
                                    const V across = side + sinf(t * 3.f) * curl * n;
                                    const V fold = width * span * (s * across + .31f * (1.f - std::abs(s)) * n);
                                    mesh.vertices.push_back(
                                        {p + fold,
                                         glm::normalize(n + (.45f * s - curl * t) * side + f * 1.3f * t * droop),
                                         {t, s * .5f + .5f},
                                         glm::vec4(hue * (.68f + .56f * t), 1)});
                                }
                                if (l)
                                    for (int m = 0; m < cols - 1; ++m) join(mesh, a - cols + m, cols);
                            }
                        };
                        emit(leaves, 4, 3);
                        emit(distantLeaves, 2, 2);
                    }
                }
            }
        }
    }
};
} // namespace demo::island
