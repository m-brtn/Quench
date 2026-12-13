#pragma once

// A 14 m express cruiser. Metres from the design waterline, bow towards -Z.
// Continuous surfaces share their seam curves. Batch by finish rather than by part.
#include "BoatBuilder.h"

namespace demo {

struct Cruiser : private BoatBuilder {
    static constexpr float platformHeight = 0.495f, platformEnd = 6.55f;
    Mesh paint, glass, portlight, panes, fittings, metal, upholstery, lights, planks, instruments, scanner, spokes,
        needle;
    static constexpr V rigOffset{0, -0.296f, 1.106f};
    static constexpr V scannerCentre = V(0, 3.376f, 2.f) + rigOffset, hub{0.65f, 1.644f, -0.202f};
    static V wheelAxis() { return glm::normalize(V(0, 0.46f, 1)); }
    static constexpr float dashTilt = -0.42f;
    static constexpr std::array<float, 4> dials{0.199f, 0.441f, 0.794f, 1.036f};
    static V dialCentre(float x) {
        return V(x, 1.816f, -0.676f) + 0.062f * V(0, -std::sin(dashTilt), std::cos(dashTilt));
    }

    static V sidelight(float side) {
        constexpr float t = 0.76f;
        return glm::mix(roof(side, t * arch), window(side, t, 1), 0.49f) + V(0.055f * side, 0, 0);
    }

    // Local X points outboard. U is flight time along a parcel's arc and V
    // runs aft along the chine. The vertex shader breaks up the crest.
    static Mesh breaker() {
        Mesh mesh;
        // A short wash at the chine, then overlapping, independently
        // seeded plumes with different launch angles. Red carries the seed.
        patch(mesh, V(0, 1, 1), 32, 54, [](float u, float v) {
            return V(0.52f * v + (1.84f + 0.93f * v) * u, 1.52f * u * (1 - u) - 0.07f - 0.18f * u * u,
                     3.64f * v + u * (2.5f + v));
        });
        for (int j = 0; j < 7; ++j) {
            const float seed = float(j + 1) / 7.f;
            const float start = 0.43f * float(j);
            const float reach = 1.8f + 0.38f * std::sin(15.f * seed);
            const float height = 0.68f + 0.34f * std::sin(22.f * seed);
            patch(mesh, V(seed, 1, 1), 24, 20, [=](float u, float v) {
                const float along = start + v * 1.14f;
                return V(0.14f * along + u * (reach + v * 0.7f), 4 * u * (1 - u) * height - 0.075f - 0.26f * u * u,
                         along + u * (2.f + seed + 0.67f * v));
            });
        }
        return mesh;
    }

    Cruiser() {
        hull();
        canopy();
        cockpit();
        // The entire mast group shares the hardtop mounting datum.
        auto anchor = [](Mesh& mesh) { return mesh.vertices.size(); };
        const auto a = anchor(metal), b = anchor(paint), c = anchor(fittings), d = anchor(lights);
        rig();
        auto mount = [](Mesh& mesh, std::size_t start) {
            for (auto i = start; i < mesh.vertices.size(); ++i) mesh.vertices[i].position += rigOffset;
        };
        mount(metal, a);
        mount(paint, b);
        mount(fittings, c);
        mount(lights, d);
        // Keep the finish in metres across patch seams as the hull pitches.
        for (auto& vertex : paint.vertices) {
            const auto p = vertex.position;
            vertex.uv = {p.z + 0.51f * p.x, p.y + p.x * 0.73f};
        }
        for (auto& vertex : upholstery.vertices) {
            const auto p = vertex.position;
            vertex.uv = {p.x * 2.4f + 0.6f * p.z, p.z * 1.8f - p.y * 2.3f};
        }
        for (auto& vertex : planks.vertices) {
            const auto p = vertex.position;
            vertex.uv = {p.x, p.z + p.y};
        }
    }

private:
    static constexpr V graphite{0.135f, 0.184f, 0.208f}, deep{0.028f, 0.057f, 0.077f};
    static constexpr V ink{0.008f, 0.011f, 0.014f}, smoke{0.021f, 0.035f, 0.042f};
    static constexpr V steel{0.68f, 0.72f, 0.75f}, ivory{0.82f, 0.76f, 0.59f};
    static constexpr V honey{0.64f, 0.437f, 0.24f}, teak{0.441f, 0.224f, 0.089f};
    void rail(V a, V b, float r, V color = steel) {
        tube(
            metal, color, r, 1, [&](float u) { return glm::mix(a, b, u); },
            std::abs(b.y - a.y) > 0.8f * glm::length(b - a) ? V(1, 0, 0) : V(0, 1, 0));
    }
    static float beam(float z) {
        const float bow = std::max(0.f, -z / 7.15f);
        return (2.075f - 0.0065f * z * z) * std::pow(std::max(0.001f, 1 - std::pow(bow, 2.38f)), 0.79f);
    }
    static float sheer(float z) {
        return 1.27f - 0.031f * z + 0.0058f * z * z - 0.21f * glm::smoothstep(3.f, 5.75f, z);
    }
    // A raked stem, deep V forward, broad running surface and swept transom aft.
    static V section(float z, float side, float width, float height) {
        const float rake = (1 - height) * glm::smoothstep(3.f, 7.15f, -z) * 1.17f;
        const float stern = glm::smoothstep(3.f, 5.75f, z) * (1.60f * std::max(0.f, height - 0.42f) - 0.41f);
        return {side * beam(z) * width, height * sheer(z), z + rake - stern};
    }
    static float station(float i) { return glm::mix(-7.15f, 5.75f, i / 72.f); }

