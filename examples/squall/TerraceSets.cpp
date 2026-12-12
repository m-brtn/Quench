#include "TerraceSets.h"

#include "MeshKit.h"

#include <quench/core/Log.h>
#include <quench/render/MeshBuilder.h>
#include <quench/render/Renderer.h>

#include <squall_cloth_shaders.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace squall {
namespace {
using namespace quench::render;
using glm::mat4;
using glm::vec2;
using glm::vec3;
using glm::vec4;
using kit::alongBends;
using kit::Bend;
using kit::kPi;
using kit::pose;
using kit::sheet;

// The furniture's colours (Furniture.cpp): oiled teak, bronze, the ticking's linen and its dyed bands, the glaze.
constexpr vec3 kTeak{1.75f, 1.47f, 1.05f}, kBronze{0.23f, 0.175f, 0.11f}, kLinen{0.79f, 0.75f, 0.64f},
    kDyed{0.09f, 0.205f, 0.191f};
// The middle of the largest whole stone in the limestone scan (Furniture.cpp): a top of 0.8 m fits inside it at 0.26 of
// the scan to a metre.
constexpr vec2 kWholeStone{0.262f, 0.327f};

// A chair of a set: where it stands around its table (the angle from +z toward +x, and how far its frame's origin is
// from the table's axis), how far it is turned from facing the table, and which of the slings it has.
struct SetChair {
    float around, reach, twist;
    int sling;
};
struct CafeSet {
    vec2 centre; // the table's axis (x, z)
    float turn;  // the table's own turn about its axis: the stone's figure differs
                 // from table to table
    int chairs;  // how many of `seats` are used
    std::array<SetChair, 3> seats;
};
// Clear of palm well 4 (-14, -20.4), the planters and the walking line from F2 to the bar, which passes north-east of
// the third table: its chairs stand south and west of it. The third table was just left (two cups, both chairs pushed
// back and turned); the fourth has the vase.
constexpr std::array<CafeSet, 4> kSets{{
    {{-18.2f, -16.4f}, 0.4f, 3, {{{0.35f, 0.66f, 0.04f, 0}, {2.45f, 0.64f, -0.06f, 1}, {4.45f, 0.93f, 0.38f, 2}}}},
    {{-17.4f, -21.0f}, 2.1f, 2, {{{1.25f, 0.63f, 0.0f, 1}, {4.35f, 0.70f, -0.12f, 0}, {}}}},
    {{-11.8f, -16.6f}, 4.0f, 2, {{{3.55f, 0.90f, -0.34f, 2}, {2.05f, 0.84f, 0.28f, 0}, {}}}},
    {{-11.2f, -21.4f}, 5.3f, 3, {{{4.75f, 0.65f, 0.02f, 1}, {2.95f, 0.66f, -0.03f, 2}, {1.45f, 0.67f, 0.05f, 0}}}},
}};
constexpr int kJustLeft = 2, kWithVase = 3;

// The table: its top's height and radius.
constexpr float kTableTop = 0.745f, kTableRadius = 0.40f;

// Where a chair stands and how it is turned: its frame's origin on the floor, its +z toward the table (turned by the
// twist).
struct ChairPlace {
    vec3 origin;
    float yaw;
};
ChairPlace chairPlace(const CafeSet& set, const SetChair& chair) {
    const vec2 at = set.centre + chair.reach * vec2(std::sin(chair.around), std::cos(chair.around));
    return {vec3(at.x, court::floorAt(at), at.y), chair.around + kPi + chair.twist};
}

// Smooth noise along a line, 0..1, a different one for each seed.
float wobble(float t, int seed) {
    const auto at = [seed](int i) {
        std::uint32_t n = static_cast<std::uint32_t>(i) * 0x9e3779b1u + static_cast<std::uint32_t>(seed) * 0x85ebca6bu;
        n ^= n >> 15;
        n *= 0x2c1b3c6du;
        n ^= n >> 12;
        return static_cast<float>(n & 0xffffu) / 65535.0f;
    };
    const float cell = std::floor(t), w = glm::smoothstep(0.0f, 1.0f, t - cell);
    return std::lerp(at(int(cell)), at(int(cell) + 1), w);
}

// How an end of a member is rounded off: how far its round reaches along the section's two axes (m). An end of zeros is
// left open, where it is hidden in another member.
struct End {
    float across = 0, deep = 0;
};

// A member of the chair's frame: a rounded-square section (a superellipse of the eighth degree: flat faces, eased
// arrises) swept along `centre(t)` for t from 0 to 1, `side` its first axis (half sizes from halfA at the start to
// halfB at the end along side and the second axis). The ends are rounded off past the path's ends. The grain of the
// wood's scan runs along it.
template <class Path>
MeshData member(Path centre, vec3 side, vec2 halfA, vec2 halfB, End start, End finish, int around, int along) {
    const float tip0 = std::max(start.across, start.deep), tip1 = std::max(finish.across, finish.deep);
    const int rows0 = tip0 > 0 ? 5 : 0, rows1 = tip1 > 0 ? 5 : 0, rows = rows0 + along + rows1;
    float length = 0;
    for (int i = 1; i <= 64; ++i) length += glm::distance(centre(float(i) / 64), centre(float(i - 1) / 64));
    const auto tangentAt = [&](float t) {
        return glm::normalize(centre(std::min(t + 0.002f, 1.0f)) - centre(std::max(t - 0.002f, 0.0f)));
    };
    // How much of the section is left at a distance s past the end, toward its tip.
    const auto shrink = [](float s, float tip, float reach) {
        if (reach <= 0) return 1.0f;
        const float q = std::clamp((s - (tip - reach)) / reach, 0.0f, 1.0f);
        return std::max(std::sqrt(1 - q * q), 0.03f);
    };
    const float offset = glm::dot(centre(0), vec3(0.39f, 0.71f, 0.19f));
    const float perimeter = 3.6f * (halfA.x + halfA.y);
    auto mesh = sheet(around, rows, [&](float u, float v) {
        const float k = std::clamp(v, 0.0f, 1.0f) * float(rows);
        float t = 0, past = 0;
        vec2 scale(1);
        if (k < float(rows0)) {
            past = -tip0 * std::cos(0.5f * kPi * k / float(rows0));
            scale = {shrink(-past, tip0, start.across), shrink(-past, tip0, start.deep)};
        } else if (k > float(rows0 + along)) {
            t = 1;
            past = tip1 * std::sin(0.5f * kPi * (k - float(rows0 + along)) / float(rows1));
            scale = {shrink(past, tip1, finish.across), shrink(past, tip1, finish.deep)};
        } else {
            t = (k - float(rows0)) / float(along);
        }
        const vec3 tangent = tangentAt(t);
        const vec3 s = glm::normalize(side - tangent * glm::dot(side, tangent)), n = glm::cross(tangent, s);
        const vec2 half = glm::mix(halfA, halfB, t) * scale;
        const float a = -2 * kPi * u, c = std::cos(a), d = std::sin(a);
        const vec2 round(std::copysign(std::pow(std::abs(c), 0.25f), c),
                         std::copysign(std::pow(std::abs(d), 0.25f), d));
        return centre(t) + tangent * past + s * (half.x * round.x) + n * (half.y * round.y);
    });
    // The grain along the member, 0.6 m to a repeat of the scan, as kit::beam lays it.
    for (int j = 0; j <= rows; ++j) {
        const float k = float(j);
        float along0;
        if (k < float(rows0))
            along0 = -tip0 * std::cos(0.5f * kPi * k / float(rows0));
        else if (k > float(rows0 + along))
            along0 = length + tip1 * std::sin(0.5f * kPi * (k - float(rows0 + along)) / float(rows1));
        else
            along0 = (k - float(rows0)) / float(along) * length;
        for (int i = 0; i <= around; ++i) {
            auto& vertex = mesh.vertices[static_cast<std::size_t>(j * (around + 1) + i)];
            vertex.uv = {float(i) / float(around) * perimeter / 0.6f + offset, along0 / 0.6f + offset};
        }
    }
    return mesh;
}

// A part turned about y, by kit::latheSheet: `profile` gives the radius and the height along its outline from 0 to 1,
// going outward over the top and down the outside. Its rows are laid half by the outline's length and half by how much
// it turns, so that a small round between long runs (a top's arris, a lip) gets rows of its own.
template <class Profile>
MeshData turned(int around, int along, Profile profile) {
    constexpr int n = 600;
    std::vector<float> weight(n + 1, 0.0f), length(n + 1, 0.0f), turning(n + 1, 0.0f);
    vec2 before = profile(0.0f), heading(0);
    for (int i = 1; i <= n; ++i) {
        const vec2 p = profile(float(i) / n), step = p - before;
        const float run = glm::length(step);
        float turn = 0;
        if (run > 1e-7f) {
            const vec2 now = step / run;
            if (glm::length(heading) > 0) turn = std::acos(std::clamp(glm::dot(heading, now), -1.0f, 1.0f));
            heading = now;
        }
        length[static_cast<std::size_t>(i)] = length[static_cast<std::size_t>(i - 1)] + run;
        turning[static_cast<std::size_t>(i)] = turning[static_cast<std::size_t>(i - 1)] + turn;
        before = p;
    }
    for (std::size_t i = 0; i <= n; ++i)
        weight[i] = 0.5f * length[i] / length[n] + 0.5f * (turning[n] > 0 ? turning[i] / turning[n] : float(i) / n);
    return kit::latheSheet(around, along, [&](float v) {
        const auto upper = std::upper_bound(weight.begin(), weight.end(), v);
        const auto i = static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(upper - weight.begin(), 1, n));
        const float span = weight[i] - weight[i - 1];
        const float f = span > 0 ? std::clamp((v - weight[i - 1]) / span, 0.0f, 1.0f) : 0.0f;
        return profile((float(i - 1) + f) / n);
    });
}

