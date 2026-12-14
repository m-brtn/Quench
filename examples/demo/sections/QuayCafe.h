#pragma once

#include "Waterfront.h"

namespace demo::island {

// Local -Z faces the street. The shop occupies the return of a house
// on the corner, below the upstairs flat. All sizes are in metres.
struct QuayCafe {
    Waterfront& town;
    using Finish = Waterfront::Finish;
    static constexpr V enamel{0.012f, 0.117f, 0.123f}, ivory{0.89f, 0.772f, 0.545f}, vermilion{0.64f, 0.077f, 0.032f};
    static constexpr V iron{0.022f, 0.028f, 0.025f}, oak{0.297f, 0.133f, 0.055f}, brass{0.37f, 0.261f, 0.121f};
    void sign(V centre) {
        town.box(centre, {3.02f, 0.406f, 0.102f}, iron, Finish::Fitting);
        town.box(centre - V(0, 0, 0.094f), {2.99f, 0.379f, 0.023f}, ivory, Finish::Fitting);
        town.box(centre - V(0, 0, 0.113f), {2.97f, 0.354f, 0.019f}, enamel, Finish::Fitting);
        // Raised enamel lettering, read from outside (view points along +Z).
        const auto stroke = [&](V a, V b, float r, V tint) { town.turned(a, b, r, r, tint, 8, Finish::SignTube); };
        const auto path = [&](int i, const char* q) {
            const auto point = [&](const char* s) {
                return centre + V((3.5f - i) * 0.483f + (i < 4 ? 0.121f : -0.121f) + (3 - (s[0] - '0')) * 0.049f,
                                  (s[1] - '0' - 4) * 0.053f, -0.165f);
            };
            for (; q[2]; q += 2) stroke(point(q), point(q + 2), 0.037f, ivory);
        };
        path(0, "0868");
        path(0, "3830");
        path(1, "1858");
        path(1, "3830");
        path(1, "1050");
        path(2, "000838576662513000");
        path(3, "68080060");
        path(3, "0454");
        path(4, "6758180701105061");
        path(5, "00284860");
        path(5, "1353");
        path(6, "000868");
        path(6, "0454");
        path(7, "68080060");
        path(7, "0454");
        for (float s : {-1.f, 1.f}) {
            const V at = centre + V(s * 2.559f, 0, -0.155f);
            for (int j = -1; j <= 1; ++j) {
                const V d(0.242f - 0.058f * std::abs(j), 0, 0);
                stroke(at + up * (0.092f * j) - d, at + up * (0.092f * j) + d, 0.018f, vermilion);
            }
        }
    }

