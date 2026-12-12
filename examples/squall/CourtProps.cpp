#include "CourtProps.h"

#include "Architecture.h"
#include "MeshKit.h"

#include <quench/core/Log.h>
#include <quench/render/MeshBuilder.h>
#include <quench/render/Renderer.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace squall {
namespace {
using namespace quench::render;
using glm::mat4;
using glm::vec2;
using glm::vec3;
using glm::vec4;
using kit::alongBends;
using kit::Bend;
using kit::kPi;
using kit::pose;

constexpr vec3 kUp{0, 1, 0};
constexpr vec3 kTeak{1.75f, 1.47f, 1.05f};
// The lanterns' aged bronze, darker than the furniture's polished fittings.
constexpr vec3 kOldBronze{0.105f, 0.082f, 0.058f};
// What a candle's flame glows with: its material's emission and its image in
// the wet court.
constexpr vec3 kFlameGlow{26.0f, 11.5f, 3.4f};

// A repeatable number in [0, 1) for two integers and a salt.
float hash(int a, int b, int salt) {
    std::uint32_t h =
        std::uint32_t(a) * 0x8da6b343u ^ std::uint32_t(b) * 0xd8163841u ^ std::uint32_t(salt) * 0xcb1ab31fu;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return float(h >> 8) / 16777216.0f;
}

// Smooth noise along a line that repeats every `period` cells, 0..1.
float loop(float t, int period, int salt) {
    const float cell = std::floor(t), w = glm::smoothstep(0.0f, 1.0f, t - cell);
    const int a = ((int(cell) % period) + period) % period, b = (a + 1) % period;
    return std::lerp(hash(a, 0, salt), hash(b, 0, salt), w);
}

// Tileable value noise over a plane of nx by ny cells (uv 0..1), with octaves.
float field(vec2 uv, int nx, int ny, int salt, int octaves = 1) {
    float sum = 0, weight = 0, amplitude = 1;
    for (int o = 0; o < octaves; ++o) {
        const vec2 p = uv * vec2(nx, ny);
        const int x = int(std::floor(p.x)), y = int(std::floor(p.y));
        const vec2 t = glm::smoothstep(vec2(0), vec2(1), glm::fract(p));
        const auto at = [&](int i, int j) { return hash(((i % nx) + nx) % nx, ((j % ny) + ny) % ny, salt + 101 * o); };
        sum += amplitude *
               std::lerp(std::lerp(at(x, y), at(x + 1, y), t.x), std::lerp(at(x, y + 1), at(x + 1, y + 1), t.x), t.y);
        weight += amplitude;
        amplitude *= 0.5f;
        nx *= 2;
        ny *= 2;
    }
    return sum / weight;
}

// Points the normals of the vertices from `first` on away from the inside of a
// part: where a normal points the other way, the part's triangles are turned
// round and its normals flipped (sheets come out either way).
void faceOut(MeshData& m, std::size_t firstVertex, std::size_t firstIndex, const std::function<vec3(vec3)>& outward) {
    if (firstVertex >= m.vertices.size()) return;
    float agree = 0;
    for (std::size_t i = firstVertex; i < m.vertices.size(); ++i)
        agree += glm::dot(m.vertices[i].normal, outward(m.vertices[i].position));
    if (agree >= 0) return;
    for (std::size_t i = firstVertex; i < m.vertices.size(); ++i) m.vertices[i].normal = -m.vertices[i].normal;
    for (std::size_t i = firstIndex; i + 2 < m.indices.size(); i += 3) std::swap(m.indices[i + 1], m.indices[i + 2]);
}

// Appends a part made about the origin through a frame, its vertex colours
// times `tint`.
void put(MeshData& batch, const MeshData& part, const mat4& model, vec3 tint = vec3(1)) {
    kit::append(batch, part, model, tint);
}

// A grid of columns at the given u and rows at the given v (each 0..1, rising):
// position(u, v) gives each point. Smooth normals by differences, cross(d/dv,
// d/du) as kit::sheet has them; uv = (u, v), the tangent along +u.
template <class Position>
MeshData grid(std::span<const float> us, std::span<const float> vs, Position position) {
    MeshData data;
    const auto columns = static_cast<std::uint32_t>(us.size());
    for (std::size_t j = 0; j < vs.size(); ++j) {
        for (std::size_t i = 0; i < us.size(); ++i) {
            const float u = us[i], v = vs[j];
            constexpr float e = 0.0005f;
            const vec3 along = position(u + e, v) - position(u - e, v), down = position(u, v + e) - position(u, v - e);
            data.vertices.push_back({position(u, v),
                                     glm::normalize(glm::cross(down, along)),
                                     {u, v},
                                     vec4(1),
                                     vec4(glm::normalize(along), 1)});
            if (i > 0 && j > 0) {
                const auto d = static_cast<std::uint32_t>(data.vertices.size() - 1), c = d - 1, b = d - columns,
                           a = b - 1;
                data.indices.insert(data.indices.end(), {a, c, b, b, c, d});
            }
        }
    }
    return data;
}

// Evenly spaced values from 0 to 1 in `n` steps, with each of `edges` repeated
// a hair to either side of itself, so that a colour can change sharply there.
std::vector<float> steps(int n, std::span<const float> edges = {}) {
    std::vector<float> out;
    for (int i = 0; i <= n; ++i) out.push_back(float(i) / float(n));
    for (float e : edges) {
        out.push_back(std::max(0.0f, e - 0.0008f));
        out.push_back(std::min(1.0f, e + 0.0008f));
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end(), [](float a, float b) { return std::abs(a - b) < 1e-5f; }), out.end());
    return out;
}

// A round tube swept along a path, its rings carried along without a twist;
// open at both ends. v runs along it in metres times `vScale`.
void tube(MeshData& m, std::span<const vec3> path, float radius, int sides, vec3 tint = vec3(1),
          const std::function<float(float along, float around)>& bulge = {}) {
    const auto first = static_cast<std::uint32_t>(m.vertices.size());
    vec3 normal{};
    float length = 0;
    for (std::size_t i = 0; i < path.size(); ++i) {
        const vec3 t = glm::normalize(path[std::min(i + 1, path.size() - 1)] - path[i == 0 ? 0 : i - 1]);
        if (i == 0) {
            const vec3 any = std::abs(t.y) < 0.9f ? vec3(0, 1, 0) : vec3(1, 0, 0);
            normal = glm::normalize(glm::cross(glm::cross(t, any), t));
        } else {
            length += glm::distance(path[i], path[i - 1]);
            normal = glm::normalize(normal - glm::dot(normal, t) * t);
        }
        const vec3 b = glm::cross(t, normal);
        for (int s = 0; s <= sides; ++s) {
            const float a = 2 * kPi * float(s) / float(sides);
            const vec3 n = std::cos(a) * normal + std::sin(a) * b;
            const float r = radius + (bulge ? bulge(length, a) : 0.0f);
            m.vertices.push_back({path[i] + r * n, n, {float(s) / float(sides), length}, vec4(tint, 1), vec4(t, 1)});
            if (i == 0 || s == 0) continue;
            const auto p = first + static_cast<std::uint32_t>(i * (sides + 1) + s);
            m.indices.insert(m.indices.end(), {p - sides - 2, p - sides - 1, p, p - sides - 2, p, p - 1});
        }
    }
}

// The rows of a profile (a function of 0..1 to a point in its plane) shared out
// half by its length and half by how far it turns, so that its rounds get the rows
// and its straight runs few: `rows` + 1 values of v from 0 to 1, rising.
template <class Profile>
std::vector<float> rowsAlong(const Profile& profile, int rows) {
    constexpr int kSamples = 720;
    std::vector<vec2> p(kSamples + 1);
    for (int i = 0; i <= kSamples; ++i) p[std::size_t(i)] = profile(float(i) / float(kSamples));
    std::vector<float> length(kSamples + 1, 0.0f), turn(kSamples + 1, 0.0f);
    vec2 last(0);
    for (int i = 1; i <= kSamples; ++i) {
        const vec2 d = p[std::size_t(i)] - p[std::size_t(i - 1)];
        const float l = glm::length(d);
        length[std::size_t(i)] = length[std::size_t(i - 1)] + l;
        float a = 0;
        if (l > 1e-7f) {
            const vec2 dir = d / l;
            if (last != vec2(0)) a = std::acos(std::clamp(glm::dot(dir, last), -1.0f, 1.0f));
            last = dir;
        }
        turn[std::size_t(i)] = turn[std::size_t(i - 1)] + a;
    }
    const float totalLength = std::max(length.back(), 1e-6f), totalTurn = std::max(turn.back(), 1e-6f);
    std::vector<float> cost(kSamples + 1);
    for (std::size_t i = 0; i < cost.size(); ++i) cost[i] = 0.5f * length[i] / totalLength + 0.5f * turn[i] / totalTurn;
    std::vector<float> out;
    std::size_t at = 1;
    for (int k = 0; k <= rows; ++k) {
        const float want = cost.back() * float(k) / float(rows);
        while (at < cost.size() - 1 && cost[at] < want) ++at;
        const float a = cost[at - 1], b = cost[at];
        const float t = b > a ? std::clamp((want - a) / (b - a), 0.0f, 1.0f) : 0.0f;
        out.push_back((float(at - 1) + t) / float(kSamples));
    }
    out.front() = 0;
    out.back() = 1;
    return out;
}

// The value at `v` (0..1) of a list of rising values taken evenly: rowsAlong's
// rows as a function, for builders that sample v evenly.
float throughRows(std::span<const float> rows, float v) {
    const float x = std::clamp(v, 0.0f, 1.0f) * float(rows.size() - 1);
    const auto i = std::min(std::size_t(x), rows.size() - 2);
    return std::lerp(rows[i], rows[i + 1], x - float(i));
}

// A turned part about the origin: kit::latheSheet's profile (outward over the
// top from the axis, then down the outside), from corners with rounds; its rows
// shared out by rowsAlong.
template <std::size_t N>
MeshData turned(int around, int along, const std::array<Bend, N>& profile) {
    const auto shape = [&](float v) { return alongBends(profile, v); };
    const std::vector<float> rows = rowsAlong(shape, along);
    return kit::latheSheet(around, along, [&](float v) { return shape(throughRows(rows, v)); });
}

// The point at `t` (0..1, by the angle's share) round a square of half side
// `half` with corners rounded to `round`: a quarter is half a side, the
// corner's arc and half the next side, the arc taking half of it.
vec2 roundSquare(float t, float half, float round) {
    const float q = (t - std::floor(t)) * 4.0f;
    const float k = std::min(std::floor(q), 3.0f), w = q - k;
    const float phi = k * 0.5f * kPi;
    const vec2 e1(std::cos(phi), std::sin(phi)), e2(-e1.y, e1.x);
    const float straight = half - round;
    if (w < 0.25f) return half * e1 + (w / 0.25f) * straight * e2;
    if (w < 0.75f) {
        const float a = (w - 0.25f) / 0.5f * 0.5f * kPi;
        return straight * (e1 + e2) + round * (std::cos(a) * e1 + std::sin(a) * e2);
    }
    return half * e2 + (1.0f - (w - 0.75f) / 0.25f) * straight * e1;
}

// A part turned round a rounded square rather than a circle (a lantern's base
// and roof): profile(v) gives the half side and the height, the way a lathe's
// does (outward over the top, down the outside); the corners' rounds grow with
// the half side from `round` at `half0`.
template <class Profile>
MeshData squareTurned(int around, int along, float half0, float round, Profile profile) {
    const std::vector<float> rows = rowsAlong([&](float v) { return profile(v); }, along);
    return kit::sheet(around, along, [&](float u, float v) {
        const vec2 p = profile(throughRows(rows, v));
        const vec2 at = roundSquare(1.0f - u, p.x, std::max(0.0015f, round + (p.x - half0)));
        return vec3(at.x, p.y, at.y);
    });
}

// ---------------------------------------------------------------------------------------------------------------
// The pool's steel.

// A deck cover over a rail's foot: a cup let into the stone with the rail
// through it.
MeshData escutcheon(float hole, float outer, float height) {
    const std::array<Bend, 6> profile{{{{hole, height - 0.006f}, 0},
                                       {{hole, height}, 0.002f},
                                       {{outer - 0.012f, height}, 0.010f},
                                       {{outer, height - 0.014f}, 0.006f},
                                       {{outer, 0.002f}, 0.0015f},
                                       {{outer + 0.002f, 0.0f}, 0}}};
    return turned(64, 16, profile);
}

