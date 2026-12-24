#include "Floats.h"

#include "Architecture.h"
#include "Court.h"
#include "DonutPrint.h"
#include "Furniture.h"
#include "Vegetation.h"

#include <quench/render/MeshBuilder.h>
#include <quench/render/Renderer.h>

#include <squall_vinyl_shaders.h>

#include <Jolt/Jolt.h>

#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/CollidePointResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <span>
#include <string>
#include <vector>

namespace squall {
namespace {
using namespace quench;
using namespace quench::render;
using glm::vec2;
using glm::vec3;
using glm::vec4;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kTick = 1.0f / 120.0f;
// Fresh pool water and air.
constexpr float kWaterDensity = 1000.0f;
constexpr float kAirDensity = 1.2f;
// The floats stand in the air over the water, below the deck and in the coping's lee: they take the wind half a
// metre over the deck (or at their height, when they fly), with a quarter of its rise and fall.
constexpr float kWindHeight = 0.5f;
constexpr float kWindRise = 0.25f;
// How close to critical the water's damping of a float's bobbing and tilting is: the drag of the water it pushes
// aside and the waves it makes stop a light float's bobbing within a swing or two.
constexpr float kSettleRatio = 0.8f;
constexpr float kGravity = 9.81f;
// How fast the air stops a float's tumbling once it is out of the water (1/s).
constexpr float kAirSpin = 1.5f;
// The suction of the air over a float's bulge fades over this height of air under it (m).
constexpr float kGroundEffect = 0.3f;
// How far inside the pool's edge a float's middle must lie for the water to damp its tilting fully (m): on the
// coping's line it is not damped, so one that leans on the coping with an end in the pool can turn over it.
constexpr float kDampedInside = 0.3f;
// The air that blows over the pool toward its edge climbs the step of the wall from the water to the deck: within
// kStepReach of the edge and below kStepTop over the deck it rises, at the wall by kStepSlope of its speed toward the
// edge. It gets under a float that the wind has pressed against the coping and lifts it over.
constexpr float kStepReach = 0.5f, kStepTop = 0.4f, kStepSlope = 0.6f;
// The cosines of the tilts within which the water damps a float's tilting fully (20 degrees, either face up) and
// not at all (40): one standing on its edge, or that leans on the coping, is not bobbing on the water.
constexpr float kLevel = 0.94f;
constexpr float kTipped = 0.766f;
// The pool's water is the pool's: up to kWaterReach from the pool's edge the buoyancy reads the nearest water of the
// pool (under the deck there, where it touches nothing), and farther out a surface that falls away from it with the
// square of the distance (kWaterFall, 1/m), below every floor of the court and deep under the garden. It has no
// cliff: the buoyancy lays a plane through the water around a float, and a step in it would tilt that plane up into
// a float that lies beside it. That plane stays under the deck (at most 0.81 kWaterFall above the water's level
// under an end of the mattress) and, past the court's walls, 0.7 m and more under the garden's soil.
constexpr float kWaterReach = 1.5f, kWaterFall = 0.08f;
// The garden's plants catch what the wind carries over the court's edge up to this height over the court's floor
// (m): an invisible fence on the outline.
constexpr float kFenceHeight = 2.5f, kFenceWidth = 0.3f;
// A float or the can is lost this far outside the court's outline (m), or this far under the garden's soil.
constexpr float kLostOutside = 1.0f, kLostUnder = 0.35f;

// The mattress, 1.83 m by 0.69 m: a pillow across its head (-x) and five wide, flat tubes from it to its foot, the two
// sheets welded deep between them and round a thin flat rim, its mid-plane at its body's middle. Its tubes stand
// kTubeRise over and under it; its pillow, cut fuller on top, kPillowRise over it (with a soft dip where a head lies).
constexpr float kMattressLength = 1.794f, kMattressWidth = 0.654f, kPillowWidth = 0.3f, kRim = 0.018f;
constexpr int kTubes = 5;
constexpr float kTubeRise = 0.04f, kPillowRise = 0.095f;
// Its body: a slab round the tubes and a block over the slab on the pillow.
constexpr vec3 kMattressHalf{0.5f * kMattressLength + kRim, 0.045f, 0.5f * kMattressWidth + kRim};
// The donut ring: its tube round a centre line 0.34 m out, 0.96 m across with a 0.4 m hole.
constexpr float kRingRadius = 0.34f, kRingTube = 0.14f;

// The mattress's linear colour, lemon yellow (sRGB 250, 215, 25), and how much of what lies behind it its thin vinyl
// hides: its cells four fifths, the single weld of its rim about half. The ring's colour is its print (DonutPrint.cpp).
constexpr vec4 kLemon{0.956f, 0.68f, 0.0097f, 0.8f};
constexpr vec4 kLemonRim{0.956f, 0.68f, 0.0097f, 0.55f};

struct Point {
    vec3 position;
    vec3 normal;
};

// A patch of `columns` x `rows` quads from at(u, v) over 0..1, wound to face along its normals.
template <class At>
void grid(MeshData& m, int columns, int rows, vec4 color, At&& at) {
    const auto first = std::uint32_t(m.vertices.size());
    for (int j = 0; j <= rows; ++j)
        for (int i = 0; i <= columns; ++i) {
            const float u = float(i) / float(columns), v = float(j) / float(rows);
            const Point p = at(u, v);
            const vec3 helper = std::abs(p.normal.y) < 0.9f ? vec3(0, 1, 0) : vec3(1, 0, 0);
            m.vertices.push_back({.position = p.position,
                                  .normal = p.normal,
                                  .uv = {u, v},
                                  .color = color,
                                  .tangent = vec4(glm::normalize(glm::cross(helper, p.normal)), 1.0f)});
        }
    const auto index = [&](int i, int j) { return first + std::uint32_t(j * (columns + 1) + i); };
    // The winding of a quad in the middle, which is never degenerate.
    const auto& a = m.vertices[index(columns / 2, rows / 2)];
    const auto& b = m.vertices[index(columns / 2 + 1, rows / 2)];
    const auto& c = m.vertices[index(columns / 2, rows / 2 + 1)];
    const bool flip = glm::dot(glm::cross(b.position - a.position, c.position - a.position), a.normal) < 0.0f;
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < columns; ++i) {
            const std::uint32_t p = index(i, j), q = index(i + 1, j), r = index(i + 1, j + 1), s = index(i, j + 1);
            if (flip)
                m.indices.insert(m.indices.end(), {p, r, q, p, s, r});
            else
                m.indices.insert(m.indices.end(), {p, q, r, p, r, s});
        }
}

// A patch from positions alone, its normals from their differences, turned toward `outward`.
template <class At>
void sheet(MeshData& m, int columns, int rows, vec4 color, vec3 outward, At&& at) {
    grid(m, columns, rows, color, [&](float u, float v) {
        constexpr float h = 1.0f / 1024.0f;
        const vec3 du = at(std::min(u + h, 1.0f), v) - at(std::max(u - h, 0.0f), v);
        const vec3 dv = at(u, std::min(v + h, 1.0f)) - at(u, std::max(v - h, 0.0f));
        vec3 n = glm::cross(du, dv);
        const float length = glm::length(n);
        n = length > 1e-12f ? n / length : outward;
        return Point{at(u, v), glm::dot(n, outward) < 0.0f ? -n : n};
    });
}

// How high an inflated cell's sheet stands over its weld plane, in half-widths, `across` (-1..1) from its middle: an
// arc of a circle from weld to weld, `bulge` half-widths high in the middle.
float lens(float across, float bulge) {
    const float r = (1.0f + bulge * bulge) / (2.0f * bulge);
    return std::sqrt(std::max(r * r - across * across, 0.0f)) - (r - bulge);
}

// One inflated cell of two sheets welded round its edge: `halfLength` along `along` from `centre` and `halfWidth`
// across, with round ends (each sheet's section shrinks round them, so the end is a dome). Its top sheet stands `top`
// half-widths high, its bottom one `bottom`; `dip` (0..1) lowers the top in the middle of its length, over about a
// fifth of it each way.
void cell(MeshData& m, vec3 centre, vec3 along, float halfLength, float halfWidth, float top, float bottom, vec4 color,
          float dip = 0.0f) {
    const vec3 across = glm::cross(vec3(0.0f, 1.0f, 0.0f), along);
    const float straight = halfLength - halfWidth;
    for (float side : {1.0f, -1.0f}) {
        const vec3 up(0.0f, side, 0.0f);
        const float bulge = side > 0.0f ? top : bottom;
        const auto point = [&](float a, float width, float t) {
            const float x = a / (0.4f * halfLength);
            const float sag = side > 0.0f ? 1.0f - dip * std::exp(-x * x) : 1.0f;
            return centre + along * a + across * (width * t) + up * (width * lens(t, bulge) * sag);
        };
        sheet(m, dip > 0.0f ? 24 : 2, 18, color, up,
              [&](float u, float v) { return point(straight * (2.0f * u - 1.0f), halfWidth, 2.0f * v - 1.0f); });
        for (float end : {1.0f, -1.0f})
            sheet(m, 12, 18, color, up, [&](float u, float v) {
                // From the tip of the dome (a pinhole the rim covers) to where it joins the straight part.
                const float b = std::lerp(0.03f, 0.5f * kPi, u);
                return point(end * (straight + halfWidth * std::cos(b)), halfWidth * std::sin(b), 2.0f * v - 1.0f);
            });
    }
}

MeshData mattressMesh() {
    MeshData m;
    constexpr float head = -0.5f * kMattressLength, foot = 0.5f * kMattressLength, half = 0.5f * kMattressWidth;
    constexpr float pillowX = head + 0.5f * kPillowWidth, pillowHalf = 0.5f * kPillowWidth;
    constexpr float tubeHalf = half / kTubes, tubesFrom = head + kPillowWidth;
    // A puffy pillow across the head, its bottom as deep as the tubes'; the tubes side by side from it to the foot.
    cell(m, {pillowX, 0, 0}, {0, 0, 1}, half, pillowHalf, kPillowRise / pillowHalf, kTubeRise / pillowHalf, kLemon,
         0.16f);
    for (int k = 0; k < kTubes; ++k)
        cell(m, {0.5f * (tubesFrom + foot), 0, -half + tubeHalf * float(2 * k + 1)}, {1, 0, 0},
             0.5f * (foot - tubesFrom), tubeHalf, kTubeRise / tubeHalf, kTubeRise / tubeHalf, kLemon);

    // The flat rim round it all, kRim wider than the cells, with the welds between them: a thin plate of their
    // outline. Round the pillow's corners, along the sides and in a scallop round each tube's end.
    std::vector<vec2> outline;
    const auto arc = [&](vec2 centre, float radius, float from, float to, int steps) {
        for (int i = 0; i <= steps; ++i) {
            const float a = std::lerp(from, to, float(i) / float(steps));
            outline.push_back(centre + radius * vec2(std::cos(a), std::sin(a)));
        }
    };
    const float corner = half - pillowHalf;
    arc({pillowX, -corner}, pillowHalf + kRim, -0.5f * kPi, -kPi, 12);
    arc({pillowX, corner}, pillowHalf + kRim, kPi, 0.5f * kPi, 12);
    const float scallop = std::asin(tubeHalf / (tubeHalf + kRim));
    for (int k = kTubes - 1; k >= 0; --k) {
        const vec2 centre(foot - tubeHalf, -half + tubeHalf * float(2 * k + 1));
        arc(centre, tubeHalf + kRim, k == kTubes - 1 ? 0.5f * kPi : scallop, k == 0 ? -0.5f * kPi : -scallop, 10);
    }
    constexpr float thin = 0.0008f;
    for (float side : {1.0f, -1.0f}) {
        const auto first = std::uint32_t(m.vertices.size());
        const vec3 up(0.0f, side, 0.0f);
        m.vertices.push_back({.position = side * thin * vec3(0, 1, 0),
                              .normal = up,
                              .uv = {0.5f, 0.5f},
                              .color = kLemonRim,
                              .tangent = {1, 0, 0, 1}});
        for (vec2 p : outline)
            m.vertices.push_back({.position = {p.x, side * thin, p.y},
                                  .normal = up,
                                  .uv = {0.5f, 0.5f},
                                  .color = kLemonRim,
                                  .tangent = {1, 0, 0, 1}});
        const auto count = std::uint32_t(outline.size());
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t a = first + 1 + i, b = first + 1 + (i + 1) % count;
            const vec3 pa = m.vertices[a].position, pb = m.vertices[b].position;
            const bool facing = glm::dot(glm::cross(pa, pb), up) > 0.0f;
            m.indices.insert(m.indices.end(), {first, facing ? a : b, facing ? b : a});
        }
    }
    // The rim's edge.
    const std::size_t count = outline.size();
    for (std::size_t i = 0; i < count; ++i) {
        const vec2 a = outline[i], b = outline[(i + 1) % count];
        const vec2 edge = b - a;
        if (glm::length(edge) < 1e-6f) continue;
        vec3 out = glm::normalize(vec3(edge.y, 0.0f, -edge.x));
        if (glm::dot(out, vec3(a.x + b.x, 0.0f, a.y + b.y)) < 0.0f) out = -out;
        const auto first = std::uint32_t(m.vertices.size());
        for (vec3 p : {vec3(a.x, -thin, a.y), vec3(b.x, -thin, b.y), vec3(b.x, thin, b.y), vec3(a.x, thin, a.y)})
            m.vertices.push_back(
                {.position = p, .normal = out, .uv = {0.5f, 0.5f}, .color = kLemonRim, .tangent = {0, 1, 0, 1}});
        const vec3 p0 = m.vertices[first].position, p1 = m.vertices[first + 1].position;
        const vec3 p2 = m.vertices[first + 2].position;
        const bool facing = glm::dot(glm::cross(p1 - p0, p2 - p0), out) > 0.0f;
        if (facing)
            m.indices.insert(m.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
        else
            m.indices.insert(m.indices.end(), {first, first + 2, first + 1, first, first + 3, first + 2});
    }
    return m;
}

// A donut ring about the y axis; uv runs round the ring (x) and round its tube from the outer equator over the top
// (y), as its print is painted.
MeshData ringMesh() {
    MeshData m;
    grid(m, 160, 72, vec4(1.0f), [&](float u, float v) {
        const float around = 2.0f * kPi * u, tube = 2.0f * kPi * v;
        const vec3 out(std::cos(around), 0.0f, -std::sin(around));
        const vec3 normal = std::cos(tube) * out + vec3(0.0f, std::sin(tube), 0.0f);
        return Point{kRingRadius * out + kRingTube * normal, normal};
    });
    return m;
}

// A 330 ml drink can, 66 mm across and 115 mm tall, about its middle: the stand ring and the dome under it, the wall,
// the neck, the rim and the recessed lid. Its lacquer is in the vertices' colour over bare aluminium: a body colour
// with a pale wave round it.
constexpr float kCanRadius = 0.033f, kCanHalf = 0.0575f;
MeshData canMesh() {
    constexpr std::array<vec2, 13> outline{{{0.0005f, -0.0475f},
                                            {0.020f, -0.0505f},
                                            {0.0235f, -0.0575f},
                                            {0.0255f, -0.0575f},
                                            {0.0305f, -0.0500f},
                                            {0.0330f, -0.0440f},
                                            {0.0330f, 0.0400f},
                                            {0.0318f, 0.0455f},
                                            {0.0272f, 0.0540f},
                                            {0.0272f, 0.0575f},
                                            {0.0256f, 0.0575f},
                                            {0.0250f, 0.0535f},
                                            {0.0005f, 0.0535f}}};
    // Each run of the outline is its own band of the mesh, with the normals of a turned part eased at the joints.
    const auto along = [&](float t) {
        const float at = std::clamp(t, 0.0f, 1.0f) * float(outline.size() - 1);
        const std::size_t i = std::min(std::size_t(at), outline.size() - 2);
        return glm::mix(outline[i], outline[i + 1], at - float(i));
    };
    constexpr vec3 aluminium(0.78f, 0.79f, 0.80f), body(0.80f, 0.24f, 0.015f), wave(0.86f, 0.80f, 0.66f);
    MeshData m;
    const int rows = int(outline.size() - 1) * 6;
    grid(m, 48, rows, vec4(1.0f), [&](float u, float v) {
        const float around = 2.0f * kPi * u, e = 0.25f / float(rows);
        const vec2 p = along(v), d = along(v + e) - along(v - e);
        const vec2 n = glm::normalize(vec2(-d.y, d.x)); // the outline runs up the outside: its left is outward
        const vec3 out(std::cos(around), 0.0f, -std::sin(around));
        return Point{p.x * out + vec3(0.0f, p.y, 0.0f), -n.x * out - vec3(0.0f, n.y, 0.0f)};
    });
    for (auto& v : m.vertices) {
        const float y = v.position.y, r = glm::length(vec2(v.position.x, v.position.z));
        vec3 colour = aluminium;
        if (r > 0.0325f && y > -0.0445f && y < 0.0405f) {
            const float around = std::atan2(v.position.z, v.position.x);
            const float band =
                std::abs(y - 0.004f - 0.011f * std::sin(2.0f * around) - 0.004f * std::sin(5.0f * around));
            colour = glm::mix(wave, body, glm::smoothstep(0.007f, 0.009f, band));
        }
        v.color = vec4(colour, 1.0f);
    }
    return m;
}

JPH::Vec3 jolt(vec3 v) { return {v.x, v.y, v.z}; }
template <class V>
vec3 toGlm(const V& v) {
    return {float(v.GetX()), float(v.GetY()), float(v.GetZ())};
}

// Whether a place lies in the pool, `margin` inside its walls.
bool inPool(vec2 xz, float margin) {
    const float side = kPoolHalfWidth - margin;
    if (xz.y >= kRoundEnd.y) return std::abs(xz.x) <= side && xz.y <= kPoolNorth - margin;
    return glm::length(xz - kRoundEnd) <= side;
}

// The place in the pool nearest to a place (itself in the pool).
vec2 nearestInPool(vec2 xz) {
    if (xz.y >= kRoundEnd.y) return {std::clamp(xz.x, -kPoolHalfWidth, kPoolHalfWidth), std::min(xz.y, kPoolNorth)};
    const vec2 out = xz - kRoundEnd;
    const float length = glm::length(out);
    return length <= kPoolHalfWidth ? xz : kRoundEnd + out * (kPoolHalfWidth / length);
}

// The pool's edge nearest to a place: how far inside it the place is (m; negative outside) and its outward normal.
struct Edge {
    float inside;
    vec2 out;
};
Edge poolEdge(vec2 xz) {
    if (xz.y < kRoundEnd.y) {
        const vec2 out = xz - kRoundEnd;
        const float length = glm::length(out);
        return {kPoolHalfWidth - length, length > 1e-4f ? out / length : vec2(0.0f, -1.0f)};
    }
    const float side = kPoolHalfWidth - std::abs(xz.x), north = kPoolNorth - xz.y;
    return side <= north ? Edge{side, {xz.x >= 0.0f ? 1.0f : -1.0f, 0.0f}} : Edge{north, {0.0f, 1.0f}};
}

// How far inside the pool's edge a place is (m; negative outside).
float insidePool(vec2 xz) {
    const float side =
        xz.y >= kRoundEnd.y ? kPoolHalfWidth - std::abs(xz.x) : kPoolHalfWidth - glm::length(xz - kRoundEnd);
    return std::min(side, kPoolNorth - xz.y);
}

} // namespace

