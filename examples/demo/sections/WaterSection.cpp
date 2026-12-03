// Water: a sea around a small island (docs/water.md). The island's beach runs into a lagoon two to three metres deep
// over sand, seagrass and rock, closed by a reef, beyond which the bottom drops away: the water's colour is its depth
// and what lies under it. A pier with a moored boat and three buoys ride the waves the picture shows: they ask
// water::Surface, the same wave field evaluated on the CPU, where the surface is. The sea state (wind, swell,
// choppiness), the water's look and the quality level are the section's controls; views from the beach, from the
// air and out on the open sea. The weather's presets put rain, snow or a thunderstorm over it; at night the moon
// takes the sun's place, and lamps on the pier, on the boat and under the water light it (those under it glow in the
// water).
//
//
// The island and its rocks are the water's bed (InstanceDesc::waterBed): the waves fade over their shallows, the long
// ones first, foam washes up the beach, and what floats takes the same water (water::Waves::shoals). Under way the
// boat is a body
// in a physics world of its own: quench_physics' Buoyancy holds it on the waves, an engine and a rudder move it, it
// leaves a wake (Scene::addWake) and throws spray at the bow (a particle system); moored it rides the waves where it
// lies, as the buoys do.

#include "Demo.h"

#include <quench/physics/Buoyancy.h>
#include <quench/physics/PhysicsWorld.h>
#include <quench/render/Daylight.h>
#include <quench/water/Water.h>
#include <quench/weather/Weather.h>

#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>

#include <glm/ext/matrix_transform.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <memory>
#include <vector>