// The rail on the pool's axis at the entry steps: up from its cover in the
// deck, over the coping, down along the steps' nosings 0.85 m over them and
// down into the third tread, as the ladders' rails are bent.
std::vector<vec3> handrailPath() {
    constexpr float anchor = -10.7f, rise = 0.70f, over = 0.16f, top = rise + over, crest = 0.25f;
    std::vector<vec3> path;
    const auto at = [&](float z, float y) { path.push_back({0.0f, y, z}); };
    at(anchor, -0.01f);
    at(anchor, 0.2f);
    at(anchor, 0.45f);
    for (int i = 0; i <= 20; ++i) {
        const float a = 0.5f * kPi * float(i) / 20.0f;
        at(anchor + over - over * std::cos(a), rise + over * std::sin(a));
    }
    // Over the coping, then down to the steps' pitch: 0.27 m of rise to 0.40 m of
    // tread.
    const float runEnd = -10.30f, pitch = std::atan2(0.27f, 0.40f);
    const vec2 crestCentre(runEnd, top - crest);
    for (int i = 0; i <= 20; ++i) {
        const float a = 0.5f * kPi - pitch * float(i) / 20.0f;
        at(crestCentre.x + crest * std::cos(a), crestCentre.y + crest * std::sin(a));
    }
    const vec2 slopeStart(path.back().z, path.back().y), d(std::cos(pitch), -std::sin(pitch));
    // The bend into the post that stands on the third tread (z -9.2 .. -8.8, y
    // -0.95).
    constexpr float footZ = -8.97f, bend = 0.20f;
    const vec2 right(d.y, -d.x);
    const float meetZ = footZ - bend - right.x * bend;
    const float t = (meetZ - slopeStart.x) / d.x;
    const vec2 meet = slopeStart + t * d, centre = meet + bend * right;
    for (int i = 1; i <= 8; ++i) {
        const vec2 p = glm::mix(slopeStart, meet, float(i) / 8.0f);
        at(p.x, p.y);
    }
    const float from = std::atan2(meet.y - centre.y, meet.x - centre.x);
    for (int i = 1; i <= 20; ++i) {
        const float a = from * (1.0f - float(i) / 20.0f);
        at(centre.x + bend * std::cos(a), centre.y + bend * std::sin(a));
    }
    for (float y : {-0.35f, -0.65f, -0.96f}) at(footZ, y);
    return path;
}

// The water's surface at rest, under the deck (Architecture.h).
constexpr float kWaterRest = -0.24f;

// The path with a point added where it goes under the water's surface at rest, so that a ring lies there.
std::vector<vec3> underWaterCut(std::vector<vec3> path) {
    for (std::size_t i = 1; i < path.size(); ++i) {
        const vec3 a = path[i - 1], b = path[i];
        if ((a.y - kWaterRest) * (b.y - kWaterRest) < 0) {
            path.insert(path.begin() + std::ptrdiff_t(i), glm::mix(a, b, (kWaterRest - a.y) / (b.y - a.y)));
            break;
        }
    }
    return path;
}

// Shares a mesh's triangles out by the height of their middles: over `y` into `above`, under it into `below`.
void splitAt(const MeshData& m, float y, MeshData& above, MeshData& below) {
    std::vector<std::uint32_t> mapA(m.vertices.size(), ~0u), mapB(m.vertices.size(), ~0u);
    for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const std::array<std::uint32_t, 3> t{m.indices[i], m.indices[i + 1], m.indices[i + 2]};
        const float mid = (m.vertices[t[0]].position.y + m.vertices[t[1]].position.y + m.vertices[t[2]].position.y) / 3;
        MeshData& out = mid >= y ? above : below;
        std::vector<std::uint32_t>& map = mid >= y ? mapA : mapB;
        for (std::uint32_t v : t) {
            if (map[v] == ~0u) {
                map[v] = static_cast<std::uint32_t>(out.vertices.size());
                out.vertices.push_back(m.vertices[v]);
            }
            out.indices.push_back(map[v]);
        }
    }
}

// A skimmer's lid set in the deck: a ring flush with the paving round a lid
// with two finger holes. Steel and the dark of the holes and the joint.
void skimmerLid(MeshData& steel, MeshData& dark) {
    constexpr float lid = 0.118f, ringIn = 0.121f, ringOut = 0.146f, top = 0.0035f, hole = 0.0125f, holeAt = 0.074f;
    const std::array<Bend, 5> ring{{{{ringIn, top - 0.003f}, 0},
                                    {{ringIn, top}, 0.0012f},
                                    {{ringOut - 0.004f, top}, 0.003f},
                                    {{ringOut, 0.0005f}, 0.001f},
                                    {{ringOut + 0.001f, 0.0f}, 0}}};
    put(steel, turned(64, 10, ring), mat4(1));
    // The lid's face: two halves, each round the halves of the holes, so the
    // holes are real.
    for (float side : {1.0f, -1.0f}) {
        std::vector<vec2> outline{{-lid, 0}};
        for (float c : {-holeAt, holeAt}) {
            for (int i = 0; i <= 16; ++i) {
                const float a = kPi * (1.0f - float(i) / 16.0f);
                outline.push_back({c + hole * std::cos(a), side * hole * std::sin(a)});
            }
        }
        outline.push_back({lid, 0});
        for (int i = 1; i < 64; ++i) {
            const float a = kPi * float(i) / 64.0f;
            outline.push_back({lid * std::cos(a), side * lid * std::sin(a)});
        }
        const auto first = static_cast<std::uint32_t>(steel.vertices.size());
        for (vec2 p : outline)
            steel.vertices.push_back({vec3(p.x, top - 0.0005f, p.y), kUp, p * 6.0f, vec4(1), vec4(1, 0, 0, 1)});
        for (std::uint32_t i : kit::upwardTriangles(outline)) steel.indices.push_back(first + i);
    }
    // The lid's rim, rounded down into the joint.
    const std::array<Bend, 3> rim{{{{lid - 0.0005f, top - 0.0005f}, 0},
                                   {{lid + 0.0006f, top - 0.0018f}, 0.0012f},
                                   {{lid + 0.0006f, top - 0.008f}, 0}}};
    put(steel, turned(72, 6, rim), mat4(1));
    // The holes' walls and their dark depths; the joint between the lid and its
    // ring.
    for (float c : {-holeAt, holeAt}) {
        const std::array<Bend, 3> well{
            {{{0.0015f, top - 0.024f}, 0}, {{hole, top - 0.024f}, 0.003f}, {{hole, top - 0.0005f}, 0}}};
        MeshData w = turned(32, 8, well);
        faceOut(w, 0, 0, [](vec3 p) { return vec3(-p.x, 0.3f, -p.z); });
        put(dark, w, glm::translate(mat4(1), {c, 0, 0}));
    }
    const std::array<Bend, 2> joint{{{{lid + 0.0006f, top - 0.008f}, 0}, {{ringIn, top - 0.008f}, 0}}};
    put(dark, turned(72, 1, joint), mat4(1));
}

// A cast gully grate at the foot of a flight: a frame round bars, over a dark
// throat. About the origin, the bars along x.
void gully(MeshData& iron, MeshData& dark) {
    constexpr float half = 0.115f, frame = 0.016f, top = 0.004f;
    kit::box(iron, {-half, 0.0f, -half}, {half, top, -half + frame});
    kit::box(iron, {-half, 0.0f, half - frame}, {half, top, half});
    kit::box(iron, {-half, 0.0f, -half + frame}, {-half + frame, top, half - frame});
    kit::box(iron, {half - frame, 0.0f, -half + frame}, {half, top, half - frame});
    constexpr int bars = 8;
    const float span = 2 * (half - frame), pitch = span / float(bars + 1);
    for (int i = 1; i <= bars; ++i) {
        const float z = -half + frame + pitch * float(i);
        kit::box(iron, {-half + frame, 0.0f, z - 0.0055f}, {half - frame, top - 0.0008f, z + 0.0055f});
    }
    kit::box(iron, {-0.004f, 0.0f, -half + frame}, {0.004f, top - 0.0012f, half - frame});
    kit::floorQuad(dark, -half + frame, half - frame, -half + frame, half - frame, 0.0008f);
}

// A brass cleanout plug flush in the deck with a square for its key.
void cleanout(MeshData& brass) {
    const std::array<Bend, 6> plug{{{{0.002f, 0.0045f}, 0},
                                    {{0.046f, 0.0045f}, 0.004f},
                                    {{0.050f, 0.0015f}, 0.001f},
                                    {{0.058f, 0.0015f}, 0.0008f},
                                    {{0.060f, 0.0f}, 0.0005f},
                                    {{0.061f, -0.002f}, 0}}};
    put(brass, turned(48, 12, plug), mat4(1));
    // The key's square, its edges eased.
    MeshData key = kit::beam({0, 0.0045f, 0}, {0, 0.0105f, 0}, 0.022f, 0.022f);
    put(brass, key, kit::spanFrame({0, 0.0045f, 0}, {0, 0.0105f, 0}));
}

// A cast junction box on a festoon mast, `foot` the mast's foot, `radius` the
// mast's at the box, the box at `height` over the foot facing `facing` (unit,
// in xz), with its conduit down to `ground` (y).
void junctionBox(MeshData& iron, kit::RodStock& stock, vec3 foot, float mastRadius, float height, vec2 facing,
                 float ground) {
    const vec3 out(facing.x, 0, facing.y), side(-facing.y, 0, facing.x);
    const float yaw = std::atan2(-facing.y, facing.x);
    const vec3 centre = foot + vec3(0, height, 0) + out * (mastRadius + 0.004f + 0.035f);
    const mat4 frame = glm::rotate(glm::translate(mat4(1), centre), yaw, kUp);
    // In the box's frame: x outward from the mast, y up, z across.
    const auto body = [&](vec3 lo, vec3 hi) {
        const vec3 a = (lo + hi) * 0.5f;
        MeshData b = kit::beam({a.x, lo.y, a.z}, {a.x, hi.y, a.z}, hi.x - lo.x, hi.z - lo.z);
        put(iron, b, frame * kit::spanFrame({a.x, lo.y, a.z}, {a.x, hi.y, a.z}));
    };
    body({-0.035f, -0.075f, -0.055f}, {0.022f, 0.075f, 0.055f});
    body({0.022f, -0.071f, -0.051f}, {0.030f, 0.071f, 0.051f}); // the lid
    // The lid's four screws and the straps round the mast.
    for (float y : {-0.058f, 0.058f})
        for (float z : {-0.038f, 0.038f}) {
            const std::array<Bend, 3> head{{{{0.001f, 0.003f}, 0}, {{0.005f, 0.002f}, 0.0015f}, {{0.0052f, 0}, 0}}};
            put(iron, turned(16, 4, head),
                frame * glm::rotate(glm::translate(mat4(1), {0.030f, y, z}), -0.5f * kPi, vec3(0, 0, 1)));
        }
    for (float y : {-0.05f, 0.05f}) {
        std::vector<vec3> strap;
        for (int i = 0; i <= 32; ++i) {
            const float a = 2 * kPi * float(i) / 32.0f;
            strap.push_back(foot + vec3(0, height + y, 0) +
                            (mastRadius + 0.0025f) * (std::cos(a) * out + std::sin(a) * side));
        }
        tube(iron, strap, 0.003f, 8);
    }
    // The gland under it and the conduit down to the soil or the paving, into a
    // socket there.
    const vec3 gland = vec3(frame * vec4(-0.005f, -0.075f, 0, 1));
    kit::rod(iron, stock, mat4(1), gland, gland - vec3(0, 0.022f, 0), 0.012f, vec3(1));
    kit::rod(iron, stock, mat4(1), gland - vec3(0, 0.02f, 0), vec3(gland.x, ground - 0.02f, gland.z), 0.0095f, vec3(1));
    kit::rod(iron, stock, mat4(1), vec3(gland.x, ground - 0.01f, gland.z), vec3(gland.x, ground + 0.022f, gland.z),
             0.016f, vec3(1));
}

// ---------------------------------------------------------------------------------------------------------------
// The tiles in the deck: the depth's mark and the sign that forbids diving,
// painted here.

