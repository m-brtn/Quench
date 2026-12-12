#include "LeafLitter.h"

#include "Court.h"

#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace squall {
namespace {
using namespace quench;
using namespace quench::render;
using glm::vec3;

float fraction(float x) { return x - std::floor(x); }

// A shallowly folded blade. Its rolled edge catches light once on each tumble.
constexpr std::array<Vertex, 7> kLeaf{{{.position = {-0.105f, 0, 0}},
                                       {.position = {-0.045f, 0.007f, -0.049f}},
                                       {.position = {0.040f, 0.012f, -0.039f}},
                                       {.position = {0.092f, -0.009f, 0}},
                                       {.position = {0.038f, -0.001f, 0.042f}},
                                       {.position = {-0.047f, 0.014f, 0.052f}},
                                       {.position = {0, -0.014f, 0}, .color = {0.66f, 0.63f, 0.58f, 1}}}};
constexpr std::array<std::uint32_t, 18> kFaces{6, 1, 0, 6, 2, 1, 6, 3, 2, 6, 4, 3, 6, 5, 4, 6, 0, 5};

// A leaf has landed when it is this low over the floor under it (m): the court's floor at its place, a tread of
// a flight, or the garden's soil past the court's walls.
constexpr float kLanded = 0.06f;
// Leaves come out of the grove this far outside the court's west wall (m).
constexpr float kGroveEdge = 1.5f;

// How high a leaf is over the floor under it (m).
float overFloor(vec3 p) { return p.y - court::floorAt({p.x, p.z}); }

vec3 launch(std::size_t i, float phase) {
    const float seed = float(i) + phase;
    const float z = -24.0f + 34.0f * fraction(seed * 0.618f);
    // The west wall of the level that lies at that z: the bar terrace is wider than the pool deck.
    float wall = court::kBands.front().low.x;
    for (const court::Band& band : court::kBands)
        if (z >= band.low.y && z <= band.high.y) wall = band.low.x;
    return {wall - kGroveEdge, 4.4f + 7.0f * fraction(seed * 0.794f), z};
}
} // namespace

Result<void> LeafLitter::create(Scene& scene) {
    auto mesh = scene.addMesh({kLeaf, kFaces, "Curled fallen leaf"});
    if (!mesh) return Error{mesh.error()};
    const auto material = scene.addMaterial({.roughness = 0.58f, .doubleSided = true, .name = "Copper sea grape leaf"});
    for (std::size_t i = 0; i < m_leaves.size(); ++i) {
        auto& leaf = m_leaves[i];
        const float s = float(i);
        leaf.position = launch(i, 0.0f) + vec3(38.0f, -3.0f, 10.0f) * fraction(s * 0.381f);
        leaf.velocity = {3.0f, -0.4f, 0.9f};
        leaf.roll = s;
        leaf.instance = scene.addInstance({.mesh = *mesh,
                                           .material = material,
                                           .transform = glm::translate(glm::mat4(1), leaf.position),
                                           .color = {0.17f + 0.07f * fraction(s * 0.381f), 0.091f, 0.040f, 1.0f},
                                           .castsShadows = false});
    }
    return {};
}

void LeafLitter::update(Scene& scene, const weather::Weather& weather, float dt) {
    const float t = float(weather.time());
    for (std::size_t i = 0; i < m_leaves.size(); ++i) {
        auto& leaf = m_leaves[i];
        const float phase = 0.79f * float(i);
        const vec3 wind = weather.windAt(leaf.position);
        vec3 drift = wind * 0.39f;
        drift.y += -0.63f + 0.57f * std::sin(1.7f * t + phase) + 0.32f * std::cos(leaf.roll);
        leaf.velocity = glm::mix(leaf.velocity, drift, 1.0f - std::exp(-dt * 1.8f));
        leaf.position += dt * leaf.velocity;
        leaf.roll += dt * (1.7f + 0.27f * glm::length(wind) + std::sin(phase + t));
        const bool respawn = leaf.position.x > 30.0f || overFloor(leaf.position) < kLanded;
        if (respawn) leaf.position = launch(i, std::floor(t * 0.21f));
        const auto model = glm::rotate(glm::translate(glm::mat4(1), leaf.position), leaf.roll,
                                       glm::normalize(vec3(0.36f, 0.51f, 0.77f)));
        scene.setTransform(leaf.instance, model, respawn);
    }
}

glm::vec3 LeafLitter::lowestLeaf() const {
    if (m_leaves.empty()) return glm::vec3(0.0f);
    const auto leaf = std::min_element(m_leaves.begin(), m_leaves.end(), [](const Leaf& a, const Leaf& b) {
        return overFloor(a.position) < overFloor(b.position);
    });
    return leaf->position;
}

float LeafLitter::lowest() const { return m_leaves.empty() ? 0.0f : overFloor(lowestLeaf()); }

} // namespace squall
