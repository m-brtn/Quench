#pragma once

#include "BoatBuilder.h"
#include "Demo.h"

#include <glm/ext/matrix_transform.hpp>

namespace demo {

// The express cruiser carries two transom drives. Each turns with both coaxial screws.
// The yacht has fixed inclined shafts and turns the rudders downstream of the screws.
struct TwinDrive : private BoatBuilder {
    using Scene = quench::render::Scene;
    using Id = quench::render::InstanceId;
    static constexpr V up{0, 1, 0}, across{1, 0, 0}, aft{0, 0, 1};
    static constexpr V bronze{0.51f, 0.31f, 0.115f}, nickel{0.53f, 0.58f, 0.62f}, enamel{0.075f, 0.097f, 0.12f};
    static constexpr float lock = 0.43f;
    static constexpr float rotorSpacing = 0.164f;
    static constexpr float shaftPitch = 0.135f;
    static constexpr V sternPivot{0.87f, 0, 5.86f}, screw{0, -0.73f, 0.46f};
    static constexpr V yachtHub{1.98f, -2.03f, 15.46f}, rudder{1.98f, -1.96f, 16.76f};

    struct Unit {
        Id support{}, steering{}, rotor{}, second{};
    };
    std::array<Unit, 2> units{};
    bool yacht = false;
    bool visible = false;

    static void barrel(Mesh& mesh, V centre, float length, float radius, V tint) {
        patch(mesh, tint, 20, 8, [&](float u, float v) {
            const float r = radius * std::min(1.f, 7.8f * std::min(v, 1.f - v));
            return centre + V(r * std::cos(u * 2 * pi), r * std::sin(u * 2 * pi), (v - 0.5f) * length);
        });
    }

    static Mesh propeller(float radius, int blades, float handed, V tint) {
        Mesh mesh;
        barrel(mesh, V(0), radius * 0.55f, radius * 0.245f, tint);
        barrel(mesh, aft * (radius * 0.27f), radius * 0.20f, radius * 0.15f, nickel);
        for (int j = 0; j < blades; j++) {
            // A swept blade with decreasing pitch and a rounded tip.
            patch(mesh, tint, 12, 8, [&](float u, float v) {
                const float chord = (v - 0.5f) * std::sqrt(1.f - u * u) * (0.86f + 0.38f * u);
                const float a = j * (2 * pi / blades) + handed * (0.78f * u * u + 1.48f * chord);
                const float r = 0.19f + 0.81f * u;
                return radius * V(r * std::cos(a), r * std::sin(a), chord * (0.48f - 0.17f * u) + 0.085f * u * u);
            });
        }
        return mesh;
    }

    quench::Result<void> build(Scene& scene, bool shafts) {
        yacht = shafts;
        Mesh base, fin;
        if (yacht) {
            // Shaft and A-bracket, in the inclined shaft frame.
            barrel(base, -aft * 2.52f, 5.15f, 0.059f, nickel);
            barrel(base, -aft * 4.55f, 1.96f, 0.17f, enamel);
            barrel(base, -aft * 0.71f, 0.55f, 0.14f, bronze);
            for (float side : {-1.f, 1.f})
                tube(
                    base, enamel, 0.073f, 1, [&](float t) { return V(side * 0.61f * t, t * 1.52f, -0.71f - 0.2f * t); },
                    across);
            tube(fin, bronze, 0.1f, 1, [](float t) { return up * (1.51f * t); }, across);
            patch(fin, enamel, 24, 6, [](float u, float v) {
                float a = 2 * pi * u;
                return V(0.094f * std::sin(a), 0.84f - 1.64f * v,
                         0.23f + 0.17f * v + (0.71f - 0.16f * v) * std::cos(a));
            });
        } else {
            roundPart(base, {0, 0, 0}, {0.22f, 0.30f, 0.19f}, 0.08f, enamel);
            roundPart(fin, {0, 0, 0.15f}, {0.18f, 0.23f, 0.22f}, 0.075f, enamel);
            roundPart(fin, {0, -0.36f, 0.18f}, {0.095f, 0.36f, 0.165f}, 0.066f, enamel);
            roundPart(fin, {0, -0.44f, 0.26f}, {0.21f, 0.018f, 0.312f}, 0.014f, nickel);
            barrel(fin, {0, screw.y, 0.17f}, 0.49f, 0.102f, enamel);
            roundPart(fin, {0, -0.87f, 0.18f}, {0.025f, 0.17f, 0.10f}, 0.02f, enamel);
        }
        const auto support = addMesh(scene, base), steering = addMesh(scene, fin);
        if (!support) return quench::Error{support.error()};
        if (!steering) return quench::Error{steering.error()};
        const auto paint =
            scene.addMaterial({.roughness = 0.36f, .metallic = 0.44f, .doubleSided = true, .name = "running gear"});
        const auto alloy =
            scene.addMaterial({.roughness = 0.30f, .metallic = 0.73f, .doubleSided = true, .name = "screw alloy"});
        const auto add = [&](auto mesh, auto material) {
            return scene.addInstance({.mesh = mesh, .material = material, .visible = false, .castsShadows = false});
        };
        for (int j = 0; j < 2; j++) {
            const float side = j ? 1.f : -1.f;
            const auto rotor =
                addMesh(scene, propeller(yacht ? 0.77f : 0.232f, yacht ? 5 : 3, side, yacht ? bronze : nickel));
            if (!rotor) return quench::Error{rotor.error()};
            units[j] = {add(*support, paint), add(*steering, paint), add(*rotor, alloy)};
            if (!yacht) {
                const auto second = addMesh(scene, propeller(0.21f, 4, -side, nickel));
                if (!second) return quench::Error{second.error()};
                units[j].second = add(*second, alloy);
            }
        }
        return {};
    }

    static glm::mat4 hub(const glm::mat4& hull, bool shafts, float side, float helm) {
        const V mirror(side, 1, 1);
        if (shafts) return glm::rotate(glm::translate(hull, yachtHub * mirror), shaftPitch, across);
        return glm::translate(glm::rotate(glm::translate(hull, sternPivot * mirror), lock * helm, up), screw);
    }

    void update(Scene& scene, const glm::mat4& hull, bool show, float helm, float phase) {
        if (show != visible) {
            for (auto unit : units)
                for (auto id : {unit.support, unit.steering, unit.rotor, unit.second})
                    if (id) scene.setVisible(id, show);
            visible = show;
        }
        if (!show) return;
        for (int j = 0; j < 2; j++) {
            const float side = j ? 1.f : -1.f;
            const V mirror(side, 1, 1);
            const auto& unit = units[j];
            const auto pose = hub(hull, yacht, side, helm);
            scene.setTransform(unit.support, yacht ? pose : glm::translate(hull, sternPivot * mirror));
            scene.setTransform(unit.steering, yacht
                                                  ? glm::rotate(glm::translate(hull, rudder * mirror), 0.56f * helm, up)
                                                  : glm::translate(pose, -screw));
            scene.setTransform(unit.rotor, glm::rotate(pose, side * phase, aft));
            if (unit.second)
                scene.setTransform(unit.second,
                                   glm::rotate(glm::translate(pose, rotorSpacing * aft), -side * phase, aft));
        }
    }
};
} // namespace demo