// The distance from p to the segment from a to b.
float segment(vec2 p, vec2 a, vec2 b) {
    const vec2 pa = p - a, ba = b - a;
    return glm::length(pa - ba * std::clamp(glm::dot(pa, ba) / glm::dot(ba, ba), 0.0f, 1.0f));
}
// The distance from p to an ellipse's line about c with radii r (near enough
// for strokes).
float ellipse(vec2 p, vec2 c, vec2 r) { return std::abs(glm::length((p - c) / r) - 1.0f) * std::min(r.x, r.y); }
// The distance from p to the upper half of a circle's line about c.
float arch(vec2 p, vec2 c, float r) {
    if (p.y <= c.y) return std::abs(glm::distance(p, c) - r);
    return std::min(glm::distance(p, c + vec2(r, 0)), glm::distance(p, c - vec2(r, 0)));
}

struct Atlas {
    int width = 1024, height = 512;
    std::vector<std::uint8_t> pixels;
};

float toSrgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

// Two glazed tiles side by side, 512 texels each: the depth, "1.8 m" (the floor
// lies 1.76 m under the water's surface at rest everywhere: basin() and
// roundSteps()), and a diver in a red ring struck through. x across the tile, y
// down it, 0..1.
Atlas paintTiles() {
    Atlas atlas;
    atlas.pixels.resize(std::size_t(atlas.width) * atlas.height * 4);
    const vec3 glaze(0.86f, 0.85f, 0.81f), navy(0.012f, 0.018f, 0.045f), red(0.55f, 0.018f, 0.015f),
        sea(0.02f, 0.10f, 0.36f);
    const float aa = 1.2f / 512.0f;
    const auto cover = [&](float d, float halfWidth) { return glm::smoothstep(halfWidth + aa, halfWidth - aa, d); };
    for (int y = 0; y < atlas.height; ++y) {
        for (int x = 0; x < atlas.width; ++x) {
            const int tile = x / 512;
            const vec2 p((float(x % 512) + 0.5f) / 512.0f, (float(y) + 0.5f) / 512.0f);
            // A glaze a little uneven, paler in the middle where it pooled.
            vec3 c = glaze * (0.97f + 0.05f * field(p, 6, 6, 7 + tile, 3) - 0.03f * glm::length(p - 0.5f));
            if (tile == 0) {
                constexpr float w = 0.023f;
                float d = segment(p, {0.245f, 0.335f}, {0.245f, 0.665f});
                d = std::min(d, segment(p, {0.245f, 0.338f}, {0.175f, 0.400f}));
                d = std::min(d, std::max(0.0f, glm::distance(p, vec2(0.330f, 0.641f)) - 0.006f));
                d = std::min(d, ellipse(p, {0.455f, 0.418f}, {0.058f, 0.070f}));
                d = std::min(d, ellipse(p, {0.455f, 0.573f}, {0.068f, 0.083f}));
                d = std::min(d, segment(p, {0.615f, 0.460f}, {0.615f, 0.665f}));
                d = std::min(d, segment(p, {0.725f, 0.525f}, {0.725f, 0.665f}));
                d = std::min(d, segment(p, {0.835f, 0.525f}, {0.835f, 0.665f}));
                d = std::min(d, arch(p, {0.670f, 0.525f}, 0.055f));
                d = std::min(d, arch(p, {0.780f, 0.525f}, 0.055f));
                c = glm::mix(c, navy, cover(d, w));
            } else {
                // The water under the diver, two waves.
                float wave = 1;
                for (float row : {0.715f, 0.785f}) {
                    const float f = row + 0.022f * std::sin(2 * kPi * p.x / 0.155f);
                    const float slope = 0.022f * 2 * kPi / 0.155f * std::cos(2 * kPi * p.x / 0.155f);
                    float dw = std::abs(p.y - f) / std::sqrt(1 + slope * slope);
                    if (p.x < 0.22f || p.x > 0.78f) dw = 1;
                    wave = std::min(wave, dw);
                }
                c = glm::mix(c, sea, cover(wave, 0.016f) * (glm::distance(p, vec2(0.5f)) < 0.36f ? 1.0f : 0.0f));
                // The diver, head first down to the left toward the water, about 37 degrees down: two legs a
                // little apart, a full torso, the head a round apart from it, the arms stretched together past the
                // head on its back's side.
                const vec2 down = glm::normalize(vec2(-1.0f, 0.75f)), belly(-down.y, down.x);
                const vec2 hips(0.61f, 0.36f), shoulders = hips + 0.165f * down;
                const vec2 feet = hips - 0.16f * down;
                float d = segment(p, hips + 0.012f * belly, feet + 0.030f * belly) - 0.021f;
                d = std::min(d, segment(p, hips - 0.012f * belly, feet - 0.022f * belly) - 0.021f);
                d = std::min(d, segment(p, hips, shoulders) - 0.040f);
                d = std::min(d, glm::distance(p, shoulders + 0.100f * down + 0.034f * belly) - 0.040f);
                d = std::min(d, segment(p, shoulders - 0.034f * belly, shoulders + 0.215f * down - 0.034f * belly) -
                                    0.015f);
                c = glm::mix(c, navy, cover(d, 0.0f));
                // The ring and the bar through it.
                float r = std::abs(glm::distance(p, vec2(0.5f)) - 0.405f);
                r = std::min(r, segment(p, {0.215f, 0.215f}, {0.785f, 0.785f}) - 0.002f);
                c = glm::mix(c, red, cover(r, 0.042f));
            }
            const std::size_t at = (std::size_t(y) * atlas.width + x) * 4;
            atlas.pixels[at + 0] = std::uint8_t(toSrgb(c.r) * 255.0f + 0.5f);
            atlas.pixels[at + 1] = std::uint8_t(toSrgb(c.g) * 255.0f + 0.5f);
            atlas.pixels[at + 2] = std::uint8_t(toSrgb(c.b) * 255.0f + 0.5f);
            atlas.pixels[at + 3] = 255;
        }
    }
    return atlas;
}

