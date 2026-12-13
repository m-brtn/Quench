#pragma once

#include "BoatBuilder.h"

namespace demo {

// Anchored boats, bow toward -Z. Each type is uploaded once. Finish codes in
// vertex alpha let the navigation lenses and the wheelhouse share the hull draw.
struct HarbourBoat : private BoatBuilder {
    enum Type { Pilot, Angler, Yacht };
    Mesh mesh, panes, trim;
    const Type type;
    const float half, beam, freeboard;
    struct UnderwaterLamp {
        V position, direction;
        bool stern;
    };
    static constexpr int washCount = 12;
    static const std::array<UnderwaterLamp, washCount>& underwaterLamps();
    static constexpr V sternLamp() { return {0, 5.86f, 15.88f}; }
    static constexpr V downlight(float side) { return {side * 1.502f, 4.038f, 13.14f}; }
    static constexpr V deckLamp(Type type) { return type == Pilot ? V(0, 2.56f, 0.26f) : V(0, 2.37f, 0.99f); }
    explicit HarbourBoat(Type kind)
        : type(kind), half(kind == Yacht   ? 20.f
                           : kind == Pilot ? 4.65f
                                           : 4.29f),
          beam(kind == Yacht   ? 4.16f
               : kind == Pilot ? 1.57f
                               : 1.39f),
          freeboard(kind == Yacht   ? 2.89f
                    : kind == Pilot ? 1.13f
                                    : 0.937f) {
        if (type != Yacht) hull();
        if (type == Yacht)
            yacht();
        else if (type == Pilot)
            pilot();
        else
            angler();
        for (Mesh* part : {&mesh, &trim})
            for (auto& v : part->vertices)
                if (v.color.a == workCode)
                    continue;
                else if (v.color.a == reedCode)
                    v.uv = {v.position.z + v.position.x, v.position.y};
                else if (v.color.a > 0.75f || v.color.a == liningCode)
                    v.uv = {v.position.z, v.position.x};
                else if (v.color.a == bulkheadCode)
                    v.uv = {v.position.z, v.position.y};
                else if (v.color.a < 0.25f || v.color.a > 0.5f)
                    v.uv = {v.position.z + 0.46f * v.position.x, v.position.y + 0.37f * v.position.x};
    }

private:
    static constexpr V white{0.855f, 0.837f, 0.766f}, rail{0.514f, 0.559f, 0.574f}, rubber{0.017f, 0.021f, 0.024f},
        red{0.346f, 0.051f, 0.034f}, sea{0.049f, 0.472f, 0.485f}, teak{0.382f, 0.216f, 0.108f},
        smoke{0.022f, 0.056f, 0.075f}, up{0, 1, 0}, across{1, 0, 0}, aft{0, 0, 1};
    enum Finish {
        Paint,
        Steel,
        Glass,
        Cabin,
        Canvas,
        Lens,
        Deck,
        Pool,
        Topsides,
        Lining,
        Tread,
        Joinery,
        SunDeck,
        Bulkhead,
        FlutedOak,
        Quartz,
        WorkPaint
    };
    static constexpr float workCode = 0.016f, liningCode = 0.59f, bulkheadCode = 0.09375f, reedCode = 0.802f;
    // Keep fine fittings shared by both yachts and independently culled. Switch
    // destinations only between finished batches, so vertex codes stay local.
    template <class Make>
    void closeDetail(Make make) {
        std::swap(mesh, trim);
        next = mesh.vertices.size();
        make();
        std::swap(mesh, trim);
        next = mesh.vertices.size();
    }
    std::size_t next = 0;
    void finish(Finish f) {
        // Split the paint interval so only the exterior picks up wave caustics.
        // The lining shares canvas shading, treads and joinery share teak.
        float code = (float(f) + 0.5f) / 8.f;
        if (f == Topsides) code = 0.f;
        if (f == WorkPaint) code = workCode;
        if (f == Lining) code = liningCode;
        if (f == SunDeck) code = 0.78f;
        if (f == FlutedOak) code = reedCode;
        if (f == Quartz) code = 0.045f;
        if (f == Bulkhead) code = bulkheadCode;
        if (f == Tread) code = 0.84f;
        if (f == Joinery) code = 0.86f;
        while (next < mesh.vertices.size()) mesh.vertices[next++].color.a = code;
    }
    void block(V at, V extent, V c, Finish f = Paint, float r = 0.f) {
        if (r > 0)
            roundPart(mesh, at, extent, r, c);
        else
            solid(mesh, at, extent, c);
        finish(f);
    }
    void bar(V a, V b, float r, V c = rail, Finish f = Steel) {
        tube(mesh, c, r, 1, [=](float t) { return glm::mix(a, b, t); }, std::abs(a.y - b.y) > 0.01f ? across : up);
        finish(f);
    }
    void globe(V p, V size, V c, Finish f = Paint) {
        patch(mesh, c, 16, 9, [=](float u, float v) {
            const float a = -u * 2 * pi, b = (v - 0.5f) * pi;
            return p + size * V(std::cos(a) * std::cos(b), std::sin(b), std::sin(a) * std::cos(b));
        });
        finish(f);
    }
    void cable(V p, V q, int count, float h, float r) {
        for (int i = 0; i <= count; ++i) {
            const V a = glm::mix(p, q, float(i) / count);
            bar(a, a + up * h, r);
        }
        for (float t : {0.49f, 1.f}) bar(p + up * h * t, q + up * h * t, r);
    }

