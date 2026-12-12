#include "Architecture.h"
#include "BarFit.h"
#include "Court.h"
#include "Finish.h"
#include "MeshKit.h"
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
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace squall {
namespace {

using namespace quench;
using namespace quench::render;
using glm::vec2;
using glm::vec3;
using glm::vec4;

// The generic mesh helpers are MeshKit.h's.
using kit::box;
using kit::Corner;
using kit::corners;
using kit::Disc;
using kit::facingQuad;
using kit::floorPolygon;
using kit::floorQuad;
using kit::grain;
using kit::insideDisc;
using kit::kPi;
using kit::lathePoints;
using kit::noise;
using kit::outsideDisc;
using kit::pipe;
using kit::quad;
using kit::tangentFrame;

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
    Masonry,  // the white render of the planters' walls, the retaining walls and the court's risers
    Count
};
constexpr auto kCount = static_cast<std::size_t>(Finish::Count);
struct Fabric {
    std::array<MeshData, kCount> meshes;
    MeshData& operator[](Finish f) { return meshes[static_cast<std::size_t>(f)]; }
};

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
                          tangentFrame(normal, alongU, vec3(0, -1, 0))};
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
                              tangentFrame(up, onward(bearing), radial(bearing))};
            };
            corners(nose, {band(inner, a), band(inner + tile, a), band(inner + tile, b), band(inner, b)});
            // The riser: the row of tiles under the nose, then render down to the next tread.
            const auto riser = [&](float angle, float y, bool tiled) {
                const vec3 normal = -radial(angle);
                const vec2 uv =
                    tiled ? vec2(u(angle), row + (top - y) / tile * row) : vec2(-angle * inner * 0.68f, -y * 0.68f);
                return Corner{at(inner, angle, y), normal, uv, tangentFrame(normal, onward(angle), down)};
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
                              tangentFrame(up, vec3(1, 0, 0), vec3(0, 0, -1))};
            };
            corners(nose, {cap(at(inner, endAngle, top)), cap(at(outer, endAngle, top)),
                           cap(cut(outer, endAngle, next)), cap(cut(inner, endAngle, next))});
            const vec3 normal(0, 0, 1);
            const auto end = [&](float x, float y, bool tiled) {
                const vec2 uv = tiled ? vec2(x / (tile / row), row + (top - y) / tile * row) : vec2(x, -y) * 0.68f;
                return Corner{vec3(centre.x + x, y, centre.y), normal, uv, tangentFrame(normal, vec3(1, 0, 0), down)};
            };
            const float x0 = side * inner, x1 = side * outer;
            corners(nose,
                    {end(x0, top - tile, true), end(x1, top - tile, true), end(x1, top, true), end(x0, top, true)});
            corners(render, {end(x0, -2.0f, false), end(x1, -2.0f, false), end(x1, top - tile, false),
                             end(x0, top - tile, false)});
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The court's levels and what stands on them. Court.h has the plan: the levels and the outline, the flights of
// steps, the planters and the piers. Built here: the paving of each level with its courses of darker stone, the
// planters' walls with their copings and soil, the steps, the piers and the pergola.

constexpr float kNone = -100.0f;      // no open floor at a place
constexpr float kCourse = 0.375f;     // the depth of a course of the paving's bands
constexpr float kDrain = 0.022f;      // a slot drain: two steel edges with the slot between them
constexpr float kGardenFoot = -2.26f; // where the retaining walls stand, just under the garden's soil
constexpr float kNose = 0.02f;        // how far a tread's nosing stands out over its riser
constexpr float kSlab = 0.04f;        // the thickness of a tread's slab
// The threshold course around the pavilion's floor: kThreshold deep in front and kThresholdSide at its sides, with
// a slot drain outside.
constexpr float kThreshold = 0.30f, kThresholdSide = 0.328f;

struct Rect {
    vec2 lo, hi;
    bool holds(vec2 p) const { return p.x > lo.x && p.x < hi.x && p.y > lo.y && p.y < hi.y; }
};

// The line a wall, a coping, a step or a course of paving follows, seen from above: a straight run from a to b, or
// an arc about a centre from one angle to another (rad, from +x toward +z). What is built along it has a side: the
// inside of a planter, the upper level of a flight. That side is on the line's left, and left of (dx, dz) is
// (-dz, dx); an arc walked toward rising angles has its centre on the left.
struct Span {
    vec2 a{}, b{};
    vec2 centre{};
    float radius = 0.0f, from = 0.0f, to = 0.0f;

    float length() const { return radius > 0.0f ? radius * std::abs(to - from) : glm::distance(a, b); }
    float angle(float s) const { return from + (to > from ? s : -s) / radius; }
    vec2 at(float s) const {
        if (radius == 0.0f) return a + glm::normalize(b - a) * s;
        const float u = angle(s);
        return centre + radius * vec2(std::cos(u), std::sin(u));
    }
    vec2 dir(float s) const {
        if (radius == 0.0f) return glm::normalize(b - a);
        const float u = angle(s);
        return (to > from ? 1.0f : -1.0f) * vec2(-std::sin(u), std::cos(u));
    }
    vec2 left(float s) const {
        const vec2 d = dir(s);
        return {-d.y, d.x};
    }
};
Span line(vec2 a, vec2 b) { return {.a = a, .b = b}; }
Span arc(vec2 centre, float radius, float from, float to) {
    return {.centre = centre, .radius = radius, .from = from, .to = to};
}

// A place along a span where a profile is set up: its origin on the line, the way the profile's d goes (longer than
// a unit at a mitre), the unit direction its faces look by, and the way along. A joint draws the profile back into
// the stone and darkens it.
struct Station {
    float s = 0.0f;
    vec3 origin{}, across{}, facing{}, along{};
    float recess = 0.0f, shade = 1.0f;
    float skew = 0.0f; // at a corner: how far along the span a metre across it lies
};
Station stationAt(const Span& span, float s, float y) {
    const vec2 p = span.at(s), n = span.left(s), d = span.dir(s);
    return {s, {p.x, y, p.y}, {n.x, 0, n.y}, {n.x, 0, n.y}, {d.x, 0, d.y}};
}
// At a corner where the span meets one whose left is `other`: the profile lies in the corner's bisecting plane.
Station cornerStation(const Span& span, float s, float y, vec2 other) {
    Station st = stationAt(span, s, y);
    const vec2 n = span.left(s);
    const vec2 across = (n + other) / (1.0f + glm::dot(n, other));
    st.across = {across.x, 0, across.y};
    st.skew = glm::dot(across, span.dir(s));
    return st;
}

// How a stone lies in a scan: where its start is, and how much of the scan a metre along it and a metre across it
// take (negative: mirrored). Turned, the scan's v runs along the stone.
struct Lay {
    vec2 origin{};
    vec2 perMetre{1.0f};
    bool turned = false;
};

vec3 keep(vec3 p) { return p; }

// Sweeps a profile from station to station. The profile holds (d, h) points, d toward the span's left and h up from
// the stations' height, with the stone's outside on the LEFT of the way along them: up the outer side, over the top
// toward the inside, down the inner side. Faces that turn by less than 40 degrees share a normal at their edge. u
// runs along the span from `start`, v across over the profile's length (Lay). `fix` moves each point to where it
// ends (a flight's steps end at the planters' faces).
template <class Fix>
void sweep(MeshData& m, std::span<const vec2> profile, std::span<const Station> stations, float start, const Lay& lay,
           vec3 tint, Fix fix) {
    const std::size_t n = profile.size();
    std::vector<vec2> facing(n - 1);
    std::vector<float> girth(n, 0.0f);
    for (std::size_t k = 0; k + 1 < n; ++k) {
        const vec2 t = glm::normalize(profile[k + 1] - profile[k]);
        facing[k] = {-t.y, t.x};
        girth[k + 1] = girth[k] + glm::distance(profile[k], profile[k + 1]);
    }
    const auto normalAt = [&](std::size_t point, std::size_t face) {
        const std::size_t other = point == face ? (face == 0 ? face : face - 1) : std::min(face + 1, n - 2);
        return glm::dot(facing[face], facing[other]) > 0.766f ? glm::normalize(facing[face] + facing[other])
                                                              : facing[face];
    };
    const vec3 up(0, 1, 0);
    for (std::size_t i = 0; i + 1 < stations.size(); ++i) {
        for (std::size_t k = 0; k + 1 < n; ++k) {
            const vec2 run = glm::normalize(profile[k + 1] - profile[k]);
            const auto corner = [&](const Station& st, std::size_t point) {
                const vec2 nf = normalAt(point, k);
                const vec3 normal = glm::normalize(st.facing * nf.x + up * nf.y);
                const vec3 position =
                    fix(st.origin + st.across * profile[point].x + up * profile[point].y - normal * st.recess);
                const vec3 over = glm::normalize(st.facing * run.x + up * run.y); // across the stone, on its surface
                const float along = st.s + st.skew * profile[point].x - start, across = girth[point];
                const vec2 at(lay.perMetre.x * (lay.turned ? across : along),
                              lay.perMetre.y * (lay.turned ? along : across));
                const vec3 alongU = (lay.turned ? over : st.along) * (lay.perMetre.x < 0 ? -1.0f : 1.0f);
                const vec3 alongV = (lay.turned ? st.along : over) * (lay.perMetre.y < 0 ? -1.0f : 1.0f);
                return Corner{position, normal, lay.origin + at, tangentFrame(normal, alongU, alongV)};
            };
            const auto first = m.vertices.size();
            corners(m,
                    {corner(stations[i], k), corner(stations[i + 1], k), corner(stations[i + 1], k + 1),
                     corner(stations[i], k + 1)},
                    tint);
            for (std::size_t c = 0; c < 4; ++c) {
                const float shade = c == 0 || c == 3 ? stations[i].shade : stations[i + 1].shade;
                m.vertices[first + c].color *= vec4(vec3(shade), 1);
            }
        }
    }
}

// How a run of stones ends: flat (against a wall or a pier), in a groove between two stones, at a mitre (a cut
// corner: a dark line) or at an arris (a corner of one block).
enum class Joint { Flat, Groove, Mitre, Arris };
struct End {
    Joint joint = Joint::Flat;
    vec2 other{}; // a mitre or an arris: the left of the span that meets this one at the corner
};

// Stones of one profile along a span from `from` to `to` (m along it), none longer than `longest`, with a fine
// groove between two. layOf(i, length) gives each stone's place in the scan and its tint. An arc is faceted every
// 10 cm.
template <class LayOf, class Fix>
void stones(MeshData& m, std::span<const vec2> profile, const Span& span, float y, float from, float to, End start,
            End end, float longest, LayOf layOf, Fix fix) {
    constexpr float groove = 0.002f;
    const int count = std::max(1, int(std::ceil((to - from) / longest - 0.02f)));
    float nearest = 0.0f, farthest = 0.0f; // the profile's reach across the span's line
    for (vec2 p : profile) {
        nearest = std::min(nearest, p.x);
        farthest = std::max(farthest, p.x);
    }
    // On an arc a point across the line is farther along it than its way along the line says.
    const float bend =
        span.radius > 0.0f ? span.radius / std::max(span.radius - std::max(farthest, -nearest), 0.1f) : 1.0f;
    std::vector<Station> stations;
    for (int i = 0; i < count; ++i) {
        const float a = glm::mix(from, to, float(i) / count), b = glm::mix(from, to, float(i + 1) / count);
        const End head = i == 0 ? start : End{Joint::Groove, {}}, tail = i + 1 == count ? end : End{Joint::Groove, {}};
        const auto ended = [&](float s, const End& e) {
            Station st = e.joint == Joint::Mitre || e.joint == Joint::Arris ? cornerStation(span, s, y, e.other)
                                                                            : stationAt(span, s, y);
            if (e.joint == Joint::Groove || e.joint == Joint::Mitre) {
                st.recess = 0.0025f;
                st.shade = 0.62f;
            }
            return st;
        };
        // A mitre's cut carries the profile's points along the span, forward on one side of its line and back on
        // the other: the first plain station stands clear of all of them, so that the stone does not fold over
        // itself at the corner. `way` is 1 at a stone's head and -1 at its tail.
        const auto clear = [&](float s, const End& e, float way) {
            const vec2 n = span.left(s);
            const float skew = glm::dot((n + e.other) / (1.0f + glm::dot(n, e.other)), span.dir(s)) * way;
            return std::max(skew * nearest, skew * farthest) * bend + 0.001f;
        };
        float a1 = a, b1 = b;
        if (head.joint == Joint::Groove) a1 = a + groove;
        if (head.joint == Joint::Mitre) a1 = a + groove + clear(a, head, 1.0f);
        if (tail.joint == Joint::Groove) b1 = b - groove;
        if (tail.joint == Joint::Mitre) b1 = b - groove - clear(b, tail, -1.0f);
        if (a1 > b1) a1 = b1 = 0.5f * (a + b);
        stations.clear();
        stations.push_back(ended(a, head));
        if (head.joint == Joint::Mitre) stations.push_back(cornerStation(span, a + groove, y, head.other));
        if (head.joint != Joint::Flat && head.joint != Joint::Arris) stations.push_back(stationAt(span, a1, y));
        const int facets = span.radius > 0.0f ? std::max(1, int(std::ceil((b1 - a1) / 0.1f))) : 1;
        for (int k = 1; k < facets; ++k) stations.push_back(stationAt(span, glm::mix(a1, b1, float(k) / facets), y));
        if (tail.joint != Joint::Flat && tail.joint != Joint::Arris) stations.push_back(stationAt(span, b1, y));
        if (tail.joint == Joint::Mitre) stations.push_back(cornerStation(span, b - groove, y, tail.other));
        stations.push_back(ended(b, tail));
        const auto [lay, tint] = layOf(i, b - a);
        sweep(m, profile, stations, a, lay, tint, fix);
    }
}