    static constexpr int lightStart = 22, lightEnd = 46;
    void cabinLight(float side) {
        // A single curved opening, with more stations at the swept ends.
        // Work in the hull's own coordinates. All strips share both edges
        // with their neighbours, including the seal and the inset glass.
        // A full sixteen intervals in each end bay, then four per
        // station. Keep the existing hull vertices on both long edges.
        constexpr int bays = lightEnd - lightStart;
        constexpr int samples = 2 * 16 + (bays - 2) * 4;
        const auto bay = [](float u) {
            const float j = u * samples;
            const float t = std::min(j, samples - j);
            const float curved = t < 16.f ? t * t / 256.f : 1.f + (t - 16.f) * 0.25f;
            return j < 0.5f * samples ? curved : bays - curved;
        };
        const auto skin = [side](float z, float h, float depth) {
            V p = section(z, side, 0.889f + 0.086f * (h - 0.063f) / 0.597f, h);
            p.x -= side * depth;
            return p;
        };
        const auto pane = [&](float u, float v, float inset, float depth) {
            const float t = bay(u) / bays;
            const float z = glm::mix(station(lightStart) + inset, station(lightEnd) - inset, t);
            // A rounded ogive forward, a fuller return at the transom.
            const float fore = 1.f - glm::smoothstep(0.f, 0.33f, t);
            const float end = std::min(t * 5.f, (1.f - t) * 9.f);
            const float span = std::sqrt(std::max(0.f, 1.f - std::pow(std::max(0.f, 1.f - end), 3.f)));
            const float y = (2 * v - 1) * span * (0.111f - 0.031f * fore - inset / sheer(z));
            const float sweep = 0.026f * fore + 0.005f * glm::smoothstep(0.82f, 1.f, t);
            return skin(z, 0.42f + y + sweep * span * span, depth);
        };
        for (float edge : {0.f, 1.f}) {
            const auto first = paint.vertices.size();
            patch(paint, edge ? ivory : V(0.35f, 0.42f, 0.44f), samples, 1, [&](float u, float v) {
                // Land on the neighbouring strake's straight edges.
                const float at = lightStart + bay(u);
                const float j = std::floor(at);
                const float h = edge ? 0.66f : 0.063f;
                const V rim = glm::mix(skin(station(j), h, 0), skin(station(j + 1), h, 0), at - j);
                return glm::mix(rim, pane(u, edge, 0, 0), edge ? 1.f - v : v);
            });
            for (auto k = first; k < paint.vertices.size(); ++k) {
                auto& vertex = paint.vertices[k];
                const float z = vertex.position.z;
                const V du = skin(z + 0.01f, 0.42f, 0) - skin(z - 0.01f, 0.42f, 0);
                vertex.normal = glm::normalize(glm::cross(du, skin(z, 0.45f, 0) - skin(z, 0.39f, 0)));
            }
            patch(metal, graphite, samples, 1, [&](float u, float v) { return pane(u, edge, v * 0.009f, v * 0.006f); });
            patch(fittings, ink, samples, 1,
                  [&](float u, float v) { return pane(u, edge, 0.009f + v * 0.012f, 0.006f + v * 0.005f); });
        }
        const auto firstGlass = portlight.vertices.size();
        patch(portlight, V(0.009f, 0.019f, 0.027f), samples, 8,
              [&](float u, float v) { return pane(u, v, 0.021f, 0.011f); });
        // The two edges meet at the ends. Use the hull normal there too,
        // since a collapsed column cannot supply a transverse derivative.
        for (auto k = firstGlass; k < portlight.vertices.size(); ++k) {
            auto& vertex = portlight.vertices[k];
            const float u = vertex.uv.x;
            const V du = pane(std::min(1.f, u + 0.002f), 0.5f, 0.021f, 0.011f) -
                         pane(std::max(0.f, u - 0.002f), 0.5f, 0.021f, 0.011f);
            const float z = glm::mix(station(lightStart) + 0.021f, station(lightEnd) - 0.021f, bay(u) / bays);
            vertex.normal = glm::normalize(glm::cross(du, skin(z, 0.45f, 0) - skin(z, 0.39f, 0)));
        }
    }

