#pragma once

#include <quench/weather/Weather.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace quench::weather {

enum class TreeKind { Palm, Broadleaf, Mangrove };

struct TreeWind {
    float bend = 0;       // radians at the top of the stem
    float crownSpeed = 0; // m/s for branches and foliage
};

// Construct once per simulation step. Keep one TreeWind per tree across mesh changes.
// Wind.hlsli applies the result to every part of the tree, including its shadow.
class TreeWindResponse {
public:
    TreeWindResponse(const Weather& weather, float dt)
        : m_trunk(-std::expm1(-1.25f * std::max(dt, 0.f))), m_leaf(-std::expm1(-6.7f * std::max(dt, 0.f))),
          m_gale(glm::smoothstep(9.f, 20.f, glm::length(weather.meanWindAt({0, 10, 0})))),
          m_phase(float(std::fmod(weather.time(), 4.0)) * 1.570796327f) {}

    // Horizontal speed at the crown in m/s, phase in radians, detail from 0 to 1.
    TreeWind step(TreeWind previous, float speed, TreeKind kind = TreeKind::Palm, float phase = 0,
                  float detail = 1) const {
        if (speed <= 0) return {};
        speed = std::min(speed, 32.f);
        const float gust = std::sin(m_phase + phase);
        const float breeze = speed * glm::mix(1.f + .38f * gust, 2.25f + 1.53f * gust, std::clamp(detail, 0.f, 1.f));
        const float flex = kind == TreeKind::Mangrove ? .38f : kind == TreeKind::Broadleaf ? .62f : 1.f;
        const float angle = bend(speed, breeze, flex * (1.f + .21f * gust));
        return {glm::mix(previous.bend, angle, m_trunk), glm::mix(previous.crownSpeed, speed * 1.24f, m_leaf)};
    }

    // For palms with their own frond animation, filter both loads in m/s before converting the stem to radians.
    glm::vec2 filterLoads(glm::vec2 previous, float speed, bool snap = false) const {
        if (speed <= 0) return {};
        if (snap) return glm::vec2(speed);
        return glm::mix(previous, glm::vec2(speed), glm::vec2(m_trunk, m_leaf));
    }

    float palmBend(float load) const { return bend(load, load, 1.f); }

private:
    float bend(float speed, float breeze, float flexibility) const {
        return std::min(.32f, glm::mix(.0016f * breeze, .0095f * speed * flexibility, m_gale));
    }
    float m_trunk, m_leaf, m_gale, m_phase;
};

} // namespace quench::weather
