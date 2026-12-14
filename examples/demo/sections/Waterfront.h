#pragma once

// Coastal lots, in metres. The channel runs east-west. South-facing houses
// open onto the water, with a service road along their north boundary.
#include "BalconyGarden.h"
#include "StreetPlan.h"
#include "TreeClearance.h"
#include <glm/ext/matrix_transform.hpp>

namespace demo::island {
constexpr float grade = StreetPlan::grade;
inline float axisAt(float z) { return 0.225f * z + 17.f * std::sin(z * 0.018f); }
inline float setback(float x) { return -117.f + 5.2f * std::sin(x * 0.087f) + 2.5f * std::sin(x * 0.21f); }
inline bool waterfront(float x) { return (x >= -102 && x <= 3) || (x >= 30 && x <= 90); }
inline bool town(P p) {
    if (p.y >= 88.f) return p.y < 1120.f && std::abs(p.x - axisAt(p.y)) < 110.f;
    return std::abs(p.x) < 104.f && p.y > (waterfront(p.x) ? -128.f : -86.f);
}

struct Waterfront {
    MeshData plaster, paving, siding;
    MeshData poles, walls, glass, pools, rooms, glazing, diffusers, vines;
    Random rng{98512u};
    int homes = 0;
    struct Planting {
        P at;
        float h, scale;
        bool palm;
    };
    std::vector<Planting> gardens;
    std::vector<Obstacle> obstacles;
    std::vector<P> beds, palmWells;
    std::vector<V> vergeTufts;
    std::vector<std::pair<P, P>> borders;
    std::vector<V> stones;
    static constexpr int quaySteps = 24;
    using Rim = std::array<V, quaySteps + 1>;
    std::vector<Rim> revetments;
    std::vector<P> berths;
    V floatAt{};
    static constexpr V cream{0.65f, 0.597f, 0.48f}, trim{0.78f, 0.785f, 0.732f};
    static constexpr V dark{0.035f, 0.043f, 0.046f}, panes{0.019f, 0.042f, 0.056f};
    static constexpr V wood{0.214f, 0.149f, 0.097f}, concrete{0.36f, 0.344f, 0.31f};
    static constexpr V tile{0.32f, 0.123f, 0.066f};
    const MeshData cube = boxMesh(V(1));
    void part(MeshData& mesh, V p, V half, V tint, float yaw = 0.f, float tilt = 0.f) {
        const auto first = std::uint32_t(mesh.vertices.size());
        const glm::mat3 rot(glm::rotate(glm::rotate(glm::mat4(1), yaw, up), tilt, V(0, 0, 1)));
        for (auto v : cube.vertices) {
            const float shade = v.position.y < 0 && &mesh != &glass ? 0.68f : 1.f;
            v.position = p + rot * (v.position * half);
            v.normal = rot * v.normal;
            v.color = glm::vec4(tint * shade, &mesh == &glass && half.y < 0.5f ? 0.f : 1.f);
            mesh.vertices.push_back(v);
        }
        for (auto idx : cube.indices) mesh.indices.push_back(first + idx);
    }
    // Opaque surface tags in vertex alpha, decoded by masonry() in sand.hlsl.
    // 0 and 4 are reserved for the street and turf. 8 is the default plaster.
    enum class Finish {
        Timber = 1,
        StandingSeam = 2,
        Siding = 3,
        Canvas = 5,
        TideWall = 6,
        Fitting = 7,
        Shake = 9,
        Mulch = 10,
        Sidewalk = 11,
        CastIron = 12,
        Verge = 13,
        WildGrass = 14,
        FlakedEnamel = 15,
        Yard = 16,
        Drive = 17,
        RenderedWall = 18,
        Mural = 19,
        CoffeeBar = 20,
        SignTube = 21,
        CastStone = 22,
        Flagstone = 23,
        Joinery = 24,
        CastMetal = 25,
        EndGrain = 26,
        BankRoad = 27,
        Avenue = 28,
        Intersection = 29,
        MetalPanel = 30,
        Plain = 8
    };
    void finish(std::size_t start, Finish coating) {
        for (auto k = start; k < walls.vertices.size(); ++k) walls.vertices[k].color.a = float(coating) / 8.f;
    }
    // V follows each piece of timber along its length, even on a return
    // or a sloping handrail. Offset the cut across the scan per piece.
    void board(V p, V half, V tint, float yaw = 0, float tilt = 0) {
        const auto first = siding.vertices.size();
        part(siding, p, half, tint, yaw, tilt);
        const glm::mat3 rot(glm::rotate(glm::rotate(glm::mat4(1), yaw, up), tilt, V(0, 0, 1)));
        const V axis = rot * (half.y > std::max(half.x, half.z) ? up : half.x > half.z ? V(1, 0, 0) : V(0, 0, 1));
        const P start{std::sin(p.x * 4.32f + p.y * 8.83f + p.z), std::sin(p.z * 3.13f + p.x)};
        for (auto i = first; i < siding.vertices.size(); ++i) {
            auto& v = siding.vertices[i];
            const bool end = std::abs(glm::dot(v.normal, axis)) > 0.5f;
            const V right =
                end ? rot * (half.x > std::max(half.y, half.z) ? up : V(1, 0, 0)) : glm::cross(v.normal, axis);
            const V local = v.position - p;
            v.uv = P(glm::dot(local, right), glm::dot(local, glm::cross(right, v.normal))) + (end ? P(0) : start);
            v.tangent = glm::vec4(right, 1);
            v.color.a = float(end ? Finish::EndGrain : Finish::Joinery) / 8.f;
        }
    }
    void box(V p, V half, V tint, Finish coating = Finish::Plain) {
        if (coating == Finish::Joinery) return board(p, half, tint);
        // Lay the scans in metres before turning the whole plot. Each
        // face has a tangent along its own horizontal grain.
        if (coating == Finish::RenderedWall || coating == Finish::CastStone || coating == Finish::Flagstone ||
            coating == Finish::Siding) {
            auto& target = coating == Finish::Flagstone ? paving : (coating == Finish::Siding) ? siding : plaster;
            const auto first = target.vertices.size();
            part(target, p, half, tint);
            for (auto k = first; k < target.vertices.size(); ++k) {
                auto& v = target.vertices[k];
                V right = std::abs(v.normal.y) > 0.5f ? V(1, 0, 0) : across(v.normal);
                const V down = glm::cross(right, v.normal);
                v.uv = {glm::dot(v.position, right), glm::dot(v.position, down)};
                v.tangent = glm::vec4(right, 1.f);
                v.color.a = float(coating) / 8.f;
            }
            return;
        }
        const auto first = walls.vertices.size();
        part(walls, p, half, tint);
        if (coating != Finish::Plain) finish(first, coating);
    }
    void beam(V a, V b, float radius, V tint, Finish coating) {
        const V v = b - a;
        const float span = glm::length(v);
        if (coating == Finish::Joinery)
            return board((a + b) * 0.5f, {span * 0.5f + 0.002f, radius, radius}, tint, -std::atan2(v.z, v.x),
                         std::asin(glm::clamp(v.y / span, -1.f, 1.f)));
        const auto first = walls.vertices.size();
        part(walls, (a + b) * 0.5f, {span * 0.5f + 0.002f, radius, radius}, tint, -std::atan2(v.z, v.x),
             std::asin(glm::clamp(v.y / span, -1.f, 1.f)));
        finish(first, coating);
    }
    void face(V a, V b, V c, V tint) {
        auto n = glm::normalize(glm::cross(b - a, c - a));
        if (n.y < 0) {
            std::swap(b, c);
            n = -n;
        }
        const auto first = std::uint32_t(walls.vertices.size());
        for (V p : {a, b, c}) walls.vertices.push_back({p, n, {}, glm::vec4(tint, 1)});
        walls.indices.insert(walls.indices.end(), {first, first + 1, first + 2});
    }
    void hip(V p, float w, float d, V tint, bool shakes = false, float apron = 0.f) {
        const float h = d * rng.uniform(0.26f, 0.44f);
        // Reserve the sloping roof in terraces, allowing fronds above the eaves.
        for (int i = 0; i < 4; ++i)
            obstacles.push_back({p + up * ((i + 0.5f) * h / 4), {w, h * 0.125f + 0.17f, d * (1 - i * 0.25f)}});
        const float ridge = std::max(w - 0.72f * d, 0.52f);
        board(p, {w, 0.103f, d}, cream);
        p.y += 0.1f;
        const auto roofStart = walls.vertices.size();
        const V a = p + V(-ridge, h, 0), b = p + V(ridge, h, 0);
        for (float s : {-1.f, 1.f}) {
            const V l = p + V(-w, 0, s * d), r = p + V(w, 0, s * d);
            face(l, r, a, tint);
            face(r, b, a, tint);
            face(p + V(w * s, 0, -d), p + V(w * s, 0, d), p + V(ridge * s, h, 0), tint * 0.92f);
        }
        const bool metal = tint.b > tint.r;
        if (shakes || !metal)
            finish(roofStart, Finish::Shake);
        else if (metal)
            finish(roofStart, Finish::StandingSeam);
        if (p.z < -88.f) {
            for (float end : {-1.f, 1.f})
                for (float side : {-1.f, 1.f})
                    beam(p + V(w * end, 0, side * d), p + V(end * ridge, h, 0), 0.059f, tint * 1.17f, Finish::Fitting);
            const V stack = p + V(-0.49f * ridge, h * 0.54f, -0.46f * d);
            box(stack, {0.22f, 0.089f, 0.24f}, dark, Finish::Fitting);
            box(stack + up * 0.24f, {0.114f, 0.27f, 0.121f}, concrete, Finish::Fitting);
            box(stack + up * 0.54f, {0.184f, 0.054f, 0.163f}, trim, Finish::Fitting);
        }
        if (p.z < -39.f) {
            for (float side : {-1.f, 1.f}) {
                box(p + V(0, -0.01f, side * d), {w + 0.04f, 0.072f, 0.061f}, dark);
                for (float end : {-1.f, 1.f}) {
                    // Return from the eave to the outside of the porch
                    // column. Run to grade even on a three-storey house.
                    const float inset = side < 0 && apron > 0 ? 1.23f : 0.78f;
                    const V spout = p + V(end * (w - 0.54f), 0, side * d);
                    const V knee = spout + V(0, -0.43f, -side * inset);
                    const V toe{knee.x, grade + 0.18f, knee.z};
                    beam(spout, knee, 0.047f, concrete, Finish::Fitting);
                    beam(knee, toe, 0.047f, concrete, Finish::Fitting);
                    beam(toe, toe + V(0, -0.117f, side * 0.215f), 0.047f, concrete, Finish::Fitting);
                    for (float h = 0.49f; h < knee.y - toe.y; h += 2.76f)
                        box(toe + up * h, {0.063f, 0.022f, 0.06f}, dark, Finish::Fitting);
                }
            }
        }
        box(p + V(0, h, 0), {ridge, 0.068f, 0.1f}, tint * 0.8f);
    }
    // Split runs at capped newels. A return shares the corner post with the front.
    void rail(V p, float half, bool side = false) {
        const V run = side ? V(0, 0, 1) : V(1, 0, 0);
        const auto span = [&](float x, float y, float length, float h, float depth, V paint) {
            board(p + run * x + up * y, side ? V(depth, h, length) : V(length, h, depth), paint);
        };
        const int bays = std::max(1, int(std::round(half * 2 / 2.21f)));
        const float pitch = 2 * half / bays;
        for (int i = 0; i <= bays; ++i) {
            const float x = -half + pitch * i;
            if (i || !side) {
                const V post = p + run * x;
                board(post + up * 0.516f, {0.054f, 0.531f, 0.054f}, trim);
                board(post + up * 0.066f, {0.069f, 0.071f, 0.069f}, cream);
                board(post + up * 0.144f, {0.073f, 0.012f, 0.073f}, trim);
                board(post + up * 1.042f, {0.064f, 0.018f, 0.064f}, cream);
                board(post + up * 1.069f, {0.077f, 0.014f, 0.077f}, trim);
            }
            if (i == bays) break;
            const float mid = x + 0.5f * pitch, len = 0.5f * pitch - 0.053f;
            span(mid, 0.135f, len, 0.036f, 0.032f, trim * 0.85f);
            span(mid, 0.933f, len, 0.038f, 0.037f, trim * 0.89f);
            span(mid, 0.974f, len, 0.011f, 0.047f, cream);
            span(mid, 0.993f, len, 0.014f, 0.058f, trim);
            const int gaps = std::max(2, int(std::ceil(len * 2 / 0.152f)));
            for (int j = 1; j < gaps; ++j) {
                const float along = mid + len * (2.f * j / gaps - 1);
                span(along, 0.533f, 0.021f, 0.364f, 0.019f, trim * (0.92f + 0.056f * std::sin(along * 37)));
            }
        }
    }
    // A projecting porch gable meets the main hip in two valleys.
    // The ridge dies into the slope above a pair of tall timber posts.
    void porchGable(V eave, V roof, V paint) {
        const V front = eave + V(0, 0, -2.16f), peak = front + up * 1.14f;
        const V ridge = peak + V(0, 0, 6.65f);
        const V sill = front + V(0, 0, 0.22f);
        const V left = sill - V(2.46f, 0, 0), right = sill + V(2.46f, 0, 0);
        const auto start = walls.vertices.size();
        face(right, left, sill + up * 1.14f, paint * 0.83f);
        finish(start, Finish::Siding);
        for (float side : {-1.f, 1.f}) {
            const V end = front + V(side * 2.46f, 0, 0);
            const auto first = walls.vertices.size();
            face(end, peak, ridge, roof);
            face(end, ridge, end + V(0, 0, 2.4f), roof);
            finish(first, Finish::Shake);
            beam(end, peak, 0.082f, cream, Finish::Joinery);
            beam(end + V(0, 0, 2.26f), ridge, 0.048f, concrete, Finish::Fitting);
            beam(end, end + V(0, 0, 2.22f), 0.081f, cream, Finish::Joinery);
            const V post = sill + V(side * 2.12f, 0, 0);
            beam(post - up * 3.29f, post, 0.098f, trim * 0.83f, Finish::Joinery);
            beam(post - up * 0.92f, post - V(side * 0.82f, 0.16f, 0), 0.066f, wood, Finish::Joinery);
            box(post - up * 3.02f, {0.14f, 0.27f, 0.14f}, cream);
        }
        beam(peak, ridge, 0.063f, roof * 1.32f, Finish::Fitting);
        beam(left - up * 0.073f, right - up * 0.073f, 0.114f, cream, Finish::Joinery);
        const V grille = sill + V(0, 0.451f, -0.032f);
        box(grille, {0.512f, 0.241f, 0.034f}, dark, Finish::Joinery);
        for (int k = -3; k <= 3; ++k)
            box(grille + V(0, k * 0.064f, -0.049f), {0.485f, 0.014f, 0.039f}, paint * 0.8f, Finish::Joinery);
    }

    void gallery(V deck, float w) {
        const float span = w + 0.36f;
        const V rim = deck + V(0, 0, -2.46f);
        rail(rim, span);
        beam(rim - V(span, 0.04f, 0), rim + V(span, -0.04f, 0), 0.085f, wood, Finish::Joinery);
        for (float side : {-1.f, 1.f}) {
            const V end = rim + V(side * span, 0, 0);
            rail(end + V(0, 0, 1.215f), 1.215f, true);
            const V trough = rim + V(side * (span - 1.68f), 0.812f, -0.182f);
            planter(trough, 1.14f, 0.15f, 0.159f, wood, side > 0 ? 0.74f : 0.45f,
                    side > 0 ? V(0.69f, 0.085f, 0.137f) : V(0.9f, 0.412f, 0.241f));
            const V leg = rim + V(side * (w - 0.03f), -0.21f, 0.45f);
            beam(leg - up * 0.87f, leg - V(side * 0.75f, 0, 0), 0.078f, wood, Finish::Joinery);
        }
        lounger(deck + V(-w + 1.54f, 0, -1.27f), 1.38f, {0.079f, 0.177f, 0.148f});
        const V table = deck + V(3.43f, 0.72f, -1.29f);
        box(table, {0.65f, 0.039f, 0.41f}, wood, Finish::Joinery);
        for (float dx : {-0.53f, 0.53f})
            for (float dz : {-0.31f, 0.31f}) box(table + V(dx, -0.36f, dz), {0.035f, 0.36f, 0.035f}, dark);
        for (float dx : {-1.07f, 1.14f}) {
            const float yaw = dx > 0 ? 0.21f : -0.08f;
            part(walls, table + V(dx, -0.28f, 0), {0.245f, 0.054f, 0.254f}, cream, yaw);
            part(walls, table + V(dx * 1.2f, 0, -yaw * 0.23f), {0.041f, 0.27f, 0.246f}, wood, yaw);
            for (float z : {-0.17f, 0.17f}) part(walls, table + V(dx, -0.52f, z), {0.19f, 0.21f, 0.027f}, wood, yaw);
        }
    }

    // The light and the stepped metalwork share an axis, with the straps
    // just outside the fluted glass. Keep the bracket behind the diffuser.
    void porchLight(V wall, bool local) {
        const V out(0, 0, -1), brass(0.44f, 0.237f, 0.074f), bronze(0.093f, 0.067f, 0.048f);
        const V p = wall + out * 0.215f;
        const auto band = [&](float a, float b, float r, float end, V hue) {
            turned(p + up * a, p + up * b, r, end, hue, local ? 28 : 12, Finish::CastMetal);
        };
        turned(wall, wall + out * 0.032f, 0.105f, 0.092f, bronze, 24, Finish::CastMetal);
        turned(wall + out * 0.027f, wall + out * 0.159f, 0.035f, 0.023f, bronze, 16);
        band(-0.187f, -0.165f, 0.019f, 0.029f, brass);
        band(-0.165f, -0.117f, 0.034f, 0.099f, bronze);
        band(-0.119f, -0.099f, 0.101f, 0.099f, brass);
        band(-0.104f, -0.089f, 0.101f, 0.094f, bronze);
        band(0.114f, 0.128f, 0.106f, 0.12f, brass);
        band(0.127f, 0.141f, 0.137f, 0.135f, bronze);
        band(0.141f, 0.198f, 0.135f, 0.041f, bronze);
        band(0.198f, 0.211f, 0.045f, 0.038f, brass);
        band(0.211f, 0.24f, 0.021f, 0.012f, bronze);
        for (int j = 0; j < 6; ++j) {
            const V axis = radial(j * 1.047198f);
            turned(p - up * 0.098f + axis * 0.092f, p + up * 0.122f + axis * 0.102f, 0.005f, 0.005f, bronze, 6);
        }
        const auto first = std::uint32_t(facades.vertices.size());
        for (int i = 0; i <= 48; ++i) {
            const float u = float(i) / 48;
            const V n = radial(-6.283185f * u);
            for (float t : {0.f, 1.f})
                facades.vertices.push_back({p + n * (0.085f + t * 0.011f) + up * (0.22f * t - 0.096f),
                                            n,
                                            {u, -6.f - t},
                                            glm::vec4(1, 0.64f, 0.29f, 1)});
            if (i) {
                const auto a = first + 2 * i;
                facades.indices.insert(facades.indices.end(), {a - 2, a, a - 1, a - 1, a, a + 1});
            }
        }
        // The glass itself emits. Place the point at its mid-height.
        if (local) sconces.push_back({p + up * 0.014f, true});
    }

    // Framed openings along the street. Set the folds behind a
    // transparent pane and stagger the hems to give parallax at the gate.
    void sash(V c, float w, float salt) {
        const auto back = facades.vertices.size();
        part(facades, c + V(0, 0, 0.011f), {w, 1.05f, 0.015f}, panes * 0.53f);
        for (auto j = back; j < facades.vertices.size(); ++j) facades.vertices[j].uv = {salt, -8.f};
        const float reach = w * (0.36f + 0.29f * salt);
        for (float side : {-1.f, 1.f}) {
            const auto first = std::uint32_t(walls.vertices.size());
            for (int j = 0; j <= 32; ++j) {
                const float t = j / 32.f, phase = t * 34 + salt * 4;
                for (float h : {-1.f, 1.f}) {
                    const float x = side * (w - t * (reach - 0.055f * h));
                    const float wave = std::sin(phase + 0.22f * h);
                    const V p = c + V(x, h * (1.008f + wave * 0.009f), -0.039f + 0.017f * wave);
                    const V n = glm::normalize(V(-side * std::cos(phase + 0.22f * h), 0, -1));
                    walls.vertices.push_back(
                        {p, n, {}, glm::vec4(cream * (0.69f - 0.18f * wave), float(Finish::Canvas) / 8.f)});
                }
                if (j) {
                    const auto a = first + j * 2;
                    if (side < 0)
                        join(walls, a - 2, 2);
                    else
                        walls.indices.insert(walls.indices.end(), {a - 2, a, a - 1, a - 1, a, a + 1});
                }
            }
        }
        part(glazing, c - V(0, 0, 0.069f), {w, 1.024f, 0.004f}, panes);
        for (float side : {-1.f, 1.f}) {
            box(c + V(side * w, 0, -0.066f), {0.052f, 1.035f, 0.11f}, trim, Finish::Joinery);
            box(c + V(side * (w - 0.061f), 0, -0.098f), {0.013f, 1.022f, 0.022f}, dark, Finish::Fitting);
            box(c + V(side * (w + 0.022f), 0, -0.182f), {0.024f, 1.034f, 0.008f}, cream, Finish::Joinery);
        }
        for (float h : {-0.97f, 0.52f, 1.006f})
            box(c + V(0, h, -0.107f), {w - 0.044f, 0.031f, 0.038f}, trim, Finish::Joinery);
        box(c + V(0, 0, -0.125f), {0.03f, 1.03f, 0.034f}, trim, Finish::Joinery);
        for (float side : {-1.f, 1.f})
            box(c + V(side * w * 0.48f, 0.75f, -0.095f), {0.013f, 0.217f, 0.015f}, cream, Finish::Joinery);
        box(c + V(0, -1.05f, -0.12f), {w + 0.126f, 0.065f, 0.184f}, cream, Finish::CastStone);
        box(c + V(0, 1.07f, -0.083f), {w + 0.11f, 0.045f, 0.172f}, cream, Finish::CastStone);
        box(c + V(0, 1.128f, -0.088f), {w + 0.139f, 0.014f, 0.185f}, trim, Finish::Joinery);
        box(c + V(0, -1.138f, -0.066f), {w + 0.044f, 0.023f, 0.106f}, cream, Finish::Joinery);
    }

    // Mill a small flat on each edge. Keep hard normals at the shoulders
    // of the bevel and project the grain along the stock, including the mitres.
    void dressed(V p, V half, float cut, V tint, Finish surface = Finish::Joinery) {
        const bool timber = surface == Finish::Joinery;
        auto& mesh = timber ? siding : surface == Finish::Flagstone ? paving : plaster;
        const V axis = half.y > std::max(half.x, half.z) ? up : half.x > half.z ? V(1, 0, 0) : V(0, 0, 1);
        const V inside = half - V(std::min(cut, 0.8f * std::min({half.x, half.y, half.z})));
        const P start(std::sin(p.x * 2.71f + p.y), std::sin(p.z * 7.61f + p.x));
        const auto polygon = [&](V n, V a, V b, V c, V d, bool triangle = false) {
            if (glm::dot(glm::cross(b - a, c - a), n) < 0) std::swap(a, c);
            const bool end = timber && std::abs(glm::dot(n, axis)) > 0.95f;
            const V across = timber && !end          ? glm::normalize(glm::cross(n, axis))
                             : std::abs(n.y) > 0.95f ? V(1, 0, 0)
                                                     : glm::normalize(glm::cross(up, n));
            const V down = glm::cross(across, n);
            const auto first = std::uint32_t(mesh.vertices.size());
            const auto vertex = [&](V q) {
                const V sample = timber ? q : q + p;
                const P uv = P(glm::dot(sample, across), glm::dot(sample, down)) + (timber && !end ? start : P(0));
                mesh.vertices.push_back(
                    {p + q, n, uv,
                     glm::vec4(tint * (0.89f + 0.11f * q.y / half.y), float(end ? Finish::EndGrain : surface) / 8.f),
                     glm::vec4(across, 1)});
            };
            vertex(a);
            vertex(b);
            vertex(c);
            mesh.indices.insert(mesh.indices.end(), {first, first + 1, first + 2});
            if (!triangle) {
                vertex(d);
                mesh.indices.insert(mesh.indices.end(), {first, first + 2, first + 3});
            }
        };
        for (int i = 0; i < 3; ++i) {
            const V u = glm::mat3(1)[i], v = glm::mat3(1)[(i + 1) % 3], r = glm::mat3(1)[(i + 2) % 3];
            const V x = v * inside, y = r * inside;
            for (float s : {-1.f, 1.f}) {
                const V centre = u * half * s;
                polygon(u * s, centre - x - y, centre + x - y, centre + x + y, centre - x + y);
                for (float t : {-1.f, 1.f}) {
                    const V a = centre + x * t, b = u * inside * s + v * half * t;
                    polygon(glm::normalize(s * u + t * v), a - y, b - y, b + y, a + y);
                    if (i == 0)
                        for (float z : {-1.f, 1.f}) {
                            const V sign(s, t, z);
                            polygon(glm::normalize(sign), a + y * z, b + y * z, sign * V(inside.x, inside.y, half.z),
                                    V(0), true);
                        }
                }
            }
        }
    }

    // One closed profile for the foot, tapered body, neck and rolled rim.
    // The inside returns to the soil line rather than ending on a solid lid.
    void porchPot(V foot, unsigned seed) {
        constexpr P section[] = {{0.13f, 0},       {0.147f, 0.013f}, {0.15f, 0.042f},  {0.173f, 0.053f},
                                 {0.181f, 0.073f}, {0.219f, 0.395f}, {0.216f, 0.406f}, {0.227f, 0.413f},
                                 {0.231f, 0.449f}, {0.223f, 0.458f}, {0.197f, 0.458f}, {0.192f, 0.45f},
                                 {0.19f, 0.385f}};
        const V glaze = seed % 3 ? V(0.65f, 0.561f, 0.427f) : V(0.42f, 0.142f, 0.066f);
        constexpr int count = 36;
        for (unsigned j = 1; j < std::size(section); ++j) {
            const auto delta = section[j] - section[j - 1];
            for (int i = 0; i <= count; ++i) {
                const float a = 6.2831853f * i / count;
                const V radial(std::cos(a), 0, -std::sin(a)), along(-std::sin(a), 0, -std::cos(a));
                const V normal = glm::normalize(radial * delta.y - up * delta.x);
                const auto k = std::uint32_t(plaster.vertices.size());
                for (P q : {section[j - 1], section[j]}) {
                    plaster.vertices.push_back(
                        {foot + radial * q.x + up * q.y,
                         normal,
                         {a * 0.204f, -q.y},
                         glm::vec4(glaze * (j > 10 ? 0.51f : 0.66f + 0.7f * q.y), float(Finish::CastStone) / 8.f),
                         glm::vec4(along, 1)});
                }
                if (i) plaster.indices.insert(plaster.indices.end(), {k - 2, k, k - 1, k - 1, k, k + 1});
            }
        }
        turned(foot + up * 0.38f, foot + up * 0.406f, 0.19f, 0.193f, wood * 0.28f, 32, Finish::Mulch);
        Random buds{8152u + seed * 3571u};
        for (int j = 0; j < 16; ++j) {
            const float a = 2.4f * j + seed, lift = 0.1f + j * 0.063f;
            const V radial(std::sin(a), 0, 0.68f * std::cos(a));
            const V root = foot + up * 0.395f + 0.065f * radial;
            const V step = radial * (0.224f - 0.134f * lift) + up * buds.uniform(0.21f, 0.43f) * (0.94f + lift);
            const auto stem = [&](float t) { return root + step * t + up * (0.091f * t * (1 - t)); };
            bough(vines, stem, 0.011f, 0.006f, V(0.173f, 0.212f, 0.036f), 5, 5);
            const V axis = glm::normalize(radial * (1.16f - lift) + up * (lift * 1.14f + buds.uniform(-0.15f, 0.18f)));
            // Roll the outer margins down around a curved central vein.
            const float length = buds.uniform(0.39f, 0.65f) + lift * 0.21f;
            const float curl = buds.uniform(0.14f, 0.47f);
            const float width = length * buds.uniform(0.125f, 0.192f);
            const V side = glm::normalize(glm::cross(up, axis)), normal = glm::cross(axis, side);
            const V hue = glm::mix(V(0.021f, 0.071f, 0.011f), V(0.081f, 0.196f, 0.035f), buds.uniform());
            const float twist = buds.uniform(-0.74f, 0.74f);
            for (int k = 0; k <= 18; ++k) {
                const float t = k / 18.f;
                const float r = width * std::pow(std::max(0.0001f, std::sin(3.14159f * t)), 0.72f);
                const V spine = stem(1) + length * t * (axis + normal * curl * (1 - t));
                const V tangent = glm::normalize(axis + normal * curl * (1 - 2 * t));
                const V across = side * std::cos(t * twist) + glm::cross(tangent, side) * std::sin(t * twist);
                const V bend = glm::cross(tangent, across);
                for (int l = -2; l <= 2; ++l) {
                    const float u = 0.5f * l;
                    const float ripple = 0.048f * std::sin(23 * t + u * 2 + j);
                    const V q =
                        spine + r * (across * u + bend * (0.23f * std::abs(u) - 0.25f * u * u + ripple * u * u));
                    const V n = glm::normalize(bend - across * (0.23f * glm::sign(u) - 0.5f * u + 2 * ripple * u));
                    const auto index = std::uint32_t(vines.vertices.size());
                    vines.vertices.push_back({q,
                                              n,
                                              {t, 0.5f + 0.5f * u},
                                              glm::vec4(hue * (0.64f + 0.46f * t + u * 0.17f), 1),
                                              glm::vec4(tangent, 1)});
                    if (k && l > -2)
                        vines.indices.insert(vines.indices.end(),
                                             {index - 6, index - 1, index - 5, index - 5, index - 1, index});
                }
            }
        }
    }