void PoolFloats::addCourt() {
    JPH::BodyInterface& bodies = m_world->bodies();
    // Smooth tiles let a float slide along them; the deck's stone and what stands on it hold wet vinyl.
    constexpr float tiles = 0.2f, stone = 0.8f;
    const auto add = [&](const JPH::Shape* shape, vec3 centre, float yaw, float friction) {
        JPH::BodyCreationSettings settings(shape, JPH::RVec3(jolt(centre)),
                                           JPH::Quat::sRotation(JPH::Vec3::sAxisY(), yaw), JPH::EMotionType::Static,
                                           PhysicsLayers::kStatic);
        settings.mFriction = friction;
        bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
    };
    // A box from `low` to `high` corner, turned by a yaw about its middle.
    const auto block = [&](vec3 low, vec3 high, float friction = 0.8f, float yaw = 0.0f) {
        add(new JPH::BoxShape(jolt(0.5f * (high - low))), 0.5f * (low + high), yaw, friction);
    };
    // An upright cylinder on `base`.
    const auto post = [&](vec3 base, float radius, float height) {
        add(new JPH::CylinderShape(0.5f * height, radius), base + vec3(0.0f, 0.5f * height, 0.0f), 0.0f, stone);
    };
    // A box in a frame of a centre and a yaw, from `low` to `high` in it.
    const auto turned = [&](vec3 centre, float yaw, vec3 low, vec3 high) {
        const vec3 middle = glm::angleAxis(yaw, vec3(0, 1, 0)) * (0.5f * (low + high));
        add(new JPH::BoxShape(jolt(0.5f * (high - low))), centre + middle, yaw, stone);
    };

    // The pool's walls from its floor to the deck, and the deck round them: the lowest of the court's three levels
    // (the others and the steps to them are among the court's solids below). A float flies out over the coping only
    // when the wind lifts it.
    constexpr float wall = 0.25f, bottom = -2.0f;
    const float slab = -court::kSolidFoot;
    const court::Band& deck = court::kBands[1];
    const court::Flight& bay = court::kFlights[0];
    for (float s : {-1.0f, 1.0f}) {
        block({s > 0.0f ? kPoolHalfWidth : -kPoolHalfWidth - 2.0f * wall, bottom, kRoundEnd.y - 0.05f},
              {s > 0.0f ? kPoolHalfWidth + 2.0f * wall : -kPoolHalfWidth, 0.0f, kPoolNorth + 0.05f}, tiles);
        block({s > 0.0f ? kPoolHalfWidth + 2.0f * wall : deck.low.x, -slab, deck.low.y},
              {s > 0.0f ? deck.high.x : -kPoolHalfWidth - 2.0f * wall, deck.floor, deck.high.y}, stone);
    }
    block({-kPoolHalfWidth - 2.0f * wall, bottom, kPoolNorth}, {kPoolHalfWidth + 2.0f * wall, 0.0f, kPoolNorth + 0.5f},
          tiles);
    block({-kPoolHalfWidth - 2.0f * wall, -slab, kPoolNorth + 0.5f},
          {kPoolHalfWidth + 2.0f * wall, deck.floor, deck.high.y}, stone);
    constexpr int pieces = 40;
    const float halfPiece = kPoolHalfWidth * std::tan(0.5f * kPi / pieces) + 0.03f;
    constexpr float outer = kPoolHalfWidth + 2.0f * wall + 4.0f;
    const float halfDeck = outer * std::tan(0.5f * kPi / pieces) * 1.1f;
    for (int i = 0; i < pieces; ++i) {
        const float a = -kPi * (float(i) + 0.5f) / pieces;
        const vec2 radial(std::cos(a), std::sin(a));
        const vec2 at = kRoundEnd + (kPoolHalfWidth + wall) * radial;
        add(new JPH::BoxShape({wall, 0.5f * (0.0f - bottom), halfPiece}), {at.x, 0.5f * bottom, at.y}, -a, tiles);
        const float from = kPoolHalfWidth + 2.0f * wall;
        const vec2 around = kRoundEnd + 0.5f * (from + outer) * radial;
        add(new JPH::BoxShape({0.5f * (outer - from), 0.5f * slab, halfDeck}), {around.x, -0.5f * slab, around.y}, -a,
            stone);
    }
    // The deck in the bay south of the round end, as far as the foot of its curved steps.
    block({-kPoolHalfWidth - 2.0f * wall, -slab, bay.centre.y - bay.radius - 0.1f},
          {kPoolHalfWidth + 2.0f * wall, deck.floor, kRoundEnd.y - kPoolHalfWidth - 2.0f * wall});
    // The ladders' wet steel rails, as smooth as the tiles.
    for (const PoolLadder& l : kPoolLadders) {
        const float x = l.side * (kPoolHalfWidth - 0.19f);
        block({x - 0.19f, bottom, l.z - 0.34f}, {x + 0.19f, 0.9f, l.z + 0.34f}, tiles);
    }

    // The court's own solids: the raised floors of the bar terrace and the north terrace, the treads of the flights
    // between the levels, the planters, the piers and the posts, the hedges and what stands on the terraces.
    for (const court::Solid& solid : court::solids()) {
        // A thin solid's edges are rounded by less than Jolt's default.
        const float thin = std::min({solid.half.x, solid.half.y, solid.half.z});
        const float rounding = std::min(JPH::cDefaultConvexRadius, 0.5f * thin);
        if (solid.shape == court::Solid::Shape::Cylinder)
            add(new JPH::CylinderShape(solid.half.y, solid.half.x, rounding), solid.centre, 0.0f, solid.friction);
        else
            add(new JPH::BoxShape(jolt(solid.half), rounding), solid.centre, solid.yaw, solid.friction);
    }

    // Past the court's walls the gardens' palms and trees, rising from 2.25 m below, catch what the wind brings: an
    // invisible fence along the outline, since their plants are not in the physics. A box outside each wall, from
    // the garden's soil to kFenceHeight over the floor behind the wall; at a corner that points outward the two
    // boxes are a width longer and close the corner.
    const auto& outline = court::kOutline;
    const std::size_t corners = outline.size();
    const auto convex = [&](std::size_t i) {
        const vec2 before = outline[i] - outline[(i + corners - 1) % corners];
        const vec2 after = outline[(i + 1) % corners] - outline[i];
        return before.x * after.y - before.y * after.x > 0.0f; // a left turn of an outline that runs counter-clockwise
    };
    for (std::size_t i = 0; i < corners; ++i) {
        const std::size_t next = (i + 1) % corners;
        const vec2 a = outline[i], b = outline[next];
        const vec2 along = glm::normalize(b - a), outward(along.y, -along.x);
        const float from = convex(i) ? -kFenceWidth : 0.0f,
                    to = glm::distance(a, b) + (convex(next) ? kFenceWidth : 0.0f);
        const float low = court::kGarden - 0.05f;
        const float high = court::floorAt(0.5f * (a + b) - 0.3f * outward) + kFenceHeight;
        const vec2 middle = a + along * (0.5f * (from + to)) + outward * (0.5f * kFenceWidth);
        // A box's own x lies along the wall when it is turned by the wall's angle about -y.
        add(new JPH::BoxShape({0.5f * (to - from), 0.5f * (high - low), 0.5f * kFenceWidth}),
            {middle.x, 0.5f * (low + high), middle.y}, -std::atan2(along.y, along.x), stone);
    }

    // The planting beds with their shrubs, the palms where they stand, the cabana, the bar's rear wall.
    for (const GardenBed& bed : kGardenBeds)
        block({bed.low.x, deck.floor, bed.low.y}, {bed.high.x, deck.floor + 0.75f, bed.high.y});
    for (std::size_t i = 0; i < kPalmWells.size(); ++i) {
        // A well's kerb, the shrubs at the palm's foot and its trunk; in a planter the planter's wall is the kerb.
        const PalmStand stand = palmStand(i);
        if (stand.kerb) post(stand.foot, kPalmWellRadius, kPalmWellKerb);
        post(stand.foot, 0.95f, 0.75f);
        post(stand.foot, 0.16f, 7.0f);
    }
    for (float x : {kCabanaLow.x, kCabanaHigh.x})
        for (float z : {kCabanaLow.y, kCabanaHigh.y}) post({x, deck.floor, z}, 0.1f, 2.7f);
    block({kCabanaLow.x - 0.1f, 2.48f, kCabanaLow.y - 0.28f}, {kCabanaHigh.x + 0.1f, 3.1f, kCabanaHigh.y + 0.28f});
    block({kBarWest, court::kTerrace, kBarBack}, {kBarEast, 3.65f, kBarBack + 0.5f});

    // The loungers in pairs with their side tables, the parasols' poles and their canopies, the daybeds: each on the
    // floor that its place names.
    for (const LoungerGroup& g : kLoungerGroups) {
        // Each chaise as a block and the side table between them, its top a disc on a stem.
        for (float side : {-1.0f, 1.0f})
            turned(g.center, g.yaw, {side * 0.8f - 0.42f, 0.0f, -0.94f}, {side * 0.8f + 0.42f, 0.45f, 1.04f});
        const vec3 table = g.center + glm::angleAxis(g.yaw, vec3(0, 1, 0)) * vec3(0.02f, 0.0f, 0.38f);
        post(table, 0.15f, 0.41f);
        post(table + vec3(0.0f, 0.41f, 0.0f), 0.274f, 0.039f);
        const vec3 pole = g.center + glm::angleAxis(g.yaw, vec3(0, 1, 0)) * vec3(0.0f, 0.0f, -0.66f);
        post(pole, 0.04f, kParasolCrown);
        if (g.folded)
            post(pole + vec3(0.0f, 1.1f, 0.0f), 0.22f, kParasolCrown - 1.1f);
        else
            post(pole + vec3(0.0f, kParasolCrown - 0.5f, 0.0f), g.radius, 0.45f);
    }
    for (const DaybedPlace& d : kDaybeds) turned(d.centre, d.angle, {-1.0f, 0.0f, -0.78f}, {1.0f, 0.45f, 0.78f});
    m_courtBodies = static_cast<int>(m_world->system().GetNumBodies());
    // Some hundred static bodies: their tree is built once, for the whole of them.
    m_world->optimizeBroadPhase();
}

