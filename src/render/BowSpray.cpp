#include <quench/render/BowSpray.h>
#include <quench/render/Renderer.h>

#include <render_bow_spray_shaders.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

namespace quench::render {
namespace {

constexpr float kSpraySweep = 0.80f; // kSweep in bow_spray.hlsl

// The transverse arc is shared by the rendered crest and the launch points of free drops.
glm::vec3 sprayArc(float u, float v) {
    return {0.52f * v + (1.94f - 0.72f * v) * u, 3.73f * u * (1.f - u) - 0.07f - 0.56f * u * u,
            3.65f * v + (2.6f + 0.75f * v) * u};
}

Result<MeshId> makeSheet(Scene& scene) {
    constexpr std::uint32_t nu = 40, nv = 64;
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    vertices.reserve((nu + 1) * (nv + 1));
    indices.reserve(nu * nv * 6);
    for (std::uint32_t j = 0; j <= nv; ++j) {
        for (std::uint32_t i = 0; i <= nu; ++i) {
            const float u = float(i) / nu, v = float(j) / nv;
            const glm::vec3 du(1.94f - 0.72f * v, 3.73f - 8.58f * u, 2.6f + 0.75f * v),
                dv(0.52f - 0.72f * u, 0.f, 3.65f + 0.75f * u);
            vertices.push_back({sprayArc(u, v),
                                glm::normalize(glm::cross(du, dv)),
                                {u, v},
                                glm::vec4(1),
                                glm::vec4(glm::normalize(du), -1)});
            if (i == nu || j == nv) continue;
            const auto a = j * (nu + 1) + i, b = a + nu + 1;
            indices.insert(indices.end(), {a, a + 1, b, b, a + 1, b + 1});
        }
    }
    return scene.addMesh({vertices, indices, "bow spray"});
}

struct Hull {
    glm::vec2 probe;   // distance outboard and forward at the design waterline
    float dry, wet;    // sea level relative to the probe in metres
    float start, full; // speed range in m/s
    glm::vec3 size;    // breadth, height and length of the sheet
    float flare;       // outward growth per metre aft
};

Hull shape(BowSprayProfile profile) {
    switch (profile) {
    case BowSprayProfile::Runabout: return {{0.84f, 2.1f}, -0.49f, -0.12f, 1.6f, 7.f, {0.63f, 0.60f, 0.58f}, 0.f};
    case BowSprayProfile::Displacement: return {{2.2f, 15.f}, -0.65f, 0.05f, 1.3f, 6.8f, {1.30f, 1.15f, 1.75f}, 0.10f};
    default: return {{1.35f, 3.85f}, -0.77f, -0.30f, 1.8f, 8.6f, glm::vec3(1), 0.f};
    }
}

// Move the root aft along the immersed part of each hull as the bow lifts.
glm::vec2 contact(BowSprayProfile profile, float rise) {
    if (profile == BowSprayProfile::Runabout) {
        const float t = glm::clamp(-rise / 0.32f, 0.f, 1.f);
        return {0.63f - 0.12f * t, 2.f - 0.88f * t};
    }
    const float retreat = glm::clamp(-rise * 1.75f, -0.45f, 1.3f);
    if (profile == BowSprayProfile::Displacement) return {1.8f + 0.35f * retreat, 16.f - retreat};
    return {0.94f + 0.25f * retreat, 4.48f - retreat};
}

} // namespace

Result<SurfaceId> BowSpray::addSurface(Renderer& renderer) {
    return renderer.addSurface({
        .vertexShader = shaders::render_bow_spray.find("surface_vs"),
        .fragmentShader = shaders::render_bow_spray.find("surface_fs"),
        .basicFragmentShader = shaders::render_bow_spray.find("surface_basic_fs"),
        .localShadowFragmentShader = shaders::render_bow_spray.find("surface_local_shadows_fs"),
        .name = "bow wave",
    });
}

WakeDesc BowSpray::wakeDesc(BowSprayProfile profile, glm::vec3 scale) {
    // WakeDesc::planing controls the foam deposited by the breaking lip. Even a displacement
    // bow sheds a little foam. This setting has no effect on buoyancy or trim.
    WakeDesc wake;
    switch (profile) {
    case BowSprayProfile::Runabout:
        wake = {.halfLength = 2.4f, .halfWidth = 0.8f, .draft = 0.25f, .planing = 0.96f};
        break;
    case BowSprayProfile::Displacement:
        wake = {.halfLength = 15.f, .halfWidth = 3.6f, .draft = 1.05f, .planing = 0.62f};
        break;
    case BowSprayProfile::Planing:
        wake = {.halfLength = 5.64f, .halfWidth = 1.95f, .draft = 0.42f, .foam = 1.14f, .planing = 1.f};
        break;
    }
    scale = glm::max(scale, glm::vec3(0.01f));
    wake.halfWidth *= scale.x;
    wake.draft *= scale.y;
    wake.halfLength *= scale.z;
    return wake;
}

Result<void> BowSpray::create(Scene& scene, SurfaceId surface, std::uint32_t maxDropsPerSide) {
    if (m_budget) return Error{"Bow spray already created"};
    if (!maxDropsPerSide) return Error{"Bow spray requires a positive drop budget per side"};
    if (surface) {
        const auto mesh = makeSheet(scene);
        if (!mesh) return Error{mesh.error()};
        m_mesh = *mesh;
        m_material = scene.addMaterial({.surface = surface,
                                        .blend = BlendMode::AlphaBlend,
                                        .doubleSided = true,
                                        .name = "aerated bow wave",
                                        .softness = 1.f}); // the shader sets the distance by the hull's size
    }
    for (std::size_t j = 0; j < m_sides.size(); ++j) {
        auto& state = m_sides[j];
        if (surface)
            state.sheet =
                scene.addInstance({.mesh = m_mesh, .material = m_material, .visible = false, .castsShadows = false});
        const auto fan = scene.addParticles(
            {.maxParticles = maxDropsPerSide,
             .seed = j > 0 ? 53u : 37u,
             .rate = 0,
             .lifetime = {0.14f, 0.39f},
             .speed = {0.10f, 1.05f},
             .direction = {0, 1, 0},
             .spread = 2.3f,
             .size = {0.003f, 0.019f},
             .gravity = {0, -9.81f, 0},
             .drag = 1.32f,
             .noise = 0.58f,
             .wind = 0.22f,
             .color = {0.90f, 1.01f, 1.08f},
             .opacity = 0.31f,
             .sizeOverLife = {{0, 0.82f}, {0.19f, 1.f}, {1, 0.28f}},
             .colorOverLife = {{0, {1, 1, 1, 0}}, {0.09f, {1, 1, 1, 1}}, {0.62f, {1, 1, 1, 0.82f}}, {1, {1, 1, 1, 0}}},
             .brightnessVariation = 0.34f,
             .blend = particles::Blend::Alpha,
             .sprite = particles::Sprite::Soft,
             .facing = particles::Facing::Velocity,
             .stretch = 0.008f,
             .softness = 0.065f,
             .lit = true});

        if (!fan) {
            remove(scene);
            return Error{fan.error()};
        }
        state.particles = *fan;
        scene.setParticlesVisible(*fan, false);
    }
    m_budget = maxDropsPerSide;
    return {};
}

void BowSpray::remove(Scene& scene) {
    for (auto& side : m_sides) {
        if (side.sheet) scene.removeInstance(side.sheet);
        if (side.particles) scene.removeParticles(side.particles);
    }
    if (m_material) scene.removeMaterial(m_material);
    if (m_mesh) scene.removeMesh(m_mesh);
    *this = {};
}

void BowSpray::reset(Scene& scene) {
    for (auto& side : m_sides) {
        if (side.sheet) scene.setVisible(side.sheet, false);
        if (side.particles) {
            scene.setParticlesVisible(side.particles, false);
            scene.restartParticles(side.particles);
        }
        side = {.sheet = side.sheet, .particles = side.particles};
    }
    m_turn = 0.f;
    m_running = false;
}

void BowSpray::finishFrame(Scene& scene, bool submerged) {
    if (!m_running) return;
    m_submerged = submerged;
    const glm::vec2 right(-m_heading.y, m_heading.x);
    for (std::size_t j = 0; j < m_sides.size(); ++j) {
        auto& side = m_sides[j];
        if (side.sheet) scene.setVisible(side.sheet, !submerged && side.active);
        if (!submerged && side.active && m_dt > 0.f && m_density > 0.f) {
            shed(scene, side, j == 0 ? -right : right);
        } else if (side.drawingDrops && (submerged || scene.particlesAlive(side.particles) == 0)) {
            // Hidden systems skip simulation. Drain the last free drops before parking an idle hull.
            if (submerged) scene.restartParticles(side.particles);
            scene.setParticlesVisible(side.particles, false);
            side.drawingDrops = false;
            side.remainder = 0.f;
        }
    }
    m_dt = 0.f;
}

int BowSpray::sheets() const {
    int count = 0;
    for (const auto& side : m_sides)
        if (!m_submerged && side.sheet && side.active) ++count;
    return count;
}

std::uint32_t BowSpray::drops(const Scene& scene) const {
    std::uint32_t count = 0;
    if (m_running && !m_submerged)
        for (const auto& side : m_sides) count += scene.particlesAlive(side.particles);
    return count;
}

float BowSpray::Chine::uniform(float lo, float hi) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return lo + (hi - lo) * float(seed >> 8) / float(1u << 24);
}