    void grate(V p) {
        // Trim both runs of expanded rubber to the same rectangular border.
        const V rubber(0.024f, 0.021f, 0.018f);
        const V centre = p + V(0, 0.003f, -0.615f);
        for (float s : {-1.f, 1.f}) {
            box(centre + V(0, 0, s * 0.316f), {0.626f, 0.011f, 0.013f}, rubber, Finish::Canvas);
            box(centre + V(s * 0.614f, 0, 0), {0.012f, 0.011f, 0.31f}, rubber, Finish::Canvas);
            for (int i = -10; i <= 10; ++i) {
                const float x = i * 0.086f;
                const auto at = [&](float t) { return centre + V(x + t, s * 0.0007f, s * t); };
                beam(at(std::max(-0.312f, -0.611f - x)), at(std::min(0.312f, 0.611f - x)), 0.009f, rubber,
                     Finish::Canvas);
            }
        }
    }

    void doorway(V p, float half, bool shop, bool local = false, bool milled = false) {
        constexpr V stains[] = {
            {0.346f, 0.079f, 0.042f}, {0.039f, 0.156f, 0.143f}, {0.147f, 0.244f, 0.26f}, {0.42f, 0.205f, 0.064f}};
        const V paint = shop ? V(0.022f, 0.154f, 0.149f) : stains[local ? 0 : int(std::abs(p.x + p.z)) % 4];
        const float span = std::max(half, 0.61f);
        if (milled) {
            const auto back = facades.vertices.size();
            part(facades, p + V(0, 1.22f, 0.24f), {span, 1.17f, 0.022f}, panes * 0.41f);
            for (auto j = back; j < facades.vertices.size(); ++j) facades.vertices[j].uv = {0.37f, -8.f};
            for (float sign : {-1.f, 1.f}) {
                dressed(p + V(sign * 0.446f, 1.147f, -0.107f), {0.055f, 1.072f, 0.041f}, 0.007f, paint);
                for (int i = 0; i < 13; ++i) {
                    const float wave = std::sin(2.49f * i + sign);
                    board(p + V(sign * (span - 0.027f * i), 1.186f, 0.168f + 0.013f * wave), {0.014f, 1.071f, 0.009f},
                          cream * (0.52f + 0.19f * wave));
                }
            }
            dressed(p + V(0, 0.542f, -0.107f), {0.399f, 0.466f, 0.038f}, 0.008f, paint);
            dressed(p + V(0, 2.139f, -0.107f), {0.396f, 0.065f, 0.038f}, 0.008f, paint);
            for (float h : {1.012f, 2.066f}) dressed(p + V(0, h, -0.157f), {0.402f, 0.018f, 0.022f}, 0.005f, paint);
        } else {
            box(p + V(0, 1.22f, -0.05f), {span, 1.17f, 0.061f}, dark, Finish::Joinery);
            box(p + V(0, 1.14f, -0.123f), {0.492f, 1.061f, 0.023f}, paint, Finish::Joinery);
        }
        auto& lights = milled ? glazing : glass;
        part(lights, p + V(0, 1.54f, -0.147f), {0.389f, 0.539f, 0.012f}, panes * 0.85f);
        for (float s : {-1.f, 1.f}) {
            if (span > 0.67f)
                part(lights, p + V(s * (span + 0.536f) * 0.5f, 1.21f, -0.118f), {(span - 0.545f) * 0.5f, 1.04f, 0.011f},
                     panes);
            for (float x : {0.533f, span})
                box(p + V(x * s, 1.22f, -0.151f), {0.035f, 1.10f, 0.059f}, trim, Finish::Joinery);
            box(p + V(0.214f * s, 0.56f, -0.15f), {0.17f, 0.305f, 0.021f}, paint * 0.71f, Finish::Joinery);
            box(p + V(0.132f * s, 1.54f, -0.175f), {0.014f, 0.555f, 0.016f}, paint, Finish::Joinery);
        }
        for (float h : {1.37f, 1.74f}) box(p + V(0, h, -0.17f), {0.4f, 0.014f, 0.017f}, paint, Finish::Joinery);
        for (float h : {0.082f, 2.36f})
            box(p + V(0, h, -0.143f), {span + 0.085f, 0.041f, 0.085f}, trim, Finish::Joinery);
        box(p + V(0, 2.25f, -0.153f), {span + 0.035f, 0.062f, 0.043f}, trim, Finish::Joinery);
        box(p + V(0, 2.425f, -0.159f), {span + 0.117f, 0.027f, 0.117f}, cream, Finish::Joinery);
        for (float sign : {-1.f, 1.f}) {
            const V panel = p + V(sign * 0.214f, 0.56f, -0.176f);
            for (float edge : {-1.f, 1.f}) {
                box(panel + V(edge * 0.166f, 0, 0), {0.013f, 0.312f, 0.012f}, paint, Finish::Joinery);
                box(panel + V(0, edge * 0.3f, 0), {0.156f, 0.013f, 0.012f}, paint, Finish::Joinery);
            }
            box(p + V(sign * (span + 0.044f), 1.22f, -0.157f), {0.029f, 1.099f, 0.063f}, cream, Finish::Joinery);
        }
        const V latch = p + V(0.432f, 1.035f, -0.163f);
        box(latch + V(0, 0.026f, 0.009f), {0.031f, 0.112f, 0.012f}, V(0.39f, 0.244f, 0.082f), Finish::CastMetal);
        turned(latch + up * 0.088f, latch + up * 0.088f - V(0, 0, 0.012f), 0.021f, 0.021f, dark);
        for (float y : {0.31f, 1.16f, 1.98f})
            turned(p + V(-0.49f, y, -0.17f), p + V(-0.49f, y + 0.095f, -0.17f), 0.011f, 0.011f,
                   V(0.41f, 0.246f, 0.071f));

        const V brass(0.39f, 0.245f, 0.091f);
        turned(latch, latch - V(0, 0, 0.064f), 0.022f, 0.017f, brass);
        const V hub = latch - V(0, 0, 0.062f);
        turned(hub, hub - V(0, 0, 0.032f), 0.018f, 0.036f, brass, 18, Finish::CastMetal);
        turned(hub - V(0, 0, 0.032f), hub - V(0, 0, 0.051f), 0.036f, 0.021f, brass, 18, Finish::CastMetal);
        if (milled) {
            for (float sign : {-1.f, 1.f}) {
                dressed(p + V(sign * (span + 0.07f), 1.22f, -0.196f), {0.058f, 1.187f, 0.049f}, 0.009f, trim);
                dressed(p + V(sign * (span + 0.119f), 0.169f, -0.163f), {0.039f, 0.144f, 0.084f}, 0.006f, cream);
                for (float h : {1.37f, 1.74f}) board(p + V(sign * 0.641f, h, -0.149f), {0.082f, 0.012f, 0.018f}, cream);
            }
            dressed(p + V(0, 2.41f, -0.211f), {span + 0.149f, 0.048f, 0.054f}, 0.012f, trim);
            dressed(p + V(0, 2.475f, -0.166f), {span + 0.19f, 0.022f, 0.13f}, 0.007f, cream);
            dressed(p + V(0, 0.024f, -0.144f), {span + 0.113f, 0.029f, 0.158f}, 0.009f, concrete, Finish::Flagstone);
        }
        if (milled)
            grate(p);
        else
            box(p + V(0, 0.027f, -0.59f), {0.612f, 0.009f, 0.301f}, wood * 0.73f, Finish::Canvas);
        porchLight(p + V(span + 0.273f, 1.85f, 0), local);
    }

    static float porchPost(float w, int i) {
        if ((i == 1 || i == 2) && std::max(3, int(w * 0.68f)) % 2 == 0) return (i == 1 ? -0.5f : 0.5f) * w;
        return w * (2.f * i / 3 - 1);
    }
    void porch(V p, float w, float d, int floors, float gate, bool shop, bool recessed) {
        const V walk = p + V(gate, 0, -d - 2.49f);
        box(walk + V(0, 0.124f, -0.181f), {0.956f, 0.062f, 0.186f}, concrete, Finish::CastStone);
        box(walk + V(0, 0.193f, -0.195f), {0.965f, 0.011f, 0.192f}, cream, Finish::Flagstone);
        for (int i = 0; i < 4; ++i) {
            const V post = p + V(porchPost(w, i), 0, -d - 2.01f);
            for (int j = 0; j < (recessed ? 1 : floors); ++j) {
                for (float h : {0.371f, 3.027f}) {
                    const V at = post + up * (h + 3.24f * j);
                    box(at, {0.163f, 0.135f, 0.163f}, cream, Finish::CastStone);
                    box(at + up * (h > 2 ? -0.106f : 0.106f), {0.186f, 0.032f, 0.186f}, trim, Finish::CastStone);
                }
            }
        }
        if (recessed) { box(p + V(0, 0.236f, 0.98f - d), {w + 0.08f, 0.019f, 0.964f}, cream, Finish::Flagstone); }
        if (floors < 2) return;
        // Ventilated tongue-and-groove soffit below the balcony slab.
        for (int j = 0; j < 16; ++j)
            box(p + V(0, 3.226f, -d - 0.078f - 0.155f * j), {w + 0.44f, 0.026f, 0.075f},
                cream * (0.78f + 0.071f * std::sin(j * 3.1f)), Finish::Joinery);
        for (int j = 0; j <= 3; ++j)
            box(p + V(porchPost(w, j), 3.161f, -d - 1.228f), {0.089f, 0.052f, 1.23f}, trim, Finish::Joinery);
        box(p + V(0, 3.156f, -d - 2.37f), {w + 0.465f, 0.092f, 0.092f}, cream, Finish::Joinery);
        box(p + V(0, 3.246f, -d - 2.477f), {w + 0.483f, 0.019f, 0.034f}, trim, Finish::Joinery);
        if (recessed) return;
        const V lip = p + V(0, 3.47f, -d - 2.31f);
        for (int i = 0; i < 3; ++i) {
            const V a = lip + V((i - 1) * w * 0.665f, 0, 0);
            const bool byCafe = p.z < -54.f && std::abs(p.x) < 46.f;
            if (byCafe ? ((i == 1) == shop) : (i != int(std::abs(p.x)) % 3 || int(std::abs(p.z)) % 3 == 0)) continue;
            const V pot = a + V(0, 0.824f, -0.168f);
            const V hue = byCafe   ? V(0.79f, 0.059f, 0.111f)
                          : i == 2 ? cream
                          : i == 1 ? V(0.83f, 0.26f, 0.11f)
                                   : V(0.66f, 0.07f, 0.25f);
            planter(pot, std::min(w * 0.191f, 0.815f), 0.128f, 0.145f, i == 0 ? wood : wood * 1.35f, 0.701f, hue);
        }
    }

    struct Shop {
        V front;
        float half, yaw;
    };
    std::vector<Shop> shops;
    void home(V p, float w, float d, int floors, int style, bool close, int door = -1, bool shop = false) {
        ++homes;
        constexpr V colors[] = {{0.62f, 0.59f, 0.52f},
                                {0.54f, 0.49f, 0.32f},
                                {0.37f, 0.424f, 0.412f},
                                {0.73f, 0.68f, 0.61f},
                                {0.51f, 0.337f, 0.241f}};
        constexpr V roofs[] = {tile,
                               {0.126f, 0.138f, 0.142f},
                               {0.201f, 0.16f, 0.136f},
                               {0.226f, 0.093f, 0.048f},
                               {0.062f, 0.135f, 0.188f}};
        V stucco = style == 0 ? trim : colors[rng.next() % 5];
        const bool waterfrontHome = close && door < 0 && p.z < -88.f;
        const bool cottage = waterfrontHome && style == 1;
        const bool gable = cottage && p.x < 0.f;
        const bool lane = door >= 0;
        const bool quay = lane && p.z < -54.f && std::abs(p.x) < 46.f && style != 1;
        if (quay)
            stucco = shop ? V(0.82f, 0.565f, 0.313f) : p.x < -32.f ? V(0.617f, 0.41f, 0.305f) : V(0.31f, 0.55f, 0.488f);
        if (cottage) stucco = gable ? V(0.224f, 0.49f, 0.407f) : V(0.50f, 0.615f, 0.584f);
        footprints.push_back({{p.x, p.z}, {w, d + 0.75f}, p.y + 3.2f * floors + 0.8f, stucco});
        V roof = roofs[rng.next() % 5];
        if (waterfrontHome && style == 2) roof = V(0.065f, 0.186f, 0.34f);
        if (gable) roof = V(0.16f, 0.113f, 0.088f);
        const float height = 3.24f * floors;
        obstacles.push_back({p + up * height * 0.5f, {w + 0.43f, height * 0.5f + 0.16f, d + 0.32f}});
        if (floors > 1) obstacles.push_back({p + V(0, 3.8f, -d - 1.22f), {w + 0.46f, 0.68f, 1.36f}});
        if (style == 0) obstacles.push_back({p + V(0, height + 0.16f, -d - 1.22f), {w + 0.56f, 0.22f, 1.64f}});
        if (style == 0) obstacles.push_back({p + V(0, height + 1.62f, 0), {w, 1.7f, d}});
        box(p + V(0, -0.23f, 0), {w + 0.36f, 0.52f, d + 0.35f}, concrete, Finish::CastStone);
        for (int j = 0; j < floors; ++j) {
            const V level = p + up * (3.24f * j);
            const float cut = (j == 0 && style == 1) ? 1.9f : 0.f;
            const V front = level + V(0, 0.22f, -d + cut);
            const int bays = std::max(3, int(w * 0.68f));
            const V paint = j == 0 ? stucco * 0.75f : stucco;
            if (cottage) {
                // Leave a real opening through to the furnished room behind the sliders.
                const float room = j ? 1.88f : 2.46f;
                box(level + V(0, 1.66f, cut * 0.5f + 2.f), {w, 1.62f, d - cut * 0.5f - 2.f}, paint, Finish::Siding);
                for (float side : {-1.f, 1.f}) {
                    box(front + V(side * (w + room) * 0.5f, 1.44f, 2), {(w - room) * 0.5f, 1.62f, 2}, paint,
                        Finish::Siding);
                    box(front + V(side * (w - 0.07f), 1.43f, -0.045f), {0.097f, 1.61f, 0.061f}, cream, Finish::Joinery);
                    box(front + V(side * (room + 0.03f), 1.32f, -0.079f), {0.076f, 1.38f, 0.091f}, cream,
                        Finish::Joinery);
                }
                box(front + V(0, 2.99f, 1.95f), {room, 0.076f, 1.95f}, paint, Finish::Siding);
                suite(front, room, j + (gable ? 2 : 4));
                sliders(front, room, j ? 3 : 4, true);
            } else {
                // Recess the ground floor by 2.4 m for the shop facing the quay.
                const float recess = shop && !j ? 1.2f : 0.f;
                const auto finish = waterfrontHome || (lane && !shop && j && (quay || style == 1 || style == 3))
                                        ? Finish::Siding
                                    : close ? Finish::RenderedWall
                                            : Finish::Plain;
                const auto firstWall = plaster.vertices.size();
                box(level + V(recess, 1.66f, cut * 0.5f), {w - recess, 1.62f, d - cut * 0.5f}, paint, finish);
                if (recess > 0) {
                    for (float side : {-1.f, 1.f})
                        box(level + V(-w + recess, 1.66f, side * (d - 0.085f)), {recess, 1.62f, 0.085f}, paint, finish);
                }
                // A single painted field over the west return, including
                // the separate strip that closes the counter recess.
                if (shop) {
                    for (auto k = firstWall; k < plaster.vertices.size(); ++k) {
                        auto& v = plaster.vertices[k];
                        if (v.normal.z < 0.99f || v.position.z < p.z + d - 0.01f) continue;
                        v.color.a = float(Finish::Mural) / 8.f;
                        v.uv = {v.position.x - p.x + w, v.position.y - p.y};
                    }
                }
            }
            for (int i = 0; i < bays; ++i) {
                const float x = w * ((2.f * i + 1) / bays - 1);
                const V centre = front + V(x, 1.32f, -0.035f);
                const float ww = w / bays * (style == 0 ? 0.71f : style == 1 ? 0.42f : 0.57f);
                const float reflection = rng.uniform(0.58f, 1.44f);
                if (cottage && i != 0 && i != bays - 1) continue;
                if (!j && i == door) {
                    doorway(front + V(x, 0, 0), ww, shop, quay);
                    continue;
                }
                sash(centre, ww, reflection - 0.56f);
                if (cottage) {
                    if (j && (x > 0 || !gable)) {
                        const V canopy = centre + V(0, 0.93f, -0.49f);
                        const auto cloth = walls.vertices.size();
                        part(walls, canopy, {0.47f, 0.025f, ww + 0.21f}, cream * 0.85f, 1.570796f, -0.39f);
                        finish(cloth, Finish::Canvas);
                        for (float side : {-1.f, 1.f}) {
                            const V end = canopy + V(side * (ww + 0.18f), -0.18f, -0.43f);
                            beam(end, centre + V(side * ww, 0.13f, -0.12f), 0.019f, dark, Finish::Fitting);
                        }
                    }
                }
                if (close && !lane) {
                    if (style == 1 && j > 0)
                        for (float side : {-1.f, 1.f}) {
                            const V shutter = centre + V(side * (ww + 0.27f), 0, -0.087f);
                            const V paint = cottage ? cream : V(0.064f, 0.134f, 0.12f);
                            box(shutter, {0.22f, 1.04f, 0.041f}, paint * 0.36f, Finish::Joinery);
                            if (cottage) {
                                for (float end : {-1.f, 1.f}) {
                                    box(shutter + V(0.2f * end, 0, -0.05f), {0.02f, 1.04f, 0.037f}, paint,
                                        Finish::Joinery);
                                    box(shutter + V(0, 0.986f * end, -0.05f), {0.18f, 0.054f, 0.037f}, paint,
                                        Finish::Joinery);
                                    box(shutter + V(-0.2f * side, 0.84f * end, -0.089f), {0.045f, 0.022f, 0.009f}, dark,
                                        Finish::Fitting);
                                }
                                for (int k = -12; k <= 12; ++k)
                                    beam(shutter + V(-0.18f, k * 0.074f, -0.067f),
                                         shutter + V(0.18f, k * 0.074f, -0.067f), 0.026f, paint, Finish::Joinery);
                            } else
                                for (int k = -5; k <= 5; ++k)
                                    box(shutter + V(0, k * 0.183f, -0.052f), {0.191f, 0.031f, 0.027f}, paint,
                                        Finish::Joinery);
                        }
                    if (style == 0 && j == floors - 1)
                        part(walls, centre + V(0, 0.9f, -0.42f), {0.48f, 0.046f, ww + 0.07f}, V(0.27f, 0.33f, 0.119f),
                             1.570796f, 0.39f);
                }
            }
            for (float side : {-1.f, 1.f}) {
                if (shop && !j && side < 0) continue;
                if (side > 0) {
                    const V window = level + V(0, 1.66f, d);
                    part(glass, window, {0.9f, 0.72f, 0.027f}, panes);
                    if (lane || waterfrontHome) {
                        box(window + V(0, -0.75f, 0.091f), {1.054f, 0.067f, 0.172f}, cream, Finish::CastStone);
                        box(window + V(0, 0.747f, 0.073f), {0.983f, 0.054f, 0.11f}, trim, Finish::Joinery);
                        box(window + V(0, 0.198f, 0.051f), {0.912f, 0.025f, 0.033f}, trim, Finish::Joinery);
                        for (float s : {-1.f, 0.f, 1.f}) {
                            box(window + V(s * 0.904f, 0, 0.053f), {0.038f, 0.722f, 0.053f}, trim, Finish::Joinery);
                            if (s == 0.f) continue;
                            const V shutter = window + V(s * 1.173f, 0, 0.051f);
                            box(shutter, {0.205f, 0.744f, 0.047f}, dark, Finish::Joinery);
                            for (int k = -6; k <= 6; ++k)
                                box(shutter + V(0, k * 0.108f, 0.065f), {0.185f, 0.035f, 0.027f},
                                    V(0.036f, 0.14f, 0.115f), Finish::Joinery);
                        }
                    }
                }
                const bool onLane = waterfrontHome || lane;
                if (onLane) {
                    const V drain = level + V(side * (w + 0.078f), 1.62f, d - 0.34f);
                    turned(drain - up * 1.62f, drain + up * 1.62f, 0.054f, 0.054f, concrete * 0.8f);
                    for (float dh : {-1.11f, 0.76f}) {
                        const V clip = drain + up * dh;
                        turned(clip, clip + up * 0.038f, 0.062f, 0.062f, dark, 12, Finish::CastMetal);
                        box(clip - V(side * 0.057f, 0, 0), {0.036f, 0.029f, 0.043f}, dark, Finish::Fitting);
                    }
                    if (j) box(level + V(side * w, 0.03f, 0), {0.067f, 0.054f, d}, cream, Finish::CastStone);
                }
                for (float z : {-0.51f, 0.51f}) {
                    const V centre = level + V(side * w, 1.72f, z * d);
                    const float light = onLane ? 0.91f + 0.28f * std::sin(p.x + side + z * 2.7f + j) : 1.f;
                    part(glass, centre, {0.043f, 0.79f, 0.96f}, panes * light);
                    if (!onLane) continue;
                    for (float k : {-1.f, 0.f, 1.f})
                        box(centre + V(side * 0.067f, 0, k * 0.946f), {0.055f, 0.823f, 0.031f}, trim, Finish::Joinery);
                    box(centre + V(side * 0.073f, 0.24f, 0), {0.047f, 0.028f, 0.961f}, trim, Finish::Joinery);
                    box(centre + V(side * 0.092f, -0.814f, 0), {0.172f, 0.049f, 1.074f}, cream, Finish::CastStone);
                    box(centre + V(side * 0.071f, 0.83f, 0), {0.137f, 0.066f, 1.032f}, cream, Finish::CastStone);
                    if (style == 1 && j > 0)
                        for (float k : {-1.f, 1.f}) {
                            const V shutter = centre + V(side * 0.07f, 0, k * 1.214f);
                            box(shutter, {0.048f, 0.812f, 0.202f}, V(0.026f, 0.083f, 0.071f), Finish::Joinery);
                            for (int l = -5; l <= 5; ++l)
                                box(shutter + V(side * 0.049f, l * 0.13f, 0), {0.019f, 0.026f, 0.17f},
                                    V(0.057f, 0.117f, 0.097f), Finish::Joinery);
                        }
                }
            }
            if ((close && (style != 1 || j == 0)) || style == 0) {
                const V slab = level + V(0, 0.125f, -d - 1.08f);
                box(slab, {w + 0.47f, 0.115f, 1.41f}, cream, Finish::CastStone);
                if (close) box(slab + up * 0.123f, {w + 0.481f, 0.009f, 1.421f}, cream, Finish::Flagstone);
                for (int k = 0; k <= 3; ++k)
                    box(slab + V(porchPost(w, k), 1.57f, -0.93f), {0.122f, 1.64f, 0.124f}, cream, Finish::RenderedWall);
                if (close && j > 0) {
                    // A dining set and planter on the deep balconies.
                    for (float x : {-w * 0.57f, w * 0.43f}) {
                        box(slab + V(x, 0.88f, 0), {0.62f, 0.046f, 0.38f}, wood, Finish::Joinery);
                        box(slab + V(x, 0.52f, 0), {0.085f, 0.36f, 0.085f}, dark, Finish::CastMetal);
                        for (float s : {-1.f, 1.f}) {
                            box(slab + V(x + 0.88f * s, 0.43f, 0), {0.211f, 0.31f, 0.24f}, wood, Finish::Joinery);
                            box(slab + V(x + 1.09f * s, 0.76f, 0), {0.047f, 0.27f, 0.24f}, cream, Finish::CastStone);
                        }
                    }
                }
                if (close && j > 0) rail(slab + V(0, 0.1f, -1.23f), w + 0.41f);
                if ((waterfrontHome || lane) && j > 0) {
                    for (float side : {-1.f, 1.f}) {
                        const V corner = slab + V(side * (w + 0.41f), 0.1f, -1.23f);
                        rail(corner + V(0, 0, 1.15f), 1.15f, true);
                    }
                }
            }
        }
        const V top = p + up * height;
        if (close && style == 1 && floors > 1)
            box(p + V(0, 3.32f, -d - 1.08f), {w + 0.45f, 0.13f, 1.48f}, cream, Finish::CastStone);
        if (cottage) gallery(p + V(0, 3.45f, -d), w);
        if (style == 0) {
            part(glass, top + V(w * 0.4f, 1.51f, 0.84f - d * 0.64f), {w * 0.27f, 0.85f, 0.052f}, panes);
            box(top + V(0, 0.08f, -1.25f), {w + 0.56f, 0.164f, d + 1.6f}, trim, Finish::CastStone);
            box(top + V(w * 0.4f, 1.46f, 0.92f), {w * 0.42f, 1.32f, d * 0.64f}, stucco, Finish::RenderedWall);
            box(top + V(w * 0.4f, 2.85f, 0.92f), {w * 0.42f + 0.36f, 0.126f, d * 0.64f + 0.23f}, trim,
                Finish::CastStone);
            if (close && p.x < 0.f) {
                for (float s : {-1.f, 1.f}) {
                    box(top + V(w * 0.4f + s * w * 0.3f, 1.52f, 0.77f - d * 0.64f), {0.13f, 1.28f, 0.12f}, cream,
                        Finish::CastStone);
                    box(top + V(w * 0.4f + s * 1.14f, 3.35f, 1.4f), {0.57f, 0.43f, 0.59f}, concrete, Finish::CastStone);
                }
                rail(top + V(0, 0.21f, -d - 2.61f), w + 0.37f);
                for (float dx : {-4.f, -2.f})
                    box(top + V(dx, 0.48f, -3.45f), {0.68f, 0.31f, 1.07f}, cream, Finish::CastStone);
                box(top + V(-3, 1.43f, -3.65f), {0.038f, 1.23f, 0.038f}, wood, Finish::Joinery);
                for (int j = 0; j < 10; ++j)
                    face(top + V(-3, 3.07f, -3.65f), top + V(-3, 2.52f, -3.65f) + radial(j * 0.628319f) * 1.69f,
                         top + V(-3, 2.52f, -3.65f) + radial((j + 1) * 0.628319f) * 1.69f, V(0.88f, 0.42f, 0.065f));
            }
            box(top + V(-w * 0.5f, 0.69f, d * 0.54f), {1.05f, 0.5f, 0.74f}, concrete, Finish::CastStone);
        } else {
            const float apron = close && (style != 1 || floors == 1) ? 1.27f : 0.f;
            hip(top + V(0, 0.13f, -apron), w + 0.72f, d + apron + 0.7f, roof, gable, apron);
            if (gable) porchGable(top + V(0, 0.23f, -d - 0.7f), roof, stucco);
            box(top + V(w * 0.52f, 1.05f, d * 0.39f), {0.37f, 1.25f, 0.4f}, cream, Finish::CastStone);
        }
    }
    struct Landing {
        V origin;
        float reach, offset, span;
    };
    std::vector<Landing> jetties;
    V sundeck{};
    void jetty(V p, float length) {
        const float offset = p.x < -50.f ? 1.46f : p.x > 0.f ? -0.85f : 0.f;
        const float span = p.x > 0.f ? 2.71f : 3.46f;
        jetties.push_back({p + up * 0.075f, length, offset, span});
        // Retain the district seed sequence formerly used for board colours.
        for (int i = 0; i < int(length * 4); ++i) rng.next();
    }
    void garden(float x, float z, float h = grade, float scale = 1.f, bool palm = true) {
        gardens.push_back({{x, z}, h, scale, palm});
    }
    // Keep flower growth independent of lot and street layout.
    Random vine{308912u};
    struct Shrub {
        V root, scale, hue;
        float yaw;
        unsigned variety;
    };
    std::vector<Shrub> hibiscus;
    void cascade(V rim, float half, float drop, V bloom, float depth = 0.15f) {
        const float size = glm::clamp(depth * 4.9f, 0.84f, 1.52f);
        const int count = std::max(2, int(std::round(2 * half / (0.476f * size))));
        const float pitch = 2 * half / count;
        for (int i = 0; i < count; ++i) {
            const float dx = pitch * (i + vine.uniform(0.39f, 0.61f)) - half;
            const V root = rim + V(dx, -0.025f, depth * vine.uniform(0.73f, 1.04f) - 0.085f);
            const V scale(pitch * 1.98f, size * vine.uniform(0.86f, 1.34f), size * 0.86f);
            hibiscus.push_back({root, scale, bloom * vine.uniform(0.79f, 1.11f), vine.uniform(-0.54f, 0.54f),
                                vine.next() % Hibiscus::variants});
        }
        // Separate short cascades of ground cover grow over the front lip.
        for (int j = 0; j < count; ++j) {
            const V start = rim + V(pitch * (j + vine.uniform(0.23f, 0.74f)) - half, -0.02f, 0);
            const float extent = drop * vine.uniform(0.28f, 0.85f), lean = vine.uniform(-0.17f, 0.17f);
            const auto stem = [&](float f) {
                const float arch = glm::min(1.f, f * 2.25f);
                return start + V(lean * f + 0.03f * std::sin(f * 7),
                                 0.126f * std::sin(arch * 2.46f) - extent * glm::max(0.f, (f - 0.44f) / 0.56f),
                                 -0.16f * arch);
            };
            bough(vines, stem, 0.003f, 0.001f, V(0.046f, 0.077f, 0.012f), 12, 4);
            const int nodes = 10 + int(21 * extent);
            for (int i = 0; i < nodes; ++i) {
                const float f = 0.18f + 0.82f * i / (nodes - 1);
                const V dir =
                    glm::normalize(V(i % 2 ? -1.f : 1.f, vine.uniform(-0.8f, 0.35f), vine.uniform(-1.22f, 0.18f)));
                blade(vines, stem(f), dir, vine.uniform(0.084f, 0.146f) * (1.23f - 0.42f * f), vine,
                      V(0.056f, 0.146f, 0.025f) * vine.uniform(0.57f, 1.31f));
            }
        }
    }