// The teak armchair: a dining chair of the chaises' make. Its frame in its own place: the seat's middle over the
// origin, +z forward (whoever sits in it looks along +z), the feet at y = 0. Seat 0.43 m high at its front, arms at
// 0.665 m, the back raked by about 11 degrees from the seat up to 0.90 m. Each back leg is one curved member from the
// floor to the top of the back.
struct ArmchairFrame {
    static constexpr float kLegX = 0.262f, kFrontZ = 0.245f, kArmTop = 0.666f, kRail = 0.405f;

    // The back leg's centre line, (y, z) for t from 0 (the foot) to 1 (the top): a quadratic Bezier.
    static vec2 post(float t) {
        const vec2 p0(0.004f, -0.262f), p1(0.40f, -0.19f), p2(0.893f, -0.338f);
        return (1 - t) * (1 - t) * p0 + 2 * t * (1 - t) * p1 + t * t * p2;
    }
    // The back leg's z at a height, and its direction there (y, z).
    static float postZ(float y) {
        float lo = 0, hi = 1;
        for (int i = 0; i < 30; ++i) {
            const float mid = 0.5f * (lo + hi);
            (post(mid).x < y ? lo : hi) = mid;
        }
        return post(0.5f * (lo + hi)).y;
    }
    static vec3 postUp(float y) {
        const float z0 = postZ(y - 0.01f), z1 = postZ(y + 0.01f);
        return glm::normalize(vec3(0, 0.02f, z1 - z0));
    }
};

// The sling: canvas ticking stretched across between two rods let into the rails' (or the back legs') inner faces,
// sagging between them, its free edges hemmed. `position(u, v)` gives a point of it for u across (0 at -x) and v along;
// `width` and `length` in metres for the weave's scale. The bands run along v.
template <class Position>
void ticking(MeshData& out, Position position, int rows, float width, float length) {
    // Three repeats of the chaises' pattern across: a dyed band, linen, a narrow dyed band, linen, a fine linen line.
    constexpr std::array<float, 6> boundaries{0, 0.105f, 0.155f, 0.47f, 0.50f, 1};
    constexpr std::array<bool, 5> dyed{true, false, true, false, false};
    constexpr int repeats = 3;
    for (int repeat = 0; repeat < repeats; ++repeat) {
        for (std::size_t band = 0; band < dyed.size(); ++band) {
            const float a = (float(repeat) + boundaries[band]) / repeats,
                        b = (float(repeat) + boundaries[band + 1]) / repeats;
            const int columns = std::max(2, int(std::round((b - a) * 20.0f)));
            auto mesh = sheet(columns, rows, [&](float u, float v) { return position(std::lerp(a, b, u), v); });
            for (auto& vertex : mesh.vertices)
                vertex.uv = {std::lerp(a, b, vertex.uv.x) * width * 6.2f, vertex.uv.y * length * 6.2f};
            kit::append(out, mesh, mat4(1), dyed[band] ? kDyed : kLinen);
        }
    }
}

// A rod with rounded ends from a to b: a capsule, turned.
void capsule(MeshData& out, vec3 a, vec3 b, float radius, vec3 tint) {
    const float length = glm::distance(a, b);
    const std::array<Bend, 4> outline{
        {{{0.0015f, length}, 0}, {{radius, length}, radius * 0.85f}, {{radius, 0}, radius * 0.85f}, {{0.0015f, 0}, 0}}};
    auto mesh = turned(20, 12, [&](float v) { return alongBends(outline, v); });
    for (auto& vertex : mesh.vertices) vertex.uv *= vec2(0.12f, length * 6.2f);
    kit::append(out, mesh, glm::translate(kit::spanFrame(a, b), {0, -0.5f * length, 0}), tint);
}

