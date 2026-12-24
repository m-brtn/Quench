#include "Vegetation.h"

#include "Court.h"
#include "Finish.h"

#include <quench/core/Log.h>
#include <quench/render/MeshBuilder.h>
#include <quench/render/Renderer.h>

#include <squall_palms_shaders.h>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <numbers>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

namespace squall {
namespace {
using namespace quench;
using glm::vec2;
using glm::vec3;
using render::MeshData;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kCrownHeight = 9.0f;
constexpr vec3 kUp{0, 1, 0};

class Random {
public:
    explicit Random(std::uint32_t seed) : m_state(seed) {}
    float between(float lo, float hi) {
        m_state = 1664525u * m_state + 1013904223u;
        return lo + (hi - lo) * static_cast<float>(m_state >> 8) / 16777216.0f;
    }

private:
    std::uint32_t m_state;
};

vec3 outward(float azimuth) { return {std::cos(azimuth), 0.0f, std::sin(azimuth)}; }

std::uint32_t vertex(MeshData& mesh, vec3 p, vec3 n, vec3 color, vec2 bend) {
    auto index = static_cast<std::uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back({.position = p, .normal = n, .uv = bend, .color = {color, 1}});
    return index;
}

struct Ring {
    vec3 center;
    float radius;
    vec3 color;
    vec2 bend;
};

// A continuous tube avoids gaps at the knuckles of a curved midrib or a tapered branch.
void tube(MeshData& mesh, const std::vector<Ring>& rings, unsigned sides) {
    auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    const vec3 axis = glm::normalize(rings.back().center - rings.front().center);
    const vec3 reference = std::abs(axis.y) > 0.85f ? vec3{0, 0, 1} : kUp;
    for (std::size_t i = 0; i < rings.size(); ++i) {
        const Ring& ring = rings[i];
        const vec3 direction =
            glm::normalize(rings[std::min(i + 1, rings.size() - 1)].center - rings[i == 0 ? i : i - 1].center);
        const vec3 a = glm::normalize(glm::cross(direction, reference));
        const vec3 b = glm::cross(a, direction);
        for (unsigned j = 0; j < sides; ++j) {
            const float angle = (2 * kPi / sides) * j;
            const vec3 n = a * std::cos(angle) + b * std::sin(angle);
            vertex(mesh, ring.center + ring.radius * n, n, ring.color, ring.bend);
            if (i == 0) continue;
            const std::uint32_t base = first + static_cast<std::uint32_t>(i - 1) * sides;
            const std::uint32_t v = base + j;
            const std::uint32_t w = base + (j + 1) % sides;
            mesh.indices.insert(mesh.indices.end(), {v, v + sides, w + sides, v, w + sides, w});
        }
    }
}

void face(MeshData& mesh, std::uint32_t a, std::uint32_t b, std::uint32_t c) {
    mesh.indices.insert(mesh.indices.end(), {a, b, c});
    const vec3 normal = glm::cross(mesh.vertices[b].position - mesh.vertices[a].position,
                                   mesh.vertices[c].position - mesh.vertices[a].position);
    for (const auto i : {a, b, c}) mesh.vertices[i].normal += normal;
}

// detail 0..2: the whole stipe, half its faces around and along, a third.
vec3 palmStem(MeshData& mesh, Random& random, int detail) {
    const vec3 lean = outward(random.between(0, 2 * kPi)) * random.between(0.85f, 2.7f);
    const vec3 hook = glm::cross(kUp, lean) * random.between(-.72f, .72f);
    const float girth = random.between(0.115f, 0.183f);
    const auto center = [lean, hook](float t) {
        return lean * ((1.0f - t) * (1.0f - t) - 0.34f * std::sin(kPi * t)) +
               hook * (.6f * std::sin(kPi * t) - .28f * std::sin(2 * kPi * t)) + kUp * (kCrownHeight * t);
    };
    const int sides = std::array{22, 12, 8}[detail];
    const int segments = std::array{67, 34, 17}[detail];
    // A coconut has a root bole, a taper that continues well past eye height, and a small collar
    // where living leaf bases wrap the neck. Vary its profile independently of the crown's seed.
    Random wood(std::bit_cast<std::uint32_t>(girth));
    const float shoulder = wood.between(.74f, .98f);
    const float rootSpread = wood.between(.53f, .80f);
    const float matureNeck = wood.between(.75f, .86f);
    const float groovePhase = wood.between(0.f, 2 * kPi);
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    float length = 0;
    vec3 last = center(-1.f / segments);
    for (int i = -1; i <= segments; ++i) {
        const float t = float(i) / segments;
        const float h = std::max(t, 0.0f);
        const vec3 position = center(t);
        length += glm::distance(last, position);
        last = position;
        const vec3 along = glm::normalize(center(t + .001f) - center(t - .001f));
        const vec3 a = glm::normalize(glm::cross(along, vec3(0, 0, 1)));
        const vec3 b = glm::cross(a, along);
        const float collar = glm::smoothstep(.89f, .985f, h);
        const float radius =
            girth * (matureNeck + shoulder * std::pow(1 - h, 1.48f) + rootSpread * std::exp(-9 * h) + .19f * collar);
        const float neck = std::clamp((t - .88f) / .12f, 0.0f, 1.0f);
        const vec3 tint = glm::mix(vec3(.84f, .85f, .81f), vec3(.62f, .73f, .48f), neck);
        for (int j = 0; j <= sides; ++j) {
            const float u = float(j) / sides, angle = 2 * kPi * u;
            const vec3 n = a * std::cos(angle) + b * std::sin(angle);
            const float flutes = .037f * std::exp(-8 * h) * std::cos(5 * angle + groovePhase + 5 * h);
            const float oval = .032f * std::cos(2 * angle + groovePhase + 1.7f * h);
            // The duplicated closing meridian carries u=1. A square photographed swatch wraps once around
            // the trunk and repeats after about the same distance up the shaft; +v runs toward the roots.
            const auto v = vertex(mesh, position + n * (radius * (1 + oval) + flutes), n, tint,
                                  {512 + u, -length / (2 * kPi * girth)});
            if (i >= 0 && j) {
                const auto old = v - (sides + 1);
                mesh.indices.insert(mesh.indices.end(), {old - 1, v - 1, v, old - 1, v, old});
            }
        }
    }
    // Use the sloping surface for lighting on the root flare. Share the tangent frame across the UV seam.
    const int ringCount = segments + 2;
    const auto point = [&](int row, int column) {
        return mesh.vertices[first + row * (sides + 1) + (column + sides) % sides].position;
    };
    for (int row = 0; row < ringCount; ++row) {
        for (int j = 0; j <= sides; ++j) {
            auto& v = mesh.vertices[first + row * (sides + 1) + j];
            const vec3 tangent = glm::normalize(point(row, j + 1) - point(row, j - 1));
            const vec3 along = point(std::min(row + 1, ringCount - 1), j) - point(std::max(row - 1, 0), j);
            v.normal = glm::normalize(glm::cross(along, tangent));
            v.tangent = {tangent, -1.0f};
        }
    }
    return lean;
}

// Each pinna retains the original attachment, outline profile and endpoint. Its hinge, folds and wear
// use a private seed, so detailing one leaflet never changes the growth or the wind phase of its neighbours.
// `level` 0: ten stations along it, a crest and two flanks; 1: five stations, one fold; 2: five stations and
// 3: three, each with its two flanks lit on their own as at level 0 (a lighter plant's pinnae,
// Vegetation::chooseDetail).
void pinna(MeshData& mesh, vec3 origin, vec3 offset, vec3 bow, float width, float fold, vec3 color, float attachment,
           int level) {
    const bool distant = level > 0, split = level != 1;
    Random details(std::bit_cast<std::uint32_t>(origin.x) * 2246822519u ^
                   std::bit_cast<std::uint32_t>(origin.z) * 3266489917u ^ std::bit_cast<std::uint32_t>(offset.y));
    const float knee = details.between(.34f, .54f), second = details.between(.68f, .80f);
    const bool folded = details.between(0, 1) < .20f;
    const float dip = (folded ? details.between(-1.15f, -.67f) : details.between(-.43f, .36f)) * width;
    const float secondDip = details.between(0, 1) < .22f ? details.between(.17f, .51f) * width : 0.0f;
    const float roll = details.between(-.58f, .58f);
    const float twist = details.between(-.47f, .47f);
    const float crease = fold * details.between(.47f, 1.08f);
    const float wornEdge = details.between(0, 1) < .12f ? (roll < 0 ? -1.0f : 1.0f) : 0.0f;
    const vec3 tint = color * glm::mix(vec3(.92f, .99f, 1.06f), vec3(1.11f, 1.01f, .85f), details.between(0, 1));
    const vec3 side = glm::normalize(glm::cross(kUp, offset));
    // Sample both shoulders and the hinge. Most pinnae flex gently; an occasional older blade carries
    // a lasting crease. The tissue returns to its original axis gradually beyond the bend.
    const std::array stations{0.f,          .12f,   knee - .17f,    knee - .085f, knee,
                              knee + .075f, second, second + .065f, .91f,         .97f};
    const auto hinge = [](float t, float pivot, float rise, float release) {
        const float v = std::max(0.f, 1 - std::abs(t - pivot) / (t < pivot ? rise : release));
        return v * v * (2 - v);
    };
    constexpr std::array lowStations{0.f, .26f, .54f, .80f, .94f};
    constexpr std::array coarseStations{0.f, .5f, .92f};
    const auto rows = level >= 3 ? std::span<const float>(coarseStations)
                      : distant  ? std::span<const float>(lowStations)
                                 : std::span<const float>(stations);
    constexpr std::array detailedColumns{-1.f, -.52f, 0.f, 0.f, .52f, 1.f};
    constexpr std::array lowColumns{-1.f, 0.f, 1.f};
    constexpr std::array splitColumns{-1.f, 0.f, 0.f, 1.f};
    const auto across = !distant ? std::span<const float>(detailedColumns)
                        : split  ? std::span<const float>(splitColumns)
                                 : std::span<const float>(lowColumns);
    const unsigned crest = distant ? 2 : 3;                    // the second of the crest's two columns
    const auto columns = static_cast<unsigned>(across.size()); // duplicate crest for distinct flank normals
    const auto start = static_cast<std::uint32_t>(mesh.vertices.size());
    for (unsigned row = 0; row < rows.size(); ++row) {
        const float t = rows[row];
        const float a = hinge(t, knee, .24f, .27f);
        const float b = hinge(t, second, .14f, .17f);
        const float notch = std::max(0.f, 1 - std::abs(t - second) / .058f);
        const vec3 along = glm::normalize(offset + bow * (4 - 8 * t));
        const vec3 normal = glm::normalize(glm::cross(along, side));
        const vec3 center = origin + offset * t + bow * (4 * t * (1 - t)) + normal * (dip * a + secondDip * b);
        const float angle = std::sin(kPi * t) * roll + twist * (a - .44f * b);
        const vec3 flank = side * std::cos(angle) + normal * std::sin(angle);
        const vec3 ridge = normal * std::cos(angle) - side * std::sin(angle);
        const float profile = t < .37f   ? glm::mix(.16f, 1.f, t / .37f)
                              : t < .74f ? glm::mix(1.f, .66f, (t - .37f) / .37f)
                                         : .66f * (1 - t) / .26f;
        const float radius = width * profile;
        for (unsigned j = 0; j < across.size(); ++j) {
            const float x = across[j], arc = 1 - std::abs(x);
            const float chip = (wornEdge != 0 && x == wornEdge) ? notch : 0;
            const float rib = crease * arc - (std::abs(x) == .52f ? .047f : 0.f);
            const vec3 pos = center + radius * (flank * x * (1 - .43f * chip) + ridge * rib * (1 + .23f * x * a));
            const vec3 pigment = tint * (.8f + .28f * t) * (.95f - .06f * x + .19f * arc * arc);
            const vec2 uv{t, .5f + .5f * x};
            const vec3 scanTint = glm::mix(pigment, vec3(.22f, .151f, .062f), chip * .46f) / vec3(.054f, .122f, .053f);
            const auto v = vertex(mesh, pos, vec3(0), scanTint, uv);
            // Opaque leaves carry their wind attachment separately from photographic UVs. Their visible
            // and ray-hit materials therefore see the same texture scale, regardless of the crown detail.
            mesh.vertices[v].color.a = 4.f + attachment;
            mesh.vertices[v].tangent = {along, -1.f};
            if (row == 0 || j == 0 || (split && j == crest)) continue;
            face(mesh, v - columns - 1, v - 1, v);
            face(mesh, v - columns - 1, v, v - columns);
        }
    }
    const auto tip = vertex(mesh, origin + offset, vec3(0), tint * 1.10f / vec3(.054f, .122f, .053f), {1, .5f});
    mesh.vertices[tip].color.a = 4.f + attachment;
    mesh.vertices[tip].tangent = {glm::normalize(offset - 4.0f * bow), -1.f};
    for (unsigned k = 0; k + 1 < columns; ++k) {
        if (!split || k + 1 != crest) face(mesh, tip - columns + k, tip, tip - columns + k + 1);
    }
    for (auto i = start; i <= tip; ++i) mesh.vertices[i].normal = glm::normalize(mesh.vertices[i].normal);
}

// `detail` 0: as grown; 1: each pinna on five stations, its narrow neighbours left out and their share of its rank
// taken by its own width, the rachis on four faces; 2: the pinnae on three stations, the rachis on three faces through
// its ten joints only. The random draws are the same at every detail, so the fronds keep their places and shapes.
void frond(MeshData& mesh, Random& random, int index, float phi, bool distant, int detail) {
    const bool lower = index < 5;
    const bool young = index >= 14;
    const bool senescent = lower && (index == 0 || (index == 3 && std::cos(phi) > 0));
    const bool torn = lower && random.between(0, 1) < .55f;
    const float lengthLeft = torn ? random.between(.58f, .87f) : 1.0f;
    const float reach = random.between(2.75f, 4.59f) * (young ? 0.62f : 1.0f);
    const float lift = random.between(0.48f, 1.9f);
    const float tipHeight = lower   ? random.between(-3.15f, -1.27f)
                            : young ? random.between(1.0f, 3.0f)
                                    : random.between(-0.9f, 0.8f);
    const float sweep = random.between(-0.89f, 0.89f);
    const vec3 forward = outward(phi);
    const vec3 across = outward(phi + kPi * 0.5f);
    const float azimuth = std::fmod(phi + 2 * kPi, 2 * kPi);
    const float key = std::floor(azimuth * (256.0f / (2 * kPi)));
    const vec3 hub{0, kCrownHeight + random.between(-0.15f, 0.12f), 0};
    const auto spine = [&](float t) {
        return hub + forward * (reach * t) + across * (sweep * t * t) +
               kUp * (lift * std::sin(t * kPi) + tipHeight * t * t);
    };
    const vec3 midrib = senescent ? vec3(0.24f, 0.17f, 0.074f) : vec3(0.22f, 0.265f, 0.083f);
    const vec3 green = senescent ? vec3(0.207f, 0.176f, 0.080f)
                       : young   ? vec3(0.112f, 0.215f, 0.067f)
                                 : vec3(0.054f, 0.122f, 0.053f);
    const vec3 leafColor = green * random.between(0.72f, 1.24f);
    std::vector<float> joints;
    joints.reserve(distant ? 10 : 90);
    for (int i = 0; i <= 9; ++i) joints.push_back(lengthLeft * static_cast<float>(i) / 9);
    const int pairs = distant ? 25 : 39;
    // A damaged segment is usually stripped on one side, a few pinnae together.
    const float stripStart = random.between(.21f, .77f), strippedSide = std::sin(phi) > 0 ? 1.0f : -1.0f;
    for (int j = 0; j < pairs; ++j) {
        for (const float sign : {-1.0f, 1.0f}) {
            if (random.between(0, 1) < (senescent ? 0.24f : 0.034f)) continue;
            const float t = 0.09f + 0.90f * (j + random.between(0, 0.68f)) / pairs;
            if (t > lengthLeft || (torn && sign == strippedSide && t > stripStart && t < stripStart + .19f)) continue;
            const float length = (0.18f + 0.83f * std::pow(std::sin(kPi * t), 0.75f)) * random.between(0.85f, 1.12f);
            // Adjacent pinnae leave each side of the rachis in small groups. They roll and pitch together;
            // the lowermost leaves are heavy and swept back, the immature central ones are still half-folded.
            const float wave = std::sin(19.0f * t + phi + 1.3f * sign);
            const float curl = 0.15f * wave + random.between(-0.06f, 0.06f);
            const float drop = lower   ? random.between(-0.97f, -0.67f)
                               : young ? random.between(-0.26f, 0.18f)
                                       : random.between(-0.69f, -0.23f);
            const vec3 offset = length * (across * (sign * (0.74f - 0.20f * t + 0.08f * wave)) +
                                          forward * (0.30f + 0.30f * t + curl) + kUp * (drop - 0.15f * wave));
            const vec3 bow = length * (kUp * ((young ? 0.30f : 0.18f) + 0.09f * wave) + across * (sign * 0.07f));
            const float width = (distant ? 0.051f : 0.033f) * (0.62f + 0.5f * length);
            joints.push_back(t);
            const vec3 tint = leafColor * random.between(.80f, 1.16f);
            const float narrowWidth = width * (distant ? .76f : .69f);
            // The close leaflets retain the authored shaft; narrow neighbours fill its two ranks.
            // At a distance their groups overlap in projection and the thin ends still break the outline.
            // No new draw from the crown RNG: the original tiering and mature frond spans are identical.
            const int neighbours = (young || (j + index) % 5 == 0) ? 1 : 2;
            if (detail > 0) {
                if (detail == 2) joints.pop_back(); // the rachis through its ten joints only
                pinna(mesh, spine(t), offset, bow, narrowWidth * (1.0f + .45f * float(neighbours)), .47f, tint,
                      key + t * .995f, detail + 1);
                continue;
            }
            pinna(mesh, spine(t), offset, bow, narrowWidth, .47f, tint, key + t * .995f, distant ? 1 : 0);
            for (int k = 1; k <= neighbours; ++k) {
                const float bend = std::sin(3.13f * j + 1.76f * k + phi + sign);
                const float step = (float(k) + .12f * bend) / (neighbours + 1);
                const float next = t + step * .90f / pairs;
                if (next >= lengthLeft || next >= .99f ||
                    (torn && sign == strippedSide && next > stripStart && next < stripStart + .19f))
                    continue;
                joints.push_back(next);
                const float sag = length * (.026f + .042f * bend);
                const vec3 end = offset * (.94f + .055f * bend) - kUp * sag + forward * (.043f * length * bend);
                pinna(mesh, spine(next), end, bow * (.95f + .09f * bend), narrowWidth * (.81f + .12f * bend), .40f,
                      tint * (.94f + .075f * bend), key + next * .995f, 1);
            }
        }
    }
    // Under the nonlinear gust deformation a straight segment can pull away from a leaflet even if
    // their rest positions meet. Give the shaft a ring with the exact root and bend weight of each pinna.
    std::sort(joints.begin(), joints.end());
    joints.erase(std::unique(joints.begin(), joints.end()), joints.end());
    std::vector<Ring> ribs;
    ribs.reserve(joints.size());
    for (float t : joints) {
        const float brokenTip = torn && !distant ? std::clamp((lengthLeft - t) / .045f, .11f, 1.f) : 1.f;
        ribs.push_back({spine(t), .065f * (1.05f - t) * brokenTip, midrib, {key + t * .995f, 0}});
    }
    tube(mesh, ribs, std::array{5u, 4u, 3u}[detail]);
}

// Old leaves leave fibrous boots just under the green crown. A few developing coconuts hang in short
// clusters, giving the connection between the slender trunk and the several-metre crown its true scale.
void crownBase(MeshData& mesh, Random& random, float bearing, int detail) {
    for (int i = 0; i < 19; ++i) {
        const vec3 radial = outward(i * 2.39996f + bearing);
        const vec3 across = glm::cross(kUp, radial);
        const float lift = random.between(0.13f, 0.33f);
        const vec3 base = radial * 0.13f + kUp * (kCrownHeight - 0.66f + 0.60f * i / 19);
        const vec3 joint = base + radial * random.between(0.11f, 0.25f) + kUp * lift;
        const vec3 color = glm::mix(vec3(0.16f, 0.11f, 0.053f), vec3(0.19f, 0.205f, 0.077f), float(i) / 19.0f);
        const auto v = vertex(mesh, base - across * .10f, radial, color, {-1.1f, .94f});
        vertex(mesh, base + across * .10f, radial, color * .92f, {-1.09f, .94f});
        vertex(mesh, joint + across * .07f, radial, color, {-1.09f, .98f});
        vertex(mesh, joint - across * .07f, radial, color * 1.09f, {-1.1f, .98f});
        vertex(mesh, joint + radial * .09f + kUp * .07f, radial, color * 1.03f, {-1.095f, .99f});
        mesh.indices.insert(mesh.indices.end(), {v, v + 1, v + 2, v, v + 2, v + 3, v + 2, v + 4, v + 3});
    }
    const auto fruit = detail >= 2 ? render::sphereMesh(1, 4, 5) : render::sphereMesh(1, 7, 9);
    for (int cluster = 0; cluster < 3; ++cluster) {
        const vec3 radial = outward(bearing + cluster * 2.29f);
        const vec3 stem = kUp * (kCrownHeight - .06f) + radial * .15f;
        const vec3 end = stem + radial * .30f - kUp * random.between(.20f, .40f);
        tube(mesh, {{stem, .034f, {.20f, .20f, .080f}, {-1, .99f}}, {end, .016f, {.16f, .15f, .061f}, {-1, .99f}}},
             detail >= 2 ? 3 : 5);
        for (int i = 0; i < 4; ++i) {
            const vec3 center = end + outward(i * 2.39996f + cluster) * .125f - kUp * (.052f * i);
            const float radius = random.between(.084f, .126f);
            const vec3 color = glm::mix(vec3(.135f, .14f, .048f), vec3(.25f, .205f, .083f), random.between(0, 1));
            const auto offset = static_cast<std::uint32_t>(mesh.vertices.size());
            for (const auto& v : fruit.vertices) {
                vec3 p = v.position;
                p.y *= 1.30f;
                vertex(mesh, center + radius * p, v.normal, color * (1 + .10f * v.position.y), {-1.08f, .99f});
            }
            for (auto index : fruit.indices) mesh.indices.push_back(offset + index);
        }
    }
}

// `detail` 0..2: frond, crownBase and palmStem; the same palm at each.
MeshData palm(std::uint32_t seed, bool distant, int detail, vec3& base, MeshData& stem) {
    Random random(seed);
    MeshData mesh;
    base = palmStem(stem, random, detail);
    const float bearing = random.between(0, 2 * kPi);
    // Golden-angle spacing places young spear leaves above, arching green leaves below them, and a sparse
    // ring of aging leaves under the crown. Gaps and spine directions vary independently of tree rotation.
    const int fronds = static_cast<int>(random.between(16, 22.9f));
    for (int i = 0; i < fronds; ++i) {
        const float phi =
            std::fmod(bearing + static_cast<float>(i) * 2.39996f + random.between(-0.45f, 0.45f), 2 * kPi);
        frond(mesh, random, i, phi, distant, detail);
    }
    crownBase(mesh, random, bearing, detail);
    return mesh;
}

// Outlines measured across four photographed Pachira leaflets in the diffuse/normal/roughness atlas.
// Distances on either side of the scan axis are fractions of that leaflet's length.
struct LeafPrint {
    vec2 base;
    vec2 tip;
    std::array<float, 11> left;
    std::array<float, 11> right;
};
constexpr LeafPrint kPrints[]{
    {{143, 188},
     {99.5f, 24.5f},
     {.002f, .066f, .119f, .159f, .172f, .180f, .171f, .140f, .121f, .067f, .002f},
     {.002f, .036f, .066f, .103f, .112f, .124f, .126f, .112f, .092f, .057f, .005f}},
    {{147, 187},
     {227, 77.5f},
     {.002f, .049f, .097f, .143f, .169f, .173f, .154f, .117f, .103f, .084f, .018f},
     {.002f, .082f, .136f, .184f, .206f, .210f, .204f, .182f, .125f, .073f, .007f}},
    {{141, 191},
     {23, 198},
     {.011f, .062f, .110f, .136f, .146f, .151f, .140f, .110f, .068f, .045f, .022f},
     {.002f, .091f, .176f, .242f, .265f, .269f, .278f, .261f, .220f, .151f, .026f}},
    {{367.5f, 152},
     {305, 23},
     {.002f, .060f, .112f, .154f, .149f, .163f, .159f, .132f, .104f, .069f, .004f},
     {.002f, .020f, .053f, .088f, .105f, .107f, .109f, .093f, .079f, .060f, .002f}},
};

// `detail` 0: eleven stations along the leaflet and five across; 1: six and three; 2: four and three. The random
// draws are the same at every detail.
void scannedLeaf(MeshData& mesh, Random& random, vec3 base, vec3 offset, vec3 tint, float spread, float curl,
                 float fold, float windWeight, int detail) {
    const LeafPrint& print = kPrints[static_cast<int>(random.between(0, 3.999f))];
    const vec2 spine = (print.tip - print.base) / 500.0f;
    const vec2 transverse(-spine.y, spine.x);
    const vec3 axis = glm::normalize(offset);
    const vec3 across = glm::normalize(glm::cross(kUp, axis));
    const vec3 up = glm::cross(axis, across);
    const float length = glm::length(offset);
    const float roll = random.between(-.85f, .85f);
    const float twist = random.between(-1.05f, 1.05f);
    const float sideBend = random.between(-.075f, .075f);
    const auto start = static_cast<unsigned>(mesh.vertices.size());
    const int rows = std::array{11, 6, 4}[detail];
    const int columns = detail == 0 ? 5 : 3;
    for (int row = 0; row < rows; ++row) {
        const float t = float(row) / float(rows - 1);
        const float arch = t * (1 - t);
        const float at = t * 10;
        const int k = std::min(static_cast<int>(at), 9);
        const auto edgeAt = [&](const std::array<float, 11>& e) { return glm::mix(e[k], e[k + 1], at - float(k)); };
        const vec3 center = base + offset * t + (up * curl + across * sideBend) * length * (4 * arch);
        const float angle = roll + twist * (t * t);
        const vec3 edge = across * std::cos(angle) + up * std::sin(angle);
        const vec3 normal = up * std::cos(angle) - across * std::sin(angle);
        for (int j = 0; j < columns; ++j) {
            const float u = columns == 5 ? .5f * float(j - 2) : float(j - 1);
            const float width = u * (u < 0 ? edgeAt(print.left) : edgeAt(print.right));
            const float wavyEdge = .09f * std::sin(15 * t + roll * 3 + u);
            const vec3 p =
                center +
                length * spread * (edge * width + normal * (width * std::abs(u) * wavyEdge - std::abs(width) * fold));
            const vec2 uv = print.base / 500.0f + spine * t + transverse * width;
            const auto index = vertex(mesh, p, vec3(0), tint * (.87f + .13f * t), uv - vec2(6, 0));
            mesh.vertices[index].color.a = windWeight + (.99f - windWeight) * .62f * t;
            if (row > 0 && j > 0) {
                const auto c = static_cast<std::uint32_t>(columns);
                face(mesh, index - c - 1, index - 1, index);
                face(mesh, index - c - 1, index, index - c);
            }
        }
    }
    for (auto i = start; i < mesh.vertices.size(); ++i)
        mesh.vertices[i].normal = glm::normalize(mesh.vertices[i].normal);
}

// A money tree carries a hand of five leaflets on the end of each petiole. The old boughs are brown,
// with ochre nodes and younger tan tips. New flushes hang together, narrower and copper-toned.
// `detail` 0..2: its leaflets (scannedLeaf) and the faces around its wood.
MeshData moneyTree(std::uint32_t seed, int detail) {
    Random random(seed);
    MeshData mesh;
    constexpr vec3 timber{.146f, .105f, .074f}, stem{.179f, .175f, .082f}, bud{.251f, .134f, .076f};
    for (int b = 0; b < 7; ++b) {
        const vec3 way = outward(b * 2.39996f + random.between(-.42f, .42f));
        const vec3 root = way * random.between(.018f, .12f);
        const vec3 knee = root + way * random.between(.24f, .61f) + kUp * random.between(.22f, .51f);
        const vec3 fork = knee + way * random.between(.13f, .38f) + kUp * random.between(.30f, .75f);
        const vec3 leader = fork + way * random.between(.21f, .53f) + kUp * random.between(.24f, .73f);
        tube(mesh,
             {{root, .057f, timber, {-2, 0}},
              {knee, .047f, timber * .78f, {-2, .12f}},
              {fork, .032f, timber * 1.18f, {-2, .36f}},
              {leader, .009f, stem, {-2, .64f}}},
             std::array{8u, 6u, 4u}[detail]);
        for (int shoot = 0; shoot < 7; ++shoot) {
            const vec3 shootDir = outward(random.between(0, 2 * kPi));
            const float height = random.between(.06f, 1.0f);
            const vec3 joint = glm::mix(fork, leader, height);
            const vec3 crook = joint + shootDir * random.between(.13f, .34f) + kUp * random.between(-.08f, .15f);
            const vec3 tip = crook + shootDir * random.between(.15f, .40f) + kUp * random.between(.07f, .40f);
            tube(mesh,
                 {{joint, .017f, timber, {-2, .35f}}, {crook, .012f, stem, {-2, .52f}}, {tip, .004f, bud, {-2, .76f}}},
                 std::array{6u, 4u, 3u}[detail]);
            for (int petiole = 0; petiole < 3; ++petiole) {
                const float toward = (petiole + .45f) / 3.0f;
                const vec3 attach = glm::mix(crook, tip, toward);
                const float azimuth = random.between(0, 2 * kPi);
                const vec3 reach = outward(azimuth);
                const float weight = .50f + .25f * toward;
                const vec3 joint2 = attach + reach * random.between(.091f, .16f) + kUp * random.between(.019f, .088f);
                const vec3 fan = joint2 + reach * random.between(.048f, .14f) + kUp * random.between(-.022f, .086f);
                tube(mesh,
                     {{attach, .0065f, stem * .79f, {-2, weight}},
                      {joint2, .005f, stem, {-2, weight + .03f}},
                      {fan, .003f, bud, {-2, weight + .065f}}},
                     detail == 0 ? 5 : 3);
                const bool young = petiole == 2 && random.between(0, 1) < .35f;
                const bool old = !young && random.between(0, 1) < .14f;
                const vec3 pigment = young ? vec3(1.64f, .86f, .65f)
                                     : old ? vec3(1.49f, .82f, .57f)
                                           : vec3(.84f, 1.06f, .95f);
                const float span = random.between(.24f, .48f) * (young ? .69f : 1.0f);
                for (int l = 0; l < 5; ++l) {
                    const float n = float(l - 2) / 2.0f;
                    const vec3 ray = outward(azimuth + n * (young ? 1.0f : 1.70f) + random.between(-.09f, .09f));
                    const vec3 offset = (ray + kUp * random.between(young ? -.78f : -.39f, young ? -.30f : .41f)) *
                                        span * (1 - .40f * std::abs(n));
                    scannedLeaf(mesh, random, fan, offset, pigment * random.between(.72f, 1.15f), young ? .58f : 1.0f,
                                random.between(.04f, .18f), young ? .78f : random.between(-.06f, .35f), weight + .065f,
                                detail);
                }
            }
        }
    }
    render::computeTangents(mesh);
    return mesh;
}

vec3 randomUnit(Random& random) {
    const float y = random.between(-1, 1), azimuth = random.between(0, 2 * kPi), r = std::sqrt(1 - y * y);
    return {r * std::cos(azimuth), y, r * std::sin(azimuth)};
}

vec3 bezier(const std::array<vec3, 4>& c, float t) {
    const float s = 1 - t;
    return s * s * s * c[0] + 3 * s * s * t * c[1] + 3 * s * t * t * c[2] + t * t * t * c[3];
}

// A woody axis through its rings. Their frame is carried along the axis without turning about it, so a limb that
// bends from upright to level keeps even faces. `lobes` ridges the wood around the axis, most at its start: a
// trunk's buttresses and the uneven girth of an old tree.
void branch(MeshData& mesh, std::span<const Ring> rings, unsigned sides, float lobes = 0, float phase = 0) {
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    const vec3 start = glm::normalize(rings[1].center - rings[0].center);
    vec3 a = glm::normalize(glm::cross(start, std::abs(start.y) < .9f ? kUp : vec3(1, 0, 0)));
    for (std::size_t i = 0; i < rings.size(); ++i) {
        const Ring& ring = rings[i];
        const vec3 direction =
            glm::normalize(rings[std::min(i + 1, rings.size() - 1)].center - rings[i == 0 ? 0 : i - 1].center);
        a = glm::normalize(a - direction * glm::dot(a, direction));
        const vec3 b = glm::cross(a, direction);
        const float along = static_cast<float>(i) / static_cast<float>(rings.size() - 1);
        const float ridge = lobes * (1 - along) * (1 - along);
        for (unsigned j = 0; j < sides; ++j) {
            const float angle = (2 * kPi / sides) * j;
            const vec3 n = a * std::cos(angle) + b * std::sin(angle);
            const float girth = 1 +
                                ridge * (.6f * std::cos(3 * angle + phase) + .4f * std::cos(5 * angle + 2 * phase)) +
                                (lobes > 0 ? .05f * std::cos(2 * angle + phase + 3 * along) : 0.0f);
            vertex(mesh, ring.center + ring.radius * girth * n, n, ring.color, ring.bend);
            if (i == 0) continue;
            const std::uint32_t base = first + static_cast<std::uint32_t>(i - 1) * sides;
            const std::uint32_t v = base + j, w = base + (j + 1) % sides;
            mesh.indices.insert(mesh.indices.end(), {v, v + sides, w + sides, v, w + sides, w});
        }
    }
}

// A leaflet of the scanned print on six triangles: its outline at 22, 50 and 78 % of its length, a tenth inside the
// print's edge, so the scan's background never shows. `wide` stretches it across (a sea grape's round blade), and
// it folds up along its midrib by `fold`. Its triangles face `normal`. Every vertex takes `shading`, the outward
// normal of the foliage around it, so thousands of blades shade as one soft volume.
void printLeaf(MeshData& mesh, const LeafPrint& print, vec3 base, vec3 forward, vec3 normal, float length, float wide,
               float fold, vec3 tint, float weight, vec3 shading) {
    const vec2 spine = (print.tip - print.base) / 500.0f;
    const vec2 transverse(-spine.y, spine.x);
    const vec3 side = glm::cross(normal, forward);
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    const auto add = [&](float t, float u) {
        const float row = t * 10;
        const int i = std::min(static_cast<int>(row), 9);
        const auto& edge = u < 0 ? print.left : print.right;
        const float half = .9f * glm::mix(edge[i], edge[i + 1], row - static_cast<float>(i));
        const vec3 p =
            base + length * (forward * t + side * (u * half * wide) + normal * (fold * half * wide * (u * u)));
        const vec2 uv = print.base / 500.0f + spine * t + transverse * (u * half);
        const auto index =
            vertex(mesh, p, glm::normalize(shading + side * (.35f * u)), tint * (.9f + .1f * t), uv - vec2(6, 0));
        mesh.vertices[index].color.a = weight;
    };
    add(0, 0);
    for (const float t : {.22f, .5f, .78f}) {
        add(t, 1);
        add(t, -1);
    }
    add(1, 0);
    const std::uint32_t f = first;
    mesh.indices.insert(mesh.indices.end(), {f, f + 2, f + 1, f + 2, f + 4, f + 3, f + 2, f + 3, f + 1, f + 4, f + 6,
                                             f + 5, f + 4, f + 5, f + 3, f + 6, f + 7, f + 5});
}

const LeafPrint& anyPrint(Random& random) { return kPrints[static_cast<int>(random.between(0, 3.999f))]; }

// A plant's meshes from the whole to the lightest (Vegetation::chooseDetail).
using Details = std::array<MeshData, 3>;

// The foliage of a broadleaf tree sits in clumps around the ends of its branches.
struct Clump {
    vec3 centre;
    float radius;
};

// A broadleaf tree or shrub. Its foliage is planned first, in clumps; the wood grows from the root toward them.
// The clumps are split into groups again and again, a branch leads part of the way to each group and divides
// there, so the limbs bend toward their foliage as a tree grows toward light, and each is as thick as the leaves
// beyond it need (da Vinci's rule: the cross-sections of the branches add up to their parent's).
struct Tree {
    struct LeafSpan {
        std::uint32_t first, count;
        vec3 centre;
        float area;
        float sky = 1.0f; // the share of the sky it sees through the foliage (shade)
    };
    struct WoodSpan {
        std::uint32_t first, count;
        float radius; // at its start
    };
    explicit Tree(std::uint32_t seed) : random(seed) {}