    // t runs from the stem to the transom. The rake increases below the chine.
    V station(float t, float side, float width, float y) const {
        const float bow = 1 - t, flare = bow * bow * bow * bow;
        const float shape = (1.f - std::pow(bow, 4.8f)) * (1.f - 0.152f * std::pow(t, 9.f));
        const float sheer = type == Pilot ? 0.17f * (1 - glm::smoothstep(0.496f, 0.693f, t)) : 0.f;
        const float depth = std::max(0.f, 1.f - y);
        return {side * beam * shape * width,
                freeboard * (y + (0.273f * flare + sheer + 0.035f * t * t) * glm::smoothstep(0.07f, 0.96f, y)),
                half * (2 * t - 1 + 0.184f * depth * flare - (type == Pilot ? 0.047f : 0.014f) * t * depth)};
    }
    // Turn the last half metre around the quarters. Keep both end tangents,
    // including the rake of the stern, on every strake and on the cap rail.
    V edge(float t, float s, float w, float y) const {
        constexpr float turn = 0.94f;
        if (type != Pilot || t <= turn) return station(t, s, w, y);
        const V a = station(turn, s, w, y), end = station(1, s, w, y);
        const V b = a + 29.f * (station(turn + 0.001f, s, w, y) - a);
        const float inset = (y == 1.f && w == 0.88f) ? 0.149f : y == 0.68f ? 0.185f : 0.f;
        const V c = end * V(0.942f, 1, 1) - aft * inset, d = end * V(0.733f, 1, 1) - aft * inset;
        const float u = (t - turn) / (1 - turn), v = 1 - u;
        return v * v * v * a + 3 * v * u * (v * b + u * c) + u * u * u * d;
    }
    void pilotPorts(float s);
    void throughHull(V centre, V out, float r) {
        bezel(mesh, centre, out, r, rail, false);
        finish(Steel);
        bezel(mesh, centre, out, r, rubber, true);
        finish(Glass);
    }
    void hull() {
        const V paint = type == Pilot ? red : sea;
        struct Cut {
            float w, h;
            V c;
        };
        const Cut hull[] = {{0, -0.62f, rubber},
                            {0.81f, -0.16f, rubber},
                            {0.864f, 0.019f, type == Pilot ? V(0.076f, 0.157f, 0.29f) : smoke},
                            {0.889f, 0.065f, paint * 0.77f},
                            {type == Pilot ? 0.916f : 0.932f, 0.23f, paint},
                            {0.919f, 0.26f, paint},
                            {0.988f, 0.886f, paint},
                            {1, 0.934f, rubber},
                            {1, 0.976f, white},
                            {0.991f, 1.f, white},
                            {0.88f, 1.f, white},
                            {0.856f, 0.68f, type == Pilot ? V(0.168f, 0.189f, 0.181f) : teak},
                            {0, 0.68f, teak}};
        const float r = 0.018f;
        for (float s : {-1.f, 1.f}) {
            for (int j = 1; j < int(std::size(hull)); ++j) {
                const auto a = hull[j - 1], b = hull[j];
                const auto profile = [&](float t, float v) {
                    // The well begins under the hatch. Terminate its lining
                    // before the stem where the outside panels converge.
                    if (j >= 11) t = glm::mix(0.321f, 1.f, t);
                    return glm::mix(edge(t, s, a.w, a.h), edge(t, s, b.w, b.h), v);
                };
                // Concentrate stations at the turn. Match the well and cap there.
                const bool work = type == Pilot;
                const float start = j >= 11 ? 0.321f : 0.f;
                const auto runAt = [&](float u) {
                    if (!work) return u;
                    const float turn = (0.94f - start) / (1.f - start);
                    return u < 0.8f ? u * 1.25f * turn : glm::mix(turn, 1.f, (u - 0.8f) * 5.f);
                };
                patch(mesh, a.c, work ? 80 : 48, 1,
                      [&](float u, float v) { return profile(runAt(s < 0 ? u : 1 - u), v); });
                const auto stern = mesh.vertices.size();
                if (j <= (work ? 11 : 9))
                    patch(mesh, a.c, 1, 1, [&](float u, float v) {
                        const V p = profile(1, v);
                        return V(p.x * (s > 0 ? u : 1 - u), p.y, p.z);
                    });
                if (type == Pilot && j >= 4 && j <= 7) {
                    // Local metres along each side and onto the stern. Preserve the side
                    // at the stem where port and starboard share a position.
                    for (auto k = next; k < mesh.vertices.size(); ++k) {
                        auto& v = mesh.vertices[k];
                        const float run = k < stern
                                              ? v.position.z
                                              : v.position.z + std::abs(profile(1, v.uv.y).x) - std::abs(v.position.x);
                        v.uv = {s * (8.f + run), v.position.y};
                    }
                    finish(WorkPaint);
                } else
                    finish(j >= 12 ? (work ? Canvas : Deck) : j <= 7 ? Topsides : Paint);
            }
            patch(mesh, white, 1, 1, [&](float u, float v) {
                V p = glm::mix(edge(0.321f, s, 0.856f, 0.68f), edge(0.335f, s, 0.885f, 0.994f), v);
                p.x *= u;
                return p;
            });
            finish(Paint);
            const auto drain = [&](float t, float h, float radius) {
                const V p = glm::mix(edge(t, s, 0.919f, 0.26f), edge(t, s, 0.988f, 0.886f), (h - 0.26f) / 0.626f);
                const V along = edge(t + 0.001f, s, 0.95f, h) - edge(t - 0.001f, s, 0.95f, h);
                const V out =
                    s * glm::normalize(glm::cross(edge(t, s, 0.988f, 0.886f) - edge(t, s, 0.919f, 0.26f), along));
                if (type == Pilot) {
                    bezel(mesh, p + out * 0.002f, out, radius, V(0.162f, 0.142f, 0.118f), false);
                    finish(Steel);
                    bezel(mesh, p + out * 0.002f, out, radius, V(0.005f), true);
                    finish(Canvas);
                } else
                    throughHull(p + out * 0.002f, out, radius);
            };
            if (type == Pilot) pilotPorts(s);
            for (int j = 0; j < 3; ++j)
                drain(0.829f + j * 0.019f, type == Pilot ? 0.39f : 0.54f, type == Pilot ? 0.033f : 0.041f);
            const float stop = type == Pilot ? 0.36f : 0.32f;
            const int posts = 5;
            const float h = type == Pilot ? 0.56f : 0.28f;
            for (int j = 0; j <= posts; ++j) {
                const V a = edge(0.02f + (stop - 0.02f) * j / posts, s, 0.939f, 0.99f);
                bar(a - 0.021f * up, a + 0.019f * up, 0.048f);
                bar(a, a + h * up, r);
            }
            for (float dh : {0.49f, 1.f}) {
                tube(mesh, rail, r, 40,
                     [&](float t) { return edge(0.02f + (stop - 0.02f) * t, s, 0.939f, 0.99f) + up * h * dh; });
                finish(Steel);
            }
            if (type == Angler) {
                patch(mesh, white, 38, 1, [&](float u, float v) {
                    const float t = 0.024f + u * 0.952f;
                    const float sweep = 0.47f * glm::smoothstep(0.213f, 0.48f, t);
                    const float y =
                        0.71f - sweep + v * (0.065f + 0.315f * std::sin(t * pi) * glm::smoothstep(0.14f, 0.41f, t));
                    return edge(t, s, 0.928f + 0.11f * (y - 0.26f), y);
                });
                finish(Paint);
                patch(mesh, sea, 36, 1, [&](float u, float v) {
                    const float t = 0.135f + u * 0.453f;
                    const float y = 0.678f - 0.338f * glm::smoothstep(0.295f, 0.52f, t) + 0.114f * std::sin(pi * u) * v;
                    return edge(t, s, 0.935f + 0.11f * (y - 0.26f), y);
                });
                finish(Paint);
            }
            for (float t : {0.27f, 0.78f}) {
                const V p = edge(t, s, 0.942f, 1.f);
                bar(p, p + up * 0.067f, 0.03f);
                bar(p + up * 0.067f - aft * 0.12f, p + up * 0.067f + aft * 0.12f, 0.022f);
            }
        }
        // A foredeck hatch, windlass and stem roller.
        for (float s : {-1.f, 1.f}) {
            patch(mesh, white, 18, 1, [&](float u, float v) {
                const V a = edge(u * 0.335f, s, 0.885f, 0.994f);
                return V(a.x * v, a.y, a.z);
            });
            finish(Paint);
        }
        const V nose = edge(0.172f, 0, 0, 1.02f);
        block(nose, {0.38f, 0.054f, 0.287f}, rubber, Glass, 0.043f);
        block(nose + up * 0.045f, {0.35f, 0.027f, 0.25f}, smoke, Glass, 0.024f);
        bar(edge(0.033f, -1, 0.83f, 1.034f), edge(0.033f, 1, 0.83f, 1.034f), r * 2);
        // Cap the inside of the transom.
        if (type == Angler)
            block({0, 0.873f * freeboard, half - 0.113f}, {beam * 0.747f, 0.156f * freeboard, 0.057f}, white);
    }

