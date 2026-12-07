#pragma once

#include <quench/render/Scene.h>

#include <array>

namespace squall {

// Sea grape leaves shed from the windward grove. A small number are airborne at any one time.
class LeafLitter {
public:
    quench::Result<void> create(quench::render::Scene& scene);
    void update(quench::render::Scene& scene, const quench::weather::Weather& weather, float dt);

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