// A glazed tile 0.15 m square set 3 mm proud in a joint of grout, about the
// origin: its face maps the atlas's tile `which` (0 or 1), the picture's top
// toward +z.
constexpr float kTile = 0.15f;
void tile(MeshData& face, MeshData& grout, int which) {
    constexpr float h = 0.5f * kTile, top = 0.0034f, ease = 0.0016f, joint = 0.004f;
    const float u0 = 0.5f * float(which);
    const auto uv = [&](float x, float z) { return vec2(u0 + 0.5f * (0.5f - x / kTile), 0.5f - z / kTile); };
    const auto first = static_cast<std::uint32_t>(face.vertices.size());
    for (vec2 p :
         {vec2(-h + ease, -h + ease), vec2(-h + ease, h - ease), vec2(h - ease, h - ease), vec2(h - ease, -h + ease)})
        face.vertices.push_back({vec3(p.x, top, p.y), kUp, uv(p.x, p.y), vec4(1), vec4(1, 0, 0, 1)});
    face.indices.insert(face.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    // The eased arris and the sides, in the glaze at the tile's edge.
    const vec2 edgeUv(u0 + 0.01f, 0.01f);
    for (int k = 0; k < 4; ++k) {
        const float a = 0.5f * kPi * float(k);
        const vec2 out(std::cos(a), std::sin(a)), along(-out.y, out.x);
        const auto p3 = [&](float o, float s, float y) {
            const vec2 q = out * o + along * s;
            return vec3(q.x, y, q.y);
        };
        const float in = h - ease;
        for (const auto& [o0, y0, o1, y1] :
             std::array<std::array<float, 4>, 2>{{{in, top, h, top - ease}, {h, top - ease, h, -0.006f}}}) {
            const std::size_t v = face.vertices.size();
            kit::facingQuad(face, p3(o0, -o0, y0), p3(o0, o0, y0), p3(o1, o1, y1), p3(o1, -o1, y1),
                            vec3(out.x, 0.6f, out.y));
            for (std::size_t i = v; i < face.vertices.size(); ++i) face.vertices[i].uv = edgeUv;
        }
        // The joint of grout round it, a little under its face.
        const vec2 lo = out * h + along * (-h - joint), hi = out * (h + joint) + along * (h + joint);
        kit::box(grout, {std::min(lo.x, hi.x), -0.004f, std::min(lo.y, hi.y)},
                 {std::max(lo.x, hi.x), 0.0016f, std::max(lo.y, hi.y)});
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The lanterns (after ref_4): a square bronze frame on a stepped base, four
// panes of glass, a hipped roof with a finial and a ring to carry it by, and a
// pillar candle on the floor inside. About the origin, its foot at y = 0.

constexpr float kLanternHalf = 0.5f * court::kLantern;
struct LanternMeshes {
    MeshData frame, glass, wax, flame;
};

LanternMeshes lantern() {
    LanternMeshes l;
    constexpr float post = 0.0075f,
                    inner = 0.097f; // the corner posts' half side and where their middles stand
    constexpr float floorY = 0.046f, railTop = 0.068f, headY = 0.318f;
    // The base: a plinth with a bead and a cove up to the frame's bottom rail,
    // its inside the lantern's floor.
    const std::array<Bend, 9> base{{{{0.004f, floorY}, 0},
                                    {{inner - 0.004f, floorY}, 0.002f},
                                    {{inner - 0.004f, railTop}, 0.0015f},
                                    {{inner + 0.011f, railTop}, 0.0025f},
                                    {{inner + 0.011f, 0.046f}, 0.004f},
                                    {{kLanternHalf - 0.004f, 0.036f}, 0.006f},
                                    {{kLanternHalf, 0.022f}, 0.004f},
                                    {{kLanternHalf, 0.002f}, 0.0015f},
                                    {{0.004f, 0.0f}, 0}}};
    put(l.frame, squareTurned(48, 20, inner, 0.010f, [&](float v) { return alongBends(base, v); }), mat4(1));
    // The roof: the head rail, an eave that flares out, the hips up to a collar
    // under the finial.
    const std::array<Bend, 9> roof{{{{0.004f, 0.408f}, 0},
                                    {{0.024f, 0.408f}, 0.003f},
                                    {{0.030f, 0.397f}, 0.006f},
                                    {{0.118f, 0.346f}, 0.012f},
                                    {{0.128f, 0.341f}, 0.003f},
                                    {{0.128f, 0.333f}, 0.002f},
                                    {{inner + 0.011f, 0.330f}, 0.002f},
                                    {{inner + 0.011f, headY}, 0.0015f},
                                    {{0.004f, headY}, 0}}};
    put(l.frame, squareTurned(48, 18, inner, 0.010f, [&](float v) { return alongBends(roof, v); }), mat4(1));
    // The corner posts, eased, and a glazing bar at the middle of each side's
    // head.
    for (float sx : {-1.0f, 1.0f})
        for (float sz : {-1.0f, 1.0f}) {
            const vec3 a(sx * inner, railTop - 0.002f, sz * inner), b(sx * inner, headY + 0.002f, sz * inner);
            put(l.frame, kit::beam(a, b, 2 * post, 2 * post), kit::spanFrame(a, b));
        }
    // The finial, its eye and the ring through it.
    const std::array<Bend, 8> finial{{{{0.0015f, 0.452f}, 0},
                                      {{0.009f, 0.449f}, 0.006f},
                                      {{0.011f, 0.438f}, 0.004f},
                                      {{0.006f, 0.428f}, 0.002f},
                                      {{0.0075f, 0.420f}, 0.002f},
                                      {{0.016f, 0.414f}, 0.003f},
                                      {{0.016f, 0.405f}, 0.001f},
                                      {{0.015f, 0.404f}, 0}}};
    put(l.frame, turned(32, 14, finial), mat4(1));
    {
        constexpr float ringR = 0.029f, wire = 0.0042f, centreY = 0.452f + ringR - 0.004f;
        std::vector<vec3> ring;
        for (int i = 0; i <= 40; ++i) {
            const float a = 2 * kPi * float(i) / 40.0f;
            ring.push_back({ringR * std::cos(a), centreY + ringR * std::sin(a), 0.0f});
        }
        tube(l.frame, ring, wire, 10);
    }
    // A small knob on the door's side (+x), at mid height.
    {
        const std::array<Bend, 4> knob{
            {{{0.0012f, 0.010f}, 0}, {{0.0055f, 0.0095f}, 0.003f}, {{0.003f, 0.003f}, 0.0015f}, {{0.0035f, 0.0f}, 0}}};
        put(l.frame, turned(16, 6, knob),
            glm::rotate(glm::translate(mat4(1), {inner + post, 0.20f, 0.0f}), -0.5f * kPi, vec3(0, 0, 1)));
    }
    // The four panes, 3 mm thick, in the posts' rebates.
    for (int k = 0; k < 4; ++k) {
        const float a = 0.5f * kPi * float(k);
        const vec3 out(std::cos(a), 0, std::sin(a)), along(-out.z, 0, out.x);
        const vec3 c = out * (inner - 0.0015f);
        const float w = inner - post + 0.002f;
        const vec3 lo = c - along * w - out * 0.0015f + vec3(0, railTop - 0.003f, 0),
                   hi = c + along * w + out * 0.0015f + vec3(0, headY + 0.003f, 0);
        kit::box(l.glass, glm::min(lo, hi), glm::max(lo, hi));
    }
    // The candle: a pillar burned down a little, its rim melted unevenly round a
    // shallow pool, its wick and flame.
    {
        constexpr float r = 0.036f, foot = floorY, top = 0.150f;
        auto wax = kit::sheet(40, 16, [&](float u, float v) {
            v = std::clamp(v, 0.0f, 1.0f);
            const float a = -2 * kPi * u;
            const float lip = 0.0045f * loop(u * 7.0f, 7, 3) + 0.003f * loop(u * 17.0f, 17, 4);
            const std::array<Bend, 6> profile{{{{0.0015f, top - 0.009f}, 0},
                                               {{r - 0.010f, top - 0.0075f}, 0.006f},
                                               {{r - 0.0025f, top + lip}, 0.002f},
                                               {{r, top + lip - 0.003f}, 0.0015f},
                                               {{r, foot + 0.002f}, 0.0015f},
                                               {{0.0015f, foot}, 0}}};
            const vec2 p = alongBends(profile, v);
            // A drip down the side under the lowest stretch of the rim.
            const float drip = 0.0012f * std::exp(-std::pow((u - 0.31f) * 40.0f, 2.0f)) *
                               glm::smoothstep(foot + 0.03f, top - 0.01f, p.y) * (p.x > r - 0.001f ? 1.0f : 0.0f);
            return vec3((p.x + drip) * std::cos(a), p.y, (p.x + drip) * std::sin(a));
        });
        put(l.wax, wax, mat4(1));
        std::vector<vec3> wick{
            {0, top - 0.010f, 0}, {0, top - 0.002f, 0}, {0.0006f, top + 0.004f, 0}, {0.0018f, top + 0.0085f, 0}};
        tube(l.frame, wick, 0.0009f, 8);
        // The flame, a drop narrowing to a tip above the wick, its middle
        // kLanternFlame over the foot.
        const std::array<Bend, 5> flame{{{{0.0004f, 0.199f}, 0},
                                         {{0.0035f, 0.189f}, 0.006f},
                                         {{0.0068f, 0.170f}, 0.008f},
                                         {{0.0045f, 0.156f}, 0.003f},
                                         {{0.0004f, 0.1545f}, 0}}};
        put(l.flame, turned(24, 12, flame), mat4(1));
    }
    return l;
}

// ---------------------------------------------------------------------------------------------------------------
// The terracotta pots: thrown, a little out of true, with rolled rims, a foot
// and a drain hole; the small ones on saucers. The clay is painted here: lime
// bloom where water dries out of it, darker where it stays damp at the foot.

constexpr float kSaucerLift = 0.009f; // how far a small pot stands up on its saucer

struct PotShape {
    MeshData clay, soil;
};

float holeRadius(const court::PotForm& form) { return 0.010f + 0.012f * form.rim; }

// The pot's outline from the drain hole over the inside, the rim and down the
// outside to the foot and under it.
std::array<Bend, 12> potOutline(const court::PotForm& form, float height) {
    const float R = form.rim, F = form.foot, H = height;
    const float bead = 0.072f * R, wall = 0.008f + 0.02f * R, floor = 0.018f + 0.03f * R, hole = holeRadius(form);
    const float body = R - 0.85f * bead; // the body's radius under the rim's bead
    return {{{{hole, floor}, 0},
             {{F - wall - 0.004f, floor}, 0.02f * R + 0.004f},
             {{body - wall, H - 2.1f * bead}, 0.004f},
             {{R - 2.05f * bead, H - 0.3f * bead}, 0.75f * bead},
             {{R, H}, 0.92f * bead},
             {{R, H - 2.0f * bead}, 0.9f * bead},
             {{body, H - 2.1f * bead}, 0.004f},
             {{F, 0.016f}, 0.006f},
             {{F - 0.006f, 0.0f}, 0.003f},
             {{F - 0.022f, 0.0f}, 0.004f},
             {{hole + 0.004f, 0.005f}, 0.002f},
             {{hole, floor}, 0}}};
}

// The inside of the pot's wall at a height (m): where its soil meets it.
float insideAt(const court::PotForm& form, float height, float y) {
    const auto outline = potOutline(form, height);
    const vec2 a = outline[1].at, b = outline[2].at;
    return std::lerp(a.x, b.x, std::clamp((y - a.y) / (b.y - a.y), 0.0f, 1.0f));
}

PotShape pot(const court::PotForm& form, bool small, int seed) {
    PotShape s;
    const float height = form.height - (small ? kSaucerLift : 0.0f);
    const auto outline = potOutline(form, height);
    // Where along the outline the rim's top is and where the foot turns under:
    // the painting's zones.
    float rimAt = 0, footAt = 1, highest = -1;
    for (int i = 0; i <= 400; ++i) {
        const float v = float(i) / 400.0f;
        const vec2 p = alongBends(outline, v);
        if (p.y > highest) {
            highest = p.y;
            rimAt = v;
        }
    }
    for (int i = 400; i >= 0; --i) {
        const float v = float(i) / 400.0f;
        if (alongBends(outline, v).x >= form.foot - 0.0065f) {
            footAt = v;
            break;
        }
    }
    const float ovalA = 0.006f * (0.6f + 0.8f * hash(seed, 1, 5)), ovalB = 2 * kPi * hash(seed, 2, 5);
    const float lobes = 0.0025f * hash(seed, 3, 5), lobeAt = 2 * kPi * hash(seed, 4, 5);
    const vec2 lean = 0.012f * vec2(hash(seed, 5, 5) - 0.5f, hash(seed, 6, 5) - 0.5f);
    const auto position = [&](float u, float v) {
        v = std::clamp(v, 0.0f, 1.0f);
        const float a = -2 * kPi * u;
        vec2 p = alongBends(outline, v);
        const float h = std::clamp(p.y / height, 0.0f, 1.0f);
        // Out of round, a lobe or three where the thrower's hands pressed, and the
        // rings of the throwing on the outside of the body.
        float r = p.x * (1.0f + ovalA * std::cos(2 * a + ovalB) * h + lobes * std::cos(3 * a + lobeAt) * h);
        p.y += 0.0025f * (loop(u * 5.0f, 5, seed) - 0.5f) * h * h;
        return vec3(r * std::cos(a) + lean.x * h * h, p.y, r * std::sin(a) + lean.y * h * h);
    };
    const std::vector<float> rows = rowsAlong([&](float v) { return alongBends(outline, v); }, 42);
    s.clay = grid(steps(48), rows, position);
    // The painting's rows: the inside from its floor (0) to the rim (0.5), the
    // outside from the rim down to the foot (0.97) and under it (1).
    for (auto& vert : s.clay.vertices) {
        const float v = vert.uv.y;
        float row;
        if (v <= rimAt)
            row = 0.5f * std::clamp(vert.position.y / height, 0.0f, 1.0f);
        else if (v <= footAt)
            row = 0.5f + 0.47f * (1.0f - std::clamp(vert.position.y / height, 0.0f, 1.0f));
        else
            row = 0.97f + 0.03f * (v - footAt) / std::max(1e-3f, 1.0f - footAt);
        vert.uv = {vert.uv.x * (form.rim / 0.28f >= 1.0f ? 2.0f : 1.0f), row};
    }
    if (small) {
        // The pot stands on its saucer's floor.
        for (auto& vert : s.clay.vertices) vert.position.y += kSaucerLift;
        const float R = form.foot + 0.045f, f = 0.006f;
        const std::array<Bend, 7> saucer{{{{0.002f, kSaucerLift}, 0},
                                          {{R - 0.016f, kSaucerLift}, 0.006f},
                                          {{R - 0.006f, 0.034f}, 0.003f},
                                          {{R, 0.034f}, 0.003f},
                                          {{R - 0.010f, 0.003f}, 0.003f},
                                          {{R - 0.016f, 0.0f}, 0.002f},
                                          {{0.002f, f * 0.5f}, 0}}};
        MeshData plate = turned(48, 12, saucer);
        for (auto& vert : plate.vertices) vert.uv = {vert.uv.x, 0.93f + 0.06f * vert.uv.y};
        put(s.clay, plate, mat4(1));
    }
    // The soil: a lumpy disc in the pot, settled lower at the wall.
    const float soilY = height - form.soil + (small ? kSaucerLift : 0.0f);
    const float rim = insideAt(form, height, height - form.soil) + 0.003f;
    auto soil = kit::sheet(40, 6, [&](float u, float v) {
        v = std::clamp(v, 0.0f, 1.0f);
        // The lumps from the plane, not from the disc's rows, so that they are whole at its middle.
        const float a = -2 * kPi * u, r = std::lerp(0.0015f, rim, v);
        const vec2 flat(r * std::cos(a), r * std::sin(a));
        const vec2 at = flat / (2.4f * form.rim) + 0.5f;
        const float lump = 0.006f * (field(at, 9, 9, seed + 11, 2) - 0.5f) + 0.004f * (1.0f - v * v);
        return vec3(flat.x, soilY + lump - 0.004f * v * v, flat.y);
    });
    for (auto& vert : soil.vertices) vert.uv = vec2(vert.position.x, vert.position.z) * 2.2f + 0.37f * float(seed);
    faceOut(soil, 0, 0, [](vec3) { return kUp; });
    // The middle's ring has almost no length round it: its normals by differences are unreliable.
    for (auto& vert : soil.vertices)
        if (glm::length(vec2(vert.position.x, vert.position.z)) < 0.002f) vert.normal = kUp;
    s.soil = std::move(soil);
    return s;
}

struct Painted {
    std::vector<std::uint8_t> color, roughness, normal;
};

// The clay's maps, u round the pot and v down the painting's rows (see pot()). A dull fired red-brown, mottled
// from the kiln, with grains of grog scattered at random; a soft, thin efflorescence of lime under the rim and along
// the tide line above the damp foot; the inside stained by soil and water. The clay was smoothed after throwing: its
// tooth is fine and without rings.
Painted paintClay(int width, int height) {
    Painted p;
    p.color.resize(std::size_t(width) * height * 4);
    p.roughness.resize(p.color.size());
    p.normal.resize(p.color.size());
    std::vector<float> bump(std::size_t(width) * height);
    const vec3 fired(0.25f, 0.102f, 0.060f), pale(0.33f, 0.155f, 0.095f), dark(0.17f, 0.068f, 0.044f),
        lime(0.56f, 0.53f, 0.47f);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const vec2 uv((float(x) + 0.5f) / float(width), (float(y) + 0.5f) / float(height));
            const float row = uv.y;
            const bool outside = row > 0.5f;
            // The outside's height from the foot (0) to the rim (1).
            const float up = outside ? std::clamp((0.97f - row) / 0.47f, 0.0f, 1.0f) : 1.0f;
            // The kiln's mottle: broad paler and darker clouds, and a finer one.
            vec3 c = glm::mix(fired, pale, glm::smoothstep(0.40f, 0.64f, field(uv, 5, 3, 21, 4)));
            c = glm::mix(c, dark, 0.7f * glm::smoothstep(0.52f, 0.70f, field(uv + vec2(0.37f, 0.11f), 4, 3, 22, 3)));
            c *= 0.90f + 0.20f * field(uv, 14, 7, 24, 3);
            c *= 0.95f + 0.10f * field(uv, 40, 21, 23, 3);
            // Grains of grog: single texels at random, a few darker, fewer paler.
            const float grain = hash(x, y, 29);
            if (grain < 0.035f)
                c *= 0.80f + 2.0f * grain;
            else if (grain > 0.985f)
                c = glm::mix(c, vec3(0.55f, 0.40f, 0.30f), 0.45f);
            float rough = 0.90f;
            if (!outside) {
                // The inside, stained by soil and water.
                c *= 0.55f + 0.2f * row;
                rough = 0.9f;
            } else {
                // Efflorescence: a thin chalky film where the water dries out through the wall, feathered, in a
                // band under the rim's bead and along the tide line over the damp foot, broken by a slow mottle.
                const float drift = field(uv + vec2(0, 0.31f), 7, 2, 31, 4);
                const float underRim = glm::smoothstep(0.58f, 0.86f, up) * (1.0f - glm::smoothstep(0.88f, 0.95f, up));
                const float tide = 0.13f + 0.05f * field(uv, 9, 1, 43, 2);
                const float overTide = std::exp(-std::pow((up - tide - 0.045f) / 0.04f, 2.0f));
                const float haze = 0.35f * glm::smoothstep(0.2f, 0.9f, up);
                const float bloom = std::clamp(std::max({underRim, 0.8f * overTide, haze}), 0.0f, 1.0f) *
                                    glm::smoothstep(0.35f, 0.62f, drift);
                c = glm::mix(c, lime, 0.50f * bloom);
                rough = std::lerp(0.90f, 0.96f, bloom);
                // Faint darker runs where rain has run down from the rim, uneven round the pot.
                const float runs = field(vec2(uv.x, 0.5f * row), 11, 2, 45, 3);
                c *= 1.0f - 0.12f * glm::smoothstep(0.55f, 0.8f, runs) * glm::smoothstep(0.3f, 0.9f, up);
                // The damp foot: darker and a little glossier up to an uneven tide line.
                const float damp = 1.0f - glm::smoothstep(tide - 0.03f, tide + 0.02f, up);
                c = glm::mix(c, c * vec3(0.60f, 0.56f, 0.54f), damp);
                rough = std::lerp(rough, 0.66f, damp);
                if (row > 0.97f) {
                    c *= 0.5f;
                    rough = 0.7f;
                }
            }
            const std::size_t at = (std::size_t(y) * width + x) * 4;
            for (int k = 0; k < 3; ++k) p.color[at + k] = std::uint8_t(toSrgb(c[k]) * 255.0f + 0.5f);
            p.color[at + 3] = 255;
            p.roughness[at + 0] = 255;
            p.roughness[at + 1] = std::uint8_t(std::clamp(rough, 0.0f, 1.0f) * 255.0f + 0.5f);
            p.roughness[at + 2] = 0;
            p.roughness[at + 3] = 255;
            // A fine, random tooth and a gentle unevenness of the smoothed wall; the grains stand a hair proud.
            bump[std::size_t(y) * width + x] = 0.05f * hash(x, y, 47) + 0.10f * field(uv, 24, 12, 53, 3) +
                                               (grain < 0.035f || grain > 0.985f ? 0.06f : 0.0f);
        }
    }
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto h = [&](int i, int j) {
                return bump[std::size_t(std::clamp(j, 0, height - 1)) * width + std::size_t((i + width) % width)];
            };
            const float dx = (h(x + 1, y) - h(x - 1, y)) * 0.9f, dy = (h(x, y + 1) - h(x, y - 1)) * 0.9f;
            const vec3 n = glm::normalize(vec3(-dx, -dy, 1.0f));
            const std::size_t at = (std::size_t(y) * width + x) * 4;
            for (int k = 0; k < 3; ++k) p.normal[at + k] = std::uint8_t((n[k] * 0.5f + 0.5f) * 255.0f + 0.5f);
            p.normal[at + 3] = 255;
        }
    }
    return p;
}

