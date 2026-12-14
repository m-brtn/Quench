#pragma once

// A waterfront neighbourhood in metres. The same centre lines set the curbs,
// the road markings and the frontages where a building can stand.
#include "Island.h"
#include <array>
#include <initializer_list>

namespace demo::island {
struct StreetPlan {
    struct Link {
        P a, b;
        float half;
        int street;
    };
    struct Street {
        int begin, end;
        float length;
    };
    std::vector<Link> links;
    std::vector<Street> streets;
    std::vector<P> bulbs;
    static constexpr float grade = 1.65f;
    static constexpr std::array<float, 5> driveways{-83.f, -46.f, -12.5f, 45.f, 75.f};
    static constexpr float north = 95.f;
    static V world(P p, float h = 0.f) { return {p.x, grade + h, p.y}; }
    static P normal(P d) { return {-d.y, d.x}; }
    static float distance(P p, const Link& l) {
        const P d = l.b - l.a;
        return glm::length(p - l.a - d * glm::clamp(glm::dot(p - l.a, d) / glm::dot(d, d), 0.f, 1.f));
    }
    // Trim back the adjoining tangents to make room for a bend. A street
    // remains straight all the way to the start of the corner.
    void route(float half, std::initializer_list<P> points, float fillet = 10.f) {
        const int first = int(links.size());
        float length = 0.f;
        P p = *points.begin();
        auto line = [&](P q) {
            const float lengthHere = glm::distance(p, q);
            if (lengthHere < 0.001f) return;
            links.push_back({p, q, half, int(streets.size())});
            p = q;
            length += lengthHere;
        };
        for (auto it = points.begin() + 1; it != points.end() - 1; ++it) {
            const P corner = *it, u = *(it - 1) - corner, v = *(it + 1) - corner;
            const float r = std::min(fillet, 0.46f * std::min(glm::length(u), glm::length(v)));
            const P a = corner + glm::normalize(u) * r, b = corner + glm::normalize(v) * r;
            line(a);
            for (int i = 1; i <= 9; ++i) {
                const float f = i / 9.f;
                line(a * ((1 - f) * (1 - f)) + corner * (2 * f * (1 - f)) + b * (f * f));
            }
        }
        line(*(points.end() - 1));
        streets.push_back({first, int(links.size()), length});
    }
    struct Sample {
        P point, along;
        float half;
    };
    Sample sample(const Street& s, float arc) const {
        for (int i = s.begin; i < s.end; ++i) {
            const auto& l = links[i];
            const float length = glm::distance(l.a, l.b);
            if (arc <= length || i == s.end - 1) {
                const P t = (l.b - l.a) / length;
                return {l.a + t * glm::clamp(arc, 0.f, length), t, l.half};
            }
            arc -= length;
        }
        return {};
    }
    explicit StreetPlan(P west, P spine, P east) {
        // The through route, a quay road behind the villas and the old
        // road around the headland. Their connections define the long blocks.
        route(4.38f, {{12, -74}, {12, -8}, {27, 32}, spine}, 19);
        route(3.1f, {{-89, -75}, {-37, -75}, {12, -74}, {46, -79}, {85, -79}}, 13);
        route(3.15f, {{-76, -75}, {-76, -20}, {-53, 4}, {-53, 48}, {-34, 66}, west}, 12);
        route(3.02f, {{-76, -32}, {12, -32}});
        route(2.84f, {{-53, 16}, {21, 16}});
        route(3.05f, {{-34, 66}, {26, 66}});
        // A residential loop, a service spur and short lanes ending in
        // turning heads. Streets reach the quay at deliberately offset points.
        route(3.05f, {{12, -50}, {62, -50}, {79, -33}, {79, 7}, {54, 32}, {26, 32}}, 14);
        route(2.74f, {{52, -50}, {52, -79}});
        route(3.02f, {{54, 32}, {76, 54}, east}, 12);
        route(2.34f, {{79, -8}, {47, -8}, {39, 0}}, 7);
        route(2.26f, {{-53, 34}, {-77, 34}, {-84, 41}}, 6);
        route(2.36f, {{-18, -32}, {-18, -11}}, 6);
        bulbs = {{39, 0}, {-84, 41}, {-18, -11}};
    }
    bool clear(P p, float margin) const {
        for (const auto& l : links)
            if (distance(p, l) < l.half + margin) return false;
        for (P c : bulbs)
            if (glm::distance(p, c) < 5.2f + margin) return false;
        return true;
    }
    // Combine distinct rights of way before extracting their edges. This
    // yields a single asphalt surface and a continuous curb around each block.
    struct Field {
        float edge = 20, paint = 20;
        int id = -1;
        float overlap = 20;
        void add(float d, int street) {
            if (id == street)
                edge = std::min(edge, d);
            else if (d < edge) {
                overlap = edge;
                edge = d;
                id = street;
            } else
                overlap = std::min(overlap, d);
        }
    };
    struct Corner {
        P pos;
        float edge, paint;
    };
    static Corner cut(Corner a, Corner b, float iso) {
        const float t = (iso - a.edge) / (b.edge - a.edge);
        return {glm::mix(a.pos, b.pos, t), iso, glm::mix(a.paint, b.paint, t)};
    }
    // Lower the curb at the crossings and the five slip drives. Use the
    // same function at both edges of each strip and on its vertical return.
    static float curbTop(Corner p) {
        const float x = p.pos.x, z = p.pos.y;
        float cutback = 0.f;
        if (std::abs(x - 12) < 6.f) {
            const float d = std::min(std::abs(z + 61), std::abs(z + 23));
            cutback = 1.f - glm::smoothstep(1.f, 1.94f, d);
        }
        if (z < -77.f)
            for (float gate : driveways)
                cutback = std::max(cutback, 1.f - glm::smoothstep(1.48f, 2.45f, std::abs(x - gate)));
        // Keep the service entrance nearly level across the full width of the walk.
        const float ramp =
            (1.f - glm::smoothstep(1.71f, 2.38f, std::abs(x + 12.5f))) * (1.f - glm::smoothstep(-77.7f, -77.f, z));
        return 0.158f - cutback * 0.112f * (1.f - p.edge / 1.17f) - ramp * 0.103f * (p.edge / 1.17f);
    }
    // Evaluate chips from position so adjacent triangles meet even on bends.
    static float spall(P p) {
        const float coast = glm::smoothstep(43.f, 50.f, -p.y) * (1.f - glm::smoothstep(39.f, 46.f, std::abs(p.x)));
        if (coast <= 0.f) return 0.f;
        const float run = 0.56f * std::sin(p.x * 3.1f + p.y * 2.7f) + 0.44f * std::cos(p.y * 1.31f - p.x * 0.85f);
        const float grit = std::sin(p.x * 17.6f + p.y * 23.f) * std::cos(p.y * 11.7f - p.x * 7.9f);
        return coast * glm::smoothstep(-0.28f, 0.86f, run + 0.53f * grit);
    }
    // Chunks lost at the ends of the storm grate. The same centres
    // locate fallen stone in the gutter.
    static constexpr float breaks[] = {-18.53f, -17.37f, -16.98f};
    static float brokenLip(P p, float edge) {
        if (p.y > -77.f || p.y < -78.f || p.x < -19.f || p.x > -16.5f || edge >= 0.175f) return 0.f;
        const float grain = 0.019f * std::sin(51.f * p.x - 39.f * p.y) + 0.012f * std::cos(78.f * p.y + 43.f * p.x);
        float loss = 0.f;
        for (float x : breaks) {
            const float size = x == breaks[0] ? 0.151f : 0.103f;
            const float d = std::abs(p.x - x + 0.49f * edge) * 0.81f + edge * 0.67f;
            loss = std::max(loss, 1.f - glm::smoothstep(size * 0.37f, size, d + grain));
        }
        return loss * (1.f - glm::smoothstep(0.1f, 0.175f, edge)) * (0.074f + grain * 0.39f);
    }
    static void paving(MeshData& mesh, Corner a, Corner b, Corner c, int detail = 0) {
        constexpr float bevel = 0.032f, walk = 1.17f;
        const float lo = std::min({a.edge, b.edge, c.edge}), hi = std::max({a.edge, b.edge, c.edge});
        if (lo > walk) return;
        // Only refine the narrow exposed lip at the harbour. Split in the
        // original field, so the road boundary and the wall still coincide.
        if (detail && lo < 0.205f && hi > 0.f) {
            const auto middle = [](Corner u, Corner v) {
                return Corner{(u.pos + v.pos) * 0.5f, (u.edge + v.edge) * 0.5f, (u.paint + v.paint) * 0.5f};
            };
            const auto ab = middle(a, b), bc = middle(b, c), ca = middle(c, a);
            paving(mesh, a, ab, ca, detail - 1);
            paving(mesh, ab, b, bc, detail - 1);
            paving(mesh, ca, bc, c, detail - 1);
            paving(mesh, ab, bc, ca, detail - 1);
            return;
        }
        // Run slab joints across the walk, including its cap and face.
        const P tangent = (b.pos - a.pos) * (c.edge - a.edge) - (c.pos - a.pos) * (b.edge - a.edge);
        const auto along = [&](P point) { return std::abs(tangent.x) > std::abs(tangent.y) ? point.x : point.y; };
        const auto polygon = [&](float lo, float hi, bool sidewalk) {
            Corner poly[6];
            int count = 0;
            const auto edge = [&](Corner p, Corner q) {
                if (p.edge >= lo && p.edge <= hi) poly[count++] = p;
                for (float iso : {p.edge < q.edge ? lo : hi, p.edge < q.edge ? hi : lo})
                    if ((p.edge < iso && q.edge > iso) || (q.edge < iso && p.edge > iso))
                        poly[count++] = cut(p, q, iso);
            };
            edge(a, b);
            edge(b, c);
            edge(c, a);
            if (count < 3) return;
            const auto first = std::uint32_t(mesh.vertices.size());
            const V tint = sidewalk ? V(0.35f, 0.327f, 0.278f) : V(0.116f, 0.109f, 0.101f);
            // Finish 11 separates cast concrete from the plaster on buildings.
            const glm::vec4 color(tint, sidewalk ? 11.f / 8.f : 0.f);
            const auto top = [&](Corner p) {
                if (!sidewalk) return 0.039f;
                const float h = curbTop(p);
                const float damage = spall(p.pos) * (1.f - glm::smoothstep(0.f, 0.179f, p.edge));
                const float nose = std::max(0.f, bevel - p.edge);
                const float joint = 0.008f * glm::smoothstep(41.f, 49.f, -p.pos.y) *
                                    (1.f - glm::smoothstep(0.f, 0.012f, std::abs(p.edge - 0.19f)));
                const float chip = std::max(0.048f * damage, brokenLip(p.pos, p.edge));
                return h - (nose + chip + joint) * glm::smoothstep(0.06f, 0.15f, h);
            };
            for (int k = 0; k < count; ++k) {
                const auto& p = poly[k];
                mesh.vertices.push_back({world(p.pos, top(p)), up, {p.edge, sidewalk ? along(p.pos) : p.paint}, color});
                if (k >= 2) mesh.indices.insert(mesh.indices.end(), {first, first + k - 1, first + k});
            }
            if (!sidewalk) return;
            V area{};
            for (int k = 2; k < count; ++k)
                area += glm::cross(mesh.vertices[first + k - 1].position - mesh.vertices[first].position,
                                   mesh.vertices[first + k].position - mesh.vertices[first].position);
            if (area.y > 1.e-9f)
                for (int k = 0; k < count; ++k) mesh.vertices[first + k].normal = glm::normalize(area);
            for (int k = 0; k < count; ++k) {
                const auto& p = poly[k];
                const auto& q = poly[(k + 1) % count];
                if (p.edge != q.edge || (p.edge != 0 && p.edge != walk)) continue;
                const V d = world(q.pos) - world(p.pos);
                if (glm::dot(d, d) < 1.e-10f) continue;
                const V n = glm::normalize(glm::cross(d, up));
                const auto base = std::uint32_t(mesh.vertices.size());
                for (Corner v : {p, q})
                    for (float y : {0.f, top(v)})
                        mesh.vertices.push_back({world(v.pos, y), n, {v.edge, along(v.pos)}, color});
                mesh.indices.insert(mesh.indices.end(), {base, base + 2, base + 1, base + 1, base + 2, base + 3});
            }
        };
        if (lo < 0) polygon(-50, 0, false);
        if (hi > 0 && lo < bevel) polygon(0, bevel, true);
        if (std::min({a.pos.y, b.pos.y, c.pos.y}) >= -41.f) {
            if (hi > bevel && lo < walk) polygon(bevel, walk, true);
            return;
        }
        if (hi > bevel && lo < 0.178f) polygon(bevel, 0.178f, true);
        if (hi > 0.178f && lo < 0.19f) polygon(0.178f, 0.19f, true);
        if (hi > 0.19f && lo < 0.202f) polygon(0.19f, 0.202f, true);
        if (hi > 0.202f && lo < walk) polygon(0.202f, walk, true);
    }
    void pave(MeshData& mesh) const {
        constexpr int side = 321, mid = side / 2;
        constexpr float cell = 0.625f;
        std::vector<Field> field(side * side);
        const auto locate = [](int x, int y) { return P(float(x - mid), float(y - mid)) * cell; };
        const auto stamp = [&](P a, P b, float half, auto sampleField) {
            const P low = (glm::min(a, b) - P(half + 3)) / cell + P(mid);
            const P high = (glm::max(a, b) + P(half + 3)) / cell + P(mid);
            for (int j = std::max(0, int(low.y)); j <= std::min(side - 1, int(high.y)); ++j)
                for (int i = std::max(0, int(low.x)); i <= std::min(side - 1, int(high.x)); ++i)
                    sampleField(field[std::size_t(j * side + i)], locate(i, j));
        };
        for (const auto& l : links)
            stamp(l.a, l.b, l.half, [&](Field& f, P x) {
                // The three northbound roads continue beyond the local mesh.
                // Keep the last metres straight and cut the mesh at the seam.
                const float d = l.b.y == north && x.y > north - 1.6f ? std::abs(x.x - l.b.x) : distance(x, l);
                f.add(d - l.half, l.street);
                if (l.street == 0 && d < std::abs(f.paint))
                    f.paint = (glm::dot(x - l.a, normal(l.b - l.a)) < 0 ? -d : d);
            });
        for (P p : bulbs) stamp(p, p, 5.2f, [&](Field& f, P x) { f.add(glm::length(x - p) - 5.2f, -2); });
        const auto at = [&](int i, int j) {
            const auto& f = field[std::size_t(j * side + i)];
            const float blend = std::max(0.f, 1.f - std::abs(f.edge - f.overlap) / 3.8f);
            const float edge = f.edge - 0.95f * blend * blend;
            // Keep the double yellow line off the side roads.
            return Corner{locate(i, j), edge, glm::clamp(f.paint, -8.f, 8.f)};
        };
        for (int j = 0; j < mid + int(north / cell); ++j)
            for (int i = 0; i < side - 1; ++i) {
                const auto a = at(i, j), b = at(i + 1, j), c = at(i, j + 1), d = at(i + 1, j + 1);
                if (std::min({a.edge, b.edge, c.edge, d.edge}) > 1.17f) continue;
                const bool inlet = std::abs(a.pos.x + 18.f) < 2.8f && std::abs(a.pos.y + 78.f) < 1.5f;
                const int detail = inlet ? 4 : (a.pos.y < -41.f && std::abs(a.pos.x) < 48.f ? 2 : 0);
                paving(mesh, a, c, b, detail);
                paving(mesh, b, c, d, detail);
            }
    }
};
} // namespace demo::island