    void hull() {
        struct Station {
            float w, h;
            V tint;
        };
        const std::array<Station, 14> profile{{{0, -0.56f, ink},
                                               {0.73f, -0.22f, deep},
                                               {0.84f, -0.19f, ink},
                                               {0.88f, 0.04f, ivory},
                                               {0.889f, 0.063f, V(0.35f, 0.42f, 0.44f)},
                                               // Keep the transom vertical up to the swim step. The rake starts here.
                                               {0.889f + 0.086f * (0.42f - 0.063f) / 0.597f, 0.42f, ivory},
                                               {0.975f, 0.66f, deep},
                                               {1, 0.86f, graphite},
                                               {1.003f, 0.902f, ink},
                                               {1.006f, 0.917f, steel},
                                               {1.002f, 0.933f, graphite},
                                               {0.98f, 0.992f, graphite},
                                               {0.941f, 1.f, deep},
                                               {0.90f, 0.96f, ink}}};
        constexpr float stern = 5.75f;
        for (float s : {-1.f, 1.f}) {
            for (std::size_t k = 1; k < profile.size(); ++k) {
                const auto a = profile[k - 1], b = profile[k];
                auto curve = [=](float z, float t) {
                    return section(z, s, glm::mix(a.w, b.w, t), glm::mix(a.h, b.h, t));
                };
                if (k == 5 || k == 6) {
                    // Stop both strakes exactly at the ends of the opening.
                    for (int start : {0, lightEnd}) {
                        const int count = start ? 72 - lightEnd : lightStart;
                        patch(paint, a.tint, count, 1,
                              [&](float u, float v) { return curve(station(start + u * count), v); });
                    }
                } else {
                    patch(k == 10 ? metal : paint, a.tint, 72, 1,
                          [&](float u, float v) { return curve(station(u * 72), v); });
                }
                // Close the stem, the transom below the steps, and the returns around the aft cockpit.
                patch(paint, deep, 1, 1, [&](float u, float v) {
                    auto p = curve(-7.15f, v);
                    p.x *= u + 0.0001f;
                    return p;
                });
                patch(paint, deep, 1, 1, [&](float u, float v) {
                    auto p = curve(stern, v);
                    p.x *= glm::mix(k <= 5 ? 0.f : 0.87f, 1.f, u);
                    return p;
                });
            }
            cabinLight(s);
            for (int j = 1; j <= 4; ++j) {
                const float z = 4.68f + j * 0.153f;
                const V centre = section(z, s, 0.9174f, 0.255f);
                const V out(s, -0.144f * beam(z) / sheer(z), 0.012f * z);
                const float r = 0.034f + 0.004f * j;
                bezel(metal, centre, out, r, steel, false);
                bezel(fittings, centre, out, r, ink, true);
            }
            tube(metal, steel, 0.014f, 72,
                 [&](float t) { return section(glm::mix(-5.65f, 5.69f, t), s, 0.978f, 0.66f); });
            // The narrow side deck becomes the staircase at the transom.
            patch(fittings, ivory, 64, 1, [&](float u, float v) {
                const float z = glm::mix(-7.15f, 4.25f, u);
                return V(s * beam(z) * glm::mix(0.52f + 0.14f * glm::smoothstep(-2.f, -1.34f, z), 0.935f, v),
                         sheer(z) - 0.025f, z);
            });
            patch(paint, graphite, 40, 1, [&](float u, float v) {
                const float z = glm::mix(-0.2f, stern, u);
                const V cap = section(z, s, 0.90f, 0.96f);
                return glm::mix(cap, V(s * beam(z) * 0.85f, 0.24f, z), v);
            });
            // Navigation lamp on a polished socket above the side glass.
            const V light = sidelight(s);
            roundPart(metal, light, {0.039f, 0.069f, 0.115f}, 0.036f, steel);
            roundPart(glass, light + V(0.034f * s, 0, 0), {0.044f, 0.051f, 0.086f}, 0.042f,
                      s < 0 ? V(0.51f, 0.018f, 0.01f) : V(0.015f, 0.32f, 0.104f));
            // Recessed fairlead with a bright bezel on each quarter.
            const V centre = section(5.24f, s, 0.980f, 0.667f);
            roundPart(metal, centre, {0.037f, 0.085f, 0.118f}, 0.034f, steel);
            roundPart(fittings, centre + V(s * 0.031f, 0, 0), {0.012f, 0.053f, 0.085f}, 0.011f, ink);
            // The rail bends inboard as it approaches the stem.
            const auto lifeline = [=](float z, float height) {
                return V(s * beam(z) * 0.967f, sheer(z) + height * (1 - glm::smoothstep(1.5f, 3.95f, z)), z);
            };
            for (float h : {0.29f, 0.57f})
                tube(metal, steel, h > 0.3f ? 0.018f : 0.009f, 68,
                     [&](float t) { return lifeline(glm::mix(-7.15f, 3.95f, t), h); });
            for (float z : {-7.03f, -6.32f, -5.17f, -3.88f, -2.56f, -1.16f, 0.27f, 1.68f, 2.96f})
                rail(lifeline(z, -0.02f), lifeline(z, 0.57f), 0.014f);
            for (float z : {-5.7f, 0.55f, 3.74f}) {
                const V p = lifeline(z, 0.022f);
                roundPart(metal, p - V(0, 0.021f, 0), {0.037f, 0.009f, 0.094f}, 0.008f, steel);
                for (float dz : {-0.057f, 0.057f}) rail(p + V(0, -0.018f, dz), p + V(0, 0.022f, dz), 0.018f);
                roundPart(metal, p + V(0, 0.024f, 0), {0.022f, 0.014f, 0.131f}, 0.013f, steel);
            }
        }
        patch(fittings, ivory, 56, 4, [](float u, float v) {
            const float z = glm::mix(-7.15f, -1.32f, u);
            return V((2 * v - 1) * beam(z) * 0.64f, sheer(z) - 0.055f, z);
        });
    }
    // The windshield wraps around to the side windows. The top and bottom curves
    // are also the edges of the roof and the coaming, including at the corners.
    static V windscreen(float x, float v) {
        const float q = x * x;
        const V foot(1.486f * x, 1.788f - 0.177f * q, -2.965f + 0.813f * q * q);
        const V head(1.198f * x, 2.565f - 0.234f * q, -1.063f + 0.309f * q);
        // Keep the side edge a straight generator all the way to the roof.
        return glm::mix(foot, head, v) + V(0, 0.071f, -0.064f) * (4 * v * (1 - v) * (1 - q));
    }
    static constexpr float arch = 0.742f;
    static V roof(float x, float t) {
        const float q = x * x;
        const float round = glm::smoothstep(0.94f, 1.f, t);
        const V tail((1.365f - 0.085f * round) * x, 2.497f - 0.071f * q,
                     4.703f - 0.188f * q * q - 0.063f * std::pow(q, 12.f));
        return glm::mix(windscreen(x, 1), tail, t) + V(0.055f * x, 0.141f, 0) * (4 * t * (1 - t));
    }
    static V window(float s, float t, float v) {
        // End rake fades to zero at the centre mullion.
        const V front = windscreen(s, 0), rear(s * 1.443f, 1.483f, 3.988f);
        V foot = glm::mix(front, rear, t);
        constexpr float divider = 0.41f;
        const float shift = roof(s, divider * arch).z - glm::mix(front.z, rear.z, divider);
        foot.z += shift * t * (1 - t) / (divider * (1 - divider));
        const V head = roof(s, t * arch);
        const float bulge = 4 * t * (1 - t);
        // Straight mullions. Both edges share their station at the centre post.
        return glm::mix(foot + V(0.019f * s, -0.014f, 0) * bulge,
                        head + V(0.058f * s, -0.084f, 0) * bulge - V(0, 0.319f * t * t, 0), v);
    }
    void canopy() {
        // Foredeck rises to the foot of the screen and flares over the side decks.
        const auto brow = [](float x, float t) {
            const V nose(0.614f * x, 1.772f - 0.054f * x * x, -5.474f + 0.283f * x * x * x * x);
            return glm::mix(nose, windscreen(x, 0), t) + V(x * 0.048f, 0.074f, 0) * (4 * t * (1 - t));
        };
        patch(paint, graphite, 40, 22, [&](float u, float v) { return brow(2 * u - 1, v); });
        patch(paint, graphite, 36, 1, [&](float u, float v) { return brow(2 * u - 1, 0) - V(0, 0.24f * v, 0); });
        patch(panes, smoke, 48, 20, [](float u, float v) { return windscreen(2 * u - 1, v); });
        // Open sliding hatch. The headliner ends at the same four reveals.
        const auto panel = [&](float l, float r, float a, float b) {
            for (float drop : {0.f, 0.115f})
                patch(drop == 0 ? paint : fittings, drop == 0 ? graphite : V(0.42f, 0.39f, 0.31f), 24, 16,
                      [&](float u, float v) { return roof(glm::mix(l, r, u), glm::mix(a, b, v)) - V(0, drop, 0); });
        };
        constexpr float edge = 0.773f, front = 0.043f, back = 0.398f;
        panel(-1, 1, 0, front);
        panel(-1, 1, back, 1);
        for (float s : {-1.f, 1.f}) {
            panel(s * edge, s, front, back);
            patch(fittings, ink, 16, 1,
                  [&](float u, float v) { return roof(s * edge, glm::mix(front, back, u)) - V(0, 0.116f * v, 0); });
            tube(metal, deep, 0.021f, 24, [&](float u) { return roof(s * edge, glm::mix(front, 0.613f, u)); });
        }
        for (float t : {front, back})
            patch(fittings, ink, 24, 1,
                  [&](float u, float v) { return roof((2 * u - 1) * edge, t) - V(0, 0.116f * v, 0); });
        // The trailing edge rolls over to the headliner, including the corners.
        patch(paint, graphite, 64, 14, [](float u, float v) {
            return roof(2 * u - 1, 1) + V(0, 0.0575f * (std::cos(v * pi) - 1), 0.0575f * std::sin(v * pi));
        });
        patch(glass, ink, 28, 12,
              [](float u, float v) { return roof((2 * u - 1) * 0.657f, 0.448f + v * 0.142f) + V(0, 0.012f, 0); });
        patch(fittings, ink, 40, 1, [](float u, float v) { return roof(2 * u - 1, 0) - V(0, v * 0.115f, 0); });
        for (float t : {0.f, 1.f}) tube(metal, deep, 0.035f, 44, [&](float u) { return windscreen(2 * u - 1, t); });
        for (float s : {-1.f, 1.f}) {
            patch(paint, graphite, 30, 3, [&](float u, float v) { return brow(s, u) + V(0.026f * s, -0.49f, 0) * v; });
            patch(panes, smoke, 32, 14, [&](float u, float v) { return window(s, u, v); });
            patch(paint, graphite, 32, 3,
                  [&](float u, float v) { return window(s, u, 0) + V(0.021f * s, -0.51f, 0) * v; });
            // Roll the outer skin over the window rail and continue the
            // same section round the overhang. Its lower edge is also the
            // upper boundary of the swept rear pillar.
            const auto lower = [&](float t) {
                if (t <= arch) return window(s, t / arch, 1);
                const float f = glm::smoothstep(arch, arch + 0.146f, t);
                return roof(s, t) + V(0, -glm::mix(0.319f, 0.115f, f), 0);
            };
            const auto rim = [&](float t, float v) {
                const V top = roof(s, t), base = lower(t);
                const float reach = glm::smoothstep(0.f, 0.13f, t) * (1 - glm::smoothstep(0.935f, 1.f, t));
                const float w = 0.0575f * std::sin(pi * v);
                return glm::mix(top, base, 0.5f - 0.5f * std::cos(pi * v)) +
                       V(s * w * reach, 0, w * glm::smoothstep(0.935f, 1.f, t));
            };
            for (auto span : {glm::vec2(0, arch), glm::vec2(arch, 1)}) {
                patch(paint, graphite, 48, 14, [&](float u, float v) { return rim(glm::mix(span.x, span.y, u), v); });
                patch(fittings, deep, 48, 1, [&](float u, float v) {
                    const float t = glm::mix(span.x, span.y, u);
                    return glm::mix(roof(s, t) - V(0, 0.115f, 0), lower(t), v);
                });
            }
            // One continuous return from the glazing to the aft passage.
            const auto post = [&](float u, float v) {
                const auto top = lower(arch + 0.121f * u);
                const auto foot = window(s, 1, 0) + V(-s * 0.026f, 0, 0.294f) * u;
                const V p = glm::mix(foot, top, v);
                const float c = std::sin(pi * u);
                return p + V(s * 0.033f * c, 0, -0.17f * u * std::sin(v * pi));
            };
            for (float edgeSide : {0.f, 1.f}) {
                const auto panel = [&](float u, float v) { return post(u, v) - V(s * edgeSide * 0.105f, 0, 0); };
                patch(paint, edgeSide == 0 ? graphite : deep, 16, 24, panel);
                patch(paint, graphite, 16, 8,
                      [&](float u, float v) { return panel(u, 0) + V(0, -0.589f * v, -0.079f * v * v); });
            }
            patch(paint, deep, 8, 24, [&](float u, float v) { return post(0, v) - V(s * 0.105f * u, 0, 0); });
            patch(paint, graphite, 14, 36, [&](float u, float v) {
                const float h = std::max(0.f, v * 1.5f - 0.5f), f = std::max(0.f, 1.f - v * 3);
                return post(1, h) + V(0.0525f * s * (std::cos(pi * u) - 1), -0.589f * f,
                                      0.0525f * std::sin(pi * u) - 0.079f * f * f);
            });
            patch(fittings, deep, 16, 2, [&](float u, float v) { return post(u, 1) - V(s * 0.105f * v, 0, 0); });
            patch(fittings, deep, 32, 1, [&](float u, float v) {
                const V sill = window(s, u, 0);
                return glm::mix(sill, V(sill.x - 0.098f * s, 0.853f, sill.z), v);
            });
            for (float t : {0.f, 0.41f, 1.f}) rail(window(s, t, 0), window(s, t, 1), t == 0.41f ? 0.021f : 0.03f, ink);
            tube(metal, ink, 0.021f, 32, [&](float u) { return window(s, u, 1); });
            tube(metal, steel, 0.015f, 32, [&](float u) { return window(s, u, 0) + V(0.015f * s, -0.01f, 0); });
            tube(metal, deep, 0.012f, 32, [&](float u) { return roof(s * 0.923f, u); });
        }
        // Shape the entire nest, edge piping and pillows to the taper of the foredeck.
        const auto base = paint.vertices.size(), pads = upholstery.vertices.size();
        roundPart(paint, {0, 1.803f, -4.274f}, {0.82f, 0.064f, 1.036f}, 0.061f, deep);
        for (float side : {-1.f, 1.f}) {
            roundPart(upholstery, {side * 0.39f, 1.881f, -4.274f}, {0.386f, 0.062f, 0.986f}, 0.057f, honey);
            roundPart(upholstery, {side * 0.39f, 1.958f, -3.464f}, {0.336f, 0.054f, 0.129f}, 0.052f, honey * 0.78f,
                      -0.11f);
        }
        auto taper = [](Mesh& mesh, std::size_t first) {
            for (auto i = first; i < mesh.vertices.size(); ++i) {
                auto& v = mesh.vertices[i];
                auto& p = v.position;
                const float f = 0.738f + (p.z + 5.31f) * 0.129f;
                const float zShift = p.x * 0.129f;
                p.x *= f;
                v.normal = glm::normalize(V(v.normal.x / f, v.normal.y, v.normal.z - zShift * v.normal.x / f));
                v.tangent.x = v.tangent.x * f + zShift * v.tangent.z;
            }
        };
        taper(paint, base);
        taper(upholstery, pads);
        // Recessed anchor roller and the short pulpit above the stem.
        roundPart(metal, {0, 1.736f, -6.736f}, {0.128f, 0.041f, 0.316f}, 0.036f, steel, -0.10f);
        rail({-0.072f, 1.81f, -7.f}, {0.072f, 1.81f, -7.f}, 0.044f, deep);
    }