void BowSpray::shed(Scene& scene, Chine& state, glm::vec2 out) {
    const float rate = state.spray * (650.f * m_speed + 2350.f * state.impact);
    state.remainder += m_dt * std::min(float(m_budget) / 0.48f, m_density * rate);
    const int count = int(state.remainder);
    if (!count) return;
    if (!state.drawingDrops) {
        scene.setParticlesVisible(state.particles, true);
        state.drawingDrops = true;
    }
    state.remainder -= count;
    auto& rng = state;
    std::array<glm::vec3, 12> points;
    for (int first = 0; first < count; first += int(points.size())) {
        const int n = std::min(int(points.size()), count - first);
        const float v = rng.uniform(0.10f, 0.75f);
        const float u = rng.uniform(0.15f, 0.43f);
        const float energy = std::sqrt(state.spray) * (1.14f - 0.5f * v) * rng.uniform(0.55f, 1.18f);
        const float upward = (0.56f - u) * 6.3f + state.impact * 1.3f;
        const glm::vec2 launch = out * (m_dropScale * (1.f + 5.2f * energy)) + m_heading * (0.18f * m_speed);
        const glm::vec3 velocity{launch.x, upward * energy * m_dropScale + 0.2f, launch.y};
        const auto relative = velocity - m_speed * glm::vec3(m_heading.x, 0, m_heading.y);
        for (int k = 0; k < n; ++k) {
            const float along = v + rng.uniform(-0.08f, 0.08f);
            const float flight = u + rng.uniform(-0.06f, 0.06f);
            auto p = sprayArc(flight, along);
            // Match the falloff at both ends of the sheet in bow_spray.hlsl.
            const float envelope = glm::smoothstep(0.f, 0.20f, along) * (1.f - glm::smoothstep(0.58f, 1.f, along));
            p.y *= envelope * rng.uniform(0.63f, 1.08f);
            p.z += kSpraySweep * flight;
            // Distribute births along the travelled path even on slow frames.
            const float age = rng.uniform(0.f, m_dt);
            points[k] = glm::vec3(state.pose * glm::vec4(p, 1)) + age * relative;
            points[k].y -= 4.905f * age * age;
        }
        scene.emitParticles(state.particles, std::span(points).first(n), velocity);
    }
}