    // The front edge of the soil is also the origin of the hanging stems.
    void planter(V p, float w, float h, float d, V colour, float drop, V bloom, bool standing = false) {
        const V iron = dark * 1.55f;
        const float bottom = standing ? 0.06f : 0.018f;
        box(p + up * (0.004f), {w - 0.019f, h - 0.045f, d - 0.021f}, wood * 0.19f, Finish::Mulch);
        for (float s : {-1.f, 1.f}) {
            const V side = p + V(s * (w - 0.017f), 0, 0);
            box(side, {0.017f, h, d}, colour, Finish::Joinery);
            box(side + up * h, {0.032f, 0.019f, d + 0.018f}, colour * 1.14f, Finish::Joinery);
            const int boards = standing ? 4 : 3;
            const float pitch = (2 * h - bottom) / boards;
            for (int j = 0; j < boards; ++j)
                box(p + V(0, -h + bottom + (j + 0.5f) * pitch, s * (d - 0.015f)),
                    {w - 0.034f, pitch * 0.5f - 0.002f, 0.015f}, colour * (0.83f + 0.09f * j), Finish::Joinery);
            box(p + V(0, h, s * (d - 0.016f)), {w - 0.049f, 0.019f, 0.034f}, colour * 1.14f, Finish::Joinery);
            const V bracket = p + V(s * w * 0.79f, 0, 0);
            if (standing)
                box(bracket - up * (h - 0.036f), {0.075f, 0.036f, d - 0.02f}, iron, Finish::Fitting);
            else {
                box(bracket - up * h, {0.02f, 0.013f, d + 0.014f}, iron, Finish::CastMetal);
                box(bracket + V(0, 0.025f, d + 0.008f), {0.02f, h + 0.039f, 0.012f}, iron, Finish::CastMetal);
                box(bracket + V(0, h + 0.06f, d + 0.057f), {0.02f, 0.012f, 0.061f}, iron, Finish::CastMetal);
            }
            const V strap = bracket - V(0, 0, d + 0.005f);
            box(strap, {0.019f, h - 0.012f, 0.006f}, iron, Finish::CastMetal);
            for (float dh : {-0.61f, 0.61f}) {
                const V screw = strap + up * (dh * h);
                turned(screw, screw - V(0, 0, 0.011f), 0.009f, 0.007f, concrete, 6);
            }
        }
        cascade(p + V(0, h - 0.027f, 0.085f - d), w - 0.061f, drop, bloom, d);
    }

    // Walk-in depth behind the sliding doors. No solid facade across the opening.
    // The changes of perspective between the two curtains, the sofa and the far wall
    // are particularly visible from the moving boat.
    void suite(V foot, float w, int id) {
        const auto start = rooms.vertices.size();
        const V linen(0.58f, 0.515f, 0.402f), oak(0.19f, 0.105f, 0.054f);
        const V accent = id % 2 ? V(0.075f, 0.163f, 0.151f) : V(0.34f, 0.128f, 0.054f);
        auto furnish = [&](V at, V half, V color) { part(rooms, foot + at, half, color * (1.f - 0.14f * at.z)); };
        furnish({0, 1.41f, 3.78f}, {w, 1.44f, 0.09f}, linen);
        furnish({0, 2.8f, 1.89f}, {w, 0.14f, 1.93f}, cream);
        furnish({0, 0.01f, 1.89f}, {w, 0.02f, 1.87f}, oak);
        for (float side : {-1.f, 1.f}) {
            furnish({side * (w - 0.11f), 1.43f, 1.87f}, {0.11f, 1.47f, 1.92f}, linen);
            // A continuous folded drape with a loose hem. The outer folds sit in the reveal.
            const float width = w * (0.32f + 0.19f * std::sin(7.f * side + id * 3.6f));
            const int folds = int(width * 24.f) + 4;
            const auto first = std::uint32_t(rooms.vertices.size());
            for (int i = 0; i <= folds; ++i) {
                const float t = float(i) / folds;
                const float angle = t * width * 29.f + std::sin(t * 5.f);
                const float wave = std::cos(angle);
                const V normal = glm::normalize(V(-side * 1.2f * std::sin(angle), 0, -1));
                for (float y : {0.045f, 2.65f}) {
                    const V p(side * (w - 0.22f - t * (width + 0.05f * (2.65f - y))), y, 0.19f + 0.049f * wave);
                    rooms.vertices.push_back({foot + p, normal, {}, glm::vec4(linen * (0.63f - 0.24f * wave), 1)});
                }
                if (i > 0) {
                    const auto a = first + std::uint32_t(i * 2 - 2);
                    if (side > 0)
                        rooms.indices.insert(rooms.indices.end(), {a, a + 2, a + 1, a + 1, a + 2, a + 3});
                    else
                        rooms.indices.insert(rooms.indices.end(), {a, a + 1, a + 2, a + 1, a + 3, a + 2});
                }
            }
        }
        // Low oak credenza, framed print, couch with a pair of loose cushions.
        furnish({0, 0.48f, 3.35f}, {1.86f, 0.34f, 0.29f}, oak);
        const float x = id % 2 ? -0.68f : 0.48f;
        furnish({x, 1.67f, 3.61f}, {0.86f, 0.62f, 0.045f}, dark);
        furnish({x, 1.67f, 3.55f}, {0.81f, 0.57f, 0.02f}, trim);
        furnish({x, 1.67f, 3.52f}, {0.68f, 0.41f, 0.018f}, accent);
        furnish({x, 1.51f, 3.49f}, {0.68f, 0.09f, 0.015f}, wood);
        if (id % 3 != 0) {
            furnish({-x, 0.33f, 1.84f}, {1.34f, 0.21f, 0.51f}, linen);
            furnish({-x, 0.68f, 2.24f}, {1.34f, 0.27f, 0.14f}, cream);
            for (float s : {-1.f, 1.f}) {
                furnish({-x + s * 1.28f, 0.6f, 1.81f}, {0.105f, 0.15f, 0.47f}, linen);
                part(rooms, foot + V(-x + s * 0.91f, 0.76f, 1.97f), {0.24f, 0.24f, 0.115f}, accent, s * 0.17f,
                     s * 0.23f);
            }
        } else {
            furnish({0, 0.86f, 1.87f}, {1.63f, 0.06f, 0.54f}, trim);
            for (float s : {-1.f, 1.f}) furnish({s * 1.2f, 0.44f, 1.87f}, {0.15f, 0.43f, 0.48f}, oak);
        }
        const float offset = id % 3 ? 1.44f : 0.f;
        // Room-local coordinates for a soft pool of bounced light under the pendants.
        for (auto k = start; k < rooms.vertices.size(); ++k) {
            auto& v = rooms.vertices[k];
            const V rel = v.position - foot - V(offset, 1.89f, 1.67f);
            v.uv = {id % 3 == 1 ? 12.f : rel.x, rel.z};
            v.color.a = 0.5f + 0.24f * rel.y;
        }
        if (id % 3 != 1) {
            const int count = id % 3 ? 1 : 3;
            for (int i = 0; i < count; ++i) {
                const V at(offset + (i - 0.5f * (count - 1)) * 0.83f, 1.89f, 1.67f);
                box(foot + at + up * 0.44f, {0.012f, 0.4f, 0.012f}, dark);
                box(foot + at + up * 0.057f, {0.215f, 0.067f, 0.215f}, oak);
                part(diffusers, foot + at, {0.189f, 0.066f, 0.189f}, cream);
            }
        }
    }

    // Slender mullions and recessed sliding doors under the deep verandas.
    void sliders(V foot, float half, int count, bool clear = false) {
        const float span = half / count;
        for (int i = 0; i < count; ++i) {
            const V at = foot + V((2 * i + 1 - count) * span, 1.31f, -0.05f);
            if (clear)
                part(glazing, at, {span - 0.017f, 1.29f, 0.009f}, panes);
            else
                part(glass, at, {span - 0.017f, 1.29f, 0.04f}, panes * (1.f + 0.37f * std::sin(at.x * 6.4f + at.y)));
            box(at + V(-span, 0, -0.047f), {0.027f, 1.32f, 0.045f}, dark, Finish::CastMetal);
            if (i % 2 == 1)
                box(at + V(-span + 0.061f, -0.25f, -0.11f), {0.011f, 0.16f, 0.023f}, trim, Finish::CastMetal);
        }
        for (float y : {0.03f, 2.38f, 2.63f})
            box(foot + V(0, y, -0.09f), {half, 0.029f, 0.053f}, dark, Finish::CastMetal);
        box(foot + V(0, 2.81f, -0.15f), {half + 0.1f, 0.137f, 0.16f}, wood, Finish::Joinery);
    }

    void pergola(V base, float w, float d, float h) {
        for (float x : {-w, w}) {
            for (float z : {-d, d}) box(base + V(x, h * 0.5f, z), {0.085f, h * 0.5f, 0.085f}, wood, Finish::Joinery);
            box(base + V(x, h, 0), {0.089f, 0.125f, d + 0.27f}, wood, Finish::Joinery);
        }
        for (float x : {-w, w})
            for (float z : {-d, d})
                beam(base + V(x, h - 0.75f, z), base + V(x * 0.81f, h, z), 0.061f, wood, Finish::Timber);
        for (float z = -d; z <= d + 0.05f; z += 0.31f)
            box(base + V(0, h + 0.16f, z), {w + 0.28f, 0.082f, 0.054f}, wood * 1.35f, Finish::Joinery);
    }

    void lounger(V p, float yaw, V towel) {
        const V along(-std::sin(yaw), 0, -std::cos(yaw));
        for (float s : {-1.f, 1.f})
            part(walls, p + along * (0.72f * s) + up * 0.15f, {0.32f, 0.15f, 0.037f}, wood, yaw);
        part(walls, p + up * 0.28f, {0.4f, 0.04f, 1.03f}, wood, yaw);
        part(walls, p + along * 0.34f + up * 0.37f, {0.375f, 0.068f, 0.68f}, cream, yaw);
        part(walls, p - along * 0.65f + up * 0.55f, {0.38f, 0.066f, 0.38f}, trim, yaw + 1.570796f, -0.5f);
        part(walls, p + along * 0.57f + up * 0.448f, {0.38f, 0.017f, 0.195f}, towel, yaw);
    }

    // From the open bay in the gallery rail to the pool deck, with
    // equal rises above and below the half landing.
    void gardenStairs(V top, float drop) {
        constexpr float run = 0.312f, landing = 1.28f, width = 1.03f;
        const float rise = drop / 20.f;
        for (int flight : {0, 1}) {
            const V start = top - V(0, 10 * rise, 10 * run + landing) * float(flight);
            for (int j = 0; j < 10; ++j) {
                const V step = start - V(0, (j + 1) * rise, (j + 0.5f) * run);
                box(step - up * 0.095f, {width, 0.091f, 0.16f}, concrete, Finish::CastStone);
                box(step, {width + 0.025f, 0.035f, 0.174f}, cream, Finish::CastStone);
            }
            const float length = 10 * glm::length(P(run, rise));
            for (float side : {-width, width}) {
                const V centre = start + V(side, -rise * 5, -run * 5);
                for (float h : {-0.18f, 0.91f})
                    board(centre + up * h, {length * 0.5f + 0.025f, h < 0 ? 0.175f : 0.038f, 0.054f},
                          h < 0 ? trim : wood, 1.570796f, -std::atan2(rise, run));
                for (int j = 0; j <= 10; j += 2)
                    box(start + V(side, 0.36f - j * rise, -j * run), {0.036f, 0.56f, 0.036f}, trim, Finish::Joinery);
            }
        }
        const V mid = top - V(0, 10 * rise, 10 * run + landing * 0.5f);
        box(mid - up * 0.088f, {width + 0.06f, 0.119f, landing * 0.5f}, cream, Finish::CastStone);
        for (float side : {-width, width}) {
            box(mid + V(side, 0.91f, 0), {0.044f, 0.038f, landing * 0.5f}, wood, Finish::Joinery);
            box(mid + V(side, -drop * 0.25f, 0), {0.119f, drop * 0.25f, 0.126f}, concrete, Finish::CastStone);
        }
    }

    // Stepped villa with an offset stair core and a shaded courtyard.
    void villa(V p) {
        ++homes;
        constexpr V lime{0.7f, 0.667f, 0.59f}, cedar{0.205f, 0.107f, 0.055f};
        footprints.push_back({{p.x, p.z}, {9.8f, 5.6f}, p.y + 9.9f, lime});
        for (int j = 0; j < 3; ++j) {
            const float w = j == 0 ? 9.8f : j == 1 ? 8.1f : 4.15f;
            const V floor = p + V(j == 0 ? 0.f : j == 1 ? 0.76f : 3.64f, 3.37f * j, j == 2 ? 1.88f : 0.f);
            const float d = j == 2 ? 3.29f : 4.7f;
            obstacles.push_back({floor + V(0, 1.65f, -1.4f), {w + 0.54f, 1.78f, d + 2.f}});
            const V front = floor + V(0, 0, -d);
            box(floor + V(0, 1.61f, 1.92f), {w, 1.67f, d - 1.92f}, lime * 0.64f, Finish::RenderedWall);
            box(front + V(0, 3.f, 1.88f), {w, 0.16f, 1.92f}, lime * 0.64f, Finish::RenderedWall);
            box(floor + V(0, 0.06f, -1.47f), {w + 0.45f, 0.125f, d + 1.91f}, lime, Finish::Flagstone);
            box(floor + V(0, -0.094f, -1.42f), {w + 0.32f, 0.037f, d + 1.86f}, cedar, Finish::Joinery);
            box(floor + V(0, 3.26f, -0.67f), {w + 0.53f, 0.119f, d + 1.27f}, trim, Finish::Joinery);
            box(floor + V(0, 3.12f, -0.74f), {w + 0.39f, 0.035f, d + 1.21f}, cedar, Finish::Joinery);
            if (j == 1) {
                box(front + V(0, 3.21f, -2.58f), {w + 0.19f, 0.141f, 0.79f}, trim, Finish::Joinery);
                box(front + V(0, 3.067f, -2.54f), {w + 0.08f, 0.029f, 0.76f}, cedar, Finish::Joinery);
            }
            const int bays = j == 2 ? 1 : 3;
            const float span = w / bays;
            for (int i = 0; i < bays; ++i) {
                const V bay = front + V((2 * i + 1 - bays) * span, 0.19f, 0);
                suite(bay, span, 3 * j + i);
                sliders(bay, span - 0.24f, j == 2 ? 5 : 4, true);
                if (i > 0) box(bay + V(-span, 1.47f, -0.17f), {0.25f, 1.47f, 0.23f}, lime, Finish::RenderedWall);
                if (j == 1 && i != 1) {
                    const auto awning = walls.vertices.size();
                    const V fabric(0.241f, 0.339f, 0.124f);
                    part(walls, bay + V(0, 2.56f, -0.81f), {0.92f, 0.024f, span - 0.08f}, fabric, 1.570796f, 0.32f);
                    box(bay + V(0, 2.18f, -1.68f), {span - 0.08f, 0.104f, 0.022f}, fabric * 0.76f);
                    finish(awning, Finish::Canvas);
                }
            }
            for (float side : {-1.f, 1.f}) {
                const V end = floor + V(side * w, 0, 0);
                for (float z : {-2.f, 1.1f}) {
                    part(glass, end + V(0, 1.61f, z), {0.05f, 1.19f, 1.24f}, panes);
                    box(end + V(0, 1.61f, z), {0.098f, 1.2f, 0.032f}, dark, Finish::CastMetal);
                }
                box(end + V(0, 1.64f, -d - 0.27f), {0.19f, 1.54f, 0.36f}, lime, Finish::RenderedWall);
                if (j < 2) {
                    const V post = front + V(side * 7.11f, 1.65f, -2.95f);
                    box(post, {0.136f, 1.59f, 0.148f}, lime, Finish::RenderedWall);
                    box(post + up * 1.49f, {0.174f, 0.087f, 0.184f}, cream, Finish::CastStone);
                    box(post - up * 1.35f, {0.174f, 0.143f, 0.184f}, concrete, Finish::CastStone);
                }
                if (j > 0) box(end + V(0, 0.63f, -d - 1.6f), {0.11f, 0.51f, 1.63f}, lime, Finish::RenderedWall);
            }
            if (j > 0) {
                const V edge = front + V(0, 0.19f, -3.15f);
                if (j == 1) {
                    const float gate = 6.32f;
                    for (float sign : {-1.f, 1.f}) {
                        const float end = sign * w, start = gate + sign * 1.08f;
                        rail(edge + V(0.5f * (start + end), 0, 0), 0.5f * std::abs(end - start));
                    }
                    gardenStairs(edge + V(gate, 0, -0.23f), 3.37f + 0.19f + 0.076f - 0.091f);
                } else
                    rail(edge, w);
                const V trough = front + V(j == 1 ? 1.53f : -2.35f, 0.95f, -3.34f);
                const float width = j == 1 ? 1.94f : 1.41f;
                planter(trough, width, 0.204f, 0.172f, cream, 1.53f, {0.88f, 0.034f, 0.153f});
            }
            if (j == 1) {
                for (float x : {-5.62f, -4.59f}) lounger(front + V(x, 0.19f, -1.53f), 0.12f, cedar);
                for (int i = 0; i < 13; ++i)
                    box(front + V(2.42f + i * 0.154f, 1.64f, -2.62f), {0.037f, 1.49f, 0.105f}, cedar, Finish::Joinery);
            }
        }
        // A striped cloth draped over the rail, with a shorter return on the inside.
        const V cloth = p + V(-2.04f, 4.57f, -7.85f);
        for (int i = 0; i < 9; ++i) {
            const V at = cloth + V(i * 0.096f, 0, 0.011f * std::sin(2.1f * i));
            const V hue = i % 2 == 0 ? trim : V(0.042f, 0.174f, 0.23f);
            box(at - up * 0.023f, {0.049f, 0.015f, 0.093f}, hue);
            box(at + V(0, -0.37f, -0.086f), {0.049f, 0.35f, 0.017f}, hue);
            box(at + V(0, -0.23f, 0.086f), {0.049f, 0.21f, 0.017f}, hue);
        }
        // Warm downlights in the two shaded galleries.
        for (float x : {-4.96f, 0.11f, 5.83f}) {
            sconces.push_back({p + V(x, 2.98f, -5.99f)});
            sconces.push_back({p + V(x, 6.34f, -6.31f)});
        }
        // An outdoor dining table and a bench along the ground-floor gallery.
        box(p + V(-2.81f, 0.96f, -6.42f), {1.78f, 0.057f, 0.49f}, wood, Finish::Joinery);
        for (float side : {-1.f, 1.f}) {
            box(p + V(-2.81f + side * 1.31f, 0.55f, -6.42f), {0.09f, 0.39f, 0.36f}, wood, Finish::Joinery);
            for (int i = 0; i < 4; ++i) {
                const V seat = p + V(-4.1f + i * 0.86f, 0.6f, -6.42f + side * 0.79f);
                box(seat, {0.247f, 0.061f, 0.22f}, cream, Finish::CastStone);
                box(seat + V(0, 0.21f, side * 0.24f), {0.249f, 0.24f, 0.036f}, wood, Finish::Joinery);
                for (float s : {-1.f, 1.f})
                    box(seat + V(s * 0.21f, -0.22f, 0), {0.026f, 0.21f, 0.196f}, wood, Finish::Joinery);
            }
        }
        // Double-height stair screen, side terrace, parapet and rooftop plant.
        box(p + V(-9.24f, 3.36f, -3.6f), {1.31f, 3.48f, 3.54f}, concrete, Finish::CastStone);
        for (int i = 0; i < 16; ++i)
            box(p + V(-10.49f + i * 0.166f, 3.4f, -7.23f), {0.044f, 3.37f, 0.11f}, cedar, Finish::Joinery);
        rail(p + V(3.64f, 10.12f, -3.17f), 4.56f);
        for (float dx : {-0.92f, 8.2f}) rail(p + V(dx, 10.12f, 1.38f), 4.55f, true);
        const V base = p + V(-4.3f, 6.91f, -0.53f);
        const auto fabric = walls.vertices.size();
        box(base + up * 1.17f, {0.043f, 1.19f, 0.043f}, dark, Finish::CastMetal);
        for (int j = 0; j < 8; ++j)
            face(base + up * 2.71f, base + up * 2.17f + radial(j * 0.785398f) * 2.12f,
                 base + up * 2.17f + radial((j + 1) * 0.785398f) * 2.12f,
                 V(0.85f, 0.301f, 0.048f) * (j % 2 ? 0.86f : 1.f));
        finish(fabric, Finish::Canvas);
        for (float x : {-5.85f, -4.76f}) lounger(p + V(x, 6.92f, -1.3f), 0.18f, concrete);
        for (float x : {2.2f, 4.1f}) {
            box(p + V(x, 10.48f, 2.92f), {0.72f, 0.36f, 0.56f}, concrete, Finish::CastStone);
            for (int i = 0; i < 7; ++i)
                box(p + V(x, 10.24f + i * 0.08f, 2.35f), {0.62f, 0.022f, 0.025f}, dark, Finish::CastMetal);
        }
        for (float side : {-1.f, 1.f}) {
            box(p + V(side * 8.46f, 0.62f, -6.47f), {1.31f, 0.45f, 0.39f}, lime, Finish::RenderedWall);
            for (int i = -2; i <= 2; ++i)
                garden(p.x + side * 8.46f + 0.44f * i, p.z - 6.49f, p.y + 0.54f, 0.14f, false);
        }
    }

    // Freeform pool. The coping follows the water's actual contour.
    void poolDeck(V p, bool chairs = true) {
        const auto point = [p](int i, float border) {
            const float a = 6.283185f * i / 56.f;
            const float x = std::cos(a), z = std::sin(a);
            return p + V(x * (5.13f + border), 0, z * (2.34f + border) * (1.f + 0.22f * x) - 0.58f * x * x);
        };
        for (int i = 0; i < 56; ++i) {
            const V a = point(i, 0), b = point(i + 1, 0), c = point(i, 0.31f), d = point(i + 1, 0.31f);
            face(a, b, c, trim);
            face(c, d, b, cream);
            const auto idx = std::uint32_t(pools.vertices.size());
            for (V v : {p, b, a}) {
                const P local((v.x - p.x) / 5.13f, (v.z - p.z) / 2.34f);
                pools.vertices.push_back({v - up * 0.018f, up, local, glm::vec4(0.012f, 0.158f, 0.185f, 1)});
            }
            pools.indices.insert(pools.indices.end(), {idx, idx + 1, idx + 2});
        }
        if (chairs)
            for (int i = 0; i < 3; ++i) lounger(p + V(6.1f + i * 1.21f, -0.04f, 0.7f), 0.22f, {0.026f, 0.148f, 0.162f});
    }

    // The quay bulges around the garden, returning flush at the stairs.
    // Share its footprint between the wall, planting and broken revetment.
    static float quay(float dx, float width, int style) {
        const float u = glm::clamp((dx + 0.5f * width) / (width - 4.62f), 0.f, 1.f);
        const float arc = 4.f * u * (1.f - u);
        return -(style == 0 ? 3.65f : style == 1 ? 1.13f : 2.26f) * arc * (0.62f + 0.73f * u);
    }
    void seawall(V p, float width, int style) {
        Rim rim;
        for (int j = 0; j <= quaySteps; ++j) {
            const float dx = (width - 4.62f) * float(j) / quaySteps - width * 0.5f;
            rim[j] = p + V(dx, style == 1 ? 0.082f : 0.f, quay(dx, width, style));
        }
        if (style == 1) revetments.push_back(rim);
        // Closed section from the submerged foot up to the coping and back
        // across the terrace. Weathering uses the section's vertical UV.
        for (int j = 0; j < quaySteps; ++j) {
            const V a = rim[j], b = rim[j + 1];
            const V out = glm::normalize(glm::cross(up, b - a));
            const V c(a.x, p.y, p.z + 0.27f), d(b.x, p.y, p.z + 0.27f);
            const float h = style == 1 ? 0.31f : 0.57f;
            const float shade = 0.88f + 0.093f * std::sin(j * 3.79f + p.x);
            const auto strip = [&](V lo, V hi, V back, V far, V normal, V hue) {
                const auto k = std::uint32_t(walls.vertices.size());
                walls.vertices.push_back({lo, normal, {0, 0}, glm::vec4(hue, 1)});
                walls.vertices.push_back({hi, normal, {0, 1}, glm::vec4(hue, 1)});
                walls.vertices.push_back({back, normal, {1, 0}, glm::vec4(hue, 1)});
                walls.vertices.push_back({far, normal, {1, 1}, glm::vec4(hue, 1)});
                join(walls, k, 2);
            };
            if (style == 1) {
                // The stone bank shares this exact edge with the paving.
                strip(a, c + up * 0.082f, b, d + up * 0.082f, up, concrete);
                continue;
            }
            strip(a - up * 3.3f, a + up * h, b - up * 3.3f, b + up * h, out, cream * shade);
            finish(walls.vertices.size() - 4, Finish::TideWall);

            strip(a + up * 0.086f, c + up * 0.086f, b + up * 0.086f, d + up * 0.086f, up, {0.32f, 0.305f, 0.22f});
            const float angle = -std::atan2(b.z - a.z, b.x - a.x);
            const float span = glm::length(b - a) * 0.5f;
            const V centre = (a + b) * 0.5f;
            part(walls, centre + up * h - out * 0.083f, {span + 0.013f, 0.075f, 0.202f}, trim * shade, angle);
            part(walls, centre + up * (0.5f * h) - out * 0.135f, {span + 0.012f, h * 0.5f, 0.129f}, cream * shade,
                 angle);
            // The old outer grade beam stands proud of its support piers.
            // Darken the recessed face under the lip and leave a joint at each pour.
            const auto coping = walls.vertices.size();
            part(walls, centre - up * 0.46f + out * 0.066f, {span - 0.007f, 0.254f, 0.144f}, concrete * shade, angle);
            part(walls, centre - up * 0.737f + out * 0.049f, {span, 0.023f, 0.054f}, dark, angle);
            if (j % 3 == 0) {
                part(walls, centre - up * 1.63f + out * 0.038f, {0.264f, 0.924f, 0.126f}, concrete * 0.67f, angle);
                part(walls, centre - up * 0.8f + out * 0.069f, {0.313f, 0.086f, 0.124f}, concrete * 0.79f, angle);
            }
            finish(coping, Finish::TideWall);
            if (j % 5 == 1) {
                if (j == 6 || j == 16) sconces.push_back({centre - up * 0.46f + out * 0.307f});
                part(walls, centre - up * 0.46f + out * 0.222f, {0.126f, 0.074f, 0.028f}, dark, angle);
                part(walls, centre - up * 0.37f + out * 0.228f, {0.177f, 0.022f, 0.047f}, concrete, angle);
            }
        }
    }

