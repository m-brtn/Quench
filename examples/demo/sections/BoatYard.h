#pragma once

#include "Waterfront.h"

namespace demo::island {

// Coordinates are shared with the bowrider instances. The tow hitch is
// ahead of the bow (-Z), with the bunks supporting the chines at ±0.67 m.
struct BoatYard {
    Waterfront& town;
    MeshData wire;
    using Finish = Waterfront::Finish;
    struct Stand {
        V origin;
        float yaw;
        bool shade;
    };
    static constexpr float pad = grade + 0.055f, ride = 0.93f;
    static constexpr Stand stands[] = {{{-5.73f, pad, -82.67f}, 1.26f, false}, {{-3.54f, pad, -87.56f}, 1.75f, true}};
    static constexpr V steel{0.264f, 0.278f, 0.26f}, rubber{0.019f, 0.018f, 0.017f}, zinc{0.42f, 0.424f, 0.392f};
    void trailer(V o) {
        const auto bar = [&](V a, V b, float r) { town.beam(o + a, o + b, r, steel, Finish::Fitting); };
        const auto pin = [&](V a, V b, float r, V paint) { town.turned(o + a, o + b, r, r, paint, 12); };
        for (float z : {-1.6f, 0.26f, 1.14f, 2.52f}) {
            bar({-1.05f, 0.343f, z}, {1.05f, 0.343f, z}, 0.042f);
            if (z > 0 && z < 2) pin({-1.18f, 0.343f, z}, {1.18f, 0.343f, z}, 0.055f, rubber);
        }
        for (float side : {-1.f, 1.f}) {
            const V out{side, 0, 0};
            const V rail{side * 1.02f, 0.412f, -1.62f};
            bar(rail, {rail.x, rail.y, 2.71f}, 0.053f);
            bar(rail, {0, 0.412f, -3.65f}, 0.053f);
            for (float z : {-1.55f, 1.14f, 2.52f}) bar({side * 0.67f, 0.36f, z}, {side * 0.67f, 0.62f, z}, 0.04f);
            town.box(o + V(side * 0.67f, 0.649f, 0.55f), {0.063f, 0.049f, 2.1f}, rubber, Finish::Fitting);
            town.box(o + V(side * 1.02f, 0.411f, 2.79f), {0.102f, 0.055f, 0.037f}, {0.6f, 0.022f, 0.011f},
                     Finish::Fitting);
            for (float z : {0.26f, 1.14f}) {
                const V hub{side * 1.19f, 0.339f, z};
                const auto ring = [&](float a, float b, float r, float end, V tint) {
                    town.turned(o + hub + out * a, o + hub + out * b, r, end, tint, 24);
                };
                ring(-0.109f, -0.076f, 0.29f, 0.34f, rubber);
                ring(-0.076f, 0.075f, 0.34f, 0.34f, rubber * 0.74f);
                ring(0.075f, 0.106f, 0.34f, 0.305f, rubber);
                ring(0.105f, 0.114f, 0.223f, 0.209f, zinc);
                ring(0.114f, 0.12f, 0.189f, 0.175f, steel * 0.58f);
                ring(0.12f, 0.153f, 0.096f, 0.078f, zinc);
                for (int k = 0; k < 6; ++k) {
                    const float t = k * 1.047198f;
                    const V d(0, std::cos(t), std::sin(t));
                    const V hole = hub + out * 0.119f + d * 0.135f;
                    pin(hole, hole + out * 0.004f, 0.032f, rubber);
                    const V nut = hub + out * 0.151f + d * 0.055f;
                    pin(nut, nut + out * 0.015f, 0.011f, steel * 0.53f);
                }
            }
            // Folded mudguard with radiused ends and rolled outer seam.
            V prev{};
            for (int j = 0; j <= 11; ++j) {
                const float t = (j < 6 ? j : j - 1) * 0.314159f;
                const V at =
                    V(1.19f * side, 0.34f + 0.412f * std::sin(t), (j < 6 ? 0.26f : 1.14f) - 0.412f * std::cos(t));
                if (j) {
                    const V d = at - prev;
                    const auto first = town.walls.vertices.size();
                    town.part(town.walls, o + (prev + at) * 0.5f, {glm::length(d) * 0.5f, 0.013f, 0.151f}, zinc,
                              -1.570796f, std::atan2(d.y, d.z));
                    town.finish(first, Finish::Fitting);
                    pin(prev + out * 0.15f, at + out * 0.15f, 0.019f, steel);
                }
                prev = at;
            }
        }
        bar({0, 0.416f, -3.06f}, {0, 0.416f, -4.58f}, 0.06f);
        bar({0, 0.42f, -3.6f}, {0, 1.29f, -3.07f}, 0.047f);
        pin({-0.155f, 1.28f, -3.06f}, {0.155f, 1.28f, -3.06f}, 0.087f, rubber);
        pin({0.093f, 0, -4.16f}, {0.093f, 0.63f, -4.16f}, 0.038f, zinc);
        town.box(o + V(0.093f, 0.016f, -4.16f), {0.09f, 0.016f, 0.119f}, steel, Finish::Fitting);
        pin({0, 0.421f, -4.59f}, {0, 0.421f, -4.84f}, 0.08f, zinc);
        town.turned(o + V(0, 0.421f, -4.84f), o + V(0, 0.421f, -4.91f), 0.08f, 0.045f, steel);
        bar({0, 0.48f, -4.78f}, {0, 0.542f, -4.69f}, 0.018f);
        pin({0, 0.542f, -4.69f}, {0, 0.542f, -4.57f}, 0.023f, rubber);
    }