    // The wind pitches the whole plant about its root by this share. A twig and the leaves on it take the same.
    float sway(vec3 p) const {
        const float r = glm::length(vec2(p.x, p.z));
        return std::clamp(
            .03f + .60f * std::pow(std::max(p.y, 0.0f) / height, 1.3f) + .14f * std::min(1.0f, r / spread), 0.0f, .88f);
    }
    float radiusFor(float count) const { return twig * std::pow(count, 1 / 2.2f); }

    void wood(const std::array<vec3, 4>& curve, float from, float to, float lobes = 0, float flare = 0) {
        float length = 0;
        for (int i = 1; i <= 8; ++i) length += glm::distance(bezier(curve, (i - 1) / 8.0f), bezier(curve, i / 8.0f));
        const int segments = std::clamp(static_cast<int>(length / .3f), minSegments, 12);
        std::vector<Ring> rings;
        for (int i = 0; i <= segments; ++i) {
            const float t = static_cast<float>(i) / segments;
            const vec3 p = bezier(curve, t);
            const float radius = glm::mix(from, to, t) * (1 + flare * std::exp(-14 * t));
            // Old wood is grey and blotched with lichen; a young twig is still green-brown.
            const vec3 tint =
                glm::mix(kTwig, bark, std::clamp(radius / .03f, 0.0f, 1.0f)) * random.between(.86f, 1.14f);
            rings.push_back({p, radius, tint, {-2, flex + sway(p)}});
        }
        const unsigned sides = from > .09f ? 11 : from > .035f ? 7 : from > .014f ? 5 : from > .008f ? 4 : 3;
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        branch(mesh, rings, sides, lobes, random.between(0, 2 * kPi));
        woods.push_back({first, static_cast<std::uint32_t>(mesh.vertices.size()) - first, from});
    }

    void leaf(vec3 base, vec3 forward, vec3 normal, float length, float wide, float fold, vec3 tint, vec3 shading) {
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        printLeaf(mesh, anyPrint(random), base, forward, normal, length, wide, fold, tint * tone,
                  flex + sway(base) + .02f, shading);
        leaves.push_back({first, static_cast<std::uint32_t>(mesh.vertices.size()) - first,
                          base + forward * (.5f * length), .22f * length * length * wide});
    }

    // A face toward `toward`, turned to be perpendicular to `forward`.
    static vec3 facing(vec3 forward, vec3 toward) {
        vec3 n = toward - forward * glm::dot(toward, forward);
        if (glm::length(n) < 1e-3f) n = glm::cross(forward, vec3(1, 0, 0));
        return glm::normalize(n);
    }

    // The normal a leaf is shaded with: its own, bent out of its clump and out of the crown.
    vec3 shading(vec3 normal, vec3 at, const Clump& clump) const {
        const vec3 fromClump = glm::normalize(at - clump.centre + kUp * (.5f * clump.radius));
        const vec3 fromCrown = glm::normalize((clump.centre - middle) / extent + kUp * .3f);
        return glm::normalize(normal * .5f + fromClump * .3f + fromCrown * .2f);
    }

    // Splits the clumps of `set` into `k` groups of nearby clumps (k-means from the farthest clumps).
    std::vector<std::vector<int>> split(const std::vector<int>& set, int k) const {
        std::vector<vec3> seeds;
        vec3 mean(0);
        for (const int i : set) mean += clumps[i].centre;
        mean /= static_cast<float>(set.size());
        const auto farthest = [&](auto&& distance) {
            int best = set[0];
            float most = -1;
            for (const int i : set)
                if (const float d = distance(clumps[i].centre); d > most) most = d, best = i;
            return clumps[best].centre;
        };
        seeds.push_back(farthest([&](vec3 p) { return glm::distance(p, mean); }));
        while (static_cast<int>(seeds.size()) < k)
            seeds.push_back(farthest([&](vec3 p) {
                float nearest = 1e9f;
                for (const vec3 s : seeds) nearest = std::min(nearest, glm::distance(p, s));
                return nearest;
            }));
        std::vector<std::vector<int>> groups;
        for (int pass = 0; pass < 6; ++pass) {
            groups.assign(seeds.size(), {});
            for (const int i : set) {
                std::size_t best = 0;
                for (std::size_t s = 1; s < seeds.size(); ++s)
                    if (glm::distance(clumps[i].centre, seeds[s]) < glm::distance(clumps[i].centre, seeds[best]))
                        best = s;
                groups[best].push_back(i);
            }
            for (std::size_t s = 0; s < seeds.size(); ++s) {
                if (groups[s].empty()) continue;
                vec3 sum(0);
                for (const int i : groups[s]) sum += clumps[i].centre;
                seeds[s] = sum / static_cast<float>(groups[s].size());
            }
        }
        std::erase_if(groups, [](const auto& g) { return g.empty(); });
        return groups;
    }

    void grow(vec3 from, vec3 heading, const std::vector<int>& set, int depth, int ways) {
        const float radius = radiusFor(static_cast<float>(set.size()));
        if (set.size() == 1 || depth >= 8) {
            for (const int i : set) {
                const Clump& clump = clumps[i];
                const vec3 go = clump.centre - from;
                const float d = glm::length(go);
                if (d > .05f) {
                    const vec3 dir = go / d;
                    wood({from, from + glm::normalize(heading * .5f + dir * .5f) * (.35f * d),
                          clump.centre - glm::normalize(dir + kUp * .3f) * (.3f * d), clump.centre},
                         std::min(radius, radiusFor(1) * 1.1f), radiusFor(1) * .5f);
                }
                foliage(*this, clump, d > .05f ? go / d : heading);
            }
            return;
        }
        const int k = ways > 0 ? ways : set.size() >= 7 && random.between(0, 1) < .25f ? 3 : 2;
        for (const auto& group : split(set, std::min(k, static_cast<int>(set.size())))) {
            vec3 target(0);
            for (const int i : group) target += clumps[i].centre;
            target /= static_cast<float>(group.size());
            const vec3 go = target - from;
            const float d = glm::length(go);
            if (d < .05f) {
                grow(from, heading, group, depth + 1, 0);
                continue;
            }
            const vec3 dir = go / d;
            const float share = group.size() == 1 ? 1.0f : random.between(.38f, .58f);
            const float length = d * share;
            const vec3 end = from + go * share + kUp * (.06f * length);
            const vec3 gnarl = randomUnit(random) * (.08f * length);
            // A long level limb sags between its fork and the foliage it carries.
            const float level = 1 - std::abs(dir.y);
            const vec3 c1 = from + glm::normalize(heading * .6f + dir * .4f) * (.38f * length) + gnarl;
            const vec3 c2 =
                end - glm::normalize(dir + kUp * .35f) * (.32f * length) - gnarl * .5f - kUp * (.12f * level * length);
            const float childRadius = radiusFor(static_cast<float>(group.size()));
            wood({from, c1, c2, end}, std::min(radius, childRadius * 1.12f), childRadius);
            grow(end, glm::normalize(end - c2), group, depth + 1, 0);
        }
    }

    // Darkens each leaf and the wood by how little of the sky it sees through the foliage: the leaf area is summed
    // in cells of 0.4 m, and rays toward 13 points of the sky are dimmed by the leaves they pass (Beer-Lambert,
    // half of a leaf's area facing a ray on average). A crown is then light at its top and edges and dark inside,
    // as the sky alone would light it. The sun's own shadow is the renderer's.
    void shade() {
        constexpr float kCell = .4f;
        vec3 lo(1e9f), hi(-1e9f);
        for (const auto& v : mesh.vertices) lo = glm::min(lo, v.position), hi = glm::max(hi, v.position);
        lo -= vec3(kCell);
        hi += vec3(kCell);
        const glm::ivec3 size = glm::ivec3((hi - lo) / kCell) + 1;
        std::vector<float> density(static_cast<std::size_t>(size.x) * size.y * size.z, 0.0f);
        const auto cell = [&](vec3 p) -> int {
            const glm::ivec3 c = glm::ivec3((p - lo) / kCell);
            if (c.x < 0 || c.y < 0 || c.z < 0 || c.x >= size.x || c.y >= size.y || c.z >= size.z) return -1;
            return (c.z * size.y + c.y) * size.x + c.x;
        };
        for (const auto& leaf : leaves)
            if (const int c = cell(leaf.centre); c >= 0) density[c] += leaf.area / (kCell * kCell * kCell);
        std::array<vec3, 13> sky;
        std::array<float, 13> weight;
        sky[0] = kUp, weight[0] = 2;
        for (int i = 0; i < 6; ++i) {
            const float a = i * kPi / 3;
            sky[1 + i] = glm::normalize(outward(a) + kUp), weight[1 + i] = 1;
            sky[7 + i] = glm::normalize(outward(a + kPi / 6) + kUp * .2f), weight[7 + i] = .5f;
        }
        const auto visible = [&](vec3 p) {
            float sum = 0, total = 0;
            for (std::size_t d = 0; d < sky.size(); ++d) {
                float optical = 0;
                for (float t = .6f * kCell;; t += kCell) {
                    const int c = cell(p + sky[d] * t);
                    if (c < 0) break;
                    optical += density[c] * kCell;
                }
                sum += weight[d] * std::exp(-.5f * optical);
                total += weight[d];
            }
            return sum / total;
        };
        std::vector<bool> isLeaf(mesh.vertices.size(), false);
        for (auto& leaf : leaves) {
            leaf.sky = visible(leaf.centre);
            const float light = .40f + .60f * leaf.sky;
            for (std::uint32_t i = leaf.first; i < leaf.first + leaf.count; ++i) {
                mesh.vertices[i].color = glm::vec4(vec3(mesh.vertices[i].color) * light, mesh.vertices[i].color.a);
                isLeaf[i] = true;
            }
        }
        for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
            if (!isLeaf[i]) {
                auto& v = mesh.vertices[i];
                v.color = glm::vec4(vec3(v.color) * (.3f + .7f * visible(v.position)), v.color.a);
            }
    }

    // Clump centres in a lumpy dome around `centre`: mostly near its surface, none crowding another.
    void dome(int count, vec3 centre, vec3 radii, vec2 clumpRadius, float lowest) {
        std::array<vec3, 4> lumps;
        for (auto& lump : lumps) lump = randomUnit(random);
        for (int attempt = 0, placed = 0; attempt < count * 30 && placed < count; ++attempt) {
            const vec3 dir = randomUnit(random);
            float bulge = 1;
            for (const vec3 lump : lumps) bulge += .22f * std::pow(std::max(0.0f, glm::dot(dir, lump)), 4.0f);
            const vec3 c = centre + dir * radii * (bulge * std::pow(random.between(.05f, 1.0f), .3f));
            const float r = random.between(clumpRadius.x, clumpRadius.y);
            if (c.y < lowest + .5f * r) continue;
            if (std::any_of(clumps.begin(), clumps.end(),
                            [&](const Clump& o) { return glm::distance(o.centre, c) < .62f * (o.radius + r); }))
                continue;
            clumps.push_back({c, r});
            ++placed;
        }
    }

    std::vector<int> all() const {
        std::vector<int> set(clumps.size());
        for (std::size_t i = 0; i < set.size(); ++i) set[i] = static_cast<int>(i);
        return set;
    }

    // The whole tree and two lighter ones without the leaves deepest in the crown, which see the least of the sky
    // and show least: the lighter keeps the 60 % that see most, a quarter longer, the lightest the 40 % that see most,
    // half again as long, without the twigs under 12 mm (the crowns keep about nine tenths of their leaf area). The
    // crown keeps its lit outer leaves, so its outline and shading; a leaf grows about its base, where it stays on
    // its twig.
    Details finish() {
        shade();
        render::computeTangents(mesh);
        Details out{lighter(.6f, 1.25f, 0.0f), lighter(.4f, 1.5f, .012f), {}};
        out[2] = std::move(out[1]);
        out[1] = std::move(out[0]);
        out[0] = std::move(mesh);
        return out;
    }

    MeshData lighter(float keep, float grow, float thinnest) const {
        constexpr std::uint32_t kDropped = ~0u, kKept = ~0u - 1;
        std::vector<float> skies;
        for (const LeafSpan& leaf : leaves) skies.push_back(leaf.sky);
        std::sort(skies.begin(), skies.end());
        const float least =
            skies.empty()
                ? 0.0f
                : skies[std::min(skies.size() - 1, static_cast<std::size_t>((1 - keep) * float(skies.size())))];
        std::vector<std::uint32_t> remap(mesh.vertices.size(), kKept);
        std::vector<float> scale(mesh.vertices.size(), 1.0f);
        std::vector<std::uint32_t> base(mesh.vertices.size(), 0);
        for (std::size_t i = 0; i < leaves.size(); ++i)
            for (std::uint32_t v = leaves[i].first; v < leaves[i].first + leaves[i].count; ++v) {
                remap[v] = leaves[i].sky >= least ? kKept : kDropped;
                scale[v] = grow;
                base[v] = leaves[i].first;
            }
        for (const WoodSpan& w : woods)
            if (w.radius < thinnest)
                for (std::uint32_t v = w.first; v < w.first + w.count; ++v) remap[v] = kDropped;
        MeshData out;
        for (std::size_t v = 0; v < mesh.vertices.size(); ++v) {
            if (remap[v] == kDropped) continue;
            render::Vertex vertex = mesh.vertices[v];
            const vec3 from = mesh.vertices[base[v]].position;
            if (scale[v] != 1.0f) vertex.position = from + (vertex.position - from) * scale[v];
            remap[v] = static_cast<std::uint32_t>(out.vertices.size());
            out.vertices.push_back(vertex);
        }
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            const std::uint32_t a = remap[mesh.indices[i]], b = remap[mesh.indices[i + 1]],
                                c = remap[mesh.indices[i + 2]];
            if (a == kDropped || b == kDropped || c == kDropped) continue;
            out.indices.insert(out.indices.end(), {a, b, c});
        }
        return out;
    }

