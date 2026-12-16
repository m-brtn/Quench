#pragma once

#include <memory>
#include <quench/render/Scene.h>
#include <vector>

namespace quench::render::detail {
struct ClusterNode {
    glm::vec3 center{}, halfExtent{};
    float error = 0;
    std::uint32_t first = 0, count = 0, fullCount = 0;
    std::uint32_t left = 0, right = 0, firstLeaf = 0;
};

// Three uint4 rows in cluster_lod.hlsl. The workgroup handles up to 512 leaves.
struct ClusterGpuNode {
    glm::vec3 center;
    float error;
    glm::vec3 halfExtent;
    std::uint32_t firstLeaf, first, count, left, right;
};
static_assert(sizeof(ClusterGpuNode) == 48);
constexpr std::size_t kMaxLodLeaves = 512;

struct ClusterTree {
    std::vector<ClusterGpuNode> packed;
    std::size_t gpuNodeBytes() const { return packed.size() * sizeof(ClusterGpuNode); }
    std::size_t uploadBytes() const { return indices.size() * sizeof(std::uint32_t) + gpuNodeBytes(); }
    std::vector<ClusterNode> nodes;
    std::vector<std::uint32_t> indices;
};

// Validated triangle list. The prefix contains all source triangles in spatial order.
// Internal nodes reference independent approximations appended after that prefix.
std::shared_ptr<ClusterTree> buildClusterLod(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices);
} // namespace quench::render::detail