    // Three hoops pivot on the gunwales. The cloth dips between hoops
    // and follows their camber across the cockpit.
    void bimini(V o) {
        const auto cover = [&](float u, float t) {
            const float sag = std::sin(t * 3.141593f);
            return o + V(u * 1.016f, ride + 2.26f - 0.154f * u * u - 0.061f * sag * sag, -0.65f + t * 1.29f);
        };
        const V navy(0.012f, 0.079f, 0.113f);
        const auto first = town.walls.vertices.size();
        for (int i = 0; i < 16; ++i) {
            const float u = i * 0.125f - 1.f;
            for (int j = 0; j < 12; ++j) {
                const float t = j / 6.f, end = (j + 1) / 6.f;
                const V a = cover(u, t), b = cover(u + 0.125f, t), c = cover(u, end), d = cover(u + 0.125f, end);
                town.face(a, c, b, navy);
                town.face(b, c, d, navy);
            }
        }
        town.finish(first, Finish::Canvas);
        for (int j = 0; j <= 2; ++j) {
            const V offset = up * 0.012f;
            for (int i = -8; i < 8; ++i)
                town.turned(cover(i * 0.125f, j) - offset, cover((i + 1) * 0.125f, j) - offset, 0.019f, 0.019f, steel,
                            6);
        }
        for (float side : {-1.f, 1.f}) {
            const V foot = o + V(side * 1.034f, ride + 0.71f, 0.79f);
            for (int j = 0; j <= 2; ++j) town.turned(foot, cover(side, j), 0.017f, 0.017f, zinc, 8);
            for (int j = 0; j < 12; ++j)
                town.turned(cover(side, j / 6.f), cover(side, (j + 1) / 6.f), 0.022f, 0.022f, navy, 6, Finish::Canvas);
            for (float j : {0.f, 2.f})
                town.turned(o + V(side * 1.024f, ride + 0.71f, 1.76f * j - 1.11f), cover(side, j), 0.009f, 0.009f,
                            rubber, 5);
        }
    }