    static constexpr vec3 kTwig{.115f, .105f, .062f};
    MeshData mesh;
    Random random;
    float height = 1, spread = 1;
    vec3 bark{.2f};
    vec3 tone{1}; // multiplies the leaf scan: the species' green
    float twig = .025f;
    float flex = 0.0f;   // kFlexible for the court's flowering shrubs (palms.hlsl)
    int minSegments = 1; // the fewest rings a limb or twig is drawn with, less one
    vec3 middle{0}, extent{1};
    std::vector<Clump> clumps;
    std::vector<LeafSpan> leaves;
    std::vector<WoodSpan> woods;
    std::function<void(Tree&, const Clump&, vec3)> foliage;
};

// A straight or gently bent trunk from below the soil to its first fork, flared and buttressed at the root.
vec3 trunk(Tree& tree, vec3 fork, float radius) {
    const vec3 root{0, -.25f, 0};
    const vec3 sideways = randomUnit(tree.random) * vec3(1, 0, 1) * (.06f * fork.y);
    const vec3 c2 = fork - (fork - root) * .3f + sideways;
    tree.wood({root, root + kUp * (.35f * fork.y) - sideways * .5f, c2, fork}, radius * 1.15f, radius * .92f, .16f,
              .55f);
    return glm::normalize(fork - c2);
}

// Colours that multiply the leaf scan: a few old leaves of a tropical almond turn red, orange or yellow.
constexpr vec3 kLeafRed{3.1f, .55f, .30f}, kLeafOrange{3.2f, 1.25f, .30f}, kLeafYellow{2.5f, 2.0f, .55f};

vec3 leafTint(Random& random, float age, float turning) {
    const float pick = random.between(0, 1);
    if (age < .35f && pick < turning)
        return pick < .55f * turning ? kLeafRed : pick < .8f * turning ? kLeafOrange : kLeafYellow;
    // Young leaves are a lighter, yellower green than the old, waxy ones.
    return glm::mix(vec3(1.06f, 1.12f, 1.0f), vec3(1.36f, 1.42f, .96f), age) * random.between(.82f, 1.14f);
}

// A tropical almond (Terminalia catappa), the shade tree of tropical shores. A leaning trunk forks into a few
// limbs, and its foliage lies in loose, nearly level layers that narrow toward the top. The leaves stand in
// rosettes of large obovate blades at the ends of the shoots; a few old ones turn red before they fall.
Details tropicalAlmond(std::uint32_t seed) {
    Tree tree(seed);
    auto& random = tree.random;
    tree.height = random.between(6.2f, 8.6f);
    tree.spread = random.between(3.6f, 4.8f);
    tree.bark = {.21f, .175f, .135f};
    tree.twig = .028f;
    const float height = tree.height, spread = tree.spread;
    // Salt wind from one side trims the crown there and pushes it to the lee.
    const vec3 lee = outward(random.between(0, 2 * kPi));
    const vec3 lean = lee * (height * random.between(.03f, .09f));
    const int layers = random.between(0, 1) < .5f ? 4 : 5;
    const float bottom = height * random.between(.42f, .50f);
    for (int k = 0; k < layers; ++k) {
        const float f = static_cast<float>(k) / static_cast<float>(layers - 1);
        const float y = bottom + (height - .4f - bottom) * std::pow(f, .85f);
        const float reach = spread * (1 - .5f * std::pow(f, 1.4f));
        const int count = static_cast<int>(std::lround(glm::mix(14.0f, 4.0f, f)));
        for (int attempt = 0, placed = 0; attempt < count * 20 && placed < count; ++attempt) {
            const vec3 dir = outward(random.between(0, 2 * kPi));
            const float r = reach * std::sqrt(random.between(.06f, 1.0f)) * (glm::dot(dir, lee) < 0 ? .82f : 1.0f);
            const float size = random.between(.75f, 1.15f) * (1 - .25f * f);
            const vec3 c = lean * (y / height) + dir * r + kUp * (y + random.between(-.28f, .28f) + .12f * r / reach);
            if (std::any_of(tree.clumps.begin(), tree.clumps.end(),
                            [&](const Clump& o) { return glm::distance(o.centre, c) < .62f * (o.radius + size); }))
                continue;
            tree.clumps.push_back({c, size});
            ++placed;
        }
    }
    tree.middle = lean * .7f + kUp * (.5f * (bottom + height));
    tree.extent = {spread, .5f * (height - bottom), spread};
    tree.foliage = [](Tree& t, const Clump& clump, vec3) {
        auto& random = t.random;
        const int rosettes = static_cast<int>(random.between(8, 10.99f));
        for (int j = 0; j < rosettes; ++j) {
            // Rosettes lie in a low dome over the clump: a plate of the layer.
            const float a = random.between(0, 2 * kPi), r = clump.radius * std::sqrt(random.between(.04f, 1.0f)) * .92f;
            const vec3 spot =
                clump.centre + outward(a) * r +
                kUp *
                    (clump.radius * (.16f * (1 - r * r / (clump.radius * clump.radius)) + random.between(-.12f, .12f)));
            t.wood({clump.centre, glm::mix(clump.centre, spot, .35f), glm::mix(clump.centre, spot, .7f) + kUp * .03f,
                    spot},
                   .012f, .006f);
            const vec3 up =
                glm::normalize(kUp * .9f + outward(a) * (.25f * r / clump.radius) + randomUnit(random) * .14f);
            const vec3 e1 = glm::normalize(glm::cross(up, vec3(1, 0, 0)));
            const vec3 e2 = glm::cross(up, e1);
            const int leaves = static_cast<int>(random.between(10, 13.99f));
            const float length = random.between(.29f, .39f);
            const float spin = random.between(0, 2 * kPi);
            for (int i = 0; i < leaves; ++i) {
                // The oldest leaves spread level or droop at the rim; the young ones stand up in the middle.
                const float age = static_cast<float>(i) / static_cast<float>(leaves);
                const float azimuth = spin + i * 2.39996f + random.between(-.2f, .2f);
                const vec3 radial = e1 * std::cos(azimuth) + e2 * std::sin(azimuth);
                const float rise = -.2f + .85f * age * age + random.between(-.14f, .14f);
                const vec3 forward = glm::normalize(radial * std::cos(rise) + up * std::sin(rise));
                const vec3 normal = Tree::facing(forward, up + randomUnit(random) * .3f);
                const vec3 base = spot + radial * .02f;
                t.leaf(base, forward, normal, length * (1 - .35f * age) * random.between(.88f, 1.1f), 1.9f, .12f,
                       leafTint(random, age, .05f), t.shading(normal, base, clump));
            }
        }
    };
    const vec3 fork = lean * random.between(.4f, .55f) + kUp * (height * random.between(.36f, .48f));
    const auto set = tree.all();
    const vec3 heading = trunk(tree, fork, tree.radiusFor(static_cast<float>(set.size())));
    tree.grow(fork, heading, set, 0, random.between(0, 1) < .6f ? 3 : 2);
    return tree.finish();
}

// Sprays of leaves along short shoots that stand out of a clump toward the light. `opposite`: in pairs, each pair
// turned a quarter about the shoot (an Alexandrian laurel); else one by one, turned 137.5 degrees (a sea grape).
void sprays(Tree& t, const Clump& clump, int count, int nodes, bool opposite, vec2 length, float wide, float bronze) {
    auto& random = t.random;
    const vec3 out = glm::normalize((clump.centre - t.middle) / t.extent);
    for (int j = 0; j < count; ++j) {
        const vec3 axis = glm::normalize(randomUnit(random) + out * .8f + kUp * .55f);
        const vec3 tip = clump.centre + axis * vec3(1, .8f, 1) * (clump.radius * random.between(.7f, 1.0f));
        const float shoot = random.between(.26f, .40f);
        const vec3 start = tip - axis * shoot;
        t.wood({clump.centre, glm::mix(clump.centre, start, .5f), start, tip}, .011f, .005f);
        const vec3 a1 = glm::normalize(glm::cross(axis, std::abs(axis.y) < .9f ? kUp : vec3(1, 0, 0)));
        const vec3 a2 = glm::cross(axis, a1);
        float turn = random.between(0, 2 * kPi);
        for (int n = 0; n <= nodes; ++n) {
            const float along = static_cast<float>(n) / static_cast<float>(nodes);
            const vec3 node = glm::mix(start, tip, .25f + .75f * along);
            const int pair = opposite && n < nodes ? 2 : 1;
            for (int s = 0; s < pair; ++s) {
                const float azimuth = turn + s * kPi;
                const vec3 around = a1 * std::cos(azimuth) + a2 * std::sin(azimuth);
                // The tip's leaves point along the shoot; the others stand out at 50 to 70 degrees from it.
                const vec3 forward = n == nodes ? glm::normalize(axis + around * .35f)
                                                : glm::normalize(around * .8f + axis * .55f + kUp * .1f);
                const vec3 normal = Tree::facing(forward, kUp * .7f + out * .5f + randomUnit(random) * .35f);
                const float size = random.between(length.x, length.y) * (n == nodes ? .8f : 1.0f);
                const vec3 tint =
                    n == nodes && random.between(0, 1) < bronze ? vec3(1.9f, .95f, .6f) : leafTint(random, along, 0);
                t.leaf(node + around * .015f, forward, normal, size, wide, .1f, tint, t.shading(normal, node, clump));
            }
            turn += opposite ? kPi / 2 : 2.39996f;
        }
    }
}

// An Alexandrian laurel (Calophyllum inophyllum), the gnarled tree of tropical beaches: a short trunk leans far out
// and forks low into crooked limbs that spread wide under a dense dome of dark, glossy, elliptic leaves.
Details alexandrianLaurel(std::uint32_t seed) {
    Tree tree(seed);
    auto& random = tree.random;
    tree.height = random.between(5.6f, 7.8f);
    tree.spread = random.between(3.4f, 4.6f);
    tree.bark = {.15f, .118f, .088f};
    tree.tone = {.78f, .86f, .80f};
    tree.twig = .025f;
    const float height = tree.height, spread = tree.spread;
    const vec3 lee = outward(random.between(0, 2 * kPi));
    const vec3 lean = lee * (height * random.between(.14f, .30f));
    tree.middle = lean * .8f + kUp * (height * .64f);
    tree.extent = {spread, height * .30f, spread * random.between(.78f, .95f)};
    tree.dome(44, tree.middle, tree.extent, {.65f, .95f}, height * .38f);
    tree.foliage = [](Tree& t, const Clump& clump, vec3) {
        sprays(t, clump, static_cast<int>(t.random.between(10, 12.99f)), 4, true, {.22f, .30f}, 1.45f, 0);
    };
    const vec3 fork = lean * random.between(.25f, .4f) + kUp * (height * random.between(.20f, .32f));
    const auto set = tree.all();
    const vec3 heading = trunk(tree, fork, tree.radiusFor(static_cast<float>(set.size())) * 1.1f);
    tree.grow(fork, heading, set, 0, random.between(0, 1) < .5f ? 3 : 4);
    return tree.finish();
}

// Sea grape (Coccoloba uvifera), the salt-tolerant tree and shrub of tropical dunes: several stems lean out from
// the root and fork, and round leathery leaves sit along the shoots, olive green, some new ones bronze.
Details seaGrape(std::uint32_t seed, bool tree) {
    Tree plant(seed);
    auto& random = plant.random;
    plant.height = tree ? random.between(4.0f, 5.6f) : random.between(1.8f, 2.6f);
    plant.spread = tree ? random.between(2.6f, 3.6f) : random.between(1.4f, 2.0f);
    plant.bark = {.25f, .195f, .145f};
    plant.tone = {1.08f, 1.05f, .78f};
    plant.twig = tree ? .02f : .014f;
    const float height = plant.height, spread = plant.spread;
    const vec3 lean = outward(random.between(0, 2 * kPi)) * (height * random.between(.04f, .12f));
    plant.middle = lean + kUp * (height * (tree ? .62f : .5f));
    plant.extent = {spread, height * (tree ? .36f : .48f), spread};
    if (tree)
        plant.dome(32, plant.middle, plant.extent, {.5f, .75f}, height * .3f);
    else
        plant.dome(18, plant.middle, plant.extent, {.40f, .55f}, .15f);
    plant.foliage = [tree](Tree& t, const Clump& clump, vec3) {
        sprays(t, clump, static_cast<int>(t.random.between(9, 11.99f)), tree ? 6 : 5, false,
               tree ? vec2(.20f, .30f) : vec2(.18f, .27f), 1.9f, .3f);
    };
    const auto set = plant.all();
    plant.grow({0, -.2f, 0}, kUp, set, 0, static_cast<int>(random.between(3, tree ? 5.99f : 6.99f)));
    return plant.finish();
}

struct CanopyExtent {
    float radius = 0, height = 0;
};

CanopyExtent windExtent(const MeshData& mesh) {
    CanopyExtent extent;
    for (const auto& v : mesh.vertices) {
        // palms.hlsl pitches the underplanting by at most 0.31 radians times that vertex's weight.
        // Any wind heading is possible. The pitch contracts one horizontal component and adds y*sin(theta).
        const float r = glm::length(vec2(v.position.x, v.position.z));
        const float weight = v.uv.x < -4 ? v.color.a : v.uv.y; // a scanned leaf keeps it in its colour's alpha
        const float sine = std::sin(.31f * glm::clamp(weight, 0.0f, 1.0f));
        extent.radius = std::max(extent.radius, r + std::abs(v.position.y) * sine);
        extent.height = std::max(extent.height, v.position.y + r * sine + .034f);
    }
    return extent;
}

float footprintDistance(vec3 root, vec2 lo, vec2 hi) {
    const vec2 p(root.x, root.z);
    return glm::distance(p, glm::clamp(p, lo, hi));
}

// `detail` 0..2: its leaves (scannedLeaf).
// `green`: the outer leaves green and only the hearts red, for the small groups among the flowers.
MeshData bromeliads(std::uint32_t seed, int detail, bool green = false, int rosettes = 7, int leaves = 18) {
    Random random(seed);
    MeshData mesh;
    for (int rosette = 0; rosette < rosettes; ++rosette) {
        const vec3 origin = outward(random.between(0, 2 * kPi)) * random.between(0.06f, 0.84f);
        const float scale = random.between(.62f, 1.26f);
        const float mix = random.between(0, 1);
        const vec3 outer = green ? glm::mix(vec3(.55f, 1.12f, .55f), vec3(.78f, 1.08f, .58f), mix)
                                 : glm::mix(vec3(.68f, 1.07f, .76f), vec3(1.69f, .72f, .89f), mix);
        for (int l = 0; l < leaves; ++l) {
            const float age = float(l) / float(leaves - 1);
            const vec3 radial = outward(l * 2.39996f + rosette * .77f + random.between(-.12f, .12f));
            const vec3 offset =
                scale * (radial * random.between(.35f, .65f) * (1 - .88f * age) + kUp * (.09f + .39f * age));
            const vec3 tint = green ? glm::mix(outer, vec3(1.9f, .55f, .62f), std::pow(age, 3.0f))
                                    : glm::mix(outer, vec3(2.16f, .63f, .73f), age * age);
            scannedLeaf(mesh, random, origin, offset, tint * random.between(.81f, 1.15f), .73f, .16f + .13f * (1 - age),
                        -.65f, .10f + .31f * (1 - age), detail);
        }
    }
    render::computeTangents(mesh);
    return mesh;
}
// The root bed of a palm's well, which lies inside the well's kerb (Architecture.cpp builds the kerb). Variation in
// the coarse mulch is geometry and vertex colour, so even the nearest planted island has an irregular soil surface.
MeshData treeWell() {
    MeshData mesh;
    constexpr int sides = 80;
    constexpr vec3 soil{0.065f, 0.042f, 0.024f};
    auto sheet = render::diskMesh(1.205f, sides);
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    for (auto v : sheet.vertices) {
        v.position.y += 0.194f;
        v.color = {soil, 1};
        mesh.vertices.push_back(v);
    }
    for (auto i : sheet.indices) mesh.indices.push_back(first + i);
    Random random(1958);
    for (int i = 0; i < 90; ++i) {
        const vec3 edge = outward(random.between(0, 2 * kPi));
        const vec3 center = outward(random.between(0, 2 * kPi)) * random.between(0.12f, 1.13f) + kUp * 0.198f;
        const vec3 perpendicular = glm::cross(kUp, edge);
        const vec3 end = edge * random.between(0.015f, 0.052f);
        const vec3 flank = perpendicular * random.between(0.007f, 0.020f);
        const vec3 chip = soil * random.between(0.67f, 2.35f);
        const auto a = vertex(mesh, center - end, kUp, chip, {});
        vertex(mesh, center + flank + kUp * 0.005f, kUp, chip * 1.15f, {});
        vertex(mesh, center + end, kUp, chip * 0.88f, {});
        vertex(mesh, center - flank, kUp, chip, {});
        mesh.indices.insert(mesh.indices.end(), {a, a + 2, a + 1, a, a + 3, a + 2});
    }
    return mesh;
}

// How far a plant reaches from its root's axis at each height: for bands of kReachBand from the root up, the
// largest distance from the axis of any of its vertices in the band (at size 1; `root` is where the mesh has its
// root). What stands beside a wall of the court is placed by it.
constexpr float kReachBand = 0.25f;
using Reach = std::array<float, 64>;
void addReach(Reach& reach, const MeshData& mesh, vec3 root = vec3(0)) {
    for (const auto& v : mesh.vertices) {
        const vec3 p = v.position - root;
        const auto band = std::min(static_cast<std::size_t>(std::max(p.y, 0.0f) / kReachBand), reach.size() - 1);
        reach[band] = std::max(reach[band], glm::length(vec2(p.x, p.z)));
    }
}

// The court's retaining wall nearest to a place in the garden: how far it is (m), the court's floor behind it and
// the top of the hedge that stands on it there (y; the floor where no hedge does).
struct Wall {
    float distance = 1e9f;
    float floor = 0.0f;
    float hedgeTop = 0.0f;
};
float segmentDistance(vec2 p, vec2 a, vec2 b) {
    const vec2 edge = b - a;
    return glm::distance(p, a + edge * std::clamp(glm::dot(p - a, edge) / glm::dot(edge, edge), 0.0f, 1.0f));
}
Wall nearestWall(vec2 p) {
    Wall wall;
    const auto& outline = court::kOutline;
    vec2 at(0);
    for (std::size_t i = 0; i < outline.size(); ++i) {
        const vec2 a = outline[i], edge = outline[(i + 1) % outline.size()] - a;
        const vec2 q = a + edge * std::clamp(glm::dot(p - a, edge) / glm::dot(edge, edge), 0.0f, 1.0f);
        if (const float d = glm::distance(p, q); d < wall.distance) {
            // The outline runs counter-clockwise: the court lies on the left of each wall.
            const vec2 inward = glm::normalize(vec2(-edge.y, edge.x));
            wall.distance = d;
            wall.floor = court::floorAt(q + .3f * inward);
            at = q;
        }
    }
    wall.hedgeTop = wall.floor;
    for (const court::HedgeRun& run : court::kHedgeRuns)
        if (segmentDistance(at, run.a, run.b) < 1.6f) wall.hedgeTop = std::max(wall.hedgeTop, run.top());
    return wall;
}

// Whether a plant of that reach and size with its root in the garden's soil stands clear of the court beside that
// wall: under the court's floor its leaves may press against the wall, from the floor to the hedge's top it reaches
// into the hedge's outer half at most (no bough comes through a hedge), over the planters nothing hangs lower than a
// person is tall, and higher up the crown is free to hang over the court's edge.
bool clearOfCourt(const Reach& reach, float size, const Wall& wall) {
    const float floor = wall.floor - court::kGarden, hedge = wall.hedgeTop - court::kGarden + .3f;
    for (std::size_t band = 0; band < reach.size(); ++band) {
        const float low = static_cast<float>(band) * kReachBand * size, high = low + kReachBand * size;
        const float allowed = high < floor ? .5f : low < hedge ? .45f : low < floor + 2.4f ? 1.25f : 1e9f;
        if (reach[band] * size > wall.distance + allowed) return false;
    }
    return true;
}

// A clipped hedge (a small-leaved evergreen kept as a wall of foliage, a ficus or a privet), built as modules that
// stand end to end along a planter (court::kHedgeRuns). A module's frame: x along the run from 0 to `length`, y up
// from the planter's soil, z across about the run's middle line, +z its left face (going from a to b).
//
// It is designed from its lightest detail up. A closed hull of the clipped shape (rounded arrises, a slight
// undercut where the foliage overhangs the coping, lumps, dimples and an uneven clipped top) carries the look of a
// hedge alone: palms.hlsl paints it with small overlapping leaves of the scanned leaf atlas, each with its own
// slope, glints and shade, and a dark interior between them (its vertices are coded uv.x in [400, 500)). Over it a
// shell of real leaves (printLeaf) breaks the surface and the silhouette: dense along the top's arrises and at eye
// height, thinner elsewhere, none on a face that no camera sees. Young shoots stand out of the top and a few strays
// out of the faces, a lighter, yellower green than the old leaves.
//
// The wind only flutters the leaves and shivers the shoots (palms.hlsl: a hedge leaf has its colour's alpha in
// [2, 3), a hedge shoot its uv.y in [2, 3), 2 plus how freely it moves); the hull stands still, so the modules never
// open a gap between them. Where a module meets the next one its surface follows a field shared by every module
// (seamField), so any two variants join without a step, and a flat cap closes it inside the run.
struct HedgeModule {
    float length = 2.4f;
    float width = .9f;
    float height = 1.94f; // the clipped top over the soil
    float coping = .14f;  // y of the planter's coping: the foliage overhangs it a little higher up
    float floor = -.31f;  // y of the floor the faces look onto (where the eye stands)
    // Half the width of its foot at the coping's top on its left and its right: it grows in the soil behind the
    // coping, and further back where flowers grow at its foot.
    float footLeft = .32f, footRight = .32f;
    bool roundA = false, roundB = false; // the ends at x = 0 and x = length: free and rounded, or against a neighbour
    bool left = true, right = true;      // whether the face toward +z (left) and toward -z (right) is seen
    std::uint32_t seed = 1;
};

constexpr float kHedgeArris = .11f;           // the radius of the clipped arrises
constexpr float kHedgeSkirt = .30f;           // how high over the coping's top the foliage reaches its full width
constexpr vec2 kHedgeHullUv{400.228f, .195f}; // the hull's code; less 400 a point inside a leaf of the atlas (ray hits)

float hedgeHash(glm::ivec3 c, std::uint32_t seed) {
    std::uint32_t h = static_cast<std::uint32_t>(c.x) * 73856093u ^ static_cast<std::uint32_t>(c.y) * 19349663u ^
                      static_cast<std::uint32_t>(c.z) * 83492791u ^ seed * 2654435761u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return static_cast<float>(h & 0xffffffu) / 16777216.0f;
}

// Smooth value noise in 3D, -1..1.
float hedgeNoise(vec3 p, std::uint32_t seed) {
    const vec3 f = glm::floor(p);
    const glm::ivec3 i(f);
    vec3 t = p - f;
    t = t * t * (3.0f - 2.0f * t);
    const auto at = [&](int x, int y, int z) { return hedgeHash(i + glm::ivec3(x, y, z), seed); };
    const float x00 = glm::mix(at(0, 0, 0), at(1, 0, 0), t.x), x10 = glm::mix(at(0, 1, 0), at(1, 1, 0), t.x);
    const float x01 = glm::mix(at(0, 0, 1), at(1, 0, 1), t.x), x11 = glm::mix(at(0, 1, 1), at(1, 1, 1), t.x);
    return 2.0f * glm::mix(glm::mix(x00, x10, t.y), glm::mix(x01, x11, t.y), t.z) - 1.0f;
}

class HedgeShape {
public:
    explicit HedgeShape(const HedgeModule& m) : m_m(m) {
        Random random(m.seed * 7919u + 17u);
        // Dimples: where a shoot was cut back hard or a branch died, a hollow into the darker inside.
        const int count = static_cast<int>(m.length * (m.left && m.right ? 2.2f : 1.6f));
        for (int i = 0; i < count; ++i) {
            const bool top = random.between(0, 1) < .25f;
            const float side = random.between(0, 1) < .5f ? 1.0f : -1.0f;
            const float half = .5f * m.width;
            const vec3 c =
                top ? vec3(random.between(.35f, m.length - .35f), m.height, random.between(-half + .15f, half - .15f))
                    : vec3(random.between(.35f, m.length - .35f), random.between(m.coping + .3f, m.height - .25f),
                           side * half);
            m_dimples.push_back({c, random.between(.06f, .11f), random.between(.03f, .06f)});
        }
    }