    // Horizontal sections have a long elliptical stem and a much tighter
    // radius at the transom. The fillets turn onto both faces of each deck.
    struct Plan {
        float w, front, back, nose, tail;
        V rim(float t, float y, float inset = 0) const {
            const float mid = (front + back) * 0.5f;
            // Flat topsides between the ends. Parameterize by perimeter
            // quarters so that a long straight side never starves the corners.
            const float f = t * 8.f;
            const int j = std::min(7, int(f));
            const float u = f - j;
            const float r = w - inset;
            const float a0 = u * 0.5f * pi;
            switch (j) {
            case 0: return {r, y, glm::mix(mid, back - tail, u)};
            case 1: return {r * std::cos(a0), y, back - tail + (tail - inset) * std::sin(a0)};
            case 2: return {-r * std::sin(a0), y, back - tail + (tail - inset) * std::cos(a0)};
            case 3: return {-r, y, glm::mix(back - tail, mid, u)};
            case 4: return {-r, y, glm::mix(mid, front + nose, u)};
            case 5: return {-r * std::cos(a0), y, front + nose - (nose - inset) * std::sin(a0)};
            case 6: return {r * std::sin(a0), y, front + nose - (nose - inset) * std::cos(a0)};
            default: return {r, y, glm::mix(front + nose, mid, u)};
            }
        }
    };
    void slab(Plan plan, float bottom, float top, V tint, Finish f = Paint) {
        const float r = std::min(0.117f, (top - bottom) * 0.33f);
        patch(mesh, tint, 6, 56, [&](float u, float v) {
            const float a = std::clamp((u - 0.5f) * 1.5f, -0.5f, 0.5f) * pi;
            const float q = glm::smoothstep(0.3334f, 0.6666f, u);
            return plan.rim(v, glm::mix(bottom + r, top - r, q) + r * std::sin(a), r * (1 - std::cos(a)));
        });
        for (float sign : {-1.f, 1.f}) {
            const auto first = mesh.vertices.size();
            patch(mesh, tint, 1, 56, [&](float u, float v) {
                const float y = sign > 0 ? top : bottom;
                return glm::mix(V(0, y, (plan.back + plan.front) * 0.5f), plan.rim(sign > 0 ? 1 - v : v, y, r), u);
            });
            for (auto i = first; i < mesh.vertices.size(); ++i) mesh.vertices[i].normal = sign * up;
        }
        finish(f);
    }

