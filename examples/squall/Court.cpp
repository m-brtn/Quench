#include "Court.h"

#include "BarFit.h"
#include "CourtProps.h"
#include "TerraceSets.h"

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>

namespace squall::court {
namespace {

using glm::vec2;
using glm::vec3;

constexpr float kPi = std::numbers::pi_v<float>;
// The outline can be moved inward or outward this far and stay one polygon of the same corners (its shortest wall
// between two outward corners is 12.4 m long; no wall lies between two inward corners).
constexpr float kLargestInset = 3.0f;

// The outline moved inward by `inset` (outward by a negative one): each corner goes to where its two walls' lines
// meet after the move.
std::array<vec2, kOutline.size()> insetOutline(float inset) {
    const float d = std::clamp(inset, -kLargestInset, kLargestInset);
    std::array<vec2, kOutline.size()> moved{};
    const std::size_t n = kOutline.size();
    for (std::size_t i = 0; i < n; ++i) {
        const vec2 before = glm::normalize(kOutline[i] - kOutline[(i + n - 1) % n]);
        const vec2 after = glm::normalize(kOutline[(i + 1) % n] - kOutline[i]);
        // Counter-clockwise: the inside is on the left of each wall.
        const vec2 in0(-before.y, before.x), in1(-after.y, after.x);
        moved[i] = kOutline[i] + d * (in0 + in1) / (1.0f + glm::dot(in0, in1));
    }
    return moved;
}

// Whether a point lies inside a polygon or within a tenth of a millimetre of its edge (a place moved onto the edge
// stays inside in spite of a float's rounding).
bool within(const std::array<vec2, kOutline.size()>& polygon, vec2 p) {
    const std::size_t n = polygon.size();
    bool inside = false;
    for (std::size_t i = 0; i < n; ++i) {
        const vec2 a = polygon[i], b = polygon[(i + 1) % n], edge = b - a;
        const float along = std::clamp(glm::dot(p - a, edge) / glm::dot(edge, edge), 0.0f, 1.0f);
        if (glm::distance(p, a + along * edge) <= 0.0001f) return true;
        // A ray toward +x crosses this edge.
        if ((a.y > p.y) != (b.y > p.y) && p.x < a.x + (p.y - a.y) / (b.y - a.y) * (b.x - a.x)) inside = !inside;
    }
    return inside;
}

} // namespace

float floorAt(vec2 xz) { return squallFloor(xz); }

bool inside(vec2 xz, float inset) {
    // Without an inset the floor's own rule decides, so that the two agree on the outline's line too.
    if (inset == 0.0f) return squallFloor(xz) != kGarden;
    return within(insetOutline(inset), xz);
}

vec2 clampEye(vec2 xz, float inset) {
    const auto polygon = insetOutline(inset);
    if (within(polygon, xz)) return xz;
    vec2 nearest = polygon[0];
    float least = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const vec2 a = polygon[i], edge = polygon[(i + 1) % polygon.size()] - a;
        const vec2 q = a + std::clamp(glm::dot(xz - a, edge) / glm::dot(edge, edge), 0.0f, 1.0f) * edge;
        if (const float d = glm::distance(xz, q); d < least) {
            least = d;
            nearest = q;
        }
    }
    return nearest;
}

Solid box(Solid::Kind kind, vec3 low, vec3 high, float friction) {
    return {Solid::Shape::Box, kind, 0.5f * (low + high), 0.5f * (high - low), 0.0f, friction};
}

Solid turnedBox(Solid::Kind kind, vec3 origin, float yaw, vec3 low, vec3 high, float friction) {
    const vec3 middle = glm::angleAxis(yaw, vec3(0, 1, 0)) * (0.5f * (low + high));
    return {Solid::Shape::Box, kind, origin + middle, 0.5f * (high - low), yaw, friction};
}

Solid post(Solid::Kind kind, vec3 base, float radius, float height, float friction) {
    return {Solid::Shape::Cylinder,          kind, base + vec3(0.0f, 0.5f * height, 0.0f),
            {radius, 0.5f * height, radius}, 0.0f, friction};
}