float girthOf(std::span<const vec2> profile) {
    float girth = 0;
    for (std::size_t k = 0; k + 1 < profile.size(); ++k) girth += glm::distance(profile[k], profile[k + 1]);
    return girth;
}

// The cut end of a stone of a convex profile at a place along a span, which looks along the span (`ahead`) or back:
// seen where the stone stands out beyond what it ends against (a coping's nose beside a pier).
void stoneEnd(MeshData& m, std::span<const vec2> profile, const Span& span, float y, float s, bool ahead,
              const Lay& lay, vec3 tint) {
    const Station st = stationAt(span, s, y);
    const vec3 up(0, 1, 0), normal = ahead ? st.along : -st.along;
    const auto corner = [&](std::size_t k) {
        const vec3 p = st.origin + st.across * profile[k].x + up * profile[k].y;
        return Corner{p, normal, lay.origin + glm::abs(lay.perMetre) * (profile[k] - profile[0]),
                      tangentFrame(normal, st.across, up)};
    };
    const std::size_t n = profile.size();
    for (std::size_t k = 0; k + 2 < n - k; ++k) {
        // The last of an odd profile is a triangle.
        const std::size_t third = k + 1 == n - 2 - k ? n - 1 - k : n - 2 - k;
        corners(m, {corner(k), corner(k + 1), corner(third), corner(n - 1 - k)}, tint);
    }
}

// The splayed stop of a coping's nose at a pier: where the nose stands out beyond the pier's face (which stands
// `proud` beyond the wall's), it is cut back at 45 degrees from the pier's corner instead of ending as a butt cut
// beside the pier. This is the cut's face at a place along a span; `ahead` as stoneEnd's.
void noseStop(MeshData& m, std::span<const vec2> profile, const Span& span, float y, float s, bool ahead, float proud,
              const Lay& lay, vec3 tint) {
    // The part of the profile's section outside the pier's face.
    std::vector<vec2> section;
    const std::size_t n = profile.size();
    for (std::size_t k = 0; k < n; ++k) {
        const vec2 p = profile[k], q = profile[(k + 1) % n];
        const bool in = p.x < -proud, next = q.x < -proud;
        if (in) section.push_back(p);
        if (in != next) section.push_back(glm::mix(p, q, (-proud - p.x) / (q.x - p.x)));
    }
    if (section.size() < 3) return;
    const Station st = stationAt(span, s, y);
    const vec3 up(0, 1, 0), back = ahead ? -st.along : st.along;
    const vec3 normal = glm::normalize(-back - st.across);
    const vec4 tangent = tangentFrame(normal, glm::normalize(st.across - back), up);
    const auto first = static_cast<std::uint32_t>(m.vertices.size());
    for (vec2 p : section) {
        m.vertices.push_back({st.origin + st.across * p.x + up * p.y + back * (-p.x - proud), normal,
                              lay.origin + glm::abs(lay.perMetre) * (p - profile[0]), vec4(tint, 1), tangent});
    }
    const vec3 facing = glm::cross(m.vertices[first + 1].position - m.vertices[first].position,
                                   m.vertices[first + 2].position - m.vertices[first].position);
    const bool flip = glm::dot(facing, normal) < 0;
    for (std::uint32_t k = 1; k + 1 < section.size(); ++k) {
        if (flip)
            m.indices.insert(m.indices.end(), {first, first + k + 1, first + k});
        else
            m.indices.insert(m.indices.end(), {first, first + k, first + k + 1});
    }
}

// Where a stone of the limestone lies in its scan (1.5 m; four courses of stones): inside one scanned stone, so
// that the scan's own joints do not cross it, at the scale of the pool's coping.
Lay stoneLay(int seed, int i, float length, float girth) {
    struct Block {
        vec2 lo, size;
    };
    constexpr std::array blocks{Block{{0.075f, 0.225f}, {0.37f, 0.20f}}, Block{{0.325f, 0.465f}, {0.25f, 0.20f}},
                                Block{{0.61f, 0.465f}, {0.285f, 0.20f}}, Block{{0.715f, 0.225f}, {0.32f, 0.20f}}};
    const Block& block = blocks[std::min(std::size_t(grain(i, seed) * 4.0f), blocks.size() - 1)];
    const vec2 perMetre(0.237f, 0.35f);
    const vec2 slack = glm::max(block.size - perMetre * vec2(length, girth), vec2(0));
    return {block.lo + slack * vec2(grain(i, seed + 1), grain(i, seed + 2)), perMetre, false};
}
// The lay and the tint of each stone of a run of limestone.
auto limestone(int seed, float girth, float lightest = 1.0f) {
    return [=](int i, float length) {
        return std::pair{stoneLay(seed, i, length, girth), vec3(lightest * (0.86f + 0.14f * grain(i, seed + 3)))};
    };
}

// A limestone coping, court::kCopingWidth wide and court::kCoping thick, on a wall court::kPlanterWall thick whose
// outer face is the span's line: a rounded nose over the outer face, a top that falls a little toward the planting
// and a smaller round over the inner face. h is from the coping's top.
constexpr std::array kCopingProfile{vec2(0.004f, -0.060f),  vec2(-0.022f, -0.060f), vec2(-0.031f, -0.056f),
                                    vec2(-0.038f, -0.047f), vec2(-0.040f, -0.034f), vec2(-0.038f, -0.020f),
                                    vec2(-0.032f, -0.009f), vec2(-0.021f, -0.002f), vec2(-0.008f, 0.0f),
                                    vec2(-0.001f, 0.0f),    vec2(0.232f, -0.003f),  vec2(0.239f, -0.0032f),
                                    vec2(0.251f, -0.007f),  vec2(0.258f, -0.016f),  vec2(0.260f, -0.028f),
                                    vec2(0.260f, -0.060f),  vec2(0.216f, -0.060f)};

// A face of a rendered wall between two places, from its foot up to `cap`, the underside of what lies on it (a
// coping, a tread's slab). u runs along the wall (m) and v is the depth under the cap (m), which the stone shader
// reads for the runs that drip from under it. A face lower than half a metre counts as deeper under its cap than
// it is, by up to 0.3 m for one of a quarter of a metre or less, which is deeper than any run reaches: a hand's
// height of wall has no runs (close together on so low a face they read as a barcode). Darker toward the foot,
// where it stays damp.
void wallFace(MeshData& m, vec2 p, vec2 q, vec2 np, vec2 nq, float foot, float cap, float up, float uq) {
    if (cap - foot < 1e-4f || glm::distance(p, q) < 1e-5f) return;
    const bool tall = cap - foot > 0.7f;
    const float deeper = 0.3f * (1.0f - glm::smoothstep(0.25f, 0.5f, cap - foot));
    const std::array<float, 3> rows{foot, tall ? foot + 0.4f : cap, cap};
    const vec3 along = glm::normalize(vec3(q.x - p.x, 0, q.y - p.y)) * (uq < up ? -1.0f : 1.0f);
    for (int r = 0; r < (tall ? 2 : 1); ++r) {
        const auto corner = [&](vec2 at, vec2 n, float u, float y) {
            const vec3 normal(n.x, 0, n.y);
            return Corner{{at.x, y, at.y}, normal, {u, cap - y + deeper}, tangentFrame(normal, along, vec3(0, -1, 0))};
        };
        const auto first = m.vertices.size();
        corners(m, {corner(p, np, up, rows[r]), corner(q, nq, uq, rows[r]), corner(q, nq, uq, rows[r + 1]),
                    corner(p, np, up, rows[r + 1])});
        for (std::size_t c = first; c < m.vertices.size(); ++c) {
            auto& v = m.vertices[c];
            const float nearFoot = 1.0f - glm::smoothstep(0.0f, 0.4f, v.position.y - foot);
            const float stain = noise(glm::fract(vec2(v.uv.x * 0.063f, 0.37f)), 41, 3);
            v.color = vec4(vec3(1.0f - (0.06f + 0.10f * stain) * nearFoot), 1);
        }
    }
}

// A box along a span from s0 to s1: across it from d0 to d1, from `low` to `high`. An arc is faceted.
template <class Fix>
void spanBox(MeshData& m, const Span& span, float s0, float s1, float d0, float d1, float low, float high, vec3 tint,
             Fix fix) {
    const int n = span.radius > 0.0f ? std::max(1, int(std::ceil((s1 - s0) / 0.1f))) : 1;
    for (int k = 0; k < n; ++k) {
        const float s = glm::mix(s0, s1, float(k) / n), t = glm::mix(s0, s1, float(k + 1) / n);
        const auto at = [&](float u, float d, float y) {
            const vec2 p = span.at(u) + d * span.left(u);
            return fix(vec3(p.x, y, p.y));
        };
        const vec2 l = span.left(0.5f * (s + t));
        const vec3 side(l.x, 0, l.y);
        facingQuad(m, at(s, d0, high), at(t, d0, high), at(t, d1, high), at(s, d1, high), {0, 1, 0}, tint);
        facingQuad(m, at(s, d0, low), at(t, d0, low), at(t, d0, high), at(s, d0, high), -side, tint);
        facingQuad(m, at(s, d1, low), at(t, d1, low), at(t, d1, high), at(s, d1, high), side, tint);
    }
}

// A slot drain along a span, on its right: two steel edges flush with the floor at `level` and the dark slot
// between them. The slot has no floor to see: its two sides fall steeply to a line, so that no flat bottom fills
// with rain and mirrors the sky.
template <class Fix>
void slotDrain(Fabric& f, const Span& span, float level, Fix fix) {
    const float length = span.length();
    const vec3 steel(0.5f), dark(0.05f);
    spanBox(f[Finish::Steel], span, 0, length, -kDrain, -kDrain + 0.004f, level - 0.03f, level + 0.0006f, steel, fix);
    spanBox(f[Finish::Steel], span, 0, length, -0.004f, 0.0f, level - 0.03f, level + 0.0006f, steel, fix);
    const int n = span.radius > 0.0f ? std::max(1, int(std::ceil(length / 0.1f))) : 1;
    const float outer = -kDrain + 0.004f, inner = -0.004f, middle = 0.5f * (outer + inner);
    for (int k = 0; k < n; ++k) {
        const float s = length * float(k) / n, t = length * float(k + 1) / n;
        const auto at = [&](float u, float d, float y) {
            const vec2 p = span.at(u) + d * span.left(u);
            return fix(vec3(p.x, y, p.y));
        };
        const vec2 l = span.left(0.5f * (s + t));
        const vec3 side(l.x, 0, l.y);
        const float top = level - 0.004f, bottom = level - 0.03f;
        facingQuad(f[Finish::Joint], at(s, outer, top), at(t, outer, top), at(t, middle, bottom), at(s, middle, bottom),
                   side, dark);
        facingQuad(f[Finish::Joint], at(s, inner, top), at(t, inner, top), at(t, middle, bottom), at(s, middle, bottom),
                   -side, dark);
    }
}

// The paving's own tone: a slow change in the stone marks the low, damp parts of the court.
vec3 dampTone(vec2 p) {
    const vec2 uv = glm::fract(p * 0.019f + vec2(0.27f, 0.61f));
    const float depression = 0.65f * noise(uv, 9, 13) + 0.35f * noise(uv, 27, 17);
    const float damp = glm::smoothstep(0.34f, 0.71f, depression);
    return (1.0f - 0.26f * damp) * vec3(1.0f - 0.034f * damp, 1.0f, 1.0f + 0.012f * damp);
}

float area(std::span<const vec2> polygon) {
    float sum = 0;
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const vec2 p = polygon[i], q = polygon[(i + 1) % polygon.size()];
        sum += p.x * q.y - p.y * q.x;
    }
    return 0.5f * std::abs(sum);
}