namespace demo {
namespace {

using namespace quench;
using namespace quench::render;
namespace wx = quench::weather;

enum class View : int { Lagoon, Beach, Air, Pier, OpenSea, Low, Under, Count };
constexpr std::array<const char*, std::size_t(View::Count)> kViewNames{
    "Over the lagoon", "On the beach", "From the air", "At the pier", "Open sea", "Into the sun", "Under the water"};
constexpr std::array<std::string_view, std::size_t(View::Count)> kViewIds{"lagoon", "beach", "air",  "pier",
                                                                          "sea",    "low",   "under"};

struct SeaPreset {
    const char* name;
    std::string_view id;
    float wind;        // m/s
    float swell;       // m
    float swellPeriod; // s
};
constexpr std::array<SeaPreset, 5> kSeas{{
    {"Calm", "calm", 3.0f, 0.12f, 9.0f},
    {"Breeze", "breeze", 6.5f, 0.3f, 10.0f},
    {"Fresh wind", "fresh", 11.0f, 0.8f, 11.0f},
    {"Gale", "gale", 17.0f, 1.6f, 12.0f},
    {"Storm", "storm", 28.0f, 4.5f, 15.0f},
}};

struct LookPreset {
    const char* name;
    std::string_view id;
    glm::vec3 absorption;
    glm::vec3 scattering;
};
// Clear tropical water; a greener coastal sea (more of everything, plankton); a brown, silty one.
constexpr std::array<LookPreset, 3> kLooks{{
    {"Clear", "clear", {0.42f, 0.063f, 0.019f}, {0.0018f, 0.0052f, 0.0074f}},
    {"Coastal", "coastal", {0.52f, 0.11f, 0.12f}, {0.012f, 0.03f, 0.022f}},
    {"Silty", "silty", {0.55f, 0.32f, 0.5f}, {0.14f, 0.12f, 0.07f}},
}};

// The lamps' light: the lanterns over the water, and the lamps under it, whose light the water turns to its own
// colour within a few metres.
constexpr glm::vec3 kWarmLight{1.0f, 0.66f, 0.36f};
constexpr glm::vec3 kPaleLight{0.8f, 1.0f, 0.88f};

// The sky over the sea: the weather's clouds and what falls from them. The rain and the snow are drawn at the water's
// quality level; they fall on the island and through the air, the water itself does not know them yet (part 2).
struct SkyPreset {
    const char* name;
    std::string_view id;
    float coverage;
    wx::CloudType type;
    float typeVariation;
    float precipitation;
    float cirrus;
    float temperature; // degrees C at the water: at or below 0 it snows
    float gusts;
    // wx::Settings::lightning; 0: none. The whole sky is a raining cumulonimbus in the storm, hundreds of km^2 of
    // it within sight: 0.12 is a flash every few seconds there.
    float lightning;
};
constexpr std::array<SkyPreset, 7> kSkies{{
    {"Fair", "fair", 0.09f, wx::CloudType::Cumulus, 0.15f, 0.0f, 0.0f, 15.0f, 0.0f, 0.0f},
    {"Clear", "clear", 0.0f, wx::CloudType::Cumulus, 0.15f, 0.0f, 0.3f, 15.0f, 0.0f, 0.0f},
    {"Cloudy", "cloudy", 0.45f, wx::CloudType::Towering, 0.3f, 0.0f, 0.2f, 15.0f, 0.2f, 0.0f},
    {"Overcast", "overcast", 1.0f, wx::CloudType::Stratus, 0.1f, 0.0f, 0.0f, 15.0f, 0.2f, 0.0f},
    {"Rain", "rain", 1.0f, wx::CloudType::Stratus, 0.1f, 1.0f, 0.0f, 15.0f, 0.4f, 0.0f},
    {"Thunderstorm", "storm", 0.9f, wx::CloudType::Cumulonimbus, 0.2f, 1.0f, 0.0f, 15.0f, 0.7f, 0.12f},
    {"Snow", "snow", 1.0f, wx::CloudType::Stratus, 0.1f, 1.0f, 0.0f, -4.0f, 0.3f, 0.0f},
}};

// ---- noise

float gridNoise(glm::ivec2 p) {
    std::uint32_t h = std::uint32_t(p.x) * 0x8da6b343u ^ std::uint32_t(p.y) * 0xd8163841u;
    h ^= h >> 15;
    h *= 0x2c1b3c6du;
    h ^= h >> 12;
    h *= 0x297a2d39u;
    h ^= h >> 15;
    return float(h & 0xffffffu) / float(0x1000000);
}

// Value noise, 0..1, one cell per unit.
float valueNoise(glm::vec2 p) {
    const glm::vec2 cell = glm::floor(p);
    const glm::vec2 f = p - cell;
    const glm::vec2 u = f * f * (3.0f - 2.0f * f);
    const glm::ivec2 i(cell);
    const float a = gridNoise(i), b = gridNoise(i + glm::ivec2(1, 0));
    const float c = gridNoise(i + glm::ivec2(0, 1)), d = gridNoise(i + glm::ivec2(1, 1));
    return glm::mix(glm::mix(a, b, u.x), glm::mix(c, d, u.x), u.y);
}

// 0..1, around 0.5.
float fbm(glm::vec2 p, int octaves) {
    float sum = 0.0f, amplitude = 0.5f, total = 0.0f;
    for (int i = 0; i < octaves; ++i) {
        sum += amplitude * valueNoise(p + glm::vec2(31.7f, 11.3f) * float(i));
        total += amplitude;
        amplitude *= 0.5f;
        p *= 2.03f;
    }
    return sum / total;
}

// ---- the island and the seabed

// The ground's height (m above the water at rest) by the distance from the island's middle: the hill, the beach, the
// lagoon, the reef at its rim, the drop into the deep.
struct Knot {
    float r, h;
};
constexpr std::array<Knot, 19> kProfile{{{0.0f, 15.0f},
                                         {45.0f, 12.5f},
                                         {85.0f, 4.8f},
                                         {104.0f, 2.2f},
                                         {112.0f, 1.0f},
                                         {118.0f, 0.3f},
                                         {122.0f, 0.0f},
                                         {127.0f, -0.3f},
                                         {134.0f, -1.0f},
                                         {146.0f, -1.6f},
                                         {165.0f, -2.0f},
                                         {230.0f, -2.8f},
                                         {300.0f, -3.2f},
                                         {345.0f, -1.6f},
                                         {372.0f, -1.2f},
                                         {410.0f, -7.0f},
                                         {500.0f, -30.0f},
                                         {700.0f, -70.0f},
                                         {2600.0f, -300.0f}}};

float profile(float r) {
    const std::size_t last = kProfile.size() - 1;
    if (r <= kProfile[0].r) return kProfile[0].h;
    if (r >= kProfile[last].r) return kProfile[last].h;
    std::size_t i = 0;
    while (kProfile[i + 1].r < r) ++i;
    const auto slope = [&](std::size_t k) {
        const std::size_t a = k == 0 ? 0 : k - 1, b = std::min(k + 1, last);
        return (kProfile[b].h - kProfile[a].h) / (kProfile[b].r - kProfile[a].r);
    };
    const float d = kProfile[i + 1].r - kProfile[i].r;
    const float t = (r - kProfile[i].r) / d, t2 = t * t, t3 = t2 * t;
    return (2.0f * t3 - 3.0f * t2 + 1.0f) * kProfile[i].h + (t3 - 2.0f * t2 + t) * d * slope(i) +
           (-2.0f * t3 + 3.0f * t2) * kProfile[i + 1].h + (t3 - t2) * d * slope(i + 1);
}

// How much longer the island is along x than along z.
constexpr float kIslandStretch = 1.25f;

struct Ground {
    float height = 0.0f; // m above the water at rest
    float rock = 0.0f;   // 0..1: an outcrop of the seabed
    float coast = 0.0f;  // the distance from the island's middle the profile was read at (m)
};

Ground groundAt(glm::vec2 p) {
    Ground g;
    // An island longer along x, its coast in lobes and, along the beach, in cusps and small coves.
    const glm::vec2 q(p.x / kIslandStretch, p.y);
    const float r = glm::length(q);
    const float lobes = (fbm(p / 190.0f + glm::vec2(3.1f, 8.7f), 2) - 0.5f) * 2.0f;
    const float cusps = 11.0f * (fbm(p / 31.0f + glm::vec2(7.3f, 1.9f), 2) - 0.5f) +
                        3.0f * (valueNoise(p / 11.0f + glm::vec2(2.0f, 9.0f)) - 0.5f);
    g.coast = std::max(r + 30.0f * lobes * glm::smoothstep(20.0f, 110.0f, r) +
                           cusps * glm::smoothstep(70.0f, 105.0f, r) * (1.0f - glm::smoothstep(150.0f, 210.0f, r)),
                       0.0f);
    float h = profile(g.coast);
    if (h > 0.4f) {
        // Dunes and hummocks, more of them higher up.
        h += 1.1f * (fbm(p / 21.0f, 3) - 0.5f) * glm::smoothstep(1.2f, 3.5f, h);
    } else if (h < -0.4f) {
        const float under = glm::smoothstep(0.4f, 1.2f, -h);
        h += 0.14f * (valueNoise(p / 4.3f) - 0.5f) * under;
        // Rock in the lagoon, more of it along the reef; it stays under the water.
        const float reef = 1.0f - glm::smoothstep(18.0f, 46.0f, std::abs(g.coast - 360.0f));
        const float mask = fbm(p / 36.0f + glm::vec2(19.0f, 4.0f), 3) + 0.16f * reef;
        g.rock = glm::smoothstep(0.6f, 0.72f, mask) * (1.0f - glm::smoothstep(8.0f, 16.0f, -h));
        h += std::min(0.8f * g.rock, std::max(-h - 0.35f, 0.0f));
    }
    g.height = h;
    return g;
}

// The ground's colour (linear) and, in alpha, how much grass grows there: sand and, under the water, sand, seagrass
// and rock. The sand surface (shaders/sand.hlsl) draws the grass with a ragged edge from the alpha and adds what is
// finer than a texel; without it (`baked`) the grass is blended in here.
glm::vec4 groundColor(glm::vec2 p, const Ground& g, bool baked) {
    const float mottle = valueNoise(p / 6.0f);
    const float fine = valueNoise(p / 1.7f);
    const glm::vec3 sand = glm::vec3(0.5f, 0.405f, 0.26f) * (0.9f + 0.14f * mottle + 0.06f * fine);
    if (g.height > 0.0f) {
        const float line = 2.4f + 1.5f * (fbm(p / 15.0f, 2) - 0.5f);
        const float grown = glm::smoothstep(line - 0.7f, line + 0.7f, g.height);
        if (!baked) return {sand, grown};
        const glm::vec3 grass = glm::mix(glm::vec3(0.07f, 0.13f, 0.035f), glm::vec3(0.17f, 0.22f, 0.07f),
                                         fbm(p / 9.0f + glm::vec2(5.0f, 2.0f), 2));
        return {glm::mix(sand, grass, glm::smoothstep(0.3f, 0.7f, grown)), 0.0f};
    }
    const glm::vec3 bed = glm::vec3(0.58f, 0.52f, 0.38f) * (0.9f + 0.16f * mottle);
    const glm::vec3 rock = glm::mix(glm::vec3(0.07f, 0.065f, 0.055f), glm::vec3(0.16f, 0.14f, 0.11f), fine);
    // Seagrass in meadows where the lagoon is deep enough, not on rock.
    const float meadow = glm::smoothstep(0.52f, 0.6f, fbm(p / 52.0f + glm::vec2(41.0f, 13.0f), 3)) *
                         glm::smoothstep(1.2f, 2.0f, -g.height) * (0.75f + 0.25f * fine);
    const glm::vec3 grass = glm::mix(glm::vec3(0.02f, 0.05f, 0.02f), glm::vec3(0.05f, 0.1f, 0.04f), mottle);
    const glm::vec3 color = glm::mix(bed, grass, meadow * 0.92f);
    return {glm::mix(color, rock, g.rock), 0.0f};
}

// The ground's grid: cells of kFineCell out to kFine of them from the middle, then kCoarse growing ones out to
// kGroundRadius, where the bottom is far too deep to show.
constexpr int kFine = 160;
constexpr float kFineCell = 2.5f;
constexpr int kCoarse = 40;
constexpr float kGroundRadius = 2600.0f;
constexpr int kGroundSide = 2 * (kFine + kCoarse) + 1;

float gridPosition(int i) {
    const int a = std::abs(i);
    float x = kFineCell * float(std::min(a, kFine));
    if (a > kFine) {
        const float k = float(a - kFine);
        const float grow = (kGroundRadius - kFineCell * float(kFine + kCoarse)) / float(kCoarse * kCoarse);
        x += kFineCell * k + grow * k * k;
    }
    return i < 0 ? -x : x;
}

// The side of the square the ground's colour texture covers (m).
constexpr float kTextureSpan = 1280.0f;
constexpr int kTextureSize = 1024;

MeshData groundMesh() {
    MeshData mesh;
    const int half = kFine + kCoarse, side = kGroundSide;
    std::vector<float> heights(std::size_t(side) * std::size_t(side));
    for (int j = 0; j < side; ++j)
        for (int i = 0; i < side; ++i)
            heights[std::size_t(j * side + i)] = groundAt({gridPosition(i - half), gridPosition(j - half)}).height;
    const auto at = [&](int i, int j) {
        return heights[std::size_t(std::clamp(j, 0, side - 1) * side + std::clamp(i, 0, side - 1))];
    };
    mesh.vertices.reserve(heights.size());
    for (int j = 0; j < side; ++j)
        for (int i = 0; i < side; ++i) {
            const float x = gridPosition(i - half), z = gridPosition(j - half);
            const float dx = gridPosition(std::min(i + 1, side - 1) - half) - gridPosition(std::max(i - 1, 0) - half);
            const float dz = gridPosition(std::min(j + 1, side - 1) - half) - gridPosition(std::max(j - 1, 0) - half);
            const glm::vec3 normal = glm::normalize(
                glm::vec3(-(at(i + 1, j) - at(i - 1, j)) / dx, 1.0f, -(at(i, j + 1) - at(i, j - 1)) / dz));
            mesh.vertices.push_back({{x, at(i, j), z},
                                     normal,
                                     {x / kTextureSpan + 0.5f, z / kTextureSpan + 0.5f},
                                     glm::vec4(1.0f),
                                     glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)});
        }
    mesh.indices.reserve(std::size_t(side - 1) * std::size_t(side - 1) * 6);
    for (int j = 0; j + 1 < side; ++j)
        for (int i = 0; i + 1 < side; ++i) {
            const auto a = std::uint32_t(j * side + i), b = a + 1, c = a + std::uint32_t(side), d = c + 1;
            mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
        }
    return mesh;
}

std::byte srgbByte(float linear) {
    const float c = std::clamp(linear, 0.0f, 1.0f);
    const float s = c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return std::byte(std::uint8_t(std::lround(s * 255.0f)));
}

std::vector<std::byte> groundTexture(bool baked) {
    std::vector<std::byte> pixels(std::size_t(kTextureSize) * std::size_t(kTextureSize) * 4);
    for (int y = 0; y < kTextureSize; ++y)
        for (int x = 0; x < kTextureSize; ++x) {
            const glm::vec2 p((float(x) + 0.5f) / float(kTextureSize) * kTextureSpan - 0.5f * kTextureSpan,
                              (float(y) + 0.5f) / float(kTextureSize) * kTextureSpan - 0.5f * kTextureSpan);
            const glm::vec4 color = groundColor(p, groundAt(p), baked);
            std::byte* out = &pixels[(std::size_t(y) * std::size_t(kTextureSize) + std::size_t(x)) * 4];
            out[0] = srgbByte(color.r);
            out[1] = srgbByte(color.g);
            out[2] = srgbByte(color.b);
            out[3] = std::byte(std::uint8_t(std::lround(std::clamp(color.a, 0.0f, 1.0f) * 255.0f)));
        }
    return pixels;
}

// ---- things made of parts

void append(MeshData& to, const MeshData& part, const glm::mat4& transform, const glm::vec3& color) {
    const auto base = std::uint32_t(to.vertices.size());
    const glm::mat3 linear(transform);
    const glm::mat3 normalMatrix = glm::transpose(glm::inverse(linear));
    for (Vertex v : part.vertices) {
        v.position = glm::vec3(transform * glm::vec4(v.position, 1.0f));
        v.normal = glm::normalize(normalMatrix * v.normal);
        v.tangent = glm::vec4(glm::normalize(linear * glm::vec3(v.tangent)), v.tangent.w);
        v.color = glm::vec4(color, 1.0f);
        to.vertices.push_back(v);
    }
    for (const std::uint32_t index : part.indices) to.indices.push_back(base + index);
}

// A closed post: a cylinder with a lid.
void appendPost(MeshData& to, glm::vec3 foot, float radius, float height, const glm::vec3& color) {
    append(to, cylinderMesh(radius, height * 0.5f, 12), placed(foot + glm::vec3(0.0f, height * 0.5f, 0.0f)), color);
    append(to, diskMesh(radius, 12), placed(foot + glm::vec3(0.0f, height, 0.0f)), color);
}

void smoothNormals(MeshData& mesh) {
    for (Vertex& v : mesh.vertices) v.normal = glm::vec3(0.0f);
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        Vertex& a = mesh.vertices[mesh.indices[i]];
        Vertex& b = mesh.vertices[mesh.indices[i + 1]];
        Vertex& c = mesh.vertices[mesh.indices[i + 2]];
        const glm::vec3 n = glm::cross(b.position - a.position, c.position - a.position);
        a.normal += n;
        b.normal += n;
        c.normal += n;
    }
    for (Vertex& v : mesh.vertices)
        v.normal = glm::dot(v.normal, v.normal) > 1e-12f ? glm::normalize(v.normal) : glm::vec3(0.0f, 1.0f, 0.0f);
}