    // A point of the hull over a point `p` on the faces of its bounding box: the rounded, undercut, displaced shape,
    // and how deep a dimple has sunk it (0..1, for its shade).
    struct Point {
        vec3 position, normal;
        float hollow;
    };
    Point at(vec3 p, vec3 face) const {
        const float r = kHedgeArris, half = .5f * m_m.width;
        const vec3 c{std::clamp(p.x, m_m.roundA ? r : 0.0f, m_m.length - (m_m.roundB ? r : 0.0f)),
                     std::min(p.y, m_m.height - r), std::clamp(p.z, -half + r, half - r)};
        const vec3 d = p - c;
        const float dl = glm::length(d);
        const vec3 n = dl > 1e-5f ? d / dl : face;
        vec3 q = dl > 1e-5f ? c + n * r : p;
        // The foot is drawn in: the hedge grows out of the soil behind the coping, and its clipped faces overhang a
        // dark hollow over the coping. A free end is drawn in as far.
        const float drawn = 1.0f - glm::smoothstep(m_m.coping - .02f, m_m.coping + kHedgeSkirt, q.y);
        const float skirt = std::max(0.0f, half - (q.z > 0.0f ? m_m.footLeft : m_m.footRight)) * drawn;
        q.z *= 1.0f - skirt / half;
        if (m_m.roundA) q.x += skirt * (1.0f - glm::smoothstep(0.0f, .4f, q.x));
        if (m_m.roundB) q.x -= skirt * (1.0f - glm::smoothstep(0.0f, .4f, m_m.length - q.x));
        float hollow = 0.0f;
        const float shift = displacement(q, n, hollow);
        return {q + n * shift, n, hollow};
    }

    // How much of the field shared by all modules a place takes: all of it at an end that meets another module.
    float seam(float x) const {
        const float a = m_m.roundA ? 0.0f : 1.0f - glm::smoothstep(0.0f, .45f, x);
        const float b = m_m.roundB ? 0.0f : 1.0f - glm::smoothstep(0.0f, .45f, m_m.length - x);
        return std::max(a, b);
    }

    const HedgeModule& module() const { return m_m; }

private:
    // Lumps of a few decimetres where the shears left more or less, and finer bumps, over a slow belly of the faces;
    // a clipped top is flatter than the faces, rises and falls by a few centimetres along the run and is lumpier
    // where the young growth stands up.
    static float surface(vec3 q, vec3 n, std::uint32_t seed, float height) {
        const float faces = .022f * hedgeNoise(vec3(q.x * .75f, q.y * .6f, q.z * .3f), seed + 5u) +
                            .026f * hedgeNoise(q * 2.2f, seed) + .012f * hedgeNoise(q * 5.3f, seed + 1u) +
                            .006f * hedgeNoise(q * 11.0f, seed + 2u);
        const float top = .034f * hedgeNoise(vec3(q.x * 1.05f, 0.0f, q.z * .8f), seed + 3u) +
                          .014f * hedgeNoise(vec3(q.x * 2.7f, 0.0f, q.z * 2.4f), seed + 6u) +
                          .008f * hedgeNoise(q * 6.0f, seed + 4u);
        // The top's edge is clipped a little rounder and lower than its middle.
        const float up = glm::smoothstep(.45f, .9f, n.y) * glm::smoothstep(height - .3f, height, q.y);
        return glm::mix(faces, top, up);
    }
    // The field at a module's joined end: a function of (y, z) only, the same for every module.
    static float seamField(vec3 q, vec3 n, float height) { return surface(vec3(0.0f, q.y, q.z), n, 4441u, height); }

    float displacement(vec3 q, vec3 n, float& hollow) const {
        const float own = surface(q, n, m_m.seed, m_m.height);
        float dimple = 0.0f;
        for (const Dimple& d : m_dimples) {
            const float k = std::exp(-glm::dot(q - d.centre, q - d.centre) / (d.radius * d.radius));
            dimple = std::max(dimple, k * d.depth);
        }
        const float s = seam(q.x);
        hollow = std::clamp(dimple / .045f, 0.0f, 1.0f) * (1.0f - s);
        return glm::mix(own - dimple, seamField(q, n, m_m.height), s);
    }

    struct Dimple {
        vec3 centre;
        float radius, depth;
    };
    HedgeModule m_m;
    std::vector<Dimple> m_dimples;
};

// Coordinates along one side of the hull's box from lo to hi, about `step` apart, with `arc` rows in a rounded
// arris at either end and the rows in `extra` added (the undercut's).
std::vector<float> hedgeSamples(float lo, float hi, bool roundLo, bool roundHi, float step, int arc,
                                std::span<const float> extra = {}) {
    std::vector<float> s;
    const float r = kHedgeArris, a = roundLo ? lo + r : lo, b = roundHi ? hi - r : hi;
    if (roundLo)
        for (int k = 0; k < arc; ++k) s.push_back(lo + r * (1 - std::cos(.5f * kPi * float(k) / float(arc))));
    const int n = std::max(1, static_cast<int>(std::round((b - a) / step)));
    for (int k = 0; k <= n; ++k) s.push_back(a + (b - a) * float(k) / float(n));
    if (roundHi)
        for (int k = arc - 1; k >= 0; --k) s.push_back(hi - r * (1 - std::cos(.5f * kPi * float(k) / float(arc))));
    for (const float e : extra)
        if (e > lo && e < hi) s.push_back(e);
    std::sort(s.begin(), s.end());
    s.erase(std::unique(s.begin(), s.end(), [](float x, float y) { return std::abs(x - y) < .012f; }), s.end());
    return s;
}

// The hull at one detail: rows about `step` apart. Its vertices carry the hull's code, a shade of the sky it sees
// and of its hollows, and a lighter, yellower green at the top where the young growth is.
MeshData hedgeHull(const HedgeShape& shape, float step, int arc) {
    const HedgeModule& m = shape.module();
    const float half = .5f * m.width, bottom = -.03f;
    const std::array<float, 6> undercut{m.coping,        m.coping + .04f, m.coping + .09f,
                                        m.coping + .15f, m.coping + .22f, m.coping + .30f};
    const auto xs = hedgeSamples(0.0f, m.length, m.roundA, m.roundB, step, arc);
    const auto ys = hedgeSamples(bottom, m.height, false, true, step, arc, undercut);
    const auto zs = hedgeSamples(-half, half, true, true, step, arc);
    MeshData mesh;
    const auto add = [&](vec3 p, vec3 face) {
        const HedgeShape::Point h = shape.at(p, face);
        const auto index = vertex(mesh, h.position, vec3(0), vec3(1), kHedgeHullUv);
        mesh.vertices[index].color.a = h.hollow; // its shade is set when the normals are known
        return index;
    };
    // A grid over a face of the box: `at(i, j)` gives its point; it faces `face`.
    const auto grid = [&](std::size_t nu, std::size_t nv, auto&& at, vec3 facing) {
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        for (std::size_t j = 0; j < nv; ++j)
            for (std::size_t i = 0; i < nu; ++i) add(at(i, j), facing);
        const auto id = [&](std::size_t i, std::size_t j) { return first + static_cast<std::uint32_t>(j * nu + i); };
        // The winding that faces outward, judged on the box before it is shaped.
        const vec3 e = glm::cross(at(1, 0) - at(0, 0), at(0, 1) - at(0, 0));
        const bool flip = glm::dot(e, facing) < 0;
        for (std::size_t j = 0; j + 1 < nv; ++j)
            for (std::size_t i = 0; i + 1 < nu; ++i) {
                const auto a = id(i, j), b = id(i + 1, j), c = id(i + 1, j + 1), d = id(i, j + 1);
                if (flip) {
                    face(mesh, a, c, b), face(mesh, a, d, c);
                } else {
                    face(mesh, a, b, c), face(mesh, a, c, d);
                }
            }
    };
    grid(xs.size(), ys.size(), [&](std::size_t i, std::size_t j) { return vec3(xs[i], ys[j], half); }, {0, 0, 1});
    grid(xs.size(), ys.size(), [&](std::size_t i, std::size_t j) { return vec3(xs[i], ys[j], -half); }, {0, 0, -1});
    grid(xs.size(), zs.size(), [&](std::size_t i, std::size_t j) { return vec3(xs[i], m.height, zs[j]); }, {0, 1, 0});
    if (m.roundA)
        grid(zs.size(), ys.size(), [&](std::size_t i, std::size_t j) { return vec3(0.0f, ys[j], zs[i]); }, {-1, 0, 0});
    if (m.roundB)
        grid(zs.size(), ys.size(), [&](std::size_t i, std::size_t j) { return vec3(m.length, ys[j], zs[i]); },
             {1, 0, 0});
    // The faces' normals meet where two faces of the box share an edge, so the arrises shade as one smooth surface.
    std::vector<std::pair<glm::ivec3, std::uint32_t>> keys;
    for (std::uint32_t i = 0; i < mesh.vertices.size(); ++i)
        keys.push_back({glm::ivec3(glm::round(mesh.vertices[i].position * 1e4f)), i});
    std::sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) {
        return a.first.x != b.first.x   ? a.first.x < b.first.x
               : a.first.y != b.first.y ? a.first.y < b.first.y
                                        : a.first.z < b.first.z;
    });
    for (std::size_t i = 0; i < keys.size();) {
        std::size_t j = i;
        vec3 sum(0);
        while (j < keys.size() && keys[j].first == keys[i].first) sum += mesh.vertices[keys[j++].second].normal;
        for (std::size_t k = i; k < j; ++k) mesh.vertices[keys[k].second].normal = sum;
        i = j;
    }
    // A flat cap closes an end that meets another module, inside the run: a fan over its cross-section. Its normals
    // are its own (it is not welded to the faces).
    for (const bool atB : {false, true}) {
        if (atB ? m.roundB : m.roundA) continue;
        const float x = atB ? m.length : 0.0f;
        std::vector<vec3> ring;
        for (const float y : ys) ring.push_back({x, y, -half});
        for (const float z : zs) ring.push_back({x, m.height, z});
        for (auto y = ys.rbegin(); y != ys.rend(); ++y) ring.push_back({x, *y, half});
        const vec3 capFacing(atB ? 1.0f : -1.0f, 0.0f, 0.0f);
        const auto centre = vertex(mesh, {x, .5f * m.height, 0.0f}, vec3(0), vec3(1), kHedgeHullUv);
        mesh.vertices[centre].color.a = 0.0f;
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        for (const vec3 p : ring) add(p, capFacing);
        for (std::uint32_t k = 0; k + 1 < ring.size(); ++k)
            atB ? face(mesh, centre, first + k, first + k + 1) : face(mesh, centre, first + k + 1, first + k);
    }
    for (auto& v : mesh.vertices) {
        v.normal = glm::length(v.normal) > 1e-8f ? glm::normalize(v.normal) : kUp;
        const vec3 t = glm::cross(kUp, v.normal);
        v.tangent = glm::vec4(glm::length(t) > 1e-3f ? glm::normalize(t) : vec3(1, 0, 0), 1.0f);
        // The sky it sees: less low down (the court's walls and furniture), less in a hollow, least in the dark
        // undercut over the coping; the young growth on top is lighter and yellower.
        const float y = v.position.y, hollow = v.color.a;
        const float low = .68f + .32f * glm::smoothstep(m.floor, m.height, y);
        const float sky = .80f + .20f * v.normal.y;
        const float foot = .62f + .38f * glm::smoothstep(m.coping, m.coping + .2f, y);
        const vec3 fresh = glm::mix(vec3(1), vec3(1.22f, 1.28f, .88f), glm::smoothstep(m.height - .2f, m.height, y));
        v.color = glm::vec4(fresh * (low * sky * foot * (1.0f - .5f * hollow)), 1.0f);
    }
    return mesh;
}

// A leaf of the hedge's shell or of a shoot, kept for every detail.
struct HedgeLeaf {
    vec3 base, forward, normal, shading, tint;
    float length, flutter;
    int print;
    float keep;        // its rank for the lighter details: the larger, the longer it is kept
    bool rim;          // on the top's arrises, where it makes the silhouette
    float carried = 0; // how freely the shoot it grows on moves where it sits (palms.hlsl), 0 on the shell
};
struct HedgeShoot {
    std::array<vec3, 3> axis;
    bool top;
    std::vector<HedgeLeaf> leaves;
};

void hedgeLeaf(MeshData& mesh, const HedgeLeaf& leaf, float grow) {
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    printLeaf(mesh, kPrints[leaf.print], leaf.base, leaf.forward, leaf.normal, leaf.length * grow, 1.3f, .14f,
              leaf.tint, 2.0f, leaf.shading);
    for (auto i = first; i < mesh.vertices.size(); ++i) {
        const float t = glm::dot(mesh.vertices[i].position - leaf.base, leaf.forward) / (leaf.length * grow);
        mesh.vertices[i].color.a = 2.0f + std::min(.999f, leaf.carried + leaf.flutter * std::clamp(t, 0.0f, 1.0f));
    }
}

// The whole module and two lighter ones. The lighter keeps a little under half of the shell's leaves (most of those
// on the top's arrises and at eye height), a fifth longer, and its hull in coarser rows; the lightest keeps the
// hull in rows about a third of a metre apart and a fringe of leaves along the top's arrises, half again as long.
Details hedgeModule(const HedgeModule& m) {
    const HedgeShape shape(m);
    MeshData fine = hedgeHull(shape, .12f, 3);
    Random random(m.seed * 104729u + 3u);
    const float half = .5f * m.width;
    // Where a leaf's base lies, by area: the shell's density in leaves a square metre on each part of the hull.
    const auto density = [&](vec3 p, vec3 n) -> std::pair<float, bool> {
        // The rim: the top's arrises and the face just under them, not the flat top.
        const bool rim = p.y > m.height - .2f && glm::length(vec2(n.x, n.z)) > .3f;
        const bool seen = n.z > .5f ? m.left : n.z < -.5f ? m.right : true;
        if (rim) return {seen || n.y > .3f ? 225.0f : 0.0f, true};
        if (!seen) return {0.0f, false};
        if (n.y > .7f) return {110.0f, false};
        if (n.y < -.3f || p.y < m.coping + .1f) return {22.0f, false};
        const float above = p.y - m.floor;
        const float eye = glm::smoothstep(.75f, 1.05f, above) * (1.0f - glm::smoothstep(1.75f, 2.1f, above));
        return {120.0f * (1.0f + .5f * eye), false};
    };
    std::vector<HedgeLeaf> shell;
    const auto leafAt = [&](vec3 p, vec3 n, bool rim, float keep) {
        // Leaves stand out of a clipped face at all angles, most of them toward the light; the shoots they grow on
        // point up and out.
        const vec3 up = glm::normalize(kUp - n * glm::dot(kUp, n) + vec3(1e-4f, 0, 0));
        const vec3 side = glm::normalize(glm::cross(n, up));
        const float a = random.between(-kPi, kPi);
        const vec3 along = glm::normalize(up * (std::cos(a) + .7f) + side * std::sin(a));
        const vec3 forward = glm::normalize(along + n * random.between(.15f, .8f));
        const vec3 normal = Tree::facing(forward, n + randomUnit(random) * .55f + kUp * .25f);
        const float fresh = glm::smoothstep(m.height - .25f, m.height, p.y);
        const vec3 tint =
            glm::mix(vec3(.95f, 1.04f, .96f), vec3(1.42f, 1.48f, .92f), fresh * random.between(.4f, 1.0f)) *
            random.between(.84f, 1.12f) * (.66f + .34f * glm::smoothstep(m.floor, m.height, p.y));
        shell.push_back({p - n * .014f, forward, normal, glm::normalize(n * .75f + normal * .25f), tint,
                         random.between(.068f, .10f), random.between(.18f, .34f),
                         static_cast<int>(random.between(0, 3.999f)), keep, rim});
    };
    for (std::size_t i = 0; i + 2 < fine.indices.size(); i += 3) {
        const auto& a = fine.vertices[fine.indices[i]];
        const auto& b = fine.vertices[fine.indices[i + 1]];
        const auto& c = fine.vertices[fine.indices[i + 2]];
        const vec3 e = glm::cross(b.position - a.position, c.position - a.position);
        const float area = .5f * glm::length(e);
        if (area < 1e-7f) continue;
        const vec3 centre = (a.position + b.position + c.position) / 3.0f;
        const vec3 n = glm::normalize(a.normal + b.normal + c.normal);
        if (std::abs(n.x) > .9f && (centre.x < .01f || centre.x > m.length - .01f) &&
            !(centre.x < .01f ? m.roundA : m.roundB))
            continue; // a cap inside the run
        const auto [perSquare, rim] = density(centre, n);
        // A whole number of leaves on average: the fraction is a draw.
        const float expected = perSquare * area;
        int count = static_cast<int>(expected);
        if (random.between(0, 1) < expected - float(count)) ++count;
        for (int k = 0; k < count; ++k) {
            float u = random.between(0, 1), v = random.between(0, 1);
            if (u + v > 1) u = 1 - u, v = 1 - v;
            const vec3 p = a.position + (b.position - a.position) * u + (c.position - a.position) * v;
            const vec3 nn = glm::normalize(a.normal * (1 - u - v) + b.normal * u + c.normal * v);
            if (p.x < -.02f || p.x > m.length + .02f) continue;
            leafAt(p, nn, rim, random.between(0, 1) * (rim ? 1.6f : 1.0f));
        }
    }
    // Young shoots out of the top, and a few strays out of the seen faces, each with its leaves along it.
    std::vector<HedgeShoot> shoots;
    const auto shoot = [&](vec3 from, vec3 heading, float length, bool top) {
        HedgeShoot s;
        s.top = top;
        const vec3 bend = randomUnit(random) * (.25f * length);
        s.axis = {from, from + heading * (.55f * length) + bend * .5f,
                  from + heading * length + bend + kUp * (.08f * length)};
        const int leaves = static_cast<int>(random.between(4, 7.99f));
        float turn = random.between(0, 2 * kPi);
        for (int k = 0; k < leaves; ++k) {
            const float t = .3f + .7f * float(k) / float(leaves - 1);
            const vec3 node = bezier({s.axis[0], s.axis[1], s.axis[1], s.axis[2]}, t);
            const vec3 dir = glm::normalize(s.axis[2] - s.axis[0]);
            const vec3 a1 = glm::normalize(glm::cross(dir, std::abs(dir.y) < .9f ? kUp : vec3(1, 0, 0)));
            const vec3 a2 = glm::cross(dir, a1);
            const vec3 around = a1 * std::cos(turn) + a2 * std::sin(turn);
            turn += 2.39996f;
            const vec3 forward = k == leaves - 1 ? dir : glm::normalize(around * .8f + dir * .6f);
            const vec3 normal = Tree::facing(forward, kUp * .8f + around * .3f + randomUnit(random) * .3f);
            const vec3 tint =
                glm::mix(vec3(1.05f, 1.12f, .98f), vec3(1.5f, 1.5f, .86f), t) * random.between(.88f, 1.1f);
            // The shoot moves .9 t^1.3 at a node (its wood's code below); the leaf a little more toward its tip.
            const float carried = .9f * std::pow(t, 1.3f);
            s.leaves.push_back({node + around * .006f, forward, normal, glm::normalize(normal * .4f + kUp * .6f), tint,
                                random.between(.055f, .085f) * (k == leaves - 1 ? .75f : 1.0f), .12f,
                                static_cast<int>(random.between(0, 3.999f)), 1.0f, true, carried});
        }
        shoots.push_back(std::move(s));
    };
    const int topShoots = static_cast<int>(m.length * random.between(3.6f, 4.6f));
    for (int i = 0; i < topShoots; ++i) {
        const vec3 at{random.between(.1f, m.length - .1f), m.height - .05f, random.between(-half + .12f, half - .12f)};
        shoot(at, glm::normalize(kUp + randomUnit(random) * .45f), random.between(.08f, .24f), true);
    }
    for (const bool leftFace : {true, false}) {
        if (!(leftFace ? m.left : m.right)) continue;
        const float side = leftFace ? 1.0f : -1.0f;
        const int strays = static_cast<int>(random.between(3, 6.99f));
        for (int i = 0; i < strays; ++i) {
            const vec3 at{random.between(.2f, m.length - .2f), random.between(m.coping + .4f, m.height - .3f),
                          side * (half - .06f)};
            shoot(at, glm::normalize(vec3(0, 0, side) + kUp * .6f + randomUnit(random) * .3f),
                  random.between(.12f, .28f), false);
        }
    }
    const auto build = [&](MeshData hull, int level) {
        MeshData leaves;
        const float grow = std::array{1.0f, 1.2f, 1.5f}[level];
        for (const HedgeLeaf& leaf : shell) {
            const bool kept = level == 0   ? true
                              : level == 1 ? leaf.keep > (leaf.rim ? .45f : .58f)
                                           : leaf.rim && leaf.keep > 1.12f;
            if (kept) hedgeLeaf(leaves, leaf, grow);
        }
        for (const HedgeShoot& s : shoots) {
            if (level == 2 && !s.top) continue;
            if (level < 2) {
                const vec3 wood{.14f, .14f, .075f};
                tube(leaves,
                     {{s.axis[0], .0026f, wood * .8f, {-2, 2.0f}},
                      {s.axis[1], .0019f, wood, {-2, 2.0f + .9f * std::pow(.55f, 1.3f)}},
                      {s.axis[2], .0011f, wood * 1.3f, {-2, 2.9f}}},
                     level == 0 ? 4u : 3u);
            }
            for (std::size_t k = 0; k < s.leaves.size(); ++k)
                if (level == 0 || k % 2 == 1) hedgeLeaf(leaves, s.leaves[k], grow);
        }
        render::computeTangents(leaves);
        const auto first = static_cast<std::uint32_t>(hull.vertices.size());
        hull.vertices.insert(hull.vertices.end(), leaves.vertices.begin(), leaves.vertices.end());
        for (const auto i : leaves.indices) hull.indices.push_back(first + i);
        return hull;
    };
    return {build(std::move(fine), 0), build(hedgeHull(shape, .2f, 2), 1), build(hedgeHull(shape, .34f, 2), 2)};
}

// A module of hedge is this long (m) before it is stretched to fill its run, and the length of a typical leaf that
// decides its detail: whole within about 7 m at Foliage High (1080p), the lighter within about 22 m.
constexpr float kHedgeModule = 2.4f, kHedgeLeaf = .2f;
// How far an end of a run that no camera sees reaches past the run's end: into the side of the run it meets at a
// corner, so that no gap opens between them where the clipped faces wave.
constexpr float kHedgeTuck = .06f;

// Flowering plants of the court's planters. Their blossoms are a mesh and an instance of their own (Plant::bloom),
// near white with a darker throat, so that one mesh serves every colour the instance's tint gives it; they are drawn
// with the plain plant material, whose petal branch in palms.hlsl gives them a clean colour and a little of the light
// through them. Their leaves are thin plain blades (uv.x = -3) or the scanned leaflets.
constexpr float kPetal = -3.75f; // uv.x of a petal (palms.hlsl)
constexpr float kBlade = -3.0f;  // uv.x of a thin plain blade
constexpr float kStalk = -2.0f;  // uv.x of plain wood or a stalk
// uv.x of a banana's lamina; its count of lateral veins from the leaf's base over 1000 is added (palms.hlsl).
constexpr float kBananaLamina = -3.48f;
// Added to the wind's weight of the court's flowering plants and banana clumps (uv.y, or a scanned leaf's colour
// alpha): palms.hlsl lets their stalks whip, their twigs toss and their leaves flutter in the gusts.
constexpr float kFlexible = 1.0f;

// A frame across a direction: two unit vectors perpendicular to it and to each other.
std::pair<vec3, vec3> across(vec3 f) {
    const vec3 a = glm::normalize(glm::cross(f, std::abs(f.y) < .9f ? kUp : vec3(1, 0, 0)));
    return {a, glm::cross(f, a)};
}

// A sheet of rows x columns vertices from `at(row, column)` (position, colour), its two triangles a quad wound so that
// the side `up` points to is its front; the normals are summed from the faces and normalized by the caller.
template <class At>
void sheet(MeshData& mesh, int rows, int columns, vec2 code, At&& at) {
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < columns; ++c) {
            const auto [p, color, weight] = at(r, c);
            vertex(mesh, p, vec3(0), color, {code.x, weight});
        }
    const auto id = [&](int r, int c) { return first + static_cast<std::uint32_t>(r * columns + c); };
    for (int r = 0; r + 1 < rows; ++r)
        for (int c = 0; c + 1 < columns; ++c) {
            face(mesh, id(r, c), id(r + 1, c), id(r + 1, c + 1));
            face(mesh, id(r, c), id(r + 1, c + 1), id(r, c + 1));
        }
}

void normalizeFrom(MeshData& mesh, std::size_t first) {
    for (auto i = first; i < mesh.vertices.size(); ++i) {
        auto& n = mesh.vertices[i].normal;
        n = glm::length(n) > 1e-12f ? glm::normalize(n) : kUp;
    }
}

// A petal's code (palms.hlsl): uv.x is kPetal plus a fifth of where across the petal a point lies (-1 to 1), and the
// colour's alpha packs how open to the sky the flower is, in twelfths, with how far along its petal the point lies
// (0 at the throat, 1 at the tip): (twelfths + 0.96 along) / 4.
float petalCode(float sky, float along) {
    return (std::round(std::clamp(sky, 0.0f, 1.0f) * 12.0f) + .96f * std::clamp(along, 0.0f, 1.0f)) / 4.0f;
}
void setAlpha(MeshData& mesh, std::size_t first, float alpha) {
    for (auto i = first; i < mesh.vertices.size(); ++i) mesh.vertices[i].color.a = alpha;
}