// ---------------------------------------------------------------------------------------------------------------
// The lifebuoy on its post, the shower and the towel shelf.

// The ring buoy: a ring of 0.76 m with four white bands and a grab line in four
// loops round it, made in a frame with its axis along z, its middle at the
// origin. Its plastic and its rope.
constexpr float kBuoyRing = 0.30f, kBuoyTube = 0.080f;
void lifebuoy(MeshData& shell, MeshData& rope) {
    std::vector<float> edges;
    constexpr float bandHalf = 0.052f / (2 * kPi * (kBuoyRing + kBuoyTube));
    for (int k = 0; k < 4; ++k) {
        const float centre = 0.125f + 0.25f * float(k);
        edges.push_back(centre - bandHalf);
        edges.push_back(centre + bandHalf);
    }
    const auto us = steps(88, edges), vs = steps(26);
    auto ring = grid(us, vs, [](float u, float v) {
        const float a = 2 * kPi * u, b = 2 * kPi * v;
        // The section is a little flatter across the ring's face than through it.
        const float r = kBuoyRing + kBuoyTube * std::cos(b);
        return vec3(r * std::cos(a), r * std::sin(a), 0.88f * kBuoyTube * std::sin(b));
    });
    for (auto& vert : ring.vertices) {
        const float u = vert.uv.x;
        bool band = false;
        for (int k = 0; k < 4; ++k) band = band || std::abs(u - (0.125f + 0.25f * float(k))) < bandHalf;
        vert.color = band ? vec4(0.80f, 0.80f, 0.76f, 1) : vec4(0.80f, 0.115f, 0.022f, 1);
        vert.uv *= vec2(6.0f, 1.0f);
    }
    faceOut(ring, 0, 0, [](vec3 p) {
        const vec3 c = kBuoyRing * glm::normalize(vec3(p.x, p.y, 0));
        return p - c;
    });
    put(shell, ring, mat4(1));
    // The grab line: fixed round the ring at each band, between them hanging in a
    // loop by its weight.
    std::vector<vec3> line;
    constexpr int perLoop = 72;
    for (int k = 0; k < 4; ++k) {
        for (int i = 0; i < perLoop; ++i) {
            const float s = float(i) / perLoop, a = 2 * kPi * (0.125f + 0.25f * (float(k) + s));
            const float slack = std::sin(kPi * s);
            const vec3 out(std::cos(a), std::sin(a), 0);
            // Its weight pulls each loop down: where that is away from the ring it hangs free, elsewhere it lies on
            // the ring's outside.
            vec3 p = out * (kBuoyRing + kBuoyTube + 0.006f) + vec3(0, -0.055f * slack * slack, 0);
            const float reach = glm::length(vec2(p.x, p.y)), least = kBuoyRing + kBuoyTube + 0.006f;
            if (reach < least) p *= least / reach;
            line.push_back(p);
        }
    }
    line.push_back(line.front());
    tube(rope, line, 0.0058f, 9, vec3(1),
         [](float along, float around) { return 0.0011f * std::cos(3.0f * around - along * 2 * kPi / 0.034f); });
    // The seizings that hold it to the ring at the bands.
    for (int k = 0; k < 4; ++k) {
        const float a0 = 2 * kPi * (0.125f + 0.25f * float(k));
        for (int turn = -1; turn <= 1; ++turn) {
            const float a = a0 + float(turn) * 0.013f;
            const vec3 out(std::cos(a), std::sin(a), 0);
            std::vector<vec3> wrap;
            for (int i = 0; i <= 28; ++i) {
                const float b = 2 * kPi * float(i) / 28.0f;
                wrap.push_back(out * (kBuoyRing + (kBuoyTube + 0.004f) * std::cos(b)) +
                               vec3(0, 0, 0.88f * (kBuoyTube + 0.004f) * std::sin(b)));
            }
            tube(rope, wrap, 0.0032f, 6);
        }
    }
}

// The shower against planter TE: a steel post on a flange, a gooseneck to a
// rose over the duckboard, a push valve at hand height and a foot tap, over a
// teak duckboard on a drain. `at` the post's foot; the shower faces +z.
void shower(MeshData& steel, MeshData& teak, MeshData& dark, vec3 at) {
    constexpr float r = 0.0225f, height = 2.18f, neck = 0.17f, reach = 0.10f;
    std::vector<vec3> path{at + vec3(0, 0.0f, 0), at + vec3(0, 1.0f, 0), at + vec3(0, height - neck, 0)};
    for (int i = 1; i <= 24; ++i) {
        const float a = 0.5f * kPi * float(i) / 24.0f;
        path.push_back(at + vec3(0, height - neck + neck * std::sin(a), neck - neck * std::cos(a)));
    }
    path.push_back(at + vec3(0, height, neck + reach));
    for (int i = 1; i <= 24; ++i) {
        const float a = 0.5f * kPi * float(i) / 24.0f;
        path.push_back(at + vec3(0, height - neck + neck * std::cos(a), neck + reach + neck * std::sin(a)));
    }
    const vec3 head = at + vec3(0, height - neck - 0.03f, 2 * neck + reach);
    path.push_back(head - vec3(0, 0.012f, 0));
    tube(steel, path, r, 36);
    // The flange on the deck and the cap of the post's top bend.
    const std::array<Bend, 5> flange{{{{r + 0.0005f, 0.028f}, 0},
                                      {{r + 0.004f, 0.028f}, 0.003f},
                                      {{0.068f, 0.010f}, 0.008f},
                                      {{0.070f, 0.0f}, 0.001f},
                                      {{0.071f, -0.002f}, 0}}};
    put(steel, turned(64, 12, flange), glm::translate(mat4(1), at));
    // The rose: a dished head with its face of nozzles, on a ball joint under the
    // bend.
    const std::array<Bend, 8> rose{{{{0.002f, 0.028f}, 0},
                                    {{0.020f, 0.030f}, 0.006f},
                                    {{0.024f, 0.012f}, 0.008f},
                                    {{0.118f, 0.004f}, 0.010f},
                                    {{0.124f, -0.006f}, 0.003f},
                                    {{0.121f, -0.012f}, 0.002f},
                                    {{0.110f, -0.014f}, 0.003f},
                                    {{0.002f, -0.0125f}, 0}}};
    put(steel, turned(64, 22, rose), glm::translate(mat4(1), head - vec3(0, 0.03f, 0)));
    {
        const std::array<Bend, 3> nub{{{{0.0005f, 0.0025f}, 0}, {{0.0022f, 0.002f}, 0.0012f}, {{0.0024f, 0.0f}, 0}}};
        MeshData n = turned(8, 2, nub);
        for (int ringIndex = 1; ringIndex <= 4; ++ringIndex) {
            const float rr = 0.022f * float(ringIndex);
            const int count = 8 * ringIndex;
            for (int i = 0; i < count; ++i) {
                const float a = 2 * kPi * (float(i) + 0.5f * float(ringIndex % 2)) / float(count);
                put(dark, n,
                    glm::rotate(glm::translate(mat4(1), head - vec3(0, 0.03f + 0.0125f, 0) +
                                                            rr * vec3(std::cos(a), 0, std::sin(a))),
                                kPi, vec3(1, 0, 0)));
            }
        }
    }
    // The push valve at hand height and the foot tap, each a turned body on the
    // post's front with a button.
    const auto valve = [&](float y, float size, bool spout) {
        const vec3 c = at + vec3(0, y, 0);
        const std::array<Bend, 7> body{{{{0.002f, 0.072f * size}, 0},
                                        {{0.017f * size, 0.072f * size}, 0.004f},
                                        {{0.019f * size, 0.060f * size}, 0.003f},
                                        {{0.026f * size, 0.052f * size}, 0.004f},
                                        {{0.027f * size, 0.012f}, 0.004f},
                                        {{0.024f * size, 0.0f}, 0.002f},
                                        {{0.0f + 0.002f, 0.0f}, 0}}};
        // Its axis along +z out of the post.
        const mat4 frame = glm::rotate(glm::translate(mat4(1), c), 0.5f * kPi, vec3(1, 0, 0));
        put(steel, turned(40, 13, body), frame);
        const std::array<Bend, 4> button{{{{0.002f, 0.086f * size}, 0},
                                          {{0.012f * size, 0.085f * size}, 0.004f},
                                          {{0.0125f * size, 0.070f * size}, 0.001f},
                                          {{0.0125f * size, 0.068f * size}, 0}}};
        put(steel, turned(40, 8, button), frame);
        if (spout) {
            std::vector<vec3> s{c + vec3(0, 0.0f, 0.040f), c + vec3(0, -0.01f, 0.062f), c + vec3(0, -0.03f, 0.072f),
                                c + vec3(0, -0.06f, 0.075f)};
            tube(steel, s, 0.0075f, 16);
        }
    };
    valve(1.08f, 1.0f, false);
    valve(0.40f, 0.85f, true);
    // The duckboard: slats on two bearers, its gaps over a steel drain with a
    // dark well.
    constexpr float half = 0.40f, slat = 0.062f, gap = 0.022f;
    const vec3 board = at + vec3(0, 0, 0.055f + half);
    for (float x : {-0.30f, 0.30f}) {
        const vec3 a = board + vec3(x, 0.0125f, -half + 0.02f), b = board + vec3(x, 0.0125f, half - 0.02f);
        put(teak, kit::beam(a, b, 0.045f, 0.025f), kit::spanFrame(a, b), kTeak * 0.86f);
    }
    for (int i = 0; i < 9; ++i) {
        const float z = -half + 0.5f * (2 * half - 9 * slat - 8 * gap) + slat * 0.5f + float(i) * (slat + gap);
        const float jitter = 0.004f * (hash(i, 3, 61) - 0.5f);
        const vec3 a = board + vec3(-half + jitter, 0.036f, z), b = board + vec3(half + jitter, 0.036f, z);
        put(teak, kit::beam(a, b, slat, 0.022f), kit::spanFrame(a, b), kTeak * (0.92f + 0.12f * hash(i, 4, 61)));
    }
    kit::floorQuad(dark, board.x - 0.28f, board.x + 0.28f, board.z - 0.28f, board.z + 0.28f, at.y + 0.0012f);
    for (int i = -6; i <= 6; ++i) {
        const float x = board.x + 0.04f * float(i);
        kit::box(steel, {x - 0.004f, at.y, board.z - 0.29f}, {x + 0.004f, at.y + 0.003f, board.z + 0.29f});
    }
    kit::box(steel, {board.x - 0.30f, at.y, board.z - 0.30f}, {board.x + 0.30f, at.y + 0.0035f, board.z - 0.285f});
    kit::box(steel, {board.x - 0.30f, at.y, board.z + 0.285f}, {board.x + 0.30f, at.y + 0.0035f, board.z + 0.30f});
}