Result<void> PoolFloats::create(Scene& scene, Renderer& renderer, JobSystem& jobs) {
    m_world = std::make_unique<PhysicsWorld>(&jobs);
    JPH::BodyInterface& bodies = m_world->bodies();
    addCourt();

    // Glossy vinyl, coloured through: sharp reflections over saturated colour, and the light that comes in through
    // the shell glows in it (shaders/vinyl.hlsl). The rain beads on it rather than soaking it (a little wetness: a
    // film, no darkening), and no snow stays on what floats and moves.
    auto surface = renderer.addSurface({.vertexShader = shaders::squall_vinyl.find("surface_vs"),
                                        .fragmentShader = shaders::squall_vinyl.find("surface_fs"),
                                        .basicFragmentShader = shaders::squall_vinyl.find("surface_basic_fs"),
                                        .transmittanceShader = shaders::squall_vinyl.find("surface_transmittance_fs"),
                                        .gbufferShader = shaders::squall_vinyl.find("surface_gbuffer_fs"),
                                        .name = "Glossy vinyl"});
    if (!surface) return Error{surface.error()};
    // The mattress's thin vinyl lets the light through, blended over what lies behind it (the water, the deck), and
    // its shadow is tinted (its colour's alpha: kLemon).
    const MaterialId lemon = scene.addMaterial({.surface = *surface,
                                                .roughness = 0.05f,
                                                .blend = BlendMode::AlphaBlend,
                                                .name = "Air mattress vinyl",
                                                .wetness = 0.2f,
                                                .snow = 0.0f});
    // The donut's print, painted in metres on the ring at about 1.5 mm a texel (in about 32 ms on the M4 Pro).
    const DonutPrint print = paintDonut(2048, 512, kRingRadius, kRingTube);
    auto printId = scene.addTexture({std::uint32_t(print.width), std::uint32_t(print.height),
                                     std::as_bytes(std::span(print.pixels)), true, true, "Donut ring print"});
    if (!printId) return Error{printId.error()};
    const MaterialId donut = scene.addMaterial({.surface = *surface,
                                                .roughness = 0.08f,
                                                .textures = {*printId},
                                                .name = "Donut ring vinyl",
                                                .wetness = 0.2f,
                                                .snow = 0.0f});
    const MeshData mattress = mattressMesh(), ring = ringMesh();
    auto mattressId = scene.addMesh(mattress.desc("Air mattress"));
    if (!mattressId) return Error{mattressId.error()};
    auto ringId = scene.addMesh(ring.desc("Donut swim ring"));
    if (!ringId) return Error{ringId.error()};

    // Light inflatables float high: the factor puts about a tenth of the mattress's slab and a twentieth of the ring's
    // cylinder under water, the depth their round tubes sink to. The water's drag acts on their whole bounding box,
    // so its factors are what leave them about a twentieth of the wind's speed.
    struct Kind {
        JPH::ShapeRefC shape;
        MeshId mesh;
        MaterialId material;
        float mass;
        float halfHeight;
        Buoyancy::BodyDesc water;
        float windArea;
        float area;
        vec2 halfExtent;
        float suction;
        float skin;
        vec3 start;
        float yaw;
    };
    // The mattress's body: the slab of its tubes, and over it the middle of its pillow (on the deck upside down it lies
    // on its pillow, which does not sink into the stone).
    JPH::StaticCompoundShapeSettings mattressBody;
    mattressBody.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), new JPH::BoxShape(jolt(kMattressHalf)));
    mattressBody.AddShape(JPH::Vec3(-0.5f * kMattressLength + 0.5f * kPillowWidth, 0.065f, 0.0f),
                          JPH::Quat::sIdentity(), new JPH::BoxShape(JPH::Vec3(0.1f, 0.02f, 0.28f)));
    const JPH::ShapeSettings::ShapeResult mattressShape = mattressBody.Create();
    if (mattressShape.HasError()) return Error{std::string("air mattress body: ") + mattressShape.GetError().c_str()};
    // The ridges of their tubes catch the air along their faces, the ring's round tube more than the mattress's flat
    // ones (a coefficient of the wind's pressure, as on a ribbed plate).
    const std::array<Kind, 2> kinds{{
        {mattressShape.Get(),
         *mattressId,
         lemon,
         1.4f,
         kMattressHalf.y,
         {.linearDrag = 0.8f, .angularDrag = 0.4f, .buoyancy = 10.0f, .footprint = 0.45f},
         0.3f,
         (kMattressLength + 2.0f * kRim) * (kMattressWidth + 2.0f * kRim),
         {kMattressHalf.x, kMattressHalf.z},
         0.3f,
         0.3f,
         {-1.6f, 0.0f, 4.8f},
         0.55f},
        {new JPH::CylinderShape(kRingTube, kRingRadius + kRingTube),
         *ringId,
         donut,
         0.5f,
         kRingTube,
         {.linearDrag = 0.35f, .angularDrag = 0.3f, .buoyancy = 20.0f, .footprint = 0.25f},
         0.2f,
         kPi*((kRingRadius + kRingTube) * (kRingRadius + kRingTube) -
              (kRingRadius - kRingTube) * (kRingRadius - kRingTube)),
         vec2(kRingRadius + kRingTube),
         0.35f,
         0.45f,
         {2.3f, 0.0f, -1.4f},
         0.0f},
    }};
    for (std::size_t i = 0; i < kinds.size(); ++i) {
        const Kind& kind = kinds[i];
        Float& f = m_floats[i];
        f.start = kind.start;
        f.startYaw = kind.yaw;
        f.halfHeight = kind.halfHeight;
        f.rest = kind.halfHeight * (1.0f - 2.0f / kind.water.buoyancy);
        // The water holds a float as a spring of the buoyancy over its height: its bobbing and tilting swing about
        // sqrt(buoyancy * g / height) radians a second (about 28 for both, 4.5 times a second).
        f.settle = 2.0f * kSettleRatio * std::sqrt(kind.water.buoyancy * kGravity / (2.0f * kind.halfHeight));
        f.area = kind.area;
        f.halfExtent = kind.halfExtent;
        f.suction = kind.suction;
        f.skin = kind.skin;
        JPH::BodyCreationSettings settings(kind.shape, JPH::RVec3(jolt(kind.start)),
                                           JPH::Quat::sRotation(JPH::Vec3::sAxisY(), kind.yaw),
                                           JPH::EMotionType::Dynamic, PhysicsLayers::kMoving);
        settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        settings.mMassPropertiesOverride.mMass = kind.mass;
        // The water's drag is quadratic and leaves a slow bobbing for long: some damping calms it.
        settings.mLinearDamping = 0.2f;
        settings.mAngularDamping = 0.5f;
        // Wet vinyl slips: on the tiles of the walls and the coping it does not hold a float that leans on them.
        settings.mFriction = 0.3f;
        settings.mRestitution = 0.1f;
        settings.mAllowSleeping = false;
        f.body = bodies.CreateAndAddBody(settings, JPH::EActivation::Activate);
        m_buoyancy.add(f.body, kind.water);
        m_drag.add(f.body, kind.windArea, 1.0f);
        f.instance = scene.addInstance({.mesh = kind.mesh, .material = kind.material});
        reset(f);
    }

    // The can, a sip left in it (45 g), on the side table of the chaises south of the pool's round end. The wind takes
    // it by its side (66 by 115 mm); it floats, if it gets into the pool.
    const LoungerGroup& group = kLoungerGroups[4];
    m_can.start = group.center + glm::angleAxis(group.yaw, vec3(0, 1, 0)) * vec3(0.10f, 0.0f, 0.33f) +
                  vec3(0.0f, 0.449f + kCanHalf, 0.0f);
    m_can.startYaw = 1.3f;
    m_can.halfHeight = kCanHalf;
    {
        JPH::BodyCreationSettings settings(new JPH::CylinderShape(kCanHalf, kCanRadius, 0.004f),
                                           JPH::RVec3(jolt(m_can.start)),
                                           JPH::Quat::sRotation(JPH::Vec3::sAxisY(), m_can.startYaw),
                                           JPH::EMotionType::Dynamic, PhysicsLayers::kMoving);
        settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        settings.mMassPropertiesOverride.mMass = 0.045f;
        settings.mLinearDamping = 0.05f;
        settings.mAngularDamping = 0.25f;
        settings.mFriction = 0.45f;
        settings.mRestitution = 0.25f;
        settings.mAllowSleeping = false;
        settings.mMotionQuality = JPH::EMotionQuality::LinearCast;
        m_can.body = bodies.CreateAndAddBody(settings, JPH::EActivation::Activate);
        m_buoyancy.add(m_can.body, {.linearDrag = 0.6f, .angularDrag = 0.3f, .buoyancy = 6.0f});
        m_drag.add(m_can.body, 4.0f * kCanRadius * kCanHalf, 1.0f);
        const MeshData can = canMesh();
        auto canId = scene.addMesh(can.desc("Drink can"));
        if (!canId) return Error{canId.error()};
        const MaterialId lacquered = scene.addMaterial(
            {.roughness = 0.24f, .metallic = 1.0f, .name = "Lacquered aluminium", .wetness = 0.2f, .snow = 0.0f});
        m_can.instance = scene.addInstance({.mesh = *canId, .material = lacquered});
        reset(m_can);
    }
    draw(scene, 1.0f);
    return {};
}