    // One mipmapped diamond instead of tens of thousands of slender rods.
    static Result<TextureId> meshPattern(Scene& scene) {
        constexpr int size = 128;
        std::vector<std::byte> data(size * size * 4);
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) {
                const float u = (x + 0.5f) / size, v = (y + 0.5f) / size;
                const auto strand = [](float d) { return d - std::round(d); };
                const float a = strand(u + v), b = strand(u - v);
                const float d = std::abs(a) < std::abs(b) ? a : b;
                const float ridge = 1.f - glm::smoothstep(0.f, 0.029f, std::abs(d + 0.012f));
                auto* p = data.data() + 4 * (y * size + x);
                p[0] = p[1] = p[2] = std::byte(int(22 + 77 * ridge));
                p[3] = std::byte(int(255 * (1 - glm::smoothstep(0.023f, 0.036f, std::abs(d)))));
            }
        return scene.addTexture(
            {.width = size, .height = size, .pixels = data, .srgb = false, .name = "galvanised diamond wire"});
    }
    void fence(V a, V b, int spans) {
        const V axis = (b - a) / float(spans), n = glm::normalize(glm::cross(axis, up));
        const V frame = steel * 0.49f;
        for (int i = 0; i <= spans; ++i) {
            const V p = a + axis * float(i);
            const float r = i == 0 || i == spans ? 0.048f : 0.033f;
            town.turned(p - up * 0.08f, p + up * 1.71f, r, r, frame);
            town.turned(p + up * 1.7f, p + up * 1.755f, r * 1.18f, r * 0.42f, zinc);
            for (float y : {0.18f, 1.55f, 1.65f})
                town.turned(p + up * y, p + up * (y + 0.036f), r + 0.008f, r + 0.008f, steel);
            if (i == spans) break;
            const auto first = std::uint32_t(wire.vertices.size());
            for (int j = 0; j < 2; ++j)
                for (float h : {0.078f, 1.62f})
                    wire.vertices.push_back({p + axis * float(j) + up * h,
                                             n,
                                             {glm::length(axis) * (i + j) / 0.086f, h / 0.097f},
                                             glm::vec4(0.66f, 0.7f, 0.68f, 1)});
            wire.indices.insert(wire.indices.end(), {first, first + 2, first + 1, first + 1, first + 2, first + 3});
        }
        for (float y : {0.083f, 1.63f}) town.turned(a + up * y, b + up * y, 0.024f, 0.024f, frame);
        town.turned(a + up * 1.54f, a + axis + up * 0.15f, 0.021f, 0.021f, frame);
    }
    static constexpr float padFront = -80.13f, padBack = -91.97f, driveHalf = 1.81f;
    // The entrance flares over its last two metres and runs under the lowered
    // walk. Sloped shoulders sink into the grass instead of exposing a box.
    void drive() {
        const auto first = town.walls.vertices.size();
        std::array<V, 4> last{};
        for (float z : {-96.8f, padBack, padFront, -79.9f, -79.64f, -79.32f, -79.04f, -78.76f, -78.2f}) {
            const float flare = glm::smoothstep(padFront, -78.76f, z);
            const float edge = driveHalf + 0.46f * flare;
            const V at(-12.5f, pad - 0.029f * glm::smoothstep(-78.86f, -78.2f, z), z);
            const std::array<V, 4> next = {V(-12.5f - edge - 0.18f, grade - 0.07f, z), at - V(edge, 0, 0),
                                           at + V(edge, 0, 0), V(-12.5f + edge + 0.18f, grade - 0.07f, z)};
            if (z > -96.8f)
                for (int j = 0; j < 3; ++j) {
                    if (j == 2 && z == padFront) continue;
                    const V tint = V(0.274f, 0.25f, 0.209f) * (j == 1 ? 1.f : 0.73f);
                    town.face(last[j], next[j], next[j + 1], tint);
                    town.face(last[j], next[j + 1], last[j + 1], tint);
                }
            last = next;
        }
        town.finish(first, Finish::Drive);
    }
    // Keep a low, broken strip by the walk, with taller woody growth
    // where the mower cannot reach through the diamond wire.
    void planting(V left, V right, bool fenceLine) {
        Random seed{fenceLine ? 418772u : 711983u};
        const auto first = town.walls.vertices.size();
        for (int k = 0; k < (fenceLine ? 295 : 420); ++k) {
            const float t = seed.uniform();
            const float offset = fenceLine ? seed.uniform(-0.2f, 0.37f) : seed.uniform(-1.16f, 0.31f);
            const V root = glm::mix(left, right, t) + V(0, -0.014f, offset);
            const float patch =
                glm::smoothstep(-0.24f, 0.92f, std::sin(32 * t + 3 * offset) + 0.48f * std::cos(51 * t - 6 * offset));
            const float h = (seed.uniform(0.089f, 0.24f) + patch * 0.25f) * (fenceLine ? 1.f : 0.63f);
            const V color = glm::mix(V(0.064f, 0.108f, 0.021f), V(0.34f, 0.282f, 0.057f), seed.uniform() * 0.8f);
            for (int j = 0; j < 8; ++j) {
                const V d = radial(j * 2.4f + seed.uniform());
                const V w = Waterfront::across(d) * seed.uniform(0.003f, 0.011f);
                const V foot = root + d * seed.uniform(0.f, 0.065f);
                const float size = h * seed.uniform(0.31f, 1.19f);
                const V knee = foot + size * (up * 0.67f + d * 0.19f);
                const V tip = foot + size * (up * seed.uniform(0.42f, 1.02f) + d * 0.72f);
                town.face(foot - w, foot + w, knee + w, color * 0.55f);
                town.face(foot - w, knee - w, knee + w, color * 0.75f);
                town.face(knee - w, knee + w, tip, color);
            }
            if (!fenceLine && patch > 0.34f && k % 5 == 0) {
                const V stalk = up + radial(2.4f * k) * 0.27f;
                const V head = root + stalk * (h * 1.14f);
                town.turned(root, head, 0.003f, 0.002f, color, 4);
                town.turned(head, head + stalk * 0.075f, 0.007f, 0.001f, V(0.48f, 0.344f, 0.128f), 5);
            }
            if (fenceLine && k % 4 == 0 && patch > 0.38f) {
                const V centre = root + up * (h * 1.07f);
                town.turned(root, centre, 0.007f, 0.004f, color, 5, Finish::WildGrass);
                for (int j = 0; j < 10; ++j) {
                    const V d = radial(j * 2.4f);
                    const V width = Waterfront::across(d) * 0.043f;
                    const V base = centre - up * (j * 0.026f), mid = base + d * 0.109f + up * 0.064f;
                    const V tip = mid + d * 0.091f - up * 0.019f;
                    const V green = glm::mix(color, V(0.041f, 0.133f, 0.019f), seed.uniform());
                    for (float sign : {-1.f, 1.f}) {
                        const V side = mid + sign * width - up * 0.018f;
                        town.face(base, side, mid, green);
                        town.face(mid, side, tip, green * 1.23f);
                    }
                }
            }
        }
        town.finish(first, Finish::WildGrass);
    }

