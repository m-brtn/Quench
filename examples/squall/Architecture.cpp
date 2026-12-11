#include "Architecture.h"
#include "Finish.h"
#include "RainShelter.h"
#include "Vegetation.h"

#include <quench/render/MeshBuilder.h>
#include <quench/render/Renderer.h>

#include <squall_stone_shaders.h>

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <span>
#include <vector>

namespace squall {
namespace {

using namespace quench;
using namespace quench::render;
using glm::vec2;
using glm::vec3;
using glm::vec4;

constexpr float kPi = std::numbers::pi_v<float>;

// Every finish gets one mesh, shared by all the details made of that material.
enum class Finish {
    Paving,
    Joint,
    Coping,
    Mosaic,
    Steel,
    Plaster,
    Timber,
    Bronze,
    Glass,
    Lamp,
    Soil,
    Linen,
    Grate,
    Litter,
    PoolRim,
    InteriorWood,
    PoolLens,
    BarFloor,
    Render,   // the white render of the pool's steps
    NoseTile, // the row of glazed tiles on each step's nose
    Count
};
constexpr auto kCount = static_cast<std::size_t>(Finish::Count);
struct Fabric {
    std::array<MeshData, kCount> meshes;
    MeshData& operator[](Finish f) { return meshes[static_cast<std::size_t>(f)]; }
};

float grain(int x, int y) {
    std::uint32_t n = static_cast<std::uint32_t>(x) * 0x7feb352du + static_cast<std::uint32_t>(y) * 0x846ca68bu;
    n ^= n >> 16;
    n *= 0x7feb352du;
    n ^= n >> 15;
    return static_cast<float>(n >> 8) * (1.0f / 16777216.0f);
}

// Tileable noise, so the pores in the limestone and the figure in the wood continue over texture boundaries.
float noise(vec2 uv, int nx, int ny) {
    const vec2 p = uv * vec2(nx, ny);
    const int x = int(std::floor(p.x)), y = int(std::floor(p.y));
    const vec2 t = glm::smoothstep(vec2(0), vec2(1), glm::fract(p));
    return std::lerp(std::lerp(grain(x % nx, y % ny), grain((x + 1) % nx, y % ny), t.x),
                     std::lerp(grain(x % nx, (y + 1) % ny), grain((x + 1) % nx, (y + 1) % ny), t.x), t.y);
}

struct GrainSample {
    float tint, relief, roughness;
};

GrainSample finishAt(Finish finish, vec2 uv) {
    if (finish == Finish::Mosaic) {
        const vec2 tiles = uv * 12.0f;
        const vec2 cell = glm::fract(tiles);
        const float seam = std::min({cell.x, cell.y, 1.0f - cell.x, 1.0f - cell.y});
        const float glaze = glm::smoothstep(0.008f, 0.06f, seam);
        const float kiln = grain(int(tiles.x), int(tiles.y));
        return {std::lerp(0.42f, 0.77f + 0.23f * kiln, glaze), glaze * 0.28f,
                std::lerp(0.96f, 0.55f + 0.2f * kiln, glaze)};
    }
    if (finish == Finish::Render) {
        // A white pool render with crushed marble in it: a slow mottle, a fine grain and a few grey chips.
        const float mottle = noise(uv, 5, 5), fine = noise(uv, 64, 64);
        const float chip = grain(int(uv.x * 256.0f), int(uv.y * 256.0f)) > 0.94f ? 0.16f : 0.0f;
        return {0.86f + 0.08f * mottle + 0.06f * fine - chip, 0.05f * fine, 0.52f + 0.2f * fine};
    }
    const float drift = noise(uv, 3, 5);
    const float bands = std::cos(2 * kPi * (uv.y * 31.0f + drift * 1.2f));
    const float fibers = noise(uv, 6, 150);
    return {0.77f + 0.09f * bands + 0.14f * fibers, 0.08f * bands + 0.1f * fibers, 0.76f + 0.2f * fibers};
}

using Pixel = std::array<std::uint8_t, 4>;
std::uint8_t byte(float x) { return static_cast<std::uint8_t>(std::clamp(x, 0.0f, 1.0f) * 255 + 0.5f); }

Result<void> detailMaps(Scene& scene, MaterialDesc& material, Finish finish) {
    constexpr int side = 256;
    std::vector<GrainSample> relief(side * side);
    std::array<std::vector<Pixel>, 3> maps;
    for (auto& map : maps) map.resize(side * side);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) relief[y * side + x] = finishAt(finish, vec2(x + 0.5f, y + 0.5f) / float(side));
    auto height = [&](int x, int y) { return relief[((y + side) % side) * side + (x + side) % side].relief; };
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const int i = y * side + x;
            const auto s = relief[i];
            const auto v = byte(s.tint);
            maps[0][i] = {v, v, v, 255};
            maps[1][i] = {255, byte(s.roughness), 255, 255};
            const vec3 n =
                glm::normalize(vec3(height(x - 1, y) - height(x + 1, y), height(x, y + 1) - height(x, y - 1), 1.0f));
            maps[2][i] = {byte(0.5f + 0.5f * n.x), byte(0.5f + 0.5f * n.y), byte(0.5f + 0.5f * n.z), 255};
        }
    }
    for (std::size_t i = 0; i < maps.size(); ++i) {
        auto id = scene.addTexture({side, side, std::as_bytes(std::span(maps[i])), false, true, material.name});
        if (!id) return Error{id.error()};
        material.textures[i] = *id;
    }
    return {};
}