    // Tile around the two palm wells on either side of the sun loungers.
    void terrace(V p, float half, int style) {
        const auto pave = [&](float left, float right, float start, float end) {
            box(p + V((left + right) * 0.5f, 0.025f, (start + end) * 0.5f),
                {(right - left) * 0.5f, 0.066f, (end - start) * 0.5f}, V(0.47f, 0.404f, 0.307f));
        };
        const float side = half - 0.31f;
        if (style != 1) {
            pave(-side, side, 0.1f, 11.2f);
            return;
        }
        // Snap the openings to whole courses of the world-space tile in masonry().
        const float left = std::round((p.x - 7.3f) * 0.86f) / 0.86f - p.x;
        const float right = left + 2.f / 0.86f;
        pave(-side, left, 0.1f, 11.2f);
        pave(right, side, 0.1f, 11.2f);
        float start = 0.1f;
        for (float near : {2.35f, 8.44f}) {
            const float a = std::round((p.z + near) * 1.64f) / 1.64f - p.z, b = a + 3.f / 1.64f;
            pave(left, right, start, a);
            start = b;
            const V centre = p + V((left + right) * 0.5f, 0, (a + b) * 0.5f);
            palmWells.emplace_back(centre.x, centre.z);
            const float w = (right - left) * 0.5f, d = (b - a) * 0.5f;
            box(centre + up * 0.05f, {w, 0.032f, d}, {0.085f, 0.043f, 0.019f}, Finish::Mulch);
            for (float sign : {-1.f, 1.f}) {
                box(centre + V(sign * (w - 0.06f), 0.09f, 0), {0.06f, 0.05f, d}, concrete);
                box(centre + V(0, 0.09f, sign * (d - 0.06f)), {w - 0.12f, 0.05f, 0.06f}, concrete);
            }
        }
        pave(left, right, start, 11.2f);
    }

    void lot(float x, float width, int style) {
        const float front = setback(x), half = width * 0.5f;
        const V p(x, grade, front);
        // Cap and face of the retaining wall, with a flight of steps to each float.
        box({x, -0.44f, (front - 82.f) * 0.5f}, {half, 2.065f, (-82 - front) * 0.5f}, concrete);
        seawall(p, width, style);
        if (style != 1)
            for (float a : {-0.33f, 0.176f}) {
                const float dx = a * width + 0.71f * std::cos(x);
                const V at = p + V(dx, style == 1 ? 0.48f : 0.76f, quay(dx, width, style) - 0.035f);
                cascade(at, style == 0 ? 1.66f : 1.11f, 1.62f, style == 2 ? cream : V(0.64f, 0.032f, 0.103f));
            }
        box(p + V(half - 0.77f, 0, 0), {0.77f, 0.16f, 0.31f}, cream);
        terrace(p, half, style);
        if (style == 2 && x < 0) {
            const V pier = p + V(-1.77f, 0, -2.36f);
            sundeck = pier + V(0, 0.224f, -0.11f);
            for (float dx : {-8.f, -6.8f, 5.2f, 6.44f}) lounger(pier + V(dx, 0.234f, 0), 0.24f, cream);
        }
        const float jet = x + half - 3.2f;
        for (int j = 0; j < 7; ++j)
            box({jet, grade + 0.05f - j * 0.15f, front - 0.15f - j * 0.34f}, {1.25f, 0.118f, 0.19f}, cream);
        const float length = rng.uniform(6.f, 14.f);
        jetty({jet, 0.68f, front - 2.5f}, length);
        if (style == 0 || x > 60.f) berths.emplace_back(jet, front - length - 6.35f);
        for (int j = 0; j < 64; ++j) {
            const float dx = rng.uniform(-half, half);
            if (std::abs(x + dx - jet) < 1.76f) continue;
            stones.push_back({x + dx, rng.uniform(-0.49f, 0.37f),
                              front + quay(dx, width, style) - rng.uniform(0.21f, 1.87f) - (style == 1 ? 2.45f : 0.f)});
        }
        const float w = width * rng.uniform(0.19f, 0.24f);
        const V base(x, grade + 0.076f, front + 17.9f);
        if (style == 0) {
            villa(base);
            poolDeck(p + V(0.5f, 0.141f, 5.4f), false);
        } else {
            const float dx = x < 0 ? -2.41f : 1.75f;
            home(base + V(dx, 0, style == 1 ? 1.96f : 0.f), w, 5.3f, 2, style, true);
            const float side = x < 0 ? 1.f : -1.f;
            const V wing = base + V(dx + side * (w + 2.35f), 0, 1.3f);
            obstacles.push_back({wing + up * 1.63f, {2.41f, 1.63f, 4.55f}});
            box(wing + up * 1.63f, {2.41f, 1.63f, 4.55f}, cream * 0.83f);
            hip(wing + up * 3.34f, 2.96f, 5.14f, style == 1 ? tile : concrete * 0.44f);
            sliders(wing + V(0, 0.08f, -4.55f), 1.99f, 3);
            if (style == 1)
                pergola(base + V(dx, 0, -6.12f), 3.7f, 1.88f, 2.75f);
            else {
                const V water = p + V(-0.49f, 0.142f, 5.75f);
                poolDeck(water);
                if (x < 0) {
                    floatAt = water + V(1.86f, -0.018f, 0.64f);
                    // The flower boxes flank the walk, sheltered by the balcony.
                    for (float end : {-1.f, 1.f}) {
                        const V boxAt = water + V(4.44f * end, 0.26f, 4.27f);
                        planter(boxAt, 2.32f, 0.29f, 0.44f, cream * 0.91f, 0.51f,
                                end < 0 ? V(0.98f, 0.19f, 0.26f) : V(0.84f, 0.045f, 0.13f), true);
                    }
                }
            }
        }
        if (style != 0) {
            const V pole = p + V(0, 0, 10.97f);
            box(pole + up * 1.34f, {0.041f, 1.38f, 0.041f}, dark);
            box(pole + up * 2.71f, {0.102f, 0.059f, 0.102f}, dark);
            box(pole + up * 2.96f, {0.164f, 0.031f, 0.164f}, dark);
            sconces.push_back({pole + up * 2.85f});
        }
        const V parasol = p + V(-6.43f, 0, 6.28f);
        box(parasol + up * 1.35f, {0.046f, 1.35f, 0.046f}, dark);
        const auto canopy = walls.vertices.size();
        for (int j = 0; j < 10; ++j)
            face(parasol + up * 3.07f, parasol + up * 2.53f + radial(j * 0.628319f) * 1.74f,
                 parasol + up * 2.53f + radial((j + 1) * 0.628319f) * 1.74f,
                 (style == 0 ? V(0.81f, 0.387f, 0.074f) : cream) * (j % 2 ? 0.83f : 1.f));
        finish(canopy, Finish::Canvas);
        for (float offset : {-0.77f, 0.77f})
            lounger(parasol + V(offset, 0.105f, 0.11f), -0.23f, style == 1 ? concrete : wood);
        box(p + V(-half + 0.1f, 0.47f, 13.3f), {0.105f, 0.49f, 13.3f}, cream);
        for (int j = 0; j < 18; ++j) garden(x - half + 1.21f, front + 0.94f + 1.56f * j, grade - 0.54f, 0.22f, false);
        for (int j = 0; j < 5; ++j) {
            const float side = j % 2 == 0 ? 1.f : -1.f;
            const P at{x + side * (half - rng.uniform(1.6f, 3.8f)), front + rng.uniform(3.f, 23.f)};
            garden(at.x, at.y, grade, rng.uniform(0.71f, 1.49f), j != 3);
        }
        if (style == 1) {
            const P well = palmWells[palmWells.size() - 2];
            garden(well.x, well.y, grade, 1.15f);
        } else
            garden(x - (style == 0 ? 10.3f : 5.67f), front + 2.5f, grade, style == 0 ? 0.93f : 1.15f);
        if (style != 1) garden(x + 9.16f, front + 1.97f, grade, 0.83f);
        // Hedges, low sea grapes and garden fences soften the seawall.
        for (int j = 0; j < 32; ++j) {
            const float dx = -half + 0.72f + j * (width - 5.7f) / 32.f;
            const float z = front + quay(dx, width, style) + 1.15f + 0.21f * std::sin(dx * 0.52f);
            if (style == 0 || dx < -5 || dx > 1.86f) {
                // At the cottages the quay is a through walk. Turn the low
                // sea grapes inland along the two side borders instead.
                const float side = dx < 0 ? -1.f : 1.f;
                const P at = style == 1 ? P(x + side * (half - 4.1f + 0.18f * std::sin(j * 3.8f)),
                                            front + 3.1f + (dx < 0 ? j : 31 - j) * 0.81f)
                                        : P(x + dx, z);
                garden(at.x, at.y, grade - 0.55f, 0.174f + 0.043f * std::cos(j * 4.f), false);
            }
            if (j > 3 && j < 28 && j % 2 == 0 && style != 1 && (style != 0 || dx < 0))
                garden(x + dx, front + 0.76f, grade - 0.54f, 0.24f + 0.057f * std::cos(j * 1.6f), false);
            if (j % 6 == 2 && style != 1)
                garden(x + dx, z + 0.39f, grade - 0.04f, 0.31f + 0.10f * std::sin(x + j), true);
        }
        for (float side : {-1.f, 1.f}) {
            const float dx = side * (half - 4.9f);
            garden(x + dx, front + 12.9f, grade, 1.04f, false);
            garden(x + dx, front + 4.4f, grade, 0.62f, false);
            for (int j = 0; j < 8; ++j)
                garden(x + dx + 0.62f * std::cos(2.f * j), front + 3.1f + j * 1.08f, grade - 0.54f, 0.31f, false);
        }
        if (style == 1) {
            const V lawn = p + V(1.9f, 0.11f, 5.87f);
            constexpr V extent{5.52f, 0.02f, 3.73f};
            const float stride = 2.f * extent.z / 8;
            for (int i = 0; i < 8; ++i)
                box(lawn + V(-4.11f, 0.037f, (i - 3.5f) * stride), {0.68f, 0.023f, 0.4f}, concrete);
            const P rear = palmWells.back();
            garden(rear.x, rear.y, grade, 0.61f);
            garden(lawn.x + extent.x - 0.8f, lawn.z + extent.z - 0.84f, grade, 0.61f);
            const auto first = walls.vertices.size();
            box(lawn, extent, {0.103f, 0.141f, 0.059f});
            for (auto k = first; k < walls.vertices.size(); ++k) walls.vertices[k].color.a = 0.5f;
            // Keep the entire bed and both roots on turf, including the
            // widest lobe of the border and the plants overhanging it.
            const V bed = lawn + V(1.59f, 0.044f, 0);
            garden(bed.x + 0.78f, bed.z + 1.16f, grade, 0.71f, false);
            garden(bed.x - 0.63f, bed.z - 1.31f, grade, 1.15f);
            const auto edge = [&](int k) {
                const float a = 6.283185f * k / 32.f;
                const float r = 1.f + 0.091f * std::sin(3 * a + x) + 0.059f * std::cos(5 * a);
                return V(1.94f * r * std::cos(a) + 0.61f * std::sin(a), 0, (extent.z - 1.36f) * r * std::sin(a));
            };
            for (int k = 0; k < 32; ++k) {
                const V a = bed + edge(k), b = bed + edge(k + 1);
                const auto soil = walls.vertices.size();
                face(bed + up * 0.055f, a, b, V(0.102f, 0.063f, 0.036f));
                finish(soil, Finish::Mulch);
                beam(a, b, 0.044f, wood * 0.82f, Finish::Timber);
                if (k % 2 == 0) {
                    const V plant = bed + edge(k) * (0.66f + 0.15f * std::sin(k * 3.97f));
                    beds.emplace_back(plant.x, plant.z);
                }
            }
        }
    }

    void mast(V p, float h) {
        for (float s : {-1.f, 1.f}) box(p + V(0.28f * s, h * 0.5f, 0), {0.065f, h * 0.5f, 0.077f}, concrete);
        for (float t = 1; t < h; t += 1.34f)
            part(walls, p + up * t, {0.038f, 0.79f, 0.043f}, dark, 0.f, 0.42f * std::sin(t * 2.35f));
        for (float t : {0.68f, 0.93f}) {
            box(p + up * h * t, {1.14f, 0.085f, 0.11f}, dark);
            for (float s : {-1.f, 1.f}) box(p + V(1.09f * s, h * t, 0), {0.11f, 0.93f, 0.23f}, cream);
        }
    }
    // Approximate the fraction of visible sky on the terrace floor.
    // Stamp treetops and structures at two radii to soften contact shadows.
    Result<TextureId> shelter(Scene& scene) const {
        // Keep in sync with islandUV. Two texels per metre across the island,
        // one and a half along it, including the last bend of the key.
        constexpr int width = 1280, height = 2048;
        constexpr P density(2, 1.5f);
        std::vector<std::byte> texels(width * height * 4, std::byte{255});
        const auto shade = [&](P pos, P half, float radius, float strength, int channel = 0) {
            const P centre = (pos + P(192, 152)) * density;
            const P extent = (half + P(radius)) * density;
            for (int y = std::max(0, int(centre.y - extent.y)); y < std::min(height, int(centre.y + extent.y) + 1); ++y)
                for (int x = std::max(0, int(centre.x - extent.x)); x < std::min(width, int(centre.x + extent.x) + 1);
                     ++x) {
                    const P dist = glm::max(P(0), glm::abs(P(x + 0.5f, y + 0.5f) - centre) / density - half);
                    const float mask = glm::max(0.f, 1.f - glm::length(dist) / radius);
                    auto& b = texels[std::size_t(y * width + x) * 4 + channel];
                    b = std::byte(std::max(35, int(std::to_integer<int>(b) * (1.f - mask * mask * strength))));
                }
        };
        for (auto g : gardens) {
            shade(g.at, P(0.f), g.scale * (g.palm ? 5.4f : 6.4f), g.palm ? 0.39f : 0.69f);
            shade(g.at, P(0.12f), g.scale * 1.12f, 0.71f);
            // The higher slices hold only the cover still overhead at four and eight metres.
            const float top = g.scale * (g.palm ? 12.f : 8.f);
            for (int k : {1, 2}) {
                const float cover = glm::smoothstep(k * 4.f, k * 4.f + 3.f, top);
                if (cover > 0.f) shade(g.at, P(0.f), g.scale * 7.3f, cover * (g.palm ? 0.33f : 0.57f), k);
            }
        }
        // The inverse of the unused alpha channel stores the lamplight
        // footprint. It follows the actual fixtures, including missing ones.
        for (const auto& lamp : streetLights) shade(lamp, P(0.64f), 8.56f, 0.97f, 3);
        for (const auto& step : beachPaths) shade(step, P(0.26f), 1.66f, 0.73f, 3);
        for (const auto& footprint : footprints) shade(footprint.at, footprint.half, 2.6f, 0.73f);
        return scene.addTexture(
            {.width = width, .height = height, .pixels = texels, .srgb = false, .name = "terrace shade"});
    }
    struct Footprint {
        P at, half;
        float top;
        V tint;
    };
    std::vector<Footprint> footprints;
    std::vector<P> beachPaths, beachGates;

    // The facade shader fills the panes behind the casings. UVs count bays and storeys.
    MeshData facades;
    int buildings = 0;
    struct Sconce {
        V position;
        bool emissiveGlass = false;
    };
    std::vector<Sconce> sconces;
    // Reserve negative bay coordinates for fixtures in the same facade draw.
    void fixture(V p, V half, V tint) {
        const auto first = facades.vertices.size();
        part(facades, p, half, tint);
        for (auto k = first; k < facades.vertices.size(); ++k) facades.vertices[k].uv = {0, -2};
    }
    void wing(V p, float w, float d, int floors, V tint, int style, float frontSide = 0.f) {
        const bool openings = frontSide != 0.f;
        footprints.push_back({{p.x, p.z}, {w, d}, p.y + 3.18f * floors, tint});
        const float h = floors * 3.18f;
        obstacles.push_back({p + up * (0.5f * h), {w + 0.42f, 0.5f * h + 0.3f, d + 0.47f}});
        if (openings) {
            box(p + up * (0.5f * h - 0.18f), {w - 0.31f, 0.5f * h + 0.18f, d - 0.31f}, dark, Finish::RenderedWall);
        } else {
            const auto first = facades.vertices.size();
            part(facades, p + up * (0.5f * h - 0.29f), {w, 0.5f * h + 0.29f, d}, tint);
            for (auto k = first; k < facades.vertices.size(); ++k) {
                auto& v = facades.vertices[k];
                const V q = v.position - p;
                const bool end = std::abs(v.normal.x) > 0.5f;
                const float half = end ? d : w;
                const float bays = std::max(2.f, std::round(half * (style == 1 ? 0.48f : 0.69f)));
                v.uv = {0.5f * (1.f + (end ? q.z : q.x) / half) * bays, q.y / 3.18f};
                v.color.a = float(style) * 0.25f;
            }
        }
        const V top = p + up * h;
        if (style == 0) {
            const bool red = rng.uniform() < 0.53f;
            if (openings) {
                // Preserve the hip pitch draw for subsequent lots.
                (void)rng.uniform();
                plot(p, frontSide * 1.57079633f, [&] {
                    cottageRoof(top, d, w, red ? V(0.254f, 0.167f, 0.127f) : V(0.143f, 0.175f, 0.188f), tint);
                });
            } else
                hip(top, w + 0.39f, d + 0.44f, red ? tile * 0.78f : concrete * 0.46f);
            return;
        }
        const V edge = glm::mix(tint, trim, 0.42f);
        box(top, {w + 0.31f, 0.18f, d + 0.34f}, edge, Finish::CastStone);
        box(top + up * 0.185f, {w - 0.22f, 0.024f, d - 0.22f}, concrete * 0.69f, Finish::Flagstone);
        if (floors >= 4) {
            const float side = style == 1 ? -1.f : 1.f;
            const V core = top + V(side * w * 0.44f, 0, d * 0.32f);
            box(core + up * 1.24f, {w * 0.32f, 1.34f, 2.45f}, tint, Finish::RenderedWall);
            box(core + up * 2.61f, {w * 0.32f + 0.15f, 0.11f, 2.63f}, edge, Finish::CastStone);
            if (style == 1) {
                box(core + up * 4.4f, {0.069f, 1.8f, 0.07f}, dark);
                if (floors >= 6) fixture(core + up * 6.26f, {0.136f, 0.163f, 0.136f}, {1.f, 0.024f, 0.011f});
            }
            if (floors > 4 && style != 2 && int(p.z) % 3 != 0) {
                const V accent = style == 3 ? V(0.23f, 0.68f, 0.89f) : V(0.98f, 0.413f, 0.126f);
                for (float dx : {0.28f, 0.62f})
                    fixture(p + V(side * (w - dx), h * 0.57f, -d - 0.77f), {0.063f, 0.375f * h, 0.046f}, accent);
            }
            for (float s : {-1.f, 1.f})
                box(p + V(s * (w - 0.46f), h * 0.5f, -d - 0.31f), {0.39f, h * 0.5f, 0.43f}, tint * 0.83f);
        }
        if (p.z < 430 || floors > 4) {
            const float run = std::sin(p.x + 0.41f * p.z);
            for (float x : {-0.41f, -0.02f}) {
                if (x < -0.4f && run > 0.38f) continue;
                const V vent = top + V((x + run * 0.31f) * w, 0.64f, d * 0.52f * std::cos(p.z));
                box(vent, {0.72f, 0.48f, 0.82f}, concrete, Finish::CastStone);
                box(vent + up * 0.485f, {0.51f, 0.02f, 0.49f}, dark);
            }
        }
        if (style != 1 && style != 3) return;
        for (int j = 1; j < floors; ++j) {
            const V ledge = p + V(0, j * 3.18f, -d);
            const float span = w * (style == 1 ? 1.f : 0.53f);
            const float dx = style == 1 ? 0.f : w * 0.34f;
            box(ledge + V(dx, 0, -0.66f), {span, 0.126f, 0.76f}, edge, Finish::CastStone);
            box(ledge + V(dx, 0.51f, -1.32f), {span, 0.38f, 0.084f}, tint * 0.82f);
            if (style == 1) {
                box(ledge + V(-w - 0.48f, 0, 0), {0.52f, 0.126f, d + 1.41f}, edge, Finish::CastStone);
                box(ledge + V(-w - 0.91f, 0.51f, 0), {0.08f, 0.38f, d + 1.41f}, tint * 0.82f);
            }
        }
    }

    // Work in the road plan until the last step. A house gets one rigid
    // transform at its frontage. Only the curbs and paving follow the bend.
    template <class Build>
    void plot(V pivot, float yaw, Build build) {
        const auto w = walls.vertices.size(), g = glass.vertices.size(), f = facades.vertices.size();
        const auto renderStart = plaster.vertices.size(), stoneStart = paving.vertices.size(),
                   boardStart = siding.vertices.size();
        const auto water = pools.vertices.size();
        const auto v = vines.vertices.size(), flowers = hibiscus.size(), shades = diffusers.vertices.size(),
                   clear = glazing.vertices.size();
        const auto first = obstacles.size(), lights = sconces.size();
        build();
        const glm::mat3 rot(glm::rotate(glm::mat4(1), yaw, up));
        for (auto i = first; i < obstacles.size(); ++i) {
            auto& box = obstacles[i];
            box.centre = pivot + rot * (box.centre - pivot);
            box.half = island::extent(rot, box.half);
        }
        const auto turn = [&](MeshData& mesh, std::size_t first) {
            for (auto k = first; k < mesh.vertices.size(); ++k) {
                auto& v = mesh.vertices[k];
                v.position = pivot + rot * (v.position - pivot);
                v.normal = rot * v.normal;
                v.tangent = glm::vec4(rot * V(v.tangent), v.tangent.w);
            }
        };
        turn(plaster, renderStart);
        turn(paving, stoneStart);
        turn(siding, boardStart);
        turn(walls, w);
        turn(glass, g);
        turn(facades, f);
        for (auto j = lights; j < sconces.size(); ++j) {
            auto& pos = sconces[j].position;
            pos = pivot + rot * (pos - pivot);
        }
        turn(pools, water);
        turn(vines, v);
        for (auto j = flowers; j < hibiscus.size(); ++j) {
            auto& bush = hibiscus[j];
            bush.root = pivot + rot * (bush.root - pivot);
            bush.yaw += yaw;
        }
        turn(diffusers, shades);
        turn(glazing, clear);
    }
    static V across(V along) { return glm::cross(up, along); }
    static float bearing(V v) { return std::atan2(v.x, v.z); }
    static V keyPoint(float offset, float z) {
        const float bow = glm::smoothstep(95.f, 150.f, z) * (3.5f * std::sin(z * 0.026f + 0.023f * offset));
        return {axisAt(z) + offset + bow, grade, z};
    }
    static constexpr float branchWidth = 2.71f, turnRadius = 2.4f, cutback = branchWidth + turnRadius;
    // Use the same transverse sections for the roads and all four mouths.
    // Through lanes use X offsets at constant Z, the branches run across them.
    template <class Section>
    void avenue(Section section, int steps, float width, bool main) {
        const auto strip = [&](float dx, float half, float y, V tint, bool slab = false) {
            const float length = glm::distance(section(0.f, dx), section(1.f, dx));
            const float joints = std::round(length / 1.42f) * 1.42f;
            for (int j = 0; j <= steps; ++j) {
                const float t = float(j) / steps;
                const V along = glm::normalize(section(t + 0.001f, dx) - section(t - 0.001f, dx));
                for (float d : {dx - half, dx + half}) {
                    const V q = section(t, d);
                    const float skew = glm::dot(q - section(t, dx), along) * std::min({1.f, 4 * t, 4 * (1 - t)});
                    const P uv = slab ? P(std::abs(d) - width, t * joints + skew) : P(d, width);
                    const auto coat = slab ? Finish::Sidewalk : dx == 0 ? Finish::Avenue : Finish::Plain;
                    walls.vertices.push_back({q + up * y, up, uv, glm::vec4(tint, float(coat) / 8.f)});
                }
                if (!j) continue;
                const auto a = std::uint32_t(walls.vertices.size() - 4);
                walls.indices.insert(walls.indices.end(), {a, a + 2, a + 1, a + 1, a + 2, a + 3});
            }
        };
        strip(0, width, 0.053f, V(0.087f));
        for (float sign : {-1.f, 1.f}) {
            strip(sign * (width + 0.56f), 0.56f, 0.069f, concrete * 0.83f, true);
            strip(sign * (width + 0.07f), 0.092f, 0.073f, cream * 0.78f, true);
            if (main) strip(sign * 0.11f, 0.052f, 0.067f, {0.57f, 0.38f, 0.12f});
        }
    }

    // One asphalt fan per quadrant. UV measures the vector to the centre
    // of the kerb radius so the gutter follows the turn right round.
    void intersection(float spine, float z, float width, bool left, bool right) {
        for (float sx : {-1.f, 1.f})
            for (float sz : {-1.f, 1.f}) {
                const bool open = sx < 0 ? left : right;
                const auto at = [&](float x, float y, float h) {
                    return keyPoint(spine, z + sz * y) + V(sx * x, h, 0);
                };
                const float extent = width + turnRadius;
                const auto asphalt = [&](float x, float y) {
                    const P uv(extent - x, open ? cutback - y : 0.f);
                    walls.vertices.push_back(
                        {at(x, y, 0.053f), up, uv, glm::vec4(V(0.087f), float(Finish::Intersection) / 8.f)});
                };
                const auto start = std::uint32_t(walls.vertices.size());
                asphalt(0, 0);
                asphalt(0, cutback);
                const int count = open ? 16 : 1;
                const auto edge = [&](int i, float inset) {
                    if (!open) return P(width + inset, cutback * (1 - i));
                    const float a = 1.57079633f * i / count;
                    return P(extent, cutback) - (turnRadius - inset) * P(std::cos(a), std::sin(a));
                };
                for (int i = 0; i <= count; ++i) {
                    const P q = edge(i, 0);
                    asphalt(q.x, q.y);
                }
                if (open) asphalt(extent, 0);
                const bool reverse = sx * sz < 0;
                for (auto i = start + 2; i < walls.vertices.size(); ++i)
                    walls.indices.insert(walls.indices.end(), {start, i - 1 + reverse, i - reverse});
                const auto rim = [&](float inner, float outer, float h, V tint) {
                    for (int i = 0; i <= count; ++i) {
                        for (float inset : {inner, outer}) {
                            const P q = edge(i, inset);
                            const float length = open ? 3 * 1.42f : 4 * 1.42f;
                            walls.vertices.push_back({at(q.x, q.y, h),
                                                      up,
                                                      {inset, length * i / count},
                                                      glm::vec4(tint, float(Finish::Sidewalk) / 8.f)});
                        }
                        if (!i) continue;
                        auto a = std::uint32_t(walls.vertices.size() - 4);
                        if (reverse)
                            walls.indices.insert(walls.indices.end(), {a, a + 2, a + 1, a + 1, a + 2, a + 3});
                        else
                            walls.indices.insert(walls.indices.end(), {a, a + 1, a + 2, a + 1, a + 3, a + 2});
                    }
                };
                rim(0, 1.12f, 0.069f, concrete * 0.83f);
                rim(-0.022f, 0.162f, 0.073f, cream * 0.78f);
            }
    }
    // Closed turned parts with separate cap normals. The shaft narrows
    // towards b. Half a sector puts flats at the top of an octagonal sign.
    void turned(V a, V b, float r, float end, V tint, int sides = 12, Finish finish = Finish::Fitting) {
        const V axis = glm::normalize(b - a);
        const V x = glm::normalize(glm::cross(std::abs(axis.y) < 0.9f ? up : V(0, 0, 1), axis));
        const V y = glm::cross(axis, x);
        const float slope = (r - end) / glm::distance(a, b);
        const auto first = std::uint32_t(walls.vertices.size());
        const glm::vec4 color(tint, float(finish) / 8.f);
        for (int j = 0; j < sides; ++j) {
            const float angle = (j + 0.5f) * 6.2831853f / sides;
            const V out = x * std::cos(angle) + y * std::sin(angle);
            const V n = glm::normalize(out + axis * slope);
            const V base = a + r * out, top = b + end * out;
            walls.vertices.push_back({base, n, {}, color});
            walls.vertices.push_back({top, n, {}, color});
            walls.vertices.push_back({base, -axis, {}, color});
            walls.vertices.push_back({top, axis, {}, color});
            const auto u = first + 4 * j, v = first + 4 * ((j + 1) % sides);
            walls.indices.insert(walls.indices.end(), {u, v, u + 1, u + 1, v, v + 1});
            if (j > 0 && j + 1 < sides)
                walls.indices.insert(walls.indices.end(), {first + 2, v + 2, u + 2, first + 3, u + 3, v + 3});
        }
    }