// A floor at height y over the outline of a strip, which runs along one edge and back along the other with as many
// points on each; mapped as floorPolygon maps it. For a stone between two arcs: the ears that floorPolygon clips
// lie along the outer arc, three corners of one distance across the stone, and a scan mapped across the stone is
// drawn out over them (some centimetres of streaks along the edge of a ring of 2 m).
void floorStrip(MeshData& m, std::span<const vec2> outline, float y) {
    const auto first = static_cast<std::uint32_t>(m.vertices.size());
    const auto count = static_cast<std::uint32_t>(outline.size());
    for (vec2 p : outline)
        m.vertices.push_back({vec3(p.x, y, p.y), vec3(0, 1, 0), p * 0.68f, vec4(1), vec4(1, 0, 0, 1)});
    const auto upward = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        const vec2 e = outline[b] - outline[a], g = outline[c] - outline[a];
        if (e.y * g.x - e.x * g.y < 0.0f) std::swap(b, c);
        m.indices.insert(m.indices.end(), {first + a, first + b, first + c});
    };
    for (std::uint32_t k = 0; k + 1 < count / 2; ++k) {
        upward(k, k + 1, count - 2 - k);
        upward(k, count - 2 - k, count - 1 - k);
    }
}

// A course of the paving's bands along a span, across it from d0 to d1 on the floor at `level`: stones up to 0.8 m
// long with open joints over the mortar, each cut from the inside of one scanned stone with the scan turned by 90
// degrees against the field's, a little darker and warmer than the field. `fix` moves each point of a stone's
// outline to where it ends (x, z); with `cut`, the stones end at a disc.
template <class Fix>
void bandCourse(Fabric& f, const Span& span, float d0, float d1, float level, int seed, Fix fix,
                const Disc* cut = nullptr) {
    constexpr float joint = 0.003f, perMetre = 0.35f;
    const float length = span.length();
    // On an arc the stones are measured along the course's middle.
    const float toLeft = span.to > span.from ? -1.0f : 1.0f; // an arc's left is toward its centre or away from it
    const float middle = span.radius > 0.0f ? span.radius + toLeft * 0.5f * (d0 + d1) : 1.0f;
    const float scale = span.radius > 0.0f ? middle / span.radius : 1.0f;
    const int count = std::max(1, int(std::ceil(length * scale / 0.8f - 0.02f)));
    for (int i = 0; i < count; ++i) {
        const float a = length * float(i) / count, b = length * float(i + 1) / count;
        const int facets = span.radius > 0.0f ? std::max(1, int(std::ceil((b - a) / 0.1f))) : 1;
        const auto outline = [&](float inset) {
            std::vector<vec2> points;
            const float s0 = a + inset / scale, s1 = b - inset / scale;
            const auto put = [&](float s, float d) {
                const vec2 p = fix(span.at(s) + d * span.left(s));
                if (points.empty() || glm::distance(points.back(), p) > 1e-5f) points.push_back(p);
            };
            for (int k = 0; k <= facets; ++k) put(glm::mix(s0, s1, float(k) / facets), d0 + 0.75f * inset);
            for (int k = facets; k >= 0; --k) put(glm::mix(s0, s1, float(k) / facets), d1 - 0.75f * inset);
            if (cut) points = outsideDisc(points, *cut);
            if (points.size() < 3 || area(points) < 1e-5f) points.clear();
            return points;
        };
        const auto stone = outline(joint);
        if (stone.empty()) continue;
        floorPolygon(f[Finish::Joint], outline(0.0f), level - 0.003f);
        auto& m = f[Finish::Paving];
        const auto first = m.vertices.size();
        if (span.radius > 0.0f && stone.size() == 2 * (static_cast<std::size_t>(facets) + 1))
            floorStrip(m, stone, level);
        else
            floorPolygon(m, stone, level);
        // Where the stone lies in the scan: in one of the four stones of its widest course, the scan's v along it.
        const float lowU = std::array{0.08f, 0.33f, 0.585f, 0.835f}[std::min(int(grain(i, seed) * 4.0f), 3)];
        const float deep = d1 - d0, longStone = (b - a) * scale;
        const vec2 island(lowU + grain(i, seed + 1) * std::max(0.0f, 0.22f - perMetre * deep),
                          0.692f + grain(i, seed + 2) * std::max(0.0f, 0.29f - perMetre * longStone));
        const bool mirrored = grain(i, seed + 3) > 0.5f;
        const float mid = 0.5f * (a + b);
        const vec2 dir = span.dir(mid), left = span.left(mid);
        const vec3 tint = vec3(0.74f, 0.685f, 0.61f) * (0.86f + 0.14f * grain(i, seed + 4));
        for (std::size_t k = first; k < m.vertices.size(); ++k) {
            auto& v = m.vertices[k];
            const vec2 p(v.position.x, v.position.z);
            float along, across;
            if (span.radius > 0.0f) {
                const vec2 r = p - span.centre;
                float turn = std::atan2(r.y, r.x) - span.angle(a);
                if (turn > kPi) turn -= 2 * kPi;
                if (turn < -kPi) turn += 2 * kPi;
                along = std::abs(turn) * middle;
                across = toLeft * (glm::length(r) - span.radius) - d0;
            } else {
                along = glm::dot(p - span.at(a), dir);
                across = glm::dot(p - span.a, left) - d0;
            }
            v.uv = island + perMetre * vec2(mirrored ? deep - across : across, along);
            v.tangent =
                tangentFrame(vec3(0, 1, 0), vec3(left.x, 0, left.y) * (mirrored ? -1.0f : 1.0f), vec3(dir.x, 0, dir.y));
            v.color = vec4(tint * dampTone(p), 1);
        }
    }
}

// The plan of the paving: the lines its stones are cut at, the rectangles without any (the planters, the flights'
// steps, the pavilion, the pool), the straight courses of its bands and the discs it is cut around.
struct Course {
    Rect at;
    bool alongX;
    float level;
    const Disc* cut;
};
struct Plan {
    std::vector<float> xs, zs;
    std::vector<Rect> voids;
    std::vector<Course> courses;
    Disc poolRing{}, bayFoot{}, bayHead{}, bastionRing{};
    std::vector<Disc> wellRings; // around the palms' wells, out to the course around each kerb
};

void mark(Plan& plan, const Rect& r) {
    plan.xs.insert(plan.xs.end(), {r.lo.x, r.hi.x});
    plan.zs.insert(plan.zs.end(), {r.lo.y, r.hi.y});
}
bool inVoid(const Plan& plan, vec2 p) {
    return std::any_of(plan.voids.begin(), plan.voids.end(), [&](const Rect& r) { return r.holds(p); });
}
bool inCourse(const Plan& plan, vec2 p) {
    return std::any_of(plan.courses.begin(), plan.courses.end(), [&](const Course& c) { return c.at.holds(p); });
}
// The bay: the deck around the pool's round end, the curved steps and the terrace behind them, all cut to arcs.
bool inBay(vec2 p) { return std::abs(p.x - kRoundEnd.x) < SQUALL_BAY_HALF_WIDTH && p.y < kRoundEnd.y; }
// The level of the open floor at a place, or kNone: outside the outline, on a step, where nothing is paved.
float openFloor(const Plan& plan, vec2 p) {
    if (inVoid(plan, p)) return kNone;
    const float y = court::floorAt(p);
    return y == court::kDeck || y == court::kTerrace || y == court::kNorth ? y : kNone;
}
// Whether a straight course of a level's floor may lie at a place.
bool clearFloor(const Plan& plan, vec2 p, float level) {
    return openFloor(plan, p) == level && !inBay(p) && !inCourse(plan, p) &&
           !(p.y < kRoundEnd.y && plan.poolRing.outside(p) < 0) && plan.bastionRing.outside(p) >= 0;
}

// Where a course along x that starts at z = `edge` and lies toward `way` (1 or -1) ends: kCourse on, or on the next
// line between the field's rows of stones (every 0.5 m) where less than 0.2 m of a row would be left beside it, so
// that no sliver of the field's stones lies along a band.
float courseEnd(float edge, float way) {
    constexpr float row = 0.5f, sliver = 0.2f;
    const float end = edge + way * kCourse;
    const float line = way > 0 ? std::ceil(end / row - 1e-4f) * row : std::floor(end / row + 1e-4f) * row;
    return std::abs(line - end) < sliver ? line : end;
}

// Lays a course in a rectangle wherever the open floor of one level lies under all of its width and no earlier
// course does: along a planter's wall up to the next planter, a flight or the court's edge.
void layCourse(Plan& plan, const Rect& r, bool alongX) {
    const float from = alongX ? r.lo.x : r.lo.y, to = alongX ? r.hi.x : r.hi.y;
    const float l0 = alongX ? r.lo.y : r.lo.x, l1 = alongX ? r.hi.y : r.hi.x;
    std::vector<float> cuts{from, to};
    for (float v : alongX ? plan.xs : plan.zs)
        if (v > from + 1e-4f && v < to - 1e-4f) cuts.push_back(v);
    std::sort(cuts.begin(), cuts.end());
    const auto place = [&](float along, float across) { return alongX ? vec2(along, across) : vec2(across, along); };
    float start = 0, level = kNone;
    bool open = false;
    const auto close = [&](float end) {
        if (!open) return;
        open = false;
        if (end - start < 0.05f) return;
        const Rect part{place(start, l0), place(end, l1)};
        plan.courses.push_back({part, alongX, level, nullptr});
        mark(plan, part);
    };
    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
        if (cuts[i + 1] - cuts[i] < 1e-4f) continue;
        const float mid = 0.5f * (cuts[i] + cuts[i + 1]);
        const float here = openFloor(plan, place(mid, 0.5f * (l0 + l1)));
        const bool clear = here != kNone && clearFloor(plan, place(mid, 0.5f * (l0 + l1)), here) &&
                           clearFloor(plan, place(mid, l0 + 0.01f), here) &&
                           clearFloor(plan, place(mid, l1 - 0.01f), here);
        if (!clear || (open && here != level)) close(cuts[i]);
        if (clear && !open) {
            open = true;
            start = cuts[i];
            level = here;
        }
    }
    close(to);
}

// The field: the photographed floor covers 1.50 m and includes the narrow joints and pores of individual stones.
// The wider construction joints at 4.5 m are open over the mortar, which lies under every stone. Around the pool's
// round end, the foot and the head of the curved steps, the bastion and the palms' wells the stones are cut to the
// curve.
void pavingField(Fabric& f, const Plan& plan) {
    constexpr float patch = 1.5f, cell = patch / 3, joint = 0.0015f;
    const auto lines = [&](const std::vector<float>& breaks, int first, int last) {
        std::vector<float> all;
        for (int i = first; i <= last; ++i) all.push_back(float(i) * cell);
        const float low = all.front(), high = all.back();
        for (float v : breaks)
            if (v > low && v < high) all.push_back(v);
        std::sort(all.begin(), all.end());
        all.erase(std::unique(all.begin(), all.end(), [](float a, float b) { return std::abs(a - b) < 1e-4f; }),
                  all.end());
        return all;
    };
    const auto xs = lines(plan.xs, -46, 46), zs = lines(plan.zs, -50, 44);
    const auto onJoint = [](float v) { return std::abs(v / 4.5f - std::round(v / 4.5f)) < 1e-4f; };
    auto& m = f[Finish::Paving];
    for (std::size_t j = 0; j + 1 < zs.size(); ++j) {
        for (std::size_t i = 0; i + 1 < xs.size(); ++i) {
            const vec2 lo(xs[i], zs[j]), hi(xs[i + 1], zs[j + 1]), c = 0.5f * (lo + hi);
            const bool bay = inBay(c);
            if (bay ? inVoid(plan, c) || !court::inside(c) : openFloor(plan, c) == kNone || inCourse(plan, c)) continue;
            const vec2 in0(onJoint(lo.x) ? joint : 0.0f, onJoint(lo.y) ? joint : 0.0f);
            const vec2 in1(onJoint(hi.x) ? joint : 0.0f, onJoint(hi.y) ? joint : 0.0f);
            const int course = int(std::floor(c.y / patch));
            // The pieces of this stone: cut to a disc where one is near, and in the bay a piece of the deck inside
            // the steps' foot or of the terrace outside their head.
            const auto pieces = [&](vec2 a, vec2 b, auto&& put) {
                const std::array stone{vec2(a.x, a.y), vec2(b.x, a.y), vec2(b.x, b.y), vec2(a.x, b.y)};
                if (bay) {
                    if (glm::distance(c, plan.poolRing.centre) < plan.poolRing.radius + 1.0f)
                        put(court::kDeck, outsideDisc(stone, plan.poolRing));
                    else
                        put(court::kDeck, insideDisc(stone, plan.bayFoot));
                    if (!inCourse(plan, c)) put(court::kTerrace, outsideDisc(stone, plan.bayHead));
                    return;
                }
                const float level = openFloor(plan, c);
                if (c.y < kRoundEnd.y && glm::distance(c, plan.poolRing.centre) < plan.poolRing.radius + 1.0f)
                    put(level, outsideDisc(stone, plan.poolRing));
                else if (glm::distance(c, plan.bastionRing.centre) < plan.bastionRing.radius + 1.0f)
                    put(level, outsideDisc(stone, plan.bastionRing));
                else if (const auto well = std::find_if(
                             plan.wellRings.begin(), plan.wellRings.end(),
                             [&](const Disc& ring) { return glm::distance(c, ring.centre) < ring.radius + 1.0f; });
                         well != plan.wellRings.end())
                    put(level, outsideDisc(stone, *well));
                else
                    put(level, std::vector<vec2>(stone.begin(), stone.end()));
            };
            pieces(lo + in0, hi - in1, [&](float level, const std::vector<vec2>& piece) {
                if (piece.size() < 3) return;
                const auto first = m.vertices.size();
                floorPolygon(m, piece, level);
                for (std::size_t k = first; k < m.vertices.size(); ++k) {
                    auto& v = m.vertices[k];
                    const vec2 p(v.position.x, v.position.z);
                    v.color = vec4(dampTone(p), 1);
                    // The boundary of a row in the scan is at v=0.996. Change the offset at this actual grout line.
                    v.uv = p / patch + vec2(grain(course, 29) * 2, 0.996f);
                }
            });
            // The mortar under it, which shows in the open joints and in those of the courses beside it.
            pieces(lo, hi, [&](float level, const std::vector<vec2>& piece) {
                if (piece.size() >= 3) floorPolygon(f[Finish::Joint], piece, level - 0.003f);
            });
        }
    }
}