// An open hibiscus blossom: five broad overlapping petals that rise out of the throat as a funnel, at about 60
// degrees, open out beyond their middle and turn back a little at their ends, their margins waved and rolled back, a
// dark throat, and the staminal column standing out of it with its anthers and the five stigmas at its end. `radius`
// from its middle to a petal's tip in plan; it faces `f`; `sky` how open to the sky it is (the petal's light,
// palms.hlsl). `detail` 0: each petal on seven rows of five; 1: four rows of four and a plain column; 2: each petal
// two quads.
struct Blossom {
    vec3 at, f;
    float radius, twist, weight, shade, sky;
};
void hibiscusBlossom(MeshData& mesh, const Blossom& b, int detail) {
    const auto [u, v] = across(b.f);
    const auto first = mesh.vertices.size();
    const float R = b.radius;
    const int rows = std::array{7, 4, 3}[detail], columns = std::array{5, 4, 2}[detail];
    // The petal's profile in the plane of its middle line: out from the axis and up along it, by the angle over the
    // plane across f, from about 50 degrees at the claw to a few degrees beyond the middle and -18 at the tip.
    constexpr int kSteps = 24;
    std::array<vec2, kSteps + 1> profile{}, normal{};
    const float length = 1.12f * R;
    for (int i = 0; i <= kSteps; ++i) {
        const float s = float(i) / float(kSteps);
        const float angle =
            glm::radians(glm::mix(60.0f, 8.0f, glm::smoothstep(.2f, .66f, s)) - 26.0f * glm::smoothstep(.66f, 1.0f, s));
        if (i > 0)
            profile[static_cast<std::size_t>(i)] =
                profile[static_cast<std::size_t>(i - 1)] + vec2(std::cos(angle), std::sin(angle)) * (length / kSteps);
        normal[static_cast<std::size_t>(i)] = vec2(-std::sin(angle), std::cos(angle));
    }
    const auto sample = [&](const std::array<vec2, kSteps + 1>& table, float s) {
        const float f = std::clamp(s, 0.0f, 1.0f) * kSteps;
        const auto i = std::min(static_cast<std::size_t>(f), static_cast<std::size_t>(kSteps - 1));
        return glm::mix(table[i], table[i + 1], f - float(i));
    };
    for (int k = 0; k < 5; ++k) {
        // Each petal a little its own: its bearing, its length and how far it opens.
        const float jitter = std::sin(12.9898f * float(k + 1) + 78.233f * b.twist);
        const float a = b.twist + float(k) * 2 * kPi / 5 + .07f * jitter;
        const float reach = 1.0f + .06f * std::sin(5.1f * float(k) + 3.7f * b.twist);
        const vec3 radial = u * std::cos(a) + v * std::sin(a), side = -u * std::sin(a) + v * std::cos(a);
        const float wave = 1.7f * float(k) + b.twist;
        const auto petalFirst = mesh.vertices.size();
        sheet(mesh, rows, columns, {kPetal, 0}, [&](int r, int c) {
            const float s = .05f + .95f * float(r) / float(rows - 1);
            const float x = 2.0f * float(c) / float(columns - 1) - 1.0f;
            // Obovate: narrow at its claw, widest beyond the middle, broad and round at its end; the petals overlap.
            const float e = (s - .66f) / (s < .66f ? .66f : .40f);
            const float half = R * .60f * std::sqrt(std::max(0.0f, 1.0f - e * e)) * (.35f + .65f * s);
            const vec2 at = sample(profile, s) * reach, n2 = sample(normal, s);
            const vec3 up = radial * n2.x + b.f * n2.y; // the petal's inner side
            // Cupped across near the claw; beyond the middle its margins roll back and wave, and one side lies over
            // the next petal.
            float lift = R * (.10f * x * x * (1.0f - s) - .09f * std::pow(std::abs(x), 2.5f) * s * s);
            lift += R * .05f * std::sin(9.0f * s + 3.0f * x + wave) * x * x * s;
            lift += R * .04f * std::max(x, 0.0f) * s;
            lift -= R * .035f * (1.0f - x * x) * glm::smoothstep(.2f, .8f, s); // a shallow groove down its middle
            const vec3 p = b.at + radial * at.x + b.f * at.y + side * (x * half) + up * lift;
            const float throat = glm::smoothstep(.12f, .40f, s);
            const vec3 color = glm::mix(vec3(.24f, .016f, .035f), vec3(1.0f), throat) * (b.shade * (.94f + .06f * s));
            return std::tuple{p, color, b.weight};
        });
        for (int r = 0; r < rows; ++r)
            for (int c = 0; c < columns; ++c) {
                auto& at = mesh.vertices[petalFirst + static_cast<std::size_t>(r * columns + c)];
                at.uv.x = kPetal + .2f * (2.0f * float(c) / float(columns - 1) - 1.0f);
                at.color.a = petalCode(b.sky, .05f + .95f * float(r) / float(rows - 1));
            }
    }
    if (detail < 2) {
        // The column rises out of the funnel and bends a little down with its weight; the anthers stand on its last
        // third.
        const auto columnFirst = mesh.vertices.size();
        const vec3 tip = b.at + b.f * (1.25f * R) - kUp * (.16f * R) + u * (.1f * R);
        const vec3 mid = b.at + b.f * (.7f * R) - kUp * (.03f * R);
        const vec3 pale = vec3(1.0f, .86f, .82f) * b.shade;
        tube(mesh,
             {{b.at + b.f * (.05f * R), .0042f, pale, {kPetal, b.weight}},
              {mid, .0034f, pale, {kPetal, b.weight}},
              {tip, .0026f, pale, {kPetal, b.weight}}},
             detail == 0 ? 6u : 3u);
        if (detail == 0) {
            // Anthers: a loose sleeve of pollen yellow along the column's last third; the stigmas: five red pads.
            const vec3 pollen{1.0f, .82f, .26f};
            tube(mesh,
                 {{glm::mix(mid, tip, .2f), .0035f, pollen, {kPetal, b.weight}},
                  {glm::mix(mid, tip, .55f), .0072f, pollen * .92f, {kPetal, b.weight}},
                  {glm::mix(mid, tip, .86f), .0048f, pollen, {kPetal, b.weight}}},
                 7u);
            const auto [tu, tv] = across(glm::normalize(tip - mid));
            for (int k = 0; k < 5; ++k) {
                const float a = float(k) * 2 * kPi / 5;
                const vec3 out = tu * std::cos(a) + tv * std::sin(a);
                const vec3 pad = tip + out * .006f + glm::normalize(tip - mid) * .004f;
                tube(mesh,
                     {{tip, .0012f, vec3(.5f, .05f, .05f), {kPetal, b.weight}},
                      {pad, .0021f, vec3(.45f, .03f, .05f), {kPetal, b.weight}},
                      {pad + out * .0015f, .0005f, vec3(.45f, .03f, .05f), {kPetal, b.weight}}},
                     3u);
            }
        }
        setAlpha(mesh, columnFirst, petalCode(b.sky, .5f));
    }
    normalizeFrom(mesh, first);
}

// The leaves and wood of a flowering plant from the whole to the lightest, and its blossoms at the same details.
struct Flowering {
    Details plant, blooms;
};

// The twigs of a hibiscus out of a clump: they fork off the branch that arrives at it, one after another along its
// last part, and fan out forward and outward, each bending twice and tapering to about 3 mm. Each carries alternate
// leaves along its outer 70 % and ends in a rosette of young leaves that hides its end; more leaves fill the clump's
// inside, so that the bush is a dense rounded mass and no twig shows past its leaves.
void hibiscusTwigs(Tree& t, const Clump& clump, vec3 heading, int count, vec2 length) {
    auto& random = t.random;
    const vec3 out = glm::normalize((clump.centre - t.middle) / t.extent + kUp * .25f);
    for (int j = 0; j < count; ++j) {
        vec3 axis = glm::normalize(out * .7f + heading * .5f + randomUnit(random) * .5f + kUp * .15f);
        if (glm::dot(axis, heading) < .2f)
            axis = glm::normalize(axis + heading * (.2f - glm::dot(axis, heading)) * 2.0f);
        const float reach = clump.radius * random.between(.85f, 1.1f);
        // Where it forks off: on the arriving branch, up to a third of the clump back.
        const vec3 from = clump.centre - heading * (clump.radius * random.between(0.0f, .35f));
        const vec3 tip = clump.centre + axis * reach;
        const vec3 bendA = randomUnit(random) * (.10f * reach), bendB = randomUnit(random) * (.08f * reach);
        const std::array<vec3, 4> curve{from, from + heading * (.3f * reach) + bendA,
                                        glm::mix(from, tip, .7f) - bendB + kUp * (.05f * reach), tip};
        t.wood(curve, .0055f, .0028f);
        const int nodes = static_cast<int>(random.between(7, 10.99f));
        float turn = random.between(0, 2 * kPi);
        for (int n = 0; n < nodes; ++n) {
            const float along = .3f + .7f * float(n) / float(nodes - 1);
            const vec3 node = bezier(curve, along);
            const vec3 dir = glm::normalize(bezier(curve, std::min(1.0f, along + .04f)) -
                                            bezier(curve, std::max(0.0f, along - .04f)));
            const auto [a1, a2] = across(dir);
            // The last node is the rosette: three young leaves around the end, pointing on along the twig.
            const bool end = n == nodes - 1;
            for (int r = 0; r < (end ? 3 : 1); ++r) {
                const vec3 around = a1 * std::cos(turn) + a2 * std::sin(turn);
                turn += end ? 2 * kPi / 3 : 2.39996f;
                const vec3 forward =
                    end ? glm::normalize(dir + around * .5f) : glm::normalize(around * .75f + dir * .5f + kUp * .1f);
                const vec3 normal = Tree::facing(forward, kUp * .7f + out * .5f + randomUnit(random) * .35f);
                const float size = random.between(length.x, length.y) * (end ? .75f : 1.05f - .15f * along);
                t.leaf(node + around * .005f, forward, normal, size, 1.4f, .12f, leafTint(random, along, 0),
                       t.shading(normal, node, clump));
            }
        }
    }
    for (int j = 0; j < 6; ++j) {
        const vec3 at = clump.centre + randomUnit(random) * (.55f * clump.radius);
        const vec3 forward = glm::normalize(at - clump.centre + out * .4f + randomUnit(random) * .3f);
        const vec3 normal = Tree::facing(forward, kUp * .6f + out * .6f);
        t.leaf(at, forward, normal, random.between(length.x, length.y) * 1.1f, 1.4f, .12f, leafTint(random, .3f, 0),
               t.shading(normal, at, clump));
    }
}

// A hibiscus (Hibiscus rosa-sinensis), the flowering shrub of tropical gardens: a rounded bush of dark glossy leaves
// on many thin curved stems, with large open blossoms seated in its surface on short stalks and a few buds. At size 1
// it is about 1.5 m high and 1.1 m across; `potted`, about 0.9 m high and as far across, fuller and lower, its
// leaves spilling over a pot's rim.
Flowering hibiscus(std::uint32_t seed, bool potted) {
    Tree plant(seed);
    auto& random = plant.random;
    plant.flex = kFlexible;
    plant.minSegments = 4;
    plant.height = potted ? random.between(.85f, .95f) : random.between(1.35f, 1.6f);
    plant.spread = potted ? random.between(.42f, .48f) : random.between(.50f, .60f);
    plant.bark = {.17f, .145f, .10f};
    plant.tone = {.50f, .66f, .48f};
    plant.twig = .0055f;
    plant.middle = kUp * (plant.height * (potted ? .52f : .53f));
    plant.extent = {plant.spread, plant.height * (potted ? .5f : .47f), plant.spread};
    // A planter's bush is leafy down to its foot: its lowest clumps rest on the soil, so that no bare stems show.
    if (potted)
        plant.dome(18, plant.middle, plant.extent, {.15f, .20f}, .06f);
    else
        plant.dome(30, plant.middle, plant.extent, {.16f, .23f}, .10f);
    plant.foliage = [potted](Tree& t, const Clump& clump, vec3 heading) {
        hibiscusTwigs(t, clump, heading, static_cast<int>(t.random.between(potted ? 5.f : 4.f, potted ? 6.99f : 5.99f)),
                      potted ? vec2(.09f, .125f) : vec2(.10f, .14f));
    };
    plant.grow({0, -.1f, 0}, kUp, plant.all(), 0, static_cast<int>(random.between(3, 5.99f)));
    // Blossoms on the crown's surface, most on its upper and outer clumps, each on a short stalk out of the clump;
    // some clumps carry a bud instead, closed and green with the colour showing at its tip.
    std::vector<Blossom> blossoms;
    struct Bud {
        vec3 at, f;
        float weight, sky;
    };
    std::vector<Bud> closed;
    for (const Clump& clump : plant.clumps) {
        const vec3 out = glm::normalize((clump.centre - plant.middle) / plant.extent + kUp * .35f);
        // How open to the sky a flower here is: least low on the bush's sides, most on its top.
        const float height = (clump.centre.y - plant.middle.y) / plant.extent.y;
        const float sky = .3f + .7f * glm::smoothstep(-.9f, .75f, .8f * height + .4f * out.y);
        const int open = random.between(0, 1) < .62f ? 1 : 0;
        const int buds = random.between(0, 1) < .35f ? 1 : 0;
        for (int k = 0; k < open + buds; ++k) {
            const vec3 dir = glm::normalize(out + randomUnit(random) * .45f + kUp * .2f);
            // The stalk comes out of the leaves near the clump's surface: a short pedicel, bent up a little.
            const vec3 from = clump.centre + dir * (clump.radius + random.between(.0f, .02f));
            const vec3 at = clump.centre + dir * (clump.radius + random.between(.05f, .075f));
            plant.wood({from, glm::mix(from, at, .4f), glm::mix(from, at, .75f) + kUp * .008f, at}, .0032f, .0026f);
            const float weight = kFlexible + plant.sway(at) + .02f;
            if (k < open) {
                blossoms.push_back({at, glm::normalize(dir + kUp * .35f + randomUnit(random) * .2f),
                                    random.between(.050f, .064f), random.between(0, 2 * kPi), weight,
                                    random.between(.9f, 1.06f), sky});
            } else {
                closed.push_back({at, glm::normalize(dir + kUp * .5f), weight, sky});
            }
        }
    }
    Flowering out;
    out.plant = plant.finish();
    for (int d = 0; d < 3; ++d) {
        for (const Blossom& b : blossoms) hibiscusBlossom(out.blooms[d], b, d);
        // A bud: its calyx, pale green before the tint (darker in a red plant's), and the furled petals out of it in
        // the blossoms' colour.
        if (d < 2)
            for (const Bud& b : closed) {
                const vec3 calyx{.42f, .6f, .32f}, petals{.95f, .92f, .9f};
                const vec2 code{kPetal, b.weight};
                const auto budFirst = out.blooms[d].vertices.size();
                tube(out.blooms[d],
                     {{b.at, .0035f, calyx, code},
                      {b.at + b.f * .010f, .0085f, calyx, code},
                      {b.at + b.f * .022f, .0080f, glm::mix(calyx, petals, .6f), code},
                      {b.at + b.f * .038f, .0058f, petals, code},
                      {b.at + b.f * .055f, .0012f, petals, code}},
                     d == 0 ? 8u : 5u);
                setAlpha(out.blooms[d], budFirst, petalCode(b.sky, .5f));
            }
        render::computeTangents(out.blooms[d]);
    }
    return out;
}

// A path that bends under its own weight: from `base` along `dir` for `length`, falling by `droop` of its length by
// its end (t from 0 to 1).
vec3 arching(vec3 base, vec3 dir, float length, float droop, float t) {
    return base + dir * (length * t) - kUp * (droop * length * t * t);
}

// A clump of agapanthus (lily of the Nile), the border plant of warm gardens: a mound of 20 to 36 arching, channelled
// strap leaves 35 to 55 cm long in fans from the soil, and stiff stalks over them that carry round heads of trumpet
// flowers on pedicels, each six tepals curving out of a short tube, the outer florets open and the inner still
// buds. At size 1 the mound is about 0.4 m high and 0.8 m across and the stalks 0.7 to 0.95 m high. `stalks` is the
// most stalks it has (two to it). `detail` 0: every leaf on ten rows and four vertices across, every floret six
// tepals; 1: six rows, each floret a plain trumpet; 2: three rows and three across, a third of the leaves left out,
// a floret a single triangle. The random draws are the same at every detail.
Flowering agapanthus(std::uint32_t seed, int stalks) {
    Flowering out;
    for (int detail = 0; detail < 3; ++detail) {
        Random random(seed);
        MeshData& mesh = out.plant[detail];
        MeshData& bloom = out.blooms[detail];
        const int fans = static_cast<int>(random.between(5, 6.99f));
        for (int fan = 0; fan < fans; ++fan) {
            const float psi = float(fan) * 2.39996f + random.between(-.4f, .4f);
            const vec3 fanDir = outward(psi), fanSide = outward(psi + .5f * kPi);
            const vec3 base = fanDir * random.between(.02f, .12f) - kUp * .02f;
            const int leaves = static_cast<int>(random.between(5, 6.99f));
            for (int j = 0; j < leaves; ++j) {
                const float spread = 2.0f * float(j) / float(leaves - 1) - 1.0f;
                const float lean = spread * random.between(.6f, .85f) + random.between(-.12f, .12f);
                const float length = random.between(.44f, .62f) * (1.0f - .12f * std::abs(spread));
                const float width = random.between(.014f, .019f);
                const float droop = .14f + .38f * std::abs(lean) + random.between(0, .12f);
                const vec3 dir = glm::normalize(kUp * std::cos(lean) + fanSide * std::sin(lean) +
                                                fanDir * random.between(.1f, .45f));
                const vec3 color = vec3(.050f, .110f, .036f) * random.between(.85f, 1.15f);
                if (detail == 2 && (j + fan) % 3 == 0) continue;
                const int rows = std::array{8, 5, 3}[detail], columns = detail == 2 ? 3 : 4;
                const auto first = mesh.vertices.size();
                sheet(mesh, rows, columns, {kBlade, 0}, [&](int r, int c) {
                    const float t = float(r) / float(rows - 1);
                    const vec3 p = arching(base, dir, length, droop, t);
                    const vec3 tangent = glm::normalize(arching(base, dir, length, droop, std::min(1.0f, t + .02f)) -
                                                        arching(base, dir, length, droop, std::max(0.0f, t - .02f)));
                    const vec3 side = glm::normalize(fanSide - tangent * glm::dot(fanSide, tangent));
                    const vec3 normal = glm::normalize(glm::cross(side, tangent));
                    const float x = 1.0f - 2.0f * float(c) / float(columns - 1); // the channel's inside in front
                    // Strap shaped: as wide from its sheathing base nearly to the tip, which narrows to a point.
                    const float w = width * std::sqrt(std::max(0.0f, 1.0f - std::pow(t, 5.0f))) *
                                    (.55f + .45f * std::min(1.0f, 5.0f * t));
                    const vec3 q = p + side * (x * w) + normal * (x * x * .55f * w);
                    return std::tuple{q, color * (.85f + .3f * t), kFlexible + .06f + .45f * t};
                });
                normalizeFrom(mesh, first);
            }
        }
        const int count = static_cast<int>(random.between(2, float(stalks) + .99f));
        for (int s = 0; s < count; ++s) {
            const vec3 foot = outward(random.between(0, 2 * kPi)) * random.between(.01f, .08f);
            const float height = random.between(.70f, .95f);
            const vec3 lean = outward(random.between(0, 2 * kPi)) * random.between(.04f, .14f);
            const vec3 top = foot + kUp * height + lean;
            const vec3 green{.13f, .22f, .065f};
            const float topWeight = kFlexible + .75f;
            tube(mesh,
                 {{foot, .0062f, green, {kStalk, kFlexible + .03f}},
                  {foot + kUp * (.5f * height) + lean * .25f, .0054f, green, {kStalk, kFlexible + .35f}},
                  {top, .0044f, green * 1.1f, {kStalk, topWeight}}},
                 std::array{6u, 4u, 3u}[detail]);
            // The head: florets on pedicels from the stalk's end, spread over more than a half sphere.
            const vec3 axis = glm::normalize(top - foot);
            const auto [au, av] = across(axis);
            const int florets = static_cast<int>(random.between(18, 23.99f));
            const auto bfirst = bloom.vertices.size();
            for (int k = 0; k < florets; ++k) {
                const float z = 1.0f - 1.55f * (float(k) + .5f) / float(florets); // from up to beyond the side
                const float r = std::sqrt(std::max(0.0f, 1.0f - z * z)), phi = float(k) * 2.39996f;
                const vec3 d = glm::normalize(axis * z + (au * std::cos(phi) + av * std::sin(phi)) * r +
                                              randomUnit(random) * .12f);
                const float pedicel = random.between(.04f, .06f);
                const vec3 at = top + d * pedicel;
                const bool bud = z > .55f && random.between(0, 1) < .55f;
                const float tepal = random.between(.028f, .034f) * (bud ? .7f : 1.0f);
                const float shade = random.between(.88f, 1.06f);
                const vec2 code{kPetal, topWeight};
                const vec3 pale = vec3(.80f, .84f, .95f) * shade, full = vec3(1.0f) * shade;
                if (detail == 2) {
                    // Far off a third of the florets stand for all of them, each a triangle across its mouth.
                    if (k % 3 != 0) continue;
                    const auto [fu, fv] = across(d);
                    const auto v0 = vertex(bloom, at, vec3(0), pale, code);
                    const auto v1 = vertex(bloom, at + d * tepal + fu * (.5f * tepal), vec3(0), full, code);
                    const auto v2 =
                        vertex(bloom, at + d * tepal - fu * (.25f * tepal) + fv * (.43f * tepal), vec3(0), full, code);
                    const auto v3 =
                        vertex(bloom, at + d * tepal - fu * (.25f * tepal) - fv * (.43f * tepal), vec3(0), full, code);
                    face(bloom, v1, v2, v3);
                    face(bloom, v0, v1, v2);
                    continue;
                }
                if (detail == 0) {
                    // The pedicel: a thin green line.
                    const vec3 pg{.28f, .38f, .18f};
                    tube(bloom, {{top, .0011f, pg, code}, {at, .0009f, pg, code}}, 3u);
                }
                const auto [fu, fv] = across(d);
                // The trumpet's radius along it: a narrow tube that flares, its tepals' ends turned out; a bud is a
                // closed spindle.
                const auto radius = [&](float a) {
                    return bud ? .0024f + .0034f * std::sin(kPi * std::min(a, .98f))
                               : .0028f + .005f * a + .013f * a * a * a;
                };
                const float spin = random.between(0, 2 * kPi);
                const int parts = detail == 0 ? 6 : 1;
                for (int e = 0; e < parts; ++e) {
                    // Whole: each tepal a strip over a sixth of the trumpet, a little narrower, so they part at the
                    // ends. Lighter: the trumpet as one cone of six faces.
                    const float a0 = spin + float(e) * 2 * kPi / 6, half = detail == 0 ? .6f * kPi / 6 : kPi;
                    const int cols = detail == 0 ? 2 : 7, rows = detail == 0 ? 3 : 2;
                    const auto first = static_cast<std::uint32_t>(bloom.vertices.size());
                    for (int ring = 0; ring < rows; ++ring) {
                        const float a = float(ring) / float(rows - 1);
                        const float narrow = detail == 0 ? 1.0f - .3f * a * a : 1.0f;
                        for (int c = 0; c < cols; ++c) {
                            const float ang =
                                detail == 0 ? a0 + half * narrow * (c == 0 ? -1.0f : 1.0f) : a0 + float(c) * kPi / 3;
                            const vec3 around = fu * std::cos(ang) + fv * std::sin(ang);
                            vertex(bloom, at + d * (tepal * a) + around * radius(a), vec3(0), glm::mix(pale, full, a),
                                   code);
                        }
                    }
                    for (int ring = 0; ring + 1 < rows; ++ring)
                        for (int c = 0; c + 1 < cols; ++c) {
                            const auto id = [&](int rr, int cc) {
                                return first + static_cast<std::uint32_t>(rr * cols + cc);
                            };
                            face(bloom, id(ring, c), id(ring + 1, c), id(ring + 1, c + 1));
                            face(bloom, id(ring, c), id(ring + 1, c + 1), id(ring, c + 1));
                        }
                }
            }
            normalizeFrom(bloom, bfirst);
            setAlpha(bloom, bfirst, petalCode(.92f, .5f));
        }
        render::computeTangents(mesh);
        render::computeTangents(bloom);
    }
    return out;
}

// The room a banana clump has before a hedge, in its own frame at size 1 (+x toward the walk, the hedge behind it at
// -x): below kBananaHead (2.1 m over the deck at size 1) nothing reaches past kBananaFront toward the walk, and below
// kBananaHedge (the hedge's top at size 0.85) nothing comes behind kBananaBack, 5 cm before the hedge's face.
constexpr float kBananaHead = 1.82f, kBananaFront = .50f, kBananaHedge = 1.66f, kBananaBack = -.07f;