    void stopSign(V foot) {
        const V zinc{0.29f, 0.301f, 0.273f};
        const V front{0, 0, 1}, red{0.58f, 0.027f, 0.011f};
        const V centre = foot + up * 2.35f + front * 0.042f;
        turned(foot, foot + up * 2.63f, 0.038f, 0.038f, zinc);
        turned(foot, foot + up * 0.23f, 0.063f, 0.063f, dark);
        turned(centre, centre + front * 0.013f, 0.418f, 0.418f, zinc, 8);
        turned(centre + front * 0.012f, centre + front * 0.017f, 0.411f, 0.411f, trim, 8);
        turned(centre + front * 0.016f, centre + front * 0.021f, 0.39f, 0.39f, red, 8);
        for (float h : {-0.253f, 0.253f}) {
            const V bolt = centre + up * h;
            turned(bolt, bolt + front * 0.029f, 0.012f, 0.012f, zinc, 8);
        }
        // Single-stroke highway lettering on the face towards the approach.
        const char* text[] = {"413010010213334445361605", "0040", "2026", "103041453616050110", "06003041423303"};
        const int col[] = {0, 1, 1, 2, 3};
        for (int i = 0; i < 5; ++i) {
            const auto at = [&](const char* q) {
                return centre + V((col[i] - 1.5f) * 0.154f + (q[0] - '2') * 0.025f, ('3' - q[1]) * 0.031f, 0.024f);
            };
            for (auto q = text[i]; q[2]; q += 2) {
                const V a = at(q), b = at(q + 2);
                part(walls, (a + b) * 0.5f, {glm::distance(a, b) * 0.5f + 0.007f, 0.014f, 0.004f}, trim, 0,
                     std::atan2(b.y - a.y, b.x - a.x));
            }
        }
    }

    void hydrant(V base) {
        const auto first = walls.vertices.size();
        const V red{0.52f, 0.068f, 0.019f}, iron{0.116f, 0.083f, 0.05f};
        const auto ring = [&](float h, float r, float end, float rise, V color, int sides = 16) {
            turned(base + up * h, base + up * (h + rise), r, end, color, sides);
        };
        ring(0, 0.116f, 0.111f, 0.63f, red);
        ring(-0.006f, 0.181f, 0.17f, 0.070f, iron);
        ring(0.565f, 0.144f, 0.144f, 0.042f, red);
        ring(0.608f, 0.129f, 0.11f, 0.047f, red);
        ring(0.655f, 0.11f, 0.063f, 0.044f, red);
        ring(0.699f, 0.036f, 0.036f, 0.05f, iron, 5);
        for (int i = 0; i < 8; ++i) {
            const V stud = base + radial(i * 0.785398f) * 0.143f;
            turned(stud + up * 0.06f, stud + up * 0.085f, 0.015f, 0.015f, dark, 6);
        }
        const V p = base + up * 0.391f;
        for (V d : {V(-1, 0, 0), V(1, 0, 0), V(0, 0, 1)}) {
            turned(p, p + d * 0.176f, 0.083f, 0.066f, red);
            turned(p + d * 0.169f, p + d * 0.211f, 0.074f, 0.069f, iron);
            turned(p + d * 0.208f, p + d * 0.246f, 0.029f, 0.029f, iron, 5);
            turned(p + d * 0.159f, p + d * 0.17f, 0.079f, 0.079f, red, 20);
            for (int j = 0; j < 8; ++j) {
                const V stud =
                    p + d * 0.203f + 0.052f * (up * std::cos(j * 0.7854f) + across(d) * std::sin(j * 0.7854f));
                turned(stud, stud + d * 0.015f, 0.009f, 0.008f, iron, 6);
            }
        }
        finish(first, Finish::FlakedEnamel);
    }

    // Wind-blown sand banks against the back of the walk. Keep the apron
    // out of driveways and junctions. Loose chips also collect in the gutter.
    void roadChip(V p, float r, Random& scatter) {
        const V x = radial(scatter.uniform(0.f, 6.28f)) * r;
        const V z = across(x) * scatter.uniform(0.44f, 0.87f);
        const V crown = p + up * (r * scatter.uniform(0.29f, 0.69f)) + x * 0.09f;
        const V colour = glm::mix(V(0.068f, 0.051f, 0.038f), V(0.37f, 0.318f, 0.251f), scatter.uniform());
        const std::array<V, 5> rim = {p + x, p + 0.35f * x + z, p - 0.8f * x + 0.61f * z, p - x - 0.46f * z,
                                      p + 0.28f * x - z};
        const std::array<V, 3> top = {crown + 0.42f * x, crown + 0.39f * z - 0.33f * x,
                                      crown - 0.45f * z - 0.22f * x - up * (r * 0.12f)};
        const auto first = walls.vertices.size();
        face(top[0], top[1], top[2], colour);
        for (int j = 0; j < 5; ++j) {
            const int k = j / 2;
            face(rim[j], rim[(j + 1) % 5], top[k], colour * 0.68f);
            if (j % 2 == 0) face(rim[j], top[k], top[(k + 2) % 3], colour * 0.89f);
        }
        finish(first, Finish::Verge);
    }
    void roadGrass(V p, float h, Random& scatter) {
        const auto start = walls.vertices.size();
        const V tint = glm::mix(V(0.087f, 0.143f, 0.024f), V(0.35f, 0.297f, 0.098f), scatter.uniform());
        for (int j = 0; j < 7; ++j) {
            const V d = radial(j * 2.4f + scatter.uniform());
            const V width = across(d) * scatter.uniform(0.003f, 0.009f);
            const V root = p + d * scatter.uniform(0.002f, 0.044f);
            const float rise = h * scatter.uniform(0.36f, 1.19f);
            const V tip = root + d * (h * scatter.uniform(0.42f, 1.24f)) + up * rise;
            const V bend = glm::mix(root, tip, 0.45f) + up * (rise * 0.37f);
            face(root - width, root + width, bend + width, tint * 0.62f);
            face(root - width, bend + width, bend - width, tint * 0.75f);
            face(bend - width, bend + width, tip, tint);
        }
        finish(start, Finish::WildGrass);
    }
    // The west lane is raised on a low bank. Keep the two junctions on
    // the existing grade and run the shoulder into the level ground of the lots.
    void bankRoad(float spine, float start, float end, const std::vector<P>& walks) {
        Random scatter{481275u};
        const auto centre = [&](float z) {
            const float t = (z - start) / (end - start);
            return keyPoint(spine, z) + V(std::sin(t * 3.141593f) * (1.66f + 1.08f * std::sin(t * 9.42f)), 0, 0);
        };
        // One cross section in metres. Tight spacing around the crumbled
        // lip lets the light catch its broken edge at grazing angles.
        static constexpr float offsets[] = {-5.6f,  -4.9f,  -4.1f,  -3.6f,  -3.24f, -3.11f, -3.04f, -3,
                                            -2.94f, -2.72f, -2.31f, -1.69f, -0.83f, 0,      0.83f,  1.69f,
                                            2.31f,  2.72f,  2.94f,  3,      3.04f,  3.11f,  3.24f,  3.6f,
                                            4.1f,   4.9f,   5.6f,   6.6f,   7.7f};
        constexpr int count = int(std::size(offsets));
        struct Section {
            std::array<V, count> point;
            V side;
            float path[2]{};
            V at(float x) const {
                for (int k = 1; k < count; ++k)
                    if (x <= offsets[k])
                        return glm::mix(point[k - 1], point[k], (x - offsets[k - 1]) / (offsets[k] - offsets[k - 1]));
                return point.back();
            }
        };
        const int steps = int(std::ceil((end - start) / 0.23f));
        std::vector<Section> rows(steps + 1);
        const auto first = std::uint32_t(walls.vertices.size());
        for (int j = 0; j <= steps; ++j) {
            const float z = glm::mix(start + cutback, end - cutback, float(j) / steps);
            const float margin = std::min(z - start, end - z) - cutback;
            const float rise = glm::smoothstep(2.9f, 21.f, margin);
            const float blend = glm::smoothstep(2.6f, 8.f, margin);
            const float bank = rise * (0.62f + 0.14f * std::sin(z * 0.16f) + 0.085f * std::sin(z * 0.39f));
            auto& row = rows[j];
            const float turn = glm::smoothstep(0.f, 9.f, margin);
            const V origin = glm::mix(keyPoint(spine, z), centre(z), turn);
            const V ahead = glm::normalize(centre(z + 0.1f) - centre(z - 0.1f));
            row.side = glm::normalize(glm::mix(V(1, 0, 0), across(ahead), turn));
            float run[2]{5.6f, 7.7f};
            // Project the end of each front walk onto the lane. Continue the
            // walk in compacted gravel and soften the drop on that side.
            for (auto q : walks) {
                const V d = V(q.x, grade, q.y) - origin;
                const float acrossLane = glm::dot(row.side, d);
                const int side = acrossLane > 0;
                const float weight = 1.f - glm::smoothstep(0.88f, 2.1f, std::abs(glm::dot(ahead, d)));
                if (weight > row.path[side]) {
                    row.path[side] = weight;
                    run[side] = std::max(4.5f, std::abs(acrossLane) + 0.26f);
                }
            }
            for (float sign : {-1.f, 1.f}) {
                const float wear =
                    std::max(0.f, std::sin(z * 0.73f + sign * 3.6f) + 0.52f * std::sin(z * 2.35f + sign));
                const float drift = blend * (0.062f * std::sin(z * 0.54f + sign) + 0.035f * std::cos(z * 3.6f + sign) +
                                             scatter.uniform(-0.032f, 0.032f) - wear * scatter.uniform(0.047f, 0.158f));
                for (int k = 0; k < count; ++k) {
                    const float x = offsets[k], r = std::abs(x);
                    if ((x < 0) != (sign < 0)) continue;
                    const float lip = glm::smoothstep(2.96f, 3.074f, r);
                    const float foot = x > 0 ? 7.7f : 5.6f;
                    const float path = row.path[x > 0];
                    const float slope = glm::clamp((r - 3.1f) / (foot - 3.1f), 0.f, 1.f);
                    const float toe = glm::mix(glm::smoothstep(3.21f, foot, r), slope, path);
                    const float rut = std::abs(r - 1.6f);
                    const float drop =
                        blend * (0.008f * std::min(r * r, 9.f) + 0.012f * x +
                                 0.016f * glm::smoothstep(0.41f, 0.73f, rut) * (1 - glm::smoothstep(0.8f, 1.05f, rut)) +
                                 lip * (0.037f + wear * 0.028f) + scatter.uniform(-0.016f, 0.016f) * lip);
                    const float shoulder = glm::smoothstep(0.f, 3.8f, margin);
                    const float h = glm::mix(0.053f + bank - drop, -0.035f + 0.052f * path, toe) -
                                    (1 - shoulder) * glm::smoothstep(3.f, 4.f, r) * 0.12f;
                    const float reach = slope * path * (run[x > 0] - foot);
                    const float rough = drift * glm::smoothstep(1.7f, 3.f, r) * (1.f - slope);
                    const float apron = (1.f - turn) * 0.15f * std::min(1.f, r / 3.f);
                    row.point[k] = origin + up * h + row.side * (x + sign * (reach + rough + apron));
                }
            }
        }
        for (int j = 0; j <= steps; ++j)
            for (int k = 0; k < count; ++k) {
                const auto& row = rows[j];
                const V along = rows[std::min(j + 1, steps)].point[k] - rows[std::max(j - 1, 0)].point[k];
                const V lateral = row.point[std::min(k + 1, count - 1)] - row.point[std::max(k - 1, 0)];
                const V normal = glm::normalize(glm::cross(along, lateral));
                const float x = offsets[k];
                const float fade =
                    glm::smoothstep(2.6f, 9.f, std::min(j, steps - j) * (end - start - 2 * cutback) / steps);
                walls.vertices.push_back({row.point[k],
                                          normal,
                                          {std::abs(x) - 3.f, x},
                                          glm::vec4(fade, row.path[x > 0], 0.f, float(Finish::BankRoad) / 8.f)});
                if (j && k) {
                    const auto a = first + (j - 1) * count + k - 1;
                    walls.indices.insert(walls.indices.end(), {a, a + count, a + 1, a + 1, a + count, a + count + 1});
                }
            }
        // Sloped ends of the sidewalks meet the unpaved shoulder.
        for (int dir : {1, -1})
            for (float sign : {-1.f, 1.f}) {
                for (int j = 0; j <= 12; ++j) {
                    const auto& row = rows[dir > 0 ? j : steps - j];
                    const float t = j / 12.f;
                    const V edge = row.at(sign * 3);
                    for (float x : {-0.022f, 0.162f, 0.164f, 1.12f}) {
                        const bool curb = x < 0.163f;
                        const float height = (curb ? 0.02f : 0.016f) - 0.19f * t * t;
                        walls.vertices.push_back(
                            {edge + row.side * (x * sign) + up * height,
                             up,
                             {x, t * 2.84f},
                             glm::vec4(curb ? cream * 0.78f : concrete * 0.83f, float(Finish::Sidewalk) / 8.f)});
                    }
                    if (!j) continue;
                    for (auto a = std::uint32_t(walls.vertices.size() - 8); a < walls.vertices.size() - 5; ++a) {
                        if (dir * sign > 0)
                            walls.indices.insert(walls.indices.end(), {a, a + 4, a + 1, a + 1, a + 4, a + 5});
                        else
                            walls.indices.insert(walls.indices.end(), {a, a + 1, a + 4, a + 1, a + 5, a + 4});
                    }
                }
            }
        V last{}, axis{};
        for (int i = 0; i < 5; ++i) {
            int index = (9 + 20 * i) * steps / 98;
            while (index < steps - 16 && rows[index].path[1] > 0.f) ++index;
            const auto& row = rows[index];
            const V foot = row.at(4.32f) - up * 0.055f;
            utility(foot, row.side, 10 + i * 5);
            if (i == 1 || i == 3) {
                const float reach = i == 1 ? 4.7f : 3.34f;
                creeper(
                    vines, [&](float h) { return foot + up * h; }, reach, 0.154f, 0.154f - 0.0062f * reach, scatter);
            }
            if (i) {
                for (float s : {-1.f, 1.f}) cable(last + axis * s, foot + row.side * s, 9.08f, 0.62f + s * 0.041f);
                cable(last + axis * 0.19f, foot + row.side * 0.19f, 7.26f, 0.83f);
            }
            last = foot;
            axis = row.side;
        }
        for (int j = 16; j < steps - 16; ++j) {
            const auto& row = rows[j];
            for (float side : {-1.f, 1.f}) {
                const float band = 0.5f + 0.5f * std::sin(j * 0.16f + side * 2.1f);
                for (int k = 0; k < 3; ++k) {
                    const float x = side * scatter.uniform(2.83f, 3.96f);
                    if (scatter.uniform() < 0.45f + 0.43f * band)
                        roadChip(row.at(x) - up * 0.004f, scatter.uniform(0.013f, 0.058f), scatter);
                }
                if (row.path[side > 0] > 0.27f) continue;
                for (int k = 0; k < 3; ++k) {
                    const float r = scatter.uniform(3.28f, side > 0 ? 6.78f : 5.08f);
                    if (r < 3.36f + 0.24f * band || scatter.uniform() > 0.55f + 0.42f * band) continue;
                    const V root = row.at(side * r) - up * 0.023f;
                    roadGrass(root, scatter.uniform(0.08f, 0.31f) * (0.66f + 0.61f * band), scatter);
                }
            }
        }
        Random oats{219804u};
        for (int j = 20; j < steps - 20; ++j) {
            for (float sign : {-1.f, 1.f}) {
                const auto& row = rows[j];
                if (row.path[sign > 0] > 0.02f || oats.uniform() > 0.44f + 0.29f * std::sin(j * 0.093f + sign))
                    continue;
                const float r = oats.uniform(3.64f, sign > 0 ? 5.56f : 4.84f);
                vergeTufts.push_back(row.at(r * sign));
            }
        }
        // A broken windbreak behind the poles. Leave a gap for each path.
        for (int j = 25; j < steps - 25; ++j) {
            const auto& row = rows[j];
            for (float sign : {-1.f, 1.f}) {
                const float r = sign > 0 ? scatter.uniform(5.52f, 7.53f) : scatter.uniform(4.25f, 5.51f);
                const V at = row.at(sign * r);
                if (row.path[sign > 0] > 0.01f) continue;
                if (scatter.uniform() < (sign > 0 ? 0.154f : 0.084f)) {
                    const float size = scatter.uniform(0.13f, 0.34f);
                    garden(at.x, at.z, at.y - size * 1.75f, size, false);
                }
                if (j % 23 == (sign < 0 ? 5 : 12)) {
                    const V root = row.at(sign * (sign > 0 ? 7.41f : 5.14f));
                    const float size = scatter.uniform(0.92f, 1.49f);
                    garden(root.x, root.z, root.y - 0.07f, size, false);
                }
            }
        }
    }

    void roadMargin(const StreetPlan& plan) {
        Random scatter{737301u};
        const auto chip = [&](V p, float r) { roadChip(p, r, scatter); };
        const auto grass = [&](V p, float h) { roadGrass(p, h, scatter); };
        for (int street : {0, 1})
            for (float sign : {-1.f, 1.f}) {
                const auto& road = plan.streets[street];
                const float end = street == 0 ? 32.f : 133.f;
                const auto safe = [&](P p) {
                    if (!plan.clear(p, 1.12f)) return false;
                    for (float x : StreetPlan::driveways)
                        if (p.y < -77 && std::abs(p.x - x) < 2.57f) return false;
                    return std::abs(p.y + 61) > 2.f || std::abs(p.x - 12) > 6.5f;
                };
                bool joined = false;
                V lastFoot{}, lastLip{};
                for (float arc = street == 0 ? 6.f : 44.f; arc < end; arc += 0.19f) {
                    const auto at = plan.sample(road, arc);
                    const P out = StreetPlan::normal(at.along) * sign;
                    const P kerb = at.point + out * at.half;
                    const P back = kerb + out * 1.17f;
                    if (!safe(back)) {
                        joined = false;
                        continue;
                    }
                    const float patch =
                        glm::smoothstep(-0.49f, 0.81f, std::sin(arc * 0.82f) + 0.46f * std::sin(arc * 3.86f + sign));
                    const float spread = 0.15f + 0.54f * patch + scatter.uniform(0.f, 0.18f);
                    const float h = 0.045f + 0.081f * patch + scatter.uniform(-0.018f, 0.016f);
                    const V lip = StreetPlan::world(back - out * 0.025f, h);
                    const V foot = StreetPlan::world(back + out * spread, -0.009f);
                    if (joined) {
                        const V dirt(0.235f, 0.173f, 0.096f);
                        const auto first = walls.vertices.size();
                        face(lastFoot, lip, lastLip, dirt);
                        face(lastFoot, foot, lip, dirt);
                        finish(first, Finish::Verge);
                    }
                    joined = true;
                    lastLip = lip;
                    lastFoot = foot;
                    if (scatter.uniform() < 0.17f + 0.68f * patch) {
                        const float t = scatter.uniform(0.09f, 0.91f);
                        V root = glm::mix(lip, foot, t) - up * 0.017f;
                        grass(root, scatter.uniform(0.052f, 0.159f));
                        if (patch > 0.31f) {
                            const V clump =
                                StreetPlan::world(back + out * (spread + scatter.uniform(0.03f, 0.27f)), -0.009f);
                            grass(clump, scatter.uniform(0.087f, 0.22f));
                        }
                    }
                    if (scatter.uniform() < 0.42f) {
                        const V p = glm::mix(lip, foot, scatter.uniform(0.04f, 0.69f));
                        chip(p - up * 0.005f, scatter.uniform(0.019f, 0.066f));
                    }
                    if (scatter.uniform() < 0.13f + 0.43f * StreetPlan::spall(kerb)) {
                        const P p = kerb - out * scatter.uniform(0.045f, 0.214f);
                        chip(StreetPlan::world(p, 0.038f), scatter.uniform(0.009f, 0.037f));
                    }
                }
            }
        const auto inlet = plan.sample(plan.streets[1], 71.f);
        const P out = StreetPlan::normal(inlet.along);
        const P edge = inlet.point - out * inlet.half;
        for (float x : StreetPlan::breaks) {
            for (int i = 0; i < 23; ++i) {
                const float r = i < 3 ? scatter.uniform(0.023f, 0.049f) : scatter.uniform(0.005f, 0.018f);
                const float run = x - edge.x + scatter.uniform(-0.19f, 0.19f);
                const float spread = r + scatter.uniform(0.012f, i < 3 ? 0.095f : 0.26f);
                if (std::abs(run) < 0.4f + r) continue;
                chip(StreetPlan::world(edge + inlet.along * run + out * spread, 0.038f), r);
            }
        }
    }

    void streetside(const StreetPlan& plan) {
        stopSign(StreetPlan::world({17.04f, -69.25f}));
        hydrant(StreetPlan::world({-16.2f, -78.18f}, 0.153f));
        hydrant(StreetPlan::world({7.18f, -57.2f}, 0.153f));
        const V steel(0.075f, 0.067f, 0.049f);
        Random litter{21421u};
        // A few curled leaves caught along the channel, in windrows near
        // the inlets. Fold each blade along its midrib to catch the light.
        const auto drift = [&](V base, V along, V outward, int count) {
            for (int j = 0; j < count; ++j) {
                const float t = litter.uniform();
                const V centre = base + along * litter.uniform(-0.88f, 0.88f) + outward * (0.059f + 0.39f * t * t * t);
                const V a = radial(litter.uniform(0, 6.28f)) * litter.uniform(0.027f, 0.069f);
                const V b = across(a) * litter.uniform(0.21f, 0.41f);
                const V tint = glm::mix(V(0.082f, 0.058f, 0.018f), V(0.401f, 0.226f, 0.054f), litter.uniform());
                const V root = centre - a + up * 0.003f, tip = centre + a + up * litter.uniform(0.004f, 0.015f);
                const V spine = centre + up * 0.002f;
                const auto first = walls.vertices.size();
                for (float side : {-1.f, 1.f}) {
                    V last = root, previous = root;
                    for (int k = 1; k <= 6; ++k) {
                        const float t = k / 6.f;
                        const float curl = std::sin(3.141593f * t);
                        const V mid = glm::mix(root, tip, t) - up * curl * (tip.y - spine.y) * 0.46f;
                        const V edge = mid + curl * (b * side * (0.78f + 0.22f * t) + up * (0.005f + 0.003f * side));
                        if (k > 1) face(last, previous, mid, tint * 0.84f);
                        if (k < 6) face(last, edge, mid, tint * (0.7f + t * 0.3f));
                        last = edge;
                        previous = mid;
                    }
                }
                finish(first, Finish::Fitting);
            }
        };
        // Recesses in the storm inlets lie just above the road. Align each
        // grate with its own gutter, even on the angled section of the quay.
        const auto drain = [&](int street, float arc, float sign) {
            const auto at = plan.sample(plan.streets[street], arc);
            const P d = StreetPlan::normal(at.along) * sign;
            const V base = StreetPlan::world(at.point + d * (at.half - 0.15f), 0.039f);
            const V along{at.along.x, 0, at.along.y}, out{d.x, 0, d.y};
            for (float dir : {-1.f, 1.f})
                drift(base + out * 0.15f + along * (1.41f * dir), along, -out, 4 + int(litter.next() % 11));
            plot(base, -std::atan2(at.along.y, at.along.x), [&] {
                box(base, {0.417f, 0.002f, 0.136f}, V(0.004f), Finish::CastIron);
                for (float s : {-1.f, 1.f}) {
                    box(base + V(0, 0.005f, 0.122f * s), {0.419f, 0.004f, 0.016f}, steel, Finish::CastIron);
                    box(base + V(0.401f * s, 0.005f, 0), {0.018f, 0.004f, 0.108f}, steel, Finish::CastIron);
                }
                for (float u : {-0.4f, 0.4f})
                    for (float v : {-0.116f, 0.116f}) {
                        const V bolt = base + V(u, 0.009f, v);
                        turned(bolt, bolt + up * 0.004f, 0.011f, 0.01f, steel * 1.48f, 6);
                    }
                for (int k = -7; k <= 7; ++k)
                    box(base + V(k * 0.051f, 0.004f, 0), {0.01f, 0.003f, 0.109f}, steel, Finish::CastIron);
                box(base + up * 0.005f, {0.39f, 0.003f, 0.01f}, steel, Finish::CastIron);
            });
        };
        for (float arc : {28.f, 71.f, 92.f, 122.f, 157.f}) drain(1, arc, -1);
        for (float arc : {10.f, 18.f, 34.f, 46.f}) drain(0, arc, arc > 25.f ? -1.f : 1.f);
        for (P at : {P(10.4f, -65.82f), P(-19.1f, -73.55f), P(29.5f, -77.6f), P(14.3f, -44.3f)}) {
            const V p = StreetPlan::world(at, 0.038f);
            turned(p, p + up * 0.006f, 0.378f, 0.371f, steel, 36, Finish::CastIron);
            turned(p + up * 0.005f, p + up * 0.008f, 0.346f, 0.346f, V(0.019f), 36);
            turned(p + up * 0.007f, p + up * 0.011f, 0.323f, 0.323f, steel * 0.74f, 36, Finish::CastIron);
            for (int i = -5; i <= 5; ++i) {
                const float x = 0.052f * i, z = std::sqrt(0.09f - x * x);
                box(p + V(x, 0.011f, 0), {0.005f, 0.002f, z}, steel, Finish::CastIron);
                box(p + V(0, 0.012f, x), {z, 0.002f, 0.005f}, steel, Finish::CastIron);
            }
            for (float sign : {-1.f, 1.f})
                box(p + V(sign * 0.265f, 0.015f, 0), {0.014f, 0.002f, 0.032f}, V(0.012f), Finish::Fitting);
        }
    }

    std::vector<P> streetLights;
    // Parallel transport keeps a wire round through the low point of a span.
    template <class Path>
    void conduit(Path path, float radius, V tint, int segments, int sides) {
        V right(0, 1, 0);
        for (int i = 0; i <= segments; ++i) {
            const float t = float(i) / segments;
            const V at = path(t), axis = glm::normalize(path(t + 0.001f) - path(t - 0.001f));
            if (!i && std::abs(axis.y) > 0.88f) right = V(1, 0, 0);
            right = glm::normalize(right - axis * glm::dot(axis, right));
            const V binormal = glm::cross(axis, right);
            const auto idx = std::uint32_t(walls.vertices.size());
            for (int j = 0; j <= sides; ++j) {
                const float a = 6.283185f * j / sides;
                const V n = right * std::cos(a) + binormal * std::sin(a);
                walls.vertices.push_back({at + n * radius, n, {}, glm::vec4(tint, float(Finish::Fitting) / 8.f)});
                if (i && j) join(walls, idx + j - sides - 2, sides + 1);
            }
        }
    }