// A tread's slab over its riser's line: a rounded nosing that stands out over the riser, two fine grooves against
// slipping behind it, and the top back to the next riser, under which it runs on, or, at a flight's head, to an
// eased back edge on the upper floor. h is from the tread's top.
std::vector<vec2> treadProfile(float depth, bool head) {
    std::vector<vec2> p{{0.004f, -kSlab},    {-0.012f, -kSlab}, {-0.0175f, -0.0375f},
                        {-kNose, -0.031f},   {-kNose, -0.013f}, {-0.0185f, -0.006f},
                        {-0.014f, -0.0015f}, {-0.007f, 0.0f},   {-0.001f, 0.0f}};
    for (float groove : {0.030f, 0.052f}) {
        p.insert(p.end(), {{groove - 0.005f, 0.0f},
                           {groove - 0.0028f, 0.0f},
                           {groove, -0.0024f},
                           {groove + 0.0028f, 0.0f},
                           {groove + 0.005f, 0.0f}});
    }
    if (head)
        p.insert(p.end(), {{depth - 0.008f, 0.0f}, {depth - 0.0015f, 0.0f}, {depth, -0.0015f}, {depth, -kSlab}});
    else
        p.insert(p.end(), {{depth + 0.006f, 0.0f}, {depth + 0.012f, 0.0f}});
    return p;
}

const court::Planter& planter(std::string_view id) {
    for (const court::Planter& p : court::kPlanters)
        if (id == p.id) return p;
    return court::kPlanters[0];
}

// How deep the course with the nosing at a flight's head is, on the upper floor: a tread on the curved flight; at
// F2 and F3 it ends on the line of the south faces of TW and TE, at F6 on the line of the piers' backs.
float headCourse(const court::Flight& flight) {
    if (flight.curved) return court::kTread;
    const court::Planter& tw = planter("TW");
    return flight.upper == court::kTerrace ? tw.high.y - tw.low.y - flight.riser(flight.risers - 1) : court::kPier;
}

// The steps of a flight: for each riser a rendered face, and on it a slab of limestone with a nosing, in stones
// about 0.9 m long (radial joints on the curved flight). The slab behind the last riser is the course at the
// flight's head, on the upper floor. A slot drain lies at the foot. spanOf(k) gives riser k's line, the upper
// level on its left.
template <class SpanOf, class Fix>
void flightSteps(Fabric& f, const court::Flight& flight, SpanOf spanOf, Fix fix, int seed) {
    for (int k = 0; k < flight.risers; ++k) {
        const Span span = spanOf(k);
        const float length = span.length();
        const bool head = k + 1 == flight.risers;
        const float top = flight.tread(k), below = k ? flight.tread(k - 1) - 0.002f : flight.lower - 0.03f;
        const int facets = span.radius > 0.0f ? std::max(1, int(std::ceil(length / 0.1f))) : 1;
        for (int i = 0; i < facets; ++i) {
            const float s = length * float(i) / facets, t = length * float(i + 1) / facets;
            const auto at = [&](float u) {
                const vec2 p = span.at(u);
                const vec3 q = fix(vec3(p.x, 0, p.y));
                return vec2(q.x, q.z);
            };
            wallFace(f[Finish::Masonry], at(s), at(t), -span.left(s), -span.left(t), below, top - kSlab,
                     float(seed) + s, float(seed) + t);
        }
        const auto profile = treadProfile(head ? headCourse(flight) : court::kTread, head);
        stones(f[Finish::PoolRim], profile, span, top, 0, length, {}, {}, 0.95f,
               limestone(seed + 11 * k, girthOf(profile)), fix);
        if (k == 0) slotDrain(f, span, flight.lower, fix);
    }
}

// The walls of a planter (or a free-standing wall of the same build) along consecutive spans: rendered faces from
// the foot up to the coping, and the coping in stones about 0.9 m long, mitred where two walled spans meet. A span
// marked open has no wall (the soil runs on to a higher planter's wall there). The faces that look out of the
// court go down to the garden as the court's retaining wall.
struct Walling {
    float top;   // y of the coping's top
    float floor; // the court's floor at the foot of the faces that look onto it
    float inner; // how far down the inner faces go: under the soil, or to the floor behind a free-standing wall
    int seed;
};
void walls(Fabric& f, std::span<const Span> spans, std::span<const std::uint8_t> open, bool closed, const Walling& w,
           std::span<const Rect> gaps, std::size_t piers) {
    const std::size_t n = spans.size();
    const float cap = w.top - court::kCoping;
    const auto walled = [&](std::size_t i) { return i >= open.size() || !open[i]; };
    float run = 0.37f * float(w.seed);
    for (std::size_t i = 0; i < n; ++i) {
        const Span& span = spans[i];
        const float length = span.length();
        if (!walled(i)) {
            run += length;
            continue;
        }
        const std::size_t before = (i + n - 1) % n, after = (i + 1) % n;
        const End start =
            (i > 0 || closed) && walled(before) ? End{Joint::Mitre, spans[before].left(spans[before].length())} : End{};
        const End end = (i + 1 < n || closed) && walled(after) ? End{Joint::Mitre, spans[after].left(0)} : End{};
        // The faces, cut where the court's outline turns: beyond it they stand in the garden.
        std::vector<float> cuts{0.0f, length};
        if (span.radius > 0.0f) {
            const int facets = std::max(1, int(std::ceil(length / 0.1f)));
            for (int k = 1; k < facets; ++k) cuts.push_back(length * float(k) / facets);
        } else {
            for (vec2 corner : court::kOutline) {
                const float t = glm::dot(corner - span.a, span.dir(0));
                if (t > 0.01f && t < length - 0.01f) cuts.push_back(t);
            }
        }
        std::sort(cuts.begin(), cuts.end());
        const auto inner = [&](float s) {
            const vec2 l = span.left(s);
            vec2 across = l;
            if (s <= 0.0f && start.joint == Joint::Mitre)
                across = (l + start.other) / (1.0f + glm::dot(l, start.other));
            if (s >= length && end.joint == Joint::Mitre) across = (l + end.other) / (1.0f + glm::dot(l, end.other));
            return span.at(s) + court::kPlanterWall * across;
        };
        for (std::size_t k = 0; k + 1 < cuts.size(); ++k) {
            const float s = cuts[k], t = cuts[k + 1], mid = 0.5f * (s + t);
            if (t - s < 1e-4f) continue;
            const bool garden = !court::inside(span.at(mid) - 0.05f * span.left(mid));
            wallFace(f[Finish::Masonry], span.at(s), span.at(t), -span.left(s), -span.left(t),
                     garden ? kGardenFoot : w.floor - 0.01f, cap, run + s, run + t);
            wallFace(f[Finish::Masonry], inner(s), inner(t), span.left(s), span.left(t), w.inner, cap, run + s,
                     run + t);
        }
        // The coping, left out where a pier stands on the wall (the first `piers` of the gaps). Where it ends at a
        // pier, its nose is stopped there (noseStop).
        struct Piece {
            float from, to;
            float headStop = -1.0f, tailStop = -1.0f; // how far the pier at that end stands out beyond the wall's face
        };
        std::vector<Piece> lies{{0.0f, length}};
        const vec2 d = span.dir(0), l = span.left(0);
        if (span.radius == 0.0f) {
            for (std::size_t g = 0; g < gaps.size(); ++g) {
                const Rect& gap = gaps[g];
                float a0 = 1e9f, a1 = -1e9f, c0 = 1e9f, c1 = -1e9f;
                for (vec2 corner : {gap.lo, vec2(gap.hi.x, gap.lo.y), gap.hi, vec2(gap.lo.x, gap.hi.y)}) {
                    a0 = std::min(a0, glm::dot(corner - span.a, d));
                    a1 = std::max(a1, glm::dot(corner - span.a, d));
                    c0 = std::min(c0, glm::dot(corner - span.a, l));
                    c1 = std::max(c1, glm::dot(corner - span.a, l));
                }
                if (c1 < -0.045f || c0 > 0.265f) continue;
                const float stop = g < piers ? std::max(0.0f, -c0) : -1.0f;
                std::vector<Piece> rest;
                for (const Piece& p : lies) {
                    if (a1 <= p.from || a0 >= p.to) {
                        rest.push_back(p);
                        continue;
                    }
                    if (a0 - p.from > 0.01f) rest.push_back({p.from, a0, p.headStop, stop});
                    if (p.to - a1 > 0.01f) rest.push_back({a1, p.to, stop, p.tailStop});
                }
                lies = rest;
            }
        }
        int piece = 0;
        for (const Piece& p : lies) {
            const int seed = w.seed * 31 + int(i) * 7 + piece++;
            const End head = p.from <= 1e-4f ? start : End{}, tail = p.to >= length - 1e-4f ? end : End{};
            const bool room = p.to - p.from > 0.12f;
            const float headStop = room && head.joint == Joint::Flat ? p.headStop : -1.0f;
            const float tailStop = room && tail.joint == Joint::Flat ? p.tailStop : -1.0f;
            const auto stopped = [&](vec3 q) {
                const vec2 at = vec2(q.x, q.z) - span.a;
                const float s = glm::dot(at, d), out = -glm::dot(at, l);
                float move = 0.0f;
                if (tailStop >= 0.0f && s > p.to - 1e-3f) move = -std::max(0.0f, out - tailStop);
                if (headStop >= 0.0f && s < p.from + 1e-3f) move = std::max(0.0f, out - headStop);
                return q + vec3(d.x, 0, d.y) * move;
            };
            stones(f[Finish::Coping], kCopingProfile, span, w.top, p.from, p.to, head, tail, 0.95f,
                   limestone(seed, girthOf(kCopingProfile)), stopped);
            // A flat end's cut face: the nose stands out beyond the pier or the wall the coping ends against.
            const auto [lay, tint] = limestone(seed + 3, girthOf(kCopingProfile))(0, 0.3f);
            if (headStop >= 0.0f)
                noseStop(f[Finish::Coping], kCopingProfile, span, w.top, p.from, false, headStop, lay, tint);
            else if (head.joint == Joint::Flat)
                stoneEnd(f[Finish::Coping], kCopingProfile, span, w.top, p.from, false, lay, tint);
            if (tailStop >= 0.0f)
                noseStop(f[Finish::Coping], kCopingProfile, span, w.top, p.to, true, tailStop, lay, tint);
            else if (tail.joint == Joint::Flat)
                stoneEnd(f[Finish::Coping], kCopingProfile, span, w.top, p.to, true, lay, tint);
        }
        run += length;
    }
}

// A planter's soil: mulch shaped as in the garden beds, about `level`, over the cells whose middle `holds`. The
// caller lets it end inside the walls.
template <class Holds>
void planterSoil(MeshData& soil, vec2 lo, vec2 hi, float level, Holds holds) {
    constexpr float cell = 0.15f;
    const int nx = int(std::ceil((hi.x - lo.x) / cell)), nz = int(std::ceil((hi.y - lo.y) / cell));
    constexpr std::uint32_t none = ~0u;
    std::vector<std::uint32_t> ids(std::size_t(nx + 1) * std::size_t(nz + 1), none);
    const auto height = [&](vec2 p) { return level + mulchHeight(p) - 0.31f; };
    const auto vertex = [&](int i, int j) {
        std::uint32_t& id = ids[std::size_t(j) * std::size_t(nx + 1) + std::size_t(i)];
        if (id == none) {
            const vec2 p = lo + cell * vec2(i, j);
            const float h = height(p);
            const vec3 n = glm::normalize(vec3(h - height(p + vec2(0.01f, 0)), 0.01f, h - height(p + vec2(0, 0.01f))));
            const vec3 tangent = glm::normalize(vec3(n.y, -n.x, 0));
            const float shade = glm::mix(0.78f, 1.03f, glm::smoothstep(0.296f, 0.322f, mulchHeight(p)));
            id = static_cast<std::uint32_t>(soil.vertices.size());
            soil.vertices.push_back({{p.x, h, p.y}, n, 0.5f * p, vec4(vec3(shade), 1), vec4(tangent, 1)});
        }
        return id;
    };
    for (int j = 0; j < nz; ++j) {
        for (int i = 0; i < nx; ++i) {
            if (!holds(lo + cell * vec2(float(i) + 0.5f, float(j) + 0.5f))) continue;
            const auto a = vertex(i, j), b = vertex(i, j + 1), c = vertex(i + 1, j + 1), d = vertex(i + 1, j);
            soil.indices.insert(soil.indices.end(), {a, b, c, a, c, d});
        }
    }
}

