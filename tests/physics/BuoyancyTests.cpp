#include "Test.h"

#include <quench/physics/Buoyancy.h>
#include <quench/physics/PhysicsWorld.h>

#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace quench;

namespace {

constexpr float kStep = 1.0f / 120.0f;
constexpr float kRho = Buoyancy::kWaterDensity;
// The raft of most cases: 2 x 1 x 2 m, wide enough to float level at any density.
const glm::vec3 kRaft(1.0f, 0.5f, 1.0f);

struct BoxDesc {
    glm::vec3 halfExtent = kRaft;
    glm::vec3 position{0.0f};
    float density = 0.5f * kRho; // kg/m^3
    // The body's own damping (1/s). The water's drag is quadratic, so it leaves a small bobbing for a long time: the
    // cases that measure where a body rests damp it with Jolt's linear damping.
    float damping = 0.0f;
    bool allowSleeping = false;
    JPH::EActivation activation = JPH::EActivation::Activate;
};

JPH::BodyID addBox(PhysicsWorld& world, const BoxDesc& desc) {
    const glm::vec3 h = desc.halfExtent;
    JPH::BodyCreationSettings s(new JPH::BoxShape(JPH::Vec3(h.x, h.y, h.z)),
                                JPH::RVec3(desc.position.x, desc.position.y, desc.position.z), JPH::Quat::sIdentity(),
                                JPH::EMotionType::Dynamic, PhysicsLayers::kMoving);
    s.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    s.mMassPropertiesOverride.mMass = desc.density * 8.0f * h.x * h.y * h.z;
    s.mLinearDamping = desc.damping;
    s.mAngularDamping = desc.damping;
    s.mAllowSleeping = desc.allowSleeping;
    return world.bodies().CreateAndAddBody(s, desc.activation);
}

float heightOf(PhysicsWorld& world, JPH::BodyID body) {
    return float(world.bodies().GetCenterOfMassPosition(body).GetY());
}

// Flat water at `level`.
auto flat(float level) {
    return [level](glm::vec3) { return Buoyancy::Water{.height = level}; };
}

template <class WaterAt>
void run(PhysicsWorld& world, Buoyancy& buoyancy, const WaterAt& waterAt, double seconds) {
    const int steps = int(std::lround(seconds * 120.0));
    for (int i = 0; i < steps; ++i) {
        buoyancy.apply(world, waterAt, kStep);
        world.step(kStep);
    }
}

} // namespace

// A raft of half the water's density, dropped from 0.3 m above its place, comes to rest with half its height under a
// flat surface at y = 0. A second one with Jolt's default damping (0.05 /s) shows what the water's drag alone leaves
// after the same time.
QUENCH_TEST(physics_buoyancy_floats) {
    PhysicsWorld world(nullptr);
    const JPH::BodyID raft = addBox(world, {.position = {0.0f, 0.3f, 0.0f}, .damping = 2.0f});
    const JPH::BodyID loose = addBox(world, {.position = {10.0f, 0.3f, 0.0f}, .damping = 0.05f});
    Buoyancy buoyancy;
    buoyancy.add(raft);
    buoyancy.add(loose);
    run(world, buoyancy, flat(0.0f), 6.5);
    float low = 1e9f, high = -1e9f, looseLow = 1e9f, looseHigh = -1e9f;
    for (int i = 0; i < 180; ++i) {
        run(world, buoyancy, flat(0.0f), kStep);
        low = std::min(low, heightOf(world, raft));
        high = std::max(high, heightOf(world, raft));
        looseLow = std::min(looseLow, heightOf(world, loose));
        looseHigh = std::max(looseHigh, heightOf(world, loose));
    }
    const float y = heightOf(world, raft);
    const float speed = world.bodies().GetLinearVelocity(raft).Length();
    std::printf("    after 8 s: centre y = %.5f m (expected 0), speed %.5f m/s, %.4f under water; in the last 1.5 s "
                "y from %.5f to %.5f m\n",
                double(y), double(speed), double(buoyancy.submerged(raft)), double(low), double(high));
    std::printf("    with the water's drag and Jolt's default damping only: y from %.4f to %.4f m in the last 1.5 s\n",
                double(looseLow), double(looseHigh));
    CHECK(std::abs(y) < 0.002f, "centre y = %.5f m", double(y));
    CHECK(high - low < 0.002f, "still bobbing: %.5f to %.5f m", double(low), double(high));
    CHECK(std::abs(buoyancy.submerged(raft) - 0.5f) < 0.002f, "%.4f under water", double(buoyancy.submerged(raft)));
    CHECK(std::abs(0.5f * (looseLow + looseHigh)) < 0.02f && looseHigh - looseLow < 0.3f,
          "the loose raft bobs from %.4f to %.4f m", double(looseLow), double(looseHigh));
}

