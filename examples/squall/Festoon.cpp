#include "Festoon.h"

#include <quench/render/MeshBuilder.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace squall {
namespace {
using namespace quench::render;
using glm::mat4;
using glm::vec2;
using glm::vec3;
using glm::vec4;

constexpr float kTau = 2 * std::numbers::pi_v<float>;
constexpr float kHeight = 4.38f;
constexpr vec3 kUp(0, 1, 0), kCord(0.024f, 0.031f, 0.027f), kCollar(0.27f, 0.17f, 0.087f);
// The short run crosses the apron in front of the bar. The long run follows the dry east edge of the pool.
constexpr std::array kMasts{vec3(-8.85f, 0, -14.25f), vec3(7.62f, 0, -14.45f), vec3(9.75f, 0, 13.20f)};

void joinRings(MeshData& mesh, std::uint32_t lower, int sides) {
    for (int j = 0; j < sides; ++j) {
        const auto a = lower + j, b = a + sides + 1;
        mesh.indices.insert(mesh.indices.end(), {a, b, b + 1, a, b + 1, a + 1});
    }
}

// A radius/height profile in ascending order. The tangent of the profile gives the outward normal.
void turn(MeshData& mesh, vec3 center, std::span<const vec2> profile, vec3 pigment, int sides) {
    for (std::size_t i = 0; i < profile.size(); ++i) {
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        const vec2 slope = profile[std::min(i + 1, profile.size() - 1)] - profile[i == 0 ? 0 : i - 1];
        for (int j = 0; j <= sides; ++j) {
            const float u = float(j) / sides, a = kTau * u;
            const vec3 out(std::cos(a), 0, std::sin(a)), tangent(-out.z, 0, out.x);
            mesh.vertices.push_back({center + profile[i].x * out + profile[i].y * kUp,
                                     glm::normalize(slope.y * out - slope.x * kUp),
                                     {u, -profile[i].y},
                                     vec4(pigment, 1),
                                     vec4(tangent, 1)});
        }
        if (i > 0) joinRings(mesh, first - sides - 1, sides);
    }
}

void mast(MeshData& mesh, vec3 foot) {
    constexpr std::array post{vec2(0.149f, -0.002f),
                              vec2(0.149f, 0.019f),
                              vec2(0.141f, 0.027f),
                              vec2(0.077f, 0.028f),
                              vec2(0.074f, 0.040f),
                              vec2(0.064f, 0.13f),
                              vec2(0.061f, 0.15f),
                              vec2(0.040f, kHeight - 0.11f),
                              vec2(0.046f, kHeight - 0.10f),
                              vec2(0.046f, kHeight + 0.033f),
                              vec2(0.040f, kHeight + 0.042f),
                              vec2(0.001f, kHeight + 0.048f)};
    turn(mesh, foot, post, {0.13f, 0.116f, 0.081f}, 16);
    constexpr std::array stud{vec2(0.010f, 0.025f), vec2(0.010f, 0.033f), vec2(0.008f, 0.035f), vec2(0.001f, 0.035f)};
    for (int i = 0; i < 4; ++i) {
        const float a = kTau * (i + 0.5f) / 4;
        turn(mesh, foot + 0.111f * vec3(std::cos(a), 0, std::sin(a)), stud, kCollar, 6);
    }
}

// The rotation axis is the chord through the two mast heads. The cable's length and both endpoints therefore stay
// fixed as wind and gravity change the plane of the catenary. All fittings are baked into this same local frame.
vec3 cablePoint(float u, float length, float sag) {
    constexpr float shape = 0.58f;
    const float drop = (std::cosh(shape) - std::cosh(shape * (2 * u - 1))) / (std::cosh(shape) - 1);
    return {u * length, -sag * drop, 0};
}

void cord(MeshData& mesh, float length, float sag) {
    constexpr int segments = 64, sides = 8;
    for (int i = 0; i <= segments; ++i) {
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        const float u = float(i) / segments;
        const vec3 center = cablePoint(u, length, sag);
        const vec3 axis = glm::normalize(cablePoint(u + 0.001f, length, sag) - cablePoint(u - 0.001f, length, sag));
        const vec3 across(-axis.y, axis.x, 0);
        for (int j = 0; j <= sides; ++j) {
            const float a = kTau * float(j) / sides;
            const vec3 normal = across * std::cos(a) - vec3(0, 0, std::sin(a));
            mesh.vertices.push_back(
                {center + 0.012f * normal, normal, {u * length, float(j) / sides}, vec4(kCord, 1), vec4(axis, 1)});
        }
        if (i > 0) joinRings(mesh, first - sides - 1, sides);
    }
}

vec3 pendant(MeshData& hardware, MeshData& glass, vec3 clamp, int index) {
    const float drop = 0.083f + 0.016f * std::sin(2.78f * index);
    const vec3 neck = clamp - (drop + 0.058f) * kUp;
    const std::array socket{
        vec2(0.031f, 0),      vec2(0.032f, 0.006f), vec2(0.032f, 0.041f),       vec2(0.025f, 0.051f),
        vec2(0.013f, 0.058f), vec2(0.008f, 0.071f), vec2(0.008f, drop + 0.058f)};
    turn(hardware, neck, socket, kCord, 12);
    constexpr std::array rim{vec2(0.031f, -0.002f), vec2(0.034f, 0), vec2(0.034f, 0.009f), vec2(0.031f, 0.011f)};
    turn(hardware, neck, rim, kCollar, 16);
    // Frosted drop glass. Its thermal tint comes from the opal envelope and its light from a point inside the bulb.
    constexpr std::array envelope{vec2(0.001f, -0.171f), vec2(0.024f, -0.167f), vec2(0.046f, -0.157f),
                                  vec2(0.062f, -0.139f), vec2(0.071f, -0.119f), vec2(0.073f, -0.098f),
                                  vec2(0.068f, -0.076f), vec2(0.057f, -0.056f), vec2(0.039f, -0.036f),
                                  vec2(0.029f, -0.019f), vec2(0.026f, 0.002f)};
    turn(glass, neck, envelope, vec3(1), 20);
    return neck - 0.102f * kUp;
}

// What the opal globes glow with: their material's emission, and what the wet court mirrors of them. Bright enough
// for a globe to bloom at night, as a lit bulb does, and for its streak in the court to be dimmer than it.
const vec3 kGlow{32.0f, 14.9f, 5.5f};

LightDesc bulb(vec3 worldCenter) {
    return {.color = {1.0f, 0.47f, 0.20f},
            .intensity = 5.0f,
            .position = worldCenter,
            .range = 5.6f,
            .castsShadows = false,
            .sourceRadius = 0.071f,
            // Each globe shows in the wet court as far as the court is long, as bright as it glows.
            .highlightRange = 32.0f,
            .highlightRadiance = kGlow};
}
} // namespace