// Whether a place, and what lies within half a wall's thickness of it, is inside one of some rectangles or a disc:
// where the soil of a planter of that outline lies, which so ends inside its walls.
bool wellInside(std::span<const Rect> rects, const Disc* disc, vec2 p) {
    const auto inside = [&](vec2 q) {
        for (const Rect& r : rects)
            if (q.x >= r.lo.x && q.x <= r.hi.x && q.y >= r.lo.y && q.y <= r.hi.y) return true;
        return disc && disc->outside(q) <= 0;
    };
    constexpr float m = 0.5f * court::kPlanterWall, k = 0.707f * m;
    for (vec2 o :
         {vec2(m, 0), vec2(-m, 0), vec2(0, m), vec2(0, -m), vec2(k, k), vec2(-k, k), vec2(k, -k), vec2(-k, -k)})
        if (!inside(p + o)) return false;
    return true;
}

Rect rectOf(const court::Planter& p) { return {p.low, p.high}; }
// A pier's footprint (x, z).
Rect rectOf(const court::Pier& p) {
    const vec2 c(p.base.x, p.base.z), half(0.5f * court::kPier);
    return {c - half, c + half};
}

// The planters of Court.h. Those of one height that touch share their walls and their soil: the terrace's boundary
// west (S1, W1, TW) and east (S2, E0, TE), the deck's west (WD, NDW) and east (ED with its round bastion, NDE),
// the north terrace's boundary (NW, NN, NE); PW, PE, NFW and NFE stand on their own. Then the free-standing walls
// (court::kWalls).
void planters(Fabric& f) {
    std::vector<Rect> gaps;
    for (const court::Pier& p : court::kPiers) gaps.push_back(rectOf(p));
    const auto ring = [&](std::initializer_list<vec2> corners, std::initializer_list<std::size_t> openSpans,
                          const court::Planter& p, int seed) {
        std::vector<Span> spans;
        for (auto c = corners.begin(); c != corners.end(); ++c)
            spans.push_back(line(*c, c + 1 == corners.end() ? *corners.begin() : *(c + 1)));
        std::vector<std::uint8_t> open(spans.size(), 0);
        for (std::size_t i : openSpans) open[i] = 1;
        walls(f, spans, open, true, {p.wallTop, p.floor, p.soil() - 0.12f, seed}, gaps, gaps.size());
    };
    const auto soil = [&](std::initializer_list<Rect> rects, const Disc* disc, float level) {
        const std::vector<Rect> all(rects);
        vec2 lo = all.front().lo, hi = all.front().hi;
        for (const Rect& r : all) {
            lo = glm::min(lo, r.lo);
            hi = glm::max(hi, r.hi);
        }
        if (disc) {
            lo = glm::min(lo, disc->centre - disc->radius);
            hi = glm::max(hi, disc->centre + disc->radius);
        }
        planterSoil(f[Finish::Soil], lo, hi, level, [&](vec2 p) { return wellInside(all, disc, p); });
    };
    const auto box = [&](const court::Planter& p, int seed) {
        ring({p.low, {p.high.x, p.low.y}, p.high, {p.low.x, p.high.y}}, {}, p, seed);
        soil({rectOf(p)}, nullptr, p.soil());
    };
    box(planter("PW"), 1);
    box(planter("PE"), 2);
    box(planter("NFW"), 3);
    box(planter("NFE"), 4);

    const auto &tw = planter("TW"), &w1 = planter("W1"), &s1 = planter("S1");
    ring({w1.low,
          {s1.high.x, s1.low.y},
          s1.high,
          {w1.high.x, s1.high.y},
          {w1.high.x, tw.low.y},
          {tw.high.x, tw.low.y},
          tw.high,
          {tw.low.x, tw.high.y}},
         {}, tw, 5);
    soil({rectOf(tw), rectOf(w1), rectOf(s1)}, nullptr, tw.soil());

    const auto &te = planter("TE"), &e0 = planter("E0"), &s2 = planter("S2");
    ring({s2.low,
          {e0.high.x, e0.low.y},
          te.high,
          {te.low.x, te.high.y},
          te.low,
          {e0.low.x, te.low.y},
          {e0.low.x, s2.high.y},
          {s2.low.x, s2.high.y}},
         {}, te, 6);
    soil({rectOf(te), rectOf(e0), rectOf(s2)}, nullptr, te.soil());

    // WD's south end is open: its soil runs on to TW's wall, which stands higher.
    const auto &wd = planter("WD"), &ndw = planter("NDW");
    ring({wd.low,
          {wd.high.x, wd.low.y},
          {wd.high.x, ndw.low.y},
          {ndw.high.x, ndw.low.y},
          ndw.high,
          {wd.low.x, ndw.high.y}},
         {0}, wd, 7);
    const Rect wdEnd{{wd.low.x, wd.low.y - court::kPlanterWall}, {wd.high.x, wd.low.y}};
    soil({rectOf(wd), rectOf(ndw), wdEnd}, nullptr, wd.soil());

    // ED, with its bastion: a round wall about the palms that stands out of both of ED's long faces, into the deck
    // and, beyond the court's outline, over the garden. ED's south end is open as WD's is.
    const auto &ed = planter("ED"), &nde = planter("NDE");
    {
        const vec2 c = ed.bastionCentre;
        const float r = ed.bastion;
        const float west = std::sqrt(r * r - (ed.low.x - c.x) * (ed.low.x - c.x));
        const float east = std::sqrt(r * r - (ed.high.x - c.x) * (ed.high.x - c.x));
        const float westAngle = std::atan2(west, ed.low.x - c.x), eastAngle = std::atan2(east, ed.high.x - c.x);
        const std::array spans{line(ed.low, {ed.high.x, ed.low.y}),
                               line({ed.high.x, ed.low.y}, {ed.high.x, c.y - east}),
                               arc(c, r, -eastAngle, eastAngle),
                               line({ed.high.x, c.y + east}, {ed.high.x, nde.high.y}),
                               line({ed.high.x, nde.high.y}, {nde.low.x, nde.high.y}),
                               line({nde.low.x, nde.high.y}, nde.low),
                               line(nde.low, {ed.low.x, nde.low.y}),
                               line({ed.low.x, nde.low.y}, {ed.low.x, c.y + west}),
                               arc(c, r, westAngle, 2 * kPi - westAngle),
                               line({ed.low.x, c.y - west}, ed.low)};
        std::array<std::uint8_t, spans.size()> open{};
        open[0] = 1;
        walls(f, spans, open, true, {ed.wallTop, ed.floor, ed.soil() - 0.12f, 8}, gaps, gaps.size());
        const Rect edEnd{{ed.low.x, ed.low.y - court::kPlanterWall}, {ed.high.x, ed.low.y}};
        const Disc bastion{c, r};
        soil({rectOf(ed), rectOf(nde), edEnd}, &bastion, ed.soil());
    }

    const auto &nw = planter("NW"), &nn = planter("NN"), &ne = planter("NE");
    ring({nw.low,
          {nw.high.x, nw.low.y},
          {nw.high.x, nn.low.y},
          {ne.low.x, nn.low.y},
          ne.low,
          {ne.high.x, ne.low.y},
          ne.high,
          {nw.low.x, nw.high.y}},
         {}, nn, 9);
    soil({rectOf(nw), rectOf(nn), rectOf(ne)}, nullptr, nn.soil());

    // The free-standing walls. Their copings end at the noses of the planters' copings and at the piers; the faces
    // that look onto a flight go down behind its treads.
    int seed = 10;
    for (const court::Wall& wall : court::kWalls) {
        std::vector<Rect> ends = gaps;
        for (const court::Planter& p : court::kPlanters) ends.push_back({p.low - 0.04f, p.high + 0.04f});
        const std::array run{line(wall.a, wall.b)};
        walls(f, run, {}, false, {wall.top, wall.floor - 0.3f, wall.floor - 0.02f, seed++}, ends, gaps.size());
    }
}

// The kerbs of the palms' wells in the paving (Vegetation.h): of the planters' build, a ring of rendered wall under
// a limestone coping in stones, kPalmWellKerb high, the coping's nose on the well's radius. The mulch in a well and
// what grows in it are the vegetation's. The wall's face stands kWellFace from the well's middle: a coping's nose
// stands 0.04 m out beyond its wall's face (kCopingProfile).
constexpr float kWellFace = kPalmWellRadius - 0.040f;
void wellKerbs(Fabric& f) {
    for (std::size_t i = 0; i < kPalmWells.size(); ++i) {
        const PalmStand stand = palmStand(i);
        if (!stand.kerb) continue;
        const std::array ring{arc({stand.foot.x, stand.foot.z}, kWellFace, 0.0f, 2 * kPi)};
        const float floor = stand.foot.y;
        walls(f, ring, {}, true, {floor + kPalmWellKerb, floor, floor + kPalmWellSoil - 0.05f, 60 + int(i)}, {}, 0);
    }
}

// A stone pier: courses of limestone blocks with fine V joints from `foot` up, and a cap with the copings' nose.
void pier(Fabric& f, const court::Pier& p, float foot, int seed) {
    const Rect at = rectOf(p);
    const std::array ring{at.lo, vec2(at.hi.x, at.lo.y), at.hi, vec2(at.lo.x, at.hi.y)};
    const float shaft = p.top - court::kCoping - foot;
    const int courses = std::max(1, int(std::round(shaft / 0.22f)));
    std::vector<vec2> capProfile(kCopingProfile.begin(), kCopingProfile.begin() + 10);
    capProfile.push_back({0.5f * court::kPier, 0.0f});
    MeshData cap;
    for (std::size_t side = 0; side < 4; ++side) {
        const Span span = line(ring[side], ring[(side + 1) % 4]);
        const End before{Joint::Arris, line(ring[(side + 3) % 4], ring[side]).left(0)};
        const End after{Joint::Arris, line(ring[(side + 1) % 4], ring[(side + 2) % 4]).left(0)};
        for (int k = 0; k < courses; ++k) {
            const float y0 = foot + shaft * float(k) / courses, y1 = foot + shaft * float(k + 1) / courses;
            const std::array block{vec2(0.004f, y0), vec2(0.0f, y0 + 0.004f), vec2(0.0f, y1 - 0.004f),
                                   vec2(0.004f, y1)};
            stones(f[Finish::Coping], block, span, 0.0f, 0, court::kPier, before, after, 1.0f,
                   limestone(seed * 53 + int(side) * 9 + k, y1 - y0, 0.95f), keep);
        }
        // The cap, about the origin, so that one cut of the scan can be laid over all of it.
        const Span capSpan = line(ring[side] - 0.5f * (at.lo + at.hi), ring[(side + 1) % 4] - 0.5f * (at.lo + at.hi));
        stones(
            cap, capProfile, capSpan, p.top, 0, court::kPier, before, after, 1.0f,
            [](int, float) { return std::pair{Lay{}, vec3(1.0f)}; }, keep);
    }
    kit::layScan(cap, vec2(0.26f, 0.325f), 0.3f, 0.3f * float(seed), p.top);
    kit::append(f[Finish::Coping], cap, kit::pose({0.5f * (at.lo.x + at.hi.x), 0, 0.5f * (at.lo.y + at.hi.y)}),
                vec3(0.9f + 0.1f * grain(seed, 77)));
}

