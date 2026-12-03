#include <quench/physics/Buoyancy.h>

#include <quench/core/Assert.h>
#include <quench/core/Log.h>

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyLock.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace quench {

namespace {

// The plane of the water under a body: a point of it above the body's centre of mass, its unit normal (up) and the
// water's velocity.
struct Plane {
    float height = 0.0f;
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec3 velocity{0.0f};
};

Plane planeAt(const std::function<Buoyancy::Water(glm::vec3)>& waterAt, glm::vec3 centre, float footprint) {
    const Buoyancy::Water middle = waterAt(centre);
    Plane plane{middle.height, middle.normal, middle.velocity};
    if (footprint > 0.0f) {
        // The least squares plane through the five heights: with the samples on a cross its height at the centre is
        // their mean and its slopes are the differences across the cross.
        const Buoyancy::Water xPlus = waterAt(centre + glm::vec3(footprint, 0.0f, 0.0f));
        const Buoyancy::Water xMinus = waterAt(centre - glm::vec3(footprint, 0.0f, 0.0f));
        const Buoyancy::Water zPlus = waterAt(centre + glm::vec3(0.0f, 0.0f, footprint));
        const Buoyancy::Water zMinus = waterAt(centre - glm::vec3(0.0f, 0.0f, footprint));
        plane.height = (middle.height + xPlus.height + xMinus.height + zPlus.height + zMinus.height) / 5.0f;
        plane.normal = glm::vec3((xMinus.height - xPlus.height) / (2.0f * footprint), 1.0f,
                                 (zMinus.height - zPlus.height) / (2.0f * footprint));
        plane.velocity = (middle.velocity + xPlus.velocity + xMinus.velocity + zPlus.velocity + zMinus.velocity) / 5.0f;
    }
    // A normal that does not point up (or is not a number) is no surface to float on: level water instead.
    const float length = glm::length(plane.normal);
    plane.normal = length > 0.0f && plane.normal.y > 0.0f ? plane.normal / length : glm::vec3(0.0f, 1.0f, 0.0f);
    return plane;
}

} // namespace

void Buoyancy::add(JPH::BodyID body, const BodyDesc& desc) {
    BodyDesc d = desc;
    d.linearDrag = std::max(d.linearDrag, 0.0f);
    d.angularDrag = std::max(d.angularDrag, 0.0f);
    d.buoyancy = std::max(d.buoyancy, 0.0f);
    d.footprint = std::max(d.footprint, 0.0f);
    for (Entry& e : m_bodies)
        if (e.body == body) {
            e.desc = d;
            return;
        }
    m_bodies.push_back({body, d, 0.0f, 0.0f});
}

bool Buoyancy::remove(JPH::BodyID body) {
    return std::erase_if(m_bodies, [body](const Entry& e) { return e.body == body; }) > 0;
}

float Buoyancy::submerged(JPH::BodyID body) const {
    for (const Entry& e : m_bodies)
        if (e.body == body) return e.submerged;
    return 0.0f;
}

void Buoyancy::apply(PhysicsWorld& world, const std::function<Water(glm::vec3 position)>& waterAt, float dt,
                     float waterDensity) {
    QUENCH_ASSERT(bool(waterAt), "Buoyancy::apply needs the water");
    if (!waterAt || !(dt > 0.0f)) return;
    const JPH::BodyLockInterfaceNoLock& locks = world.system().GetBodyLockInterfaceNoLock();
    const JPH::Vec3 gravity = world.system().GetGravity();
    for (Entry& e : m_bodies) {
        e.submerged = 0.0f;
        JPH::BodyLockWrite lock(locks, e.body);
        if (!lock.Succeeded()) continue;
        JPH::Body& body = lock.GetBody();
        if (!body.IsInBroadPhase() || !body.IsDynamic() || !body.IsRigidBody() || body.GetShape()->MustBeStatic())
            continue;
        JPH::MotionProperties& motion = *body.GetMotionProperties();
        const float inverseMass = motion.GetInverseMass();
        if (!(inverseMass > 0.0f)) continue;

        const JPH::RVec3 c = body.GetCenterOfMassPosition();
        const Plane plane =
            planeAt(waterAt, glm::vec3(float(c.GetX()), float(c.GetY()), float(c.GetZ())), e.desc.footprint);
        if (!std::isfinite(plane.height) || !std::isfinite(glm::dot(plane.velocity, plane.velocity))) {
            static log::Throttle throttle(1.0);
            if (throttle.allow())
                log::warning("physics", "Buoyancy: the water at ({}, {}) is not a number, body {} skipped ({} more)",
                             float(c.GetX()), float(c.GetZ()), e.body.GetIndex(), throttle.takeSuppressed());
            continue;
        }
        float volume = 0.0f, under = 0.0f;
        JPH::Vec3 centreOfBuoyancy = JPH::Vec3::sZero();
        body.GetSubmergedVolume(JPH::RVec3(c.GetX(), JPH::Real(plane.height), c.GetZ()),
                                JPH::Vec3(plane.normal.x, plane.normal.y, plane.normal.z), volume, under,
                                centreOfBuoyancy);
        if (!(volume > 0.0f)) continue;
        e.submerged = std::clamp(under / volume, 0.0f, 1.0f);

        // Jolt's factor is the water's density over the body's mean density (its rho is factor * mass / volume). The
        // body's density is from the shape's own volume: `volume` is the bounding box's for some shapes.
        const float factor =
            e.desc.buoyancy > 0.0f ? e.desc.buoyancy : waterDensity * body.GetShape()->GetVolume() * inverseMass;
        const float lift = factor * e.submerged;
        if (!body.IsActive()) {
            if (std::abs(lift - e.restLift) <= kWakeShare) continue;
            world.system().GetBodyInterfaceNoLock().ActivateBody(e.body);
        }
        e.restLift = lift;
        if (!(under > 0.0f)) continue;

        // Jolt limits the drag's change of the velocity to the body's own speed, which keeps the drag from turning a
        // body around in still water but would leave a body at rest in a current where it is. So the impulse is
        // taken in the water's frame: the body's velocity against the water, and no fluid velocity.
        const JPH::Vec3 current(plane.velocity.x, plane.velocity.y, plane.velocity.z);
        motion.SetLinearVelocityClamped(motion.GetLinearVelocity() - current);
        body.ApplyBuoyancyImpulse(volume, under, centreOfBuoyancy, factor, e.desc.linearDrag, e.desc.angularDrag,
                                  JPH::Vec3::sZero(), gravity, dt);
        motion.SetLinearVelocityClamped(motion.GetLinearVelocity() + current);
    }
}

} // namespace quench