// A folded towel, about the origin on the shelf: `size` its width (x, across
// the fold), thickness and depth; the fold faces +z, the open edges -z. A
// stripe in `stripe` across it near one end, uneven edges and a soft top.
MeshData towel(vec3 size, int seed, vec3 cloth, vec3 stripe, float stripeAt) {
    const vec3 h = 0.5f * size;
    constexpr float stripeWide = 0.07f;
    const std::array<float, 6> edges{0.015f, 0.05f, stripeAt, stripeAt + stripeWide, 0.95f, 0.985f};
    const auto us = steps(14, edges);
    // The rows: few over the flat bottom and top, more round the fold and the
    // open edges' steps.
    std::vector<float> vs;
    {
        const float r = h.y, flat = 2 * h.z - r, run = flat + kPi * r + flat + 2 * h.y;
        const std::array<std::pair<float, int>, 4> runs{
            {{flat / run, 5}, {(flat + kPi * r) / run, 9}, {(2 * flat + kPi * r) / run, 6}, {1.0f, 6}}};
        float from = 0;
        for (const auto& [to, n] : runs) {
            for (int i = 0; i < n; ++i) vs.push_back(std::lerp(from, to, float(i) / float(n)));
            from = to;
        }
        vs.push_back(1.0f);
    }
    // u across the towel (x), v round its section from the bottom's back edge
    // over the fold to the top's back edge: under it toward the fold, round the
    // fold, back over the top.
    auto mesh = grid(us, vs, [&](float u, float v) {
        const float x = (2 * u - 1) * h.x;
        const float r = h.y; // the fold's radius
        const float flat = 2 * h.z - r, run = flat + kPi * r + flat + 2 * h.y;
        const float s = (v - std::floor(v)) * run;
        vec3 p;
        if (s < flat)
            p = {x, -h.y, -h.z + s};
        else if (s < flat + kPi * r) {
            const float a = (s - flat) / r;
            p = {x, -r * std::cos(a), h.z - r + r * std::sin(a)};
        } else if (s < 2 * flat + kPi * r)
            p = {x, h.y, h.z - r - (s - flat - kPi * r)};
        else {
            // The open edges at the back: the layers' edges, each a little proud of
            // the next.
            const float t = (s - 2 * flat - kPi * r) / (2 * h.y);
            p = {x, h.y - 2 * h.y * t, -h.z - 0.0025f * std::abs(std::sin(3 * kPi * t))};
        }
        // The top bulges a little, the open edge wanders, the sides are not quite
        // straight.
        const float wander = 0.004f * (loop(x * 30.0f, 64, seed) - 0.5f);
        if (p.y > 0) p.y += 0.003f * (1.0f - std::pow(x / h.x, 4.0f)) * (1.0f - std::pow(p.z / h.z, 4.0f));
        p.z += (p.z < 0 ? wander : 0.6f * wander);
        p.x += 0.005f * (loop(p.z * 20.0f + 3.0f, 64, seed + 1) - 0.5f) * (x / h.x);
        // The ends' edges, rounded off where the cloth turns.
        const float endRound = std::pow(std::abs(2 * u - 1), 12.0f);
        p.y *= 1.0f - 0.35f * endRound;
        return p;
    });
    for (auto& vert : mesh.vertices) {
        const float u = vert.uv.x;
        const bool band = u > stripeAt && u < stripeAt + stripeWide;
        vert.color = vec4(band ? stripe : cloth, 1);
        vert.uv = vec2(vert.position.x, vert.uv.y * (2 * h.z + kPi * h.y)) * 9.0f;
    }
    faceOut(mesh, 0, 0, [&](vec3 p) { return vec3(p.x / h.x * 0.2f, p.y / h.y, p.z / h.z * 0.5f); });
    // The ends: the cloth's edges seen from the side, closed with a soft cap.
    for (float side : {-1.0f, 1.0f}) {
        const int count = int(vs.size()) - 1;
        const auto centreIndex = static_cast<std::uint32_t>(mesh.vertices.size());
        mesh.vertices.push_back({vec3(side * h.x * 0.99f, 0, 0), vec3(side, 0, 0), vec2(0),
                                 vec4(side > 0 ? cloth : cloth, 1), vec4(0, 0, 1, 1)});
        const std::size_t edge = side > 0 ? us.size() - 1 : 0;
        for (int j = 0; j <= count; ++j) {
            const std::size_t row = std::size_t(j) * (vs.size() - 1) / count;
            const auto& src = mesh.vertices[row * us.size() + edge];
            mesh.vertices.push_back({src.position, vec3(side, 0, 0), vec2(src.position.z, src.position.y) * 9.0f,
                                     src.color, vec4(0, 0, 1, 1)});
        }
        for (int j = 0; j < count; ++j) {
            std::uint32_t a = centreIndex, b = centreIndex + 1 + std::uint32_t(j), c = b + 1;
            const vec3 n = glm::cross(mesh.vertices[b].position - mesh.vertices[a].position,
                                      mesh.vertices[c].position - mesh.vertices[a].position);
            if (n.x * side < 0) std::swap(b, c);
            mesh.indices.insert(mesh.indices.end(), {a, b, c});
        }
    }
    return mesh;
}

// The folded towels' kinds: six white with a sea-glass stripe, two sand with a white stripe, each folded a little
// differently: thicker or thinner, wider or narrower, the stripe nearer the end or further in.
constexpr int kTowelKinds = 8, kWhiteTowels = 6;
struct TowelKind {
    float width, thick, stripeAt;
};
constexpr std::array<TowelKind, kTowelKinds> kTowels{{{0.40f, 0.042f, 0.80f},
                                                      {0.385f, 0.047f, 0.74f},
                                                      {0.415f, 0.039f, 0.84f},
                                                      {0.395f, 0.045f, 0.77f},
                                                      {0.41f, 0.043f, 0.71f},
                                                      {0.39f, 0.040f, 0.82f},
                                                      {0.40f, 0.045f, 0.78f},
                                                      {0.42f, 0.042f, 0.73f}}};

// The towel shelf: a teak stand of three slatted shelves, standing against
// a wall on its east (+x) and facing west (-x), `at` the middle of its foot.
// Folded towels in stacks on it.
constexpr vec3 kShelfFoot{6.60f, court::kTerrace, -19.05f};
void towelShelf(MeshData& teak, std::vector<std::pair<int, mat4>>& towels, vec3 at) {
    constexpr float halfLong = 0.60f, depth = 0.42f, leg = 0.045f, height = 1.02f;
    const auto p = [&](float x, float y, float z) { return at + vec3(x, y, z); };
    const auto piece = [&](vec3 a, vec3 b, float w, float d, float tint) {
        put(teak, kit::beam(a, b, w, d), kit::spanFrame(a, b), kTeak * tint);
    };
    const float xb = 0.5f * depth - 0.5f * leg, zb = halfLong - 0.5f * leg;
    for (float sx : {-1.0f, 1.0f})
        for (float sz : {-1.0f, 1.0f}) piece(p(sx * xb, 0.0f, sz * zb), p(sx * xb, height, sz * zb), leg, leg, 0.9f);
    const std::array<float, 3> levels{0.13f, 0.52f, 0.91f};
    for (std::size_t k = 0; k < levels.size(); ++k) {
        const float y = levels[k];
        // The rails along and across, then the slats.
        for (float sx : {-1.0f, 1.0f})
            piece(p(sx * xb, y - 0.03f, -halfLong), p(sx * xb, y - 0.03f, halfLong), 0.028f, 0.05f, 0.88f);
        for (float sz : {-1.0f, 1.0f})
            piece(p(-xb + 0.02f, y - 0.03f, sz * zb), p(xb - 0.02f, y - 0.03f, sz * zb), 0.05f, 0.028f, 0.88f);
        for (int i = 0; i < 6; ++i) {
            const float x = -xb + 0.012f + float(i) * (2 * xb - 0.024f) / 5.0f;
            piece(p(x, y - 0.002f, -halfLong + 0.012f), p(x, y - 0.002f, halfLong - 0.012f), 0.050f, 0.020f,
                  0.86f + 0.14f * hash(int(k), i, 71));
        }
    }
    // A rail across the back over the top shelf, against the wall.
    piece(p(xb, height - 0.03f, -halfLong), p(xb, height - 0.03f, halfLong), 0.03f, 0.06f, 0.9f);
    // The stacks: two on each of the lower shelves, one on the top beside a half
    // stack.
    const std::array<std::array<float, 3>, 5> stacks{
        {{0.13f, -0.29f, 5}, {0.13f, 0.29f, 4}, {0.52f, -0.29f, 4}, {0.52f, 0.29f, 5}, {0.91f, -0.24f, 3}}};
    // Each stack is of one colour (the fourth sand, the rest white), its towels of the colour's kinds at random,
    // every third or so turned over end to end, so that its stripe lies at the other end, under the stack.
    int index = 0, stackIndex = 0;
    for (const auto& s : stacks) {
        const bool sand = stackIndex++ == 3;
        float y = s[0] + 0.009f;
        for (int t = 0; t < int(s[2]); ++t, ++index) {
            const int variant = sand ? kWhiteTowels + int(hash(index, 1, 73) * 2.0f) % 2
                                     : int(hash(index, 1, 73) * float(kWhiteTowels)) % kWhiteTowels;
            const float yaw = -0.5f * kPi + 0.09f * (hash(index, 2, 73) - 0.5f);
            const vec3 shift(0.028f * (hash(index, 3, 73) - 0.5f), 0, 0.03f * (hash(index, 4, 73) - 0.5f));
            const float thick = kTowels[std::size_t(variant)].thick;
            mat4 m = glm::rotate(glm::translate(mat4(1), p(0, y + 0.5f * thick, s[1]) + shift), yaw, kUp);
            if (hash(index, 5, 73) < 0.35f) m = glm::rotate(m, kPi, vec3(0, 0, 1));
            towels.push_back({variant, m});
            y += thick - 0.004f;
        }
    }
}

// The candles as they are lit, and what the court's timer switches: the lanterns' lights and their glow.
const MaterialDesc kWaxLit{.baseColor = {0.88f, 0.84f, 0.74f, 1},
                           .emissive = {0.06f, 0.035f, 0.012f},
                           .roughness = 0.55f,
                           .name = "Candle wax",
                           .wetness = 0.0f,
                           .snow = 0.0f};
const MaterialDesc kFlameLit{.baseColor = {1.0f, 0.8f, 0.5f, 1},
                             .emissive = kFlameGlow,
                             .roughness = 0.6f,
                             .shadows = ShadowMode::None,
                             .name = "Candle flame",
                             .wetness = 0.0f,
                             .snow = 0.0f};
struct Lanterns {
    std::vector<std::pair<LightId, LightDesc>> lights; // as they are when lit
    std::vector<InstanceId> flames;
    MaterialId wax{};
    bool lit = false;
};
Lanterns g_lanterns;

} // namespace

void lightCourtLanterns(Scene& scene, bool lit) {
    if (g_lanterns.lights.empty() || g_lanterns.lit == lit) return;
    g_lanterns.lit = lit;
    for (const auto& [id, desc] : g_lanterns.lights) {
        LightDesc d = desc;
        if (!lit) d.intensity = 0.0f;
        scene.setLight(id, d);
    }
    // A put-out candle: no flame over its wick, no light in its wax.
    for (InstanceId flame : g_lanterns.flames) scene.setVisible(flame, lit);
    MaterialDesc wax = kWaxLit;
    if (!lit) wax.emissive = vec3(0.0f);
    scene.setMaterial(g_lanterns.wax, wax);
}

