#pragma once

#include <quench/render/Scene.h>

#include <vector>

namespace squall {

class Vegetation {
public:
    quench::Result<void> create(quench::render::Renderer& renderer, quench::render::Scene& scene);
    void update(quench::render::Scene& scene, const quench::weather::Weather& weather, float dt);

private:
    struct Plant {
        quench::render::InstanceId instance;
        quench::render::InstanceId stem;
        glm::vec3 crown;
        glm::vec2 stemWind{};
        glm::vec2 leafWind{};
    };
    std::vector<Plant> m_plants;
    bool m_firstUpdate = true;
};

} // namespace squall