    void lantern(V pole, V street, bool close) {
        const V cross = glm::cross(up, street);
        const V alloy(0.315f, 0.335f, 0.326f), gasket(0.024f, 0.026f, 0.028f);
        const V head = pole + street * 2.01f + up * 6.28f;
        const auto arm = [&](float t) {
            return pole + street * (0.092f + 1.66f * t) + up * (5.91f + 0.39f * (1 - (1 - t) * (1 - t)));
        };
        conduit(arm, 0.033f, alloy, 12, 10);
        turned(arm(1) - street * 0.191f, arm(1) + street * 0.044f, 0.042f, 0.059f, alloy * 0.66f);
        turned(arm(1) - street * 0.162f, arm(1) - street * 0.141f, 0.049f, 0.049f, gasket);
        const V plate = pole + street * 0.127f + up * 5.91f;
        const auto bracket = walls.vertices.size();
        part(walls, plate, {0.026f, 0.192f, 0.081f}, alloy * 0.55f, bearing(glm::cross(street, up)));
        finish(bracket, Finish::Fitting);
        for (float sign : {-1.f, 1.f}) {
            const V bolt = plate + up * (sign * 0.14f);
            turned(bolt + street * 0.025f, bolt + street * 0.046f, 0.021f, 0.021f, alloy, 6);
        }
        // A pressed shell with a longer tail around the spigot. The thin
        // black seal separates the rolled bottom rim from the sloping lid.
        struct Course {
            float y, length, width, offset, light;
        };
        constexpr float focus = 0.068f, depth = 0.074f, length = 0.213f, width = 0.107f;
        // The socket, polished reflector and projecting rain lip share the
        // equator of the refractor. No plate through the optical opening.
        constexpr Course profile[] = {{-0.058f, length, width, focus, 0.3f},
                                      {-0.060f, 0.221f, 0.111f, focus, 1.8f},
                                      {-0.079f, 0.235f, 0.124f, focus, 2.1f},
                                      {-0.081f, 0.241f, 0.128f, focus, 0.86f},
                                      {-0.081f, 0.246f, 0.130f, focus, 0.58f},
                                      {-0.072f, 0.253f, 0.135f, focus, 0.83f},
                                      {-0.073f, 0.344f, 0.147f, 0, 0.56f},
                                      {-0.063f, 0.36f, 0.16f, 0, 0.95f},
                                      {-0.045f, 0.365f, 0.163f, 0, 0.81f},
                                      {-0.043f, 0.361f, 0.159f, 0, 0.07f},
                                      {-0.033f, 0.361f, 0.159f, 0, 0.07f},
                                      {-0.028f, 0.367f, 0.164f, 0, 1.04f},
                                      {-0.007f, 0.363f, 0.162f, -0.004f, 0.94f},
                                      {0.034f, 0.323f, 0.133f, -0.04f, 0.83f},
                                      {0.076f, 0.195f, 0.097f, -0.125f, 0.86f},
                                      {0.088f, 0.168f, 0.083f, -0.125f, 0.8f},
                                      {0.088f, 0, 0, -0.125f, 0.8f}};
        const int sides = close ? 40 : 16;
        for (std::size_t k = 1; k < std::size(profile); ++k) {
            const auto a = profile[k - 1], b = profile[k];
            const auto first = std::uint32_t(walls.vertices.size());
            for (int j = 0; j <= sides; ++j) {
                const float theta = 6.283185f * j / sides;
                const float x = std::cos(theta), z = std::sin(theta);
                const auto point = [&](Course r) {
                    return head + up * r.y + street * (r.offset + x * r.length) + cross * (z * r.width);
                };
                const V tangent = cross * (x * (a.width + b.width)) - street * (z * (a.length + b.length));
                const V n = glm::normalize(glm::cross(tangent, point(b) - point(a)));
                for (auto r : {a, b})
                    walls.vertices.push_back(
                        {point(r),
                         n,
                         {},
                         glm::vec4(alloy * (0.5f * (a.light + b.light)), float(Finish::CastMetal) / 8.f)});
                if (j) {
                    const auto h = first + 2 * j;
                    if (a.width > 0) walls.indices.insert(walls.indices.end(), {h - 2, h, h - 1});
                    if (b.width > 0) walls.indices.insert(walls.indices.end(), {h - 1, h, h + 1});
                }
            }
        }
        const V lamp = head + street * focus - up * 0.058f;
        streetLights.push_back({lamp.x, lamp.z});
        // Pressed glass. The angular seam runs along the rear meridian.
        const int rows = close ? 9 : 4;
        for (int k = 0; k <= rows; ++k) {
            const float t = float(k) / rows;
            const float r = std::sin(1.57079633f * t), h = std::cos(1.57079633f * t);
            const auto first = std::uint32_t(facades.vertices.size());
            for (int j = 0; j <= sides; ++j) {
                const float u = float(j) / sides, angle = 6.283185f * (u - 0.5f);
                const V x = street * (r * std::cos(angle)), z = cross * (r * std::sin(angle));
                const V p = lamp + x * length + z * width - up * (h * depth);
                const V n = glm::normalize(x / length + z / width - up * (h / depth));
                facades.vertices.push_back({p, n, {u, -4.f - t}, glm::vec4(1, 0.754f, 0.445f, 1)});
                if (k && j) {
                    const auto a = first + j - sides - 2;
                    if (k > 1) facades.indices.insert(facades.indices.end(), {a, a + 1, first + j - 1});
                    facades.indices.insert(facades.indices.end(), {first + j - 1, a + 1, first + j});
                }
            }
        }
        if (close) {
            for (float sign : {-1.f, 1.f}) {
                const V latch = head + cross * (0.16f * sign) - up * 0.034f;
                turned(latch - cross * (0.008f * sign), latch + cross * (0.009f * sign), 0.018f, 0.015f, alloy * 0.7f,
                       6);
            }
            const V eye = head - street * 0.18f + up * 0.085f;
            turned(eye, eye + up * 0.018f, 0.048f, 0.048f, gasket);
            turned(eye + up * 0.018f, eye + up * 0.067f, 0.038f, 0.034f, V(0.054f, 0.087f, 0.115f));
        }
    }
    void utility(V pole, V side, int id) {
        obstacles.push_back({pole + up * 4.77f, {0.22f, 4.77f, 0.22f}});
        obstacles.push_back({pole + up * 8.74f, glm::abs(side) * 1.13f + V(0.14f, 0.59f, 0.14f)});
        if (id % 5 != 0)
            obstacles.push_back({pole - side * 1.18f + up * 6.17f, glm::abs(side) * 1.18f + V(0.2f, 0.3f, 0.2f)});
        const float yaw = bearing(glm::cross(side, up));
        const auto bar = [&](float x, float h, V half, V tint) {
            const auto start = walls.vertices.size();
            part(walls, pole + side * x + up * h, half, tint, yaw);
            finish(start, Finish::Fitting);
        };
        const V zinc{0.29f, 0.301f, 0.273f};
        const bool quay = pole.z < -20.f;
        // Unroll each pole round the grain. Separate the end caps so the top
        // does not stretch a single row of the scan across the cut.
        const int sides = quay ? 36 : 20;
        for (float h : {0.f, 0.28f, 1.1f, 9.54f}) {
            const auto first = std::uint32_t(poles.vertices.size());
            const float r = 0.148f - 0.059f * (h / 9.54f);
            const float light = (1.68f + 0.12f * (id % 6)) * glm::mix(0.39f, 1.f, glm::smoothstep(0.f, 0.86f, h));
            for (int j = 0; j <= sides; ++j) {
                const float u = float(j) / sides;
                const V n = radial(-6.283185f * u);
                poles.vertices.push_back({pole + up * h + r * n,
                                          glm::normalize(n + up * 0.0062f),
                                          {u + id * 0.317f, h * 1.28f + id * 0.651f},
                                          glm::vec4(V(1, 1.05f, 1.13f) * light, 1),
                                          glm::vec4(glm::cross(up, n), 1)});
                if (j && h > 0) join(poles, first + j - sides - 2, sides + 1);
            }
        }
        turned(pole + up * 9.536f, pole + up * 9.547f, 0.089f, 0.088f, wood * 0.61f, sides, Finish::Timber);
        if (quay) {
            const V tangent = across(side);
            for (float h : {1.19f, 1.53f, 5.84f, 7.23f, 8.69f}) {
                const float r = 0.155f - 0.0061f * h;
                turned(pole + up * h, pole + up * (h + 0.031f), r, r, zinc * 0.56f, sides);
                bar(-r, h + 0.015f, {0.007f, 0.019f, 0.031f}, zinc * 0.38f);
            }
            bar(-0.141f, 1.37f, {0.011f, 0.113f, 0.058f}, V(0.61f, 0.346f, 0.044f));
            for (int k = 0; k < 4; ++k)
                bar(-0.154f, 1.32f + 0.031f * k, {0.003f, 0.006f, k == 0 ? 0.022f : 0.039f}, dark);
            if (id % 2) {
                bar(0.19f, 2.38f, {0.09f, 0.231f, 0.133f}, zinc);
                bar(0.279f, 2.38f, {0.014f, 0.212f, 0.112f}, zinc * 0.67f);
                beam(pole + side * 0.148f, pole + side * 0.13f + up * 2.24f, 0.019f, dark, Finish::Fitting);
                beam(pole + side * 0.13f + up * 2.53f, pole + side * 0.119f + up * 7.26f, 0.014f, dark,
                     Finish::Fitting);
                // Slack loop under the communications strand.
                const V hub = pole + side * 0.196f + up * 6.96f;
                const auto loop = [&](float i) {
                    const float angle = 6.2831853f * i;
                    return hub + tangent * (0.24f * std::sin(angle)) + up * (0.299f * std::cos(angle));
                };
                conduit(loop, 0.009f, dark, 28, 6);
                for (float h : {-0.16f, 0.18f}) {
                    const V clip = pole + side * 0.284f + up * (2.38f + h);
                    turned(clip, clip + side * 0.019f, 0.016f, 0.016f, zinc, 6);
                }
            }
            bar(0, 7.57f, {0.223f, 0.031f, 0.036f}, zinc * 0.44f);
            bar(-0.19f, 7.65f, {0.047f, 0.075f, 0.048f}, dark);
        }
        bar(0, 8.89f, {1.12f, 0.075f, 0.071f}, wood * 0.54f);
        const V along = across(side);
        for (float sign : {-1.f, 1.f}) {
            const V eye = pole + up * 8.89f + along * (0.099f * sign);
            turned(eye - along * (0.01f * sign), eye + along * (0.012f * sign), 0.053f, 0.053f, zinc * 0.64f);
            turned(eye, eye + along * (0.043f * sign), 0.032f, 0.032f, zinc, 6);
        }
        for (float end : {-1.f, 1.f}) {
            const V pin = pole + side * end;
            const V ceramic = id % 3 == 0 ? V(0.47f, 0.426f, 0.316f) : V(0.068f, 0.134f, 0.121f);
            turned(pin + up * 8.784f, pin + up * 9.102f, 0.022f, 0.022f, zinc, 10);
            turned(pin + up * 8.785f, pin + up * 8.819f, 0.039f, 0.039f, zinc, 6);
            turned(pin + up * 8.991f, pin + up * 9.108f, 0.036f, 0.028f, ceramic);
            for (float h : {8.993f, 9.037f, 9.091f}) {
                turned(pin + up * h, pin + up * (h + 0.009f), 0.069f, 0.074f, ceramic * 0.64f);
                turned(pin + up * (h + 0.009f), pin + up * (h + 0.03f), 0.074f, 0.036f, ceramic);
            }
            if (quay) {
                const V joint = pole + side * (end * 0.75f) + up * 8.88f;
                turned(joint - along * 0.091f, joint + along * 0.091f, 0.027f, 0.027f, zinc, 6);
            }
            beam(pole + up * 8.15f, pole + up * 8.88f + side * (end * 0.75f), 0.025f, dark, Finish::Fitting);
        }
        if (id % 5 != 0) lantern(pole, -side, quay);
        bar(0.13f, 7.26f, {0.11f, 0.074f, 0.045f}, dark);
        if (id % 3 == 0) {
            const V tank = pole - side * 0.342f;
            turned(tank + up * 7.44f, tank + up * 8.34f, 0.238f, 0.238f, zinc, 16);
            for (float h : {7.45f, 8.31f})
                turned(tank + up * h, tank + up * (h + 0.04f), 0.256f, 0.256f, zinc * 0.51f, 16);
            bar(-0.586f, 7.94f, {0.009f, 0.067f, 0.071f}, cream);
            for (float sign : {-1.f, 1.f}) {
                const V cap = tank + up * 8.34f + along * (0.12f * sign);
                turned(cap, cap + up * 0.14f, 0.037f, 0.021f, dark);
                for (float y : {0.035f, 0.066f, 0.097f})
                    turned(cap + up * y, cap + up * (y + 0.018f), 0.051f, 0.025f, cream);
                const auto jumper = [&](float t) {
                    return glm::mix(pole - side + up * 9.08f, cap + up * 0.14f, t) +
                           along * (sign * 0.17f * std::sin(t * 3.141593f)) - up * (0.20f * std::sin(t * 3.141593f));
                };
                conduit(jumper, 0.0075f, dark, 12, 6);
            }
        }
    }
    void cable(V a, V b, float height, float sag) {
        const float drop = glm::clamp(glm::length(b - a) / 23.f, 0.52f, 1.3f) * sag;
        const auto at = [&](float t) { return glm::mix(a, b, t) + up * (height - 4.f * t * (1.f - t) * drop); };
        for (int k = 0; k < 10; ++k) {
            const V start = at(k / 10.f), end = at((k + 1) / 10.f);
            obstacles.push_back({(start + end) * 0.5f, glm::abs(end - start) * 0.5f + V(0.12f)});
        }
        const float radius = height > 8.f ? 0.0065f : height > 7.5f ? 0.0075f : 0.0105f;
        conduit(at, radius, V(0.028f, 0.032f, 0.035f), 16, 6);
    }

    // Fit a rectangle to a frontage, reserving room for the porch and the eaves.
    // The four separating axes also handle buildings on opposite sides of a bend.
    struct Parcel {
        P centre, side, back;
        float w, d;
        float extent(P axis) const { return w * std::abs(glm::dot(axis, side)) + d * std::abs(glm::dot(axis, back)); }
        bool touches(const Parcel& b) const {
            for (P axis : {side, back, b.side, b.back})
                if (std::abs(glm::dot(axis, b.centre - centre)) > extent(axis) + b.extent(axis)) return false;
            return true;
        }
        bool contains(P p, float margin) const {
            return std::abs(glm::dot(p - centre, side)) < w + margin &&
                   std::abs(glm::dot(p - centre, back)) < d + margin;
        }
    };
    int courts = 0;
    float longestRun = 0;
    void neighbourhood(const StreetPlan& plan) {
        plan.pave(walls);
        streetside(plan);
        roadMargin(plan);
        std::vector<Parcel> lots;
        std::vector<Parcel> paths;
        Random layout{679325u}, hedge{4128u};
        courts = int(plan.bulbs.size());
        for (const auto& l : plan.links) longestRun = std::max(longestRun, glm::distance(l.a, l.b));
        const auto vacant = [&](P p, float r) {
            if (!plan.clear(p, r)) return false;
            for (const auto& site : lots)
                if (site.contains(p, r)) return false;
            return true;
        };
        // Build from the street edge inward. Use a second pass for narrower
        // houses on the remaining frontage. Keep the centre of each block open.
        for (int pass = 0; pass < 2; ++pass) {
            for (const auto& street : plan.streets)
                for (float side : {-1.f, 1.f}) {
                    for (float arc = layout.uniform(3.f, 10.f); arc < street.length - 1;) {
                        const auto entry = plan.sample(street, arc);
                        arc += pass == 0 ? 3.2f : 2.4f;
                        const float w = pass == 0 ? layout.uniform(5.3f, 8.48f) : layout.uniform(3.91f, 5.17f);
                        const float d = layout.uniform(3.8f, 5.49f);
                        const P back = side * StreetPlan::normal(entry.along), right{back.y, -back.x};
                        const float setback = layout.uniform(4.95f, 7.36f);
                        const P p = entry.point + back * (entry.half + setback + d);
                        const Parcel site{p - back * 0.91f, right, back, w + 1.07f, d + 1.97f};
                        bool fits = true;
                        for (const auto& lot : lots)
                            if (lot.touches(site)) {
                                fits = false;
                                break;
                            }
                        if (!fits) continue;
                        for (float u : {-1.f, 0.f, 1.f})
                            for (float v : {-1.f, 0.f, 1.f}) {
                                const P q = site.centre + u * site.w * right + v * site.d * back;
                                if (q.y < -83.f || q.y > 89.f || std::abs(q.x) > 96.f || !plan.clear(q, 1.35f))
                                    fits = false;
                            }
                        if (!fits) continue;
                        lots.push_back(site);
                        const V pivot = StreetPlan::world(p);
                        const int levels = 1 + int(layout.next() % (entry.half > 4.f ? 3 : 2));
                        const int style = pass ? (layout.next() % 2 ? 1 : 3) : int(layout.next() % 4);
                        const float yaw = std::atan2(back.x, back.y);
                        const float oldGate = layout.uniform(-0.49f, 0.49f) * w;
                        const bool quay = p.y < -54.f && std::abs(p.x) < 46.f && style != 1;
                        const bool shop = quay && p.x < 0 && p.x > -8.f && back.x < -0.99f && levels == 2;
                        if (shop) shops.push_back({pivot - V(right.x, 0, right.y) * w, d, yaw + 1.57079633f});
                        // Align porch, garden gate and walk with a real door bay.
                        const int bays = std::max(3, int(w * 0.68f));
                        const int door = (bays - 1) / 2 + (bays % 2 == 0 && oldGate > 0 ? 1 : 0);
                        const float gate = w * ((2.f * door + 1) / bays - 1);
                        paths.push_back(
                            {p + gate * right - back * (d + 0.5f * setback), right, back, 1.14f, 0.5f * setback});
                        // Low mixed planting behind the wall, clear of the walk and gate.
                        if (!shop && setback > 5.6f && (quay || style == 1)) {
                            for (float x = -w + 0.57f; x < w - 0.31f; x += 0.57f) {
                                if (std::abs(x - gate) < 1.43f) continue;
                                borders.emplace_back(
                                    p + right * x - back * (d + setback - 2.46f + 0.081f * std::sin(x * 4.47f)), back);
                            }
                        }
                        plot(pivot, yaw, [&] {
                            home(pivot, w, d, levels, style, true, door, shop);
                            porch(pivot, w, d, style == 1 ? std::min(levels, 2) : levels, gate, shop, style == 1);
                            // Stoops and short paths lead to a gate in the garden wall.
                            const float reach = setback + d - 1.08f;
                            box(pivot + V(gate, 0.049f, -0.5f * (reach + d)), {0.78f, 0.058f, 0.5f * (reach - d)},
                                concrete, Finish::Flagstone);
                            if (setback > 5.6f) {
                                for (float s : {-1.f, 1.f}) {
                                    const float end = s * (w + 0.22f);
                                    const float start = gate + s * 1.03f;
                                    box(pivot + V(0.5f * (start + end), 0.28f, 0.56f - reach),
                                        {0.5f * std::abs(end - start), 0.31f, 0.094f}, style == 1 ? concrete : cream,
                                        Finish::RenderedWall);
                                    box(pivot + V(0.5f * (start + end), 0.617f, 0.56f - reach),
                                        {0.5f * std::abs(end - start), 0.027f, 0.121f}, cream, Finish::CastStone);
                                    box(pivot + V(start, 0.41f, 0.56f - reach), {0.143f, 0.44f, 0.151f}, cream,
                                        Finish::RenderedWall);
                                    box(pivot + V(start, 0.868f, 0.56f - reach), {0.168f, 0.021f, 0.175f}, concrete,
                                        Finish::CastStone);
                                    box(pivot + V(start, 0.908f, 0.56f - reach), {0.183f, 0.028f, 0.19f}, cream,
                                        Finish::CastStone);
                                }
                            }
                        });
                        for (float s : {-1.f, 1.f}) {
                            const P yard = p + right * (s * (w - 0.8f)) - back * (d + setback - 2.42f);
                            if (std::abs(s * (w - 0.8f) - oldGate) > 1.1f)
                                garden(yard.x, yard.y, grade, layout.uniform(0.53f, 1.17f), s < 0);
                        }
                        arc += w + 2.6f;
                    }
                }
        }
        // Narrow hedges divide adjoining yards. Vary their height and leave
        // gaps for side gates rather than filling the whole parcel boundary.
        for (const auto& site : lots) {
            const float edge = site.w - 0.18f;
            for (int i = 0; i < 10; ++i) {
                const P q = site.centre + site.side * edge + site.back * ((i - 4.5f) * 1.12f);
                if (hedge.uniform() < 0.17f || !plan.clear(q, 1.56f)) continue;
                garden(q.x, q.y, grade - 0.48f, hedge.uniform(0.195f, 0.307f), false);
            }
            if (hedge.uniform() < 0.66f) {
                const P q = site.centre + site.side * edge + site.back * (site.d - 0.91f);
                if (plan.clear(q, 1.72f)) garden(q.x, q.y, grade, hedge.uniform(0.73f, 1.33f), hedge.uniform() < 0.45f);
            }
        }
        // The paint is in masonry(). Only the reflectors sit above the binder.
        for (float z = -64.f; z < -9; z += 4.65f) {
            if (std::abs(z + 23) < 1.3f || std::abs(z + 61) < 1.3f) continue;
            // Tapered amber shell on a dark adhesive pad. Rib the two sloped lenses.
            const V shoe{12.f, grade + 0.039f, z};
            const auto start = walls.vertices.size();
            const V amber{0.59f, 0.314f, 0.025f};
            turned(shoe, shoe + up * 0.004f, 0.076f, 0.071f, dark, 12, Finish::Fitting);
            turned(shoe + up * 0.003f, shoe + up * 0.022f, 0.064f, 0.047f, amber, 8, Finish::Fitting);
            for (float side : {-1.f, 1.f})
                for (int rib = -4; rib <= 4; ++rib) {
                    const V a = shoe + V(rib * 0.008f, 0.006f, 0.062f * side), b = a + V(0, 0.014f, -0.012f * side);
                    const V width{0.0037f, 0, 0};
                    const V colour = rib % 2 == 0 ? V(0.93f, 0.539f, 0.047f) : V(0.78f, 0.385f, 0.029f);
                    face(a - width, a + width, b - width, colour);
                    face(b - width, a + width, b + width, colour);
                }
            finish(start, Finish::Fitting);
        }
        // Side drives from the quay road serve the five waterfront lots.
        for (float x : StreetPlan::driveways) {
            if (x == -12.5f) continue; // BoatYard builds its own entrance.
            const float edge = setback(x) + 26.1f;
            // Finish under the ramp instead of projecting a square slab into the street.
            const float lane = x < 0 ? -75.f : -79.f;
            if (lane > edge + 3.78f)
                box({x, grade + 0.032f, 0.5f * (edge + lane - 3.78f)}, {1.78f, 0.052f, 0.5f * (lane - 3.78f - edge)},
                    concrete);
        }
        // Pockets of canopy and lower scrub in unbuilt yards.
        for (int j = 0; j < 1750; ++j) {
            const P p{layout.uniform(-95.f, 95.f), layout.uniform(-82.f, 87.f)};
            if (!vacant(p, 1.54f)) continue;
            const float grove = std::sin(p.x * 0.19f) + std::cos(p.y * 0.13f + p.x * 0.07f);
            if (grove < 0.24f && layout.uniform() > 0.21f) continue;
            const bool palm = layout.uniform() < 0.26f;
            const float size = layout.uniform(0.43f, 1.37f);
            garden(p.x, p.y, grade, size, palm);
        }
        for (P p : {P(-31, 43), P(55, 57)}) {
            for (int j = 0; j < 35; ++j) {
                const P base = p + P(layout.uniform(-9.f, 9.f), layout.uniform(-9.f, 9.f));
                if (vacant(base, 1.54f)) {
                    mast(StreetPlan::world(base), layout.uniform(23, 36));
                    break;
                }
            }
        }
        // Preserve the planting sequence and move obstructing shrubs
        // into the beds alongside the new walks.
        for (auto& plant : gardens)
            for (const auto& path : paths) {
                const P relative = plant.at - path.centre;
                const float along = glm::dot(relative, path.back), x = glm::dot(relative, path.side);
                if (std::abs(x) > path.w || std::abs(along) > path.d) continue;
                plant.at = path.centre + path.side * (x < 0 ? -2.05f : 2.05f) +
                           path.back * (plant.palm ? glm::clamp(along, -0.35f, 0.19f) : -0.76f);
                if (!plant.palm) plant.scale = std::min(plant.scale, 0.43f);
            }
        int id = 0;
        for (const auto& street : plan.streets) {
            V last{}, oldSide{};
            bool wired = false;
            for (float arc = 7.f; arc < street.length - 2.f; arc += layout.uniform(19.f, 27.f)) {
                const auto entry = plan.sample(street, arc);
                const P side = StreetPlan::normal(entry.along);
                const P post = entry.point + side * (entry.half + 0.92f);
                if (!plan.clear(post, 0.61f)) continue;
                const V pole = StreetPlan::world(post), axis{side.x, 0, side.y};
                utility(pole, axis, ++id);
                if (wired && glm::dot(axis, oldSide) > 0.84f && glm::distance(last, pole) < 52.f) {
                    for (float s : {-1.f, 1.f}) cable(last + s * oldSide, pole + s * axis, 9.08f, 0.65f + s * 0.067f);
                    if (pole.z < -20.f && last.z < -20.f)
                        cable(last - 0.19f * oldSide, pole - 0.19f * axis, 7.66f, 0.72f);
                    cable(last + 0.19f * oldSide, pole + 0.19f * axis, 7.26f, 0.94f + 0.11f * std::sin(float(id)));
                }
                wired = true;
                last = pole;
                oldSide = axis;
            }
        }
    }

    // The sea-facing rooms open onto a loggia. Vary how far it wraps
    // around the corner and leave gaps in the garden walls for the shore.
    void veranda(V p, float w, float d, float side, int floors, V tint, Random& yard, bool coastal, float yaw) {
        const float span = d * yard.uniform(0.58f, 1.f);
        const float dz = (d - span) * (yard.next() % 2 ? 1.f : -1.f);
        const float depth = coastal ? yard.uniform(2.31f, 3.54f) : 1.64f;
        const auto at = [&](float x, float y, float z) { return p + V(side * (w + x), y, z + dz); };
        const V rim = glm::mix(tint, trim, 0.64f);
        const int levels = coastal ? floors : std::min(floors, 2);
        const float h = levels * 3.18f;
        for (int i = 0; i <= levels; ++i) {
            const float y = i * 3.18f;
            box(at(depth * 0.5f, y, 0), {depth * 0.5f + 0.12f, 0.142f, span + 0.24f}, rim, Finish::CastStone);
            if (i == levels) break;
            part(glass, at(0.028f, y + 1.39f, 0), {0.044f, 1.26f, span - 0.18f}, panes * yard.uniform(0.55f, 1.45f));
            for (int j = -1; j <= 1; ++j)
                box(at(0.094f, y + 1.4f, span * j * 0.52f), {0.066f, 1.31f, 0.051f}, dark, Finish::Joinery);
            if (i > 0) {
                box(at(depth, y + 0.53f, 0), {0.084f, 0.37f, span}, tint * 0.63f, Finish::RenderedWall);
                board(at(depth, y + 1.08f, 0), {0.073f, 0.037f, span}, dark);
                box(at(depth, y + 0.923f, 0), {0.106f, 0.026f, span}, rim, Finish::CastStone);
                for (int n = -2; n <= 2; ++n)
                    box(at(depth, y + 0.992f, span * n * 0.47f), {0.033f, 0.056f, 0.033f}, dark, Finish::CastMetal);
                for (float s : {-1.f, 1.f})
                    box(at(depth * 0.5f, y + 0.59f, s * span), {0.5f * depth, 0.49f, 0.085f}, rim, Finish::CastStone);
            }
        }
        for (int j = -1; j <= 1; ++j)
            box(at(depth - 0.1f, h * 0.5f, span * j), {0.122f, h * 0.5f, 0.126f}, rim, Finish::CastStone);
        if (!coastal) return;
        // A low offset wing gives the houses an L plan.
        const float sign = dz > 0 ? -1.f : 1.f;
        const V wingBase = p + V(side * (w - 2.37f), 0, sign * (d + 1.36f));
        box(wingBase + up * 1.48f, {2.72f, 1.64f, 1.6f}, tint * 0.84f, Finish::RenderedWall);
        box(wingBase + up * 3.2f, {3.06f, 0.14f, 1.98f}, rim, Finish::CastStone);
        part(glass, wingBase + V(0, 1.68f, sign * 1.6f), {1.86f, 0.75f, 0.04f}, panes);
        const float end = std::max(w + depth + 5.6f, yard.uniform(15.f, 20.f));
        beachGates.push_back(P(p.x, p.z) + P(std::cos(yaw), -std::sin(yaw)) * (side * end));
        const float width = yard.uniform(9.36f, 9.62f);
        for (float s : {-1.f, 1.f}) {
            box(p + V(side * (end + w) * 0.5f, 0.43f, s * width), {(end - w) * 0.5f, 0.55f, 0.116f}, tint * 0.82f,
                Finish::RenderedWall);
            box(p + V(side * end, 0.36f, s * (width + 1.54f) * 0.5f), {0.16f, 0.42f, (width - 1.54f) * 0.5f}, rim,
                Finish::CastStone);
        }
        if (end - w > 10.9f && yard.uniform() < 0.58f) {
            const V centre = p + V(side * (end - 4.58f), 0, 0);
            box(centre, {4.38f, 0.106f, 9.17f}, cream * 0.78f, Finish::Flagstone);
            plot(centre, side * 1.570796f, [&] { poolDeck(centre + up * 0.144f); });
        } else {
            const V deck = p + V(side * (w + depth + 2.6f), 0, 1.76f * sign);
            box(deck, {2.74f, 0.097f, 4.46f}, wood * 1.28f, Finish::Joinery);
            pergola(deck, 2.4f, 2.29f, 2.86f);
        }
    }

    // Break the podium line below a small group of hotels at the far end of the key.
    void hotel(V p, float w, float d, int floors, V tint) {
        const float h = 3.18f * floors;
        for (float s : {-1.f, 1.f}) {
            box(p + V(s * (w + 0.23f), h * 0.5f, -d * 0.55f), {0.31f, h * 0.5f + 0.33f, 0.68f}, trim,
                Finish::CastStone);
            box(p + V(s * (w - 0.36f), h * 0.5f, d), {0.39f, h * 0.5f, 0.49f}, tint, Finish::RenderedWall);
        }
        // Vary the silhouettes between paired slabs, stepped crowns and open roof frames.
        if (floors % 3 == 0) {
            const V cap = p + up * h;
            for (float x : {-w + 0.57f, w - 0.57f})
                box(cap + V(x, 2.1f, 0), {0.25f, 2.1f, d * 0.79f}, trim, Finish::CastStone);
            box(cap + up * 4.29f, {w, 0.19f, d * 0.93f}, trim, Finish::CastStone);
        } else if (floors % 3 == 1) {
            box(p + V(-w, h * 0.38f, 0), {1.05f, h * 0.38f, d * 0.67f}, tint * 0.63f, Finish::RenderedWall);
            for (float x : {-w * 0.43f, w * 0.43f})
                box(p + V(x, h * 0.5f, -d - 1.42f), {0.23f, h * 0.5f + 0.77f, 0.19f}, trim, Finish::CastStone);
        }
        for (int j = 2; j < floors; ++j)
            box(p + up * (3.18f * j), {w + 0.64f, 0.115f, d + 0.62f}, trim * 0.87f, Finish::CastStone);
        box(p + up * 2.88f, {w + 1.f, 3.03f, d + 1.26f}, concrete, Finish::CastStone);
        box(p + up * 5.94f, {w + 1.24f, 0.18f, d + 1.48f}, trim, Finish::CastStone);
    }