quench::Result<void> addCourtProps(Scene& scene, Renderer&, const FinishTextures& timber, const FinishTextures&) {
    std::size_t triangles = 0;
    const auto add = [&](const MeshData& mesh, std::string_view name) -> quench::Result<MeshId> {
        auto id = scene.addMesh(mesh.desc(name));
        if (!id) return quench::Error{id.error()};
        return *id;
    };
    const auto place = [&](MeshId mesh, const MeshData& data, MaterialId material, const mat4& transform,
                           bool shadows = true) {
        scene.addInstance({.mesh = mesh, .material = material, .transform = transform, .castsShadows = shadows});
        triangles += data.indices.size() / 3;
    };

    // The finishes.
    // A film of rain does not whiten polished steel: it keeps its mirror.
    const auto steel = scene.addMaterial({.baseColor = {0.60f, 0.60f, 0.59f, 1},
                                          .roughness = 0.12f,
                                          .metallic = 1.0f,
                                          .name = "Polished stainless steel",
                                          .wetness = 0.0f,
                                          .snow = 0.3f});
    // The same steel under the pool's water. A ray that meets a mirror under the water sees neither the sky nor
    // the pool in it (rtShadeUnderWater), so a fully metallic rail went black there; seen through the water a
    // polished rail shows the pale pool round it, which a dull grey with a weak sheen stands for.
    const auto steelUnder = scene.addMaterial({.baseColor = {0.60f, 0.64f, 0.65f, 1},
                                               .roughness = 0.32f,
                                               .metallic = 0.25f,
                                               .name = "Polished stainless steel under water",
                                               .wetness = 0.0f,
                                               .puddles = 0.0f,
                                               .snow = 0.0f});
    const auto brushed = scene.addMaterial({.baseColor = {0.72f, 0.71f, 0.69f, 1},
                                            .roughness = 0.42f,
                                            .metallic = 1.0f,
                                            .name = "Brushed stainless steel",
                                            .anisotropy = 0.55f,
                                            .wetness = 0.5f,
                                            .puddles = 0.0f});
    const auto bronze = scene.addMaterial({.baseColor = vec4(kOldBronze, 1),
                                           .roughness = 0.46f,
                                           .metallic = 0.82f,
                                           .name = "Lantern bronze",
                                           .wetness = 0.45f});
    const auto brass = scene.addMaterial({.baseColor = {0.62f, 0.45f, 0.20f, 1},
                                          .roughness = 0.34f,
                                          .metallic = 1.0f,
                                          .name = "Worn brass",
                                          .wetness = 0.5f});
    const auto iron = scene.addMaterial({.baseColor = {0.075f, 0.072f, 0.068f, 1},
                                         .roughness = 0.62f,
                                         .metallic = 0.55f,
                                         .name = "Cast iron",
                                         .wetness = 0.7f});
    const auto dark = scene.addMaterial({.baseColor = {0.018f, 0.017f, 0.016f, 1},
                                         .roughness = 0.5f,
                                         .name = "Wet dark well",
                                         .wetness = 0.0f,
                                         .snow = 0.0f});
    const auto glass = scene.addMaterial({.baseColor = {0.14f, 0.15f, 0.14f, 0.12f},
                                          .roughness = 0.10f,
                                          .blend = BlendMode::AlphaBlend,
                                          .shadows = ShadowMode::None,
                                          .name = "Lantern glass",
                                          .wetness = 0.3f,
                                          .snow = 0.0f});
    g_lanterns = {};
    const auto wax = scene.addMaterial(kWaxLit);
    const auto flame = scene.addMaterial(kFlameLit);
    const auto teakFinish =
        scene.addMaterial({.roughness = 0.85f, .textures = timber, .name = "Props teak", .wetness = 0.6f});
    const auto buoy = scene.addMaterial({.roughness = 0.40f, .name = "Ring buoy plastic", .wetness = 0.4f});
    const auto ropeFinish = scene.addMaterial(
        {.baseColor = {0.80f, 0.76f, 0.66f, 1}, .roughness = 0.86f, .name = "Grab line", .wetness = 0.6f});
    const auto grout = scene.addMaterial(
        {.baseColor = {0.30f, 0.29f, 0.265f, 1}, .roughness = 0.9f, .name = "Tile grout", .wetness = 0.9f});

    // The handrail and the escutcheons at the rails' feet.
    {
        // The rail in two meshes at the water's surface at rest: the steel in the air and under the water.
        MeshData whole, rail, under;
        tube(whole, underWaterCut(handrailPath()), 0.021f, 48);
        splitAt(whole, kWaterRest, rail, under);
        // Darker toward the surface, where the troughs bare it to the air beside the polished steel over it.
        for (auto& v : under.vertices)
            v.color = vec4(vec3(glm::mix(0.4f, 1.0f, glm::smoothstep(0.0f, 0.14f, kWaterRest - v.position.y))), 1);
        auto railId = add(rail, "Entry steps handrail");
        auto underId = add(under, "Entry steps handrail under water");
        if (!railId || !underId) return quench::Error{"court props: the handrail"};
        place(*railId, rail, steel, mat4(1));
        place(*underId, under, steelUnder, mat4(1));
        const MeshData small = escutcheon(0.0215f, 0.058f, 0.032f);
        const MeshData large = escutcheon(0.0255f, 0.080f, 0.046f);
        auto smallId = add(small, "Handrail escutcheon");
        auto largeId = add(large, "Ladder escutcheon");
        if (!smallId || !largeId) return quench::Error{"court props: the escutcheons"};
        place(*smallId, small, steel, glm::translate(mat4(1), {0, 0.0f, -10.7f}));
        place(*smallId, small, steelUnder, glm::translate(mat4(1), {0, -0.952f, -8.97f}));
        for (const PoolLadder& l : kPoolLadders)
            for (float dz : {-0.31f, 0.31f})
                place(*largeId, large, steel, glm::translate(mat4(1), {l.side * 6.24f, 0.003f, l.z + dz}));
    }

    // The skimmer lids, the depth tiles and the no-diving tiles, in the paving's
    // first course behind the grate.
    {
        MeshData lidSteel, lidDark, faceDepth, faceSign, joint;
        skimmerLid(lidSteel, lidDark);
        tile(faceDepth, joint, 0);
        MeshData jointSign;
        tile(faceSign, jointSign, 1);
        const Atlas atlas = paintTiles();
        auto atlasId = scene.addTexture({std::uint32_t(atlas.width), std::uint32_t(atlas.height),
                                         std::as_bytes(std::span(atlas.pixels)), true, true, "Pool deck tiles"});
        if (!atlasId) return quench::Error{atlasId.error()};
        const auto tileFinish = scene.addMaterial(
            {.roughness = 0.10f, .textures = {*atlasId}, .name = "Glazed deck tile", .wetness = 0.4f, .puddles = 0.0f});
        auto lidId = add(lidSteel, "Skimmer lid");
        auto lidDarkId = add(lidDark, "Skimmer lid holes");
        auto depthId = add(faceDepth, "Depth tile");
        auto signId = add(faceSign, "No diving tile");
        auto jointId = add(joint, "Tile joint");
        if (!lidId || !lidDarkId || !depthId || !signId || !jointId) return quench::Error{"court props: the tiles"};
        // A place behind the grate: the water's edge at `edge` (x, z) and the way
        // to the water there.
        const auto behind = [](vec2 edge, vec2 toWater, float yawExtra = 0.0f) {
            const vec2 p = edge - toWater * 0.68f;
            // The tile's +z (its picture's top) toward the water: turned by the angle
            // from +z to toWater.
            const float yaw = std::atan2(toWater.x, toWater.y) + yawExtra;
            return glm::rotate(glm::translate(mat4(1), {p.x, 0.0f, p.y}), yaw, kUp);
        };
        const auto roundEdge = [](float degrees) {
            const float a = glm::radians(degrees);
            return std::pair{kRoundEnd + kPoolHalfWidth * vec2(std::cos(a), std::sin(a)),
                             -vec2(std::cos(a), std::sin(a))};
        };
        for (float z : {-3.0f, 8.4f}) {
            for (float s : {-1.0f, 1.0f}) {
                const mat4 m = behind({s * kPoolHalfWidth, z}, {-s, 0});
                place(*lidId, lidSteel, brushed, m);
                place(*lidDarkId, lidDark, dark, m);
            }
        }
        {
            const mat4 m = behind({4.6f, kPoolNorth}, {0, -1});
            place(*lidId, lidSteel, brushed, m);
            place(*lidDarkId, lidDark, dark, m);
        }
        std::vector<mat4> depths, signs;
        for (float s : {-1.0f, 1.0f})
            for (float z : {-0.9f, 6.0f}) depths.push_back(behind({s * kPoolHalfWidth, z}, {-s, 0}));
        for (float x : {-3.0f, 3.0f}) depths.push_back(behind({x, kPoolNorth}, {0, -1}));
        signs.push_back(behind({0.0f, kPoolNorth}, {0, -1}));
        {
            const auto [edge, in] = roundEdge(-128.0f);
            signs.push_back(behind(edge, in));
        }
        for (const mat4& m : depths) {
            place(*depthId, faceDepth, tileFinish, m);
            place(*jointId, joint, grout, m);
        }
        for (const mat4& m : signs) {
            place(*signId, faceSign, tileFinish, m);
            place(*jointId, joint, grout, m);
        }
    }

    // The deck's services: gullies and cleanouts at the feet of the flights,
    // junction boxes on the festoon's masts.
    {
        MeshData gullyIron, gullyDark, plug, boxes;
        gully(gullyIron, gullyDark);
        cleanout(plug);
        kit::RodStock stock(24);
        // The masts taper from 0.061 m at 0.15 m to 0.040 m at their heads
        // (Festoon.cpp).
        const auto mast = [](float y) { return 0.061f - 0.021f * (y - 0.15f) / (4.38f - 0.26f); };
        const float soil = court::kPlanters[0].soil();
        junctionBox(boxes, stock, {-8.85f, 0, -14.25f}, mast(soil + 0.48f), soil + 0.48f, {0, -1}, soil);
        junctionBox(boxes, stock, {7.62f, 0, -14.45f}, mast(soil + 0.48f), soil + 0.48f, {0, -1}, soil);
        junctionBox(boxes, stock, {9.75f, 0, 13.20f}, mast(0.55f), 0.55f, {0, 1}, 0.0f);
        auto gullyId = add(gullyIron, "Gully grate");
        auto gullyDarkId = add(gullyDark, "Gully throat");
        auto plugId = add(plug, "Brass cleanout");
        auto boxesId = add(boxes, "Festoon junction boxes");
        if (!gullyId || !gullyDarkId || !plugId || !boxesId) return quench::Error{"court props: the services"};
        const auto bay = [](float degrees, float r) {
            const float a = glm::radians(degrees);
            return vec3(kRoundEnd.x + r * std::cos(a), 0.0f, kRoundEnd.y + r * std::sin(a));
        };
        const std::array<mat4, 4> gullies{
            glm::translate(mat4(1), {-14.35f, 0, -12.27f}), glm::translate(mat4(1), {11.75f, 0, -12.27f}),
            glm::translate(mat4(1), {2.75f, 0, 14.27f}),
            glm::rotate(glm::translate(mat4(1), bay(-104.0f, 9.27f)), glm::radians(14.0f), kUp)};
        for (const mat4& m : gullies) {
            place(*gullyId, gullyIron, iron, m);
            place(*gullyDarkId, gullyDark, dark, m);
        }
        for (const vec3 c : {vec3(-11.75f, 0, -12.25f), vec3(-2.75f, 0, 14.25f), bay(-76.0f, 9.27f)})
            place(*plugId, plug, brass, glm::translate(mat4(1), c));
        place(*boxesId, boxes, iron, mat4(1));
    }

    // The lanterns with their candles, each with a small warm light at its flame.
    {
        const LanternMeshes l = lantern();
        auto frameId = add(l.frame, "Lantern frame");
        auto glassId = add(l.glass, "Lantern glass");
        auto waxId = add(l.wax, "Lantern candle");
        auto flameId = add(l.flame, "Lantern flame");
        if (!frameId || !glassId || !waxId || !flameId) return quench::Error{"court props: the lanterns"};
        for (std::size_t i = 0; i < court::kLanterns.size(); ++i) {
            const vec3 foot = court::kLanterns[i];
            const mat4 m = glm::rotate(glm::translate(mat4(1), foot), 0.08f * (hash(int(i), 1, 81) - 0.5f), kUp);
            place(*frameId, l.frame, bronze, m);
            place(*glassId, l.glass, glass, m, false);
            place(*waxId, l.wax, wax, m);
            g_lanterns.flames.push_back(
                scene.addInstance({.mesh = *flameId, .material = flame, .transform = m, .castsShadows = false}));
            triangles += l.flame.indices.size() / 3;
            // The six on the piers light the heads of the flights and the terraces round them: a brighter,
            // longer light, from over the flame (unshadowed, it would scorch the pier's cap from the flame's
            // height), without an image in the court (the frame's lamp images are spent; see the report of the
            // lights at dusk). The four on the deck and the bar's floor light the bay's foot and show in it.
            const bool pier = i < 6;
            const LightDesc lit{.color = {1.0f, 0.52f, 0.20f},
                                .intensity = pier ? 9.0f : 1.6f,
                                .position = foot + vec3(0, court::kLanternFlame + (pier ? 0.20f : 0.0f), 0),
                                .range = pier ? 6.0f : 3.2f,
                                .castsShadows = false,
                                .sourceRadius = 0.007f,
                                .highlightRange = pier ? 0.0f : 6.0f,
                                .highlightRadiance = kFlameGlow};
            g_lanterns.lights.push_back({scene.addLight(lit), lit});
        }
        g_lanterns.wax = wax;
        g_lanterns.lit = true;
    }

    // The pots, two of each size thrown a little differently, and their soil.
    {
        const Painted clay = paintClay(1024, 512);
        auto color = scene.addTexture({1024, 512, std::as_bytes(std::span(clay.color)), true, true, "Terracotta"});
        auto rough =
            scene.addTexture({1024, 512, std::as_bytes(std::span(clay.roughness)), false, true, "Terracotta mr"});
        auto normal =
            scene.addTexture({1024, 512, std::as_bytes(std::span(clay.normal)), false, true, "Terracotta normal"});
        if (!color || !rough || !normal) return quench::Error{"court props: the clay's maps"};
        const auto terracotta = scene.addMaterial({.roughness = 1.0f,
                                                   .textures = {*color, *rough, *normal},
                                                   .name = "Terracotta",
                                                   .wetness = 1.0f,
                                                   .puddles = 0.0f});
        auto mulch = loadFinish(scene, "mulch");
        if (!mulch) return quench::Error{mulch.error()};
        const auto soilFinish = scene.addMaterial({.baseColor = {0.62f, 0.55f, 0.48f, 1},
                                                   .roughness = 0.95f,
                                                   .textures = *mulch,
                                                   .name = "Potting soil",
                                                   .wetness = 0.9f});
        std::array<std::array<std::pair<MeshId, std::size_t>, 2>, 3> clayIds{}, soilIds{};
        for (std::size_t size = 0; size < 3; ++size) {
            for (int variant = 0; variant < 2; ++variant) {
                const PotShape shape = pot(court::kPotForms[size], size == 0, int(size) * 7 + variant * 3 + 1);
                auto c = add(shape.clay, "Terracotta pot");
                auto s = add(shape.soil, "Pot soil");
                if (!c || !s) return quench::Error{"court props: the pots"};
                clayIds[size][std::size_t(variant)] = {*c, shape.clay.indices.size() / 3};
                soilIds[size][std::size_t(variant)] = {*s, shape.soil.indices.size() / 3};
            }
        }
        int index = 0;
        for (const court::Pot& p : court::kPots) {
            const auto size = static_cast<std::size_t>(p.size);
            const std::size_t variant = std::size_t(hash(index, 1, 91) * 2.0f) % 2;
            const mat4 m = glm::rotate(glm::translate(mat4(1), p.base), 2 * kPi * hash(index, 2, 91), kUp);
            const auto [clayId, clayTris] = clayIds[size][variant];
            const auto [soilId, soilTris] = soilIds[size][variant];
            // Each pot fired a little differently: from a browner red to a paler, more orange one.
            const float warm = hash(index, 3, 91), light = hash(index, 4, 91);
            const vec3 fired =
                vec3(1.0f + 0.10f * (warm - 0.5f), 1.0f, 1.0f - 0.12f * (warm - 0.5f)) * (0.90f + 0.18f * light);
            scene.addInstance({.mesh = clayId, .material = terracotta, .transform = m, .color = vec4(fired, 1)});
            scene.addInstance({.mesh = soilId, .material = soilFinish, .transform = m});
            triangles += clayTris + soilTris;
            ++index;
        }
    }

    // The lifebuoy on its post on the north deck, before planter NFW, facing the
    // pool.
    {
        MeshData shell, rope, teak, hook;
        lifebuoy(shell, rope);
        constexpr vec3 foot{-6.6f, court::kDeck, 14.22f};
        constexpr float postHalf = 0.045f, postTop = 1.72f;
        put(teak, kit::beam(foot, foot + vec3(0, postTop, 0), 2 * postHalf, 2 * postHalf),
            kit::spanFrame(foot, foot + vec3(0, postTop, 0)), kTeak * 0.92f);
        // A cap with a shallow pyramid over the post's end.
        put(teak, kit::beam(foot + vec3(0, postTop, 0), foot + vec3(0, postTop + 0.018f, 0), 0.11f, 0.11f),
            kit::spanFrame(foot + vec3(0, postTop, 0), foot + vec3(0, postTop + 0.018f, 0)), kTeak * 0.85f);
        // Its foot plate on the paving and the hook the buoy hangs on, bronze.
        kit::RodStock stock(32);
        kit::box(hook, foot + vec3(-0.075f, 0, -0.075f), foot + vec3(0.075f, 0.008f, 0.075f));
        for (float sx : {-0.055f, 0.055f})
            for (float sz : {-0.055f, 0.055f})
                kit::rod(hook, stock, mat4(1), foot + vec3(sx, 0.006f, sz), foot + vec3(sx, 0.014f, sz), 0.007f,
                         vec3(1));
        const float hookY = 1.42f;
        std::vector<vec3> arm{foot + vec3(0, hookY, -postHalf + 0.004f), foot + vec3(0, hookY, -postHalf - 0.06f),
                              foot + vec3(0, hookY, -postHalf - 0.13f)};
        for (int i = 1; i <= 10; ++i) {
            const float a = 0.5f * kPi * float(i) / 10.0f;
            arm.push_back(foot + vec3(0, hookY + 0.03f * (1 - std::cos(a)), -postHalf - 0.13f - 0.03f * std::sin(a)));
        }
        tube(hook, arm, 0.0075f, 16);
        kit::box(hook, foot + vec3(-0.03f, hookY - 0.045f, -postHalf - 0.006f),
                 foot + vec3(0.03f, hookY + 0.045f, -postHalf));
        // The buoy hangs on the hook by the inside of its top, its face to the
        // pool.
        const vec3 centre = foot + vec3(0, hookY + 0.008f - (kBuoyRing - kBuoyTube), -postHalf - 0.13f + 0.0f);
        const mat4 hang = glm::rotate(glm::translate(mat4(1), centre), 0.035f, vec3(0, 0, 1));
        MeshData shellWorld, ropeWorld;
        put(shellWorld, shell, hang);
        put(ropeWorld, rope, hang);
        // The shower, its duckboard and drain, against planter TE's deck face.
        MeshData showerSteel, showerDark;
        shower(showerSteel, teak, showerDark, {17.6f, court::kDeck, -12.42f});
        // The towel shelf in the bar's pavilion, under its roof, against the timber screen at its east side, and
        // its towels: dry in a squall, by the way from the pool to the bar.
        std::vector<std::pair<int, mat4>> towels;
        towelShelf(teak, towels, kShelfFoot);
        auto shellId = add(shellWorld, "Lifebuoy");
        auto ropeId = add(ropeWorld, "Lifebuoy grab line");
        auto teakId = add(teak, "Props teak");
        auto hookId = add(hook, "Lifebuoy post fittings");
        auto showerId = add(showerSteel, "Outdoor shower");
        auto showerDarkId = add(showerDark, "Shower drain and nozzles");
        if (!shellId || !ropeId || !teakId || !hookId || !showerId || !showerDarkId)
            return quench::Error{"court props: the lifebuoy, the shower and the shelf"};
        place(*shellId, shellWorld, buoy, mat4(1));
        place(*ropeId, ropeWorld, ropeFinish, mat4(1));
        place(*teakId, teak, teakFinish, mat4(1));
        place(*hookId, hook, bronze, mat4(1));
        place(*showerId, showerSteel, steel, mat4(1));
        place(*showerDarkId, showerDark, dark, mat4(1));
        // The towels: white with a sea-glass stripe, sand with a white one.
        auto linen = loadFinish(scene, "linen");
        if (!linen) return quench::Error{linen.error()};
        const auto terry =
            scene.addMaterial({.roughness = 0.96f, .textures = *linen, .name = "Terry towels", .wetness = 0.5f});
        const vec3 white(0.86f, 0.85f, 0.81f), sand(0.62f, 0.53f, 0.40f), seaGlass(0.20f, 0.36f, 0.35f);
        std::array<std::pair<MeshId, std::size_t>, kTowelKinds> kinds{};
        for (int k = 0; k < kTowelKinds; ++k) {
            const TowelKind& kind = kTowels[std::size_t(k)];
            const bool whiteOne = k < kWhiteTowels;
            const MeshData t = towel({kind.width, kind.thick, 0.30f}, k * 13 + 5, whiteOne ? white : sand,
                                     whiteOne ? seaGlass : white, kind.stripeAt);
            auto id = add(t, "Folded towel");
            if (!id) return quench::Error{id.error()};
            kinds[std::size_t(k)] = {*id, t.indices.size() / 3};
        }
        int towelIndex = 0;
        for (const auto& [variant, m] : towels) {
            // Washed a different number of times: a little brighter or duller each.
            const float wash = 0.95f + 0.08f * hash(towelIndex++, 6, 73);
            scene.addInstance({.mesh = kinds[std::size_t(variant)].first,
                               .material = terry,
                               .transform = m,
                               .color = vec4(vec3(wash), 1)});
            triangles += kinds[std::size_t(variant)].second;
        }
    }
    quench::log::info("squall", "Court props: {} triangles drawn, {} lantern lights", triangles,
                      court::kLanterns.size());
    return {};
}

