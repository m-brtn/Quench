#pragma once
#include "Island.h"
#include <glm/ext/matrix_transform.hpp>

namespace demo::island {

// Construction-time bounds, discarded after the town has been planted.
struct Obstacle {
    V centre, half;
    bool overlaps(V p, V radius) const { return glm::all(glm::lessThanEqual(glm::abs(centre - p), half + radius)); }
};

inline V extent(const glm::mat3& m, V half) {
    return glm::abs(m[0]) * half.x + glm::abs(m[1]) * half.y + glm::abs(m[2]) * half.z;
}

struct TreeShape {
    struct Part {
        V centre, half;
        float blade;
    };
    std::vector<Part> parts;
    // Keep short runs of adjacent triangles together instead of reserving
    // the whole space below a leaning crown. Include the coarser mesh too.
    void include(const Plant& plant, bool palm) {
        for (const auto* mesh : {&plant.stem, &plant.leaves}) {
            const auto& indices = mesh->indices;
            // Group four neighbouring pinnae per bound. Keep shorter runs
            // on the coarser fans and the distant cutouts.
            const bool pinnae = palm && mesh == &plant.leaves && !indices.empty() && mesh->vertices.front().uv.x >= 2.f;
            const std::size_t step = pinnae ? 144 : palm ? 36 : 96;
            for (std::size_t i = 0; i < indices.size(); i += step) {
                V lo(1e4f), hi(-1e4f);
                float freedom = 0;
                for (auto j = i; j < std::min(i + step, indices.size()); ++j) {
                    const auto& v = mesh->vertices[indices[j]];
                    lo = glm::min(lo, v.position);
                    hi = glm::max(hi, v.position);
                    if (palm && v.color.a < 0.97f) freedom = std::max(freedom, v.uv.y);
                }
                parts.push_back({(lo + hi) * 0.5f, (hi - lo) * 0.5f, freedom});
            }
        }
    }

    // Try different bearings without moving the root out of its bed.
    // In a narrow yard prefer a sheltered or younger tree to a cut-off crown.
    bool fit(const std::vector<Obstacle>& obstacles, glm::mat4& model, glm::vec4& sway, float& windLimit,
             bool palm) const {
        const V foot(model[3]);
        std::vector<Obstacle> nearby;
        const float reach = 2.6f * sway.x;
        for (auto& o : obstacles)
            if (o.overlaps(foot, V(reach))) nearby.push_back(o);
        if (nearby.empty()) return true;
        const float seed = -sway.w - (palm ? 0.75f : 2.f);
        const P bias(seed - 0.5f, glm::fract(7.31f * seed) - 0.5f);
        struct Trial {
            float width, height, wind;
        };
        constexpr Trial trials[] = {{1, 1, 32},        {1, 1, 9},         {0.85f, 1, 5},
                                    {0.74f, 0.74f, 5}, {0.53f, 0.49f, 4}, {0.36f, 0.32f, 4}};
        for (auto test : trials) {
            const float height = sway.x * test.height;
            const auto scale = glm::scale(glm::mat4(1), V(test.width, test.height, test.width));
            for (int i = 0; i < 8; ++i) {
                const auto candidate = glm::rotate(model, i * 2.399963f, up) * scale;
                const glm::mat3 m(candidate);
                bool hit = false;
                for (auto& part : parts) {
                    // Match the fixed growth bias in plantSway. Bound the wind
                    // rotation and movement of leaf tips in any direction.
                    V p = part.centre, half = part.half;
                    const float top = glm::clamp((p.y + half.y) * 0.113f, 0.f, 1.f);
                    const float bottom = glm::clamp((p.y - half.y) * 0.113f, 0.f, 1.f);
                    const V bend = V(bias.x, 0, bias.y) * (palm ? 3.5f : 2.16f);
                    p += bend * (0.5f * (top * top + bottom * bottom));
                    half += glm::abs(bend) * (0.5f * (top * top - bottom * bottom));
                    if (palm) {
                        const float sag = 0.46f * part.blade * part.blade;
                        p.y -= sag;
                        half.y += sag;
                    } else {
                        const float lean = glm::dot(glm::abs(bias), P(std::abs(p.x) + half.x, std::abs(p.z) + half.z));
                        half += top * V(0.82f * lean * std::abs(bias.y), 0.41f * lean + 0.24f,
                                        0.82f * lean * std::abs(bias.x));
                    }
                    const V centre = m * p;
                    V box = extent(m, half);
                    const float y = std::abs(centre.y) + box.y;
                    const float radius = glm::length(P(std::abs(centre.x) + box.x, std::abs(centre.z) + box.z));
                    const float angle = 0.01f * test.wind * std::min(1.f, y / height);
                    const float motion =
                        palm ? height * 0.134f * std::min(1.55f, test.wind / 15.f) * part.blade : sway.z;
                    const float drift = angle * (y + 0.5f * angle * radius);
                    box += V(drift, angle * (radius + 0.5f * angle * y), drift) + V(motion + 0.07f);
                    for (auto& o : nearby)
                        if (o.overlaps(foot + centre, box)) {
                            hit = true;
                            break;
                        }
                    if (hit) break;
                }
                if (hit) continue;
                model = candidate;
                sway.x = height;
                if (palm)
                    windLimit = test.wind;
                else
                    sway.y = std::max(sway.y, 8.f * 32.f / test.wind);
                return true;
            }
        }
        return false;
    }
};
} // namespace demo::island
