// A single vegetated cay and three interchangeable boats. All distances are metres.
#include "Bowrider.h"
#include "Cruiser.h"
#include "CruiserMenu.h"
#include "Demo.h"
#include "HarbourBoat.h"
#include "Hardwood.h"
#include "HelmAudio.h"
#include "LightStation.h"
#include "Reef.h"
#include "TwinDrive.h"
#include "YachtRide.h"

#include <quench/SimulationLod.h>
#include <quench/assets/AssetManager.h>
#include <quench/assets/Model.h>
#include <quench/core/FileSystem.h>
#include <quench/physics/Buoyancy.h>
#include <quench/physics/PhysicsWorld.h>
#include <quench/render/Daylight.h>
#include <quench/render/SceneAssets.h>
#include <quench/water/Water.h>
#include <quench/weather/TreeWind.h>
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
#include <map>
#include <memory>
#include <vector>

namespace demo {
namespace {

using namespace quench;
using namespace quench::render;
namespace wx = quench::weather;

// The sand shader can lift its shadow lookup by 9 m and shift the taps by up to 12 m.
// Leave another 3 m for wind moving vertices beyond their rest bounds.
constexpr float kShadowPadding = 18.f;

enum class View {
    Lagoon,
    Beach,
    Air,
    Boat,
    OpenSea,
    Low,
    Under,
    Yacht,
    Lighthouse,
    Buoy,
    Reef,
    Strand,
    Channel,
    Count
};
constexpr std::array<const char*, std::size_t(View::Count)> kViewNames{
    "Lagoon", "Beach",      "Air",  "Boat", "Open sea", "Into the sun",      "Under the water",
    "Yacht",  "Lighthouse", "Buoy", "Reef", "Strand",   "Across the channel"};
constexpr std::array<std::string_view, std::size_t(View::Count)> kViewIds{
    "lagoon", "beach",      "air",  "boat", "sea",    "low",    "under",
    "yacht",  "lighthouse", "buoy", "reef", "strand", "channel"};
enum class Vessel { Bowrider, Cruiser, Yacht };
constexpr std::array<const char*, 3> kModels{"Bowrider", "Sport cruiser", "Motor yacht"};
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
constexpr std::array<LookPreset, 7> kLooks{{
    {"Clear", "clear", {0.42f, 0.063f, 0.019f}, {0.0018f, 0.0052f, 0.0074f}},
    {"Coastal", "coastal", {0.52f, 0.11f, 0.12f}, {0.012f, 0.03f, 0.022f}},
    {"Silty", "silty", {0.55f, 0.32f, 0.5f}, {0.14f, 0.12f, 0.07f}},
    {"Strait", "strait", {0.33f, 0.12f, 0.085f}, {0.008f, 0.032f, 0.024f}},
    {"Sound", "sound", {0.40f, 0.095f, 0.068f}, {0.002f, 0.015f, 0.012f}},
    {"Reef", "reef", {0.337f, 0.071f, 0.035f}, {0.0032f, 0.0112f, 0.0138f}},
    {"Seagrass bay", "bay", {0.265f, 0.112f, 0.182f}, {0.125f, 0.203f, 0.13f}},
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
    float cloudBase = wx::Settings{}.cloudBase;
    float cloudTop = wx::Settings{}.cloudTop;
};
constexpr std::array<SkyPreset, 13> kSkies{{
    {"Fair", "fair", 0.09f, wx::CloudType::Cumulus, 0.15f, 0.0f, 0.0f, 15.0f, 0.0f, 0.0f},
    {"Clear", "clear", 0.0f, wx::CloudType::Cumulus, 0.15f, 0.0f, 0.3f, 15.0f, 0.0f, 0.0f},
    {"Cloudy", "cloudy", 0.45f, wx::CloudType::Towering, 0.3f, 0.0f, 0.2f, 15.0f, 0.2f, 0.0f},
    {"Overcast", "overcast", 1.0f, wx::CloudType::Stratus, 0.1f, 0.0f, 0.0f, 15.0f, 0.2f, 0.0f},
    {"Rain", "rain", 1.0f, wx::CloudType::Stratus, 0.1f, 1.0f, 0.0f, 15.0f, 0.4f, 0.0f},
    {"Rain & lightning", "storm", 0.9f, wx::CloudType::Cumulonimbus, 0.2f, 1.0f, 0.0f, 15.0f, 0.7f, 0.12f},
    {"Snow", "snow", 1.0f, wx::CloudType::Stratus, 0.1f, 1.0f, 0.0f, -4.0f, 0.3f, 0.0f},
    {"Trade winds", "trades", 0.139f, wx::CloudType::Stratus, 0.47f, 0.f, 0.62f, 25.f, 0.34f, 0.f, 910.f, 3800.f},
    {"Thunderstorm", "tempest", 0.88f, wx::CloudType::Cumulonimbus, 0.1f, 0.85f, 0.0f, 12.0f, 0.7f, 0.12f},
    // Keep the few clouds small in the low morning view. The fog hugs the water independently.
    {"Sea mist", "mist", 0.0065f, wx::CloudType::Stratus, 0.08f, 0.f, 0.f, 18.f, 0.08f, 0.f, 2850.f, 4200.f},
    {"Sunrise", "sunrise", 0.063f, wx::CloudType::Stratus, 0.37f, 0.f, 0.28f, 19.f, 0.12f, 0.f, 1250.f, 3300.f},
    {"Sunset", "sunset", 0.145f, wx::CloudType::Stratus, 0.5f, 0.f, 0.65f, 23.f, 0.22f, 0.f, 910.f, 3800.f},
    {"Moonlight", "moonlight", 0.074f, wx::CloudType::Stratus, 0.42f, 0.f, 0.18f, 18.f, 0.1f, 0.f, 980.f, 3250.f},
}};

constexpr int skyIndex(std::string_view id) {
    return int(std::ranges::find(kSkies, id, &SkyPreset::id) - kSkies.begin());
}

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

// The same shore profile feeds the mesh, CPU wave sampling and grounding forces.
constexpr glm::vec2 kCay{0, -107};
constexpr glm::vec2 kEast{176, -86};
constexpr glm::vec2 kLight{-25, 3};
constexpr glm::vec2 kEntrance{-12, -141};
MeshData rockMesh(float seed, int rings) {
    using namespace glm;
    MeshData mesh = sphereMesh(1.f, rings, rings * 2);
    Random rng{std::uint32_t(seed * 9127.f)};
    std::array<vec3, 14> planes;
    for (int i = 0; i < 7; ++i) {
        const vec3 axis = island::radial(i * 0.899f + rng.uniform(-0.2f, 0.2f));
        for (int j = 0; j < 2; ++j) {
            const float tilt = (j ? -1.f : 1.f) * rng.uniform(0.06f, 1.05f);
            planes[i * 2 + j] = normalize(axis + island::up * tilt) * rng.uniform(0.83f, 1.33f);
        }
    }
    const vec3 cap(rng.uniform(-0.44f, 0.44f), 1.14f, rng.uniform(-0.33f, 0.33f));
    const auto shape = [&](vec3 d, float& cavity) {
        float inv = std::abs(dot(d, cap));
        for (const auto& n : planes) inv = std::max(inv, dot(d, n));
        vec3 p = d / inv;
        const vec2 q(p.x + p.z * 0.41f + seed, p.y - p.z * 0.71f - seed);
        const float chip = fbm(q * 4.3f, 3);
        const float split = p.x + 0.38f * p.y + 0.61f * p.z + seed * 0.13f + 0.14f * chip;
        const float crack = 1.f - smoothstep(0.005f, 0.084f, std::abs(split - std::round(split)));
        const float notch = 1.f - smoothstep(0.02f, 0.17f, std::abs(p.y - p.z * 0.22f - 0.32f + 0.16f * chip));
        cavity = crack * (0.25f + chip) + notch * 0.74f;
        return p * (0.96f + 0.18f * (chip - 0.5f) + 0.19f * (valueNoise(q * 2.7f) - 0.5f) - 0.135f * cavity);
    };
    for (Vertex& v : mesh.vertices) {
        const vec3 d = v.position;
        const vec3 u = vec3(v.tangent), h = cross(d, u);
        float cavity, unused;
        v.position = shape(d, cavity);
        // Local derivatives keep the quarried faces sharp across tessellation seams.
        constexpr float step = 0.016f;
        const vec3 du = shape(d + step * u, unused) - shape(d - step * u, unused);
        const vec3 dh = shape(d + step * h, unused) - shape(d - step * h, unused);
        v.normal = normalize(cross(du, dh));
        const float light = smoothstep(-0.85f, 0.82f, d.y + 0.17f * v.normal.y);
        const vec3 hue = mix(vec3(0.091f, 0.083f, 0.071f), vec3(0.397f, 0.349f, 0.275f), light);
        v.color = vec4(hue * std::max(0.22f, 1.f - 0.47f * cavity), 1.f);
    }
    return mesh;
}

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

// Both finishes tile continuously. The lower frequencies come from wrapping
// lattices. The last octave gives white vinyl a fine stipple at arm's length.
Result<TextureId> boatFinish(Scene& scene, bool vinyl) {
    constexpr int size = 512;
    std::vector<std::byte> pixels(size * size * 4);
    for (int j = 0; j < size; ++j) {
        for (int i = 0; i < size; ++i) {
            const auto grain = [&](int cells) {
                const glm::vec2 p = glm::vec2(i, j) * (float(cells) / size);
                const glm::ivec2 lo(glm::floor(p)), hi = (lo + 1) % cells;
                const auto f = glm::smoothstep(glm::vec2(0), glm::vec2(1), glm::fract(p));
                return glm::mix(glm::mix(gridNoise(lo), gridNoise({hi.x, lo.y}), f.x),
                                glm::mix(gridNoise({lo.x, hi.y}), gridNoise(hi), f.x), f.y);
            };
            const float salt = gridNoise({i, j});
            const float patina = 0.44f * grain(9) + 0.33f * grain(28) + 0.23f * grain(105);
            const float tone = vinyl ? 0.71f + 0.09f * patina + 0.20f * salt : 0.66f + 0.29f * patina + 0.05f * salt;
            auto* pixel = &pixels[std::size_t((j * size + i) * 4)];
            pixel[0] = pixel[1] = pixel[2] = std::byte(int(tone * 255));
            pixel[3] = std::byte{255};
        }
    }
    return scene.addTexture({.width = size,
                             .height = size,
                             .pixels = pixels,
                             .srgb = false,
                             .name = vinyl ? "stippled vinyl" : "salt-weathered gelcoat"});
}

constexpr float kBoatLength = 6.4f;
constexpr float kBoatBeam = 1.16f; // half the width

// Welded channel marker. The float, tower and lantern share one moving
// mesh. Its paint coordinates stay in the local frame as the marker rolls.
MeshData buoyMesh() {
    using glm::vec3;
    MeshData mesh;
    const vec3 red(0.39f, 0.038f, 0.019f), white(0.67f, 0.59f, 0.44f), iron(0.073f, 0.059f, 0.047f);
    const vec3 rubber(0.023f, 0.025f, 0.024f);
    const auto ring = [&](float h, float r, float tube, vec3 color) {
        append(mesh, torusMesh(r, tube, 48, 8), placed({0, h, 0}), color);
    };
    const auto shell = [&](float y, float h, float r, float top, vec3 tint) {
        MeshData course = cylinderMesh(1, h * 0.5f, 48);
        for (auto& v : course.vertices) {
            const float scale = v.position.y > 0 ? top : r;
            v.position.x *= scale;
            v.position.z *= scale;
            v.normal = glm::normalize(v.normal + vec3(0, (r - top) / h, 0));
        }
        append(mesh, course, placed({0, y + h * 0.5f, 0}), tint);
    };
    appendPost(mesh, {0, -1.47f, 0}, 0.165f, 1.21f, iron);
    shell(-0.49f, 0.44f, 0.29f, 0.61f, iron);
    shell(-0.05f, 0.28f, 0.61f, 0.63f, red);
    ring(0.175f, 0.619f, 0.048f, rubber);
    ring(0.233f, 0.624f, 0.014f, red);
    shell(0.23f, 0.12f, 0.63f, 0.54f, red);
    shell(0.35f, 0.05f, 0.54f, 0.27f, red * 0.74f);
    ring(0.35f, 0.54f, 0.012f, red);
    appendPost(mesh, {0, 0.36f, 0}, 0.304f, 0.068f, iron);
    shell(0.426f, 0.47f, 0.235f, 0.183f, red);
    shell(0.896f, 0.245f, 0.183f, 0.156f, white);
    shell(1.141f, 0.277f, 0.156f, 0.126f, red);
    for (float h : {0.49f, 0.85f, 1.19f}) ring(h, 0.281f - h * 0.11f, 0.009f, red * 0.63f);
    for (int i = 0; i < 12; ++i) {
        const float a = 6.283185f * i / 12;
        const vec3 axis = island::radial(a);
        appendPost(mesh, axis * 0.27f + vec3(0, 0.425f, 0), 0.018f, 0.021f, white * 0.36f);
        if (i % 3 == 0) {
            append(mesh, boxMesh({0.152f, 0.032f, 0.021f}), placed(axis * 0.422f + vec3(0, 0.38f, 0), vec3(1), -a),
                   red * 0.69f);
            const auto eye =
                glm::rotate(placed(axis * 0.447f + vec3(0, 0.426f, 0), vec3(1), -a), 1.570796f, vec3(1, 0, 0));
            append(mesh, torusMesh(0.062f, 0.017f, 18, 6), eye, iron);
            appendPost(mesh, axis * 0.162f + vec3(0, 1.42f, 0), 0.009f, 0.334f, iron);
        }
    }
    appendPost(mesh, {0, 1.402f, 0}, 0.194f, 0.052f, iron);
    appendPost(mesh, {0, 1.455f, 0}, 0.112f, 0.092f, rubber);
    appendPost(mesh, {0, 1.544f, 0}, 0.088f, 0.118f, {0.63f, 0.225f, 0.047f});
    for (int j = 0; j < 5; ++j) ring(1.55f + 0.023f * j, 0.088f, 0.006f, {0.91f, 0.51f, 0.14f});
    appendPost(mesh, {0, 1.662f, 0}, 0.099f, 0.036f, iron);
    ring(1.754f, 0.162f, 0.012f, iron);
    for (auto& v : mesh.vertices) {
        const auto p = v.position;
        v.uv = {p.x + 0.76f * p.z, p.y};
        v.color.a = 0.5f + 0.61f * p.z;
    }
    return mesh;
}

class WaterSection final : public Section {
    // tools/assets/make_demo_cay.py packs the sculpt in half-metre rows, north first.
    struct Relief {
        glm::vec2 centre;
        int cols, rows;
        fs::Bytes bytes{};
        float height(glm::vec2 p) const {
            const glm::vec2 grid = (p - centre) * 2.f + glm::vec2(cols / 2, rows / 2);
            const auto inside = glm::clamp(grid, glm::vec2(0), glm::vec2(cols - 1, rows - 1));
            if (grid != inside) return std::max(-80.f, -62.f - glm::length(grid - inside) * 0.45f);
            const int x = std::min(int(grid.x), cols - 2), z = std::min(int(grid.y), rows - 2);
            const auto h = [&](int i) { return float(bytes[i * 2] + 256 * bytes[i * 2 + 1]) * 0.002f - 64.f; };
            const int i = z * cols + x;
            // Match the diagonal drawn by cayMesh. Bilinear heights left shell
            // fragments suspended above the hollows between two triangles.
            const float u = grid.x - x, v = grid.y - z;
            return u + v <= 1.f ? (1.f - u - v) * h(i) + u * h(i + 1) + v * h(i + cols)
                                : (u + v - 1.f) * h(i + cols + 1) + (1.f - v) * h(i + 1) + (1.f - u) * h(i + cols);
        }
    };
    Relief m_west{kCay, 449, 353}, m_east{kEast, 241, 401};

    // Two limestone ridges joined by a low saddle, a sheltered indentation and
    // a trailing spit. Bake once so hull contacts use exactly the rendered triangles.
    void formEastCay() {
        auto& bed = m_east;
        bed.bytes.resize(bed.cols * bed.rows * 2);
        for (int j = 0; j < bed.rows; ++j)
            for (int i = 0; i < bed.cols; ++i) {
                const glm::vec2 p = .5f * glm::vec2(i - bed.cols / 2, j - bed.rows / 2);
                const float rough = fbm(p * .156f, 4) - .5f;
                const float bend = 5.f * std::sin(.074f * p.y) + 6.f * (valueNoise(p * .061f) - .5f);
                const glm::vec2 q{p.x + bend, p.y + 4.f * rough};
                const auto bank = [&](float x, float z, float width, float length) {
                    return width * (1.f - glm::length((q - glm::vec2(x, z)) / glm::vec2(width, length)));
                };
                const float inland =
                    std::max({bank(3, -21, 18, 33), bank(5, 19, 15, 27), bank(-9, -32, 7, 23), bank(-6, 37, 8, 27)}) +
                    2.8f * rough;
                const float ridge = .20f + .33f * glm::smoothstep(-2.f, 14.f, inland);
                const float land =
                    inland * ridge + (fbm(p * .054f + 41.f, 4) - .5f) * std::min(5.f, std::max(0.f, inland));
                const float shelf = -0.21f + .18f * inland + rough * 1.6f - 43.f * glm::smoothstep(12.f, 36.f, -inland);
                const float edge = std::max(std::abs(p.x) / 60.f, std::abs(p.y) / 100.f);
                const float h = glm::mix(glm::mix(shelf, land, glm::smoothstep(-4.f, 1.f, inland)), -62.f,
                                         glm::smoothstep(.72f, 1.f, edge));
                const int sample = int(std::round((h + 64.f) * 500.f));
                const int k = (j * bed.cols + i) * 2;
                bed.bytes[k] = std::uint8_t(sample);
                bed.bytes[k + 1] = std::uint8_t(sample >> 8);
            }
    }

    float seaFloor(glm::vec2 p) const { return glm::max(m_west.height(p), m_east.height(p)); }

    // Carry the large-scale root distribution to the fragment shader in UV.x.
    // Fine blades and gaps are resolved there, below the terrain grid spacing.
    static float coverAt(glm::vec2 p, float h) {
        return h - 1.42f + 1.31f * (valueNoise(p * .68f) - .5f) + .46f * (valueNoise(p * 1.12f) - .5f);
    }

    MeshData cayMesh(const Relief& bed) const {
        const int cols = bed.cols, rows = bed.rows;
        const auto heightAt = [&](glm::vec2 p) { return bed.height(p); };
        MeshData mesh;
        constexpr int skirt = 12;
        const int stride = cols + 2 * skirt;
        const auto offset = [](int i, int half) {
            const int j = std::clamp(i, -half, half);
            return 0.5f * j + (i - j) * 3.f;
        };
        for (int z = -skirt; z < rows + skirt; ++z)
            for (int x = -skirt; x < cols + skirt; ++x) {
                glm::vec2 at = bed.centre + glm::vec2(offset(x - cols / 2, cols / 2), offset(z - rows / 2, rows / 2));
                float h = heightAt(at);
                const glm::vec2 dx{0.5f, 0}, dz{0, 0.5f};
                const auto normal = glm::normalize(
                    glm::vec3(heightAt(at - dx) - heightAt(at + dx), 1, heightAt(at - dz) - heightAt(at + dz)));
                glm::vec3 tint(.86f, .72f, .49f);
                tint = glm::mix(glm::vec3(.33f, .277f, .192f), tint, glm::smoothstep(.68f, .92f, normal.y));
                tint *= .59f + .69f * fbm(at * .41f, 4);
                auto first = std::uint32_t(mesh.vertices.size());
                // The same mask seeds the coral mesh and the distant reef colour.
                const float cover =
                    glm::smoothstep(.42f, .66f, fbm(at * .137f, 4) + .18f * (valueNoise(at * .63f) - .5f)) *
                    glm::smoothstep(.57f, 1.8f, -h) * (1.f - glm::smoothstep(5.5f, 8.f, -h));
                mesh.vertices.push_back(
                    {{at.x, h, at.y}, normal, {coverAt(at, h), valueNoise(at * .48f)}, glm::vec4(tint, 1.f - cover)});
                if (x < cols + skirt - 1 && z < rows + skirt - 1)
                    mesh.indices.insert(mesh.indices.end(), {first, first + stride, first + 1, first + 1,
                                                             first + stride, first + stride + 1});
            }
        return mesh;
    }

public:
    WaterSection() {
        settings.shadowLodMinDepth = 32.f;
        settings.shadowCasterPadding = kShadowPadding;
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
        m_mobileTrees = c.app.mobile();
        if (m_mobileTrees) {
            settings.water = Water::Low;
            m_clouds = false;
        }
        auto& input = c.app.input();
        using app::Binding;
        m_ahead = action(input, "boat_ahead", {*Binding::key("W")});
        m_astern = action(input, "boat_astern", {*Binding::key("S")});
        m_port = action(input, "boat_port", {*Binding::key("A")});
        m_starboard = action(input, "boat_starboard", {*Binding::key("D")});
        m_relaunch = action(input, "boat_reset", {*Binding::key("R")});
        m_chase = action(input, "boat_chase", {*Binding::key("C")});
        m_nextCruise = action(input, "boat_cruise", {*Binding::key("F")});
        m_menu.init(c.app);
        m_jobs = &c.app.jobs();
        m_scene.emplace(c.app.device());
        Scene& s = *m_scene;
        m_manager = std::make_unique<assets::AssetManager>(c.app.jobs(), c.app.assets().settings());
        m_scans.emplace(s, *m_manager);

        auto grid = fs::readAsset("sand-cay.r16");
        if (!grid) return Error{grid.error()};
        if (grid->size() != std::size_t(m_west.cols * m_west.rows * 2)) return Error{"Invalid Sand Cay height grid"};
        m_west.bytes = std::move(*grid);
        formEastCay();
        auto bed = cayMesh(m_west);
        auto east = cayMesh(m_east);
        if (auto r = shoreline(s, c.sand, bed, east); !r) return r;
        auto eastDesc = east.desc(), bedDesc = bed.desc();
        eastDesc.clusterTriangles = bedDesc.clusterTriangles = 512;
        auto eastGround = s.addMesh(eastDesc);
        if (!eastGround) return Error{eastGround.error()};
        auto ground = s.addMesh(bedDesc);
        if (!ground) return Error{ground.error()};
        const auto sod = island::sward(s);
        if (!sod) return Error{sod.error()};
        MaterialDesc beach{.surface = c.sand,
                           .roughness = .86f,
                           .textures = {coastMap("cay/coast_sand_01_diff_4k.ktx2"), *sod,
                                        coastMap("cay/coast_sand_01_nor_gl_4k.ktx2")},
                           .params = {glm::vec4(kCay, 1, 0)},
                           .name = "sand cay"};
        m_bed = s.addInstance({.mesh = *ground, .material = s.addMaterial(beach), .waterBed = true});
        beach.params[0] = glm::vec4(kEast, 1, 0);
        beach.name = "east cay";
        m_eastBed = s.addInstance({.mesh = *eastGround, .material = s.addMaterial(beach), .waterBed = true});
        if (auto r = plantCay(s, c.plants); !r) return r;
        const auto hill = kCay + kLight;
        m_lightBase = {hill.x, seaFloor(hill), hill.y};
        const LightStation station;
        const auto install = [&](const MeshData& part, float code, std::string_view name,
                                 InstanceId* out = nullptr) -> Result<void> {
            const auto id = addMesh(s, part);
            if (!id) return Error{id.error()};
            const bool clear = code == 5 || code == 7;
            const auto material = s.addMaterial({.surface = c.sand,
                                                 .blend = clear ? BlendMode::AlphaBlend : BlendMode::Opaque,
                                                 .shadows = clear ? ShadowMode::None : ShadowMode::Auto,
                                                 .params = {glm::vec4(0), glm::vec4(code, 0, 0, 0)},
                                                 .name = name});
            const auto base = m_lightBase;
            const auto instance = s.addInstance({.mesh = *id,
                                                 .material = material,
                                                 .transform = placed(base),
                                                 .custom = glm::vec4(base, 0),
                                                 .castsShadows = !clear});
            if (out) *out = instance;
            return {};
        };
        if (auto r = install(station.wall, 3, "light tower"); !r) return r;
        if (auto r = install(station.fittings, 4, "gallery"); !r) return r;
        if (auto r = install(station.glass, 5, "lantern panes"); !r) return r;
        if (auto r = install(station.lens, 6, "Fresnel optic", &m_lens); !r) return r;
        if (auto r = install(station.shaft, 7, "lit air", &m_beam); !r) return r;
        m_beacon = s.addLight({.type = LightType::Spot, .intensity = 0.f});
        const Result<MeshId> buoy = addMesh(s, buoyMesh());
        const Result<MeshId> bulb = addMesh(s, sphereMesh(1.0f, 10, 16));
        for (const Result<MeshId>* m : {&buoy, &bulb})
            if (!*m) return Error{m->error()};
        Bowrider launch;
        const auto enamel = boatFinish(s, false), vinyl = boatFinish(s, true);
        if (!enamel) return Error{enamel.error()};
        if (!vinyl) return Error{vinyl.error()};
        const std::array finishes{
            MaterialDesc{.surface = c.sand,
                         .roughness = 0.21f,
                         .metallic = 0.13f,
                         .doubleSided = true,
                         .textures = {*enamel},
                         .params = {glm::vec4(0), glm::vec4(-2, 0, 0, 0)},
                         .name = "ivory gelcoat",
                         .waterSlopes = true},
            MaterialDesc{.roughness = 0.58f, .doubleSided = true, .textures = {*vinyl}, .name = "stitched vinyl"},
            MaterialDesc{.roughness = 0.18f, .metallic = 0.81f, .doubleSided = true, .name = "deck hardware"},
            MaterialDesc{.baseColor = {1, 1, 1, 0.56f},
                         .roughness = 0.08f,
                         .metallic = 0.23f,
                         .blend = BlendMode::AlphaBlend,
                         .doubleSided = true,
                         .name = "wraparound glass"},
            MaterialDesc{.surface = c.sand,
                         .roughness = 0.46f,
                         .textures = {*enamel},
                         .params = {glm::vec4(0), glm::vec4(-3, 0, 0, 0)},
                         .name = "bowrider teak"},
            MaterialDesc{.roughness = 0.25f, .metallic = 0.39f, .doubleSided = true, .name = "outboard and helm"}};
        const std::array parts{&launch.shell, &launch.trim, &launch.hardware, &launch.screen, &launch.teak};
        for (std::size_t k = 0; k < parts.size(); ++k) {
            const auto part = addMesh(s, *parts[k]);
            if (!part) return Error{part.error()};
            m_launch[k] = {*part, s.addMaterial(finishes[k])};
        }

        m_boat = bowrider(s, kMooring, kMooredYaw);
        const std::array glass{&launch.lenses, &launch.sidelights[0], &launch.sidelights[1]};
        for (std::size_t k = 0; k < glass.size(); ++k) {
            const auto part = addMesh(s, *glass[k]);
            if (!part) return Error{part.error()};
            const auto glow = k == 0 ? glm::vec3(3.2f, 2.74f, 2.1f) : Bowrider::lensColor(k == 1 ? -1.f : 1.f) * 3.8f;
            m_launchLights[k] =
                s.addInstance({.mesh = *part,
                               .material = s.addMaterial({.baseColor = glm::vec4(0.06f, 0.06f, 0.06f, 1.f),
                                                          .emissive = glow,
                                                          .name = "bowrider diffusers"}),
                               .visible = false,
                               .castsShadows = false});
        }
        const auto moving = s.addMaterial(finishes.back());
        const std::array drive{&launch.arch, &launch.motor, &launch.prop, &launch.wheel, &launch.lever, &launch.needle};
        for (std::size_t k = 0; k < drive.size(); ++k) {
            const auto mesh = addMesh(s, *drive[k]);
            if (!mesh) return Error{mesh.error()};
            const auto material =
                k == 0 ? s.addMaterial({.roughness = 0.29f, .doubleSided = true, .name = "tow arch"}) : moving;
            m_bowParts[k] = s.addInstance({.mesh = *mesh, .material = material});
            if (k == 5) m_bowParts[6] = s.addInstance({.mesh = *mesh, .material = material});
        }
        const Cruiser cruiser;
        const auto addPart = [&](const MeshData& part, const MaterialDesc& desc) -> Result<void> {
            const auto mesh = addMesh(s, part);
            if (!mesh) return Error{mesh.error()};
            m_cruiserParts.push_back(s.addInstance({.mesh = *mesh, .material = s.addMaterial(desc), .visible = false}));
            return {};
        };
        if (auto r = addPart(cruiser.paint, {.surface = c.sand,
                                             .roughness = 0.17f,
                                             .metallic = 0.32f,
                                             .doubleSided = true,
                                             .textures = {*enamel},
                                             .params = {glm::vec4(0), glm::vec4(-2, 0, 0, 0)},
                                             .name = "marine enamel",
                                             .waterSlopes = true});
            !r)
            return r;
        if (auto r = addPart(cruiser.portlight, {.surface = c.sand,
                                                 .roughness = 0.072f,
                                                 .metallic = 0.39f,
                                                 .doubleSided = true,
                                                 .params = {glm::vec4(0), glm::vec4(-8, 0, 0, 0)},
                                                 .name = "bonded cabin glass",
                                                 .waterSlopes = true});
            !r)
            return r;
        if (auto r = addPart(cruiser.glass,
                             {.roughness = 0.082f, .metallic = 0.54f, .doubleSided = true, .name = "smoked glass"});
            !r)
            return r;
        TextureId skyline{};
        if (auto r = addPart(cruiser.panes, {.surface = c.sand,
                                             .baseColor = {1, 1, 1, 0.645f},
                                             .roughness = 0.072f,
                                             .metallic = 0.15f,
                                             .blend = BlendMode::AlphaBlend,
                                             .doubleSided = true,
                                             .textures = {TextureId{}, TextureId{}, TextureId{}, skyline},
                                             .params = {glm::vec4(0), glm::vec4(-4, 0, 0, 0)},
                                             .name = "panoramic screen"});
            !r)
            return r;
        if (auto r = addPart(cruiser.fittings, {.roughness = 0.49f, .doubleSided = true, .name = "cockpit"}); !r)
            return r;
        if (auto r =
                addPart(cruiser.metal,
                        {.roughness = 0.20f, .metallic = 0.87f, .doubleSided = true, .name = "polished stainless"});
            !r)
            return r;
        if (auto r =
                addPart(cruiser.upholstery, {.roughness = 0.54f, .textures = {*vinyl}, .name = "marine upholstery"});
            !r)
            return r;
        if (auto r = addPart(cruiser.planks, {.surface = c.sand,
                                              .roughness = 0.38f,
                                              .textures = {*enamel},
                                              .params = {glm::vec4(0), glm::vec4(-3, 0, 0, 0)},
                                              .name = "satin teak"});
            !r)
            return r;
        m_teak = m_cruiserParts.back();

        if (auto r = addPart(cruiser.instruments,
                             {.emissive = {0.37f, 1.36f, 1.75f}, .doubleSided = true, .name = "instrument backlight"});
            !r)
            return r;
        if (auto r = addPart(cruiser.scanner, {.roughness = 0.28f, .name = "radar scanner"}); !r) return r;
        m_scanner = m_cruiserParts.back();
        if (auto r = addPart(cruiser.spokes,
                             {.roughness = 0.26f, .metallic = 0.52f, .doubleSided = true, .name = "helm wheel"});
            !r)
            return r;
        m_spokes = m_cruiserParts.back();
        const auto needle = addMesh(s, cruiser.needle);
        if (!needle) return Error{needle.error()};
        const auto red = s.addMaterial({.baseColor = {0.88f, 0.12f, 0.02f, 1},
                                        .emissive = {0.56f, 0.04f, 0.01f},
                                        .doubleSided = true,
                                        .name = "gauge pointers"});
        for (auto& id : m_needles) {
            id = s.addInstance({.mesh = *needle, .material = red, .visible = false});
            m_cruiserParts.push_back(id);
        }
        const auto strips = addMesh(s, cruiser.lights);
        if (!strips) return Error{strips.error()};
        m_strips = s.addInstance(
            {.mesh = *strips,
             .material = s.addMaterial({.emissive = glm::vec3(4.9f, 2.19f, 0.86f), .name = "deck lights"}),
             .visible = false,
             .castsShadows = false});
        m_breakers = {};
        if (c.breaker) {
            const auto sheet = addMesh(s, Cruiser::breaker());
            if (!sheet) return Error{sheet.error()};
            const auto foam = s.addMaterial({.surface = c.breaker,
                                             .blend = BlendMode::AlphaBlend,
                                             .doubleSided = true,
                                             .name = "aerated bow wave"});
            for (auto& id : m_breakers)
                id = s.addInstance({.mesh = *sheet, .material = foam, .visible = false, .castsShadows = false});
        }
        m_cruiserWake =
            s.addWake({.halfLength = 5.64f, .halfWidth = 1.95f, .draft = 0.42f, .foam = 1.14f, .planing = 1.0f});
        // What the boat does to the water when it moves: its wake, and the spray its bow throws up.
        m_yachtWake = s.addWake({.halfLength = 15.f, .halfWidth = 3.6f, .draft = 1.05f});
        m_wake = s.addWake({.halfLength = 2.4f, .halfWidth = 0.8f, .draft = 0.25f});
        // Use separate air and submerged layers for boat spray and propeller wash.
        auto drops = s.addParticles({.maxParticles = 1280,
                                     .seed = 11,
                                     .rate = 0,
                                     .lifetime = {0.11f, 0.26f},
                                     .speed = {0.08f, 0.63f},
                                     .spread = 1.65f,
                                     .size = {0.004f, 0.021f},
                                     .gravity = {0, -9.81f, 0},
                                     .drag = 1.15f,
                                     .wind = 0.08f,
                                     .color = {1.f, 1.08f, 1.12f},
                                     .opacity = 0.54f,
                                     .sizeOverLife = {{0, 0.65f}, {0.28f, 1.1f}, {1, 0.22f}},
                                     .brightnessVariation = 0.38f,
                                     .blend = particles::Blend::Alpha,
                                     .sprite = particles::Sprite::Soft,
                                     .facing = particles::Facing::Velocity,
                                     .stretch = 0.006f,
                                     .softness = 0.065f,
                                     .lit = true});
        if (!drops) return Error{drops.error()};
        m_spray = *drops;
        auto foam = s.addParticles(frothDesc());
        if (!foam) return Error{foam.error()};
        m_froth = *foam;
        auto bubbles = s.addParticles({.maxParticles = 768,
                                       .seed = 1731,
                                       .rate = 0,
                                       .lifetime = {0.21f, 0.62f},
                                       .speed = {0.12f, 1.24f},
                                       .spread = 2.7f,
                                       .size = {0.001f, 0.0065f},
                                       .gravity = {0, 1.45f, 0},
                                       .drag = 2.1f,
                                       .noise = 0.62f,
                                       .color = {0.38f, 0.76f, 0.79f},
                                       .opacity = 0.24f,
                                       .sizeOverLife = {{0, 0.94f}, {0.12f, 1.04f}, {1, 0.43f}},
                                       .brightnessVariation = 0.48f,
                                       .blend = particles::Blend::Alpha,
                                       .sprite = particles::Sprite::Soft,
                                       .softness = 0.025f,
                                       .lit = true});
        if (!bubbles) return Error{bubbles.error()};
        m_bubbles = *bubbles;
        s.setParticlesVisible(m_bubbles, false);
        if (c.propWash) {
            const auto wash =
                s.addMaterial({.surface = c.propWash, .blend = BlendMode::AlphaBlend, .name = "propeller wash"});
            for (auto& jet : m_jets)
                for (auto& p : jet.parcels)
                    p.id = s.addInstance({.mesh = *bulb, .material = wash, .visible = false, .castsShadows = false});
        }
        const auto marker = s.addMaterial({.surface = c.sand,
                                           .roughness = 0.52f,
                                           .params = {glm::vec4(0), glm::vec4(2, 0, 0, 0)},
                                           .name = "weathered buoy"});
        for (const glm::vec2 p : {kEntrance, glm::vec2(58.0f, -262.0f), glm::vec2(-95.0f, -318.0f)})
            m_buoys.push_back(
                {.instance = s.addInstance({.mesh = *buoy, .material = marker, .custom = glm::vec4(p.x, 0, 0, 0)}),
                 .position = p,
                 .yaw = p.x * 0.1f,
                 .halfLength = 0.5f,
                 .halfWidth = 0.5f,
                 .ride = 0.0f});

        if (auto r = buildFleet(s, c.sand, skyline); !r) return r;
        // Lights of the selected player boat.
        const MaterialId warmGlow = s.addMaterial(
            {.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), .emissive = kWarmLight * 9.0f, .name = "lantern"});
        const MaterialId paleGlow = s.addMaterial(
            {.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), .emissive = kPaleLight * 7.0f, .name = "water lamp"});
        const auto lamp = [&](LightDesc desc, MaterialId glow, float radius, bool onBoat, bool cruiserOnly = false) {
            desc.castsShadows = false;
            LightDesc off = desc;
            off.intensity = 0.0f;
            InstanceId visibleBulb{};
            if (radius > 0.f)
                visibleBulb = s.addInstance({.mesh = *bulb,
                                             .material = glow,
                                             .transform = placed(desc.position, glm::vec3(radius)),
                                             .visible = false,
                                             .castsShadows = false});
            m_lamps.push_back({.light = s.addLight(off),
                               .bulb = visibleBulb,
                               .desc = desc,
                               .radius = radius,
                               .onBoat = onBoat,
                               .cruiserOnly = cruiserOnly});
        };
        lamp({.type = LightType::Point,
              .color = kWarmLight,
              .intensity = 0.55f,
              .position = Bowrider::archLamp,
              .range = 10.0f},
             {}, 0.f, true);
        lamp({.type = LightType::Spot,
              .color = glm::vec3(1.0f, 0.95f, 0.85f),
              .intensity = 220.0f,
              .position = Bowrider::bowLamp - Bowrider::aft * 0.02f,
              .direction = glm::normalize(glm::vec3(0.0f, -0.33f, -1.0f)),
              .range = 45.0f,
              .innerAngle = 0.3f,
              .outerAngle = 0.5f},
             {}, 0.f, true);
        // A short wash behind the bowrider, just below the transom waterline.
        lamp({.type = LightType::Spot,
              .color = kPaleLight,
              .intensity = 2.1f,
              .position = Bowrider::sternLamp + Bowrider::aft * 0.027f,
              .direction = glm::normalize(glm::vec3(0.0f, -0.28f, 1.0f)),
              .range = 3.2f,
              .innerAngle = 0.44f,
              .outerAngle = 1.02f},
             {}, 0.f, true);

        lamp({.type = LightType::Point,
              .color = {0.91f, 0.97f, 1.0f},
              .intensity = 0.45f,
              .position = Cruiser::rigOffset + glm::vec3(0, 3.866f, 3.04f),
              .range = 2.5f},
             paleGlow, 0.041f, true, true);
        for (float side : {-1.0f, 1.0f}) {
            lamp({.type = LightType::Point,
                  .color = Bowrider::lensColor(side),
                  .intensity = 0.026f,
                  .position = Bowrider::sidelight(side) + glm::vec3(side * 0.053f, 0, -0.055f),
                  .range = 0.56f},
                 {}, 0.f, true);
            const auto nav = side < 0 ? glm::vec3(1, 0.015f, 0.01f) : glm::vec3(0.01f, 1, 0.44f);
            const auto lens =
                s.addMaterial({.baseColor = glm::vec4(nav, 1), .emissive = nav * 12.0f, .name = "sidelight"});
            lamp({.type = LightType::Point,
                  .color = nav,
                  .intensity = 0.09f,
                  .position = Cruiser::sidelight(side) + glm::vec3(side * 0.076f, 0, 0),
                  .range = 1.4f},
                 lens, 0.037f, true, true);
            // Shielded lamps throw two warm pools over the bathing platform.
            lamp({.type = LightType::Spot,
                  .color = {1, 0.51f, 0.21f},
                  .intensity = 2.4f,
                  .position = {side * 0.63f, 1.058f, 5.912f},
                  .direction = glm::normalize(glm::vec3(side * 0.36f, -1.0f, 0.28f)),
                  .range = 4.0f,
                  .innerAngle = 0.31f,
                  .outerAngle = 1.14f},
                 warmGlow, 0.02f, true, true);
            lamp({.type = LightType::Point,
                  .color = {1, 0.56f, 0.24f},
                  .intensity = 2.1f,
                  .position = Cruiser::rigOffset + glm::vec3(side * 1.115f, 2.66f, 3.47f),
                  .range = 3.0f},
                 warmGlow, 0.038f, true, true);
            // Spray detaches along the crest. Let the falling drops
            // disappear into the wake rather than expanding into a cloud.
            const auto fan = s.addParticles({.maxParticles = 3072,
                                             .seed = side > 0 ? 53u : 37u,
                                             .rate = 0,
                                             // World-space parcels supply the bulk velocity. Scatter only.
                                             .lifetime = {0.18f, 0.45f},
                                             .speed = {0.24f, 1.65f},
                                             .direction = {0, 1, 0},
                                             .spread = 2.3f,
                                             .size = {0.005f, 0.035f},
                                             .gravity = {0, -9.81f, 0},
                                             .drag = 1.14f,
                                             .noise = 0.75f,
                                             .wind = 0.18f,
                                             .color = {1.05f, 1.13f, 1.16f},
                                             .opacity = 0.43f,
                                             .sizeOverLife = {{0, 0.75f}, {0.28f, 1.24f}, {1, 0.33f}},
                                             .brightnessVariation = 0.36f,
                                             .blend = particles::Blend::Alpha,
                                             .sprite = particles::Sprite::Soft,
                                             .facing = particles::Facing::Velocity,
                                             .stretch = 0.010f,
                                             .softness = 0.13f,
                                             .lit = true});
            if (!fan) return Error{fan.error()};
            // The fine spray scatters light over a group of unresolved drops.
            // It sheds speed sooner and settles into the water with the larger drops.
            const auto veil = s.addParticles({.maxParticles = 1024,
                                              .seed = side > 0 ? 293u : 173u,
                                              .rate = 0,
                                              .lifetime = {0.24f, 0.44f},
                                              .speed = {0.3f, 1.15f},
                                              .direction = {0, 1, 0},
                                              .spread = 2.25f,
                                              .size = {0.085f, 0.22f},
                                              .gravity = {0, -9.81f, 0},
                                              .drag = 2.65f,
                                              .noise = 1.1f,
                                              .noiseScale = 0.85f,
                                              .wind = 0.38f,
                                              .color = {1.25f, 1.34f, 1.37f},
                                              .opacity = 0.19f,
                                              .sizeOverLife = {{0, 0.55f}, {0.45f, 1.08f}, {1, 1.26f}},
                                              .colorOverLife = {{0, {1, 1, 1, 0}},
                                                                {0.14f, {1, 1, 1, 1}},
                                                                {0.55f, {1, 1, 1, 0.67f}},
                                                                {1, {1, 1, 1, 0}}},
                                              .blend = particles::Blend::Alpha,
                                              .sprite = particles::Sprite::Soft,
                                              .softness = 0.22f,
                                              .lit = true});
            if (!veil) return Error{veil.error()};
            m_fans.push_back({*fan, *veil});
            s.setParticlesVisible(*veil, false);
            s.setParticlesVisible(*fan, false);
        }
        // A wind-torn veil of short streaks. Keep each drop narrow even as
        // the cloud disperses, including views straight down the wind.
        const auto mist = s.addParticles({.maxParticles = 8192,
                                          .seed = 17,
                                          .rate = 0,
                                          .lifetime = {0.24f, 0.72f},
                                          .speed = {0.86f, 3.1f},
                                          .direction = {0, 1, 0},
                                          .spread = 0.83f,
                                          .size = {0.009f, 0.057f},
                                          .gravity = {0, -8.9f, 0},
                                          .drag = 2.45f,
                                          .noise = 1.24f,
                                          .noiseScale = 1.15f,
                                          .wind = 0.61f,
                                          .color = {1.2f, 1.24f, 1.3f},
                                          .opacity = 0.38f,
                                          .sizeOverLife = {{0, 0.63f}, {0.21f, 1.f}, {1, 0.37f}},
                                          .brightnessVariation = 0.48f,
                                          .blend = particles::Blend::Alpha,
                                          .sprite = particles::Sprite::Soft,
                                          .facing = particles::Facing::Velocity,
                                          .stretch = 0.036f,
                                          .softness = 0.095f,
                                          .nearFade = 2.6f,
                                          .lit = true});
        if (!mist) return Error{mist.error()};
        m_mist = *mist;
        s.setParticlesVisible(m_mist, false);
        groupPalms();
        m_sun = s.addLight({.type = LightType::Directional});
        applySea();
        applySun();
        m_weather.setTime(kWeatherStart);
        s.setWeather(m_weather);
        floatThings();
        updateBeacon();

        return {};
    }

