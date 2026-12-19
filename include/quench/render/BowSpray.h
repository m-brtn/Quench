#pragma once

#include <quench/render/Scene.h>

#include <array>
#include <cstdint>
#include <functional>

namespace quench::render {

// Reference hulls are 6.4 m, 14.6 m and 40 m respectively. Adjust scale for similar hulls.
enum class BowSprayProfile { Runabout, Planing, Displacement };

struct BowSprayInput {
    BowSprayProfile profile = BowSprayProfile::Planing;
    glm::mat4 hull{1.f}; // rigid pose at the design waterline, bow along local -Z
    float speed = 0.f;   // signed m/s through the water
    float dt = 0.f;      // elapsed simulation seconds
    float density = 1.f; // multiplies the number of airborne drops
    bool enabled = true;
    bool jumped = false;  // reset history after a teleport or clock jump
    glm::vec3 scale{1.f}; // positive beam, height and length factors
};

// One per moving hull. Scene owns the handles. Register the shader once per renderer.
// The air layer follows the two shoulders while the wake map handles foam on the water.
class BowSpray {
public:
    static Result<SurfaceId> addSurface(Renderer& renderer);
    // Matching foam footprint for Scene::addWake. The caller can tune it to the waterline.
    static WakeDesc wakeDesc(BowSprayProfile profile, glm::vec3 scale = glm::vec3(1.f));
    // A null surface enables just the particles. The budget is per side.
    Result<void> create(Scene& scene, SurfaceId surface, std::uint32_t maxDropsPerSide = 3072);
    void remove(Scene& scene);
    void reset(Scene& scene); // hide both crests and discard the history, retaining the resources

    // Sample absolute world Y at XZ. Returns port and starboard loads for Scene::setWakeWithLoads.
    glm::vec2 update(Scene& scene, const BowSprayInput& input, const std::function<float(glm::vec2)>& height);
    // Once per rendered frame after update and the final camera move. Queue drops only on the air side.
    void finishFrame(Scene& scene, bool submerged);
    int sheets() const;
    std::uint32_t drops(const Scene& scene) const;

private:
    struct Chine {
        InstanceId sheet{};
        ParticleSystemId particles{};
        float rise = 0.f, impact = 0.f, remainder = 0.f, phase = 0.f;
        std::uint32_t seed = 0;
        glm::mat4 pose{1.f};
        float spray = 0.f;
        bool active = false, drawingDrops = false;
        float uniform(float lo, float hi);
    };
    void shed(Scene& scene, Chine& chine, glm::vec2 out);

    MeshId m_mesh{};
    MaterialId m_material{};
    std::array<Chine, 2> m_sides{};
    glm::vec2 m_heading{0.f, -1.f};
    float m_turn = 0.f;
    float m_dt = 0.f, m_speed = 0.f, m_density = 0.f, m_dropScale = 1.f;
    std::uint32_t m_budget = 0;
    bool m_submerged = false, m_running = false;
};

} // namespace quench::render
