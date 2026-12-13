#pragma once

// Coastal lots, in metres. The channel runs east-west. South-facing houses
// open onto the water, with a service road along their north boundary.
#include "StreetPlan.h"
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
    MeshData walls, glass, pools, rooms, glazing, diffusers, vines;
    Random rng{98512u};
    int homes = 0;
    struct Planting {
        P at;
        float h, scale;
        bool palm;
    };
    std::vector<Planting> gardens;
    std::vector<P> beds, palmWells;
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
        CastIron = 12,
        Plain = 8
    };
    void finish(std::size_t start, Finish coating) {
        for (auto k = start; k < walls.vertices.size(); ++k) walls.vertices[k].color.a = float(coating) / 8.f;
    }
    void box(V p, V half, V tint, Finish coating = Finish::Plain) {
        const auto first = walls.vertices.size();
        part(walls, p, half, tint);
        if (coating != Finish::Plain) finish(first, coating);
    }
    void beam(V a, V b, float radius, V tint, Finish coating) {
        const V v = b - a;
        const float span = glm::length(v);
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
        const float ridge = std::max(w - 0.72f * d, 0.52f);
        box(p, {w, 0.103f, d}, cream);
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
        if (shakes)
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
    void rail(V p, float half) {
        for (float y : {0.13f, 0.96f}) box(p + V(0, y, 0), {half, 0.038f, 0.042f}, trim);
        const int count = std::max(2, int(half * 2.7f));
        for (int i = 0; i <= count; ++i)
            box(p + V(half * (2.f * i / count - 1), 0.49f, 0), {0.022f, 0.49f, 0.024f}, trim);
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
            beam(end, peak, 0.082f, cream, Finish::Timber);
            beam(end + V(0, 0, 2.26f), ridge, 0.048f, concrete, Finish::Fitting);
            beam(end, end + V(0, 0, 2.22f), 0.081f, cream, Finish::Timber);
            const V post = sill + V(side * 2.12f, 0, 0);
            beam(post - up * 3.29f, post, 0.098f, trim * 0.83f, Finish::Timber);
            beam(post - up * 0.92f, post - V(side * 0.82f, 0.16f, 0), 0.066f, wood, Finish::Timber);
            box(post - up * 3.02f, {0.14f, 0.27f, 0.14f}, cream);
        }
        beam(peak, ridge, 0.063f, roof * 1.32f, Finish::Fitting);
        beam(left - up * 0.073f, right - up * 0.073f, 0.114f, cream, Finish::Timber);
        const V grille = sill + V(0, 0.451f, -0.032f);
        box(grille, {0.512f, 0.241f, 0.034f}, dark, Finish::Timber);
        for (int k = -3; k <= 3; ++k)
            box(grille + V(0, k * 0.064f, -0.049f), {0.485f, 0.014f, 0.039f}, paint * 0.8f, Finish::Timber);
    }

    void gallery(V deck, float w) {
        const float span = w + 0.36f;
        const V rim = deck + V(0, 0, -2.46f);
        rail(rim, span);
        beam(rim - V(span, 0.04f, 0), rim + V(span, -0.04f, 0), 0.085f, wood, Finish::Timber);
        for (float side : {-1.f, 1.f}) {
            const V end = rim + V(side * span, 0, 0);
            for (float h : {0.12f, 0.96f}) beam(end + up * h, end + V(0, h, 2.49f), 0.043f, cream, Finish::Timber);
            for (int j = 0; j <= 9; ++j) box(end + V(0, 0.48f, j * 0.27f), {0.022f, 0.48f, 0.022f}, trim);
            for (float x : {span, span * 0.46f}) box(rim + V(side * x, 0.51f, 0), {0.064f, 0.54f, 0.064f}, cream);
            const V trough = rim + V(side * (span - 1.68f), 0.74f, -0.147f);
            box(trough, {1.14f, 0.15f, 0.159f}, wood, Finish::Timber);
            for (float x : {-0.77f, 0.77f})
                box(trough + V(x, 0, -0.16f), {0.026f, 0.165f, 0.015f}, dark, Finish::Fitting);
            cascade(trough + V(0, 0.23f, -0.09f), 1.08f, side > 0 ? 0.74f : 0.45f,
                    side > 0 ? V(0.69f, 0.085f, 0.137f) : V(0.9f, 0.412f, 0.241f));
            const V leg = rim + V(side * (w - 0.03f), -0.21f, 0.45f);
            beam(leg - up * 0.87f, leg - V(side * 0.75f, 0, 0), 0.078f, wood, Finish::Timber);
        }
        lounger(deck + V(-w + 1.54f, 0, -1.27f), 1.38f, {0.079f, 0.177f, 0.148f});
        const V table = deck + V(3.43f, 0.72f, -1.29f);
        box(table, {0.65f, 0.039f, 0.41f}, wood, Finish::Timber);
        for (float dx : {-0.53f, 0.53f})
            for (float dz : {-0.31f, 0.31f}) box(table + V(dx, -0.36f, dz), {0.035f, 0.36f, 0.035f}, dark);
        for (float dx : {-1.07f, 1.14f}) {
            const float yaw = dx > 0 ? 0.21f : -0.08f;
            part(walls, table + V(dx, -0.28f, 0), {0.245f, 0.054f, 0.254f}, cream, yaw);
            part(walls, table + V(dx * 1.2f, 0, -yaw * 0.23f), {0.041f, 0.27f, 0.246f}, wood, yaw);
            for (float z : {-0.17f, 0.17f}) part(walls, table + V(dx, -0.52f, z), {0.19f, 0.21f, 0.027f}, wood, yaw);
        }
    }

    void home(V p, float w, float d, int floors, int style, bool close) {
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
        const bool waterfrontHome = close && p.z < -88.f;
        const bool cottage = waterfrontHome && style == 1;
        const bool gable = cottage && p.x < 0.f;
        if (cottage) stucco = gable ? V(0.224f, 0.49f, 0.407f) : V(0.50f, 0.615f, 0.584f);
        footprints.push_back({{p.x, p.z}, {w, d + 0.75f}, p.y + 3.2f * floors + 0.8f, stucco});
        V roof = roofs[rng.next() % 5];
        if (waterfrontHome && style == 2) roof = V(0.065f, 0.186f, 0.34f);
        if (gable) roof = V(0.16f, 0.113f, 0.088f);
        const float height = 3.24f * floors;
        box(p + V(0, -0.23f, 0), {w + 0.36f, 0.52f, d + 0.35f}, concrete);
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
                    box(front + V(side * (w - 0.07f), 1.43f, -0.045f), {0.097f, 1.61f, 0.061f}, cream, Finish::Timber);
                    box(front + V(side * (room + 0.03f), 1.32f, -0.079f), {0.076f, 1.38f, 0.091f}, cream,
                        Finish::Timber);
                }
                box(front + V(0, 2.99f, 1.95f), {room, 0.076f, 1.95f}, paint, Finish::Siding);
                suite(front, room, j + (gable ? 2 : 4));
                sliders(front, room, j ? 3 : 4, true);
            } else {
                box(level + V(0, 1.66f, cut * 0.5f), {w, 1.62f, d - cut * 0.5f}, paint,
                    waterfrontHome ? Finish::Siding : Finish::Plain);
            }
            for (int i = 0; i < bays; ++i) {
                const float x = w * ((2.f * i + 1) / bays - 1);
                const V centre = front + V(x, 1.32f, -0.035f);
                const float ww = w / bays * (style == 0 ? 0.71f : style == 1 ? 0.42f : 0.57f);
                const float reflection = rng.uniform(0.58f, 1.44f);
                if (cottage && i != 0 && i != bays - 1) continue;
                part(glass, centre, {ww, 1.05f, 0.045f}, panes * reflection);
                if (cottage) {
                    for (float side : {-1.f, 1.f})
                        box(centre + V(side * ww, 0, -0.095f), {0.049f, 1.067f, 0.09f}, cream, Finish::Timber);
                    box(centre + V(0, 0.34f, -0.081f), {ww, 0.034f, 0.033f}, trim);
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
                if (close) {
                    if (style == 0) {
                        box(centre + V(0, 0.83f, -0.052f), {ww, 0.036f, 0.027f}, cream);
                        box(centre + V(ww * 0.76f, 0, -0.048f), {ww * 0.16f, 1.02f, 0.017f}, concrete * 0.55f);
                    }
                    box(centre + V(0, -1.05f, -0.12f), {ww + 0.126f, 0.065f, 0.184f}, cream);
                    if (style == 1 && j > 0)
                        for (float side : {-1.f, 1.f}) {
                            const V shutter = centre + V(side * (ww + 0.27f), 0, -0.087f);
                            const V paint = cottage ? cream : V(0.064f, 0.134f, 0.12f);
                            box(shutter, {0.22f, 1.04f, 0.041f}, paint * 0.36f, Finish::Timber);
                            if (cottage) {
                                for (float end : {-1.f, 1.f}) {
                                    box(shutter + V(0.2f * end, 0, -0.05f), {0.02f, 1.04f, 0.037f}, paint,
                                        Finish::Timber);
                                    box(shutter + V(0, 0.986f * end, -0.05f), {0.18f, 0.054f, 0.037f}, paint,
                                        Finish::Timber);
                                    box(shutter + V(-0.2f * side, 0.84f * end, -0.089f), {0.045f, 0.022f, 0.009f}, dark,
                                        Finish::Fitting);
                                }
                                for (int k = -12; k <= 12; ++k)
                                    beam(shutter + V(-0.18f, k * 0.074f, -0.067f),
                                         shutter + V(0.18f, k * 0.074f, -0.067f), 0.026f, paint, Finish::Timber);
                            } else
                                for (int k = -5; k <= 5; ++k)
                                    box(shutter + V(0, k * 0.183f, -0.052f), {0.191f, 0.031f, 0.027f}, paint);
                        }
                    box(centre + V(0, 0, -0.049f), {0.032f, 1.065f, 0.023f}, trim);
                    box(centre + V(0, 1.07f, -0.06f), {ww + 0.11f, 0.045f, 0.173f}, cream);
                    if (style == 0 && j == floors - 1)
                        part(walls, centre + V(0, 0.9f, -0.42f), {0.48f, 0.046f, ww + 0.07f}, V(0.27f, 0.33f, 0.119f),
                             1.570796f, 0.39f);
                }
            }
            for (float side : {-1.f, 1.f}) {
                if (side > 0) part(glass, level + V(0, 1.66f, side * d), {0.9f, 0.72f, 0.027f}, panes);
                const bool onLane = waterfrontHome || (close && p.z > -73 && p.z < 46 && std::abs(p.x) < 39);
                if (onLane) {
                    const V drain = level + V(side * (w + 0.078f), 1.62f, d - 0.34f);
                    box(drain, {0.053f, 1.622f, 0.054f}, concrete * 0.68f);
                    box(drain + up * 0.76f, {0.072f, 0.022f, 0.078f}, dark);
                    if (j) box(level + V(side * w, 0.03f, 0), {0.067f, 0.054f, d}, cream);
                }
                for (float z : {-0.51f, 0.51f}) {
                    const V centre = level + V(side * w, 1.72f, z * d);
                    const float light = onLane ? 0.91f + 0.28f * std::sin(p.x + side + z * 2.7f + j) : 1.f;
                    part(glass, centre, {0.043f, 0.79f, 0.96f}, panes * light);
                    if (!onLane) continue;
                    for (float k : {-1.f, 0.f, 1.f})
                        box(centre + V(side * 0.067f, 0, k * 0.946f), {0.055f, 0.823f, 0.031f}, concrete);
                    box(centre + V(side * 0.073f, 0.24f, 0), {0.047f, 0.028f, 0.961f}, concrete);
                    box(centre + V(side * 0.092f, -0.814f, 0), {0.172f, 0.049f, 1.074f}, cream);
                    box(centre + V(side * 0.071f, 0.83f, 0), {0.137f, 0.066f, 1.032f}, cream);
                    if (style == 1 && j > 0)
                        for (float k : {-1.f, 1.f}) {
                            const V shutter = centre + V(side * 0.07f, 0, k * 1.214f);
                            box(shutter, {0.048f, 0.812f, 0.202f}, V(0.026f, 0.083f, 0.071f));
                            for (int l = -5; l <= 5; ++l)
                                box(shutter + V(side * 0.049f, l * 0.13f, 0), {0.019f, 0.026f, 0.17f},
                                    V(0.057f, 0.117f, 0.097f));
                        }
                }
            }
            if ((close && (style != 1 || j == 0)) || style == 0) {
                const V slab = level + V(0, 0.125f, -d - 1.08f);
                box(slab, {w + 0.47f, 0.115f, 1.41f}, cream);
                for (int k = 0; k <= 3; ++k)
                    box(slab + V(w * (2.f * k / 3 - 1), 1.57f, -0.93f), {0.122f, 1.64f, 0.124f}, cream);
                if (close && j > 0) {
                    // A dining set and planter on the deep balconies.
                    for (float x : {-w * 0.57f, w * 0.43f}) {
                        box(slab + V(x, 0.88f, 0), {0.62f, 0.046f, 0.38f}, wood);
                        box(slab + V(x, 0.52f, 0), {0.085f, 0.36f, 0.085f}, dark);
                        for (float s : {-1.f, 1.f}) {
                            box(slab + V(x + 0.88f * s, 0.43f, 0), {0.211f, 0.31f, 0.24f}, wood);
                            box(slab + V(x + 1.09f * s, 0.76f, 0), {0.047f, 0.27f, 0.24f}, cream);
                        }
                    }
                }
                if (close && j > 0) rail(slab + V(0, 0.1f, -1.23f), w + 0.41f);
                if (waterfrontHome && j > 0) {
                    for (float side : {-1.f, 1.f}) {
                        const V corner = slab + V(side * (w + 0.41f), 0.1f, -1.23f);
                        for (float dy : {0.13f, 0.96f})
                            box(corner + V(0, dy, 1.15f), {0.036f, 0.038f, 1.15f}, trim, Finish::Fitting);
                        for (int k = 1; k <= 9; ++k)
                            box(corner + V(0, 0.49f, k * 0.244f), {0.023f, 0.49f, 0.023f}, trim, Finish::Fitting);
                    }
                }
            }
        }
        const V top = p + up * height;
        if (close && style == 1 && floors > 1) box(p + V(0, 3.32f, -d - 1.08f), {w + 0.45f, 0.13f, 1.48f}, cream);
        if (cottage) gallery(p + V(0, 3.45f, -d), w);
        if (style == 0) {
            part(glass, top + V(w * 0.4f, 1.51f, 0.84f - d * 0.64f), {w * 0.27f, 0.85f, 0.052f}, panes);
            box(top + V(0, 0.08f, -1.25f), {w + 0.56f, 0.164f, d + 1.6f}, trim);
            box(top + V(w * 0.4f, 1.46f, 0.92f), {w * 0.42f, 1.32f, d * 0.64f}, stucco);
            box(top + V(w * 0.4f, 2.85f, 0.92f), {w * 0.42f + 0.36f, 0.126f, d * 0.64f + 0.23f}, trim);
            if (close && p.x < 0.f) {
                for (float s : {-1.f, 1.f}) {
                    box(top + V(w * 0.4f + s * w * 0.3f, 1.52f, 0.77f - d * 0.64f), {0.13f, 1.28f, 0.12f}, cream);
                    box(top + V(w * 0.4f + s * 1.14f, 3.35f, 1.4f), {0.57f, 0.43f, 0.59f}, concrete);
                }
                rail(top + V(0, 0.21f, -d - 2.61f), w + 0.37f);
                for (float dx : {-4.f, -2.f}) box(top + V(dx, 0.48f, -3.45f), {0.68f, 0.31f, 1.07f}, cream);
                box(top + V(-3, 1.43f, -3.65f), {0.038f, 1.23f, 0.038f}, wood);
                for (int j = 0; j < 10; ++j)
                    face(top + V(-3, 3.07f, -3.65f), top + V(-3, 2.52f, -3.65f) + radial(j * 0.628319f) * 1.69f,
                         top + V(-3, 2.52f, -3.65f) + radial((j + 1) * 0.628319f) * 1.69f, V(0.88f, 0.42f, 0.065f));
            }
            box(top + V(-w * 0.5f, 0.69f, d * 0.54f), {1.05f, 0.5f, 0.74f}, concrete);
        } else {
            const float apron = close && (style != 1 || floors == 1) ? 1.27f : 0.f;
            hip(top + V(0, 0.13f, -apron), w + 0.72f, d + apron + 0.7f, roof, gable, apron);
            if (gable) porchGable(top + V(0, 0.23f, -d - 0.7f), roof, stucco);
            box(top + V(w * 0.52f, 1.05f, d * 0.39f), {0.37f, 1.25f, 0.4f}, cream);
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
    // Trailing bougainvillea. The two folded sprays at each tip use the scrub's leaf cutout,
    // with shorter, brighter bracts in sunlit clusters. Keep their seed separate from the street plan.
    Random vine{308912u};
    void cascade(V rim, float half, float drop, V bloom) {
        const int strands = int(half * 17.f);
        for (int j = 0; j < strands; ++j) {
            const float dx = vine.uniform(-half, half);
            const float sway = vine.uniform(-0.2f, 0.2f);
            const float length = drop * vine.uniform(0.26f, 1.f) * (1.f - 0.5f * std::abs(dx) / half);
            const V top = rim + V(dx, vine.uniform(-0.026f, 0.11f), vine.uniform(-0.11f, 0.09f));
            const V leaf = glm::mix(V(0.03f, 0.085f, 0.024f), V(0.186f, 0.273f, 0.038f), vine.uniform());
            for (float h = 0; h <= length; h += 0.094f) {
                const float t = h / length;
                const V centre = top + V(sway * t, -h, -0.16f * std::sin(2.4f * t));
                const float r = (0.25f - 0.17f * t) * vine.uniform(0.83f, 1.28f);
                const bool flower = vine.uniform() > 0.73f && std::cos(dx * 7.f + h * 2.f) > -0.54f;
                for (int k = 0; k < (flower ? 3 : 2); ++k) {
                    const V normal = glm::normalize(V(vine.uniform(-1, 1), vine.uniform(-0.3f, 1.45f), -0.59f));
                    const V u = glm::normalize(glm::cross(up, normal)), v = glm::cross(normal, u);
                    const auto first = std::uint32_t(vines.vertices.size());
                    const float size = k == 2 ? r * 0.52f : r;
                    const V c = k == 2 ? centre + V(0, r * 0.37f, -r * 0.54f) : centre;
                    for (float y : {-1.f, 1.f})
                        for (float x : {-1.f, 1.f}) {
                            const V offset = u * x + v * y;
                            const V tint = (k == 2 ? bloom : leaf) * (1.1f + 0.32f * y);
                            vines.vertices.push_back({c + size * offset,
                                                      glm::normalize(normal + offset * 0.62f),
                                                      {x * 0.5f + 0.5f, y * 0.5f + 0.5f},
                                                      glm::vec4(tint, 1)});
                        }
                    join(vines, first, 2);
                }
            }
        }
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
            box(at + V(-span, 0, -0.047f), {0.027f, 1.32f, 0.045f}, dark);
            if (i % 2 == 1) box(at + V(-span + 0.061f, -0.25f, -0.11f), {0.011f, 0.16f, 0.023f}, trim);
        }
        for (float y : {0.03f, 2.38f, 2.63f}) box(foot + V(0, y, -0.09f), {half, 0.029f, 0.053f}, dark);
        box(foot + V(0, 2.81f, -0.15f), {half + 0.1f, 0.137f, 0.16f}, wood);
    }

    void pergola(V base, float w, float d, float h) {
        for (float x : {-w, w}) {
            for (float z : {-d, d}) box(base + V(x, h * 0.5f, z), {0.085f, h * 0.5f, 0.085f}, wood);
            box(base + V(x, h, 0), {0.089f, 0.125f, d + 0.27f}, wood);
        }
        for (float x : {-w, w})
            for (float z : {-d, d})
                beam(base + V(x, h - 0.75f, z), base + V(x * 0.81f, h, z), 0.061f, wood, Finish::Timber);
        for (float z = -d; z <= d + 0.05f; z += 0.31f)
            box(base + V(0, h + 0.16f, z), {w + 0.28f, 0.082f, 0.054f}, wood * 1.35f);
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
                box(step - up * 0.095f, {width, 0.091f, 0.16f}, concrete);
                box(step, {width + 0.025f, 0.035f, 0.174f}, cream);
            }
            const float length = 10 * glm::length(P(run, rise));
            for (float side : {-width, width}) {
                const V centre = start + V(side, -rise * 5, -run * 5);
                for (float h : {-0.18f, 0.91f})
                    part(walls, centre + up * h, {length * 0.5f + 0.025f, h < 0 ? 0.175f : 0.038f, 0.054f},
                         h < 0 ? trim : wood, 1.570796f, -std::atan2(rise, run));
                for (int j = 0; j <= 10; j += 2)
                    box(start + V(side, 0.36f - j * rise, -j * run), {0.036f, 0.56f, 0.036f}, trim);
            }
        }
        const V mid = top - V(0, 10 * rise, 10 * run + landing * 0.5f);
        box(mid - up * 0.088f, {width + 0.06f, 0.119f, landing * 0.5f}, cream);
        for (float side : {-width, width}) {
            box(mid + V(side, 0.91f, 0), {0.044f, 0.038f, landing * 0.5f}, wood);
            box(mid + V(side, -drop * 0.25f, 0), {0.119f, drop * 0.25f, 0.126f}, concrete);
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
            const V front = floor + V(0, 0, -d);
            box(floor + V(0, 1.61f, 1.92f), {w, 1.67f, d - 1.92f}, lime * 0.64f);
            box(front + V(0, 3.f, 1.88f), {w, 0.16f, 1.92f}, lime * 0.64f);
            box(floor + V(0, 0.06f, -1.47f), {w + 0.45f, 0.125f, d + 1.91f}, lime);
            box(floor + V(0, -0.094f, -1.42f), {w + 0.32f, 0.037f, d + 1.86f}, cedar);
            box(floor + V(0, 3.26f, -0.67f), {w + 0.53f, 0.119f, d + 1.27f}, trim);
            box(floor + V(0, 3.12f, -0.74f), {w + 0.39f, 0.035f, d + 1.21f}, cedar);
            if (j == 1) {
                box(front + V(0, 3.21f, -2.58f), {w + 0.19f, 0.141f, 0.79f}, trim);
                box(front + V(0, 3.067f, -2.54f), {w + 0.08f, 0.029f, 0.76f}, cedar);
            }
            const int bays = j == 2 ? 1 : 3;
            const float span = w / bays;
            for (int i = 0; i < bays; ++i) {
                const V bay = front + V((2 * i + 1 - bays) * span, 0.19f, 0);
                suite(bay, span, 3 * j + i);
                sliders(bay, span - 0.24f, j == 2 ? 5 : 4, true);
                if (i > 0) box(bay + V(-span, 1.47f, -0.17f), {0.25f, 1.47f, 0.23f}, lime);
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
                    box(end + V(0, 1.61f, z), {0.098f, 1.2f, 0.032f}, dark);
                }
                box(end + V(0, 1.64f, -d - 0.27f), {0.19f, 1.54f, 0.36f}, lime);
                if (j < 2) {
                    const V post = front + V(side * 7.11f, 1.65f, -2.95f);
                    box(post, {0.136f, 1.59f, 0.148f}, lime);
                    box(post + up * 1.49f, {0.174f, 0.087f, 0.184f}, cream);
                    box(post - up * 1.35f, {0.174f, 0.143f, 0.184f}, concrete);
                }
                if (j > 0) box(end + V(0, 0.63f, -d - 1.6f), {0.11f, 0.51f, 1.63f}, lime);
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
                const V trough = front + V(j == 1 ? 1.53f : -2.35f, 0.84f, -3.34f);
                const float width = j == 1 ? 1.94f : 1.41f;
                box(trough, {width, 0.204f, 0.172f}, cream);
                box(trough + up * 0.208f, {width - 0.052f, 0.017f, 0.139f}, dark);
                cascade(trough + V(0, 0.33f, -0.135f), width, 1.53f, {0.88f, 0.034f, 0.153f});
            }
            if (j == 1) {
                for (float x : {-5.62f, -4.59f}) lounger(front + V(x, 0.19f, -1.53f), 0.12f, cedar);
                for (int i = 0; i < 13; ++i)
                    box(front + V(2.42f + i * 0.154f, 1.64f, -2.62f), {0.037f, 1.49f, 0.105f}, cedar);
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
            sconces.push_back(p + V(x, 2.98f, -5.99f));
            sconces.push_back(p + V(x, 6.34f, -6.31f));
        }
        // An outdoor dining table and a bench along the ground-floor gallery.
        box(p + V(-2.81f, 0.96f, -6.42f), {1.78f, 0.057f, 0.49f}, wood);
        for (float side : {-1.f, 1.f}) {
            box(p + V(-2.81f + side * 1.31f, 0.55f, -6.42f), {0.09f, 0.39f, 0.36f}, wood);
            for (int i = 0; i < 4; ++i) {
                const V seat = p + V(-4.1f + i * 0.86f, 0.6f, -6.42f + side * 0.79f);
                box(seat, {0.247f, 0.061f, 0.22f}, cream);
                box(seat + V(0, 0.21f, side * 0.24f), {0.249f, 0.24f, 0.036f}, wood);
                for (float s : {-1.f, 1.f}) box(seat + V(s * 0.21f, -0.22f, 0), {0.026f, 0.21f, 0.196f}, wood);
            }
        }
        // Double-height stair screen, side terrace, parapet and rooftop plant.
        box(p + V(-9.24f, 3.36f, -3.6f), {1.31f, 3.48f, 3.54f}, concrete);
        for (int i = 0; i < 16; ++i) box(p + V(-10.49f + i * 0.166f, 3.4f, -7.23f), {0.044f, 3.37f, 0.11f}, cedar);
        rail(p + V(3.64f, 10.12f, -3.17f), 4.56f);
        for (float dx : {-0.92f, 8.2f}) {
            box(p + V(dx, 11.08f, 1.38f), {0.042f, 0.04f, 4.55f}, trim);
            for (int j = 0; j <= 8; ++j) box(p + V(dx, 10.59f, 1.38f + 1.12f * (j - 4)), {0.029f, 0.49f, 0.03f}, trim);
        }
        const V base = p + V(-4.3f, 6.91f, -0.53f);
        const auto fabric = walls.vertices.size();
        box(base + up * 1.17f, {0.043f, 1.19f, 0.043f}, dark);
        for (int j = 0; j < 8; ++j)
            face(base + up * 2.71f, base + up * 2.17f + radial(j * 0.785398f) * 2.12f,
                 base + up * 2.17f + radial((j + 1) * 0.785398f) * 2.12f,
                 V(0.85f, 0.301f, 0.048f) * (j % 2 ? 0.86f : 1.f));
        finish(fabric, Finish::Canvas);
        for (float x : {-5.85f, -4.76f}) lounger(p + V(x, 6.92f, -1.3f), 0.18f, concrete);
        for (float x : {2.2f, 4.1f}) {
            box(p + V(x, 10.48f, 2.92f), {0.72f, 0.36f, 0.56f}, concrete);
            for (int i = 0; i < 7; ++i) box(p + V(x, 10.24f + i * 0.08f, 2.35f), {0.62f, 0.022f, 0.025f}, dark);
        }
        for (float side : {-1.f, 1.f}) {
            box(p + V(side * 8.46f, 0.62f, -6.47f), {1.31f, 0.45f, 0.39f}, lime);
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
                if (j == 6 || j == 16) sconces.push_back(centre - up * 0.46f + out * 0.307f);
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
                        box(boxAt, {2.32f, 0.29f, 0.44f}, cream * 0.91f);
                        box(boxAt + up * 0.29f, {2.19f, 0.02f, 0.37f}, wood * 0.23f);
                        for (int j = -2; j <= 2; ++j) {
                            const V bud = boxAt + V(0.82f * j, 0.73f + 0.12f * std::sin(j * 3.77f + end), -0.18f);
                            for (float dx : {-0.25f, 0.f, 0.25f}) {
                                const V root = boxAt + V(0.82f * j + dx * 0.52f, 0.28f, -0.096f);
                                beam(root, bud + V(dx, -0.09f, 0), 0.017f, wood * 0.53f, Finish::Timber);
                            }
                            cascade(bud, 0.49f, 0.68f, j % 2 == 0 ? V(0.98f, 0.19f, 0.26f) : V(0.84f, 0.045f, 0.13f));
                        }
                    }
                }
            }
        }
        if (style != 0) {
            const V pole = p + V(0, 0, 10.97f);
            box(pole + up * 1.34f, {0.041f, 1.38f, 0.041f}, dark);
            box(pole + up * 2.71f, {0.102f, 0.059f, 0.102f}, dark);
            box(pole + up * 2.96f, {0.164f, 0.031f, 0.164f}, dark);
            sconces.push_back(pole + up * 2.85f);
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

    // Keep windows in the facade shading at these distances. Balconies, roofs, setbacks and the lift
    // overruns still need real depth for their silhouettes and shadows. UVs count bays and storeys.
    MeshData facades;
    int buildings = 0;
    std::vector<V> sconces;
    // Reserve negative bay coordinates for fixtures in the same facade draw.
    void fixture(V p, V half, V tint) {
        const auto first = facades.vertices.size();
        part(facades, p, half, tint);
        for (auto k = first; k < facades.vertices.size(); ++k) facades.vertices[k].uv = {0, -2};
    }
    void wing(V p, float w, float d, int floors, V tint, int style) {
        footprints.push_back({{p.x, p.z}, {w, d}, p.y + 3.18f * floors, tint});
        const float h = floors * 3.18f;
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
        const V top = p + up * h;
        if (style == 0) {
            hip(top, w + 0.39f, d + 0.44f, rng.uniform() < 0.53f ? tile * 0.78f : concrete * 0.46f);
            return;
        }
        const V edge = glm::mix(tint, trim, 0.42f);
        box(top, {w + 0.31f, 0.18f, d + 0.34f}, edge);
        box(top + up * 0.185f, {w - 0.22f, 0.024f, d - 0.22f}, concrete * 0.69f);
        if (floors >= 4) {
            const float side = style == 1 ? -1.f : 1.f;
            const V core = top + V(side * w * 0.44f, 0, d * 0.32f);
            box(core + up * 1.24f, {w * 0.32f, 1.34f, 2.45f}, tint);
            box(core + up * 2.61f, {w * 0.32f + 0.15f, 0.11f, 2.63f}, edge);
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
                box(vent, {0.72f, 0.48f, 0.82f}, concrete);
                box(vent + up * 0.485f, {0.51f, 0.02f, 0.49f}, dark);
            }
        }
        if (style != 1 && style != 3) return;
        for (int j = 1; j < floors; ++j) {
            const V ledge = p + V(0, j * 3.18f, -d);
            const float span = w * (style == 1 ? 1.f : 0.53f);
            const float dx = style == 1 ? 0.f : w * 0.34f;
            box(ledge + V(dx, 0, -0.66f), {span, 0.126f, 0.76f}, edge);
            box(ledge + V(dx, 0.51f, -1.32f), {span, 0.38f, 0.084f}, tint * 0.82f);
            if (style == 1) {
                box(ledge + V(-w - 0.48f, 0, 0), {0.52f, 0.126f, d + 1.41f}, edge);
                box(ledge + V(-w - 0.91f, 0.51f, 0), {0.08f, 0.38f, d + 1.41f}, tint * 0.82f);
            }
        }
    }

    // Work in the road plan until the last step. A house gets one rigid
    // transform at its frontage. Only the curbs and paving follow the bend.
    template <class Build>
    void plot(V pivot, float yaw, Build build) {
        const auto w = walls.vertices.size(), g = glass.vertices.size(), f = facades.vertices.size();
        const auto water = pools.vertices.size();
        build();
        const glm::mat3 rot(glm::rotate(glm::mat4(1), yaw, up));
        const auto turn = [&](MeshData& mesh, std::size_t first) {
            for (auto k = first; k < mesh.vertices.size(); ++k) {
                auto& v = mesh.vertices[k];
                v.position = pivot + rot * (v.position - pivot);
                v.normal = rot * v.normal;
                v.tangent = glm::vec4(rot * V(v.tangent), v.tangent.w);
            }
        };
        turn(walls, w);
        turn(glass, g);
        turn(facades, f);
        turn(pools, water);
    }
    static V across(V along) { return glm::cross(up, along); }
    static float bearing(V v) { return std::atan2(v.x, v.z); }
    static V keyPoint(float offset, float z) {
        const float bow = glm::smoothstep(95.f, 150.f, z) * (3.5f * std::sin(z * 0.026f + 0.023f * offset));
        return {axisAt(z) + offset + bow, grade, z};
    }
    // A lower tessellation for the avenues stretching down the far key.
    template <class Curve>
    void avenue(Curve path, float width, bool main, bool cross) {
        const int steps = std::max(3, int(std::ceil(glm::distance(path(0.f), path(1.f)) / 6.f)));
        const auto strip = [&](float dx, float half, float y, V tint) {
            for (int j = 0; j <= steps; ++j) {
                const float t = float(j) / steps;
                const V p = path(t) + up * y;
                const auto axis = across(glm::normalize(path(t + 0.002f) - path(t - 0.002f)));
                for (float d : {dx - half, dx + half})
                    walls.vertices.push_back({p + axis * d, up, {d, 8}, glm::vec4(tint, dx == 0 ? 0.f : 1.f)});
                if (j == 0) continue;
                const auto a = std::uint32_t(walls.vertices.size() - 4);
                walls.indices.insert(walls.indices.end(), {a, a + 2, a + 1, a + 1, a + 2, a + 3});
            }
        };
        strip(0, width, cross ? 0.078f : 0.053f, V(0.087f));
        if (!cross)
            for (float s : {-1.f, 1.f}) {
                strip(s * (width + 0.56f), 0.56f, 0.069f, concrete * 0.68f);
                strip(s * (width + 0.07f), 0.092f, 0.073f, cream * 0.82f);
            }
        if (main)
            for (float s : {-1.f, 1.f}) strip(s * 0.11f, 0.052f, 0.067f, {0.57f, 0.38f, 0.12f});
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
        const V red{0.52f, 0.068f, 0.019f}, iron{0.116f, 0.083f, 0.05f};
        const auto ring = [&](float h, float r, float end, float rise, V color, int sides = 16) {
            turned(base + up * h, base + up * (h + rise), r, end, color, sides);
        };
        ring(0, 0.116f, 0.111f, 0.63f, red);
        ring(0.01f, 0.176f, 0.17f, 0.054f, iron);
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
                for (float side : {-1.f, 1.f}) {
                    const V rib = b * side + up * (0.006f + side * 0.003f);
                    const V l = centre - 0.47f * a + 0.87f * rib, r = centre + 0.29f * a + rib;
                    face(root, l, spine, tint * 0.76f);
                    face(spine, l, r, tint);
                    face(spine, r, tip, tint * 0.89f);
                }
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
    void utility(V pole, V side, int id) {
        const float yaw = bearing(glm::cross(side, up));
        const auto bar = [&](float x, float h, V half, V tint) {
            part(walls, pole + side * x + up * h, half, tint, yaw);
        };
        const V zinc{0.29f, 0.301f, 0.273f};
        const bool quay = pole.z < -20.f;
        turned(pole, pole + up * 9.54f, 0.148f, 0.089f, wood * (0.62f + 0.061f * (id % 6)), 12, Finish::Timber);
        if (quay) {
            const V tangent = across(side);
            for (float h : {1.19f, 1.53f, 5.84f, 7.23f, 8.69f}) {
                const float r = 0.155f - 0.0061f * h;
                turned(pole + up * h, pole + up * (h + 0.031f), r, r, zinc * 0.56f);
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
                const auto loop = [&](int i) {
                    const float angle = 6.2831853f * i / 16.f;
                    return hub + tangent * (0.24f * std::sin(angle)) + up * (0.299f * std::cos(angle));
                };
                for (int i = 0; i < 16; ++i) beam(loop(i), loop(i + 1), 0.016f, dark, Finish::Fitting);
            }
            bar(0, 7.57f, {0.223f, 0.031f, 0.036f}, zinc * 0.44f);
            bar(-0.19f, 7.65f, {0.047f, 0.075f, 0.048f}, dark);
        }
        bar(0, 8.89f, {1.12f, 0.082f, 0.084f}, dark);
        for (float end : {-1.f, 1.f}) {
            const V pin = pole + side * end;
            turned(pin + up * 8.95f, pin + up * 9.12f, 0.039f, 0.033f, concrete, 8);
            for (float h : {9.001f, 9.046f, 9.105f})
                turned(pin + up * h, pin + up * (h + 0.031f), 0.082f, 0.051f, V(0.062f, 0.101f, 0.097f), 8);
            beam(pole + up * 8.15f, pole + up * 8.88f + side * (end * 0.75f), 0.025f, dark, Finish::Fitting);
        }
        if (id % 5 != 0) {
            part(walls, pole - side * 0.61f + up * 6.13f, {0.69f, 0.034f, 0.037f}, concrete, yaw, -0.29f);
            part(walls, pole - side * 1.57f + up * 6.32f, {0.39f, 0.032f, 0.038f}, concrete, yaw, 0.027f);
            bar(0, 5.97f, {0.116f, 0.163f, 0.111f}, dark);
            bar(-2.01f, 6.26f, {0.312f, 0.076f, 0.165f}, concrete * 0.54f);
            bar(-2.01f, 6.19f, {0.358f, 0.025f, 0.192f}, dark);
            const V lamp = pole - side * 2.01f + up * 6.15f;
            streetLights.push_back({lamp.x, lamp.z});
            plot(lamp, yaw, [&] { fixture(lamp, {0.381f, 0.069f, 0.176f}, {1.f, 0.641f, 0.29f}); });
        }
        bar(0.13f, 7.26f, {0.11f, 0.074f, 0.045f}, dark);
        if (id % 3 == 0) {
            const V tank = pole - side * 0.342f;
            turned(tank + up * 7.44f, tank + up * 8.34f, 0.238f, 0.238f, zinc, 16);
            for (float h : {7.45f, 8.31f})
                turned(tank + up * h, tank + up * (h + 0.04f), 0.256f, 0.256f, zinc * 0.51f, 16);
            bar(-0.586f, 7.94f, {0.009f, 0.067f, 0.071f}, cream);
            beam(pole - side + up * 9.07f, pole - side * 0.44f + up * 8.34f, 0.018f, dark, Finish::Fitting);
        }
    }
    void cable(V a, V b, float height, float sag) {
        const float drop = glm::clamp(glm::length(b - a) / 23.f, 0.52f, 1.3f) * sag;
        const auto at = [&](float t) { return glm::mix(a, b, t) + up * (height - 4.f * t * (1.f - t) * drop); };
        for (int k = 0; k < 10; ++k)
            beam(at(k / 10.f), at((k + 1) / 10.f), height < 8.f ? 0.022f : 0.016f, dark, Finish::Fitting);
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
        std::vector<Parcel> lots;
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
                        const float gate = layout.uniform(-0.49f, 0.49f) * w;
                        plot(pivot, yaw, [&] {
                            home(pivot, w, d, levels, style, true);
                            // Stoops and short paths lead to a gate in the garden wall.
                            const float reach = setback + d - 1.08f;
                            box(pivot + V(gate, 0.049f, -0.5f * (reach + d)), {0.78f, 0.058f, 0.5f * (reach - d)},
                                concrete);
                            if (setback > 5.6f) {
                                for (float s : {-1.f, 1.f}) {
                                    const float end = s * (w + 0.22f);
                                    const float start = gate + s * 1.03f;
                                    box(pivot + V(0.5f * (start + end), 0.28f, 0.56f - reach),
                                        {0.5f * std::abs(end - start), 0.31f, 0.094f}, style == 1 ? concrete : cream);
                                    box(pivot + V(start, 0.41f, 0.56f - reach), {0.143f, 0.44f, 0.151f}, cream);
                                }
                            }
                        });
                        for (float s : {-1.f, 1.f}) {
                            const P yard = p + right * (s * (w - 0.8f)) - back * (d + setback - 2.42f);
                            if (std::abs(s * (w - 0.8f) - gate) > 1.1f)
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
            const V shoe{12.f, grade + 0.047f, z};
            box(shoe, {0.056f, 0.008f, 0.051f}, dark, Finish::Fitting);
            box(shoe + up * 0.013f, {0.046f, 0.008f, 0.036f}, {0.68f, 0.383f, 0.042f}, Finish::Fitting);
        }
        // Side drives from the quay road serve the five waterfront lots.
        for (float x : StreetPlan::driveways) {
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
            box(at(depth * 0.5f, y, 0), {depth * 0.5f + 0.12f, 0.142f, span + 0.24f}, rim);
            if (i == levels) break;
            part(glass, at(0.028f, y + 1.39f, 0), {0.044f, 1.26f, span - 0.18f}, panes * yard.uniform(0.55f, 1.45f));
            for (int j = -1; j <= 1; ++j) box(at(0.094f, y + 1.4f, span * j * 0.52f), {0.066f, 1.31f, 0.051f}, dark);
            if (i > 0) {
                box(at(depth, y + 0.53f, 0), {0.084f, 0.37f, span}, tint * 0.63f);
                box(at(depth, y + 1.08f, 0), {0.083f, 0.042f, span}, dark);
                for (float s : {-1.f, 1.f})
                    box(at(depth * 0.5f, y + 0.59f, s * span), {0.5f * depth, 0.49f, 0.085f}, rim);
            }
        }
        for (int j = -1; j <= 1; ++j) box(at(depth - 0.1f, h * 0.5f, span * j), {0.122f, h * 0.5f, 0.126f}, rim);
        if (!coastal) return;
        // A low offset wing gives the houses an L plan.
        const float sign = dz > 0 ? -1.f : 1.f;
        const V wingBase = p + V(side * (w - 2.37f), 0, sign * (d + 1.36f));
        box(wingBase + up * 1.48f, {2.72f, 1.64f, 1.6f}, tint * 0.84f);
        box(wingBase + up * 3.2f, {3.06f, 0.14f, 1.98f}, rim);
        part(glass, wingBase + V(0, 1.68f, sign * 1.6f), {1.86f, 0.75f, 0.04f}, panes);
        const float end = std::max(w + depth + 5.6f, yard.uniform(15.f, 20.f));
        beachGates.push_back(P(p.x, p.z) + P(std::cos(yaw), -std::sin(yaw)) * (side * end));
        const float width = yard.uniform(9.36f, 9.62f);
        for (float s : {-1.f, 1.f}) {
            box(p + V(side * (end + w) * 0.5f, 0.43f, s * width), {(end - w) * 0.5f, 0.55f, 0.116f}, tint * 0.82f);
            box(p + V(side * end, 0.36f, s * (width + 1.54f) * 0.5f), {0.16f, 0.42f, (width - 1.54f) * 0.5f}, rim);
        }
        if (end - w > 10.9f && yard.uniform() < 0.58f) {
            const V centre = p + V(side * (end - 4.58f), 0, 0);
            box(centre, {4.38f, 0.106f, 9.17f}, cream * 0.78f);
            plot(centre, side * 1.570796f, [&] { poolDeck(centre + up * 0.144f); });
        } else {
            const V deck = p + V(side * (w + depth + 2.6f), 0, 1.76f * sign);
            box(deck, {2.74f, 0.097f, 4.46f}, wood * 1.28f);
            pergola(deck, 2.4f, 2.29f, 2.86f);
        }
    }

    // Break the podium line below a small group of hotels at the far end of the key.
    void hotel(V p, float w, float d, int floors, V tint) {
        const float h = 3.18f * floors;
        for (float s : {-1.f, 1.f}) {
            box(p + V(s * (w + 0.23f), h * 0.5f, -d * 0.55f), {0.31f, h * 0.5f + 0.33f, 0.68f}, trim);
            box(p + V(s * (w - 0.36f), h * 0.5f, d), {0.39f, h * 0.5f, 0.49f}, tint);
        }
        // Vary the silhouettes between paired slabs, stepped crowns and open roof frames.
        if (floors % 3 == 0) {
            const V cap = p + up * h;
            for (float x : {-w + 0.57f, w - 0.57f}) box(cap + V(x, 2.1f, 0), {0.25f, 2.1f, d * 0.79f}, trim);
            box(cap + up * 4.29f, {w, 0.19f, d * 0.93f}, trim);
        } else if (floors % 3 == 1) {
            box(p + V(-w, h * 0.38f, 0), {1.05f, h * 0.38f, d * 0.67f}, tint * 0.63f);
            for (float x : {-w * 0.43f, w * 0.43f})
                box(p + V(x, h * 0.5f, -d - 1.42f), {0.23f, h * 0.5f + 0.77f, 0.19f}, trim);
        }
        for (int j = 2; j < floors; ++j) box(p + up * (3.18f * j), {w + 0.64f, 0.115f, d + 0.62f}, trim * 0.87f);
        box(p + up * 2.88f, {w + 1.f, 3.03f, d + 1.26f}, concrete);
        box(p + up * 5.94f, {w + 1.24f, 0.18f, d + 1.48f}, trim);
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
        Random yards{75641u}, detail{985612u};
        for (int j = 0; j < 34; ++j) {
            const float a = row(j), b = row(j + 1), z = (a + b) * 0.5f;

            for (float offset : spines) {
                const bool main = offset == -14.5f;
                avenue([&](float t) { return keyPoint(offset, glm::mix(a, b, t)); },
                       main ? 4.38f : (offset < 0 ? 3.15f : 3.02f), main, false);
            }
            // Only a few cross streets run through. Service lanes stop at a spine.
            const auto acrossKey = [&](float from, float to) {
                avenue([&](float t) { return keyPoint(glm::mix(from, to, t), a); }, 2.71f, false, true);
            };
            if (j % 7 == 3 || j == 33)
                acrossKey(-96.f, 96.f);
            else if (j % 3 == 1)
                acrossKey(-94.f, spines[1]);
            else if (j % 3 == 2)
                acrossKey(spines[1], 93.f);
            if (j % 9 == 4) mast(keyPoint(13, z), rng.uniform(25, 49));
            // Taller groups around the avenue, a low shore with gaps between the houses.
            const float centre = 0.5f + 0.5f * std::cos(0.87f * j - 1.72f);
            for (int k = -3; k <= 3; ++k) {
                const float x = 29.f * k;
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
                const V tint = tower ? glm::mix(V(0.21f, 0.3f, 0.36f), trim, 0.44f + 0.4f * std::sin(z + x))
                                     : paints[rng.next() % 6] * rng.uniform(0.72f, 1.04f);
                const bool coastal = std::abs(k) == 3;
                const float rear = k == 3 || k % 2 == 0 ? 1.f : -1.f;
                ++buildings;
                const V along = glm::normalize(keyPoint(x, z + 3) - keyPoint(x, z - 3));
                const V front = glm::normalize(keyPoint(x + 3, z) - keyPoint(x - 3, z));
                const float yaw = glm::mix(bearing(front) - 1.570796f, bearing(along), coastal ? 0.86f : 0.56f) +
                                  yards.uniform(-0.072f, 0.072f);
                plot(p, yaw, [&] {
                    wing(p, w, d, floors, tint, style);
                    if (tower)
                        hotel(p, w, d, floors, tint);
                    else if (coastal || (!apartments && detail.uniform() < 0.54f))
                        veranda(p, w, d, rear, floors, tint, detail, coastal, yaw);
                    if (apartments && !tower && floors >= 6) {
                        const float step = k % 2 ? -1.f : 1.f;
                        wing(p + V(step * w * 0.23f, 0, d + 1.98f), 0.71f * w, 2.25f, floors - 2, tint * 0.8f, 2);
                    }
                    if (j < 22 && k != 3) {
                        const float reach = 11.84f;
                        const float gate = d * detail.uniform(-0.66f, 0.66f);
                        box(p + V(-rear * (w + reach) * 0.5f, 0.044f, gate), {(reach - w) * 0.5f, 0.062f, 1.51f},
                            concrete);
                        box(p + V(-rear * w, 1.24f, gate), {0.089f, 1.24f, 0.76f}, wood);
                        box(p + V(-rear * (w + 0.69f), 2.64f, gate), {0.86f, 0.103f, 1.33f}, trim);
                    }
                    if (j < 12 && !coastal) {
                        const float stop = std::min(11.25f, p.z - keyPoint(x, a).z - 4.1f);
                        box(p - V(0, 0, (stop + d) * 0.5f), {1.12f, 0.083f, (stop - d) * 0.5f}, concrete);
                        box(p + V(0, 0.074f, -d - 1.6f), {w + 0.36f, 0.051f, 1.6f}, concrete * 1.14f);
                        for (float side : {-1.f, 1.f})
                            box({p.x + side * (w * 0.5f + 0.72f), grade + 0.34f, p.z - stop + 0.32f},
                                {w * 0.5f - 0.65f, 0.36f, 0.093f}, tint * 0.72f);
                    }
                });
                // Put the large trees on the garden side of each plot.
                const V axis(std::cos(yaw), 0, -std::sin(yaw)), line(-axis.z, 0, axis.x);
                const auto plant = [&](float dx, float dz, float size, bool palm) {
                    const V q = p + axis * (rear * dx) + line * dz;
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