// The hem along a free edge of a sling: a rolled tube through the edge's points, in the plane whose normal is `axis`.
void hem(MeshData& out, const std::vector<vec3>& edge, vec3 axis, vec3 tint) {
    MeshData tube;
    kit::pipe(tube, edge, axis, 0.0034f, 8);
    for (auto& vertex : tube.vertices) vertex.uv *= vec2(0.1f, 0.4f);
    kit::append(out, tube, mat4(1), tint);
}

// A sling's seat and back, the one a little different from the other: how deep each sags, where it has been sat in and
// the run of its wrinkles follow `seed`.
MeshData sling(int seed) {
    using F = ArmchairFrame;
    MeshData out;
    const float sag = 0.026f + 0.010f * wobble(1.3f, seed), backSag = 0.024f + 0.010f * wobble(4.1f, seed);
    const float sat = 0.4f + 0.25f * wobble(7.7f, seed), slack = 0.6f + 0.8f * wobble(2.9f, seed);
    // The seat: across between the rods at x = +-0.243, from the back legs to the front.
    constexpr float seatHalf = 0.240f, seatY = 0.428f, seatBack = -0.212f, seatFront = 0.224f;
    const auto seat = [=](float u, float v) {
        const float x = 2 * u - 1, across = 1 - x * x;
        const float z = std::lerp(seatBack, seatFront, v);
        // A catenary across, a little deeper where it has been sat in, toward the back of the middle.
        const float pressed = std::exp(-6.0f * x * x - 9.0f * (v - sat) * (v - sat));
        float y = seatY - across * sag * (0.86f + 0.14f * std::sin(kPi * v)) - 0.007f * pressed * across;
        // Long soft folds along the seat where the canvas has given (none two alike), and the hems gathered.
        const float fold = std::sin(2 * kPi * (1.7f * x + 0.5f * wobble(v * 1.6f, seed + 3)) + float(seed));
        y -= 0.0026f * slack * across * fold * (0.5f + wobble(x * 2.3f + 5, seed + 4));
        // The hems pucker a little, unevenly: in places, and more at one edge than at the other.
        const float edge = v < 0.5f ? v : 1 - v, hemmed = std::exp(-edge / 0.03f);
        const float pucker = glm::smoothstep(0.35f, 0.8f, wobble(x * 2.2f + (v < 0.5f ? 0.0f : 11.0f), seed + 8));
        y += 0.0011f * hemmed * pucker * std::sin(2 * kPi * (x * 4.1f + 1.3f * wobble(x * 2.6f, seed + 7))) * across;
        return vec3(x * seatHalf, y, z);
    };
    ticking(out, seat, 24, 2 * seatHalf, seatFront - seatBack);
    for (float x : {-1.0f, 1.0f})
        capsule(out, {x * 0.243f, seatY, seatBack - 0.006f}, {x * 0.243f, seatY, seatFront + 0.004f}, 0.0082f,
                kLinen * 0.82f);
    for (float v : {0.0f, 1.0f}) {
        std::vector<vec3> edge;
        for (int i = 0; i <= 30; ++i) edge.push_back(seat(0.012f + 0.976f * float(i) / 30, v));
        hem(out, edge, {0, 0, 1}, kLinen * 0.82f);
    }
    // The back: between rods in the back legs' inner faces, from 0.50 up to 0.815, sagging back; v from the top.
    constexpr float backHalf = 0.232f, backLow = 0.50f, backHigh = 0.815f;
    const auto back = [=](float u, float v) {
        const float x = 2 * u - 1, across = 1 - x * x;
        const float y = std::lerp(backHigh, backLow, v);
        const vec3 up = F::postUp(y), behind = glm::normalize(glm::cross(up, vec3(1, 0, 0)));
        float give = backSag * across * (0.8f + 0.2f * std::sin(kPi * v));
        const float fold = std::sin(2 * kPi * (1.4f * x + 0.6f * wobble(v * 1.3f, seed + 11)) + 2.0f * float(seed));
        give += 0.0022f * slack * across * fold * (0.5f + wobble(x * 2.1f + 9, seed + 12));
        const float edge = v < 0.5f ? v : 1 - v, hemmed = std::exp(-edge / 0.03f);
        const float pucker = glm::smoothstep(0.35f, 0.8f, wobble(x * 2.4f + (v < 0.5f ? 3.0f : 17.0f), seed + 14));
        give +=
            0.0010f * hemmed * pucker * std::sin(2 * kPi * (x * 3.9f + 1.3f * wobble(x * 2.7f, seed + 13))) * across;
        return vec3(x * backHalf, y, F::postZ(y)) + behind * give;
    };
    ticking(out, back, 20, 2 * backHalf, backHigh - backLow);
    for (float x : {-1.0f, 1.0f}) {
        const vec3 lo(x * 0.236f, backLow - 0.006f, F::postZ(backLow - 0.006f)),
            hi(x * 0.236f, backHigh + 0.004f, F::postZ(backHigh + 0.004f));
        capsule(out, lo, hi, 0.0072f, kLinen * 0.82f);
    }
    for (float v : {0.0f, 1.0f}) {
        std::vector<vec3> edge;
        for (int i = 0; i <= 30; ++i) edge.push_back(back(0.012f + 0.976f * float(i) / 30, v));
        const vec3 up = F::postUp(std::lerp(backHigh, backLow, v));
        hem(out, edge, glm::normalize(glm::cross(vec3(1, 0, 0), glm::cross(up, vec3(1, 0, 0)))), kLinen * 0.82f);
    }
    return out;
}