    // End the path under the inner part of the sidewalk. Solve in the
    // actual direction of the walk, allowing for the bend and lot yaw.
    static float walkEnd(V p, float rear, float yaw, float gate, float road, float width) {
        const V out = -rear * V(std::cos(yaw), 0, -std::sin(yaw));
        const V origin = p + gate * V(std::sin(yaw), 0, std::cos(yaw));
        float distance = 10;
        for (int i = 0; i < 3; ++i) {
            const V q = origin + out * distance;
            const V normal = across(glm::normalize(keyPoint(road, q.z + 2) - keyPoint(road, q.z - 2))) * rear;
            const float separation = glm::dot(q - keyPoint(road, q.z), normal);
            distance += (separation - width - 0.64f) / glm::max(0.5f, -glm::dot(normal, out));
        }
        return distance;
    }

    // Match the opening edges used by apartment() in sand.hlsl.
    void casings(V wall, float d, int style, int first, int floors) {
        for (int j = first; j < floors; ++j) {
            const int bays = int(std::round(d * 0.69f));
            const float space = 2 * d / bays;
            const float half = space * (style == 0 ? 0.293f : 0.35f), height = 3.18f * (style == 0 ? 0.256f : 0.332f);
            for (int i = 0; i < bays; ++i) {
                const V centre = wall + V((i + 0.5f) * space - d, (j + 0.52f) * 3.18f, 0.f);
                for (float sign : {-1.f, 1.f}) board(centre + V(sign * half, 0, 0), {0.044f, height, 0.056f}, trim);
                board(centre + up * height, {half + 0.069f, 0.042f, 0.068f}, trim);
                board(centre + up * (height * 0.47f), {half, 0.023f, 0.05f}, trim);
                box(centre - up * height, {half + 0.095f, 0.056f, 0.116f}, cream, Finish::CastStone);
            }
        }
    }
    // The lower storey has the same joinery and lamps as the quay.
    // Upper openings share the wall's bays and have projecting sills.
    void entry(V p, float w, float d, float rear, float gate, V tint, int style, float end, int floors) {
        for (float sign : {-1.f, 1.f}) casings(p + V(0, 0, sign * (d + 0.039f)), w, style, 0, floors);
        plot(p, rear * 1.57079633f, [&] {
            const float x = -rear * gate;
            const V wall = p - V(0, 0, w + 0.039f);
            box(wall + up * 1.54f, {d + 0.003f, 1.613f, 0.028f}, tint,
                style == 0 ? Finish::Siding : Finish::RenderedWall);
            box(wall + up * 3.114f, {d + 0.069f, 0.067f, 0.099f}, cream, Finish::CastStone);
            casings(wall, d, style, 1, floors);
            const V foot = wall + V(x, 0.107f, -0.031f);
            doorway(foot, 0.765f, false);
            const float reach = std::max(0.f, (end - w - 0.07f) * 0.5f);
            if (reach > 0.72f) box(foot - V(0, 0.073f, reach), {0.93f, 0.033f, reach}, concrete, Finish::Flagstone);
            box(foot - V(0, 0.04f, 0.734f), {1.355f, 0.052f, 0.735f}, cream, Finish::CastStone);
            board(foot + V(0, 2.638f, -0.686f), {1.41f, 0.082f, 0.736f}, trim);
            box(foot + V(0, 2.734f, -0.693f), {1.457f, 0.027f, 0.766f}, tint * 0.37f, Finish::CastMetal);
            for (float sign : {-1.f, 1.f}) {
                const V post = foot + V(sign * 1.224f, 0, -1.23f);
                board(post + up * 1.29f, {0.082f, 1.28f, 0.082f}, cream);
                box(post + up * 0.13f, {0.125f, 0.13f, 0.125f}, concrete, Finish::CastStone);
                board(post + up * 2.479f, {0.119f, 0.08f, 0.119f}, trim);
                const float room = d - sign * x - 1.42f;
                const float half = std::min(room * 0.36f, 1.33f);
                sash(foot + V(sign * (1.42f + 0.5f * room), 1.335f, -0.034f), half,
                     0.47f + 0.39f * std::sin(p.x + sign * p.z));
            }
        });
    }

    // Keep the walk clear between two runs of fence. A recessed gate
    // gives the mailbox and carts room behind the edge of the sidewalk.
    void frontYard(V front, float width, float gate, float reach, int address, V stain) {
        if (reach < 2.8f) return;
        const float side = address % 2 ? 1.f : -1.f;
        const V at = front - V(0, 0, reach - 0.31f);
        const V leg = at + V(gate + side * 1.22f, 0, 0);
        const V enamel = address % 3 ? dark : stain;
        if (address % 5 != 1) {
            for (float sign : {-1.f, 1.f}) {
                const float length = width - sign * gate - 0.99f;
                const V a = at + V(gate + sign * 1.22f, 0, 0);
                const V axis(sign, 0, 0);
                const int count = int(std::ceil(length / 2.1f));
                const V fence = address % 4 == 0 ? wood : cream * 0.81f;
                for (int i = 0; i <= count; ++i) {
                    const V post = a + axis * (length * i / count);
                    board(post + up * 0.44f, {0.058f, 0.51f, 0.058f}, fence);
                    board(post + up * 0.956f, {0.069f, 0.018f, 0.069f}, fence * 1.12f);
                    if (i == count) continue;
                    const float half = length / (2 * count);
                    for (float h : {0.24f, 0.74f})
                        board(post + axis * half + up * h, {half, 0.054f, 0.027f}, fence * 0.72f);
                    if (address % 4 == 0) continue;
                    const int slats = int(std::round(half * 11.7f));
                    for (int k = 0; k < slats; ++k) {
                        const V slat = post + axis * (half * (2 * k + 1) / slats) - V(0, 0, 0.043f);
                        const float h = 0.855f - 0.076f * std::sin((k + 0.5f) * 3.14159f / slats);
                        board(slat + up * (0.5f * h + 0.082f), {0.044f, h * 0.5f, 0.014f}, fence);
                        board(slat + up * (h + 0.081f), {0.031f, 0.031f, 0.014f}, fence, 0, 0.7854f);
                    }
                }
            }
        }
        if (address % 4 != 3) {
            dressed(leg + up * 0.529f, {0.062f, 0.59f, 0.062f}, 0.006f, wood);
            beam(leg + up * 0.77f, leg + V(0, 1.064f, -0.307f), 0.038f, wood, Finish::Joinery);
            const V boxBase = leg + V(0, 1.14f, -0.086f);
            board(boxBase - up * 0.042f, {0.132f, 0.039f, 0.302f}, wood);
            box(boxBase + up * 0.079f, {0.136f, 0.081f, 0.288f}, enamel, Finish::CastMetal);
            turned(boxBase + V(0, 0.157f, -0.295f), boxBase + V(0, 0.157f, 0.288f), 0.136f, 0.136f, enamel, 40,
                   Finish::CastMetal);
            const V lip = boxBase + V(0, 0.157f, -0.297f);
            for (int i = 0; i < 24; ++i) {
                const auto rim = [&](int j) {
                    return lip + 0.136f * V(std::cos(j * 0.1309f), std::sin(j * 0.1309f), 0);
                };
                turned(rim(i), rim(i + 1), 0.006f, 0.006f, concrete, 6);
            }
            for (float s : {-1.f, 1.f})
                turned(lip + V(s * 0.136f, 0, 0), lip + V(s * 0.136f, -0.153f, 0), 0.006f, 0.006f, concrete, 6);
            box(boxBase + V(0, 0.231f, -0.305f), {0.047f, 0.012f, 0.021f}, concrete, Finish::Fitting);
            box(boxBase + V(0.145f, 0.231f, 0.067f), {0.01f, 0.149f, 0.011f}, tile, Finish::Fitting);
            box(boxBase + V(0.145f, 0.361f, 0.014f), {0.011f, 0.045f, 0.058f}, V(0.65f, 0.036f, 0.013f),
                Finish::Fitting);
        }
        if (address % 3 == 2) return;
        const V base = at + V(-side * (width + 0.72f), 0, 0.42f);
        for (int i = 0; i <= address % 2; ++i) {
            const V c = base - V(side * i * 0.74f, 0, 0.121f * i);
            const V pigment = i ? V(0.043f, 0.125f, 0.224f) : V(0.024f, 0.082f, 0.054f);
            plot(c, i * 0.26f - 0.089f, [&] {
                const auto first = walls.vertices.size();
                box(c + up * 0.532f, {0.296f, 0.442f, 0.337f}, pigment, Finish::Fitting);
                for (auto j = first; j < walls.vertices.size(); ++j) {
                    auto& q = walls.vertices[j].position;
                    if (q.y < c.y + 0.5f) {
                        q.x = glm::mix(c.x, q.x, 0.79f);
                        q.z = glm::mix(c.z, q.z, 0.83f);
                    }
                }
                box(c + up * 0.957f, {0.316f, 0.047f, 0.356f}, pigment * 1.25f, Finish::Fitting);
                box(c + up * 1.022f, {0.327f, 0.026f, 0.367f}, i ? cream : dark, Finish::Fitting);
                for (float s : {-1.f, 1.f}) {
                    const V hub = c + V(s * 0.244f, 0.118f, 0.219f);
                    turned(hub - V(0.045f, 0, 0), hub + V(0.045f, 0, 0), 0.123f, 0.123f, dark * 0.41f, 12);
                    box(c + V(s * 0.173f, 1.059f, 0), {0.024f, 0.018f, 0.283f}, i ? cream : dark, Finish::Fitting);
                }
                box(c + V(0, 0.824f, -0.335f), {0.097f, 0.044f, 0.009f}, cream * 0.73f, Finish::Fitting);
            });
        }
    }

    // The light falloff belongs to the whole storey, including the wall
    // above and below each opening. Do not restart it for each panel.
    void wallPanel(V foot, float w, float y, float half, V paint, Finish surface) {
        auto& mesh = surface == Finish::Siding ? siding : plaster;
        const auto start = mesh.vertices.size();
        box(foot + V(0, y, 0.154f), {w, half, 0.154f}, paint, surface);
        for (auto i = start; i < mesh.vertices.size(); ++i) {
            auto& v = mesh.vertices[i];
            const float light = 0.76f + 0.21f * (v.position.y - foot.y) / 3.18f;
            v.color = glm::vec4(paint * light, v.color.a);
        }
    }

    // Lay the openings out in the wall's local frame, looking towards +Z.
    // The jambs are the cut ends of the wall itself. Glass is behind the
    // plaster and the rolled sill projects beyond the drip mould.
    void laneWindow(V bay, float width, float height, V paint, Finish surface, V stain, Random& room, bool shutters,
                    bool shade) {
        const float span = std::min(width * (shutters ? 0.46f : 0.66f), shutters ? 0.79f : 1.39f);
        const float low = height - 1.71f;
        const auto panel = [&](float x, float y, float w, float h) {
            wallPanel(bay + V(x, 0, 0), w, y, h, paint, surface);
        };
        panel(0, 0.5f * low, width, 0.5f * low);
        panel(0, 0.5f * (height + 3.18f), width, 0.5f * (3.18f - height));
        for (float s : {-1.f, 1.f}) panel(s * (width + span) * 0.5f, height - 0.855f, (width - span) * 0.5f, 0.855f);
        const V c = bay + V(0, height - 0.855f, 0);
        const float salt = room.uniform();
        const auto start = facades.vertices.size();
        part(facades, c + V(0, 0, 0.28f), {span, 0.855f, 0.018f}, panes * 0.52f);
        for (auto k = start; k < facades.vertices.size(); ++k) facades.vertices[k].uv = {salt, -8};
        const float blind = 0.065f + 0.61f * salt * salt;
        // Hang linen on either side of the recess. The hem draws back
        // towards the jamb while the head keeps its full pleated width.
        for (float sign : {-1.f, 1.f}) {
            const float width = span * (0.29f + 0.48f * room.uniform());
            const float phase = 4.7f * salt + sign;
            for (int j = 0; j <= 32; ++j) {
                const float t = j / 32.f;
                const auto k = std::uint32_t(walls.vertices.size());
                for (float h : {-1.f, 1.f}) {
                    const float fold = t * 31.4f + phase + 0.36f * h;
                    const float reach = width * (0.92f + 0.08f * h);
                    const V q = c + V(sign * (span - t * reach), h * (0.809f + 0.012f * std::sin(fold)),
                                      0.239f + 0.013f * std::sin(fold));
                    const V n = glm::normalize(V(-sign * 0.41f * std::cos(fold), 0, -reach));
                    const V linen = glm::mix(cream, trim, salt) * (0.71f - 0.18f * std::sin(fold));
                    walls.vertices.push_back({q, n, {}, glm::vec4(linen, float(Finish::Canvas) / 8.f)});
                }
                if (j) {
                    if (sign < 0)
                        join(walls, k - 2, 2);
                    else
                        walls.indices.insert(walls.indices.end(), {k - 2, k, k - 1, k - 1, k, k + 1});
                }
            }
        }
        const V shadeTint = cream * room.uniform(0.43f, 0.87f);
        const int slats = int(std::ceil(2 * blind / 0.061f));
        for (int i = 0; i < slats; ++i) {
            const V at = c + V(0, 0.818f - 0.061f * i, 0.205f);
            board(at, {span, 0.026f, 0.014f}, shadeTint);
            board(at + V(0, -0.023f, -0.014f), {span, 0.008f, 0.011f}, shadeTint * 0.74f);
        }
        for (float s : {-1.f, 1.f}) {
            board(c + V(span * s * 0.68f, 0.85f - blind, 0.172f), {0.008f, blind, 0.004f}, shadeTint * 0.87f);
            dressed(c + V(s * (span + 0.026f), 0, -0.016f), {0.045f, 0.851f, 0.039f}, 0.007f, trim);
        }
        part(glazing, c + V(0, 0, 0.154f), {span, 0.85f, 0.005f}, panes);
        for (float s : {-1.f, 1.f}) {
            board(c + V(s * (span - 0.035f), 0, 0.105f), {0.036f, 0.858f, 0.061f}, trim);
            board(c + V(0, s * 0.82f, 0.105f), {span, 0.035f, 0.058f}, trim);
            if (!shutters) continue;
            const float wide = std::min(0.268f, (width - span - 0.12f) * 0.5f);
            const V end = c + V(s * (span + wide + 0.066f), 0, -0.052f);
            board(end, {wide, 0.862f, 0.04f}, stain * 0.46f);
            for (float q : {-1.f, 1.f}) board(end + V(q * (wide - 0.024f), 0, -0.046f), {0.027f, 0.86f, 0.02f}, stain);
            for (int j = -9; j <= 9; ++j)
                board(end + V(0, j * 0.087f, -0.049f), {wide - 0.04f, 0.026f, 0.019f},
                      stain * (1 + 0.09f * std::sin(float(j))));
            for (float y : {-0.817f, 0.f, 0.817f}) board(end + V(0, y, -0.06f), {wide, 0.044f, 0.021f}, stain);
            for (float y : {-0.643f, 0.643f}) {
                const V hinge = end + V(-s * (wide - 0.018f), y, -0.076f);
                turned(hinge - up * 0.051f, hinge + up * 0.051f, 0.013f, 0.013f, dark, 8);
                box(hinge + V(s * 0.067f, 0, 0), {0.067f, 0.015f, 0.006f}, dark, Finish::CastMetal);
                for (float x : {0.041f, 0.109f}) {
                    const V nail = hinge + V(s * x, 0, -0.006f);
                    turned(nail, nail - V(0, 0, 0.006f), 0.006f, 0.004f, concrete, 6);
                }
            }
        }
        const int panels = span > 1 ? 3 : 2;
        for (int i = 1; i < panels; ++i)
            board(c + V(span * (2.f * i / panels - 1), 0, 0.115f), {0.023f, 0.821f, 0.037f}, cream);
        board(c + V(0, 0.083f, 0.089f), {span, 0.034f, 0.041f}, trim);
        dressed(c - V(0, 0.875f, 0.024f), {span + 0.119f, 0.048f, 0.202f}, 0.012f, cream, Finish::CastStone);
        dressed(c - V(0, 0.941f, 0.048f), {span + 0.055f, 0.023f, 0.083f}, 0.007f, trim);
        dressed(c + V(0, 0.924f, -0.036f), {span + 0.122f, 0.022f, 0.118f}, 0.008f, cream);
        board(c + V(0, 0.872f, 0), {span + 0.098f, 0.049f, 0.12f}, trim);
        if (!shade) return;
        // A hinged Bahama awning with individual slats and two props.
        const V pivot = c + V(0, 0.96f, -0.086f);
        const V lip = pivot - V(0, 0.47f, 0.86f);
        for (float s : {-1.f, 1.f}) {
            const V x(s * (span + 0.08f), 0, 0);
            beam(pivot + x, lip + x, 0.033f, stain, Finish::Joinery);
            turned(pivot + x - up * 0.97f, lip + x, 0.016f, 0.014f, dark, 8);
        }
        for (int i = 0; i < 11; ++i) board(glm::mix(pivot, lip, i * 0.1f), {span + 0.107f, 0.021f, 0.054f}, stain);
        board(lip, {span + 0.13f, 0.059f, 0.043f}, stain);
    }

    // Sweep each arch from the capital to the key. Use separate normals
    // for the intrados, fascia and rear face so the inside stays in shade.
    void arcade(V base, float half, V paint) {
        const auto first = std::uint32_t(plaster.vertices.size());
        constexpr int segments = 48;
        const float span = half - 0.155f;
        for (int j = 0; j <= segments + 2; ++j) {
            const float a = 3.14159265f * glm::clamp(j - 1, 0, segments) / segments;
            const bool pier = j == 0 || j == segments + 2;
            const float x = -(pier ? half : span) * std::cos(a), y = 2.06f + 0.81f * std::sin(a);
            const V n = glm::normalize(V(0.81f * std::cos(a), -span * std::sin(a), 0));
            const V q = base + V(x, y, 0);
            const auto put = [&](V at, V normal, V tone) {
                const bool flat = std::abs(normal.z) > 0.99f;
                const V right = flat ? V(1, 0, 0) : glm::normalize(glm::cross(normal, V(0, 0, 1)));
                const P uv = flat ? P(at.x, -at.y) : P(a * half, at.z);
                plaster.vertices.push_back({at, normal, uv, glm::vec4(tone, float(Finish::RenderedWall) / 8.f),
                                            glm::vec4(right, normal.z < 0 ? 1.f : -1.f)});
            };
            const V front(0, 0, -0.15f), rise(0, 3.15f - y, 0);
            const V out = pier ? V(0) : -n;
            const V face(0, 0, -1);
            // The curve springs from two short solid piers. A narrow
            // splayed edge runs continuously around the opening.
            put(q + front + out * 0.037f, face, paint);
            put(q + front + rise, face, paint);
            put(q - front + rise, -face, paint);
            put(q - front, -face, paint);
            put(q - front, n, paint * 0.67f);
            put(q + front - face * 0.029f, n, paint * 0.67f);
            put(q + front - face * 0.029f, glm::normalize(n + face), cream);
            put(q + front + out * 0.037f, glm::normalize(n + face), cream);
            if (!j) continue;
            for (unsigned k : {0u, 2u, 4u, 6u}) {
                if (k >= 4 && (j == 1 || j == segments + 2)) continue;
                const auto i = first + (j - 1) * 8 + k;
                plaster.indices.insert(plaster.indices.end(), {i, i + 1, i + 8, i + 1, i + 9, i + 8});
            }
        }
    }

    // Spin the shoulders and waist of a baluster between square rails.
    void spindle(V foot, V paint) {
        constexpr P lathe[] = {{0.028f, 0},      {0.028f, 0.12f},  {0.022f, 0.139f}, {0.034f, 0.152f}, {0.037f, 0.177f},
                               {0.024f, 0.218f}, {0.016f, 0.407f}, {0.019f, 0.465f}, {0.032f, 0.511f}, {0.031f, 0.526f},
                               {0.022f, 0.544f}, {0.028f, 0.567f}, {0.028f, 0.721f}};
        constexpr int count = 10;
        for (unsigned j = 0; j < std::size(lathe); ++j) {
            const P q = lathe[j];
            const P tangent = lathe[std::min(j + 1, unsigned(std::size(lathe) - 1))] - lathe[j ? j - 1 : 0];
            for (int i = 0; i <= count; ++i) {
                const float a = 6.2831853f * i / count;
                const V radial(std::cos(a), 0, -std::sin(a)), along(-std::sin(a), 0, -std::cos(a));
                const V n = glm::normalize(radial * tangent.y - up * tangent.x);
                const auto k = std::uint32_t(siding.vertices.size());
                siding.vertices.push_back({foot + radial * q.x + up * q.y,
                                           n,
                                           {a * 0.026f + foot.x, -q.y},
                                           glm::vec4(paint, float(Finish::Joinery) / 8.f),
                                           glm::vec4(along, 1)});
                if (i && j) join(siding, k - count - 2, count + 1);
            }
        }
    }

    void gallery(V base, float half, V stain) {
        const V rim = glm::mix(stain, trim, 0.81f);
        dressed(base + up * 0.129f, {half, 0.039f, 0.041f}, 0.007f, rim);
        dressed(base + up * 0.913f, {half, 0.043f, 0.048f}, 0.007f, rim);
        dressed(base + up * 0.963f, {half + 0.006f, 0.021f, 0.067f}, 0.009f, stain);
        const int count = int(std::round(2 * half / 0.165f));
        for (int i = 0; i < count; ++i) {
            const float dx = half * ((2.f * i + 1) / count - 1);
            spindle(base + V(dx, 0.16f, 0), rim * (0.88f + 0.07f * std::sin(dx * 23)));
        }
    }

    // Place the material break on the folded edge of each sheet before
    // rotating the lot into the road frame. No second seam in world space.
    void roofSheets(std::size_t first, V origin, V tangent, float pitch) {
        finish(first, Finish::MetalPanel);
        for (auto j = first; j < walls.vertices.size(); ++j) {
            auto& v = walls.vertices[j];
            const V across = glm::normalize(glm::cross(v.normal, tangent));
            const V q = v.position - origin;
            v.uv = {glm::dot(tangent, q) / pitch, glm::dot(across, q)};
        }
    }

    // A folded zinc channel with open top, turned lip and brackets.
    void rainChannel(V a, V b) {
        constexpr P outline[] = {{0.058f, 0.071f},   {0.058f, -0.019f},  {0.044f, -0.042f}, {0.028f, -0.053f},
                                 {-0.034f, -0.053f}, {-0.057f, -0.031f}, {-0.073f, 0.034f}, {-0.088f, 0.043f}};
        for (unsigned j = 1; j < std::size(outline); ++j) {
            const V lo(0, outline[j - 1].y, outline[j - 1].x), hi(0, outline[j].y, outline[j].x);
            const auto first = std::uint32_t(walls.vertices.size());
            const V outside = glm::normalize(glm::cross(b - a, hi - lo));
            for (float sign : {1.f, -1.f})
                for (V p : {a + lo, b + lo, a + hi, b + hi})
                    walls.vertices.push_back(
                        {p,
                         sign * outside,
                         {},
                         glm::vec4(concrete * (sign > 0 ? 0.98f : 0.39f), float(Finish::CastMetal) / 8.f)});
            join(walls, first, 2);
            walls.indices.insert(walls.indices.end(),
                                 {first + 4, first + 6, first + 5, first + 5, first + 6, first + 7});
            for (int i = 1; i < 20; i += 2) {
                const V q = glm::mix(a, b, i / 20.f) + outside * 0.003f;
                beam(q + lo, q + hi, 0.009f, dark, Finish::Fitting);
            }
            for (V end : {a, b}) {
                const V centre = end + V(0, 0.035f, 0);
                if (end.x > a.x)
                    face(centre, end + lo, end + hi, concrete);
                else
                    face(centre, end + hi, end + lo, concrete);
            }
        }
        const V lip(0, 0.043f, -0.088f);
        turned(a + lip, b + lip, 0.008f, 0.008f, cream, 10);
    }

    // Ceramic number plate. The stroke coordinates read left to right
    // when the camera faces the door along local +Z.
    void plate(V at, int number, V stain) {
        dressed(at, {0.148f, 0.079f, 0.018f}, 0.009f, cream, Finish::CastStone);
        dressed(at - V(0, 0, 0.018f), {0.139f, 0.071f, 0.008f}, 0.005f, stain);
        constexpr const char* digits[] = {
            "103041473818070110",         "062820",   "0618384746340040",
            "07183847453424344341301001", "30380343", "480804344341301001",
            "4738180701103041433404",     "084810",   "1434454738180705143443413010010314",
            "0110304147381807043444"};
        for (int i = 0; i < 3; ++i) {
            const auto point = [&](const char* q) {
                return at + V(0.073f * (i - 1) + 0.011f * (2 - (q[0] - '0')), 0.012f * (q[1] - '0' - 4), -0.031f);
            };
            for (auto q = digits[number % 10]; q[2]; q += 2) turned(point(q), point(q + 2), 0.005f, 0.005f, trim, 6);
            number /= 10;
        }
        for (float s : {-1.f, 1.f}) {
            const V bolt = at + V(s * 0.121f, 0, -0.027f);
            turned(bolt, bolt - V(0, 0, 0.006f), 0.007f, 0.005f, concrete, 8);
        }
    }

    // One pitched metal roof. Intersect the cheek walls, valleys and
    // ridge of the dormer with the same plane used for the standing seams.
    void cottageRoof(V eave, float w, float d, V metal, V paint) {
        const float span = w + 0.47f, run = d + 0.44f;
        const float slope = 0.46f, h = slope * run;
        const V ridge = eave + up * h;
        const V zinc = glm::mix(metal, concrete, 0.42f);
        const V x(span, 0, 0);
        obstacles.push_back({eave + up * (0.5f * h), {span, 0.5f * h + 0.17f, run}});
        dressed(eave - up * 0.06f, {span, 0.071f, run}, 0.01f, cream);
        for (float s : {-1.f, 1.f}) {
            const V end = eave + V(0, 0, s * run);
            const int count = int(std::ceil(span * 2 / 0.54f));
            const auto first = walls.vertices.size();
            face(end - x, end + x, ridge - x, metal);
            face(end + x, ridge + x, ridge - x, metal);
            roofSheets(first, end - x, V(1, 0, 0), 2 * span / count);
            const V shift(s * w, 0, 0);
            const auto gable = walls.vertices.size();
            face(eave + shift + V(0, 0, s * run), eave + shift - V(0, 0, s * run), ridge + shift, paint);
            finish(gable, Finish::Siding);
            dressed(end - up * 0.063f, {span + 0.025f, 0.091f, 0.048f}, 0.007f, cream);
            for (float q : {-1.f, 1.f}) beam(end + x * q, ridge + x * q, 0.064f, trim, Finish::Joinery);
            for (int j = 1; j < count; ++j) {
                const V dx = x * (2.f * j / count - 1);
                beam(end + dx, ridge + dx, 0.015f, zinc, Finish::Fitting);
            }
        }
        turned(ridge - x, ridge + x, 0.077f, 0.077f, zinc, 16);
        const V chimney = ridge + V(w * 0.63f, -slope * 1.25f, 1.25f);
        turned(chimney - up * 0.13f, chimney + up * 0.62f, 0.108f, 0.108f, zinc, 16);
        turned(chimney + up * 0.48f, chimney + up * 0.615f, 0.142f, 0.141f, dark, 16);
        turned(chimney + up * 0.61f, chimney + up * 0.708f, 0.181f, 0.043f, zinc, 18);

        const V foot = eave + V(0, 0.57f, 0.57f / slope - run);
        const V top = foot + up * 1.013f;
        const V peak = top + up * 0.495f, valley = peak + V(0, 0, 1.51f / slope);
        const V lip = V(0, 0, -0.196f);
        const V blue(0.046f, 0.164f, 0.137f);
        dressed(foot + up * 0.524f, {0.964f, 0.554f, 0.087f}, 0.012f, paint);
        dressed(foot + V(0, 0.548f, -0.104f), {0.572f, 0.429f, 0.056f}, 0.012f, cream);
        board(foot + V(0, 0.547f, -0.162f), {0.513f, 0.378f, 0.01f}, dark);
        for (int i = 0; i < 10; ++i)
            board(foot + V(0, 0.208f + i * 0.074f, -0.183f), {0.51f, 0.021f, 0.026f}, blue * 0.67f);
        const auto start = walls.vertices.size();
        face(top + V(0.963f, 0, -0.06f), top + V(-0.963f, 0, -0.06f), peak + V(0, 0, -0.06f), paint);
        finish(start, Finish::Siding);
        for (float s : {-1.f, 1.f}) {
            const V dx(0.963f * s, 0, 0), corner = top + dx, meet = corner + V(0, 0, 1.013f / slope);
            const auto side = walls.vertices.size();
            if (s > 0)
                face(foot + dx, corner, meet, paint);
            else
                face(meet, corner, foot + dx, paint);
            finish(side, Finish::Siding);
            const auto cut = walls.vertices.size();
            face(corner + lip, peak + lip, meet, metal);
            face(peak + lip, valley, meet, metal);
            roofSheets(cut, corner + lip, V(0, 0, 1), 0.46f);
            beam(peak + lip, corner + lip, 0.061f, blue, Finish::Joinery);
            beam(corner + lip, meet, 0.053f, blue, Finish::Joinery);
            beam(meet, valley, 0.035f, zinc, Finish::Fitting);
            beam(foot + dx, meet, 0.028f, zinc, Finish::Fitting);
            const V shutter = foot + V(s * 0.762f, 0.534f, -0.134f);
            dressed(shutter, {0.157f, 0.424f, 0.038f}, 0.009f, blue);
            for (int k = -5; k <= 5; ++k)
                board(shutter + V(0, k * 0.065f, -0.042f), {0.12f, 0.019f, 0.011f}, cream * 0.76f);
        }
        beam(peak + lip, valley, 0.046f, zinc, Finish::Fitting);
    }