    // Positions in safe window points. Both thumbs can be held at the
    // same time without their changing separation zooming the camera.
    enum Pad { Left, Right, Ahead, Reverse, Chase, Pause, Count };
    struct HelmPads {
        std::array<glm::vec2, Count> centres;
        float radius;
        explicit HelmPads(app::WindowRect area) {
            radius = glm::clamp(std::min(float(area.width) * 0.073f, float(area.height) * 0.087f), 24.f, 36.f);
            const float edge = radius + 14, x = float(area.x) + edge, right = float(area.x + area.width) - edge;
            const float y = float(area.y + area.height) - edge, top = float(area.y) + 0.87f * edge;
            const float gap = radius * 2.35f;
            centres = {glm::vec2(x, y), {x + gap, y}, {right, y - gap}, {right, y}, {right, top}, {x, top}};
        }
        Pad hit(glm::vec2 p) const {
            for (int i = 0; i < Count; ++i)
                if (glm::distance(p, centres[std::size_t(i)]) <= radius * 1.14f) return Pad(i);
            return Count;
        }
    };
    bool controlTouch(const app::App& app) const override {
        if (!m_helm) return false;
        if (m_menu.open) return true;
        const HelmPads pads(app.safeArea());
        if (pads.hit(app.input().mousePosition()) == Pause) return true;
        for (const auto& finger : app.input().fingers())
            if (pads.hit(finger.position) != Count) return true;
        return false;
    }
    void playControls(Context& c) override {
        if (!m_helm) return;
        if (m_menu.open) {
            m_menu.draw(c.app, m_cruiseIndex, m_boatSpeed, timeOfDay(), kSkies[std::size_t(m_sky)].name);
            return;
        }
        const HelmPads pads(c.app.safeArea());
        auto* draw = ImGui::GetForegroundDrawList();

        // App stats average the actual frame intervals over half a second.
        if (!c.app.deterministic() && c.app.stats().fps > 0.0) {
            const auto label = std::format("{:.0f} FPS", c.app.stats().fps);
            const auto size = ImGui::CalcTextSize(label.c_str());
            const auto pause = pads.centres[Pause];
            const float x = pause.x + pads.radius + 12.f;
            const float y = pause.y - size.y * 0.5f;
            draw->AddRectFilled({x - 8.f, y - 4.f}, {x + size.x + 8.f, y + size.y + 4.f}, IM_COL32(6, 24, 36, 152),
                                7.f);
            draw->AddText({x, y}, IM_COL32(242, 250, 255, 235), label.c_str());
        }

        for (std::size_t i = 0; i < Count; ++i) {
            if (!c.app.mobile() && i != Pause) continue;
            const auto white = IM_COL32(242, 250, 255, m_pressedPads[i] ? 202 : 119);
            const auto p = pads.centres[i];
            const ImVec2 centre(p.x, p.y);
            const float r = pads.radius * (i < Chase ? 1.f : 0.80f);
            draw->AddCircleFilled(centre, r, m_pressedPads[i] ? IM_COL32(7, 128, 144, 105) : IM_COL32(6, 24, 36, 45),
                                  48);
            draw->AddCircle(centre, r, IM_COL32(255, 255, 255, 68), 48, 1.3f);
            if (i < Chase) {
                const glm::vec2 d = i == Left    ? glm::vec2(-1, 0)
                                    : i == Right ? glm::vec2(1, 0)
                                    : i == Ahead ? glm::vec2(0, -1)
                                                 : glm::vec2(0, 1);
                const auto point = [&](float a, float b) {
                    auto v = p + r * (d * a + glm::vec2(-d.y, d.x) * b);
                    return ImVec2(v.x, v.y);
                };
                for (float side : {-1.f, 1.f}) draw->AddLine(point(-0.15f, 0.31f * side), point(0.18f, 0), white, 3.f);
            } else {
                if (i == Pause) {
                    for (float sign : {-1.f, 1.f}) {
                        const float x = p.x + sign * r * 0.14f;
                        draw->AddLine({x, p.y - r * 0.28f}, {x, p.y + r * 0.28f}, white, 3.f);
                    }
                } else {
                    draw->AddRect({p.x - r * 0.43f, p.y - r * 0.27f}, {p.x + r * 0.43f, p.y + r * 0.33f}, white, 4.f, 0,
                                  2.f);
                    draw->AddCircle(centre, r * 0.16f, white, 20, 2.f);
                    draw->AddLine({p.x - 0.18f * r, p.y - 0.36f * r}, {p.x + 0.18f * r, p.y - 0.36f * r}, white, 2.f);
                }
            }
        }
    }

    void update(Context& c, double frameDt) override {
        m_manager->update();
        m_scans->update();
        m_stats = c.renderer.stats();
        if (m_helm) {
            const auto& input = c.app.input();
            const bool active = c.sceneInput && !m_freeze;
            m_pressedPads.fill(false);
            if (active && c.app.mobile() && !input.uiCapturesMouse()) {
                const HelmPads pads(c.app.safeArea());
                for (const auto& finger : input.fingers()) {
                    const Pad pad = pads.hit(finger.position);
                    if (pad != Count && !finger.released && (pad < Chase || finger.pressed)) m_pressedPads[pad] = true;
                }
            }
            const bool back = input.keyPressed(SDL_SCANCODE_ESCAPE) || input.keyPressed(SDL_SCANCODE_P);
            const bool pauseClick = !input.mouseFromTouch() && !input.uiCapturesMouse() &&
                                    input.mousePressed(app::MouseButton::Left) &&
                                    HelmPads(c.app.safeArea()).hit(input.mousePosition()) == Pause;
            if (m_menu.open) {
                camera = m_pauseView;
                int minute = timeOfDay(), sky = m_sky;
                const auto action = m_menu.input(c.app, back, minute, sky, int(kSkies.size()));
                const bool changed = minute != timeOfDay() || sky != m_sky;
                if (minute != timeOfDay()) setTimeOfDay(minute);
                if (sky != m_sky) selectSky(sky);
                if (action == CruiserMenu::Stay) {
                    sectionTime = m_clock;
                    if (changed) {
                        applyConditions();
                        m_scene->setWater(m_desc);
                        shadeBoats();
                    }
                    return;
                }
                m_menu.open = false;
                m_pressedPads.fill(false);
                if (action != CruiserMenu::Resume)
                    takeHelm((m_cruiseIndex + int(action == CruiserMenu::Next)) % CruiserMenu::routeCount);
            } else if (active && (back || m_pressedPads[Pause] || pauseClick)) {
                m_sound.stop(c.app.audio());
                m_menu.show();
                m_pauseView = camera;
                sectionTime = m_clock;
                return;
            }
            if (active && input.keyPressed(SDL_SCANCODE_B))
                selectBoat(Vessel((int(m_model) + 1) % int(kModels.size())));
            if (active && input.pressed(m_nextCruise))
                takeHelm((m_cruiseIndex + 1) % CruiserMenu::routeCount);
            else if (active && input.pressed(m_relaunch))
                takeHelm(m_cruiseIndex);
            if (active && (input.pressed(m_chase) || m_pressedPads[Chase])) chaseView();
            const float thrust = m_pressedPads[Ahead] || m_pressedPads[Reverse]
                                     ? float(m_pressedPads[Ahead]) - float(m_pressedPads[Reverse])
                                 : active ? input.axis(m_astern, m_ahead)
                                          : 0.f;
            const float turn = m_pressedPads[Right] || m_pressedPads[Left]
                                   ? float(m_pressedPads[Right]) - float(m_pressedPads[Left])
                               : active ? input.axis(m_port, m_starboard)
                                        : 0.f;
            const float dt = float(std::min(frameDt, 0.1));
            m_throttle = glm::mix(m_throttle, std::max(-0.4f, thrust), 1.f - std::exp(-5.f * dt));
            m_rudder = glm::mix(m_rudder, turn, 1.f - std::exp(-7.f * dt));
        }
        if (m_freeze) {
            sectionTime = m_clock;
            ++m_stillFrames;
        } else {
            m_clock = sectionTime;
            m_stillFrames = 0;
            m_weather.update(std::min(frameDt, 0.1));
        }
        applyConditions();
        const float heading = m_boat.yaw;
        floatThings();
        updateBeacon();

        if (m_follow && m_helm)
            followCruiser(float(std::min(frameDt, 0.1)), heading);
        else if (m_follow)
            camera.target = glm::vec3(m_boat.position.x,
                                      m_desc.level + m_boat.height +
                                          (isYacht()   ? 5.f
                                           : m_cruiser ? 1.58f
                                                       : 1.0f),
                                      m_boat.position.y);

        // Follow camera is now at its final pose, including abrupt turns.
        m_sternDrives.update(*m_scene, m_boat.transform,
                             m_cruiser && glm::distance(camera.eye(), glm::vec3(m_boat.transform[3])) < 100.f, m_rudder,
                             m_propPhase);
        helmAudio(c.app.audio(), float(std::min(frameDt, .1)));
        vesselSpray();
        updateSimulationView(c);
        if (m_simulationLod) {
            for (Floater& buoy : m_buoys)
                if (sampleMoored(buoy)) place(buoy);
            shadeBoats();
        }
        if (tempest()) {
            const bool inAir = !m_lensWet;
            m_scene->setParticlesVisible(m_mist, inAir);
            if (inAir && m_mistDt > 0) spindrift(m_mistDt);
        }
        updateTreeDetail();
        updatePalmWind(m_freeze ? 0.f : float(std::min(frameDt, 0.1)));
    }