    static constexpr float transom = 5.75f + 0.41f;
    // Teak boards separated by dark caulking. Cut a radius into the platform's corners.
    void boards(float half, float y, float a, float b, float corner, bool swim = false) {
        const int count = int(2 * half / 0.078f);
        const float pitch = 2 * half / float(count);
        for (int i = 0; i < count; ++i) {
            const float x = -half + (float(i) + 0.5f) * pitch;
            const float e = std::max(0.f, std::abs(x) - half + corner);
            const float end = b - corner + std::sqrt(std::max(0.f, corner * corner - e * e));
            const float variation = 0.93f + 0.10f * std::sin(float(i) * 43.f) + 0.058f * std::cos(float(i) * 3.3f);
            const float start = swim && std::abs(x) + 0.5f * pitch > 1.55f ? transom : a;
            solid(planks, {x, y, (start + end) * 0.5f}, {pitch * 0.46f, 0.009f, (end - start) * 0.5f},
                  teak * variation);
        }
    }

    void cockpit() {
        // Stepped transom, with the swim platform running out past the tumblehome.
        // Narrow polished reveal around a radiused, caulked platform.
        const auto corner = [](float x) {
            const float edge = std::max(0.f, std::abs(x) - 1.38f);
            return platformEnd - 0.297f + std::sqrt(std::max(0.0001f, 0.414f * 0.414f - edge * edge));
        };
        for (int i = 0; i < 3; ++i) {
            const float width = 1.784f - 0.018f * float(i), h = platformHeight - 0.058f + 0.021f * float(i);
            const auto surface = [&](float u, float v) {
                const float x = (u * 2 - 1) * width;
                return V(x, h, glm::mix(transom, corner(x) - 0.023f * float(i), v));
            };
            Mesh& finish = i == 1 ? metal : fittings;
            const V color = i == 0 ? ivory : i == 1 ? steel : ink;
            patch(finish, color, 100, 1, surface);
            const V drop(0, i == 0 ? 0.104f : 0.021f, 0);
            if (i == 0) patch(finish, deep, 100, 1, [&](float u, float v) { return surface(u, v) - drop; });
            patch(finish, color, 1, 1, [&](float u, float v) { return surface(u, 0) - v * drop; });
            patch(finish, color, 100, 1, [&](float u, float v) { return surface(u, 1) - v * drop; });
            for (float side : {0.f, 1.f})
                patch(finish, color, 1, 1, [&](float u, float v) { return surface(side, u) - v * drop; });
        }
        // Only the central tongue runs forward between the two transom returns.
        constexpr float step = 5.72f;
        solid(fittings, {0, platformHeight - 0.036f, (step + transom) * 0.5f}, {1.55f, 0.020f, (transom - step) * 0.5f},
              ink);
        boards(1.679f, platformHeight - 0.009f, step, platformEnd, 0.295f, true);
        // A continuous margin plank covers the cut ends. Follow it with a
        // narrow caulk seam and the rounded stainless nosing.
        const auto margin = [](float u, float v) {
            const float a = glm::clamp((u - 0.5f) * 5.f, -1.f, 1.f);
            const float turn = (u - 0.5f - a * 0.2f) / 0.3f * pi * 0.5f;
            const float radius = 0.297f + 0.067f * v;
            return V(a * 1.38f + radius * std::sin(turn), platformHeight + 0.002f,
                     platformEnd - 0.297f + radius * std::cos(turn));
        };
        patch(planks, teak * 1.24f, 100, 1, [&](float u, float v) { return margin(u, 1 - v); });
        tube(fittings, ink, 0.005f, 100, [&](float u) { return margin(u, 0); });
        tube(metal, steel, 0.013f, 100, [&](float u) { return margin(u, 1) - V(0, 0.013f, 0); });
        for (float x : {-0.91f, 0.f, 0.91f})
            solid(metal, {x, platformHeight - 0.012f, platformEnd + 0.064f}, {0.113f, 0.012f, 0.025f}, steel);
        tube(metal, steel, 0.014f, 18, [&](float u) {
            const float rise = glm::smoothstep(0.f, 0.22f, std::min(u, 1.f - u));
            return V(0.294f * (u - 0.5f), platformHeight - 0.082f + 0.029f * rise,
                     platformEnd + 0.048f + 0.088f * rise);
        });
        // Recessed boarding ladder hatch with twin hinges and a flush pull.
        for (float s : {-1.f, 1.f}) {
            solid(fittings, {1.19f + s * 0.228f, platformHeight + 0.001f, 6.10f}, {0.006f, 0.002f, 0.435f}, ink);
            solid(fittings, {1.19f, platformHeight + 0.001f, 6.10f + s * 0.435f}, {0.234f, 0.002f, 0.006f}, ink);
            solid(metal, {1.19f + s * 0.151f, platformHeight + 0.006f, 5.666f}, {0.038f, 0.005f, 0.032f}, steel);
        }
        roundPart(metal, {1.19f, platformHeight + 0.004f, 6.438f}, {0.066f, 0.008f, 0.03f}, 0.006f, steel);
        solid(fittings, {1.19f, platformHeight + 0.013f, 6.438f}, {0.05f, 0.002f, 0.015f}, ink);
        // Keep the side passages open to the bathing steps.
        for (int j = 0; j < 3; ++j) {
            const float y = 0.614f + 0.14f * float(j), end = 5.74f - 0.419f * float(j);
            const float half = 1.595f + 0.045f * float(j);
            solid(fittings, {0, y - 0.125f, (end - 1.42f) * 0.5f}, {half, 0.125f, (end + 1.42f) * 0.5f}, ink);
            boards(half - 0.018f, y + 0.003f, j == 2 ? -1.40f : end - 0.421f, end - 0.012f, 0.018f);
            for (float s : {-1.f, 1.f})
                solid(lights, {s * 1.286f, y - 0.051f, end + 0.005f}, {0.208f, 0.009f, 0.008f}, ivory);
        }
        // Sculpted central garage and aft-facing daybed, overhanging a recessed kick.
        roundPart(paint, {0, 0.795f, 4.68f}, {0.922f, 0.315f, 1.104f}, 0.152f, deep);
        roundPart(fittings, {0, 0.706f, 5.78f}, {0.712f, 0.098f, 0.019f}, 0.015f, ink);
        // A louvred intake within the transom recess, below the grab rail.
        for (int i = 0; i < 4; ++i)
            solid(metal, {0, 0.657f + 0.036f * float(i), 5.806f}, {0.665f, 0.005f, 0.014f}, graphite);
        rail({-0.42f, 0.879f, 5.861f}, {0.42f, 0.879f, 5.861f}, 0.018f);
        for (float s : {-1.f, 1.f}) {
            const V speaker(s * 0.675f, 0.895f, 5.785f);
            bezel(metal, speaker, {0, 0, 1}, 0.083f, steel, false);
            bezel(fittings, speaker, {0, 0, 1}, 0.083f, ink, true);
            for (float dx : {-0.049f, 0.049f})
                rail(speaker + V(-dx, -0.049f, 0.01f), speaker + V(dx, 0.049f, 0.01f), 0.006f);
            rail({0.398f * s, 0.879f, 5.861f}, {0.398f * s, 0.879f, 5.78f}, 0.016f);
            roundPart(metal, {0.63f * s, 1.058f, 5.88f}, {0.18f, 0.039f, 0.013f}, 0.012f, steel);
        }
        roundPart(paint, {0, 1.094f, 4.84f}, {0.99f, 0.141f, 1.038f}, 0.126f, graphite);
        roundPart(metal, {0, 1.105f, 5.879f}, {0.26f, 0.045f, 0.014f}, 0.01f, ink);
        solid(metal, {0, 1.117f, 5.896f}, {0.18f, 0.012f, 0.009f}, steel);
        for (int j = -1; j <= 1; ++j) {
            const float x = 0.638f * float(j);
            roundPart(upholstery, {x, 1.267f, 4.802f}, {0.317f, 0.083f, 1.03f}, 0.079f, deep);
            roundPart(upholstery, {x, 1.335f, 5.682f}, {0.316f, 0.047f, 0.153f}, 0.044f, honey);
            // The edge piping follows the three separate pads.
            for (float s : {-1.f, 1.f})
                rail({x + s * 0.314f, 1.287f, 3.966f}, {x + s * 0.314f, 1.287f, 5.747f}, 0.005f, ivory);
        }
        roundPart(upholstery, {0, 1.506f, 3.938f}, {0.966f, 0.225f, 0.125f}, 0.103f, deep, -0.12f);
        for (float side : {-1.f, 1.f}) {
            roundPart(upholstery, {side * 0.625f, 1.555f, 4.069f}, {0.234f, 0.224f, 0.083f}, 0.082f, graphite, -0.26f);
            // A single coaming springs from the gunwale and sweeps down
            // to the platform. Rounded shoulders continue through the bend.
            const auto coaming = [&](float t, float u) {
                const float z = glm::mix(3.54f, 6.174f, t);
                const float rise = glm::smoothstep(3.54f, 4.35f, z);
                const float fall = glm::smoothstep(4.75f, 6.45f, z);
                const float crown = glm::mix(sheer(z) - 0.084f, 1.358f, rise) - 0.844f * fall;
                const float sole = glm::mix(0.85f, platformHeight - 0.014f, glm::smoothstep(4.34f, 5.73f, z));
                const float h = (crown - sole) * 0.5f;
                const float w = 0.105f + 0.032f * std::sin(pi * t);
                const float r = std::min(h * 0.86f, 0.051f);
                const float angle = u * 2 * pi;
                const float x = std::cos(angle), y = std::sin(angle);
                // Tuck the foot under the rub rail and clear the fairlead below.
                const float offset = glm::mix(1.768f, 1.614f, glm::smoothstep(4.14f, 6.20f, z)) -
                                     0.056f * glm::smoothstep(0.f, 0.12f, -y);
                return V(side * (offset + x * r + (w - r) * glm::clamp(x * 6.f, -1.f, 1.f)),
                         sole + h + y * r + (h - r) * glm::clamp(y * 6.f, -1.f, 1.f), z);
            };
            patch(paint, graphite, 64, 48, coaming);
            for (float end : {0.f, 1.f})
                patch(paint, deep, 48, 1,
                      [&](float u, float v) { return glm::mix(coaming(end, u), coaming(end, u + 0.5f), v * 0.5f); });
            // Recessed rail returns into the shoulder at both ends.
            tube(metal, steel, 0.023f, 36, [&](float u) {
                return coaming(0.32f + 0.442f * u, 0.25f) +
                       V(-0.035f * side, 0.111f * std::pow(std::max(0.f, std::sin(pi * u)), 0.56f) - 0.025f, 0);
            });
            rail({side * 1.485f, 0.68f, 5.385f}, {side * 1.564f, 1.018f, 5.07f}, 0.021f);
            solid(metal, {side * 1.604f, 0.924f, 5.132f}, {0.046f, 0.101f, 0.02f}, steel);
        }
        // Keep furniture inside the side passage.
        const auto upholsteryStart = upholstery.vertices.size(), paintStart = paint.vertices.size(),
                   trimStart = fittings.vertices.size(), metalStart = metal.vertices.size();
        helm();
        chair(0.65f);
        chair(-0.807f);
        roundPart(paint, {-1.14f, 1.15f, 2.26f}, {0.38f, 0.254f, 1.088f}, 0.097f, deep);
        for (int i = -1; i <= 1; ++i) {
            float z = 2.26f + 0.72f * float(i);
            roundPart(upholstery, {-1.14f, 1.45f, z}, {0.384f, 0.105f, 0.355f}, 0.075f, honey * 0.75f);
            roundPart(upholstery, {-1.425f, 1.69f, z}, {0.104f, 0.253f, 0.355f}, 0.081f, honey * 0.64f);
        }
        roundPart(fittings, {0.99f, 1.242f, 2.082f}, {0.587f, 0.377f, 0.83f}, 0.061f, deep);
        roundPart(fittings, {0.99f, 1.647f, 2.08f}, {0.609f, 0.048f, 0.842f}, 0.043f, deep);
        auto inset = [](Mesh& m, std::size_t start) {
            for (auto i = start; i < m.vertices.size(); ++i) {
                auto& p = m.vertices[i].position;
                if (std::abs(p.x) > 1.21f) p.x = std::copysign(1.21f + (std::abs(p.x) - 1.21f) * 0.59f, p.x);
            }
        };
        inset(paint, paintStart);
        inset(fittings, trimStart);
        inset(upholstery, upholsteryStart);
        inset(metal, metalStart);
        for (float s : {-1.f, 1.f}) {
            rail({1.575f * s, 0.77f, 5.123f}, {1.64f * s, 1.065f, 4.88f}, 0.024f);
            solid(lights, {0.63f * s, 1.058f, 5.88f}, {0.161f, 0.024f, 0.015f}, ivory);
            solid(lights, {1.44f * s, 0.83f, 4.913f}, {0.129f, 0.018f, 0.012f}, ivory);
        }
    }
    // Make the wheel, boss and column in one inclined frame. +Z points aft,
    // towards the driver. The top of the rim leans forward under the instruments.
    void wheel() {
        const V axis = wheelAxis(), x(1, 0, 0), up = glm::cross(axis, x);

        const auto radial = [&](float a) { return std::cos(a) * x + std::sin(a) * up; };
        const auto point = [&](float t, float radius, float depth) {
            return hub + axis * depth + radial(2 * pi * t) * radius;
        };
        tube(fittings, ink, 0.022f, 64, [&](float t) { return point(t, 0.212f, 0); }, axis);
        tube(upholstery, honey, 0.0026f, 64, [&](float t) { return point(t, 0.194f, 0.013f); }, axis);
        tube(metal, steel, 0.003f, 64, [&](float t) { return point(t, 0.215f, -0.021f); }, axis);
        // Turned steering column, bezel and recessed centre cap.
        auto lathe = [&](Mesh& dst, V tint, float z0, float r0, float z1, float r1) {
            patch(dst, tint, 40, 1,
                  [&](float u, float v) { return point(u, glm::mix(r0, r1, v), glm::mix(z0, z1, v)); });
        };
        lathe(fittings, ink, -0.62f, 0.092f, -0.17f, 0.072f);
        lathe(metal, steel, -0.17f, 0.073f, -0.16f, 0.073f);
        lathe(fittings, deep, -0.16f, 0.073f, -0.048f, 0.05f);
        lathe(metal, steel, -0.048f, 0.052f, 0.028f, 0.064f);
        lathe(metal, steel, 0.028f, 0.064f, 0.032f, 0.05f);
        lathe(fittings, ink, 0.032f, 0.05f, 0.037f, 0.f);
        for (float angle : {0.12f, pi - 0.12f, 1.5f * pi}) {
            // Dished cast spokes, widening into the leather grips.
            patch(spokes, steel, 10, 16, [&](float u, float v) {
                const V side = radial(angle + pi / 2);
                return hub + radial(angle) * (0.046f + u * 0.164f) +
                       axis * (0.012f - 0.023f * std::sin(pi * u) - 0.011f * u + 0.009f * std::sin(2 * pi * v)) +
                       side * ((0.018f + 0.045f * (u - 0.4f) * (u - 0.4f)) * std::cos(2 * pi * v));
            });
            tube(
                spokes, ink, 0.026f, 12, [&](float t) { return hub + 0.211f * radial(angle + 0.43f * (t - 0.5f)); },
                axis);
        }
    }

