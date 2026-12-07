#pragma once

#include <quench/render/MeshBuilder.h>

namespace squall {

struct RainShelterMesh {
    const quench::render::MeshData* mesh;
    std::size_t firstIndex;
    std::size_t indexCount;
};

struct RainShelter {
    quench::render::TextureId texture;
    glm::vec4 uvTransform; // world.xz * xy + zw
    quench::render::TextureId volumeTexture;
    glm::vec4 volumeUvTransform; // world.xz * xy + zw within a slice; layout in shaders/ShelterVolume.h
};

// Linear fraction of rain reaching the pavilion over a range of winds, on the steps and throughout the arcade.
// The floor texture follows the tread heights. The volume is sampled between neighboring horizontal slices at LOD 0.
// The meshes are in world space.
// meanFallDisplacement is the horizontal movement of a drop per metre it falls.
quench::Result<RainShelter> bakeRainShelter(quench::render::Scene& scene, const quench::render::MeshData& floor,
                                            std::span<const RainShelterMesh> occluders, glm::vec2 meanFallDisplacement);

} // namespace squall