void PoolFloats::setWater(const water::WaterDesc& water) {
    m_water = water;
    // The long waves, for what floats: the renderer's first cascade (each mode is drawn by its wave numbers, so the
    // same waves) with 32 modes a side, every wave longer than about a metre and a quarter, the slosh among them. A
    // float rides those; the shorter chop runs under it and laps at its tubes (taking it too, a few points of the
    // float made it tilt and shiver with every ripple).
    m_waves = water::Waves(water, {.cascades = 1, .resolution = 32});
    m_surface = {};
    if (!m_world) return;
    for (Float& f : m_floats) {
        const vec3 p = toGlm(m_world->bodies().GetPosition(f.body));
        if (!inPool({p.x, p.z}, 0.0f)) reset(f);
    }
    // Someone stands the can up again.
    if (canAdrift() > 0.02f) reset(m_can);
}

float PoolFloats::waterHeight(vec2 xz) const {
    return m_water.level + (m_surface.empty() ? 0.0f : m_surface.height(xz));
}

float PoolFloats::supportAt(vec2 xz) const { return inPool(xz, 0.0f) ? waterHeight(xz) : court::floorAt(xz); }

bool PoolFloats::lost(vec3 p) const {
    return !court::inside({p.x, p.z}, -kLostOutside) || p.y < court::kGarden - kLostUnder || p.y > 40.0f;
}

