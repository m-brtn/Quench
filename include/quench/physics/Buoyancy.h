#pragma once

#include <quench/physics/PhysicsWorld.h>

#include <Jolt/Jolt.h>

#include <Jolt/Physics/Body/BodyID.h>

#include <glm/vec3.hpp>

#include <cstddef>
#include <functional>
#include <vector>

namespace quench {

// The water's push on chosen bodies: buoyancy from the part of a body's shape under the surface, and the water's drag
// (Jolt's Body::ApplyBuoyancyImpulse, after "Exact Buoyancy for Polyhedra", Game Programming Gems 6). Only the bodies
// added here feel it: a game picks what floats (a boat, crates, a buoy). The water comes from the game through a
// callback (from water::Surface for the engine's sea): quench_physics does not know the water. Under a body the
// surface is one plane, so a body does not feel waves shorter than itself one by one, and the shape's whole volume
// displaces water (a hull is not filled by a wave that goes over it). The buoyancy pushes straight up, against
// gravity, at the centre of the part under water: a tilted surface turns a body and does not push it sideways.
// Jolt cuts boxes, spheres, convex hulls and compounds of them at the surface exactly; any other convex shape (a
// capsule, a cylinder) is under water by the share of its bounding box. Shapes that only static bodies take (meshes,
// height fields, planes) have no volume and are skipped.
class Buoyancy {
public:
    static constexpr float kWaterDensity = 1025.0f; // kg/m^3: sea water

    // The water at a place: the height of its surface (world y, m) above a world xz, the surface's unit normal there
    // and the water's own velocity (m/s; a current). Its y is how fast the surface rises at this place as the waves
    // pass: BoatDynamics damps a hull's heave and pitch against it.
    struct Water {
        float height = 0.0f;
        glm::vec3 normal{0.0f, 1.0f, 0.0f};
        glm::vec3 velocity{0.0f};
    };

    struct BodyDesc {
        // Jolt's drag factors: the linear one is the drag coefficient of 1/2 rho Cd A |v| v, with A the area of the
        // shape's bounding box facing the flow (all of it, however little is under water) and v the water's velocity
        // against the body's at the centre of the part under water; the angular one slows the body's turning in
        // proportion to the share under water. The drag is quadratic: it stops fast motion and leaves a slow bobbing
        // for long (give the body some linear damping of its own to calm it).
        float linearDrag = 0.5f;
        float angularDrag = 0.05f;
        // The water's density over the body's mean density: 1 floats level with the surface fully under it, 2 floats
        // half under, below 1 sinks. 0: from the shape's volume and the body's mass at `apply`'s water density (a
        // game that gives its bodies made-up masses names the factor instead).
        float buoyancy = 0.0f;
        // 0: one sample at the centre of mass, with the normal the water gives there. > 0: the surface is fitted as a
        // plane through five samples, the centre and four points this far (m) from it along world x and z, which
        // smooths waves shorter than the body (give a hull about half its length); the samples' heights make the
        // plane, their normals are not used, the water's velocity is their mean.
        float footprint = 0.0f;
    };

    // Adding a body again changes its values.
    void add(JPH::BodyID body, const BodyDesc& desc);
    void add(JPH::BodyID body) { add(body, BodyDesc{}); }
    bool remove(JPH::BodyID body);
    void clear() { m_bodies.clear(); }
    std::size_t size() const { return m_bodies.size(); }

    // Before each PhysicsWorld::step, on the thread that steps, with the step's length (s): every added dynamic body
    // that is in the world and touches the water gets its buoyancy and drag for that step, as a change of its
    // velocities (Jolt's buoyancy is an impulse, not a force). `waterAt` is asked at the body's centre of mass (and
    // around it, with a footprint), with the centre's y. A body that is not in the world is skipped. A sleeping body
    // wakes when its lift (the buoyancy over its weight) differs by more than kWakeShare from the lift it had when
    // it was last awake here (0 for a body never seen awake): the surface rose or fell around it. A current alone
    // does not wake it.
    static constexpr float kWakeShare = 0.01f;
    void apply(PhysicsWorld& world, const std::function<Water(glm::vec3 position)>& waterAt, float dt,
               float waterDensity = kWaterDensity);

    // The share of a body's volume that was under water at the last apply (0..1; 0 for a body that was not added or
    // was skipped): for a game's own rules (a splash, a wake).
    float submerged(JPH::BodyID body) const;

private:
    struct Entry {
        JPH::BodyID body;
        BodyDesc desc;
        float submerged = 0.0f;
        float restLift = 0.0f; // the buoyancy over the weight at the last apply that found the body awake
    };
    std::vector<Entry> m_bodies;
};

} // namespace quench