void propsSolids(std::vector<court::Solid>& solids) {
    using court::Solid;
    // The handrail where a float can reach it: its post on the third tread and
    // its slope over the steps.
    solids.push_back(court::post(Solid::Kind::Fitting, {0, -0.96f, -8.97f}, 0.025f, 0.95f, 0.2f));
    for (int i = 0; i < 4; ++i) {
        const float z0 = -10.1f + 0.28f * float(i), z1 = z0 + 0.28f;
        const float y = 0.80f - 0.675f * (0.5f * (z0 + z1) + 10.1f);
        solids.push_back(court::box(Solid::Kind::Fitting, {-0.025f, y - 0.10f, z0}, {0.025f, y + 0.04f, z1}, 0.2f));
    }
    // The lanterns on the deck and the bar's floor, and on the piers.
    for (const vec3& foot : court::kLanterns) {
        const float h = kLanternHalf;
        solids.push_back(court::box(Solid::Kind::Fitting, foot - vec3(h, 0, h), foot + vec3(h, 0.45f, h)));
    }
    for (const court::Pot& p : court::kPots)
        solids.push_back(court::post(Solid::Kind::Fitting, p.base, p.form().rim, p.form().height));
    // The lifebuoy's post and the buoy, the shower's post and duckboard, the
    // towel shelf.
    solids.push_back(court::box(Solid::Kind::Fitting, {-6.65f, 0, 14.17f}, {-6.55f, 1.74f, 14.27f}));
    solids.push_back(court::box(Solid::Kind::Fitting, {-7.0f, 0.86f, 13.95f}, {-6.2f, 1.66f, 14.14f}));
    solids.push_back(court::post(Solid::Kind::Fitting, {17.6f, 0, -12.43f}, 0.025f, 2.2f, 0.2f));
    solids.push_back(court::box(Solid::Kind::Fitting, {17.2f, 0, -12.38f}, {18.0f, 0.047f, -11.57f}));
    solids.push_back(
        court::box(Solid::Kind::Fitting, kShelfFoot - vec3(0.21f, 0, 0.6f), kShelfFoot + vec3(0.21f, 1.02f, 0.6f)));
}

} // namespace squall