// A raft of twice the water's density, let go 1 m under the surface, sinks: with the buoyancy alone at g / 2, with
// the water's drag slower than that, and both slower than a body the water does not know. A light raft beside them
// comes up.
QUENCH_TEST(physics_buoyancy_sinks) {
    PhysicsWorld world(nullptr);
    const float start = -1.0f;
    const JPH::BodyID sinking = addBox(world, {.position = {0.0f, start, 0.0f}, .density = 2.0f * kRho});
    const JPH::BodyID noDrag = addBox(world, {.position = {10.0f, start, 0.0f}, .density = 2.0f * kRho});
    const JPH::BodyID falling = addBox(world, {.position = {20.0f, start, 0.0f}, .density = 2.0f * kRho});
    const JPH::BodyID floating = addBox(world, {.position = {30.0f, start, 0.0f}});
    Buoyancy buoyancy;
    buoyancy.add(sinking);
    buoyancy.add(noDrag, {.linearDrag = 0.0f, .angularDrag = 0.0f});
    buoyancy.add(floating);
    run(world, buoyancy, flat(0.0f), 2.0);
    const float ySinking = heightOf(world, sinking), yNoDrag = heightOf(world, noDrag);
    const float yFalling = heightOf(world, falling), yFloating = heightOf(world, floating);
    const float speed = -world.bodies().GetLinearVelocity(sinking).GetY();
    // Jolt's step is v += a dt, then y += v dt: after n steps y = y0 - a dt^2 n (n + 1) / 2.
    const float steps = 240.0f * 241.0f / 2.0f * kStep * kStep;
    const float expectedFalling = start - 9.81f * steps, expectedNoDrag = start - 0.5f * 9.81f * steps;
    // 1/2 rho Cd A v^2 = (m - rho V) g with Cd = 0.5 and A = 4 m^2 of the 4 m^3 raft: v^2 = 4 g.
    const float terminal = std::sqrt(4.0f * 9.81f);
    std::printf("    after 2 s from y = %.1f m: sinking %.3f m at %.3f m/s (terminal %.3f m/s), without drag %.3f m "
                "(expected %.3f), free fall %.3f m (expected %.3f), the light raft %.3f m\n",
                double(start), double(ySinking), double(speed), double(terminal), double(yNoDrag),
                double(expectedNoDrag), double(yFalling), double(expectedFalling), double(yFloating));
    CHECK(ySinking < start - 1.0f && ySinking < yFloating, "sinking %.3f m, floating %.3f m", double(ySinking),
          double(yFloating));
    CHECK(ySinking > yNoDrag + 1.0f && yNoDrag > yFalling + 1.0f, "sinking %.3f, without drag %.3f, falling %.3f m",
          double(ySinking), double(yNoDrag), double(yFalling));
    CHECK(std::abs(yNoDrag - expectedNoDrag) < 0.01f * std::abs(expectedNoDrag), "without drag %.3f m, expected %.3f",
          double(yNoDrag), double(expectedNoDrag));
    CHECK(std::abs(yFalling - expectedFalling) < 0.01f * std::abs(expectedFalling), "free fall %.3f m, expected %.3f",
          double(yFalling), double(expectedFalling));
    CHECK(speed > 0.5f * terminal && speed < terminal, "%.3f m/s, terminal %.3f", double(speed), double(terminal));
    CHECK(buoyancy.submerged(sinking) == 1.0f, "%.3f under water", double(buoyancy.submerged(sinking)));
    CHECK(yFloating > start, "the light raft at %.3f m", double(yFloating));
}