// A rock: a sphere pushed in and out by noise, lighter where it faces up.
MeshData rockMesh(float seed) {
    MeshData mesh = sphereMesh(1.0f, 18, 28);
    for (Vertex& v : mesh.vertices) {
        const glm::vec3 d = glm::normalize(v.position);
        const glm::vec2 a(d.x * 1.7f + d.y * 0.9f + seed, d.z * 1.7f - d.y * 0.6f + seed * 1.7f);
        const float r = 0.62f + 0.62f * fbm(a + glm::vec2(4.0f), 4);
        v.position = d * r;
        const float shade = 0.7f + 0.6f * valueNoise(a * 3.1f);
        v.color = glm::vec4(glm::vec3(0.33f, 0.3f, 0.26f) * shade, 1.0f);
    }
    smoothNormals(mesh);
    return mesh;
}

// The pier: from its landward end at the origin along -z, the deck at y = 0 (planks across, two beams under them,
// posts down into the bed and up to a rail's height every few metres).
constexpr float kPierLength = 60.0f;
constexpr float kPierHalfWidth = 1.2f;

MeshData pierMesh() {
    MeshData mesh;
    Random random{0x9137u};
    const glm::vec3 wood(0.27f, 0.19f, 0.12f);
    const float plank = 0.3f;
    for (float z = 0.0f; z < kPierLength; z += plank) {
        const float tone = random.uniform(0.72f, 1.12f);
        append(mesh, boxMesh({kPierHalfWidth, 0.03f, plank * 0.5f - 0.02f}), placed({0.0f, -0.03f, -z - plank * 0.5f}),
               wood * tone);
    }
    for (const float x : {-0.85f, 0.85f})
        append(mesh, boxMesh({0.08f, 0.1f, kPierLength * 0.5f}), placed({x, -0.16f, -kPierLength * 0.5f}), wood * 0.7f);
    for (float z = 1.0f; z < kPierLength + 0.5f; z += 5.8f)
        for (const float x : {-kPierHalfWidth - 0.05f, kPierHalfWidth + 0.05f})
            appendPost(mesh, {x, -6.0f, -z}, 0.13f, 6.6f, wood * random.uniform(0.6f, 0.85f));
    return mesh;
}

// A small open boat, its bow toward -z, the origin on the waterline amidships: a hull of flat strakes between
// stations, a deck, a cabin.
constexpr float kBoatLength = 6.4f;
constexpr float kBoatBeam = 1.1f; // half the width

MeshData boatMesh() {
    MeshData mesh;
    const glm::vec3 white(0.82f, 0.82f, 0.8f), stripe(0.03f, 0.08f, 0.22f), bottom(0.3f, 0.045f, 0.035f);
    const glm::vec3 deck(0.36f, 0.26f, 0.15f);
    const int stations = 14;
    struct Station {
        float z;
        std::array<glm::vec2, 5> points; // x, y from the port rail over the keel to the starboard rail
        float deck;
    };
    std::vector<Station> hull;
    for (int i = 0; i <= stations; ++i) {
        const float s = float(i) / float(stations); // 0 the stern, 1 the bow
        const float beam =
            kBoatBeam * (0.84f + 0.16f * glm::smoothstep(0.0f, 0.3f, s)) * (1.0f - std::pow(s, 2.6f)) + 0.02f;
        const float keel = 0.42f * (1.0f - 0.55f * s * s);
        const float rail = 0.55f + 0.42f * s * s;
        Station station;
        station.z = kBoatLength * (0.5f - s);
        station.points = {glm::vec2(-beam, rail), glm::vec2(-beam * 0.86f, -keel * 0.25f), glm::vec2(0.0f, -keel),
                          glm::vec2(beam * 0.86f, -keel * 0.25f), glm::vec2(beam, rail)};
        station.deck = rail - 0.16f;
        hull.push_back(station);
    }
    const auto quad = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, const glm::vec3& color) {
        const glm::vec3 n = glm::normalize(glm::cross(b - a, d - a));
        const auto base = std::uint32_t(mesh.vertices.size());
        for (const glm::vec3& p : {a, b, c, d})
            mesh.vertices.push_back({p, n, {0.0f, 0.0f}, glm::vec4(color, 1.0f), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)});
        mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    };
    for (int i = 0; i < stations; ++i) {
        const Station& a = hull[std::size_t(i)];
        const Station& b = hull[std::size_t(i + 1)];
        for (std::size_t k = 0; k < 4; ++k) {
            const bool side = k == 0 || k == 3;
            const glm::vec3 a0(a.points[k], a.z), a1(a.points[k + 1], a.z);
            const glm::vec3 b0(b.points[k], b.z), b1(b.points[k + 1], b.z);
            if (side) {
                // The strake in two: white, with a dark band under the rail.
                const float t = k == 0 ? 0.22f : 0.78f;
                const glm::vec3 am = glm::mix(a0, a1, t), bm = glm::mix(b0, b1, t);
                quad(a0, am, bm, b0, k == 0 ? stripe : white);
                quad(am, a1, b1, bm, k == 0 ? white : stripe);
            } else {
                quad(a0, a1, b1, b0, bottom);
            }
        }
        const float in = 0.93f;
        quad({a.points[0].x * in, a.deck, a.z}, {a.points[4].x * in, a.deck, a.z}, {b.points[4].x * in, b.deck, b.z},
             {b.points[0].x * in, b.deck, b.z}, deck);
    }
    // The transom.
    const Station& stern = hull.front();
    for (std::size_t k = 0; k < 4; ++k)
        quad({stern.points[k], stern.z}, {0.0f, stern.points[0].y, stern.z}, {0.0f, stern.points[0].y, stern.z},
             {stern.points[k + 1], stern.z}, white);
    append(mesh, boxMesh({0.62f, 0.42f, 0.8f}), placed({0.0f, 0.83f, 0.9f}), white);
    append(mesh, boxMesh({0.7f, 0.035f, 0.92f}), placed({0.0f, 1.28f, 0.95f}), stripe);
    append(mesh, boxMesh({0.63f, 0.14f, 0.5f}), placed({0.0f, 0.98f, 0.62f}), glm::vec3(0.02f, 0.03f, 0.04f));
    return mesh;
}

// A buoy: a float, a tower with a band and a lamp; the origin on its waterline.
MeshData buoyMesh() {
    MeshData mesh;
    const glm::vec3 red(0.55f, 0.03f, 0.02f), white(0.8f), dark(0.03f, 0.03f, 0.035f);
    appendPost(mesh, {0.0f, -0.55f, 0.0f}, 0.62f, 0.9f, red);
    appendPost(mesh, {0.0f, -1.5f, 0.0f}, 0.2f, 1.0f, dark);
    appendPost(mesh, {0.0f, 0.35f, 0.0f}, 0.22f, 0.55f, red);
    appendPost(mesh, {0.0f, 0.9f, 0.0f}, 0.23f, 0.3f, white);
    appendPost(mesh, {0.0f, 1.2f, 0.0f}, 0.22f, 0.45f, red);
    append(mesh, sphereMesh(0.17f, 8, 12), placed({0.0f, 1.78f, 0.0f}), glm::vec3(0.9f, 0.75f, 0.1f));
    return mesh;
}

// The lighthouse on the hill; the origin at its foot.
MeshData lighthouseMesh() {
    MeshData mesh;
    const glm::vec3 white(0.82f, 0.81f, 0.78f), red(0.5f, 0.04f, 0.03f), dark(0.03f, 0.035f, 0.04f);
    appendPost(mesh, {0.0f, -2.0f, 0.0f}, 2.1f, 7.0f, white);
    appendPost(mesh, {0.0f, 5.0f, 0.0f}, 2.0f, 3.2f, red);
    appendPost(mesh, {0.0f, 8.2f, 0.0f}, 1.9f, 5.0f, white);
    appendPost(mesh, {0.0f, 13.2f, 0.0f}, 2.6f, 0.22f, dark);
    appendPost(mesh, {0.0f, 13.42f, 0.0f}, 1.25f, 1.7f, glm::vec3(0.75f, 0.8f, 0.82f));
    append(mesh, sphereMesh(1.0f, 10, 20), placed({0.0f, 15.12f, 0.0f}, {1.5f, 0.9f, 1.5f}), red);
    return mesh;
}

class WaterSection final : public Section {
public:
    WaterSection() {
        settings.water = Water::Medium;
        settings.clouds = Clouds::Volumetric;
        settings.cloudResolution = 0.5f;
        settings.cloudTemporal = true;
        setView(View::Lagoon);
    }

    std::string_view id() const override { return "water"; }
    std::string_view title() const override { return "Water"; }
    std::string_view about() const override {
        return "A sea whose waves follow the wind: the colour of the water is its depth and what lies under it, the "
               "sky and the sun reflect in it, foam marks where crests break. The boat and the buoys ride the same "
               "waves, asked on the CPU; the waves fade over the shallows and wash up the beach. Under way the boat "
               "is a floating body with an engine and a rudder, and leaves a wake. At night the lamps under the water "
               "glow in it.";
    }