    void cone(V base, float yaw) {
        town.plot(base, yaw, [&] {
            town.box(base + up * 0.019f, {0.169f, 0.019f, 0.169f}, rubber, Finish::Fitting);
            const V orange(0.74f, 0.094f, 0.009f), tape(0.78f, 0.73f, 0.59f);
            const auto radius = [](float h) { return 0.139f - 0.18f * h; };
            float lo = 0.038f;
            int band = 0;
            for (float hi : {0.227f, 0.29f, 0.367f, 0.45f, 0.556f}) {
                town.turned(base + up * lo, base + up * hi, radius(lo), radius(hi), band++ % 2 ? tape : orange, 16);
                lo = hi;
            }
            town.turned(base + up * lo, base + up * (lo + 0.002f), 0.027f, 0.027f, rubber);
        });
    }

    // Enamel sign facing approaching traffic. The lettering and stripe
    // sit on the panel so they receive the same sunlight as its rim.
    void sign(V foot) {
        const V centre = foot + up * 2.77f;
        const V ivory(0.91f, 0.812f, 0.56f), blue(0.013f, 0.105f, 0.139f), red(0.73f, 0.119f, 0.026f);
        town.plot(foot, -0.88f, [&] {
            for (float side : {-1.f, 1.f}) {
                const V post = foot + V(0.69f * side, 0, -0.09f);
                town.turned(post, post + up * 3.13f, 0.057f, 0.047f, steel);
                town.turned(post, post + up * 0.13f, 0.111f, 0.102f, Waterfront::concrete);
            }
            town.box(centre, {1.037f, 0.438f, 0.046f}, steel, Finish::CastIron);
            town.box(centre, {1.018f, 0.422f, 0.052f}, ivory, Finish::Fitting);
            town.box(centre, {0.988f, 0.392f, 0.057f}, blue, Finish::Fitting);
            town.box(centre + V(0, -0.285f, 0), {0.987f, 0.058f, 0.059f}, red, Finish::Fitting);
            const char* letters[] = {"0008356860", "00284860", "000848666444", "3038", "00086068", "00284860"};
            const auto ink = [&](int i, int x, int y) {
                return centre + V((i - 2.5f) * 0.311f + (x - 3) * 0.034f, -0.124f + y * 0.051f, 0.063f);
            };
            for (int i = 0; i < 6; ++i) {
                const auto point = [&](const char* q) { return ink(i, q[0] - '0', q[1] - '0'); };
                const auto stroke = [&](V a, V b) { town.beam(a, b, 0.021f, ivory, Finish::Fitting); };
                for (auto q = letters[i]; q[2]; q += 2) stroke(point(q), point(q + 2));
                if (i == 1 || i == 5) stroke(ink(i, 1, 3), ink(i, 5, 3));
                if (i == 2) {
                    stroke(ink(i, 0, 4), ink(i, 4, 4));
                    stroke(ink(i, 3, 4), ink(i, 6, 0));
                }
                if (i == 3)
                    for (int y : {0, 8}) stroke(ink(i, 1, y), ink(i, 5, y));
            }
            for (float x : {-0.939f, 0.939f})
                for (float y : {-0.34f, 0.34f}) {
                    const V bolt = centre + V(x, y, 0.056f);
                    town.turned(bolt, bolt + V(0, 0, 0.017f), 0.016f, 0.014f, steel, 6);
                }
        });
    }
    explicit BoatYard(Waterfront& t) : town(t) {
        const V a(-12.5f + driveHalf, pad, padFront), b(2.29f, pad, padFront);
        const V back(0, 0, padBack - padFront);
        const V dust(0.26f, 0.226f, 0.175f);
        const auto first = town.walls.vertices.size();
        town.face(a, b, a + back, dust);
        town.face(b, b + back, a + back, dust);
        const V rim[] = {a, b, b + back, a + back};
        const V slope[] = {V(0, -0.125f, 0.18f), V(0.14f, -0.125f, 0.18f), V(0.14f, -0.125f, -0.14f),
                           V(0, -0.125f, -0.14f)};
        for (int i = 0; i < 3; ++i) {
            const V lo = rim[i] + slope[i], hi = rim[i + 1] + slope[i + 1];
            town.face(rim[i], rim[i + 1], lo, dust * 0.74f);
            town.face(rim[i + 1], hi, lo, dust * 0.74f);
        }
        town.finish(first, Finish::Yard);
        for (const auto& stand : stands)
            town.plot(stand.origin, stand.yaw, [&] {
                trailer(stand.origin);
                if (stand.shade) bimini(stand.origin);
            });
        const V left(-10.56f, grade, -79.82f), right(2.42f, grade, -79.55f);
        fence(left, right, 5);
        fence(right, V(2.42f, grade, -91.3f), 5);
        drive();
        planting(left, right, true);
        planting({-21.45f, grade, -79.52f}, {-15.06f, grade, -79.39f}, false);
        cone({-10.43f, pad, -80.51f}, 0.47f);
        cone({-10.35f, pad, -84.31f}, 0.12f);
        sign({-8.98f, grade, -79.52f});
    }
};
} // namespace demo::island
