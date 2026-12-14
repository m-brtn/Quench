#pragma once

#include <quench/physics/Buoyancy.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace demo::yacht {
inline constexpr glm::vec3 half{3.85f, 1.18f, 18.5f};
inline constexpr float mass = 315000.f;
inline constexpr float draft = mass / (quench::Buoyancy::kWaterDensity * 4.f * half.x * half.z);

// Components are elevation at midships (m), forward slope and starboard slope.
// Fit the three together over the waterline. The entry narrows towards the bow,
// so the centre of flotation is aft of the origin.
template <class Sample>
glm::vec3 waterplane(Sample sample) {
    float area = 0, first = 0, second = 0, level = 0, moment = 0, beamMoment = 0, beamSecond = 0;
    float stern = 0;
    for (int i = -6; i <= 6; ++i) {
        const float x = 3.f * float(i);
        const float w = i == 6 ? 1.f : i == 5 ? 2.2f : i == 4 ? 3.1f : i == 3 || i == -6 ? 3.6f : half.x;
        const float port = sample(x, -w), starboard = sample(x, w);
        const float h = (port + 2.f * sample(x, 0) + starboard) * 0.25f;
        area += w;
        first += w * x;
        second += w * x * x;
        level += w * h;
        moment += w * x * h;
        beamMoment += w * w * (starboard - port) * 0.5f;
        beamSecond += w * w * w;
        if (i == -6) stern = h;
    }
    const float pitch = (area * moment - first * level) / (area * second - first * first);
    const float height = (level - first * pitch) / area;
    // The broad transom and swim step pick up reserve buoyancy as a crest
    // overtakes the stern. Split the support into heave and a moment about midships.
    const float excess = std::max(0.f, stern - (height - 18.f * pitch));
    const float support = 0.42f * excess * glm::smoothstep(0.f, 0.18f, excess);
    return {height + support, pitch - support / 18.f, beamMoment / beamSecond};
}

struct Ride {
    double time = -1;
    glm::vec3 target{}, pose{}, speed{};

    // Linearised hydrostatic response for a mooring (no free surge or yaw).
    // Damp relative to the moving surface so a long swell can lift the hull.
    glm::vec3 moored(glm::vec3 water, double now) {
        const double elapsed = now - time;
        if (time < 0 || elapsed < 0 || elapsed > 0.5) {
            pose = water;
            speed = {};
        } else if (elapsed > 1e-6) {
            const int count = int(std::ceil(elapsed * 120));
            const float dt = float(elapsed) / count;
            const auto rate = (water - target) / float(elapsed);
            const float stiffness = 9.81f / draft;
            const glm::vec3 spring = stiffness * glm::vec3(1.f, 0.95f, 0.45f);
            const glm::vec3 damping = 1.85f * glm::sqrt(spring);
            for (int i = 1; i <= count; ++i) {
                const auto surface = glm::mix(target, water, float(i) / count);
                speed += dt * (spring * (surface - pose) + damping * (0.72f * rate - speed));
                pose += dt * speed;
            }
        }
        target = water;
        time = now;
        return pose;
    }
};
} // namespace demo::yacht