// The armchair's timber frame (one mesh for every chair) and its bronze bolt heads.
void armchair(MeshData& timber, MeshData& bronze) {
    using F = ArmchairFrame;
    const auto add = [&](const MeshData& part, vec3 tint) { kit::append(timber, part, mat4(1), tint); };
    constexpr vec3 x(1, 0, 0), y(0, 1, 0);
    for (const float side : {-1.0f, 1.0f}) {
        const float lx = side * F::kLegX;
        // The front leg, tapering to its foot, up into the arm.
        add(member([=](float t) { return vec3(lx, std::lerp(0.004f, F::kArmTop - 0.014f, t), F::kFrontZ); }, x,
                   {0.019f, 0.019f}, {0.021f, 0.021f}, {0.004f, 0.004f}, {}, 24, 2),
            kTeak * 0.94f);
        // The back leg and the back's upright in one curved piece, its top rounded over.
        add(member(
                [=](float t) {
                    const vec2 p = F::post(t);
                    return vec3(lx, p.x, p.y);
                },
                x, {0.020f, 0.022f}, {0.021f, 0.024f}, {0.004f, 0.004f}, {0.016f, 0.012f}, 24, 16),
            kTeak * 0.94f);
        // The seat's side rail, between the legs.
        const float railBack = F::postZ(F::kRail);
        add(member([=](float t) { return vec3(lx, F::kRail, std::lerp(railBack, F::kFrontZ, t)); }, y,
                   {0.034f, 0.0145f}, {0.034f, 0.0145f}, {}, {}, 24, 2),
            kTeak);
        // The low stretcher.
        const float lowBack = F::postZ(0.12f);
        add(member([=](float t) { return vec3(lx, 0.12f, std::lerp(lowBack, F::kFrontZ, t)); }, y, {0.014f, 0.011f},
                   {0.014f, 0.011f}, {}, {}, 20, 2),
            kTeak * 0.9f);
        // The arm: a flat board from the back leg, over the front leg, its front end rounded in plan.
        const float armY = F::kArmTop - 0.0125f, armBack = F::postZ(armY);
        add(member([=](float t) { return vec3(lx + side * 0.004f, armY, std::lerp(armBack, 0.318f, t)); }, x,
                   {0.031f, 0.0125f}, {0.033f, 0.0125f}, {}, {0.033f, 0.006f}, 28, 4),
            kTeak * 1.05f);
        // Bolt heads in the outer faces: where the side rail meets the legs and where the arm is fixed to the back leg.
        constexpr std::array<Bend, 4> head{{{{0.0015f, 0.0034f}, 0},
                                            {{0.0058f, 0.0029f}, 0.0022f},
                                            {{0.0078f, 0.0006f}, 0.0006f},
                                            {{0.0078f, -0.002f}, 0}}};
        const auto bolt = turned(20, 6, [&](float v) { return alongBends(head, v); });
        const mat4 outward = glm::rotate(mat4(1), -side * 0.5f * kPi, vec3(0, 0, 1));
        for (const vec3 at :
             {vec3(lx + side * 0.019f, F::kRail, F::kFrontZ), vec3(lx + side * 0.020f, F::kRail, F::postZ(F::kRail)),
              vec3(lx + side * 0.021f, 0.610f, F::postZ(0.610f))})
            kit::append(bronze, bolt, glm::translate(mat4(1), at) * outward, kBronze);
    }
    // The front and back rails of the seat, under the sling.
    add(member([](float t) { return vec3(std::lerp(-F::kLegX, F::kLegX, t), 0.362f, F::kFrontZ); }, y, {0.026f, 0.013f},
               {0.026f, 0.013f}, {}, {}, 24, 2),
        kTeak);
    const float backRail = F::postZ(0.37f);
    add(member([=](float t) { return vec3(std::lerp(-F::kLegX, F::kLegX, t), 0.37f, backRail); }, y, {0.026f, 0.013f},
               {0.026f, 0.013f}, {}, {}, 24, 2),
        kTeak);
    // The top rail: bowed back between the uprights, in their rake.
    constexpr float topY = 0.848f;
    const float topZ = F::postZ(topY);
    add(member(
            [=](float t) {
                const float s = 2 * t - 1;
                return vec3(s * F::kLegX, topY, topZ - 0.026f * (1 - s * s));
            },
            F::postUp(topY), {0.029f, 0.0125f}, {0.029f, 0.0125f}, {}, {}, 24, 12),
        kTeak * 1.02f);
}

// The cafe table: a honed limestone top 0.8 m across with eased arrises, on a cast bronze pedestal with a weighted
// foot.
MeshData tableTop() {
    constexpr std::array<Bend, 5> slab{{{{0.002f, kTableTop}, 0},
                                        {{kTableRadius, kTableTop}, 0.010f},
                                        {{kTableRadius, kTableTop - 0.037f}, 0.005f},
                                        {{0.175f, kTableTop - 0.037f}, 0},
                                        {{0.175f, kTableTop - 0.035f}, 0}}};
    auto mesh = turned(72, 20, [&](float v) { return alongBends(slab, v); });
    kit::layScan(mesh, kWholeStone, 0.26f, 0, kTableTop);
    return mesh;
}

MeshData pedestal() {
    constexpr float under = kTableTop - 0.0375f;
    constexpr std::array<Bend, 17> outline{{{{0.002f, under}, 0},
                                            {{0.165f, under}, 0.003f},
                                            {{0.165f, under - 0.011f}, 0.003f},
                                            {{0.062f, under - 0.020f}, 0.028f},
                                            {{0.034f, under - 0.052f}, 0.005f},
                                            {{0.034f, under - 0.066f}, 0.003f},
                                            {{0.041f, under - 0.073f}, 0.003f},
                                            {{0.041f, under - 0.083f}, 0.003f},
                                            {{0.032f, under - 0.092f}, 0.008f},
                                            {{0.038f, 0.152f}, 0.012f},
                                            {{0.046f, 0.142f}, 0.003f},
                                            {{0.046f, 0.130f}, 0.003f},
                                            {{0.056f, 0.098f}, 0.035f},
                                            {{0.250f, 0.028f}, 0.026f},
                                            {{0.262f, 0.012f}, 0.006f},
                                            {{0.262f, 0.0f}, 0.0015f},
                                            {{0.002f, 0.0015f}, 0}}};
    auto mesh = turned(64, 40, [&](float v) { return alongBends(outline, v); });
    // Cast bronze gone satin and patinated: darker and greener where rain stands and runs off (the foot's rim, the
    // lower bead), lighter on the collar under the top that hands rub, unevenly round it.
    constexpr vec3 cast{0.17f, 0.12f, 0.075f}, verdigris{0.082f, 0.100f, 0.072f}, rubbed{0.25f, 0.18f, 0.105f};
    for (auto& vertex : mesh.vertices) {
        const vec3 p = vertex.position;
        const float a = std::atan2(p.z, p.x), r = glm::length(vec2(p.x, p.z));
        const float blotch = 0.5f + 0.5f * std::sin(3.0f * a + 1.3f + 7.0f * p.y) * std::sin(5.0f * a + 0.4f);
        const float rim = glm::smoothstep(0.14f, 0.25f, r) * (1.0f - glm::smoothstep(0.02f, 0.06f, p.y));
        const float bead = std::exp(-std::pow((p.y - 0.140f) / 0.016f, 2.0f));
        const float worn = std::exp(-std::pow((p.y - (under - 0.078f)) / 0.022f, 2.0f));
        const float green = std::clamp(0.85f * rim + 0.55f * bead, 0.0f, 1.0f) * (0.55f + 0.45f * blotch);
        vertex.color =
            vec4(glm::mix(glm::mix(cast, verdigris, green), rubbed, 0.65f * worn * (0.7f + 0.3f * blotch)), 1);
    }
    return mesh;
}

