#include "Test.h"
#include <quench/physics/HullSlam.h>

#include <glm/gtc/quaternion.hpp>

#include <cmath>

using namespace quench;

namespace {
constexpr float tick = 1.f / 120.f;
constexpr HullSlam::Hull hull{.length = 9.f, .beam = 2.6f, .draft = .45f};
Buoyancy::Water calm(glm::vec3) { return {}; }

// Falls freely from `drop` m between keel and water, held by nothing: the detector alone is looked at.
std::array<HullSlam::Impact, 2> fall(HullSlam& slam, float speed, glm::quat pose = {1, 0, 0, 0}, float drop = .5f) {
    BoatDynamics::Motion body{.position = {0, hull.draft + drop, 0}, .rotation = pose, .velocity = {0, -speed, -8}};
    for (int i = 0; i < 120 && body.position.y > -hull.draft; ++i) {
        slam.step(tick, hull, body, calm);
        body.position += tick * body.velocity;
    }
    return slam.sides();
}
} // namespace

QUENCH_TEST(physics_hull_slam_landing) {
    HullSlam slam;
    const auto hard = fall(slam, 5.f);
    CHECK(hard[0].count == 1 && hard[1].count == 1, "one blow a side: %u %u", hard[0].count, hard[1].count);
    CHECK(std::abs(hard[0].speed - 5.f) < .05f, "met at %.2f m/s", double(hard[0].speed));
    CHECK(std::abs(hard[0].volume - hard[1].volume) < 1e-4f && hard[0].place.x < 0 && hard[1].place.x > 0,
          "both sides alike");
    // Nothing slows this hull, so it goes in to well over its chines: half its plan times that depth at most.
    CHECK(hard[0].volume > 3.f && hard[0].volume < .5f * hull.beam * hull.length * 1.2f, "%.2f m3 a side",
          double(hard[0].volume));
    CHECK(hard[0].halfLength > 2.f && hard[0].halfLength <= 4.5f, "a flat landing strikes along %.1f m",
          double(2.f * hard[0].halfLength));
    std::printf("  a landing at 5 m/s: %.2f m3 a side, %.2f m/s, half length %.2f m\n", double(hard[0].volume),
                double(hard[0].speed), double(hard[0].halfLength));
    const auto again = fall(slam, 3.f);
    CHECK(again[0].count == 2 && std::abs(again[0].speed - 3.f) < .05f, "a second, softer blow: %.2f m/s",
          double(again[0].speed));
    slam.reset();
    CHECK(slam.sides()[0].count == 2 && !slam.sides()[0].running, "the count goes on after a reset");
}

QUENCH_TEST(physics_hull_slam_quiet_running) {
    HullSlam slam;
    CHECK(fall(slam, 1.4f)[0].count == 0, "a slow heave throws no water");
    // On the plane, bow up 4 degrees, over a calm sea and over short low waves at 15 m/s.
    BoatDynamics::Motion body{.rotation = glm::angleAxis(.07f, glm::vec3(1, 0, 0)), .velocity = {0, 0, -15}};
    for (int i = 0; i < 600; ++i) {
        slam.step(tick, hull, body, calm);
        body.position += tick * body.velocity;
    }
    CHECK(slam.sides()[0].count + slam.sides()[1].count == 0, "none in calm water at speed");
    const auto ripples = [](glm::vec3 p) { return Buoyancy::Water{.height = .04f * std::sin(.6f * p.z)}; };
    for (int i = 0; i < 600; ++i) {
        slam.step(tick, hull, body, ripples);
        body.position += tick * body.velocity;
    }
    CHECK(slam.sides()[0].count + slam.sides()[1].count == 0, "none over 8 cm waves");
}

QUENCH_TEST(physics_hull_slam_place) {
    // Bow down: the forward stations go in first and alone.
    HullSlam slam;
    const auto bow = glm::angleAxis(-.12f, glm::vec3(1, 0, 0));
    BoatDynamics::Motion body{.position = {0, .9f, 0}, .rotation = bow, .velocity = {0, -5, 0}};
    while (!slam.sides()[0].running && body.position.y > -1) {
        slam.step(tick, hull, body, calm);
        body.position.y -= 5.f * tick;
    }
    CHECK(slam.sides()[0].running && slam.sides()[0].place.z < -2.f, "bow first: z %.2f m",
          double(slam.sides()[0].place.z));
    // Heeled to starboard that side meets the water first.
    HullSlam heeled;
    body = {.position = {0, 1.1f, 0}, .rotation = glm::angleAxis(-.3f, glm::vec3(0, 0, 1)), .velocity = {0, -5, 0}};
    while (!heeled.sides()[0].running && !heeled.sides()[1].running && body.position.y > -1) {
        heeled.step(tick, hull, body, calm);
        body.position.y -= 5.f * tick;
    }
    CHECK(heeled.sides()[1].running && !heeled.sides()[0].running, "the low side first");
    // A sea that rises under a hull at rest is a blow too.
    HullSlam risen;
    float level = -1.2f;
    for (int i = 0; i < 40; ++i) {
        risen.step(tick, hull, {}, [&](glm::vec3) { return Buoyancy::Water{.height = level, .velocity = {0, 4, 0}}; });
        level += 4.f * tick;
    }
    CHECK(risen.sides()[0].count == 1 && std::abs(risen.sides()[0].speed - 4.f) < .05f, "the sea strikes the hull");
}
