#include "HarbourBoat.h"

namespace demo {
namespace {
constexpr glm::vec3 oak{0.56f, 0.358f, 0.204f}, ink{0.011f, 0.016f, 0.024f}, linen{0.71f, 0.64f, 0.542f},
    slate{0.119f, 0.104f, 0.099f}, amber{1.f, 0.565f, 0.226f};
float breadth(float z) {
    const float u = std::clamp((z + 20.f) / 18.f, 0.f, 1.f);
    return 0.095f + 4.065f * (1 - std::pow(1 - u, 2.52f)) - 0.46f * glm::smoothstep(8.f, 20.f, z);
}
} // namespace

// Folded coamings with a raked front, inset louvres and a thin drip edge.
// The awning runs over three curved bows. Its hems follow the edge tubes.
void HarbourBoat::pilotBridge() {
    const auto bow = [](float x, float z) { return V(x, 4.545f - 0.058f * x * x, z); };
    constexpr V duck{0.304f, 0.053f, 0.036f}, hem{0.161f, 0.024f, 0.012f};
    patch(mesh, duck, 24, 32, [&](float u, float v) {
        const float x = 2.36f * (u - 0.5f);
        return bow(x, -1.2f + 2.84f * v) +
               up * (0.024f - 0.037f * std::pow(std::sin(2 * pi * v), 2.f) * (1.f - x * x / 1.394f));
    });
    finish(Canvas);
    for (float z : {-1.2f, 0.22f, 1.64f}) {
        tube(mesh, rail, 0.016f, 16, [&](float t) { return bow(2.36f * (t - 0.5f), z); }, aft);
        finish(Steel);
        if (z != 0.22f) {
            patch(mesh, duck, 16, 1,
                  [&](float t, float v) { return bow(2.36f * (t - 0.5f), z) + up * (0.024f - 0.069f * v); });
            finish(Canvas);
            tube(mesh, hem, 0.006f, 16, [&](float t) { return bow(2.36f * (t - 0.5f), z) - up * 0.045f; }, aft);
            finish(Canvas);
        }
    }
    for (float s : {-1.f, 1.f}) {
        const auto side = [&](float u, float v) {
            return V(s * (1.09f - 0.073f * v), 2.986f + 0.693f * v,
                     glm::mix(-0.74f + 0.326f * v, 1.01f - 0.187f * v, u));
        };
        patch(mesh, white, 1, 1, side);
        patch(mesh, white, 1, 1, [&](float u, float v) { return side(u, v) - across * (s * 0.055f); });
        for (float end : {0.f, 1.f}) {
            patch(mesh, white, 1, 1, [&](float t, float v) { return side(end, v) - across * (t * s * 0.055f); });
            patch(mesh, white, 1, 1, [&](float t, float u) { return side(u, end) - across * (t * s * 0.055f); });
        }
        finish(Paint);
        bar(side(0, 1), side(1, 1), 0.025f, teak, Deck);
        bar(side(0, 0.08f), side(1, 0.08f), 0.015f, rubber);
        for (int j = 0; j < 5; ++j) {
            const float v = 0.36f + 0.056f * j;
            bar(side(0.52f, v) + across * s * 0.002f, side(0.85f, v) + across * s * 0.002f, 0.016f, ink, Canvas);
            bar(side(0.52f, v) + V(s * 0.015f, 0.011f, 0), side(0.85f, v) + V(s * 0.015f, 0.011f, 0), 0.008f);
        }
        bar(side(1, 1), V(s * 0.981f, 3.679f, 1.536f), 0.016f);
        bar({s * 0.981f, 2.978f, 1.536f}, {s * 0.981f, 3.68f, 1.536f}, 0.02f);
        for (float z : {-0.92f, 1.46f}) {
            const V foot(s * 1.164f, 2.99f, z);
            const V joint = bow(s * 1.164f, z);
            block(foot, {0.063f, 0.017f, 0.093f}, rail, Steel);
            bar(foot, joint, 0.031f);
            bar(foot, foot + up * 0.107f, 0.043f);
            bar(foot + up * 0.74f, bow(s * 1.164f, 0.22f), 0.019f);
            bar(joint - up * 0.088f, joint, 0.04f);
        }
        const V p = bow(s * 1.18f, -1.2f);
        bar(p, p + aft * 2.84f, 0.024f);
        block(p + aft * 1.42f - up * 0.01f, {0.012f, 0.034f, 1.42f}, duck, Canvas);
        bar(p - up * 0.045f, p + aft * 2.84f - up * 0.045f, 0.007f, hem, Canvas);
        const auto screen = [&](float u, float v) {
            return V(s * u * (1.017f - 0.07f * v), 3.676f + 0.29f * v, -0.41f + 0.16f * v);
        };
        patch(panes, smoke, 1, 1, screen);
        bar(screen(1, 0), screen(1, 1), 0.016f);
        bar(screen(0, 1), screen(1, 1), 0.016f);
    }
    patch(mesh, white, 1, 1, [&](float u, float v) {
        return V((2 * u - 1) * (1.09f - 0.073f * v), 2.986f + 0.693f * v, -0.74f + 0.326f * v);
    });
    finish(Paint);
    bar({-1.016f, 3.68f, -0.41f}, {1.016f, 3.68f, -0.41f}, 0.024f, teak, Deck);
    block({0, 3.324f, -0.299f}, {0.54f, 0.334f, 0.131f}, white, Paint, 0.012f);
    instruments({0, 3.512f, -0.167f});
    bar({0, 2.992f, 0.627f}, {0, 3.415f, 0.627f}, 0.066f);
    bar({0, 2.98f, 0.627f}, {0, 3.036f, 0.627f}, 0.17f);
    block({0, 3.412f, 0.623f}, {0.359f, 0.023f, 0.3f}, ink);
    block({0, 3.484f, 0.623f}, {0.355f, 0.053f, 0.29f}, teak, Canvas, 0.028f);
    for (float x : {-0.291f, 0.291f}) bar({x, 3.394f, 0.917f}, {x, 3.802f, 1.01f}, 0.018f);
    block({0, 3.72f, 0.927f}, {0.354f, 0.138f, 0.045f}, teak, Canvas, 0.019f);
}

// Fixed deadlights. Each insert has a rolled flange, a rubber seat and
// a recessed pane. The much smaller drains aft are open and unglazed.
void HarbourBoat::pilotPorts(float s) {
    for (float t : {0.36f, 0.439f, 0.518f}) {
        const V low = edge(t, s, 0.919f, 0.26f), high = edge(t, s, 0.988f, 0.886f);
        const V centre = glm::mix(low, high, 0.378f);
        const V x = s * glm::normalize(edge(t + 0.001f, s, 0.945f, 0.497f) - edge(t - 0.001f, s, 0.945f, 0.497f));
        const V n = glm::normalize(glm::cross(high - low, x)), y = glm::cross(x, n);
        const auto ring = [&](float a, float r, float d) {
            return centre + r * (std::cos(a) * x + std::sin(a) * y) + d * n;
        };
        constexpr float radius[] = {0.166f, 0.161f, 0.133f, 0.122f, 0.114f, 0.111f};
        constexpr float depth[] = {-0.009f, 0.021f, 0.026f, 0.033f, 0.031f, 0.009f};
        for (int k = 0; k < 5; k++) {
            patch(mesh,
                  k >= 3   ? rubber
                  : k == 1 ? V(0.31f, 0.322f, 0.303f)
                           : rail,
                  40, 1, [&](float u, float v) {
                      return ring(-u * 2 * pi, glm::mix(radius[k], radius[k + 1], v),
                                  glm::mix(depth[k], depth[k + 1], v));
                  });
            finish(k >= 3 ? Canvas : Steel);
        }
        // A planar pane keeps the reflected horizon straight across the
        // centre, where the polar patch has no azimuth derivative.
        const auto glass = mesh.vertices.size();
        patch(mesh, V(0.052f, 0.135f, 0.183f), 40, 1,
              [&](float u, float v) { return ring(-u * 2 * pi, 0.112f * (1 - v), 0.011f); });
        for (auto i = glass; i < mesh.vertices.size(); ++i) {
            auto& vertex = mesh.vertices[i];
            const V delta = vertex.position - centre;
            vertex.normal = n;
            vertex.tangent = glm::vec4(x, -1);
            vertex.uv = glm::vec2(0.5f) + glm::vec2(glm::dot(x, delta), glm::dot(y, delta)) / 0.224f;
        }
        finish(Glass);
        for (int j = 0; j < 8; j++) {
            const V screw = ring((j + 0.5f) * pi / 4, 0.147f, 0.023f);
            patch(mesh, ink, 8, 1, [&](float u, float v) {
                return screw + 0.007f * (1 - v) * (x * std::cos(u * 2 * pi) + y * std::sin(u * 2 * pi)) +
                       n * (0.002f + 0.003f * v);
            });
            finish(Steel);
        }
    }
}

// Engine below the working deck. The shaft exits the keel ahead of
// the bearing, with clearance for the propeller and the rudder behind it.
void HarbourBoat::inboard() {
    constexpr V bronze{0.337f, 0.219f, 0.089f}, iron{0.063f, 0.079f, 0.084f};
    const V hub(0, -1.057f, 3.83f), axis = glm::normalize(V(0, -0.202f, 1)), radial = glm::cross(axis, across);
    const V engine(0, 0.071f, 1.083f);
    block(engine, {0.317f, 0.387f, 0.573f}, V(0.066f, 0.165f, 0.138f));
    block(engine + up * 0.422f, {0.237f, 0.056f, 0.51f}, iron);
    const V gearbox = engine + V(0, -0.296f, 0.549f);
    block(gearbox, {0.202f, 0.209f, 0.276f}, iron);
    bar(gearbox, hub - axis * 2.15f, 0.114f, iron);
    bar(hub - axis * 2.15f, hub, 0.036f);
    bar(hub - axis * 2.15f, hub - axis * 1.52f, 0.081f, iron);
    for (float s : {-1.f, 1.f}) {
        bar({s * 0.37f, -0.47f, 3.165f}, hub - axis * 0.347f, 0.036f, iron);
        const V outlet(s * 0.716f, 0.296f, 4.65f - 0.047f * half * 0.74f);
        throughHull(outlet, glm::normalize(V(0, -0.19f, 1)), 0.079f);
    }
    bar(hub - axis * 0.444f, hub - axis * 0.249f, 0.072f, bronze);
    bar(hub - axis * 0.111f, hub + axis * 0.088f, 0.079f, bronze);
    globe(hub + axis * 0.088f, V(0.065f), bronze, Steel);
    for (int j = 0; j < 4; j++)
        patch(mesh, bronze, 16, 10, [&](float u, float v) {
            const float r = 0.057f + 0.231f * u;
            const float chord = (v - 0.5f) * std::sqrt(1 - u * u);
            const float a = pi * 0.5f * j + 0.78f * u + 1.23f * chord;
            return hub + r * (across * std::cos(a) + radial * std::sin(a)) + axis * (0.134f * chord - 0.043f * u);
        });
    finish(Steel);
    bar({0, -0.58f, 4.214f}, {0, -1.23f, 4.214f}, 0.042f, bronze);
    const auto foil = [&](float u, float v) {
        return V(0.043f * std::sin(2 * pi * u), -0.756f - 0.553f * v,
                 4.327f + 0.059f * v + (0.226f - 0.047f * v) * std::cos(2 * pi * u));
    };
    patch(mesh, iron, 24, 1, foil);
    for (float end : {0.f, 1.f})
        patch(mesh, iron, 24, 1,
              [&](float u, float v) { return glm::mix(foil(u, end), 0.5f * (foil(0, end) + foil(0.5f, end)), v); });
    finish(Paint);
    // A coil of working line stowed by the port cleat.
    tube(mesh, V(0.322f, 0.243f, 0.154f), 0.016f, 112, [&](float t) {
        const float a = 10 * pi * t, r = 0.251f - 0.177f * t;
        return V(-0.88f + r * std::cos(a), 0.815f + 0.006f * std::sin(a), 3.798f + 1.27f * r * std::sin(a));
    });
    finish(Canvas);
    // Steel inspection hatch, raised gasket, lifting handles and hinges.
    block({0, 0.812f, 2.886f}, {0.626f, 0.042f, 0.817f}, rubber, Canvas, 0.018f);
    block({0, 0.858f, 2.886f}, {0.605f, 0.021f, 0.799f}, V(0.251f, 0.281f, 0.26f), Paint, 0.012f);
    for (float z : {2.409f, 3.367f}) {
        bar({-0.61f, 0.875f, z - 0.08f}, {-0.61f, 0.875f, z + 0.08f}, 0.022f);
        block({0.491f, 0.88f, z}, {0.048f, 0.004f, 0.1f}, rubber);
        bar({0.491f, 0.889f, z - 0.1f}, {0.491f, 0.889f, z + 0.1f}, 0.012f);
    }
}

// Share the mounting centres with the spotlights so their beams follow pitch and roll.
const std::array<HarbourBoat::UnderwaterLamp, HarbourBoat::washCount>& HarbourBoat::underwaterLamps() {
    static const auto lamps = [] {
        std::array<UnderwaterLamp, washCount> result{};
        int i = 0;
        for (float s : {-1.f, 1.f}) {
            for (float x : {0.837f, 2.51f})
                result[i++] = {{s * x, -0.545f, 19.446f}, glm::normalize(V(s * x * 0.135f, 0.21f, 1.f)), true};
            for (float z : {-12.f, -4.f, 4.f, 12.f}) {
                const float slope = (breadth(z + 0.1f) - breadth(z - 0.1f)) * 5.f;
                result[i++] = {{s * (breadth(z) - 0.331f), -0.61f, z}, glm::normalize(V(s, 0.12f, -slope)), false};
            }
        }
        return result;
    }();
    return lamps;
}

// Forty metre motor yacht. Stations run from the plumb stem at -20 to the
// swim platform at +20. The hull, recessed gallery and brow use one beam curve.
void HarbourBoat::yacht() {
    // The black inlay follows the bulwark. The salon glazing has its own
    // horizontal datum, including above the deep aft cutout.
    constexpr float windowBase = 2.95f, windowHead = 4.015f;
    const auto sill = [](float z) {
        return 2.89f + 0.93f * std::pow(1 - glm::smoothstep(-12.86f, -10.26f, z), 1.65f) -
               0.96f * glm::smoothstep(2.4f, 6.14f, z) * (1 - glm::smoothstep(9.27f, 11.02f, z));
    };
    const auto lip = [](float z) {
        return 4.105f - 0.116f * (1 - glm::smoothstep(-20.f, -11.f, z)) + 0.195f * glm::smoothstep(12.f, 16.52f, z);
    };
    const auto crown = [](float z) {
        return 5.661f - 1.26f * std::pow(std::max(0.f, (-6.14f - z) / 13.86f), 1.45f) -
               0.592f * glm::smoothstep(7.7f, 16.7f, z);
    };
    for (float side : {-1.f, 1.f}) {
        const auto skin = [&](float z, float h, float offset = 0.f) {
            const float taper = 0.16f * std::max(0.f, 1.07f - h) + 0.063f * std::max(0.f, h - 2.75f);
            return V(side * std::max(0.005f, breadth(z) - taper + offset), h, z);
        };
        // Changing sections along the run, including the tuck underneath the transom.
        const auto frame = [&](float u, int k) {
            const float z = glm::mix(-20.f, 16.54f, u);
            const float y = sill(z);
            const float tail = std::pow(u, 14.f);
            const float bow = std::pow(1 - u, 12.f);
            const float pocket = glm::smoothstep(0.f, 3.f, u * 112.f) * (1 - glm::smoothstep(9.f, 22.f, u * 112.f));
            switch (k) {
            case 0: return V(0, -1.34f, z + 0.33f * bow + 2.86f * tail);
            case 1: return skin(z + 0.32f * bow + 2.86f * tail, -0.65f, -0.073f);
            case 2: return skin(z + 0.27f * bow + 2.78f * tail, 0.14f, -0.089f * tail);
            case 3: return skin(z + 0.17f * bow + 2.75f * tail, 0.24f, -0.104f * tail);
            case 4:
                return skin(z + 0.05f * bow * (1 - pocket) + 2.62f * tail,
                            glm::mix(0.36f + 0.83f * std::pow(1 - u, 3.7f), 1.01f, pocket), -0.123f * tail);
            case 5: return skin(z + 1.65f * tail, 1.44f + 0.94f * pocket);
            case 6: return skin(z, y - 0.074f);
            case 7: return skin(z, y, -0.052f);
            case 8: return skin(z, y, -0.24f);
            default: return skin(z, 1.82f, -0.28f);
            }
        };
        // A common fairing normal carries reflected light across the seams
        // between the bow plates, anchor surround and window openings.
        const auto fairBow = [&](std::size_t first) {
            for (auto k = first; k < mesh.vertices.size(); ++k) {
                auto& v = mesh.vertices[k];
                const auto p = v.position;
                if (p.z >= -10.f) continue;
                const float taper =
                    0.16f * (1.f - glm::smoothstep(0.44f, 1.49f, p.y)) - 0.063f * glm::smoothstep(1.69f, 3.19f, p.y);
                const float slope = (breadth(p.z + 0.028f) - breadth(p.z - 0.028f)) / 0.056f;
                const V normal = glm::normalize(V(side, -taper, -slope));
                const float blend = glm::smoothstep(-12.9f, -10.f, p.z);
                v.normal = glm::normalize(glm::mix(glm::dot(normal, v.normal) < 0 ? -normal : normal, v.normal, blend));
            }
        };
        // A shared aft profile turns the hull and the stair shoulders
        // through the same stations. Stop just short of the rolled edge.
        const auto run = [&](float u, int k, float v) {
            V p = glm::mix(frame(u, k), frame(u, k + 1), v);
            if (k == 4 || k == 5)
                p.z += (k == 4 ? 0.148f : 0.193f) * v * (1.f - v) * glm::smoothstep(110.f, 112.f, 112.f * u);
            return p;
        };
        closeDetail([&] {
            for (int j = 0; j < 4; ++j) {
                const float u = 0.799f + j * 0.005f;
                const V n = side * glm::normalize(glm::cross(run(u, 4, 1) - run(u, 4, 0),
                                                             run(u + 0.001f, 4, 0.27f) - run(u - 0.001f, 4, 0.27f)));
                throughHull(run(u, 4, 0.27f) + 0.002f * n, n, j < 2 ? 0.047f : 0.061f);
            }
        });
        for (int k = 0; k < 9; ++k) {
            const auto strake = [&](int start, int end) {
                const bool turn = end == 112 && (k == 4 || k == 5);
                patch(mesh, k < 2 ? ink : white, end - start, turn ? 8 : 1, [&](float t, float v) {
                    float u = glm::mix(float(start), float(end), t) / 112.f;
                    return run(u, k, v);
                });
            };
            if (k == 4) {
                strake(0, 3);
                strake(9, 110);
                strake(110, 112);
            } else if (k == 5 || k == 8) {
                if (k == 5) strake(0, 2);
                strake(k == 8 ? 12 : 20, 104);
                strake(110, 112);
            } else
                strake(0, 112);
            if (k >= 2 && k <= 5) fairBow(next);
            if (k < 7)
                patch(mesh, k < 2 ? ink : white, 1, 1, [&](float u, float v) {
                    V p = glm::mix(frame(0, k), frame(0, k + 1), v);
                    p.x *= u;
                    return p;
                });
            finish(k >= 2 && k <= 6 ? Topsides : Paint);
        }
        // Lower boot stripe, hawse holes and the polished anchor pocket.
        const auto band = [&](float a, float b, float y, float h, float rake, V c, Finish finishCode) {
            patch(mesh, c, 48, 1,
                  [&](float u, float v) { return skin(glm::mix(a, b, u) + rake * (1 - v), y + h * v, 0.026f); });
            finish(finishCode);
        };
        band(-13.51f, 5.51f, 1.02f, 0.395f, 0.84f, ink, Glass);
        // Open the aft fairlead through both skins of the bulwark.
        // Match the frame stations on each face, then connect the two reveals.
        const auto port = [&](int edge, float t, float depth, float margin) {
            float x = edge == 0 ? t : edge == 1 ? 1.f : edge == 2 ? 1 - t : 0.f;
            float y = edge == 0 ? 0.f : edge == 1 ? t : edge == 2 ? 1.f : 1 - t;
            const float h = 2.284f + y * 0.273f + margin * (2 * y - 1);
            const float z = 14.664f + x * 1.35f - 0.18f * y + margin * (2 * x - 1);
            return skin(z, h, -depth);
        };
        for (int edge = 0; edge < 4; ++edge) {
            for (int k : {5, 8}) {
                patch(mesh, white, 6, 1, [&](float t, float v) {
                    float x = edge == 0 ? t : edge == 1 ? 1.f : edge == 2 ? 1 - t : 0.f;
                    float y = edge == 0 ? 0.f : edge == 1 ? t : edge == 2 ? 1.f : 1 - t;
                    float u = (104.f + 6 * x) / 112.f;
                    const V a = glm::mix(frame(u, k), frame(u, k + 1), k == 5 ? y : 1 - y);
                    return glm::mix(a, port(edge, t, k == 5 ? 0.013f : 0.264f, 0.038f), v);
                });
                finish(k == 5 ? Topsides : Paint);
            }
            for (int j = 0; j < 3; ++j) {
                constexpr float depth[] = {0.013f, 0.041f, 0.239f, 0.264f}, margin[] = {0.038f, 0.f, 0.f, 0.038f};
                patch(mesh, rail, 6, 1, [&](float t, float v) {
                    return glm::mix(port(edge, t, depth[j], margin[j]), port(edge, t, depth[j + 1], margin[j + 1]), v);
                });
            }
            finish(Steel);
        }
        for (float z : {14.83f, 15.683f}) {
            const V foot = skin(z, 2.284f, -0.139f);
            bar(foot, foot + up * 0.284f, 0.047f);
            for (float y : {0.021f, 0.251f}) bar(foot + up * (y - 0.017f), foot + up * (y + 0.017f), 0.065f);
        }
        for (float z : {-16.24f, -15.27f}) {
            const auto hole = [&](float t, float r) {
                return skin(z + r * std::cos(t * 2 * pi), 2.35f + r * std::sin(t * 2 * pi), 0.025f);
            };
            patch(mesh, ink, 18, 1, [&](float u, float v) { return hole(u, 0.167f * v); });
            finish(Paint);
            tube(mesh, rail, 0.019f, 18, [&](float t) { return hole(t, 0.181f); }, across);
            finish(Steel);
        }
        // Omit six hull bays and loft the cut edges into a rounded anchor well.
        // Each ring shares the same perimeter parameter, starting at the lower corner.
        const float centre = frame(6.f / 112.f, 4).z;
        const auto pocket = [&](float t, float scale, float depth) {
            const float a = pi * (2 * t - 0.75f);
            const auto corner = [](float x) { return std::copysign(std::pow(std::abs(x), 0.245f), x); };
            return skin(centre + 0.747f * scale * corner(std::cos(a)), 1.61f + 0.59f * scale * corner(std::sin(a)),
                        depth);
        };
        for (int j = 0; j < 4; ++j)
            patch(mesh, white, 12, 1, [&](float u, float v) {
                float x = j == 0 ? u : j == 1 ? 1.f : j == 2 ? 1 - u : 0.f;
                float y = j == 0 ? 0.f : j == 1 ? u : j == 2 ? 1.f : 1 - u;
                float station = (3 + 6 * x) / 112.f;
                const V rim = glm::mix(frame(station, 4), frame(station, 5), y);
                return glm::mix(rim, pocket((j + u) * 0.25f, 1, 0), v);
            });
        fairBow(next);
        finish(Topsides);
        struct Ring {
            float scale, depth;
        };
        constexpr Ring rings[] = {{1, 0},           {0.988f, 0.008f},  {0.974f, 0.011f},
                                  {0.899f, 0.011f}, {0.881f, 0.003f},  {0.869f, -0.021f},
                                  {0.819f, -0.32f}, {0.773f, -0.397f}, {0.703f, -0.423f},
                                  {0, -0.429f}};
        constexpr V gunmetal{0.121f, 0.158f, 0.193f};
        for (int i = 1; i < int(std::size(rings)); ++i) {
            const auto a = rings[i - 1], b = rings[i];
            patch(mesh,
                  i == 2 || i == 4 ? rail
                  : i < 6          ? gunmetal
                                   : ink,
                  48, 1, [&](float u, float v) {
                      return glm::mix(pocket(u, a.scale, a.depth), pocket(u, b.scale, b.depth), v);
                  });
            finish(i <= 6 ? Steel : Paint);
        }
        // Recess the shank and folded flukes behind the polished lip.
        // Sections are (half beam, height, stand-off from the hull).
        const auto fitting = [&](V p) { return skin(centre + p.x, p.y, p.z); };
        const auto loft = [&](const auto& sections, V colour) {
            for (int j = 1; j < int(std::size(sections)); ++j) {
                patch(mesh, colour, 12, 1, [&](float u, float v) {
                    V p = glm::mix(sections[j - 1], sections[j], v);
                    const float x = 2 * u - 1;
                    p.x *= x;
                    p.z -= 0.037f * x * x;
                    p.y += 0.011f * x * x;
                    return fitting(p);
                });
                for (float s : {-1.f, 1.f})
                    patch(mesh, colour, 1, 1, [&](float u, float v) {
                        V p = glm::mix(sections[j - 1], sections[j], v);
                        p.x *= s;
                        p.y += 0.011f;
                        p.z = glm::mix(p.z - 0.037f, -0.43f, u);
                        return fitting(p);
                    });
            }
            finish(Steel);
        };
        constexpr V shank[] = {{0.081f, 2.127f, -0.293f}, {0.097f, 1.492f, -0.217f}, {0.157f, 1.315f, -0.149f}};
        constexpr V crownPlate[] = {{0.514f, 1.158f, -0.171f}, {0.55f, 1.209f, -0.052f},  {0.55f, 1.227f, -0.041f},
                                    {0.436f, 1.385f, -0.044f}, {0.424f, 1.393f, -0.057f}, {0.308f, 1.476f, -0.29f}};
        loft(shank, gunmetal * 0.56f);
        loft(crownPlate, gunmetal * 1.7f);
        for (float s : {-1.f, 1.f}) {
            const V heel(s * 0.542f, 1.219f, -0.092f);
            const V tip(s * 0.57f, 1.871f, -0.31f);
            const V root(s * 0.135f, 1.335f, -0.285f);
            const V ridge(s * 0.419f, 1.434f, -0.118f);
            for (V base : {heel, root})
                patch(mesh, gunmetal, 4, 1,
                      [&](float u, float v) { return fitting(glm::mix(glm::mix(base, ridge, v), tip, u)); });
        }
        finish(Steel);
        // The curved wear plate grows directly out of the lower lip.
        // Swage shallow flutes into the sheet, fading them before the ends.
        patch(mesh, gunmetal, 64, 16, [&](float u, float v) {
            const float x = 2 * u - 1;
            const float arc = std::sqrt(std::max(0.f, 1.f - x * x));
            const float under = 1 - v;
            const float z = centre + x * (0.684f - 0.113f * under * under) + 0.183f * under * under;
            const float y = glm::mix(0.224f - 0.163f * arc, 1.044f + 0.026f * std::pow(x, 10.f), v);
            const float flute = std::max(0.f, 1 - 7.5f * std::abs(std::cos(pi * x * 2.f)));
            const float relief = 0.019f * flute * glm::smoothstep(0.f, 0.19f, v) * glm::smoothstep(0.f, 0.13f, under);
            const float roll = glm::smoothstep(0.f, 0.085f, 1 - std::abs(x)) * glm::smoothstep(0.f, 0.14f, v);
            return skin(z, y, 0.003f + roll * under * (0.031f + 0.067f * v) - relief);
        });
        finish(Steel);
        // Each forward port replaces two hull stations. Round the reveal,
        // set the glazing into its gasket and close the cabin behind it.
        for (int j = 0; j < 9; ++j) {
            const auto station = [&](float u) { return (2.f + 2 * (j + u)) / 112.f; };
            const float z = frame(station(0.5f), 5).z;
            constexpr float y = 3.562f, hz = 0.253f, hy = 0.078f;
            // A flat bonded pane on the chord of each bay. Use the actual
            // station rake so even the corners sit inside the moulding.
            const auto shell = [&](float u, float height) {
                const V low = frame(station(u), 5), high = frame(station(u), 6);
                return glm::mix(low, high, (height - low.y) / (high.y - low.y));
            };
            const V chord = shell(1, y) - shell(0, y);
            const V along(chord.x / chord.z, 0, 1);
            const V origin = shell(0.5f, y);
            const V rake = shell(0.5f, y + 1.f) - origin;
            // Five chords per quadrant and two along each straight.
            const auto portEdge = [&](float u, float sign, float r, float offset) {
                const float f = 12 * u - 6;
                const float a = glm::clamp(std::abs(f) - 1, 0.f, 5.f) * pi * 0.1f;
                const float dz = hz * glm::clamp(f, -1.f, 1.f) + std::copysign(r * std::sin(a), f);
                return origin + along * dz + rake * (sign * (hy + r * std::cos(a))) + across * (side * offset);
            };
            struct Lip {
                float radius, offset;
            };
            constexpr Lip cut{0.041f, -0.004f}, pane{0.034f, -0.008f}, recess{0.034f, -0.054f};
            const auto perimeter = [&](int k, float u, Lip lip) {
                if (k < 2) return portEdge(u, k ? 1.f : -1.f, lip.radius, lip.offset);
                return glm::mix(portEdge(k - 2.f, -1, lip.radius, lip.offset),
                                portEdge(k - 2.f, 1, lip.radius, lip.offset), u);
            };
            for (int k = 0; k < 4; ++k) {
                const int segments = k < 2 ? 12 : 1;
                // Share the ends of the reveals with the next bay. Follow the
                // actual straight edges of the two hull triangles at each seam.
                const auto edgePoint = [&](float u, float sign) { return shell(u, y + sign * 0.166f); };
                if (k < 2)
                    patch(mesh, white, 2, 1, [&](float u, float v) {
                        return glm::mix(frame(station(u), 5 + k), edgePoint(u, k ? 1.f : -1.f), v);
                    });
                patch(mesh, white, segments, 1, [&](float u, float v) {
                    const V edge = perimeter(k, u, cut);
                    if (k < 2) {
                        const float sign = k ? 1.f : -1.f;
                        const float fraction = 0.5f + 0.5f * (edge.z - z) / (hz + cut.radius);
                        const float x = fraction < 0.5f ? 0.f : 0.5f;
                        return glm::mix(edge,
                                        glm::mix(edgePoint(x, sign), edgePoint(x + 0.5f, sign), (fraction - x) * 2), v);
                    }
                    return glm::mix(edge, glm::mix(edgePoint(k - 2.f, -1), edgePoint(k - 2.f, 1), u), v);
                });
                fairBow(next);
                finish(Topsides);
                patch(mesh, rubber, segments, 1,
                      [&](float u, float v) { return glm::mix(perimeter(k, u, cut), perimeter(k, u, pane), v); });
                patch(mesh, ink, segments, 1,
                      [&](float u, float v) { return glm::mix(perimeter(k, u, pane), perimeter(k, u, recess), v); });
                finish(Paint);
            }
            const auto fill = [&](Mesh& dst, V dye, Lip lip) {
                const auto first = dst.vertices.size();
                patch(dst, dye, 12, 1,
                      [&](float u, float v) { return glm::mix(perimeter(0, u, lip), perimeter(1, u, lip), v); });
                for (auto k = first; k < dst.vertices.size(); ++k) {
                    auto& vertex = dst.vertices[k];
                    vertex.uv.x = 0.5f + (vertex.position.z - z) / (2 * (hz + lip.radius));
                }
            };
            fill(panes, smoke, pane);
            fill(mesh, smoke, recess);
            finish(Cabin);
        }
        // Glazing sits behind the edge of the moulding. Return the jambs
        // into the recess so even at grazing angles there is no exposed gap.
        const auto gallery = [&](float z, float h, float depth) {
            return skin(z, h, -depth * glm::smoothstep(-20.f, -18.5f, z));
        };
        patch(mesh, ink, 112, 1, [&](float u, float v) {
            const float z = glm::mix(-20.f, 11.38f - 1.31f * v, u);
            const float depth =
                0.223f + 0.59f * glm::smoothstep(-11.97f, -10.65f, z) * (1 - glm::smoothstep(8.76f, 9.76f, z));
            return gallery(z, glm::mix(sill(z) - 0.02f, lip(z) + 0.01f, v), depth);
        });
        // Bridge the deep window recess to the curved forward sill. The
        // horizontal track ends before the sill starts to climb.
        patch(mesh, ink, 24, 1, [&](float u, float v) {
            const float z = glm::mix(-12.2f, -10.38f, u);
            return gallery(z, sill(z) - 0.045f, glm::mix(0.13f, 0.87f, v));
        });
        finish(Paint);
        for (float h : {windowBase - 0.037f, windowHead + 0.021f})
            patch(mesh, ink, 60, 1,
                  [&](float u, float v) { return gallery(glm::mix(-10.68f, 9.79f, u), h, 0.092f + 0.75f * v); });
        finish(Paint);
        constexpr float mullions[] = {-10.54f, -9.69f, -9.12f, -7.77f, -6.14f, -5.24f, -4.24f, -3.11f, -1.8f,
                                      1.52f,   2.24f,  3.21f,  4.14f,  5.15f,  6.14f,  7.44f,  8.64f};
        for (int i = 1; i < int(std::size(mullions)); ++i) {
            if (i == 9) continue;
            const float a = mullions[i - 1] + 0.066f, b = mullions[i] - 0.055f;
            patch(panes, ink, 5, 1, [&](float u, float v) {
                return gallery(glm::mix(a, b, u), glm::mix(windowBase, windowHead, v), 0.156f);
            });
            patch(mesh, smoke, 5, 1, [&](float u, float v) {
                return gallery(glm::mix(a - 0.08f, b + 0.08f, u), glm::mix(windowBase - 0.032f, windowHead + 0.02f, v),
                               0.73f);
            });
            finish(Cabin);
            // The joinery sits behind the glazing, giving it parallax on a pass.
            const float zMid = (a + b) * 0.5f;
            if (i % 3 != 1)
                block(gallery(zMid, windowBase + 0.075f, 0.49f), {0.122f, 0.105f, 0.37f * (b - a)}, i % 2 ? slate : oak,
                      Canvas, 0.042f);
            if (i % 4 == 0 || i == 10) block(gallery(a + 0.083f, 3.48f, 0.58f), {0.061f, 0.538f, 0.088f}, oak, Deck);
            for (float z : {a, b}) {
                patch(mesh, ink, 1, 1, [&](float u, float v) {
                    return gallery(z, glm::mix(windowBase, windowHead, v), glm::mix(0.094f, 0.274f, u));
                });
                finish(Paint);
            }
            block(gallery(mullions[i], (windowBase + windowHead) * 0.5f, 0.129f), {0.067f, 0.556f, 0.052f}, ink);
        }
        for (auto ends : {glm::vec2(-10.54f, -1.8f), glm::vec2(1.52f, 8.64f)}) {
            for (float z : {ends.x, ends.y}) {
                patch(mesh, ink, 1, 1, [&](float u, float v) {
                    return gallery(z, glm::mix(windowBase - 0.04f, windowHead + 0.03f, v), glm::mix(0.092f, 0.83f, u));
                });
            }
        }
        finish(Paint);
        // Polished cap on the solid, dark balcony fascia.
        patch(mesh, ink, 48, 1, [&](float u, float v) {
            const float z = glm::mix(2.f, 11.06f, u);
            return gallery(z, glm::mix(sill(z) - 0.035f, windowBase - 0.045f, v), 0.067f);
        });
        finish(Paint);
        for (float edge : {0.f, 1.f}) {
            patch(mesh, edge == 0.f ? ink : rail, 36, 1, [&](float u, float v) {
                return gallery(glm::mix(1.9f, 11.04f, u), windowBase - 0.08f + 0.043f * (edge + v), 0.044f);
            });
            finish(edge == 0.f ? Paint : Steel);
        }
        // Return the aft pillar into the doorway. Round the exposed rear
        // edge around the same rake on the outer and inner faces.
        const auto post = [&](float u, float v, float inset) {
            return skin(10.98f + u * 1.916f - 1.31f * v, 2.857f + 1.328f * v, -inset);
        };
        patch(mesh, white, 8, 2, [&](float u, float v) { return post(u, v, 0.097f); });
        finish(Paint);
        patch(mesh, white, 8, 2, [&](float u, float v) { return post(u, v, 0.395f); });
        finish(Bulkhead);
        patch(mesh, white, 10, 2, [&](float u, float v) {
            const float a = pi * u;
            return post(1 + 0.041f * std::sin(a), v, 0.246f - 0.149f * std::cos(a));
        });
        finish(Paint);
        patch(mesh, white, 2, 2, [&](float u, float v) {
            return glm::mix(post(0, v, 0.395f), V(side * 3.44f, 2.857f + 1.328f * v, 10.324f), u);
        });
        // The salon lining runs down to the deck behind the forward end
        // of the bulwark, where its outside edge dips below the sill.
        const auto lining = [&](float t, float h) {
            const float z = glm::mix(10.31f, 13.41f, t);
            const float depth =
                glm::mix(0.62f, 0.392f, glm::smoothstep(0.f, 0.37f, t)) - 0.145f * glm::smoothstep(0.81f, 1.f, t);
            return skin(z, h, -depth);
        };
        patch(mesh, white * 0.91f, 16, 1, [&](float t, float v) { return lining(t, glm::mix(1.738f, 2.867f, v)); });
        patch(mesh, white, 16, 1, [&](float t, float v) {
            const auto inner = lining(t, 2.867f);
            return glm::mix(inner, skin(inner.z, inner.y, -0.159f), v);
        });
        finish(Bulkhead);
        // Carry the foot of the lining onto the teak and under the sole.
        patch(mesh, teak, 16, 1, [&](float t, float v) {
            const auto p = lining(t, 1.874f);
            return glm::mix(p + side * across * 0.019f, V(side * 3.47f, p.y, p.z), v);
        });
        finish(Deck);
        patch(mesh, white * 0.76f, 16, 4, [&](float t, float v) {
            const float a = pi * 0.5f * v;
            return lining(t, 1.881f + 0.053f * (1 - std::sin(a))) -
                   side * across * (0.003f + 0.048f * (1 - std::cos(a)));
        });
        finish(Paint);
        // Sweep the same moulded section along the side, around the quarter
        // and across the stern. Both decks terminate on the sweep itself.
        constexpr int runs = 104;
        const auto brow = [&](float t, int i) {
            const float bay = t * runs;
            // Station 36 is the back of the spa and the landing of the last step.
            const float z = bay <= 36 ? glm::mix(-20.f, -6.14f, bay / 36.f)
                                      : glm::mix(-6.14f, 15.12f, std::min((bay - 36.f) / 56.f, 1.f));
            const float a = glm::clamp((bay - 92.f) / 12.f, 0.f, 1.f) * pi * 0.5f;
            const float end = z + 1.4f * std::sin(a);
            const float h = crown(end), l = lip(end), height = h - l;
            const float scale = std::min(1.f, std::max(0.318f, breadth(z)) / 0.42f);
            const auto point = [&](float d, float y) {
                const float r = 1.4f - d * scale;
                return V(side * (std::max(0.318f, breadth(z)) - 1.4f + r * std::cos(a)), y, z + r * std::sin(a));
            };
            switch (i) {
            case 0: return point(0.32f, l);
            case 1: return point(0.121f, l);
            case 2: return point(0.066f, l);
            case 3: return point(0.056f, l + 0.086f * height);
            case 4: return point(0.009f, l + 0.42f * height);
            case 5: return point(-0.006f, l + 0.51f * height);
            case 6: return point(0.019f, l + 0.59f * height);
            case 7: return point(0.142f, h - 0.073f);
            case 8: return point(0.175f, h);
            case 9: return point(0.231f, h);
            case 10: return point(0.315f, h);
            default:
                return point(0.315f, glm::mix(4.105f, 4.863f, glm::smoothstep(-19.96f, -12.f, end)) +
                                         (bay >= 35.99f ? 0.737f : 0.f) - 0.585f * glm::smoothstep(8.11f, 8.52f, end));
            }
        };
        for (int k = 0; k < 11;) {
            const bool bend = k == 1 || k == 4 || k == 7;
            const int count = bend ? 4 : 1;
            const auto strip = [&](float t, float v) {
                V p = glm::mix(brow(t, k), brow(t, k + 1), v);
                if (bend) p = glm::mix(p, glm::mix(brow(t, k + 1), brow(t, k + 2), v), v);
                return p;
            };
            patch(mesh, white, runs, count, strip);
            for (float end : {0.f, 1.f})
                patch(mesh, white, 1, count, [&](float u, float v) {
                    V p = strip(end, v);
                    p.x *= u;
                    return p;
                });
            k += bend ? 2 : 1;
        }
        finish(Paint);
        patch(mesh, white * 0.83f, runs, 1, [&](float t, float v) {
            V p = brow(t, 0);
            p.x *= v;
            return p;
        });
        // Level landing across the entire windscreen. A white riser, rather
        // than a strip of sloping teak, meets the steps beside the spa.
        const auto deck = [&](int station, float v, bool lower) {
            V p = brow(float(station) / runs, 11);
            if (lower && station == 36) p.y = 4.863f;
            p.x *= v;
            return p;
        };
        patch(mesh, white, 1, 1, [&](float u, float v) { return glm::mix(deck(36, v, true), deck(36, v, false), u); });
        finish(Paint);
        for (int start : {0, 36}) {
            const int count = start == 0 ? 36 : runs - 36;
            patch(mesh, oak, count, 1, [&](float t, float v) {
                const float f = t * count;
                const int j = std::min(count - 1, int(f));
                return glm::mix(deck(start + j, v, start == 0), deck(start + j + 1, v, start == 0), f - j);
            });
        }
        finish(SunDeck);
        // A rounded intake follows the fold of the eyebrow on each side.
        const auto vent = [&](float u, float v) {
            const float a = 2 * v - 1, r = std::sqrt(std::max(0.f, 1 - a * a));
            const float z = glm::mix(6.96f - 0.62f * v - 0.21f * r, 9.95f + 0.179f * r, u);
            const float h = 4.83f + a * glm::mix(0.358f, 0.171f, u);
            const float fold = glm::mix(lip(z), crown(z), 0.51f);
            const float inset =
                h > fold ? 0.175f * (h - fold) / (crown(z) - fold) : 0.066f * (fold - h) / (fold - lip(z));
            return V(side * (breadth(z) - inset + 0.024f), h, z);
        };
        patch(mesh, ink, 18, 16, vent);
        finish(Paint);
        for (int j = 1; j < 9; ++j) {
            tube(mesh, slate, 0.012f, 14, [&](float u) { return vent(u, j / 9.f) + across * side * 0.009f; });
            finish(Steel);
        }
        // An upswept ledge below the handrail breaks the long forward face.
        for (int k = 0; k < 2; ++k)
            patch(mesh, white, 48, 1, [&](float u, float v) {
                const float z = -13.36f + 12.96f * u;
                const float lift = std::sin(pi * u);
                V p(side * (breadth(z) - 0.091f), crown(z) - 0.23f, z);
                V q = p + V(side * 0.191f, -0.125f, 0) * lift;
                return glm::mix(q, p + up * (k ? 0.234f : -0.256f) * lift, v);
            });
        finish(Paint);
        // Bow side rails and paired stanchions.
        const auto guard = [&](float u) {
            float z = -13.36f + 12.96f * u;
            return V(side * (breadth(z) - 0.26f), crown(z) + 0.445f * glm::smoothstep(0.f, 0.1f, u), z);
        };
        tube(mesh, rail, 0.031f, 36, guard);
        finish(Steel);
        for (int j = 1; j <= 9; ++j) {
            V p = guard(j / 9.f);
            bar(p, p - up * 0.51f, 0.019f);
        }
        // Roll the outer and inner edges of the quarter into the stairwell.
        for (int k = 3; k < 7; ++k) {
            const auto corner = [&](float t, float v) {
                V p = run(1.f, k, t);
                const float f = glm::smoothstep(0.24f, 0.54f, p.y) * (1 - glm::smoothstep(2.68f, 2.89f, p.y));
                const float a = glm::clamp(v * 3.f, 0.f, 1.f) * pi * 0.5f;
                const float b = glm::clamp(v * 3.f - 2.f, 0.f, 1.f) * pi * 0.5f;
                const float w =
                    glm::mix(std::abs(p.x) - 0.115f * (1 - std::cos(a)),
                             2.605f + 0.078f * (1 - std::cos(pi * 0.5f - b)), glm::clamp(v * 3.f - 1.f, 0.f, 1.f));
                p.x = side * w;
                p.z += f * (0.095f * std::sin(a) - 0.084f * (1 - std::cos(b)));
                p.y += 0.075f * f * (std::sin(a) + std::cos(b) - 1);
                return p;
            };
            const int count = (k == 4 || k == 5) ? 8 : 1;
            patch(mesh, white, count, 9, corner);
            patch(mesh, white * 0.89f, count, 1, [&](float t, float v) {
                V p = corner(t, 1);
                p.y = glm::mix(0.22f, p.y, v);
                return p;
            });
        }
        finish(Topsides);
        block({side * 3.077f, 2.343f, 16.344f}, {0.472f, 0.543f, 0.196f}, white, Paint, 0.058f);
    }
    // Seat the four fittings in the submerged transom below the swim step.
    block({0, -0.462f, 19.325f}, {3.04f, 0.252f, 0.089f}, ink, Paint, 0.066f);
    for (const auto& lamp : underwaterLamps()) {
        const V p = lamp.position;
        if (lamp.stern) {
            block(p - aft * 0.036f, {0.206f, 0.103f, 0.065f}, rail, Steel, 0.041f);
            block(p, {0.162f, 0.059f, 0.044f}, sea * 0.36f, Lens, 0.027f);
        } else {
            // A flush circular lens and a radiused steel flange on the sloping skin.
            const V axis = glm::normalize(V(lamp.direction.x, -0.24f, lamp.direction.z)),
                    tangent = glm::normalize(glm::cross(up, axis));
            const V vertical = glm::cross(axis, tangent);
            const auto rim = [&](float t) { return tangent * std::cos(2 * pi * t) + vertical * std::sin(2 * pi * t); };
            tube(mesh, rail, 0.021f, 20, [&](float t) { return p + rim(t) * 0.103f; }, axis);
            finish(Steel);
            patch(mesh, sea * 0.36f, 20, 2,
                  [&](float u, float v) { return p + rim(u) * (0.091f * v) + axis * (0.014f - 0.009f * v * v); });
            finish(Lens);
        }
    }
    block({0, 0.94f, 15.58f}, {3.48f, 0.84f, 0.55f}, white);
    transom();
    // All platform layers share one plan. The shoulders tuck under the
    // stair cheeks before the hull turns in at the transom.
    const auto platform = [&](float inset, float bottom, float top, V colour, Finish code) {
        const auto rim = [&](float t, float h) {
            const float a = glm::clamp((t - 0.58f) / 0.42f, 0.f, 1.f) * pi * 0.5f;
            const float x = 3.47f - inset - (0.61f - inset) * (1 - std::cos(a));
            const float z = glm::mix(17.67f, 19.36f, std::min(1.f, t / 0.58f)) + (0.64f - inset) * std::sin(a);
            return V(x, h, z);
        };
        for (float side : {-1.f, 1.f}) {
            const auto corner = [&](float t, float h) { return rim(t, h) * V(side, 1, 1); };
            patch(mesh, colour, 32, 1, [&](float t, float v) { return corner(t, glm::mix(bottom, top, v)); });
            for (float h : {bottom, top})
                patch(mesh, colour, 32, 1, [&](float t, float u) {
                    V p = corner(t, h);
                    p.x *= u;
                    return p;
                });
        }
        for (float t : {0.f, 1.f})
            patch(mesh, colour, 1, 1, [&](float u, float v) {
                V p = rim(t, glm::mix(bottom, top, v));
                p.x *= 2 * u - 1;
                return p;
            });
        finish(code);
    };
    platform(0.113f, -0.24f, 0.102f, ink, Paint);
    platform(0, 0.102f, 0.299f, white, Paint);
    platform(0.021f, 0.299f, 0.318f, rail, Steel);
    platform(0.09f, 0.318f, 0.365f, oak, Deck);
    slab({3.68f, 6.99f, 16.363f, 1.f, 0.38f}, 1.604f, 1.881f, oak, Deck);
    salon();
    for (int i = -2; i <= 2; ++i) {
        block({i * 0.636f, 2.143f, 15.56f}, {0.316f, 0.206f, 0.49f}, linen, Canvas, 0.084f);
        block({i * 0.636f, 2.43f, 15.954f}, {0.309f, 0.29f, 0.116f}, white, Canvas, 0.087f);
    }
    dining({0, 1.89f, 13.674f}, 1.094f, 0.409f, true);
    bridge();
    terraces();
    foredeck();
}

void HarbourBoat::transom() {
    // The garage lid, its reveal and the two stair wells follow one camber.
    const auto face = [](float x, float t, float depth = 0.f) {
        const float arc = std::sin(pi * t);
        const float z = 19.364f - 3.204f * t + arc * (0.274f - 0.037f * x * x);
        return V(x, 0.353f + 2.21f * t + depth * 0.82f, z + depth * 0.57f);
    };
    constexpr float width = 1.735f, border = 0.105f;
    patch(mesh, white, 16, 24,
          [&](float u, float v) { return face((2 * u - 1) * (width - border), 0.035f + 0.93f * v); });
    finish(Topsides);
    for (float side : {-1.f, 1.f}) {
        // Step down to a dark gasket, then round over into the stair wall.
        const auto edge = [&](float t, float v) {
            const float a = v * pi * 0.5f;
            return face(side * (width - 0.069f + 0.069f * std::sin(a)), t, -0.069f * (1 - std::cos(a)));
        };
        patch(mesh, white, 24, 5, edge);
        patch(mesh, white * 0.89f, 24, 1, [&](float t, float v) {
            V p = edge(t, 1);
            p.y = glm::mix(0.23f, p.y, v);
            return p;
        });
        finish(Paint);
        for (int strip = 0; strip < 3; ++strip) {
            constexpr float inset[] = {border, 0.095f, 0.08f, 0.069f};
            constexpr float depth[] = {0, -0.009f, -0.009f, 0};
            const auto trimStrip = [&](float u, float v) {
                const float x = glm::mix(inset[strip], inset[strip + 1], v);
                return face(side * (width - x), u, glm::mix(depth[strip], depth[strip + 1], v));
            };
            patch(mesh, strip == 1 ? rubber : white, 24, 1, trimStrip);
            finish(Paint);
        }
        for (float end : {0.f, 1.f}) {
            patch(mesh, white, 8, 2, [&](float u, float v) {
                return face(side * u * (width - border), glm::mix(end, 0.035f + 0.93f * end, v));
            });
            finish(Paint);
            tube(mesh, rubber, 0.008f, 8,
                 [&](float u) { return face(side * u * (width - border), 0.035f + 0.93f * end); });
            finish(Paint);
        }
        // Twelve equal rises including the last drop to the swim platform.
        block({side * 2.174f, 1.187f, 16.318f}, {0.434f, 0.68f, 0.092f}, white);
        for (int j = 0; j < 12; ++j) {
            const V p(side * 2.17f, 1.881f - j * (1.881f - 0.365f) / 12.f, 16.399f + j * 0.247f);
            block(p - up * 0.089f, {0.441f, 0.063f, 0.134f}, white * 0.88f, Paint, 0.008f);
            block(p - up * 0.016f, {0.438f, 0.016f, 0.148f}, oak, Tread, 0.008f);
            const V light = p + V(-side * 0.284f, -0.078f, 0.135f);
            bar(light - aft * 0.007f, light + aft * 0.006f, 0.034f, rail);
            globe(light + aft * 0.006f, {0.026f, 0.026f, 0.009f}, amber, Lens);
        }
    }
    block({0, 2.533f, 16.109f}, {1.747f, 0.052f, 0.146f}, oak, Joinery, 0.029f);
    // Two burnished sails on the curved hatch. The relieved edges catch
    // grazing light independently of the face of the inlay.
    for (float side : {-1.f, 1.f}) {
        const auto badge = [&](float t, float v, float depth) {
            const float height = side < 0 ? 0.214f : 0.31f;
            const float breadth = (side < 0 ? 0.428f : 0.512f) * (1 - t) * (1 + 0.43f * t);
            const float x = side * (0.042f + v * breadth) + 0.151f * t;
            return face(x, 0.362f + height * t + 0.024f * v * (1 - t), depth);
        };
        patch(mesh, ink, 12, 4, [&](float t, float v) { return badge(t, v, 0.023f); });
        for (float v : {0.f, 1.f}) patch(mesh, rail, 12, 1, [&](float t, float u) { return badge(t, v, u * 0.023f); });
        patch(mesh, rail, 4, 1, [&](float v, float u) { return badge(0, v, u * 0.023f); });
        finish(Steel);
    }
}

void HarbourBoat::salon() {
    constexpr V bronze{0.172f, 0.139f, 0.104f}, walnut{0.24f, 0.123f, 0.066f};
    // Sliding leaves sit on alternate tracks. A furnished recess behind
    // them gives the view through the glass depth from either quarter.
    block({0, 2.96f, 7.53f}, {2.64f, 1.15f, 0.059f}, walnut, Deck);
    block({0, 2.99f, 7.61f}, {1.37f, 0.53f, 0.034f}, ink, Glass, 0.021f);
    block({0, 2.11f, 7.86f}, {2.43f, 0.23f, 0.31f}, oak, Deck, 0.04f);
    block({0, 2.34f, 7.86f}, {2.44f, 0.026f, 0.32f}, linen, Paint, 0.022f);
    block({0, 3.98f, 7.98f}, {2.3f, 0.028f, 0.043f}, amber, Lens);
    for (float side : {-1.f, 1.f}) {
        block({side * 2.568f, 2.988f, 8.94f}, {0.086f, 1.13f, 1.41f}, walnut, Deck);
        block({side * 2.969f, 2.98f, 10.21f}, {0.585f, 1.15f, 0.276f}, white, Bulkhead, 0.118f);
        block({side * 2.409f, 2.976f, 10.447f}, {0.075f, 1.098f, 0.061f}, bronze, Steel, 0.022f);
        for (int j = 0; j < 3; ++j) {
            block({side * 1.967f, 2.16f, 8.51f + j * 0.575f}, {0.47f, 0.188f, 0.283f}, linen, Canvas, 0.067f);
            block({side * 2.29f, 2.55f, 8.51f + j * 0.575f}, {0.136f, 0.26f, 0.283f}, slate, Canvas, 0.058f);
        }
        patch(mesh, linen, 36, 1, [&](float u, float v) {
            return V(side * (1.79f + 0.57f * u + 0.084f * v), 1.947f + 2.106f * v,
                     10.109f + 0.047f * std::cos(12 * pi * u));
        });
        finish(Canvas);
        for (int j = 0; j < 2; ++j) {
            const float x = side * 1.18f * j, z = 10.545f - j * 0.081f;
            patch(panes, smoke, 6, 2, [&](float u, float v) {
                return V(x + side * 1.18f * u, 1.934f + 2.098f * v, z + 0.005f * std::sin(pi * u));
            });
            for (float dx : {0.f, 1.18f}) {
                if (dx == 0.f && j == 0 && side < 0) continue;
                block({x + side * dx, 2.983f, z}, {0.034f, 1.052f, 0.034f}, ink, Steel, 0.009f);
            }
            for (float y : {1.945f, 4.018f}) block({x + side * 0.59f, y, z}, {0.59f, 0.032f, 0.033f}, ink, Steel);
        }
        const float x = side * 0.109f;
        for (float y : {2.639f, 3.133f}) bar({x, y, 10.542f}, {x, y, 10.636f}, 0.014f);
        bar({x, 2.607f, 10.636f}, {x, 3.165f, 10.636f}, 0.018f);
    }
    block({0, 1.905f, 10.49f}, {2.394f, 0.022f, 0.122f}, rail, Steel);
    block({0, 4.066f, 10.49f}, {2.472f, 0.049f, 0.131f}, walnut, Joinery);
    // Recessed headliner with shadow joints and flush downlights.
    block({0, 4.219f, 12.969f}, {3.183f, 0.15f, 2.658f}, walnut, Joinery, 0.061f);
    for (int j = -2; j <= 2; ++j) block({j * 1.232f, 4.081f, 12.995f}, {0.611f, 0.04f, 2.526f}, linen, Lining, 0.022f);
    for (float side : {-1.f, 1.f}) {
        block({side * 3.108f, 4.056f, 13.016f}, {0.015f, 0.016f, 2.386f}, amber, Lens);
        for (float dz : {-1.91f, 0.f, 1.91f}) {
            const V p = downlight(side) + aft * dz;
            bar(p - up * 0.018f, p + up * 0.013f, 0.084f, bronze);
            globe(p - up * 0.016f, {0.063f, 0.009f, 0.063f}, amber, Lens);
        }
    }
}

void HarbourBoat::bridge() {
    // A continuous arched roof with swept side wings, a three-light windshield
    // and a second, dark cap carrying the mast.
    const auto arch = [](float z) {
        const float u = (z - 0.932f) / 8.925f;
        return 7.497f - 1.947f * u * u;
    };
    const auto width = [](float z) { return 3.066f - 0.366f * glm::smoothstep(4.f, 10.f, z); };
    // The windscreen, side glazing and corner posts all share a straight
    // rake. Only the horizontal section turns, on the roof edge radius.
    constexpr float rake = 1.64f, sillY = 5.745f, radius = 0.123f;
    const auto browZ = [](float x) { return -4.164f + 0.203f * x * x; };
    const auto screen = [&](float x, float v) {
        const float z = browZ(x);
        const float head = arch(z) + 0.155f * (1.f - x * x) - 0.235f;
        return V((2.943f + (1.f - v) * 0.164f) * x, glm::mix(sillY, head, v), z - radius - rake * (1.f - v));
    };
    for (float side : {-1.f, 1.f}) {
        const auto cover = [&](float u, float v) {
            const float z = glm::mix(browZ(v), 5.097f, u);
            return V(side * (width(z) - 0.123f) * v, arch(z) + 0.155f * (1 - v * v), z);
        };
        patch(mesh, white, 48, 8, cover);
        // The wing tapers down beside the open sky lounge, leaving
        // access to the bar and settee beneath the rear radar platform.
        // Preserve the slope of the brow at the front post. The head of
        // the glass has one crown and meets the sill at the aft return.
        constexpr float turnZ = 6.42f, run = turnZ + 3.961f;
        const float fall = (arch(turnZ) - sillY - 0.235f) / (run * run);
        const auto wing = [&](float t, float v) {
            const float z = glm::mix(-3.961f, 9.78f, t);
            const float drop = std::min(arch(z) - 5.583f + 0.585f * glm::smoothstep(8.11f, 8.52f, z),
                                        0.235f + fall * (z + 3.961f) * (z + 3.961f));
            const float radius = 0.123f - 0.072f * glm::smoothstep(5.097f, 6.41f, z);
            const float s = std::min(1.f, 2 * v);
            const float a = s * 0.5f * pi;
            const float x = width(z) - radius * (1 - std::sin(a));
            const float y = arch(z) - radius * (1 - std::cos(a));
            return glm::mix(
                V(side * x, y, z),
                V(side * (width(z) + 0.19f * glm::smoothstep(4.98f, 6.42f, z) - 0.11f * glm::smoothstep(6.7f, 8.1f, z)),
                  arch(z) - drop, z),
                std::max(0.f, v * 2 - 1));
        };
        constexpr float joint = (5.097f + 3.961f) / (9.78f + 3.961f);
        patch(mesh, white, 48, 8, [&](float t, float v) { return wing(t * joint, v); });
        patch(mesh, white, 24, 8, [&](float t, float v) { return wing(glm::mix(joint, 1.f, t), v); });
        // Keep a full-width cap above the stair cheek. Roll its inboard
        // edge down into a continuous lining, even at the low aft tip.
        const auto lining = [&](float t, float v) {
            const V q = wing(glm::mix(joint, 1.f, t), 0);
            const float inner = width(q.z) - 0.183f;
            const float a = glm::clamp(6 * v - 1, 0.f, 4.f) * pi / 8;
            const float x = glm::mix(side * q.x, inner + 0.042f, std::min(6 * v, 1.f)) - 0.042f * std::sin(a);
            const float floor = 5.579f - 0.59f * glm::smoothstep(8.11f, 8.52f, q.z);
            return V(side * x, glm::mix(q.y - 0.042f * (1 - std::cos(a)), floor, std::max(6 * v - 5, 0.f)), q.z);
        };
        patch(mesh, white, 24, 6, lining);
        for (float end : {0.f, 1.f})
            patch(mesh, white, 1, 24,
                  [&](float u, float v) { return glm::mix(lining(end, v), wing(glm::mix(joint, 1.f, end), v), u); });
        // A rolled leading edge and its spherical corner share the same
        // cross-section as the wing, down to the last row of vertices.
        const auto lip = [&](float u, float v, float turn) {
            const V q = cover(0, u);
            const float a = std::min(1.f, 2 * v) * 0.5f * pi;
            const V normal = side * across * std::sin(turn) - aft * std::cos(turn);
            return q + normal * (radius * std::sin(a)) -
                   up * (radius * (1.f - std::cos(a)) + 0.112f * std::max(0.f, 2 * v - 1));
        };
        patch(mesh, white, 8, 8, [&](float u, float v) { return lip(u, v, 0); });
        patch(mesh, white, 10, 8, [&](float u, float v) { return lip(1, v, u * 0.5f * pi); });
        patch(mesh, white, 8, 1, [&](float u, float v) {
            const V p = cover(1, u);
            return glm::mix(p, V(side * 2.85f * u, 7.36f, 5.097f), v);
        });
        finish(Paint);
        // A single ribbon of bonded glass. All four lights share the transom
        // rake and end on the same roof profile, including at the quarter.
        const auto headAt = [&](float z) { return wing((z + 3.961f) / 13.741f, 1); };
        const auto sideLight = [&](float u, float v) {
            const float z = glm::mix(-3.62f - rake, 5.94f, u);
            const float inset = 0.096f * glm::smoothstep(5.1f, 5.94f, z);
            const V foot(side * (width(z) + 0.164f - inset), sillY, z);
            return glm::mix(foot, headAt(glm::mix(-3.62f, 4.98f, u)), v);
        };
        const auto returnFoot = [&](float u) { return glm::mix(sideLight(1, 0), V(headAt(turnZ).x, sillY, turnZ), u); };
        // Straight generators between matching stations on the sill and
        // the roof. Both ends share the actual boundary of the glazing.
        const auto post = [&](float u, float v, float depth) {
            const float angle = std::min(1.f, 2 * u) * pi * 0.5f;
            const float sideRun = std::max(0.f, 2 * u - 1.f);
            const V normal = side * across * std::sin(angle) - aft * std::cos(angle);
            const V corner = lip(1, 1, angle);
            const V head = sideRun > 0 ? wing(sideRun * 0.341f / 13.741f, 1) : corner;
            const V foot = V(head.x + side * 0.164f, sillY, head.z - rake);
            return glm::mix(foot, head, v) - normal * depth;
        };
        for (float depth : {0.f, 0.095f})
            patch(mesh, white, 20, 1, [&](float u, float v) { return post(u, v, depth); });
        for (float edge : {0.f, 1.f}) {
            patch(mesh, white, 1, 1, [&](float u, float v) { return post(edge, v, 0.095f * u); });
            patch(mesh, white, 20, 1, [&](float u, float v) { return post(u, edge, 0.095f * v); });
        }
        // Continuous coaming around the glass. The foot lands on the same
        // horizontal deck all the way around both corners.
        const auto coaming = [&](auto path, int steps) {
            patch(mesh, white, steps, 1, [&](float u, float v) { return path(u) - up * (0.15f * v); });
        };
        coaming([&](float u) { return screen(u * side, 0); }, 28);
        coaming([&](float u) { return post(u, 0, 0); }, 20);
        coaming([&](float u) { return sideLight(u, 0); }, 72);
        coaming(returnFoot, 16);
        finish(Paint);
        tube(mesh, ink, 0.024f, 10, [&](float t) { return sideLight(0, t); }, across);
        finish(Paint);
        patch(panes, smoke, 72, 10, sideLight);
        // Flat joints proud of the glass by four millimetres. Set their spacing along the
        // sill, then lean the tops slightly aft to follow the windscreen.
        for (int j = 1; j <= 3; ++j) {
            patch(mesh, ink, 1, 6, [&](float u, float v) {
                return sideLight(0.25f * j + (u - 0.5f) * 0.007f + v * 0.024f, v) + across * (0.004f * side);
            });
            finish(Paint);
        }
        for (float v : {0.f, 1.f}) {
            tube(mesh, ink, 0.025f, 72, [&](float u) { return sideLight(u, v); });
            finish(Paint);
        }
        // A swept white return closes the last light against the side wing.
        patch(mesh, white, 16, 5,
              [&](float u, float v) { return glm::mix(returnFoot(u), headAt(glm::mix(4.98f, turnZ, u)), v); });
        finish(Paint);
        tube(mesh, ink, 0.055f, 10, [&](float t) { return sideLight(1, t); }, across);
        finish(Paint);
        for (float z : {-1.7f, 0.72f, 3.2f}) {
            block({side * 2.37f, 5.92f, z}, {0.463f, 0.28f, 0.641f}, linen, Canvas, 0.086f);
        }
    }
    patch(panes, smoke, 56, 4, [&](float u, float v) { return screen(2 * u - 1, v); });
    for (float x : {-1.f, -0.36f, 0.36f, 1.f})
        bar(screen(x, 0), screen(x, 1), std::abs(x) > 0.9f ? 0.028f : 0.039f, ink, Paint);
    for (float v : {0.f, 1.f}) {
        tube(mesh, ink, 0.026f, 56, [&](float u) { return screen(2 * u - 1, v); });
        finish(Paint);
    }
    for (float side : {-1.f, 1.f}) {
        block({side * 1.56f, 7.335f, 1.58f}, {0.326f, 0.032f, 0.117f}, amber, Lens);
        for (int j = 0; j < 3; ++j)
            block({side * (0.446f + 0.688f * j), 6.04f, -3.45f}, {0.266f, 0.151f, 0.054f}, ink, Glass, 0.042f);
    }
    block({0, 5.744f, -3.69f}, {2.44f, 0.246f, 0.478f}, slate, Canvas, 0.111f);
    for (float side : {-1.f, 1.f}) {
        block({side * 2.008f, 6.506f, 5.03f}, {0.847f, 0.925f, 0.123f}, white);
        block({side * 1.158f, 6.451f, 5.246f}, {0.041f, 0.842f, 0.033f}, rail, Steel);
        block({side * 1.487f, 7.388f, 6.21f}, {0.31f, 0.044f, 0.23f}, amber, Lens);
    }
    block({0, 7.292f, 5.03f}, {1.177f, 0.098f, 0.115f}, white);
    // Closed sliding leaves meet at two narrow stiles on the sill.
    for (float side : {-1.f, 1.f}) {
        patch(panes, ink, 1, 1,
              [&](float u, float v) { return V(0.575f * side + (2 * u - 1) * 0.575f, 5.613f + v * 1.588f, 5.217f); });
        block({side * 0.018f, 6.406f, 5.217f}, {0.016f, 0.787f, 0.026f}, ink, Steel, 0.006f);
    }
    for (int i = -1; i <= 1; ++i) {
        block({i * 1.393f, 6.163f, -2.613f}, {0.348f, 0.122f, 0.334f}, slate, Canvas, 0.083f);
        block({i * 1.393f, 6.391f, -2.274f}, {0.353f, 0.341f, 0.091f}, slate, Canvas, 0.089f);
        bar({i * 1.393f, 5.563f, -2.613f}, {i * 1.393f, 6.091f, -2.613f}, 0.081f);
    }
    block({0, 7.412f, 6.83f}, {0.23f, 0.038f, 0.065f}, rail, Steel, 0.028f);
    block({0, 7.37f, 6.83f}, {0.19f, 0.011f, 0.043f}, amber, Lens, 0.009f);
    slab({2.25f, -2.4f, 7.14f, 1.433f, 0.251f}, 7.421f, 7.676f, ink);
    for (float side : {-1.f, 1.f}) {
        const V p(side * 1.369f, 7.73f, 5.592f);
        patch(mesh, ink, 24, 12, [&](float u, float v) {
            const float a = 2 * pi * u, b = std::max(0.f, v - 0.33333f) * 0.75f * pi;
            return p + 0.633f * V(std::cos(a) * std::cos(b), std::sin(b) + std::min(v * 2.f, 0.667f),
                                  std::sin(a) * std::cos(b));
        });
        finish(Paint);
        tube(mesh, ink, 0.058f, 24,
             [&](float t) { return p + 0.663f * V(std::cos(t * 2 * pi), 0, std::sin(t * 2 * pi)); });
        finish(Steel);
        const V foot(side * 0.249f, 7.619f, 4.774f);
        bar(foot, foot + up * 2.63f, 0.037f, ink);
        bar(foot + up * 2.63f, {0, 10.624f, 4.774f}, 0.037f, ink);
        for (int j = 0; j < 7; ++j)
            bar(foot + up * (0.187f + 0.344f * j), foot + up * (0.187f + 0.344f * j) - across * 0.498f * side, 0.024f,
                ink);
    }
    bar({0, 7.6f, 4.02f}, {0, 9.453f, 4.319f}, 0.226f, ink, Paint);
    bar({0, 10.568f, 4.774f}, {0, 11.296f, 4.774f}, 0.023f, ink);
    block({0, 9.387f, 4.019f}, {1.014f, 0.048f, 0.487f}, ink);
    block({0, 9.54f, 3.881f}, {0.195f, 0.133f, 0.157f}, ink, Paint, 0.1f);
    block({0, 9.72f, 3.88f}, {0.886f, 0.055f, 0.085f}, ink, Paint, 0.051f);
    for (float side : {-1.f, 1.f}) {
        const V p(side * 3.064f, 7.344f, 1.034f);
        block(p, {0.071f, 0.049f, 0.113f}, rubber, Paint, 0.022f);
        globe(p + across * (0.059f * side), {0.042f, 0.041f, 0.064f},
              side < 0 ? V(1, 0.016f, 0.007f) : V(0.012f, 1, 0.29f), Lens);
    }
    globe({0, 11.296f, 4.774f}, V(0.071f), white, Lens);
}

void HarbourBoat::dining(V centre, float w, float d, bool chairs) {
    block(centre + up * 0.695f, {w - 0.058f, 0.023f, d - 0.056f}, teak * 0.57f, Joinery, 0.019f);
    const int boards = chairs ? 5 : 3;
    for (int i = 0; i < boards; ++i) {
        const float span = d / boards;
        block(centre + V(0, 0.743f, (2 * i + 1 - boards) * span), {w, 0.026f, span - 0.001f},
              oak * (0.91f + 0.07f * std::cos(2.33f * i)), Joinery, 0.007f);
    }
    if (chairs && centre.y > 4.f) closeDetail([&] { refreshmentTray(centre + V(0.125f, 0.769f, 0)); });
    if (chairs && centre.y < 3.f) {
        // A turned ceramic dish on the lower table.
        const V dish = centre + up * 0.77f;
        constexpr glm::vec2 profile[] = {{0.f, 0.f},       {0.087f, 0.f},   {0.168f, 0.041f}, {0.179f, 0.067f},
                                         {0.172f, 0.069f}, {0.157f, 0.05f}, {0.079f, 0.017f}, {0.f, 0.017f}};
        for (int j = 0; j < 7; ++j)
            patch(mesh, sea * 0.4f, 24, 1, [&](float u, float v) {
                const auto q = glm::mix(profile[j], profile[j + 1], v);
                return dish + V(q.x * std::cos(u * 2 * pi), q.y, q.x * std::sin(u * 2 * pi));
            });
        finish(Paint);
        for (int j = 0; j < 7; ++j) {
            const float a = j * pi / 3, r = j == 6 ? 0.f : 0.09f;
            globe(dish + V(r * std::cos(a), j == 6 ? 0.093f : 0.067f, r * std::sin(a)), {0.043f, 0.042f, 0.047f},
                  j % 3 ? V(0.91f, 0.47f, 0.016f) : V(0.197f, 0.345f, 0.021f), Canvas);
        }
    }
    for (float s : {-1.f, 1.f}) {
        const V leg = centre + across * w * s * 0.613f;
        bar(leg - up * 0.01f, leg + up * 0.715f, 0.065f);
        globe(leg + up * 0.001f, {0.146f, 0.023f, 0.146f}, rail, Steel);
        bar(leg + up * 0.644f, leg + up * 0.681f, 0.123f);
        if (!chairs) continue;
        for (int i = 0; i < 3; ++i) {
            const V p =
                centre + (i == 2 ? across * s * (w + 0.31f) : across * (i ? 0.382f : -0.382f) + aft * s * (d + 0.31f));
            const V back = s * (i == 2 ? across : aft);
            upholstered(p + up * 0.414f, {0.23f, 0.055f, 0.23f}, 0.138f, linen);
            for (float a : {-1.f, 1.f})
                for (float b : {-1.f, 1.f}) {
                    const V legOffset = (a * across + b * aft) * 0.17f;
                    bar(p + legOffset * 1.19f - up * 0.011f, p + legOffset + up * 0.414f, 0.019f);
                }
            wicker(p + up * 0.379f, back, false);
        }
    }
}

void HarbourBoat::terraces() {
    // Open sun deck, dining table and a return on the starboard bar.
    constexpr float h = 5.024f;
    terraceSteps();
    dining({0, h, 11.09f}, 1.167f, 0.486f, true);
    for (float s : {-1.f, 1.f}) {
        // Follow the outboard edge of the steps, then sweep around the
        // rounded quarter. The posts and all three rails share this path.
        const auto run = [&](float t) {
            if (t <= 1.f) {
                const float f = glm::smoothstep(0.f, 1.f, t);
                return V(s * 3.718f, glm::mix(5.606f, h, f), 8.116f + 1.26f * t);
            }
            if (t <= 2.f) return V(s * (3.718f - 0.145f * glm::smoothstep(1.f, 2.f, t)), h, 9.376f + 5.37f * (t - 1));
            const float a = std::min(t - 2.f, 1.f) * pi * 0.5f;
            return V(s * (2.341f * std::min(1.f, 4.f - t) + 1.232f * std::cos(a)), h, 14.746f + 1.232f * std::sin(a));
        };
        for (float level : {0.302f, 0.602f, 0.932f}) {
            const bool hand = level > 0.9f;
            tube(mesh, hand ? ink : rail, hand ? 0.022f : 0.0065f, 56,
                 [&](float u) { return run(u * 4) + up * level; });
            finish(hand ? Paint : Steel);
        }
        for (float t : {0.f, 1.f, 1.2f, 1.4f, 1.6f, 1.8f, 2.f, 2.5f, 3.f, 3.5f, 4.f}) {
            if (t == 4.f && s > 0) continue;
            const V p = run(t);
            bar(p, p + up * 0.929f, 0.015f);
            globe(p, {0.045f, 0.015f, 0.045f}, rail, Steel);
            bar(p, p + up * 0.045f, 0.021f);
            bar(p + up * 0.894f, p + up * 0.927f, 0.02f);
            if (t == 0.f) globe(p + up * 0.932f, V(0.022f), rail, Steel);
        }
        // Meet the bow pulpit tangentially rather than ending the handrail
        // above the top step. Follow the narrowing side deck without a gate.
        const auto forward = [&](float t) {
            const float k = glm::smoothstep(0.f, 1.f, t);
            return V(s * glm::mix(3.9f, 3.718f, k), glm::mix(6.106f, 6.538f, k), glm::mix(-0.4f, 8.116f, t));
        };
        tube(mesh, rail, 0.022f, 24, forward);
        for (float level : {0.302f, 0.602f})
            tube(mesh, rail, 0.0065f, 16,
                 [&](float t) { return forward(t) - up * (0.932f - level) * glm::smoothstep(0.f, 0.54f, t); });
        finish(Steel);
        for (int j = 1; j < 8; ++j) {
            const V q = forward(j / 8.f);
            bar(V(q.x, 5.593f, q.z), q, 0.015f);
            globe({q.x, 5.602f, q.z}, {0.045f, 0.015f, 0.045f}, rail, Steel);
        }
        // Return the teak steps through the narrow outboard walkways.
        for (int j = 0; j < 3; ++j) {
            const float top = 5.606f - 0.197f * j;
            const V tread(s * 3.248f, top - 0.024f, 8.24f + j * 0.365f);
            block(tread, {0.522f, 0.024f, 0.193f}, oak, Deck, 0.013f);
            block(tread + V(0, -0.096f, 0.16f), {0.522f, 0.078f, 0.017f}, white, Paint);
        }
        const V foot(s * 0.917f, h + 0.068f, 15.978f);
        block(foot, {0.099f, 0.071f, 0.058f}, rail, Steel, 0.019f);
        block(foot - aft * 0.058f, {0.072f, 0.023f, 0.007f}, amber, Lens);
        for (int i = 0; i < 3; ++i) {
            const V p(s * 3.297f, h, 10.36f + i * 1.485f);
            block(p + up * 0.06f, {0.108f, 0.071f, 0.058f}, rail, Steel, 0.033f);
            block(p + up * 0.107f, {0.105f, 0.022f, 0.048f}, amber, Lens);
        }
    }
    for (int j = 0; j < 4; ++j) {
        const V p((j - 1.5f) * 1.458f, h, 13.909f);
        block(p + up * 0.153f, {0.455f, 0.041f, 0.943f}, teak, Joinery, 0.037f);
        upholstered(p + up * 0.292f, {0.483f, 0.099f, 0.989f}, 0.117f, linen);
        for (float side : {-1.f, 1.f}) {
            for (float end : {-1.f, 1.f}) {
                const V leg = p + across * (0.387f * side) + aft * (0.831f * end);
                bar(leg - up * 0.009f, leg + up * 0.142f, 0.029f);
            }
        }
        wicker(p + V(0, 0.19f, -0.505f), -aft, true);
        if (j == 0 || j == 3) {
            // A rolled towel, with the spiral exposed at both ends.
            const V pos = p + V(j ? 0.062f : -0.052f, 0.479f, j ? 0.567f : 0.644f);
            const float a = j ? -0.14f : 0.083f;
            const V axis = across * std::cos(a) + aft * std::sin(a);
            const V tangent = glm::cross(axis, up);
            const auto fold = [&](float t) { return up * std::cos(t) + tangent * std::sin(t); };
            constexpr float stops[] = {-0.296f, -0.26f, -0.246f, -0.232f, -0.197f,
                                       0.197f,  0.232f, 0.246f,  0.26f,   0.296f};
            for (int k = 0; k < 9; ++k)
                patch(mesh, k % 2 ? ink * 2.7f : white, 1, 16, [&](float u, float v) {
                    return pos + axis * glm::mix(stops[k], stops[k + 1], u) + 0.085f * fold(2 * pi * v);
                });
            for (float sign : {-1.f, 1.f}) {
                patch(mesh, linen, 1, 16,
                      [&](float u, float v) { return pos + axis * sign * 0.296f + 0.085f * u * fold(2 * pi * v); });
                patch(mesh, slate * 2.f, 50, 1, [&](float u, float v) {
                    return pos + axis * sign * 0.2966f + (0.005f + 0.076f * u + 0.003f * v) * fold(6 * pi * u);
                });
            }
            finish(Canvas);
        }
        // Hand-set pairs. A cushion laid down rotates about its face, while
        // standing cushions turn in towards the curve of the wicker.
        struct Pose {
            V offset;
            float yaw, roll, tilt;
        };
        constexpr Pose rustPoses[] = {{{-0.186f, 0.584f, -0.759f}, 0.47f, -0.115f, -0.36f},
                                      {{-0.118f, 0.487f, -0.327f}, -0.38f, 0.03f, -1.42f},
                                      {{-0.086f, 0.561f, -0.499f}, 0.14f, 0.19f, -0.64f},
                                      {{0.178f, 0.585f, -0.751f}, -0.51f, 0.21f, -0.41f}};
        constexpr Pose greyPoses[] = {{{0.192f, 0.582f, -0.658f}, -0.53f, 0.18f, -0.5f},
                                      {{0.064f, 0.588f, -0.805f}, -0.13f, -0.095f, -0.32f},
                                      {{0.179f, 0.59f, -0.746f}, -0.42f, -0.25f, -0.26f},
                                      {{-0.176f, 0.536f, -0.614f}, 0.58f, -0.075f, -0.95f}};
        const auto place = [&](const Pose& pose, V dye, float seed) {
            pillow(p + pose.offset, V(std::sin(pose.yaw), 0, std::cos(pose.yaw)), dye, pose.roll, pose.tilt, seed,
                   p.y + 0.395f);
        };
        place(rustPoses[j], V(0.269f, 0.074f, 0.041f), 1.7f * j);
        place(greyPoses[j], slate, 1.7f * j + 2);
    }
    // A low shielded light on the centre rail illuminates the loungers.
    block({0, h + 0.846f, 15.945f}, {0.146f, 0.053f, 0.063f}, rail, Steel, 0.026f);
    block(sternLamp(), {0.119f, 0.026f, 0.009f}, amber, Lens, 0.007f);
    loungeBar();
}

void HarbourBoat::terraceSteps() {
    // Bridge the 585 mm change in level with swept teak nosings.
    for (int step = 0; step < 3; ++step) {
        const float h = 5.606f - 0.197f * step;
        const auto edge = [&](float u, float v) {
            const float x = 2 * u - 1;
            return V(2.71f * x, h, 8.48f + 0.364f * step + (0.53f - 0.16f * step) * (1 - x * x) * 0.45f - v);
        };
        patch(mesh, oak, 32, 1, [&](float u, float v) {
            const V p = edge(u, 0);
            return p - aft * (v * (step ? 0.497f : p.z - 7.91f));
        });
        finish(Deck);
        patch(mesh, teak, 32, 5, [&](float u, float v) {
            const float a = v * pi * 0.5f;
            return edge(u, 0) + V(0, 0.033f * (std::cos(a) - 1), 0.033f * std::sin(a));
        });
        finish(Joinery);
        patch(mesh, ink, 32, 1, [&](float u, float v) { return edge(u, -0.032f) - up * (0.032f + 0.015f * v); });
        patch(mesh, white * 0.76f, 32, 1,
              [&](float u, float v) { return edge(u, -0.026f) - up * (0.046f + 0.152f * v); });
        finish(Paint);
        for (float x : {-0.79f, -0.34f, 0.34f, 0.79f}) {
            const V p = edge(x * 0.5f + 0.5f, -0.029f) - up * 0.096f;
            globe(p, {0.038f, 0.038f, 0.014f}, rail, Steel);
            globe(p + aft * 0.012f, {0.023f, 0.021f, 0.006f}, amber, Lens);
        }
    }
}

// Follow a rounded rectangle in the local deck plane. Equal intervals
// for straights and bends keep vertices on both ends of each tangent.
void HarbourBoat::upholstered(V centre, V extent, float radius, V cloth) {
    const auto rim = [&](float t, float inset, float y) {
        const float f = t * 8;
        const int j = std::min(7, int(f));
        const float a = (j / 2 + (j % 2 ? f - j : 0)) * pi * 0.5f;
        const float x = extent.x - radius, z = extent.z - radius;
        const V corners[] = {{x, 0, -z}, {x, 0, z}, {-x, 0, z}, {-x, 0, -z}, {x, 0, -z}};
        return centre + glm::mix(corners[j / 2], corners[j / 2 + 1], j % 2 ? 1.f : f - j) + up * y +
               (radius - inset) * V(std::cos(a), 0, std::sin(a));
    };
    const float r = std::min(radius * 0.68f, extent.y * 0.63f);
    const auto edge = [&](float t, float v) {
        const float a = glm::clamp((v - 0.5f) * 1.5f, -0.5f, 0.5f) * pi;
        return rim(t, r * (1 - std::cos(a)),
                   (extent.y - r) * glm::clamp((v - 0.5f) * 6.f, -1.f, 1.f) + r * std::sin(a));
    };
    patch(mesh, cloth, 32, 6, [&](float u, float v) { return edge(1 - u, v); });
    for (float sign : {-1.f, 1.f}) {
        const auto first = mesh.vertices.size();
        patch(mesh, cloth, 32, 3, [&](float u, float v) {
            const V p = rim(sign > 0 ? 1 - u : u, r, sign * extent.y);
            return glm::mix(p, centre + up * (sign * extent.y), v) + up * (sign * 0.009f * v * (2 - v));
        });
        // The triangle fan collapses at the crown. Its normal there is vertical.
        for (auto i = first + 3 * 33; i < mesh.vertices.size(); ++i) mesh.vertices[i].normal = up * sign;
    }
    finish(Canvas);
    closeDetail([&] {
        tube(mesh, cloth * 0.66f, 0.0048f, 32, [&](float t) { return rim(t, -0.001f, extent.y - r); });
        finish(Canvas);
    });
}

void HarbourBoat::wicker(V base, V back, bool daybed) {
    const V right = glm::cross(back, up);
    const int count = daybed ? 72 : 42;
    const auto rib = [&](float t, float v) {
        // Follow the mattress perimeter, with a straight return alongside
        // each arm. The lower rail lands just outside the upholstery welt.
        const float w = daybed ? 0.501f : 0.249f;
        const float r = daybed ? 0.136f : 0.157f;
        const float flat = w - r;
        const float arm = flat + (daybed ? 0.014f : 0.078f);
        const float arc = r * 0.5f * pi;
        const float span = (2 * t - 1) * (flat + arc + arm);
        const float d = std::abs(span);
        const float a = glm::clamp((d - flat) / r, 0.f, 0.5f * pi);
        const float bend = r + v * (daybed ? 0.024f : 0.028f);
        const float x = std::min(flat, d) + bend * std::sin(a);
        const float z = flat + bend * std::cos(a) - std::max(0.f, d - flat - arc);
        const float h =
            daybed ? 0.405f + 0.119f * glm::smoothstep(0.f, w, z) : 0.322f + 0.107f * glm::smoothstep(0.f, w, z);
        return base + up * (v * h) + right * std::copysign(x, span) + back * z;
    };
    closeDetail([&] {
        // Two alternating sets of taut ropes cross between the bent frames.
        for (int i = 0; i < count; ++i) {
            const float a = float(i) / count, b = float(i + 1) / count;
            for (int k = 0; k < 2; ++k) {
                const auto start = rib(k ? b : a, 0), end = rib(k ? a : b, 1);
                const V axis = glm::normalize(end - start);
                const V x = glm::normalize(glm::cross(axis, right)), z = glm::cross(x, axis);
                patch(mesh, linen * (k ? 0.76f : 0.93f), 1, 5, [&](float u, float v) {
                    return glm::mix(start, end, u) + 0.0047f * (x * std::cos(2 * pi * v) + z * std::sin(2 * pi * v));
                });
            }
        }

        finish(Canvas);
    });
    for (float h : {0.f, 1.f}) tube(mesh, linen, 0.015f, daybed ? 48 : 32, [&](float t) { return rib(t, h); });
    finish(Canvas);
    for (float t : {0.f, 0.25f, 0.75f, 1.f}) {
        const V foot = rib(t, 0);
        bar(foot, rib(t, 1), 0.012f);
        globe(rib(t, 1), V(0.0157f), rail, Steel);
        const V mount = glm::normalize(base - foot);
        bar(foot, foot + mount * (daybed ? 0.086f : 0.064f) - up * (daybed ? 0.035f : 0.015f), 0.014f);
    }
}

void HarbourBoat::pillow(V centre, V back, V colour, float roll, float tilt, float seed, float seat) {
    const V along = glm::cross(up, back);
    const V right = along * std::cos(roll) + up * std::sin(roll);
    const V vertical = up * std::cos(roll) - along * std::sin(roll);
    for (float face : {-1.f, 1.f}) {
        patch(mesh, colour, 16, 16, [&](float u, float v) {
            const float a = pi * (u - 0.5f), b = pi * (v - 0.5f);
            const float x = face * std::sin(a), y = std::sin(b);
            const float edge = std::max(0.f, std::cos(a) * std::cos(b));
            const float fold = std::sin(13 * x + 5 * y + seed) * std::sin(9 * y - 4 * x);
            const float z = 0.021f * x * y + face * std::sqrt(edge) * (0.115f + 0.026f * (1 - edge) * fold);
            const float dx = x * (0.206f + 0.018f * y * y) + 0.007f * std::sin(seed + 4 * y);
            const float dy = y * (0.203f + 0.019f * x * x) + 0.006f * std::sin(6 * x - seed);
            V p = centre + right * dx + vertical * (dy * std::cos(tilt) - z * std::sin(tilt)) +
                  back * (z * std::cos(tilt) + dy * std::sin(tilt));
            // Compress the filling smoothly across the loaded contact patch.
            const float d = p.y - seat;
            p.y = seat + 0.5f * (d + std::sqrt(d * d + 0.000144f));
            return p;
        });
    }
    finish(Canvas);
}

void HarbourBoat::loungeBar() {
    // One continuous stone counter. The aft return flares out to the coaming.
    // Split the horizontal face around the opening for the recessed basin.
    constexpr float front = 5.17f, end = 8.09f, top = 6.646f;
    const auto rim = [](float z, float side) {
        const float dt = std::max(0.f, z - (end - 0.145f));
        const float bevel = 0.145f - std::sqrt(std::max(0.f, 0.145f * 0.145f - dt * dt));
        const float flare = 0.308f * glm::smoothstep(7.23f, 7.63f, z);
        return side < 0 ? 1.53f + bevel : 2.386f + flare - bevel;
    };
    // Give the lip and both faces exactly the same stations, including
    // the tighter curve as it comes around the aft corners.
    for (int section = 0; section < 4; ++section) {
        constexpr float stops[] = {front, 5.51f, 5.98f, end - 0.145f, end};
        const int slices = section == 3 ? 10 : section == 2 ? 32 : 1;
        const auto station = [&](float t) {
            return glm::mix(stops[section], stops[section + 1], section == 3 ? std::sin(t * 0.5f * pi) : t);
        };
        for (float side : {-1.f, 1.f}) {
            patch(mesh, white, slices, 6, [&](float t, float v) {
                const float z = station(t);
                const float a = pi * (v - 0.5f);
                const float k = section == 3 ? t * pi * 0.5f : 0.f;
                return V(rim(z, side) + side * 0.017f * std::cos(a) * std::cos(k), top - 0.028f + 0.028f * std::sin(a),
                         z + 0.017f * std::cos(a) * std::sin(k));
            });
        }
        const auto plane = [&](float left, float right, float height) {
            patch(mesh, white, 1, slices, [&](float t, float v) {
                const float z = station(v);
                return V(glm::mix(left == 0 ? rim(z, -1) : left, right == 0 ? rim(z, 1) : right, t), height, z);
            });
        };
        plane(0, 0, top - 0.056f);
        if (section == 1) {
            plane(0, 1.81f, top);
            plane(2.218f, 0, top);
        } else
            plane(0, 0, top);
    }
    for (float z : {front, end})
        patch(mesh, white, 1, 6, [&](float t, float v) {
            const float a = pi * (v - 0.5f);
            return V(glm::mix(rim(z, -1), rim(z, 1), t), top - 0.028f + 0.028f * std::sin(a),
                     z + (z == end ? 0.017f * std::cos(a) : 0.f));
        });
    finish(Quartz);
    block({2.014f, top - 0.053f, 5.745f}, {0.215f, 0.006f, 0.239f}, ink, Steel);
    for (float side : {-1.f, 1.f}) {
        block({2.014f + side * 0.204f, top - 0.024f, 5.745f}, {0.008f, 0.028f, 0.241f}, rail, Steel);
        block({2.014f, top - 0.024f, 5.745f + side * 0.235f}, {0.212f, 0.028f, 0.008f}, rail, Steel);
    }
    bar({2.014f, top, 5.398f}, {2.014f, top + 0.201f, 5.398f}, 0.022f);
    tube(
        mesh, rail, 0.016f, 18,
        [&](float u) {
            const float a = pi * u;
            return V(2.014f, top + 0.195f + 0.104f * std::sin(a), 5.501f - 0.103f * std::cos(a));
        },
        across);
    finish(Steel);
    bar({2.014f, top + 0.198f, 5.604f}, {2.014f, top + 0.153f, 5.604f}, 0.019f);
    block({2.037f, 5.661f, 6.583f}, {0.238f, 0.066f, 1.329f}, ink, Paint, 0.04f);
    // The oak tambour wraps continuously from the long face around the return.
    patch(mesh, teak, 58, 1, [&](float t, float v) {
        const float a = t * 3.f;
        const float corner = glm::clamp(a - 2.58f, 0.f, 0.42f) * pi / 0.84f;
        const float x = 1.744f + 0.114f * (1 - std::cos(corner));
        const float z = 5.17f + std::min(a, 2.58f) * 1.047f + 0.114f * std::sin(corner);
        return V(x, 5.686f + 0.891f * v, z);
    });
    patch(mesh, teak, 16, 1, [&](float t, float v) {
        const float a = glm::clamp(4 * t - 3, 0.f, 1.f) * pi * 0.5f;
        return V(1.858f + 0.61f * std::min(1.f, t / 0.75f) + 0.114f * std::sin(a), 5.686f + 0.891f * v,
                 7.98526f - 0.114f * (1 - std::cos(a)));
    });
    patch(mesh, teak, 32, 1, [&](float t, float v) {
        const float z = 5.17f + t * 2.70126f;
        return V(2.274f + 0.308f * glm::smoothstep(7.23f, 7.63f, z), 5.686f + 0.891f * v, z);
    });
    finish(FlutedOak);
    block({2.16f, 6.578f, 7.806f}, {0.434f, 0.019f, 0.184f}, rail, Steel, 0.012f);
    block({2.369f, 5.657f, 7.788f}, {0.14f, 0.07f, 0.124f}, ink, Paint, 0.025f);
    block({2.04f, 6.578f, 6.601f}, {0.312f, 0.019f, 1.421f}, rail, Steel, 0.011f);
    block({1.709f, 6.566f, 6.615f}, {0.007f, 0.007f, 1.345f}, amber, Lens);
    closeDetail([&] {
        // A matched pair of glazed water bottles beside the sink.
        for (int i = 0; i < 2; ++i) {
            const V p(2.225f - 0.123f * i, top, 6.182f + 0.061f * i);
            const V glaze = i ? V(0.019f, 0.109f, 0.081f) : V(0.021f, 0.061f, 0.133f);
            const float h = i ? 0.216f : 0.25f;
            patch(mesh, glaze, 18, 8, [&](float u, float v) {
                const float r = 0.045f - 0.026f * glm::smoothstep(0.5f, 0.83f, v);
                return p + V(r * std::cos(u * 2 * pi), v * h, r * std::sin(u * 2 * pi));
            });
            finish(Paint);
            bar(p + up * 0.038f, p + up * 0.094f, 0.0454f, linen, Canvas);
            globe(p + up * h, {0.021f, 0.011f, 0.021f}, rail, Steel);
        }
    });
    // Three backed, upholstered swivel stools, each on a bolted pedestal.
    for (int i = 0; i < 3; ++i) {
        const V p(1.208f, 5.60f, 5.81f + i * 0.739f);
        bar(p, p + up * 0.687f, 0.037f);
        globe(p + up * 0.008f, {0.169f, 0.025f, 0.169f}, rail, Steel);
        bar(p + up * 0.57f, p + up * 0.69f, 0.055f);
        tube(mesh, rail, 0.013f, 20,
             [&](float t) { return p + V(0.176f * std::cos(2 * pi * t), 0.255f, 0.176f * std::sin(2 * pi * t)); });
        finish(Steel);
        bar(p + V(-0.177f, 0.255f, 0), p + V(0.177f, 0.255f, 0), 0.012f);
        upholstered(p + up * 0.718f, {0.199f, 0.055f, 0.214f}, 0.138f, linen);
        for (float sign : {-1.f, 1.f})
            bar(p + V(-0.132f, 0.677f, sign * 0.144f), p + V(-0.189f, 0.914f, sign * 0.144f), 0.012f);
        block(p + V(-0.192f, 0.925f, 0), {0.044f, 0.082f, 0.195f}, teak, Canvas, 0.043f);
    }
    // Raised sofa with a continuous timber frame below its four individual pads.
    for (float x : {-2.438f, -1.702f})
        for (float z : {5.558f, 6.689f, 7.835f}) bar({x, 5.59f, z}, {x, 5.791f, z}, 0.043f);
    block({-2.113f, 5.771f, 6.673f}, {0.457f, 0.062f, 1.414f}, teak, Joinery, 0.041f);
    block({-2.527f, 6.079f, 6.673f}, {0.067f, 0.307f, 1.414f}, teak, Joinery, 0.05f);
    for (int j = 0; j < 4; ++j) {
        const float z = 5.608f + 0.71f * j;
        upholstered({-2.081f, 5.928f, z}, {0.438f, 0.11f, 0.352f}, 0.084f, linen);
        block({-2.406f, 6.227f, z}, {0.103f, 0.227f, 0.35f}, slate, Canvas, 0.084f);
    }
    pillow({-2.155f, 6.182f, 5.595f}, glm::normalize(across + aft * 0.39f), teak, 0.11f, -0.77f, 0.2f, 6.04f);
    pillow({-2.036f, 6.121f, 7.739f}, glm::normalize(across - aft * 0.24f), linen, -0.04f, -1.36f, 1.4f, 6.04f);
    pillow({-2.164f, 6.225f, 7.289f}, glm::normalize(across - aft * 0.18f), V(0.269f, 0.074f, 0.041f), -0.15f, -0.39f,
           3.8f, 6.04f);
    // A recessed track and a pair of pulls on the sliding bridge doors.
    for (float y : {5.615f, 7.197f}) block({0, y, 5.207f}, {1.15f, 0.017f, 0.055f}, rail, Steel, 0.009f);
    for (float side : {-1.f, 1.f}) {
        for (float y : {6.283f, 6.669f}) bar({0.09f * side, y, 5.217f}, {0.09f * side, y, 5.292f}, 0.012f);
        bar({0.09f * side, 6.25f, 5.292f}, {0.09f * side, 6.702f, 5.292f}, 0.016f);
    }
}

void HarbourBoat::refreshmentTray(V p) {
    block(p + up * 0.015f, {0.349f, 0.015f, 0.173f}, slate, Paint, 0.012f);
    for (float side : {-1.f, 1.f}) {
        block(p + aft * (side * 0.168f) + up * 0.028f, {0.345f, 0.019f, 0.006f}, teak, Joinery);
        block(p + across * (side * 0.342f) + up * 0.028f, {0.007f, 0.019f, 0.173f}, teak, Joinery);
    }
    // Blue ceramic carafe with a rolled neck and two stoneware cups.
    const V jug = p + V(-0.155f, 0.03f, 0.025f);
    constexpr glm::vec2 profile[] = {{0.055f, 0},      {0.078f, 0.018f}, {0.086f, 0.115f}, {0.071f, 0.177f},
                                     {0.037f, 0.213f}, {0.031f, 0.257f}, {0.038f, 0.274f}, {0.031f, 0.277f},
                                     {0.025f, 0.23f},  {0, 0.214f}};
    for (int i = 0; i < 9; ++i)
        patch(mesh, sea * 0.213f, 20, 1, [&](float t, float v) {
            const auto q = glm::mix(profile[i], profile[i + 1], v);
            return jug + V(q.x * std::cos(2 * pi * t), q.y, q.x * std::sin(2 * pi * t));
        });
    finish(Paint);
    for (int i = 0; i < 2; ++i) {
        const V base = p + V(0.067f + 0.13f * i, 0.03f, 0.112f * i - 0.06f);
        bar(base, base + up * 0.104f, 0.045f, white, Paint);
        tube(mesh, white, 0.004f, 16,
             [&](float t) { return base + V(0.042f * std::cos(2 * pi * t), 0.104f, 0.042f * std::sin(2 * pi * t)); });
        finish(Paint);
        bar(base + up * 0.097f, base + up * 0.03f, 0.039f, slate, Paint);
        globe(base + up * 0.031f, {0.041f, 0.004f, 0.041f}, slate);
    }
}

void HarbourBoat::foredeck() {
    const float h = 4.898f;
    slab({2.53f, -11.77f, -4.26f, 1.46f, 0.59f}, 4.657f, h, oak, Deck);
    for (float s : {-1.f, 1.f}) {
        for (int j = 0; j < 4; ++j) {
            const V p(s * 1.53f, h + 0.083f + 0.167f * j, -7.664f + 0.377f * j);
            block(p, {0.497f, 0.084f, 0.201f}, white);
            block(p + up * 0.088f, {0.498f, 0.014f, 0.192f}, oak, Deck);
            block(p - aft * 0.21f, {0.029f, 0.023f, 0.014f}, amber, Lens);
        }
        block({s * 1.046f, 5.273f, -6.97f}, {0.079f, 0.374f, 0.91f}, white, Paint, 0.063f);
        block({s * 1.046f, 5.644f, -6.97f}, {0.087f, 0.026f, 0.918f}, oak, Deck);
        block({s * 1.35f, 5.094f, -9.41f}, {0.334f, 0.221f, 0.886f}, white, Paint, 0.107f);
        block({s * 1.35f, 5.364f, -9.41f}, {0.311f, 0.086f, 0.84f}, slate, Canvas, 0.064f);
    }
    block({0, 5.281f, -7.854f}, {1.028f, 0.365f, 0.06f}, white);
    block({0, 5.282f, -7.919f}, {0.825f, 0.241f, 0.014f}, sea, Pool);
    block({0, 5.644f, -7.854f}, {1.112f, 0.026f, 0.092f}, oak, Deck);
    block({0, 5.576f, -6.974f}, {0.975f, 0.023f, 0.818f}, sea, Pool);
    block({0, 5.089f, -10.761f}, {1.665f, 0.284f, 0.823f}, white, Paint, 0.196f);
    block({0, 5.39f, -11.053f}, {1.079f, 0.027f, 0.426f}, ink, Glass);
    for (int i = -1; i <= 1; ++i)
        block({i * 0.672f, 5.358f, -10.097f}, {0.333f, 0.114f, 0.321f}, slate, Canvas, 0.078f);
    dining({0, h, -9.144f}, 0.744f, 0.32f, false);
}
} // namespace demo