quench::Result<void> Festoon::create(Scene& scene) {
    const auto bronze = scene.addMaterial({.roughness = 0.43f, .metallic = 0.74f, .name = "Mast bronze"});
    const auto rubber = scene.addMaterial({.roughness = 0.54f, .metallic = 0.14f, .name = "Festoon cable and sockets"});
    const auto opal = scene.addMaterial({.baseColor = {0.92f, 0.79f, 0.59f, 1},
                                         .emissive = kGlow,
                                         .roughness = 0.31f,
                                         .name = "Warm opal bulbs",
                                         .wetness = 0.25f});
    MeshData posts;
    for (const vec3 foot : kMasts) mast(posts, foot);
    auto supports = scene.addMesh(posts.desc("Bolted festoon masts"));
    if (!supports) return quench::Error{supports.error()};
    scene.addInstance({.mesh = *supports, .material = bronze});

    for (std::size_t i = 0; i < m_spans.size(); ++i) {
        auto& span = m_spans[i];
        const vec3 a = kMasts[i] + kHeight * kUp, b = kMasts[i + 1] + kHeight * kUp;
        const vec3 along = glm::normalize(b - a);
        const float length = glm::length(b - a), sag = i == 0 ? 0.72f : 0.93f;
        span.frame = mat4(vec4(along, 0), vec4(kUp, 0), vec4(glm::cross(along, kUp), 0), vec4(a, 1));
        span.midpoint = 0.5f * (a + b) - sag * kUp;
        span.frequency = std::sqrt(9.81f / sag);
        MeshData hardware, glass;
        cord(hardware, length, sag);
        const int count = static_cast<int>(std::lround(length / 1.85f)) - 1;
        for (int j = 0; j < count; ++j) {
            const vec3 center = pendant(hardware, glass, cablePoint(float(j + 1) / (count + 1), length, sag), j);
            const auto light = scene.addLight(bulb(vec3(span.frame * vec4(center, 1))));
            span.lamps.push_back({light, center});
        }
        const auto cableMesh = scene.addMesh(hardware.desc("Suspended cable and sockets"));
        if (!cableMesh) return quench::Error{cableMesh.error()};
        const auto glassMesh = scene.addMesh(glass.desc("Suspended opal globes"));
        if (!glassMesh) return quench::Error{glassMesh.error()};
        span.cable = scene.addInstance({.mesh = *cableMesh, .material = rubber, .transform = span.frame});
        span.glass =
            scene.addInstance({.mesh = *glassMesh, .material = opal, .transform = span.frame, .castsShadows = false});
    }
    return {};
}

void Festoon::update(Scene& scene, const quench::weather::Weather& weather, float dt) {
    for (auto& span : m_spans) {
        const float crosswind = glm::dot(weather.windAt(span.midpoint), vec3(span.frame[2]));
        // Transverse drag grows with the square of the crosswind. The cable's tension limits its roll in a gale.
        const float drag = crosswind * std::abs(crosswind) * 0.0064f;
        const float target = -0.79f * std::tanh(drag);
        if (m_firstUpdate) span.angle = target;
        const float h = std::clamp(dt, 0.0f, 0.05f);
        const float acceleration = span.frequency * (span.frequency * (target - span.angle) - 0.90f * span.velocity);
        span.velocity += h * acceleration;
        span.angle += h * span.velocity;
        const mat4 placement = glm::rotate(span.frame, span.angle, vec3(1, 0, 0));
        scene.setTransform(span.cable, placement, m_firstUpdate);
        scene.setTransform(span.glass, placement, m_firstUpdate);
        for (const auto& lamp : span.lamps) scene.setLight(lamp.light, bulb(vec3(placement * vec4(lamp.center, 1))));
    }
    m_firstUpdate = false;
}
} // namespace squall
