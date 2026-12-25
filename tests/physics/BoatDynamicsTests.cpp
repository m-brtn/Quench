#include "Test.h"
#include <quench/physics/BoatDynamics.h>

#include <cmath>

using namespace quench;

namespace {
Buoyancy::Water calm(glm::vec3) { return {}; }
BoatDynamics rig() {
    BoatDynamics b;
    b.hulls.push_back({});
    b.sails.push_back({{0, 3, 0}, 12});
    b.sails.push_back({{0, 2, -1}, 8});
    b.drives.push_back({BoatDynamics::Propulsion::Propeller, {0, -.3f, 3}, {}, 650});
    return b;
}
constexpr float tick = 1.f / 120.f;
} // namespace

QUENCH_TEST(physics_boat_tacks_and_auxiliary) {
    auto boat = rig();
    auto other = boat;
    auto port = boat.step(1, {}, {}, {7, 0, 0}, calm);
    auto starboard = other.step(1, {}, {}, {-7, 0, 0}, calm);
    CHECK(port.air.z < -300 && std::abs(port.air.z - starboard.air.z) < .01f, "beam reach %.1f N", double(-port.air.z));
    CHECK(port.torque.z * starboard.torque.z < 0 && std::abs(port.torque.z + starboard.torque.z) < .1f, "mirror heel");
    auto reef = boat.step(tick, {}, {.canvas = .5f}, {7, 0, 0}, calm);
    CHECK(std::abs(reef.air.z - .5f * port.air.z) < .01f, "sail reduction");
    auto head = boat.step(1, {}, {}, {0, 0, 8}, calm);
    CHECK(head.force.z >= 0 && std::abs(head.force.y - 9810.f) < .1f, "no propulsion into wind");
    boat.drives[0].command = 1.f;
    auto both = boat.step(1, {}, {}, {7, 0, 0}, calm);
    auto motor = boat.step(1, {}, {.canvas = 0}, {7, 0, 0}, calm);
    CHECK(both.force.z < port.force.z - 500 && motor.force.z < -600 && motor.air.z == 0,
          "motor sailing and bare poles");
    auto still = boat.step(tick, {.velocity = {7, 0, 0}}, {}, {7, 0, 0}, calm);
    CHECK(glm::length(still.air) < .01f, "apparent wind vanishes");
}

QUENCH_TEST(physics_boat_split_waterplanes) {
    BoatDynamics b;
    for (float x : {-1.7f, 1.7f}) b.hulls.push_back({{x, 0, 0}, 6.84f, 1.2f, .4f});
    auto flat = b.step(tick, {}, {}, {}, calm);
    auto swell = b.step(tick, {}, {}, {}, [](glm::vec3 p) { return Buoyancy::Water{.height = .1f * p.x}; });
    CHECK(std::abs(flat.torque.z) < .01f && swell.torque.z > 5000 && std::abs(swell.force.y - flat.force.y) < .1f,
          "differential heave");
    b.foils.push_back({{0, -.4f, 3}, .24f, .5f});
    auto steer = b.step(tick, {.velocity = {0, 0, -3}}, {.helm = 1}, {}, calm);
    CHECK(steer.torque.y < 0, "rudder at speed");
}

QUENCH_TEST(physics_boat_waterjet) {
    BoatDynamics b;
    for (float x : {-.5f, .5f})
        b.drives.push_back({.type = BoatDynamics::Propulsion::Waterjet,
                            .outlet = {x, -.2f, 2},
                            .intake = {x, -.28f, 1.5f},
                            .helm = .4f,
                            .jetSpeed = 21.f});
    auto idle = b.step(tick, {.velocity = {0, 0, -10}}, {.helm = 1}, {}, calm);
    CHECK(glm::length(idle.force) < .01f, "no steering without pump");
    b.drives[0].command = 1;
    auto offCentre = b.step(1, {}, {}, {}, calm);
    CHECK(offCentre.torque.y < 0 && offCentre.force.z < -6000, "independent throttle");
    auto running = b.step(tick, {.velocity = {0, 0, -10}}, {}, {}, calm);
    CHECK(running.force.z > offCentre.force.z && running.force.z < 0, "intake momentum");
    auto dry = b.step(tick, {.position = {0, 2, 0}}, {}, {}, calm);
    CHECK(glm::length(dry.force) == 0, "dry intake");
    b.drives[1].command = 1;
    auto steer = b.step(1, {}, {.helm = 1}, {}, calm);
    CHECK(steer.torque.y < 0 && steer.force.x < 0, "vector nozzle");
    b.drives[0].command = b.drives[1].command = -1;
    auto reverse = b.step(1, {}, {}, {}, calm);
    CHECK(reverse.force.z > 0 && b.drives[0].rpm > 0, "bucket reverse");
}