const PoolFloats::Float& PoolFloats::thing(int which) const {
    return which == 2 ? m_can : m_floats[static_cast<std::size_t>(std::clamp(which, 0, 1))];
}

vec3 PoolFloats::position(int which) const {
    if (!m_world || thing(which).body.IsInvalid()) return vec3(0.0f);
    return toGlm(m_world->bodies().GetPosition(thing(which).body));
}

float PoolFloats::clearance(int which) const {
    if (!m_world || thing(which).body.IsInvalid()) return 0.0f;
    const JPH::BodyInterface& bodies = m_world->bodies();
    const vec3 p = toGlm(bodies.GetPosition(thing(which).body));
    return float(bodies.GetTransformedShape(thing(which).body).GetWorldSpaceBounds().mMin.GetY()) -
           supportAt({p.x, p.z});
}

float PoolFloats::speed(int which) const {
    if (!m_world || thing(which).body.IsInvalid()) return 0.0f;
    return m_world->bodies().GetLinearVelocity(thing(which).body).Length();
}

int PoolFloats::bodiesAt(vec3 point) const {
    if (!m_world) return 0;
    JPH::AllHitCollisionCollector<JPH::CollidePointCollector> hits;
    m_world->system().GetNarrowPhaseQuery().CollidePoint(JPH::RVec3(point.x, point.y, point.z), hits);
    return static_cast<int>(hits.mHits.size());
}