    Result<void> init(Context& c) override {
        if (c.app.mobile()) {
            settings.water = Water::Low;
            m_clouds = false;
        }
        m_jobs = &c.app.jobs();
        m_scene.emplace(c.app.device());
        Scene& s = *m_scene;
        const Result<MeshId> ground = addMesh(s, groundMesh());
        const Result<MeshId> pier = addMesh(s, pierMesh());
        const Result<MeshId> boat = addMesh(s, boatMesh());
        const Result<MeshId> buoy = addMesh(s, buoyMesh());
        const Result<MeshId> lighthouse = addMesh(s, lighthouseMesh());
        const Result<MeshId> bulb = addMesh(s, sphereMesh(1.0f, 10, 16));
        const std::array<Result<MeshId>, 3> rocks{addMesh(s, rockMesh(1.0f)), addMesh(s, rockMesh(7.3f)),
                                                  addMesh(s, rockMesh(15.9f))};
        for (const Result<MeshId>* m :
             {&ground, &pier, &boat, &buoy, &lighthouse, &bulb, &rocks[0], &rocks[1], &rocks[2]})
            if (!*m) return Error{m->error()};

        const std::vector<std::byte> pixels = groundTexture(!c.sand);
        const Result<TextureId> colors = s.addTexture({.width = std::uint32_t(kTextureSize),
                                                       .height = std::uint32_t(kTextureSize),
                                                       .pixels = pixels,
                                                       .name = "island"});
        if (!colors) return Error{colors.error()};
        // The island's sand surface (shaders/sand.hlsl): grain, ripple marks, the damp band and the grass's edge.
        MaterialDesc groundMaterial{.surface = c.sand, .roughness = 0.92f, .name = "island"};
        groundMaterial.textures[0] = *colors;
        groundMaterial.params[0] = glm::vec4(0.0f, 0.0f, kIslandStretch, 0.0f);
        // The island and its rocks are the water's bed: the waves fade over their shallows, foam washes up them.
        m_bed.push_back(s.addInstance({.mesh = *ground, .material = s.addMaterial(groundMaterial), .waterBed = true}));

        const MaterialId painted = s.addMaterial({.roughness = 0.55f, .name = "painted"});
        const MaterialId wood = s.addMaterial({.roughness = 0.85f, .name = "wood"});
        const MaterialId stone = s.addMaterial({.roughness = 0.9f, .name = "rock"});
        const MaterialId hull = s.addMaterial({.roughness = 0.4f, .doubleSided = true, .name = "hull"});

        // The pier from the beach out into the lagoon, its deck 0.9 m over the water.
        s.addInstance({.mesh = *pier, .material = wood, .transform = placed(kPierFoot)});
        const glm::vec2 hill(-18.0f, 12.0f);
        s.addInstance(
            {.mesh = *lighthouse, .material = painted, .transform = placed({hill.x, groundAt(hill).height, hill.y})});
        // Rocks: a group that stands out of the lagoon, a few on the beach.
        struct Rock {
            glm::vec2 at;
            glm::vec3 size;
            float sink; // how far its middle lies under the ground there (in its height)
        };
        const std::array<Rock, 12> placedRocks{{{{-52.0f, -196.0f}, {5.5f, 6.5f, 4.6f}, 0.2f},
                                                {{-60.5f, -191.0f}, {3.6f, 3.4f, 3.9f}, 0.25f},
                                                {{-46.0f, -203.0f}, {2.9f, 2.4f, 2.6f}, 0.2f},
                                                {{-57.0f, -204.5f}, {2.2f, 3.6f, 2.1f}, 0.15f},
                                                {{-68.0f, -199.0f}, {1.9f, 1.5f, 2.3f}, 0.1f},
                                                {{86.0f, -168.0f}, {4.2f, 3.6f, 3.4f}, 0.2f},
                                                {{92.5f, -173.0f}, {2.4f, 2.9f, 2.6f}, 0.2f},
                                                {{-33.0f, -112.0f}, {1.5f, 1.1f, 1.8f}, 0.3f},
                                                {{-37.5f, -109.5f}, {0.9f, 0.7f, 1.0f}, 0.3f},
                                                {{44.0f, -107.0f}, {1.9f, 1.3f, 1.6f}, 0.35f},
                                                {{48.0f, -104.5f}, {1.0f, 0.8f, 1.1f}, 0.3f},
                                                {{-78.0f, -92.0f}, {2.3f, 1.6f, 2.0f}, 0.35f}}};
        for (std::size_t i = 0; i < placedRocks.size(); ++i) {
            const Rock& rock = placedRocks[i];
            m_bed.push_back(s.addInstance(
                {.mesh = *rocks[i % 3],
                 .material = stone,
                 .transform =
                     placed({rock.at.x, groundAt(rock.at).height + rock.size.y * (0.5f - rock.sink), rock.at.y},
                            rock.size, float(i) * 1.3f),
                 .waterBed = true}));
        }

        m_boat = {.instance = s.addInstance({.mesh = *boat, .material = hull}),
                  .position = kMooring,
                  .yaw = kMooredYaw,
                  .halfLength = kBoatLength * 0.36f,
                  .halfWidth = kBoatBeam * 0.6f,
                  .ride = 0.02f};
        // What the boat does to the water when it moves: its wake, and the spray its bow throws up.
        m_wake = s.addWake({.halfLength = 2.4f, .halfWidth = 0.8f, .draft = 0.25f});
        const Result<ParticleSystemId> spray =
            s.addParticles({.maxParticles = 4096,
                            .seed = 11,
                            .rate = 0.0f,
                            .ratePerMeter = 150.0f,
                            .shape = particles::Shape::Box,
                            .extent = {0.5f, 0.04f, 0.6f},
                            .lifetime = {0.5f, 1.1f},
                            .speed = {1.4f, 4.2f},
                            .direction = {0.0f, 1.0f, 0.0f},
                            .spread = 0.5f,
                            .outward = 0.6f,
                            .inherit = 0.6f,
                            .size = {0.07f, 0.2f},
                            .rotation = {0.0f, 6.28f},
                            .gravity = {0.0f, -9.81f, 0.0f},
                            .drag = 0.9f,
                            .wind = 0.3f,
                            .color = glm::vec3(0.86f, 0.9f, 0.92f),
                            .opacity = 0.5f,
                            .sizeOverLife = {{0.0f, 0.6f}, {1.0f, 2.6f}},
                            .colorOverLife = {{0.0f, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f)},
                                              {0.08f, glm::vec4(1.0f)},
                                              {0.5f, glm::vec4(1.0f, 1.0f, 1.0f, 0.6f)},
                                              {1.0f, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f)}},
                            .blend = particles::Blend::Alpha,
                            .sprite = particles::Sprite::Puff,
                            .softness = 0.25f,
                            .lit = true});
        if (!spray) return Error{spray.error()};
        m_spray = *spray;
        s.setParticlesEmitting(m_spray, false);
        for (const glm::vec2 p : {glm::vec2(-34.0f, -205.0f), glm::vec2(58.0f, -262.0f), glm::vec2(-95.0f, -318.0f)})
            m_buoys.push_back({.instance = s.addInstance({.mesh = *buoy, .material = painted}),
                               .position = p,
                               .yaw = p.x * 0.1f,
                               .halfLength = 0.5f,
                               .halfWidth = 0.5f,
                               .ride = 0.0f});

        // Lamps for the night, off until asked for: low lanterns on three of the pier's posts, lamps on the bed beside
        // it and out in the lagoon, and on the boat a lantern on the cabin's roof, a light that shines ahead over the
        // bow and a lamp that hangs under the keel.
        const MaterialId warmGlow = s.addMaterial(
            {.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), .emissive = kWarmLight * 9.0f, .name = "lantern"});
        const MaterialId paleGlow = s.addMaterial(
            {.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), .emissive = kPaleLight * 7.0f, .name = "water lamp"});
        const auto lamp = [&](LightDesc desc, MaterialId glow, float radius, bool onBoat) {
            desc.castsShadows = false;
            LightDesc off = desc;
            off.intensity = 0.0f;
            m_lamps.push_back({.light = s.addLight(off),
                               .bulb = s.addInstance({.mesh = *bulb,
                                                      .material = glow,
                                                      .transform = placed(desc.position, glm::vec3(radius)),
                                                      .visible = false,
                                                      .castsShadows = false}),
                               .desc = desc,
                               .radius = radius,
                               .onBoat = onBoat});
        };
        for (const float along : {18.4f, 35.8f, 59.0f}) // posts
            lamp({.type = LightType::Point,
                  .color = kWarmLight,
                  .intensity = 3.5f,
                  .position = kPierFoot + glm::vec3(kPierHalfWidth + 0.05f, 0.72f, -along),
                  .range = 12.0f},
                 warmGlow, 0.11f, false);
        const auto underWater = [&](glm::vec2 p) {
            lamp({.type = LightType::Point,
                  .color = kPaleLight,
                  .intensity = kWaterLamp,
                  .position = {p.x, std::min(groundAt(p).height + 0.6f, -0.7f), p.y},
                  .range = 16.0f},
                 paleGlow, 0.14f, false);
        };
        for (const glm::vec2 beside : {glm::vec2(-2.6f, -30.0f), glm::vec2(2.8f, -43.0f), glm::vec2(-2.6f, -55.0f)})
            underWater({kPierFoot.x + beside.x, kPierFoot.z + beside.y});
        for (const glm::vec2 p : {glm::vec2(-10.0f, -184.0f), glm::vec2(-34.0f, -196.0f), glm::vec2(38.0f, -180.0f),
                                  glm::vec2(8.0f, -204.0f)})
            underWater(p);
        lamp({.type = LightType::Point,
              .color = kWarmLight,
              .intensity = 2.5f,
              .position = {0.0f, 1.43f, 0.9f},
              .range = 10.0f},
             warmGlow, 0.09f, true);
        lamp({.type = LightType::Spot,
              .color = glm::vec3(1.0f, 0.95f, 0.85f),
              .intensity = 220.0f,
              .position = {0.0f, 1.42f, 0.0f},
              .direction = glm::normalize(glm::vec3(0.0f, -0.33f, -1.0f)),
              .range = 45.0f,
              .innerAngle = 0.3f,
              .outerAngle = 0.5f},
             warmGlow, 0.1f, true);
        lamp({.type = LightType::Point,
              .color = kPaleLight,
              .intensity = kWaterLamp,
              .position = {0.0f, -1.4f, 0.0f},
              .range = 16.0f},
             paleGlow, 0.13f, true);

        m_sun = s.addLight({.type = LightType::Directional});
        applySea();
        applySun();
        m_weather.setTime(kWeatherStart);
        s.setWeather(m_weather);
        floatThings();
        return {};
    }

    void update(Context& c, double frameDt) override {
        m_stats = c.renderer.stats();
        if (m_freeze) {
            sectionTime = m_clock;
            ++m_stillFrames;
        } else {
            m_clock = sectionTime;
            m_stillFrames = 0;
            m_weather.update(std::min(frameDt, 0.1));
        }
        settings.clouds = m_clouds ? Clouds::Volumetric : Clouds::Off;
        const SkyPreset& sky = kSkies[std::size_t(m_sky)];
        const int level = std::max(int(settings.water), 1);
        const bool falls = sky.precipitation > 0.0f, snows = sky.temperature <= 0.0f;
        settings.rain = falls && !snows ? Rain(level) : Rain::Off;
        settings.snow = falls && snows ? Snow(level) : Snow::Off;
        settings.lightning = sky.lightning > 0.0f;
        m_weather.setWetnessFocus({camera.target.x, camera.target.z});
        m_scene->setWeather(m_weather);
        applySun();
        floatThings();
        if (m_follow)
            camera.target = glm::vec3(m_boat.position.x, m_desc.level + m_boat.height + 1.0f, m_boat.position.y);
    }

    void controls(Context& c) override {
        (void)c;
        ImGui::PushItemWidth(itemWidth());
        int view = int(m_view);
        if (ImGui::Combo("View", &view, kViewNames.data(), int(kViewNames.size()))) setView(View(view));
        if (ImGui::BeginCombo("Sea", m_sea < 0 ? "Custom" : kSeas[std::size_t(m_sea)].name)) {
            for (std::size_t i = 0; i < kSeas.size(); ++i)
                if (ImGui::Selectable(kSeas[i].name, m_sea == int(i))) setSea(int(i));
            ImGui::EndCombo();
        }
        bool sea = false;
        sea |= ImGui::SliderFloat("Wind", &m_wind, 0.0f, 30.0f, "%.1f m/s");
        sea |= ImGui::SliderFloat("Wind from", &m_windFrom, 0.0f, 360.0f, "%.0f deg");
        sea |= ImGui::SliderFloat("Swell", &m_swell, 0.0f, 6.0f, "%.2f m");
        sea |= ImGui::SliderFloat("Swell period", &m_swellPeriod, 6.0f, 16.0f, "%.1f s");
        sea |= ImGui::SliderFloat("Swell from", &m_swellFrom, 0.0f, 360.0f, "%.0f deg");
        sea |= ImGui::SliderFloat("Choppiness", &m_choppiness, 0.0f, 1.4f, "%.2f");
        sea |= ImGui::SliderFloat("Alignment", &m_alignment, 0.0f, 1.0f, "%.2f");
        if (sea) {
            m_sea = -1;
            applySea();
        }
        ImGui::Checkbox("Hold the waves", &m_freeze);
        ImGui::Separator();
        int quality = int(settings.water);
        if (ImGui::Combo("Quality", &quality, "Off\0Low\0Medium\0High\0")) settings.water = Water(quality);
        ImGui::Checkbox("Waves on the GPU", &settings.waterCompute);
        bool shores = m_shores;
        if (ImGui::Checkbox("Shores", &shores)) setShores(shores); // the island as the water's bed
        ImGui::Checkbox("Reflections of the scene", &settings.waterReflections);
        ImGui::Checkbox("Caustics", &settings.waterCaustics);
        ImGui::Checkbox("Wakes", &settings.waterWakes);
        bool look = false;
        if (ImGui::BeginCombo("Water", kLooks[std::size_t(m_look)].name)) {
            for (std::size_t i = 0; i < kLooks.size(); ++i)
                if (ImGui::Selectable(kLooks[i].name, m_look == int(i))) {
                    m_look = int(i);
                    look = true;
                }
            ImGui::EndCombo();
        }
        look |= ImGui::SliderFloat("Murkiness", &m_murk, 0.25f, 4.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
        look |= ImGui::SliderFloat("Foam", &m_foam, 0.0f, 2.0f, "%.2f");
        if (look) applySea();
        ImGui::Separator();
        ImGui::SliderFloat("Sun elevation", &m_elevation, -4.0f, 80.0f, "%.0f deg");
        ImGui::SliderFloat("Sun azimuth", &m_azimuth, 0.0f, 360.0f, "%.0f deg");
        ImGui::Checkbox("Night", &m_night); // the moon where the sun's sliders point
        bool lamps = m_lampsOn;
        if (ImGui::Checkbox("Lamps", &lamps)) setLamps(lamps);
        ImGui::Checkbox("Follow the boat", &m_follow);
        bool sail = m_sail;
        if (ImGui::Checkbox("Cast off", &sail)) setSail(sail); // the boat as a body in the water
        if (m_sail) {
            ImGui::SliderFloat("Throttle", &m_throttle, -0.4f, 1.0f, "%.2f");
            ImGui::SliderFloat("Rudder", &m_rudder, -1.0f, 1.0f, "%.2f");
        }
        if (ImGui::BeginCombo("Weather", kSkies[std::size_t(m_sky)].name)) {
            for (std::size_t i = 0; i < kSkies.size(); ++i)
                if (ImGui::Selectable(kSkies[i].name, m_sky == int(i))) setSky(int(i));
            ImGui::EndCombo();
        }
        ImGui::Checkbox("Clouds", &m_clouds);
        ImGui::PopItemWidth();
    }

    void stats(Context& c) override {
        (void)c;
        ImGui::TextWrapped("Waves %.2f m high (significant), the wind sea's peak %.0f m long, %.1f s",
                           double(m_waves.significantHeight()), double(m_waves.peakLength()),
                           double(m_waves.peakPeriod()));
        if (m_stats.water == Water::Off) {
            ImGui::TextWrapped("No water drawn");
            return;
        }
        ImGui::TextWrapped("4 cascades of %u x %u modes on the %s; %u rings, %u triangles", m_stats.waterModes,
                           m_stats.waterModes, m_stats.waterCompute ? "GPU" : "CPU", m_stats.waterRings,
                           m_stats.waterTriangles);
        ImGui::TextWrapped("The boat rides %.2f m over the level", double(m_boat.height));
        if (m_sail)
            ImGui::TextWrapped("Under way: %.1f m/s, %.0f%% of the hull under water", double(m_boatSpeed),
                               double(m_buoyancy.submerged(m_hull)) * 100.0);
    }

    Scene& scene() override { return *m_scene; }

    std::optional<double> value(std::string_view name) const override {
        if (name == "water") return double(int(m_stats.water));
        if (name == "water_compute") return m_stats.waterCompute ? 1.0 : 0.0;
        if (name == "water_modes") return double(m_stats.waterModes);
        if (name == "water_rings") return double(m_stats.waterRings);
        if (name == "water_triangles") return double(m_stats.waterTriangles);
        if (name == "wave_height") return double(m_stats.waterHeight);
        if (name == "significant_height") return double(m_waves.significantHeight());
        if (name == "peak_period") return double(m_waves.peakPeriod());
        if (name == "wind") return double(m_wind);
        if (name == "boat_height") return double(m_boat.height);
        if (name == "boat_tilt") return double(m_boat.tilt);
        if (name == "buoy_height") return m_buoys.empty() ? 0.0 : double(m_buoys.front().height);
        if (name == "clock") return sectionTime;
        if (name == "still_frames") return double(m_stillFrames);
        if (name == "view") return double(int(m_view));
        if (name == "sky") return double(m_sky);
        if (name == "rain") return double(int(m_stats.rain));
        if (name == "snow") return double(int(m_stats.snow));
        if (name == "coverage") return double(m_weather.settings().coverage);
        if (name == "next_flash") return nextFlash();
        if (name == "night") return m_night ? 1.0 : 0.0;
        if (name == "lamps") return m_lampsOn ? 1.0 : 0.0;
        if (name == "water_lights") return double(m_stats.waterLights);
        if (name == "water_bed_instances") return double(m_stats.waterBedInstances);
        if (name == "water_bed_layers") return double(m_stats.waterBedLayers);
        if (name == "water_wash") return double(m_stats.waterWash);
        if (name == "water_bed_draws") return double(m_stats.waterBedDraws);
        if (name == "water_reflection_steps") return double(m_stats.waterReflectionSteps);
        if (name == "water_caustics") return m_stats.waterCaustics ? 1.0 : 0.0;
        if (name == "shores") return m_shores ? 1.0 : 0.0;
        if (name == "lights") return double(m_stats.lights);
        if (name == "boat_x") return double(m_boat.position.x);
        if (name == "boat_z") return double(m_boat.position.y);
        if (name == "boat_speed") return double(m_boatSpeed);
        if (name == "boat_yaw") return double(glm::degrees(m_boat.yaw));
        if (name == "boat_submerged") return m_sail ? double(m_buoyancy.submerged(m_hull)) : 0.0;
        if (name == "sail") return m_sail ? 1.0 : 0.0;
        if (name == "water_wakes") return double(m_stats.waterWakes);
        if (name == "water_wake_steps") return double(m_stats.waterWakeSteps);
        if (name == "water_wake_map") return m_stats.waterWakeMap ? 1.0 : 0.0;
        if (name == "water_under") return m_stats.waterUnder ? 1.0 : 0.0;
        if (name == "spray") return m_scene ? double(m_scene->particlesAlive(m_spray)) : 0.0;
        return std::nullopt;
    }

    bool set(Context& c, std::string_view name, std::string_view value) override {
        (void)c;
        const std::optional<float> number = parseFloat(value);
        const std::optional<bool> flag = parseBool(value);
        m_stillFrames = 0;
        if (name == "view") {
            const auto it = std::ranges::find(kViewIds, value);
            if (it == kViewIds.end()) return false;
            setView(View(it - kViewIds.begin()));
        } else if (name == "sea") {
            const auto it = std::ranges::find(kSeas, value, &SeaPreset::id);
            if (it == kSeas.end()) return false;
            setSea(int(it - kSeas.begin()));
        } else if (name == "sky") {
            const auto it = std::ranges::find(kSkies, value, &SkyPreset::id);
            if (it == kSkies.end()) return false;
            setSky(int(it - kSkies.begin()));
        } else if (name == "look") {
            const auto it = std::ranges::find(kLooks, value, &LookPreset::id);
            if (it == kLooks.end()) return false;
            m_look = int(it - kLooks.begin());
            applySea();
        } else if (name == "quality") {
            if (value == "off")
                settings.water = Water::Off;
            else if (value == "low")
                settings.water = Water::Low;
            else if (value == "medium")
                settings.water = Water::Medium;
            else if (value == "high")
                settings.water = Water::High;
            else
                return false;
        } else if (name == "compute" && flag) {
            settings.waterCompute = *flag;
        } else if (name == "shores" && flag) {
            setShores(*flag);
        } else if (name == "reflections" && flag) {
            settings.waterReflections = *flag;
        } else if (name == "caustics" && flag) {
            settings.waterCaustics = *flag;
        } else if (name == "clouds" && flag) {
            m_clouds = *flag;
        } else if (name == "freeze" && flag) {
            m_freeze = *flag;
            m_clock = sectionTime;
        } else if (name == "clock" && number) {
            m_clock = sectionTime = double(*number);
            m_weather.setTime(kWeatherStart + m_clock);
        } else if (name == "sun_elevation" && number) {
            m_elevation = *number;
        } else if (name == "sun_azimuth" && number) {
            m_azimuth = *number;
        } else if (name == "night" && flag) {
            m_night = *flag;
        } else if (name == "lamps" && flag) {
            setLamps(*flag);
        } else if (name == "follow" && flag) {
            m_follow = *flag;
        } else if (name == "boat_x" && number) {
            m_boat.position.x = *number;
            moveHull();
        } else if (name == "boat_z" && number) {
            m_boat.position.y = *number;
            moveHull();
        } else if (name == "boat_yaw" && number) {
            m_boat.yaw = glm::radians(*number);
            moveHull();
        } else if (name == "sail" && flag) {
            setSail(*flag);
        } else if (name == "throttle" && number) {
            m_throttle = std::clamp(*number, -0.4f, 1.0f);
        } else if (name == "rudder" && number) {
            m_rudder = std::clamp(*number, -1.0f, 1.0f);
        } else if (name == "wakes" && flag) {
            settings.waterWakes = *flag;
        } else if (number && setSeaValue(name, *number)) {
            m_sea = -1;
            applySea();
        } else {
            return false;
        }
        return true;
    }

    std::string perfDetails() const override {
        return std::format("water={} compute={} modes={} rings={} triangles={} hs={:.2f}", int(m_stats.water),
                           int(m_stats.waterCompute), m_stats.waterModes, m_stats.waterRings, m_stats.waterTriangles,
                           m_waves.significantHeight());
    }

    void shutdown(Context& c) override {
        (void)c;
        m_buoys.clear();
        m_lamps.clear();
        m_bed.clear();
        m_buoyancy.clear();
        m_world.reset();
        m_scene.reset();
    }

private:
    // Something that floats where it is moored: it takes its height and its tilt from the water under its ends.
    struct Floater {
        InstanceId instance{};
        glm::vec2 position{0.0f};
        float yaw = 0.0f;
        float halfLength = 1.0f;
        float halfWidth = 1.0f;
        float ride = 0.0f;   // its origin's height over the water under it (m)
        float height = 0.0f; // where it is now (m over the water's level), and its tilt (degrees)
        float tilt = 0.0f;
        glm::mat4 transform{1.0f};
    };
    // A lamp: a light and the bulb that shows where it is. `desc` is the lamp lit; its place and direction are the
    // world's, or the boat's own for a lamp that rides with it.
    struct Lamp {
        LightId light{};
        InstanceId bulb{};
        LightDesc desc;
        float radius = 0.1f;
        bool onBoat = false;
    };
    // The intensity of a lamp under the water: at night the water glows for some metres around it.
    static constexpr float kWaterLamp = 45.0f;

    static constexpr glm::vec3 kPierFoot{14.0f, 0.9f, -111.0f};
    static constexpr double kWeatherStart = 900.0;
    // Where the boat lies moored: beside the pier's end.
    static constexpr glm::vec2 kMooring{kPierFoot.x + 3.1f, kPierFoot.z - kPierLength + 7.0f};
    static constexpr float kMooredYaw = 0.0698f; // 4 degrees
    // The boat under way: its hull as a box in the physics world, a little shorter than the mesh, 0.9 m high with its
    // middle 0.1 m over the boat's origin (the waterline). Its 10.4 m^3 and its mass float it 0.35 m deep in sea
    // water. The engine's push at full throttle gives about 6 m/s; full rudder turns it in a circle of this radius.
    static constexpr glm::vec3 kHullHalf{1.0f, 0.45f, 2.9f};
    static constexpr float kHullCentre = 0.1f;
    static constexpr float kHullMass = 4160.0f;
    static constexpr float kThrust = 9000.0f;
    static constexpr float kTurnRadius = 9.0f;
    static constexpr float kTick = 1.0f / 120.0f;

    bool setSeaValue(std::string_view name, float number) {
        if (name == "wind")
            m_wind = std::clamp(number, 0.0f, 30.0f);
        else if (name == "wind_from")
            m_windFrom = number;
        else if (name == "swell")
            m_swell = std::max(number, 0.0f);
        else if (name == "swell_period")
            m_swellPeriod = std::clamp(number, 4.0f, 20.0f);
        else if (name == "swell_from")
            m_swellFrom = number;
        else if (name == "choppiness")
            m_choppiness = std::clamp(number, 0.0f, 1.6f);
        else if (name == "alignment")
            m_alignment = std::clamp(number, 0.0f, 1.0f);
        else if (name == "murk")
            m_murk = std::clamp(number, 0.05f, 20.0f);
        else if (name == "foam")
            m_foam = std::max(number, 0.0f);
        else
            return false;
        return true;
    }

    void setSea(int preset) {
        m_sea = preset;
        const SeaPreset& p = kSeas[std::size_t(preset)];
        m_wind = p.wind;
        m_swell = p.swell;
        m_swellPeriod = p.swellPeriod;
        applySea();
    }

    // The weather over the sea. The wind stays the sea's (applySea); the weather is then as if it had always been
    // this one, so the island is wet or white at once.
    void setSky(int preset) {
        m_sky = preset;
        const SkyPreset& p = kSkies[std::size_t(preset)];
        wx::Settings w = m_weather.settings();
        w.coverage = p.coverage;
        w.type = p.type;
        w.typeVariation = p.typeVariation;
        w.precipitation = p.precipitation;
        w.cirrus = p.cirrus;
        w.temperature = p.temperature;
        w.wind.gusts = p.gusts;
        w.lightning = p.lightning > 0.0f ? p.lightning : wx::Settings{}.lightning;
        m_weather.setSettings(w);
        m_weather.setTime(m_weather.time());
    }

    // Seconds until the next flash of lightning within 8 km of the camera's target, looking 10 minutes ahead; -1
    // when there is none.
    double nextFlash() const {
        const double now = m_weather.time();
        std::vector<wx::Strike> strikes;
        for (double from = now; from < now + 600.0; from += 60.0) {
            m_weather.strikes({camera.target.x, camera.target.z}, 8000.0f, from, from + 60.0, strikes);
            if (!strikes.empty()) return strikes.front().time - now;
        }
        return -1.0;
    }

    // The way the air moves when the wind comes from a compass bearing (0: from -z, 90: from +x).
    static glm::vec2 blowingFrom(float degrees) {
        const float a = glm::radians(degrees);
        return {-std::sin(a), std::cos(a)};
    }

    void applySea() {
        water::WaterDesc desc;
        desc.sea.windSpeed = m_wind;
        desc.sea.windDirection = blowingFrom(m_windFrom);
        desc.sea.swellHeight = m_swell;
        desc.sea.swellPeriod = m_swellPeriod;
        desc.sea.swellDirection = blowingFrom(m_swellFrom);
        desc.sea.choppiness = m_choppiness;
        desc.sea.alignment = m_alignment;
        desc.sea.seed = 3;
        const LookPreset& look = kLooks[std::size_t(m_look)];
        desc.look.absorption = look.absorption * m_murk;
        desc.look.scattering = look.scattering * m_murk;
        desc.look.foam = m_foam;
        const bool waves = !m_made || !(desc.sea == m_desc.sea);
        m_desc = desc;
        if (m_scene) m_scene->setWater(desc);
        if (waves) {
            // The long waves, for what floats.
            m_waves = water::Waves(desc.sea, {.cascades = 2, .resolution = 64});
            m_made = true;
            wx::Settings w = m_weather.settings();
            w.wind.direction = desc.sea.windDirection;
            w.wind.speed = std::max(m_wind * 1.5f, 4.0f);
            m_weather.setSettings(w);
        }
    }

    // By day the sun. At night the scene's sun is the moon, where the sun's sliders point (not lower than 8 degrees),
    // over the palette of a sun far under the horizon.
    void applySun() {
        const glm::vec3 towardSun = skyDirection(m_night ? std::max(m_elevation, 8.0f) : m_elevation, m_azimuth);
        Daylight day = daylightFor(m_night ? skyDirection(-18.0f, m_azimuth) : towardSun);
        Environment& e = day.environment;
        if (m_night) {
            day.sunColor = glm::vec3(0.075f, 0.095f, 0.14f);
            e.sunDisc = glm::vec3(1.5f, 1.65f, 1.9f);
            e.sunAngularRadius = glm::radians(0.8f);
            e.sunGlow = glm::vec3(0.01f, 0.013f, 0.02f);
        }
        e.fogDensity = 0.00009f;
        e.fogFalloff = 0.0015f;
        e.fogMaxAmount = 0.75f;
        e.fogSunScatter = 0.5f;
        m_scene->setEnvironment(e);
        m_scene->setLight(m_sun, {.type = LightType::Directional, .color = day.sunColor, .direction = -towardSun});
    }

    void place(Floater& f) {
        const glm::vec3 forward(-std::sin(f.yaw), 0.0f, -std::cos(f.yaw));
        const glm::vec3 right(std::cos(f.yaw), 0.0f, -std::sin(f.yaw));
        const auto level = [&](float along, float across) {
            const glm::vec3 p = forward * along + right * across;
            return waterAt(f.position + glm::vec2(p.x, p.z));
        };
        const float bow = level(f.halfLength, 0.0f), stern = level(-f.halfLength, 0.0f);
        const float port = level(0.0f, -f.halfWidth), starboard = level(0.0f, f.halfWidth);
        f.height = 0.25f * (bow + stern + port + starboard) + f.ride;
        const glm::vec3 up =
            glm::normalize(glm::vec3(0.0f, 1.0f, 0.0f) - forward * ((bow - stern) / (2.0f * f.halfLength)) -
                           right * ((starboard - port) / (2.0f * f.halfWidth)));
        f.tilt = glm::degrees(std::acos(std::clamp(up.y, -1.0f, 1.0f)));
        const glm::vec3 ahead = glm::normalize(forward - up * glm::dot(forward, up));
        const glm::vec3 side = glm::cross(ahead, up);
        const glm::mat4 transform(glm::vec4(side, 0.0f), glm::vec4(up, 0.0f), glm::vec4(-ahead, 0.0f),
                                  glm::vec4(f.position.x, m_desc.level + f.height, f.position.y, 1.0f));
        f.transform = transform;
        m_scene->setTransform(f.instance, transform);
    }

    void placeLamp(const Lamp& l) {
        LightDesc d = l.desc;
        if (l.onBoat) {
            d.position = glm::vec3(m_boat.transform * glm::vec4(l.desc.position, 1.0f));
            d.direction = glm::mat3(m_boat.transform) * l.desc.direction;
        }
        if (!m_lampsOn) d.intensity = 0.0f;
        m_scene->setLight(l.light, d);
        m_scene->setTransform(l.bulb, placed(d.position, glm::vec3(l.radius)));
        m_scene->setVisible(l.bulb, m_lampsOn);
    }

    void setShores(bool on) {
        m_shores = on;
        if (!m_scene) return;
        for (const InstanceId instance : m_bed) m_scene->setWaterBed(instance, on);
    }

    void setLamps(bool on) {
        m_lampsOn = on;
        for (const Lamp& l : m_lamps) placeLamp(l);
    }

    // The share of the waves left at a place, as the renderer has it over the water's bed, and the water's height
    // there over its level.
    // What the island's bed leaves of each cascade's waves at a place: as the renderer draws them there.
    water::BandShares shoalsAt(glm::vec2 p) const {
        return m_shores ? m_waves.shoals(m_desc.level - groundAt(p).height) : m_waves.shoals(1e6f);
    }
    float waterAt(glm::vec2 p) const { return m_surface.height(p, shoalsAt(p)); }

    void floatThings() {
        m_surface.evaluate(m_waves, sectionTime);
        if (m_sail)
            sail();
        else
            place(m_boat);
        for (Floater& buoy : m_buoys) place(buoy);
        if (m_lampsOn)
            for (const Lamp& l : m_lamps)
                if (l.onBoat) placeLamp(l);

        // The boat's wake and its spray follow its speed through the water: the body's when it is one, else what its
        // place changed by over the section's clock (a script that moves it).
        const glm::vec2 heading(-std::sin(m_boat.yaw), -std::cos(m_boat.yaw));
        const double passed = sectionTime - m_trailTime;
        const bool jumped =
            passed < -1e-5 || passed > 0.5 || m_trailTime < 0.0 || glm::distance(m_boat.position, m_trailFrom) > 3.0f;
        if (!m_sail && (passed > 1e-5 || jumped))
            m_boatSpeed = jumped ? 0.0f : glm::dot(m_boat.position - m_trailFrom, heading) / float(passed);
        m_trailTime = sectionTime;
        m_trailFrom = m_boat.position;
        m_scene->setWake(m_wake, glm::vec3(m_boat.position.x, m_desc.level, m_boat.position.y), heading, m_boatSpeed);
        // The spray leaves the bow's waterline, more of it the faster the boat goes, none below a walk.
        m_scene->setParticleTransform(m_spray, m_boat.transform * placed({0.0f, 0.08f, -2.2f}), jumped);
        m_scene->setParticlesEmitting(m_spray, m_boatSpeed > 2.2f);
    }

    // ---- the boat under way

    void setSail(bool on) {
        if (on == m_sail || !m_scene) return;
        m_sail = on;
        if (on) {
            if (!m_world) {
                m_world = std::make_unique<PhysicsWorld>(m_jobs);
                // The pier, one block down into the bed: the boat does not pass through it.
                const JPH::BodyCreationSettings pier(
                    new JPH::BoxShape(JPH::Vec3(kPierHalfWidth + 0.1f, 4.0f, kPierLength * 0.5f)),
                    JPH::RVec3(kPierFoot.x, kPierFoot.y - 4.0f, kPierFoot.z - kPierLength * 0.5f),
                    JPH::Quat::sIdentity(), JPH::EMotionType::Static, PhysicsLayers::kStatic);
                m_world->bodies().CreateAndAddBody(pier, JPH::EActivation::DontActivate);
            }
            JPH::BodyCreationSettings hull(
                new JPH::BoxShape(JPH::Vec3(kHullHalf.x, kHullHalf.y, kHullHalf.z)),
                JPH::RVec3(m_boat.position.x, m_desc.level + m_boat.height + kHullCentre, m_boat.position.y),
                JPH::Quat::sRotation(JPH::Vec3::sAxisY(), m_boat.yaw), JPH::EMotionType::Dynamic,
                PhysicsLayers::kMoving);
            hull.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            hull.mMassPropertiesOverride.mMass = kHullMass;
            // The water's own drag is quadratic and leaves a slow bobbing for long: some damping calms it.
            hull.mLinearDamping = 0.12f;
            hull.mAngularDamping = 0.9f;
            hull.mAllowSleeping = false;
            m_hull = m_world->bodies().CreateAndAddBody(hull, JPH::EActivation::Activate);
            // The mass and the box's volume give the buoyancy; the surface under the hull is a plane through five
            // samples, so waves shorter than the boat do not toss it.
            m_buoyancy.add(m_hull, {.linearDrag = 0.25f, .angularDrag = 0.3f, .footprint = 1.8f});
            m_owed = 0.0;
            m_sailTime = sectionTime;
            readHull(1.0f);
        } else {
            m_world->bodies().RemoveBody(m_hull);
            m_world->bodies().DestroyBody(m_hull);
            m_buoyancy.clear();
            m_hull = JPH::BodyID();
            m_throttle = m_rudder = 0.0f;
            m_boatSpeed = 0.0f;
            m_boat.position = kMooring;
            m_boat.yaw = kMooredYaw;
            m_trailTime = -1.0;
        }
    }

    // A script put the boat somewhere else: the body goes there, at rest.
    void moveHull() {
        m_trailTime = -1.0;
        if (!m_sail) return;
        JPH::BodyInterface& bodies = m_world->bodies();
        const float height = waterAt(m_boat.position) + 0.02f;
        bodies.SetPositionAndRotation(
            m_hull, JPH::RVec3(m_boat.position.x, m_desc.level + height + kHullCentre, m_boat.position.y),
            JPH::Quat::sRotation(JPH::Vec3::sAxisY(), m_boat.yaw), JPH::EActivation::Activate);
        bodies.SetLinearAndAngularVelocity(m_hull, JPH::Vec3::sZero(), JPH::Vec3::sZero());
        m_owed = 0.0;
        m_sailTime = sectionTime;
        readHull(1.0f);
    }

    // The physics follows the section's clock in ticks of 1/120 s: the water pushes the hull (Buoyancy), the engine
    // and the keel move it, the bed stops it.
    void sail() {
        const double passed = sectionTime - m_sailTime;
        m_sailTime = sectionTime;
        if (passed > 0.0 && passed <= 0.5) m_owed += std::min(passed, 0.1);
        JPH::BodyInterface& bodies = m_world->bodies();
        const auto water = [&](glm::vec3 p) {
            const glm::vec2 xz(p.x, p.z);
            return Buoyancy::Water{.height = m_desc.level + waterAt(xz), .normal = m_surface.normal(xz, shoalsAt(xz))};
        };
        while (m_owed >= double(kTick)) {
            m_owed -= double(kTick);
            m_from = {bodies.GetCenterOfMassPosition(m_hull), bodies.GetRotation(m_hull)};
            m_buoyancy.apply(*m_world, water, kTick);
            drive();
            m_world->step(kTick);
        }
        readHull(float(m_owed / double(kTick)));
    }

    // One tick's forces on the hull.
    void drive() {
        JPH::BodyInterface& bodies = m_world->bodies();
        const JPH::RVec3 at = bodies.GetCenterOfMassPosition(m_hull);
        const JPH::Quat turned = bodies.GetRotation(m_hull);
        const JPH::Vec3 bow = turned * JPH::Vec3(0.0f, 0.0f, -1.0f);
        const JPH::Vec3 ahead = JPH::Vec3(bow.GetX(), 0.0f, bow.GetZ()).NormalizedOr(JPH::Vec3(0.0f, 0.0f, -1.0f));
        const JPH::Vec3 starboard(-ahead.GetZ(), 0.0f, ahead.GetX());
        const JPH::Vec3 v = bodies.GetLinearVelocity(m_hull);
        const float along = v.Dot(ahead), across = v.Dot(starboard);
        // In the water the engine pushes along the heading and the keel holds against a sideways slide.
        const float grip = std::clamp(m_buoyancy.submerged(m_hull) * 4.0f, 0.0f, 1.0f);
        bodies.AddForce(m_hull, (ahead * (m_throttle * kThrust) - starboard * (across * kHullMass * 3.0f)) * grip);
        // The rudder turns the boat by the water that flows past it: the turn follows the speed.
        JPH::Vec3 spin = bodies.GetAngularVelocity(m_hull);
        const float turn = -m_rudder * along / kTurnRadius;
        spin.SetY(spin.GetY() + (turn - spin.GetY()) * (1.0f - std::exp(-2.5f * kTick)) * grip);
        bodies.SetAngularVelocity(m_hull, spin);
        // The bed under the bow, the middle and the stern holds the hull up and brakes it: the boat runs aground on
        // the beach instead of sailing through the island.
        for (const float station : {-0.8f, 0.0f, 0.8f}) {
            const JPH::RVec3 p = at + bow * (station * kHullHalf.z);
            const float bed = groundAt({float(p.GetX()), float(p.GetZ())}).height;
            const float into = bed - (float(p.GetY()) - kHullHalf.y);
            if (into <= 0.0f) continue;
            const float share = kHullMass / 3.0f;
            bodies.AddForce(
                m_hull,
                JPH::Vec3(-4.0f * v.GetX(), 60.0f * std::min(into, 1.0f) - 8.0f * v.GetY(), -4.0f * v.GetZ()) * share,
                p);
        }
    }

    // The boat's place from its body, between the last two ticks.
    void readHull(float between) {
        JPH::BodyInterface& bodies = m_world->bodies();
        const Pose now{bodies.GetCenterOfMassPosition(m_hull), bodies.GetRotation(m_hull)};
        if (between >= 1.0f) m_from = now;
        const JPH::RVec3 p = m_from.position + (now.position - m_from.position) * between;
        const JPH::Quat q = m_from.rotation.SLERP(now.rotation, between);
        const glm::mat4 body =
            glm::translate(glm::mat4(1.0f), glm::vec3(float(p.GetX()), float(p.GetY()), float(p.GetZ()))) *
            glm::mat4_cast(glm::quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ()));
        m_boat.transform = glm::translate(body, glm::vec3(0.0f, -kHullCentre, 0.0f));
        const glm::vec3 origin(m_boat.transform[3]), up(m_boat.transform[1]), bow(-m_boat.transform[2]);
        m_boat.position = {origin.x, origin.z};
        m_boat.height = origin.y - m_desc.level;
        m_boat.yaw = std::atan2(-bow.x, -bow.z);
        m_boat.tilt = glm::degrees(std::acos(std::clamp(up.y, -1.0f, 1.0f)));
        m_scene->setTransform(m_boat.instance, m_boat.transform);
        const JPH::Vec3 v = bodies.GetLinearVelocity(m_hull);
        m_boatSpeed = v.GetX() * -std::sin(m_boat.yaw) + v.GetZ() * -std::cos(m_boat.yaw);
    }

    void setView(View view) {
        m_view = view;
        camera.minDistance = 1.5f;
        camera.maxDistance = 3000.0f;
        camera.minPitch = glm::radians(-80.0f); // under the water, looking up
        settings.shadowDistance = 220.0f;
        switch (view) {
        case View::Lagoon:
            // From over the beach out across the lagoon: the pier, the boat, the reef's lighter rim, the deep beyond.
            camera.target = glm::vec3(8.0f, 2.0f, -175.0f);
            camera.distance = 72.0f;
            camera.yaw = glm::radians(14.0f);
            camera.pitch = glm::radians(13.0f);
            break;
        case View::Beach:
            // At eye height where the water meets the sand.
            camera.target = glm::vec3(-6.0f, 0.8f, -140.0f);
            camera.distance = 22.0f;
            camera.yaw = glm::radians(-35.0f);
            camera.pitch = glm::radians(3.0f);
            break;
        case View::Air:
            // The island and its shoals from above.
            camera.target = glm::vec3(0.0f, 0.0f, -60.0f);
            camera.distance = 760.0f;
            camera.yaw = glm::radians(24.0f);
            camera.pitch = glm::radians(38.0f);
            settings.shadowDistance = 1200.0f;
            break;
        case View::Pier:
            // Beside the boat at the pier's end, looking down into the water.
            camera.target = glm::vec3(kPierFoot.x + 3.0f, 0.4f, kPierFoot.z - kPierLength + 7.0f);
            camera.distance = 13.0f;
            camera.yaw = glm::radians(118.0f);
            camera.pitch = glm::radians(24.0f);
            settings.shadowDistance = 90.0f;
            break;
        case View::OpenSea:
            // Far outside the reef, over deep water, the sun on the right.
            camera.target = glm::vec3(-300.0f, 3.0f, -1500.0f);
            camera.distance = 40.0f;
            camera.yaw = glm::radians(-20.0f);
            camera.pitch = glm::radians(9.0f);
            break;
        case View::Low:
            // Two metres over the deep water, into the sun's path on it.
            camera.target = glm::vec3(-300.0f, 1.6f, -1500.0f);
            camera.distance = 12.0f;
            camera.yaw = glm::radians(-107.0f);
            camera.pitch = glm::radians(3.0f);
            break;
        case View::Under:
            // Two metres under the lagoon beside the pier: its posts, the boat's hull from below, the sun's lines on
            // the sand and the sky in Snell's window overhead.
            camera.target = glm::vec3(kPierFoot.x + 3.0f, -1.0f, kPierFoot.z - kPierLength + 11.0f);
            camera.distance = 9.0f;
            camera.yaw = glm::radians(150.0f);
            camera.pitch = glm::radians(-6.0f);
            settings.shadowDistance = 90.0f;
            break;
        case View::Count: break;
        }
        cameraCut = true;
    }

    std::optional<Scene> m_scene;
    LightId m_sun;
    wx::Weather m_weather{wx::Settings{.seed = 7, .coverage = 0.09f, .evolution = 1.0f}};
    water::WaterDesc m_desc{};
    water::Waves m_waves;
    water::Surface m_surface;
    bool m_made = false;
    Floater m_boat{};
    std::vector<Floater> m_buoys;
    RenderStats m_stats{};
    View m_view = View::Lagoon;
    int m_sea = 1;
    int m_look = 0;
    int m_sky = 0;
    float m_wind = kSeas[1].wind;
    float m_windFrom = 250.0f;
    float m_swell = kSeas[1].swell;
    float m_swellPeriod = kSeas[1].swellPeriod;
    float m_swellFrom = 200.0f;
    float m_choppiness = 1.0f;
    float m_alignment = 0.25f;
    float m_murk = 1.0f;
    float m_foam = 1.0f;
    float m_elevation = 40.0f;
    float m_azimuth = 105.0f;
    bool m_clouds = true;
    bool m_night = false;
    bool m_lampsOn = false;
    bool m_follow = false;
    std::vector<Lamp> m_lamps;
    std::vector<InstanceId> m_bed; // the island and its rocks
    bool m_shores = true;
    // The boat's wake and spray, and the boat under way (a body, an engine, a rudder).
    struct Pose {
        JPH::RVec3 position = JPH::RVec3::sZero();
        JPH::Quat rotation = JPH::Quat::sIdentity();
    };
    WakeId m_wake;
    ParticleSystemId m_spray;
    float m_boatSpeed = 0.0f;  // m/s through the water, along its heading
    double m_trailTime = -1.0; // the section's clock when the wake last moved, and where the boat was then
    glm::vec2 m_trailFrom{0.0f};
    JobSystem* m_jobs = nullptr;
    std::unique_ptr<PhysicsWorld> m_world;
    Buoyancy m_buoyancy;
    JPH::BodyID m_hull;
    Pose m_from; // the body a tick ago
    bool m_sail = false;
    float m_throttle = 0.0f; // -0.4 (astern) .. 1
    float m_rudder = 0.0f;   // -1 (to port) .. 1 (to starboard)
    double m_sailTime = 0.0; // the section's clock the physics has reached, and what is left of it for a tick
    double m_owed = 0.0;
    bool m_freeze = false;
    double m_clock = 0.0;
    // Frames since the waves were held and anything was last set: a script waits for a number of them, so that a
    // capture is the same frame after the view's cut whatever ran before (a wait in seconds ends a frame sooner
    // or later).
    int m_stillFrames = 0;
};

} // namespace

std::unique_ptr<Section> makeWaterSection() { return std::make_unique<WaterSection>(); }

} // namespace demo