QUENCH_TEST(physics_boat_gybe) {
    auto boat = rig();
    BoatDynamics::Loads run;
    for (int i = 0; i < 240; ++i) run = boat.step(tick, {}, {}, {i % 2 ? .01f : -.01f, 0, -7.f}, calm);
    CHECK(std::abs(boat.sails.front().sheet) > 1.3f && run.air.z < -450, "dead run %.1f N", double(run.air.z));
    float side = boat.sails.front().sheet;
    for (int i = 0; i < 240; ++i) boat.step(tick, {}, {}, {side * 4, 0, -7.f}, calm);
    CHECK(boat.sails.front().sheet * side < 0, "cross stern");
    auto luff = boat.step(1, {}, {}, {2, 0, 7}, calm);
    CHECK(glm::length(luff.air) < .01f, "luff close to headwind");
}

QUENCH_TEST(physics_boat_partial_propeller) {
    auto boat = rig();
    boat.drives[0].command = 1;
    auto half = boat.step(1, {.position = {0, .3f, 0}}, {}, {}, calm);
    auto dry = boat.step(1, {.position = {0, .5f, 0}}, {}, {}, calm);
    CHECK(half.propulsion.z < -300 && half.propulsion.z > -340 && dry.propulsion.z == 0, "disc immersion");
}

QUENCH_TEST(physics_boat_balance) {
    BoatDynamics boat;
    boat.mass = 310;
    boat.hulls.push_back({});
    auto right = boat.step(tick, {}, {.balance = .1f}, {}, calm);
    auto left = boat.step(tick, {}, {.balance = -.1f}, {}, calm);
    CHECK(std::abs(right.force.y - 310.f * 9.81f) < .01f && right.force == left.force, "unchanged displacement");
    CHECK(std::abs(right.torque.z + 304.11f) < .01f && std::abs(left.torque.z - 304.11f) < .01f, "crew moment");
    auto dry = boat.step(tick, {.position = {0, 3, 0}}, {.balance = .1f}, {}, calm);
    CHECK(dry.torque == glm::vec3(0), "no airborne assistance");
}