// Sawn timber with shaped ends between two places at one height: `width` across and `depth` high, its top on the
// line from a to b; at each end the lower half is cut back at a slope, as rafters' tails are. The grain runs along
// it at the scale of the timber's map.
void shapedTimber(MeshData& m, vec3 a, vec3 b, float width, float depth, vec3 tint) {
    const float length = glm::distance(a, b), tail = 1.1f * depth, nose = 0.42f * depth;
    const vec3 along = (b - a) / length, up(0, 1, 0), side = glm::normalize(glm::cross(along, up));
    // The outline in (way along, height under the top), clockwise seen from the side `side` looks to.
    const std::array<vec2, 6> outline{
        {{0, 0}, {length, 0}, {length, nose}, {length - tail, depth}, {tail, depth}, {0, nose}}};
    const float offset = glm::dot(a, vec3(0.39f, 0.71f, 0.19f));
    const auto at = [&](vec2 p, float across) { return a + along * p.x - up * p.y + side * across; };
    for (const float face : {-1.0f, 1.0f}) {
        const auto first = static_cast<std::uint32_t>(m.vertices.size());
        for (vec2 p : outline) {
            m.vertices.push_back({at(p, face * 0.5f * width), side * face, vec2(p.x, p.y) / 0.6f + offset,
                                  vec4(tint, 1), tangentFrame(side * face, along, -up)});
        }
        for (std::uint32_t k = 1; k + 1 < outline.size(); ++k) {
            if (face > 0)
                m.indices.insert(m.indices.end(), {first, first + k + 1, first + k});
            else
                m.indices.insert(m.indices.end(), {first, first + k, first + k + 1});
        }
    }
    for (std::size_t k = 0; k < outline.size(); ++k) {
        const vec2 p = outline[k], q = outline[(k + 1) % outline.size()];
        const vec2 run = glm::normalize(q - p);
        const vec3 normal = glm::normalize(along * run.y + up * run.x);
        const auto corner = [&](vec2 e, float across, float v) {
            return Corner{at(e, across), normal, vec2(e.x / 0.6f + offset, v / 0.6f + offset + 0.31f * float(k)),
                          tangentFrame(normal, along, side)};
        };
        if (std::abs(run.x) < 1e-3f) {
            // An end's cut face shows the end grain.
            const auto end = [&](vec2 e, float across) {
                return Corner{at(e, across), normal, vec2(across, e.y) / 0.6f + offset, vec4(side, 1)};
            };
            corners(m, {end(p, -0.5f * width), end(q, -0.5f * width), end(q, 0.5f * width), end(p, 0.5f * width)},
                    tint * 0.8f);
            continue;
        }
        corners(m,
                {corner(p, -0.5f * width, 0), corner(q, -0.5f * width, 0), corner(q, 0.5f * width, width),
                 corner(p, 0.5f * width, width)},
                tint);
    }
}

// A square sawn post with eased corners, standing on `foot` and `height` tall. The grain runs up it: the timber's
// own map has its grain along u (kit::beam lays its length along v, as the scanned woods need it, and so shows this
// map's grain as rings around a post).
void timberPost(MeshData& m, vec3 foot, float height, float size, vec3 tint) {
    const float x = 0.5f * size, bevel = 0.0035f;
    const std::array<vec2, 8> rim{{{x - bevel, x},
                                   {-x + bevel, x},
                                   {-x, x - bevel},
                                   {-x, -x + bevel},
                                   {-x + bevel, -x},
                                   {x - bevel, -x},
                                   {x, -x + bevel},
                                   {x, x - bevel}}};
    const vec3 up(0, 1, 0);
    const float offset = glm::dot(foot, vec3(0.39f, 0.71f, 0.19f));
    float girth = 0;
    for (std::size_t j = 0; j < rim.size(); ++j) {
        const vec2 p = rim[j], q = rim[(j + 1) % rim.size()], edge = q - p;
        const vec3 normal = glm::normalize(vec3(edge.y, 0, -edge.x)), across = glm::normalize(vec3(edge.x, 0, edge.y));
        const float next = girth + glm::length(edge);
        const auto corner = [&](vec2 at, float y, float around) {
            return Corner{foot + vec3(at.x, y, at.y), normal, vec2(y, around) / 0.6f + offset,
                          tangentFrame(normal, up, across)};
        };
        corners(m, {corner(p, 0, girth), corner(p, height, girth), corner(q, height, next), corner(q, 0, next)}, tint);
        girth = next;
    }
    // The top's cut face shows the end grain.
    const auto first = static_cast<std::uint32_t>(m.vertices.size());
    for (vec2 p : rim)
        m.vertices.push_back(
            {foot + vec3(p.x, height, p.y), up, p / 0.6f + offset, vec4(tint * 0.8f, 1), {1, 0, 0, 1}});
    for (std::uint32_t j = 2; j < rim.size(); ++j) m.indices.insert(m.indices.end(), {first, first + j, first + j - 1});
}

// The pergola on the north terrace: posts on limestone feet with a bronze shoe, a pair of beams clasping each row
// of posts and rafters with shaped tails over them. No roof: the rain falls through.
void pergola(Fabric& f) {
    const vec3 teak(0.69f, 0.72f, 0.70f);
    constexpr float base = court::kNorth, under = court::kPergolaUnderside, post = court::kPergolaPost;
    constexpr float beamDepth = 0.20f, beamWidth = 0.065f, rafterDepth = 0.17f, rafterWidth = 0.07f, foot = 0.09f;
    auto& timber = f[Finish::Timber];
    for (float z : court::kPergolaPostZ) {
        for (float x : court::kPergolaPostX) {
            // The foot: a block with a weathered top.
            const float half = 0.5f * court::kPergolaFoot;
            const std::array ring{vec2(x - half, z - half), vec2(x + half, z - half), vec2(x + half, z + half),
                                  vec2(x - half, z + half)};
            const std::array block{vec2(0.0f, base - 0.01f), vec2(0.0f, base + foot - 0.022f),
                                   vec2(0.006f, base + foot - 0.01f), vec2(0.03f, base + foot),
                                   vec2(half, base + foot)};
            for (std::size_t side = 0; side < 4; ++side) {
                const End before{Joint::Arris, line(ring[(side + 3) % 4], ring[side]).left(0)};
                const End after{Joint::Arris, line(ring[(side + 1) % 4], ring[(side + 2) % 4]).left(0)};
                stones(f[Finish::Coping], block, line(ring[side], ring[(side + 1) % 4]), 0.0f, 0, 2 * half, before,
                       after, 1.0f, limestone(int(x * 7 + z * 13) + int(side), girthOf(block), 0.95f), keep);
            }
            const float shoe = 0.5f * post + 0.012f;
            box(f[Finish::Bronze], {x - shoe, base + foot - 0.002f, z - shoe},
                {x + shoe, base + foot + 0.05f, z + shoe});
            timberPost(timber, {x, base + foot + 0.02f, z}, under + beamDepth - (base + foot + 0.02f), post,
                       teak * (0.9f + 0.1f * grain(int(x * 3), int(z))));
        }
        // The pair of beams, with bronze bolts through the posts.
        const float x0 = court::kPergolaPostX.front() - 0.55f, x1 = court::kPergolaPostX.back() + 0.55f;
        for (const float side : {-1.0f, 1.0f}) {
            const float bz = z + side * (0.5f * post + 0.5f * beamWidth + 0.002f);
            shapedTimber(timber, {x0, under + beamDepth, bz}, {x1, under + beamDepth, bz}, beamWidth, beamDepth,
                         teak * (0.88f + 0.12f * grain(int(z), side > 0 ? 5 : 9)));
        }
        for (float x : court::kPergolaPostX) {
            const float reach = 0.5f * post + beamWidth + 0.012f;
            for (float y : {under + 0.06f, under + 0.14f})
                box(f[Finish::Bronze], {x - 0.012f, y - 0.012f, z - reach}, {x + 0.012f, y + 0.012f, z + reach});
        }
    }
    // The rafters lie across the beams, notched 3 cm over them.
    const float z0 = court::kPergolaPostZ.front() - 0.62f, z1 = court::kPergolaPostZ.back() + 0.62f;
    constexpr int rafters = 17;
    const float span = court::kPergolaPostX.back() - court::kPergolaPostX.front() + 0.7f;
    for (int i = 0; i < rafters; ++i) {
        const float x = -0.5f * span + span * float(i) / float(rafters - 1);
        const float top = under + beamDepth - 0.03f + rafterDepth;
        shapedTimber(timber, {x, top, z0}, {x, top, z1}, rafterWidth, rafterDepth,
                     teak * (0.86f + 0.14f * grain(i, 37)));
    }
}

// The limestone threshold around the pavilion's floor, between the sheltered floor and the terrace's wet paving,
// with a slot drain on its outer side.
void threshold(Fabric& f) {
    constexpr float y = court::kTerrace;
    const auto course = [&](const Span& span, float depth, int seed) {
        const std::array profile{vec2(0.0f, -0.035f),   vec2(0.0f, -0.0015f),       vec2(0.0015f, 0.0f),
                                 vec2(0.008f, 0.0f),    vec2(depth - 0.008f, 0.0f), vec2(depth - 0.0015f, 0.0f),
                                 vec2(depth, -0.0015f), vec2(depth, -0.035f)};
        stones(f[Finish::Coping], profile, span, y, 0, span.length(), {}, {}, 0.95f, limestone(seed, girthOf(profile)),
               keep);
    };
    const float west = kBarWest - kThresholdSide, east = kBarEast + kThresholdSide, front = kBarFloorFront + kThreshold;
    course(line({east, front}, {west, front}), kThreshold, 301);
    course(line({west, kBarFloorFront}, {west, kBarBack}), kThresholdSide, 302);
    course(line({east, kBarBack}, {east, kBarFloorFront}), kThresholdSide, 303);
    slotDrain(f, line({east + kDrain, front}, {west - kDrain, front}), y, keep);
    slotDrain(f, line({west, front}, {west, kBarBack}), y, keep);
    slotDrain(f, line({east, kBarBack}, {east, front}), y, keep);
}

