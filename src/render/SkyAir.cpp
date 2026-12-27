#include "SkyAir.h"

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

// The sky of quench/Sky.hlsli at or above the horizon, for the CPU: each function here is the one of that name there.
namespace quench::render {
namespace {

using glm::vec2;
using glm::vec3;
using glm::vec4;

const vec3 kTwilightLow(1.02f, 0.427f, 0.142f);
const vec3 kTwilightTakes(0.60f, 0.38f, 0.17f);

float luminance(const vec3& c) { return glm::dot(c, vec3(0.2126f, 0.7152f, 0.0722f)); }

float phase(float g, float mu, float least) {
    return (1.0f - g * g) / std::pow(std::max(1.0f + g * g - 2.0f * g * mu, least), 1.5f);
}

float airMass(float y) {
    const float zenith = std::acos(std::clamp(y, 0.0f, 1.0f)) * 57.29578f;
    return 1.0f / (std::max(y, 0.0f) + 0.50572f * std::pow(std::max(96.07995f - zenith, 1e-3f), -1.6364f));
}

vec3 atmosphere(const vec3& dir, const vec3& sun) {
    const vec3 rayleigh(5.8e-3f, 13.5e-3f, 33.1e-3f);
    const vec3 ozone(0.0098f, 0.028f, 0.0013f);
    constexpr float kMie = 3.0e-3f, kRayleighHeight = 8.0f, kMieHeight = 1.2f;
    const float view = airMass(dir.y), toSun = airMass(sun.y);
    const vec3 depth = rayleigh * kRayleighHeight + kMie * 1.1f * kMieHeight;
    const float across = glm::mix(view, std::min(view, 3.0f), glm::smoothstep(0.05f, 0.3f, sun.y));
    const vec3 light = glm::exp(-(depth * 0.35f + ozone) * toSun - ozone * (0.5f * across));
    const float mu = glm::dot(dir, sun);
    return light * (rayleigh * (0.0596831f * (1.0f + mu * mu)) + kMie * 0.0795775f * phase(0.76f, mu, 1e-4f)) /
           (rayleigh + kMie) * (1.0f - glm::exp(-depth * view));
}

vec3 twilightColor(const shader::FrameUniforms& fu) { return {fu.skyHorizon.w, fu.skyAmbient.w, fu.groundAmbient.w}; }

// The cosine of the bearing from the sun, 0 overhead, and how much of the twilight's arch lies there.
float towardSun(const shader::FrameUniforms& fu, const vec3& dir) {
    const vec2 sun(fu.sunDir.x, fu.sunDir.z);
    return glm::dot(vec2(dir.x, dir.z), sun) / std::max(glm::length(sun), 1e-4f);
}
float nearSunset(float toward) {
    const float x = std::clamp(0.5f + 0.5f * toward, 0.0f, 1.0f);
    return x * x * std::sqrt(x);
}

vec4 twilight(const shader::FrameUniforms& fu, const vec3& dir) {
    const float up = std::max(dir.y, 0.0f), toward = towardSun(fu, dir), near = nearSunset(toward);
    const float below = std::clamp(-fu.sunDir.y, 0.0f, 1.0f);
    const float low = up * (1.0f + 11.0f * below);
    const vec3 arch = vec3(0.50f, 0.115f, 0.008f) * std::exp(-17.0f * low) +
                      vec3(0.42f, 0.200f, 0.052f) * std::exp(-6.2f * low) +
                      vec3(0.10f, 0.112f, 0.082f) * std::exp(-2.7f * low);
    const float shadow = 0.075f + 1.3f * below;
    const float over = (up - shadow) / (up > shadow ? 0.16f : 0.07f);
    const vec3 rose =
        vec3(0.105f, 0.040f, 0.046f) * (std::exp(-over * over) * std::clamp(0.35f - 0.65f * toward, 0.0f, 1.0f));
    const float strong = std::clamp(3.0f * fu.skyHorizon.w, 0.0f, 1.0f);
    return {twilightColor(fu) * (arch * near + rose), strong * near * std::exp(-7.0f * up)};
}

vec3 gradientSky(const shader::FrameUniforms& fu, const vec3& dir) {
    const float hasSun = fu.sunDir.w, up = std::clamp(dir.y, 0.0f, 1.0f);
    const float mu = glm::dot(dir, vec3(fu.sunDir));
    const float toward = std::clamp(mu * 0.5f + 0.5f, 0.0f, 1.0f) * hasSun;
    const float band = glm::mix(0.55f, 0.28f, toward * toward);
    vec3 col = glm::mix(vec3(fu.skyHorizon), vec3(fu.skyZenith), std::pow(up, band));
    if (fu.skyHorizon.w > 0.0f) {
        const vec4 light = twilight(fu, dir);
        col = col * glm::mix(vec3(1.0f), kTwilightTakes, light.a) + vec3(light);
    }
    const float glow = phase(0.76f, mu, 1e-4f) / (4.0f * std::numbers::pi_v<float>)*0.10f +
                       0.05f * std::pow(std::clamp(mu, 0.0f, 1.0f), 6.0f) * (1.0f - up);
    return col + vec3(fu.sunGlow) * (hasSun * glow);
}

vec3 hazeLight(const shader::FrameUniforms& fu, const vec3& dir) {
    const float forward = phase(0.55f, glm::dot(dir, vec3(fu.sunDir)), 1e-3f);
    const float near = nearSunset(towardSun(fu, dir) / std::max(glm::length(vec2(dir.x, dir.z)), 1e-3f));
    const vec3 light = vec3(fu.seaHazeColor) * glm::mix(1.0f, forward, fu.seaHaze.z * fu.sunDir.w);
    const vec3 left = glm::mix(vec3(1.0f), kTwilightTakes, near * std::clamp(3.0f * fu.skyHorizon.w, 0.0f, 1.0f));
    return (light * left + twilightColor(fu) * kTwilightLow * near) * std::exp(-3.5f * std::max(dir.y, 0.0f));
}

vec3 skyRadiance(const shader::FrameUniforms& fu, const vec3& dir) {
    const vec3 gradient = gradientSky(fu, dir);
    vec3 col = gradient;
    if (const float share = fu.skyGround.w * fu.sunDir.w; share > 0.0f) {
        const float day = glm::smoothstep(-0.06f, 0.05f, fu.sunDir.y);
        col = glm::mix(gradient, atmosphere(dir, vec3(fu.sunDir)) * (fu.seaHazeColor.w * 0.85f) + gradient * 0.25f,
                       day * share);
    }
    if (fu.seaHaze.x > 0.0f) {
        const float above = std::max(fu.cameraPos.y - fu.fogParams.z, 0.0f);
        const float way = fu.seaHaze.x * std::exp(-above * fu.seaHaze.y) / (fu.seaHaze.y * (dir.y + 0.0105f));
        const vec3 spectrum = glm::mix(vec3(0.94f, 0.95f, 0.97f), vec3(0.52f, 0.95f, 1.10f), fu.seaHaze.w);
        const vec3 through = glm::exp(-(way * way / (way + 0.22f)) * spectrum);
        col = col * through + hazeLight(fu, dir) * (1.0f - through);
    }
    return col;
}

} // namespace

void updateSkyAir(shader::FrameUniforms& fu) {
    const vec3 sun(fu.sunDir);
    fu.seaHazeColor.w = luminance(vec3(fu.skyZenith)) / std::max(luminance(atmosphere({0, 1, 0}, sun)), 1e-6f);
    vec2 bearing(sun.x, sun.z);
    bearing = glm::length(bearing) > 1e-4f ? glm::normalize(bearing) : vec2(1.0f, 0.0f);
    for (int i = 0; i < QUENCH_HAZE_RING; ++i) {
        // Finer near the sun, where the sky changes most: even steps of the sine of half the angle from it.
        const float half = float(i) / float(QUENCH_HAZE_RING - 1);
        const float along = 1.0f - 2.0f * half * half,
                    aside = 2.0f * half * std::sqrt(std::max(1.0f - half * half, 0.0f));
        const vec2 d = bearing * along + vec2(-bearing.y, bearing.x) * aside;
        const vec3 sky =
            glm::mix(skyRadiance(fu, glm::normalize(vec3(d.x, 0.06f, d.y))), vec3(fu.overcast), fu.overcast.w);
        fu.hazeRing[i] = vec4(sky, nearSunset(along));
    }
}

} // namespace quench::render
