#include <quench/physics/BoatDynamics.h>

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace quench {
namespace {

constexpr float rho = Buoyancy::kWaterDensity;
constexpr float kRestDamping = .1f; // 1/s of a hull that drifts or turns without way: the waves it sends out
// Drag area of a planing hull's transom pushed ahead of it, over beam times draft: a flat plate (drag coefficient .9)
// over the two thirds of that rectangle that a vee bottom fills. An estimate.
constexpr float kTransomDrag = .6f;
using V = glm::vec3;

// Lift normal to the incident flow. Blend into the separated flat-plate
// regime at stall. Cross-flow drag persists on a run and in reverse.
V polar(V flow, float angle, float area, float density, bool sail) {
    flow.y = 0.f;
    float s = std::sin(angle);
    float c = std::cos(angle);
    float lift = s * c * (2.f + (sail ? 2.6f : 3.2f) * std::exp(-8.f * s * s));
    float drag = (sail ? .038f : .012f) + (sail ? 1.24f : 1.45f) * s * s + .065f * lift * lift;
    return .5f * density * area * glm::length(flow) * (lift * V(-flow.z, 0, flow.x) + drag * flow);
}

float wet(float depth) { return glm::smoothstep(0.f, .14f, depth); }

// What a hull with way on does to a drift and a turn, in its own frame: a side force and a yawing moment. A hull is a
// wing of very small aspect ratio, so both grow with its speed through the water and vanish at rest. Coefficients:
// Clarke, Gedling and Hine, "The Application of Manoeuvring Criteria in Hull Design Using Linear Theory" (1983), a
// regression over ships. A motorboat is wider for its length than those, so take it for the order of magnitude.
struct SideLoad {
    float force = 0.f;  // N to starboard
    float moment = 0.f; // N m to starboard
};
SideLoad wayOn(const BoatDynamics::Hull& h, float displacement, float ahead, float drift, float turn) {
    const float slender = h.beam / h.length, flat = h.beam / h.draft;
    const float block = std::min(1.f, displacement / (rho * h.length * h.beam * h.draft));
    const float scale = .5f * rho * glm::pi<float>() * h.draft * h.draft;
    const float swing = turn * h.length, way = std::abs(ahead);
    const float sway = 1.f + .4f * block * flat, swayByTurn = -.5f + 2.2f * slender - .08f * flat;
    // The moment by drift turns the bow further into the turn (Munk). A fixed skeg or a lower unit holds it.
    const float yawByDrift = .5f + 2.4f * h.draft / h.length;
    const float yaw = std::max(.05f, .25f + .039f * flat - .56f * slender);
    return {-scale * (sway * way * drift + swayByTurn * ahead * swing),
            -scale * h.length * (yawByDrift * ahead * drift + yaw * way * swing)};
}
} // namespace

BoatDynamics::Loads BoatDynamics::step(float dt, const Motion& body, const Control& controls, V wind,
                                       const std::function<Buoyancy::Water(V)>& waterAt) {
    Loads result;
    if (!(dt > 0.f && mass > 0.f)) return result;
    const auto R = body.rotation;
    const auto local = glm::conjugate(R);
    auto point = [&](V p) { return body.position + R * p; };
    auto flow = [&](V p, V medium) { return local * (medium - body.velocity - glm::cross(body.angular, R * p)); };
    auto apply = [&](V p, V force) {
        result.force += force;
        result.torque += glm::cross(R * p, force);
    };
    float total = 0.f;
    for (const auto& h : hulls) total += std::max(0.f, h.share);
    for (const auto& h : hulls) {
        if (h.share <= 0.f || h.draft <= 0.f || h.length <= 0.f || h.beam <= 0.f) continue;
        // Six independently wetted stations per hull. Separate hull centres
        // supply the righting arm even with a dry windward hull.
        float share = mass * (h.share / total) / 6.f;
        constexpr std::array stations{-.35f, 0.f, .35f};
        constexpr std::array sides{-.31f, .31f};
        std::array<std::array<Buoyancy::Water, 3>, 2> water;
        std::array<std::array<V, 3>, 2> places, world;
        for (std::size_t s = 0; s < 2; ++s)
            for (std::size_t i = 0; i < 3; ++i) {
                places[s][i] = h.centre + V(sides[s] * h.beam, 0, stations[i] * h.length);
                world[s][i] = point(places[s][i]);
                water[s][i] = waterAt(world[s][i]);
            }
        // The surface under each pair of stations: its slope along the hull, and how fast it comes up as the waves pass
        // and the hull runs onto them. Heave and pitch are damped against it. Against still water the hull would be
        // held down until it cuts through the crest. Roll is damped against still water: the chines and the keel hold
        // it.
        V bow(world[0][0].x - world[0][2].x, 0, world[0][0].z - world[0][2].z);
        const float run = glm::length(bow);
        bow = run > .2f * h.length ? bow / run : V(0);
        std::array<float, 3> slope{}, rise{};
        float afloat = 0.f; // share of the hull in the water that does not plane
        for (std::size_t i = 0; i < 3; ++i) {
            const std::size_t fore = i == 0 ? 0 : i - 1, aft = i == 2 ? 2 : i + 1;
            const auto level = [&](std::size_t at) { return .5f * (water[0][at].height + water[1][at].height); };
            if (bow != V(0))
                slope[i] =
                    (level(fore) - level(aft)) / (run * (stations[aft] - stations[fore]) / (stations[2] - stations[0]));
            rise[i] = .5f * (water[0][i].velocity.y + water[1][i].velocity.y) + slope[i] * glm::dot(body.velocity, bow);
        }
        for (std::size_t s = 0; s < 2; ++s)
            for (std::size_t i = 0; i < 3; ++i) {
                const V p = places[s][i];
                const auto& w = water[s][i];
                float immersion = std::clamp(1.f + (w.height - world[s][i].y) / h.draft, 0.f, 2.7f);
                if (immersion == 0.f) continue;
                V u = flow(p, w.velocity);
                float contact = std::min(1.f, 3.f * immersion);
                float closing = rise[i] - (body.velocity + glm::cross(body.angular, R * p)).y;
                float plane = h.planingSpeed > 0.f ? glm::smoothstep(.35f, 1.f, u.z / h.planingSpeed) : 0.f;
                float support =
                    9.81f * (immersion + contact * plane * (.52f - .24f * stations[i])) + 5.f * contact * closing;
                const float lift = share * std::max(0.f, support);
                // Moving crew shifts the weight relative to its support.
                // Keep the sampled waterplane fixed and move only the lever.
                apply(p - V(controls.balance, 0, 0), V(0, lift, 0));
                // The water carries a hull square to its surface: a climb costs way, a run down the back returns it.
                // On the centreline, so that a crest under one bow does not throw the boat off its course.
                apply(V(0, p.y, p.z), bow * (-std::clamp(slope[i], -.5f, .5f) * lift));
                float froude = std::abs(u.z) / std::sqrt(9.81f * h.length);
                float wave = h.planingSpeed > 0.f
                                 ? 1.f + 1.7f * plane * (1.f - plane)
                                 : 1.f + 4.f * (h.beam / h.length) * glm::smoothstep(.32f, .58f, froude);
                float drag = .5f * rho * h.dragArea * std::abs(u.z) * wave / 6.f;
                if (h.planingSpeed > 0.f && i == 2)
                    drag += .5f * rho * kTransomDrag * h.beam * h.draft * std::max(0.f, -u.z) / 2.f;
                // Off the plane each length of the hull is a bluff body across the flow (drag coefficient 1). On the
                // plane the chines and the spray hold it.
                const float across = kRestDamping * share + .5f * rho * h.draft * h.length / 6.f * std::abs(u.x);
                const float side = glm::mix(across, share * (1.9f + .85f * std::abs(u.x)), plane);
                afloat += contact * (1.f - plane) / 6.f;
                V resistance(side * u.x, 0, (.055f * share + drag) * u.z);
                apply(p - V(0, .35f * h.draft, 0), R * (resistance * contact));
            }
        if (afloat > 0.f) {
            const V u = flow(h.centre, waterAt(point(h.centre)).velocity);
            const auto load = wayOn(h, 6.f * share, u.z, -u.x, -(local * body.angular).y);
            apply(h.centre - V(0, .35f * h.draft, 0), R * V(afloat * load.force, 0, 0));
            result.torque += R * V(0, -afloat * load.moment, 0);
        }
    }

    const float helm = std::clamp(controls.helm, -1.f, 1.f);
    for (const auto& foil : foils) {
        V p = foil.centre;
        auto w = waterAt(point(p));
        V u = flow(p, w.velocity);
        float angle = std::atan2(-u.x, u.z) + helm * foil.helm;
        apply(p, R * polar(u, angle, foil.area * wet(w.height - point(p).y), rho, false));
    }
    const float canvas = std::clamp(controls.canvas, 0.f, 1.f);
    for (auto& sail : sails) {
        // Follow the centre of effort as the boom swings out. Evaluate
        // apparent wind at the previous tick's location before trimming.
        const auto effort = [&] {
            return sail.centre + sail.arm * V(-std::sin(sail.sheet), 0, std::cos(sail.sheet) - 1.f);
        };
        V p = effort();
        V u = flow(p, wind);
        float beta = std::atan2(-u.x, u.z);
        float limit = std::max(0.f, std::min(sail.maxSheet, controls.sheetLimit));
        float target = std::copysign(std::clamp(std::abs(beta) - sail.incidence, 0.f, limit), beta);
        // The apparent bearing wraps at the stern. Keep the existing tack
        // through a small wind shift on a dead run.
        if (std::abs(beta) > 2.94f && std::abs(sail.sheet) > .00001f) target = std::copysign(target, sail.sheet);
        if (canvas == 0.f || glm::length(u) < .1f) target = 0.f;
        sail.sheet += std::clamp(target - sail.sheet, -1.85f * dt, 1.85f * dt);
        p = effort();
        u = flow(p, wind);
        beta = std::atan2(-u.x, u.z);
        float draw = glm::smoothstep(.40f, .62f, std::abs(beta));
        V force = R * polar(u, beta - sail.sheet, canvas * draw * sail.area, 1.225f, true);
        result.air += force;
        apply(p, force);
    }
    for (auto& drive : drives) {
        bool jet = drive.type == Propulsion::Waterjet;
        float cmd = std::clamp(drive.command, -1.f, 1.f);
        drive.rpm += ((jet ? std::abs(cmd) : cmd) - drive.rpm) * (1.f - std::exp(-5.f * dt));
        V p = jet ? drive.intake : drive.outlet;
        auto w = waterAt(point(p));
        float depth = w.height - point(p).y;
        float radius = .5f * std::max(.01f, drive.diameter);
        float grip = jet ? wet(depth) : glm::smoothstep(-radius, radius, depth);
        float ahead = flow(p, w.velocity).z;
        float angle = helm * drive.helm;
        V axis(-std::sin(angle), 0, -std::cos(angle));
        V discharge{}, capture{};
        if (jet) {
            // An idling impeller lets most of a fast stream pass it by: what it still moves steers a slow boat, not one
            // that comes off the plane.
            const float idle = std::max(0.f, drive.idle), turns = std::max(drive.rpm, idle);
            const float work = idle > 0.f ? glm::smoothstep(idle, 2.f * idle, drive.rpm) : 1.f;
            // Shaft power scales with RPM cubed. Solve Ue (Ue² - Ui²) = Ustatic³
            // at fixed nozzle area. Intake momentum acts at the intake,
            // while the bucket redirects the discharge at the stern.
            float head = drive.jetSpeed * turns;
            float inlet = std::max(0.f, ahead);
            inlet = glm::mix(std::min(inlet, head), inlet, work);
            float exit = std::hypot(inlet, head);
            if (exit > .001f)
                for (int n = 0; n < 3; ++n)
                    exit -= (exit * (exit * exit - inlet * inlet) - head * head * head) /
                            (3.f * exit * exit - inlet * inlet);
            // The bucket is up ahead and down astern. In neutral it sends back just the momentum that the jet adds.
            const float neutral = idle > 0.f && exit > .001f ? (1.f - inlet / exit) / 1.52f : 0.f;
            const float demand = idle > 0.f ? glm::smoothstep(0.f, idle, std::abs(cmd)) : 1.f;
            const float gate = glm::mix(neutral, cmd < 0.f ? 1.f : 0.f, demand);
            drive.bucket += std::clamp(gate - drive.bucket, -3.f * dt, 3.f * dt);
            float flux = glm::smoothstep(0.f, .2f, turns) * grip * rho * glm::quarter_pi<float>() * drive.diameter *
                         drive.diameter * exit;
            drive.exitSpeed = flux > 0.f ? exit : 0.f;
            drive.massFlow = flux;
            discharge = flux * exit * axis;
            discharge.z *= 1.f - 1.52f * drive.bucket;
            // A gate on the nozzle sends the water back along the nozzle's own axis, so the side force turns round
            // with the thrust. One on the hull only takes a part of it.
            discharge.x *= 1.f - (drive.gateSteers ? 1.52f : .35f) * drive.bucket;
            capture.z = flux * inlet;
        } else {
            drive.exitSpeed = drive.massFlow = 0.f;
            float advance = ahead / std::max(.1f, drive.freeSpeed);
            float push = drive.rpm * std::max(0.f, std::abs(drive.rpm) - std::copysign(1.f, drive.rpm) * advance);
            discharge = grip * drive.thrust * push * axis;
        }
        drive.load = -discharge.z - capture.z;
        result.propulsion += R * (discharge + capture);
        apply(drive.outlet, R * discharge);
        if (jet) apply(p, R * capture);
    }
    return result;
}

} // namespace quench