// Planar UVs stay at a fixed size in metres across a beveled joint or a cut stone.
void quad(MeshData& mesh, vec3 a, vec3 b, vec3 c, vec3 d, vec3 tint = vec3(1)) {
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

void floorQuad(MeshData& m, float l, float r, float b, float f, float y, vec3 tint = vec3(1)) {
    quad(m, {l, y, b}, {l, y, f}, {r, y, f}, {r, y, b}, tint);
}

void box(MeshData& m, vec3 lo, vec3 hi, vec3 tint = vec3(1)) {
    const float l = lo.x, b = lo.y, k = lo.z;
    const float r = hi.x, t = hi.y, f = hi.z;
    floorQuad(m, l, r, k, f, t, tint);
    quad(m, {l, b, k}, {r, b, k}, {r, b, f}, {l, b, f}, tint);
    quad(m, {l, b, f}, {r, b, f}, {r, t, f}, {l, t, f}, tint);
    quad(m, {r, b, k}, {l, b, k}, {l, t, k}, {r, t, k}, tint);
    quad(m, {r, b, f}, {r, b, k}, {r, t, k}, {r, t, f}, tint);
    quad(m, {l, b, k}, {l, b, f}, {l, t, f}, {l, t, k}, tint);
}

// A quad of four corners in order around it, each with its own normal, uv and tangent, wound to face along them.
struct Corner {
    vec3 position;
    vec3 normal;
    vec2 uv;
    vec4 tangent;
};

void corners(MeshData& m, const std::array<Corner, 4>& c, vec3 tint = vec3(1)) {
    const auto first = static_cast<std::uint32_t>(m.vertices.size());
    for (const auto& k : c) m.vertices.push_back({k.position, k.normal, k.uv, vec4(tint, 1), k.tangent});
    const vec3 facing = glm::cross(c[1].position - c[0].position, c[2].position - c[0].position);
    if (glm::dot(facing, c[0].normal + c[2].normal) >= 0)
        m.indices.insert(m.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    else
        m.indices.insert(m.indices.end(), {first, first + 2, first + 1, first, first + 3, first + 2});
}

// The tangent along +u for a normal, with the sign that points the bitangent toward -v (Vertex::tangent).
vec4 frame(vec3 normal, vec3 alongU, vec3 alongV) {
    return vec4(alongU, glm::dot(glm::cross(normal, alongU), -alongV) >= 0 ? 1.0f : -1.0f);
}

// A quad that faces along `facing`, its corners in either order.
void facingQuad(MeshData& m, vec3 a, vec3 b, vec3 c, vec3 d, vec3 facing, vec3 tint = vec3(1)) {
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
std::vector<vec2> outsideDisc(std::span<const vec2> polygon, const Disc& disc) {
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

// Triangles over a simple polygon in the xz plane (ears cut off one by one), each wound to face up.
std::vector<std::uint32_t> upwardTriangles(std::span<const vec2> p) {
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

// A floor over a polygon in the xz plane at height y, mapped as floorQuad maps it.
void floorPolygon(MeshData& m, std::span<const vec2> polygon, float y) {
    const auto first = static_cast<std::uint32_t>(m.vertices.size());
    for (vec2 p : polygon)
        m.vertices.push_back({vec3(p.x, y, p.y), vec3(0, 1, 0), p * 0.68f, vec4(1), vec4(1, 0, 0, 1)});
    for (std::uint32_t i : upwardTriangles(polygon)) m.indices.push_back(first + i);
}

void paving(Fabric& f, float l, float r, float b, float front, const Disc* cut = nullptr) {
    // The photographed floor covers 1.50 m and includes the narrow joints and pores of individual stones.
    // Separate the wider construction joints at 4.5 m. A slow change in the stone tone marks the low, damp
    // parts of the deck between them. The live water film supplies their moving normals and reflections.
    // Around a cut (the pool's round end) the stones are cut to its curve.
    constexpr float patch = 1.5f, cell = patch / 3;
    if (!cut) {
        floorQuad(f[Finish::Joint], l, r, b, front, -0.003f);
    } else {
        for (float z = b; z < front; z += patch) {
            for (float x = l; x < r; x += patch) {
                const float x1 = std::min(x + patch, r), z1 = std::min(z + patch, front);
                const std::array block{vec2(x, z), vec2(x1, z), vec2(x1, z1), vec2(x, z1)};
                const auto kept = outsideDisc(block, *cut);
                if (!kept.empty()) floorPolygon(f[Finish::Joint], kept, -0.003f);
            }
        }
    }
    auto& m = f[Finish::Paving];
    for (int j = int(std::floor(b / cell)); j * cell < front; ++j) {
        const float z = j * cell;
        const int course = int(std::floor(z / patch));
        const float z0 = std::max(b, z + (j % 9 == 0 ? 0.0015f : 0.0f));
        const float z1 = std::min(front, z + cell - ((j + 1) % 9 == 0 ? 0.0015f : 0.0f));
        for (int i = int(std::floor(l / cell)); i * cell < r; ++i) {
            const float x = i * cell;
            const float x0 = std::max(l, x + (i % 9 == 0 ? 0.0015f : 0.0f));
            const float x1 = std::min(r, x + cell - ((i + 1) % 9 == 0 ? 0.0015f : 0.0f));
            if (x1 <= x0 || z1 <= z0) continue;
            const auto first = m.vertices.size();
            const vec2 nearest = cut ? glm::clamp(cut->centre, vec2(x0, z0), vec2(x1, z1)) : vec2(0);
            if (!cut || cut->outside(nearest) >= 0) {
                floorQuad(m, x0, x1, z0, z1, 0);
            } else {
                const std::array stone{vec2(x0, z0), vec2(x1, z0), vec2(x1, z1), vec2(x0, z1)};
                const auto kept = outsideDisc(stone, *cut);
                if (kept.empty()) continue;
                floorPolygon(m, kept, 0);
            }
            for (std::size_t k = first; k < m.vertices.size(); ++k) {
                auto& v = m.vertices[k];
                const vec2 p(v.position.x, v.position.z);
                const vec2 uv = glm::fract(p * 0.019f + vec2(0.27f, 0.61f));
                const float depression = 0.65f * noise(uv, 9, 13) + 0.35f * noise(uv, 27, 17);
                const float damp = glm::smoothstep(0.34f, 0.71f, depression);
                const float tone = 1.0f - 0.26f * damp;
                v.color = vec4(tone * vec3(1.0f - 0.034f * damp, 1.0f, 1.0f + 0.012f * damp), 1);
                // The boundary of a row in the scan is at v=0.996. Change the offset at this actual grout line.
                v.uv = p / patch + vec2(grain(course, 29) * 2, 0.996f);
            }
        }
    }
}

// The line a coping follows, with the water on its inner side: a straight run from `start` along `along`, or, with a
// radius, an arc around `centre` whose angle (in the xz plane, from +x toward +z) starts at `phase` and changes by
// `turn` (+1 or -1) times the length over the radius.
struct Rim {
    vec3 start{}, along{}, outward{};
    vec2 centre{};
    float radius = 0.0f, phase = 0.0f, turn = 0.0f;
    float length = 0.0f;
    int pieces = 0; // the coping's stones; the grate's panels are half as long

    float angle(float t) const { return phase + turn * t / radius; }
    vec3 base(float t) const {
        if (radius == 0.0f) return start + along * t;
        const float u = angle(t);
        return {centre.x + radius * std::cos(u), 0.0f, centre.y + radius * std::sin(u)};
    }
    vec3 out(float t) const {
        if (radius == 0.0f) return outward;
        const float u = angle(t);
        return {std::cos(u), 0.0f, std::sin(u)};
    }
    vec3 dir(float t) const {
        if (radius == 0.0f) return along;
        const float u = angle(t);
        return turn * vec3(-std::sin(u), 0.0f, std::cos(u));
    }
    // A point `depth` m outward from the water's edge at `height` m.
    vec3 point(float t, float height, float depth) const { return base(t) + out(t) * depth + vec3(0, height, 0); }
    // Flat facets between a and b: one on a straight run, about 10 cm long on an arc.
    int facets(float a, float b) const { return radius == 0.0f ? 1 : std::max(1, int(std::ceil((b - a) / 0.1f))); }
};

// A box along a rim from a to b: across it from `in` to `out` m outward from the water's edge, from `low` to `high`.
void rimBox(MeshData& m, const Rim& rim, float a, float b, float in, float out, float low, float high, vec3 tint) {
    if (rim.radius == 0.0f) {
        const vec3 p = rim.point(a, low, in), q = rim.point(b, high, out);
        box(m, glm::min(p, q), glm::max(p, q), tint);
        return;
    }
    const int n = rim.facets(a, b);
    for (int k = 0; k < n; ++k) {
        const float s = glm::mix(a, b, float(k) / n), t = glm::mix(a, b, float(k + 1) / n);
        const vec3 side = rim.out(0.5f * (s + t));
        const auto at = [&](float u, float height, float depth) { return rim.point(u, height, depth); };
        facingQuad(m, at(s, high, in), at(t, high, in), at(t, high, out), at(s, high, out), {0, 1, 0}, tint);
        facingQuad(m, at(s, low, in), at(t, low, in), at(t, low, out), at(s, low, out), {0, -1, 0}, tint);
        facingQuad(m, at(s, low, in), at(t, low, in), at(t, high, in), at(s, high, in), -side, tint);
        facingQuad(m, at(s, low, out), at(t, low, out), at(t, high, out), at(s, high, out), side, tint);
    }
}

// Each coping piece has a projecting nose. The dark slots behind it carry rain into a separate channel.
void edge(Fabric& f, const Rim& rim) {
    // The nose rolls over the inside face instead of ending in a razor edge. The slight fall drains away from the pool.
    constexpr std::array profile{vec2(-0.012f, -0.072f), vec2(-0.023f, -0.063f), vec2(-0.024f, -0.012f),
                                 vec2(-0.021f, -0.002f), vec2(-0.014f, 0.004f),  vec2(0.003f, 0.008f),
                                 vec2(0.333f, 0.004f),   vec2(0.340f, -0.002f),  vec2(0.340f, -0.063f)};
    const bool flip = glm::cross(rim.dir(0), rim.out(0)).y > 0;
    const float piece = rim.length / float(rim.pieces);
    auto& m = f[Finish::PoolRim];
    for (int i = 0; i < rim.pieces; ++i) {
        const float a = i * piece + 0.0016f, b = (i + 1) * piece - 0.0016f;
        const float tint = 0.86f + 0.14f * grain(i, rim.pieces);
        // Cut each coping strip from the inside of one scanned block. The only joint crosses the actual break.
        const float shift = grain(i, rim.pieces + 1);
        const float u0 = i % 2 ? 0.075f : 0.35f, v0 = i % 2 ? 0.23f : 0.48f;
        const int n = rim.facets(a, b);
        for (std::size_t j = 0; j + 1 < profile.size(); ++j) {
            for (int k = 0; k < n; ++k) {
                const float s = glm::mix(a, b, float(k) / n), t = glm::mix(a, b, float(k + 1) / n);
                // Each corner: its length along the rim and its point of the profile.
                const std::array<float, 4> lengths{s, t, t, s};
                const std::array<std::size_t, 4> points = flip ? std::array<std::size_t, 4>{j, j, j + 1, j + 1}
                                                               : std::array<std::size_t, 4>{j + 1, j + 1, j, j};
                const auto at = [&](int c) {
                    return rim.point(lengths[c], profile[points[c]].y, profile[points[c]].x);
                };
                const auto first = m.vertices.size();
                quad(m, at(0), at(1), at(2), at(3), vec3(tint));
                for (int c = 0; c < 4; ++c) {
                    auto& v = m.vertices[first + c];
                    v.uv = {u0 + 0.018f * shift + 0.237f * (lengths[c] - i * piece),
                            v0 + 0.022f * shift + 0.35f * (profile[points[c]].x + 0.025f)};
                    const vec3 along = rim.dir(lengths[c]);
                    v.tangent =
                        vec4(along, glm::dot(glm::cross(v.normal, along), -rim.out(lengths[c])) > 0 ? 1.0f : -1.0f);
                }
            }
        }
    }
    rimBox(f[Finish::Joint], rim, 0, rim.length, 0.0f, 0.338f, -0.071f, -0.023f, vec3(0.75f));
    rimBox(f[Finish::Joint], rim, 0, rim.length, 0.34f, 0.49f, -0.046f, -0.026f, vec3(0.56f));
    for (float d : {0.344f, 0.483f})
        rimBox(f[Finish::Steel], rim, 0, rim.length, d, d + 0.004f, -0.02f, -0.001f, vec3(0.54f));
    // Individual removable grate panels have a 3 mm break every half metre and chamfered slot edges. Around an arc
    // their slats run across it, fanning out.
    const int panels = 2 * rim.pieces;
    const float panel = rim.length / float(panels), slat = panel / 12.0f;
    for (int j = 0; j < panels; ++j) {
        for (int i = 0; i < 12; ++i) {
            const float a = panel * j + slat * i + 0.0035f + (i == 0 ? 0.0015f : 0.0f);
            const float b = panel * j + slat * (i + 1) - 0.0035f - (i == 11 ? 0.0015f : 0.0f);
            const vec3 tint(0.71f + 0.06f * grain(j, i));
            const std::array rib{vec2(a, -0.024f),          vec2(a, -0.005f), vec2(a + 0.002f, -0.003f),
                                 vec2(b - 0.002f, -0.003f), vec2(b, -0.005f), vec2(b, -0.024f)};
            for (std::size_t k = 0; k + 1 < rib.size(); ++k) {
                const auto at = [&](std::size_t n, float depth) { return rim.point(rib[n].x, rib[n].y, depth); };
                if (flip)
                    quad(f[Finish::Grate], at(k, 0.35f), at(k + 1, 0.35f), at(k + 1, 0.482f), at(k, 0.482f), tint);
                else
                    quad(f[Finish::Grate], at(k, 0.482f), at(k + 1, 0.482f), at(k + 1, 0.35f), at(k, 0.35f), tint);
            }
        }
    }
}

// A swept stainless pipe. The first local axis runs along the ladder rungs, so the rings stay in the same frame.
void pipe(MeshData& mesh, std::span<const vec3> path, vec3 axis, float radius) {
    constexpr int sides = 16;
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

void ladder(Fabric& f, float side, float z) {
    const float wall = side * 6.0f;
    const float cx = wall - side * 0.04f;
    for (float dz : {-0.31f, 0.31f}) {
        std::vector<vec3> path{{cx + side * 0.28f, 0.02f, z + dz}};
        for (int i = 0; i <= 20; ++i) {
            const float a = float(i) * kPi / 20;
            path.push_back({cx + side * 0.28f * std::cos(a), 0.54f + 0.30f * std::sin(a), z + dz});
        }
        path.push_back({cx - side * 0.28f, -1.18f, z + dz});
        pipe(f[Finish::Steel], path, {0, 0, 1}, 0.025f);
        const vec3 foot = path.front();
        const std::array flange{foot - vec3(0, 0.014f, 0), foot + vec3(0, 0.014f, 0)};
        pipe(f[Finish::Steel], flange, {1, 0, 0}, 0.063f);
    }
    for (int i = 0; i < 4; ++i) {
        const vec3 pos(cx - side * 0.28f, -0.12f - 0.30f * i, z);
        box(f[Finish::Steel], pos - vec3(0.052f, 0.017f, 0.31f), pos + vec3(0.052f, 0.017f, 0.31f));
        box(f[Finish::Bronze], pos + vec3(-0.034f, 0.017f, -0.24f), pos + vec3(0.034f, 0.022f, 0.24f));
    }
}

float mulchHeight(vec2 p) {
    const vec2 uv = glm::fract(p * 0.11f);
    return 0.289f + 0.037f * noise(uv, 15, 19) + 0.006f * noise(uv, 43, 37);
}

// Rain catches on the folded midrib and the turned edges of old leaves. A few longer, narrow leaflets
// lie mixed with broad shed leaves and splinters of bark in the photographed two-metre mulch bed.
void leafLitter(MeshData& mesh, vec2 lo, vec2 hi, float corner) {
    const vec2 middle = 0.5f * (lo + hi), halfSize = hi - middle;
    const int count = static_cast<int>((hi.x - lo.x) * (hi.y - lo.y) * 21);
    const int seed = static_cast<int>(lo.x * 31.0f);
    for (int i = 0; i < count; ++i) {
        auto sample = [&](int k) { return grain(i + seed, k); };
        const vec2 p = glm::mix(lo, hi, vec2(sample(1), sample(2)));
        const vec2 cornerOffset = glm::max(glm::abs(p - middle) - halfSize + corner, vec2(0));
        if (glm::length(cornerOffset) > corner - 0.21f) continue;
        const float kind = sample(3), angle = 2 * kPi * sample(4);
        const vec2 axis(std::cos(angle), std::sin(angle)), across(-axis.y, axis.x);
        const bool leaf = kind > 0.35f, frond = kind > 0.84f;
        const float length = (frond ? 0.29f : leaf ? 0.137f : 0.074f) * (0.52f + 0.65f * sample(5));
        const float width = length * (frond ? 0.033f : leaf ? 0.21f : 0.16f);
        const vec3 color = leaf ? glm::mix(vec3(0.068f, 0.046f, 0.019f), vec3(0.26f, 0.12f, 0.045f), sample(6))
                                : glm::mix(vec3(0.060f, 0.043f, 0.034f), vec3(0.19f, 0.135f, 0.074f), sample(6));
        const float curl = (leaf ? 0.15f : 0.055f) * length * sample(7);
        const float lateralBend = (sample(8) - 0.5f) * length * 0.26f;
        auto at = [&](float t, float side) {
            const float belly = std::sin(kPi * t);
            const vec2 q =
                p + axis * ((t - 0.5f) * length) + across * (belly * lateralBend + side * width * (0.035f + belly));
            const float ridge = (1.0f - std::abs(side)) * (leaf ? 0.20f : 0.49f) * width * belly;
            const float height = mulchHeight(q) + 0.0023f + ridge + curl * (t * t + 0.32f * side * side);
            return vec3(q.x, height, q.y);
        };
        for (int j = 0; j < 4; ++j) {
            const float t = j * 0.25f, next = t + 0.25f;
            quad(mesh, at(t, -1), at(t, 0), at(next, 0), at(next, -1), color);
            quad(mesh, at(t, 0), at(t, 1), at(next, 1), at(next, 0), color * 0.82f);
        }
    }
}

struct GardenEdge {
    vec2 centre;
    vec2 direction;
    vec3 at(float radius, float y) const {
        const vec2 p = centre + radius * direction;
        return {p.x, y, p.y};
    }
};

// Sweep a bullnose over the battered wall. Across the cap the top falls gently toward the planting.
// A narrow recessed joint connects separate straight blocks and the stones cut for the corners.
void gardenCap(MeshData& mesh, GardenEdge a, GardenEdge b, float corner, float distance, float length, int blocks,
               bool jointAtStart, bool jointAtEnd) {
    constexpr std::array profile{vec2(-.022f, .320f), vec2(-.004f, .320f), vec2(.007f, .325f),  vec2(.014f, .335f),
                                 vec2(.017f, .348f),  vec2(.015f, .362f),  vec2(.009f, .374f),  vec2(-.002f, .384f),
                                 vec2(-.018f, .390f), vec2(-.033f, .391f), vec2(-.090f, .388f), vec2(-.104f, .385f),
                                 vec2(-.115f, .378f), vec2(-.120f, .365f), vec2(-.120f, .295f)};
    const auto section = [&](float t, bool joint) {
        const GardenEdge edge{glm::mix(a.centre, b.centre, t), glm::normalize(glm::mix(a.direction, b.direction, t))};
        const vec3 along(-edge.direction.y, 0, edge.direction.x);
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        float across = 0;
        for (std::size_t k = 0; k < profile.size(); ++k) {
            const auto before = profile[k == 0 ? 0 : k - 1], after = profile[std::min(k + 1, profile.size() - 1)];
            const auto slope = glm::normalize(after - before);
            const vec3 n(slope.y * edge.direction.x, -slope.x, slope.y * edge.direction.y);
            across += glm::length(profile[k] - before);
            const vec3 p = edge.at(corner + profile[k].x, profile[k].y) - (joint ? .0025f : 0.0f) * n;
            const vec2 uv((distance + t * length) / 1.5f, 0.37f + across / 1.5f);
            mesh.vertices.push_back({p, n, uv, vec4(vec3(joint ? .64f : .91f), 1), vec4(along, 1)});
        }
        return first;
    };
    const auto connect = [&](std::uint32_t left, std::uint32_t right) {
        for (std::uint32_t k = 1; k < profile.size(); ++k) {
            mesh.indices.insert(mesh.indices.end(),
                                {left + k - 1, left + k, right + k, left + k - 1, right + k, right + k - 1});
        }
    };
    auto last = section(0.0f, jointAtStart);
    const float halfJoint = .002f / length;
    for (int i = 0; i < blocks; ++i) {
        const float start = float(i) / blocks, end = float(i + 1) / blocks;
        const bool joint = i + 1 < blocks || jointAtEnd;
        const auto append = [&](float t, bool recessed) {
            const auto next = section(t, recessed);
            connect(last, next);
            last = next;
        };
        if (i > 0 || jointAtStart) append(start + halfJoint, false);
        if (joint) append(end - halfJoint, false);
        append(end, joint);
    }
}

void gardenBed(Fabric& f, vec2 lo, vec2 hi, float corner) {
    constexpr int segments = 12;
    constexpr int count = 4 * (segments + 1);
    std::array<GardenEdge, count> ring;
    for (int j = 0; j < 4; ++j) {
        const vec2 centre(j < 2 ? hi.x - corner : lo.x + corner, j == 1 || j == 2 ? hi.y - corner : lo.y + corner);
        for (int i = 0; i <= segments; ++i) {
            const float angle = (j - 1 + float(i) / segments) * kPi * 0.5f;
            ring[j * (segments + 1) + i] = {centre, {std::cos(angle), std::sin(angle)}};
        }
    }
    const vec2 middle = 0.5f * (lo + hi);
    std::vector<vec2> outline;
    float perimeter = 0.0f;
    for (int i = 0; i < count; ++i) {
        const auto a = ring[i], b = ring[(i + 1) % count];
        const auto panel = [&](Finish finish, float r0, float y0, float r1, float y1, float tint) {
            quad(f[finish], a.at(r0, y0), a.at(r1, y1), b.at(r1, y1), b.at(r0, y0), vec3(tint));
        };
        panel(Finish::Joint, corner - 0.052f, 0, corner - 0.052f, 0.049f, 0.87f);
        panel(Finish::Paving, corner - 0.026f, 0.049f, corner - 0.016f, 0.33f, 0.79f + 0.05f * grain(i, 6));
        const int arc = i % (segments + 1);
        const bool straight = arc == segments;
        const float length = straight ? glm::length(b.centre - a.centre) : corner * kPi * 0.5f / segments;
        const int blocks = std::max(1, int(std::round(length / 0.92f)));
        gardenCap(f[Finish::Coping], a, b, corner, perimeter, length, blocks, straight || arc == 0,
                  straight || arc == segments - 1);
        perimeter += length;
        const vec2 from = a.centre + a.direction * (corner - 0.10f), to = b.centre + b.direction * (corner - 0.10f);
        const int steps = std::max(1, static_cast<int>(std::ceil(glm::distance(from, to) / 0.19f)));
        for (int k = 0; k < steps; ++k) outline.push_back(glm::mix(from, to, float(k) / steps));
    }
    auto& soil = f[Finish::Soil];
    auto addSoil = [&](vec2 p) {
        const float h = mulchHeight(p);
        const vec3 n =
            glm::normalize(vec3(h - mulchHeight(p + vec2(0.01f, 0)), 0.01f, h - mulchHeight(p + vec2(0, 0.01f))));
        const vec3 tangent = glm::normalize(vec3(n.y, -n.x, 0));
        const float shade = glm::mix(0.78f, 1.03f, glm::smoothstep(0.296f, 0.322f, h));
        soil.vertices.push_back({{p.x, h, p.y}, n, 0.5f * p, vec4(vec3(shade), 1), vec4(tangent, 1)});
    };
    const auto start = static_cast<std::uint32_t>(soil.vertices.size());
    addSoil(middle);
    const auto ringSize = static_cast<std::uint32_t>(outline.size());
    const int rings = static_cast<int>(std::ceil(glm::length(hi - middle) / 0.18f));
    for (int j = 0; j < rings; ++j) {
        const auto first = static_cast<std::uint32_t>(soil.vertices.size());
        for (std::uint32_t i = 0; i < ringSize; ++i) {
            addSoil(glm::mix(middle, outline[i], float(j + 1) / rings));
            const auto a = first + i, b = first + (i + 1) % ringSize;
            if (j == 0)
                soil.indices.insert(soil.indices.end(), {start, b, a});
            else
                soil.indices.insert(soil.indices.end(), {a - ringSize, b, a, a - ringSize, b - ringSize, b});
        }
    }
    leafLitter(f[Finish::Litter], lo, hi, corner);
}

// The tiled wall around the round end, smooth. Its tiles go on from the side walls' (whole tiles over the arc, so
// both side walls meet it at a joint between two).
void roundWall(MeshData& m, const Rim& rim) {
    const float uStart = rim.base(0).z * 0.68f; // the east wall's u (quad: z * 0.68) where the arc starts
    const float perMetre = std::round(rim.length * 0.68f * 12.0f) / 12.0f / rim.length;
    const int n = rim.facets(0, rim.length);
    constexpr float low = -2.02f, high = -0.034f, back = 0.12f;
    for (int k = 0; k < n; ++k) {
        const float s = rim.length * float(k) / n, t = rim.length * float(k + 1) / n;
        const auto corner = [&](float at, float y, float depth) {
            const vec3 normal = depth > 0 ? rim.out(at) : -rim.out(at);
            const vec3 alongU = -rim.dir(at); // u falls along the rim
            return Corner{rim.point(at, y, depth), normal, vec2(uStart - at * perMetre, -y * 0.68f),
                          frame(normal, alongU, vec3(0, -1, 0))};
        };
        corners(m, {corner(s, low, 0), corner(t, low, 0), corner(t, high, 0), corner(s, high, 0)});
        corners(m, {corner(s, low, back), corner(t, low, back), corner(t, high, back), corner(s, high, back)});
    }
}

// Entry steps around the round end, as in Roman-end pools: rings of white render, each nose wrapped in a row of
// 6 cm cobalt tiles (whole tiles along each ring), ending against the side walls' line.
void roundSteps(Fabric& f, vec2 centre, float radius) {
    constexpr int count = 4, facets = 189;
    constexpr float tread = 0.4f, tile = 0.06f, row = 1.0f / 12.0f; // the mosaic's map holds 12 tiles a side
    const auto radial = [](float a) { return vec3(std::cos(a), 0.0f, std::sin(a)); };
    const auto onward = [](float a) { return vec3(std::sin(a), 0.0f, -std::cos(a)); }; // toward falling angles
    const auto at = [&](float r, float a, float y) { return vec3(centre.x, y, centre.y) + r * radial(a); };
    const vec3 up(0, 1, 0), down(0, -1, 0);
    auto& render = f[Finish::Render];
    auto& nose = f[Finish::NoseTile];
    for (int i = 0; i < count; ++i) {
        const float outer = radius - tread * i, inner = outer - tread;
        const float top = -0.41f - 0.27f * i, below = i + 1 < count ? top - 0.27f : -2.0f;
        const float tiles = std::round(kPi * inner / tile);
        const auto u = [&](float a) { return -a / kPi * tiles * row; };
        // Where a facet's chord at radius r crosses the line a tile's width in from an end (the end at angle `end`,
        // the facet's other edge at `next`): the tread's row of tiles along the end lies between the two.
        const auto cut = [&](float r, float end, float next) {
            const vec3 p = at(r, end, top), q = at(r, next, top);
            return glm::mix(p, q, tile / (p.z - q.z));
        };
        for (int k = 0; k < facets; ++k) {
            const float a = -kPi * float(k) / facets, b = -kPi * float(k + 1) / facets;
            // The facets at the ends stop a tile's width short of them.
            const auto spot = [&](float r, float angle) {
                if (k == 0 && angle == a) return cut(r, a, b);
                if (k + 1 == facets && angle == b) return cut(r, b, a);
                return at(r, angle, top);
            };
            // The tread: render, then the row of tiles at its nose.
            const auto flat = [&](float r, float angle) {
                const vec3 p = spot(r, angle);
                return Corner{p, up, vec2(p.x, p.z) * 0.68f, vec4(1, 0, 0, 1)};
            };
            corners(render, {flat(inner + tile, a), flat(outer, a), flat(outer, b), flat(inner + tile, b)});
            const auto band = [&](float r, float angle) {
                const vec3 p = spot(r, angle);
                const float bearing = std::atan2(p.z - centre.y, p.x - centre.x);
                return Corner{p, up, vec2(u(bearing), (r - inner) / tile * row),
                              frame(up, onward(bearing), radial(bearing))};
            };
            corners(nose, {band(inner, a), band(inner + tile, a), band(inner + tile, b), band(inner, b)});
            // The riser: the row of tiles under the nose, then render down to the next tread.
            const auto riser = [&](float angle, float y, bool tiled) {
                const vec3 normal = -radial(angle);
                const vec2 uv =
                    tiled ? vec2(u(angle), row + (top - y) / tile * row) : vec2(-angle * inner * 0.68f, -y * 0.68f);
                return Corner{at(inner, angle, y), normal, uv, frame(normal, onward(angle), down)};
            };
            corners(nose,
                    {riser(a, top, true), riser(b, top, true), riser(b, top - tile, true), riser(a, top - tile, true)});
            corners(render, {riser(a, top - tile, false), riser(b, top - tile, false), riser(b, below, false),
                             riser(a, below, false)});
        }
        // The ends, toward the straight sides: a row of tiles along the tread's end, over the end's face of render
        // under a row of tiles.
        for (float side : {1.0f, -1.0f}) {
            const float endAngle = side > 0.0f ? 0.0f : -kPi, next = side > 0.0f ? -kPi / facets : -kPi + kPi / facets;
            const auto cap = [&](vec3 p) {
                return Corner{p, up, vec2(p.x / (tile / row), (centre.y - p.z) / tile * row),
                              frame(up, vec3(1, 0, 0), vec3(0, 0, -1))};
            };
            corners(nose, {cap(at(inner, endAngle, top)), cap(at(outer, endAngle, top)),
                           cap(cut(outer, endAngle, next)), cap(cut(inner, endAngle, next))});
            const vec3 normal(0, 0, 1);
            const auto end = [&](float x, float y, bool tiled) {
                const vec2 uv = tiled ? vec2(x / (tile / row), row + (top - y) / tile * row) : vec2(x, -y) * 0.68f;
                return Corner{vec3(centre.x + x, y, centre.y), normal, uv, frame(normal, vec3(1, 0, 0), down)};
            };
            const float x0 = side * inner, x1 = side * outer;
            corners(nose,
                    {end(x0, top - tile, true), end(x1, top - tile, true), end(x1, top, true), end(x0, top, true)});
            corners(render, {end(x0, -2.0f, false), end(x1, -2.0f, false), end(x1, top - tile, false),
                             end(x0, top - tile, false)});
        }
    }
}

void basin(Fabric& f) {
    // The coping's gutter ends 0.49 m out from the water's edge; around the round end the deck is cut 2 mm inside it.
    const Disc roundDeck{kRoundEnd, kPoolHalfWidth + 0.488f};
    paving(f, -23, -6.49f, -25, 22);
    paving(f, 6.49f, 23, -25, 22);
    paving(f, -6.49f, 6.49f, -25, kRoundEnd.y, &roundDeck);
    paving(f, -6.49f, 6.49f, 10.49f, 22);
    // Retain the elevated pool court where the gardens drop to the natural grade.
    for (float side : {-1.0f, 1.0f})
        box(f[Finish::Paving], {side * 22.94f - 0.06f, -2.26f, -25}, {side * 22.94f + 0.06f, -0.014f, 22});
    for (float z : {-24.94f, 21.94f})
        box(f[Finish::Paving], {-22.88f, -2.26f, z - 0.06f}, {22.88f, -0.014f, z + 0.06f});
    floorQuad(f[Finish::Soil], -180, 180, -180, 180, -2.25f, vec3(0.55f, 0.67f, 0.46f));
    for (auto& v : f[Finish::Soil].vertices) v.uv = vec2(v.position.x, v.position.z) * 0.5f;
    // The pool floor sits below the rounded, overhanging nose of the coping.
    box(f[Finish::Mosaic], {-6.12f, -2.12f, -10.12f}, {6.12f, -2.0f, 10.12f});
    const float straight = kPoolNorth - kRoundEnd.y;
    for (float s : {-1.0f, 1.0f}) {
        box(f[Finish::Mosaic], {s * 6.06f - 0.06f, -2.02f, kRoundEnd.y}, {s * 6.06f + 0.06f, -0.034f, 10.1f});
        edge(f, {.start = {s * kPoolHalfWidth, 0, kRoundEnd.y},
                 .along = {0, 0, 1},
                 .outward = {s, 0, 0},
                 .length = straight,
                 .pieces = int(straight)});
        box(f[Finish::PoolRim], {s * 6.245f - 0.245f, -0.075f, 10.0f}, {s * 6.245f + 0.245f, 0.009f, 10.49f});
    }
    box(f[Finish::Mosaic], {-6, -2.02f, 10.0f}, {6, -0.034f, 10.12f});
    edge(f, {.start = {-kPoolHalfWidth, 0, kPoolNorth},
             .along = {1, 0, 0},
             .outward = {0, 0, 1},
             .length = 12,
             .pieces = 12});
    // The round end, from the east side's end around by the south to the west side's.
    const Rim round{.centre = kRoundEnd,
                    .radius = kPoolHalfWidth,
                    .phase = 0.0f,
                    .turn = -1.0f,
                    .length = kPi * kPoolHalfWidth,
                    .pieces = 19};
    roundWall(f[Finish::Mosaic], round);
    edge(f, round);
    roundSteps(f, kRoundEnd, kPoolHalfWidth);
    for (const PoolLadder& l : kPoolLadders) ladder(f, l.side, l.z);
}

void roofBay(Fabric& f, float mid, float halfWidth, float eave, float rise, float back, float front) {
    // A shallow shell vault with a visible concrete edge and a softer, cedar-lined intrados.
    constexpr int segments = 24;
    auto point = [&](int i, float z, float lift) {
        const float u = float(i) / segments;
        return vec3(mid + (2.0f * u - 1.0f) * halfWidth, eave + rise * std::sin(u * kPi) + lift, z);
    };
    for (int i = 0; i < segments; ++i) {
        // The rear wall closes against the same vault profile as the soffit. Keep the outside masonry
        // continuous behind the board joints, even when the bar is seen from an oblique angle.
        const vec3 left = point(i, -23.91f, .012f), right = point(i + 1, -23.91f, .012f);
        const vec3 lowerLeft(left.x, 3.65f, left.z), lowerRight(right.x, 3.65f, right.z);
        const vec3 thickness(0, 0, -.41f);
        quad(f[Finish::Plaster], lowerLeft, lowerRight, right, left);
        quad(f[Finish::Plaster], lowerRight + thickness, lowerLeft + thickness, left + thickness, right + thickness);
        // Millimetre joints let the boards swell in humid air. Each board samples a different cut of the same wood.
        const float inset = .002f / (right.x - left.x);
        const vec3 face(0, 0, .042f);
        const vec3 l = glm::mix(left, right, inset) + face, r = glm::mix(right, left, inset) + face;
        auto& lining = f[Finish::InteriorWood];
        const auto first = lining.vertices.size();
        const int board = int((mid + 6.0f) * segments) + i;
        quad(lining, {l.x, .39f, l.z}, {r.x, .39f, r.z}, r, l, vec3(.91f + .09f * grain(board, 17)));
        for (std::size_t j = first; j < lining.vertices.size(); ++j) {
            auto& vertex = lining.vertices[j];
            vertex.uv =
                vec2(vertex.position.x - l.x, -vertex.position.y) * .85f + vec2(grain(board, 23), grain(board, 31));
        }
        quad(f[Finish::Plaster], point(i, back, 0.14f), point(i, front, 0.14f), point(i + 1, front, 0.14f),
             point(i + 1, back, 0.14f));
        quad(f[Finish::Timber], point(i, back, 0), point(i + 1, back, 0), point(i + 1, front, 0), point(i, front, 0),
             vec3(0.82f + 0.18f * grain(i, 31)));
        quad(f[Finish::Coping], point(i, front, 0), point(i + 1, front, 0), point(i + 1, front, 0.14f),
             point(i, front, 0.14f));
        quad(f[Finish::Plaster], point(i + 1, back, 0), point(i, back, 0), point(i, back, 0.14f),
             point(i + 1, back, 0.14f));
    }
    for (float s : {-1.0f, 1.0f})
        box(f[Finish::Bronze], {mid + s * halfWidth - 0.026f, eave - 0.075f, back},
            {mid + s * halfWidth + 0.026f, eave + 0.11f, front});
}

void sign(Fabric& f) {
    // Raised bronze letters on the travertine lintel. All coordinates below are in cap-height units.
    const vec3 origin(-2.4f, 3.16f, -17.12f);
    constexpr float height = 0.54f;
    auto stroke = [&](float offset, vec2 a, vec2 b) {
        const vec2 direction = glm::normalize(b - a);
        const vec2 width = vec2(-direction.y, direction.x) * 0.046f;
        auto at = [&](vec2 p, float depth) { return origin + vec3((offset + p.x) * height, p.y * height, depth); };
        a -= direction * 0.026f;
        b += direction * 0.026f;
        const std::array corners{a - width, b - width, b + width, a + width};
        quad(f[Finish::Bronze], at(corners[0], 0.028f), at(corners[1], 0.028f), at(corners[2], 0.028f),
             at(corners[3], 0.028f), vec3(1.55f, 1.47f, 1.3f));
        for (int i = 0; i < 4; ++i)
            quad(f[Finish::Bronze], at(corners[i], 0), at(corners[(i + 1) % 4], 0), at(corners[(i + 1) % 4], 0.028f),
                 at(corners[i], 0.028f));
    };
    auto path = [&](int letter, std::initializer_list<vec2> points) {
        auto a = points.begin();
        for (auto b = a + 1; b != points.end(); ++b, ++a) stroke(letter * 1.25f, *a, *b);
    };
    path(0, {{0.73f, 0.91f},
             {0.58f, 1},
             {0.19f, 1},
             {0.03f, 0.85f},
             {0.03f, 0.65f},
             {0.17f, 0.54f},
             {0.60f, 0.44f},
             {0.75f, 0.33f},
             {0.75f, 0.13f},
             {0.60f, 0},
             {0.18f, 0},
             {0.02f, 0.10f}});
    for (int e : {1, 3}) {
        path(e, {{0.72f, 1}, {0.02f, 1}, {0.02f, 0}, {0.72f, 0}});
        path(e, {{0.02f, 0.50f}, {0.58f, 0.50f}});
    }
    path(2, {{0.02f, 0}, {0.02f, 1}, {0.53f, 1}, {0.72f, 0.84f}, {0.72f, 0.66f}, {0.54f, 0.51f}, {0.02f, 0.51f}});
    path(2, {{0.38f, 0.51f}, {0.76f, 0}});
    path(4, {{0.38f, 0}, {0.38f, 1}});
    path(5, {{0.02f, 0}, {0.02f, 1}, {0.75f, 0}, {0.75f, 1}});
}

// Pottery and spun metal shades are surfaces of revolution. Interpolate the profile normals through each shoulder.
void turned(MeshData& mesh, vec3 centre, std::span<const vec2> profile, vec3 tint) {
    constexpr int sides = 24;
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

// Half of each cast-bronze hood is set into the east face of the long garden bed. Its rolled lip
// shields the opal lens from eye level; the low fan of light picks up the honed floor and its joints.
void westGardenLights(Fabric& fabric, Scene& scene, float wallX) {
    constexpr std::array hood{vec2(.066f, .003f), vec2(.073f, -.003f), vec2(.078f, -.002f),
                              vec2(.080f, .003f), vec2(.078f, .013f),  vec2(.068f, .030f),
                              vec2(.052f, .044f), vec2(.026f, .054f),  vec2(.0002f, .057f)};
    constexpr std::array lens{vec2(.0002f, .004f), vec2(.062f, .004f), vec2(.068f, .007f)};
    constexpr vec3 stretch(.79f, 1.f, 1.22f);
    for (float z : {3.3f, 6.6f, 9.9f}) {
        const vec3 centre(wallX - .025f, .213f, z);
        const auto fit = [&](Finish finish, std::span<const vec2> profile) {
            auto& mesh = fabric[finish];
            const auto first = mesh.vertices.size();
            turned(mesh, {}, profile, vec3(1.f));
            for (std::size_t i = first; i < mesh.vertices.size(); ++i) {
                auto& v = mesh.vertices[i];
                v.position = centre + stretch * v.position;
                v.normal = glm::normalize(v.normal / stretch);
                v.tangent = vec4(glm::normalize(vec3(v.tangent) * stretch), v.tangent.w);
            }
        };
        fit(Finish::Bronze, hood);
        fit(Finish::Lamp, lens);
        scene.addLight({.type = LightType::Spot,
                        .color = {1.f, .57f, .29f},
                        .intensity = .33f,
                        .position = centre + vec3(.038f, .001f, 0),
                        .direction = glm::normalize(vec3(.63f, -.77f, 0)),
                        .range = 1.35f,
                        .innerAngle = .38f,
                        .outerAngle = .86f,
                        .castsShadows = false,
                        .sourceRadius = .039f});
    }
}

void pavilion(Fabric& f, Scene& scene) {
    // Three tile risers lead to the raised bar. Sidewalls protect the open arcade from the trade winds.
    for (int i = 0; i < 3; ++i)
        box(f[Finish::BarFloor], {kBarWest, -0.03f, kBarBack}, {kBarEast, 0.13f * (i + 1), kBarFront - 0.36f * i},
            vec3(1.0f - 0.035f * i));
    box(f[Finish::Plaster], {-8.18f, 0.38f, -24.32f}, {7.18f, 3.65f, -23.91f});
    // Lit niches in the rear timber screen, including individual shelves and ceramic shapes.
    for (int i = 0; i < 3; ++i) {
        const float x = -5.45f + 4.8f * i;
        box(f[Finish::Plaster], {x - 1.10f, 1.35f, -23.84f}, {x + 1.10f, 3.12f, -23.78f}, vec3(0.75f, 0.66f, 0.53f));
        for (int j = 0; j < 2; ++j) {
            const float y = 1.72f + 0.65f * j;
            box(f[Finish::InteriorWood], {x - 1.13f, y, -23.8f}, {x + 1.13f, y + 0.055f, -23.51f});
            for (int k = 0; k < 4; ++k) {
                const float px = x - 0.88f + 0.47f * k + 0.13f * grain(j, k);
                const float h = 0.20f + 0.23f * grain(i * 4 + k, j);
                const float r = 0.06f + 0.05f * grain(k + i, j + 8);
                const std::array profile{vec2(r * 0.70f, 0),         vec2(r * 1.15f, h * 0.30f),
                                         vec2(r * 1.05f, h * 0.53f), vec2(r * 0.48f, h * 0.79f),
                                         vec2(r * 0.46f, h),         vec2(r * 0.36f, h - 0.004f)};
                const bool stoneware = (i + k + j) % 3 != 0;
                turned(f[stoneware ? Finish::Coping : Finish::Glass], {px, y + 0.055f, -23.62f}, profile,
                       stoneware ? vec3(0.6f, 0.4f, 0.27f) : vec3(0.74f, 1.24f, 0.89f));
            }
        }
        box(f[Finish::Lamp], {x - 1.03f, 3.04f, -23.75f}, {x + 1.03f, 3.07f, -23.64f});
        scene.addLight({.color = {1.0f, 0.65f, 0.37f},
                        .intensity = 2.6f,
                        .position = {x, 2.57f, -22.9f},
                        .range = 4.5f,
                        .castsShadows = false});
    }
    box(f[Finish::Timber], {-6.95f, 0.39f, -21.6f}, {2.72f, 1.37f, -20.84f});
    for (int i = 0; i < 97; ++i) {
        const float x = -6.92f + i * 0.10f;
        box(f[Finish::Timber], {x, 0.43f, -20.84f}, {x + 0.046f, 1.33f, -20.79f}, vec3(0.85f + 0.15f * grain(i, 8)));
    }
    box(f[Finish::Coping], {-7.11f, 1.36f, -21.67f}, {2.88f, 1.45f, -20.70f});
    for (int i = 0; i < 4; ++i) {
        const float x = -8.0f + 5.0f * i;
        for (float z : {-22.87f, -17.72f})
            box(f[Finish::Plaster], {x - 0.15f, 0.38f, z - 0.24f}, {x + 0.15f, 3.88f, z + 0.24f});
        if (i == 3) continue;
        roofBay(f, x + 2.5f, 2.5f, 3.83f, 0.88f, -24.54f, -16.92f);
    }
    // Lintel of the central bay doubles as the signboard.
    box(f[Finish::Coping], {-3.15f, 3.00f, -17.57f}, {2.15f, 3.83f, -17.123f});
    sign(f);
    for (float x : {-7.92f, 6.9f}) {
        for (int i = 0; i < 36; ++i) {
            const float z = -23.8f + i * 0.15f;
            box(f[Finish::Timber], {x - 0.047f, 0.41f, z}, {x + 0.047f, 3.8f, z + 0.072f},
                vec3(0.75f + 0.25f * grain(i, 3)));
        }
    }
    for (float x : {-5.5f, -0.5f, 4.5f}) {
        box(f[Finish::Bronze], {x - 0.018f, 3.03f, -19.64f}, {x + 0.018f, 4.62f, -19.60f});
        const vec3 lamp(x, 2.85f, -19.62f);
        const std::array shade{vec2(0.39f, 0.015f), vec2(0.395f, 0.031f), vec2(0.35f, 0.061f),
                               vec2(0.23f, 0.15f),  vec2(0.12f, 0.26f),   vec2(0.06f, 0.27f)};
        const std::array diffuser{vec2(0.008f, 0.0f), vec2(0.32f, 0.010f), vec2(0.38f, 0.017f)};
        turned(f[Finish::Bronze], lamp, shade, vec3(0.70f, 0.83f, 0.80f));
        turned(f[Finish::Lamp], lamp, diffuser, vec3(1));
        scene.addLight({.color = {1.0f, 0.67f, 0.41f},
                        .intensity = 5.1f,
                        .position = {x, 2.69f, -19.62f},
                        .range = 6.4f,
                        .castsShadows = false,
                        .sourceRadius = 0.27f});
        // The diffuser shows in the wet court in front of the bar: a disc lit from inside that glows downward under
        // its shade, so a spot light of no range of its own draws its image, weaker toward the court as the disc
        // turns its edge to it. Its strength is what a reflection ray's mean of the diffuser's mesh comes to
        // (devlog/2026-12-10.md), far less than the light above would say of a bare bulb.
        scene.addLight({.type = LightType::Spot,
                        .color = {1.0f, 0.62f, 0.33f},
                        .intensity = 4.5f,
                        .position = lamp,
                        .direction = {0, -1, 0},
                        .range = 0.05f,
                        .innerAngle = 0.3f,
                        .outerAngle = 1.5f,
                        .castsShadows = false,
                        .sourceRadius = 0.2f,
                        .highlightRange = 24.0f});
    }
}

void pillow(MeshData& mesh, vec3 centre, vec3 size, float recline, vec3 tint) {
    // A stuffed linen cushion rounds progressively into its edges. Use the implicit superellipsoid's gradient
    // for the normal, including after changing the aspect ratio between a seat and a back cushion.
    const auto model = sphereMesh(1, 14, 28);
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    const auto tilt = [&](vec3 p) {
        return vec3(p.x * std::cos(recline) + p.y * std::sin(recline),
                    p.y * std::cos(recline) - p.x * std::sin(recline), p.z);
    };
    for (auto v : model.vertices) {
        const vec3 s = glm::abs(v.position), sign = glm::sign(v.position);
        v.position = centre + tilt(size * sign * glm::pow(s, vec3(0.32f)));
        v.normal = glm::normalize(tilt(sign * glm::pow(s, vec3(1.68f)) / size));
        v.color = vec4(tint, 1);
        mesh.vertices.push_back(v);
    }
    for (auto n : model.indices) mesh.indices.push_back(first + n);
}

void cabana(Fabric& f) {
    // Leave a clear path behind the pool loungers. The colonnade opens westwards across the water.
    constexpr float west = kCabanaLow.x, east = kCabanaHigh.x, north = kCabanaLow.y, south = kCabanaHigh.y;
    const vec3 teak(0.69f, 0.72f, 0.70f);
    for (float x : {west, east}) {
        for (float z : {north, south}) {
            box(f[Finish::Bronze], {x - 0.104f, 0, z - 0.104f}, {x + 0.104f, 0.09f, z + 0.104f});
            box(f[Finish::Timber], {x - 0.085f, 0.08f, z - 0.085f}, {x + 0.085f, 2.65f, z + 0.085f}, teak);
        }
        box(f[Finish::Timber], {x - 0.10f, 2.48f, north - 0.28f}, {x + 0.10f, 2.72f, south + 0.28f}, teak);
    }
    for (int j = 0; j < 20; ++j) {
        const float z = north - 0.23f + 0.27f * j;
        box(f[Finish::Timber], {west - 0.32f, 2.69f, z - 0.041f}, {east + 0.31f, 2.83f, z + 0.041f},
            teak * (0.86f + 0.14f * grain(j, 37)));
    }
    // Retractable canvas sits under the open lattice. Between its supports, each bay retains a little rain.
    for (int j = 0; j < 5; ++j) {
        const float z0 = north + 0.88f * j;
        for (int k = 0; k < 8; ++k) {
            const float a = float(k) / 8, b = float(k + 1) / 8;
            const auto hem = [&](float x, float u) {
                return vec3(x, 2.63f - 0.145f * std::sin(kPi * u), z0 + 0.88f * u);
            };
            quad(f[Finish::Linen], hem(west - 0.02f, a), hem(west - 0.02f, b), hem(east + 0.02f, b),
                 hem(east + 0.02f, a), vec3(0.98f, 0.90f, 0.73f));
        }
    }
    // The windward curtain is reefed onto its end post. The waist bunches the folds, the foot hangs free.
    const auto pleat = [&](float u, float h) {
        const float waist = std::exp(-std::pow((h - 0.43f) / 0.16f, 2.0f));
        const float width = std::lerp(0.63f + 0.47f * h, 0.13f, waist);
        const float wave = std::sin(u * 8 * kPi + 0.5f * std::sin(h * 4.1f));
        return vec3(east - 0.11f - u * width, 0.17f + 2.44f * h,
                    north + 0.05f + 0.11f * (1 - 0.78f * waist) * wave + 0.07f * (1 - h));
    };
    for (int j = 0; j < 14; ++j)
        for (int i = 0; i < 32; ++i) {
            const float a = float(i) / 32, b = float(i + 1) / 32, h0 = float(j) / 14, h1 = float(j + 1) / 14;
            quad(f[Finish::Linen], pleat(a, h0), pleat(b, h0), pleat(b, h1), pleat(a, h1), vec3(0.81f, 0.79f, 0.64f));
        }
    for (float z : {-0.53f, 3.5f})
        box(f[Finish::Timber], {17.32f, 0.012f, z - 0.067f}, {18.08f, 0.35f, z + 0.067f}, teak);
    box(f[Finish::Timber], {17.28f, 0.29f, -0.59f}, {18.12f, 0.40f, 3.54f}, teak);
    for (int j = 0; j < 3; ++j) {
        const float z = 0.11f + 1.37f * j;
        pillow(f[Finish::Linen], {17.63f, 0.49f, z}, {0.385f, 0.103f, 0.67f}, 0, vec3(0.72f, 0.80f, 0.73f));
        pillow(f[Finish::Linen], {18.04f, 0.79f, z}, {0.105f, 0.315f, 0.67f}, 0.18f, vec3(0.82f, 0.86f, 0.77f));
    }
    const std::array foot{vec2(0.22f, 0.024f), vec2(0.23f, 0.04f), vec2(0.13f, 0.15f), vec2(0.10f, 0.35f)};
    const std::array top{vec2(0.41f, 0.35f), vec2(0.47f, 0.375f), vec2(0.47f, 0.40f), vec2(0.445f, 0.42f),
                         vec2(0.0001f, 0.42f)};
    turned(f[Finish::Bronze], {16.49f, 0, 1.62f}, foot, vec3(0.84f));
    turned(f[Finish::Coping], {16.49f, 0, 1.62f}, top, vec3(0.91f, 0.92f, 0.85f));
}

void hotel(Fabric& f) {
    // Recessed rooms, continuous balcony slabs and fine guard rails keep the distant building open to the coast.
    for (int level = 0; level < 4; ++level) {
        const float y = level * 3.12f;
        const float left = 22.5f + 1.8f * level;
        const float front = -28.4f - 0.53f * level;
        box(f[Finish::Plaster], {left, y - 0.18f, -39}, {44.2f, y + 0.13f, front + 1.93f});
        // Side returns close off the suites. Recessed vertical strips break up the blank, west-facing end wall.
        box(f[Finish::Plaster], {left + 0.16f, y + 0.13f, -38.85f}, {left + 0.39f, y + 3.02f, front - 1.1f},
            vec3(0.89f));
        for (int bay = 0; bay < 3; ++bay) {
            const float z = -37.74f + 2.83f * bay;
            box(f[Finish::Glass], {left + 0.149f, y + 0.72f, z}, {left + 0.171f, y + 2.72f, z + 1.16f});
            box(f[Finish::Coping], {left + 0.055f, y + 0.66f, z - 0.08f}, {left + 0.17f, y + 0.74f, z + 1.24f});
            for (int fin = 0; fin < 3; ++fin)
                box(f[Finish::Timber], {left + 0.085f, y + 0.73f, z + 0.11f + 0.32f * fin},
                    {left + 0.162f, y + 2.72f, z + 0.18f + 0.32f * fin}, vec3(0.72f));
        }
        for (float x = left; x + 2.7f <= 44.2f; x += 3.23f) {
            box(f[Finish::Plaster], {x, y + 0.1f, front - 5.72f}, {x + 0.23f, y + 2.99f, front + 0.67f});
            box(f[Finish::Glass], {x + 0.20f, y + 0.22f, front - 0.13f}, {x + 3.22f, y + 2.93f, front});
            box(f[Finish::Bronze], {x + 1.65f, y + 0.22f, front}, {x + 1.7f, y + 2.93f, front + 0.04f});
            box(f[Finish::Timber], {x + 2.75f, y + 0.14f, front + 1.57f}, {x + 2.83f, y + 1.13f, front + 1.66f});
            // Each slider has its own head rail. Some rooms have pulled the slatted storm shutters partway across.
            box(f[Finish::Bronze], {x + 0.22f, y + 2.48f, front}, {x + 3.2f, y + 2.54f, front + 0.06f});
            for (float dx : {0.30f, 2.94f})
                box(f[Finish::Bronze], {x + dx, y + 0.20f, front}, {x + dx + 0.056f, y + 2.94f, front + 0.08f});
            const float coverage = grain(static_cast<int>(x * 13), level + 9);
            if (coverage > 0.30f) {
                const float w = 0.49f + coverage * 0.74f;
                for (int j = 0; j < 17; ++j) {
                    const float h = y + 0.30f + 0.15f * j;
                    box(f[Finish::Timber], {x + 0.27f, h, front + 0.085f}, {x + 0.27f + w, h + 0.091f, front + 0.16f},
                        vec3(0.73f, 0.79f, 0.74f));
                }
            }
        }
        for (float rail : {0.5f, 0.8f, 1.14f})
            box(f[Finish::Bronze], {left, y + rail, front + 1.56f}, {44.1f, y + rail + 0.05f, front + 1.65f});
        box(f[Finish::Plaster], {left - 0.06f, y + 2.99f, -39}, {44.26f, y + 3.17f, front + 1.91f});
        box(f[Finish::Timber], {left + 0.01f, y + 2.92f, front + 1.71f}, {44.16f, y + 2.99f, front + 1.86f},
            vec3(0.64f));
    }
}

constexpr float kPoolLensRadius = 0.106f;
constexpr vec3 kPoolLampColor{0.97f, 1.0f, 0.94f};

// A pressed steel bezel retains a convex prismatic glass over the sealed wall niche.
void poolLights(Fabric& f, Scene& scene, PoolLamps& lamps) {
    const std::array bezel{vec2(0.149f, 0.002f), vec2(0.148f, 0.013f), vec2(0.137f, 0.023f),
                           vec2(0.123f, 0.030f), vec2(0.111f, 0.032f), vec2(kPoolLensRadius, 0.021f)};
    const std::array lens{vec2(kPoolLensRadius, 0.022f), vec2(0.088f, 0.027f), vec2(0.058f, 0.034f),
                          vec2(0.025f, 0.038f), vec2(0, 0.039f)};
    for (float side : {-1.0f, 1.0f}) {
        const vec3 inward(-side, 0, 0);
        // Rotate the lathed profile's +Y axis onto the normal to the tiled wall.
        const auto orient = [side](vec3 v) { return vec3(-side * v.y, side * v.x, v.z); };
        for (float z : {-1.5f, 5.1f}) {
            const vec3 centre(6.0f * side, -0.76f, z);
            for (auto finish : {Finish::Steel, Finish::PoolLens}) {
                auto& mesh = f[finish];
                const auto first = mesh.vertices.size();
                const auto profile =
                    finish == Finish::Steel ? std::span<const vec2>(bezel) : std::span<const vec2>(lens);
                turned(mesh, {}, profile, vec3(1));
                for (auto& v : std::span(mesh.vertices).subspan(first)) {
                    if (finish == Finish::PoolLens)
                        v.uv = 0.5f + vec2(v.position.x, v.position.z) / (2 * kPoolLensRadius);
                    v.position = centre + orient(v.position);
                    v.normal = orient(v.normal);
                    v.tangent = vec4(orient(vec3(v.tangent)), v.tangent.w);
                }
            }
            // The reflector's broad, low beam reaches across the mosaic floor.
            const LightDesc beam{.type = LightType::Spot,
                                 .color = kPoolLampColor,
                                 .intensity = 37.0f,
                                 .position = centre + inward * 0.052f,
                                 // The south pair light the round end's steps, the north pair the deep end.
                                 .direction = glm::normalize(inward + vec3(0, -0.19f, z < 0 ? -0.30f : 0.24f)),
                                 .range = 5.6f,
                                 .innerAngle = 0.79f,
                                 .outerAngle = 1.38f,
                                 .castsShadows = false,
                                 .sourceRadius = kPoolLensRadius};
            // Light leaving the curved edge of the diffuser washes the tile around the niche.
            const LightDesc wash{.color = kPoolLampColor,
                                 .intensity = 10.0f,
                                 .position = centre + inward * 0.13f,
                                 .range = 1.7f,
                                 .castsShadows = false,
                                 .sourceRadius = 0.13f};
            for (const LightDesc& light : {beam, wash}) lamps.lights.emplace_back(scene.addLight(light), light);
        }
    }
}

Result<TextureId> poolLensMap(Scene& scene) {
    // Moulded flutes spread the reflector's bright centre. Mips keep the distant lens a single source.
    constexpr int side = 96;
    std::array<Pixel, side * side> pixels;
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const vec2 p = (vec2(x, y) + 0.5f) * (2.0f / side) - 1.0f;
            const float r = glm::length(p);
            const float flutes = 0.5f + 0.5f * std::cos(33.0f * kPi * p.x + 0.8f * p.y * p.y);
            const float light = (0.43f + 0.57f * std::exp(-1.65f * r * r)) * (0.78f + 0.22f * flutes);
            const auto value = byte(light * (1.0f - 0.52f * glm::smoothstep(0.89f, 1.0f, r)));
            pixels[y * side + x] = {value, value, value, 255};
        }
    }
    return scene.addTexture({side, side, std::as_bytes(std::span(pixels)), false, true, "Pool lamp diffuser"});
}

// The contact map (shaders/GardenBeds.h): how far each place on the deck is from the nearest thing that stands on
// it, for the dust and dirt that gather in those joints. Everything the fabric has at ankle height counts: each
// triangle is cut by a plane just over the deck, and the cut's segment is written into the texels around it. The
// plantings, where soil comes from, get a channel of their own.
Result<TextureId> contactMap(Scene& scene, const Fabric& fabric) {
    constexpr int side = 2048;
    constexpr float cut = 0.06f, reach = SQUALL_CONTACT_REACH;
    constexpr float texel = SQUALL_CONTACT_SIDE / side;
    constexpr vec2 origin{SQUALL_CONTACT_ORIGIN};
    std::vector<float> any(std::size_t(side) * side, reach), planting(any);
    const auto write = [&](std::vector<float>& map, vec2 lo, vec2 hi, auto&& distance) {
        const auto first = glm::max(glm::ivec2(glm::floor((lo - reach - origin) / texel)), glm::ivec2(0));
        const auto last = glm::min(glm::ivec2(glm::ceil((hi + reach - origin) / texel)), glm::ivec2(side - 1));
        for (int y = first.y; y <= last.y; ++y) {
            for (int x = first.x; x <= last.x; ++x) {
                float& d = map[std::size_t(y) * side + x];
                d = std::min(d, distance(origin + (vec2(x, y) + 0.5f) * texel));
            }
        }
    };
    for (std::size_t i = 0; i < kCount; ++i) {
        if (i == static_cast<std::size_t>(Finish::Litter)) continue;
        const MeshData& mesh = fabric.meshes[i];
        for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
            std::array<vec2, 2> ends{};
            int found = 0;
            for (int k = 0; k < 3 && found < 2; ++k) {
                const vec3 a = mesh.vertices[mesh.indices[t + k]].position;
                const vec3 b = mesh.vertices[mesh.indices[t + (k + 1) % 3]].position;
                if ((a.y < cut) == (b.y < cut)) continue;
                const vec3 p = glm::mix(a, b, (cut - a.y) / (b.y - a.y));
                ends[found++] = {p.x, p.z};
            }
            if (found < 2) continue;
            const vec2 a = ends[0], ab = ends[1] - ends[0];
            const float length2 = std::max(glm::dot(ab, ab), 1e-12f);
            write(any, glm::min(ends[0], ends[1]), glm::max(ends[0], ends[1]), [&](vec2 p) {
                return glm::distance(p, a + ab * std::clamp(glm::dot(p - a, ab) / length2, 0.0f, 1.0f));
            });
        }
    }
    for (const GardenBed& bed : kGardenBeds) {
        const float r = bed.corner - SQUALL_BED_WALL_INSET;
        const vec2 centre = 0.5f * (bed.low + bed.high), half = 0.5f * (bed.high - bed.low) - SQUALL_BED_WALL_INSET;
        write(planting, bed.low, bed.high, [&](vec2 p) {
            const vec2 q = glm::abs(p - centre) - half + r;
            return std::abs(glm::length(glm::max(q, vec2(0))) + std::min(std::max(q.x, q.y), 0.0f) - r);
        });
    }
    for (const vec3& well : kPalmWells) {
        const vec2 centre(well.x, well.z);
        write(planting, centre - 1.35f, centre + 1.35f,
              [&](vec2 p) { return std::abs(glm::distance(p, centre) - 1.35f); });
    }
    std::vector<Pixel> pixels(any.size());
    for (std::size_t i = 0; i < any.size(); ++i)
        pixels[i] = {byte(std::min(any[i], planting[i]) / reach), byte(planting[i] / reach), 0, 255};
    return scene.addTexture({side, side, std::as_bytes(std::span(pixels)), false, false, "Court contact map"});
}

} // namespace

void PoolLamps::light(Scene& scene, bool on) const {
    for (const auto& [id, lit] : lights) {
        LightDesc desc = lit;
        if (!on) desc.intensity = 0.0f;
        scene.setLight(id, desc);
    }
    MaterialDesc glass = lensLit;
    if (!on) glass.emissive = vec3(0.0f);
    scene.setMaterial(lens, glass);
}

quench::Result<PoolLamps> addArchitecture(Scene& scene, Renderer& renderer, const FinishTextures& timber,
                                          const FinishTextures& stoneScan, vec2 rainDriftPerMetre) {
    Fabric fabric;
    basin(fabric);
    for (const GardenBed& bed : kGardenBeds) gardenBed(fabric, bed.low, bed.high, bed.corner);
    westGardenLights(fabric, scene, kGardenBeds[0].high.x);
    PoolLamps lamps;
    poolLights(fabric, scene, lamps);
    std::array<RainShelterMesh, kCount> shelterMeshes;
    for (std::size_t i = 0; i < kCount; ++i) shelterMeshes[i] = {&fabric.meshes[i], fabric.meshes[i].indices.size(), 0};
    pavilion(fabric, scene);
    for (auto& part : shelterMeshes) {
        if (part.mesh != &fabric[Finish::BarFloor]) part.indexCount = part.mesh->indices.size() - part.firstIndex;
    }
    auto shelter = bakeRainShelter(scene, fabric[Finish::BarFloor], shelterMeshes, rainDriftPerMetre);
    if (!shelter) return Error{shelter.error()};
    cabana(fabric);
    hotel(fabric);
    std::array<MaterialDesc, kCount> materials{{
        {.baseColor = {0.70f, 0.95f, 1.50f, 1}, .roughness = 1.0f, .name = "Honed terrace stone", .puddles = 0.96f},
        {.baseColor = {0.26f, 0.24f, 0.19f, 1}, .roughness = 0.71f, .name = "Mortar and drain channels"},
        {.baseColor = {0.84f, 1.03f, 1.62f, 1},
         .roughness = 0.86f,
         .name = "Honed architectural stone",
         .puddles = 0.48f},
        {.baseColor = {0.060f, 0.17f, 0.18f, 1}, .roughness = 0.31f, .name = "Glazed turquoise mosaic", .wetness = 0},
        {.baseColor = {0.64f, 0.71f, 0.74f, 1},
         .roughness = 0.17f,
         .metallic = 0.82f,
         .name = "Brushed marine steel",
         .anisotropy = 0.18f},
        {.baseColor = {0.88f, 0.88f, 0.84f, 1}, .roughness = 0.91f, .name = "Limewashed concrete"},
        {.baseColor = {0.38f, 0.19f, 0.085f, 1}, .roughness = 0.51f, .name = "Oiled honey teak"},
        {.baseColor = {0.24f, 0.16f, 0.09f, 1}, .roughness = 0.35f, .metallic = 0.54f, .name = "Patinated bronze"},
        {.baseColor = {0.047f, 0.091f, 0.10f, 1}, .roughness = 0.16f, .metallic = 0.37f, .name = "Smoked glazing"},
        {.baseColor = {0.78f, 0.59f, 0.38f, 1},
         .emissive = {1.02f, 0.65f, 0.37f},
         .roughness = 0.41f,
         .name = "Warm opal glass"},
        {.baseColor = {0.90f, 0.89f, 0.87f, 1}, .roughness = 0.93f, .name = "Damp shredded bark", .wetness = 0.39f},
        {.baseColor = {0.71f, 0.69f, 0.61f, 1},
         .roughness = 0.86f,
         .doubleSided = true,
         .name = "Washed linen",
         .wetness = 0.50f},
        {.baseColor = {0.62f, 0.64f, 0.61f, 1}, .roughness = 0.65f, .name = "Pool overflow grille"},
        {.baseColor = {1, 1, 1, 1}, .roughness = 0.74f, .name = "Shed leaves and bark splinters", .wetness = 0.55f},
        {.baseColor = {0.84f, 1.03f, 1.62f, 1},
         .roughness = 0.86f,
         .name = "Draining pool rim",
         .wetness = 0.95f,
         .puddles = 0.0f},
        {.baseColor = {1.35f, 1.24f, 1.12f, 1},
         .roughness = .91f,
         .textures = timber,
         .name = "Sheltered timber lining",
         .wetness = 0.0f},
        {.baseColor = {0.40f, 0.46f, 0.42f, 1},
         .emissive = 5.4f * kPoolLampColor,
         .roughness = 0.27f,
         .name = "Sealed pool lamp",
         .wetness = 0.0f,
         .snow = 0.0f},
    }};
    auto diffuser = poolLensMap(scene);
    if (!diffuser) return Error{diffuser.error()};
    materials[static_cast<std::size_t>(Finish::PoolLens)].textures[3] = *diffuser;
    auto wetPaving = renderer.addSurface({.vertexShader = shaders::squall_stone.find("surface_vs"),
                                          .fragmentShader = shaders::squall_stone.find("surface_fs"),
                                          .basicFragmentShader = shaders::squall_stone.find("surface_basic_fs"),
                                          .gbufferShader = shaders::squall_stone.find("surface_gbuffer_fs"),
                                          .name = "Storm-soaked paving"});
    if (!wetPaving) return Error{wetPaving.error()};
    materials[static_cast<std::size_t>(Finish::Paving)].surface = *wetPaving;
    materials[static_cast<std::size_t>(Finish::PoolRim)].surface = *wetPaving;
    const FinishTextures* stone = &stoneScan;
    materials[static_cast<std::size_t>(Finish::Paving)].textures = *stone;
    materials[static_cast<std::size_t>(Finish::PoolRim)].textures = *stone;
    auto contact = contactMap(scene, fabric);
    if (!contact) return Error{contact.error()};
    materials[static_cast<std::size_t>(Finish::Paving)].textures[3] = *contact;
    auto mulch = loadFinish(scene, "mulch");
    if (!mulch) return Error{mulch.error()};
    materials[static_cast<std::size_t>(Finish::Soil)].textures = *mulch;
    auto plaster = loadFinish(scene, "plaster");
    if (!plaster) return Error{plaster.error()};
    materials[static_cast<std::size_t>(Finish::Plaster)].textures = *plaster;
    for (auto& v : fabric[Finish::Plaster].vertices) {
        v.uv /= 0.68f; // The photographed patch is one metre wide.
        if (std::abs(v.normal.y) > 0.65f) continue;
        const float nearFoot = 1.0f - glm::smoothstep(0.27f, 1.18f, v.position.y);
        const float stain = noise(glm::fract(vec2(v.position.x + v.position.z, v.position.y) * 0.063f), 41, 3);
        v.color *= vec4(vec3(1.0f - (0.12f + 0.16f * stain) * nearFoot), 1);
    }
    materials[static_cast<std::size_t>(Finish::Render)] = {
        .baseColor = {0.80f, 0.85f, 0.85f, 1}, .roughness = 0.6f, .name = "White pool render", .wetness = 0};
    materials[static_cast<std::size_t>(Finish::NoseTile)] = {
        .baseColor = {0.012f, 0.032f, 0.13f, 1}, .roughness = 0.27f, .name = "Cobalt nosing tile", .wetness = 0};
    for (Finish finish : {Finish::Timber, Finish::Mosaic, Finish::Render}) {
        auto result = detailMaps(scene, materials[static_cast<std::size_t>(finish)], finish);
        if (!result) return Error{result.error()};
    }
    // The nosing tiles share the mosaic's glaze and joints.
    materials[static_cast<std::size_t>(Finish::NoseTile)].textures =
        materials[static_cast<std::size_t>(Finish::Mosaic)].textures;
    materials[static_cast<std::size_t>(Finish::Coping)].textures =
        materials[static_cast<std::size_t>(Finish::Paving)].textures;
    auto& barFloor = materials[static_cast<std::size_t>(Finish::BarFloor)];
    barFloor = materials[static_cast<std::size_t>(Finish::Coping)];
    barFloor.name = "Limestone at the bar entrance";
    barFloor.surface = *wetPaving;
    barFloor.textures[3] = shelter->texture;
    std::array<vec4, kCount> rainCoordinates;
    rainCoordinates.fill(vec4(0));
    rainCoordinates[static_cast<std::size_t>(Finish::BarFloor)] = shelter->uvTransform;
    for (Finish finish : {Finish::Coping, Finish::Plaster, Finish::Timber, Finish::Bronze}) {
        const auto index = static_cast<std::size_t>(finish);
        materials[index].surface = *wetPaving;
        materials[index].textures[3] = shelter->volumeTexture;
        rainCoordinates[index] = shelter->volumeUvTransform;
        rainCoordinates[index].x *= -1.0f; // negative scale selects the stacked pavilion slices in wetStone
    }
    for (std::size_t i = 0; i < materials.size(); ++i) {
        auto mesh = scene.addMesh(fabric.meshes[i].desc(materials[i].name));
        if (!mesh) return Error{mesh.error()};
        const MaterialId material = scene.addMaterial(materials[i]);
        if (i == static_cast<std::size_t>(Finish::PoolLens)) {
            lamps.lens = material;
            lamps.lensLit = materials[i];
        }
        scene.addInstance({.mesh = *mesh,
                           .material = material,
                           .custom = rainCoordinates[i],
                           .waterBed = i == static_cast<std::size_t>(Finish::Mosaic) ||
                                       i == static_cast<std::size_t>(Finish::Render) ||
                                       i == static_cast<std::size_t>(Finish::NoseTile)});
    }
    return lamps;
}

} // namespace squall
