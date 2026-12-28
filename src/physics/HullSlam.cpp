#include <quench/physics/HullSlam.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace quench {
namespace {
constexpr std::array kStations{-.40f, -.15f, .10f, .35f}; // of the length, bow first
constexpr float kPart = .25f;                             // of the length that each stands for
// m³ per second and metre of beam squared: less than this begins no blow.
constexpr float kBegins = .12f;
constexpr float kLongest = .45f; // s
constexpr float kLull = .07f;    // s without new water that end a blow
} // namespace

const std::array<HullSlam::Impact, 2>& HullSlam::step(float dt, const Hull& hull, const BoatDynamics::Motion& body,
                                                      const std::function<Buoyancy::Water(glm::vec3)>& waterAt) {
    if (!(dt > 0.f && hull.length > 0.f && hull.beam > 0.f)) return m_sides;
    const float half = .5f * hull.beam;
    const float rise = .5f * half * std::tan(hull.deadrise); // of the V from the keel to the middle of a side
    for (std::size_t s = 0; s < 2; ++s) {
        const float side = s == 0 ? -1.f : 1.f;
        std::array<glm::vec3, 4> arm, at;
        std::array<Buoyancy::Water, 4> water;
        for (std::size_t i = 0; i < 4; ++i) {
            // The keel sweeps up to the stem, and the bow is narrower.
            const float fore = glm::smoothstep(.05f, .5f, -kStations[i]);
            arm[i] = body.rotation * (hull.centre + glm::vec3(side * half * (.5f - .2f * fore),
                                                              rise - hull.draft * (1.f - .8f * fore),
                                                              kStations[i] * hull.length));
            at[i] = body.position + arm[i];
            water[i] = waterAt(at[i]);
        }
        glm::vec3 ahead(at[0].x - at[3].x, 0, at[0].z - at[3].z);
        const float run = glm::length(ahead);
        ahead = run > .2f * hull.length ? ahead / run : glm::vec3(0);
        float flow = 0.f;
        Sum& sum = m_sums[s];
        Impact& hit = m_sides[s];
        std::array<float, 4> thrown{}, met{};
        for (std::size_t i = 0; i < 4; ++i) {
            const std::size_t f = i == 0 ? 0 : i - 1, a = i == 3 ? 3 : i + 1;
            float slope = 0.f;
            if (run > .2f * hull.length)
                slope = (water[f].height - water[a].height) / (run * (kStations[a] - kStations[f]) / .75f);
            const glm::vec3 moving = body.velocity + glm::cross(body.angular, arm[i]);
            const glm::vec3 over = body.velocity - water[i].velocity;
            met[i] = water[i].velocity.y + slope * glm::dot(over, ahead) - moving.y;
            const float depth = water[i].height - at[i].y;
            // From the touch of the keel to the full width of the bottom. A bow's flare goes on for a while after it.
            const float wetted =
                glm::smoothstep(-rise, .4f * rise, depth) * (1.f - glm::smoothstep(2.5f * rise, 5.f * rise, depth));
            thrown[i] = std::max(met[i], 0.f) * glm::smoothstep(quiet, hard, met[i]) * wetted * half * kPart * hull.length;
            flow += thrown[i];
        }
        const float begins = kBegins * hull.beam * hull.beam;
        if (!hit.running) {
            hit.age += dt;
            if (flow < begins) continue;
            hit = {.count = hit.count + 1, .running = true};
            sum = {};
        }
        hit.age += dt;
        sum.peak = std::max(sum.peak, flow);
        sum.spent = flow < std::max(.12f * sum.peak, .5f * begins) ? sum.spent + dt : 0.f;
        if (hit.age > kLongest || sum.spent > kLull) {
            hit.running = false;
            continue;
        }
        const glm::vec3 out = body.rotation * glm::vec3(side * half * .5f, 0, 0);
        for (std::size_t i = 0; i < 4; ++i) {
            const float litres = thrown[i] * dt, z = kStations[i] * hull.length;
            sum.volume += litres;
            sum.energy += litres * met[i] * met[i];
            sum.place += litres * glm::vec3(at[i].x + out.x, water[i].height, at[i].z + out.z);
            sum.along += litres * z;
            sum.spread += litres * z * z;
        }
        if (sum.volume <= 0.f) continue;
        hit.volume = sum.volume;
        hit.speed = std::sqrt(sum.energy / sum.volume);
        hit.place = sum.place / sum.volume;
        const float mean = sum.along / sum.volume;
        // An even line of half length h has a variance of h²/3. Each station already stands for a part of the hull.
        const float variance = std::max(sum.spread / sum.volume - mean * mean, 0.f);
        hit.halfLength = std::min(std::sqrt(3.f * variance) + .5f * kPart * hull.length, .5f * hull.length);
    }
    return m_sides;
}

void HullSlam::reset() {
    m_sums = {};
    for (auto& side : m_sides) side = {.count = side.count};
}

} // namespace quench
