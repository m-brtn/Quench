#pragma once

// Mesh helpers shared by the court's builders (the architecture, the furniture, the bar's fitting-out, the props
// and the terrace sets). They append to or return the engine's MeshData; none of them knows a finish or a place.
//
// Two lathes turn a profile about the y axis, and they take it in OPPOSITE directions:
//   lathePoints  a list of (radius, height) points with the part's outside on the RIGHT of the way along them: up
//                the outside from the foot, then inward over the top. Appends to a mesh at a centre.
//   latheSheet   a function of 0..1 that gives (radius, height) with the outside on the LEFT: outward over the top
//                from the axis, then down the outside (alongBends makes one from corners with rounds). Returns a
//                mesh about the origin.
// A profile handed to the wrong one comes out inside out, which shows as a black or missing part on single-sided
// finishes.

#include <quench/render/MeshBuilder.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>
#include <vector>

namespace squall::kit {

using glm::mat4;
using glm::vec2;
using glm::vec3;
using glm::vec4;
using quench::render::MeshData;

inline constexpr float kPi = std::numbers::pi_v<float>;

// A hash of two integers, 0..1: a different tint for each stone, slat or board.
inline float grain(int x, int y) {
    std::uint32_t n = static_cast<std::uint32_t>(x) * 0x7feb352du + static_cast<std::uint32_t>(y) * 0x846ca68bu;
    n ^= n >> 16;
    n *= 0x7feb352du;
    n ^= n >> 15;
    return static_cast<float>(n >> 8) * (1.0f / 16777216.0f);
}

// Tileable noise, so the pores in the limestone and the figure in the wood continue over texture boundaries: `uv`
// in 0..1 over nx by ny cells.
inline float noise(vec2 uv, int nx, int ny) {
    const vec2 p = uv * vec2(nx, ny);
    const int x = int(std::floor(p.x)), y = int(std::floor(p.y));
    const vec2 t = glm::smoothstep(vec2(0), vec2(1), glm::fract(p));
    return std::lerp(std::lerp(grain(x % nx, y % ny), grain((x + 1) % nx, y % ny), t.x),
                     std::lerp(grain(x % nx, (y + 1) % ny), grain((x + 1) % nx, (y + 1) % ny), t.x), t.y);
}

// A flat quad of four own vertices, facing along cross(b - a, c - a). Its UVs are planar in the world, 0.68 to a
// metre, so they stay at a fixed size across a beveled joint or a cut stone: (x, z) on faces that look up or down,
// (the horizontal axis the face runs along, -y) on the others.
inline void quad(MeshData& mesh, vec3 a, vec3 b, vec3 c, vec3 d, vec3 tint = vec3(1)) {
    const vec3 n = glm::normalize(glm::cross(b - a, c - a));
    vec3 u, minusV;
    if (std::abs(n.y) > 0.7f) {
        u = {1, 0, 0};
        minusV = {0, 0, -1};
    } else {
        u = std::abs(n.x) > std::abs(n.z) ? vec3(0, 0, 1) : vec3(1, 0, 0);
        minusV = {0, 1, 0};
    }
    const vec3 tangent = glm::normalize(u - n * glm::dot(u, n));
    const vec4 frame(tangent, glm::dot(glm::cross(n, tangent), minusV) >= 0 ? 1.0f : -1.0f);
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    for (auto p : {a, b, c, d}) {
        mesh.vertices.push_back({p, n, vec2(glm::dot(p, u), -glm::dot(p, minusV)) * 0.68f, vec4(tint, 1), frame});
    }
    mesh.indices.insert(mesh.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
}

// A rectangle that faces up at height y: x from l to r, z from b to f.
inline void floorQuad(MeshData& m, float l, float r, float b, float f, float y, vec3 tint = vec3(1)) {
    quad(m, {l, y, b}, {l, y, f}, {r, y, f}, {r, y, b}, tint);
}

// An axis-aligned box of six quads from its low to its high corner.
inline void box(MeshData& m, vec3 lo, vec3 hi, vec3 tint = vec3(1)) {
    const float l = lo.x, b = lo.y, k = lo.z;
    const float r = hi.x, t = hi.y, f = hi.z;
    floorQuad(m, l, r, k, f, t, tint);
    quad(m, {l, b, k}, {r, b, k}, {r, b, f}, {l, b, f}, tint);
    quad(m, {l, b, f}, {r, b, f}, {r, t, f}, {l, t, f}, tint);
    quad(m, {r, b, k}, {l, b, k}, {l, t, k}, {r, t, k}, tint);
    quad(m, {r, b, f}, {r, b, k}, {r, t, k}, {r, t, f}, tint);
    quad(m, {l, b, k}, {l, b, f}, {l, t, f}, {l, t, k}, tint);
}

// A quad of four corners in order around it, each with its own normal, uv and tangent, wound to face along them:
// the way to smooth normals and to UVs of one's own.
struct Corner {
    vec3 position;
    vec3 normal;
    vec2 uv;
    vec4 tangent;
};

inline void corners(MeshData& m, const std::array<Corner, 4>& c, vec3 tint = vec3(1)) {
    const auto first = static_cast<std::uint32_t>(m.vertices.size());
    for (const auto& k : c) m.vertices.push_back({k.position, k.normal, k.uv, vec4(tint, 1), k.tangent});
    const vec3 facing = glm::cross(c[1].position - c[0].position, c[2].position - c[0].position);
    if (glm::dot(facing, c[0].normal + c[2].normal) >= 0)
        m.indices.insert(m.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    else
        m.indices.insert(m.indices.end(), {first, first + 2, first + 1, first, first + 3, first + 2});
}

// The tangent along +u for a normal, with the sign that points the bitangent toward -v (Vertex::tangent).
inline vec4 tangentFrame(vec3 normal, vec3 alongU, vec3 alongV) {
    return vec4(alongU, glm::dot(glm::cross(normal, alongU), -alongV) >= 0 ? 1.0f : -1.0f);
}

// A quad that faces along `facing`, its corners in either order.
inline void facingQuad(MeshData& m, vec3 a, vec3 b, vec3 c, vec3 d, vec3 facing, vec3 tint = vec3(1)) {
    if (glm::dot(glm::cross(b - a, c - a), facing) >= 0)
        quad(m, a, b, c, d, tint);
    else
        quad(m, a, d, c, b, tint);
}

// A disc a floor is cut around (the pool's round end with its coping).
struct Disc {
    vec2 centre;
    float radius;
    float outside(vec2 p) const { return glm::distance(p, centre) - radius; }
};

// The part of a convex polygon (in the xz plane) outside a disc: its corners outside, the points where its sides
// cross the circle and, between those, the circle in steps of 0.02 rad. Empty where the disc covers it.
inline std::vector<vec2> outsideDisc(std::span<const vec2> polygon, const Disc& disc) {
    const std::size_t n = polygon.size();
    std::size_t start = 0;
    while (start < n && disc.outside(polygon[start]) < 0) ++start;
    if (start == n) return {};
    // Between an end inside the circle and one outside it, by halving.
    const auto crossing = [&](vec2 p, vec2 q, float lo, float hi) {
        const bool loOutside = disc.outside(glm::mix(p, q, lo)) >= 0;
        for (int k = 0; k < 40; ++k) {
            const float mid = 0.5f * (lo + hi);
            if ((disc.outside(glm::mix(p, q, mid)) >= 0) == loOutside)
                lo = mid;
            else
                hi = mid;
        }
        return glm::mix(p, q, 0.5f * (lo + hi));
    };
    std::vector<vec2> out;
    vec2 entered{};
    const auto arcTo = [&](vec2 to) {
        const float a = std::atan2(entered.y - disc.centre.y, entered.x - disc.centre.x);
        float turn = std::atan2(to.y - disc.centre.y, to.x - disc.centre.x) - a;
        if (turn > kPi) turn -= 2 * kPi;
        if (turn < -kPi) turn += 2 * kPi;
        const int steps = std::max(1, int(std::ceil(std::abs(turn) / 0.02f)));
        for (int j = 1; j < steps; ++j) {
            const float u = a + turn * float(j) / float(steps);
            out.push_back(disc.centre + disc.radius * vec2(std::cos(u), std::sin(u)));
        }
        out.push_back(to);
    };
    for (std::size_t k = 0; k < n; ++k) {
        const vec2 p = polygon[(start + k) % n], q = polygon[(start + k + 1) % n];
        const bool pOutside = disc.outside(p) >= 0, qOutside = disc.outside(q) >= 0;
        if (pOutside) out.push_back(p);
        if (pOutside && !qOutside) {
            entered = crossing(p, q, 0, 1);
            out.push_back(entered);
        } else if (!pOutside && qOutside) {
            arcTo(crossing(p, q, 0, 1));
        } else if (pOutside && qOutside) {
            // The circle can still cut into a side between two corners outside it.
            const vec2 e = q - p;
            const float nearest = std::clamp(glm::dot(disc.centre - p, e) / glm::dot(e, e), 0.0f, 1.0f);
            if (disc.outside(glm::mix(p, q, nearest)) < 0) {
                entered = crossing(p, q, 0, nearest);
                out.push_back(entered);
                arcTo(crossing(p, q, nearest, 1));
            }
        }
    }
    std::vector<vec2> kept;
    for (vec2 p : out)
        if (kept.empty() || glm::distance(p, kept.back()) > 1e-5f) kept.push_back(p);
    while (kept.size() > 1 && glm::distance(kept.front(), kept.back()) <= 1e-5f) kept.pop_back();
    if (kept.size() < 3) kept.clear();
    return kept;
}

// The part of a convex polygon (in the xz plane) inside a disc: the counterpart of outsideDisc, for a floor that ends
// at an arc from within (the deck inside the foot of curved steps). Empty where the polygon lies outside the disc.
inline std::vector<vec2> insideDisc(std::span<const vec2> polygon, const Disc& disc) {
    const std::size_t n = polygon.size();
    // Between an end inside the circle and one outside it, by halving.
    const auto crossing = [&](vec2 p, vec2 q, float lo, float hi) {
        const bool loInside = disc.outside(glm::mix(p, q, lo)) < 0;
        for (int k = 0; k < 40; ++k) {
            const float mid = 0.5f * (lo + hi);
            if ((disc.outside(glm::mix(p, q, mid)) < 0) == loInside)
                lo = mid;
            else
                hi = mid;
        }
        return glm::mix(p, q, 0.5f * (lo + hi));
    };
    // Where a side dips into the circle between two corners outside it: how far along it lies nearest the centre.
    const auto dip = [&](vec2 p, vec2 q) {
        const vec2 e = q - p;
        const float nearest = std::clamp(glm::dot(disc.centre - p, e) / glm::dot(e, e), 0.0f, 1.0f);
        return disc.outside(glm::mix(p, q, nearest)) < 0 ? nearest : -1.0f;
    };
    std::vector<vec2> out;
    vec2 left{};
    // Along the circle from where the outline left it to where it comes back in.
    const auto arcTo = [&](vec2 to) {
        const float a = std::atan2(left.y - disc.centre.y, left.x - disc.centre.x);
        float turn = std::atan2(to.y - disc.centre.y, to.x - disc.centre.x) - a;
        if (turn > kPi) turn -= 2 * kPi;
        if (turn < -kPi) turn += 2 * kPi;
        const int steps = std::max(1, int(std::ceil(std::abs(turn) / 0.02f)));
        for (int j = 1; j < steps; ++j) {
            const float u = a + turn * float(j) / float(steps);
            out.push_back(disc.centre + disc.radius * vec2(std::cos(u), std::sin(u)));
        }
        out.push_back(to);
    };
    std::size_t start = 0;
    while (start < n && disc.outside(polygon[start]) >= 0) ++start;
    if (start == n) {
        // No corner inside: at most a sliver between one side and the circle.
        for (std::size_t k = 0; k < n; ++k) {
            const vec2 p = polygon[k], q = polygon[(k + 1) % n];
            const float nearest = dip(p, q);
            if (nearest < 0) continue;
            out.push_back(crossing(p, q, 0, nearest));
            left = crossing(p, q, nearest, 1);
            out.push_back(left);
            arcTo(out.front());
            break;
        }
    } else {
        for (std::size_t k = 0; k < n; ++k) {
            const vec2 p = polygon[(start + k) % n], q = polygon[(start + k + 1) % n];
            const bool pInside = disc.outside(p) < 0, qInside = disc.outside(q) < 0;
            if (pInside) out.push_back(p);
            if (pInside && !qInside) {
                left = crossing(p, q, 0, 1);
                out.push_back(left);
            } else if (!pInside && qInside) {
                arcTo(crossing(p, q, 0, 1));
            } else if (!pInside && !qInside) {
                const float nearest = dip(p, q);
                if (nearest >= 0) {
                    arcTo(crossing(p, q, 0, nearest));
                    left = crossing(p, q, nearest, 1);
                    out.push_back(left);
                }
            }
        }
    }
    std::vector<vec2> kept;
    for (vec2 p : out)
        if (kept.empty() || glm::distance(p, kept.back()) > 1e-5f) kept.push_back(p);
    while (kept.size() > 1 && glm::distance(kept.front(), kept.back()) <= 1e-5f) kept.pop_back();
    if (kept.size() < 3) kept.clear();
    return kept;
}

// Triangles over a simple polygon in the xz plane (ears cut off one by one), each wound to face up. No holes.
inline std::vector<std::uint32_t> upwardTriangles(std::span<const vec2> p) {
    const auto cross = [](vec2 a, vec2 b) { return a.x * b.y - a.y * b.x; };
    float area = 0;
    for (std::size_t i = 0; i < p.size(); ++i) area += cross(p[i], p[(i + 1) % p.size()]);
    std::vector<std::uint32_t> left(p.size());
    for (std::uint32_t i = 0; i < left.size(); ++i) left[i] = i;
    if (area < 0) std::reverse(left.begin(), left.end()); // counter-clockwise in (x, z)
    const auto within = [&](vec2 x, vec2 a, vec2 b, vec2 c) {
        return cross(b - a, x - a) > 0 && cross(c - b, x - b) > 0 && cross(a - c, x - c) > 0;
    };
    // Counter-clockwise in (x, z) is clockwise seen from above: each triangle goes in reverse.
    std::vector<std::uint32_t> triangles;
    while (left.size() > 3) {
        const std::size_t m = left.size();
        std::size_t ear = m, flattest = 0;
        float flat = std::numeric_limits<float>::max();
        for (std::size_t i = 0; i < m && ear == m; ++i) {
            const vec2 a = p[left[(i + m - 1) % m]], b = p[left[i]], c = p[left[(i + 1) % m]];
            const float turn = cross(b - a, c - b);
            if (std::abs(turn) < flat) {
                flat = std::abs(turn);
                flattest = i;
            }
            if (turn <= 1e-9f) continue;
            bool empty = true;
            for (std::size_t j = 0; j < m && empty; ++j)
                if (j != i && j != (i + m - 1) % m && j != (i + 1) % m) empty = !within(p[left[j]], a, b, c);
            if (empty) ear = i;
        }
        if (ear == m) {
            left.erase(left.begin() + static_cast<std::ptrdiff_t>(flattest)); // a corner on a straight side
            continue;
        }
        triangles.insert(triangles.end(), {left[(ear + 1) % m], left[ear], left[(ear + m - 1) % m]});
        left.erase(left.begin() + static_cast<std::ptrdiff_t>(ear));
    }
    triangles.insert(triangles.end(), {left[2], left[1], left[0]});
    return triangles;
}

// A floor over a simple polygon in the xz plane at height y, mapped as floorQuad maps it (white, no tint).
inline void floorPolygon(MeshData& m, std::span<const vec2> polygon, float y) {
    const auto first = static_cast<std::uint32_t>(m.vertices.size());
    for (vec2 p : polygon)
        m.vertices.push_back({vec3(p.x, y, p.y), vec3(0, 1, 0), p * 0.68f, vec4(1), vec4(1, 0, 0, 1)});
    for (std::uint32_t i : upwardTriangles(polygon)) m.indices.push_back(first + i);
}

// A round pipe swept along a path that lies in a plane, smooth, open at both ends: `axis` is the unit normal of
// that plane (along a ladder's rungs), so the rings stay in the same frame. u runs around it, v counts the path's
// points.
inline void pipe(MeshData& mesh, std::span<const vec3> path, vec3 axis, float radius, int sides = 16) {
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    for (std::size_t i = 0; i < path.size(); ++i) {
        const vec3 tangent = glm::normalize(path[std::min(i + 1, path.size() - 1)] - path[i == 0 ? 0 : i - 1]);
        const vec3 b = glm::normalize(glm::cross(tangent, axis));
        for (int s = 0; s <= sides; ++s) {
            const float a = 2 * kPi * float(s) / sides;
            const vec3 n = std::cos(a) * axis + std::sin(a) * b;
            mesh.vertices.push_back({path[i] + radius * n, n, {float(s) / sides, float(i)}, vec4(1), vec4(tangent, 1)});
            if (i == 0 || s == 0) continue;
            const auto p = first + static_cast<std::uint32_t>(i * (sides + 1) + s);
            mesh.indices.insert(mesh.indices.end(), {p - sides - 2, p - sides - 1, p, p - sides - 2, p, p - 1});
        }
    }
}

// The lathe for a list of points. Pottery and spun metal shades are surfaces of revolution: `profile` holds
// (radius, height) points over `centre`, with the part's outside on the RIGHT of the way along them: up the outside
// from the foot and then inward over the top (a face that goes outward looks down). The normals are interpolated
// through each shoulder; u runs around, v is minus the height (m). The house's quality asks for 64 to 72 sides on
// what is seen close; the default is what the court's older parts were turned with.
inline void lathePoints(MeshData& mesh, vec3 centre, std::span<const vec2> profile, vec3 tint, int sides = 24) {
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    for (std::size_t j = 0; j < profile.size(); ++j) {
        const vec2 slope = glm::normalize(profile[std::min(j + 1, profile.size() - 1)] - profile[j ? j - 1 : 0]);
        for (int i = 0; i <= sides; ++i) {
            const float u = float(i) / sides;
            const vec3 radial(std::cos(u * 2 * kPi), 0, std::sin(u * 2 * kPi));
            const vec3 normal = radial * slope.y + vec3(0, -slope.x, 0);
            const vec3 t(-radial.z, 0, radial.x);
            mesh.vertices.push_back({centre + radial * profile[j].x + vec3(0, profile[j].y, 0),
                                     normal,
                                     {u, -profile[j].y},
                                     vec4(tint, 1),
                                     vec4(t, -1)});
            if (j == 0 || i == 0) continue;
            const auto n = first + static_cast<std::uint32_t>(j * (sides + 1) + i);
            mesh.indices.insert(mesh.indices.end(), {n - sides - 2, n - 1, n, n - sides - 2, n, n - sides - 1});
        }
    }
}

// A frame at `origin`, turned by `yaw` about y.
inline mat4 pose(vec3 origin, float yaw = 0.0f) {
    return glm::rotate(glm::translate(mat4(1.0f), origin), yaw, vec3(0, 1, 0));
}

// Appends a part to a batch through `model`, its vertex colours times `tint`.
inline void append(MeshData& batch, const MeshData& part, const mat4& model, vec3 tint) {
    auto first = static_cast<std::uint32_t>(batch.vertices.size());
    const glm::mat3 linear(model), normals = glm::transpose(glm::inverse(linear));
    for (auto v : part.vertices) {
        v.position = vec3(model * vec4(v.position, 1));
        v.normal = glm::normalize(normals * v.normal);
        v.tangent = vec4(glm::normalize(linear * vec3(v.tangent)), v.tangent.w);
        v.color *= vec4(tint, 1);
        batch.vertices.push_back(v);
    }
    for (auto index : part.indices) batch.indices.push_back(first + index);
}

// The frame of a part that runs from a to b: its y axis along the run, its origin at the middle.
inline mat4 spanFrame(vec3 a, vec3 b) {
    const vec3 axis = glm::normalize(b - a);
    const vec3 across = std::abs(axis.x) > 0.97f ? vec3(0, 0, 1) : vec3(1, 0, 0);
    const vec3 side = glm::normalize(glm::cross(across, axis));
    return {vec4(glm::cross(axis, side), 0), vec4(axis, 0), vec4(side, 0), vec4((a + b) * 0.5f, 1)};
}

// Milled timber with eased corners from a to b, `width` by `depth` across, in the frame spanFrame(a, b) gives:
// append it through that frame. The grain runs along the length at the scale of the wood's scan (0.6 m to a
// repeat), shifted by where the piece starts.
inline MeshData beam(vec3 a, vec3 b, float width, float depth) {
    const float x = width * 0.5f, z = depth * 0.5f, bevel = 0.0035f, h = glm::length(b - a) * 0.5f;
    const std::array<vec2, 8> rim{{{x - bevel, z},
                                   {-x + bevel, z},
                                   {-x, z - bevel},
                                   {-x, -z + bevel},
                                   {-x + bevel, -z},
                                   {x - bevel, -z},
                                   {x, -z + bevel},
                                   {x, z - bevel}}};
    MeshData mesh;
    float perimeter = 0;
    for (std::size_t j = 0; j < rim.size(); ++j) {
        const auto p = rim[j], q = rim[(j + 1) % rim.size()], edge = q - p;
        const vec3 n = glm::normalize(vec3(edge.y, 0, -edge.x));
        const vec4 tangent(glm::normalize(vec3(edge.x, 0, edge.y)), -1);
        const float next = perimeter + glm::length(edge);
        const float offset = glm::dot(a, vec3(0.39f, 0.71f, 0.19f));
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        mesh.vertices.push_back({{p.x, -h, p.y}, n, {perimeter / 0.6f + offset, offset + h / 0.6f}, vec4(1), tangent});
        mesh.vertices.push_back({{p.x, h, p.y}, n, {perimeter / 0.6f + offset, offset - h / 0.6f}, vec4(1), tangent});
        mesh.vertices.push_back({{q.x, h, q.y}, n, {next / 0.6f + offset, offset - h / 0.6f}, vec4(1), tangent});
        mesh.vertices.push_back({{q.x, -h, q.y}, n, {next / 0.6f + offset, offset + h / 0.6f}, vec4(1), tangent});
        mesh.indices.insert(mesh.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
        perimeter = next;
    }
    // Fan the ends of the stock separately to keep a crisp cut face.
    for (const float side : {-1.0f, 1.0f}) {
        const auto start = static_cast<std::uint32_t>(mesh.vertices.size());
        for (auto p : rim)
            mesh.vertices.push_back({{p.x, h * side, p.y}, {0, side, 0}, p / 0.6f, vec4(1), {1, 0, 0, side}});
        for (std::uint32_t j = 2; j < rim.size(); ++j) {
            if (side > 0)
                mesh.indices.insert(mesh.indices.end(), {start, start + j, start + j - 1});
            else
                mesh.indices.insert(mesh.indices.end(), {start, start + j - 1, start + j});
        }
    }
    return mesh;
}

// What round rods are cut from: a unit tube about y and the disc that closes an end.
struct RodStock {
    explicit RodStock(int sides = 16)
        : tube(quench::render::cylinderMesh(1.0f, 0.5f, sides)), cap(quench::render::diskMesh(1.0f, sides)) {}
    MeshData tube, cap;
};

// A round rod from a to b in the frame `placement`, closed at both ends.
inline void rod(MeshData& batch, const RodStock& stock, const mat4& placement, vec3 a, vec3 b, float radius,
                vec3 tint) {
    const mat4 model = glm::scale(spanFrame(a, b), {radius, glm::length(b - a), radius});
    append(batch, stock.tube, placement * model, tint);
    append(batch, stock.cap, placement * glm::translate(model, {0, 0.5f, 0}), tint);
    append(batch, stock.cap, placement * glm::rotate(glm::translate(model, {0, -0.5f, 0}), kPi, {1, 0, 0}), tint);
}

// A smooth sheet over a grid of columns by rows cells: position(u, v) gives each point for u and v in 0..1 (it is
// also asked a little outside that range, for the slopes). The normal is cross(d/dv, d/du), so a sheet faces the
// viewer when u runs to the right and v downward; uv = (u, v), the tangent along +u.
template <class Position>
MeshData sheet(int columns, int rows, Position position) {
    MeshData data;
    for (int j = 0; j <= rows; ++j) {
        for (int i = 0; i <= columns; ++i) {
            const float u = float(i) / float(columns), v = float(j) / float(rows);
            constexpr float e = 0.001f;
            const vec3 along = position(u + e, v) - position(u - e, v), down = position(u, v + e) - position(u, v - e);
            data.vertices.push_back({position(u, v),
                                     glm::normalize(glm::cross(down, along)),
                                     {u, v},
                                     vec4(1),
                                     vec4(glm::normalize(along), 1)});
            if (i > 0 && j > 0) {
                const auto d = static_cast<std::uint32_t>(data.vertices.size() - 1), c = d - 1, b = d - columns - 1,
                           a = b - 1;
                data.indices.insert(data.indices.end(), {a, c, b, b, c, d});
            }
        }
    }
    return data;
}

// A path of straight runs joined by quarter rounds, by its length: corners (radius, height) with the round's radius
// (the first and the last corner have none).
struct Bend {
    vec2 at;
    float round;
};
// The point at `t` (0..1) of the way along such a path.
template <std::size_t N>
vec2 alongBends(const std::array<Bend, N>& bends, float t) {
    // Each corner is cut back by its round on both runs; the arc is walked by its angle.
    std::array<vec2, 2 * N> ends{};
    std::array<float, 2 * N> lengths{};
    float total = 0;
    for (std::size_t i = 0; i < N; ++i) {
        const vec2 in = i > 0 ? glm::normalize(bends[i].at - bends[i - 1].at) : vec2(0);
        const vec2 out = i + 1 < N ? glm::normalize(bends[i + 1].at - bends[i].at) : vec2(0);
        const float r = i > 0 && i + 1 < N ? bends[i].round : 0.0f;
        ends[2 * i] = bends[i].at - in * r;
        ends[2 * i + 1] = bends[i].at + out * r;
        lengths[2 * i] = 0.5f * kPi * r;
        if (i > 0) total += lengths[2 * i - 1] = glm::distance(ends[2 * i - 1], ends[2 * i]);
        total += lengths[2 * i];
    }
    float left = std::clamp(t, 0.0f, 1.0f) * total;
    for (std::size_t k = 0; k + 1 < 2 * N; ++k) {
        if (left > lengths[k] && k + 2 < 2 * N) {
            left -= lengths[k];
            continue;
        }
        const float s = lengths[k] > 0 ? std::min(left / lengths[k], 1.0f) : 0.0f;
        if (k % 2) return glm::mix(ends[k], ends[k + 1], s);
        // A quarter round about the corner's inside: from the run in to the run out.
        const vec2 corner = bends[k / 2].at, a = ends[k] - corner, b = ends[k + 1] - corner;
        const float angle = 0.5f * kPi * s;
        return corner + a + b - a * std::sin(angle) - b * std::cos(angle);
    }
    return ends.back();
}

// The lathe for a profile given as a function. A part turned about the y axis as a sheet of `around` by `along`
// cells: profile(v) gives the radius and the height along its outline for v from 0 to 1, with the part's outside
// on the LEFT of the way along it: outward over the top from the axis and then down the outside (a cup: out over
// the inside of its bottom, up the inside, over the lip, down the outside to its foot). Smooth normals; uv = (u
// around, v along); about the origin, to be appended through a frame. Start a little off the axis (a radius of a
// millimetre or two), so the grid has no pole.
template <class Profile>
MeshData latheSheet(int around, int along, Profile profile) {
    return sheet(around, along, [&](float u, float v) {
        const vec2 p = profile(std::clamp(v, 0.0f, 1.0f));
        const float a = -2.0f * kPi * u;
        return vec3(p.x * std::cos(a), p.y, p.x * std::sin(a));
    });
}

// Lays a scan flat over a turned part (a stone top): `centre` in the scan at the axis, a metre to `scale` of the
// scan, the scan turned by `turn` (rad) about the axis; a vertex's height over `datum` shifts it along the scan's
// diagonal, so the part's side shows the scan too.
inline void layScan(MeshData& mesh, vec2 centre, float scale, float turn, float datum) {
    const vec2 right(std::cos(turn), std::sin(turn)), ahead(-right.y, right.x);
    for (auto& v : mesh.vertices) {
        const vec2 p(v.position.x, v.position.z);
        v.uv = centre + scale * (vec2(glm::dot(p, right), glm::dot(p, ahead)) + 0.5f * (v.position.y - datum));
    }
}

} // namespace squall::kit