    // Ribbed retractable awning. Each scallop follows the colour of the panel above it.
    void awning(V top, float half) {
        const auto start = town.walls.vertices.size();
        constexpr int count = 23;
        const float span = 2 * half / count;
        for (int i = 0; i < count; ++i) {
            const V colour = i % 2 ? ivory : vermilion;
            const V a = top + V(span * i - half, 0, 0), across(span, 0, 0);
            V last = a;
            for (int j = 1; j <= 6; ++j) {
                const float f = j / 6.f;
                const V edge = a + V(0, -0.414f * f - 0.082f * std::sin(f * 3.141593f), -1.82f * f);
                town.face(last, last + across, edge, colour);
                town.face(edge, last + across, edge + across, colour);
                last = edge;
            }
            const auto hem = [&](float t) {
                return last + across * t - up * (0.104f + 0.071f * std::sin(t * 3.141593f));
            };
            for (int k = 0; k < 8; ++k) town.face(last, hem((k + 1) / 8.f), hem(k / 8.f), colour * 0.86f);
            town.face(last, last + across, hem(1.f), colour * 0.86f);
        }
        town.finish(start, Finish::Canvas);
        const V front = top + V(0, -0.455f, -1.784f);
        town.turned(front - V(half, 0, 0), front + V(half, 0, 0), 0.031f, 0.031f, iron);
        for (float x : {-half + 0.06f, 0.f, half - 0.06f}) {
            const V joint = top + V(x, -0.61f, -0.77f);
            town.turned(top + V(x, -0.31f, 0.06f), joint, 0.022f, 0.022f, iron);
            town.turned(joint, front + V(x, 0, 0), 0.022f, 0.022f, iron);
        }
    }
    void counter(V foot, float w) {
        const auto box = [&](V p, V h, V c, Finish finish = Finish::Timber) { town.box(foot + p, h, c, finish); };
        box({0, 2.973f, 1.14f}, {w, 0.072f, 1.24f}, oak);
        box({0, 1.47f, 2.347f}, {w, 1.44f, 0.041f}, V(0.173f, 0.261f, 0.211f), Finish::Siding);
        for (float side : {-1.f, 1.f}) {
            const float dx = side * w * 0.541f;
            box({dx, 0.49f, 1.033f}, {w * 0.376f, 0.49f, 0.311f}, enamel, Finish::Siding);
            box({dx, 1.016f, 1.033f}, {w * 0.39f, 0.051f, 0.363f}, oak);
            for (float h : {1.23f, 1.77f}) {
                box({dx, h, 2.116f}, {w * 0.362f, 0.032f, 0.193f}, oak);
                for (int j = -5; j <= 5; ++j) {
                    const V a = foot + V(dx + j * 0.225f, h + 0.033f, 2.08f);
                    const V paint = j % 3 == 0 ? vermilion : (j % 2 ? ivory : brass);
                    const V lid = a + up * (0.16f + 0.058f * std::cos(j * 7.82f + h * 3.1f + side));
                    town.turned(a, lid, 0.065f, 0.065f, paint, 10);
                    town.turned(lid, lid + up * 0.022f, 0.068f, 0.065f, iron, 10);
                }
            }
            for (float shift : {-0.65f, 0.65f}) {
                const V bulb = foot + V(dx + shift, 1.96f, 0.783f);
                town.turned(bulb, bulb + up * 0.96f, 0.009f, 0.009f, iron, 6);
                town.turned(bulb, bulb + up * 0.176f, 0.182f, 0.039f, brass, 18);
                town.part(town.diffusers, bulb - up * 0.023f, {0.069f, 0.041f, 0.069f}, ivory);
            }
        }
        box({1.88f, 1.308f, 1.076f}, {0.442f, 0.225f, 0.26f}, vermilion * 0.58f, Finish::Fitting);
        box({1.88f, 1.315f, 0.799f}, {0.371f, 0.135f, 0.025f}, iron, Finish::Fitting);
        box({1.88f, 1.128f, 0.763f}, {0.401f, 0.017f, 0.115f}, brass);
        for (float x : {1.699f, 2.061f}) {
            const V head = foot + V(x, 1.38f, 0.722f);
            town.turned(head, head + up * 0.079f, 0.054f, 0.063f, brass);
            town.turned(head, head + V(0.103f, -0.017f, -0.117f), 0.015f, 0.019f, iron);
            town.turned(head - up * 0.235f, head - up * 0.143f, 0.041f, 0.055f, ivory);
        }
        for (int i = 0; i < 5; ++i) {
            const V a = foot + V(1.58f + i * 0.148f, 1.535f, 0.94f);
            town.turned(a, a + up * 0.102f, 0.045f, 0.056f, ivory);
        }
    }
    void terrace(V base) {
        const auto rod = [&](V a, V b, float r) { town.turned(base + a, base + b, r, r, iron, 8); };
        town.turned(base, base + up * 0.066f, 0.245f, 0.149f, iron, 20);
        rod({0, 0, 0}, {0, 0.73f, 0}, 0.04f);
        town.turned(base + up * 0.7f, base + up * 0.758f, 0.432f, 0.432f, oak, 32, Finish::Timber);
        town.turned(base + up * 0.735f, base + up * 0.747f, 0.436f, 0.436f, brass, 32);
        for (float side : {-1.f, 1.f}) {
            const V seat = base + V(0.784f * side, 0.442f, 0.092f * side);
            town.plot(seat, side * 1.35f, [&] {
                for (float s : {-1.f, 1.f}) {
                    for (float z : {-1.f, 1.f}) {
                        const V a = seat + V(0.168f * s, 0, 0.163f * z);
                        town.turned(a, seat + V(0.23f * s, -0.442f, 0.226f * z), 0.018f, 0.014f, iron, 7);
                        if (z > 0) town.turned(a, a + V(0, 0.421f, 0.087f), 0.016f, 0.016f, iron, 7);
                    }
                }
                for (int k = -2; k <= 2; ++k)
                    town.box(seat + V(0, 0.021f, 0.086f * k), {0.216f, 0.02f, 0.038f}, oak, Finish::Timber);
                for (float h : {0.241f, 0.341f})
                    town.box(seat + V(0, h, 0.176f + 0.21f * h), {0.217f, 0.043f, 0.019f}, enamel, Finish::Timber);
            });
            const V saucer = base + V(0.207f * side, 0.76f, 0.077f * side);
            town.turned(saucer, saucer + up * 0.016f, 0.066f, 0.084f, ivory);
            town.turned(saucer + up * 0.016f, saucer + up * 0.105f, 0.034f, 0.051f, ivory);
            town.turned(saucer + up * 0.105f, saucer + up * 0.106f, 0.043f, 0.043f, iron);
        }
    }