QUENCH_TEST(physics_boat_follows_the_waves) {
    BoatDynamics b;
    b.hulls.push_back({.length = 5.f, .draft = .4f});
    const float weight = b.mass * 9.81f;
    // The surface rises ahead by .1 m a metre and the hull climbs it at its own rate: no more and no less than its
    // weight.
    const auto slope = [](glm::vec3 p) { return Buoyancy::Water{.height = -.1f * p.z}; };
    const auto climbing = b.step(tick, {.velocity = {0, 1, -10}}, {}, {}, slope);
    CHECK(std::abs(climbing.force.y - weight) < 1.f, "climbing with the slope %.1f N of %.1f", double(climbing.force.y),
          double(weight));
    const auto level = b.step(tick, {.velocity = {0, 0, -10}}, {}, {}, slope);
    CHECK(level.force.y > weight + 3000.f, "held level it is pushed up, %.1f N", double(level.force.y));
    const auto flat = b.step(tick, {.velocity = {0, 0, -10}}, {}, {}, calm);
    CHECK(climbing.force.z - flat.force.z > .09f * weight && climbing.force.z - flat.force.z < .11f * weight,
          "a climb costs way, %.1f N", double(climbing.force.z - flat.force.z));
    // A passing wave lifts a hull at rest at its own speed, on both sides alike.
    const auto rising = [](glm::vec3) { return Buoyancy::Water{.velocity = {0, 1, 0}}; };
    CHECK(std::abs(b.step(tick, {.velocity = {0, 1, 0}}, {}, {}, rising).force.y - weight) < 1.f, "carried up");
    CHECK(b.step(tick, {}, {}, {}, rising).force.y > weight + 3000.f, "pushed up by a rising sea");
    const auto rocking = [](glm::vec3 p) { return Buoyancy::Water{.velocity = {0, p.x, 0}}; };
    CHECK(glm::length(b.step(tick, {}, {}, {}, rocking).torque) < 1.f, "roll stays damped against still water");

    // Head on into waves of 40 m and 2 m at 4 m/s: the hull stays with the surface.
    const auto ride = [&](bool told) {
        const float k = 6.2832f / 40.f, w = std::sqrt(9.81f * k);
        BoatDynamics::Motion m{.velocity = {0, 0, -4}};
        float time = 0, deepest = 0;
        for (int i = 0; i < 1800; ++i) {
            time += tick;
            const auto sea = [&](glm::vec3 p) {
                return Buoyancy::Water{.height = std::sin(k * p.z - w * time),
                                       .velocity = {0, told ? -w * std::cos(k * p.z - w * time) : 0.f, 0}};
            };
            const auto loads = b.step(tick, m, {}, {}, sea);
            m.velocity.y += tick * (loads.force.y / b.mass - 9.81f);
            m.angular.x += tick * loads.torque.x / (b.mass * 2.2f);
            m.position += m.velocity * tick;
            m.rotation = glm::normalize(glm::quat(1.f, .5f * tick * m.angular) * m.rotation);
            if (i > 480) deepest = std::max(deepest, sea(m.position).height - m.position.y);
        }
        return deepest;
    };
    const float told = ride(true), still = ride(false);
    CHECK(told < .2f && told < .7f * still, "%.2f m under the surface, %.2f without its speed", double(told),
          double(still));
}

QUENCH_TEST(physics_boat_turns_with_its_way) {
    BoatDynamics b;
    b.hulls.push_back({.length = 5.4f, .beam = 2.2f, .draft = .34f, .planingSpeed = 9.f});
    const auto loads = [&](float ahead, float drift, float turn) {
        return b.step(tick, {.velocity = {drift, 0, -ahead}, .angular = {0, -turn, 0}}, {}, {}, calm);
    };
    // The water takes a turn away in proportion to the boat's way, and next to nothing of it at rest.
    const float rest = loads(0, 0, .1f).torque.y, slow = loads(1.5f, 0, .1f).torque.y, fast = loads(3, 0, .1f).torque.y;
    CHECK(rest > 0 && rest < .2f * fast, "turning at rest %.1f N m, at 3 m/s %.1f", double(rest), double(fast));
    CHECK(std::abs((fast - rest) / (slow - rest) - 2.f) < .01f, "twice the way, %.2f times the hold",
          double((fast - rest) / (slow - rest)));
    // A hull that slides to starboard on its way ahead swings its bow to port, further across the flow.
    const auto slide = loads(3, .3f, 0), other = loads(3, -.3f, 0);
    CHECK(slide.torque.y > 100 && std::abs(slide.torque.y + other.torque.y) < .1f, "bow swings by %.1f N m",
          double(slide.torque.y));
    CHECK(slide.force.x < -100 && std::abs(loads(0, .3f, 0).torque.y) < .1f, "held sideways by %.1f N",
          double(-slide.force.x));
    // On the plane the chines hold the hull instead.
    const auto planing = loads(9, .3f, 0);
    CHECK(std::abs(planing.force.x + b.mass * .3f * (1.9f + .85f * .3f)) < .5f && std::abs(planing.torque.y) < .5f,
          "planing %.1f N", double(-planing.force.x));
    // A displacement hull never leaves the water's hold.
    b.hulls[0].planingSpeed = 0;
    CHECK(loads(9, .3f, 0).torque.y > 2.9f * slide.torque.y, "the drift moment grows with the way");
}