// A hurricane candle on a table: a blown glass chimney with a belly, set in a turned bronze foot, round a pillar candle
// burned down a little. In its own frame, standing on the top (y = 0): `bronze` the foot and the wick, `glass`, `wax`
// and `flame`. kFlame is the flame's middle over the foot.
constexpr float kFlame = 0.103f;
struct Hurricane {
    MeshData bronze, glass, wax, flame;
};
Hurricane hurricane() {
    Hurricane h;
    constexpr std::array<Bend, 8> foot{{{{0.002f, 0.0140f}, 0},
                                        {{0.0505f, 0.0140f}, 0.0015f},
                                        {{0.0505f, 0.0195f}, 0.0012f},
                                        {{0.0560f, 0.0202f}, 0.0018f},
                                        {{0.0625f, 0.0110f}, 0.0045f},
                                        {{0.0600f, 0.0030f}, 0.0015f},
                                        {{0.0570f, 0.0f}, 0.0008f},
                                        {{0.002f, 0.0012f}, 0}}};
    kit::append(h.bronze, turned(64, 20, [&](float v) { return alongBends(foot, v); }), mat4(1),
                vec3(0.15f, 0.105f, 0.068f));
    // The chimney, 2.4 mm glass: up the inside, over the rounded lip, down the outside and round under its foot.
    constexpr float low = 0.0155f, high = 0.238f, wall = 0.0024f;
    const auto middle = [](float s) {
        return std::lerp(0.0470f, 0.0445f, s) +
               0.0125f * std::pow(std::max(0.0f, std::sin(kPi * std::pow(s, 0.85f))), 1.1f);
    };
    h.glass = turned(64, 26, [&](float v) {
        if (v < 0.42f) {
            const float s = v / 0.42f;
            return vec2(middle(s) - 0.5f * wall, std::lerp(low, high, s));
        }
        if (v < 0.5f) {
            const float a = kPi * (1 - (v - 0.42f) / 0.08f);
            return vec2(middle(1) + 0.5f * wall * std::cos(a), high + 0.5f * wall * std::sin(a));
        }
        if (v < 0.92f) {
            const float s = 1 - (v - 0.5f) / 0.42f;
            return vec2(middle(s) + 0.5f * wall, std::lerp(low, high, s));
        }
        const float a = -kPi * (v - 0.92f) / 0.08f;
        return vec2(middle(0) + 0.5f * wall * std::cos(a), low + 0.5f * wall * std::sin(a));
    });
    // The candle: its rim melted unevenly round a shallow pool, a drip down one side.
    constexpr float r = 0.030f, base = 0.014f, top = 0.083f;
    h.wax = sheet(40, 14, [&](float u, float v) {
        v = std::clamp(v, 0.0f, 1.0f);
        const float a = -2 * kPi * u;
        const float lip =
            0.0022f * std::sin(2 * kPi * 3 * u + 1.1f) + 0.0012f * std::sin(2 * kPi * 7 * u + 2.3f) + 0.0016f;
        const std::array<Bend, 6> profile{{{{0.0015f, top - 0.008f}, 0},
                                           {{r - 0.009f, top - 0.0065f}, 0.005f},
                                           {{r - 0.0022f, top + lip}, 0.0018f},
                                           {{r, top + lip - 0.0028f}, 0.0014f},
                                           {{r, base + 0.002f}, 0.0014f},
                                           {{0.0015f, base}, 0}}};
        const vec2 p = alongBends(profile, v);
        const float drip = 0.0011f * std::exp(-std::pow((u - 0.62f) * 40.0f, 2.0f)) *
                           glm::smoothstep(base + 0.02f, top - 0.008f, p.y) * (p.x > r - 0.001f ? 1.0f : 0.0f);
        return vec3((p.x + drip) * std::cos(a), p.y, (p.x + drip) * std::sin(a));
    });
    const std::vector<vec3> wick{
        {0, top - 0.009f, 0}, {0, top - 0.001f, 0}, {0.0006f, top + 0.004f, 0}, {0.0017f, top + 0.0082f, 0}};
    MeshData wickMesh;
    kit::pipe(wickMesh, wick, {0, 0, 1}, 0.0009f, 8);
    kit::append(h.bronze, wickMesh, mat4(1), vec3(0.02f, 0.018f, 0.016f));
    // The flame: a drop narrowing to a tip over the wick, its middle at kFlame.
    constexpr std::array<Bend, 5> flame{{{{0.0004f, kFlame + 0.029f}, 0},
                                         {{0.0034f, kFlame + 0.019f}, 0.006f},
                                         {{0.0064f, kFlame}, 0.008f},
                                         {{0.0043f, kFlame - 0.013f}, 0.003f},
                                         {{0.0004f, kFlame - 0.0145f}, 0}}};
    h.flame = turned(24, 12, [&](float v) { return alongBends(flame, v); });
    return h;
}
// Where each table's hurricane stands on its top (in the table's frame): clear of the cups and of the vase.
constexpr std::array<vec2, 4> kHurricaneAt{{{-0.04f, 0.03f}, {0.05f, -0.02f}, {0.02f, -0.03f}, {-0.10f, 0.07f}}};
// The candles' warm light, as the lanterns' (CourtProps.cpp), and the glow of their flames.
constexpr vec3 kCandle{1.0f, 0.52f, 0.20f}, kFlameGlow{26.0f, 11.5f, 3.4f};
// The candles' lights, for lightTerraceCandles.
struct CandleLight {
    LightId id{};
    LightDesc desc;
    InstanceId flame{};
};
std::array<CandleLight, 4> g_candles{};

// Two espresso cups on their saucers, glazed stoneware, as the side tables' (Furniture.cpp): one empty, one with coffee
// left in it, where the two who sat at the table left them (in the table's frame, on its top).
void cups(MeshData& out, const CafeSet& set) {
    constexpr std::array<Bend, 7> saucer{{{{0.002f, 0.0045f}, 0},
                                          {{0.026f, 0.0045f}, 0.004f},
                                          {{0.060f, 0.0135f}, 0.0011f},
                                          {{0.027f, 0.0012f}, 0.002f},
                                          {{0.027f, 0.0f}, 0.0008f},
                                          {{0.0235f, 0.0f}, 0.0008f},
                                          {{0.002f, 0.0016f}, 0}}};
    // Out over the inside of its bottom, up the inside, over the lip, down the outside to its foot.
    constexpr std::array<Bend, 8> cup{{{{0.002f, 0.0115f}, 0},
                                       {{0.0175f, 0.0115f}, 0.009f},
                                       {{0.0288f, 0.056f}, 0.0011f},
                                       {{0.0312f, 0.056f}, 0.0011f},
                                       {{0.0205f, 0.009f}, 0.008f},
                                       {{0.0205f, 0.0f}, 0.0008f},
                                       {{0.0165f, 0.0f}, 0.0008f},
                                       {{0.002f, 0.002f}, 0}}};
    const auto saucerMesh = turned(64, 32, [&](float v) { return alongBends(saucer, v); });
    const auto cupMesh = turned(64, 48, [&](float v) { return alongBends(cup, v); });
    // The ear: a loop from the wall under the lip back to the wall over the foot, flattened across, thicker where it
    // meets the wall.
    const auto ear = sheet(28, 12, [](float u, float v) {
        const float bend = glm::radians(std::lerp(-118.0f, 112.0f, u)), round = 2 * kPi * v;
        const vec2 out(std::cos(bend), std::sin(bend));
        const float thick = 0.0030f + 0.0012f * std::abs(2 * u - 1), wide = 0.0046f;
        const vec2 inPlane = vec2(0.0305f, 0.031f) + out * (0.0135f + thick * std::cos(round)) * vec2(0.95f, 1.25f);
        return vec3(inPlane.x, inPlane.y, wide * std::sin(round));
    });
    const auto coffee = turned(48, 4, [](float v) { return vec2(std::lerp(0.001f, 0.0262f, v), 0.036f); });
    // Toward each of the two chairs, in the table's frame (it is turned by set.turn), a little to one side.
    for (int i = 0; i < 2; ++i) {
        const SetChair& chair = set.seats[static_cast<std::size_t>(i)];
        const float toward = chair.around - set.turn + (i ? 0.22f : -0.31f);
        const vec3 at(0.255f * std::sin(toward), kTableTop, 0.255f * std::cos(toward));
        const vec3 glaze = kLinen * (i ? 0.97f : 1.0f);
        const mat4 place = glm::rotate(glm::translate(mat4(1), at), toward + (i ? 2.3f : -0.9f), vec3(0, 1, 0));
        kit::append(out, saucerMesh, place, glaze);
        const mat4 onSaucer = glm::translate(place, {0.004f * (i ? 1.0f : -1.0f), 0.0045f, 0.002f});
        kit::append(out, cupMesh, onSaucer, glaze);
        kit::append(out, ear, onSaucer, glaze);
        if (i == 1) kit::append(out, coffee, onSaucer, vec3(0.035f, 0.016f, 0.006f));
    }
}