// A tube whose upper side, toward `up`, is hollowed into a channel: a banana's petiole. Its normals are its faces'.
void channelled(MeshData& mesh, const std::vector<Ring>& rings, vec3 up, unsigned sides) {
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    for (std::size_t i = 0; i < rings.size(); ++i) {
        const Ring& ring = rings[i];
        const vec3 direction =
            glm::normalize(rings[std::min(i + 1, rings.size() - 1)].center - rings[i == 0 ? i : i - 1].center);
        const vec3 b = glm::normalize(up - direction * glm::dot(up, direction));
        const vec3 a = glm::cross(direction, b);
        for (unsigned j = 0; j < sides; ++j) {
            const float angle = (2 * kPi / static_cast<float>(sides)) * static_cast<float>(j);
            const float lift = std::max(0.0f, std::sin(angle));
            // The channel: its floor sinks toward the axis, its two edges stand as wings.
            const float r = ring.radius * (1.0f - .75f * std::pow(lift, 3.0f) + .12f * lift);
            vertex(mesh, ring.center + r * (a * std::cos(angle) + b * std::sin(angle)), vec3(0), ring.color, ring.bend);
        }
    }
    for (std::size_t i = 1; i < rings.size(); ++i)
        for (unsigned j = 0; j < sides; ++j) {
            const auto base = first + static_cast<std::uint32_t>(i - 1) * sides;
            const auto v = base + j, w = base + (j + 1) % sides;
            face(mesh, v, v + sides, w + sides);
            face(mesh, v, w + sides, w);
        }
    normalizeFrom(mesh, first);
}

// A clump of banana plants (Musa): a mother stem and one or two suckers, each a pseudostem of rolled leaf sheaths,
// green with dark blotches and wrapped in dry brown sheaths at its foot, and a spiral of broad paddle leaves on thick
// channelled petioles. A lamina is two halves along a pale midrib, in a shallow V, with a slow wave in its margin and
// fine lateral veins that leave the midrib obliquely toward the tip (palms.hlsl, kBananaLamina). The old leaves droop,
// the lowest is dead and brown, and the wind has torn their halves along those veins into strips 2 to 12 cm wide that
// part and hang each on its own; the youngest leaf stands furled in the middle. The clump fits the room before a
// hedge (kBananaFront and the rest): its old, drooping leaves spread along the hedge, and a leaf that would reach the
// walk or the hedge turns, rolls or rises until it does not. At size 1 the mother is about 2.6 m to its leaves' tops.
// `detail` 0: rows about 6 cm apart along a leaf and seven across a half; 1: 12 cm and four; 2: 30 cm and two, half
// the tears. The random draws are the same at every detail.
Details banana(std::uint32_t seed) {
    constexpr float kVein = .012f; // the lateral veins' spacing along the midrib (m)
    Details out;
    for (int detail = 0; detail < 3; ++detail) {
        Random random(seed);
        MeshData& mesh = out[detail];
        const int stems = random.between(0, 1) < .6f ? 3 : 2;
        const float spiral = random.between(0, 1);
        for (int s = 0; s < stems; ++s) {
            const bool mother = s == 0;
            // Suckers stand beside the mother along the hedge, a little toward the walk.
            const float side = s == 1 ? 1.0f : -1.0f;
            const vec3 foot =
                mother ? vec3(0) : outward(side * (kPi / 2 - random.between(.15f, .55f))) * random.between(.26f, .36f);
            const float height = mother ? random.between(1.6f, 1.85f) : random.between(.85f, 1.15f);
            const float girth = mother ? random.between(.095f, .11f) : random.between(.055f, .068f);
            const vec3 lean = outward(random.between(-1.2f, 1.2f)) * (random.between(.02f, .06f) * height) +
                              (mother ? vec3(0) : glm::normalize(foot) * (.10f * height));
            const vec3 top = foot + kUp * height + lean;
            // The pseudostem.
            {
                const int rings = std::array{12, 6, 3}[detail];
                std::vector<Ring> stem;
                for (int i = 0; i <= rings; ++i) {
                    const float t = float(i) / float(rings);
                    const vec3 c = foot - kUp * .06f + (top - foot + kUp * .06f) * t;
                    stem.push_back({c,
                                    girth * (1.0f - .34f * t) * (1.0f + .16f * std::exp(-9.0f * t)),
                                    vec3(1),
                                    {kStalk, kFlexible + .03f + .2f * t}});
                }
                const auto first = mesh.vertices.size();
                tube(mesh, stem, std::array{16u, 9u, 6u}[detail]);
                for (auto i = first; i < mesh.vertices.size(); ++i) {
                    auto& v = mesh.vertices[i];
                    const float t = std::clamp((v.position.y - foot.y) / height, 0.0f, 1.0f);
                    const vec3 r = v.position - (foot + (top - foot) * t);
                    const float angle = std::atan2(r.z, r.x);
                    const vec3 around(std::cos(angle) * 1.6f, t * 6.0f, std::sin(angle) * 1.6f);
                    const float blotch = glm::smoothstep(
                        .25f, .6f, hedgeNoise(around * 1.8f, seed + 7u + static_cast<std::uint32_t>(s)));
                    vec3 color = glm::mix(vec3(.17f, .23f, .08f), vec3(.21f, .29f, .10f), t);
                    color = glm::mix(color, vec3(.09f, .06f, .045f), .65f * blotch);
                    // The dry sheaths at its foot, in streaks along it.
                    const float dry = 1.0f - glm::smoothstep(.12f, .42f, t + .12f * hedgeNoise(around, seed + 9u));
                    const float streak = .8f + .35f * hedgeNoise(vec3(angle * 5.0f, t * 1.5f, 0.0f), seed + 11u);
                    color = glm::mix(color, vec3(.24f, .18f, .10f) * streak, dry);
                    v.color = glm::vec4(color, 1);
                }
            }
            const int leaves =
                mother ? static_cast<int>(random.between(9, 10.99f)) : static_cast<int>(random.between(5, 6.99f));
            for (int i = 0; i < leaves; ++i) {
                const float age = float(i) / float(leaves - 1); // 0 the oldest, 1 the youngest
                const bool dead = mother && i == 0;
                // The old, drooping leaves spread along the hedge (toward local +z and -z); the young ones stand up
                // and may lean toward the walk.
                const float along = (i % 2 == 0 ? 1.0f : -1.0f) * (s == 2 ? -1.0f : 1.0f);
                float phi =
                    glm::mix(along * (kPi / 2 - .25f), 2.0f * (std::fmod(spiral + .382f * float(i), 1.0f) - .5f),
                             glm::smoothstep(.45f, .9f, age)) +
                    random.between(-.3f, .3f);
                float elevation = glm::mix(-.15f, 1.2f, age) + random.between(-.12f, .12f);
                if (dead) elevation = -1.2f;
                const vec3 attach = top - kUp * (.18f * (1.0f - age));
                const float petiole = random.between(.24f, .36f) * (mother ? 1.0f : .7f);
                float length = random.between(1.45f, 1.75f) * (mother ? 1.0f : .62f) * (dead ? .7f : .85f + .15f * age);
                const float width = .19f * length * random.between(.92f, 1.08f); // half the lamina's width
                const float droop = dead ? .05f : glm::mix(.7f, .14f, age) + random.between(0, .12f);
                const float dry = dead ? 1.0f : age < .2f ? random.between(.15f, .45f) : 0.0f;
                const float fold = .16f + .1f * (1.0f - age);
                const float wavePhase = random.between(0, 2 * kPi);
                // The tears of each half: where they leave the margin (in the vein's coordinate s, from the base),
                // how far in they run (the hinge, a share of the half's width), and how each strip beyond hangs.
                struct Strip {
                    float from, to, hinge, sag, part, twist, shade, reach, taper, notch, swing;
                };
                std::array<std::vector<Strip>, 2> halves;
                for (int h = 0; h < 2; ++h) {
                    // Walk along the margin from the base: a tear, then a strip 2 to 12 cm wide (most narrow), and now
                    // and then a stretch that the wind has left whole; the old leaves are torn along about two thirds
                    // of their margin, the middle-aged in a few places, the young hardly at all.
                    const float untorn = dead ? .10f : age < .4f ? .14f : age < .75f ? .50f : .93f;
                    std::vector<std::pair<float, float>> kept; // s, hinge
                    float at = random.between(.03f, .10f) * length;
                    while (at < .95f * length) {
                        if (random.between(0, 1) < untorn) {
                            // A whole stretch: its ends are boundaries that are not torn (a hinge of 1), so that the
                            // strips on either side of it stay attached and do not hang as broad panels.
                            kept.push_back({at / length, 1.0f});
                            at += random.between(.10f, .28f);
                            kept.push_back({std::min(at, .99f * length) / length, 1.0f});
                            continue;
                        }
                        const float hinge = age < .4f ? .02f + .5f * random.between(0, 1) * random.between(0, 1)
                                                      : random.between(.35f, .85f);
                        kept.push_back({at / length, hinge});
                        at += .02f + .10f * std::pow(random.between(0, 1), 1.6f);
                    }
                    float from = -.1f;
                    for (std::size_t k = 0; k <= kept.size(); ++k) {
                        const float to = k < kept.size() ? kept[k].first : 1.0f;
                        const float hingeA = k > 0 ? kept[k - 1].second : 1.0f,
                                    hingeB = k < kept.size() ? kept[k].second : 1.0f;
                        const float sag = (random.between(.15f, .9f) * (1.2f - age) + .3f * dry) * (dead ? .3f : 1.0f);
                        auto& strips = halves[static_cast<std::size_t>(h)];
                        // Whole strips side by side are one.
                        if (std::max(hingeA, hingeB) >= .999f && !strips.empty() && strips.back().hinge >= .999f) {
                            strips.back().to = to;
                            from = to;
                            continue;
                        }
                        strips.push_back({from, to, std::max(hingeA, hingeB), sag, random.between(.1f, .35f),
                                          random.between(-.9f, .9f), random.between(.9f, 1.08f),
                                          random.between(.72f, 1.0f), random.between(.35f, .85f),
                                          random.between(-.35f, .35f), random.between(-.4f, .4f)});
                        from = to;
                    }
                }
                // The leaf's frame along its midrib, rolled about it by `roll` (the half toward +lateral rises).
                float roll = 0.0f;
                const auto frameAt = [&](vec3 dir, float lengthNow, float t) {
                    const vec3 blade = attach + dir * petiole;
                    const vec3 p = arching(blade, dir, lengthNow, droop, t);
                    const vec3 tangent =
                        glm::normalize(arching(blade, dir, lengthNow, droop, std::min(1.0f, t + .01f)) -
                                       arching(blade, dir, lengthNow, droop, std::max(0.0f, t - .01f)));
                    vec3 lateral = glm::cross(kUp, tangent);
                    lateral = glm::length(lateral) > 1e-3f ? glm::normalize(lateral)
                                                           : glm::normalize(glm::cross(kUp, dir + vec3(1e-3f, 0, 0)));
                    vec3 normal = glm::normalize(glm::cross(tangent, lateral));
                    const vec3 l = lateral * std::cos(roll) + normal * std::sin(roll);
                    normal = glm::normalize(glm::cross(tangent, l));
                    return std::tuple{p, tangent, l, normal};
                };
                const auto halfWidth = [&](float t) {
                    return width * std::pow(std::max(0.0f, std::sin(kPi * std::clamp(t, 0.0f, 1.0f))), .28f) *
                           (1.0f - .14f * t);
                };
                // Fit the leaf to the room: try turning it along the hedge, rolling it and raising it, the least
                // change first; a leaf that still does not fit is pressed into the room below.
                const auto misfit = [&](vec3 dir, float lengthNow) {
                    float worst = 0.0f;
                    for (int k = 0; k <= 20; ++k) {
                        const float t = float(k) / 20.0f;
                        const auto [p, tangent, lateral, normal] = frameAt(dir, lengthNow, t);
                        for (const float u : {-1.0f, -.5f, 0.0f, .5f, 1.0f}) {
                            // Torn strips hang lower than the whole blade.
                            const vec3 q = p + lateral * (u * halfWidth(t)) - kUp * (.12f * std::abs(u) * (1.0f - age));
                            if (q.y < kBananaHead) worst += std::max(0.0f, q.x - kBananaFront);
                            if (q.y < kBananaHedge) worst += std::max(0.0f, kBananaBack - q.x);
                        }
                    }
                    return worst;
                };
                vec3 dir = outward(phi) * std::cos(elevation) + kUp * std::sin(elevation);
                {
                    const float target = std::abs(std::sin(phi)) > .2f ? (phi > 0 ? kPi / 2 : -kPi / 2) : phi;
                    float best = 1e9f, bestPhi = phi, bestRoll = 0.0f, bestRise = 0.0f, bestLength = length;
                    for (const float lengthScale : {1.0f, .9f, .8f})
                        for (const float rise : {0.0f, .2f, .4f})
                            for (int turn = 0; turn <= 4 && best > 0.0f; ++turn)
                                for (const float r : {0.0f, .45f, -.45f, .9f, -.9f}) {
                                    if (best <= 0.0f) break;
                                    const float p = phi + (target - phi) * (float(turn) / 4.0f);
                                    const float e = dead ? elevation : elevation + rise;
                                    roll = r;
                                    const float m =
                                        misfit(outward(p) * std::cos(e) + kUp * std::sin(e), length * lengthScale);
                                    if (m < best - 1e-4f)
                                        best = m, bestPhi = p, bestRoll = r, bestRise = dead ? 0.0f : rise,
                                        bestLength = length * lengthScale;
                                }
                    phi = bestPhi, roll = bestRoll, elevation += bestRise, length = bestLength;
                    dir = outward(phi) * std::cos(elevation) + kUp * std::sin(elevation);
                }
                const auto firstOfLeaf = mesh.vertices.size();
                const vec3 blade = attach + dir * petiole;
                const float weightAt = kFlexible + .26f;
                // The petiole: thick, channelled on top, a little paler at its foot where the sheath clasps.
                {
                    const auto [p0, t0, l0, n0] = frameAt(dir, length, 0.0f);
                    const vec3 stalkColor = glm::mix(vec3(.13f, .19f, .065f), vec3(.27f, .2f, .10f), dry);
                    std::vector<Ring> rings;
                    const int n = std::array{6, 3, 2}[detail];
                    for (int k = 0; k <= n; ++k) {
                        const float t = float(k) / float(n);
                        rings.push_back({glm::mix(attach - dir * .03f, blade, t) + kUp * (.025f * std::sin(kPi * t)),
                                         glm::mix(.024f, .015f, t),
                                         stalkColor * (1.0f + .2f * (1.0f - t)),
                                         {kStalk, weightAt - .04f + .04f * t}});
                    }
                    channelled(mesh, rings, n0, std::array{9u, 6u, 4u}[detail]);
                }
                const int across = std::array{7, 4, 2}[detail];
                const float rowStep = std::array{.06f, .12f, .30f}[detail];
                const float slope = .466f * width / length; // the veins' slope in t (65 degrees from the midrib)
                for (int h = 0; h < 2; ++h) {
                    const float sideSign = h == 0 ? 1.0f : -1.0f;
                    const auto& strips = halves[static_cast<std::size_t>(h)];
                    for (std::size_t g = 0; g < strips.size(); ++g) {
                        // Far off every other tear closes: two strips are drawn as one.
                        if (detail == 2 && g % 2 == 1) continue;
                        Strip strip = strips[g];
                        if (detail == 2 && g + 1 < strips.size())
                            strip.to = strips[g + 1].to, strip.hinge = std::max(strip.hinge, strips[g + 1].hinge);
                        const float span = (strip.to - strip.from) * length;
                        const int rows = std::max(2, static_cast<int>(std::ceil(span / rowStep)) + 1);
                        const float middle = .5f * (strip.from + strip.to);
                        const auto first = mesh.vertices.size();
                        sheet(mesh, rows, across + 1, {kBananaLamina, 0}, [&](int r, int c) {
                            // Across from the midrib to the margin on one half and back on the other, so that both
                            // are wound with their upper side in front.
                            const float u0 = float(c) / float(across);
                            const float whole = h == 0 ? u0 : 1.0f - u0;
                            // A torn strip ends short of the margin by its own share, so the ends are ragged.
                            const float u = strip.hinge < .999f && whole > strip.hinge
                                                ? strip.hinge + (whole - strip.hinge) * strip.reach
                                                : whole;
                            const float s0 = glm::mix(strip.from, strip.to, float(r) / float(rows - 1));
                            // An intact strip has hinge == 1. Avoid smoothstep(1, 1, 1) at its margin.
                            const float torn = strip.hinge < .999f
                                                   ? glm::smoothstep(strip.hinge, std::min(1.0f, strip.hinge + .3f), u)
                                                   : 0.0f;
                            // The strip parts from its neighbours toward its free end, which frays to a ragged point
                            // off its middle (a narrow strip's end is all but a point).
                            const float freeEnd =
                                strip.hinge < .999f
                                    ? std::clamp((whole - strip.hinge) / (1.0f - strip.hinge), 0.0f, 1.0f)
                                    : 0.0f;
                            const float taper = strip.taper * glm::smoothstep(.55f, 1.0f, freeEnd);
                            const float sv = middle + (s0 - middle) * (1.0f - strip.part * torn) * (1.0f - taper) +
                                             strip.notch * (strip.to - strip.from) * taper;
                            const float t = std::clamp(sv + slope * u, 0.0f, 1.0f);
                            const auto [p, tangent, lateral, normal] = frameAt(dir, length, t);
                            const float w = halfWidth(t);
                            const float wave =
                                .045f * w * u * u * std::sin(t * length * 23.0f + wavePhase + 1.3f * float(h));
                            vec3 q =
                                p + lateral * (sideSign * u * w) - normal * (fold * u * w + .1f * u * u * w - wave);
                            // A torn strip hangs from its hinge, swings a little along the leaf and twists about its
                            // own length, each its own way, so that neighbours do not hang alike.
                            const float loose = std::max(0.0f, u - strip.hinge) * w;
                            const float acrossStrip = (sv - middle) * length;
                            const float twist = strip.twist * freeEnd;
                            q += (-kUp * (strip.sag * loose * 1.3f) + tangent * (strip.swing * loose) +
                                  normal * (acrossStrip * std::sin(twist)) -
                                  tangent * (acrossStrip * (1.0f - std::cos(twist)))) *
                                 torn;
                            // Olive green, the young a little fresher; a pale band along the midrib; the old leaves'
                            // margins dry to brown.
                            vec3 color =
                                glm::mix(vec3(.060f, .105f, .026f), vec3(.072f, .128f, .030f), age) * strip.shade;
                            color = glm::mix(color, vec3(.15f, .19f, .07f), std::exp(-28.0f * u));
                            const float edgeDry =
                                (1.0f - age) *
                                glm::smoothstep(.55f, 1.0f, u + .25f * hedgeNoise(vec3(t * 9.0f, 0, 0), seed + 31u));
                            color =
                                glm::mix(color, vec3(.25f, .19f, .09f), std::max(dry, .65f * edgeDry * (1.0f - age)));
                            return std::tuple{q, color, std::min(kFlexible + .99f, weightAt + .5f * t + .15f * u)};
                        });
                        // The vein's count goes in uv.x beside the lamina's code (sheet writes the code alone).
                        for (int r = 0; r < rows; ++r)
                            for (int c = 0; c <= across; ++c) {
                                const float s0 = glm::mix(strip.from, strip.to, float(r) / float(rows - 1));
                                auto& v = mesh.vertices[first + static_cast<std::size_t>(r * (across + 1) + c)];
                                v.uv.x = kBananaLamina + (s0 + .3f) * length / kVein / 1000.0f;
                            }
                        normalizeFrom(mesh, first);
                    }
                }
                if (detail < 2) {
                    // The midrib under the lamina's fold, thick at the base and fine at the tip.
                    std::vector<Ring> rib;
                    const int n = detail == 0 ? 14 : 7;
                    for (int j = 0; j <= n; ++j) {
                        const float t = float(j) / float(n);
                        const auto [p, tangent, lateral, normal] = frameAt(dir, length, t);
                        rib.push_back({p - normal * .006f,
                                       .014f * (1.0f - .8f * t) + .002f,
                                       glm::mix(vec3(.20f, .24f, .09f), vec3(.30f, .23f, .11f), dry),
                                       {kStalk, std::min(kFlexible + .99f, weightAt + .5f * t)}});
                    }
                    tube(mesh, rib, detail == 0 ? 6u : 4u);
                }
                // What still reaches out of the room is pressed into it (a leaf against the hedge or held back
                // from the walk).
                for (auto j = firstOfLeaf; j < mesh.vertices.size(); ++j) {
                    vec3& q = mesh.vertices[j].position;
                    if (q.y < kBananaHead && q.x > kBananaFront) q.x = kBananaFront + .08f * (q.x - kBananaFront);
                    if (q.y < kBananaHedge && q.x < kBananaBack) q.x = kBananaBack - .15f * (kBananaBack - q.x);
                }
            }
            if (mother) {
                // The youngest leaf, still furled, stands out of the top.
                const vec3 to = top + kUp * random.between(.5f, .68f) + lean * .25f;
                tube(mesh,
                     {{top - kUp * .05f, .032f, vec3(.15f, .26f, .07f), {kStalk, kFlexible + .23f}},
                      {glm::mix(top, to, .5f), .022f, vec3(.17f, .29f, .08f), {kStalk, kFlexible + .32f}},
                      {to, .004f, vec3(.19f, .31f, .09f), {kStalk, kFlexible + .42f}}},
                     std::array{9u, 6u, 3u}[detail]);
            }
        }
        render::computeTangents(mesh);
    }
    return out;
}

} // namespace

PalmStand palmStand(std::size_t well) {
    const vec3 at = kPalmWells[well];
    const vec2 place(at.x, at.z);
    for (const court::Planter& planter : court::kPlanters) {
        const bool within = place.x >= planter.low.x && place.x <= planter.high.x && place.y >= planter.low.y &&
                            place.y <= planter.high.y;
        const bool inBastion = planter.bastion > 0 && glm::distance(place, planter.bastionCentre) <= planter.bastion;
        if (within || inBastion) return {{at.x, planter.soil(), at.z}, false};
    }
    return {{at.x, court::floorAt(place), at.z}, true};
}

