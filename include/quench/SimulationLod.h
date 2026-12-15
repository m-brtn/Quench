#pragma once

// A conservative view for scheduling optional simulation work, independent of the renderer.
// The default view (and an invalid projection) keeps everything active.
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec3.hpp>

#include <array>
#include <cmath>

namespace quench {

class SimulationView {
public:
    SimulationView() = default;

    // Rigid right-handed view looking down -Z. Angles in radians. A guard band wakes objects before entry.
    SimulationView(const glm::mat4& view, float fovY, float aspect, float padding = 0.16f, float nearRange = 0.f) {
        if (!(fovY > 0 && fovY < 3.141593f && aspect > 0 && padding >= 0 && nearRange >= 0)) return;
        const float y = fovY * 0.5f;
        const float x = std::atan(std::tan(y) * aspect);
        if (!(x + padding < 1.5707963f && y + padding < 1.5707963f)) return;
        const auto axes = glm::transpose(glm::mat3(view));
        m_eye = -(axes * glm::vec3(view[3]));
        m_fovY = fovY;
        m_near = nearRange;
        const auto forward = -axes[2];
        for (int i = 0; i < 2; ++i) {
            const float a = (i == 0 ? x : y) + padding;
            const auto center = forward * std::sin(a);
            const auto side = axes[i] * std::cos(a);
            m_normals[2 * i] = center + side;
            m_normals[2 * i + 1] = center - side;
        }
        m_enabled = true;
    }

    glm::vec3 eye() const { return m_eye; }
    float fovY() const { return m_fovY; }
    bool enabled() const { return m_enabled; }

    // Test a sphere or its entire sweep, e.g. towards its shadow or along predicted motion.
    // Reject only if a single plane separates both ends from the guarded view.
    bool relevant(glm::vec3 center, float radius, glm::vec3 sweep = {}) const {
        if (!m_enabled || !(radius >= 0)) return true;
        const auto delta = center - m_eye;
        const float keep = m_near + radius;
        if (glm::dot(delta, delta) <= keep * keep) return true;
        for (auto normal : m_normals) {
            const float d = glm::dot(normal, delta);
            if (d < -radius && d + glm::dot(normal, sweep) < -radius) return false;
        }
        return true;
    }

private:
    std::array<glm::vec3, 4> m_normals{};
    glm::vec3 m_eye{};
    float m_fovY = 1.f, m_near = 0.f;
    bool m_enabled = false;
};

// One clock per decorative object. Call every frame with absolute simulation time.
// A zero background frequency holds the last sample. Never skip an authoritative physics tick.
struct SimulationClock {
    double last = 0;
    bool initialized = false;

    bool due(double now, bool relevant, double backgroundHz) {
        if (backgroundHz >= 0 && initialized && !relevant && now >= last &&
            (backgroundHz == 0 || (now - last) * backgroundHz < 1.0))
            return false;
        initialized = true;
        last = now;
        return true;
    }
};

} // namespace quench