// The levels' paving, the steps, the walls and what stands on them.
void terraces(Fabric& f) {
    const court::Flight& bay = court::kFlights[0];
    const court::Planter& ed = planter("ED");
    const float bayLimit = bay.halfWidth;
    // Where the curved steps and the courses around them end: at the inner faces of PW and PE.
    const auto bayEnd = [&](vec2 p, float limit) {
        if (std::abs(p.x - bay.centre.x) <= limit) return p;
        const float r = glm::distance(p, bay.centre);
        return vec2(bay.centre.x + (p.x < bay.centre.x ? -limit : limit),
                    bay.centre.y - std::sqrt(std::max(r * r - limit * limit, 0.0f)));
    };
    // Where the course around the bastion ends: at ED's face.
    const auto bastionEnd = [&](vec2 p) {
        if (p.x <= ed.low.x) return p;
        const float r = glm::distance(p, ed.bastionCentre), dx = ed.low.x - ed.bastionCentre.x;
        return vec2(ed.low.x, ed.bastionCentre.y + (p.y < ed.bastionCentre.y ? -1.0f : 1.0f) *
                                                       std::sqrt(std::max(r * r - dx * dx, 0.0f)));
    };
    const auto plain = [](vec2 p) { return p; };

    Plan plan;
    const float headRadius = bay.radius + bay.riser(bay.risers - 1);
    plan.poolRing = {kRoundEnd, kPoolHalfWidth + 0.49f + kCourse};
    plan.bayFoot = {bay.centre, bay.radius - kDrain - kCourse};
    plan.bayHead = {bay.centre, headRadius + headCourse(bay) + kCourse};
    plan.bastionRing = {ed.bastionCentre, ed.bastion + kCourse};
    for (std::size_t i = 0; i < kPalmWells.size(); ++i)
        if (const PalmStand stand = palmStand(i); stand.kerb)
            plan.wellRings.push_back({{stand.foot.x, stand.foot.z}, kWellFace + kCourse});
    for (vec2 corner : court::kOutline) {
        plan.xs.push_back(corner.x);
        plan.zs.push_back(corner.y);
    }
    const auto leave = [&](const Rect& r) {
        plan.voids.push_back(r);
        mark(plan, r);
    };
    for (const court::Planter& p : court::kPlanters) leave(rectOf(p));
    leave({{-kPoolHalfWidth - 0.49f, kRoundEnd.y}, {kPoolHalfWidth + 0.49f, kPoolNorth + 0.49f}});
    leave({{kBarWest - kThresholdSide - kDrain, kBarBack},
           {kBarEast + kThresholdSide + kDrain, kBarFloorFront + kThreshold + kDrain}});
    for (const court::Wall& wall : court::kWalls) {
        const vec2 back = wall.b + court::kPlanterWall * line(wall.a, wall.b).left(0);
        leave({glm::min(wall.a, back), glm::max(wall.a, back)});
    }
    for (const court::Pier& p : court::kPiers) leave(rectOf(p));
    plan.xs.insert(plan.xs.end(), {bay.centre.x - bayLimit, bay.centre.x + bayLimit, -plan.poolRing.radius,
                                   plan.poolRing.radius, ed.bastionCentre.x - plan.bastionRing.radius});
    plan.zs.insert(plan.zs.end(), {kRoundEnd.y, ed.bastionCentre.y - plan.bastionRing.radius,
                                   ed.bastionCentre.y + plan.bastionRing.radius});

    // The courses, the earlier ones first where two would cross: the frame around the pool, the foot and the head
    // of each straight flight, then one along every planter's wall.
    const float poolEdge = kPoolHalfWidth + 0.49f, frame = plan.poolRing.radius;
    layCourse(plan, {{-frame, kRoundEnd.y}, {-poolEdge, kPoolNorth + 0.49f}}, false);
    layCourse(plan, {{poolEdge, kRoundEnd.y}, {frame, kPoolNorth + 0.49f}}, false);
    layCourse(plan, {{-frame, kPoolNorth + 0.49f}, {frame, kPoolNorth + 0.49f + kCourse}}, true);
    for (const court::Flight& flight : court::kFlights) {
        if (flight.curved) continue;
        // z of the first riser, of the foot's drain, of the last riser and of the back of the course behind it.
        const float way = flight.into.y, edge = flight.a.y, drain = edge - way * kDrain;
        const float back = edge + way * (flight.riser(flight.risers - 1) + headCourse(flight));
        const auto between = [&](float z0, float z1) {
            return Rect{{flight.a.x, std::min(z0, z1)}, {flight.b.x, std::max(z0, z1)}};
        };
        leave(between(drain, back));
        layCourse(plan, between(courseEnd(edge, -way), drain), true);
        layCourse(plan, between(back, courseEnd(back, way)), true);
    }
    for (const court::Planter& p : court::kPlanters) {
        layCourse(plan, {{p.low.x - kCourse, courseEnd(p.low.y, -1.0f)}, {p.high.x + kCourse, p.low.y}}, true);
        layCourse(plan, {{p.low.x - kCourse, p.high.y}, {p.high.x + kCourse, courseEnd(p.high.y, 1.0f)}}, true);
        layCourse(plan, {{p.low.x - kCourse, p.low.y}, {p.low.x, p.high.y}}, false);
        layCourse(plan, {{p.high.x, p.low.y}, {p.high.x + kCourse, p.high.y}}, false);
    }
    // Along the inner faces of PW and PE behind the curved steps, cut to the arc of the course at the steps' head.
    for (const float side : {-1.0f, 1.0f}) {
        const court::Planter& p = side < 0 ? planter("PW") : planter("PE");
        const float face = side < 0 ? p.high.x : p.low.x;
        const Rect cheek{{std::min(face, face - side * kCourse), p.low.y - kCourse},
                         {std::max(face, face - side * kCourse), bay.centre.y - 8.9f}};
        plan.courses.push_back({cheek, false, court::kTerrace, &plan.bayHead});
        mark(plan, cheek);
    }

    pavingField(f, plan);
    int seed = 100;
    for (const Course& c : plan.courses) {
        const Rect& r = c.at;
        if (c.alongX)
            bandCourse(f, line(r.lo, {r.hi.x, r.lo.y}), 0, r.hi.y - r.lo.y, c.level, seed, plain, c.cut);
        else
            bandCourse(f, line({r.hi.x, r.lo.y}, r.hi), 0, r.hi.x - r.lo.x, c.level, seed, plain, c.cut);
        seed += 7;
    }
    // The curved courses: around the pool's round end, at the foot and the head of the bay's steps, around the
    // bastion and the palms' wells.
    bandCourse(f, arc(kRoundEnd, kPoolHalfWidth + 0.488f, 0.0f, -kPi), 0,
               plan.poolRing.radius - kPoolHalfWidth - 0.488f, court::kDeck, 901, plain);
    const auto bayArc = [&](float radius, float reach) {
        const float half = std::asin(std::min(1.0f, (bayLimit + 0.01f) / reach));
        return arc(bay.centre, radius, -0.5f * kPi + half, -0.5f * kPi - half);
    };
    const auto bayFloor = [&](vec2 p) { return bayEnd(p, bayLimit); };
    bandCourse(f, bayArc(bay.radius, plan.bayFoot.radius), -kDrain - kCourse, -kDrain, court::kDeck, 907, bayFloor);
    bandCourse(f, bayArc(headRadius, headRadius + headCourse(bay)), headCourse(bay), headCourse(bay) + kCourse,
               court::kTerrace, 911, bayFloor);
    const float bastionAngle = std::acos((ed.low.x - ed.bastionCentre.x) / ed.bastion);
    bandCourse(f, arc(ed.bastionCentre, ed.bastion, 2 * kPi - bastionAngle, bastionAngle), 0, kCourse, court::kDeck,
               917, bastionEnd);
    // Around the kerb of each palm's well, as along the planters' walls.
    for (const Disc& ring : plan.wellRings)
        bandCourse(f, arc(ring.centre, kWellFace, 2 * kPi, 0.0f), 0, kCourse, court::floorAt(ring.centre), seed += 7,
                   plain);

    // The flights.
    for (std::size_t i = 0; i < court::kFlights.size(); ++i) {
        const court::Flight& flight = court::kFlights[i];
        if (flight.curved) {
            const auto steps = [&](vec3 p) {
                const vec2 q = bayEnd({p.x, p.z}, bayLimit + 0.01f);
                return vec3(q.x, p.y, q.y);
            };
            flightSteps(
                f, flight,
                [&](int k) { return bayArc(flight.radius + flight.riser(k), flight.radius + flight.riser(k) - kNose); },
                steps, 40 + 100 * int(i));
            continue;
        }
        // The way along a riser that has the upper level on its left; the steps run a centimetre into the cheeks.
        const vec2 along(flight.into.y, -flight.into.x);
        const bool forward = glm::dot(flight.b - flight.a, along) > 0;
        const vec2 from = (forward ? flight.a : flight.b) - 0.01f * along,
                   to = (forward ? flight.b : flight.a) + 0.01f * along;
        flightSteps(
            f, flight,
            [&](int k) { return line(from + flight.into * flight.riser(k), to + flight.into * flight.riser(k)); }, keep,
            40 + 100 * int(i));
    }

    planters(f);
    wellKerbs(f);
    for (std::size_t i = 0; i < court::kPiers.size(); ++i)
        pier(f, court::kPiers[i], court::kPiers[i].base.y - 0.01f, int(i) + 1);
    pergola(f);
    threshold(f);
}