    void helm() {
        // A rolled brow above an inclined instrument face, recessed at the knees.
        constexpr float tilt = dashTilt;
        const V axis(0, -std::sin(tilt), std::cos(tilt)), up(0, axis.z, -axis.y);
        auto fascia = [&](float x, float y, float z) { return V(x, 1.816f, -0.676f) + y * up + z * axis; };
        const auto sweep = [](float x) { return 0.145f * glm::smoothstep(0.93f, 1.54f, std::abs(x)); };
        const std::array<glm::vec2, 10> outline{{{0.87f, -0.92f},
                                                 {1.19f, -0.91f},
                                                 {1.32f, -0.76f},
                                                 {1.41f, -0.533f},
                                                 {1.512f, -0.55f},
                                                 {1.985f, -0.762f},
                                                 {2.002f, -0.692f},
                                                 {2.036f, -0.735f},
                                                 {2.025f, -1.023f},
                                                 {1.76f, -1.56f}}};
        auto station = [&](glm::vec2 yz, float x) { return V(x, yz.x, yz.y + sweep(x)); };
        for (size_t i = 1; i < outline.size(); ++i) {
            patch(fittings,
                  i == 3   ? graphite
                  : i == 4 ? teak
                           : ink,
                  32, 1, [&](float u, float v) {
                      return station(glm::mix(outline[i - 1], outline[i], v), 3.12f * (u - 0.5f));
                  });
            for (float x : {-1.56f, 1.56f})
                patch(fittings, deep, 1, 1, [&](float u, float v) {
                    return glm::mix(station(glm::mix(outline[i - 1], outline[i], v), x), V(x, 1.61f, -0.96f), u);
                });
        }
        tube(metal, steel, 0.011f, 32, [&](float t) { return station(outline[3], (t - 0.5f) * 3.12f); });
        tube(upholstery, honey, 0.004f, 32, [&](float t) { return station(outline[7], (t - 0.5f) * 3.12f); });
        // Matched gauge clusters. Tick marks and pointers sit above the blue-black dial faces.
        for (float x : {0.32f, 0.915f}) {
            roundPart(metal, fascia(x, 0, 0.008f), {0.286f, 0.162f, 0.029f}, 0.025f, graphite, tilt);
            roundPart(fittings, fascia(x, 0, 0.032f), {0.277f, 0.155f, 0.018f}, 0.017f, ink, tilt);
            roundPart(glass, fascia(x, 0, 0.05f), {0.255f, 0.136f, 0.006f}, 0.006f, smoke, tilt);
            for (float shift : {-0.121f, 0.121f}) {
                const auto mark = [&](float t, float r) {
                    float a = pi * (1.24f - 1.48f * t);
                    return fascia(x + shift + r * std::cos(a), r * std::sin(a), 0.059f);
                };
                tube(metal, steel, 0.005f, 36, [&](float t) { return mark(t, 0.104f); }, axis);
                for (int i = 0; i <= 24; ++i) {
                    const float t = float(i) / 24.f;
                    tube(
                        instruments, ivory, i % 4 == 0 ? 0.003f : 0.0014f, 1,
                        [&](float u) { return mark(t, 0.096f - u * (i % 4 == 0 ? 0.017f : 0.009f)); }, axis);
                }
                roundPart(metal, fascia(x + shift, 0, 0.062f), V(0.011f), 0.01f, steel, tilt);
            }
            for (int i = -3; i <= 3; ++i) {
                const float key = x + 0.071f * float(i);
                roundPart(fittings, fascia(key, -0.231f, 0.024f), {0.029f, 0.041f, 0.026f}, 0.008f, deep, tilt);
                if (i % 2 == 0)
                    roundPart(instruments, fascia(key, -0.213f, 0.051f), {0.012f, 0.003f, 0.002f}, 0.002f, ivory, tilt);
            }
        }
        rail({-1.28f, 1.69f, -0.43f}, {-0.37f, 1.69f, -0.43f}, 0.022f);
        for (float x : {-1.28f, -0.37f}) rail({x, 1.69f, -0.43f}, {x, 1.69f, -0.67f}, 0.019f);
        // One needle mesh, instanced in each dial's own frame.
        patch(needle, ivory, 1, 1,
              [](float u, float v) { return V(0.078f * u, (2 * v - 1) * (0.0048f - 0.003f * u), 0); });
        wheel();
        roundPart(paint, {1.336f, 1.284f, -0.074f}, {0.181f, 0.386f, 0.48f}, 0.119f, deep);
        for (float x : {1.282f, 1.384f}) {
            roundPart(metal, {x, 1.663f, -0.11f}, {0.049f, 0.036f, 0.168f}, 0.033f, steel);
            rail({x, 1.68f, -0.12f}, {x, 1.84f, -0.174f}, 0.018f);
            roundPart(fittings, {x, 1.84f, -0.174f}, {0.049f, 0.036f, 0.068f}, 0.032f, ink, -0.24f);
        }
    }

