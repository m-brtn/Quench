#pragma once

#include <quench/render/Scene.h>

#include <array>
#include <cmath>
#include <vector>

namespace squall {

class Festoon {
public:
    quench::Result<void> create(quench::render::Scene& scene);
    void update(quench::render::Scene& scene, const quench::weather::Weather& weather, float dt);
    // Metres along the east span's local transverse axis, measured at the lowest point of its cable.
    float eastDeflection() const {
        const auto& east = m_spans.back();
        return (east.midpoint.y - east.frame[3].y) * std::sin(east.angle);
    }

private:
    struct Lamp {
        quench::render::LightId light;
        glm::vec3 center;
    };
    struct Span {
        glm::mat4 frame{1.0f};
        glm::vec3 midpoint{};
        quench::render::InstanceId cable;
        quench::render::InstanceId glass;
        std::vector<Lamp> lamps;
        float angle = 0.0f;
        float velocity = 0.0f;
        float frequency = 0.0f;
    };
    std::array<Span, 2> m_spans;
    bool m_firstUpdate = true;
};

} // namespace squall