    void laneHome(V p, float w, float d, float gate, float reach, int floors, V paint, bool cottage, int id) {
        Random room{731023u + unsigned(id) * 241u};
        const V stains[] = {
            {0.034f, 0.123f, 0.116f}, {0.068f, 0.121f, 0.168f}, {0.265f, 0.086f, 0.046f}, {0.096f, 0.17f, 0.113f}};
        const V stain = stains[id % 4];
        const Finish skin = cottage ? Finish::Siding : Finish::RenderedWall;
        const float h = floors * 3.18f;
        const V front = p - V(0, 0, d);
        box(p + up * 0.033f, {w + 0.046f, 0.186f, d + 0.04f}, concrete, Finish::CastStone);
        const bool arches = !cottage && id % 3 != 0;
        const float depth = arches ? 1.97f : 1.66f;
        const float post = w - 0.24f;
        frontYard(front, w, gate, reach, id, stain);
        const V line = front - V(0, 0, depth);
        // Electrical service at the side of the house, below the first sill.
        const V service = p + V(w + 0.106f, 1.42f, -d + 0.41f);
        box(service, {0.112f, 0.26f, 0.156f}, concrete, Finish::CastMetal);
        turned(service + V(0.112f, 0.086f, 0), service + V(0.194f, 0.086f, 0), 0.115f, 0.094f, dark, 16);
        turned(service + V(0.195f, 0.086f, 0), service + V(0.199f, 0.086f, 0), 0.081f, 0.081f, cream, 16);
        turned(service - up * 1.46f, service - up * 0.25f, 0.028f, 0.028f, concrete, 8);
        obstacles.push_back({line + V(0, h * 0.5f, depth * 0.5f), {w + 0.23f, h * 0.5f + 0.25f, depth * 0.5f + 0.4f}});
        // A full storey of side windows, including the returns that the
        // road sees first. The rear veranda has its own sliding doors.
        for (float s : {-1.f, 1.f}) {
            const V edge = p + V(w * s, 0, 0);
            plot(edge, -s * 1.57079633f, [&] {
                const int bays = int(std::round(0.54f * d));
                const float width = (d - 0.31f) / bays;
                for (int j = 0; j < floors; ++j)
                    for (int i = 0; i < bays; ++i) {
                        const V centre = edge + V((2 * i + 1 - bays) * width, j * 3.18f, 0);
                        const bool screen = cottage && (i + j + id) % 4 != 0;
                        laneWindow(centre, width, 2.52f, paint, skin, stain, room, screen,
                                   !screen && (i + id) % 3 != 0);
                    }
            });
            for (float t : {-1.f, 1.f}) {
                const V corner = edge + V(0, 0, t * d);
                board(corner + V(-s * 0.045f, h * 0.5f, -t * 0.14f), {0.083f, h * 0.5f, 0.174f}, cream);
                const V down = corner + V(s * 0.099f, 0, -t * 0.2f);
                turned(down + up * 0.23f, down + up * (h - 0.32f), 0.053f, 0.053f, concrete, 10);
                turned(down + up * (h - 0.32f), down + V(s * 0.29f, h - 0.061f, 0), 0.053f, 0.057f, concrete, 10);
                turned(down + up * 0.24f, down + V(s * 0.21f, 0.124f, 0), 0.054f, 0.056f, dark, 10);
                for (float y = 0.57f; y < h - 0.4f; y += 2.31f)
                    box(down + up * y, {0.063f, 0.023f, 0.066f}, dark, Finish::Fitting);
            }
            board(edge + V(0.37f * s, h - 0.081f, 0), {0.093f, 0.082f, d + 0.419f}, cottage ? cream : stain);
        }
        box(p + V(0, h * 0.5f, d - 0.154f), {w, h * 0.5f, 0.154f}, paint, skin);
        for (int j = 0; j < floors; ++j) {
            const V wall = front + up * (3.18f * j);
            const V deck = line + up * (3.18f * j);
            const V door = wall + V(gate, 0, 0);
            if (j)
                wallPanel(door, 1.196f, 1.59f, 1.59f, paint, skin);
            else {
                wallPanel(door, 1.196f, 2.89f, 0.29f, paint, skin);
                for (float s : {-1.f, 1.f}) wallPanel(door + V(0.963f * s, 0, 0), 0.233f, 1.30f, 1.30f, paint, skin);
            }
            doorway(door + V(0, 0.193f, -0.008f), 0.73f, false, false, !j);
            if (!j) {
                plate(door + V(1.054f, 1.582f, -0.016f), 200 + id, stain);
                porchPot(door + V(-1.259f, 0.188f, -0.663f), unsigned(id));
                for (int i = 0; i < 11; ++i)
                    board(deck + V(0, 2.987f, depth * (i + 0.5f) / 11), {w, 0.026f, depth / 22 - 0.002f},
                          cream * room.uniform(0.64f, 0.8f));
            }
            for (float s : {-1.f, 1.f}) {
                const float length = w - gate * s - 1.196f;
                const int bays = length > 4.91f ? 2 : 1;
                const float half = length / (2 * bays);
                for (int b = 0; b < bays; ++b)
                    laneWindow(door + V(s * (1.196f + (2 * b + 1) * half), 0, 0), half, 2.59f, paint, skin, stain, room,
                               cottage && half > 1.3f, false);
            }
            dressed(deck + V(0, 0.079f, depth * 0.5f), {w + 0.074f, 0.109f, depth * 0.5f + 0.24f}, 0.012f, cream,
                    Finish::Flagstone);
            board(deck + V(0, 0.053f, -0.251f), {w + 0.088f, 0.051f, 0.024f}, stain);
            const int bays = std::max(3, int(std::round(post * 0.56f)));
            for (int i = 0; i <= bays; ++i) {
                const V foot = deck + V(post * (2.f * i / bays - 1.f), 0, 0);
                const float r = arches ? 0.16f : 0.091f;
                const float head = arches ? 2.06f : 3.116f;
                dressed(foot + up * ((head + 0.16f) * 0.5f), {r, (head - 0.16f) * 0.5f, r}, 0.014f, trim,
                        arches ? Finish::CastStone : Finish::Joinery);
                box(foot + up * 0.41f, {r + 0.048f, 0.23f, r + 0.048f}, paint, Finish::CastStone);
                box(foot + up * 0.659f, {r + 0.065f, 0.034f, r + 0.065f}, cream, Finish::CastStone);
                const float cap = arches ? 2.06f : 2.85f;
                dressed(foot + up * cap, {r + 0.064f, 0.048f, r + 0.064f}, 0.011f, cream, Finish::CastStone);
                dressed(foot + up * (cap - 0.075f), {r + 0.033f, 0.029f, r + 0.033f}, 0.009f, trim, Finish::CastStone);
                dressed(foot + up * (cap - 0.121f), {r + 0.018f, 0.013f, r + 0.018f}, 0.005f, cream, Finish::CastStone);
                if (arches && i < bays) arcade(foot + V(post / bays, 0, 0), post / bays, glm::mix(paint, cream, 0.31f));
                if (!arches)
                    for (float s : {-1.f, 1.f}) {
                        if ((i == 0 && s < 0) || (i == bays && s > 0)) continue;
                        beam(foot + up * 2.35f, foot + V(s * 0.649f, 2.99f, 0), 0.056f, cream, Finish::Joinery);
                    }
            }
            const float side = id % 2 ? 1.f : -1.f;
            const V bloom = id % 3 ? V(0.71f, 0.066f, 0.11f) : V(0.89f, 0.35f, 0.074f);
            if (!j && id >= 8 && id <= 13) {
                const float half = post / bays;
                for (int i = 0; i < bays; ++i) {
                    const float x = -post + (2 * i + 1) * half;
                    if (std::abs(x - gate) < half) continue;
                    gallery(deck + V(x, 0.19f, 0), half - (arches ? 0.165f : 0.093f), stain);
                }
            }
            if (j) {
                rail(deck + up * 0.19f, post);
                if (id % 3 != 1)
                    planter(deck + V(side * post * (1 - 1.f / bays), 1.01f, -0.205f), 0.86f, 0.135f, 0.145f, wood,
                            0.71f, bloom);
                for (float s : {-1.f, 1.f}) rail(deck + V(s * post, 0.19f, depth * 0.5f), depth * 0.5f, true);
            }
            board(deck + up * 3.017f, {w + 0.077f, 0.109f, 0.122f}, arches ? paint : cream);
            if (!j && id % 3 != 0) {
                const V end = deck - V(side * post * (1 - 1.f / bays), -0.19f, -0.51f);
                planter(end + up * 0.213f, 0.76f, 0.21f, 0.211f, wood, 0.36f, bloom, true);
            }
            if (!j && reach > depth) {
                box(door - V(0, -0.037f, (reach + depth) * 0.5f), {0.91f, 0.033f, (reach - depth) * 0.5f}, concrete,
                    Finish::Flagstone);
                dressed(door - V(0, -0.082f, depth + 0.391f), {1.05f, 0.054f, 0.215f}, 0.009f, cream,
                        Finish::CastStone);
                dressed(door - V(0, -0.139f, depth + 0.414f), {1.073f, 0.023f, 0.225f}, 0.007f, trim,
                        Finish::Flagstone);
            }
        }
        const V top = line + up * h;
        box(top + V(0, 0, depth * 0.5f), {w + 0.26f, 0.115f, depth * 0.5f + 0.383f}, cream, Finish::CastStone);
        if (cottage) {
            // A lean-to pitched down from the main gable. Rafters overhang
            // the front beam, and a narrow fascia closes their cut ends.
            const float run = depth + 0.54f;
            const auto first = walls.vertices.size();
            const V a = top + V(-w - 0.29f, 0.14f, -0.54f), b = top + V(w + 0.29f, 0.14f, -0.54f);
            const float overlap = (0.14f - 0.46f * 0.44f + run * 0.109f) / (0.46f - 0.109f);
            const V slope(0, 0.109f * (run + overlap), run + overlap);
            beam(a + slope, b + slope, 0.022f, concrete, Finish::Fitting);
            face(a, b, a + slope, stain);
            face(b, b + slope, a + slope, stain);
            roofSheets(first, a, V(1, 0, 0), (b.x - a.x) / 20);
            beam(a, b, 0.085f, cream, Finish::Joinery);
            const V gutter(0, -0.019f, -0.138f);
            rainChannel(a + gutter, b + gutter);
            for (int i = 0; i <= 20; ++i) {
                const V q = glm::mix(a, b, i / 20.f);
                beam(q, q + slope, 0.012f, concrete, Finish::Fitting);
            }
            const V elbow = b + gutter - V(0.11f, 0, 0);
            const V drop = line + V(post + 0.187f, 0, 0);
            turned(elbow, elbow - up * 0.192f, 0.049f, 0.049f, concrete);
            turned(elbow - up * 0.192f, drop + up * (h - 0.418f), 0.049f, 0.049f, concrete);
            turned(drop + up * (h - 0.418f), drop + up * 0.313f, 0.049f, 0.049f, concrete);
            turned(drop + up * 0.313f, drop + V(0, 0.227f, -0.317f), 0.049f, 0.049f, concrete);
            for (float y = 0.66f; y < h - 0.42f; y += 1.56f) {
                turned(drop + up * y, drop + up * (y + 0.033f), 0.056f, 0.056f, dark);
                board(drop + V(-0.062f, y, 0), {0.052f, 0.017f, 0.019f}, dark);
            }
            for (V end : {a, b}) {
                beam(end, end + slope, 0.061f, cream, Finish::Joinery);
                const auto cut = walls.vertices.size();
                const V knee = end + V(0, 0, slope.z);
                if (end.x > top.x)
                    face(end, end + slope, knee, paint);
                else
                    face(end, knee, end + slope, paint);
                finish(cut, Finish::Siding);
            }
            for (int i = 0; i <= 16; ++i) {
                const V end = glm::mix(a, b, i / 16.f);
                beam(end - up * 0.099f, end + slope - up * 0.099f, 0.061f, cream, Finish::Joinery);
            }
        } else {
            const V parapet = top + V(0, 0.29f, -0.22f);
            box(parapet, {w + 0.18f, 0.238f, 0.148f}, paint, skin);
            box(parapet + up * 0.255f, {w + 0.23f, 0.043f, 0.191f}, cream, Finish::CastStone);
            box(parapet + V(gate, 0.363f, 0), {1.62f, 0.129f, 0.188f}, paint, skin);
            box(parapet + V(gate, 0.51f, 0), {1.67f, 0.04f, 0.21f}, trim, Finish::CastStone);
        }
    }

    void inland() {
        constexpr float spines[] = {-72.5f, -14.5f, 43.5f};
        const auto point = [&](int i) {
            const V v = keyPoint(spines[i], StreetPlan::north);
            return P(v.x, v.z);
        };
        const StreetPlan plan(point(0), point(1), point(2));
        neighbourhood(plan);
        // Keep low spreading branches out of traffic. Preserve each tree's
        // seed and position so the rest of the town remains unchanged.
        for (auto& plant : gardens) {
            if (plant.palm || plant.at.y < -88.f || plant.at.y > -21.f) continue;
            float clear = 20.f;
            for (const auto& link : plan.links)
                clear = std::min(clear, StreetPlan::distance(plant.at, link) - link.half);
            plant.scale = std::min(plant.scale, std::max(0.19f, (clear - 0.87f) / 5.7f));
        }
        // Vary the distance between successive cross streets without
        // accumulating a drift at the far end of the island.
        const auto row = [](int j) { return StreetPlan::north + j * 30.f + 3.9f * std::sin(j * 1.03f); };
        std::vector<P> bankWalks;
        Random yards{75641u}, detail{985612u};
        for (int j = 0; j < 34; ++j) {
            const float a = row(j), b = row(j + 1), z = (a + b) * 0.5f;

            const bool bank = j >= 4 && j < 7;
            const auto branches = [](int row, int road) {
                const bool through = row % 7 == 3 || row == 33;
                return through || (row % 3 == 1 && road <= 1) || (row % 3 == 2 && road >= 1);
            };
            constexpr float widths[] = {3.15f, 4.38f, 3.02f};
            for (int road = 0; road < 3; ++road) {
                const float spine = spines[road], width = widths[road];
                const bool join = branches(j, road);
                if (join) {
                    const bool left = road == 0 || branches(j, road - 1);
                    const bool right = road == 2 || branches(j, road + 1);
                    intersection(spine, a, width, left, right);
                    const auto branch = [&](float x, float stop) {
                        avenue(
                            [&](float t, float d) {
                                const float z = a - d;
                                return glm::mix(keyPoint(spine, z) + V(x, 0, 0), keyPoint(stop, z), t);
                            },
                            4, branchWidth, false);
                    };
                    if (road == 0) {
                        avenue(
                            [&](float t, float d) {
                                return glm::mix(keyPoint(-94, a - d),
                                                keyPoint(spine, a - d) - V(width + turnRadius, 0, 0), t);
                            },
                            4, branchWidth, false);
                    }
                    if (road == 2)
                        branch(width + turnRadius, 94);
                    else if (right)
                        avenue(
                            [&](float t, float d) {
                                return glm::mix(
                                    keyPoint(spine, a - d) + V(width + turnRadius, 0, 0),
                                    keyPoint(spines[road + 1], a - d) - V(widths[road + 1] + turnRadius, 0, 0), t);
                            },
                            8, branchWidth, false);
                }
                if (bank && road == 0) continue;
                const float from = join ? a + cutback : a;
                const float to = branches(j + 1, road) ? b - cutback : b;
                avenue([&](float t, float d) { return keyPoint(spine, glm::mix(from, to, t)) + V(d, 0, 0); }, 6, width,
                       road == 1);
            }
            if (j % 9 == 4) mast(keyPoint(13, z), rng.uniform(25, 49));
            // Taller groups around the avenue, a low shore with gaps between the houses.
            const float centre = 0.5f + 0.5f * std::cos(0.87f * j - 1.72f);
            for (int k = -3; k <= 3; ++k) {
                const float x = 29.f * k + (bank && k == -2 ? 4.1f : 0.f);
                const V p = keyPoint(x + rng.uniform(-1.45f, 1.45f), z + rng.uniform(-1.17f, 1.17f));
                const bool apartments = std::abs(k) < 3 && rng.uniform() < (j < 2 ? 0.13f : 0.08f + 0.39f * centre);
                const bool tower = (j >= 23 && j <= 29 && std::abs(k) < 3 && (j * 17 + k * 7) % 11 < 4);
                int floors = apartments ? 4 + int(rng.uniform(0.f, 2.f + (j < 3 ? 1.f : 5.f) * centre))
                                        : 1 + int(rng.next() % 3);
                int style = apartments ? 1 + int(rng.next() % 3) : (rng.uniform() < 0.57f ? 0 : 2);
                if (tower) {
                    floors = 8 + int(detail.next() % 13) + (j == 26 ? 8 : 0);
                    style = 1;
                }
                const float w = tower ? 7.48f : apartments ? rng.uniform(6.23f, 8.15f) : rng.uniform(4.44f, 7.72f);
                const float d = tower ? detail.uniform(6.39f, 7.94f) : rng.uniform(4.18f, 6.78f);
                const V paints[] = {cream,
                                    trim,
                                    {0.41f, 0.51f, 0.5f},
                                    {0.59f, 0.38f, 0.265f},
                                    {0.57f, 0.51f, 0.335f},
                                    {0.38f, 0.438f, 0.491f}};
                const bool localHouse = k <= -2 && j >= 1 && j <= 10 && !apartments;
                const int address = 2 * j + k + 3;
                if (localHouse) floors = std::min(floors, address % 4 == 3 ? 1 : 2);
                V tint = tower ? glm::mix(V(0.21f, 0.3f, 0.36f), trim, 0.44f + 0.4f * std::sin(z + x))
                               : paints[rng.next() % 6] * rng.uniform(0.72f, 1.04f);
                if (localHouse) {
                    constexpr V wallColours[] = {{0.32f, 0.53f, 0.46f}, {0.64f, 0.48f, 0.28f},  {0.57f, 0.31f, 0.224f},
                                                 {0.24f, 0.37f, 0.43f}, {0.66f, 0.58f, 0.427f}, {0.49f, 0.52f, 0.33f},
                                                 {0.7f, 0.66f, 0.55f}};
                    tint = glm::mix(tint, wallColours[address % 7], 0.78f);
                }
                const bool coastal = std::abs(k) == 3;
                const float rear = k == 3 || k % 2 == 0 ? 1.f : -1.f;
                ++buildings;
                const V along = glm::normalize(keyPoint(x, z + 3) - keyPoint(x, z - 3));
                const V front = glm::normalize(keyPoint(x + 3, z) - keyPoint(x - 3, z));
                const float yaw = glm::mix(bearing(front) - 1.570796f, bearing(along), coastal ? 0.86f : 0.56f) +
                                  yards.uniform(-0.072f, 0.072f);
                plot(p, yaw, [&] {
                    wing(p, w, d, floors, tint, style, localHouse ? rear : 0.f);
                    if (tower)
                        hotel(p, w, d, floors, tint);
                    else if (coastal || (!apartments && detail.uniform() < 0.54f))
                        veranda(p, w, d, rear, floors, tint, detail, coastal, yaw);
                    if (apartments && !tower && floors >= 6) {
                        const float step = k % 2 ? -1.f : 1.f;
                        wing(p + V(step * w * 0.23f, 0, d + 1.98f), 0.71f * w, 2.25f, floors - 2, tint * 0.8f, 2);
                    }
                    const bool drive = j < 22 && k != 3;
                    float gate = drive ? d * glm::clamp(detail.uniform(-0.66f, 0.66f), -0.36f, 0.36f) : 0.f;
                    if (localHouse) {
                        const float post = d - 0.24f;
                        const int bays = std::max(3, int(std::round(post * 0.56f)));
                        gate = bays % 2 ? 0.f : std::copysign(post / bays, gate);
                    }
                    const int road = std::min(2, (k + 3) / 2);
                    const float reach = (k == 3 || (bank && k <= -2)) ? w + 3.4f
                                                                      : walkEnd(p, rear, yaw, gate, spines[road],
                                                                                road == 1   ? 4.38f
                                                                                : road == 0 ? 3.15f
                                                                                            : 3.02f);
                    if (bank && k <= -2) {
                        const V walk = p + glm::mat3(glm::rotate(glm::mat4(1), yaw, up)) * V(-rear * reach, 0, gate);
                        bankWalks.emplace_back(walk.x, walk.z);
                    }
                    if (localHouse) {
                        plot(p, rear * 1.57079633f,
                             [&] { laneHome(p, d, w, -rear * gate, reach - w, floors, tint, style == 0, address); });
                    } else if (!apartments && !tower)
                        entry(p, w, d, rear, gate, tint, style, reach, floors);
                    else if (drive) {
                        if (reach > w)
                            box(p + V(-rear * (w + reach) * 0.5f, 0.034f, gate), {(reach - w) * 0.5f, 0.033f, 1.15f},
                                concrete, Finish::Flagstone);
                        box(p + V(-rear * w, 1.24f, gate), {0.089f, 1.24f, 0.76f}, wood, Finish::Joinery);
                        box(p + V(-rear * (w + 0.69f), 2.64f, gate), {0.86f, 0.103f, 1.33f}, trim, Finish::CastStone);
                    }
                    if (j < 12 && !coastal && !(bank && k == -2)) {
                        const float stop = std::min(11.25f, p.z - keyPoint(x, a).z - 4.1f);
                        box(p - V(0, 0, (stop + d) * 0.5f), {1.12f, 0.083f, (stop - d) * 0.5f}, concrete,
                            Finish::Flagstone);
                        box(p + V(0, 0.074f, -d - 1.6f), {w + 0.36f, 0.051f, 1.6f}, concrete * 1.14f,
                            Finish::Flagstone);
                        for (float side : {-1.f, 1.f})
                            box({p.x + side * (w * 0.5f + 0.72f), grade + 0.34f, p.z - stop + 0.32f},
                                {w * 0.5f - 0.65f, 0.36f, 0.093f}, tint * 0.72f, Finish::RenderedWall);
                    }
                });
                // Put the large trees on the garden side of each plot.
                const V axis(std::cos(yaw), 0, -std::sin(yaw)), line(-axis.z, 0, axis.x);
                const auto plant = [&](float dx, float dz, float size, bool palm) {
                    const V q = p + axis * (rear * dx) + line * dz;
                    if (bank && k <= -2 && std::abs(q.x - keyPoint(spines[0], q.z).x) < 9.f) return;
                    // Leave the return wing, the avenue and the side lane clear.
                    const float gap = std::abs(dz);
                    if (coastal && dx > 0 && dx < w + 0.9f && gap < d + 3.48f) return;
                    if (gap > 7.f && gap < d + 3.52f && (tower || (apartments && floors >= 6))) return;
                    if (std::abs(q.z - a) < 3.29f || std::abs(q.z - b) < 3.29f) return;
                    for (float road : spines)
                        if (std::abs(q.x - keyPoint(road, q.z).x) < (road == -14.5f ? 5.59f : 4.39f)) return;
                    garden(q.x, q.z, grade - (size < 0.44f && !palm ? size * 2.12f : 0.1f), size, palm);
                };
                if (!coastal)
                    plant(rng.uniform(9.7f, 11.7f), rng.uniform(-5.f, 5.f), rng.uniform(0.91f, 1.54f),
                          rng.uniform() < 0.27f);
                const float side = yards.next() % 2 ? 1.f : -1.f;
                const float offset = yards.uniform(-3.f, 4.f);
                const int stand = j < 18 ? 3 + int(yards.next() % 4) : 2;
                for (int i = 0; i < stand; ++i) {
                    const float t = i == 0 ? -side : side;
                    plant(offset + yards.uniform(-4.2f, 4.2f), t * yards.uniform(8.36f, 9.78f),
                          yards.uniform(0.49f, 1.54f), i == 1);
                }
                if (coastal) {
                    for (int i = 0; i < 7; ++i) {
                        const float t = i % 2 == 0 ? 1.f : -1.f;
                        plant(yards.uniform(8.8f, 19.3f), t * yards.uniform(9.93f, 10.84f), yards.uniform(0.31f, 1.35f),
                              i == 2 || i == 5);
                    }
                }
            }
        }
        bankRoad(spines[0], row(4), row(7), bankWalks);
    }

    // Raised letters on a plaster entrance tablet. Lay random-length
    // courses of cut stone under its projecting coping.
    void entrance() {
        const V p(-3.31f, grade, -26.04f);
        plot(p, 2.71f, [&] {
            Random mason{7018u};
            box(p + up * 0.23f, {1.71f, 0.24f, 0.279f}, wood);
            for (int j = 0; j < 3; ++j) {
                for (float start = -1.71f; start < 1.7f;) {
                    float end = std::min(start + mason.uniform(0.21f, 0.49f), 1.71f);
                    if (end > 1.59f) end = 1.71f;
                    box(p + V(0.5f * (start + end), 0.073f + j * 0.155f, 0),
                        {0.5f * (end - start) - 0.005f, 0.071f, mason.uniform(0.287f, 0.326f)},
                        V(0.395f, 0.346f, 0.265f) * mason.uniform(0.44f, 1.31f));
                    start = end;
                }
            }
            box(p + up * 0.499f, {1.76f, 0.054f, 0.352f}, trim);
            box(p + up * 0.899f, {1.49f, 0.37f, 0.188f}, V(0.69f, 0.724f, 0.641f));
            for (float sign : {-1.f, 1.f}) {
                box(p + V(sign * 1.52f, 0.894f, 0), {0.096f, 0.36f, 0.272f}, concrete);
                box(p + V(sign * 1.52f, 1.268f, 0), {0.14f, 0.04f, 0.301f}, trim);
            }
            // Run a continuous moulding along the shallow arch.
            const V ink(0.023f, 0.065f, 0.053f);
            for (int k = -18; k <= 18; ++k) {
                const float t = k / 18.f, rise = 0.246f * (1.f - t * t);
                box(p + V(t * 1.44f, 1.255f + rise * 0.5f, 0), {0.0401f, 0.015f + rise * 0.5f, 0.184f}, cream);
                part(walls, p + V(t * 1.44f, 1.299f + rise, 0), {0.044f, 0.043f, 0.263f}, trim, 0, -0.33f * t);
            }
            // Each pair of coordinates is a point in a continuous pen stroke.
            const char* strokes[] = {
                "4130100105163645", "103041453616050110", "06003041423303", "062046", "000646", "1333", "0006",
                "400346",           "40000646",           "0333",           "002340", "2326",   "2346"};
            const int columns[] = {0, 1, 2, 3, 4, 3, 6, 6, 7, 7, 8, 8, 2};
            const auto point = [&](int i, const char* q) {
                return p + V((columns[i] - 4) * 0.299f + (q[0] - '2') * 0.052f, 1.077f - (q[1] - '0') * 0.058f, 0.204f);
            };
            for (int i = 0; i < 13; ++i)
                for (const char* q = strokes[i]; *q && q[2]; q += 2) {
                    const V a = point(i, q), b = point(i, q + 2);
                    part(walls, (a + b) * 0.5f, {0.5f * glm::distance(a, b) + 0.011f, 0.019f, 0.022f}, ink, 0,
                         std::atan2(b.y - a.y, b.x - a.x));
                }
            for (float side : {-1.f, 1.f}) box(p + V(side * 0.44f, 1.22f, 0.197f), {0.32f, 0.009f, 0.016f}, ink);
            part(walls, p + V(0, 1.22f, 0.196f), {0.046f, 0.046f, 0.018f}, ink, 0, 0.785f);
        });
    }

    void district() {
        lot(-83, 38, 2);
        lot(-46, 36, 0);
        lot(-12.5f, 31, 1);
        lot(45, 30, 1);
        lot(75, 30, 2);
        inland();
        entrance();
    }
};
} // namespace demo::island