quench::Result<void> Vegetation::create(quench::render::Renderer& renderer, quench::render::Scene& scene) {
    using namespace quench;
    const auto surface = renderer.addSurface({.vertexShader = shaders::squall_palms.find("surface_vs"),
                                              .fragmentShader = shaders::squall_palms.find("surface_fs"),
                                              .basicFragmentShader = shaders::squall_palms.find("surface_basic_fs"),
                                              .shadowVertexShader = shaders::squall_palms.find("surface_shadow_vs"),
                                              .gbufferShader = shaders::squall_palms.find("surface_gbuffer_fs"),
                                              .name = "Wind in the palms"});
    if (!surface) return Error{surface.error()};
    const auto material = scene.addMaterial({.surface = *surface,
                                             .roughness = 0.58f,
                                             .doubleSided = true,
                                             .name = "Rain on bark and waxy foliage",
                                             .wetness = 0.52f});
    const auto pinnaMaps = loadFinish(scene, "pinna");
    if (!pinnaMaps) return Error{pinnaMaps.error()};
    const auto palmMaterial = scene.addMaterial({.surface = *surface,
                                                 .roughness = .96f,
                                                 .doubleSided = true,
                                                 .textures = *pinnaMaps,
                                                 .name = "Folded coconut leaflets",
                                                 .wetness = .22f});
    const auto leafMaps = loadFinish(scene, "foliage");
    if (!leafMaps) return Error{leafMaps.error()};
    const auto leaves = scene.addMaterial({.surface = *surface,
                                           .roughness = .97f,
                                           .doubleSided = true,
                                           .textures = *leafMaps,
                                           .name = "Wax and veins of a tropical leaf",
                                           .wetness = .15f});
    const auto barkMaps = loadFinish(scene, "bark");
    if (!barkMaps) return Error{barkMaps.error()};
    const auto bark = scene.addMaterial(
        {.surface = *surface, .roughness = .94f, .textures = *barkMaps, .name = "Coconut palm bark", .wetness = .66f});
    // Each plant's meshes from the whole to the lightest, their triangles and the length of a typical leaf or
    // leaflet (m): what decides how far the plant keeps each detail.
    struct Meshes {
        std::array<render::MeshId, 3> id{};
        std::array<std::uint32_t, 3> triangles{};
        float leaf = 0.0f;
    };
    std::vector<render::MeshId> printed;
    const auto add = [&](std::span<const MeshData> details, std::string_view name, bool scanned,
                         float leaf) -> Result<Meshes> {
        Meshes out;
        out.leaf = leaf;
        for (std::size_t d = 0; d < details.size(); ++d) {
            const auto id = scene.addMesh(details[d].desc(name));
            if (!id) return Error{id.error()};
            out.id[d] = *id;
            out.triangles[d] = static_cast<std::uint32_t>(details[d].indices.size() / 3);
            if (scanned) printed.push_back(*id);
        }
        return out;
    };
    std::array<Meshes, 8> palms, stems;
    std::array<vec3, 8> palmBases;
    std::array<Reach, 8> palmReaches{};
    std::array<Meshes, 2> shrubs;
    // Broadleaf trees and shrubs: every variant grows from its own seed and plan, so the garden has no two alike in
    // view, and their leaves take the same scan as the planting on the deck.
    struct Kind {
        std::vector<Meshes> meshes;
        std::vector<CanopyExtent> extents;
        std::vector<Reach> reaches;
    };
    Kind almonds, laurels, grapeTrees, grapes;
    const auto grow = [&](Kind& kind, const Details& details, std::string_view name) -> Result<void> {
        kind.extents.push_back(windExtent(details[0]));
        kind.reaches.emplace_back();
        addReach(kind.reaches.back(), details[0]);
        const auto meshes = add(details, name, true, .3f);
        if (!meshes) return Error{meshes.error()};
        kind.meshes.push_back(*meshes);
        return {};
    };
    for (std::size_t i = 0; i < palms.size(); ++i) {
        Details fronds, stipes;
        for (int d = 0; d < 3; ++d)
            fronds[d] = palm(651u + 19u * static_cast<std::uint32_t>(i), i >= 4, d, palmBases[i], stipes[d]);
        const auto crown = add(fronds, "Coconut fronds", false, .6f);
        if (!crown) return Error{crown.error()};
        const auto shaft = add(stipes, "Palm stipe", false, .6f);
        if (!shaft) return Error{shaft.error()};
        palms[i] = *crown;
        stems[i] = *shaft;
        addReach(palmReaches[i], fronds[0], palmBases[i]);
        addReach(palmReaches[i], stipes[0], palmBases[i]);
    }
    for (std::size_t i = 0; i < shrubs.size(); ++i) {
        Details shrub;
        for (int d = 0; d < 3; ++d) shrub[d] = moneyTree(497u + 29u * static_cast<std::uint32_t>(i), d);
        const auto mesh = add(shrub, "Pachira", true, .3f);
        if (!mesh) return Error{mesh.error()};
        shrubs[i] = *mesh;
    }
    for (std::uint32_t i = 0; i < 4; ++i) {
        if (const auto r = grow(almonds, tropicalAlmond(431u + 67u * i), "Tropical almond"); !r) return r;
        if (const auto r = grow(laurels, alexandrianLaurel(907u + 53u * i), "Alexandrian laurel"); !r) return r;
        if (const auto r = grow(grapes, seaGrape(812u + 31u * i, false), "Sea grape"); !r) return r;
        if (i < 3)
            if (const auto r = grow(grapeTrees, seaGrape(1201u + 47u * i, true), "Sea grape tree"); !r) return r;
    }
    Details rosettes;
    for (int d = 0; d < 3; ++d) rosettes[d] = bromeliads(7143, d);
    const auto rosette = add(rosettes, "Bromeliads", true, .4f);
    if (!rosette) return Error{rosette.error()};

    const auto well = scene.addMesh(treeWell().desc("Mulch of a tree well"));
    if (!well) return Error{well.error()};
    const auto wellMaterial =
        scene.addMaterial({.roughness = 0.70f, .name = "Bark chips of a tree well", .wetness = 0.8f});

    Random planting(591);
    const auto plant = [&](const Meshes& meshes, vec3 root, float size, float crownHeight, vec3 localBase = vec3(0),
                           const Meshes* stem = nullptr, float bearing = 100.0f, float width = 1.0f) {
        auto world = glm::translate(glm::mat4(1), root);
        world = glm::rotate(world, bearing > 50.0f ? planting.between(0, 2 * kPi) : bearing, kUp);
        world = glm::scale(world, vec3(size * width, size, size * width));
        world = glm::translate(world, -localBase);
        const bool scanned = std::find(printed.begin(), printed.end(), meshes.id[0]) != printed.end();
        Plant p;
        for (std::size_t d = 0; d < meshes.id.size(); ++d) {
            if (!meshes.id[d]) continue;
            // Only the whole plant shows at first; chooseDetail shows the others.
            p.instance[d] = scene.addInstance({.mesh = meshes.id[d],
                                               .material = stem      ? palmMaterial
                                                           : scanned ? leaves
                                                                     : material,
                                               .transform = world,
                                               .visible = d == 0});
            p.triangles[d] = meshes.triangles[d];
            if (stem) {
                p.stem[d] =
                    scene.addInstance({.mesh = stem->id[d], .material = bark, .transform = world, .visible = d == 0});
                p.triangles[d] += stem->triangles[d];
            }
        }
        p.crown = vec3(world * glm::vec4(0, crownHeight, 0, 1));
        p.leaf = meshes.leaf * size;
        m_plants.push_back(p);
    };
    const auto plantPalm = [&](int variant, vec3 p, float size, float toward = 100.0f, float width = 1.0f) {
        const vec3 shaft = -palmBases[variant];
        const float yaw = toward > 50.0f ? toward : std::atan2(shaft.z, shaft.x) - toward;
        plant(palms[variant], p, size, kCrownHeight, palmBases[variant], &stems[variant], yaw, width);
    };
    // The solitaire wells line the open ends of the deck and stand on the bar terrace; two groups stand in planters
    // of the court instead, in their soil and without a kerb of their own. Bromeliads and money trees in the
    // elongated beds frame the walk. The trunk's actual root sits in the soil even when its shaft is naturally curved.
    for (std::size_t i = 0; i < kPalmWells.size(); ++i) {
        const PalmStand stand = palmStand(i);
        if (stand.kerb)
            scene.addInstance(
                {.mesh = *well, .material = wellMaterial, .transform = glm::translate(glm::mat4(1), stand.foot)});
        const vec3 soil = stand.soil();
        if (i == 1) {
            plantPalm(1, soil + vec3(-.48f, 0, .10f), 1.19f, .36f, .89f);
            plantPalm(3, soil + vec3(.54f, 0, -.29f), .78f, 2.83f, .77f);
        } else {
            plantPalm(static_cast<int>(i % 4), soil, planting.between(.82f, 1.19f));
        }
        plant(*rosette, soil, 0.83f, 0.54f);
        for (int j = 0; j < 4; ++j) {
            const vec3 offset = outward(0.63f * static_cast<float>(i) + j * kPi / 2) * 0.69f;
            plant(shrubs[j % 2], soil + offset, planting.between(0.23f, 0.36f), 2);
        }
    }
    plantPalm(1, {-13.90f, 0.30f, 9.2f}, .92f, -1.78f, .88f);
    plantPalm(3, {-13.09f, 0.30f, 8.13f}, .67f, 2.25f, .81f);
    plantPalm(2, {-13.45f, 0.30f, 3.4f}, 1.15f);
    for (int i = 0; i < 15; ++i) {
        const vec3 soil{-13.45f + planting.between(-0.51f, 0.51f), 0.30f, 2.05f + i * 0.63f};
        plant(shrubs[i % 2], soil, planting.between(0.38f, 0.60f), 2);
        plant(*rosette, soil + vec3(0.24f, 0, 0.09f), planting.between(0.42f, 0.72f), 0.55f);
    }
    for (int i = 0; i < 8; ++i) {
        const vec3 soil{-8.13f + planting.between(-0.32f, 0.32f), 0.30f, -3.94f + i * 0.55f};
        plant(shrubs[i % 2], soil, planting.between(0.33f, 0.46f), 2);
        plant(*rosette, soil + vec3(0.24f, 0, -0.11f), 0.52f, 0.55f);
    }
    plantPalm(0, {-2.2f, -2.25f, -28.6f}, 1.38f);
    plantPalm(1, {7.3f, -2.25f, -31.7f}, 1.42f);
    // Beyond the terrace the garden floor is 2.25 metres lower. Leave clearance around the hotel and
    // the podium for crowns, including their downwind excursion.
    const auto outsideBuildings = [](vec3 p) {
        return !(p.x > 18.5f && p.x < 49 && p.z > -43.5f && p.z < -24) &&
               !(std::abs(p.x) < 24.3f && p.z > -25.7f && p.z < 23.2f);
    };
    std::vector<vec3> palmStands;
    for (int i = 0; i < 44; ++i) {
        const float angle = -kPi + (i + planting.between(-0.28f, 0.28f)) * (2 * kPi / 44);
        const vec3 p = outward(angle) * planting.between(32, 66) - 2.25f * kUp;
        if (outsideBuildings(p)) {
            plantPalm(4 + i % 4, p, planting.between(0.84f, 1.75f));
            palmStands.push_back(p);
        }
    }
    int whole = 0, smaller = 0, leftOut = 0;
    const auto plantBroadleaf = [&](const Kind& kind, vec3 root, float size, bool low) {
        const auto variant =
            static_cast<std::size_t>(planting.between(0, static_cast<float>(kind.meshes.size()) - .01f));
        const CanopyExtent extent = kind.extents[variant];
        // Set the first belt behind the pavilion below its eaves. The tall tree line rises behind it.
        if (!low && root.x > -12 && root.x < 11 && root.z > -35 && root.z < -24)
            size = std::min(size, (3.55f - root.y) / extent.height);
        const float sweep = extent.radius * size + .85f;
        // Includes the back roof drip, first stair nosing, and the hotel's projecting balconies.
        if (footprintDistance(root, {-8.25f, -24.54f}, {7.25f, -15.92f}) < sweep ||
            footprintDistance(root, {22.44f, -39.0f}, {44.26f, -26.47f}) < sweep)
            return false;
        // The court's walls are younger than this garden. A tree or shrub whose boughs would come through a hedge of
        // the court or hang into its walks under head height (clearOfCourt) grows smaller there, to four fifths or
        // two thirds, or is left out. It keeps its draws and its stand, so that every other plant is where it was.
        const Wall wall = nearestWall({root.x, root.z});
        float fits = 0.0f;
        for (const float part : {1.0f, .8f, .64f})
            if (fits == 0.0f && clearOfCourt(kind.reaches[variant], part * size, wall)) fits = part * size;
        if (fits > 0.0f)
            plant(kind.meshes[variant], root, fits, .6f * extent.height);
        else
            (void)planting.between(0, 2 * kPi); // the bearing it would have drawn
        ++(fits == size ? whole : fits > 0.0f ? smaller : leftOut);
        // Each tree's foliage has its own shade of green, as soil, age and salt give it.
        const glm::vec4 tint =
            glm::vec4(planting.between(.88f, 1.08f), planting.between(.92f, 1.06f), planting.between(.84f, 1.10f), 1);
        if (fits > 0.0f) m_plants.back().tint = tint;
        return true;
    };
    // Trees stand in groves with clearings between them: a smooth field over the garden says where, and another
    // which kind: laurels, almonds or tall sea grape.
    const auto grove = [](vec3 p, float s) {
        return .5f + .26f * std::sin(.13f * p.x + s) * std::cos(.11f * p.z - .7f * s) +
               .24f * std::sin(.07f * (p.x - p.z) + 2 * s);
    };
    const auto kindAt = [&](vec3 p) -> const Kind& {
        const float g = grove(p, 5.1f);
        return g < .40f ? laurels : g < .72f ? almonds : grapeTrees;
    };
    std::vector<vec3> stands, shrubStands;
    const auto clear = [](const std::vector<vec3>& others, vec3 p, float apart) {
        return std::none_of(others.begin(), others.end(),
                            [&](vec3 q) { return glm::distance(vec2(p.x, p.z), vec2(q.x, q.z)) < apart; });
    };
    for (int i = 0; i < 26; ++i) {
        const float x = -29.0f + 2.15f * i + planting.between(-0.8f, 0.8f);
        const vec3 p{x, -2.25f, planting.between(-31.2f, -26.0f)};
        const Kind& kind = planting.between(0, 1) < .5f ? almonds : planting.between(0, 1) < .6f ? laurels : grapeTrees;
        if (outsideBuildings(p) && plantBroadleaf(kind, p, planting.between(.9f, 1.25f), false)) stands.push_back(p);
    }
    // The garden is densest at its inner edge, where it closes the view out of the court.
    int planted = 0;
    for (int attempt = 0; attempt < 4000 && planted < 100; ++attempt) {
        const float r = 31.0f + 26.0f * std::pow(planting.between(0, 1), 1.5f);
        const vec3 p = outward(planting.between(0, 2 * kPi)) * r - 2.25f * kUp;
        if (!outsideBuildings(p) || planting.between(0, 1) > .45f + .55f * glm::smoothstep(.3f, .6f, grove(p, 1.7f)))
            continue;
        // Most are mature; a few young ones grow up in the gaps.
        const float size = planting.between(0, 1) < .14f ? planting.between(.6f, .78f) : planting.between(.95f, 1.38f);
        if (!clear(stands, p, 2.4f + 2.6f * size)) continue;
        if (plantBroadleaf(kindAt(p), p, size, false)) stands.push_back(p), ++planted;
    }
    // A lower tier of sea grape fills the front of the garden and the gaps between the trees. Its lowest leaves
    // reach almost to the soil; the depths keep a broken, overlapping edge in the rain haze.
    for (int attempt = 0, added = 0; attempt < 2000 && added < 78; ++attempt) {
        const vec3 p = outward(planting.between(0, 2 * kPi)) * planting.between(31.5f, 40.0f) - 2.25f * kUp;
        if (!outsideBuildings(p) || !clear(shrubStands, p, 1.7f) || !clear(stands, p, 1.1f)) continue;
        if (plantBroadleaf(grapes, p, planting.between(.85f, 1.3f), true)) shrubStands.push_back(p), ++added;
    }

    // The hedges: each run of court::kHedgeRuns in modules of kHedgeModule (stretched a little along the run so that
    // a whole number fills it), every module its own plant, so that the wind and the detail are chosen per module.
    // Three variants of each height and finish grow from their own seeds; the ends of a run are rounded where a
    // camera sees them. Where two runs meet at a corner, one ends against the other's side (court::kHedgeRuns) and
    // reaches kHedgeTuck into it.
    std::vector<std::pair<HedgeModule, Meshes>> hedgeMeshes;
    const auto hedgeMeshFor = [&](const HedgeModule& m) -> Result<Meshes> {
        for (const auto& [key, meshes] : hedgeMeshes)
            if (key.length == m.length && key.width == m.width && key.height == m.height && key.coping == m.coping &&
                key.floor == m.floor && key.footLeft == m.footLeft && key.footRight == m.footRight &&
                key.roundA == m.roundA && key.roundB == m.roundB && key.left == m.left && key.right == m.right &&
                key.seed == m.seed)
                return meshes;
        const Details details = hedgeModule(m);
        const auto meshes = add(details, "Clipped hedge", false, kHedgeLeaf);
        if (!meshes) return Error{meshes.error()};
        log::info("squall", "A hedge module {:.2f} m high, seed {}: {} / {} / {} triangles", m.height, m.seed,
                  meshes->triangles[0], meshes->triangles[1], meshes->triangles[2]);
        hedgeMeshes.push_back({m, *meshes});
        return *meshes;
    };
    int hedgeModules = 0;
    std::uint64_t hedgeTriangles = 0;
    const auto plantHedge = [&](const court::HedgeRun& run) -> Result<void> {
        const vec2 dir = glm::normalize(run.b - run.a);
        const std::string_view in = run.in().id;
        // TW's and TE's medium runs are clipped narrower on the deck's side, so that a strip of soil before them
        // holds flowers in front of their face, not under it.
        const bool strip = (in == "TW" || in == "TE") && run.kind == court::Hedge::Medium;
        const float width = strip ? .62f : run.width();
        const vec2 shift = strip ? vec2(0, -.09f) : vec2(0);
        // A seen end keeps 1.2 m and more from a lantern's flame before it, so that the candle does not light its
        // end face (TW's and TE's medium runs end beside the piers of F2 and F3); the soil it leaves has flowers.
        const auto clearOfLantern = [&](vec2 end, vec2 out) {
            float pull = 0.0f;
            for (const vec3 lantern : court::kLanterns) {
                const vec2 l(lantern.x, lantern.z);
                const float ahead = glm::dot(l - end, out), aside = std::abs(glm::dot(l - end, vec2(-out.y, out.x)));
                if (ahead > -.1f && ahead < 1.2f && aside < .5f * width + .3f) pull = std::max(pull, 1.2f - ahead);
            }
            return pull;
        };
        // ED's runs end at its bastion, whose back a curve of hedge closes behind the palms (below): those ends meet
        // the curve and are not rounded.
        const bool bastionA = in == "ED" && run.a.y > -3.0f, bastionB = in == "ED" && run.b.y < -4.0f;
        const bool endA = run.endA && !bastionA, endB = run.endB && !bastionB;
        const float pullA = endA ? clearOfLantern(run.a, -dir) : 0.0f;
        const float pullB = endB ? clearOfLantern(run.b, dir) : 0.0f;
        if (pullA > 0.0f || pullB > 0.0f)
            log::info("squall", "A hedge run in {} ends {:.2f} m / {:.2f} m short of its line, away from a lantern", in,
                      pullA, pullB);
        const vec2 from = run.a + shift - dir * (endA ? -pullA : kHedgeTuck),
                   to = run.b + shift + dir * (endB ? -pullB : kHedgeTuck);
        const float length = glm::distance(from, to);
        const int count = std::max(1, static_cast<int>(std::round(length / kHedgeModule)));
        const float stretch = length / (static_cast<float>(count) * kHedgeModule);
        const float base = run.base();
        for (int i = 0; i < count; ++i) {
            HedgeModule m;
            m.length = kHedgeModule;
            m.width = width;
            m.height = run.top() - base;
            m.coping = run.in().wallTop - base;
            m.floor = run.in().floor - base;
            // The foot is drawn in 5 cm under a seen face (it grows in the soil behind the coping), more under one
            // that no camera sees.
            m.footLeft = .5f * width - (run.left ? .05f : .13f);
            m.footRight = .5f * width - (run.right ? .05f : .13f);
            m.roundA = i == 0 && endA;
            m.roundB = i == count - 1 && endB;
            m.left = run.left;
            m.right = run.right;
            m.seed = (run.kind == court::Hedge::Tall ? 1u : 11u) + static_cast<std::uint32_t>(i % 3);
            const auto meshes = hedgeMeshFor(m);
            if (!meshes) return Error{meshes.error()};
            const vec2 start = from + dir * (static_cast<float>(i) * kHedgeModule * stretch);
            auto world = glm::translate(glm::mat4(1), vec3(start.x, base, start.y));
            world = glm::rotate(world, std::atan2(-dir.y, dir.x), kUp);
            world = glm::scale(world, vec3(stretch, 1, 1));
            Plant p;
            for (std::size_t d = 0; d < meshes->id.size(); ++d) {
                p.instance[d] = scene.addInstance(
                    {.mesh = meshes->id[d], .material = leaves, .transform = world, .visible = d == 0});
                p.triangles[d] = meshes->triangles[d];
            }
            p.crown = vec3(world * glm::vec4(.5f * kHedgeModule, .6f * m.height, 0, 1));
            p.leaf = meshes->leaf;
            m_plants.push_back(p);
            ++hedgeModules, hedgeTriangles += p.triangles[0];
        }
        return {};
    };
    for (const court::HedgeRun& run : court::kHedgeRuns)
        if (const auto r = plantHedge(run); !r) return r;
    // The back of ED's bastion: between the ends of its two runs (z -5.2 and -2.0) a curve of the same medium hedge,
    // a little narrower, so that from the deck the palms stand before a green wall and not before the garden 2.25 m
    // below. Four straight modules on its chords, each reaching kHedgeTuck into the next; their outer faces look out
    // of the court.
    {
        const court::HedgeRun& south = court::kHedgeRuns[11];
        // An arc from one run's end to the other's that stands 1.3 m behind the well's middle, in the planter's
        // curve: its centre 1.03 m in from the well's toward the deck, its radius 2.33 m, 21 degrees a chord.
        const vec2 bed = court::kPlanters[8].bastionCentre;
        const vec2 centre(bed.x - 1.03f, bed.y);
        std::array<vec2, 5> points;
        for (std::size_t k = 0; k < points.size(); ++k) {
            const float a = glm::radians(-42.0f + 21.0f * float(k));
            points[k] = centre + 2.33f * vec2(std::cos(a), std::sin(a));
        }
        const float base = south.base();
        for (std::size_t k = 0; k + 1 < points.size(); ++k) {
            const vec2 dir = glm::normalize(points[k + 1] - points[k]);
            const vec2 from = points[k] - dir * kHedgeTuck;
            HedgeModule m;
            m.length = glm::distance(points[k], points[k + 1]) + 2 * kHedgeTuck;
            m.width = .58f;
            m.height = south.top() - base;
            m.coping = south.in().wallTop - base;
            m.floor = south.in().floor - base;
            // Going north, the left face looks into the bastion, toward the palms and the deck.
            m.footLeft = .5f * m.width - .05f;
            m.footRight = .5f * m.width - .13f;
            m.left = true;
            m.right = false;
            m.seed = 21u + static_cast<std::uint32_t>(k);
            const auto meshes = hedgeMeshFor(m);
            if (!meshes) return Error{meshes.error()};
            auto world = glm::translate(glm::mat4(1), vec3(from.x, base, from.y));
            world = glm::rotate(world, std::atan2(-dir.y, dir.x), kUp);
            Plant p;
            for (std::size_t d = 0; d < meshes->id.size(); ++d) {
                p.instance[d] = scene.addInstance(
                    {.mesh = meshes->id[d], .material = leaves, .transform = world, .visible = d == 0});
                p.triangles[d] = meshes->triangles[d];
            }
            p.crown = vec3(world * glm::vec4(.5f * m.length, .6f * m.height, 0, 1));
            p.leaf = meshes->leaf;
            m_plants.push_back(p);
            ++hedgeModules, hedgeTriangles += p.triangles[0];
        }
    }
    log::info("squall", "The hedges: {} modules of {} meshes, {} triangles whole", hedgeModules, hedgeMeshes.size(),
              hedgeTriangles);

    // The planters' flowers and the pots' plants: hibiscus, agapanthus and banana plants, with bromeliads and small
    // sea grapes between them, in groups and drifts that cover most of the soil. Three variants of hibiscus and of
    // agapanthus, two fuller, lower hibiscus for the pots and two banana clumps grow from their own seeds; the
    // blossoms take their colour from their instance. Their places and draws have a random sequence of their own.
    std::array<Meshes, 3> hibiscusMeshes, hibiscusBlooms, lilyMeshes, lilyBlooms;
    std::array<Meshes, 2> pottedMeshes, pottedBlooms, bananaMeshes;
    for (std::uint32_t i = 0; i < 3; ++i) {
        const Flowering shrub = hibiscus(3301u + 41u * i, false);
        const auto leavesOf = add(shrub.plant, "Hibiscus", true, .2f);
        if (!leavesOf) return Error{leavesOf.error()};
        const auto bloomsOf = add(shrub.blooms, "Hibiscus blossoms", false, .2f);
        if (!bloomsOf) return Error{bloomsOf.error()};
        hibiscusMeshes[i] = *leavesOf, hibiscusBlooms[i] = *bloomsOf;
        const Flowering lily = agapanthus(5503u + 37u * i, 4);
        const auto lilyOf = add(lily.plant, "Agapanthus", false, .15f);
        if (!lilyOf) return Error{lilyOf.error()};
        const auto headsOf = add(lily.blooms, "Agapanthus flowers", false, .15f);
        if (!headsOf) return Error{headsOf.error()};
        lilyMeshes[i] = *lilyOf, lilyBlooms[i] = *headsOf;
        log::info("squall",
                  "Hibiscus {}: {} / {} / {} triangles and blossoms {} / {} / {}; agapanthus {}: {} / {} / {} and "
                  "flowers {} / {} / {}",
                  i, leavesOf->triangles[0], leavesOf->triangles[1], leavesOf->triangles[2], bloomsOf->triangles[0],
                  bloomsOf->triangles[1], bloomsOf->triangles[2], i, lilyOf->triangles[0], lilyOf->triangles[1],
                  lilyOf->triangles[2], headsOf->triangles[0], headsOf->triangles[1], headsOf->triangles[2]);
        if (i < 2) {
            const Flowering potted = hibiscus(3421u + 43u * i, true);
            const auto pottedOf = add(potted.plant, "Potted hibiscus", true, .2f);
            if (!pottedOf) return Error{pottedOf.error()};
            const auto pottedBloomsOf = add(potted.blooms, "Potted hibiscus blossoms", false, .2f);
            if (!pottedBloomsOf) return Error{pottedBloomsOf.error()};
            pottedMeshes[i] = *pottedOf, pottedBlooms[i] = *pottedBloomsOf;
            const auto clump = add(banana(7717u + 59u * i), "Banana", false, .3f);
            if (!clump) return Error{clump.error()};
            bananaMeshes[i] = *clump;
            log::info("squall",
                      "Potted hibiscus {}: {} / {} / {} and blossoms {} / {} / {}; banana clump {}: {} / {} / {}", i,
                      pottedOf->triangles[0], pottedOf->triangles[1], pottedOf->triangles[2],
                      pottedBloomsOf->triangles[0], pottedBloomsOf->triangles[1], pottedBloomsOf->triangles[2], i,
                      clump->triangles[0], clump->triangles[1], clump->triangles[2]);
        }
    }
    // The small groups of bromeliads among the flowers take the bed's cluster at its lighter details, greener, with
    // red hearts: at their size its whole one has more leaf than shows.
    Details smallRosettes;
    for (int d = 0; d < 3; ++d) smallRosettes[d] = bromeliads(7143, std::min(d + 1, 2), true);
    const auto smallRosette = add(smallRosettes, "Small bromeliads", true, .4f);
    if (!smallRosette) return Error{smallRosette.error()};
    // Those that close the gaps between the flowers are thinner: four rosettes of fourteen leaves.
    Details fillerRosettes;
    for (int d = 0; d < 3; ++d) fillerRosettes[d] = bromeliads(7151, std::min(d + 1, 2), true, 4, 14);
    const auto fillerRosette = add(fillerRosettes, "Bromeliads between the flowers", true, .4f);
    if (!fillerRosette) return Error{fillerRosette.error()};
    log::info("squall", "Small bromeliads: {} / {} / {} triangles; between the flowers: {} / {} / {}",
              smallRosette->triangles[0], smallRosette->triangles[1], smallRosette->triangles[2],
              fillerRosette->triangles[0], fillerRosette->triangles[1], fillerRosette->triangles[2]);
    Random garden(6151);
    int flowering = 0;
    std::uint64_t floweringTriangles = 0;
    // Plants and their triangles whole by kind: hibiscus, agapanthus, bromeliads, sea grapes, bananas.
    std::array<std::pair<int, std::uint64_t>, 5> byKind{};
    std::vector<vec3> placed; // every flowering plant's root, for the bromeliads that close the gaps between them
    const auto place = [&](int kind, const Meshes& meshes, render::MaterialId look, const Meshes* bloom, vec3 root,
                           float size, float yaw, float crown, glm::vec4 bloomTint) {
        placed.push_back(root);
        auto world = glm::translate(glm::mat4(1), root);
        world = glm::rotate(world, yaw, kUp);
        world = glm::scale(world, vec3(size));
        Plant p;
        // The blossoms cast no shadow (theirs are too small to matter), nor does a plant at its lightest detail.
        for (std::size_t d = 0; d < meshes.id.size(); ++d) {
            p.instance[d] = scene.addInstance(
                {.mesh = meshes.id[d], .material = look, .transform = world, .visible = d == 0, .castsShadows = d < 2});
            p.triangles[d] = meshes.triangles[d];
            if (bloom) {
                p.bloom[d] = scene.addInstance({.mesh = bloom->id[d],
                                                .material = material,
                                                .transform = world,
                                                .visible = d == 0,
                                                .castsShadows = false});
                p.triangles[d] += bloom->triangles[d];
            }
        }
        p.crown = vec3(world * glm::vec4(0, crown, 0, 1));
        p.leaf = meshes.leaf * size;
        p.tint = glm::vec4(garden.between(.93f, 1.05f), garden.between(.95f, 1.05f), garden.between(.92f, 1.06f), 1);
        p.bloomTint = bloomTint;
        m_plants.push_back(p);
        ++flowering, floweringTriangles += p.triangles[0];
        ++byKind[static_cast<std::size_t>(kind)].first, byKind[static_cast<std::size_t>(kind)].second += p.triangles[0];
    };
    constexpr glm::vec4 kRed{.62f, .022f, .03f, 1}, kMagenta{.58f, .03f, .25f, 1}, kWhite{.80f, .78f, .74f, 1};
    constexpr glm::vec4 kBlue{.15f, .21f, .70f, 1}, kPale{.78f, .80f, .84f, 1};
    // A place in a planter's soil, moved a few centimetres at random.
    const auto soil = [&](int planter, float x, float z, float jitter = .06f) {
        return vec3(x + garden.between(-jitter, jitter), court::kPlanters[static_cast<std::size_t>(planter)].soil(),
                    z + garden.between(-jitter, jitter));
    };
    const auto anyYaw = [&] { return garden.between(0, 2 * kPi); };
    const auto shrub = [&](vec3 at, float size, glm::vec4 colour) {
        const auto v = static_cast<std::size_t>(garden.between(0, 2.999f));
        place(0, hibiscusMeshes[v], leaves, &hibiscusBlooms[v], at, size, anyYaw(), .9f, colour);
    };
    const auto pottedShrub = [&](vec3 at, glm::vec4 colour) {
        const auto v = static_cast<std::size_t>(garden.between(0, 1.999f));
        place(0, pottedMeshes[v], leaves, &pottedBlooms[v], at, 1.0f, anyYaw(), .5f, colour);
    };
    const auto lily = [&](vec3 at, float size, glm::vec4 colour) {
        const auto v = static_cast<std::size_t>(garden.between(0, 2.999f));
        place(1, lilyMeshes[v], material, &lilyBlooms[v], at, size, anyYaw(), .45f, colour);
    };
    const auto bromeliad = [&](vec3 at, float size) {
        place(2, *smallRosette, leaves, nullptr, at, size, anyYaw(), .54f, {});
    };
    const auto filler = [&](vec3 at, float size) {
        place(2, *fillerRosette, leaves, nullptr, at, size, anyYaw(), .54f, {});
    };
    const auto seaGrapeShrub = [&](vec3 at, float size) {
        const auto v = static_cast<std::size_t>(garden.between(0, 3.999f));
        place(3, grapes.meshes[v], leaves, nullptr, at, size, anyYaw(), .6f * grapes.extents[v].height, {});
    };
    // A banana clump's mesh is fitted to the room before a hedge in its own frame (kBananaFront and the rest): its
    // local +x turns toward `facing` (rad, the direction in the plan from +x toward -z), the walk.
    const auto bananaClump = [&](vec3 at, float size, int variant, float facing) {
        place(4, bananaMeshes[static_cast<std::size_t>(variant)], material, nullptr, at, size, facing, 2.0f, {});
    };
    constexpr int kPW = 0, kPE = 1, kTW = 2, kTE = 3, kED = 8, kWD = 9, kNFW = 12, kNFE = 13;
    // PW and PE, beside the bay's steps: hibiscus at the back, by the festoon's masts; agapanthus across the middle in
    // staggered rows about 0.7 m apart, their mounds touching, in patches of blue and of white; bromeliads in a low
    // band along the front coping, toward the pool, so that the bar stays in view over them, and down the sides.
    // Mirrored, PE keeps clear of its palms (well 1, which has its own underplanting) and its mast.
    for (const float side : {-1.0f, 1.0f}) {
        const int planter = side < 0 ? kPW : kPE;
        const auto at = [&](float x, float z, float jitter = .06f) { return soil(planter, side * x, z, jitter); };
        if (side < 0) {
            shrub(at(10.15f, -14.30f), 1.0f, kRed);
            shrub(at(7.55f, -14.35f), .95f, kWhite);
            shrub(at(9.45f, -13.45f), .85f, kMagenta);
            seaGrapeShrub(at(6.85f, -13.45f), .42f);
        } else {
            shrub(at(10.20f, -14.35f), 1.0f, kMagenta);
            shrub(at(6.95f, -13.75f), .9f, kRed);
            shrub(at(8.70f, -14.45f), .85f, kWhite);
        }
        const vec2 trunks(9.3f, -12.8f), mast(side < 0 ? 8.85f : 7.62f, side < 0 ? -14.25f : -14.45f);
        for (int row = 0; row < 3; ++row) {
            const float z = -11.65f - .62f * float(row);
            for (int k = 0; k < 6; ++k) {
                const float x = 7.0f + .68f * float(k) + (row % 2 == 1 ? .34f : 0.0f);
                if (x > 10.5f) continue;
                const vec2 p(x, z);
                if (side > 0 && glm::distance(p, trunks) < 1.05f) continue;
                if (glm::distance(p, mast) < .6f) continue;
                if (side < 0 && glm::distance(p, vec2(9.45f, -13.45f)) < .55f) continue;
                // White in a patch toward the steps' side, blue elsewhere.
                const bool white = glm::distance(p, vec2(side < 0 ? 7.6f : 10.0f, -12.1f)) < .8f;
                lily(at(x, z, .1f), garden.between(1.1f, 1.3f), white ? kPale : kBlue);
            }
        }
        // The front band along the pool's side and short runs down the sides, leaves over the copings.
        for (int k = 0; k < 8; ++k) bromeliad(at(6.62f + .55f * float(k), -10.98f, .04f), garden.between(.30f, .36f));
        for (int k = 0; k < 3; ++k) bromeliad(at(6.6f, -11.55f - .55f * float(k), .04f), garden.between(.28f, .34f));
        for (int k = 0; k < 3; ++k) bromeliad(at(10.6f, -11.55f - .55f * float(k), .04f), garden.between(.28f, .34f));
        bromeliad(at(8.0f, -14.75f, .04f), .34f);
        // Bromeliads close the gaps between the agapanthus and before the hibiscus, wherever 0.4 m are free.
        for (float z = -11.35f; z > -14.95f; z -= .34f)
            for (float x = 6.75f + (static_cast<int>(-z / .34f) % 2 == 0 ? .0f : .24f); x < 10.65f; x += .48f) {
                const vec2 p(x, z);
                if (side > 0 && glm::distance(p, trunks) < .95f) continue;
                if (glm::distance(p, mast) < .35f) continue;
                const vec3 root = at(x, z, .05f);
                if (std::any_of(placed.begin(), placed.end(),
                                [&](vec3 q) { return glm::distance(vec2(q.x, q.z), vec2(root.x, root.z)) < .40f; }))
                    continue;
                filler(root, garden.between(.28f, .35f));
            }
    }
    // At the foot of TW's and TE's medium hedge on the deck's side: small agapanthus and bromeliads in the strip it
    // leaves, their leaves spilling over the coping.
    bromeliad(soil(kTW, -16.85f, -12.82f, .03f), .36f);
    lily(soil(kTW, -16.35f, -12.82f, .03f), .62f, kBlue);
    bromeliad(soil(kTW, -15.95f, -12.82f, .03f), .34f);
    lily(soil(kTW, -17.4f, -12.82f, .03f), .58f, kBlue);
    lily(soil(kTE, 17.45f, -12.82f, .03f), .62f, kBlue);
    bromeliad(soil(kTE, 17.95f, -12.82f, .03f), .36f);
    lily(soil(kTE, 18.45f, -12.82f, .03f), .58f, kPale);
    bromeliad(soil(kTE, 18.95f, -12.82f, .03f), .34f);
    lily(soil(kTE, 19.45f, -12.82f, .03f), .6f, kBlue);
    bromeliad(soil(kTE, 19.95f, -12.82f, .03f), .36f);
    // Where the medium runs stop short of the piers' lanterns: a low clump of agapanthus and a bromeliad on each side.
    lily(soil(kTW, -15.95f, -13.30f, .03f), .72f, kPale);
    bromeliad(soil(kTW, -16.30f, -13.45f, .03f), .32f);
    lily(soil(kTE, 17.45f, -13.30f, .03f), .72f, kBlue);
    bromeliad(soil(kTE, 17.10f, -13.42f, .03f), .32f);
    // WD's front row before its hedge: banana clumps against the hedge's foot, their leaves along it, hibiscus,
    // agapanthus and bromeliads in groups along the deck.
    constexpr float kFront = -16.92f, kBananaRoot = -16.88f;
    const auto front = [&](float z) { return soil(kWD, kFront, z, .04f); };
    const auto bananaAt = [&](float z) { return vec3(kBananaRoot, court::kPlanters[kWD].soil(), z); };
    shrub(front(-11.7f), .78f, kRed);
    lily(front(-10.85f), .9f, kBlue);
    lily(front(-10.4f), .95f, kBlue);
    bananaClump(bananaAt(-9.0f), .95f, 0, 0.0f);
    bromeliad(front(-7.6f), .40f);
    shrub(front(-6.7f), .75f, kWhite);
    lily(front(-5.85f), .9f, kPale);
    lily(front(-5.4f), .95f, kPale);
    seaGrapeShrub(front(-4.2f), .45f);
    bananaClump(bananaAt(-2.6f), .9f, 1, 0.0f);
    lily(front(-1.1f), .95f, kBlue);
    bromeliad(front(-.5f), .40f);
    shrub(front(.45f), .8f, kMagenta);
    lily(front(1.65f), .95f, kBlue);
    lily(front(2.1f), .9f, kBlue);
    bromeliad(front(3.0f), .38f);
    bananaClump(bananaAt(4.6f), .95f, 0, 0.0f);
    shrub(front(6.2f), .78f, kRed);
    lily(front(7.0f), .9f, kPale);
    lily(front(7.45f), .95f, kPale);
    lily(front(7.9f), .85f, kPale);
    shrub(front(9.4f), .75f, kWhite);
    lily(front(10.5f), .95f, kBlue);
    lily(front(10.95f), .9f, kBlue);
    bananaClump(bananaAt(12.4f), .85f, 1, 0.0f);
    lily(front(13.6f), .85f, kBlue);
    // A low layer before the row, near the coping: bromeliads and a second agapanthus fan beside each hibiscus,
    // staggered, so that the row is layered and little soil shows between the clumps.
    for (const float z : {-11.25f, -8.1f, -6.25f, -3.4f, -.05f, 1.0f, 3.5f, 5.7f, 8.6f, 9.95f, 13.1f, 14.0f})
        filler(soil(kWD, -16.76f + garden.between(-.03f, .03f), z, .05f), garden.between(.30f, .36f));
    for (const float z : {-12.1f, -7.05f, .9f, 6.65f, 9.0f})
        lily(soil(kWD, -16.8f, z + garden.between(-.1f, .1f), .04f), garden.between(.72f, .82f),
             z > 0.0f && z < 7.0f ? kBlue : kPale);
    // ED's bastion: a banana clump behind the palms, its walk to the west, agapanthus and bromeliads low around them
    // toward the deck.
    const vec2 bastion = court::kPlanters[kED].bastionCentre;
    bananaClump(soil(kED, bastion.x + .52f, bastion.y + .82f, .0f), .88f, 1, kPi);
    for (const float degrees : {145.0f, 178.0f, 212.0f, 245.0f}) {
        const float a = glm::radians(degrees);
        lily(soil(kED, bastion.x + .95f * std::cos(a), bastion.y + .95f * std::sin(a), .04f), .9f,
             degrees == 178.0f ? kPale : kBlue);
    }
    bromeliad(soil(kED, bastion.x - .45f, bastion.y + .75f, .03f), .40f);
    bromeliad(soil(kED, bastion.x + .55f, bastion.y - 1.0f, .03f), .38f);
    // A front band of bromeliads and two more agapanthus inside the coping's curve, toward the deck.
    for (const float degrees : {128.0f, 160.0f, 196.0f, 229.0f, 262.0f}) {
        const float a = glm::radians(degrees + garden.between(-6.0f, 6.0f));
        filler(soil(kED, bastion.x + 1.28f * std::cos(a), bastion.y + 1.28f * std::sin(a), .03f),
               garden.between(.32f, .38f));
    }
    lily(soil(kED, bastion.x + .30f * std::cos(2.4f), bastion.y + .30f * std::sin(2.4f) + .9f, .04f), .85f, kBlue);
    lily(soil(kED, bastion.x - .2f, bastion.y - 1.25f, .04f), .8f, kPale);
    // NFW and NFE, before the north terrace: agapanthus in drifts of two to four clumps of one colour, mostly blue,
    // at uneven spacing and depth and of uneven height, with a small hibiscus or a pair of bromeliads between the
    // drifts, the front clumps' leaves arching over the deck's coping.
    for (const float side : {-1.0f, 1.0f}) {
        const int planter = side < 0 ? kNFW : kNFE;
        const auto at = [&](float x, float z) { return soil(planter, side * x, z, .03f); };
        float x = 4.0f + garden.between(0, .2f);
        bool pale = false;
        for (int drift = 0; x < 12.6f; ++drift) {
            pale = !pale && garden.between(0, 1) < .38f;
            const int clumps = static_cast<int>(garden.between(2, 4.99f));
            for (int k = 0; k < clumps && x < 12.6f; ++k) {
                // A clump at the back and, mostly, one before it a little along, at uneven depths.
                lily(at(x, 15.2f + garden.between(-.16f, .14f)), garden.between(.92f, 1.18f), pale ? kPale : kBlue);
                if (garden.between(0, 1) < .75f)
                    lily(at(x + garden.between(.18f, .36f), 14.86f + garden.between(-.06f, .12f)),
                         garden.between(.82f, 1.05f), pale ? kPale : kBlue);
                x += .62f * garden.between(.65f, 1.35f);
            }
            if (x > 12.3f) break;
            if (drift % 2 == 0 && x > 5.0f && x < 11.8f) {
                shrub(at(x + .1f, 15.15f), garden.between(.6f, .7f), drift % 4 == 0 ? kWhite : kRed);
                x += garden.between(.62f, .78f);
            } else {
                bromeliad(at(x, 14.86f), garden.between(.33f, .40f));
                bromeliad(at(x + .22f, 15.28f), garden.between(.30f, .36f));
                x += garden.between(.42f, .55f);
            }
        }
    }
    // The pots (court::kPots, which the props turn): a fuller, lower hibiscus in a large one, two agapanthus in a
    // medium one, so that its stalks stand above a rim full of leaves, and bromeliads in a small one, rooted in the
    // pot's soil.
    int potted = 0;
    for (const court::Pot& pot : court::kPots) {
        const vec3 at{pot.base.x, pot.soil(), pot.base.z};
        const std::array colours{kRed, kMagenta, kWhite};
        switch (pot.size) {
        case court::PotSize::Large: pottedShrub(at, colours[static_cast<std::size_t>(potted % 3)]); break;
        case court::PotSize::Medium: {
            const vec3 offset = outward(garden.between(0, 2 * kPi)) * .07f;
            lily(at + offset, .74f, potted % 2 == 0 ? kBlue : kPale);
            lily(at - offset, .68f, potted % 2 == 0 ? kBlue : kPale);
            break;
        }
        case court::PotSize::Small: bromeliad(at, .26f); break;
        }
        ++potted;
    }
    log::info(
        "squall",
        "The planters' flowers and the pots: {} plants, {} triangles whole: {} hibiscus ({}), {} agapanthus ({}), "
        "{} bromeliads ({}), {} sea grapes ({}), {} bananas ({}); {} pots",
        flowering, floweringTriangles, byKind[0].first, byKind[0].second, byKind[1].first, byKind[1].second,
        byKind[2].first, byKind[2].second, byKind[3].first, byKind[3].second, byKind[4].first, byKind[4].second,
        potted);

    // The garden comes up to the court's walls. Where the court's outline steps in from the rectangle it once was
    // (beside the pool deck and the north terrace) and in the ground next to those corners it has trees, a lower
    // tier of sea grape and a few young palms of the same kinds, as dense as the garden behind them, and small sea
    // grapes at the walls' feet. They have a random sequence of their own (the one above is used up, and what it
    // planted stays as it was). Roots keep 0.9 m and more from a wall; a crown may hang over the court's edge
    // (clearOfCourt).
    Random infill(2917);
    vec2 boundsLow = court::kOutline.front(), boundsHigh = boundsLow;
    for (const vec2 corner : court::kOutline)
        boundsLow = glm::min(boundsLow, corner), boundsHigh = glm::max(boundsHigh, corner);
    const auto candidate = [&] {
        return vec3(infill.between(-33.5f, 33.5f), court::kGarden, infill.between(-14.0f, 33.5f));
    };
    // A place in the garden `fromWall` and more from the court's walls, in a returned corner (inside the outline's
    // bounds) or up to `beside` out of one.
    const auto free = [&](vec3 p, float fromWall, float beside) {
        const vec2 place(p.x, p.z), corner = glm::clamp(place, boundsLow, boundsHigh);
        return !court::inside(place, -fromWall) && !court::inside(corner, -.3f) &&
               glm::distance(place, corner) <= beside;
    };
    const auto plantInfill = [&](const Kind& kind, vec3 root, float size) {
        const auto variant = static_cast<std::size_t>(infill.between(0, static_cast<float>(kind.meshes.size()) - .01f));
        if (!clearOfCourt(kind.reaches[variant], size, nearestWall({root.x, root.z}))) return false;
        plant(kind.meshes[variant], root, size, .6f * kind.extents[variant].height, vec3(0), nullptr,
              infill.between(0, 2 * kPi));
        m_plants.back().tint =
            glm::vec4(infill.between(.88f, 1.08f), infill.between(.92f, 1.06f), infill.between(.84f, 1.10f), 1);
        return true;
    };
    m_wallPlantsFrom = m_plants.size();
    int trees = 0, bushes = 0, young = 0;
    // Young coconut palms first, in the corners.
    for (int attempt = 0; attempt < 900 && young < 3; ++attempt) {
        const vec3 p = candidate();
        const auto variant = static_cast<std::size_t>(4 + (attempt + young) % 4);
        const float size = infill.between(.60f, .82f);
        if (!free(p, 2.2f, 0.0f) || !clear(palmStands, p, 6.5f) || !clear(stands, p, 3.2f) ||
            !clearOfCourt(palmReaches[variant], size, nearestWall({p.x, p.z})))
            continue;
        plantPalm(static_cast<int>(variant), p, size, infill.between(0, 2 * kPi));
        palmStands.push_back(p), ++young;
    }
    // The trees: mature ones, whose crowns show over the court's hedges, then young ones in the gaps between them.
    for (const bool mature : {true, false}) {
        for (int attempt = 0, added = 0; attempt < 6000 && added < (mature ? 18 : 6); ++attempt) {
            const vec3 p = candidate();
            const float size = mature ? infill.between(.95f, 1.36f) : infill.between(.62f, .8f);
            if (!free(p, 1.0f, 5.5f) || !clear(stands, p, 2.2f + 2.4f * size) || !clear(palmStands, p, 2.6f)) continue;
            if (plantInfill(kindAt(p), p, size)) stands.push_back(p), ++added, ++trees;
        }
    }
    // The sea grapes: grown ones, then small ones in what is left open within a few metres of a wall.
    for (const bool grown : {true, false}) {
        for (int attempt = 0, added = 0; attempt < 8000 && added < (grown ? 40 : 14); ++attempt) {
            const vec3 p = candidate();
            if (!free(p, .9f, 3.0f) || !clear(shrubStands, p, grown ? 1.7f : 1.25f) || !clear(stands, p, 1.1f) ||
                !clear(palmStands, p, 1.3f))
                continue;
            if (!grown && nearestWall({p.x, p.z}).distance > 3.2f) continue;
            const float size = grown ? infill.between(.85f, 1.3f) : infill.between(.5f, .8f);
            if (plantInfill(grapes, p, size)) shrubStands.push_back(p), ++added, ++bushes;
        }
    }
    std::uint64_t added = 0;
    for (std::size_t i = m_wallPlantsFrom; i < m_plants.size(); ++i) added += m_plants[i].triangles[0];
    log::info("squall", "The garden by the court's walls: {} trees, {} sea grapes, {} young palms, {} triangles whole",
              trees, bushes, young, added);
    log::info("squall", "The garden around it: {} trees and shrubs as they grew, {} smaller beside a wall, {} left out",
              whole, smaller, leftOut);
    return {};
}