    void chair(float x) {
        roundPart(metal, {x, 0.935f, 0.57f}, {0.292f, 0.038f, 0.313f}, 0.036f, graphite);
        rail({x, 0.94f, 0.57f}, {x, 1.31f, 0.57f}, 0.104f);
        roundPart(paint, {x, 1.312f, 0.57f}, {0.386f, 0.079f, 0.322f}, 0.077f, deep);
        // Continuous curved shell, pulled in at the waist and rolled around both shoulders.
        auto back = [&](float u, float v, float depth) {
            const float a = 2 * u - 1;
            const float w = 0.382f + 0.042f * std::cos(v * 2 * pi) - 0.125f * glm::smoothstep(0.73f, 1.f, v);
            return V(x + a * w, 1.32f + v * (0.856f - 0.085f * a * a),
                     0.819f + v * 0.176f - a * a * (0.209f - 0.072f * v) + depth);
        };
        for (float d : {0.f, 0.08f})
            patch(d == 0 ? fittings : paint, d == 0 ? honey : deep, 24, 18,
                  [&](float u, float v) { return back(u, v, d); });
        for (float s : {0.f, 1.f}) {
            patch(fittings, deep, 24, 1, [&](float u, float v) { return back(u, s, 0.08f * v); });
            patch(fittings, deep, 1, 18, [&](float u, float v) { return back(s, v, 0.08f * u); });
            tube(upholstery, ivory, 0.006f, 24, [&](float u) { return back(s, u, 0.024f); }, V(0, 0, 1));
            const float side = 2 * s - 1;
            roundPart(upholstery, {x + 0.318f * side, 1.688f, 0.689f}, {0.085f, 0.279f, 0.101f}, 0.084f, honey, 0.172f);
            roundPart(upholstery, {x + 0.337f * side, 1.443f, 0.435f}, {0.067f, 0.092f, 0.311f}, 0.065f, honey);
            rail(back(0.16f + 0.68f * s, 0.61f, 0.072f), {x + side * 0.246f, 1.818f, 1.081f}, 0.015f);
        }
        rail({x - 0.246f, 1.818f, 1.081f}, {x + 0.246f, 1.818f, 1.081f}, 0.019f);
        for (int i = 0; i < 6; ++i) {
            const float t = float(i) * 0.093f;
            roundPart(upholstery, {x, 1.425f, 0.19f + t}, {0.278f, 0.069f, 0.049f}, 0.034f, honey * 0.79f);
            roundPart(upholstery, {x, 1.48f + t, 0.779f + t * 0.19f}, {0.249f, 0.05f, 0.077f}, 0.032f, honey * 0.79f,
                      0.186f);
        }
        roundPart(upholstery, {x, 2.067f, 0.887f}, {0.247f, 0.108f, 0.102f}, 0.092f, honey, 0.145f);
    }