// A stoneware bud vase with one stem of frangipani: a blossom of five waxy petals in a pinwheel and a leaf. In the
// table's frame: the vase on the top, its stem and blossom in `plant`.
void budVase(MeshData& vase, MeshData& plant) {
    const vec3 at(0.06f, kTableTop, -0.05f);
    constexpr std::array<Bend, 11> outline{{{{0.002f, 0.100f}, 0},
                                            {{0.0072f, 0.100f}, 0.002f},
                                            {{0.0072f, 0.136f}, 0.0015f},
                                            {{0.0125f, 0.138f}, 0.0016f},
                                            {{0.0118f, 0.130f}, 0.003f},
                                            {{0.0090f, 0.118f}, 0.008f},
                                            {{0.0350f, 0.042f}, 0.028f},
                                            {{0.0250f, 0.004f}, 0.004f},
                                            {{0.0240f, 0.0f}, 0.001f},
                                            {{0.0200f, 0.0f}, 0.001f},
                                            {{0.002f, 0.002f}, 0}}};
    kit::append(vase, turned(64, 40, [&](float v) { return alongBends(outline, v); }), glm::translate(mat4(1), at),
                vec3(0.30f, 0.45f, 0.42f));
    // The stem: up out of the neck, leaning a little and bending over to the blossom.
    const vec3 lean = glm::normalize(vec3(0.8f, 0, 0.6f));
    std::vector<vec3> stem;
    for (int i = 0; i <= 24; ++i) {
        const float t = float(i) / 24;
        stem.push_back(at + vec3(0, 0.104f + 0.098f * t - 0.008f * t * t, 0) + lean * (0.034f * t * t));
    }
    MeshData part;
    kit::pipe(part, stem, glm::normalize(glm::cross(lean, vec3(0, 1, 0))), 0.0021f, 14);
    kit::append(plant, part, mat4(1), vec3(0.16f, 0.24f, 0.09f));
    const vec3 top = stem.back(), tip = glm::normalize(stem.back() - stem[stem.size() - 3]);
    // The blossom faces up and out along the stem's bend: a frame with y along `facing`.
    const vec3 facing = glm::normalize(tip + vec3(0, 0.6f, 0));
    const vec3 ax = glm::normalize(glm::cross(facing, lean)), az = glm::cross(ax, facing);
    const mat4 blossom(vec4(ax, 0), vec4(facing, 0), vec4(az, 0), vec4(top, 1));
    // The corolla's tube, yellow-green, into which the stem runs.
    constexpr std::array<Bend, 6> tube{{{{0.0014f, 0.010f}, 0},
                                        {{0.0024f, 0.0145f}, 0.0006f},
                                        {{0.0034f, 0.0152f}, 0.0006f},
                                        {{0.0036f, 0.012f}, 0.002f},
                                        {{0.0023f, 0.0f}, 0.001f},
                                        {{0.0016f, -0.003f}, 0}}};
    kit::append(plant, turned(24, 12, [&](float v) { return alongBends(tube, v); }), blossom,
                vec3(0.62f, 0.66f, 0.26f));
    // Five petals, obovate, each rising from the tube's mouth, turned in a pinwheel so that each lies over the next
    // one's edge; cupped a little, the tips curled back. White, yellow toward the throat.
    for (int i = 0; i < 5; ++i) {
        const float angle = 2 * kPi * float(i) / 5 + 0.09f * (wobble(float(i) * 1.7f, 31) - 0.5f);
        const float spin = angle + 0.38f, size = 0.033f * (0.94f + 0.12f * wobble(float(i) * 2.3f, 37));
        const vec3 radial(std::cos(angle), 0, std::sin(angle)), along(std::cos(spin), 0, std::sin(spin));
        const vec3 across(-along.z, 0, along.x);
        auto petal = sheet(10, 14, [=](float u, float v) {
            const float x = 2 * u - 1;
            const float width = 0.0115f * (0.24f + 0.76f * std::sin(0.5f * kPi * std::min(v / 0.72f, 1.0f))) *
                                std::sqrt(std::max(0.0f, 1 - std::pow(std::max(0.0f, (v - 0.62f) / 0.38f), 2.0f)));
            const float lift = 0.0105f * v * (1 - 0.62f * v) + 0.0026f * x * x * std::sin(kPi * v) + 0.0034f * x * v -
                               0.0032f * glm::smoothstep(0.72f, 1.0f, v);
            return radial * 0.0029f + vec3(0, 0.0148f + lift, 0) + along * (size * v) + across * (width * x);
        });
        for (auto& vertex : petal.vertices) {
            const float v = vertex.uv.y;
            vertex.color = vec4(
                glm::mix(vec3(1.0f, 0.74f, 0.20f), vec3(0.97f, 0.95f, 0.88f), glm::smoothstep(0.08f, 0.48f, v)), 1);
            vertex.uv = {vertex.uv.x * 0.2f, v * 0.2f};
        }
        kit::append(plant, petal, blossom, vec3(1));
    }
    // A leaf on a short stalk from the stem, elliptic and pointed, folded along its midrib, arching over.
    const vec3 node = stem[7], out = glm::normalize(vec3(-0.6f, 0, 0.8f));
    std::vector<vec3> stalk{node, node + out * 0.012f + vec3(0, 0.006f, 0), node + out * 0.022f + vec3(0, 0.009f, 0)};
    MeshData stalkMesh;
    kit::pipe(stalkMesh, stalk, glm::normalize(glm::cross(out, vec3(0, 1, 0))), 0.0016f, 10);
    kit::append(plant, stalkMesh, mat4(1), vec3(0.16f, 0.24f, 0.09f));
    const vec3 side = glm::normalize(glm::cross(vec3(0, 1, 0), out));
    auto leaf = sheet(10, 22, [=](float u, float v) {
        const float x = 2 * u - 1;
        // Obovate: widest past the middle, a short point at the tip, narrowing into the stalk.
        const float width = 0.019f * std::pow(std::sin(kPi * std::pow(v, 1.25f)), 0.7f) * (0.35f + 0.65f * v);
        const float y = 0.024f * v - 0.040f * v * v + 0.0035f * std::abs(x) * (0.4f + 0.6f * v) +
                        0.0015f * std::sin(5.0f * v + 2.0f * x);
        return stalk.back() + out * (0.085f * v) + side * (width * x) + vec3(0, y, 0);
    });
    for (auto& vertex : leaf.vertices) {
        const float rib = std::exp(-std::pow((vertex.uv.x - 0.5f) / 0.06f, 2.0f));
        vertex.color = vec4(glm::mix(vec3(0.085f, 0.20f, 0.055f), vec3(0.42f, 0.50f, 0.22f), rib), 1);
        vertex.uv = {vertex.uv.x * 0.1f, vertex.uv.y * 0.3f};
    }
    kit::append(plant, leaf, mat4(1), vec3(1));
}

} // namespace

