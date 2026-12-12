#pragma once

#include <quench/core/Jobs.h>
#include <quench/core/Result.h>
#include <quench/physics/Buoyancy.h>
#include <quench/physics/PhysicsWorld.h>
#include <quench/physics/WindDrag.h>
#include <quench/render/Scene.h>
#include <quench/water/Water.h>
#include <quench/weather/Weather.h>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec2.hpp>

#include <array>
#include <memory>

namespace quench::render {
class Renderer;
} // namespace quench::render

namespace squall {

// An air mattress and a swim ring adrift in the pool. They float on the pool's long waves (the basin's own, evaluated
// on the CPU as the renderer draws them), the wind pushes them and, in strong gusts, lifts them off the water like
// plates: they fly, land on the court's floor (its deck, a step or a terrace) and slide on, stopped by the pool's
// walls, the steps, the planters, the hedges, the furniture and the court's edge. With them, a nearly empty drink can
// on a side table: it stands in a breeze, and a squall's gusts knock it over and roll it away across the floor.
class PoolFloats {
public:
    quench::Result<void> create(quench::render::Scene& scene, quench::render::Renderer& renderer,
                                quench::JobSystem& jobs);
    // The pool's water after a change of the weather or the time: its waves. A float the wind left out of the pool is
    // put back in it.
    void setWater(const quench::water::WaterDesc& water);
    // One fixed step: the waves at the weather's time, the water's and the wind's push, the walls.
    void update(const quench::weather::Weather& weather, float dt);
    // Once a frame: the floats drawn between their last two steps (App::alpha()).
    void draw(quench::render::Scene& scene, float alpha);

    // For checks: how far the mattress has gone downwind since it was put in the water (m), how many of the floats
    // lie in the pool on its surface, and how many times the wind has torn one out of the water.
    float mattressDrift() const;
    int afloat() const;
    int flights() const { return m_flights; }
    // How far the drink can is from where it stands on its table (m).
    float canAdrift() const;
    // Of the mattress (0), the ring (1) or the can (2): where its body's middle is, how high its lowest point is over
    // what it would lie on there (the pool's water, else the court's floor or the garden's soil; about 0 for one that
    // lies on the floor, more for one on a planter, a chaise or in the air) and how fast it moves (m/s).
    glm::vec3 position(int which) const;
    float clearance(int which) const;
    float speed(int which) const;
    // The static bodies the court is in the floats' physics (the world holds 2048 at most).
    int courtBodies() const { return m_courtBodies; }
    // How many bodies of that physics a point lies inside: 0 for a place that is clear of the court's walls, planters
    // and furniture.
    int bodiesAt(glm::vec3 point) const;

private:
    struct Float {
        quench::render::InstanceId instance{};
        JPH::BodyID body;
        glm::vec3 start{0.0f};
        float startYaw = 0.0f;
        float halfHeight = 0.0f; // of its body (m)
        float rest = 0.0f;       // the height of the body's centre over the water's surface when it floats at rest (m)
        float settle = 0.0f;     // 1/s: how fast the water damps its bobbing and tilting (near critical damping)
        float water = 0.0f;      // the water's height under it at the last step (m)
        // The wind on it as on a flat plate: its area (m^2), its half extents along its x and z axes (m), how hard
        // the air passing over its bulge draws it up near the water or the deck (a lift coefficient) and how hard it
        // drags along its face at its ridges and folds (a coefficient of the wind's pressure).
        float area = 0.0f;
        glm::vec2 halfExtent{0.0f};
        float suction = 0.0f;
        float skin = 0.0f;
        bool wet = true; // in the water since it was last torn out of it
        // Its pose at the last two steps, which a frame is drawn between; teleport: no motion between them.
        glm::vec3 from{0.0f}, to{0.0f};
        glm::quat turnedFrom{1.0f, 0.0f, 0.0f, 0.0f}, turnedTo{1.0f, 0.0f, 0.0f, 0.0f};
        bool teleport = true;
    };
    void reset(Float& f);
    float waterHeight(glm::vec2 xz) const;
    // What a float lies on at a place, or would: the water in the pool, the court's floor elsewhere.
    float supportAt(glm::vec2 xz) const;
    // Whether something at that place has left the court: past its outline or under the garden.
    bool lost(glm::vec3 p) const;
    const Float& thing(int which) const;
    // The body's pose as the latest step left it; teleport: the step before is the same.
    void read(Float& f, bool teleport);
    // The pool's walls, the court's floors, steps, planters and edge and what stands on them, as static bodies.
    void addCourt();

    std::unique_ptr<quench::PhysicsWorld> m_world;
    quench::Buoyancy m_buoyancy;
    quench::WindDrag m_drag;
    quench::water::WaterDesc m_water{};
    quench::water::Waves m_waves;
    quench::water::Surface m_surface;
    std::array<Float, 2> m_floats{};
    Float m_can{};
    int m_flights = 0;
    int m_courtBodies = 0;
};

} // namespace squall