std::vector<Solid> solids() {
    using Kind = Solid::Kind;
    std::vector<Solid> all;
    const auto slab = [&](Kind kind, vec2 low, vec2 high, float top) {
        all.push_back(box(kind, {low.x, kSolidFoot, low.y}, {high.x, top, high.y}));
    };

    // The raised floors. The terrace: west and east of the bay and of the planters beside it, behind the heads of
    // F2 and F3, and south of the bay; the bay's curved edge is F1's last ring below. The north terrace: beside
    // and behind F6.
    const Band& terrace = kBands[0];
    const Band& north = kBands[2];
    const Flight& bay = kFlights[0];
    for (const Flight& flight : kFlights) {
        if (flight.curved) continue;
        const Band& band = flight.upper == kTerrace ? terrace : north;
        const float depth = flight.riser(flight.risers - 1); // from the edge line to the last riser
        const float edge = flight.a.y, head = edge + flight.into.y * depth;
        const float far = flight.into.y < 0 ? band.low.y : band.high.y;
        slab(Kind::Floor, {flight.a.x, std::min(head, far)}, {flight.b.x, std::max(head, far)}, flight.upper);
        // Its treads, each a block from the foot up to the tread, as wide as the flight.
        for (int k = 0; k + 1 < flight.risers; ++k) {
            const float z0 = edge + flight.into.y * flight.riser(k), z1 = edge + flight.into.y * flight.riser(k + 1);
            slab(Kind::Step, {flight.a.x, std::min(z0, z1)}, {flight.b.x, std::max(z0, z1)}, flight.tread(k));
        }
    }
    const float bayWest = bay.centre.x - bay.halfWidth, bayEast = bay.centre.x + bay.halfWidth;
    slab(Kind::Floor, terrace.low, {kFlights[1].a.x, terrace.high.y}, kTerrace);
    slab(Kind::Floor, {kFlights[1].b.x, terrace.low.y}, {bayWest, terrace.high.y}, kTerrace);
    slab(Kind::Floor, {bayEast, terrace.low.y}, {kFlights[2].a.x, terrace.high.y}, kTerrace);
    slab(Kind::Floor, {kFlights[2].b.x, terrace.low.y}, terrace.high, kTerrace);
    const float bayRim = bay.radius + bay.riser(bay.risers - 1); // the last riser's radius
    slab(Kind::Floor, {bayWest, terrace.low.y}, {bayEast, bay.centre.y - bayRim}, kTerrace);
    slab(Kind::Floor, north.low, {kFlights[3].a.x, north.high.y}, kNorth);
    slab(Kind::Floor, {kFlights[3].b.x, north.low.y}, north.high, kNorth);

    // F1's rings as straight pieces of 6 degrees: its two treads, and the terrace's edge behind its last riser,
    // deep enough to reach the floor south of the bay at the cheeks. The pieces at the cheeks run on into the
    // planters PW and PE, which are higher.
    constexpr int pieces = 14;
    constexpr float span = 84.0f * kPi / 180.0f;
    const float reach = glm::length(vec2(bay.halfWidth, bayRim)) + 0.05f;
    for (int k = 0; k < bay.risers; ++k) {
        const bool last = k + 1 == bay.risers;
        const float inner = bay.radius + bay.riser(k), outer = last ? reach : bay.radius + bay.riser(k + 1);
        const float halfPiece = outer * std::tan(0.5f * span / pieces) + 0.01f;
        for (int i = 0; i < pieces; ++i) {
            // The angle of the piece's middle in the plan, from +x toward +z; the bay opens toward -z.
            const float a = -0.5f * kPi + span * ((float(i) + 0.5f) / pieces - 0.5f);
            const vec3 origin(bay.centre.x, 0.0f, bay.centre.y);
            // A box's own x points along (cos a, sin a) in the plan when it is turned by -a about +y.
            all.push_back(turnedBox(last ? Kind::Floor : Kind::Step, origin, -a, {inner, kSolidFoot, -halfPiece},
                                    {outer, bay.tread(k), halfPiece}));
        }
    }

    // The planters up to their walls' tops, and the hedges above them.
    for (const Planter& p : kPlanters) {
        all.push_back(box(Kind::Planter, {p.low.x, p.floor, p.low.y}, {p.high.x, p.wallTop, p.high.y}));
        if (p.bastion > 0.0f)
            all.push_back(
                post(Kind::Planter, {p.bastionCentre.x, p.floor, p.bastionCentre.y}, p.bastion, p.wallTop - p.floor));
    }
    for (const Wall& wall : kWalls) {
        const vec2 along = glm::normalize(wall.b - wall.a), back = wall.a + kPlanterWall * vec2(-along.y, along.x);
        all.push_back(box(Kind::Planter,
                          {std::min({wall.a.x, wall.b.x, back.x}), wall.floor, std::min({wall.a.y, wall.b.y, back.y})},
                          {std::max({wall.a.x, wall.b.x, back.x}), wall.top, std::max({wall.a.y, wall.b.y, back.y})}));
    }
    for (const HedgeRun& run : kHedgeRuns) {
        const vec2 along = glm::normalize(run.b - run.a), across(-along.y, along.x);
        const vec2 corner0 = run.a - 0.5f * run.width() * across, corner1 = run.b + 0.5f * run.width() * across;
        const float foot = run.in().wallTop;
        all.push_back(box(Kind::Hedge, {std::min(corner0.x, corner1.x), foot, std::min(corner0.y, corner1.y)},
                          {std::max(corner0.x, corner1.x), run.top(), std::max(corner0.y, corner1.y)}));
    }

    // The piers and the pergola's posts.
    for (const Pier& pier : kPiers) {
        const vec3 half(0.5f * kPier, 0.0f, 0.5f * kPier);
        all.push_back(box(Kind::Pier, pier.base - half, {pier.base.x + half.x, pier.top, pier.base.z + half.z}));
    }
    for (float x : kPergolaPostX) {
        for (float z : kPergolaPostZ) {
            const float half = 0.5f * kPergolaPost;
            all.push_back(box(Kind::Post, {x - half, kNorth, z - half}, {x + half, kPergolaUnderside, z + half}));
        }
    }

    // What stands in the bar, the props and the terrace's furniture.
    barSolids(all);
    propsSolids(all);
    terraceSetSolids(all);
    return all;
}

} // namespace squall::court