    // Rigid waxy leaves split at the midrib. Smaller shoots grow between
    // the taller clumps, leaving bare patches at the edge of the path.
    void border(V base) {
        Random seed{20972u};
        const auto start = town.walls.vertices.size();
        for (int i = 0; i < 85; ++i) {
            const float run = seed.uniform(-3.3f, 5.1f);
            const float offset = seed.uniform(0.08f, 1.14f);
            const float size =
                (0.62f + 0.28f * std::sin(3.21f * run) + 0.115f * std::sin(run * 7.4f)) * (1.09f - 0.64f * offset);
            const V root = base + V(-offset, -0.036f, run);
            for (int j = 0; j < 10; ++j) {
                const V d = radial(2.4f * j + seed.uniform());
                const float length = size * seed.uniform(0.51f, 1.19f);
                const float reach = seed.uniform(0.18f, 0.9f);
                const V tip = root + length * (up * (1.04f - 0.86f * reach) + d * reach);
                const V middle = glm::mix(root, tip, 0.52f) + up * length * 0.34f;
                const V width = Waterfront::across(d) * length * seed.uniform(0.054f, 0.134f);
                const V green = glm::mix(V(0.024f, 0.073f, 0.018f), V(0.269f, 0.343f, 0.061f), seed.uniform());
                for (float s : {-1.f, 1.f}) {
                    const V edge = middle + width * s - up * 0.044f * length;
                    town.face(root, middle, edge, green * 0.54f);
                    town.face(middle, edge, tip, green);
                }
            }
        }
        town.finish(start, Finish::WildGrass);
    }
    void menu(V base) {
        town.plot(base, 0.36f, [&] {
            for (float side : {-1.f, 1.f}) {
                const V surface = base + V(0, 0.615f, side * 0.113f);
                for (float x : {-0.285f, 0.285f})
                    town.beam(base + V(x, 0, side * 0.25f), base + V(x, 1.114f, 0), 0.028f, oak, Finish::Timber);
                for (float h : {0.248f, 1.052f})
                    town.box(base + V(0, h, side * (1.114f - h) * 0.224f), {0.284f, 0.029f, 0.026f}, oak,
                             Finish::Timber);
                const auto chalk = [&](float x, float h, float half, float thick, V colour) {
                    town.part(town.walls, surface + V(x, h, side * (0.016f - 0.224f * h)), {thick, 0.004f, half},
                              colour, 1.570796f, side * 1.35f);
                };
                town.part(town.walls, surface, {0.393f, 0.013f, 0.277f}, iron, 1.570796f, side * 1.35f);
                chalk(0, 0.197f, 0.184f, 0.006f, ivory);
                for (int j = 0; j < 6; ++j) {
                    const float h = 0.107f - j * 0.071f;
                    chalk(0.086f, h, 0.098f + 0.021f * std::sin(j * 3.8f), 0.006f, ivory * 0.73f);
                    chalk(-0.141f, h, 0.026f, 0.009f, ivory);
                }
                for (int i = 0; i < 3; ++i) chalk(0, 0.247f + 0.026f * i, 0.046f + i * 0.008f, 0.014f, ivory);
            }
        });
    }
    static V socket(float side) { return {side * 2.345f, 2.218f, -1.732f}; }
    void build(Waterfront::Shop site) {
        const V p = site.front + up * 0.29f;
        const float w = site.half;
        town.plot(p, site.yaw, [&] {
            border(site.front - V(w + 0.39f, 0, 0));
            menu(p + V(-1.568f, -0.005f, -3.1f));
            const V ground(0.365f, 0.303f, 0.228f);
            town.box(p + V(0, -0.164f, -1.69f), {w + 0.29f, 0.159f, 1.81f}, ground);
            town.box(p + V(0, -0.21f, -3.69f), {1.114f, 0.082f, 0.197f}, ground);
            const auto bar = town.walls.vertices.size();
            counter(p, w - 0.18f);
            // Parameterise the display in metres from the nearest pendant pair.
            for (auto k = bar; k < town.walls.vertices.size(); ++k) {
                auto& v = town.walls.vertices[k];
                v.uv = {(v.position.x - p.x) / ((w - 0.18f) * 0.541f), v.position.z - p.z};
                v.color.a = float(Finish::CoffeeBar) / 8.f;
            }
            // The door leaves divide at the centre, with three fixed lights each side.
            const float bay = (w - 0.18f) / 4;
            for (int j = -4; j < 4; ++j) {
                const bool door = j == -1 || j == 0;
                const float sill = door ? 0.108f : 0.62f;
                const V centre = p + V((j + 0.5f) * bay, 0, 0.019f);
                town.part(town.glazing, centre + up * ((sill + 2.54f) * 0.5f),
                          {bay * 0.5f - 0.019f, (2.54f - sill) * 0.5f, 0.012f}, Waterfront::panes);
                town.box(centre + up * (sill * 0.5f), {bay * 0.5f, sill * 0.5f, 0.061f}, enamel, Finish::Siding);
                town.box(centre + up * sill, {bay * 0.5f, 0.032f, 0.083f}, ivory, Finish::Timber);
                if (door) {
                    const V handle = p + V((2 * j + 1) * 0.108f, 1.07f, -0.092f);
                    town.turned(handle - up * 0.18f, handle + up * 0.18f, 0.019f, 0.019f, brass);
                    for (float k : {-0.15f, 0.15f})
                        town.turned(handle + up * k, handle + up * k + V(0, 0, 0.113f), 0.014f, 0.014f, brass);
                }
            }
            for (int j = -4; j <= 4; ++j)
                town.box(p + V(bay * j, 1.3f, -0.018f), {0.037f, 1.3f, 0.066f}, enamel, Finish::Timber);
            town.box(p + V(0, 2.139f, -0.038f), {w - 0.18f, 0.027f, 0.044f}, enamel, Finish::Timber);
            town.box(p + V(0, 2.745f, 0), {w, 0.24f, 0.132f}, enamel, Finish::Siding);
            sign(p + V(0, 2.941f, -0.24f));
            awning(p + V(0, 2.548f, -0.11f), w - 0.098f);
            for (float side : {-1.f, 1.f}) {
                const V light = site.front + socket(side);
                town.turned(light + up * 0.024f, light + up * 0.147f, 0.091f, 0.048f, enamel);
                town.turned(light + up * 0.147f, light + up * 0.256f, 0.012f, 0.012f, iron, 6);
                terrace(p + V(side * 2.345f, -0.005f, side > 0 ? -1.927f : -2.35f));
                const V ledge = p + V(side * 0.51f * w, 3.717f, -0.206f);
                town.planter(ledge, 1.016f, 0.133f, 0.171f, enamel, 0.452f, {0.85f, 0.123f, 0.089f});
                const V edge = p + V(side * (w - 0.097f), 0, -2.14f);
                town.plot(edge, side * 1.570796f, [&] {
                    town.planter(edge + up * 0.235f, 1.127f, 0.235f, 0.221f, oak, 0.34f, vermilion, true);
                });
            }
        });
    }
};
} // namespace demo::island
