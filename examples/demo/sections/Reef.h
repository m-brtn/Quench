#pragma once

// Near detail on the same submerged ridges that colour the water at a distance.
#include "Island.h"

#include <array>
#include <map>

namespace demo::island {
// Follow the local current along the leaf. Integrating a unit tangent
// keeps the length independent of the bend and lets older tips curl down.
inline void eelgrass(MeshData& mesh, Random& rng, V root, float size) {
    const int steps = 7 + int(10.f * size);
    const float flow = -0.37f + 0.63f * std::sin(root.x * 0.89f + root.z * 1.56f);
    const float phase = rng.uniform(0.f, 6.28f);
    const float bearing = flow + rng.uniform(-1.85f, 1.85f);
    const float bend = rng.uniform(0.94f, 2.28f);
    const float twist = rng.uniform(-1.65f, 1.65f);
    const float radius = rng.uniform(0.0028f, 0.0061f);
    const V tint = glm::mix(V(0.085f, 0.173f, 0.049f), V(0.47f, 0.50f, 0.118f), std::pow(rng.uniform(), 2.f));
    V p = root;
    for (int k = 0; k <= steps; ++k) {
        const float t = float(k) / float(steps);
        const V out = radial(bearing + t * (flow - bearing) * 0.56f + 0.31f * std::sin(phase + 5.2f * t));
        const float angle = 0.05f + bend * t + 0.29f * std::sin(phase + 7.3f * t);
        const V tangent = up * std::cos(angle) + out * std::sin(angle);
        const V across = glm::cross(up, out);
        const V axis = across * std::cos(twist * t) + glm::cross(tangent, across) * std::sin(twist * t);
        const V n = glm::cross(axis, tangent);
        if (k) {
            p += tangent * (size / float(steps));
            join(mesh, std::uint32_t(mesh.vertices.size()) - 2, 2);
        }
        const float r = radius * (1.f - 0.91f * glm::smoothstep(0.71f, 1.f, t));
        const V c = tint * (0.26f + 1.24f * t);
        for (float side : {-1.f, 1.f})
            mesh.vertices.push_back({p + axis * (side * r), n, {}, glm::vec4(c * (1.f + 0.15f * side), 1)});
    }
}

struct Reef {
    static constexpr float cellSize = 96.f;
    std::map<std::pair<int, int>, MeshData> patches;
    int colonies = 0;

    // A fluted mound or a flared table with a pale growing edge. All rings share
    // the same irregular outline. Embed the foot below the sloping triangle.
    static void head(MeshData& mesh, V root, V tint, float radius, float height, float phase, bool table) {
        constexpr int sides = 10;
        const auto start = std::uint32_t(mesh.vertices.size());
        for (int ring = 0; ring < 4; ++ring) {
            const float scale =
                table ? std::array{0.38f, 0.32f, 1.f, 0.91f}[ring] : std::array{0.85f, 1.f, 0.86f, 0.52f}[ring];
            const float y = ring == 0 ? -0.5f * radius : height * std::array{0.f, 0.31f, 0.68f, 0.89f}[ring];
            const float rise =
                table ? std::array{0.f, -0.72f, -0.41f, 0.91f}[ring] : std::array{-0.2f, 0.f, 0.54f, 0.88f}[ring];
            const float light = std::array{0.31f, 0.52f, 0.85f, 1.14f}[ring];
            for (int n = 0; n < sides; ++n) {
                const float a = n * (6.283185f / sides);
                const float rib = 0.14f * std::sin(a * 3 + phase) + 0.09f * std::cos(a * 4 - phase);
                const V dir = radial(a + phase);
                const V p = root + dir * (radius * scale * (1.f + rib)) + up * (y + height * 0.46f * rib);
                const V normal = dir * std::sqrt(1.f - rise * rise) + up * rise;
                const V colour = tint * (light + 0.48f * rib) + (ring == 3 && table ? V(0.13f, 0.11f, 0.066f) : V(0));
                mesh.vertices.push_back({p, normal, {}, glm::vec4(colour, 1)});
                if (ring == 0) continue;
                const auto k = start + (ring - 1) * sides;
                const auto a0 = k + n, a1 = k + (n + 1) % sides;
                mesh.indices.insert(mesh.indices.end(), {a0, a0 + sides, a1, a1, a0 + sides, a1 + sides});
            }
        }
        const auto centre = std::uint32_t(mesh.vertices.size());
        mesh.vertices.push_back({root + up * height * (table ? 0.77f : 1.f), up, {}, glm::vec4(tint, 1)});
        for (int n = 0; n < sides; ++n)
            mesh.indices.insert(mesh.indices.end(), {centre, centre - sides + (n + 1) % sides, centre - sides + n});
    }

    void grow(const MeshData& bed) {
        Random random{79543u};
        constexpr V hues[] = {{0.273f, 0.151f, 0.071f},
                              {0.163f, 0.18f, 0.057f},
                              {0.35f, 0.178f, 0.127f},
                              {0.146f, 0.093f, 0.076f},
                              {0.283f, 0.219f, 0.108f}};
        for (std::size_t k = 0; k < bed.indices.size(); k += 3) {
            const auto& a = bed.vertices[bed.indices[k]];
            const auto& b = bed.vertices[bed.indices[k + 1]];
            const auto& c = bed.vertices[bed.indices[k + 2]];
            if (std::min({a.color.a, b.color.a, c.color.a}) > 0.81f) continue;
            const auto ab = b.position - a.position, ac = c.position - a.position;
            const auto normal = glm::cross(ab, ac);
            // Equal density per square metre on the coarse shelf and fine inlets.
            if (normal.y <= 0.f || normal.y < 0.91f * glm::length(normal)) continue;
            if (random.uniform() > std::min(0.37f, 0.006f * normal.y)) continue;
            P uv{random.uniform(), random.uniform()};
            if (uv.x + uv.y > 1.f) uv = P(1) - uv;
            const V root = a.position + ab * uv.x + ac * uv.y;
            const float sand = a.color.a + (b.color.a - a.color.a) * uv.x + (c.color.a - a.color.a) * uv.y;
            if (root.y > -1.05f || root.y < -6.5f || random.uniform() > 1.f - glm::smoothstep(0.22f, 0.81f, sand))
                continue;
            auto& mesh = patches[{int(std::floor(root.x / cellSize)), int(std::floor(root.z / cellSize))}];
            ++colonies;
            const V hue = hues[random.next() % 5];
            const float radius = random.uniform(0.35f, 1.12f);
            const float height = std::min(radius * random.uniform(0.55f, 1.1f), -root.y - 0.64f);
            const bool table = random.uniform() < 0.42f;
            const float phase = random.uniform(0.f, 6.283185f);
            head(mesh, root, hue, radius, height, phase, table);
            const int count = 1 + int(random.next() % 3);
            for (int j = 0; j < count; ++j) {
                const V offset = radial(phase + j * 2.39f) * radius * 0.79f;
                const V at = root + offset - up * (glm::dot(offset, normal) / normal.y);
                // Keep satellites on the same support triangle, including at a ridge edge.
                const float u = glm::cross(at - a.position, ac).y / normal.y;
                const float v = glm::cross(ab, at - a.position).y / normal.y;
                if (u < 0 || v < 0 || u + v > 1 || at.y > -0.9f) continue;
                const float scale = random.uniform(0.38f, 0.73f);
                head(mesh, at, hue * random.uniform(0.67f, 1.25f), radius * scale,
                     std::min(height * scale, -at.y - 0.57f), phase + j + 0.7f, table && j == 0);
            }
        }
    }
};
} // namespace demo::island
