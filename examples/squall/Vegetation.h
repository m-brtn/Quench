#pragma once

#include "Settings.h"

#include <quench/render/Scene.h>

#include <array>
#include <cstdint>
#include <vector>

namespace squall {

// The limestone wells in the deck with a palm each (1.35 m across, shrubs inside).
inline constexpr std::array<glm::vec3, 6> kPalmWells{
    {{-10.9f, 0, -8.3f}, {9.3f, 0, -12.8f}, {15.6f, 0, -16.3f}, {19.7f, 0, -3.6f}, {-14, 0, -20.4f}, {14.1f, 0, 6.6f}}};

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

private:
    struct Plant {
        // Each detail's instance (the lighter ones null where the plant has none); the whole one is shown first.
        std::array<quench::render::InstanceId, 3> instance{};
        std::array<quench::render::InstanceId, 3> stem{};
        std::array<std::uint32_t, 3> triangles{};
        glm::vec3 crown;
        float leaf = 0.0f; // m: a typical leaf's length, for its size on the screen
        int detail = 0;
        glm::vec2 stemWind{};
        glm::vec2 leafWind{};
        glm::vec4 tint{1}; // the instance's colour: a broadleaf tree's own shade of green
    };
    std::vector<Plant> m_plants;
    bool m_firstUpdate = true;
};

} // namespace squall