void basin(Fabric& f) {
    // The court's floors on their levels, with the walls that retain them where the gardens drop to the natural
    // grade. The coping's gutter ends 0.49 m out from the water's edge; the paving begins there.
    terraces(f);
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
            lathePoints(mesh, {}, profile, vec3(1.f));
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
    const auto triangles = [&f] {
        std::size_t n = 0;
        for (const MeshData& m : f.meshes) n += m.indices.size() / 3;
        return n;
    };
    const std::size_t first = triangles();
    // The bar's floor lies level with the terrace, which meets it at a threshold course (threshold). Sidewalls
    // protect the open arcade from the trade winds.
    box(f[Finish::BarFloor], {kBarWest, court::kTerrace - 0.42f, kBarBack}, {kBarEast, court::kTerrace, kBarFloorFront},
        vec3(0.93f));
    box(f[Finish::Plaster], {-8.18f, 0.38f, -24.32f}, {7.18f, 3.65f, -23.91f});
    // Lit niches in the rear timber screen with their shelves. The two behind the counter hold the bar's bottles
    // (BarFit.cpp); the east one keeps its ceramic vases.
    for (int i = 0; i < 3; ++i) {
        const float x = bar::kNicheX[std::size_t(i)];
        box(f[Finish::Plaster], {x - 1.10f, 1.35f, -23.84f}, {x + 1.10f, 3.12f, -23.78f}, vec3(0.75f, 0.66f, 0.53f));
        for (int j = 0; j < 2; ++j) {
            const float y = bar::kShelfTops[std::size_t(j)] - 0.055f;
            box(f[Finish::InteriorWood], {x - bar::kShelfHalf, y, bar::kShelfBack},
                {x + bar::kShelfHalf, y + 0.055f, bar::kShelfFront});
            if (i != 2) continue;
            for (int k = 0; k < 4; ++k) {
                // The products are rounded on their own: a vase near x = 0 moved by a few nanometres with how the
                // compiler folded this loop (a product folded at compile time, or fused into the sum at run time).
                const float step = 0.47f * k, lean = 0.13f * grain(j, k);
                const float px = x - 0.88f + step + lean;
                const float h = 0.20f + 0.23f * grain(i * 4 + k, j);
                const float r = 0.06f + 0.05f * grain(k + i, j + 8);
                const std::array profile{vec2(r * 0.70f, 0),         vec2(r * 1.15f, h * 0.30f),
                                         vec2(r * 1.05f, h * 0.53f), vec2(r * 0.48f, h * 0.79f),
                                         vec2(r * 0.46f, h),         vec2(r * 0.36f, h - 0.004f)};
                const bool stoneware = (i + k + j) % 3 != 0;
                lathePoints(f[stoneware ? Finish::Coping : Finish::Glass], {px, y + 0.055f, -23.62f}, profile,
                            stoneware ? vec3(0.6f, 0.4f, 0.27f) : vec3(0.74f, 1.24f, 0.89f), 64);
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

    const std::size_t beforeBackBar = triangles();
    // The back bar along the rear wall: a teak cabinet on a dark plinth set back under it, its doors in pairs with
    // a fielded panel and a bronze pull each, under a limestone top with a steel sink let into it and a gooseneck
    // tap behind the sink. The bottles stand in the niches above it (BarFit.cpp).
    {
        using namespace bar;
        constexpr float plinth = kFloor + 0.10f, under = kBackTop - 0.04f, carcass = kBackFront - 0.022f;
        box(f[Finish::Joint], {kBackWest + 0.03f, kFloor, kBackWall}, {kBackEast - 0.03f, plinth, kBackFront - 0.07f});
        box(f[Finish::Timber], {kBackWest, plinth, kBackWall}, {kBackEast, under, carcass}, vec3(0.62f));
        const int doors = 2 * int(std::round((kBackEast - kBackWest) / 1.1f));
        const float width = (kBackEast - kBackWest) / float(doors);
        kit::RodStock stock(24);
        for (int d = 0; d < doors; ++d) {
            const float l = kBackWest + width * float(d) + 0.0015f, r = l + width - 0.003f;
            const vec3 tone(0.80f + 0.16f * grain(d, 41));
            box(f[Finish::Timber], {l, plinth + 0.004f, carcass}, {r, under - 0.004f, kBackFront}, tone);
            box(f[Finish::Timber], {l + 0.07f, plinth + 0.07f, kBackFront},
                {r - 0.07f, under - 0.07f, kBackFront + 0.007f}, tone * 0.93f);
            // The pulls stand by the meeting edges of each pair.
            const float px = d % 2 == 0 ? r - 0.035f : l + 0.035f;
            for (float y : {under - 0.06f, under - 0.22f})
                kit::rod(f[Finish::Bronze], stock, glm::mat4(1), {px, y, kBackFront}, {px, y, kBackFront + 0.028f},
                         0.0055f, vec3(1));
            kit::rod(f[Finish::Bronze], stock, glm::mat4(1), {px, under - 0.24f, kBackFront + 0.028f},
                     {px, under - 0.04f, kBackFront + 0.028f}, 0.0075f, vec3(1));
        }
        // The top in four pieces around the sink's opening, its front 25 mm proud of the doors.
        const float west = kBackWest - 0.015f, east = kBackEast + 0.015f, front = kBackFront + 0.025f;
        const float sl = kSink.x - kSinkHalf.x, sr = kSink.x + kSinkHalf.x, sb = kSink.y - kSinkHalf.y,
                    sf = kSink.y + kSinkHalf.y;
        box(f[Finish::Coping], {west, under, kBackWall}, {sl, kBackTop, front});
        box(f[Finish::Coping], {sr, under, kBackWall}, {east, kBackTop, front});
        box(f[Finish::Coping], {sl, under, kBackWall}, {sr, kBackTop, sb});
        box(f[Finish::Coping], {sl, under, sf}, {sr, kBackTop, front});
        // The sink: a steel well under the opening, its corners rounded, with a drain.
        constexpr float bottom = kBackTop - 0.19f, corner = 0.03f;
        std::vector<vec2> rim;
        for (int c = 0; c < 4; ++c) {
            const vec2 centre(c == 0 || c == 3 ? sr - corner : sl + corner, c < 2 ? sf - corner : sb + corner);
            for (int s = 0; s <= 6; ++s) {
                const float a = 0.5f * kPi * (float(c) + float(s) / 6.0f);
                rim.push_back(centre + corner * vec2(std::cos(a), std::sin(a)));
            }
        }
        for (std::size_t s = 0; s < rim.size(); ++s) {
            const vec2 p = rim[s], q = rim[(s + 1) % rim.size()];
            const vec2 mid = 0.5f * (p + q);
            facingQuad(f[Finish::Steel], {p.x, kBackTop - 0.002f, p.y}, {q.x, kBackTop - 0.002f, q.y},
                       {q.x, bottom, q.y}, {p.x, bottom, p.y}, vec3(kSink.x - mid.x, 0, kSink.y - mid.y));
        }
        floorPolygon(f[Finish::Steel], rim, bottom);
        // The stone fills the opening's corners down to the well's rounded rim.
        for (int c = 0; c < 4; ++c) {
            const vec2 tip(c == 0 || c == 3 ? sr : sl, c < 2 ? sf : sb);
            std::vector<vec2> fill{tip};
            fill.insert(fill.end(), rim.begin() + 7 * c, rim.begin() + 7 * c + 7);
            floorPolygon(f[Finish::Coping], fill, kBackTop);
        }
        // The well's floor is a polygon of the steel's planar mapping; the drain sits on it.
        lathePoints(f[Finish::Joint], {kSink.x, bottom + 0.001f, kSink.y},
                    std::array{vec2(0.002f, 0.0f), vec2(0.030f, 0.0f), vec2(0.033f, 0.002f), vec2(0.002f, 0.003f)},
                    vec3(0.5f), 48);
        lathePoints(f[Finish::Steel], {kSink.x, bottom + 0.003f, kSink.y},
                    std::array{vec2(0.024f, 0.0f), vec2(0.036f, 0.0f), vec2(0.037f, 0.0015f), vec2(0.024f, 0.002f)},
                    vec3(1), 48);
        // The gooseneck: up from a flange behind the sink, over and down into it, with a lever at its foot.
        const float tapZ = kBackWall + 0.085f, rise = 0.33f, reach = 0.10f;
        lathePoints(f[Finish::Steel], {kSink.x, kBackTop, tapZ},
                    std::array{vec2(0.033f, 0.0f), vec2(0.034f, 0.006f), vec2(0.030f, 0.012f), vec2(0.020f, 0.022f),
                               vec2(0.0185f, 0.09f), vec2(0.0125f, 0.105f), vec2(0.002f, 0.106f)},
                    vec3(1), 48);
        std::vector<vec3> neck;
        neck.push_back({kSink.x, kBackTop + 0.10f, tapZ});
        for (int s = 0; s <= 24; ++s) {
            const float a = kPi * float(s) / 24.0f;
            neck.push_back({kSink.x, kBackTop + rise + reach * std::sin(a), tapZ + reach * (1.0f - std::cos(a))});
        }
        neck.push_back({kSink.x, kBackTop + rise - 0.07f, tapZ + 2.0f * reach});
        pipe(f[Finish::Steel], neck, {1, 0, 0}, 0.0105f, 32);
        lathePoints(f[Finish::Steel], {kSink.x, kBackTop + rise - 0.085f, tapZ + 2.0f * reach},
                    std::array{vec2(0.002f, 0.0f), vec2(0.0118f, 0.0f), vec2(0.0125f, 0.002f), vec2(0.0125f, 0.016f),
                               vec2(0.010f, 0.018f)},
                    vec3(1), 32);
        kit::rod(f[Finish::Steel], stock, glm::mat4(1), {kSink.x + 0.018f, kBackTop + 0.06f, tapZ},
                 {kSink.x + 0.11f, kBackTop + 0.085f, tapZ}, 0.006f, vec3(1));
    }

    // The stemware rack over the counter's east end: a teak frame hung from the vault on four bronze rods. Its
    // bronze rails and the glasses hung upside down in their slots are BarFit.cpp's.
    const std::size_t beforeRack = triangles();
    {
        using namespace bar;
        const float web = kRackWebTop;
        const auto timber = [&](vec3 a, vec3 b, float width, float depth) {
            kit::append(f[Finish::Timber], kit::beam(a, b, width, depth), kit::spanFrame(a, b), vec3(0.95f));
        };
        for (float z : {kRackBack + 0.022f, kRackFront - 0.022f})
            timber({kRackWest - 0.035f, web + 0.03f, z}, {kRackEast + 0.035f, web + 0.03f, z}, 0.044f, 0.06f);
        for (float x : {kRackWest + 0.006f, kRackEast - 0.006f})
            timber({x, web + 0.027f, kRackBack + 0.044f}, {x, web + 0.027f, kRackFront - 0.044f}, 0.034f, 0.054f);
        // The soffit of the vault over the rack (roofBay's facets): its height at x.
        const auto soffit = [](float x) {
            const float mid = x < -3.0f ? -5.5f : x < 2.0f ? -0.5f : 4.5f;
            const float u = std::clamp((x - mid + 2.5f) / 5.0f, 0.0f, 1.0f) * 24.0f;
            const float i = std::floor(std::min(u, 23.0f));
            const float a = std::sin(i / 24.0f * kPi), b = std::sin((i + 1.0f) / 24.0f * kPi);
            return 3.83f + 0.88f * std::lerp(a, b, u - i);
        };
        kit::RodStock stock(24);
        for (float x : {kRackWest - 0.012f, kRackEast + 0.012f})
            for (float z : {kRackBack + 0.022f, kRackFront - 0.022f}) {
                kit::rod(f[Finish::Bronze], stock, glm::mat4(1), {x, web + 0.06f, z}, {x, soffit(x) + 0.02f, z},
                         0.0065f, vec3(1));
                lathePoints(
                    f[Finish::Bronze], {x, soffit(x) - 0.012f, z},
                    std::array{vec2(0.002f, 0.0f), vec2(0.020f, 0.0f), vec2(0.024f, 0.004f), vec2(0.024f, 0.03f)},
                    vec3(1), 32);
            }
    }

    const std::size_t afterRack = triangles();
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
        lathePoints(f[Finish::Bronze], lamp, shade, vec3(0.70f, 0.83f, 0.80f));
        lathePoints(f[Finish::Lamp], lamp, diffuser, vec3(1));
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
    notePavilionTriangles(beforeRack - beforeBackBar, afterRack - beforeRack, triangles() - first);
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
            timberPost(f[Finish::Timber], {x, 0.08f, z}, 2.57f, 0.17f, teak);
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
    lathePoints(f[Finish::Bronze], {16.49f, 0, 1.62f}, foot, vec3(0.84f));
    lathePoints(f[Finish::Coping], {16.49f, 0, 1.62f}, top, vec3(0.91f, 0.92f, 0.85f));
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
                lathePoints(mesh, {}, profile, vec3(1));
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

// The contact map (shaders/GardenBeds.h): how far each place on the court's floor is from the nearest thing that
// stands on it, for the dust and dirt that gather in those joints. Everything the fabric has at ankle height
// counts: each triangle is cut by a plane just over each level's floor, and the cut's segment is written into the
// texels around it whose floor is that level. The plantings, where soil comes from, get a channel of their own:
// the beds, the palms' wells that have a kerb and the planters.
Result<TextureId> contactMap(Scene& scene, const Fabric& fabric) {
    constexpr int side = 2048;
    constexpr float cut = 0.06f, reach = SQUALL_CONTACT_REACH;
    constexpr float texel = SQUALL_CONTACT_SIDE / side;
    constexpr vec2 origin{SQUALL_CONTACT_ORIGIN};
    constexpr std::array levels{court::kDeck, court::kTerrace, court::kNorth};
    // Which level's floor each texel shows (255: a tread, a place outside the court).
    std::vector<std::uint8_t> floors(std::size_t(side) * side, 255);
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const float floor = court::floorAt(origin + (vec2(x, y) + 0.5f) * texel);
            for (std::size_t l = 0; l < levels.size(); ++l)
                if (floor == levels[l]) floors[std::size_t(y) * side + x] = static_cast<std::uint8_t>(l);
        }
    }
    std::vector<float> any(std::size_t(side) * side, reach), planting(any);
    const auto write = [&](std::vector<float>& map, int level, vec2 lo, vec2 hi, auto&& distance) {
        const auto first = glm::max(glm::ivec2(glm::floor((lo - reach - origin) / texel)), glm::ivec2(0));
        const auto last = glm::min(glm::ivec2(glm::ceil((hi + reach - origin) / texel)), glm::ivec2(side - 1));
        for (int y = first.y; y <= last.y; ++y) {
            for (int x = first.x; x <= last.x; ++x) {
                const std::size_t at = std::size_t(y) * side + x;
                if (level >= 0 && floors[at] != level) continue;
                map[at] = std::min(map[at], distance(origin + (vec2(x, y) + 0.5f) * texel));
            }
        }
    };
    for (std::size_t i = 0; i < kCount; ++i) {
        if (i == static_cast<std::size_t>(Finish::Litter)) continue;
        const MeshData& mesh = fabric.meshes[i];
        for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
            const std::array<vec3, 3> corner{mesh.vertices[mesh.indices[t]].position,
                                             mesh.vertices[mesh.indices[t + 1]].position,
                                             mesh.vertices[mesh.indices[t + 2]].position};
            const float low = std::min({corner[0].y, corner[1].y, corner[2].y});
            const float high = std::max({corner[0].y, corner[1].y, corner[2].y});
            for (std::size_t l = 0; l < levels.size(); ++l) {
                const float plane = levels[l] + cut;
                if (low >= plane || high < plane) continue;
                std::array<vec2, 2> ends{};
                int found = 0;
                for (int k = 0; k < 3 && found < 2; ++k) {
                    const vec3 p = corner[k], q = corner[(k + 1) % 3];
                    if ((p.y < plane) == (q.y < plane)) continue;
                    const vec3 c = glm::mix(p, q, (plane - p.y) / (q.y - p.y));
                    ends[found++] = {c.x, c.z};
                }
                if (found < 2) continue;
                const vec2 from = ends[0], along = ends[1] - ends[0];
                const float length2 = std::max(glm::dot(along, along), 1e-12f);
                write(any, int(l), glm::min(ends[0], ends[1]), glm::max(ends[0], ends[1]), [&](vec2 p) {
                    return glm::distance(p, from + along * std::clamp(glm::dot(p - from, along) / length2, 0.0f, 1.0f));
                });
            }
        }
    }
    // The outline of a rectangle with rounded corners.
    const auto rounded = [&](vec2 low, vec2 high, float r) {
        const vec2 centre = 0.5f * (low + high), half = 0.5f * (high - low);
        write(planting, -1, low, high, [=](vec2 p) {
            const vec2 q = glm::abs(p - centre) - half + r;
            return std::abs(glm::length(glm::max(q, vec2(0))) + std::min(std::max(q.x, q.y), 0.0f) - r);
        });
    };
    const auto ring = [&](vec2 centre, float radius) {
        write(planting, -1, centre - radius, centre + radius,
              [=](vec2 p) { return std::abs(glm::distance(p, centre) - radius); });
    };
    for (const GardenBed& bed : kGardenBeds)
        rounded(bed.low + SQUALL_BED_WALL_INSET, bed.high - SQUALL_BED_WALL_INSET, bed.corner - SQUALL_BED_WALL_INSET);
    for (const court::Planter& p : court::kPlanters) {
        rounded(p.low, p.high, 0.0f);
        if (p.bastion > 0.0f) ring(p.bastionCentre, p.bastion);
    }
    for (const vec3& well : kPalmWells) {
        // A well that a planter has taken in has no kerb of its own.
        const vec2 centre(well.x, well.z);
        const bool planted = std::any_of(court::kPlanters.begin(), court::kPlanters.end(), [&](const auto& p) {
            return rectOf(p).holds(centre) || (p.bastion > 0.0f && glm::distance(centre, p.bastionCentre) < p.bastion);
        });
        if (!planted) ring(centre, kPalmWellRadius);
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
    // How the stone's shader finds the depth under a wall's cap from a face's v (shaders/stone.hlsl): the beds'
    // walls are mapped by the height, 0.68 to a metre.
    materials[static_cast<std::size_t>(Finish::Paving)].params[0] = {1.0f / 0.68f, SQUALL_BED_WALL_TOP, 0, 0};
    auto mulch = loadFinish(scene, "mulch");
    if (!mulch) return Error{mulch.error()};
    materials[static_cast<std::size_t>(Finish::Soil)].textures = *mulch;
    auto plaster = loadFinish(scene, "plaster");
    if (!plaster) return Error{plaster.error()};
    materials[static_cast<std::size_t>(Finish::Plaster)].textures = *plaster;
    // The rendered masonry of the court's walls: the same lime render, a metre of it to a metre of wall, with the
    // court's dirt at its foot (the contact map) and the rain on it.
    auto& masonry = materials[static_cast<std::size_t>(Finish::Masonry)];
    masonry = {.baseColor = {2.4f, 2.6f, 2.95f, 1},
               .roughness = 0.9f,
               .textures = *plaster,
               .name = "Rendered garden walls",
               .puddles = 0.4f};
    masonry.surface = *wetPaving;
    masonry.textures[3] = *contact;
    // The runs under its copings come in groups (params[0].z).
    masonry.params[0] = {1.0f, 0.0f, 1.0f, 0};
    for (auto& v : fabric[Finish::Plaster].vertices) {
        v.uv /= 0.68f; // The photographed patch is one metre wide.
        if (std::abs(v.normal.y) > 0.65f) continue;
        // Damp rises from the floor a wall stands on: the court's floor there, or the ground outside it.
        const vec2 place(v.position.x, v.position.z);
        const float floor = court::inside(place) ? court::floorAt(place) : 0.0f;
        const float nearFoot = 1.0f - glm::smoothstep(0.27f, 1.18f, v.position.y - floor);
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