void PoolFloats::reset(Float& f) {
    const vec3 at = &f == &m_can ? f.start : vec3(f.start.x, waterHeight({f.start.x, f.start.z}) + f.rest, f.start.z);
    JPH::BodyInterface& bodies = m_world->bodies();
    bodies.SetPositionAndRotation(f.body, JPH::RVec3(jolt(at)), JPH::Quat::sRotation(JPH::Vec3::sAxisY(), f.startYaw),
                                  JPH::EActivation::Activate);
    bodies.SetLinearAndAngularVelocity(f.body, JPH::Vec3::sZero(), JPH::Vec3::sZero());
    f.water = waterHeight({at.x, at.z});
    f.wet = true;
    read(f, true);
}

void PoolFloats::read(Float& f, bool teleport) {
    const JPH::BodyInterface& bodies = m_world->bodies();
    const JPH::Quat q = bodies.GetRotation(f.body);
    f.from = f.to;
    f.turnedFrom = f.turnedTo;
    f.to = toGlm(bodies.GetPosition(f.body));
    f.turnedTo = glm::quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ());
    if (teleport) {
        f.from = f.to;
        f.turnedFrom = f.turnedTo;
    }
    f.teleport = f.teleport || teleport;
}

void PoolFloats::draw(Scene& scene, float alpha) {
    for (Float* each : {&m_floats[0], &m_floats[1], &m_can}) {
        Float& f = *each;
        if (!f.instance) continue;
        const float t = std::clamp(alpha, 0.0f, 1.0f);
        const glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::mix(f.from, f.to, t)) *
                                glm::mat4_cast(glm::slerp(f.turnedFrom, f.turnedTo, t));
        scene.setTransform(f.instance, model, f.teleport);
        f.teleport = false;
    }
}