// The surface raised by 1 m lifts a floating raft by 1 m. The raft may sleep: it has come to rest and sleeps when the
// water rises, which wakes it. Jolt puts a body to sleep that stays within 1.5 cm for half a second, so a raft that
// may sleep stops up to about 2 cm from its place.
QUENCH_TEST(physics_buoyancy_follows_surface) {
    PhysicsWorld world(nullptr);
    const JPH::BodyID raft = addBox(world, {.damping = 2.0f, .allowSleeping = true});
    Buoyancy buoyancy;
    buoyancy.add(raft);
    run(world, buoyancy, flat(0.0f), 3.0);
    const float before = heightOf(world, raft);
    const bool asleep = !world.bodies().IsActive(raft);
    run(world, buoyancy, flat(1.0f), kStep);
    const bool woke = world.bodies().IsActive(raft);
    const float under = buoyancy.submerged(raft);
    run(world, buoyancy, flat(1.0f), 8.0);
    const float after = heightOf(world, raft);
    std::printf("    at rest %.5f m (asleep: %d); the water 1 m higher: awake %d, %.2f under water, at rest %.5f m, "
                "lifted by %.5f m\n",
                double(before), int(asleep), int(woke), double(under), double(after), double(after - before));
    CHECK(asleep && woke, "asleep before %d, awake after %d", int(asleep), int(woke));
    CHECK(under == 1.0f, "%.3f under water", double(under));
    CHECK(std::abs(after - before - 1.0f) < 0.03f, "lifted by %.5f m", double(after - before));
}

// Water that rises along x by tan(10 degrees): a long flat box with a footprint turns until it lies in the plane of
// the water, one without a footprint, whose one sample says "level", stays level. The buoyancy pushes straight up,
// so neither is pushed down the slope.
QUENCH_TEST(physics_buoyancy_tilted_surface) {
    PhysicsWorld world(nullptr);
    const glm::vec3 plank(2.0f, 0.2f, 0.5f);
    const JPH::BodyID fitted = addBox(world, {.halfExtent = plank, .damping = 2.0f});
    const JPH::BodyID level = addBox(world, {.halfExtent = plank, .position = {0.0f, 0.0f, 10.0f}, .damping = 2.0f});
    Buoyancy buoyancy;
    buoyancy.add(fitted, {.footprint = 2.0f});
    buoyancy.add(level);
    const float slope = std::tan(glm::radians(10.0f));
    const glm::vec3 normal = glm::normalize(glm::vec3(-slope, 1.0f, 0.0f));
    const auto tilt = [&](JPH::BodyID body) {
        const JPH::Vec3 up = world.bodies().GetRotation(body) * JPH::Vec3::sAxisY();
        return glm::degrees(std::acos(std::min(1.0f, glm::dot(glm::vec3(up.GetX(), up.GetY(), up.GetZ()), normal))));
    };
    const float before = tilt(fitted);
    run(world, buoyancy, [slope](glm::vec3 p) { return Buoyancy::Water{.height = slope * p.x}; }, 8.0);
    const JPH::RVec3 at = world.bodies().GetCenterOfMassPosition(fitted);
    std::printf("    the box's up axis against the water's normal: %.3f degrees before, %.3f after 8 s (without a "
                "footprint %.3f); centre at x = %.4f m, y = %.4f m, %.4f under water\n",
                double(before), double(tilt(fitted)), double(tilt(level)), double(at.GetX()), double(at.GetY()),
                double(buoyancy.submerged(fitted)));
    CHECK(std::abs(before - 10.0f) < 0.01f, "%.3f degrees at the start", double(before));
    CHECK(tilt(fitted) < 0.5f, "%.3f degrees from the water's normal", double(tilt(fitted)));
    CHECK(std::abs(tilt(level) - 10.0f) < 0.1f, "without a footprint: %.3f degrees", double(tilt(level)));
    CHECK(std::abs(float(at.GetX())) < 0.05f && std::abs(float(at.GetY())) < 0.02f, "centre at %.4f, %.4f m",
          double(at.GetX()), double(at.GetY()));
    CHECK(std::abs(buoyancy.submerged(fitted) - 0.5f) < 0.01f, "%.4f under water", double(buoyancy.submerged(fitted)));
}