    void applyConditions() {
        settings.clouds = m_clouds ? Clouds::Volumetric : Clouds::Off;
        if (m_helm) m_menu.apply(settings);
        settings.ambientOcclusion = (m_cruiser || coastalView()) && settings.water != Water::Low
                                        ? AmbientOcclusion::ScreenSpace
                                        : AmbientOcclusion::None;
        settings.stormSky = tempest();
        settings.marineClouds = marineSky();
        // The deck drifts slowly relative to a cube texel. Lightning is evaluated every frame on the water.
        const bool high = settings.water == Water::High;
        const bool low = settings.water == Water::Low;
        const bool detailed = high && settings.marineClouds && (coastalView() || m_cruiser);
        settings.occlusionRays = detailed ? 4 : 2;
        settings.occlusionRadius = coastalView() ? 1.72f : detailed ? 0.54f : 1.f;
        settings.reflections = detailed ? Reflections::ScreenSpace : Reflections::Sky;
        settings.cloudResolution = tempest() ? (high  ? 0.75f
                                                : low ? 0.36f
                                                      : 0.55f)
                                             : (high && settings.marineClouds ? 0.85f : 0.5f);
        settings.cloudSteps = tempest() && !high ? (low ? 32 : 52) : 64;
        settings.cloudShadows = !tempest();
        settings.skyCubeSize = tempest() && !low ? 128 : 64;
        // Clouds redraw all six faces on camera cuts and changes of sky mode.
        settings.skyCubeFacesPerFrame = tempest() ? 1 : marineSky() ? 2 : 6;
        settings.rainShafts = !tempest();
        const SkyPreset& sky = kSkies[std::size_t(m_sky)];
        const int level = std::max(int(settings.water), 1);
        const bool falls = sky.precipitation > 0.0f, snows = sky.temperature <= 0.0f;
        settings.rain = falls && !snows && !tempest() ? Rain(level) : Rain::Off;
        settings.snow = falls && snows ? Snow(level) : Snow::Off;
        settings.lightning = sky.lightning > 0.0f;
        m_weather.setWetnessFocus({camera.target.x, camera.target.z});
        m_scene->setWeather(m_weather);
        applyWaterColour(m_desc);
        applySun();
    }