quench::Result<void> addTerraceSets(Scene& scene, Renderer& renderer, const FinishTextures& timber,
                                    const FinishTextures& stone) {
    auto textile = loadFinish(scene, "linen");
    if (!textile) return quench::Error{textile.error()};
    auto cloth = renderer.addSurface({.vertexShader = quench::shaders::squall_cloth.find("surface_vs"),
                                      .fragmentShader = quench::shaders::squall_cloth.find("surface_fs"),
                                      .basicFragmentShader = quench::shaders::squall_cloth.find("surface_basic_fs"),
                                      .shadowVertexShader = quench::shaders::squall_cloth.find("surface_shadow_vs"),
                                      .gbufferShader = quench::shaders::squall_cloth.find("surface_gbuffer_fs"),
                                      .name = "Rain-soaked linen (cafe chairs)"});
    if (!cloth) return quench::Error{cloth.error()};
    // The furniture's finishes (Furniture.cpp); the table tops take a rain film but hold no puddles.
    const MaterialId teak =
        scene.addMaterial({.roughness = 0.85f, .textures = timber, .name = "Oiled teak", .wetness = 0.6f});
    const MaterialId bronze =
        scene.addMaterial({.roughness = 0.33f, .metallic = 0.78f, .name = "Bronze fittings", .wetness = 0.45f});
    // The pedestals and the candles' feet: cast bronze, satin and patinated (its colours in the meshes).
    const MaterialId cast =
        scene.addMaterial({.roughness = 0.56f, .metallic = 0.72f, .name = "Cast bronze", .wetness = 0.35f});
    const MaterialId glass = scene.addMaterial({.baseColor = {0.04f, 0.045f, 0.043f, 0.2f},
                                                .roughness = 0.04f,
                                                .blend = BlendMode::AlphaBlend,
                                                .shadows = ShadowMode::None,
                                                .name = "Hurricane glass",
                                                .wetness = 0.3f,
                                                .snow = 0.0f});
    const MaterialId wax = scene.addMaterial({.baseColor = {0.88f, 0.84f, 0.74f, 1},
                                              .emissive = {0.06f, 0.035f, 0.012f},
                                              .roughness = 0.55f,
                                              .name = "Hurricane candle",
                                              .wetness = 0.0f,
                                              .snow = 0.0f});
    const MaterialId flame = scene.addMaterial({.baseColor = {1.0f, 0.8f, 0.5f, 1},
                                                .emissive = kFlameGlow,
                                                .roughness = 0.6f,
                                                .shadows = ShadowMode::None,
                                                .name = "Hurricane flame",
                                                .wetness = 0.0f,
                                                .snow = 0.0f});
    const MaterialId canvas = scene.addMaterial({.surface = *cloth,
                                                 .roughness = 0.76f,
                                                 .doubleSided = true,
                                                 .textures = *textile,
                                                 .name = "Deckchair ticking",
                                                 .wetness = 0.6f});
    const MaterialId limestone =
        scene.addMaterial({.roughness = 0.62f, .textures = stone, .name = "Honed limestone", .wetness = 0.9f});
    const MaterialId ceramic = scene.addMaterial({.roughness = 0.34f, .name = "Glazed ceramic", .wetness = 0.65f});
    const MaterialId petals =
        scene.addMaterial({.roughness = 0.45f, .doubleSided = true, .name = "Frangipani", .wetness = 0.5f, .snow = 0});

    MeshData frame, bolts;
    armchair(frame, bolts);
    const auto add = [&](const MeshData& data, std::string_view name) { return scene.addMesh(data.desc(name)); };
    auto frameMesh = add(frame, "Cafe armchair frame");
    auto boltMesh = add(bolts, "Cafe armchair bolts");
    if (!frameMesh) return quench::Error{frameMesh.error()};
    if (!boltMesh) return quench::Error{boltMesh.error()};
    const auto triangles = [](const MeshData& data) { return data.indices.size() / 3; };
    std::array<MeshId, 3> slings{};
    std::array<std::size_t, 3> slingTriangles{};
    for (int i = 0; i < 3; ++i) {
        const MeshData data = sling(i * 7 + 3);
        slingTriangles[static_cast<std::size_t>(i)] = triangles(data);
        auto mesh = add(data, "Cafe armchair sling");
        if (!mesh) return quench::Error{mesh.error()};
        slings[static_cast<std::size_t>(i)] = *mesh;
    }
    const MeshData top = tableTop(), foot = pedestal();
    auto topMesh = add(top, "Cafe table top");
    auto footMesh = add(foot, "Cafe table pedestal");
    // Triangles drawn when every piece is in view.
    std::size_t drawn = kSets.size() * (triangles(top) + triangles(foot));
    if (!topMesh) return quench::Error{topMesh.error()};
    if (!footMesh) return quench::Error{footMesh.error()};
    const Hurricane candle = hurricane();
    auto candleBronze = add(candle.bronze, "Cafe hurricane foot");
    auto candleGlass = add(candle.glass, "Cafe hurricane glass");
    auto candleWax = add(candle.wax, "Cafe hurricane candle");
    auto candleFlame = add(candle.flame, "Cafe hurricane flame");
    if (!candleBronze || !candleGlass || !candleWax || !candleFlame) return quench::Error{"cafe sets: the hurricanes"};
    drawn += kSets.size() *
             (triangles(candle.bronze) + triangles(candle.glass) + triangles(candle.wax) + triangles(candle.flame));

    int chairIndex = 0;
    for (std::size_t s = 0; s < kSets.size(); ++s) {
        const CafeSet& set = kSets[s];
        const vec3 base(set.centre.x, court::floorAt(set.centre), set.centre.y);
        const mat4 table = pose(base, set.turn);
        scene.addInstance(
            {.mesh = *topMesh, .material = limestone, .transform = table, .color = vec4(vec3(0.86f, 1.02f, 1.52f), 1)});
        scene.addInstance({.mesh = *footMesh, .material = cast, .transform = table});
        // A hurricane candle on each table, without a lamp image. Its light has no shadows, so a point at the flame
        // would light the pedestal and the floor through the top: it is a wide cone pointed up from inside the
        // candle instead, which leaves out a cone of 62 degrees downward: what the top shades (the foot, the floor,
        // the seats) and the hurricane's own foot, with the top lit from just outside it about as the flame would. It
        // ends at 1.8 m: past that it would light the floor in rings that the top shades.
        const vec2 spot = kHurricaneAt[s];
        const mat4 lamp = glm::translate(table, {spot.x, kTableTop, spot.y});
        scene.addInstance({.mesh = *candleBronze, .material = cast, .transform = lamp});
        scene.addInstance({.mesh = *candleGlass, .material = glass, .transform = lamp, .castsShadows = false});
        scene.addInstance({.mesh = *candleWax, .material = wax, .transform = lamp});
        const InstanceId flameAt =
            scene.addInstance({.mesh = *candleFlame, .material = flame, .transform = lamp, .castsShadows = false});
        const LightDesc light{.type = LightType::Spot,
                              .color = kCandle,
                              .intensity = 1.3f,
                              .position = vec3(lamp * vec4(0, 0.045f, 0, 1)),
                              .direction = {0, 1, 0},
                              .range = 1.8f,
                              .innerAngle = 2.007f,
                              .outerAngle = 2.059f,
                              .castsShadows = false,
                              .sourceRadius = 0.006f};
        g_candles[s] = {scene.addLight(light), light, flameAt};
        for (int c = 0; c < set.chairs; ++c) {
            const SetChair& chair = set.seats[static_cast<std::size_t>(c)];
            const ChairPlace place = chairPlace(set, chair);
            const mat4 at = pose(place.origin, place.yaw);
            // Teak weathers a little differently from chair to chair.
            const float shade = 0.95f + 0.1f * wobble(float(chairIndex) * 1.9f, 57);
            scene.addInstance({.mesh = *frameMesh, .material = teak, .transform = at, .color = vec4(vec3(shade), 1)});
            scene.addInstance({.mesh = *boltMesh, .material = bronze, .transform = at});
            scene.addInstance(
                {.mesh = slings[static_cast<std::size_t>(chair.sling)], .material = canvas, .transform = at});
            drawn += triangles(frame) + triangles(bolts) + slingTriangles[static_cast<std::size_t>(chair.sling)];
            ++chairIndex;
        }
        if (int(s) == kJustLeft) {
            MeshData ware;
            cups(ware, set);
            auto mesh = add(ware, "Cafe table cups");
            if (!mesh) return quench::Error{mesh.error()};
            drawn += triangles(ware);
            scene.addInstance({.mesh = *mesh, .material = ceramic, .transform = table});
        }
        if (int(s) == kWithVase) {
            MeshData vase, plant;
            budVase(vase, plant);
            auto vaseMesh = add(vase, "Cafe table bud vase");
            auto plantMesh = add(plant, "Cafe table frangipani");
            if (!vaseMesh) return quench::Error{vaseMesh.error()};
            if (!plantMesh) return quench::Error{plantMesh.error()};
            drawn += triangles(vase) + triangles(plant);
            scene.addInstance({.mesh = *vaseMesh, .material = ceramic, .transform = table});
            scene.addInstance({.mesh = *plantMesh, .material = petals, .transform = table});
        }
    }
    quench::log::info("squall",
                      "Cafe sets: {} tables, {} armchairs (frame {}, bolts {}, slings {} / {} / {} triangles, a "
                      "pedestal {}, a hurricane {}), {} triangles in all, {} candle lights",
                      kSets.size(), chairIndex, triangles(frame), triangles(bolts), slingTriangles[0],
                      slingTriangles[1], slingTriangles[2], triangles(foot),
                      triangles(candle.bronze) + triangles(candle.glass) + triangles(candle.wax) +
                          triangles(candle.flame),
                      drawn, kSets.size());
    return {};
}