// Only the bodies added feel the water: one that was never added and one that was removed fall alike, a static body
// and a body that left the world (and then stopped existing) are skipped.
QUENCH_TEST(physics_buoyancy_chosen_bodies) {
    PhysicsWorld world(nullptr);
    const auto under = [&](float x) { return addBox(world, {.position = {x, -1.0f, 0.0f}}); };
    const JPH::BodyID added = under(0.0f), never = under(10.0f), removed = under(20.0f), gone = under(30.0f);
    const JPH::BodyID fixed = world.bodies().CreateAndAddBody(
        JPH::BodyCreationSettings(new JPH::BoxShape(JPH::Vec3(1.0f, 0.5f, 1.0f)), JPH::RVec3(40.0f, -1.0f, 0.0f),
                                  JPH::Quat::sIdentity(), JPH::EMotionType::Static, PhysicsLayers::kStatic),
        JPH::EActivation::DontActivate);
    Buoyancy buoyancy;
    buoyancy.add(added);
    buoyancy.add(removed);
    buoyancy.add(gone);
    buoyancy.add(gone, {.linearDrag = 1.0f});
    buoyancy.add(fixed);
    CHECK(buoyancy.size() == 4, "%zu bodies", buoyancy.size());
    CHECK(buoyancy.remove(removed) && !buoyancy.remove(removed) && buoyancy.size() == 3, "remove");
    world.bodies().RemoveBody(gone);
    run(world, buoyancy, flat(0.0f), 1.0);
    const float yGone = heightOf(world, gone);
    world.bodies().DestroyBody(gone);
    run(world, buoyancy, flat(0.0f), 1.0);
    const float yAdded = heightOf(world, added), yNever = heightOf(world, never), yRemoved = heightOf(world, removed);
    std::printf("    after 2 s from y = -1 m: added %.3f m (%.3f under water), never added %.3f m, removed %.3f m; "
                "out of the world %.3f m\n",
                double(yAdded), double(buoyancy.submerged(added)), double(yNever), double(yRemoved), double(yGone));
    CHECK(yAdded > -1.0f && buoyancy.submerged(added) > 0.0f, "added: %.3f m", double(yAdded));
    CHECK(yNever < -15.0f && yRemoved == yNever, "never added %.3f m, removed %.3f m", double(yNever),
          double(yRemoved));
    CHECK(yGone == -1.0f, "the body out of the world moved to %.3f m", double(yGone));
    CHECK(heightOf(world, fixed) == -1.0f, "the static body moved");
    CHECK(buoyancy.submerged(never) == 0.0f && buoyancy.submerged(removed) == 0.0f &&
              buoyancy.submerged(gone) == 0.0f && buoyancy.submerged(fixed) == 0.0f,
          "under water: %.2f %.2f %.2f %.2f", double(buoyancy.submerged(never)), double(buoyancy.submerged(removed)),
          double(buoyancy.submerged(gone)), double(buoyancy.submerged(fixed)));
    buoyancy.clear();
    CHECK(buoyancy.size() == 0 && buoyancy.submerged(added) == 0.0f, "clear");
}

// Without a factor the buoyancy is from the shape's volume and the body's mass: a raft of 700 kg/m^3 rests with
// 700 / 1025 of it under sea water, as with the factor 1025 / 700 named, and with 0.7 under fresh water.
QUENCH_TEST(physics_buoyancy_from_mass) {
    PhysicsWorld world(nullptr);
    const float density = 700.0f;
    const auto raft = [&](float x) {
        return addBox(world, {.position = {x, 0.0f, 0.0f}, .density = density, .damping = 2.0f});
    };
    const JPH::BodyID fromMass = raft(0.0f), named = raft(10.0f), fresh = raft(20.0f);
    Buoyancy sea, lake;
    sea.add(fromMass);
    sea.add(named, {.buoyancy = kRho / density});
    lake.add(fresh);
    const auto water = flat(0.0f);
    for (int i = 0; i < 8 * 120; ++i) {
        sea.apply(world, water, kStep);
        lake.apply(world, water, kStep, 1000.0f);
        world.step(kStep);
    }
    const float yMass = heightOf(world, fromMass), yNamed = heightOf(world, named), yFresh = heightOf(world, fresh);
    const float expected = 0.5f - density / kRho, expectedFresh = 0.5f - density / 1000.0f;
    std::printf("    after 8 s: from the mass %.5f m, the factor named %.5f m (expected %.5f), fresh water %.5f m "
                "(expected %.5f); under water %.4f, %.4f, %.4f\n",
                double(yMass), double(yNamed), double(expected), double(yFresh), double(expectedFresh),
                double(sea.submerged(fromMass)), double(sea.submerged(named)), double(lake.submerged(fresh)));
    CHECK(std::abs(yMass - yNamed) < 0.0005f, "from the mass %.5f m, named %.5f m", double(yMass), double(yNamed));
    CHECK(std::abs(yMass - expected) < 0.002f, "%.5f m, expected %.5f", double(yMass), double(expected));
    CHECK(std::abs(yFresh - expectedFresh) < 0.002f, "fresh water: %.5f m, expected %.5f", double(yFresh),
          double(expectedFresh));
    CHECK(std::abs(sea.submerged(fromMass) - density / kRho) < 0.002f, "%.4f under water",
          double(sea.submerged(fromMass)));
}