    void controls(Context& c) override {
        (void)c;
        ImGui::PushItemWidth(itemWidth());
        if (ImGui::Button(m_helm ? "Release helm" : "Drive selected boat")) {
            if (m_helm)
                releaseHelm();
            else
                takeHelm(0);
        }
        if (m_helm) ImGui::TextWrapped("W/S ahead or reverse, A/D steer, C chase view, R reset, F next cruise.");
        if (ImGui::Button("Storm at sea")) storm(false);
        ImGui::SameLine();
        if (ImGui::Button("Storm cruise")) storm(true);
        if (ImGui::Button("Day cruise")) dayCruise();
        if (ImGui::Button("Morning cruise")) dayCruise(true);
        if (ImGui::Button("Yacht at night")) nightCruise(false);
        ImGui::Separator();
        int minute = timeOfDay();
        const auto time = std::format("{:02}:{:02}", minute / 60, minute % 60);
        if (ImGui::SliderInt("Time of day", &minute, 0, 1439, time.c_str(), ImGuiSliderFlags_NoInput))
            setTimeOfDay(minute);
        if (ImGui::BeginCombo("Weather", kSkies[std::size_t(m_sky)].name)) {
            for (std::size_t i = 0; i < kSkies.size(); ++i)
                if (ImGui::Selectable(kSkies[i].name, m_sky == int(i))) selectSky(int(i));
            ImGui::EndCombo();
        }
        auto& detail = settings.distanceDetail;
        ImGui::Checkbox("Distant blur", &detail.blur);
        ImGui::Checkbox("Reduce distant trees", &m_reduceTrees);
        ImGui::Checkbox("Rest distant palms", &detail.stopMotion);
        if (detail.blur || m_reduceTrees || detail.stopMotion) {
            ImGui::SliderFloat("Sharp to", &detail.start, 0.f, detail.end - 1.f, "%.0f m",
                               ImGuiSliderFlags_AlwaysClamp);
            ImGui::SliderFloat("Far at", &detail.end, detail.start + 1.f, 300.f, "%.0f m",
                               ImGuiSliderFlags_AlwaysClamp);
        }
        ImGui::SliderFloat("Coastal grade", &m_grade, 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::Checkbox("Clouds", &m_clouds);
        ImGui::Separator();

        int model = int(m_model);
        if (ImGui::Combo("Boat model", &model, kModels.data(), int(kModels.size()))) selectBoat(Vessel(model));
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
        look |= ImGui::SliderFloat("Whitecaps", &m_caps, 0.0f, 2.0f, "%.2f");
        if (look) applySea();
        ImGui::Separator();
        float elevation = m_elevation;
        if (ImGui::SliderFloat("Sun elevation", &elevation, -9.0f, 80.0f, "%.0f deg")) setElevation(elevation);
        if (ImGui::SliderFloat("Sun azimuth", &m_azimuth, 0.0f, 360.0f, "%.0f deg")) m_minute = -1;
        if (ImGui::Checkbox("Night", &m_night)) {
            m_minute = -1;
            setLamps(m_night || m_elevation < 9.f);
        }
        bool lamps = m_lampsOn;
        if (ImGui::Checkbox("Lamps", &lamps)) setLamps(lamps);
        ImGui::Checkbox("Follow the boat", &m_follow);
        ImGui::SameLine();
        if (ImGui::Button("Stern view")) sternView();
        bool sail = m_sail;
        if (ImGui::Checkbox("Cast off", &sail)) setSail(sail); // the boat as a body in the water
        if (m_sail && !m_helm) {
            ImGui::SliderFloat("Throttle", &m_throttle, -0.4f, 1.0f, "%.2f");
            ImGui::SliderFloat("Rudder", &m_rudder, -1.0f, 1.0f, "%.2f");
        }
        if (ImGui::TreeNode("Rendering optimizations")) {
            ImGui::Checkbox("Simulation LOD", &m_simulationLod);
            if (m_simulationLod)
                ImGui::TextWrapped("Skipped wind samples %d, moorings %d, spray probes %d", m_heldWind, m_heldFloaters,
                                   m_skippedMist);
            ImGui::Checkbox("Cull terrain clusters", &settings.clusterCulling);
            if (settings.clusterCulling) ImGui::Checkbox("Prefer GPU culling", &settings.gpuClusterCulling);
#ifndef NDEBUG
            ImGui::Checkbox("Cull unused sun shadows", &settings.shadowCasterCulling);
#endif
            ImGui::Checkbox("Simplify distant tree shadows", &settings.shadowLod);
            ImGui::Checkbox("Cache static sun shadows", &settings.cacheStaticShadows);
            bool shared = settings.surfaceVertexBudget != 0;
            if (ImGui::Checkbox("Share wind across passes", &shared))
                settings.surfaceVertexBudget = shared ? 262144 : 0;
            ImGui::TextWrapped("GPU clusters %u, shadow proxies %u, cached casters %u, shared vertices %u",
                               m_stats.gpuClusters, m_stats.shadowProxies, m_stats.cachedShadowInstances,
                               m_stats.sharedSurfaceVertices);
            ImGui::TreePop();
        }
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
        if (name == "wind_error") {
            const auto v = m_weather.meanWindAt({0, 10, 0});
            return double(glm::length(glm::vec2(v.x, v.z) - m_desc.sea.windDirection * m_desc.sea.windSpeed));
        }
        if (name == "stem_load" || name == "leaf_load")
            return m_palmWind.empty() ? 0.0 : double(m_palmWind.front().sway[name == "stem_load" ? 1 : 2]);
        if (name == "crown_wind") return double(glm::length(m_weather.windAt({-46, 13, -105})));
        if (name == "radar_angle") return glm::degrees(radarAngle());
        if (name == "boat_height") return double(m_boat.height);
        if (name == "boat_pitch") return glm::degrees(std::asin(std::clamp(-m_boat.transform[2].y, -1.f, 1.f)));
        if (name == "boat_roll") return glm::degrees(std::asin(std::clamp(m_boat.transform[0].y, -1.f, 1.f)));
        if (name == "shaft_offset") return m_shaftOffset;
        if (name == "yacht_clearance") {
            for (const auto& a : m_fleet) {
                if (a.type != HarbourBoat::Yacht) continue;
                const glm::vec3 step(a.boat.transform * glm::vec4(0, 0.365f, 19.5f, 1));
                return step.y - m_desc.level - waterAt({step.x, step.z});
            }
            return std::nullopt;
        }
        if (name == "stern_clearance") {
            if (!m_cruiser) return std::nullopt;
            const glm::vec3 step(m_boat.transform * glm::vec4(0, Cruiser::platformHeight, Cruiser::platformEnd, 1));
            return step.y - m_desc.level - waterAt({step.x, step.z});
        }
        if (name == "boat_tilt") return double(m_boat.tilt);
        if (name == "beam_x") return double(m_beaconAxis.x);
        if (name == "buoy_height") return m_buoys.empty() ? 0.0 : double(m_buoys.front().height);
        if (name == "clock") return sectionTime;
        if (name == "still_frames") return double(m_stillFrames);
        if (name == "colonies") return double(m_colonies);
        if (name == "coast_maps")
            return double(
                std::count_if(m_coastMaps.begin(), m_coastMaps.end(), [](const auto& map) { return map.ready(); }));
        if (name == "plant_maps")
            return double(std::count_if(m_maps.begin(), m_maps.end(), [](const auto& map) { return map.ready(); }));
        if (name == "fan_palms") return double(m_fanPalms);
        if (name == "palms") return double(m_palms);

        if (name == "model") return int(m_model);
        if (name == "view") return double(int(m_view));
        if (name == "sky") return double(m_sky);
        if (name == "rain") return double(int(m_stats.rain));
        if (name == "snow") return double(int(m_stats.snow));
        if (name == "coverage") return double(m_weather.settings().coverage);
        if (name == "next_flash") return nextFlash();
        if (name == "shared_vertices") return double(m_stats.sharedSurfaceVertices);
        if (name == "gpu_cluster_count") return double(m_stats.gpuClusters);
        if (name == "skipped_triangles") return double(m_stats.clusterTrianglesCulled);
        if (name == "sun_triangles") return double(m_stats.shadowTriangles);
        if (name == "shadow_proxies") return double(m_stats.shadowProxies);
        if (name == "cached_casters") return double(m_stats.cachedShadowInstances);
        if (name == "simulation_lod") return m_simulationLod ? 1.0 : 0.0;
        if (name == "held_wind") return double(m_heldWind);
        if (name == "held_floaters") return double(m_heldFloaters);
        if (name == "skipped_mist") return double(m_skippedMist);
        if (name == "far_blur") return settings.distanceDetail.blur ? 1.0 : 0.0;
        if (name == "middle_trees") return double(m_middleTrees);
        if (name == "reduced_trees") return double(m_reducedTrees);
        if (name == "resting_palms") return double(m_restingPalms);
        if (name == "coastal_grade") return m_grade;
        if (name == "time_of_day") return double(timeOfDay()) / 60.;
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
        if (name == "helm") return m_helm ? 1.0 : 0.0;
        if (name == "boat_speed") return double(m_boatSpeed);
        if (name == "boat_yaw") return double(glm::degrees(m_boat.yaw));
        if (name == "boat_submerged") return m_sail ? double(m_buoyancy.submerged(m_hull)) : 0.0;
        if (name == "sail") return m_sail ? 1.0 : 0.0;
        if (name == "water_wakes") return double(m_stats.waterWakes);
        if (name == "water_wake_steps") return double(m_stats.waterWakeSteps);
        if (name == "water_wake_map") return m_stats.waterWakeMap ? 1.0 : 0.0;
        if (name == "water_under") return m_stats.waterUnder ? 1.0 : 0.0;
        if (name == "spindrift") return m_scene ? double(m_scene->particlesAlive(m_mist)) : 0.0;
        if (name == "cruiser") return m_cruiser ? 1.0 : 0.0;
        if (name == "marine_clouds") return settings.marineClouds && m_stats.clouds == Clouds::Volumetric ? 1.0 : 0.0;
        if (name == "sky_scattering") return m_scene->environment().atmosphere;
        if (name == "stars") return m_scene->environment().starIntensity;
        if (name == "moon") return m_scene->environment().moonDisc ? 1.0 : 0.0;
        if (name == "storm_sky") return settings.stormSky && m_stats.clouds == Clouds::Volumetric ? 1.0 : 0.0;
        if (name == "sea_mist") return m_sky == skyIndex("mist") ? 1.0 : 0.0;
        if (name == "bow_sheets") return double(m_activeBreakers);
        if (name == "prop_jet") return double(m_jets[0].live + m_jets[1].live);
        if (name == "prop_port") return double(m_jets[0].live);
        if (name == "prop_starboard") return double(m_jets[1].live);
        if (name == "prop_phase") return double(m_propPhase);
        if (name == "prop_bubbles") return m_scene ? double(m_scene->particlesAlive(m_bubbles)) : 0.0;
        if (name == "prop_foam") return m_scene ? double(m_scene->particlesAlive(m_froth)) : 0.0;
        if (name == "spray") {
            if (!m_scene) return 0.0;
            if (!m_cruiser) return double(m_scene->particlesAlive(m_spray));
            double count = 0;
            for (auto fan : m_fans) count += m_scene->particlesAlive(fan.drops) + m_scene->particlesAlive(fan.veil);
            return count;
        }
        return std::nullopt;
    }

    bool set(Context& c, std::string_view name, std::string_view value) override {
        (void)c;
        const std::optional<float> number = parseFloat(value);
        const std::optional<bool> flag = parseBool(value);
        m_stillFrames = 0;
        if (name == "helm" && flag) {
            if (*flag) {
                setCruiser(true);
                takeHelm(0);
            } else
                releaseHelm();
        } else if (name == "storm" && (value == "sea" || value == "boat")) {
            if (value == "boat") setCruiser(true);
            storm(value == "boat");
        } else if (name == "cruise" && value == "night") {
            nightCruise(false);

        } else if (name == "model") {
            if (value == "yacht")
                selectBoat(Vessel::Yacht);
            else if (value == "cruiser")
                selectBoat(Vessel::Cruiser);
            else if (value == "bowrider")
                selectBoat(Vessel::Bowrider);
            else
                return false;
        } else if (name == "cruise" && (value == "day" || value == "morning")) {
            setCruiser(true);
            dayCruise(value == "morning");
        } else if (name == "cruiser" && flag) {
            setCruiser(*flag);
        } else if (name == "view" && value == "stern") {
            sternView();
        } else if (name == "view") {
            const auto it = std::ranges::find(kViewIds, value);
            if (it == kViewIds.end()) return false;
            setView(View(it - kViewIds.begin()));
        } else if (name == "sea") {
            const auto it = std::ranges::find(kSeas, value, &SeaPreset::id);
            if (it == kSeas.end()) return false;
            setSea(int(it - kSeas.begin()));
        } else if (name == "sky") {
            const int sky = skyIndex(value);
            if (sky == int(kSkies.size())) return false;
            selectSky(sky);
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
            resetWaveMotion();
            m_clock = sectionTime = double(*number);
            m_weather.setTime(kWeatherStart + m_clock);
            for (auto& palm : m_palmWind) palm.first = true;
            for (auto& grove : m_groves) grove.next = -1;
        } else if (name == "cluster_culling" && flag) {
            settings.clusterCulling = *flag;
        } else if (name == "gpu_clusters" && flag) {
            settings.gpuClusterCulling = *flag;
        } else if (name == "shadow_culling" && flag) {
            settings.shadowCasterCulling = *flag;
        } else if (name == "shadow_lod" && flag) {
            settings.shadowLod = *flag;
        } else if (name == "shadow_cache" && flag) {
            settings.cacheStaticShadows = *flag;
        } else if (name == "shared_wind" && flag) {
            settings.surfaceVertexBudget = *flag ? 262144 : 0;
        } else if (name == "simulation_lod" && flag) {
            m_simulationLod = *flag;
        } else if (name == "far_blur" && flag) {
            settings.distanceDetail.blur = *flag;
        } else if (name == "reduce_trees" && flag) {
            m_reduceTrees = *flag;
        } else if (name == "rest_palms" && flag) {
            settings.distanceDetail.stopMotion = *flag;
        } else if (name == "coastal_grade" && number && *number >= 0.f && *number <= 1.f) {
            m_grade = *number;
        } else if (name == "time_of_day" && number && *number >= 0 && *number <= 24) {
            setTimeOfDay(int(std::round(*number * 60)) % 1440);
        } else if (name == "sun_elevation" && number) {
            setElevation(*number);
        } else if (name == "sun_azimuth" && number) {
            m_minute = -1;
            m_azimuth = *number;
        } else if (name == "night" && flag) {
            m_minute = -1;
            m_night = *flag;
            setLamps(m_night || m_elevation < 9.f);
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

        return std::format(
            "water={} compute={} modes={} triangles={} hs={:.2f} culled={} reduced={} resting={} sun_triangles={}",
            int(m_stats.water), int(m_stats.waterCompute), m_stats.waterModes, m_stats.waterTriangles,
            m_waves.significantHeight(), m_stats.culled, m_reducedTrees, m_restingPalms, m_stats.shadowTriangles);
    }

    void leave(Context& c) override { m_sound.stop(c.app.audio()); }

    void shutdown(Context& c) override {
        m_sound.stop(c.app.audio());
        m_fleet.clear();
        m_cruiserParts.clear();
        m_fans.clear();
        m_buoys.clear();
        m_lamps.clear();

        m_buoyancy.clear();
        m_world.reset();
        m_palmWind.clear();
        m_groves.clear();
        m_trees.clear();
        m_maps.clear();
        m_coastMaps.clear();
        m_scans.reset();
        m_manager.reset();
        m_scene.reset();
    }

private:
    // Something that floats where it is moored: it takes its height and its tilt from the water under its ends.
    struct Floater {
        InstanceId instance{};
        std::array<InstanceId, 5> fittings{};
        glm::vec2 position{0.0f};
        float yaw = 0.0f;
        float halfLength = 1.0f;
        float halfWidth = 1.0f;
        float ride = 0.0f;   // its origin's height over the water under it (m)
        float height = 0.0f; // where it is now (m over the water's level), and its tilt (degrees)
        float tilt = 0.0f;
        glm::mat4 transform{1.0f};
        SimulationClock sample{};
    };
    bool m_simulationLod = false;
    SimulationView m_simView;
    glm::vec3 m_shadowRay{};
    int m_heldWind = 0, m_heldFloaters = 0, m_skippedMist = 0;
    double m_mistDt = 0;

    // Include the mirror image and the sun shadow down to the lower shore.
    bool affectsView(glm::vec3 center, float radius) const {
        const float reach = std::max(0.f, center.y + radius - m_desc.level + 3.f);
        if (m_simView.relevant(center, radius, m_shadowRay * reach)) return true;
        center.y = 2.f * m_desc.level - center.y;
        return m_simView.relevant(center, radius + 3.f);
    }

    bool sampleMoored(Floater& f) {
        if (!m_simulationLod || m_freeze) return true;
        const glm::vec3 center(f.position.x, m_desc.level + 1.f, f.position.y);
        const bool active = affectsView(center, 2.f * f.halfLength + 4.f);
        if (f.sample.due(sectionTime, active, 6.0)) return true;
        ++m_heldFloaters;
        return false;
    }

    void updateSimulationView(Context& c) {
        const float aspect = float(c.app.pixelWidth()) / float(std::max(1u, c.app.pixelHeight()));
        m_simView = m_simulationLod ? SimulationView(camera.view(), camera.fovFor(aspect), aspect, 0.18f, 18.f)
                                    : SimulationView{};
        m_heldWind = m_heldFloaters = m_skippedMist = 0;
    }

    struct Anchorage {
        Floater boat;
        HarbourBoat::Type type;
        yacht::Ride ride{};
        int registration = 0;
        TwinDrive shafts{};
        bool detailed = false;
        LightId lamp{}, secondLamp{}, stern{}, terrace{}, spa{}, salon{}, bar{};
        std::array<LightId, HarbourBoat::washCount> wash{};
    };
    TwinDrive m_sternDrives;
    std::vector<Anchorage> m_fleet;
    MaterialDesc m_yachtPaint{};
    MaterialId m_yachtFinish{};
    Result<void> buildFleet(Scene& scene, SurfaceId surface, TextureId skyline) {
        m_yachtPaint = {.surface = surface,
                        .roughness = 0.32f,
                        .doubleSided = true,
                        .params = {glm::vec4(0), glm::vec4(-6, 0, 0, 0)},
                        .name = "harbour boats"};
        const auto paint = scene.addMaterial(m_yachtPaint);
        m_yachtFinish = scene.addMaterial(m_yachtPaint);
        const auto glazing = scene.addMaterial({.surface = surface,
                                                .baseColor = {1, 1, 1, 0.32f},
                                                .roughness = 0.075f,
                                                .metallic = 0.23f,
                                                .blend = BlendMode::AlphaBlend,
                                                .doubleSided = true,
                                                .textures = {TextureId{}, TextureId{}, TextureId{}, skyline},
                                                .params = {glm::vec4(0), glm::vec4(-7, 0, 0, 0)},
                                                .name = "marine glazing"});

        {
            constexpr auto kind = HarbourBoat::Yacht;
            const HarbourBoat model(kind);
            const auto part = addMesh(scene, model.mesh);
            if (!part) return Error{part.error()};
            const auto panes = addMesh(scene, model.panes);
            if (!panes) return Error{panes.error()};
            MeshId trim{};
            if (!model.trim.indices.empty()) {
                const auto detail = addMesh(scene, model.trim);
                if (!detail) return Error{detail.error()};
                trim = *detail;
            }
            const auto anchor = [&](glm::vec2 at, float yaw, int registration = 0) {
                Anchorage a{.boat = {.instance = scene.addInstance({.mesh = *part, .material = m_yachtFinish}),
                                     .position = at,
                                     .yaw = glm::radians(yaw),
                                     .halfLength = model.half * 0.79f,
                                     .halfWidth = model.beam * 0.73f},
                            .type = kind,
                            .registration = registration};
                a.lamp = scene.addLight({.intensity = 0.f});
                if constexpr (kind == HarbourBoat::Yacht) {
                    a.boat.fittings[1] = scene.addInstance({.mesh = trim, .material = paint, .visible = false});
                    for (auto& id : a.wash) id = scene.addLight({.intensity = 0.f});
                    a.bar = scene.addLight({.intensity = 0.f});
                    a.stern = scene.addLight({.intensity = 0.f});
                    a.secondLamp = scene.addLight({.intensity = 0.f});
                    a.terrace = scene.addLight({.intensity = 0.f});
                    a.spa = scene.addLight({.intensity = 0.f});
                    a.salon = scene.addLight({.intensity = 0.f});
                }
                a.boat.fittings[0] = scene.addInstance({.mesh = *panes, .material = glazing, .castsShadows = false});
                m_fleet.push_back(a);
            };
            anchor({84, -352}, -63);
        }
        if (auto r = m_sternDrives.build(scene, false); !r) return r;
        for (auto& a : m_fleet)
            if (a.type == HarbourBoat::Yacht)
                if (auto r = a.shafts.build(scene, true); !r) return r;
        return {};
    }
    void floatFleet(glm::vec3 tint) {
        const bool night = m_lampsOn && (m_night || m_elevation < 9.f);
        const bool caustics = settings.waterCaustics && (night || (!m_night && m_elevation > 5.f)) &&
                              (settings.water == Water::High || settings.water == Water::Medium);
        const auto eye = camera.eye();
        bool slopes = false;
        bool deckShadows = false;
        for (auto& a : m_fleet) {

            if (isYacht()) {
                a.boat.transform = m_boat.transform;
                m_scene->setTransform(a.boat.instance, m_boat.transform);
                for (auto part : a.boat.fittings)
                    if (part) m_scene->setTransform(part, m_boat.transform);
            } else if (a.type == HarbourBoat::Yacht || sampleMoored(a.boat))
                place(a.boat, a.type == HarbourBoat::Yacht ? &a.ride : nullptr);
            const auto& pose = a.boat.transform;
            const auto world = [&](glm::vec3 p) { return glm::vec3(pose * glm::vec4(p, 1)); };
            const bool big = a.type == HarbourBoat::Yacht;
            if (big) {
                const bool underway = isYacht();
                a.shafts.update(*m_scene, pose, glm::distance(eye, world(TwinDrive::yachtHub)) < 100.f,
                                underway ? m_rudder : 0.f, underway ? m_propPhase : 0.f);
            }
            if (caustics && glm::distance(eye, world(glm::vec3(0))) < 105.f) slopes = true;
            // The final channel selects lamp light, daylight caustics or diffuse bounce alone.
            const float lightMode = night ? 1.f : (caustics ? 0.f : -1.f);
            // The fractional part carries the pilot boat's serial digit in L3 86xP A2. The shader recovers the
            // integer light mode before computing the hull return.
            m_scene->setInstanceColor(a.boat.instance, glm::vec4(1),
                                      glm::vec4(tint, lightMode + (a.registration % 10) / 32.f));
            m_scene->setInstanceColor(a.boat.fittings[0], glm::vec4(1), glm::vec4(tint, night && big ? 1.f : 0.f));
            if (!big) {
                m_scene->setLight(a.lamp, {.type = LightType::Point,
                                           .color = {1, 0.62f, 0.31f},
                                           .intensity = night ? 2.6f : 0.f,
                                           .position = world(HarbourBoat::deckLamp(a.type)),
                                           .range = 4.7f,
                                           .castsShadows = false});
            } else {
                const float aftDistance = glm::distance(eye, world({0, 4, 12}));
                // Separate thresholds avoid toggling on a swell at the boundary.
                const bool nearTrim = aftDistance < (a.detailed ? 64.f : 54.f);
                if (nearTrim != a.detailed) {
                    m_scene->setVisible(a.boat.fittings[1], nearTrim);
                    a.detailed = nearTrim;
                }
                if (nearTrim) m_scene->setInstanceColor(a.boat.fittings[1], glm::vec4(1), glm::vec4(tint, lightMode));
                // Each cone fits one shadow map. Keep distant boats out of the caster lists.
                const bool close = night && aftDistance < 58.f;
                deckShadows |= close;
                const auto downlight = [&](LightId id, glm::vec3 at, float intensity, float range, glm::vec3 axis) {
                    m_scene->setLight(id, {.type = LightType::Spot,
                                           .color = {1, 0.637f, 0.35f},
                                           .intensity = night ? intensity : 0.f,
                                           .position = world(at),
                                           .direction = glm::normalize(glm::mat3(pose) * axis),
                                           .range = range,
                                           .innerAngle = 0.68f,
                                           .outerAngle = 1.022f,
                                           .castsShadows = close && id != a.salon && id != a.bar});
                };
                // The two middle fittings light the table, leaving the headliner in shade.
                for (float side : {-1.f, 1.f})
                    downlight(side < 0 ? a.lamp : a.secondLamp, HarbourBoat::downlight(side) - glm::vec3(0, 0.045f, 0),
                              11.f, 4.8f, {-side * 0.28f, -1, 0.12f});
                downlight(a.terrace, {0, 7.27f, 6.83f}, 23.f, 9.2f, {0, -0.30f, 1.f});
                downlight(a.stern, HarbourBoat::sternLamp() - glm::vec3(0, 0, 0.04f), 3.7f, 4.35f, {0, -0.36f, -1});
                downlight(a.bar, {1.487f, 7.303f, 6.21f}, 1.66f, 2.4f, {0.08f, -1, 0.55f});
                downlight(a.salon, {0, 3.91f, 9.16f}, 5.2f, 3.4f, {0, -1, 0});
                m_scene->setLight(a.spa, {.type = LightType::Point,
                                          .color = {0.37f, 0.91f, 1.f},
                                          .intensity = night ? 1.65f : 0.f,
                                          .position = world({0, 5.6f, -6.86f}),
                                          .range = 2.7f,
                                          .castsShadows = false});
                const float wash =
                    night ? 1.f - glm::smoothstep(145.f, 210.f, glm::distance(eye, world({0, 0, 0}))) : 0.f;
                for (int j = 0; j < HarbourBoat::washCount; ++j) {
                    const auto& lamp = HarbourBoat::underwaterLamps()[j];
                    m_scene->setLight(a.wash[j], {.type = LightType::Spot,
                                                  .color = {0.24f, 1.f, 0.735f},
                                                  .intensity = wash * (lamp.stern ? 68.f : 117.f),
                                                  .position = world(lamp.position + lamp.direction * 0.16f),
                                                  .direction = glm::normalize(glm::mat3(pose) * lamp.direction),
                                                  .range = lamp.stern ? 8.9f : 10.4f,
                                                  .innerAngle = 0.99f,
                                                  .outerAngle = 1.56f,
                                                  .castsShadows = false,
                                                  .sourceRadius = 0.69f});
                }
            }
        }
        settings.localShadowMapsOnly = deckShadows;
        settings.localLightShadows =
            deckShadows && (settings.water == Water::High || settings.water == Water::Medium) ? 4 : 0;
        settings.localShadowMapSize = settings.water == Water::High ? 512u : 256u;
        if (slopes != m_yachtPaint.waterSlopes) {
            m_yachtPaint.waterSlopes = slopes;
            m_scene->setMaterial(m_yachtFinish, m_yachtPaint);
        }
    }

    struct Finish {
        MeshId mesh;
        MaterialId material;
    };
    std::array<Finish, 5> m_launch{};
    std::array<InstanceId, 7> m_bowParts{};
    float propSpeed() const { return isYacht() ? 32.f : m_cruiser ? 114.f : 131.f; } // rad/s at full throttle
    float m_propPhase = 0;
    // A positive helm sends the shaft aft and to starboard. Forward thrust
    // then pushes the stern to port and turns the bow to starboard.
    static constexpr float kOutboardLock = 0.46f;
    float outboardAngle() const { return kOutboardLock * m_rudder; }
    float m_shaftOffset = 0;
    static glm::mat4 bowDial(int k, float reading) {
        const auto tilted = glm::rotate(placed(Bowrider::dials[k]), -Bowrider::rake, Bowrider::right);
        return glm::rotate(tilted, glm::pi<float>() * (1.24f - 1.48f * glm::clamp(reading, 0.f, 1.f)), Bowrider::aft);
    }
    void driveBowrider() {
        const auto hull = m_boat.transform;
        const auto pivot = [](glm::mat4 model, glm::vec3 at, float angle, glm::vec3 axis) {
            return glm::translate(glm::rotate(glm::translate(model, at), angle, axis), -at);
        };
        auto [arch, motor, prop, wheel, lever, tach, speed] = m_bowParts;
        const auto leg = pivot(hull, Bowrider::swivel, outboardAngle(), Bowrider::up);
        m_propPose = glm::translate(leg, Bowrider::shaft);
        m_shaftOffset = glm::dot(m_propPose[3] - hull * glm::vec4(Bowrider::swivel, 1), hull[0]);
        m_scene->setTransform(arch, hull);
        for (auto lens : m_launchLights) m_scene->setTransform(lens, hull);
        m_scene->setTransform(motor, leg);
        m_scene->setTransform(prop, pivot(leg, Bowrider::shaft, m_propPhase, Bowrider::aft));
        m_scene->setTransform(wheel, pivot(hull, Bowrider::hub, -2.35f * m_rudder, Bowrider::wheelAxis()));
        m_scene->setTransform(lever, pivot(hull, Bowrider::throttlePivot, -0.71f * m_throttle, Bowrider::right));
        m_scene->setTransform(tach, hull * bowDial(0, m_sail ? 0.12f + 0.83f * std::abs(m_throttle) : 0.f));
        m_scene->setTransform(speed, hull * bowDial(1, std::abs(m_boatSpeed) / 14.f));
    }
    Floater bowrider(Scene& scene, glm::vec2 at, float yaw) const {
        const auto add = [&](std::size_t k) {
            return scene.addInstance({.mesh = m_launch[k].mesh, .material = m_launch[k].material});
        };
        return {.instance = add(0),
                .fittings = {add(1), add(2), add(3), add(4)},
                .position = at,
                .yaw = yaw,
                .halfLength = kBoatLength * 0.36f,
                .halfWidth = kBoatBeam * 0.6f,
                .ride = 0.02f};
    }

    // Fixtures with emissive glass omit the bulb. The lit descriptor is in world
    // space for fixed lights and in boat space for lamps that travel with it.
    struct Lamp {
        LightId light{};
        InstanceId bulb{};
        LightDesc desc;
        float radius = 0.1f;
        bool onBoat = false;
        bool cruiserOnly = false;
    };

    static constexpr double kWeatherStart = 900.0;

    static constexpr glm::vec2 kMooring{17.1f, -164.f};
    static constexpr float kMooredYaw = 0.0698f; // 4 degrees
    // Hydrostatic box, centred 10 cm above the waterline. The running surfaces stop
    // short of the stem and swim step. Mass is seawater density times displaced volume.
    struct Hull {
        glm::vec3 half;
        float mass, thrust, turnRadius;
    };
    static constexpr Hull kLaunch{{1.0f, 0.45f, 2.9f}, 4160.f, 9000.f, 9.f};
    static constexpr Hull kCruiser{{1.70f, 0.62f, 5.51f}, 19970.f, 91000.f, 24.f};

    static constexpr Hull kYacht{yacht::half, yacht::mass, 570000.f, 68.f};
    yacht::Ride m_yachtRide;
    Vessel m_model = Vessel::Bowrider;
    bool isYacht() const { return m_model == Vessel::Yacht; }
    const Hull& hullSpec() const { return isYacht() ? kYacht : m_cruiser ? kCruiser : kLaunch; }
    static constexpr float kHullCentre = 0.1f;
    glm::vec2 mooring() const { return kMooring + glm::vec2(m_cruiser ? 1.1f : 0.f, 0.f); }
    static constexpr float kTick = 1.0f / 120.0f;

    bool tempest() const { return m_sky == skyIndex("tempest"); }
    bool goldenHour() const { return m_sky == skyIndex("sunrise") || m_sky == skyIndex("sunset"); }
    bool marineSky() const {
        return m_sky == skyIndex("trades") || m_sky == skyIndex("mist") || goldenHour() ||
               m_sky == skyIndex("moonlight");
    }

    TextureId coastMap(const char* path) {
        m_coastMaps.push_back(m_scans->loadTexture(path));
        return m_coastMaps.back()->texture();
    }

    Result<void> shoreline(Scene& scene, SurfaceId shore, const MeshData& bed, const MeshData& east) {
        using glm::vec2;
        using glm::vec3;
        // The GLB contains the actual placement, scale and orientation of the Blender outcrops.
        auto file = fs::readAsset("cay/outcrops.qmodel");
        if (!file) return Error{file.error()};
        auto stone = assets::readModel(*file);
        if (!stone) return Error{stone.error()};
        MeshData rocks;
        for (const auto& part : stone->meshes) {
            const auto start = std::uint32_t(rocks.vertices.size());
            for (const auto& v : part.vertices)
                rocks.vertices.push_back({v.position, v.normal, v.uv, v.color, v.tangent});
            const auto lod = part.lods.front();
            for (unsigned k = 0; k < lod.indexCount; ++k)
                rocks.indices.push_back(start + part.indices[lod.firstIndex + k]);
        }
        auto id = addMesh(scene, rocks);
        if (!id) return Error{id.error()};
        const auto limestone = scene.addMaterial(
            {.surface = shore,
             .roughness = .79f,
             .textures = {coastMap("cay/rock_face_03_diff_4k.ktx2"), coastMap("cay/rock_face_03_arm_2k.ktx2"),
                          coastMap("cay/rock_face_03_nor_gl_4k.ktx2")},
             .params = {glm::vec4(0), glm::vec4(1, 0, 0, 0)},
             .name = "tidal rock"});
        m_rocks = scene.addInstance(
            {.mesh = *id, .material = limestone, .transform = placed({kCay.x, 0, kCay.y}), .waterBed = true});
        // Broken limestone ledges concentrated at the exposed ends of the sand spits.
        Random ledges{57931};
        std::array<MeshData, 5> blocks;
        for (int i = 0; i < 5; ++i) blocks[i] = rockMesh(.76f + 1.79f * i, 9);
        MeshData headlands;
        for (int i = 0; i < 2400; ++i) {
            const auto local = vec2(ledges.uniform(-24, 23), ledges.uniform(-59, 61));
            if (std::abs(local.y) < 31.f && local.x < 10.f) continue;
            const auto p = kEast + local;
            const float h = seaFloor(p);
            if (h < -1.3f || h > 1.3f || valueNoise(p * .11f) < .54f) continue;
            const float scale = .14f + 1.16f * std::pow(ledges.uniform(), 2.f);
            append(headlands, blocks[ledges.next() % blocks.size()],
                   placed({p.x, h - .18f * scale, p.y}, vec3(1.47f, .82f, 1.f) * scale, ledges.uniform(-.6f, .68f)),
                   vec3(.41f, .384f, .34f) * ledges.uniform(.64f, 1.08f));
        }
        auto ledge = addMesh(scene, headlands);
        if (!ledge) return Error{ledge.error()};
        m_eastRocks = scene.addInstance({.mesh = *ledge, .material = limestone, .waterBed = true});
        island::Reef reef;
        reef.grow(bed);
        reef.grow(east);
        m_colonies = reef.colonies;
        const auto coral = scene.addMaterial({.surface = shore,
                                              .roughness = 0.81f,
                                              .params = {glm::vec4(0), glm::vec4(-5, 0, 0, 0)},
                                              .name = "reef colonies"});
        for (const auto& [cell, mesh] : reef.patches) {
            const auto part = addMesh(scene, mesh);
            if (!part) return Error{part.error()};

            scene.addInstance({.mesh = *part, .material = coral, .castsShadows = false});
        }
        MeshData meadow;
        Random blades{9142u};
        for (int i = 0; i < 850; ++i) {
            const auto runner = kCay + vec2(blades.uniform(-56, 56), blades.uniform(-35, 35));
            if (valueNoise(runner * .05f + 11.7f) < .62f) continue;
            for (int j = 0; j < 10; ++j) {
                auto p = runner + vec2(blades.uniform(-.45f, .45f), blades.uniform(-.34f, .34f));
                float h = seaFloor(p);
                if (h < -5.2f || h > -.88f) continue;
                island::eelgrass(meadow, blades, {p.x, h - .04f, p.y}, blades.uniform(.23f, .65f));
            }
        }
        auto grass = addMesh(scene, meadow);
        if (!grass) return Error{grass.error()};
        scene.addInstance({.mesh = *grass,
                           .material = scene.addMaterial({.roughness = .83f, .doubleSided = true, .name = "eelgrass"}),
                           .castsShadows = false});
        std::array<MeshData, 4> chips;
        for (std::size_t k = 0; k < chips.size(); ++k) chips[k] = rockMesh(.61f + float(k) * 2.1f, 3);
        Random dune{518u};
        const auto strandHeight = [this](vec2 q) { return seaFloor(q); };
        // Pale coral fragments among smaller, darker seeds on the open beach.
        Random shells{42141u};
        MeshData wash;
        for (int i = 0; i < 14800; ++i) {
            const vec2 p{shells.uniform(-32.f, 46.f), shells.uniform(-129.f, -83.f)};
            const float h = strandHeight(p);
            if (h < 0.145f || h > 0.96f) continue;
            const float r = 0.009f + 0.073f * std::pow(shells.uniform(), 5.f);
            const vec3 size(r * 1.33f, r * shells.uniform(0.36f, 0.8f), r);
            const auto hue = glm::mix(vec3(0.07f, 0.041f, 0.022f), vec3(0.83f, 0.77f, 0.69f), shells.uniform());
            append(wash, chips[shells.next() % chips.size()], placed({p.x, h, p.y}, size, shells.uniform(0, 6.28f)),
                   hue);
        }
        // Broken ribbons of wrack from the previous wash. Let the moving
        // swash cover the lowest fragments. Keep the dry sand between runs.
        Random litter{55478u};
        for (int i = 0; i < 23400; ++i) {
            const vec2 p{litter.uniform(-32, 46), litter.uniform(-129, -83)};
            const float h = strandHeight(p);
            if (h < -0.084f || h > 0.257f) continue;
            const float line = 0.098f + 0.103f * (valueNoise(p * 0.58f) - 0.5f);
            if (std::abs(h - line) > litter.uniform(0.019f, 0.111f) || valueNoise(p * 1.13f) < 0.36f) continue;
            const vec2 grad{strandHeight(p + vec2(0.27f, 0)) - h, strandHeight(p + vec2(0, 0.27f)) - h};
            const float a = std::atan2(grad.x, grad.y);
            const vec2 along{std::cos(a), -std::sin(a)};
            const int count = 2 + int(litter.next() % 9);
            for (int j = 0; j < count; ++j) {
                const vec2 q = p + along * litter.uniform(-0.39f, 0.39f) +
                               vec2(litter.uniform(-0.069f, 0.069f), litter.uniform(-0.069f, 0.069f));
                const float r = litter.uniform(0.008f, 0.027f);
                const vec3 hue = glm::mix(vec3(0.041f, 0.036f, 0.019f), vec3(0.27f, 0.205f, 0.046f), litter.uniform());
                append(wash, chips[litter.next() % chips.size()],
                       placed({q.x, strandHeight(q) + 0.004f, q.y}, {r * litter.uniform(1.13f, 4.7f), 0.007f, r},
                              a + litter.uniform(-1.26f, 1.26f)),
                       hue);
            }
        }
        // Broken, sun-bleached palm fronds. Each leaf strip curls above
        // the sand between its central rib and the frayed tip.
        Random fallen{16428};
        for (int k = 0; k < 1100; ++k) {
            const vec2 p{fallen.uniform(-15, 36), fallen.uniform(-122, -91)};
            const float h = seaFloor(p);
            if (h < .39f || h > 1.17f || valueNoise(p * .34f) < .49f) continue;
            const auto gradient = vec2(seaFloor(p + vec2(.3f, 0)) - h, seaFloor(p + vec2(0, .3f)) - h);
            const vec2 axis =
                glm::normalize(vec2(gradient.y, -gradient.x) + vec2(.0001f)) * fallen.uniform(.46f, 1.17f);
            const vec2 side(-axis.y, axis.x);
            const auto rest = [&](vec2 q, float lift) { return vec3(q.x, seaFloor(q) + lift, q.y); };
            const auto leafHue = glm::mix(vec3(.09f, .048f, .015f), vec3(.44f, .284f, .096f), fallen.uniform());
            for (int j = 0; j < 34; ++j) {
                float t = j / 34.f;
                const vec2 rib = p + axis * t + side * (.06f * std::sin(3.14f * t));
                const vec2 spread =
                    side * ((j % 2 ? 1.f : -1.f) * fallen.uniform(.12f, .32f) * std::sin(2.7f * t + .3f)) +
                    axis * fallen.uniform(.11f, .27f);
                vec3 hue = leafHue * fallen.uniform(.6f, 1.3f);
                for (int l = 0; l <= 4; ++l) {
                    const float u = l * .25f;
                    auto edge = std::uint32_t(wash.vertices.size());
                    for (float sign : {-1.f, 1.f}) {
                        vec2 q = rib + spread * u + axis * (sign * .015f * (1.f - .8f * u));
                        wash.vertices.push_back(
                            {rest(q, .007f + .041f * std::sin(3.14f * u)), {0, 1, 0}, {}, glm::vec4(hue, 1)});
                    }
                    if (l) island::join(wash, edge - 2, 2);
                }
            }
        }
        const auto debris = addMesh(scene, wash);
        if (!debris) return Error{debris.error()};
        scene.addInstance(
            {.mesh = *debris,
             .material = scene.addMaterial({.roughness = 0.93f, .doubleSided = true, .name = "shell grit"})});
        // Bleached limbs settle almost parallel to the high-water mark.
        // Sample along each limb so its forks rest on uneven sand.
        island::Plant drift;
        for (int i = 0; i < 1500; ++i) {
            const vec2 p{dune.uniform(-32, 46), dune.uniform(-129, -83)};
            const float h = strandHeight(p);
            if (h < 0.31f || h > 0.52f || valueNoise(p / 6.f) < 0.56f) continue;
            const auto v = vec2(strandHeight(p + vec2(0, 0.9f)) - h, h - strandHeight(p + vec2(0.9f, 0)));
            if (glm::dot(v, v) < 0.0004f) continue;
            const auto axis = glm::normalize(v) * dune.uniform(0.34f, 1.26f);
            const auto side = vec2(-axis.y, axis.x);
            const auto sand = [&](vec2 q, float y) { return vec3(q.x, strandHeight(q) + y, q.y); };
            const vec3 hue = vec3(0.29f, 0.21f, 0.125f) * dune.uniform(0.31f, 1.18f);
            const float k = shells.uniform(0.39f, 0.84f);
            auto prev = sand(p - axis, 0.004f);
            for (int j = 1; j <= 7; ++j) {
                const float f = j / 7.f;
                const auto point =
                    sand(p + axis * (2 * f - 1) + side * (0.1f * std::sin(f * 6.f) + shells.uniform(-0.027f, 0.027f)),
                         0.006f + 0.026f * std::sin(3.14f * f));
                const float r = k * (0.055f - 0.048f * f);
                drift.branch(prev, point, r + 0.007f * k, r, hue * shells.uniform(0.63f, 1.08f), 6);
                if (j == 3 || j == 5) {
                    const auto tip = sand(p + axis * (2 * f - 0.81f) + side * shells.uniform(0.16f, 0.37f),
                                          shells.uniform(0.02f, 0.084f));
                    drift.branch(point, tip, r * 0.7f, 0.003f, hue, 4);
                }
                prev = point;
            }
        }
        if (!drift.stem.indices.empty()) {
            const auto snags = addMesh(scene, drift.stem);
            if (!snags) return Error{snags.error()};
            scene.addInstance(
                {.mesh = *snags, .material = scene.addMaterial({.roughness = 0.93f, .name = "driftwood"})});
        }

        return {};
    }
    Result<void> plantCay(Scene& scene, SurfaceId plants) {
        using glm::vec3;
        const TextureId shelter{};
        Random rng{0x4ab35u}, eastRng{9471u};
        const auto feather = island::feather(scene), spray = island::spray(scene);
        if (!feather) return Error{feather.error()};
        if (!spray) return Error{spray.error()};
        const auto scan = [&](const char* path) {
            m_maps.push_back(m_scans->loadTexture(path));
            return m_maps.back()->texture();
        };
        const auto pinna = scan("materials/pinna_color.ktx2"), vein = scan("materials/pinna_normal.ktx2");
        const auto leaf = scan("materials/foliage_color.ktx2"), fold = scan("materials/foliage_normal.ktx2");
        const auto canopy = [&](TextureId mask, bool broadleaf) {
            return scene.addMaterial({.surface = plants,
                                      .roughness = 0.76f,
                                      .alphaCutoff = broadleaf ? 0.345f : 0.49f,
                                      .doubleSided = true,
                                      .textures = {mask, broadleaf ? leaf : pinna, broadleaf ? fold : vein, shelter},
                                      .params = {glm::vec4(broadleaf ? 0.48f : 0.61f, broadleaf ? 1.f : 0.f, 0, 1)},
                                      .name = "island foliage"});
        };
        const auto fronds = canopy(*feather, false), leaves = canopy(*spray, true);
        const auto shoots = scene.addMaterial({.surface = plants,
                                               .roughness = 0.66f,
                                               .doubleSided = true,
                                               .textures = {TextureId{}, leaf, fold, shelter},
                                               .params = {glm::vec4(0.48f, 2.f, 0, 1)},
                                               .name = "individual hardwood leaves"});
        const auto grain = island::hardwoodBark(scene);
        if (!grain) return Error{grain.error()};
        const auto timber = scene.addMaterial({.surface = plants,
                                               .roughness = 0.91f,
                                               .doubleSided = true,
                                               .textures = {(*grain)[0], TextureId{}, (*grain)[1], shelter},
                                               .params = {glm::vec4(0, 0, 1, 1)},
                                               .name = "furrowed bark"});
        const auto stipe =
            scene.addMaterial({.surface = plants,
                               .roughness = 0.93f,
                               .doubleSided = true,
                               .textures = {scan("materials/bark_color.ktx2"), scan("materials/bark_mr.ktx2"),
                                            scan("materials/bark_normal.ktx2"), shelter},
                               .params = {glm::vec4(0, 0, 2, 1)},
                               .name = "palm bark"});
        const auto pinnae = scene.addMaterial({.surface = plants,
                                               .roughness = 0.68f,
                                               .doubleSided = true,
                                               .textures = {TextureId{}, pinna, vein, shelter},
                                               .params = {glm::vec4(0.55f, -2, 0, 1)},
                                               .name = "palm leaflets"});
        const auto fans = scene.addMaterial({.surface = plants,
                                             .roughness = 0.76f,
                                             .doubleSided = true,
                                             .textures = {TextureId{}, pinna, vein, shelter},
                                             .params = {glm::vec4(0.44f, -1, 0, 1)},
                                             .name = "fan palm"});
        struct Species {
            MeshId stem, crown;
        };
        const auto uploadPlant = [&](const island::Plant& plant) -> Result<Species> {
            auto trunk = plant.stem.desc(), leavesDesc = plant.leaves.desc();
            trunk.computeDeformation = leavesDesc.computeDeformation = true;
            auto stem = scene.addMesh(trunk), crown = scene.addMesh(leavesDesc);
            if (!stem) return Error{stem.error()};
            if (!crown) return Error{crown.error()};
            return Species{*stem, *crown};
        };
        struct TreeMeshes {
            Species full, reduced, middle;
        };
        const auto grow = [&](Random& seed, bool palm, bool fan, int form, bool fine = false) -> Result<TreeMeshes> {
            using Detail = island::palm::BladeDetail;
            const auto build = [&](Random& stream, bool distant, Detail detail = Detail::Full) -> Result<Species> {
                island::Plant plant;
                plant.distant = distant;
                plant.detail = detail;
                if (fan)
                    plant.fanPalm(stream, form);
                else if (palm)
                    plant.palm(stream, form);
                else
                    island::hardwood(plant, stream, form, fine);
                return uploadPlant(plant);
            };
            auto copy = seed, midSeed = seed, shadeSeed = seed;
            auto full = build(seed, false);
            if (!full) return Error{full.error()};
            auto reduced = build(copy, true);
            if (!reduced) return Error{reduced.error()};

            auto middle = build(midSeed, false, Detail::Middle);
            if (!middle) return Error{middle.error()};
            // Coarse cascades need gaps between the leaves even without the far alpha mask.
            auto proxy = reduced->crown;
            if (!fan) {
                island::Plant shade;
                shade.detail = Detail::Shadow;
                if (palm)
                    shade.palm(shadeSeed, form);
                else
                    island::hardwood(shade, shadeSeed, form, fine);
                auto id = scene.addMesh(shade.leaves.desc());
                if (!id) return Error{id.error()};
                proxy = *id;
            }
            scene.setShadowMesh(middle->stem, reduced->stem, 0.028f);
            scene.setShadowMesh(middle->crown, proxy, 0.028f);
            if (m_mobileTrees) {
                scene.setShadowMesh(full->stem, reduced->stem, 0.028f);
                scene.setShadowMesh(full->crown, proxy, 0.028f);
            } else if (!palm) {
                scene.setShadowMesh(full->stem, reduced->stem, 0.075f);
                scene.setShadowMesh(full->crown, reduced->crown, 0.095f);
            }
            return TreeMeshes{*full, *reduced, *middle};
        };
        // Reuse all three mesh levels across the channel. The second scatter has its
        // own random stream so it cannot change the first cay's planting.
        std::array<TreeMeshes, 65> nursery{};
        std::vector<glm::vec2> roots;
        Random seed{18145};
        m_palms = m_fanPalms = 0;
        for (int i = 0; i < 65 + 146; ++i) {
            const bool east = i >= 65;
            const int typeIndex = i % 65;
            const bool palm = typeIndex < 16, fan = typeIndex >= 11 && palm;
            auto& stream = east ? eastRng : rng;
            const float a = stream.uniform(-3.14f, 3.14f);
            glm::vec2 at;
            for (int trial = 0; trial < 64; ++trial) {
                at = east ? kEast + glm::vec2(stream.uniform(-18.f, 23.f), stream.uniform(-53.f, 57.f))
                          : kCay + glm::vec2(stream.uniform(-18.f, 36.f), stream.uniform(-11.f, 22.f));
                const float altitude = seaFloor(at);
                if (altitude > (palm ? .83f : 1.55f) && glm::distance(at, kCay + kLight) > 7.8f &&
                    std::ranges::none_of(roots, [&](auto r) { return glm::distance(at, r) < (palm ? 3.f : 1.8f); }))
                    break;
            }
            if (seaFloor(at) < .8f || glm::distance(at, kCay + kLight) < 7.8f) continue;
            roots.push_back(at);
            auto& type = nursery[typeIndex];
            if (!type.full.crown) {
                auto grown = grow(seed, palm, fan, typeIndex % 6, !palm);
                if (!grown) return Error{grown.error()};
                type = *grown;
            }
            float size = palm ? stream.uniform(0.57f, 1.05f) : stream.uniform(0.29f, 0.88f);
            if (east) size *= palm ? 1.12f : 1.28f;
            const auto model = placed({at.x, seaFloor(at) - 0.08f, at.y}, vec3(size), a);
            float growth = stream.uniform();
            glm::vec4 sway(size * (fan    ? 10.f
                                   : palm ? 13.f
                                          : 9.f),
                           palm ? 8.f : 6.f, palm ? 0.f : 0.052f * size, (palm ? -0.75f : -2.f) - growth);
            vec3 leafTint = vec3(stream.uniform(0.8f, 1.17f), 1, 0.88f);
            if (fan) ++m_fanPalms;
            const auto placeTree = [&](Species mesh, bool full, bool mid = false) {
                auto load = sway;
                if (!palm && !full && !mid) load.z = 0.f;
                const auto trunk = scene.addInstance({.mesh = mesh.stem,
                                                      .material = !palm ? timber : stipe,
                                                      .transform = model,
                                                      .custom = load,
                                                      .visible = full});
                const auto head = scene.addInstance({.mesh = mesh.crown,
                                                     .material = fan           ? fans
                                                                 : palm        ? (full || mid ? pinnae : fronds)
                                                                 : full || mid ? shoots
                                                                               : leaves,
                                                     .transform = model,
                                                     .color = glm::vec4(leafTint, 1),
                                                     .custom = load,
                                                     .visible = full});
                return TreeParts{trunk, head};
            };
            const auto full = placeTree(type.full, true);
            const auto reduced = placeTree(type.reduced, false);
            const vec3 crown = vec3(model[3]) + vec3(0, sway.x, 0);
            m_trees.push_back({full, reduced, crown,
                               std::max(0.25f, glm::length(vec3(model[1]))) * (0.91f + 0.18f * growth) *
                                   (palm && !fan ? 0.40f : 1.f)});
            m_trees.back().middle = placeTree(type.middle, false, true);
            m_trees.back().reach = palm && !fan ? 1.85f : 1.24f;
            if (palm) {
                m_palmWind.push_back({m_trees.size() - 1, crown, leafTint, sway});
                ++m_palms;
            }
        }
        const auto thinLeaves = scene.addMaterial({.surface = plants,
                                                   .roughness = 0.71f,
                                                   .doubleSided = true,
                                                   .textures = {TextureId{}, TextureId{}, TextureId{}, shelter},
                                                   .params = {glm::vec4(0.52f, 0, 0, 1)},
                                                   .name = "sea oats"});
        // Salt-tolerant shrubs behind the windward dune and at the edge
        // of the headland. Mix live blades and dry seed heads in gaps.
        for (int variant = 0; variant < 6; ++variant) {
            island::Plant scrub;
            MeshData sparse;
            scrub.brush(rng, variant % 3, sparse);
            const auto body = addMesh(scene, scrub.stem), close = addMesh(scene, scrub.leaves),
                       farLeaves = addMesh(scene, sparse);
            if (!body) return Error{body.error()};
            if (!close) return Error{close.error()};
            if (!farLeaves) return Error{farLeaves.error()};
            for (int j = 0; j < 175 + 216; ++j) {
                auto& stream = j < 175 ? rng : eastRng;
                const auto p = j >= 175 ? kEast + glm::vec2(stream.uniform(-18, 20), stream.uniform(-53, 57))
                                        : kCay + glm::vec2(stream.uniform(-31.f, 33.f), stream.uniform(-13.f, 20.f));
                const float h = seaFloor(p);
                if (h < 1.01f || h > 5.34f || coverAt(p, h) < -.21f || valueNoise(p * .21f) < .41f ||
                    glm::distance(p, kCay + kLight) < 4.4f)
                    continue;
                const float size = stream.uniform(.39f, 1.31f) * glm::smoothstep(.46f, 1.66f, h);
                const auto t =
                    placed({p.x, h - .07f * size, p.y}, vec3(size * 1.14f, size, size), stream.uniform(0, 6.28f));
                const glm::vec4 sway(1.38f * size, 4, .012f * size, 0);
                const auto wood =
                    scene.addInstance({.mesh = *body, .material = timber, .transform = t, .custom = sway});
                const auto crown = [&](MeshId id, bool visible) {
                    return scene.addInstance(
                        {.mesh = id, .material = shoots, .transform = t, .custom = sway, .visible = visible});
                };
                m_trees.push_back({{wood, crown(*close, true)},
                                   {{}, crown(*farLeaves, false)},
                                   vec3(p.x, h + .58f * size, p.y),
                                   size * .23f});
            }
        }
        // Tall sea oats grow in colonies, leaving gaps on the bare crests.
        for (int variant = 0; variant < 5; ++variant) {
            island::Plant oats;
            oats.tuft(rng, .12f + .17f * variant);
            const auto tuft = addMesh(scene, oats.leaves);
            if (!tuft) return Error{tuft.error()};
            for (int j = 0; j < 124 + 132; ++j) {
                auto& stream = j < 124 ? rng : eastRng;
                const auto clump = j >= 124
                                       ? kEast + glm::vec2(stream.uniform(-18, 20), stream.uniform(-53, 57))
                                       : kCay + glm::vec2(stream.uniform(-34.f, 37.f), stream.uniform(-16.f, 24.f));
                for (int i = 0; i < 8; ++i) {
                    const auto p = clump + glm::vec2(stream.uniform(-1.3f, 1.3f), stream.uniform(-.85f, .85f));
                    const float h = seaFloor(p);
                    if (h < .59f || h > 4.5f || coverAt(p, h) < -.38f || valueNoise(p * .57f) < .36f) continue;
                    const float size = stream.uniform(.31f, .86f) * glm::smoothstep(.12f, 1.31f, h);
                    scene.addInstance(
                        {.mesh = *tuft,
                         .material = thinLeaves,
                         .transform = placed({p.x, h - .021f, p.y}, vec3(size), stream.uniform(-3.14f, 3.14f)),
                         .custom = glm::vec4(size, 4, .008f, 0)});
                }
            }
        }
        // Root the low grass blade by blade on the actual terrain triangles.
        // Small spatial batches keep the off-camera slopes out of the draw.
        for (bool east : {false, true}) {
            auto& stream = east ? eastRng : rng;
            for (int z = east ? -6 : -2; z < (east ? 6 : 3); ++z)
                for (int x = east ? -2 : -4; x < (east ? 3 : 4); ++x) {
                    MeshData field;
                    for (int j = 0; j < (east ? 2500 : 4300); ++j) {
                        const auto p = (east ? kEast : kCay) +
                                       glm::vec2(10 * x + stream.uniform(0, 10), 10 * z + stream.uniform(0, 10));
                        const float h = seaFloor(p);
                        if (h < .62f || h > 5.24f || glm::distance(p, kCay + kLight) < 3.15f) continue;
                        const float c = coverAt(p, h);
                        const float patch = valueNoise(p * 1.84f);
                        // Thin the understorey away from the sand. Spend the extra
                        // vertices on arching blades silhouetted against the beach.
                        const float fringe = 1.f - glm::smoothstep(.21f, 1.34f, c);
                        if (stream.uniform() >
                            glm::smoothstep(-.4f, .12f, c) * (.15f + 1.27f * patch) * (.26f + .74f * fringe))
                            continue;
                        const float size = stream.uniform(.058f, .23f) * (.58f + patch);
                        const float dry = glm::clamp(.65f - .27f * c + .52f * (valueNoise(p * .48f) - .5f), .05f, .95f);
                        const vec3 tone = glm::mix(vec3(.12f, .205f, .042f), vec3(.46f, .352f, .122f), dry);
                        for (int k = 0; k < 6; ++k) {
                            const vec3 d = island::radial(k * 2.4f + stream.uniform(-.56f, .56f));
                            const vec3 side = glm::cross(d, island::up);
                            const float width = stream.uniform(.0026f, .0062f);
                            const auto q = p + glm::vec2(d.x, d.z) * stream.uniform(.002f, .041f);
                            const auto root = vec3(q.x, seaFloor(q) - .009f, q.y);
                            const float len = size * stream.uniform(.59f, 1.32f);
                            const float arch = stream.uniform(.22f, 1.43f);
                            const int steps = len > .125f ? 4 : 2;
                            // Integrate a tangent that turns down towards the tip.
                            auto v = root;
                            for (int l = 0; l <= steps; ++l) {
                                const float t = float(l) / steps;
                                const float theta = .16f + arch * (t - .5f / steps) * 1.44f;
                                if (l)
                                    v += len / steps *
                                         (island::up * std::cos(theta) + d * std::sin(theta) +
                                          vec3(.18f * t, 0, .06f * t));
                                const auto n = glm::normalize(island::up * (1.17f + t) - d);
                                const auto hue = glm::vec4(tone * (.51f + .91f * t), 1);
                                const auto a = std::uint32_t(field.vertices.size());
                                if (l == steps) {
                                    field.vertices.push_back({v, n, {t, root.y}, hue});
                                    field.indices.insert(field.indices.end(), {a - 2, a - 1, a});
                                } else {
                                    const auto halfWidth = (side + .39f * t * d) * width * (1.f - t * t);
                                    for (float sign : {-1.f, 1.f})
                                        field.vertices.push_back({v + sign * halfWidth, n, {t, root.y}, hue});
                                    if (l) island::join(field, a - 2, 2);
                                }
                            }
                        }
                    }
                    if (field.vertices.empty()) continue;
                    const auto mesh = addMesh(scene, field);
                    if (!mesh) return Error{mesh.error()};
                    scene.addInstance({.mesh = *mesh, .material = thinLeaves, .custom = {.27f, 3.6f, .004f, 2}});
                }
        }
        return {};
    }
    void setCruiser(bool on) { selectBoat(on ? Vessel::Cruiser : Vessel::Bowrider); }
    void selectBoat(Vessel next) {
        if (next == m_model) return;
        const bool on = next == Vessel::Cruiser;
        const bool atHelm = m_helm;
        const bool wasFollowing = m_follow;
        // Switching models while running changes the displacement and the inertia.
        const auto old = m_boat;
        const bool running = m_sail;
        const auto throttle = m_throttle, rudder = m_rudder;
        JPH::Vec3 velocity = JPH::Vec3::sZero(), spin = JPH::Vec3::sZero();
        JPH::Quat rotation = JPH::Quat::sIdentity();
        if (running) {
            rotation = m_world->bodies().GetRotation(m_hull);
            velocity = m_world->bodies().GetLinearVelocity(m_hull);
            spin = m_world->bodies().GetAngularVelocity(m_hull);
            setSail(false);
        }
        const bool docked = !running && m_boat.position == mooring();

        m_yachtRide = {};
        m_model = next;
        m_cruiser = on;
        (void)m_scene->setParticles(m_froth, frothDesc());
        m_boat = old;
        m_boat.halfLength = on ? 4.5f : kBoatLength * 0.36f;
        m_boat.halfWidth = on ? 1.34f : kBoatBeam * 0.6f;

        if (isYacht()) {
            m_boat.halfLength = 15.8f;
            m_boat.halfWidth = 3.04f;
        }
        if (docked) m_boat.position = mooring();
        if (running) {
            setSail(true);
            if (isYacht()) {
                // Keep way and heading, without importing a launch's pitch or heave.
                velocity.SetY(0);
                spin = JPH::Vec3(0, spin.GetY(), 0);
            } else
                m_world->bodies().SetRotation(m_hull, rotation, JPH::EActivation::Activate);
            m_world->bodies().SetLinearAndAngularVelocity(m_hull, velocity, spin);
            readHull(1.0f);
            m_throttle = throttle;
            m_rudder = rudder;
        }
        for (auto sheet : m_breakers)
            if (sheet) m_scene->setVisible(sheet, false);
        m_activeBreakers = 0;
        for (auto fan : m_fans) {
            m_scene->restartParticles(fan.drops);
            m_scene->restartParticles(fan.veil);
        }
        resetPropWash();
        m_scene->setVisible(m_boat.instance, next == Vessel::Bowrider);
        for (auto id : m_boat.fittings)
            if (id) m_scene->setVisible(id, next == Vessel::Bowrider);
        for (auto id : m_bowParts) m_scene->setVisible(id, next == Vessel::Bowrider);
        for (auto part : m_cruiserParts) m_scene->setVisible(part, on);
        for (auto fan : m_fans) {
            m_scene->setParticlesVisible(fan.drops, on);
            m_scene->setParticlesVisible(fan.veil, on);
        }

        for (auto id : {m_spray, m_froth, m_bubbles}) m_scene->setParticlesVisible(id, false);
        for (auto wake : {m_wake, m_cruiserWake, m_yachtWake}) m_scene->setWake(wake, {}, {0, -1}, 0);
        m_helm = atHelm;
        m_follow = wasFollowing;
        if (m_helm)
            chaseView();
        else if (m_follow)
            sternView();
        else if (m_view == View::Boat)
            setView(m_view);
        setLamps(m_lampsOn);
        m_trailTime = -1;
    }

    void launch(glm::vec2 at, float yaw) {
        m_boat.position = at;
        m_boat.yaw = glm::radians(yaw);
        m_surface.evaluate(m_waves, sectionTime);
        place(m_boat, isYacht() ? &m_yachtRide : nullptr);
        setSail(true);
        m_throttle = 1;
        m_follow = true;
    }

    void sternView() {
        m_follow = true;
        camera.distance = isYacht() ? 49.f : m_cruiser ? 12.25f : 7.0f;
        camera.pitch = glm::radians(7.f);
        camera.yaw = m_boat.yaw - glm::radians(16.f);
    }

    void chaseView() {
        m_follow = true;
        camera.distance = isYacht() ? 50.f : 14.8f;
        camera.pitch = glm::radians(14.f);
        camera.fovY = glm::radians(43.f);
        camera.yaw = m_boat.yaw;
        camera.target = {m_boat.position.x, m_desc.level + m_boat.height + (isYacht() ? 5.f : 1.58f),
                         m_boat.position.y};
        m_lastView = camera;
        m_freeLook = m_runView = m_turnView = 0;
        cameraCut = true;
    }

    void followCruiser(float dt, float heading) {
        const auto blend = [dt](float rate) { return 1.f - std::exp(-dt * rate); };
        const auto wrap = [](float angle) { return std::remainder(angle, 6.283185307f); };
        // Orbit input is applied before the section update. Hold a manual
        // view at rest and ease behind the boat again only under way.
        const bool moved = camera.yaw != m_lastView.yaw || camera.pitch != m_lastView.pitch;
        if (moved)
            m_freeLook = 1.6f;
        else if (std::abs(m_boatSpeed) > 0.8f)
            m_freeLook = std::max(0.f, m_freeLook - dt);
        const float turn = wrap(m_boat.yaw - heading);
        m_turnView = glm::mix(m_turnView, glm::clamp(turn / std::max(dt, 0.001f), -0.5f, 0.5f), blend(5));
        const float run = glm::smoothstep(0.5f, 11.f, m_boatSpeed);
        const float before = m_runView;
        m_runView = glm::mix(m_runView, run, blend(2.4f));
        camera.distance =
            glm::clamp(camera.distance + 1.6f * (m_runView - before), camera.minDistance, camera.maxDistance);
        camera.fovY = glm::radians(43.f + 8.f * m_runView);
        if (m_freeLook <= 0) {
            const float delta = wrap(m_boat.yaw - camera.yaw);
            camera.yaw = wrap(camera.yaw + delta * blend(std::abs(delta) > 0.45f ? 1.8f : 3.6f));
            camera.pitch = glm::mix(camera.pitch, glm::radians(14.f - 5.f * m_runView), blend(2.4f));
        }
        const float aim = m_boat.yaw + m_turnView * 0.7f;
        const glm::vec2 look = m_boat.position - 1.6f * m_runView * glm::vec2(std::sin(aim), std::cos(aim));
        camera.target = {
            look.x, glm::mix(camera.target.y, m_desc.level + (isYacht() ? 5.f : 1.58f) + m_boat.height, blend(3.2f)),
            look.y};
        m_lastView = camera;
    }

    void releaseHelm() {
        m_menu.open = false;
        m_helm = false;
        m_throttle = m_rudder = 0.f;
    }

    void nightCruise(bool drive) {

        setSail(false);
        setView(View::Yacht);
        selectSky(skyIndex("moonlight"));
        if (drive) launch({44, -371}, -99.f);
        cameraCut = true;
    }

    void takeHelm(int cruise) {

        m_cruiseIndex = cruise;
        if (cruise == 3)
            nightCruise(true);
        else if (cruise == 2)
            storm(true);
        else
            dayCruise(cruise == 1, true);
        m_helm = true;
        m_throttle = m_rudder = 0.f;
        chaseView();
    }

    void dayCruise(bool morning = false, bool atHelm = false) {
        setSail(false);
        m_minute = -1;
        m_freeze = m_night = false;
        m_clouds = true;
        m_elevation = morning ? 5.5f : 31.f;
        m_azimuth = morning ? 96.f : 64.f;
        m_windFrom = 290;
        m_swellFrom = 23;
        m_sea = morning ? 0 : 1;
        const auto& sea = kSeas[std::size_t(m_sea)];
        m_wind = sea.wind;
        m_swell = sea.swell;
        m_swellPeriod = sea.swellPeriod;
        m_choppiness = 1.0f;
        m_alignment = 0.47f;
        m_foam = 0.98f;
        m_caps = 0.62f;
        m_murk = 1.38f;
        m_fetch = 150000;
        m_look = 3;
        if (settings.water == Water::Off) settings.water = Water::Medium;
        applySea();
        setSky(skyIndex(morning ? "mist" : "trades"));
        setView(View::Lagoon);
        camera.distance = morning ? 25.f : 26.f;
        camera.pitch = glm::radians(morning ? 4.f : 12.f);
        camera.yaw = glm::radians(morning ? -112.f : -148.f);
        if (morning) camera.fovY = glm::radians(40.f);

        if (atHelm)
            launch({-119, -184}, -107);
        else
            launch({-165, -245}, -90);
        if (morning) m_throttle = 0.44f;
        setLamps(morning);
    }

    // Two starting points in the same sea. Leave all the regular controls live.
    void storm(bool boat) {
        setSail(false);
        m_freeze = false;
        m_windFrom = 324.0f;
        m_swellFrom = 10.0f;
        m_wind = 19.0f;
        m_swell = 2.5f;
        m_swellPeriod = 7.0f;
        m_choppiness = 1.15f;
        m_alignment = 0.62f;
        m_foam = 1.25f;
        m_caps = 0.51f;
        m_fetch = 32000.0f;
        m_murk = 1.0f;
        m_sea = -1;
        m_look = 4;
        if (settings.water == Water::Off) settings.water = Water::Medium;
        applySea();
        selectSky(skyIndex("tempest"));
        setView(View::OpenSea);
        camera.distance = boat ? 22.0f : 20.0f;
        camera.pitch = glm::radians(boat ? 4.0f : -5.0f);
        camera.yaw = glm::radians(34.0f);
        camera.target.y = 4.0f;
        if (boat) launch({camera.target.x, camera.target.z}, 0);
        setLamps(true);
    }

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
        else if (name == "whitecaps")
            m_caps = std::max(number, 0.0f);
        else if (name == "foam")
            m_foam = std::max(number, 0.0f);
        else
            return false;
        return true;
    }

    void setSea(int preset) {
        m_fetch = water::SeaState{}.fetch;
        m_sea = preset;
        const SeaPreset& p = kSeas[std::size_t(preset)];
        m_wind = p.wind;
        m_swell = p.swell;
        m_swellPeriod = p.swellPeriod;
        applySea();
    }

    // The weather over the sea. The wind stays the sea's (applySea); the weather is then as if it had always been
    // this one, so the island is wet or white at once.
    void selectSky(int preset) {
        // Set the clock once, keeping the camera, boat and wave field intact. A player
        // can then scrub time or change the light without the preset fighting back.
        setSky(preset);
        if (!goldenHour() && !tempest() && m_sky != skyIndex("moonlight")) return;
        m_clouds = true;
        if (tempest()) {
            m_minute = -1;
            m_night = true;
            m_elevation = 16.f;
            m_azimuth = 350.f;
            setLamps(true);
        } else {
            setTimeOfDay(m_sky == skyIndex("sunrise") ? 6 * 60 + 15 : m_sky == skyIndex("sunset") ? 17 * 60 + 50 : 0);
        }
        cameraCut = true;
    }

    void setSky(int preset) {
        m_sky = preset;
        m_scene->setParticlesVisible(m_mist, tempest());
        m_sample = 0;
        m_probeBudget = 0;
        m_scene->restartParticles(m_mist);
        const SkyPreset& p = kSkies[std::size_t(preset)];
        wx::Settings w = m_weather.settings();
        w.cloudBase = p.cloudBase;
        w.cloudTop = p.cloudTop;
        w.coverage = p.coverage;
        w.type = p.type;
        w.typeVariation = p.typeVariation;
        w.precipitation = p.precipitation;
        w.cirrus = p.cirrus;
        w.temperature = p.temperature;
        w.wind.gusts = p.gusts;
        w.lightning = p.lightning > 0.0f ? p.lightning : wx::Settings{}.lightning;
        setMarineWind(w);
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

    // The sea specifies the ten-metre wind, the weather the wind at cloud base. Recalibrate on changes
    // of either height or sea state so the same air drives foliage, spray and the wave spectrum.
    void setMarineWind(wx::Settings w) {
        w.wind.direction = m_desc.sea.windDirection;
        w.wind.speed = m_desc.sea.windSpeed / quench::shader::quenchWindProfile(10.f, w.cloudBase);
        m_weather.setSettings(w);
        for (auto& grove : m_groves) grove.next = -1;
    }

    float coastalGrade() const {
        if (m_night || tempest() || m_sky == skyIndex("mist")) return 0.f;
        const auto id = kLooks[std::size_t(m_look)].id;
        if (id != "reef" && id != "strait" && !coastalView() && !m_cruiser) return 0.f;
        return m_grade * glm::smoothstep(3.f, 19.f, m_elevation);
    }

    void applyWaterColour(water::WaterDesc& desc) const {
        const auto& look = kLooks[std::size_t(m_look)];
        // Keep the colour of the volume consistent with the hull bounce.
        // Leave the dedicated clear, silty and underwater looks alone.
        const float amount = coastalGrade() * (look.id == "reef" ? 0.85f : (look.id == "strait" ? 0.69f : 0.f));
        desc.look.absorption = glm::mix(look.absorption, glm::vec3(0.245f, 0.093f, 0.104f), amount) * m_murk;
        desc.look.scattering = glm::mix(look.scattering, glm::vec3(0.025f, 0.055f, 0.043f), amount) * m_murk;
    }

    // A cut in time or a new wave spectrum is not a water velocity.
    void resetWaveMotion() {
        m_launchLevel.reset();
        for (auto& a : m_fleet) a.ride = {};
        m_yachtRide = {};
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
        desc.sea.fetch = m_fetch;
        applyWaterColour(desc);
        desc.look.foam = m_foam;
        desc.look.whitecaps = m_caps;
        const bool waves = !m_made || !(desc.sea == m_desc.sea);
        m_desc = desc;
        if (m_scene) m_scene->setWater(desc);
        if (waves) {
            resetWaveMotion();
            // The long waves, for what floats.
            m_waves = water::Waves(desc.sea, {.cascades = 2, .resolution = 64});
            m_made = true;
            setMarineWind(m_weather.settings());
        }
    }

    // By day the sun. At night the scene's sun is the moon, where the sun's sliders point (not lower than 8 degrees),
    // over the palette of a sun far under the horizon.
    Daylight palette(bool night, glm::vec3 towardSun) const {
        Daylight day = daylightFor(night ? skyDirection(-18.0f, m_azimuth) : towardSun);
        Environment& e = day.environment;
        if (night) {
            // The moon uses the sun's light slot. The daytime air-mass model would
            // turn that light red at grazing angles, even with no sunset left.
            e.atmosphere = 0.f;
            e.moonDisc = true;
            e.starIntensity = tempest() ? 0.14f : 1.f;
            e.skyHorizon = {0.016f, 0.027f, 0.052f};
            e.fogColor = e.skyHorizon;
            day.sunColor = glm::vec3(0.075f, 0.095f, 0.14f);
            e.sunDisc = glm::vec3(1.5f, 1.65f, 1.9f);
            e.sunAngularRadius = glm::radians(0.8f);
            e.sunGlow = glm::vec3(0.01f, 0.013f, 0.02f);
        }
        e.fogDensity = 0.00009f;
        e.fogFalloff = 0.0015f;
        e.fogMaxAmount = 0.75f;
        e.fogSunScatter = 0.5f;
        if (kLooks[std::size_t(m_look)].id == "strait" && !night) {
            e.skyHorizon = {0.45f, 0.68f, 0.95f};
            e.skyZenith = {0.041f, 0.165f, 0.334f};
            e.atmosphere = 0.085f;
            e.fogColor = e.skyHorizon;
            e.fogDensity = 0.00087f;
            e.skyAmbient = {0.29f, 0.33f, 0.35f};
            e.whiteBalance = {1.03f, 0.97f};
            e.exposure = 0.86f;
        }
        if ((coastalView() || m_sky == skyIndex("moonlight")) && night && !tempest()) {
            e.skyHorizon = {0.037f, 0.071f, 0.137f};
            e.skyZenith = {0.006f, 0.016f, 0.049f};
            e.fogColor = {0.055f, 0.085f, 0.141f};
            e.fogDensity = 0.0026f;
            e.skyAmbient = {0.067f, 0.104f, 0.181f};
            e.groundAmbient = {0.024f, 0.029f, 0.05f};
            e.exposure = 1.14f;
        }
        if ((coastalView() || goldenHour()) && !night) {
            e.skyHorizon = {0.37f, 0.58f, 0.97f};
            e.skyZenith = {0.053f, 0.138f, 0.29f};
            e.fogColor = {0.46f, 0.56f, 0.72f};
            e.atmosphere = 0.26f;
            e.fogDensity = 0.00167f;
            e.fogFalloff = 0.003f;
            e.skyAmbient = {0.263f, 0.318f, 0.39f};
            e.whiteBalance = {1.046f, 0.975f};
            const float noon = glm::smoothstep(21.f, 51.f, m_elevation);
            // The air over the channel stays blue between successive keys even at noon.
            // Use the same height layer on the water and the shoreline.
            e.fogColor = glm::mix(e.fogColor, glm::vec3(0.274f, 0.456f, 0.74f), noon);
            e.fogDensity *= 1.f - 0.32f * noon;
            e.fogMaxAmount += 0.12f * noon;
            e.fogSunScatter *= 1.f - 0.64f * noon;
            e.skyAmbient += noon * glm::vec3(0.042f, 0.085f, 0.144f);
            // Warm bounced light under the canopy and cooler open shadows.
            e.groundAmbient = glm::mix(glm::vec3(0.147f, 0.109f, 0.081f), glm::vec3(0.215f, 0.183f, 0.146f), noon);
            day.sunColor *= glm::mix(glm::vec3(1.12f, 1.016f, 0.89f), glm::vec3(1.055f, 1.016f, 0.976f), noon);
            e.exposure = 0.94f + 0.19f * noon;
            // Warm haze near the horizon while the upper sky still lights the shade blue.
            const float late = 1.f - glm::smoothstep(12.f, 38.f, m_elevation);
            e.skyHorizon = glm::mix(e.skyHorizon, glm::vec3(1.17f, 1.014f, 0.80f), late);
            e.skyZenith = glm::mix(e.skyZenith, glm::vec3(0.093f, 0.148f, 0.236f), late);
            e.fogColor = glm::mix(e.fogColor, glm::vec3(0.72f, 0.637f, 0.529f), late);
            e.atmosphere *= 1.f - 0.58f * late;
            e.skyAmbient *= 1.f - 0.26f * late;
            day.sunColor *= glm::mix(glm::vec3(1), glm::vec3(1.21f, 1.077f, 0.95f), late);
            const float dusk = 1.f - glm::smoothstep(-2.f, 8.f, m_elevation);
            e.skyHorizon = glm::mix(e.skyHorizon, glm::vec3(0.51f, 0.196f, 0.138f), dusk);
            e.skyZenith = glm::mix(e.skyZenith, glm::vec3(0.022f, 0.026f, 0.079f), dusk);
            e.skyAmbient = glm::mix(e.skyAmbient, glm::vec3(0.092f, 0.098f, 0.154f), dusk);
            e.groundAmbient = glm::mix(e.groundAmbient, glm::vec3(0.036f, 0.039f, 0.065f), dusk);
            e.fogColor = glm::mix(e.fogColor, glm::vec3(0.113f, 0.098f, 0.158f), dusk);
            e.fogDensity += 0.00072f * dusk;
            e.atmosphere *= 1.f - dusk;
        }
        if (m_sky == skyIndex("mist")) {
            // The layer thins above the treetops. Keep a cooler fill in the
            // shadows while the low sun colours the mist along its bearing.
            e.fogDensity = 0.013f;
            e.fogFalloff = 0.155f;
            e.fogMaxAmount = 1.f;
            e.fogSunScatter = 1.f;
            if (!night) {
                e.skyZenith = {0.079f, 0.15f, 0.27f};
                e.skyHorizon = {0.71f, 0.54f, 0.48f};
                e.atmosphere = 0.16f;
                e.fogColor = {0.29f, 0.356f, 0.43f};
                e.sunAngularRadius = glm::radians(0.72f);
                e.skyAmbient = {0.24f, 0.29f, 0.36f};
                e.exposure = 0.88f;
            }
        }
        if (goldenHour() && !night) {
            const bool dawn = m_sky == skyIndex("sunrise");
            const float light =
                glm::smoothstep(-6.f, 1.f, m_elevation) * (1.f - glm::smoothstep(6.f, 18.f, m_elevation));
            e.skyHorizon =
                glm::mix(e.skyHorizon, dawn ? glm::vec3(1.02f, 0.64f, 0.47f) : glm::vec3(1.18f, 0.43f, 0.18f), light);
            e.skyZenith = glm::mix(e.skyZenith,
                                   dawn ? glm::vec3(0.06f, 0.125f, 0.23f) : glm::vec3(0.054f, 0.061f, 0.166f), light);
            e.fogColor =
                glm::mix(e.fogColor, dawn ? glm::vec3(0.41f, 0.395f, 0.43f) : glm::vec3(0.36f, 0.18f, 0.16f), light);
            e.fogDensity += (dawn ? 0.0045f : 0.001f) * light;
            e.fogFalloff = glm::mix(e.fogFalloff, dawn ? 0.09f : 0.026f, light);
            e.fogSunScatter = glm::mix(e.fogSunScatter, 0.9f, light);
            e.sunAngularRadius = glm::mix(e.sunAngularRadius, glm::radians(0.58f), light);
        }
        if (m_sky == skyIndex("moonlight") && night) {
            day.sunColor = {0.25f, 0.355f, 0.54f};
            e.sunDisc = {1.8f, 2.f, 2.3f};
            e.sunGlow = {0.043f, 0.068f, 0.115f};
            e.fogDensity = 0.00165f;
            e.skyZenith = {0.004f, 0.009f, 0.028f};
            e.skyHorizon = {0.031f, 0.066f, 0.119f};
        }
        if (tempest() && night) {
            day.sunColor = {0.56f, 0.76f, 1.04f};
            e.atmosphere = 0.0f;
            e.skyZenith = {0.009f, 0.014f, 0.024f};
            e.skyHorizon = {0.054f, 0.08f, 0.137f};
            e.skyAmbient = {0.11f, 0.19f, 0.32f};
            e.groundAmbient = {0.023f, 0.03f, 0.047f};
            e.sunGlow = {0.13f, 0.19f, 0.28f};
            e.fogColor = e.skyHorizon;
            e.fogDensity = 0.008f;
            e.fogMaxAmount = 1.0f;
            e.fogSunScatter = 0.42f;
            e.exposure = 1.25f;
        }
        if (night) {
            // At a high viewpoint the last water pixels also see below the sky dome.
            e.skyGround = glm::mix(e.fogColor, e.groundAmbient, 0.5f);
        }
        const float grade = night ? 0.f : coastalGrade();
        if (grade > 0.f) {
            e.saturation = 1.f - 0.135f * grade;
            e.whiteBalance *= glm::mix(glm::vec2(1.f), glm::vec2(1.09f, 0.90f), grade);
            e.shadowGain = glm::mix(glm::vec3(1.f), glm::vec3(0.89f, 0.98f, 1.13f), grade);
            e.exposure *= 1.f + 0.16f * grade;
            e.skyZenith *= glm::mix(glm::vec3(1.f), glm::vec3(0.82f, 0.93f, 1.1f), grade);
            e.skyHorizon = glm::mix(e.skyHorizon, glm::vec3(1.18f, 1.18f, 1.21f), grade * 0.38f);
            e.fogColor = glm::mix(e.fogColor, glm::vec3(0.93f, 0.89f, 0.79f), grade * 0.42f);
            e.fogDensity = glm::mix(e.fogDensity, 0.00155f, grade);
        }
        return day;
    }

    void applySun() {
        const auto towardSun = skyDirection(m_night ? std::max(m_elevation, 8.f) : m_elevation, m_azimuth);
        m_shadowRay = tempest() ? glm::vec3(0.f) : -towardSun / std::max(towardSun.y, 0.01f);
        auto day = palette(m_night, towardSun);
        auto& e = day.environment;
        // Let the sky and indirect light pass through twilight before changing the shadow direction.
        if (m_minute >= 0 && !m_night && m_elevation < 0.f) {
            const float t = glm::smoothstep(0.f, 9.f, -m_elevation);
            const auto moon = palette(true, towardSun).environment;
            const auto blend = [&](auto member) { e.*member = glm::mix(e.*member, moon.*member, t); };
            blend(&Environment::skyHorizon);
            blend(&Environment::skyGround);
            blend(&Environment::skyZenith);
            blend(&Environment::fogColor);
            blend(&Environment::fogDensity);
            blend(&Environment::fogFalloff);
            blend(&Environment::fogMaxAmount);
            blend(&Environment::fogSunScatter);
            blend(&Environment::skyAmbient);
            blend(&Environment::groundAmbient);
            blend(&Environment::exposure);
            blend(&Environment::whiteBalance);
            blend(&Environment::atmosphere);
            e.starIntensity = moon.starIntensity * glm::smoothstep(3.f, 9.f, -m_elevation);
            e.sunGlow *= 1.f - t;
        } else if (m_minute >= 0 && m_night) {
            const float rise = glm::smoothstep(8.f + 18.f * 9.f / 68.f, 13.f, m_elevation);
            day.sunColor *= rise;
            e.sunGlow *= rise;
            e.sunDisc *= rise;
        }
        // A low sun colours the marine haze and the light reflected in the wave slopes.
        // Leave the zenith cool and let the existing sunset fade take over at night.
        if (!m_night && marineSky()) {
            const float rose =
                glm::smoothstep(-6.f, -1.f, m_elevation) * (1.f - glm::smoothstep(0.f, 4.f, m_elevation));
            // Keep the opposite sky cooler. The directional glow supplies the warm
            // strip on waves whose normals reflect the sunset into the camera.
            const float horizon = e.skyHorizon.r;
            e.skyHorizon = glm::mix(e.skyHorizon, glm::vec3(0.52f, 0.26f, 0.32f) * horizon, rose);
            e.skyZenith = glm::mix(e.skyZenith, glm::vec3(0.032f, 0.047f, 0.106f), 0.8f * rose);
            e.sunGlow = glm::mix(e.sunGlow, glm::vec3(1.f, 0.32f, 0.26f) * (e.sunGlow.r + 1.65f * horizon), rose);
            e.fogColor = glm::mix(e.fogColor, e.skyHorizon * 0.8f, 0.75f * rose);
            e.atmosphere *= 1.f - 0.85f * rose;
        }
        m_scene->setEnvironment(e);
        m_scene->setLight(m_sun, {.type = LightType::Directional,
                                  .color = day.sunColor,
                                  .direction = -towardSun,
                                  .castsShadows = !tempest()});
    }

    // Fit a waterplane to five pairs of points along the actual heading. The narrowing
    // entry carries less weight than the flat run aft. Solve height and trim together
    // since the centroid of the waterplane is behind the middle of the boat.
    Buoyancy::Water planingWater(glm::vec2 centre, glm::vec2 forward, float speed) const {
        const glm::vec2 right(-forward.y, forward.x);
        float area = 0, first = 0, second = 0, level = 0, moment = 0, beamMoment = 0, beamSecond = 0;
        for (int i = -2; i <= 2; ++i) {
            const float x = float(i) * (m_cruiser ? 2.5f : 1.30f);
            const float w = m_cruiser ? (i == 2   ? 0.75f
                                         : i == 1 ? 1.26f
                                                  : 1.44f)
                                      : (i == 2   ? 0.42f
                                         : i == 1 ? 0.73f
                                                  : 0.84f);
            const auto p = centre + forward * x;
            const float port = waterAt(p - right * w), starboard = waterAt(p + right * w);
            const float h = (port + starboard) * 0.5f;
            area += w;
            first += w * x;
            second += w * x * x;
            level += w * h;
            moment += w * x * h;
            beamMoment += w * w * (starboard - port) * 0.5f;
            beamSecond += w * w * w;
        }
        const float trim = (area * moment - first * level) / (area * second - first * first);
        const float run = glm::smoothstep(1.f, 10.f, speed);
        const auto slope =
            forward * trim * (0.96f - 0.25f * run) + right * (beamMoment / beamSecond) * (0.78f - 0.24f * run);
        return {.height = m_desc.level + (level - first * trim) / area,
                .normal = glm::normalize(glm::vec3(-slope.x, 1, -slope.y))};
    }

    void place(Floater& f, yacht::Ride* ride = nullptr) {
        const glm::vec3 forward(-std::sin(f.yaw), 0.0f, -std::cos(f.yaw));
        const glm::vec3 right(std::cos(f.yaw), 0.0f, -std::sin(f.yaw));
        const auto level = [&](float along, float across) {
            const glm::vec3 p = forward * along + right * across;
            return waterAt(f.position + glm::vec2(p.x, p.z));
        };
        glm::vec3 up;
        if (ride) {
            const auto response = ride->moored(yacht::waterplane(level), sectionTime);
            f.height = response.x + yacht::half.y - yacht::draft - kHullCentre;
            up = glm::normalize(glm::vec3(0, 1, 0) - forward * response.y - right * response.z);
        } else if (&f == &m_boat) {
            const auto plane = planingWater(f.position, {forward.x, forward.z}, 0.f);
            f.height = plane.height - m_desc.level + f.ride;
            up = plane.normal;
        } else {
            const float bow = level(f.halfLength, 0.0f), stern = level(-f.halfLength, 0.0f);
            const float port = level(0.0f, -f.halfWidth), starboard = level(0.0f, f.halfWidth);
            f.height = 0.25f * (bow + stern + port + starboard) + f.ride;
            up = glm::normalize(glm::vec3(0.0f, 1.0f, 0.0f) - forward * ((bow - stern) / (2.0f * f.halfLength)) -
                                right * ((starboard - port) / (2.0f * f.halfWidth)));
        }
        f.tilt = glm::degrees(std::acos(std::clamp(up.y, -1.0f, 1.0f)));
        const glm::vec3 ahead = glm::normalize(forward - up * glm::dot(forward, up));
        const glm::vec3 side = glm::cross(ahead, up);
        const glm::mat4 transform(glm::vec4(side, 0.0f), glm::vec4(up, 0.0f), glm::vec4(-ahead, 0.0f),
                                  glm::vec4(f.position.x, m_desc.level + f.height, f.position.y, 1.0f));
        f.transform = transform;
        m_scene->setTransform(f.instance, transform);
        for (auto id : f.fittings)
            if (id) m_scene->setTransform(id, transform);
    }

    void placeLamp(const Lamp& l) {
        LightDesc d = l.desc;
        if (l.onBoat) {
            d.position = glm::vec3(m_boat.transform * glm::vec4(l.desc.position, 1.0f));
            d.direction = glm::mat3(m_boat.transform) * l.desc.direction;
        }
        const bool lit = m_lampsOn && (!l.onBoat || (!isYacht() && m_cruiser == l.cruiserOnly));
        if (!lit) d.intensity = 0.0f;
        m_scene->setLight(l.light, d);
        if (l.bulb) {
            m_scene->setTransform(l.bulb, placed(d.position, glm::vec3(l.radius)));
            m_scene->setVisible(l.bulb, lit);
        }
    }

    bool coastalView() const { return m_view == View::Yacht || m_view == View::Beach || m_view == View::Channel; }
    void updateBeacon() {
        const float angle =
            float(std::fmod(sectionTime, LightStation::turn)) * (2 * LightStation::pi / LightStation::turn);
        m_beaconAxis = {std::cos(angle), 0, -std::sin(angle)};
        const bool active = m_lampsOn && (m_night || m_elevation < 11.f);
        m_scene->setVisible(m_beam, active);
        if (active) m_scene->setTransform(m_beam, placed(m_lightBase, glm::vec3(1), angle));
        m_scene->setInstanceColor(m_lens, glm::vec4(1), glm::vec4(m_beaconAxis, active ? 1.f : 0.f));
        m_scene->setLight(m_beacon, {.type = LightType::Spot,
                                     .color = {1, 0.8f, 0.54f},
                                     .intensity = active ? 1600.f : 0.f,
                                     .position = m_lightBase + LightStation::up * LightStation::focus,
                                     .direction = m_beaconAxis,
                                     .range = 165.f,
                                     .innerAngle = 0.024f,
                                     .outerAngle = 0.067f,
                                     .castsShadows = false});
    }

    void setShores(bool on) {
        m_shores = on;
        if (!m_scene) return;
        m_scene->setWaterBed(m_bed, on);
        m_scene->setWaterBed(m_rocks, on);
        m_scene->setWaterBed(m_eastBed, on);
        m_scene->setWaterBed(m_eastRocks, on);
    }

    int timeOfDay() const {
        if (m_minute >= 0) return m_minute;
        // Existing presets and manual directions may lie off the daily arc.
        const float peak = m_night ? 26.f : 68.f;
        const float offset = glm::degrees(std::acos(std::clamp(m_elevation / peak, 0.f, 1.f))) * 4.f;
        const int centre = m_night ? 0 : 720;
        return (1440 + centre + int(std::round(m_azimuth < (m_night ? 265.f : 180.f) ? -offset : offset))) % 1440;
    }

    void setTimeOfDay(int minute) {
        m_minute = minute;
        const float angle = float(minute) * 0.25f;
        const float altitude = -68.f * std::cos(glm::radians(angle));
        m_night = altitude < -9.f;
        m_elevation = m_night ? 8.f - 18.f * altitude / 68.f : altitude;
        m_azimuth = m_night ? std::fmod(angle + 265.f, 360.f) : angle;
        if (m_lampsOn != (altitude < 9.f)) setLamps(altitude < 9.f);
    }

    void setElevation(float elevation) {
        m_minute = -1;
        const bool dusk = elevation < 9.f;
        if (!m_night && dusk != (m_elevation < 9.f)) setLamps(dusk);
        m_elevation = elevation;
    }
    void setLamps(bool on) {
        m_lampsOn = on;
        m_scene->setVisible(m_strips, on && m_cruiser);
        for (auto lens : m_launchLights) m_scene->setVisible(lens, on && m_model == Vessel::Bowrider);
        for (const Lamp& l : m_lamps) placeLamp(l);
    }

    // The share of the waves left at a place, as the renderer has it over the water's bed, and the water's height
    // there over its level.
    // What the island's bed leaves of each cascade's waves at a place: as the renderer draws them there.
    water::BandShares shoalsAt(glm::vec2 p) const {
        return m_shores ? m_waves.shoals(m_desc.level - seaFloor(p)) : m_waves.shoals(1e6f);
    }
    float waterAt(glm::vec2 p) const { return m_surface.height(p, shoalsAt(p)); }

    // Sample the rising face in the same frame as the crest, including
    // sea slope. Once free, each burst moves in world space under gravity.
    void shedSpray(std::size_t j, glm::vec2 heading, glm::vec2 out, const glm::mat4& pose, float force, float hit,
                   float dt) {
        auto& state = m_chines[j];
        const float pressure = force * (0.53f + 0.27f * hit + 0.20f * state.impact);
        const float speed = glm::clamp(m_boatSpeed, 0.f, 16.f);
        const float rate = pressure * (650.f * speed + 2350.f * state.impact);
        state.remainder += dt * std::min(6400.f, glm::clamp(settings.particleDensity, 0.f, 2.f) * rate);
        const int count = int(state.remainder);
        state.remainder -= count;
        auto& rng = state.sample;
        std::array<glm::vec3, 12> points;
        for (int first = 0; first < count; first += int(points.size())) {
            const int n = std::min(int(points.size()), count - first);
            const float v = rng.uniform(0.10f, 0.73f);
            const float u = rng.uniform(0.14f, 0.45f);
            const float energy = std::sqrt(pressure) * (1.14f - 0.5f * v) * rng.uniform(0.55f, 1.18f);
            const float upward = (0.56f - u) * 6.7f + state.impact * 1.15f;
            const glm::vec2 launch = out * (1.f + 4.8f * energy) + heading * (0.21f * speed);
            for (int k = 0; k < n; ++k) {
                const float along = v + rng.uniform(-0.09f, 0.09f);
                const float flight = u + rng.uniform(-0.075f, 0.075f);
                auto p = Cruiser::sprayArc(flight, along);
                p.y *= rng.uniform(0.68f, 1.16f);
                points[k] = glm::vec3(pose * glm::vec4(p, 1));
            }
            const glm::vec3 velocity{launch.x, upward * energy, launch.y};
            m_scene->emitParticles(m_fans[j].drops, std::span(points).first(n), velocity);
            // One parcel of fine spray per four drops, including partial batches at low speed.
            state.carry += n;
            const int parcels = state.carry / 4;
            state.carry %= 4;
            if (parcels) m_scene->emitParticles(m_fans[j].veil, std::span(points).first(parcels), velocity);
        }
    }

    // Sample a disc upwind of the lens in small batches. Only high, convex ridges shed
    // drops. The scene's wind carries them away, including when the boat turns.
    void spindrift(double dt) {
        const glm::vec2 along = m_desc.sea.windDirection;
        const glm::vec2 across(-along.y, along.x);
        const auto eye = camera.eye();
        const glm::vec2 centre = glm::vec2(eye.x, eye.z) - along * 4.0f;
        const float high = m_waves.significantHeight() * 0.23f;
        m_drops.clear();
        m_probeBudget += 4000 * std::min(dt, 0.1);
        const int probes = int(m_probeBudget);
        m_probeBudget -= probes;
        for (int j = 0; j < probes; ++j) {
            const int index = int(m_sample++ % 1048576u);
            const float distance = 4 + gridNoise({index, 13}) * 61;
            const float angle = 6.283185f * gridNoise({index, 59});
            const glm::vec2 p = centre + distance * glm::vec2(std::cos(angle), std::sin(angle));
            // Keep the sample sequence. Allow drift during a drop's lifetime, and let live drops finish.
            if (m_simulationLod && !m_simView.relevant({p.x, m_desc.level, p.y}, 24.f)) {
                ++m_skippedMist;
                continue;
            }
            const float height = m_surface.height(p);
            if (height < high || height < 0.12f) continue;
            const float curvature =
                2 * height - m_surface.height(p - along * 2.0f) - m_surface.height(p + along * 2.0f);
            if (curvature < 0.18f || (m_shores && seaFloor(p) > -8)) continue;
            // The broad crests persist through a lull. The amount stripped off them follows local wind.
            const glm::vec3 air = m_weather.windAt({p.x, m_desc.level + 2.f, p.y});
            const float speed = glm::dot(glm::vec2(air.x, air.z), along);
            const float gust = glm::smoothstep(5.f, 20.f, speed);
            const int count = int(gust * (9.f + 29.f * gridNoise({index, 81})));
            // Broken patches along the crest. Resample the surface at each
            // origin so neither end floats in a line above a falling ridge.
            const float span = 0.47f + 1.3f * gridNoise({index, 121});
            for (int k = 0; k < count; ++k) {
                const int key = index * 41 + k;
                const float side = gridNoise({key, 43}) + gridNoise({key, 109}) - 1.f;
                const float down = 0.47f * (gridNoise({key, 71}) - 0.42f);
                const glm::vec2 pos = p + across * (span * side) + along * down;
                const float here = m_surface.height(pos);
                if (here < height - 0.27f) continue;
                m_drops.emplace_back(pos.x, m_desc.level + here + 0.03f + 0.11f * gridNoise({key, 97}), pos.y);
            }
        }
        if (!m_drops.empty()) m_scene->emitParticles(m_mist, m_drops, {along.x * 3, 0, along.y * 3});
    }

    float radarAngle() const { return float(std::fmod(sectionTime, 2.5) / 2.5 * glm::two_pi<double>()); }
    void shadeBoats() {
        // The hull picks up the colour of the current water. Keep the wash on the
        // lower strakes as the boat heaves, including on the physics-driven ride.
        const auto& look = m_desc.look;
        const glm::vec3 tint = look.scattering / glm::max(look.scattering + look.absorption, glm::vec3(1e-5f));
        const float light = settings.water == Water::Off ? 0.f : 1.f;
        m_scene->setInstanceColor(m_bed, glm::vec4(1), glm::vec4(light, 0, 0, 0));
        m_scene->setInstanceColor(m_eastBed, glm::vec4(1), glm::vec4(light, 0, 0, 0));
        const auto bounce = [&](const Floater& f, float speed) {
            const float wet =
                light *
                (tempest() || settings.rain != Rain::Off ? 1.f : 0.14f + 0.56f * glm::smoothstep(1.f, 9.f, speed));
            for (auto part : {f.instance, f.fittings[3]})
                m_scene->setInstanceColor(part, {1, 1, 1, wet}, glm::vec4(light * tint, m_desc.level + f.height));
        };
        if (m_cruiser) {
            // Reserve the opaque finishes' vertex alpha for spray exposure.
            const float wet = light * (tempest() || settings.rain != Rain::Off
                                           ? 1.f
                                           : 0.19f + 0.57f * glm::smoothstep(1.f, 9.f, std::abs(m_boatSpeed)));
            for (auto part : {m_cruiserParts.front(), m_teak})
                m_scene->setInstanceColor(part, {1, 1, 1, wet}, glm::vec4(light * tint, m_desc.level + m_boat.height));
        } else
            bounce(m_boat, std::abs(m_boatSpeed));
        floatFleet(light * tint);
        if (m_lampsOn)
            for (const Lamp& l : m_lamps)
                if (l.onBoat && (!isYacht() && m_cruiser == l.cruiserOnly)) placeLamp(l);
    }

    void fitDryHull(water::WaterDesc& desc) const {
        if (isYacht()) {
            desc.dryHull = {};
            return;
        }
        // The cut ends inside the transom, leaving the external swim step wet.
        if (m_cruiser)
            desc.dryHull = {.transform = glm::translate(m_boat.transform, glm::vec3(0, 1.24f, -0.15f)),
                            .halfLength = 6.f,
                            .halfHeight = 0.81f,
                            .halfWidths = {0.13f, 1.52f, 1.89f, 1.83f, 1.67f}};
        else
            desc.dryHull = {.transform = glm::translate(m_boat.transform, glm::vec3(0, 0.62f, 0.09f)),
                            .halfLength = 2.75f,
                            .halfHeight = 0.56f,
                            .halfWidths = {0.43f, 0.94f, 0.99f, 0.99f, 0.92f}};
    }

    void floatThings() {
        m_surface.evaluate(m_waves, sectionTime);
        if (m_sail)
            sail();
        else
            place(m_boat, isYacht() ? &m_yachtRide : nullptr);
        fitDryHull(m_desc);
        m_scene->setWater(m_desc);
        // The boat's wake and its spray follow its speed through the water: the body's when it is one, else what its
        // place changed by over the section's clock (a script that moves it).
        const glm::vec2 heading(-std::sin(m_boat.yaw), -std::cos(m_boat.yaw));
        const double passed = sectionTime - m_trailTime;
        const bool jumped =
            passed < -1e-5 || passed > 0.5 || m_trailTime < 0.0 || glm::distance(m_boat.position, m_trailFrom) > 3.0f;
        m_mistDt = tempest() && settings.water != Water::Off && passed > 0 && !jumped ? passed : 0;
        if (!m_sail && (passed > 1e-5 || jumped))
            m_boatSpeed = jumped ? 0.0f : glm::dot(m_boat.position - m_trailFrom, heading) / float(passed);
        m_trailTime = sectionTime;
        m_trailFrom = m_boat.position;
        if (jumped) resetPropWash();
        m_sprayDt = jumped ? 0.f : glm::clamp(float(passed), 0.f, 0.1f);
        if (m_sail && !jumped && passed > 0.0)
            m_propPhase = std::fmod(m_propPhase + float(passed) * m_throttle * propSpeed(), glm::two_pi<float>());
        if (!m_simulationLod) {
            for (Floater& buoy : m_buoys) place(buoy);
            shadeBoats();
        }

        if (m_model == Vessel::Bowrider) driveBowrider();
        float bowContact = 1.f;
        if (m_cruiser && m_boatSpeed > 1.f && settings.waterWakes && settings.water != Water::Off) {
            // At the raked stem, sample nearer the keel than the spray roots.
            // A rising bow can clear a trough while the propellers keep churning.
            const glm::vec3 stem(m_boat.transform * glm::vec4(0, -0.65f, -5.55f, 1));
            const float depth = m_desc.level + waterAt({stem.x, stem.z}) - stem.y;
            bowContact = glm::smoothstep(-0.02f, 0.56f, depth);
        }
        const glm::vec3 wakeAt(m_boat.position.x, m_desc.level, m_boat.position.y);

        if (isYacht()) {
            m_scene->setWake(m_yachtWake, wakeAt, heading, m_boatSpeed);
            return;
        }
        if (m_cruiser) {
            for (auto part : m_cruiserParts) m_scene->setTransform(part, m_boat.transform);
            m_scene->setTransform(m_strips, m_boat.transform);
            // One revolution every 2.5 seconds, tied to the same clock as the waves.
            const auto model = m_boat.transform;
            m_scene->setTransform(m_scanner, glm::rotate(glm::translate(model, Cruiser::scannerCentre), radarAngle(),
                                                         glm::vec3(0, 1, 0)));
            m_scene->setTransform(m_spokes, glm::translate(glm::rotate(glm::translate(model, Cruiser::hub),
                                                                       -m_rudder * 2.35f, Cruiser::wheelAxis()),
                                                           -Cruiser::hub));
            const std::array<float, 4> readings{std::abs(m_boatSpeed) / 14.f, std::abs(m_throttle),
                                                0.5f - model[2].y * 2.f, 0.5f + model[0].y * 2.f};
            for (std::size_t k = 0; k < readings.size(); ++k) {
                const auto centre = glm::translate(model, Cruiser::dialCentre(Cruiser::dials[k]));
                const float angle = glm::pi<float>() * (1.24f - 1.48f * glm::clamp(readings[k], 0.f, 1.f));
                m_scene->setTransform(
                    m_needles[k],
                    glm::rotate(glm::rotate(centre, Cruiser::dashTilt, glm::vec3(1, 0, 0)), angle, glm::vec3(0, 0, 1)));
            }
            // Sample port and starboard independently. As the forefoot clears
            // the water the root retreats aft, then the whole fan dies away.
            const float run =
                settings.waterWakes && settings.water != Water::Off ? glm::smoothstep(1.8f, 8.6f, m_boatSpeed) : 0.f;
            const glm::vec2 right(-heading.y, heading.x);
            // Signed lateral acceleration from the actual change of course, including scripted turns.
            // A turn to starboard loads the outside (port) spray fan.
            const float dt = jumped || passed <= 1e-5 ? 0.f : std::min(float(passed), 0.1f);
            if (jumped) {
                m_trailHeading = heading;
                m_turnLoad = 0.f;
            } else if (dt > 0) {
                const float yawRate = -glm::dot(m_trailHeading, right) / float(passed);
                const float lateral = glm::clamp(yawRate * m_boatSpeed / 7.f, -1.f, 1.f);
                m_turnLoad = glm::mix(m_turnLoad, lateral, -std::expm1(-6.f * dt));
                m_trailHeading = heading;
            }
            glm::vec2 loads(1.f);
            m_activeBreakers = 0;
            for (std::size_t j = 0; j < m_fans.size(); ++j) {
                const float side = j == 0 ? -1.f : 1.f;
                auto& state = m_chines[j];
                const auto sheet = m_breakers[j];
                const glm::vec3 chine(model * glm::vec4(side * 1.35f, 0, -3.85f, 1));
                const float rise = m_desc.level + waterAt({chine.x, chine.z}) - chine.y;
                if (jumped) {
                    state = {.rise = rise, .sample = Random{j == 0 ? 7189u : 4927u}};
                    m_scene->restartParticles(m_fans[j].drops);
                    m_scene->restartParticles(m_fans[j].veil);
                }
                // Follow both chines even while dry. Only closing speed adds a pulse of spray.
                if (dt > 0.f) {
                    const float entry = glm::smoothstep(0.16f, 2.7f, (rise - state.rise) / float(passed));
                    state.impact =
                        glm::mix(state.impact, entry, -std::expm1(-(entry > state.impact ? 27.f : 8.f) * dt));
                    state.rise = rise;
                }
                const float wet = glm::smoothstep(-0.77f, -0.30f, rise);
                const float pressure = 0.91f + 0.27f * state.impact - 0.32f * side * m_turnLoad;
                loads[int(j)] = wet * pressure;
                const float force = run * wet * glm::clamp(0.55f + pressure * 0.5f, 0.78f, 1.18f);
                const bool on = force > 0.004f;
                if (sheet) m_scene->setVisible(sheet, on);
                if (!on) continue;
                const float hit = glm::smoothstep(-0.25f, 0.44f, rise);
                const float retreat = glm::clamp(-rise * 1.75f, -0.45f, 1.3f);
                const glm::vec2 out = side * right;
                const auto root = m_boat.position + heading * (4.48f - retreat) + out * (0.94f + retreat * 0.25f);
                const float y = m_desc.level + waterAt(root);
                const float breadth = 0.49f + force * (0.96f + hit * 0.45f + 0.30f * state.impact);
                const float lift = 0.17f + force * (0.58f + hit * 0.29f + 0.43f * state.impact);
                const float length = 0.57f + 0.48f * run;
                auto pose = placed({root.x, y, root.y}, {side * breadth, lift, length}, m_boat.yaw);
                // Match the slope of the sea at the landing line, not the
                // attitude of the boat. Keep a forward face on steep seas.
                const float fall = waterAt(root - heading * 5.f * length) + m_desc.level - y;
                const float slope =
                    waterAt(root + out * 2.5f * breadth - heading * 5.f * length) + m_desc.level - y - fall;
                pose[2].y = glm::clamp(fall, -0.84f, 0.84f) / 5.f;
                pose[0].y = glm::clamp(slope, -0.55f, 0.55f) / 2.5f;
                if (sheet) {
                    ++m_activeBreakers;
                    m_scene->setTransform(sheet, pose, jumped);
                    m_scene->setInstanceColor(sheet, glm::vec4(1),
                                              {float(sectionTime),
                                               glm::smoothstep(0.f, 0.48f, force) * (0.81f + 0.19f * state.impact),
                                               side * 13.8f, 2.1f});
                }
                if (dt > 0.f && !m_lensWet) shedSpray(j, heading, out, pose, force, hit, dt);
            }
            m_scene->setWakeWithLoads(m_cruiserWake, wakeAt, heading, m_boatSpeed, bowContact, loads);
            return;
        }
        m_scene->setWake(m_wake, wakeAt, heading, m_boatSpeed);
    }

    struct JetParcel {
        InstanceId id{};
        glm::vec3 origin{}, axis{};
        float strength = 0, age = 0, phase = 0, deflection = 0;
    };
    struct Jet {
        std::array<JetParcel, 40> parcels{};
        std::size_t next = 0, live = 0;
        float time = -1.f, carry = 0;
        glm::vec3 lastHub{};
    };
    std::array<Jet, 2> m_jets{};
    particles::ParticleDesc frothDesc() const {
        particles::ParticleDesc foam = {.maxParticles = 768,
                                        .seed = 871,
                                        .rate = 0,
                                        .lifetime = {0.13f, 0.34f},
                                        .speed = {0.12f, 0.74f},
                                        .spread = 1.85f,
                                        .size = {0.043f, 0.155f},
                                        .gravity = {0, -7.f, 0},
                                        .drag = 2.8f,
                                        .noise = 0.55f,
                                        .color = {0.93f, 1.12f, 1.18f},
                                        .opacity = 0.41f,
                                        .sizeOverLife = {{0, 0.52f}, {0.44f, 1.06f}, {1, 1.17f}},
                                        .blend = particles::Blend::Alpha,
                                        .sprite = particles::Sprite::Puff,
                                        .softness = 0.10f,
                                        .lit = true};
        // Scale the foam patches with the propeller diameter, keeping the same slot budget.
        if (isYacht()) {
            foam.size = {0.115f, 0.48f};
            foam.lifetime = {0.21f, 0.49f};
            foam.opacity = 0.145f;
        } else if (m_cruiser) {
            foam.size = {0.055f, 0.19f};
        }
        return foam;
    }

    void resetPropWash() {
        for (auto id : {m_spray, m_froth, m_bubbles}) m_scene->restartParticles(id);
        for (auto& jet : m_jets) {
            for (auto& p : jet.parcels) {
                if (p.strength > 0) m_scene->setVisible(p.id, false);
                p.strength = 0;
            }
            jet.live = 0;
            jet.time = -1.f;
            jet.carry = 0;
        }
        m_dropCarry = {};
    }

    // Sample the shaft at a fixed cadence, including between slow frames. Each parcel
    // keeps its exit direction while the boat moves on. Drag slows the jet as it rises.
    void advanceWash(Jet& jet, glm::vec3 hub, glm::vec3 axis, float drive, float size, float spin) {
        if (!jet.parcels.front().id) return;
        constexpr float lifetime = 0.72f;
        constexpr float interval = 0.02f;
        const float dt = m_sprayDt;
        for (auto& p : jet.parcels) {
            if (p.strength <= 0) continue;
            p.age += dt;
            if (p.age >= lifetime) {
                m_scene->setVisible(p.id, false);
                p.strength = 0;
            }
        }
        if (drive > 0) {
            if (jet.time < 0.f) {
                jet.lastHub = hub;
                jet.time = 0.f;
            }
            for (; jet.time < dt; jet.time += interval) {
                auto& p = jet.parcels[jet.next];
                jet.next = (jet.next + 1) % jet.parcels.size();
                p.age = dt - jet.time;
                p.origin = glm::mix(jet.lastHub, hub, jet.time / dt) + axis * (0.155f * size);
                p.axis = axis;
                p.deflection = isYacht() && m_throttle > 0 ? 0.32f * m_rudder : 0.f;
                p.strength = drive;
                p.phase = spin * (m_propPhase - p.age * m_throttle * propSpeed());
            }
            jet.time -= dt;
        } else {
            jet.time = -1.f;
        }
        jet.lastHub = hub;
        jet.live = 0;
        const auto eye = camera.eye();
        for (const auto& p : jet.parcels) {
            if (p.strength <= 0) continue;
            const float t = p.age / lifetime;
            const float reach = (1.f - std::exp(-2.2f * p.age)) * (3.15f * p.strength * size);
            const auto guide = std::abs(p.axis.y) < 0.98f ? Bowrider::up : Bowrider::right;
            const auto right = glm::normalize(glm::cross(guide, p.axis));
            const auto up = glm::cross(p.axis, right);
            const float angle = p.phase + spin * reach * 2.4f / size;
            const auto drift = (right * std::cos(angle) + up * std::sin(angle)) * ((0.026f + 0.068f * t) * size);
            auto centre = p.origin + p.axis * reach + drift + Bowrider::up * (0.28f * t * t * size);
            // The fixed shaft points straight aft. Only the stream beyond the rudder bends.
            if (isYacht()) centre += right * p.deflection * std::max(0.f, reach - 1.3f);
            const float width = (0.204f + 0.414f * t) * size;
            const float length = width + 0.112f * size;
            glm::mat4 pose(glm::vec4(right * width, 0), glm::vec4(up * width, 0), glm::vec4(p.axis * length, 0),
                           glm::vec4(centre, 1));
            // Fade before the lens enters the proxy, where backface culling would cut it out.
            const float nearFade = glm::smoothstep(length, 1.65f * length, glm::distance(eye, centre));
            const float air = p.strength * (1.f - t) * (1.f - t) * nearFade;
            m_scene->setVisible(p.id, air > 0.002f);
            if (air <= 0.002f) continue;
            ++jet.live;
            m_scene->setTransform(p.id, pose, p.age <= dt);
            m_scene->setInstanceColor(p.id, glm::vec4(1), {angle, p.age, length / width, air});
        }
    }

    HelmAudio m_sound;
    void helmAudio(audio::AudioSystem& mix, float dt) {
        if (!m_helm || !m_sail || m_freeze) {
            m_sound.stop(mix);
            return;
        }
        using HullSound = HelmAudio::Hull;
        const auto id = m_model;
        const auto& hull = m_boat;
        const auto eye = camera.eye();
        const glm::vec3 velocity = -glm::vec3(std::sin(hull.yaw), 0.f, std::cos(hull.yaw)) * m_boatSpeed;
        mix.setListener(
            {.position = eye, .forward = glm::normalize(camera.target - eye), .up = {0, 1, 0}, .velocity = velocity});
        const auto effects = mix.bus("effects");
        const bool sport = id == Vessel::Cruiser;
        const bool launch = id == Vessel::Bowrider;
        const auto kind = launch ? HullSound::Outboard : sport ? HullSound::Sport : HullSound::Yacht;
        if (m_sound.current != kind) {
            m_sound.stop(mix);
            m_sound.current = kind;
        }
        const float load = std::abs(m_throttle);
        const float speed = std::abs(m_boatSpeed);
        const float shaftMax = propSpeed() * 60.f / glm::two_pi<float>();
        const float crank = launch  ? glm::mix(760.f, glm::min(5500.f, 2850.f + 205.f * speed), load)
                            : sport ? HelmAudio::sportRpm(load, speed)
                                    : glm::mix(620.f, 1950.f, load);
        for (unsigned i = 0; i < 2; ++i) {
            const float side = i == 0 ? -1.f : 1.f;
            const auto point = [&](float beam, float height, float station) {
                return glm::vec3(hull.transform * glm::vec4(side * beam, height, -station, 1.f));
            };
            const auto immersion = [&](glm::vec3 p) { return m_desc.level + waterAt({p.x, p.z}) - p.y; };
            // Sample the same chines as the spray fans, even if graphics disable spray.
            const float line = launch || sport ? 0.f : kHullCentre + demo::yacht::draft - demo::yacht::half.y;
            const float depth = immersion(launch  ? point(.84f, line, 2.1f)
                                          : sport ? point(1.35f, line, 3.85f)
                                                  : point(2.2f, line, 15.f));
            const float flank = immersion(launch  ? point(.99f, line, .48f)
                                          : sport ? point(1.65f, line, .8f)
                                                  : point(demo::yacht::half.x, line, 3.f));
            const float contact =
                launch  ? .55f * glm::smoothstep(-.49f, -.12f, depth) + .45f * glm::smoothstep(-.34f, .08f, flank)
                : sport ? .55f * glm::smoothstep(-.77f, -.30f, depth) + .45f * glm::smoothstep(-.65f, .02f, flank)
                        : .38f * glm::smoothstep(-.65f, .05f, depth) + .62f * glm::smoothstep(-.65f, .1f, flank);
            const auto atSide = launch  ? point(.92f, line, 1.8f)
                                : sport ? point(1.55f, line, 3.f)
                                        : point(3.6f, line, 9.f);

            auto& sound = m_sound.sides[i];
            const bool yacht = isYacht();
            const audio::Emitter bow{.position = atSide,
                                     .minDistance = yacht   ? 43.f
                                                    : sport ? 16.f
                                                            : 22.f,
                                     .maxDistance = 320.f,
                                     .rolloff = .8f,
                                     .doppler = 0.f};
            const float gain = HelmAudio::waterGain * (yacht   ? .88f
                                                       : sport ? glm::mix(.61f, .46f, glm::smoothstep(2.f, 9.f, speed))
                                                               : .53f);
            if (!sound.flow || !mix.alive(sound.bow)) {
                using Flow = audio::WaterFlow;
                sound.flow = std::make_shared<Flow>(yacht   ? 1.f
                                                    : sport ? .43f
                                                            : .23f,
                                                    (yacht   ? 311u
                                                     : sport ? 619u
                                                             : 479u) +
                                                        i * 107u,
                                                    yacht   ? .44f
                                                    : sport ? .49f
                                                            : .57f,
                                                    yacht   ? .28f
                                                    : sport ? .30f
                                                            : .39f,
                                                    Flow::Texture::Rolling);
                sound.previous = depth;
                sound.bow = mix.playGenerator(
                    sound.flow, {.bus = effects, .volume = gain, .fadeIn = .1f, .spatial = true, .emitter = bow});
            } else {
                mix.setEmitter(sound.bow, bow);
                mix.setVolume(sound.bow, gain);
            }
            sound.updateFlow(depth, contact, speed, dt, kind);
            // Bowrider has two wetted shoulders but one centreline outboard.
            if (launch && i) continue;
            const auto hub = launch ? m_propPose : TwinDrive::hub(hull.transform, !sport, side, m_rudder);
            const auto at = launch  ? glm::vec3(hub[3]) + glm::vec3(hub[1]) * .94f
                            : sport ? point(TwinDrive::sternPivot.x, .36f, -TwinDrive::sternPivot.z + 1.4f)
                                    : point(1.65f, 1.f, -8.f);
            const float radius = launch ? .194f : sport ? .232f : .77f;
            const float rpm = launch ? crank : crank * (1.f + side * .0035f);
            const float motorGain = launch ? .72f : sport ? .64f + .12f * load : .57f;
            audio::EngineInput input{.rpm = rpm,
                                     .load = load,
                                     .propRpm = m_throttle * shaftMax,
                                     .waterSpeed = -glm::dot(velocity, glm::vec3(hub[2])),
                                     .propImmersion = glm::smoothstep(-radius, radius, immersion(glm::vec3(hub[3])))};

            const audio::Emitter motor{.position = at,
                                       .velocity = velocity,
                                       .minDistance = launch  ? 11.f
                                                      : sport ? 14.f
                                                              : 42.f,
                                       .maxDistance = 650.f,
                                       .rolloff = .75f,
                                       .doppler = 0.f};
            if (!sound.motor || !mix.alive(sound.drive)) {
                sound.motor = std::make_shared<audio::EngineSynth>(HelmAudio::profile(kind, i, shaftMax));
                sound.motor->setInput(input);
                sound.drive = mix.playGenerator(
                    sound.motor,
                    {.bus = effects, .volume = motorGain, .fadeIn = .12f, .spatial = true, .emitter = motor});
            } else {
                sound.motor->setInput(input);
                mix.setEmitter(sound.drive, motor);
                mix.setVolume(sound.drive, motorGain);
            }
        }
    }

    void vesselSpray() {
        const auto height = [&](glm::vec3 p) { return m_desc.level + waterAt({p.x, p.z}); };
        const auto eye = camera.eye();
        const bool submerged = eye.y < height(eye);
        const bool active = settings.water != Water::Off && settings.waterWakes;
        // Particles composite after the water pass. Never draw the air layer through the interface.
        if (submerged != m_lensWet || active != m_washEnabled) resetPropWash();
        if (submerged && !m_lensWet && tempest()) m_scene->restartParticles(m_mist);
        if (m_cruiser) {
            for (auto fan : m_fans) {
                for (auto id : {fan.drops, fan.veil}) {
                    if (submerged != m_lensWet) m_scene->restartParticles(id);
                    m_scene->setParticlesVisible(id, !submerged);
                }
            }
            if (submerged)
                for (auto sheet : m_breakers)
                    if (sheet) m_scene->setVisible(sheet, false);
        }
        m_lensWet = submerged;
        m_washEnabled = active;
        m_scene->setParticlesVisible(m_spray, active && !submerged);
        m_scene->setParticlesVisible(m_froth, active && !submerged);
        m_scene->setParticlesVisible(m_bubbles, active && submerged);
        if (!active || m_sprayDt <= 0.f) return;
        const float amount = m_sprayDt * glm::clamp(settings.particleDensity, 0.f, 2.f);
        const auto count = [amount](float& carry, float rate) {
            carry += amount * rate;
            const int n = int(carry);
            carry -= n;
            return n;
        };
        auto& rng = m_sprayRandom;
        const auto& hull = m_boat.transform;
        const float run = glm::smoothstep(1.6f, 7.f, m_boatSpeed);
        const glm::vec3 forward = -glm::vec3(hull[2]);
        std::array<glm::vec3, 12> points;
        if (m_model == Vessel::Bowrider && run > 0 && !submerged) {
            // Trace the two shoulders of the actual mould. The rail overhangs the lower strakes.
            // Sample each strip independently so a lifted bow or a bank unloads its dry side.
            for (std::size_t j = 0; j < m_dropCarry.size(); ++j) {
                const float side = j < 4 ? -1.f : 1.f;
                const float t = 0.235f + 0.064f * float(j % 4);
                const auto rail = [&](float u) {
                    auto p = Bowrider::sprayRail(u, side);
                    p.y = -0.22f;
                    return glm::vec3(hull * glm::vec4(p, 1));
                };
                const auto root = rail(t);
                const float y = height(root);
                const float load = glm::smoothstep(-0.02f, 0.24f, y - root.y);
                const float strength = load * (1.f - float(j % 4) * 0.15f);
                const int n = count(m_dropCarry[j], strength * (690.f * std::sqrt(run)));
                const glm::vec3 lateral = glm::vec3(hull[0]) * side;
                const float horizontal = glm::length(glm::vec2(lateral.x, lateral.z));
                if (horizontal < 0.1f) continue;
                const glm::vec3 out = glm::vec3(lateral.x, 0, lateral.z) / horizontal;
                for (int first = 0; first < n; first += int(points.size())) {
                    const int batch = std::min(n - first, int(points.size()));
                    for (int k = 0; k < batch; ++k) {
                        auto p = rail(t + rng.uniform(-0.032f, 0.032f));
                        // Raising a point to the wave height on a bank can put it inside the hull.
                        const float rise = y + rng.uniform(0.01f, 0.075f) - p.y;
                        p.y += rise;
                        const float clearance = rng.uniform(0.055f, 0.15f);
                        points[k] = p + out * ((clearance - std::min(rise * lateral.y, 0.f)) / horizontal);
                    }
                    auto velocity = out * (1.45f + run * rng.uniform(1.2f, 3.2f)) + forward * (0.25f * m_boatSpeed);
                    velocity.y = 0.65f + run * rng.uniform(0.5f, 1.46f);
                    m_scene->emitParticles(m_spray, std::span(points).first(batch), velocity);
                }
            }
        }

        // The screw pumps water even before the hull has gathered speed. Reverse sends the jet forward.
        const bool powered = m_sail && std::abs(m_throttle) >= 0.01f;
        const bool twin = m_model != Vessel::Bowrider;
        const float size = isYacht() ? 3.65f : m_cruiser ? 1.22f : 1.f;
        for (int j = 0; j < (twin ? 2 : 1); ++j) {
            const float spin = twin && !j ? -1.f : 1.f;
            const auto pose = twin ? TwinDrive::hub(hull, isYacht(), spin, m_rudder) : m_propPose;
            const glm::vec3 hub(pose[3]);
            const float depth = height(hub) - hub.y;
            const float drive = powered ? std::abs(m_throttle) * glm::smoothstep(-0.15f, 0.18f, depth / size) : 0.f;
            const float sign = m_throttle < 0 ? -1.f : 1.f;
            const glm::vec3 axis = sign * glm::vec3(pose[2]);
            if (submerged)
                advanceWash(m_jets[j], hub, axis, drive * glm::clamp(settings.particleDensity, 0.f, 1.f), size, spin);
            if (drive <= 0.f) continue;
            const float vent = 1.f - glm::smoothstep(0.52f, 1.24f, depth / size);
            const int n = count(m_jets[j].carry, drive * (twin ? 0.55f : 1.f) * (submerged ? 1240.f : 1470.f * vent));
            if (!n) continue;
            const float setback = isYacht() ? 5.3f : m_cruiser ? 0.56f : 0.f;
            const auto outlet = hub + glm::vec3(hull[2]) * setback;
            const float surface = twin && !submerged ? height(outlet) : hub.y + depth;
            for (int first = 0; first < n; first += int(points.size())) {
                const int batch = std::min(n - first, int(points.size()));
                const float phase =
                    spin * m_propPhase + float(first / int(points.size()) % 3) * glm::two_pi<float>() / 3.f;
                const auto spoke = [&](float a) {
                    return glm::vec3(pose[0]) * std::cos(a) + glm::vec3(pose[1]) * std::sin(a);
                };
                for (int k = 0; k < batch; ++k) {
                    const float a = phase + rng.uniform(-1.3f, 1.3f);
                    const float radius = size * rng.uniform(0.045f, 0.19f);
                    glm::vec3 p;
                    if (submerged) {
                        p = hub + spoke(a) * radius + axis * (size * rng.uniform(0.05f, 0.19f));
                        p.y = std::min(p.y, hub.y + depth - 0.025f);
                    } else {
                        // The churn reaches the surface aft of the swim platform.
                        p = outlet + spoke(a) * radius + axis * (size * rng.uniform(0.06f, sign > 0 ? 0.59f : 0.18f));
                        p.y = surface + rng.uniform(0.015f, 0.086f);
                    }
                    points[k] = p;
                }
                auto flow =
                    axis * (drive * rng.uniform(3.4f, 6.7f)) + spoke(phase + sign * 1.57f) * (0.73f * drive * spin);
                if (submerged) {
                    flow *= size;
                    m_scene->emitParticles(m_bubbles, std::span(points).first(batch), flow);
                } else {
                    if (isYacht() && sign > 0.f) {
                        flow += glm::vec3(hull[0]) * (0.32f * m_rudder * glm::length(flow));
                        flow *= 1.65f;
                    }
                    if (sign < 0.f) flow *= 0.42f;
                    flow.y = drive * rng.uniform(0.48f, 1.38f);
                    m_scene->emitParticles(m_froth, std::span(points).first(batch), flow);
                }
            }
        }
    }

    // ---- the boat under way

    void setSail(bool on) {
        if (on == m_sail || !m_scene) return;
        if (!on && m_helm) releaseHelm();
        m_sail = on;
        if (on) {
            if (!m_world) { m_world = std::make_unique<PhysicsWorld>(m_jobs); }
            if (isYacht()) trimYacht();
            JPH::BodyCreationSettings hull(
                new JPH::BoxShape(JPH::Vec3(hullSpec().half.x, hullSpec().half.y, hullSpec().half.z)),
                JPH::RVec3(m_boat.position.x, m_desc.level + m_boat.height + kHullCentre, m_boat.position.y),
                launchRotation(), JPH::EMotionType::Dynamic, PhysicsLayers::kMoving);
            hull.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            hull.mMassPropertiesOverride.mMass = hullSpec().mass;
            // The water's own drag is quadratic and leaves a slow bobbing for long: some damping calms it.
            hull.mLinearDamping = 0.12f;
            hull.mAngularDamping = 0.9f;
            hull.mAllowSleeping = false;
            m_hull = m_world->bodies().CreateAndAddBody(hull, JPH::EActivation::Activate);
            // The mass and the box's volume give the buoyancy; each hull supplies its own water plane.
            m_buoyancy.add(m_hull, {.linearDrag = 0.25f, .angularDrag = 0.3f});
            m_owed = 0.0;
            m_sailTime = sectionTime;
            m_launchLevel.reset();
            readHull(1.0f);
        } else {
            m_world->bodies().RemoveBody(m_hull);
            m_world->bodies().DestroyBody(m_hull);
            m_buoyancy.clear();
            m_hull = JPH::BodyID();
            m_throttle = m_rudder = 0.0f;
            m_boatSpeed = 0.0f;
            m_yachtRide = {};
            m_boat.position = mooring();
            m_boat.yaw = kMooredYaw;
            m_trailTime = -1.0;
        }
    }

    void trimYacht() {
        m_yachtRide = {};
        place(m_boat, &m_yachtRide);
    }

    JPH::Quat launchRotation() const {
        if (!isYacht()) return JPH::Quat::sRotation(JPH::Vec3::sAxisY(), m_boat.yaw);
        const auto q = glm::quat_cast(glm::mat3(m_boat.transform));
        return {q.x, q.y, q.z, q.w};
    }

    // A script put the boat somewhere else: the body goes there, at rest.
    void moveHull() {
        m_trailTime = -1.0;
        if (!m_sail) {
            m_yachtRide = {};
            return;
        }
        JPH::BodyInterface& bodies = m_world->bodies();
        if (isYacht()) trimYacht();
        const float height = isYacht() ? m_boat.height : waterAt(m_boat.position) + 0.02f;
        bodies.SetPositionAndRotation(
            m_hull, JPH::RVec3(m_boat.position.x, m_desc.level + height + kHullCentre, m_boat.position.y),
            launchRotation(), JPH::EActivation::Activate);
        bodies.SetLinearAndAngularVelocity(m_hull, JPH::Vec3::sZero(), JPH::Vec3::sZero());
        m_owed = 0.0;
        m_sailTime = sectionTime;
        m_launchLevel.reset();
        readHull(1.0f);
    }

    // The physics follows the section's clock in ticks of 1/120 s: the water pushes the hull (Buoyancy), the engine
    // and the keel move it, the bed stops it.
    void sail() {
        const double passed = sectionTime - m_sailTime;
        m_sailTime = sectionTime;
        if (passed > 0.0 && passed <= 0.5) m_owed += std::min(passed, 0.1);
        JPH::BodyInterface& bodies = m_world->bodies();
        glm::vec3 rate{};
        Buoyancy::Water support{};
        if (isYacht() && m_owed >= kTick) {
            // The wave field advances once per frame. Sample it once, even
            // when Jolt takes several substeps to catch up.
            const glm::vec2 forward(-std::sin(m_boat.yaw), -std::cos(m_boat.yaw));
            const glm::vec2 right(-forward.y, forward.x);
            const auto plane =
                yacht::waterplane([&](float x, float z) { return waterAt(m_boat.position + forward * x + right * z); });
            const auto elapsed = sectionTime - m_yachtRide.time;
            if (m_yachtRide.time >= 0 && elapsed > 1e-5 && elapsed <= 0.1)
                rate = (plane - m_yachtRide.target) / float(elapsed);
            m_yachtRide.target = plane;
            m_yachtRide.time = sectionTime;
            const auto slope = forward * plane.y + right * plane.z;
            support.height = m_desc.level + plane.x;
            support.normal = glm::normalize(glm::vec3(-slope.x, 1, -slope.y));
        }
        float rise = 0.f;
        const auto water = [&](glm::vec3 p) {
            if (isYacht()) return support;
            const glm::vec2 xz(p.x, p.z);
            const auto bow = m_from.rotation * JPH::Vec3(0, 0, -1);
            const auto f = JPH::Vec3(bow.GetX(), 0, bow.GetZ()).NormalizedOr(JPH::Vec3(0, 0, -1));
            const auto plane = planingWater(xz, {f.GetX(), f.GetZ()}, m_boatSpeed);
            if (!m_cruiser) {
                // Track the long rise and fall without differentiating individual wave samples.
                const float previous = m_launchLevel.value_or(plane.height);
                rise = (plane.height - previous) / (0.24f + kTick);
                m_launchLevel = previous + rise * kTick;
            }
            return plane;
        };
        while (m_owed >= double(kTick)) {
            m_owed -= double(kTick);
            m_from = {bodies.GetCenterOfMassPosition(m_hull), bodies.GetRotation(m_hull)};
            // Buoyancy applies an impulse before Jolt integrates gravity.
            // Damping that intermediate velocity would increase the static draft.
            const float heave = bodies.GetLinearVelocity(m_hull).GetY();
            m_buoyancy.apply(*m_world, water, kTick);
            drive(rate, heave - 0.45f * rise);
            m_world->step(kTick);
        }
        readHull(float(m_owed / double(kTick)));
    }

    // One tick's forces on the hull.
    void drive(glm::vec3 rate, float heave) {
        JPH::BodyInterface& bodies = m_world->bodies();
        const JPH::RVec3 at = bodies.GetCenterOfMassPosition(m_hull);
        const JPH::Quat turned = bodies.GetRotation(m_hull);
        const JPH::Vec3 bow = turned * JPH::Vec3(0.0f, 0.0f, -1.0f);
        const JPH::Vec3 ahead = JPH::Vec3(bow.GetX(), 0.0f, bow.GetZ()).NormalizedOr(JPH::Vec3(0.0f, 0.0f, -1.0f));
        const JPH::Vec3 starboard(-ahead.GetZ(), 0.0f, ahead.GetX());
        const JPH::Vec3 v = bodies.GetLinearVelocity(m_hull);
        const float along = v.Dot(ahead), across = v.Dot(starboard);
        // Along the keel only the forward component of thrust accelerates
        // the boat. Model the transverse component through the helm below.
        const bool outboard = m_model == Vessel::Bowrider;
        const float angle = outboard ? outboardAngle() : m_cruiser ? TwinDrive::lock * m_rudder : 0.f;
        const auto thrust = ahead * std::cos(angle);
        const float grip = std::clamp(m_buoyancy.submerged(m_hull) * 4.0f, 0.0f, 1.0f);
        bodies.AddForce(
            m_hull, (thrust * (m_throttle * hullSpec().thrust) - starboard * (across * hullSpec().mass * 3.0f)) * grip);
        JPH::Vec3 spin = bodies.GetAngularVelocity(m_hull);
        if (isYacht()) {
            // Damping relative to the moving waterplane, with the box's
            // pitch and roll inertia. Leave yaw to the helm.
            const float mass = kYacht.mass * grip;
            const auto h = kYacht.half;
            const float pitch = (h.y * h.y + h.z * h.z) / 3.f, roll = (h.x * h.x + h.y * h.y) / 3.f;
            bodies.AddForce(m_hull, JPH::Vec3(0, mass * 4.9f * (0.78f * rate.x - heave), 0));
            bodies.AddTorque(m_hull, mass * (starboard * (pitch * 4.1f * (0.78f * rate.y - spin.Dot(starboard))) +
                                             ahead * (roll * 3.2f * (-0.45f * rate.z - spin.Dot(ahead)))));
        } else if (m_cruiser) {
            // Dynamic lift grows with headway. Leave the hull ballistic when clear
            // of the surface. Damp heave and both rocking modes independently of yaw.
            const float mass = kCruiser.mass * grip;
            const float run = glm::clamp(along * std::max(0.f, along) / 100.f, 0.f, 1.f);
            const float lift = 4.38f * run;
            bodies.AddForce(m_hull, JPH::Vec3(0, mass * lift, 0), at + ahead * 1.36f);
            bodies.AddForce(m_hull, JPH::Vec3(0, -mass * 3.1f * heave, 0));
            const glm::vec3 h = kCruiser.half;
            const float pitch = (h.y * h.y + h.z * h.z) / 3.f, roll = (h.x * h.x + h.y * h.y) / 3.f;
            // The lateral load banks the inside chine into the turn. Use
            // actual angular speed so the heel trails rudder input and decays
            // with headway. Roll about the horizontal bow, independent of trim.
            const float lateral = -along * spin.GetY();
            const float bank = glm::clamp(lateral * 0.065f, -0.23f, 0.23f);
            bodies.AddTorque(m_hull, ahead * (mass * roll * 24.f * bank));
            bodies.AddTorque(
                m_hull,
                (starboard * (pitch * 3.35f * spin.Dot(starboard)) + ahead * (roll * 3.95f * spin.Dot(ahead))) * -mass);
        } else {
            // The short launch used to resonate with the chop. Damp heave, pitch
            // and roll in proportion to the mass and the two moments of inertia.
            // Release the forces as the chines clear the wave. Yaw stays free.
            const float mass = kLaunch.mass * grip;
            const auto h = kLaunch.half;
            const float pitch = (h.y * h.y + h.z * h.z) / 3.f, roll = (h.x * h.x + h.y * h.y) / 3.f;
            bodies.AddForce(m_hull, JPH::Vec3(0, -mass * 7.2f * heave, 0));
            bodies.AddTorque(m_hull, -mass * (starboard * (pitch * 7.f * spin.Dot(starboard)) +
                                              ahead * (roll * 5.2f * spin.Dot(ahead))));
        }
        // The rudder turns the boat by the water that flows past it.
        const float helm = outboard ? std::sin(angle) / std::sin(kOutboardLock) : m_rudder;
        const float turn = -helm * along / hullSpec().turnRadius;
        spin.SetY(spin.GetY() + (turn - spin.GetY()) * (1.0f - std::exp(-2.5f * kTick)) * grip);
        bodies.SetAngularVelocity(m_hull, spin);
        // The bed under the bow, the middle and the stern holds the hull up and brakes it: the boat runs aground on
        // the beach instead of sailing through the island.
        for (const float station : {-0.8f, 0.0f, 0.8f}) {
            const JPH::RVec3 p = at + bow * (station * hullSpec().half.z);
            const float bed = seaFloor({float(p.GetX()), float(p.GetZ())});
            const float into = bed - (float(p.GetY()) - hullSpec().half.y);
            if (into <= 0.0f) continue;
            const float share = hullSpec().mass / 3.0f;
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
        for (auto id : m_boat.fittings)
            if (id) m_scene->setTransform(id, m_boat.transform);
        const JPH::Vec3 v = bodies.GetLinearVelocity(m_hull);
        m_boatSpeed = v.GetX() * -std::sin(m_boat.yaw) + v.GetZ() * -std::cos(m_boat.yaw);
    }

    void setView(View view) {
        m_follow = false;
        m_view = view;
        camera.minDistance = 1.5f;
        camera.maxDistance = 3000.0f;
        camera.minPitch = glm::radians(-80.0f); // under the water, looking up
        settings.shadowDistance = 220.0f;
        camera.fovY = glm::radians(coastalView() ? 33.f : 50.f);
        switch (view) {

        case View::Channel:
            settings.distanceDetail.blur = settings.distanceDetail.stopMotion = m_reduceTrees = true;
            camera.target = {34, 4.3f, -111};
            camera.distance = 13.f;
            camera.pitch = glm::radians(4.f);
            camera.yaw = glm::radians(-97.f);
            camera.fovY = glm::radians(35.f);
            break;
        case View::Reef:
            camera.target = {-6, 0, -103};
            camera.distance = 158;
            camera.pitch = 1.36f;
            camera.yaw = 3.12f;
            break;
        case View::Strand:
            camera.target = {8, .64f, -111};
            camera.distance = 8;
            camera.pitch = .17f;
            camera.yaw = 1.96f;
            break;
        case View::Lighthouse:
            camera.target = m_lightBase + glm::vec3(0, 10, 0);
            camera.distance = 40;
            camera.pitch = .16f;
            camera.yaw = 2.24f;
            break;
        case View::Buoy:
            camera.target = {kEntrance.x, 1.45f, kEntrance.y};
            camera.distance = 9;
            camera.pitch = .085f;
            camera.yaw = 2.99f;
            break;
        case View::Lagoon:
            camera.target = {3, 8, -107};
            camera.distance = 81;
            camera.pitch = .17f;
            camera.yaw = 3.03f;
            camera.fovY = glm::radians(39.f);
            break;
        case View::Beach:
            camera.target = {10, 4, -102};
            camera.distance = 33;
            camera.pitch = 0.065f;
            camera.yaw = 2.72f;
            break;
        case View::Air:
            camera.target = {0, 0, -107};
            camera.distance = 112;
            camera.pitch = 1.08f;
            camera.yaw = 3.24f;
            break;
        case View::Boat:
            camera.target = {m_boat.position.x, isYacht() ? 3.f : 0.68f, m_boat.position.y};
            camera.distance = isYacht() ? 60.f : m_cruiser ? 21.f : 13.f;
            camera.yaw = 2.06f;
            camera.pitch = 0.32f;
            break;
        case View::Yacht:
            camera.target =
                isYacht() ? glm::vec3(m_boat.position.x, 2.45f, m_boat.position.y) : glm::vec3(84, 2.45f, -352);
            camera.distance = 40.f;
            camera.pitch = glm::radians(14.f);
            camera.yaw = glm::radians(-153.f);
            settings.shadowDistance = 70.f;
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

            camera.target = glm::vec3(m_boat.position.x, -1, m_boat.position.y);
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
    std::unique_ptr<assets::AssetManager> m_manager;
    std::optional<SceneAssets> m_scans;
    std::vector<assets::AssetRef<TextureAsset>> m_maps;
    struct TreeParts {
        InstanceId stem, leaves;
    };
    struct TreeDetail {
        TreeParts full, reduced;
        glm::vec3 crown;
        float scale;
        bool distant = false;
        float motion = 1.f;
        TreeParts middle{};
        float reach = 1.f;
        bool intermediate = false;
        TreeParts active() const { return distant ? reduced : intermediate ? middle : full; }
    };
    bool m_mobileTrees = false;
    int m_middleTrees = 0;
    bool m_reduceTrees = false;
    int m_reducedTrees = 0, m_restingPalms = 0;
    std::vector<TreeDetail> m_trees;
    // Use projected size with a dead band and staggered thresholds. A boat
    // rocking on the boundary should not change an entire row every frame.
    void updateTreeDetail() {
        auto& detail = settings.distanceDetail;
        const float scale = m_reduceTrees ? 0.90f : 1.f;
        // Toggling the bias should restore the baseline even in the hysteresis band.
        const bool resetLod = scale != detail.lodScale;
        detail.lodScale = scale;
        m_reducedTrees = m_middleTrees = 0;
        const float extra = glm::smoothstep(0.5f, 0.75f, settings.renderScale);
        const auto eye = camera.eye();
        const auto forward = glm::normalize(camera.target - eye);
        const float range =
            78.f * std::sqrt(glm::clamp(settings.renderScale, 0.25f, 1.5f)) / std::tan(0.5f * camera.fovY);
        for (auto& tree : m_trees) {
            const auto offset = tree.crown - eye;
            const float depth = glm::dot(offset, forward);
            tree.motion = detail.motion(depth);
            if (!tree.reduced.leaves) continue;
            const float limit = range * tree.scale;
            const float distance = glm::length(offset);
            const float farLimit = limit * glm::mix(1.f, tree.reach, extra);
            const float nearLimit =
                m_mobileTrees ? std::max(14.f + 4.f * extra, limit * (0.31f + 0.11f * extra)) : limit;
            const bool distant = detail.reduced(depth, distance, farLimit, !resetLod && tree.distant);
            const bool mid =
                !distant && m_reduceTrees && tree.middle.leaves &&
                detail.reduced(depth, distance, nearLimit, !resetLod && (tree.intermediate || tree.distant));
            if (distant) ++m_reducedTrees;
            if (mid) ++m_middleTrees;
            if (distant == tree.distant && mid == tree.intermediate) continue;
            const auto show = [&](TreeParts parts, bool on) {
                // Both scrub crowns share the same stem, which stays visible.
                if (tree.reduced.stem) m_scene->setVisible(parts.stem, on);
                m_scene->setVisible(parts.leaves, on);
            };
            show(tree.active(), false);
            tree.distant = distant;
            tree.intermediate = mid;
            show(tree.active(), true);
        }
    }
    struct PalmWind {
        std::size_t tree;
        glm::vec3 at, tint;
        glm::vec4 sway;
        float windLimit = 32;
        bool first = true, resting = false, initialized = false;
        InstanceId activeLeaves{};
        std::size_t grove = 0;
    };
    std::vector<PalmWind> m_palmWind;
    struct Grove {
        glm::vec3 at;
        double next = -1;
        float speed = 0;
    };
    std::vector<Grove> m_groves;
    void groupPalms() {
        std::map<std::pair<int, int>, std::size_t> indices;
        for (auto& palm : m_palmWind) {
            const auto key = std::pair{int(std::floor(palm.at.x / 24.f)), int(std::floor(palm.at.z / 24.f))};
            const auto [it, added] = indices.try_emplace(key, m_groves.size());
            if (added) m_groves.push_back({palm.at});
            palm.grove = it->second;
        }
    }
    // Only distant palms share a gust. Retain the individual response filters
    // and vertex phases between samples and on the approach to a grove.
    float palmSpeed(const PalmWind& palm, bool distant) {
        const auto speedAt = [&](glm::vec3 at) {
            const auto v = m_weather.windAt(at);
            return glm::length(glm::vec2(v.x, v.z));
        };
        if (!distant) return speedAt(palm.at);
        auto& grove = m_groves[palm.grove];
        const double now = m_weather.time();
        if (now >= grove.next) {
            grove.speed = speedAt(grove.at);
            grove.next = now + 0.095 + 0.007 * double(palm.grove % 7);
        }
        return grove.speed;
    }
    // Serein Baths' two response times, applied to the load at each crown.
    // The shader takes the heading from the same wind field as the sea.
    void updatePalmWind(float dt) {
        m_restingPalms = 0;
        const wx::TreeWindResponse response(m_weather, dt);
        for (auto& palm : m_palmWind) {
            const auto& tree = m_trees[palm.tree];
            const auto parts = tree.active();
            const bool changed = palm.activeLeaves != parts.leaves;
            palm.activeLeaves = parts.leaves;
            // Also initialise a newly selected mesh when crossing a LOD boundary at rest.
            if (tree.motion == 0.f) {
                ++m_restingPalms;
                if (!palm.resting || changed) {
                    auto still = palm.sway;
                    still.y = still.z = 0.f;
                    m_scene->setInstanceColor(parts.stem, glm::vec4(1), still);
                    m_scene->setInstanceColor(parts.leaves, glm::vec4(palm.tint, 1), still);
                }
                palm.first = palm.resting = true;
                continue;
            }
            // Initialise every level even behind the camera. Resume from the current wind on re-entry.
            if (m_simulationLod && !m_freeze && !changed && !palm.resting && palm.initialized &&
                !affectsView(palm.at, 10.f)) {
                ++m_heldWind;
                palm.first = true;
                continue;
            }
            palm.resting = false;
            const float speed = std::min(palm.windLimit, palmSpeed(palm, tree.distant));
            auto& sway = palm.sway;
            const auto loads = response.filterLoads({sway.y, sway.z}, speed, palm.first);
            sway.y = loads.x;
            sway.z = loads.y;
            palm.initialized = true;
            palm.first = false;
            auto filtered = sway;
            filtered.y = response.palmBend(sway.y) * tree.motion;
            filtered.z *= tree.motion * (tree.distant ? 0.44f : 1.f);
            m_scene->setInstanceColor(parts.stem, glm::vec4(1), filtered);
            m_scene->setInstanceColor(parts.leaves, glm::vec4(palm.tint, 1), filtered);
        }
    }
    LightId m_sun;
    wx::Weather m_weather{wx::Settings{.seed = 7, .coverage = 0.09f, .evolution = 1.0f}};
    water::WaterDesc m_desc{};
    water::Waves m_waves;
    water::Surface m_surface;
    bool m_made = false;
    Floater m_boat{};
    std::vector<Floater> m_buoys;
    RenderStats m_stats{};

    int m_palms = 0, m_fanPalms = 0;
    WakeId m_yachtWake;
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
    float m_grade = 0.5f;
    float m_murk = 1.0f;
    float m_foam = 1.0f;
    float m_caps = 1.0f;
    float m_fetch = 150000.0f;
    bool m_cruiser = false;
    std::vector<InstanceId> m_cruiserParts;
    InstanceId m_teak, m_scanner, m_spokes;
    std::array<InstanceId, 4> m_needles{};
    std::array<InstanceId, 2> m_breakers{};
    int m_activeBreakers = 0;
    struct SprayFan {
        ParticleSystemId drops, veil;
    };
    std::vector<SprayFan> m_fans;
    struct Chine {
        float rise = 0.f, impact = 0.f, remainder = 0.f;
        int carry = 0;
        Random sample;
    };
    std::array<Chine, 2> m_chines{};
    InstanceId m_strips;
    std::array<InstanceId, 3> m_launchLights{};
    WakeId m_cruiserWake;
    int m_minute = -1; // Manual angles outside the time slider.
    float m_elevation = 40.0f;
    float m_azimuth = 105.0f;
    bool m_clouds = true;
    bool m_night = false;
    InstanceId m_lens{}, m_beam{};
    LightId m_beacon{};
    glm::vec3 m_lightBase{}, m_beaconAxis{};
    bool m_lampsOn = false;
    std::array<bool, Count> m_pressedPads{};
    CruiserMenu m_menu;
    OrbitCamera m_lastView, m_pauseView;
    float m_freeLook = 0, m_runView = 0, m_turnView = 0;
    bool m_helm = false;
    int m_cruiseIndex = 0;
    app::ActionId m_ahead = 0, m_astern = 0, m_port = 0, m_starboard = 0, m_relaunch = 0, m_chase = 0, m_nextCruise = 0;
    bool m_follow = false;
    std::vector<Lamp> m_lamps;
    InstanceId m_bed, m_rocks, m_eastBed, m_eastRocks;
    int m_colonies = 0;
    std::vector<assets::AssetRef<TextureAsset>> m_coastMaps;
    bool m_shores = true;
    // The boat's wake and spray, and the boat under way (a body, an engine, a rudder).
    struct Pose {
        JPH::RVec3 position = JPH::RVec3::sZero();
        JPH::Quat rotation = JPH::Quat::sIdentity();
    };
    WakeId m_wake;
    ParticleSystemId m_spray, m_froth, m_bubbles;
    glm::mat4 m_propPose{1.f};
    Random m_sprayRandom{5749};
    std::array<float, 8> m_dropCarry{};
    float m_sprayDt = 0.f;
    bool m_lensWet = false, m_washEnabled = false;
    ParticleSystemId m_mist;
    std::vector<glm::vec3> m_drops;
    double m_probeBudget = 0;
    std::uint32_t m_sample = 0;
    float m_boatSpeed = 0.0f;  // m/s through the water, along its heading
    double m_trailTime = -1.0; // the section's clock when the wake last moved, and where the boat was then
    glm::vec2 m_trailFrom{0.0f};
    glm::vec2 m_trailHeading{0.f, -1.f};
    float m_turnLoad = 0.f;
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
    std::optional<float> m_launchLevel;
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
