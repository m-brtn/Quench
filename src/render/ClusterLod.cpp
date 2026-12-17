#include "ClusterLod.h"

#include <algorithm>
#include <cmath>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <limits>
#include <meshoptimizer.h>
#include <numeric>

namespace quench::render::detail {
std::vector<CompactVertex> packVertices(std::span<const Vertex> vertices) {
    std::vector<CompactVertex> result;
    result.reserve(vertices.size());
    for (const auto& v : vertices) {
        // Custom payloads outside the compact representation retain the original layout.
        if (!glm::all(glm::lessThanEqual(glm::abs(v.normal), glm::vec3(1.0001f))) ||
            !glm::all(glm::lessThanEqual(glm::abs(v.tangent), glm::vec4(1.0001f))) ||
            !glm::all(glm::lessThanEqual(glm::abs(v.color), glm::vec4(65504.f)))) {
            result.clear();
            break;
        }
        auto& outVertex = result.emplace_back();
        outVertex.position = v.position;
        outVertex.uv = v.uv;
        for (int i = 0; i < 4; ++i) {
            outVertex.color[i] = meshopt_quantizeHalf(v.color[i]);
            outVertex.tangent[i] = std::int16_t(meshopt_quantizeSnorm(v.tangent[i], 16));
            if (i < 3) outVertex.normal[i] = std::int16_t(meshopt_quantizeSnorm(v.normal[i], 16));
        }
    }
    return result;
}

std::shared_ptr<ClusterTree> buildClusterLod(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices,
                                             bool compact) {
    constexpr std::uint32_t proxySize = 512;
    if (indices.size() / 3 <= proxySize || indices.size() > UINT32_MAX / (2 * sizeof(std::uint32_t))) return {};
    // Tight meshlet bounds for small meshes. Preserve the 512-lane traversal ceiling
    // and the independent simplification target for parent nodes.
    const std::uint32_t leafSize = indices.size() / 3 <= 128 * kMaxLodLeaves   ? 128u
                                   : indices.size() / 3 <= 256 * kMaxLodLeaves ? 256u
                                                                               : 512u;
    auto tree = std::make_shared<ClusterTree>();
    auto& out = tree->indices;
    out.resize(indices.size());
    std::vector<std::uint32_t> order(indices.size() / 3);
    std::iota(order.begin(), order.end(), 0u);
    std::vector<glm::vec3> centroid(order.size(), glm::vec3(0));
    for (auto t : order) {
        for (unsigned j = 0; j < 3; ++j) centroid[t] += vertices[indices[3 * t + j]].position / 3.f;
        for (int axis = 0; axis < 3; ++axis)
            if (!std::isfinite(centroid[t][axis])) return {};
    }
    std::vector<std::uint32_t> proxy;
    std::uint32_t leaf = 0;
    const auto split = [&](auto&& self, std::uint32_t begin, std::uint32_t end) -> std::uint32_t {
        auto id = std::uint32_t(tree->nodes.size());
        tree->nodes.emplace_back();
        ClusterNode node;
        node.firstLeaf = leaf;
        node.fullCount = 3 * (end - begin);
        glm::vec3 lo(std::numeric_limits<float>::max()), hi = -lo;
        if (end - begin <= leafSize) {
            ++leaf;
            node.first = 3 * begin;
            node.count = node.fullCount;
            for (auto t = begin; t < end; ++t) {
                for (unsigned j = 0; j < 3; ++j) {
                    auto index = indices[3 * order[t] + j];
                    out[3 * t + j] = index;
                    lo = glm::min(lo, vertices[index].position);
                    hi = glm::max(hi, vertices[index].position);
                }
            }
        } else {
            for (auto t = begin; t < end; ++t) {
                lo = glm::min(lo, centroid[order[t]]);
                hi = glm::max(hi, centroid[order[t]]);
            }
            auto span = hi - lo;
            int axis = span.y > span.x ? 1 : 0;
            if (span.z > span[axis]) axis = 2;
            auto mid = begin + (end - begin) / 2;
            std::nth_element(order.begin() + begin, order.begin() + mid, order.begin() + end, [&](auto a, auto b) {
                float x = centroid[a][axis], y = centroid[b][axis];
                return x == y ? a < b : x < y;
            });
            node.left = self(self, begin, mid);
            node.right = self(self, mid, end);
            const auto& a = tree->nodes[node.left];
            const auto& b = tree->nodes[node.right];
            lo = glm::min(a.center - a.halfExtent, b.center - b.halfExtent);
            hi = glm::max(a.center + a.halfExtent, b.center + b.halfExtent);
            node.error = std::max(a.error, b.error);
            // Fine meshlets only refine visibility. Reserve the proxy index budget for
            // coarser levels, including the root of a densely tessellated mesh.
            if (end - begin > proxySize) {
                // Simplify from the original triangles, locking every exposed edge so that siblings
                // can be refined independently. Failed reductions just descend to the children.
                proxy.resize(node.fullCount);
                constexpr float weights[] = {.08f, .08f, .08f};
                float error = 0;
                const auto target = 3 * std::min(proxySize, node.fullCount / 8);
                const auto count = meshopt_simplifyWithAttributes(
                    proxy.data(), out.data() + 3 * begin, node.fullCount, &vertices.front().position.x, vertices.size(),
                    sizeof(Vertex), &vertices.front().normal.x, sizeof(Vertex), weights, 3, nullptr, target,
                    std::numeric_limits<float>::max(),
                    meshopt_SimplifyLockBorder | meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute, &error);
                if (count && count <= 6 * proxySize && count * 8 < node.fullCount * 7 && std::isfinite(error) &&
                    out.size() + count <= 2 * indices.size()) {
                    node.first = std::uint32_t(out.size());
                    node.count = std::uint32_t(count);
                    node.error = std::max({node.error, error, glm::length(hi - lo) * .0001f});
                    out.insert(out.end(), proxy.begin(), proxy.begin() + node.count);
                }
            }
        }
        node.center = (hi + lo) * .5f;
        node.halfExtent = (hi - lo) * .5f;
        tree->nodes[id] = node;
        return id;
    };
    split(split, 0, std::uint32_t(order.size()));
    // Pack during preparation. The CPU nodes move into the scene, the packed rows live through upload.
    if (leaf <= kMaxLodLeaves) {
        tree->packed.reserve(tree->nodes.size());
        for (const auto& n : tree->nodes)
            tree->packed.push_back({n.center, n.error, n.halfExtent, n.firstLeaf, n.first, n.count, n.left, n.right});
    }
    if (compact) { tree->compact = packVertices(vertices); }
    return tree;
}
} // namespace quench::render::detail