// A current carries a floating raft that was at rest: the water's velocity w against the raft's falls as
// 1 / (1 / w + k t), k = rho Cd A / (2 m), with A the 2 m^2 of the raft's whole side (Jolt takes the bounding box,
// also above the water).
QUENCH_TEST(physics_buoyancy_current) {
    PhysicsWorld world(nullptr);
    const JPH::BodyID raft = addBox(world, {});
    Buoyancy buoyancy;
    buoyancy.add(raft, {.footprint = 1.0f});
    constexpr float kCurrent = 1.0f;
    const auto water = [](glm::vec3) { return Buoyancy::Water{.velocity = {kCurrent, 0.0f, 0.0f}}; };
    run(world, buoyancy, water, kStep);
    const float first = world.bodies().GetLinearVelocity(raft).GetX();
    run(world, buoyancy, water, 4.0 - double(kStep));
    const float k = 0.5f * kRho * 0.5f * 2.0f / (0.5f * kRho * 4.0f);
    const float expected = kCurrent - 1.0f / (1.0f / kCurrent + k * 4.0f);
    const JPH::Vec3 v = world.bodies().GetLinearVelocity(raft);
    std::printf("    in a current of %.1f m/s: %.5f m/s after one step, %.4f m/s after 4 s (expected %.4f), y = %.4f "
                "m, vertical speed %.4f m/s\n",
                double(kCurrent), double(first), double(v.GetX()), double(expected), double(heightOf(world, raft)),
                double(v.GetY()));
    CHECK(first > 0.0f, "the raft does not start: %.6f m/s", double(first));
    CHECK(std::abs(v.GetX() - expected) < 0.05f * expected, "%.4f m/s, expected %.4f", double(v.GetX()),
          double(expected));
    CHECK(std::abs(heightOf(world, raft)) < 0.02f, "y = %.4f m", double(heightOf(world, raft)));
}

// A sleeping body wakes when its lift changes by more than 1% of its weight: a raft asleep on still water sleeps on
// when the water rises by 2 mm (0.4%), wakes when it rises by 2 cm, and wakes and falls when the water leaves it. A
// body that was never awake in the water wakes at once.
QUENCH_TEST(physics_buoyancy_sleep) {
    PhysicsWorld world(nullptr);
    const BoxDesc resting{.damping = 2.0f, .allowSleeping = true};
    const JPH::BodyID raft = addBox(world, resting);
    Buoyancy buoyancy;
    buoyancy.add(raft);
    run(world, buoyancy, flat(0.0f), 2.0);
    const bool asleep = !world.bodies().IsActive(raft);
    run(world, buoyancy, flat(0.002f), 0.5);
    const bool ripple = world.bodies().IsActive(raft);
    run(world, buoyancy, flat(0.02f), kStep);
    const bool wave = world.bodies().IsActive(raft);
    run(world, buoyancy, flat(0.02f), 4.0);
    const float lifted = heightOf(world, raft);
    const bool asleepAgain = !world.bodies().IsActive(raft);
    run(world, buoyancy, flat(-5.0f), 0.5);
    const float dropped = heightOf(world, raft);
    std::printf("    asleep after 2 s: %d; awake with the water 2 mm higher: %d, 2 cm higher: %d (at rest %.4f m, "
                "asleep again: %d); the water gone for 0.5 s: y = %.3f m, %.2f under water\n",
                int(asleep), int(ripple), int(wave), double(lifted), int(asleepAgain), double(dropped),
                double(buoyancy.submerged(raft)));
    CHECK(asleep && !ripple && wave, "asleep %d, awake after 2 mm %d, after 2 cm %d", int(asleep), int(ripple),
          int(wave));
    CHECK(lifted > 0.002f && lifted < 0.04f, "at rest at %.4f m", double(lifted));
    CHECK(asleepAgain && dropped < -0.5f && buoyancy.submerged(raft) == 0.0f, "asleep again %d, y = %.3f m",
          int(asleepAgain), double(dropped));

    BoxDesc sleeper = resting;
    sleeper.position = {10.0f, -0.2f, 0.0f};
    sleeper.activation = JPH::EActivation::DontActivate;
    const JPH::BodyID created = addBox(world, sleeper);
    sleeper.position = {20.0f, 5.0f, 0.0f};
    const JPH::BodyID dry = addBox(world, sleeper);
    Buoyancy fresh;
    fresh.add(created);
    fresh.add(dry);
    fresh.apply(world, flat(0.0f), kStep);
    CHECK(world.bodies().IsActive(created) && !world.bodies().IsActive(dry),
          "created asleep in the water: awake %d; "
          "above it: awake %d",
          int(world.bodies().IsActive(created)), int(world.bodies().IsActive(dry)));
}
