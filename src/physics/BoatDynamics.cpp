#include <quench/physics/BoatDynamics.h>

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace quench {
namespace {

constexpr float rho = Buoyancy::kWaterDensity;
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
        for (float side : {-.31f, .31f})
            for (float z : {-.35f, 0.f, .35f}) {
                V p = h.centre + V(side * h.beam, 0, z * h.length);
                auto world = point(p);
                auto w = waterAt(world);
                float immersion = std::clamp(1.f + (w.height - world.y) / h.draft, 0.f, 2.7f);
                if (immersion == 0.f) continue;
                V u = flow(p, w.velocity);
                float contact = std::min(1.f, 3.f * immersion);
                float rise = (R * u).y;
                float plane = h.planingSpeed > 0.f ? glm::smoothstep(.35f, 1.f, u.z / h.planingSpeed) : 0.f;
                float support = 9.81f * (immersion + contact * plane * (.52f - .24f * z)) + 5.f * contact * rise;
                // Moving crew shifts the weight relative to its support.
                // Keep the sampled waterplane fixed and move only the lever.
                apply(p - V(controls.balance, 0, 0), V(0, share * std::max(0.f, support), 0));
                float froude = std::abs(u.z) / std::sqrt(9.81f * h.length);
                float wave = h.planingSpeed > 0.f
                                 ? 1.f + 1.7f * plane * (1.f - plane)
                                 : 1.f + 4.f * (h.beam / h.length) * glm::smoothstep(.32f, .58f, froude);
                float drag = .5f * rho * h.dragArea * std::abs(u.z) * wave / 6.f;
                V resistance(share * u.x * (1.9f + .85f * std::abs(u.x)), 0, (.055f * share + drag) * u.z);
                apply(p - V(0, .35f * h.draft, 0), R * (resistance * contact));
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
        drive.bucket += std::clamp((jet && cmd < 0.f ? 1.f : 0.f) - drive.bucket, -3.f * dt, 3.f * dt);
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
            // Shaft power scales with RPM cubed. Solve Ue (Ue² - Ui²) = Ustatic³
            // at fixed nozzle area. Intake momentum acts at the intake,
            // while the bucket redirects the discharge at the stern.
            float inlet = std::max(0.f, ahead);
            float head = drive.jetSpeed * drive.rpm;
            float exit = std::hypot(inlet, head);
            if (exit > .001f)
                for (int n = 0; n < 3; ++n)
                    exit -= (exit * (exit * exit - inlet * inlet) - head * head * head) /
                            (3.f * exit * exit - inlet * inlet);
            float flux = glm::smoothstep(0.f, .2f, drive.rpm) * grip * rho * glm::quarter_pi<float>() * drive.diameter *
                         drive.diameter * exit;
            drive.exitSpeed = flux > 0.f ? exit : 0.f;
            drive.massFlow = flux;
            discharge = flux * exit * axis;
            discharge.z *= 1.f - 1.52f * drive.bucket;
            discharge.x *= 1.f - .35f * drive.bucket;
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