    void rig() {
        // Raked stainless arch with a rounded crown, navigation light and scanner.
        const auto base = V(0, 2.85f, 2.69f);
        for (float s : {-1.f, 1.f}) {
            const V elbow = base + V(0.182f * s, 0.44f, 0.35f);
            rail(base + V(0.182f * s, 0, 0), elbow, 0.024f);
            rail(elbow, elbow + V(0, 0.54f, 0), 0.024f);
            roundPart(metal, {s * 1.078f, 2.81f, 2.76f}, {0.068f, 0.085f, 0.068f}, 0.049f, deep);
            rail({s * 1.078f, 2.858f, 2.76f}, {s * 1.131f, 4.625f, 2.842f}, 0.0105f, deep);
            roundPart(metal, {s * 1.115f, 2.678f, 3.353f}, {0.131f, 0.064f, 0.101f}, 0.052f, ink);
            solid(lights, {s * 1.115f, 2.678f, 3.46f}, {0.10f, 0.021f, 0.012f}, ivory);
        }
        tube(
            metal, steel, 0.024f, 18,
            [&](float u) { return base + V(0.182f * std::cos(pi * u), 0.98f + 0.182f * std::sin(pi * u), 0.35f); },
            V(0, 0, 1));
        rail({-0.182f, 3.71f, 3.04f}, {0.182f, 3.71f, 3.04f}, 0.018f);
        // A 0.85 m swept radius clears the fixed mast a metre aft.
        roundPart(paint, {0, 2.921f, 2}, {0.328f, 0.068f, 0.342f}, 0.061f, deep);
        // Sealed drive housing with a gasket, tapered shoulder and bearing collar.
        auto ring = [&](V centre, float h, float a, float b, V color) {
            patch(fittings, color, 48, 1, [&](float u, float v) {
                const float r = glm::mix(a, b, v);
                return centre + V(r * std::cos(2 * pi * u), h * v, r * std::sin(2 * pi * u));
            });
        };
        ring({0, 2.966f, 2}, 0.058f, 0.274f, 0.29f, ivory);
        ring({0, 3.024f, 2}, 0.012f, 0.29f, 0.29f, deep);
        ring({0, 3.036f, 2}, 0.101f, 0.29f, 0.23f, ivory);
        ring({0, 3.137f, 2}, 0.046f, 0.23f, 0.15f, ivory);
        ring({0, 3.183f, 2}, 0.011f, 0.15f, 0.11f, graphite);
        rail({0, 3.14f, 2}, {0, 3.298f, 2}, 0.115f, deep);
        roundPart(scanner, {0, -0.083f, 0}, {0.184f, 0.04f, 0.118f}, 0.036f, graphite);
        roundPart(scanner, {0, 0, 0}, {0.831f, 0.066f, 0.107f}, 0.055f, ivory);
        for (float s : {-1.f, 1.f}) {
            roundPart(scanner, {s * 0.813f, 0, 0}, {0.029f, 0.062f, 0.101f}, 0.025f, graphite);
            roundPart(scanner, {0, -0.014f, s * 0.106f}, {0.779f, 0.005f, 0.003f}, 0.002f, deep);
            roundPart(metal, {s * 0.24f, 2.983f, 2.21f}, {0.025f, 0.014f, 0.025f}, 0.011f, steel);
            roundPart(metal, {s * 1.078f, 2.89f, 2.76f}, {0.044f, 0.052f, 0.044f}, 0.017f, steel);
            rail({0.52f * s, 2.78f, 2.84f}, {0.52f * s, 2.914f, 2.84f}, 0.025f);
            roundPart(metal, {s * 0.52f, 2.914f, 2.85f}, V(0.039f), 0.038f, steel);
            rail({0.52f * s, 2.914f, 2.85f}, {0.52f * s, 2.961f, 2.56f}, 0.038f);
            roundPart(metal, {0.52f * s, 2.961f, 2.56f}, {0.074f, 0.074f, 0.052f}, 0.047f, steel);
        }
        rail({0, 3.71f, 3.04f}, {0, 3.878f, 3.04f}, 0.041f);
        ring({0, 3.80f, 3.04f}, 0.03f, 0.072f, 0.072f, deep);
        ring({0, 3.83f, 3.04f}, 0.091f, 0.064f, 0.061f, ivory);
        ring({0, 3.921f, 3.04f}, 0.016f, 0.069f, 0.001f, graphite);
    }
};
} // namespace demo