glm::vec2 BowSpray::update(Scene& scene, const BowSprayInput& input, const std::function<float(glm::vec2)>& height) {
    const auto& hull = input.hull;
    const glm::vec2 forward(-hull[2].x, -hull[2].z);
    if (!m_budget || !input.enabled || !height || glm::dot(forward, forward) < 1.e-6f) {
        if (m_running) reset(scene);
        return glm::vec2(1.f);
    }
    const auto heading = glm::normalize(forward);
    const glm::vec2 right(-heading.y, heading.x), origin(hull[3].x, hull[3].z);
    if (input.jumped && m_running) reset(scene);
    const bool starting = !m_running;
    const float dt = starting || input.dt <= 1.e-5f ? 0.f : std::min(input.dt, 0.1f);
    if (dt > 0.f) {
        // The outside chine carries the larger load in a turn.
        const float lateral = glm::clamp(-glm::dot(m_heading, right) * input.speed / (7.f * input.dt), -1.f, 1.f);
        m_turn = glm::mix(m_turn, lateral, -std::expm1(-6.f * dt));
    }
    m_heading = heading;
    m_running = true;
    const auto profile = shape(input.profile);
    const glm::vec3 scale = glm::max(input.scale, glm::vec3(0.01f));
    const auto size = profile.size * scale;
    m_dt = dt;
    m_speed = glm::clamp(input.speed, 0.f, 16.f);
    m_density = glm::clamp(input.density, 0.f, 2.f);
    m_dropScale = std::sqrt(size.x);
    const float run = glm::smoothstep(profile.start, profile.full, input.speed);
    glm::vec2 loads(1.f);
    for (std::size_t j = 0; j < m_sides.size(); ++j) {
        auto& state = m_sides[j];
        const float sign = j == 0 ? -1.f : 1.f;
        const glm::vec3 chine(hull * glm::vec4(sign * profile.probe.x * scale.x, 0, -profile.probe.y * scale.z, 1));
        const float rise = (height({chine.x, chine.z}) - chine.y) / scale.y;
        if (starting) {
            state.seed = j == 0 ? 7189u : 4927u;
            state.rise = rise;
        }
        // Track the surface even while dry. Only closing speed adds a pulse of spray.
        if (dt > 0.f) {
            const float entry = glm::smoothstep(0.16f, 2.7f, (rise - state.rise) / input.dt);
            state.impact = glm::mix(state.impact, entry, -std::expm1(-(entry > state.impact ? 27.f : 8.f) * dt));
            state.rise = rise;
        }
        const float wet = glm::smoothstep(profile.dry, profile.wet, rise);
        const float pressure = 0.91f + 0.27f * state.impact - 0.32f * sign * m_turn;
        loads[int(j)] = wet * pressure;
        const float force = run * wet * glm::clamp(0.55f + pressure * 0.5f, 0.78f, 1.18f);
        const bool wasActive = state.active;
        state.active = force > 0.004f;
        if (!state.active) continue;

        const auto offset = contact(input.profile, rise);
        const auto out = sign * right;
        const auto root = origin + heading * (offset.y * scale.z) + out * (offset.x * scale.x);
        const float y = height(root);
        const float hit = glm::smoothstep(-0.25f, 0.44f, rise);
        const float breadth = size.x * (0.49f + force * (0.96f + hit * 0.45f + 0.30f * state.impact));
        const float lift = size.y * (0.17f + force * (0.58f + hit * 0.29f + 0.43f * state.impact));
        const float length = size.z * (0.57f + 0.48f * run);
        // Follow the sea at the landing line, independent of the pitch and roll of the boat.
        const auto aft = length * (-heading + out * (profile.flare * scale.x / scale.z));
        const auto landing = root + 5.f * aft;
        const float fall = height(landing) - y;
        const float slope = height(landing + out * (2.5f * breadth)) - y - fall;
        state.pose =
            glm::mat4(glm::vec4(out.x * breadth, glm::clamp(slope, -0.55f, 0.55f) / 2.5f, out.y * breadth, 0),
                      glm::vec4(0, lift, 0, 0), glm::vec4(aft.x, glm::clamp(fall, -0.84f, 0.84f) / 5.f, aft.y, 0),
                      glm::vec4(root.x, y, root.y, 1));
        if (state.sheet) {
            // Integrate travel so throttle changes cannot rewind the crest.
            const float travel = length * (3.f + kSpraySweep);
            state.phase += dt * glm::clamp(0.82f * input.speed / travel, 1.15f, 3.4f);
            // The pattern's places stay small numbers. It has long flown past when it starts over.
            if (state.phase > 256.f) state.phase -= 256.f;
            // How far the water flies at full speed: the pattern keeps this scale while the sheet grows and shrinks.
            const float flight = glm::length(glm::vec3(3.20f, 1.62f, 3.57f) * size);
            scene.setTransform(state.sheet, state.pose, !wasActive || m_submerged);
            scene.setInstanceColor(state.sheet, glm::vec4(1),
                                   {state.phase, glm::smoothstep(0.f, 0.48f, force) * (0.81f + 0.19f * state.impact),
                                    sign * 13.8f, flight});
        }
        state.spray = force * (0.53f + 0.27f * hit + 0.20f * state.impact);
    }
    return loads;
}

} // namespace quench::render