    // Rounded inset windows, with an outer gasket, a narrow extrusion and
    // the glass behind the lip. Each corner has its own point on the skin.
    template <class Surface>
    void pane(Surface at, V out, float radius) {
        const float w = glm::length(at(1, 0) - at(0, 0)), h = glm::length(at(0, 1) - at(0, 0));
        // Include both tangency points of every corner.
        const auto uv = [&](float t, float inset) {
            const float k = t >= 1.f ? 0.f : t * 20;
            const int j = std::min(3, int(k) / 5);
            const float theta = (j + std::min(1.f, (k - 5 * j) * 0.25f)) * 0.25f;
            const float a = theta * 2 * pi;
            const auto c =
                glm::vec2(j == 1 || j == 2 ? radius / w : 1 - radius / w, j >= 2 ? radius / h : 1 - radius / h);
            return c + glm::vec2(std::cos(a) / w, std::sin(a) / h) * (radius - inset);
        };
        const float scale = std::min(radius * 0.77f, 0.047f);
        auto rim = [&](float t, float inset, float depth) {
            auto p = uv(t, inset * scale);
            return at(p.x, p.y) + out * (depth * scale + 0.006f);
        };
        for (int j = 0; j < 3; ++j) {
            constexpr float cut[] = {0, 0.41f, 0.67f, 1.f}, rise[] = {0, 0.64f, 0.69f, 0.21f};
            patch(mesh, j == 1 ? rail : rubber, 20, 1, [&](float u, float v) {
                return glm::mix(rim(u, cut[j], rise[j]), rim(u, cut[j + 1], rise[j + 1]), v);
            });
            finish(j == 1 ? Steel : Canvas);
        }
        patch(panes, smoke, 20, 1, [&](float u, float v) {
            const auto p = glm::mix(uv(u, scale), glm::vec2(0.5f), v);
            return at(p.x, p.y) + out * (0.006f + 0.21f * scale);
        });
    }

