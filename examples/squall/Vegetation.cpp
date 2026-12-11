#include "Vegetation.h"

#include "Finish.h"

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
    float radiusFor(float clumps) const { return twig * std::pow(clumps, 1 / 2.2f); }

    void wood(const std::array<vec3, 4>& curve, float from, float to, float lobes = 0, float flare = 0) {
        float length = 0;
        for (int i = 1; i <= 8; ++i) length += glm::distance(bezier(curve, (i - 1) / 8.0f), bezier(curve, i / 8.0f));
        const int segments = std::clamp(static_cast<int>(length / .3f), 1, 12);
        std::vector<Ring> rings;
        for (int i = 0; i <= segments; ++i) {
            const float t = static_cast<float>(i) / segments;
            const vec3 p = bezier(curve, t);
            const float radius = glm::mix(from, to, t) * (1 + flare * std::exp(-14 * t));
            // Old wood is grey and blotched with lichen; a young twig is still green-brown.
            const vec3 tint =
                glm::mix(kTwig, bark, std::clamp(radius / .03f, 0.0f, 1.0f)) * random.between(.86f, 1.14f);
            rings.push_back({p, radius, tint, {-2, sway(p)}});
        }
        const unsigned sides = from > .09f ? 11 : from > .035f ? 7 : from > .014f ? 5 : from > .008f ? 4 : 3;
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        branch(mesh, rings, sides, lobes, random.between(0, 2 * kPi));
        woods.push_back({first, static_cast<std::uint32_t>(mesh.vertices.size()) - first, from});
    }

    void leaf(vec3 base, vec3 forward, vec3 normal, float length, float wide, float fold, vec3 tint, vec3 shading) {
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        printLeaf(mesh, anyPrint(random), base, forward, normal, length, wide, fold, tint * tone, sway(base) + .02f,
                  shading);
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
MeshData bromeliads(std::uint32_t seed, int detail) {
    Random random(seed);
    MeshData mesh;
    for (int rosette = 0; rosette < 7; ++rosette) {
        const vec3 origin = outward(random.between(0, 2 * kPi)) * random.between(0.06f, 0.84f);
        const float scale = random.between(.62f, 1.26f);
        const vec3 outer = glm::mix(vec3(.68f, 1.07f, .76f), vec3(1.69f, .72f, .89f), random.between(0, 1));
        for (int l = 0; l < 18; ++l) {
            const float age = float(l) / 17;
            const vec3 radial = outward(l * 2.39996f + rosette * .77f + random.between(-.12f, .12f));
            const vec3 offset =
                scale * (radial * random.between(.35f, .65f) * (1 - .88f * age) + kUp * (.09f + .39f * age));
            const vec3 tint = glm::mix(outer, vec3(2.16f, .63f, .73f), age * age);
            scannedLeaf(mesh, random, origin, offset, tint * random.between(.81f, 1.15f), .73f, .16f + .13f * (1 - age),
                        -.65f, .10f + .31f * (1 - age), detail);
        }
    }
    render::computeTangents(mesh);
    return mesh;
}
// A shallow limestone curb and its recessed root bed share a mesh. Variation in the coarse mulch is
// geometry and vertex colour, so even the nearest planted island has an irregular soil surface.
MeshData treeWell() {
    MeshData mesh;
    constexpr int sides = 80;
    constexpr vec3 stone{0.47f, 0.43f, 0.36f};
    constexpr vec3 soil{0.065f, 0.042f, 0.024f};
    constexpr vec2 profile[] = {{1.35f, 0.0f},   {1.35f, 0.24f}, {1.33f, 0.265f},
                                {1.22f, 0.265f}, {1.20f, 0.24f}, {1.20f, 0.17f}};
    for (int j = 0; j + 1 < int(std::size(profile)); ++j) {
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        const vec2 d = glm::normalize(profile[j + 1] - profile[j]);
        for (int i = 0; i < sides; ++i) {
            const vec3 radial = outward(2 * kPi * i / sides);
            const vec3 n = radial * d.y - kUp * d.x;
            for (const auto edge : {profile[j], profile[j + 1]})
                vertex(mesh, radial * edge.x + kUp * edge.y, n, stone, {});
            const auto a = first + 2 * i, b = first + 2 * ((i + 1) % sides);
            mesh.indices.insert(mesh.indices.end(), {a, a + 1, b + 1, a, b + 1, b});
        }
    }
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
} // namespace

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
    std::array<Meshes, 2> shrubs;
    // Broadleaf trees and shrubs: every variant grows from its own seed and plan, so the garden has no two alike in
    // view, and their leaves take the same scan as the planting on the deck.
    struct Kind {
        std::vector<Meshes> meshes;
        std::vector<CanopyExtent> extents;
    };
    Kind almonds, laurels, grapeTrees, grapes;
    const auto grow = [&](Kind& kind, const Details& details, std::string_view name) -> Result<void> {
        kind.extents.push_back(windExtent(details[0]));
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

    const auto well = scene.addMesh(treeWell().desc("Limestone tree well and mulch"));
    if (!well) return Error{well.error()};
    const auto wellMaterial =
        scene.addMaterial({.roughness = 0.70f, .name = "Limestone and bark chips", .wetness = 0.8f});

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
    // The solitaire wells line the open ends of the deck. Bromeliads and money trees in the elongated
    // beds frame the walk. The trunk's actual root sits in the soil even when its shaft is naturally curved.
    const auto& islands = kPalmWells;
    for (std::size_t i = 0; i < islands.size(); ++i) {
        const vec3 center = islands[i];
        scene.addInstance({.mesh = *well, .material = wellMaterial, .transform = glm::translate(glm::mat4(1), center)});
        const vec3 soil = center + kUp * 0.194f;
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
    for (int i = 0; i < 44; ++i) {
        const float angle = -kPi + (i + planting.between(-0.28f, 0.28f)) * (2 * kPi / 44);
        const vec3 p = outward(angle) * planting.between(32, 66) - 2.25f * kUp;
        if (outsideBuildings(p)) plantPalm(4 + i % 4, p, planting.between(0.84f, 1.75f));
    }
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
        plant(kind.meshes[variant], root, size, .6f * extent.height);
        // Each tree's foliage has its own shade of green, as soil, age and salt give it.
        m_plants.back().tint =
            glm::vec4(planting.between(.88f, 1.08f), planting.between(.92f, 1.06f), planting.between(.84f, 1.10f), 1);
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
    for (int attempt = 0, planted = 0; attempt < 2000 && planted < 78; ++attempt) {
        const vec3 p = outward(planting.between(0, 2 * kPi)) * planting.between(31.5f, 40.0f) - 2.25f * kUp;
        if (!outsideBuildings(p) || !clear(shrubStands, p, 1.7f) || !clear(stands, p, 1.1f)) continue;
        if (plantBroadleaf(grapes, p, planting.between(.85f, 1.3f), true)) shrubStands.push_back(p), ++planted;
    }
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

} // namespace squall