QUENCH_TEST(physics_boat_idling_jet) {
    BoatDynamics b;
    b.drives.push_back({.type = BoatDynamics::Propulsion::Waterjet,
                        .outlet = {0, -.2f, 2.5f},
                        .intake = {0, -.3f, 1.6f},
                        .helm = .39f,
                        .jetSpeed = 21.f,
                        .idle = .16f});
    auto stopped = b;
    stopped.drives[0].idle = 0;
    const auto straight = b.step(1, {}, {}, {}, calm);
    CHECK(glm::length(straight.force) < .5f && b.drives[0].rpm == 0 && b.drives[0].massFlow > 10, "neutral %.2f N",
          double(glm::length(straight.force)));
    const auto turned = b.step(tick, {}, {.helm = 1}, {}, calm);
    CHECK(turned.torque.y < -100 && std::abs(turned.force.z) < 1, "steers in neutral, %.1f N m",
          double(-turned.torque.y));
    const auto coasting = b.step(1, {.velocity = {0, 0, -5}}, {.helm = 1}, {}, calm);
    CHECK(coasting.torque.y < -50 && std::abs(coasting.force.z) < 25, "steers without throttle, %.1f N m, %.1f N",
          double(-coasting.torque.y), double(coasting.force.z));
    // Under power the idle makes no difference.
    b.drives[0].command = stopped.drives[0].command = 1;
    const auto power = b.step(2, {.velocity = {0, 0, -5}}, {.helm = .5f}, {}, calm);
    const auto same = stopped.step(2, {.velocity = {0, 0, -5}}, {.helm = .5f}, {}, calm);
    CHECK(glm::length(power.force - same.force) < .5f && power.force.z < -2000, "full throttle");
    b.drives[0].command = -1;
    CHECK(b.step(1, {}, {}, {}, calm).force.z > 1000 && b.drives[0].bucket == 1, "astern");
}

QUENCH_TEST(physics_boat_steers_astern) {
    BoatDynamics hull;
    hull.drives.push_back({.type = BoatDynamics::Propulsion::Waterjet,
                           .outlet = {0, -.2f, 2.5f},
                           .intake = {0, -.3f, 1.6f},
                           .helm = .39f,
                           .jetSpeed = 21.f,
                           .idle = .16f});
    auto nozzle = hull;
    nozzle.drives[0].gateSteers = true;
    const auto turn = [](BoatDynamics& b, float command, float ahead) {
        b.drives[0].command = command;
        b.step(1, {.velocity = {0, 0, -ahead}}, {.helm = 1}, {}, calm);
        return -b.step(1, {.velocity = {0, 0, -ahead}}, {.helm = 1}, {}, calm).torque.y; // to starboard
    };
    // Ahead the gate is up and both turn alike. Astern the bow follows the helm with a gate on the hull, the stern with
    // one on the nozzle.
    const float ahead = turn(hull, 1, 0), same = turn(nozzle, 1, 0);
    CHECK(ahead > 1000 && std::abs(ahead - same) < 1, "ahead %.0f and %.0f N m", double(ahead), double(same));
    const float bow = turn(hull, -1, 0), stern = turn(nozzle, -1, 0);
    CHECK(bow > .4f * ahead && stern < -.4f * ahead, "astern %.0f and %.0f N m", double(bow), double(stern));
    // In neutral a gate on the nozzle takes the side force away with the thrust, unless the boat has way on.
    const float rest = turn(nozzle, 0, 0), way = turn(nozzle, 0, 3);
    CHECK(turn(hull, 0, 0) > 100 && std::abs(rest) < 1 && way > 50, "neutral %.1f N m at rest, %.1f with way",
          double(rest), double(way));
}

QUENCH_TEST(physics_boat_transom_holds_astern) {
    BoatDynamics b;
    b.hulls.push_back({.length = 5.4f, .beam = 2.2f, .draft = .34f, .dragArea = .008f, .planingSpeed = 9.f});
    const auto drag = [&](float ahead) {
        return b.step(tick, {.velocity = {0, 0, -ahead}}, {}, {}, calm).force.z; // against way ahead
    };
    const float ahead = drag(2), astern = -drag(-2), faster = -drag(-4);
    CHECK(astern > 5 * ahead && astern > 800 && astern < 1200, "%.0f N ahead, %.0f astern", double(ahead),
          double(astern));
    CHECK(faster > 3.5f * astern, "twice the speed %.0f N", double(faster));
    b.hulls[0].planingSpeed = 0; // a displacement hull has a stern that lets the water by
    CHECK(-drag(-2) < .3f * astern, "displacement hull %.0f N", double(-drag(-2)));
}