    void instruments(V p) {
        block(p, {0.374f, 0.143f, 0.042f}, rubber, Paint, 0.026f);
        block(p + V(-0.144f, 0, 0.046f), {0.174f, 0.108f, 0.008f}, V(0.024f, 0.146f, 0.195f), Glass);
        for (float x : {0.138f, 0.273f}) {
            const V q = p + V(x, 0.032f, 0.051f);
            tube(
                mesh, rail, 0.009f, 16,
                [&](float t) { return q + V(std::cos(t * 2 * pi), std::sin(t * 2 * pi), 0) * 0.056f; }, aft);
            finish(Steel);
            bar(q, q + V(0.029f, 0.031f, 0), 0.005f, white);
        }
        const V centre = p + V(0, -0.125f, 0.249f);
        const auto rim = [&](float t) {
            float a = t * 2 * pi;
            return centre + 0.174f * V(std::cos(a), std::sin(a), -0.35f * std::sin(a));
        };
        tube(mesh, rubber, 0.018f, 24, rim, aft);
        finish(Canvas);
        bar(p - up * 0.133f, centre, 0.033f);
        for (int i = 0; i < 3; ++i) bar(centre, rim(i / 3.f + 0.083f), 0.01f);
        globe(centre, V(0.041f), rail, Steel);
        bar(p + V(0.438f, -0.14f, 0), p + V(0.438f, 0.082f, 0.108f), 0.013f);
        globe(p + V(0.438f, 0.082f, 0.108f), V(0.034f), rubber);
    }
    void pilotHouse() {
        // Broad paired windscreens, a sliding side sash and an off-centre
        // door. The side panels narrow at the front to clear the bow flare.
        const auto point = [](float side, float t, float v) {
            const float z = glm::mix(-1.88f + v * 0.682f, 1.67f - v * 0.072f, t);
            return V(side * (1.128f - 0.076f * v + 0.096f * t), 0.94f + 1.94f * v, z);
        };
        const auto front = [&](float x, float v) { return point(x, 0, v); };
        const auto rear = [&](float x, float v) { return point(x, 1, v); };
        // A wall has a real opening. Continue the painted reveal to the
        // rounded gasket at the four corners without filling the aperture.
        const auto wall = [&](auto surface, float l, float r, float b, float h) {
            const auto part = [&](float x, float y, float end, float top) {
                patch(mesh, white, 2, 1,
                      [&](float u, float v) { return surface(glm::mix(x, end, u), glm::mix(y, top, v)); });
            };
            part(0, 0, 1, b);
            part(0, h, 1, 1);
            part(0, b, l, h);
            part(r, b, 1, h);
            finish(Paint);
        };
        for (float s : {-1.f, 1.f}) {
            // Roll the two forward pillars into the windscreen surround.
            const auto flank = [&](float u, float v) { return point(s, 0.033f + 0.967f * u, v); };
            const auto face = [&](float u, float v) { return front(s * 0.907f * u, v); };
            patch(mesh, white, 10, 3, [&](float t, float v) {
                const float a = 0.5f * pi * t;
                const V corner = point(s, 0, v);
                return corner + (flank(0, v) - corner) * (1 - std::cos(a)) + (face(1, v) - corner) * (1 - std::sin(a));
            });
            finish(Paint);
            wall(flank, 0.024f, 0.906f, 0.418f, 0.86f);
            wall(face, 0.062f, 0.976f, 0.401f, 0.872f);
            const V out = glm::normalize(V(s, 0.046f, -0.031f));
            const auto side = [&](float u, float v) {
                return point(s, glm::mix(0.048f, 0.917f, u), 0.408f + 0.463f * v);
            };
            pane(side, out, 0.133f);
            bar(side(0.601f, 0) + out * 0.026f, side(0.582f, 1) + out * 0.026f, 0.024f, rubber, Canvas);
            bar(side(0.62f, 0) + out * 0.026f, side(0.601f, 1) + out * 0.026f, 0.012f);
            const auto screen = [&](float u, float v) { return front(s * (0.044f + u * 0.854f), 0.393f + v * 0.488f); };
            pane(screen, glm::normalize(V(0, 0.352f, -1)), 0.081f);
            bar(screen(0.18f, 0.01f) - aft * 0.065f, screen(0.71f, 0.39f) - aft * 0.065f, 0.014f, rubber);
            bar(screen(0.53f, 0.21f) - aft * 0.072f, screen(0.88f, 0.56f) - aft * 0.072f, 0.017f, rubber);
            bar(flank(0, 0.344f), flank(1, 0.344f), 0.023f, rubber, Canvas);
            bar(flank(0, 0.344f) + out * 0.02f, flank(1, 0.344f) + out * 0.02f, 0.011f);
            for (float u : {0.13f, 0.84f}) {
                const V base = flank(u, 0.897f);
                bar(base, base + out * 0.079f, 0.021f);
            }
            bar(flank(0.13f, 0.897f) + out * 0.079f, flank(0.84f, 0.897f) + out * 0.079f, 0.017f);
        }
        wall([&](float u, float v) { return rear(-1.f + 0.824f * u, v); }, 0.156f, 0.877f, 0.448f, 0.834f);
        patch(mesh, white, 1, 1, [&](float u, float v) { return rear(0.663f + 0.337f * u, v); });
        finish(Paint);
        pane([&](float u, float v) { return rear(-0.88f + 0.614f * u, 0.439f + 0.403f * v); }, aft, 0.064f);
        const V door(0.344f, 1.827f, 1.686f);
        wall([&](float u, float v) { return door + V(-0.56f + 1.052f * u, -0.91f + 1.921f * v, 0.081f); }, 0.211f,
             0.854f, 0.501f, 0.856f);
        for (float x : {-0.541f, 0.465f}) bar(door + V(x, -0.91f, 0.088f), door + V(x, 0.991f, 0.088f), 0.025f, rubber);
        pane([&](float u, float v) { return door + V(-0.351f + 0.702f * u, 0.041f + 0.708f * v, 0.096f); }, aft,
             0.081f);
        block({0, 1.432f, -1.194f}, {1.039f, 0.394f, 0.318f}, white, Paint, 0.071f);
        block({0, 1.845f, -1.188f}, {1.062f, 0.063f, 0.369f}, rubber, Canvas, 0.058f);
        for (float s : {-1.f, 1.f}) {
            V foot(s * 0.536f, 1.021f, -0.159f);
            bar(foot, foot + up * 0.448f, 0.081f);
            block(foot + up * 0.479f, {0.337f, 0.097f, 0.304f}, teak, Canvas, 0.093f);
            block(foot + V(0, 0.751f, 0.273f), {0.337f, 0.295f, 0.095f}, teak, Canvas, 0.089f);
            block(foot + V(0, 1.071f, 0.279f), {0.219f, 0.095f, 0.084f}, white, Canvas, 0.071f);
            block({s * 0.544f, 1.598f, 1.281f}, {0.431f, 0.158f, 0.226f}, smoke, Canvas, 0.097f);
        }
        instruments({0.509f, 1.782f, -0.809f});
        bar(door + V(0.331f, -0.126f, 0.131f), door + V(0.209f, -0.126f, 0.131f), 0.022f);
        for (int j = 0; j < 5; ++j) block(door + V(0, -0.53f + j * 0.055f, 0.095f), {0.239f, 0.012f, 0.018f}, rubber);
        slab({1.284f, -1.558f, 1.984f, 0.316f, 0.234f}, 2.852f, 2.957f, white);
        slab({1.293f, -1.57f, 1.993f, 0.328f, 0.244f}, 2.922f, 2.947f, rubber, Canvas);
        slab({1.26f, -1.54f, 1.966f, 0.305f, 0.224f}, 2.952f, 2.991f, white);
    }