void PoolFloats::update(const weather::Weather& weather, float dt) {
    if (!m_world) return;
    m_surface.evaluate(m_waves, weather.time(), 1, 32);
    // The pool's water, its surface by the pool that of the nearest water: under the deck it is under solid stone
    // and touches nothing, and the buoyancy, which reads the water around a float up to its footprint from its
    // middle, finds no cliff at the edge (a float against the wall that found no water on one side sank, and one on
    // the coping met a steep wall of water). Farther from the pool it falls away under the court and the garden
    // (kWaterReach): what the wind carries off the court falls, it does not float in the air.
    const auto water = [&](vec3 p) {
        const vec2 place(p.x, p.z), xz = nearestInPool(place);
        const float beyond = std::max(glm::distance(place, xz) - kWaterReach, 0.0f);
        return Buoyancy::Water{.height = waterHeight(xz) - std::min(kWaterFall * beyond * beyond, 50.0f),
                               .normal = m_surface.normal(xz)};
    };
    const auto wind = [&](vec3 p) {
        // Half a metre over the floor it lies on, on a terrace as on the deck.
        const float ground = std::max(court::floorAt({p.x, p.z}), court::kDeck);
        vec3 w = weather.windAt({p.x, std::max(p.y - ground, kWindHeight), p.z});
        w.y *= kWindRise;
        const Edge edge = poolEdge({p.x, p.z});
        if (edge.inside > -0.1f && edge.inside < kStepReach && p.y < kStepTop) {
            const float toward = std::max(glm::dot(vec2(w.x, w.z), edge.out), 0.0f);
            const float near = 1.0f - std::max(edge.inside, 0.0f) / kStepReach;
            w.y += kStepSlope * toward * near * std::min(1.0f, (kStepTop - p.y) / kStepTop);
        }
        return w;
    };
    // What a float lies on, or would: the water in the pool, the court's floor elsewhere (past its walls the
    // garden's soil).
    const auto support = [&](vec2 xz) { return supportAt(xz); };
    JPH::BodyInterface& bodies = m_world->bodies();
    // How fast the water under each float rises or falls this step: it damps the float's bobbing toward that.
    std::array<float, 2> rise{};
    for (std::size_t i = 0; i < m_floats.size(); ++i) {
        Float& f = m_floats[i];
        const JPH::RVec3 p = bodies.GetPosition(f.body);
        const float now = waterHeight({float(p.GetX()), float(p.GetZ())});
        rise[i] = dt > 0.0f ? (now - f.water) / dt : 0.0f;
        f.water = now;
    }
    const int steps = std::max(1, int(std::lround(dt / kTick)));
    const float step = dt / float(steps);
    for (int s = 0; s < steps; ++s) {
        m_buoyancy.apply(*m_world, water, step, kWaterDensity);
        m_drag.apply(*m_world, wind);
        for (std::size_t i = 0; i < m_floats.size(); ++i) {
            const Float& f = m_floats[i];
            // The wind on it as on a flat plate: the air pressing on the face it meets, at an angle, and near the
            // water or the deck the air passing over its bulge, which draws it up. Strong gusts lift it so; once its
            // upwind edge rises, the air gets under it.
            const vec3 centre = toGlm(bodies.GetCenterOfMassPosition(f.body));
            const JPH::Quat turn = bodies.GetRotation(f.body);
            const vec3 n = toGlm(turn * JPH::Vec3::sAxisY());
            const vec3 flow = wind(centre) - toGlm(bodies.GetLinearVelocity(f.body));
            const float speed = glm::length(flow);
            if (speed > 0.05f) {
                const vec3 d = flow / speed;
                const float pressure = 0.5f * kAirDensity * speed * speed;
                const float onto = std::clamp(glm::dot(d, n), -1.0f, 1.0f); // the sine of the angle it meets it at
                // A flat plate's: 2 pi times that at a small angle, at most about 1.2 when it meets it broadside.
                const float normal = std::clamp(2.0f * kPi * onto, -1.2f, 1.2f);
                const float clearance = centre.y - f.halfHeight - support({centre.x, centre.z});
                const float near = std::clamp(1.0f - clearance / kGroundEffect, 0.0f, 1.0f);
                const vec3 top = n.y >= 0.0f ? n : -n;
                // Along its face the air drags at its tubes' ridges and folds.
                const vec3 force =
                    pressure * f.area *
                    (normal * n + f.suction * near * (1.0f - onto * onto) * top + f.skin * (d - onto * n));
                // Where it acts: a quarter of the float's length upwind of its middle when the air meets it at a small
                // angle (so a lifted upwind edge rises on), its middle when broadside.
                vec3 at = centre;
                vec3 along = d - onto * n;
                const float length = glm::length(along);
                if (length > 1e-4f) {
                    along /= length;
                    const float reach = std::abs(glm::dot(along, toGlm(turn * JPH::Vec3::sAxisX()))) * f.halfExtent.x +
                                        std::abs(glm::dot(along, toGlm(turn * JPH::Vec3::sAxisZ()))) * f.halfExtent.y;
                    at -= along * (0.5f * reach * (1.0f - std::abs(onto)));
                }
                // By the pool's edge the air under the deck's level is in the lee of the wall, turning up it: on a
                // float that leans on the coping or stands against it, the wind presses on the part of it over the
                // deck (so it tips over onto the deck, as the vinyl would sag over the edge).
                const Edge edge = poolEdge({centre.x, centre.z});
                if (std::abs(edge.inside) < kStepReach && glm::dot(vec2(d.x, d.z), edge.out) > 0.0f) {
                    vec3 climb = vec3(0.0f, 1.0f, 0.0f) - n * n.y; // up along its face
                    const float slope = glm::length(climb);
                    if (slope > 0.2f) {
                        climb /= slope;
                        const float reachUp =
                            std::abs(glm::dot(climb, toGlm(turn * JPH::Vec3::sAxisX()))) * f.halfExtent.x +
                            std::abs(glm::dot(climb, toGlm(turn * JPH::Vec3::sAxisZ()))) * f.halfExtent.y;
                        const float over = std::clamp(-centre.y / slope, -reachUp, reachUp);
                        at = centre + climb * (0.5f * (over + reachUp));
                    }
                }
                bodies.AddForce(f.body, jolt(force), JPH::RVec3(jolt(at)));
            }
            // The water damps a float's bobbing (against its own rise and fall) and its tilting near critically,
            // which Jolt's buoyancy, whose drag is quadratic, leaves ringing at the spring's 4.5 swings a second. That
            // is for a float lying in the water: one whose middle is over the coping, with only an end in the pool, or
            // that the wind has tipped up turns freely. Out of the water the air slows its tumbling.
            const float inside = std::clamp(insidePool({centre.x, centre.z}) / kDampedInside, 0.0f, 1.0f);
            const float level = std::clamp((std::abs(n.y) - kTipped) / (kLevel - kTipped), 0.0f, 1.0f);
            const float wet = std::clamp(m_buoyancy.submerged(f.body) * 8.0f, 0.0f, 1.0f) * inside * level;
            JPH::Vec3 v = bodies.GetLinearVelocity(f.body);
            JPH::Vec3 spin = bodies.GetAngularVelocity(f.body);
            if (wet > 0.0f) {
                const float keep = 1.0f - wet * (1.0f - std::exp(-f.settle * step));
                v.SetY(rise[i] + (v.GetY() - rise[i]) * keep);
                spin = JPH::Vec3(spin.GetX() * keep, spin.GetY(), spin.GetZ() * keep);
            } else {
                spin *= std::exp(-kAirSpin * step);
            }
            bodies.SetLinearAndAngularVelocity(f.body, v, spin);
        }
        m_world->step(step);
    }
    {
        // The can goes back on its table when it has left the court: past the outline or under the garden.
        if (lost(toGlm(bodies.GetPosition(m_can.body))))
            reset(m_can);
        else
            read(m_can, false);
    }
    for (Float& f : m_floats) {
        const vec3 p = toGlm(bodies.GetPosition(f.body));
        // Torn out of the water: a float that was in it, its lowest point now a third of a metre over what is under
        // it, the water or the deck (a ring that stands on its edge on the deck is not).
        const float bottom = float(bodies.GetTransformedShape(f.body).GetWorldSpaceBounds().mMin.GetY());
        if (m_buoyancy.submerged(f.body) > 0.0f)
            f.wet = true;
        else if (f.wet && bottom - support({p.x, p.z}) > 0.33f) {
            f.wet = false;
            ++m_flights;
        }
        // A float that got past the court's outline or under the garden goes back to where it was put in.
        if (lost(p))
            reset(f);
        else
            read(f, false);
    }
}

float PoolFloats::mattressDrift() const {
    if (!m_world) return 0.0f;
    const vec3 p = toGlm(m_world->bodies().GetPosition(m_floats[0].body));
    return glm::length(vec2(p.x, p.z) - vec2(m_floats[0].start.x, m_floats[0].start.z));
}

float PoolFloats::canAdrift() const {
    if (!m_world || m_can.body.IsInvalid()) return 0.0f;
    return glm::distance(toGlm(m_world->bodies().GetPosition(m_can.body)), m_can.start);
}

int PoolFloats::afloat() const {
    if (!m_world) return 0;
    int count = 0;
    for (const Float& f : m_floats) {
        const vec3 p = toGlm(m_world->bodies().GetPosition(f.body));
        if (inPool({p.x, p.z}, 0.0f) && std::abs(p.y - waterHeight({p.x, p.z}) - f.rest) < 0.1f) ++count;
    }
    return count;
}

} // namespace squall
