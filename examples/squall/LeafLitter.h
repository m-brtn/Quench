#pragma once

#include <quench/render/Scene.h>

#include <array>

namespace squall {

// Sea grape leaves shed from the windward grove, past the court's west wall. A small number are airborne at any one
// time; one that comes down to the floor under it (a level of the court, a step, the garden's soil) is shed again.
class LeafLitter {
public:
    quench::Result<void> create(quench::render::Scene& scene);
    void update(quench::render::Scene& scene, const quench::weather::Weather& weather, float dt);
    // For checks: how high the lowest leaf is over the floor under it (m; none is under a floor) and where it is
    // (0 and the origin before the litter is created).
    float lowest() const;
    glm::vec3 lowestLeaf() const;

private:
    struct Leaf {
        quench::render::InstanceId instance;
        glm::vec3 position{};
        glm::vec3 velocity{};
        float roll = 0.0f;
    };
    std::array<Leaf, 17> m_leaves;
};

} // namespace squall