    void navigation(V p, float width, float height) {
        for (float s : {-1.f, 1.f}) {
            const V socket = p + across * (s * width);
            block(socket, {0.071f, 0.049f, 0.113f}, rubber);
            globe(socket + across * (0.059f * s), {0.042f, 0.041f, 0.064f},
                  s < 0 ? V(1, 0.016f, 0.007f) : V(0.012f, 1, 0.29f), Lens);
        }
        bar(p, p + up * height, 0.025f);
        globe(p + up * height, V(0.071f), white, Lens);
    }
    void pilot() {
        pilotHouse();
        block({0, 0.904f, 0}, {1.102f, 0.174f, 1.66f}, white);
        pilotBridge();
        inboard();
        for (float s : {-1.f, 1.f}) {
            const auto toe = [&](float u) { return edge(0.724f + u * 0.276f, s, 0.94f, 1.f); };
            for (float u : {0.f, 0.405f, 0.785f, 1.f}) {
                const V p = toe(u);
                bar(p - up * 0.014f, p + up * 0.028f, 0.049f);
                bar(p, p + up * 0.436f, 0.017f);
            }
            for (float height : {0.215f, 0.436f}) {
                tube(mesh, rail, 0.018f, 48, [&](float t) { return toe(t) + up * height; });
                finish(Steel);
                bar(toe(1) + up * height, toe(1) * V(0, 1, 1) + up * height, 0.018f);
            }
            // Grab rails return to the deck on both sides of the ladder.
            bar({s * 1.042f, 3.012f, 1.841f}, {s * 1.042f, 3.661f, 1.833f}, 0.021f);
            bar({s * 1.042f, 3.661f, 1.833f}, {s * 0.981f, 3.666f, 1.536f}, 0.021f);
        }
        for (float x : {-0.86f, -0.439f}) bar({x, 0.83f, 1.934f}, {x, 3.47f, 1.721f}, 0.024f);
        for (int i = 0; i < 10; ++i) {
            const V p(-0.86f, 1.03f + 0.25f * i, 1.92f - 0.02f * i);
            bar(p, p + across * 0.421f, 0.016f);
        }
        navigation({0, 4.55f, 0.83f}, 1.148f, 0.47f);
    }
    void angler() {
        // Open centre console under a broad hardtop on four separate legs.
        block({0, 1.04f, -0.305f}, {0.729f, 0.417f, 0.581f}, white, Paint, 0.118f);
        block({0, 1.451f, -0.292f}, {0.735f, 0.059f, 0.603f}, rubber, Canvas, 0.055f);
        for (float s : {-1.f, 1.f}) {
            const auto glass = [&](float u, float v) {
                return V(s * (0.012f + 0.696f * u), 1.481f + v * 0.68f, -0.83f + 0.23f * v);
            };
            pane(glass, glm::normalize(V(0, 0.338f, -1)), 0.052f);
            bar(glass(1, 0), glass(1, 1), 0.032f, rubber);
            bar(glass(0, 1), glass(1, 1), 0.028f, rubber);
            bar({s * 0.803f, 0.686f, -1.093f}, {s * 0.788f, 2.528f, -0.637f}, 0.049f, rubber);
            bar({s * 0.804f, 1.52f, -0.892f}, {s * 0.814f, 2.498f, 0.207f}, 0.031f, rail);
            bar({s * 0.794f, 2.47f, -0.63f}, {s * 0.951f, 2.47f, 1.299f}, 0.037f, rubber);
            block({s * 0.327f, 1.307f, 0.282f}, {0.264f, 0.113f, 0.033f}, smoke, Glass, 0.028f);
            block({s * 0.478f, 1.21f, 1.871f}, {0.395f, 0.231f, 0.074f}, white, Canvas, 0.069f);
            for (float z : {-1.52f, 1.85f, 2.46f}) bar({s * 1.193f, 0.942f, z}, {s * 1.201f, 1.042f, z}, 0.028f);
        }
        instruments({0.214f, 1.338f, 0.327f});
        block({0, 0.883f, -1.26f}, {0.617f, 0.194f, 0.372f}, white, Paint, 0.096f);
        block({0, 1.114f, -1.26f}, {0.623f, 0.071f, 0.375f}, teak, Canvas, 0.064f);
        for (float s : {-1.f, 1.f}) {
            patch(panes, smoke, 1, 1, [&](float u, float v) {
                return V(s * 0.712f, 1.492f + 0.666f * v, -0.827f + 0.23f * v + u * (0.662f - 0.266f * v));
            });
            bar({s * 0.72f, 1.494f, -0.163f}, {s * 0.72f, 2.16f, -0.201f}, 0.027f, rubber);
            bar({s * 0.72f, 2.16f, -0.201f}, {s * 0.72f, 2.16f, -0.61f}, 0.027f, rubber);
            bar({s * 0.765f, 1.07f, -0.481f}, {s * 0.765f, 1.308f, -0.481f}, 0.021f);
            block({s * 0.729f, 1.128f, -0.18f}, {0.016f, 0.203f, 0.179f}, rail, Steel);
            for (int j = 0; j < 5; ++j)
                block({s * 0.751f, 1.008f + 0.059f * j, -0.181f}, {0.012f, 0.011f, 0.127f}, rubber);
        }
        slab({1.14f, -1.039f, 1.513f, 0.47f, 0.25f}, 2.447f, 2.55f, white);
        slab({1.14f, -1.048f, 1.518f, 0.48f, 0.25f}, 2.535f, 2.636f, sea);
        for (float s : {-1.f, 1.f}) {
            bar({s * 0.869f, 0.688f, 1.81f}, {s * 0.951f, 2.54f, 1.291f}, 0.042f, rubber);
            bar({s * 0.89f, 2.64f, 0.64f}, {s * 1.123f, 4.39f, 1.08f}, 0.016f, rubber);
            block({s * 0.48f, 1.03f, 1.611f}, {0.395f, 0.106f, 0.317f}, teak, Canvas, 0.092f);
            for (float z : {1.41f, 1.84f}) bar({s * 0.51f, 0.62f, z}, {s * 0.51f, 1.02f, z}, 0.038f);
            block({s * 1.081f, 0.96f, 2.842f}, {0.09f, 0.067f, 0.897f}, white);
        }
        for (float x : {-0.625f, 0.f, 0.625f}) {
            block({x, 0.583f, 4.42f}, {0.14f, 0.29f, 0.238f}, rubber);
            block({x, 0.907f, 4.801f}, {0.273f, 0.395f, 0.384f}, rubber, Paint, 0.167f);
            block({x, 1.194f, 4.82f}, {0.266f, 0.022f, 0.331f}, rail, Steel, 0.016f);
            for (int i = 0; i < 4; ++i) block({x, 1.011f + i * 0.031f, 5.183f}, {0.126f, 0.009f, 0.008f}, rail, Steel);
            block({x, 0.821f, 5.189f}, {0.187f, 0.021f, 0.012f}, sea);
            block({x, 0.302f, 4.737f}, {0.213f, 0.023f, 0.239f}, rubber);
            globe({x, -0.291f, 4.784f}, {0.103f, 0.089f, 0.27f}, rubber);
            block({x, 0.026f, 4.733f}, {0.096f, 0.524f, 0.155f}, rubber, Paint, 0.061f);
        }
        navigation({0, 2.557f, -0.44f}, 1.082f, 0.43f);
    }
    void pilotBridge();
    void inboard();
    void yacht();
    void transom();
    void salon();
    void bridge();
    void terraces();
    void loungeBar();
    void terraceSteps();
    void upholstered(V centre, V half, float radius, V cloth);
    void wicker(V base, V back, bool daybed);
    void pillow(V centre, V back, V colour, float roll, float tilt, float seed, float seat);
    void refreshmentTray(V centre);
    void foredeck();
    void dining(V centre, float width, float depth, bool chairs);
};
} // namespace demo
