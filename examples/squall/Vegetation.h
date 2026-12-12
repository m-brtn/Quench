#pragma once

#include "Settings.h"

#include <quench/render/Scene.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace squall {

// Where the court's palms stand, a palm (at the second place two) with shrubs at its foot: x and z; palmStand gives
// the height. Most stand in a well in the paving, the others in the soil of a planter of the court
// (court::kPlanters), without a kerb. A well's kerb is of the planters' build (Architecture.cpp builds it): a ring
// of rendered wall under a limestone coping, the coping's nose at kPalmWellRadius (2.7 m across) and its top
// kPalmWellKerb over the floor. (The first well stands 0.25 m north of where the court's plan first had it, at
// z -8.05: 1.2 m of paving are clear between its kerb and planter PW.)
inline constexpr std::array<glm::vec3, 6> kPalmWells{{{-10.9f, 0, -8.05f},
                                                      {9.3f, 0, -12.8f},
                                                      {15.6f, 0, -16.3f},
                                                      {19.7f, 0, -3.6f},
                                                      {-14, 0, -20.4f},
                                                      {14.1f, 0, 6.6f}}};
inline constexpr float kPalmWellRadius = 1.35f, kPalmWellKerb = 0.30f;
// What the palms of kPalmWells[well] stand in. With a kerb: a well in the paving, `foot` the middle of its kerb's foot
// on the court's floor there (the soil in it lies kPalmWellSoil higher). Without: a planter, `foot` on its soil.
inline constexpr float kPalmWellSoil = 0.194f;
struct PalmStand {
    glm::vec3 foot;
    bool kerb;
    // Where the roots are: the soil's surface.
    glm::vec3 soil() const { return kerb ? foot + glm::vec3(0.0f, kPalmWellSoil, 0.0f) : foot; }
};
PalmStand palmStand(std::size_t well);

class Vegetation {
public:
    quench::Result<void> create(quench::render::Renderer& renderer, quench::render::Scene& scene);
    void update(quench::render::Scene& scene, const quench::weather::Weather& weather, float dt);
    // Shows each plant at the detail the size of its leaves on the screen asks for (foliageDistances): seen from
    // `eye` with a vertical field of view `fovY` (radians) over `viewHeight` render pixels. A plant changes only
    // when its size has passed the distance by a tenth, so one at the edge does not flicker between two.
    void chooseDetail(quench::render::Scene& scene, glm::vec3 eye, float fovY, float viewHeight, Foliage foliage);
    // The plants shown at each detail, and the triangles of the meshes shown.
    std::array<int, 3> detailCounts() const;
    std::uint64_t triangles() const;
    // The same of the garden's plants that stand by the court's walls, where its outline steps in: how many they
    // are, and the triangles of their meshes shown.
    std::size_t wallPlants() const { return m_plants.size() - m_wallPlantsFrom; }
    std::uint64_t wallTriangles() const;

private:
    struct Plant {
        // Each detail's instance (the lighter ones null where the plant has none); the whole one is shown first.
        std::array<quench::render::InstanceId, 3> instance{};
        std::array<quench::render::InstanceId, 3> stem{};
        // A flowering plant's blossoms, on a mesh and instance of their own so that one mesh serves every colour.
        std::array<quench::render::InstanceId, 3> bloom{};
        std::array<std::uint32_t, 3> triangles{};
        glm::vec3 crown;
        float leaf = 0.0f; // m: a typical leaf's length, for its size on the screen
        int detail = 0;
        glm::vec2 stemWind{};
        glm::vec2 leafWind{};
        glm::vec4 tint{1};      // the instance's colour: a broadleaf tree's own shade of green
        glm::vec4 bloomTint{1}; // the blossoms' colour
    };
    std::vector<Plant> m_plants;
    std::size_t m_wallPlantsFrom = 0; // the plants by the court's walls are the last ones
    bool m_firstUpdate = true;
};

} // namespace squall