void Vegetation::update(quench::render::Scene& scene, const quench::weather::Weather& weather, float dt) {
    const float stemFollow = m_firstUpdate ? 1.0f : -std::expm1(-1.25f * dt);
    const float leafFollow = m_firstUpdate ? 1.0f : -std::expm1(-6.7f * dt);
    for (auto& plant : m_plants) {
        const vec3 wind = weather.windAt(plant.crown);
        const vec2 lateral{wind.x, wind.z};
        plant.stemWind = glm::mix(plant.stemWind, lateral, stemFollow);
        plant.leafWind = glm::mix(plant.leafWind, lateral, leafFollow);
        const glm::vec4 windData(plant.stemWind, plant.leafWind);
        // Every detail sways alike, so one that is shown next comes in where the shown one was.
        for (std::size_t d = 0; d < plant.instance.size(); ++d) {
            if (plant.instance[d]) scene.setInstanceColor(plant.instance[d], plant.tint, windData);
            if (plant.stem[d]) scene.setInstanceColor(plant.stem[d], plant.tint, windData);
            if (plant.bloom[d]) scene.setInstanceColor(plant.bloom[d], plant.bloomTint, windData);
        }
    }
    m_firstUpdate = false;
}

void Vegetation::chooseDetail(quench::render::Scene& scene, glm::vec3 eye, float fovY, float viewHeight,
                              Foliage foliage) {
    const FoliageDistances distances = foliageDistances(foliage);
    const float pixels = .5f * std::max(viewHeight, 1.0f) / std::tan(.5f * std::clamp(fovY, .05f, 3.0f));
    const auto level = [&](float size) {
        if (foliage == Foliage::Full || size >= distances.whole) return 0;
        return size >= distances.reduced ? 1 : 2;
    };
    for (auto& plant : m_plants) {
        if (!plant.instance[1]) continue;
        const float size = plant.leaf / std::max(glm::distance(eye, plant.crown), .1f) * pixels;
        // Within a tenth of a distance the plant keeps its detail.
        int want = plant.detail;
        if (want < level(size * 1.1f) || want > level(size * .9f)) want = level(size);
        if (want == plant.detail) continue;
        scene.setVisible(plant.instance[plant.detail], false);
        scene.setVisible(plant.instance[want], true);
        if (plant.stem[0]) {
            scene.setVisible(plant.stem[plant.detail], false);
            scene.setVisible(plant.stem[want], true);
        }
        if (plant.bloom[0]) {
            scene.setVisible(plant.bloom[plant.detail], false);
            scene.setVisible(plant.bloom[want], true);
        }
        plant.detail = want;
    }
}

std::array<int, 3> Vegetation::detailCounts() const {
    std::array<int, 3> counts{};
    for (const auto& plant : m_plants)
        if (plant.instance[1]) ++counts[plant.detail];
    return counts;
}

std::uint64_t Vegetation::triangles() const {
    std::uint64_t sum = 0;
    for (const auto& plant : m_plants) sum += plant.triangles[plant.detail];
    return sum;
}

std::uint64_t Vegetation::wallTriangles() const {
    std::uint64_t sum = 0;
    for (std::size_t i = m_wallPlantsFrom; i < m_plants.size(); ++i) sum += m_plants[i].triangles[m_plants[i].detail];
    return sum;
}

} // namespace squall