void lightTerraceCandles(Scene& scene, bool on) {
    for (const CandleLight& candle : g_candles) {
        if (!scene.contains(candle.id)) continue;
        LightDesc desc = candle.desc;
        if (!on) desc.intensity = 0.0f;
        scene.setLight(candle.id, desc);
        // A put-out candle has no flame over its wick.
        if (scene.contains(candle.flame)) scene.setVisible(candle.flame, on);
    }
}

std::vector<vec4> terraceSetFeet() {
    std::vector<vec4> feet;
    for (const CafeSet& set : kSets) {
        feet.emplace_back(set.centre.x, court::floorAt(set.centre), set.centre.y, 0.262f);
        for (int c = 0; c < set.chairs; ++c) {
            const ChairPlace place = chairPlace(set, set.seats[static_cast<std::size_t>(c)]);
            const mat4 at = pose(place.origin, place.yaw);
            for (const float side : {-1.0f, 1.0f})
                for (const float z : {ArmchairFrame::kFrontZ, ArmchairFrame::post(0).y})
                    feet.emplace_back(vec3(at * vec4(side * ArmchairFrame::kLegX, 0, z, 1)), 0.021f);
        }
    }
    return feet;
}

void terraceSetSolids(std::vector<court::Solid>& solids) {
    for (const CafeSet& set : kSets) {
        const vec3 base(set.centre.x, court::floorAt(set.centre), set.centre.y);
        solids.push_back(court::post(court::Solid::Kind::Fitting, base, kTableRadius, kTableTop));
        for (int c = 0; c < set.chairs; ++c) {
            const ChairPlace place = chairPlace(set, set.seats[static_cast<std::size_t>(c)]);
            solids.push_back(court::turnedBox(court::Solid::Kind::Fitting, place.origin, place.yaw,
                                              {-0.295f, 0, -0.30f}, {0.295f, ArmchairFrame::kArmTop, 0.335f}));
            solids.push_back(court::turnedBox(court::Solid::Kind::Fitting, place.origin, place.yaw,
                                              {-0.285f, ArmchairFrame::kArmTop, -0.36f}, {0.285f, 0.90f, -0.27f}));
        }
    }
}

} // namespace squall
