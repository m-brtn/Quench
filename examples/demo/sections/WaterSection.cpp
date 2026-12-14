// Water: a sea around a small island (docs/water.md). The island's beach runs into a lagoon two to three metres deep
// over sand, seagrass and rock, closed by a reef, beyond which the bottom drops away: the water's colour is its depth
// and what lies under it. A pier with a moored boat and three buoys ride the waves the picture shows: they ask
// water::Surface, the same wave field evaluated on the CPU, where the surface is. The sea state (wind, swell,
// choppiness), the water's look and the quality level are the section's controls; views from the beach, from the
// air and out on the open sea. The weather's presets put rain, snow or a thunderstorm over it; at night the moon
// takes the sun's place, and the mounted lamps on the piers and the boat light the water.
//
//
// The island and its rocks are the water's bed (InstanceDesc::waterBed): the waves fade over their shallows, the long
// ones first, foam washes up the beach, and what floats takes the same water (water::Waves::shoals). Under way the
// boat is a body
// in a physics world of its own: quench_physics' Buoyancy holds it on the waves, an engine and a rudder move it, it
// leaves a wake (Scene::addWake) and throws spray at the bow (a particle system); moored it rides the waves where it
// lies, as the buoys do.

#include "BoatYard.h"
#include "Bowrider.h"
#include "Coast.h"
#include "Cruiser.h"
#include "CruiserMenu.h"
#include "Demo.h"
#include "Flamingo.h"
#include "HarbourBoat.h"
#include "Hardwood.h"
#include "KeeperHouse.h"
#include "LightStation.h"
#include "OutKeys.h"
#include "Pier.h"
#include "QuayCafe.h"
#include "Reef.h"

#include <quench/assets/AssetManager.h>
#include <quench/physics/Buoyancy.h>
#include <quench/physics/PhysicsWorld.h>
#include <quench/render/Daylight.h>
#include <quench/render/SceneAssets.h>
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
#include <map>
#include <memory>
#include <vector>

namespace demo {
namespace {

using namespace quench;
using namespace quench::render;
namespace wx = quench::weather;

enum class View : int {
    Lagoon,
    Beach,
    Air,
    Pier,
    OpenSea,
    Low,
    Under,
    Island,
    Lighthouse,
    Spit,
    Cay,
    Keys,
    Reef,
    Sound,
    Street,
    Yacht,
    Palms,
    Eelgrass,
    Quay,
    Count
};
constexpr std::array<const char*, std::size_t(View::Count)> kViewNames{
    "Over the lagoon", "On the beach",    "From the air", "At the pier",   "Open sea",
    "Into the sun",    "Under the water", "Island town",  "Lighthouse",    "Sand spit",
    "Coral beach",     "Over the keys",   "Patch reefs",  "Eastern sound", "Coral Key lane",
    "Anchored yacht",  "Outer palms",     "Eelgrass",     "Quay road"};
constexpr std::array<std::string_view, std::size_t(View::Count)> kViewIds{
    "lagoon", "beach", "air",  "pier",  "sea",    "low",   "under", "island",   "lighthouse", "spit",
    "cay",    "keys",  "reef", "sound", "street", "yacht", "palms", "eelgrass", "quay"};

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
constexpr std::array<SkyPreset, 10> kSkies{{
    {"Fair", "fair", 0.09f, wx::CloudType::Cumulus, 0.15f, 0.0f, 0.0f, 15.0f, 0.0f, 0.0f},
    {"Clear", "clear", 0.0f, wx::CloudType::Cumulus, 0.15f, 0.0f, 0.3f, 15.0f, 0.0f, 0.0f},
    {"Cloudy", "cloudy", 0.45f, wx::CloudType::Towering, 0.3f, 0.0f, 0.2f, 15.0f, 0.2f, 0.0f},
    {"Overcast", "overcast", 1.0f, wx::CloudType::Stratus, 0.1f, 0.0f, 0.0f, 15.0f, 0.2f, 0.0f},
    {"Rain", "rain", 1.0f, wx::CloudType::Stratus, 0.1f, 1.0f, 0.0f, 15.0f, 0.4f, 0.0f},
    {"Thunderstorm", "storm", 0.9f, wx::CloudType::Cumulonimbus, 0.2f, 1.0f, 0.0f, 15.0f, 0.7f, 0.12f},
    {"Snow", "snow", 1.0f, wx::CloudType::Stratus, 0.1f, 1.0f, 0.0f, -4.0f, 0.3f, 0.0f},
    {"Trade winds", "trades", 0.139f, wx::CloudType::Stratus, 0.47f, 0.f, 0.62f, 25.f, 0.34f, 0.f, 910.f, 3800.f},
    {"Moonlit storm", "tempest", 0.88f, wx::CloudType::Cumulonimbus, 0.1f, 0.85f, 0.0f, 12.0f, 0.7f, 0.12f},
    // Keep the few clouds small in the low morning view. The fog hugs the water independently.
    {"Sea mist", "mist", 0.0065f, wx::CloudType::Stratus, 0.08f, 0.f, 0.f, 18.f, 0.08f, 0.f, 2850.f, 4200.f},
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
    float coral = 0.f;   // cover on submerged ridges
    float rock = 0.0f;   // 0..1: an outcrop of the seabed
    float coast = 0.0f;  // the distance from the island's middle the profile was read at (m)
};

constexpr glm::vec2 kHill(-125, -48);
constexpr glm::vec2 kHouse(-114, -50);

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
    // A sheltered landing between two spurs, cut back by a cove on the far side.
    // Fade their relief out inside the reef so the deep water retains its spectrum.
    const auto lobe = [&](glm::vec2 centre, glm::vec2 extent) {
        const auto d = (p - centre) / extent;
        const float k = glm::max(0.f, 1.f - glm::dot(d, d));
        return k * k;
    };
    if (r < 205.f) {
        g.coast += 40.f * lobe({48, 84}, {97, 77}) - 48.f * lobe({-116, -87}, {74, 83}) -
                   33.f * lobe({119, -64}, {76, 68}) - 36.f * lobe({-75, 110}, {68, 73}) +
                   18.f * lobe({65, -94}, {55, 66}) + 19.f * lobe({-142, 27}, {47, 69});
    }
    // The lee spit hooks back around the tidal pool. On the weather side
    // weaker beds have washed out between the limestone ribs.
    if (p.y > -170.f && p.y < 55.f && std::abs(p.x) > 87.f && std::abs(p.x) < 202.f) {
        const float reach = glm::smoothstep(-170.f, -141.f, p.y) * (1.f - glm::smoothstep(8.f, 55.f, p.y)) *
                            (1.f - glm::smoothstep(175.f, 202.f, std::abs(p.x)));
        const float waterline = 1.f - glm::smoothstep(20.f, 51.f, std::abs(g.coast - 122.f));
        const float edge = glm::smoothstep(p.x < 0 ? 102.f : 90.f, p.x < 0 ? 111.f : 101.f, std::abs(p.x));
        const float wear = (fbm(p / 13.f, 3) - 0.5f) * 6.5f;
        const float cut = p.x < 0 ? -18.f * lobe({-116, -126}, {23, 25}) + 22.f * lobe({-136, -106}, {22, 23}) -
                                        22.f * lobe({-153, -91}, {26, 21}) + 18.f * lobe({-146, -66}, {17, 23}) -
                                        17.f * lobe({-156, -44}, {25, 16}) + 11.f * lobe({-137, -23}, {22, 15})
                                  : 20.f * lobe({117, -97}, {29, 22}) - 16.f * lobe({145, -82}, {29, 22}) +
                                        16.f * lobe({151, -56}, {25, 22}) - 14.f * lobe({162, -32}, {28, 18});
        g.coast += reach * edge * waterline * (cut + wear);
        if (p.x > 100 && p.y < -62) {
            // Sample a curving ridge. The last tongue trails off just above the wash.
            const glm::vec2 root(144, -79), tip(111, -122), elbow(168, -136);
            float dist = 100.f;
            glm::vec2 a = root;
            for (int j = 1; j <= 12; ++j) {
                const float t = float(j) / 12.f;
                const auto b = glm::mix(glm::mix(root, elbow, t), glm::mix(elbow, tip, t), t);
                const auto d = b - a;
                const float f = glm::clamp(glm::dot(p - a, d) / glm::dot(d, d), 0.f, 1.f);
                const float u = t - (1.f - f) / 12.f;
                const float radius = 12.8f - 10.9f * u + 0.88f * std::sin(u * 14.f);
                dist = std::min(dist, glm::length(p - a - f * d) - radius);
                a = b;
            }
            const float bank = 122.f + 1.24f * dist + wear;
            const float taper = reach * glm::smoothstep(100.f, 110.f, p.x) * (1.f - glm::smoothstep(-78.f, -62.f, p.y));
            g.coast -= taper * glm::max(0.f, g.coast - bank);
        }
    }
    // Break the offshore rim into shoals with deeper passages between them.
    const float rim = glm::smoothstep(-52.f, 64.f, p.y) * glm::smoothstep(278.f, 339.f, g.coast) *
                      (1.f - glm::smoothstep(421.f, 560.f, g.coast));
    g.coast += rim * (102.f * lobes + cusps * 3.f);
    float h = profile(g.coast);
    if (p.y > 40.f && p.y < 1330.f) {
        const float side = p.x - island::axisAt(p.y);
        const float coast = std::min(142.f + 23.f * lobes - std::abs(side), 1190.f - p.y);
        const float shoal = glm::smoothstep(80.f, 188.f, p.y) * (1.f - glm::smoothstep(1110.f, 1280.f, p.y));
        const float margin = glm::smoothstep(101.f, 139.f, std::abs(side));
        const float edge = coast + margin * shoal * (cusps * 1.7f + 10.f * std::sin(p.y * 0.058f + side * 0.11f));
        const float bank = glm::mix(island::grade, h, glm::smoothstep(-16.f, 52.f, -coast));
        // A reef flat cut by channels on the east, a deeper passage to
        // the west. The back lots stay on the original building grade.
        // A broad sand apron changes slope gradually. Small coves wash
        // out before the start of the outer channel.
        const float offshore = std::max(0.f, -glm::mix(edge, coast, glm::smoothstep(4.f, 63.f, -coast)));
        const float flow = fbm(p / glm::vec2(88, 136), 4);
        const float width = (side > 0 ? 244.f : 164.f) * (1.41f - 0.8f * flow);
        const float slope = glm::smoothstep(0.f, width, offshore);
        const float sound = side > 0 ? 3.1f + flow * 6.f : 9.3f + flow * 9.1f;
        const float depth = 0.105f + 0.026f * std::min(offshore, 62.f) + slope * sound;
        const float apron = glm::mix(-depth, island::grade, glm::smoothstep(-1.6f, 11.5f, edge));
        const float extent = side > 0 ? 576.f : 329.f;
        const float zone = shoal * (1.f - glm::smoothstep(extent * 0.66f, extent, -edge));
        h = glm::mix(h, glm::mix(bank, apron, zone), glm::smoothstep(40.f, 88.f, p.y));
        // Branching spurs on the shelf divided by sand channels. Save
        // the growth mask with the bed so the pigment follows its relief.
        if (h < -0.75f && h > -14.f && zone > 0.f) {
            const auto v = p + glm::vec2(16, -12) * (fbm(p / 24.f, 3) - 0.5f);
            const auto q = glm::vec2(v.x + v.y * 0.49f, v.y - v.x * 0.49f);
            const float fan = fbm(q / glm::vec2(31.f, 16.f), 3);
            const float spur = 1.f - glm::smoothstep(0.018f, 0.154f, std::abs(fan - 0.52f));
            const float colony = glm::smoothstep(0.37f, 0.61f, fbm(v / 53.f + glm::vec2(2, 7), 3));
            const float growth = zone * glm::smoothstep(0.75f, 1.9f, -h) * (1.f - glm::smoothstep(6.7f, 14.f, -h));
            g.coral = growth * colony * (0.23f + 0.77f * spur);
            h += std::min(-h - 0.67f, 0.53f - h * 0.32f) * g.coral;
        }
    }
    const float streets = (1.f - glm::smoothstep(97.f, 113.f, std::abs(p.x))) * glm::smoothstep(-104.f, -89.f, p.y);
    if (p.y < 105.f) h = glm::mix(h, island::grade, streets);
    // Taper the dredged apron into both natural beaches beyond the last seawall.
    const float end = glm::clamp(p.x, -102.f, 90.f);
    if (p.y < -82 && island::waterfront(end) && std::abs(p.x - end) < 12.f) {
        const float apron = 1.f - glm::smoothstep(0.f, 12.f, std::abs(p.x - end));
        const float edge = island::setback(end);
        h = glm::mix(h, glm::mix(-1.32f, 1.52f, glm::smoothstep(edge + 2, edge + 8, p.y)),
                     apron * glm::smoothstep(edge - 17, edge - 4, p.y) * (1.f - glm::smoothstep(-89.f, -82.f, p.y)));
    }
    if (h > 0.4f) {
        const float west = glm::smoothstep(101.f, 125.f, -p.x);
        h += west * (4.f + 1.9f * fbm(p / 16.f, 3)) * glm::smoothstep(0.65f, 3.8f, h);
        h = glm::mix(7.f, h, glm::smoothstep(12.f, 25.f, glm::length(p - glm::vec2(-120, -49))));
    } else if (h < -0.4f) {
        const float under = glm::smoothstep(0.4f, 1.2f, -h);
        h += 0.14f * (valueNoise(p / 4.3f) - 0.5f) * under;
        // Rock in the lagoon, more of it along the reef; it stays under the water.
        const float reef = 1.0f - glm::smoothstep(18.0f, 46.0f, std::abs(g.coast - 360.0f));
        const float mask = fbm(p / 36.0f + glm::vec2(19.0f, 4.0f), 3) + 0.16f * reef;
        g.rock = glm::smoothstep(0.6f, 0.72f, mask) * (1.0f - glm::smoothstep(8.0f, 16.0f, -h));
        h += std::min(0.8f * g.rock * (1.f - g.coral), std::max(-h - 0.35f, 0.0f));
    }
    // A scoured channel behind the sand bar.
    if (p.x > 96 && p.x < 160 && p.y < -82 && p.y > -138 && h < 0) {
        const float pool = lobe({122, -109}, {27, 20});
        h -= pool * (0.62f + 0.53f * fbm(p / 7.f, 2)) * glm::smoothstep(0.f, 0.42f, -h);
        g.rock *= 1.f - pool;
    }
    // Swash cuts shallow runnels between the higher tongues of dry sand.
    // Keep the deep lagoon, dredged channel and the inhabited plateau fixed.
    if (std::abs(p.x) > 99.f && std::abs(p.x) < 178 && p.y > -145 && p.y < 10 && h > -1.7f && h < 7.f) {
        const float reach = glm::smoothstep(100.f, 111.f, std::abs(p.x)) *
                            (1.f - glm::smoothstep(165.f, 178.f, std::abs(p.x))) *
                            glm::smoothstep(-145.f, -132.f, p.y) * (1.f - glm::smoothstep(-12.f, 10.f, p.y));
        const auto q = p + glm::vec2(4.5f, -3.3f) * valueNoise(p / 11.f);
        const float bar = fbm(q / glm::vec2(9.4f, 5.1f), 3) - 0.47f;
        const float scour = fbm(q / glm::vec2(2.4f, 5.7f), 2) - 0.5f;
        const float ridges = glm::smoothstep(0.06f, 0.64f, h);
        const float toe = glm::smoothstep(0.35f, 1.3f, h);
        const float steep = p.x < 0 ? 1.f : 0.f;
        h += reach * glm::smoothstep(-1.7f, -0.46f, h) * (1.f - glm::smoothstep(3.f, 7.f, h)) *
             (bar * (0.39f + 0.69f * ridges + steep * toe) + scour * (0.15f + 0.32f * ridges));
    }
    // On the southern rim small colonies encrust the exposed limestone. Leave
    // the navigation channel, beach runnels and rock-free sand open.
    if (p.y < 120.f && h < -0.8f && h > -7.f && g.rock > 0.f) {
        const float hard = g.rock * glm::smoothstep(0.8f, 1.7f, -h) * (1.f - glm::smoothstep(4.f, 7.f, -h));
        const float cover = glm::smoothstep(0.4f, 0.69f, fbm(p / 18.f + glm::vec2(4, 11), 3));
        g.coral = std::max(g.coral, hard * cover * (1.f - glm::smoothstep(65.f, 120.f, p.y)));
    }
    g.height = h;
    return g;
}

float seaFloor(glm::vec2 p) { return island::seabed(p, groundAt(p).height); }

// The same irregular beds drive the close leaves and the distant silt.
constexpr std::array kBeds{glm::vec2(20, -162), glm::vec2(13, -146), glm::vec2(122, -109), glm::vec2(52, -188),
                           glm::vec2(84, -352)};
float bedCover(glm::vec2 p) {
    float distance2 = 81.f;
    for (const auto& centre : kBeds) {
        const auto d = p - centre;
        distance2 = std::min(distance2, glm::dot(d, d));
    }
    if (distance2 >= 81.f) return 0.f;
    const float channel = fbm(p / glm::vec2(4.7f, 2.6f), 3);
    return (1.f - glm::smoothstep(18.f, 81.f, distance2)) * glm::smoothstep(0.235f, 0.51f, channel);
}

// The ground's colour (linear) and, in alpha, how much grass grows there: sand and, under the water, sand, seagrass
// and rock. The sand surface (shaders/sand.hlsl) draws the grass with a ragged edge from the alpha and adds what is
// finer than a texel; without it (`baked`) the grass is blended in here.
glm::vec4 groundColor(glm::vec2 p, const Ground& g, bool baked) {
    const float mottle = valueNoise(p / 6.0f);
    const float fine = valueNoise(p / 1.7f);
    const float coral = glm::smoothstep(97.f, 118.f, p.x) * (1.f - glm::smoothstep(-97.f, -50.f, p.y));
    const auto sand = glm::mix(glm::vec3(0.5f, 0.405f, 0.26f), glm::vec3(0.84f, 0.785f, 0.663f), coral) *
                      (0.9f + 0.14f * mottle + 0.06f * fine);
    if (g.height > 0.0f) {
        const float line = 2.05f + 2.15f * (fbm(p / 10.0f, 3) - 0.5f);
        const float grown = std::max(glm::smoothstep(line - 0.7f, line + 0.7f, g.height),
                                     glm::smoothstep(1.2f, 1.61f, g.height) * 0.82f);
        if (!baked) return {sand, grown};
        const glm::vec3 grass = glm::mix(glm::vec3(0.07f, 0.13f, 0.035f), glm::vec3(0.17f, 0.22f, 0.07f),
                                         fbm(p / 9.0f + glm::vec2(5.0f, 2.0f), 2));
        return {glm::mix(sand, grass, glm::smoothstep(0.3f, 0.7f, grown)), 0.0f};
    }
    const float littoral = glm::smoothstep(91.f, 125.f, std::abs(p.x)) * (1.f - glm::smoothstep(1.8f, 3.8f, -g.height));
    const auto bed = glm::mix(glm::vec3(0.58f, 0.52f, 0.38f), glm::vec3(0.48f, 0.415f, 0.298f), littoral) *
                     (0.9f + 0.16f * mottle + littoral * 0.19f * (fine - 0.5f));
    const glm::vec3 rock = glm::mix(glm::vec3(0.07f, 0.065f, 0.055f), glm::vec3(0.16f, 0.14f, 0.11f), fine);
    // Seagrass in meadows where the lagoon is deep enough, not on rock.
    const float inlet = glm::smoothstep(98.f, 110.f, p.x) * (1.f - glm::smoothstep(137.f, 151.f, p.x)) *
                        glm::smoothstep(-125.f, -118.f, p.y) * (1.f - glm::smoothstep(-100.f, -90.f, p.y));
    const float eelgrass =
        inlet * glm::smoothstep(0.45f, 0.78f, -g.height) * glm::smoothstep(0.49f, 0.66f, fbm(p / glm::vec2(11, 5), 3));
    const float shoal = littoral * glm::smoothstep(0.44f, 1.52f, -g.height) *
                        glm::smoothstep(0.47f, 0.68f, fbm(p / 17.f + glm::vec2(32, -9), 3) + 0.12f * (fine - 0.5f));
    const float meadow =
        std::max(std::max(eelgrass, shoal), glm::smoothstep(0.52f, 0.6f, fbm(p / 52.0f + glm::vec2(41.0f, 13.0f), 3)) *
                                                glm::smoothstep(1.2f, 2.0f, -g.height) * (0.75f + 0.25f * fine));
    const glm::vec3 grass = glm::mix(glm::vec3(0.02f, 0.05f, 0.02f), glm::vec3(0.05f, 0.1f, 0.04f), mottle);
    const auto bare = glm::mix(bed, glm::vec3(0.745f, 0.755f, 0.65f) * (0.86f + 0.19f * mottle), coral);
    const float cover =
        bedCover(p) * glm::smoothstep(0.55f, 1.1f, -g.height) * (1.f - glm::smoothstep(5.5f, 7.5f, -g.height));
    const float growth = std::max(cover, meadow * (1.f - 0.81f * coral)) * (1.f - g.rock);
    const auto base = glm::mix(bare, rock, g.rock);
    if (!baked) return {base, growth};
    return {glm::mix(base, grass, growth * 0.92f * (1.f - g.coral)), 0.f};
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

// Within the fine grid, seat small details on the same triangles that are drawn.
// Sampling the continuous profile between grid vertices can leave them hanging in air.
constexpr int kDivisions = 3;
bool nearStrand(glm::vec2 p) { return std::abs(p.x) >= 95 && std::abs(p.x) < 180 && p.y >= -150 && p.y < 15; }
float strandHeight(glm::vec2 p) {
    const float step = nearStrand(p) ? kFineCell / kDivisions : kFineCell;
    const glm::vec2 cell = glm::floor(p / step) * step;
    const auto f = (p - cell) / step;
    const auto x = glm::vec2(step, 0), z = glm::vec2(0, step);
    const float b = groundAt(cell + x).height, c = groundAt(cell + z).height;
    if (f.x + f.y <= 1.f) return (1.f - f.x - f.y) * groundAt(cell).height + f.x * b + f.y * c;
    return (f.x + f.y - 1.f) * groundAt(cell + x + z).height + (1.f - f.y) * b + (1.f - f.x) * c;
}

// The side of the square the ground's colour texture covers (m).
constexpr float kTextureSpan = 1280.0f;
constexpr int kTextureSize = 1024;

MeshData groundMesh(const std::array<island::Bluff, 2>& bluffs) {
    MeshData mesh;
    const int half = kFine + kCoarse, side = kGroundSide;
    // Continue north at six metres per row along the inhabited key.
    // The open sea beyond it can use the coarse grid again.
    constexpr int extra = 142, rows = kGroundSide + extra;
    const auto north = [](int j) {
        if (j <= kFine) return gridPosition(j);
        if (j <= kFine + extra) return kFine * kFineCell + float(j - kFine) * 6.f;
        const auto d = gridPosition(j - extra);
        return d + extra * 6.f * (kGroundRadius - d) / (kGroundRadius - kFine * kFineCell);
    };
    std::vector<Ground> heights(std::size_t(side) * std::size_t(rows));
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < side; ++i)
            heights[std::size_t(j * side + i)] = groundAt({gridPosition(i - half), north(j - half)});
    const auto at = [&](int i, int j) {
        return heights[std::size_t(std::clamp(j, 0, rows - 1) * side + std::clamp(i, 0, side - 1))].height;
    };
    // Include both refined strips in the initial allocation. Appending
    // the first strip would otherwise reallocate the entire island.
    constexpr int nx = 34 * kDivisions, nz = 66 * kDivisions;
    constexpr auto stripVertices = std::size_t(nx + 1) * (nz + 1);
    constexpr auto extraCells = std::size_t(nx) * nz - (nx / kDivisions) * (nz / kDivisions);
    mesh.vertices.reserve(heights.size() + bluffs.size() * stripVertices);
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < side; ++i) {
            const float x = gridPosition(i - half), z = north(j - half);
            const float dx = gridPosition(std::min(i + 1, side - 1) - half) - gridPosition(std::max(i - 1, 0) - half);
            const float dz = north(std::min(j + 1, rows - 1) - half) - north(std::max(j - 1, 0) - half);
            const glm::vec3 normal = glm::normalize(
                glm::vec3(-(at(i + 1, j) - at(i - 1, j)) / dx, 1.0f, -(at(i, j + 1) - at(i, j - 1)) / dz));
            mesh.vertices.push_back({{x, at(i, j), z},
                                     normal,
                                     {x / kTextureSpan + 0.5f, z / kTextureSpan + 0.5f},
                                     glm::vec4(1, 1, 1, 1.f - heights[std::size_t(j * side + i)].coral),
                                     glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)});
        }
    mesh.indices.reserve((std::size_t(side - 1) * (rows - 1) + bluffs.size() * extraCells) * 6);
    for (int j = 0; j + 1 < rows; ++j)
        for (int i = 0; i + 1 < side; ++i) {
            const auto a = std::uint32_t(j * side + i), b = a + 1, c = a + std::uint32_t(side), d = c + 1;
            const auto corner = mesh.vertices[a].position;
            if (nearStrand({corner.x + kFineCell * 0.5f, corner.z + kFineCell * 0.5f})) continue;
            mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
        }
    // Refine only the beaches. The outer row follows the existing coarse
    // triangles exactly where the two resolutions meet.
    for (const auto& bluff : bluffs) {
        const float x0 = bluff.origin.x < 0 ? -180.f : 95.f;
        constexpr float cell = kFineCell / kDivisions;
        const auto base = std::uint32_t(mesh.vertices.size());
        for (int j = 0; j <= nz; ++j)
            for (int i = 0; i <= nx; ++i) {
                const glm::vec2 p{x0 + i * cell, -150.f + j * cell};
                const Ground sample = groundAt(p);
                float h = sample.height;
                if (i == 0 || i == nx || j == 0 || j == nz) {
                    const glm::vec2 a = glm::floor(p / kFineCell) * kFineCell;
                    const auto delta = (p - a) / kFineCell;
                    h = glm::mix(groundAt(a).height, groundAt(a + glm::vec2(kFineCell, 0)).height, delta.x) +
                        (groundAt(a + glm::vec2(0, kFineCell)).height - groundAt(a).height) * delta.y;
                }
                const glm::vec3 pos{p.x, h, p.y};
                mesh.vertices.push_back({pos, island::up, p / kTextureSpan + 0.5f,
                                         glm::vec4(glm::vec3(bluff.light(pos)), 1.f - sample.coral),
                                         glm::vec4(1, 0, 0, 1)});
            }
        const auto stride = std::uint32_t(nx + 1);
        for (int j = 0; j <= nz; ++j)
            for (int i = 0; i <= nx; ++i) {
                const auto k = base + std::uint32_t(j) * stride + i;
                const auto dx =
                    mesh.vertices[i == nx ? k : k + 1].position - mesh.vertices[i == 0 ? k : k - 1].position;
                const auto dz =
                    mesh.vertices[j == nz ? k : k + stride].position - mesh.vertices[j == 0 ? k : k - stride].position;
                mesh.vertices[k].normal = glm::normalize(glm::cross(dz, dx));
                if (i < nx && j < nz)
                    mesh.indices.insert(mesh.indices.end(), {k, k + stride, k + 1, k + 1, k + stride, k + stride + 1});
            }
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

// Coarse colour and elevation seen in the cruiser glazing. Each texel covers two metres.
// Alpha holds height above sea level in eighths of a metre.
Result<TextureId> coastReflection(Scene& scene, const island::Waterfront& town) {
    using glm::vec2;
    using glm::vec3;
    constexpr int width = 320, height = 683;
    constexpr vec2 origin(-192, -152);
    std::vector<std::byte> pixels(width * height * 4);
    const auto write = [&](int x, int z, float top, const vec3& tint) {
        auto* pixel = pixels.data() + (z * width + x) * 4;
        const auto level = std::byte(int(std::clamp(top * 8.f, 0.f, 255.f)));
        if (level <= pixel[3]) return;
        for (int k = 0; k < 3; ++k) pixel[k] = std::byte(int(255 * glm::clamp(tint[k], 0.f, 1.f)));
        pixel[3] = level;
    };
    for (int z = 0; z < height; ++z)
        for (int x = 0; x < width; ++x) {
            const float h = groundAt(origin + vec2(2 * x + 1, 2 * z + 1)).height;
            if (h > 0) write(x, z, h, h < 1.3f ? vec3(0.66f, 0.56f, 0.39f) : vec3(0.15f, 0.19f, 0.065f));
        }
    const auto stamp = [&](vec2 at, vec2 half, float top, vec3 tint, bool crown) {
        const vec2 lo = (at - half - origin) * 0.5f, hi = (at + half - origin) * 0.5f;
        for (int z = std::max(0, int(lo.y)); z < height && z < hi.y; ++z)
            for (int x = std::max(0, int(lo.x)); x < width && x < hi.x; ++x) {
                const auto d = (origin + vec2(2 * x + 1, 2 * z + 1) - at) / half;
                const float f = crown ? 1.f - glm::dot(d, d) : 1.f;
                if (f > 0) write(x, z, top * (0.72f + 0.28f * f), tint * (0.62f + 0.38f * f));
            }
    };
    for (const auto& b : town.footprints) stamp(b.at, b.half, b.top, b.tint, false);
    for (const auto& g : town.gardens)
        stamp(g.at, vec2(g.scale * (g.palm ? 3.2f : 4.3f)), g.h + g.scale * (g.palm ? 12.f : 8.f),
              g.palm ? vec3(0.14f, 0.19f, 0.06f) : vec3(0.057f, 0.118f, 0.046f), true);
    return scene.addTexture(
        {.width = width, .height = height, .pixels = pixels, .srgb = false, .name = "coastal skyline"});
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

// Intersect a bundle of fracture planes, then chip away at the exposed
// edges. Keep the high resolution mesh for the outcrops in the channel.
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

// Lay armour stone down the bank, then pack the gaps with smaller fragments.
// Distances for packing are in metres along and down the slope.
int riprap(MeshData& mesh, const island::Waterfront::Rim& rim, const std::array<MeshData, 6>& chips) {
    using namespace glm;
    Random rng{8713u + std::uint32_t(std::abs(rim.front().x) * 73)};
    constexpr int steps = island::Waterfront::quaySteps;
    constexpr float run = 4.52f;
    const float width = rim.back().x - rim.front().x;
    const auto surface = [&](vec2 p) {
        const float u = clamp(p.x / width, 0.f, 1.f) * steps;
        const int j = std::min(int(u), steps - 1);
        const vec3 lip = mix(rim[j], rim[j + 1], u - j);
        const float bulge = 0.70f * (valueNoise(vec2(lip.x * 0.63f, 3.2f)) - 0.5f);
        return lip - vec3(0, 2.46f, 3.8f + bulge) * (p.y / run);
    };
    // Broken limestone in the deep crevices. Keep the top edge flush.
    constexpr int columns = steps * 6, rows = 22;
    const auto first = std::uint32_t(mesh.vertices.size());
    for (int i = 0; i <= rows; ++i) {
        for (int j = 0; j <= columns; ++j) {
            const float relief = i == 0 ? 0.f : rng.uniform(-0.09f, 0.055f);
            const vec3 p = surface({width * j / columns, run * i / rows}) + island::up * relief;
            const vec3 tint = vec3(0.126f, 0.108f, 0.082f) * (1.f + 5.9f * relief);
            const vec3 n = normalize(vec3(rng.uniform(-0.49f, 0.49f), 1, rng.uniform(-1.f, -0.22f)));
            mesh.vertices.push_back({p, n, {}, vec4(tint, 1)});
            if (i < rows && j < columns) island::join(mesh, first + i * (columns + 1) + j, columns + 1);
        }
    }

    struct Stone {
        vec2 centre;
        float radius;
    };
    std::vector<Stone> laid;
    for (float size : {0.64f, 0.37f, 0.22f, 0.127f}) {
        const int attempts = int(3.f * width * run / (size * size));
        for (int i = 0; i < attempts; ++i) {
            const float r = size * rng.uniform(0.72f, 1.24f);
            const vec2 p{rng.uniform(0.49f * r, width - 0.49f * r), rng.uniform(0.54f * r, 3.64f)};
            if (r > 0.33f + 0.49f * p.y) continue;
            const auto occupied = [&](const Stone& rock) {
                const vec2 delta = rock.centre - p;
                const float limit = 0.79f * rock.radius + 0.64f * r;
                return dot(delta, delta) < limit * limit;
            };
            if (std::any_of(laid.begin(), laid.end(), occupied)) continue;
            laid.push_back({p, r});
            const auto& chip = chips[rng.next() % chips.size()];
            const vec3 dims = r * vec3(rng.uniform(0.92f, 1.35f), rng.uniform(0.51f, 1.03f), rng.uniform(0.78f, 1.11f));
            const vec3 centre = surface(p) + island::up * (r * rng.uniform(-0.13f, 0.14f));
            const auto transform = glm::rotate(placed(centre), rng.uniform(-0.94f, -0.08f), vec3(1, 0, 0));
            const auto base = mesh.vertices.size();
            const float tint = rng.uniform(0.52f, 1.15f) * mix(0.64f, 1.f, smoothstep(0.13f, 0.41f, r));
            append(mesh, chip, transform * placed(vec3(0), dims, rng.uniform(0, 6.28f)), vec3(tint));
            for (std::size_t k = 0; k < chip.vertices.size(); ++k)
                mesh.vertices[base + k].color *= chip.vertices[k].color;
        }
    }
    return int(laid.size());
}

// One linear tile, sampled at two independent scales. RG stores signed
// aggregate slopes, B the colour of the exposed rock and A the depth of
// branching cracks. Wrap the splats themselves, including across corners.
Result<TextureId> roadMix(Scene& scene) {
    constexpr int size = 1024;
    const auto index = [](int x, int y) { return (x & (size - 1)) + size * (y & (size - 1)); };
    struct Grain {
        float height, tint, depth;
    };
    std::vector<Grain> bed(size * size);
    Random rng{451176u};
    for (auto& g : bed) {
        g.height = rng.uniform(-0.19f, 0.19f);
        g.tint = rng.uniform(0.17f, 0.50f);
    }
    // Crushed, rolled rock. Each piece has a tilted top facet, clipped
    // corners and a much steeper shoulder where it meets the tar.
    for (int k = 0; k < 73000; ++k) {
        const int x = int(rng.next() % size), y = int(rng.next() % size);
        const float u = rng.uniform(), r = 1.15f + 6.6f * u * u;
        const float a = rng.uniform(0, 6.283f), c = std::cos(a) / r, s = std::sin(a) / r;
        const float squeeze = rng.uniform(1.05f, 2.38f), lift = rng.uniform(0.26f, 1.04f) + 0.085f * r;
        const float tilt = rng.uniform(-0.5f, 0.5f), tint = rng.uniform(0.32f, 0.86f);
        const int reach = int(r) + 1;
        for (int j = -reach; j <= reach; ++j)
            for (int i = -reach; i <= reach; ++i) {
                const float f = c * i + s * j, g = (c * j - s * i) * squeeze;
                const float edge =
                    std::max({std::abs(f), std::abs(g), 0.74f * std::abs(f + g), 0.65f * std::abs(f - g)});
                if (edge > 1.f) continue;
                auto& p = bed[index(x + i, y + j)];
                const float h = lift * (1.f + tilt * f - 1.87f * std::max(0.f, edge - 0.54f)) + 0.34f * p.height;
                if (h > p.height) {
                    p.height = h;
                    p.tint = tint + 0.57f * (p.tint - 0.42f) - 0.25f * edge * edge;
                }
            }
    }
    // Fractures propagate in short runs, then change heading. Narrow
    // secondary cracks start at the actual tip of a parent segment.
    const auto fault = [&](auto&& self, glm::vec2 p, float heading, int steps, float width, int forks) -> void {
        for (int k = 0; k < steps; ++k) {
            heading += rng.uniform(-0.34f, 0.34f);
            const float span = rng.uniform(3.f, 16.f);
            const float a = heading + rng.uniform(-0.34f, 0.34f);
            const glm::vec2 dir(std::cos(a), std::sin(a));
            const float r = width * std::min(1.f, (steps - k) * 0.13f) * rng.uniform(0.64f, 1.26f);
            for (int i = 0; i < int(span); ++i) {
                p += dir;
                const glm::vec2 at = p + glm::vec2{rng.uniform(-0.52f, 0.52f), rng.uniform(-0.52f, 0.52f)};
                const int reach = int(r * 2.7f) + 1;
                for (int y = int(at.y) - reach; y <= int(at.y) + reach; ++y)
                    for (int x = int(at.x) - reach; x <= int(at.x) + reach; ++x) {
                        auto& g = bed[index(x, y)];
                        const float d = glm::length(glm::vec2(x, y) - at);
                        const float cut = 0.73f * (1.f - glm::smoothstep(0.21f * r, 1.04f * r + 0.44f, d)) +
                                          0.27f * (1.f - glm::smoothstep(r, 2.7f * r + 0.46f, d));
                        g.depth = std::max(g.depth, cut * std::min(1.f, 1.5f * r));
                    }
            }
            if (forks && rng.uniform() < 0.084f) {
                const float side = rng.uniform() < 0.5f ? -1.f : 1.f;
                const float turn = side * rng.uniform(0.63f, 1.43f);
                self(self, p, heading + turn, 9 + int(rng.next() % 28), r * 0.52f, forks - 1);
            }
        }
    };
    for (int k = 0; k < 8; ++k) {
        const glm::vec2 start{rng.uniform(0, size), rng.uniform(0, size)};
        const float angle = rng.uniform(0, 6.283f);
        const int length = 24 + int(rng.next() % 63);
        const float width = rng.uniform(0.49f, 1.27f);
        fault(fault, start, angle, length, width, 2);
        fault(fault, start, angle + 3.14f, length / 2, width * 0.83f, 1);
    }
    std::vector<std::byte> pixels(size * size * 4);
    const auto pack = [](float v) { return std::byte(int(glm::clamp(v, 0.f, 1.f) * 255.f + 0.5f)); };
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const auto& g = bed[index(x, y)];
            auto* out = pixels.data() + index(x, y) * 4;
            out[0] = pack(0.5f + 0.28f * (bed[index(x - 1, y)].height - bed[index(x + 1, y)].height));
            out[1] = pack(0.5f + 0.28f * (bed[index(x, y - 1)].height - bed[index(x, y + 1)].height));
            out[2] = pack(g.tint + 0.082f * (g.height - 0.53f));
            out[3] = pack(g.depth);
        }
    return scene.addTexture(
        {.width = size, .height = size, .pixels = pixels, .srgb = false, .name = "crushed stone and fractures"});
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

// Upload each spatial cell independently so the camera and every shadow cascade can
// reject it. A triangle belongs to one cell. Its complete vertices define the bounds,
// even where a long roof, road or wire crosses the nominal cell boundary.
Result<void> addBlocks(Scene& scene, const MeshData& source, MaterialDesc material, float extent,
                       std::vector<InstanceId>& instances) {
    std::map<std::pair<int, int>, std::vector<std::uint32_t>> cells;
    for (std::size_t k = 0; k < source.indices.size(); k += 3) {
        const auto a = source.indices[k], b = source.indices[k + 1], c = source.indices[k + 2];
        const auto centre =
            (source.vertices[a].position + source.vertices[b].position + source.vertices[c].position) / (3.f * extent);
        auto& cell = cells[{int(std::floor(centre.x)), int(std::floor(centre.z))}];
        cell.insert(cell.end(), {a, b, c});
    }
    const auto finish = scene.addMaterial(material);
    const auto unused = std::uint32_t(-1);
    std::vector<std::uint32_t> remap(source.vertices.size(), unused);
    MeshData block;
    for (const auto& [cell, indices] : cells) {
        block.vertices.clear();
        block.indices.clear();
        block.indices.reserve(indices.size());
        for (auto k : indices) {
            if (remap[k] == unused) {
                remap[k] = std::uint32_t(block.vertices.size());
                block.vertices.push_back(source.vertices[k]);
            }
            block.indices.push_back(remap[k]);
        }
        for (auto k : indices) remap[k] = unused;
        const auto mesh = scene.addMesh(block.desc(material.name));
        if (!mesh) return Error{mesh.error()};
        instances.push_back(scene.addInstance({.mesh = *mesh, .material = finish}));
    }
    return {};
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
        std::array<island::Bluff, 2> bluffs{island::Bluff(-187), island::Bluff(86)};
        bluffs[0].build(true, strandHeight);
        bluffs[1].build(false, strandHeight);
        auto bed = groundMesh(bluffs);
        const Result<MeshId> ground = addMesh(s, bed);
        if (!ground) return Error{ground.error()};
        if (auto result = plantReef(s, c.sand, bed); !result) return result;
        bed = {};
        Pier wharfModel;
        wharfModel.mainPier();
        const Result<MeshId> pier = addMesh(s, wharfModel.mesh);
        wharfModel.mesh = {};
        const Result<MeshId> buoy = addMesh(s, buoyMesh());
        const Result<MeshId> bulb = addMesh(s, sphereMesh(1.0f, 10, 16));
        for (const Result<MeshId>* m : {&pier, &buoy, &bulb})
            if (!*m) return Error{m->error()};
        std::array<MeshId, 6> rocks, rubble;
        for (std::size_t i = 0; i < rocks.size(); ++i) {
            const float seed = 1.f + float(i) * 6.31f;
            const auto big = addMesh(s, rockMesh(seed, 44)), small = addMesh(s, rockMesh(seed, 9));
            if (!big) return Error{big.error()};
            if (!small) return Error{small.error()};
            rocks[i] = *big;
            rubble[i] = *small;
        }

        const std::vector<std::byte> pixels = groundTexture(!c.sand);
        const Result<TextureId> colors = s.addTexture({.width = std::uint32_t(kTextureSize),
                                                       .height = std::uint32_t(kTextureSize),
                                                       .pixels = pixels,
                                                       .name = "island"});
        if (!colors) return Error{colors.error()};
        // The island's sand surface (shaders/sand.hlsl): grain, ripple marks, the damp band and the grass's edge.
        MaterialDesc groundMaterial{.surface = c.sand, .roughness = 0.92f, .name = "island"};
        island::Waterfront town;
        town.district();
        for (auto site : town.shops) island::QuayCafe{town}.build(site);
        const MaterialId pierFinish = s.addMaterial({.surface = c.sand,
                                                     .roughness = 0.85f,
                                                     .params = {glm::vec4(0), glm::vec4(0, 0, 0, 1)},
                                                     .name = "weathered pier"});
        // A separate bound for each landing allows culling along the sound.
        const auto installPier = [&](const Pier& model, glm::mat4 transform) -> Result<void> {
            const auto id = addMesh(s, model.mesh);
            if (!id) return Error{id.error()};
            s.addInstance({.mesh = *id, .material = pierFinish, .transform = transform});
            return {};
        };
        std::vector<glm::vec3> jettyLamps;
        for (const auto& site : town.jetties) {
            Pier jetty;
            jetty.landing(site.reach, site.offset, site.span, 0.8f, true, std::uint32_t(1000.f + site.origin.x * 9.f));
            for (auto socket : jetty.lanterns) jettyLamps.push_back(site.origin + socket);
            if (auto r = installPier(jetty, placed(site.origin)); !r) return r;
        }
        m_jettyLights = jettyLamps.size();
        {
            Pier deck;
            deck.terrace();
            if (auto r = installPier(deck, placed(town.sundeck)); !r) return r;
        }
        // Find the foot of each boardwalk along the actual contour.
        Random wharf{9814u};
        for (float side : {-1.f, 1.f})
            for (float z = 142; z < 1020; z += wharf.uniform(41.f, 136.f)) {
                const float x = island::axisAt(z);
                float offset = 106;
                while (offset < 179 && groundAt({x + side * offset, z}).height > 0.71f) offset += 0.5f;
                const glm::vec3 landing(x + side * (offset - 2), 0.83f, z);
                const float length = wharf.uniform(11, 31);
                const glm::vec2 start(landing.x, z);
                const auto closer = [start](glm::vec2 a, glm::vec2 b) {
                    return glm::distance(start, a) < glm::distance(start, b);
                };
                const auto gate = *std::min_element(town.beachGates.begin(), town.beachGates.end(), closer);
                // Approach the gate square on, even where the lane behind the dunes bends.
                const float reach = glm::distance(start, gate);
                for (float r = 0; r < reach; r += 0.7f) {
                    const float t = r / reach;
                    auto point = glm::mix(start, gate, t);
                    point.y =
                        glm::mix(z, gate.y, glm::smoothstep(0.f, 1.f, t)) + 2.21f * std::sin(6.283f * t) * std::sin(z);
                    town.beachPaths.push_back(point);
                }
                if (length > 19.f && z < 720.f) {
                    const float bank = std::sin(z) > 0 ? 1.f : -1.f;
                    const float reach = length - 6.9f;
                    if (groundAt({landing.x + side * reach, z + bank * 2.83f}).height < -0.48f)
                        town.berths.emplace_back(landing.x + side * reach, z + bank * 2.83f);
                }
                const float end = wharf.uniform(3.2f, 6.6f);
                const float bend = std::clamp(end * (3.f * valueNoise({z, 3.f}) - 1.5f), 1.14f - end, end - 1.14f);
                Pier walk;
                walk.landing(length, bend * side, end, 1.27f, false, std::uint32_t(z * 113.f + side * 7.f));
                if (auto r = installPier(walk, glm::rotate(placed(landing + glm::vec3(0, 0.17f, 0)),
                                                           -side * 1.57079633f, glm::vec3(0, 1, 0)));
                    !r)
                    return r;
                if (end > 4.91f && length > 15.f) {
                    for (float u : {-1.f, 1.f})
                        for (float v : {-1.92f, 1.92f})
                            town.box(landing + glm::vec3(side * (length + u), 1.46f, bend + v), {0.073f, 1.3f, 0.081f},
                                     town.wood, island::Waterfront::Finish::Timber);
                    const auto peak = landing + glm::vec3(length * side, 3.54f, bend);
                    const auto roof = glm::vec3(0.136f, 0.184f, 0.185f);
                    for (float v : {-1.f, 1.f}) {
                        const glm::vec3 a(1.71f * v, -0.83f, 2.54f * v), b(-a.x, a.y, a.z);
                        town.face(peak, peak + a, peak + b, roof);
                        town.face(peak, peak + b, peak + glm::vec3(b.x, b.y, -b.z), roof);
                    }
                }
            }
        // Interlocking windbreaks. Keep a clear footway to each landing.
        Random keys{36891u};
        for (float side : {-1.f, 1.f})
            for (float z = 130; z < 1100; z += keys.uniform(10.f, 26.f)) {
                const float r = keys.uniform(116, 134);
                const int count = 6 + int(keys.next() % 11);
                for (int j = 0; j < count; ++j) {
                    const float along = z + keys.uniform(-11, 11);
                    const glm::vec2 p{island::axisAt(along) + side * (r + keys.uniform(-4, 9)), along};
                    const float h = groundAt(p).height;
                    if (h < 0.91f || std::any_of(
                                         town.beachPaths.begin(), town.beachPaths.end(),
                                         [p](glm::vec2 q) { return glm::distance(p, q) < 3.8f; }))
                        continue;
                    const bool palm = j == 0 && h > 1.42f;
                    const bool low = !palm && (j % 3 == 2 || h < 1.32f);
                    const float scale = low ? keys.uniform(0.21f, 0.6f) : keys.uniform(0.76f, 1.41f);
                    town.gardens.push_back({p, h - (low ? 2.14f * scale : 0.18f), scale, palm});
                }
            }
        const auto shelter = town.shelter(s);
        if (!shelter) return Error{shelter.error()};
        groundMaterial.textures[3] = *shelter;
        groundMaterial.textures[0] = *colors;
        const auto sod = island::sward(s);
        if (!sod) return Error{sod.error()};
        groundMaterial.textures[1] = *sod;
        groundMaterial.params[2] = glm::vec4(kHouse + KeeperHouse::foot, 0, 0);
        groundMaterial.params[0] = glm::vec4(0.0f, 0.0f, kIslandStretch, 0.0f);
        // The island and its rocks are the water's bed: the waves fade over their shallows, foam washes up them.
        m_island = s.addInstance({.mesh = *ground, .material = s.addMaterial(groundMaterial), .waterBed = true});
        m_bed.push_back(m_island);

        const MaterialId stone = s.addMaterial(
            {.surface = c.sand, .roughness = 0.9f, .params = {glm::vec4(0), glm::vec4(1, 0, 0, 0)}, .name = "rock"});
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
            MaterialDesc{
                .roughness = 0.25f, .metallic = 0.39f, .doubleSided = true, .name = "parked outboard and helm"}};
        // The small boats at the houses share one neutral drive and helm.
        // Only the player's boat needs separately moving controls and a tow arch.
        MeshData parked;
        const auto stow = [&](const MeshData& mesh, glm::mat4 pose = glm::mat4(1)) {
            const auto first = std::uint32_t(parked.vertices.size());
            for (auto v : mesh.vertices) {
                v.position = glm::vec3(pose * glm::vec4(v.position, 1));
                v.normal = glm::mat3(pose) * v.normal;
                v.tangent = glm::vec4(glm::mat3(pose) * glm::vec3(v.tangent), v.tangent.w);
                parked.vertices.push_back(v);
            }
            for (auto index : mesh.indices) parked.indices.push_back(first + index);
        };
        stow(launch.motor);
        stow(launch.prop);
        stow(launch.wheel);
        stow(launch.lever);
        for (int i = 0; i < 2; ++i) stow(launch.needle, bowDial(i, 0));
        const std::array parts{&launch.shell, &launch.trim, &launch.hardware, &launch.screen, &launch.teak, &parked};
        for (std::size_t k = 0; k < parts.size(); ++k) {
            const auto part = addMesh(s, *parts[k]);
            if (!part) return Error{part.error()};
            m_launch[k] = {*part, s.addMaterial(finishes[k])};
        }

        // The pier from the beach out into the lagoon, its deck 0.9 m over the water.
        s.addInstance({.mesh = *pier, .material = pierFinish, .transform = placed(kPierFoot)});
        const auto hill = kHill;
        if (auto added = plantIsland(s, c.plants, c.sand, rubble, stone, town, *shelter, *sod, bluffs); !added)
            return added;
        m_lightBase = {hill.x, groundAt(hill).height, hill.y};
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
            const auto base = code >= 8 ? m_houseBase : m_lightBase;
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
        m_houseBase = {kHouse.x, groundAt(kHouse).height, kHouse.y};
        const KeeperHouse house;
        if (auto r = install(house.timber, 8, "weatherboard", &m_house); !r) return r;
        if (auto r = install(house.hardware, 9, "house fittings"); !r) return r;
        // Rocks: a group that stands out of the lagoon, a few on the beach.
        struct Rock {
            glm::vec2 at;
            glm::vec3 size;
            float sink; // how far its middle lies under the ground there (in its height)
        };
        const std::array<Rock, 12> placedRocks{{{{-52.0f, -196.0f}, {6.1f, 5.2f, 4.3f}, 0.2f},
                                                {{-60.5f, -191.0f}, {3.6f, 3.4f, 3.9f}, 0.25f},
                                                {{-46.0f, -203.0f}, {2.9f, 2.4f, 2.6f}, 0.2f},
                                                {{-57.0f, -204.5f}, {2.2f, 3.6f, 2.1f}, 0.15f},
                                                {{-68.0f, -199.0f}, {1.9f, 1.5f, 2.3f}, 0.1f},
                                                {{86.0f, -168.0f}, {4.2f, 3.6f, 3.4f}, 0.2f},
                                                {{92.5f, -173.0f}, {2.4f, 2.9f, 2.6f}, 0.2f},
                                                {{-109.0f, -98.0f}, {1.5f, 1.1f, 1.8f}, 0.3f},
                                                {{-111.5f, -96.5f}, {0.9f, 0.7f, 1.0f}, 0.3f},
                                                {{94.0f, -103.0f}, {1.9f, 1.3f, 1.6f}, 0.35f},
                                                {{97.0f, -100.5f}, {1.0f, 0.8f, 1.1f}, 0.3f},
                                                {{-113.0f, -93.0f}, {2.3f, 1.6f, 2.0f}, 0.35f}}};
        for (std::size_t i = 0; i < placedRocks.size(); ++i) {
            const Rock& rock = placedRocks[i];
            m_bed.push_back(s.addInstance(
                {.mesh = rocks[i % rocks.size()],
                 .material = stone,
                 .transform =
                     placed({rock.at.x, groundAt(rock.at).height + rock.size.y * (0.5f - rock.sink), rock.at.y},
                            rock.size, float(i) * 1.3f),
                 .waterBed = true}));
        }

        m_boat = bowrider(s, kMooring, kMooredYaw, true);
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
        if (c.sand) {
            auto map = coastReflection(s, town);
            if (!map) return Error{map.error()};
            skyline = *map;
        }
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
                            .size = {0.012f, 0.047f},
                            .rotation = {0.0f, 6.28f},
                            .gravity = {0.0f, -9.81f, 0.0f},
                            .drag = 0.9f,
                            .wind = 0.3f,
                            .color = glm::vec3(0.86f, 0.9f, 0.92f),
                            .opacity = 0.5f,
                            .sizeOverLife = {{0.0f, 1.3f}, {1.0f, 0.4f}},
                            .colorOverLife = {{0.0f, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f)},
                                              {0.08f, glm::vec4(1.0f)},
                                              {0.5f, glm::vec4(1.0f, 1.0f, 1.0f, 0.6f)},
                                              {1.0f, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f)}},
                            .blend = particles::Blend::Alpha,
                            .sprite = particles::Sprite::Soft,
                            .facing = particles::Facing::Velocity,
                            .stretch = 0.018f,
                            .softness = 0.05f,
                            .lit = true});
        if (!spray) return Error{spray.error()};
        m_spray = *spray;
        s.setParticlesEmitting(m_spray, false);
        const auto marker = s.addMaterial({.surface = c.sand,
                                           .roughness = 0.52f,
                                           .params = {glm::vec4(0), glm::vec4(2, 0, 0, 0)},
                                           .name = "weathered buoy"});
        for (const glm::vec2 p : {glm::vec2(-34.0f, -205.0f), glm::vec2(58.0f, -262.0f), glm::vec2(-95.0f, -318.0f)})
            m_buoys.push_back(
                {.instance = s.addInstance({.mesh = *buoy, .material = marker, .custom = glm::vec4(p.x, 0, 0, 0)}),
                 .position = p,
                 .yaw = p.x * 0.1f,
                 .halfLength = 0.5f,
                 .halfWidth = 0.5f,
                 .ride = 0.0f});

        if (auto r = buildFleet(s, c.sand, skyline); !r) return r;
        // Shore fixtures and the lights of the selected player boat.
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
        for (const auto& site : town.shops) {
            const glm::mat3 rot(glm::rotate(glm::mat4(1), site.yaw, island::up));
            for (float side : {-1.f, 1.f})
                lamp({.type = LightType::Spot,
                      .color = kWarmLight,
                      .intensity = 1.28f,
                      .position = site.front + rot * island::QuayCafe::socket(side),
                      .direction = rot * glm::normalize(glm::vec3(0, -1, -0.23f)),
                      .range = 3.36f,
                      .innerAngle = 0.45f,
                      .outerAngle = 1.11f},
                     warmGlow, 0.046f, false);
        }
        for (const auto& [pos, emissiveGlass] : town.sconces) {
            const bool pier = pos.y < 1.7f;
            const float bulbRadius = pier ? 0.072f : 0.084f;
            lamp({.type = LightType::Point,
                  .color = {1.f, 0.55f, 0.245f},
                  .intensity = pier ? 1.38f : 4.7f,
                  .position = pos,
                  .range = pier ? 5.3f : 7.3f},
                 warmGlow, emissiveGlass ? 0.f : bulbRadius, false);
        }
        lamp({.type = LightType::Point,
              .color = kWarmLight,
              .intensity = 5.1f,
              .position = m_houseBase + KeeperHouse::lamp,
              .range = 7.1f},
             warmGlow, 0.084f, false);
        m_beacon = s.addLight({.type = LightType::Spot, .intensity = 0.f});
        lamp({.type = LightType::Point,
              .color = kWarmLight,
              .intensity = 4.8f,
              .position = m_lightBase + LightStation::up * LightStation::focus,
              .range = 6.f},
             warmGlow, 0.12f, false);
        lamp({.type = LightType::Point,
              .color = kWarmLight,
              .intensity = 6.f,
              .position = m_lightBase + glm::vec3(-0.76f, 3.55f, -3.6f),
              .range = 7.f},
             warmGlow, 0.093f, false);
        for (const glm::vec3& pos : jettyLamps)
            lamp({.type = LightType::Spot,
                  .color = kWarmLight,
                  .intensity = 2.4f,
                  .position = pos,
                  .direction = glm::normalize(glm::vec3(0, -0.85f, 1)),
                  .range = 4.1f,
                  .innerAngle = 0.47f,
                  .outerAngle = 0.98f},
                 warmGlow, 0.086f, false);
        for (const glm::vec3& socket : wharfModel.lanterns) {
            // Aim across the boards. Keep the pile directly below outside the cone.
            lamp({.type = LightType::Spot,
                  .color = kWarmLight,
                  .intensity = 2.8f,
                  .position = kPierFoot + socket,
                  .direction = glm::normalize(glm::vec3(-socket.x, -0.75f, 0.f)),
                  .range = 5.2f,
                  .innerAngle = 0.48f,
                  .outerAngle = 0.99f},
                 warmGlow, 0.086f, false);
        }
        lamp({.type = LightType::Point,
              .color = kWarmLight,
              .intensity = 2.5f,
              .position = {0.0f, 2.269f, 2.34f},
              .range = 10.0f},
             warmGlow, 0.09f, true);
        lamp({.type = LightType::Spot,
              .color = glm::vec3(1.0f, 0.95f, 0.85f),
              .intensity = 220.0f,
              .position = {0.0f, 0.817f, -3.14f},
              .direction = glm::normalize(glm::vec3(0.0f, -0.33f, -1.0f)),
              .range = 45.0f,
              .innerAngle = 0.3f,
              .outerAngle = 0.5f},
             warmGlow, 0.1f, true);
        // A short wash behind the bowrider, just below the transom waterline.
        lamp({.type = LightType::Spot,
              .color = kPaleLight,
              .intensity = 2.1f,
              .position = {-0.42f, -0.14f, 3.006f},
              .direction = glm::normalize(glm::vec3(0.0f, -0.28f, 1.0f)),
              .range = 3.2f,
              .innerAngle = 0.44f,
              .outerAngle = 1.02f},
             paleGlow, 0.048f, true);

        lamp({.type = LightType::Point,
              .color = {0.91f, 0.97f, 1.0f},
              .intensity = 0.45f,
              .position = Cruiser::rigOffset + glm::vec3(0, 3.866f, 3.04f),
              .range = 2.5f},
             paleGlow, 0.041f, true, true);
        for (float side : {-1.0f, 1.0f}) {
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
                if (sky != m_sky) setSky(sky);
                if (action == CruiserMenu::Stay) {
                    sectionTime = m_clock;
                    if (changed) {
                        applyConditions();
                        shadeBoats();
                        updateBeacon();
                    }
                    return;
                }
                m_menu.open = false;
                m_pressedPads.fill(false);
                if (action != CruiserMenu::Resume)
                    takeHelm((m_cruiseIndex + int(action == CruiserMenu::Next)) % CruiserMenu::routeCount);
            } else if (active && (back || m_pressedPads[Pause] || pauseClick)) {
                m_menu.show();
                m_pauseView = camera;
                sectionTime = m_clock;
                return;
            }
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
            camera.target = glm::vec3(m_boat.position.x, m_desc.level + m_boat.height + (m_cruiser ? 1.58f : 1.0f),
                                      m_boat.position.y);
        updateReefDetail();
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
        m_scene->setWater(m_desc);
        applySun();
    }

    void controls(Context& c) override {
        (void)c;
        ImGui::PushItemWidth(itemWidth());
        if (ImGui::Button(m_helm ? "Release helm" : "Drive cruiser")) {
            if (m_helm)
                releaseHelm();
            else
                takeHelm(0);
        }
        if (m_helm) ImGui::TextWrapped("W/S ahead or reverse, A/D steer, C chase view, R reset, F next cruise.");
        if (ImGui::Button("Storm at sea")) storm(false);
        ImGui::SameLine();
        if (ImGui::Button("Storm cruise")) storm(true);
        if (ImGui::Button("Island town")) waterfront();
        ImGui::SameLine();
        if (ImGui::Button("Day cruise")) dayCruise();
        if (ImGui::Button("Morning cruise")) dayCruise(true);
        if (ImGui::Button("Bowrider at pier")) waterfront(true);
        ImGui::SameLine();
        if (ImGui::Button("Yacht at night")) nightCruise(false);
        ImGui::Separator();
        int minute = timeOfDay();
        const auto time = std::format("{:02}:{:02}", minute / 60, minute % 60);
        if (ImGui::SliderInt("Time of day", &minute, 0, 1439, time.c_str(), ImGuiSliderFlags_NoInput))
            setTimeOfDay(minute);
        if (ImGui::BeginCombo("Weather", kSkies[std::size_t(m_sky)].name)) {
            for (std::size_t i = 0; i < kSkies.size(); ++i)
                if (ImGui::Selectable(kSkies[i].name, m_sky == int(i))) setSky(int(i));
            ImGui::EndCombo();
        }
        ImGui::SliderFloat("Coastal grade", &m_grade, 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::Checkbox("Clouds", &m_clouds);
        ImGui::Separator();
        bool cruiser = m_cruiser;
        if (ImGui::Checkbox("Sport cruiser", &cruiser)) setCruiser(cruiser);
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
        if (name == "stern_clearance") {
            if (!m_cruiser) return std::nullopt;
            const glm::vec3 step(m_boat.transform * glm::vec4(0, Cruiser::platformHeight, Cruiser::platformEnd, 1));
            return step.y - m_desc.level - waterAt({step.x, step.z});
        }
        if (name == "boat_tilt") return double(m_boat.tilt);
        if (name == "buoy_height") return m_buoys.empty() ? 0.0 : double(m_buoys.front().height);
        if (name == "clock") return sectionTime;
        if (name == "still_frames") return double(m_stillFrames);
        if (name == "dune_shoots") return double(m_runners);
        if (name == "mangroves") return double(m_mangroves);
        if (name == "sound_depth") return -seaFloor({488, -280});
        if (name == "key_height") return seaFloor(island::banks[1].centre);
        if (name == "bank_rocks") return double(m_bankRocks);
        if (name == "waterfront_specimens") return double(m_specimens);
        if (name == "slope_blades") return double(m_slopeBlades);
        if (name == "plant_maps")
            return double(std::count_if(m_maps.begin(), m_maps.end(), [](const auto& map) { return map.ready(); }));
        if (name == "fan_palms") return double(m_fanPalms);
        if (name == "turnarounds") return double(m_turnarounds);
        if (name == "street_run") return m_streetRun;
        if (name == "reef_patches")
            return double(std::count_if(m_reefPatches.begin(), m_reefPatches.end(),
                                        [](const auto& patch) { return patch.visible; }));
        if (name == "town_batches") return double(m_district.size());
        if (name == "inland_buildings") return double(m_blocks);
        if (name == "beacon_x") return m_beaconAxis.x;
        if (name == "spit_height") return strandHeight({138, -121});
        if (name == "passage_depth") return -groundAt({island::axisAt(340) - 219, 340}).height;
        if (name == "coral_colonies") return double(m_colonies);
        if (name == "reef_cover") {
            float sum = 0;
            for (int i = 0; i < 16; ++i)
                for (int j = 0; j < 16; ++j) sum += groundAt({-168.f + 4 * i, 322.f + 4 * j}).coral;
            return sum / 256.f;
        }
        if (name == "flat_depth") return -groundAt({island::axisAt(340) + 219, 340}).height;
        if (name == "inlet_depth") return -strandHeight({122, -109});
        if (name == "shore_lamps") return double(m_sconceCount + m_jettyLights);
        if (name == "homes") return double(m_homes);
        if (name == "palms") return double(m_palms);
        if (name == "thickets") return double(m_thickets);
        if (name == "view") return double(int(m_view));
        if (name == "sky") return double(m_sky);
        if (name == "rain") return double(int(m_stats.rain));
        if (name == "snow") return double(int(m_stats.snow));
        if (name == "coverage") return double(m_weather.settings().coverage);
        if (name == "next_flash") return nextFlash();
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
        if (name == "storm_sky") return settings.stormSky && m_stats.clouds == Clouds::Volumetric ? 1.0 : 0.0;
        if (name == "sea_mist") return m_sky == skyIndex("mist") ? 1.0 : 0.0;
        if (name == "bow_sheets") return double(m_activeBreakers);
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
            if (*flag)
                takeHelm(0);
            else
                releaseHelm();
        } else if (name == "storm" && (value == "sea" || value == "boat")) {
            storm(value == "boat");
        } else if (name == "cruise" && value == "night") {
            nightCruise(false);
        } else if (name == "cruise" && (value == "town" || value == "bow")) {
            waterfront(value == "bow");
        } else if (name == "cruise" && (value == "day" || value == "morning")) {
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
            setSky(sky);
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
            for (auto& palm : m_palmWind) palm.first = true;
            for (auto& grove : m_groves) grove.next = -1;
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
        return std::format("water={} compute={} modes={} rings={} triangles={} hs={:.2f} town_batches={} culled={} "
                           "coral={} cube_faces={}",
                           int(m_stats.water), int(m_stats.waterCompute), m_stats.waterModes, m_stats.waterRings,
                           m_stats.waterTriangles, m_waves.significantHeight(), m_district.size(), m_stats.culled,
                           m_colonies, m_stats.skyCubeFaces);
    }

    void shutdown(Context& c) override {
        (void)c;
        m_fleet.clear();
        m_tenders.clear();
        m_cruiserParts.clear();
        m_district.clear();
        m_reefPatches.clear();
        m_fans.clear();
        m_buoys.clear();
        m_lamps.clear();
        m_bed.clear();
        m_buoyancy.clear();
        m_world.reset();
        m_palmWind.clear();
        m_groves.clear();
        m_trees.clear();
        m_maps.clear();
        m_poleMaps = {};
        m_plasterMaps = {};
        m_pavingMaps = {};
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
    };
    struct Anchorage {
        Floater boat;
        HarbourBoat::Type type;
        int registration = 0;
        bool detailed = false;
        LightId lamp{}, secondLamp{}, stern{}, terrace{}, spa{}, salon{}, bar{};
        std::array<LightId, HarbourBoat::washCount> wash{};
    };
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
        for (auto kind : {HarbourBoat::Pilot, HarbourBoat::Angler, HarbourBoat::Yacht}) {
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
                if (kind == HarbourBoat::Yacht) {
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
            if (kind == HarbourBoat::Pilot) {
                anchor({-86, -224}, -28, 867);
                anchor({218, -293}, 71, 868);
                anchor({-318, -445}, 124, 869);
            } else if (kind == HarbourBoat::Angler) {
                anchor({52, -188}, 134);
                anchor({-167, -321}, -51);
                anchor({307, -594}, 13);
            } else {
                anchor({84, -352}, -63);
                anchor({-388, -1635}, 58);
            }
        }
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
            place(a.boat);
            const auto& pose = a.boat.transform;
            const auto world = [&](glm::vec3 p) { return glm::vec3(pose * glm::vec4(p, 1)); };
            const bool big = a.type == HarbourBoat::Yacht;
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
    std::array<Finish, 6> m_launch{};
    std::array<InstanceId, 7> m_bowParts{};
    float m_propPhase = 0;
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
        const auto leg = pivot(hull, Bowrider::swivel, -0.46f * m_rudder, Bowrider::up);
        m_scene->setTransform(arch, hull);
        m_scene->setTransform(motor, leg);
        m_scene->setTransform(prop, pivot(leg, Bowrider::shaft, m_propPhase, Bowrider::aft));
        m_scene->setTransform(wheel, pivot(hull, Bowrider::hub, -2.35f * m_rudder, Bowrider::wheelAxis()));
        m_scene->setTransform(lever, pivot(hull, Bowrider::throttlePivot, -0.71f * m_throttle, Bowrider::right));
        m_scene->setTransform(tach, hull * bowDial(0, m_sail ? 0.12f + 0.83f * std::abs(m_throttle) : 0.f));
        m_scene->setTransform(speed, hull * bowDial(1, std::abs(m_boatSpeed) / 14.f));
    }
    Floater bowrider(Scene& scene, glm::vec2 at, float yaw, bool player = false) const {
        const auto add = [&](std::size_t k) {
            return scene.addInstance({.mesh = m_launch[k].mesh, .material = m_launch[k].material});
        };
        return {.instance = add(0),
                .fittings = {add(1), add(2), add(3), add(4), player ? InstanceId{} : add(5)},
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

    static constexpr glm::vec3 kPierFoot{14.0f, 0.9f, -111.0f};
    static constexpr double kWeatherStart = 900.0;
    // Where the boat lies moored: beside the pier's end.
    static constexpr glm::vec2 kMooring{kPierFoot.x + 3.1f, kPierFoot.z - Pier::length + 7.0f};
    static constexpr float kMooredYaw = 0.0698f; // 4 degrees
    // Hydrostatic box, centred 10 cm above the waterline. The running surfaces stop
    // short of the stem and swim step. Mass is seawater density times displaced volume.
    struct Hull {
        glm::vec3 half;
        float mass, thrust, turnRadius, footprint;
    };
    static constexpr Hull kLaunch{{1.0f, 0.45f, 2.9f}, 4160.f, 9000.f, 9.f, 1.8f};
    static constexpr Hull kCruiser{{1.70f, 0.62f, 5.51f}, 19970.f, 91000.f, 24.f, 0.f};
    const Hull& hullSpec() const { return m_cruiser ? kCruiser : kLaunch; }
    static constexpr float kHullCentre = 0.1f;
    glm::vec2 mooring() const { return kMooring + glm::vec2(m_cruiser ? 1.1f : 0.f, 0.f); }
    static constexpr float kTick = 1.0f / 120.0f;

    bool tempest() const { return m_sky == skyIndex("tempest"); }
    bool marineSky() const { return m_sky == skyIndex("trades") || m_sky == skyIndex("mist"); }

    struct ReefPatch {
        InstanceId id;
        glm::vec3 centre;
        float halfWidth = island::Reef::cellSize * 0.5f;
        bool visible = false;
    };
    int m_colonies = 0;
    std::vector<ReefPatch> m_reefPatches;

    Result<void> plantReef(Scene& scene, SurfaceId shore, const MeshData& bed) {
        island::Reef reef;
        reef.grow(bed);
        m_colonies = reef.colonies;
        const auto coral = scene.addMaterial({.surface = shore,
                                              .roughness = 0.81f,
                                              .params = {glm::vec4(0), glm::vec4(-5, 0, 0, 0)},
                                              .name = "reef colonies"});
        for (const auto& [cell, mesh] : reef.patches) {
            const auto part = addMesh(scene, mesh);
            if (!part) return Error{part.error()};
            const auto id =
                scene.addInstance({.mesh = *part, .material = coral, .visible = false, .castsShadows = false});
            const glm::vec3 centre((cell.first + 0.5f) * island::Reef::cellSize, -3.f,
                                   (cell.second + 0.5f) * island::Reef::cellSize);
            m_reefPatches.push_back({id, centre});
        }
        // Short draws around the swimming spots. Each shoot is seated on
        // the drawn triangle, including the finer grid inside the spit.
        const auto grass = scene.addMaterial({.surface = shore,
                                              .roughness = 0.74f,
                                              .doubleSided = true,
                                              .params = {glm::vec4(0), glm::vec4(-9, 0, 0, 0)},
                                              .name = "eelgrass"});
        Random rng{0x5eaf12u};
        for (glm::vec2 centre : kBeds) {
            MeshData blades;
            for (int j = 0; j < 4600; ++j) {
                const auto runner = centre + glm::vec2(rng.uniform(-8.f, 8.f), rng.uniform(-8.f, 8.f));
                const float cover = bedCover(runner);
                if (rng.uniform() >= cover || groundAt(runner).rock > 0.65f) continue;
                const float length = rng.uniform(0.56f, 1.19f) * (0.68f + 0.41f * cover);
                for (int shoot = 0; shoot < 4; ++shoot) {
                    const auto p = runner + glm::vec2(rng.uniform(-0.2f, 0.2f), rng.uniform(-0.105f, 0.105f));
                    const float h = strandHeight(p);
                    if (h > -0.78f || h < -7.5f || groundAt(p).rock > 0.57f) continue;
                    const float size = length * rng.uniform(0.58f, 1.f);
                    island::eelgrass(blades, rng, {p.x, h - 0.022f, p.y}, std::min(size, -h - 0.37f));
                }
            }
            if (blades.indices.empty()) continue;
            const auto part = addMesh(scene, blades);
            if (!part) return Error{part.error()};
            const auto id =
                scene.addInstance({.mesh = *part, .material = grass, .visible = false, .castsShadows = false});
            m_reefPatches.push_back({id, {centre.x, -3.f, centre.y}, 8.f});
        }
        return {};
    }

    void updateReefDetail() {
        const auto eye = camera.eye();
        const float range =
            74.f * std::sqrt(glm::clamp(settings.renderScale, 0.25f, 1.5f)) / std::tan(0.5f * camera.fovY);
        for (auto& patch : m_reefPatches) {
            const auto delta =
                glm::max(glm::abs(eye - patch.centre) - glm::vec3(patch.halfWidth + 2.f, 4.f, patch.halfWidth + 2.f),
                         glm::vec3(0));
            const float distance = std::min(range, patch.halfWidth * 4.f) * (patch.visible ? 1.15f : 1.f);
            const bool show = glm::dot(delta, delta) < distance * distance;
            if (show == patch.visible) continue;
            patch.visible = show;
            m_scene->setVisible(patch.id, show);
        }
    }

    Result<void> plantIsland(Scene& scene, SurfaceId plants, SurfaceId shore, const std::array<MeshId, 6>& rubble,
                             MaterialId stone, island::Waterfront& town, TextureId shelter, TextureId turf,
                             const std::array<island::Bluff, 2>& bluffs) {
        using glm::vec2;
        using glm::vec3;
        Random rng{0x4ab35u};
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
        const auto bark = scene.addMaterial({.surface = plants,
                                             .roughness = 0.87f,
                                             .doubleSided = true,
                                             .textures = {TextureId{}, TextureId{}, TextureId{}, shelter},
                                             .params = {glm::vec4(0, 0, 1, 1)},
                                             .name = "bark"});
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
        const auto thinLeaves = scene.addMaterial({.surface = plants,
                                                   .roughness = 0.71f,
                                                   .doubleSided = true,
                                                   .textures = {TextureId{}, TextureId{}, TextureId{}, shelter},
                                                   .params = {glm::vec4(0.52f, 0, 0, 1)},
                                                   .name = "sea oats"});
        const auto uploadPlant = [&](const island::Plant& plant) -> Result<Species> {
            auto stem = addMesh(scene, plant.stem), crown = addMesh(scene, plant.leaves);
            if (!stem) return Error{stem.error()};
            if (!crown) return Error{crown.error()};
            return Species{*stem, *crown};
        };
        std::vector<island::TreeShape> shapes;
        struct TreeMeshes {
            Species full, reduced;
            std::size_t shape = 0;
        };
        const auto grow = [&](Random& seed, bool palm, bool fan, int form, bool fine = false) -> Result<TreeMeshes> {
            shapes.emplace_back();
            const auto build = [&](Random& stream, bool distant) -> Result<Species> {
                island::Plant plant;
                plant.distant = distant;
                if (fan)
                    plant.fanPalm(stream, form);
                else if (palm)
                    plant.palm(stream, form);
                else
                    island::hardwood(plant, stream, form, fine);
                shapes.back().include(plant, palm);
                return uploadPlant(plant);
            };
            auto copy = seed;
            auto full = build(seed, false);
            if (!full) return Error{full.error()};
            auto reduced = build(copy, true);
            if (!reduced) return Error{reduced.error()};
            return TreeMeshes{*full, *reduced, shapes.size() - 1};
        };
        // Share branch topologies across the long key, with individual
        // growth and wind in the vertex shader. Generate the large specimens
        // on the five front lots separately, including their branch junctions.
        Random cultivars{18145u};
        constexpr std::size_t coconutCount = 12, palmCount = coconutCount + 3, hardwoodCount = 30;
        std::array<TreeMeshes, palmCount + hardwoodCount> types;
        constexpr std::size_t streetTrees = 6;
        for (std::size_t i = 0; i < types.size(); ++i) {
            auto type = grow(cultivars, i < palmCount, i >= coconutCount && i < palmCount, int(i % 6),
                             i >= types.size() - streetTrees);
            if (!type) return Error{type.error()};
            types[i] = *type;
        }
        Random nursery{632147u};
        std::array<TreeMeshes, 4> dates;
        for (std::size_t i = 0; i < dates.size(); ++i) {
            auto type = grow(nursery, true, false, 6 + int(i % 2));
            if (!type) return Error{type.error()};
            dates[i] = *type;
        }
        // Keep the scatter independent of the number of draws used
        // to grow a tree. Both detail levels use the same branch seed.
        Random tide{1273770393u}, groveSeed{271339};
        std::array<TreeMeshes, 16> groveTypes;
        for (std::size_t i = 0; i < groveTypes.size(); ++i) {
            auto tree = grow(groveSeed, false, false, 6 + int(i % 4));
            if (!tree) return Error{tree.error()};
            groveTypes[i] = *tree;
        }
        m_mangroves = 0;
        MeshData shelf, bridge;
        island::crossing(town, bridge);
        std::vector<island::Waterfront::Planting> offshore;
        Random cays{425127};
        for (const auto& key : island::banks) {
            const auto bankStart = shelf.vertices.size();
            key.build(shelf, valueNoise);
            std::vector<island::Stand> stemsAt;
            // Loose families of palms stand above the canopy, leaving the salt flats open.
            // Use the garden meshes so a boat can approach them right up to the beach.
            const int clumps = 1 + int(key.radii.x / 34.f);
            const float palmScale = 0.7f + 0.44f * glm::smoothstep(9.f, 30.f, key.radii.y);
            for (int j = 0; j < clumps; ++j) {
                const vec2 centre = key.world(
                    {1.34f * ((j + cays.uniform(0.17f, 0.83f)) / clumps - 0.5f), cays.uniform(-0.31f, 0.31f)});
                const int stems = 2 + int(cays.next() % 3);
                for (int k = 0; k < stems + 5; ++k) {
                    const float a = k * 2.4f + cays.uniform(-0.6f, 0.6f);
                    const bool palm = k < stems;
                    const float radius = palm ? 1.f + k * 1.7f : cays.uniform(2.f, 8.f);
                    const vec2 p = centre + radius * vec2(std::cos(a), std::sin(a));
                    const float h = key.at(p);
                    if (h < (palm ? 0.79f : 0.4f) || island::approach(p) || key.beach(p) > 0.38f) continue;
                    if (palm && key.radii.y < 13.f && k > 0) continue;
                    const float size = palm ? cays.uniform(0.78f, 1.24f) * palmScale * (k ? 0.89f : 1.26f)
                                            : cays.uniform(0.47f, 0.98f);
                    stemsAt.push_back({p, size * 0.85f});
                    offshore.push_back({p, h - (palm ? 0.22f : 1.59f * size), size, palm});
                }
            }
            // Small outcrops punctuate the beach. Only place them on the bank itself.
            for (int j = 0; j < clumps * 21; ++j) {
                const vec2 p = key.world({cays.uniform(-1, 1), cays.uniform(-1, 1)});
                const float h = key.at(p);
                if (h < -0.07f || h > 0.72f || island::approach(p) || key.beach(p) > 0.62f ||
                    valueNoise(p / 15.f) < 0.43f)
                    continue;
                for (int k = 0; k < 4; ++k) {
                    const vec2 q = p + vec2(cays.uniform(-1.6f, 1.6f), cays.uniform(-1.6f, 1.6f));
                    const float y = key.at(q);
                    if (y < -0.21f || y > 0.9f) continue;
                    const float r = cays.uniform(0.69f, 2.24f) / (1.f + 0.38f * k);
                    scene.addInstance({.mesh = rubble[cays.next() % rubble.size()],
                                       .material = stone,
                                       .transform = placed({q.x, y - 0.18f * r, q.y}, vec3(1.17f, 0.78f, 0.89f) * r,
                                                           cays.uniform(0, 6.28f))});
                }
            }
            const float size = glm::clamp(key.radii.y / 46.f, 0.61f, 1.48f);
            const int count =
                int(38 + key.radii.x * key.radii.y *
                             (0.026f + 0.019f * (1.f - glm::smoothstep(30.f, 70.f, key.radii.y))) / (size * size));
            for (int i = 0; i < count; ++i) {
                const vec2 q(tide.uniform(-1, 1), tide.uniform(-1, 1));
                const vec2 p = key.world(q);
                const float h = key.bed(q);
                if (h < 0.24f || island::approach(p)) continue;
                const float stand = valueNoise(p / 21.f);
                const float gap = key.beach(p);
                if (gap > 0.55f || (stand < 0.2f && tide.uniform() < 0.74f)) continue;
                // Low spreading scrub on the windward rim, taller clumps
                // inland. Keep the small keys below the palm crowns.
                const float rim = glm::smoothstep(0.18f, 1.59f, h) * (1.f - gap);
                const float r = size * tide.uniform(0.82f, 1.43f) * (0.83f + 0.32f * rim);
                const float height = r * (0.54f + 0.95f * stand) * (0.26f + 0.7f * rim);
                const float ground = island::Key::ground(shelf, bankStart, q);
                const auto model = placed({p.x, ground - 0.039f * height, p.y}, {r, height, r}, tide.uniform(0, 6.28f));
                const auto variant = tide.next();
                const auto tree = groveTypes[4 * (variant % 4) + (rim < 0.42f ? 3 : (variant / 4) % 3)];
                const glm::vec4 sway(7.f * height, 6.f, 0.03f * height, -2.f - tide.uniform());
                const float hue = tide.uniform(0.82f, 1.23f);
                const float rootRadius = 1.28f * r;
                if (std::any_of(stemsAt.begin(), stemsAt.end(),
                                [&](const auto& other) { return other.crowds(p, rootRadius); }))
                    continue;
                if (ground < 0.16f) continue;
                stemsAt.push_back({p, rootRadius});
                island::crownShade(shelf, bankStart, q, p, r);
                const auto plant = [&](Species mesh, bool full) {
                    auto trunk = scene.addInstance(
                        {.mesh = mesh.stem, .material = timber, .transform = model, .custom = sway, .visible = full});
                    auto crown = scene.addInstance({.mesh = mesh.crown,
                                                    .material = full ? shoots : leaves,
                                                    .transform = model,
                                                    .color = glm::vec4(hue * (1.17f - 0.27f * stand), hue, 0.76f, 1),
                                                    .custom = sway,
                                                    .visible = full});
                    return TreeParts{trunk, crown};
                };
                m_trees.push_back(
                    {plant(tree.full, true), plant(tree.reduced, false), vec3(p.x, h + height * 4.f, p.y), r * 0.49f});
                ++m_mangroves;
            }
        }
        const auto aggregate = roadMix(scene);
        if (!aggregate) return Error{aggregate.error()};
        const auto seabanks = addMesh(scene, shelf), viaduct = addMesh(scene, bridge);
        if (!seabanks) return Error{seabanks.error()};
        if (!viaduct) return Error{viaduct.error()};
        m_bed.push_back(scene.addInstance(
            {.mesh = *seabanks,
             .material = scene.addMaterial({.surface = shore,
                                            .roughness = 0.93f,
                                            .textures = {TextureId{}, turf, *aggregate, shelter},
                                            .params = {glm::vec4(0), glm::vec4(0), glm::vec4(0, 0, 1, 0)},
                                            .name = "outer key shoals"}),
             .waterBed = true}));
        scene.addInstance(
            {.mesh = *viaduct, .material = scene.addMaterial({.roughness = 0.79f, .name = "sound crossing"})});
        Random undergrowth{952880u};
        std::array<TreeMeshes, 4> rosettes;
        for (auto& tree : rosettes) {
            island::Plant plant;
            Random copy = undergrowth;
            plant.rosette(undergrowth);
            auto species = uploadPlant(plant);
            if (!species) return Error{species.error()};
            island::Plant distant;
            distant.distant = true;
            distant.rosette(copy);
            auto low = uploadPlant(distant);
            if (!low) return Error{low.error()};
            tree = {*species, *low};
        }
        m_homes = town.homes;
        m_blocks = town.buildings;
        m_turnarounds = town.courts;
        m_streetRun = town.longestRun;
        m_sconceCount = town.sconces.size();
        m_plasterMaps = {m_scans->loadTexture("materials/plaster_color.ktx2"),
                         m_scans->loadTexture("materials/plaster_mr.ktx2"),
                         m_scans->loadTexture("materials/plaster_normal.ktx2")};
        if (auto r = addBlocks(scene, town.facades,
                               {.surface = shore,
                                .roughness = 0.78f,
                                .textures = {m_plasterMaps[0]->texture(), m_plasterMaps[1]->texture(),
                                             m_plasterMaps[2]->texture(), shelter},
                                .params = {glm::vec4(0), glm::vec4(0, 5, 0, 0)},
                                .name = "inland facades"},
                               192.f, m_district);
            !r)
            return r;
        island::BoatYard yard(town);
        const auto wire = island::BoatYard::meshPattern(scene);
        if (!wire) return Error{wire.error()};
        if (auto r = addBlocks(scene, yard.wire,
                               {.roughness = 0.52f,
                                .metallic = 0.43f,
                                .blend = BlendMode::AlphaBlend,
                                .doubleSided = true,
                                .shadows = ShadowMode::None,
                                .textures = {*wire},
                                .name = "boatyard fencing"},
                               64.f, m_district);
            !r)
            return r;
        for (auto stand : island::BoatYard::stands) {
            const auto pose = placed(stand.origin + island::up * island::BoatYard::ride, glm::vec3(1), stand.yaw);
            for (const auto& part : m_launch)
                scene.addInstance({.mesh = part.mesh, .material = part.material, .transform = pose});
        }
        m_poleMaps = {m_scans->loadTexture("materials/wood_color.ktx2"), m_scans->loadTexture("materials/wood_mr.ktx2"),
                      m_scans->loadTexture("materials/wood_normal.ktx2")};
        if (auto r =
                addBlocks(scene, town.poles,
                          {.roughness = 0.96f,
                           .textures = {m_poleMaps[0]->texture(), m_poleMaps[1]->texture(), m_poleMaps[2]->texture()},
                           .name = "weathered utility poles"},
                          112.f, m_district);
            !r)
            return r;
        m_pavingMaps = {m_scans->loadTexture("materials/limestone_color.ktx2"),
                        m_scans->loadTexture("materials/limestone_mr.ktx2"),
                        m_scans->loadTexture("materials/limestone_normal.ktx2")};
        const auto exterior = [&](const MeshData& mesh, const auto& maps, const char* name) {
            return addBlocks(scene, mesh,
                             {.surface = shore,
                              .roughness = 1.f,
                              .textures = {maps[0]->texture(), maps[1]->texture(), maps[2]->texture(), shelter},
                              .params = {glm::vec4(0), glm::vec4(0, 6, 0, 0)},
                              .name = name},
                             112.f, m_district);
        };
        if (auto r = exterior(town.plaster, m_plasterMaps, "lime render"); !r) return r;
        if (auto r = exterior(town.paving, m_pavingMaps, "limestone paving"); !r) return r;
        if (auto r = exterior(town.siding, m_poleMaps, "painted weatherboards"); !r) return r;
        if (auto r = addBlocks(scene, town.walls,
                               {.surface = shore,
                                .roughness = 0.76f,
                                .textures = {TextureId{}, turf, *aggregate, shelter},
                                .params = {glm::vec4(0), glm::vec4(0, 1, 0, 0)},
                                .name = "coastal town"},
                               112.f, m_district);
            !r)
            return r;
        if (auto r = addBlocks(scene, town.glass,
                               {.surface = shore,
                                .roughness = 0.14f,
                                .metallic = 0.09f,
                                .params = {glm::vec4(0), glm::vec4(0, 2, 0, 0)},
                                .name = "windows"},
                               192.f, m_district);
            !r)
            return r;
        auto fit = [&](const MeshData& mesh, MaterialDesc material) -> Result<void> {
            const auto id = addMesh(scene, mesh);
            if (!id) return Error{id.error()};
            scene.addInstance({.mesh = *id, .material = scene.addMaterial(material)});
            return {};
        };
        const auto vines = addMesh(scene, town.vines);
        if (!vines) return Error{vines.error()};
        scene.addInstance({.mesh = *vines, .material = shoots});
        const auto shrub = scene.addMaterial({.surface = plants,
                                              .roughness = 0.67f,
                                              .doubleSided = true,
                                              .textures = {TextureId{}, leaf, fold, shelter},
                                              .params = {glm::vec4(0.28f, 3.f, 0, 1)},
                                              .name = "balcony hibiscus"});
        for (unsigned v = 0; v < island::Hibiscus::variants; ++v) {
            const auto bush = addMesh(scene, island::Hibiscus(v).mesh);
            if (!bush) return Error{bush.error()};
            for (const auto& plant : town.hibiscus)
                if (plant.variety == v)
                    scene.addInstance({.mesh = *bush,
                                       .material = shrub,
                                       .transform = placed(plant.root, plant.scale, plant.yaw),
                                       .custom = glm::vec4(plant.hue, -0.25f)});
        }
        if (auto r = fit(town.rooms, {.surface = shore,
                                      .roughness = 0.83f,
                                      .params = {glm::vec4(0), glm::vec4(0, 4, 0, 0)},
                                      .name = "villa interiors"});
            !r)
            return r;
        if (auto r = fit(town.diffusers, {.emissive = {1.76f, 0.93f, 0.39f}, .name = "pendant shades"}); !r) return r;
        if (auto r = fit(town.glazing, {.surface = shore,
                                        .baseColor = {1.f, 1.f, 1.f, 0.33f},
                                        .roughness = 0.094f,
                                        .blend = BlendMode::AlphaBlend,
                                        .shadows = ShadowMode::None,
                                        .params = {glm::vec4(0), glm::vec4(0, 3, 0, 0)},
                                        .name = "villa glazing"});
            !r)
            return r;
        const auto print = island::flamingoPrint(scene);
        if (!print) return Error{print.error()};
        const auto ring = addMesh(scene, island::flamingo());
        if (!ring) return Error{ring.error()};
        m_poolAnchor = town.floatAt;
        m_poolRing = scene.addInstance(
            {.mesh = *ring,
             .material = scene.addMaterial({.roughness = 0.246f, .textures = {*print}, .name = "inflated vinyl"}),
             .transform = placed(m_poolAnchor)});
        const auto pools = addMesh(scene, town.pools);
        if (!pools) return Error{pools.error()};
        m_district.push_back(
            scene.addInstance({.mesh = *pools,
                               .material = scene.addMaterial({.surface = shore,
                                                              .roughness = 0.13f,
                                                              .params = {glm::vec4(0), glm::vec4(0, 0, 1, 0)},
                                                              .name = "pool surface"})}));
        for (auto pos : town.berths) m_tenders.push_back(bowrider(scene, pos, 1.570796f));
        // Group the little chips by stretch of shoreline. A separate
        // instance per chip put hundreds of transforms into every cascade.
        Random scree{58121u};
        std::array<MeshData, 6> chips, banks;
        for (std::size_t k = 0; k < chips.size(); ++k) chips[k] = rockMesh(0.61f + float(k) * 2.1f, 5);
        for (auto pos : town.stones) {
            const float bank = valueNoise(vec2(pos.x * 0.15f, 7.f));
            const float r = rng.uniform(0.32f, 1.17f) * (0.48f + bank);
            const float yaw = rng.uniform(0, 6.28f);
            pos.y = 0.2f * pos.y + r * 0.21f - 0.09f;
            const vec3 scale =
                r * vec3{scree.uniform(0.81f, 1.33f), scree.uniform(0.47f, 1.01f), scree.uniform(0.51f, 0.96f)};
            const float tint = scree.uniform(0.42f, 1.18f);
            scene.addInstance({.mesh = rubble[scree.next() % rubble.size()],
                               .material = stone,
                               .transform = placed(pos, scale, yaw),
                               .color = glm::vec4(tint, tint, tint * scree.uniform(0.86f, 1.18f), 1)});
            auto& mesh = banks[std::size_t(std::clamp(int((pos.x + 105.f) / 35.f), 0, 5))];
            for (int j = 0; j < 3; ++j) {
                const float size = r * scree.uniform(0.18f, 0.49f);
                const vec3 at{pos.x + scree.uniform(-r, r), -0.037f, pos.z - r * scree.uniform(0.34f, 1.17f)};
                const vec3 dims = size * vec3{1.24f, scree.uniform(0.49f, 0.92f), 0.73f};
                const auto& chip = chips[scree.next() % chips.size()];
                const auto first = mesh.vertices.size();
                append(mesh, chip, placed(at, dims, yaw + float(j)), vec3(scree.uniform(0.48f, 1.12f)));
                for (std::size_t k = 0; k < chip.vertices.size(); ++k)
                    mesh.vertices[first + k].color *= chip.vertices[k].color;
            }
        }
        m_bankRocks = 0;
        for (const auto& rim : town.revetments) {
            const float x = 0.5f * (rim.front().x + rim.back().x);
            m_bankRocks += riprap(banks[std::size_t(std::clamp(int((x + 105.f) / 35.f), 0, 5))], rim, chips);
        }
        for (const auto& bank : banks) {
            if (bank.indices.empty()) continue;
            const auto part = addMesh(scene, bank);
            if (!part) return Error{part.error()};
            scene.addInstance({.mesh = *part, .material = stone});
        }
        m_palms = m_thickets = 0;
        for (int i = 0; i < 1720; ++i) {
            const vec2 p{rng.uniform(-161, 161), rng.uniform(-137, 140)};
            const auto g = groundAt(p);
            if (island::town(p) || g.height < 0.92f || glm::distance(p, kHill) < 12 || glm::distance(p, kHouse) < 8)
                continue;
            const float wet = fbm(p / 31.f + vec2(17, 31), 3);
            const bool palm = g.height < 8.5f && wet > 0.38f && rng.uniform() < (g.height < 2.8f ? 0.46f : 0.17f);
            if (!palm && (g.height < 1.78f || wet < 0.29f)) continue;
            const bool shrub = !palm && (g.height < 3.8f || rng.uniform() < 0.33f);
            const float size = palm    ? rng.uniform(0.62f, 1.56f)
                               : shrub ? rng.uniform(0.17f, 0.46f)
                                       : rng.uniform(0.63f, 1.45f);
            town.gardens.push_back({p, g.height - (shrub ? size * 1.8f : 0.14f), size, palm});
        }
        // A windbreak behind the low dune. Leave the end of the spit exposed.
        Random dune{45818u};
        for (vec2 centre :
             {vec2(145, -91), vec2(147, -103), vec2(141, -112), vec2(-118, -118), vec2(-141, -86), vec2(-140, -43)}) {
            for (int j = 0; j < 20; ++j) {
                const vec2 p = centre + vec2(dune.uniform(-6, 6), dune.uniform(-6, 6));
                const float h = strandHeight(p);
                if (h < 0.56f || h > 5.5f) continue;
                const bool palm = j < 3 && h > 0.76f;
                const float size = palm ? dune.uniform(0.61f, 1.14f) : dune.uniform(0.106f, 0.33f);
                town.gardens.push_back({p, h - (palm ? 0.1f : size * 2.35f), size, palm});
            }
        }
        // Exclude the swash zone on natural beaches. Test around
        // the root as well as under it, including across narrow spits.
        const auto drySite = [](vec2 p) {
            if (island::town(p) && p.y < 88.f) return true;
            if (strandHeight(p) < 0.88f) return false;
            for (int j = 0; j < 12; ++j) {
                const float a = j * 6.283185f / 12.f;
                const auto d = vec2(std::cos(a), std::sin(a));
                for (float r : {2.5f, 5.f})
                    if (strandHeight(p + r * d) < 0.37f) return false;
            }
            return true;
        };
        m_fanPalms = m_specimens = 0;
        const auto mainland = town.gardens.size();
        town.gardens.insert(town.gardens.end(), offshore.begin(), offshore.end());
        for (std::size_t n = 0; n < town.gardens.size(); ++n) {
            const auto& [p, h, size, palm] = town.gardens[n];
            auto& seed = n < mainland ? rng : cays;
            const float width = size * (palm ? seed.uniform(0.67f, 0.92f) : seed.uniform(0.91f, 1.38f)) *
                                (n >= mainland && palm ? 1.28f : 1.f);
            const float yaw = seed.uniform(0, 6.28f);
            const bool lowPalm = palm && size <= 0.46f && p.y < -88 && island::town(p);
            auto model = placed({p.x, h - (lowPalm ? 0.f : 0.11f), p.y},
                                lowPalm ? vec3(size * 2.6f) : vec3(width, size, width), yaw);
            const auto cultivar = seed.next();
            const bool courtyard = palm && !lowPalm && n < mainland && p.y > -88 && p.y < 90 && island::town(p) &&
                                   (size < 0.89f || cultivar % 3 == 0);
            const bool fan = !courtyard && palm && size > 0.46f && cultivar % 5 == 0;
            const auto index = fan    ? coconutCount + (cultivar / 5) % (palmCount - coconutCount)
                               : palm ? cultivar % coconutCount
                                      : palmCount + cultivar % hardwoodCount;
            TreeMeshes type = lowPalm ? rosettes[cultivar % rosettes.size()] : types[index];
            const bool roadside =
                !palm && n < mainland && p.y > 141 && p.y < 387 && std::abs(p.x - island::axisAt(p.y) + 72.5f) < 27;
            if (roadside && size >= 0.44f) type = types[types.size() - streetTrees + cultivar % streetTrees];
            if (courtyard) type = dates[(cultivar / 3) % dates.size()];
            const bool specimen = p.y < -88.f && island::town(p) && size > 0.56f;
            if (specimen) {
                Random local{cultivar};
                auto single = grow(local, palm, fan, int(cultivar % 6));
                if (!single) return Error{single.error()};
                type = *single;
            }
            const float growth = float(cultivar >> 8) * (1.f / 16777216.f);
            glm::vec4 sway(size * (lowPalm     ? 5.f
                                   : courtyard ? 6.f
                                   : fan       ? 10.f
                                   : palm      ? 13.f
                                               : 9.f),
                           palm ? 8.f : 6.f, palm ? 0.f : 0.052f * size, (palm ? -0.75f : -2.f) - growth);
            const float vigour = seed.uniform(0.79f, 1.17f);
            const float salt = glm::clamp(0.64f * seed.uniform() + 0.55f * valueNoise(p / 21.f) - 0.09f, 0.f, 1.f);
            const vec3 cool = fan    ? vec3(0.84f, 1.01f, 0.92f)
                              : palm ? vec3(0.73f, 0.93f, 0.94f)
                                     : vec3(0.76f, 0.91f, 0.96f);
            const vec3 warm = fan    ? vec3(1.26f, 1.07f, 0.78f)
                              : palm ? vec3(1.16f, 1.01f, 0.74f)
                                     : vec3(1.12f, 0.98f, 0.82f);
            const vec3 leafTint = glm::mix(cool, warm, salt) * vigour;
            if (p.y < kHouse.y && p.y > kHouse.y - 17.f && p.x > kHill.x - 4.f && p.x < kHouse.x + 13.f) continue;
            if (!palm && glm::distance(p, vec2(149, -108)) < 7.7f) continue;
            if (n < mainland && palm && !drySite(p)) continue;
            float windLimit = 32;
            if (n < mainland && !lowPalm && (palm || size >= 0.32f)) {
                if (!shapes[type.shape].fit(town.obstacles, model, sway, windLimit, palm)) continue;
            }
            if (specimen) ++m_specimens;
            if (fan) ++m_fanPalms;
            const auto placeTree = [&](Species mesh, bool full) {
                auto load = sway;
                if (!palm && !full) load.z = 0.f;
                const auto trunk = scene.addInstance({.mesh = mesh.stem,
                                                      .material = !palm ? timber : stipe,
                                                      .transform = model,
                                                      .custom = load,
                                                      .visible = full});
                const auto head = scene.addInstance({.mesh = mesh.crown,
                                                     .material = fan    ? fans
                                                                 : palm ? (full ? pinnae : fronds)
                                                                 : full ? shoots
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
            if (palm) {
                m_palmWind.push_back({m_trees.size() - 1, crown, leafTint, sway, windLimit});
                ++m_palms;
            } else
                ++m_thickets;
        }
        // The last band of salt-tolerant plants hugs the sand. Scatter in
        // patches rather than at regular intervals along the high-water mark.
        const auto tips = island::shoot(scene);
        if (!tips) return Error{tips.error()};
        const auto saltBush = canopy(*tips, true);
        Random flora{17364u};
        std::array<MeshId, 3> blades;
        std::array<Species, 3> brush;
        for (std::size_t i = 0; i < brush.size(); ++i) {
            island::Plant grass, bush;
            grass.tuft(flora, 0.18f + 0.35f * float(i));
            bush.brush(flora, int(i));
            const auto leaf = addMesh(scene, grass.leaves), stem = addMesh(scene, bush.stem),
                       crown = addMesh(scene, bush.leaves);
            if (!leaf) return Error{leaf.error()};
            if (!stem) return Error{stem.error()};
            if (!crown) return Error{crown.error()};
            blades[i] = *leaf;
            brush[i] = {*stem, *crown};
        }
        Random bankSeed{15735u};
        for (const auto& root : town.vergeTufts) {
            const float size = bankSeed.uniform(0.18f, 0.44f);
            scene.addInstance({.mesh = blades[bankSeed.next() % blades.size()],
                               .material = thinLeaves,
                               .transform = placed(root - vec3(0, 0.012f, 0), vec3(size), bankSeed.uniform(0, 6.28f)),
                               .custom = {size, 3.8f, 0.013f * size, 0}});
        }
        const auto shrubAt = [&](vec2 p, float h, float size, Random& seed) {
            const auto& type = brush[seed.next() % brush.size()];
            const float tint = seed.uniform(0.55f, 1.21f);
            const auto root =
                placed({p.x, h - 0.09f * size, p.y}, {size * 1.16f, size, size * 0.91f}, seed.uniform(0, 6.28f));
            const glm::vec4 sway(size * 1.32f, 3.8f, 0.009f * size, 0);
            scene.addInstance({.mesh = type.stem, .material = bark, .transform = root, .custom = sway});
            scene.addInstance({.mesh = type.crown,
                               .material = saltBush,
                               .transform = root,
                               .color = {tint, tint, tint, 1.f},
                               .custom = sway});
        };
        Random border{94732u};
        const auto wax = scene.addMaterial({.surface = plants,
                                            .roughness = 0.52f,
                                            .doubleSided = true,
                                            .textures = {leaf, TextureId{}, fold, shelter},
                                            .params = {glm::vec4(0.35f, 0, 0, 1)},
                                            .name = "cordyline"});
        std::array<MeshId, 6> clumps;
        for (std::size_t i = 0; i < clumps.size(); ++i) {
            auto mesh = addMesh(scene, island::borderPlant(border, int(i % 3)));
            if (!mesh) return Error{mesh.error()};
            clumps[i] = *mesh;
        }
        for (const auto& [p, back] : town.borders) {
            const float size = border.uniform(0.49f, 1.07f);
            const auto variety = border.next() % 10;
            const auto id = (variety < 5 ? 0 : variety < 8 ? 1 : 2) + (border.next() % 2) * 3;
            scene.addInstance({.mesh = clumps[id],
                               .material = wax,
                               .transform = placed({p.x, island::grade - 0.019f, p.y}, vec3(0.66f, 1.08f, 0.66f) * size,
                                                   border.uniform(0, 6.28f)),
                               .custom = {size, 3.8f, 0.013f * size, 0}});
            if (variety < 6) shrubAt(p + back * 0.23f, island::grade, size * 0.71f, border);
        }
        Random beds{7283u};
        for (const auto& at : town.beds) shrubAt(at, island::grade + 0.16f, beds.uniform(0.33f, 0.84f), beds);
        for (const auto& well : town.palmWells) {
            for (int i = 0; i < 7; ++i) {
                const float a = 6.283185f * i / 7.f + beds.uniform(-0.15f, 0.15f);
                shrubAt(well + vec2(0.73f * std::cos(a), 0.51f * std::sin(a)), island::grade + 0.082f,
                        beds.uniform(0.29f, 0.51f), beds);
            }
        }
        // Hedges behind the sign and on the outer flank of the entrance.
        Random hedge{4913u};
        for (int i = 0; i < 32; ++i) {
            const vec2 p(2.42f - i * 0.52f, -25.72f + hedge.uniform(-0.15f, 0.12f));
            if (i == 6 || i == 10 || (p.x < -0.51f && p.x > -5.8f)) continue;
            shrubAt(p, island::grade, hedge.uniform(0.48f, 0.81f), hedge);
        }
        for (int i = 0; i < 16; ++i) {
            const float x = -2.2f - i * 0.72f;
            const float r = hedge.uniform(0.21f, 0.32f);
            scene.addInstance({.mesh = rubble[i % rubble.size()],
                               .material = stone,
                               .transform = placed({x, island::grade + 0.076f, -27.45f + hedge.uniform(-0.08f, 0.08f)},
                                                   {r, 0.73f * r, 1.14f * r}, i * 2.4f)});
        }
        for (int i = 0; i < 6; ++i) {
            if (i == 2) continue;
            const float size = hedge.uniform(0.42f, 0.69f);
            const auto& tree = rosettes[i % rosettes.size()];
            const auto model = placed({1.82f - 2.52f * i, island::grade, -26.18f}, vec3(size), i * 2.41f);
            const glm::vec4 sway(2.f * size, 6.f, 0.f, -0.83f - i * 0.14f);
            const auto place = [&](Species mesh, bool full) {
                const auto stemId = scene.addInstance(
                    {.mesh = mesh.stem, .material = stipe, .transform = model, .custom = sway, .visible = full});
                const auto leafId = scene.addInstance({.mesh = mesh.crown,
                                                       .material = full ? pinnae : fronds,
                                                       .transform = model,
                                                       .custom = sway,
                                                       .visible = full});
                return TreeParts{stemId, leafId};
            };
            const auto crown = vec3(model[3]) + vec3(0, sway.x, 0);
            m_trees.push_back({place(tree.full, true), place(tree.reduced, false), crown, size * .4f});
            m_palmWind.push_back({m_trees.size() - 1, crown, vec3(1), sway});
        }
        // Short grass rooted on the triangles of the two coastal slopes.
        // Share geometry per strip so whole stands can be culled together.
        m_slopeBlades = 0;
        Random sod{147372u};
        for (float side : {-1.f, 1.f})
            for (int strip = 0; strip < 6; ++strip) {
                MeshData field;
                for (int j = 0; j < 2600; ++j) {
                    const vec2 p(side * sod.uniform(104, 156), -116.f + strip * 17.f + sod.uniform(0, 17));
                    const float h = strandHeight(p);
                    if (h < 0.92f || h > 8.6f || bluffs[side < 0 ? 0 : 1].topAt(p) > h + 0.06f ||
                        glm::distance(p, kHill) < 3.35f || glm::distance(p, kHouse) < 5.4f || island::town(p))
                        continue;
                    const float patch = 0.66f * valueNoise(p * 0.28f) + 0.34f * valueNoise(p * 1.3f);
                    const float cover = glm::smoothstep(0.89f, 1.83f, h) * glm::smoothstep(0.31f, 0.72f, patch);
                    if (cover < sod.uniform(0.06f, 0.94f)) continue;
                    const float height = sod.uniform(0.079f, 0.225f) * (0.61f + cover);
                    const float dry = glm::smoothstep(0.37f, 0.91f, valueNoise(p * 0.21f) + sod.uniform(-0.18f, 0.17f));
                    const vec3 hue = glm::mix(vec3(0.082f, 0.136f, 0.039f), vec3(0.31f, 0.234f, 0.094f), dry);
                    const vec3 root(p.x, h - 0.051f, p.y);
                    const int count = 6 + int(cover * 8);
                    m_slopeBlades += count;
                    for (int k = 0; k < count; ++k) {
                        const vec3 dir = island::radial(k * 2.4f + sod.uniform(-0.51f, 0.51f));
                        const float length = height * sod.uniform(0.66f, 1.32f);
                        const vec3 start = root + dir * sod.uniform(0.01f, 0.067f);
                        const vec3 lean = vec3(0.32f, 0, 0.14f) + dir * sod.uniform(0.21f, 1.15f);
                        const vec3 tip = start + length * (island::up + lean);
                        const vec3 span = glm::cross(dir, island::up) * sod.uniform(0.007f, 0.017f);
                        const vec3 n = glm::normalize(island::up * 1.7f + dir);
                        const auto first = std::uint32_t(field.vertices.size());
                        for (float sign : {-1.f, 1.f})
                            field.vertices.push_back({start + sign * span, n, {0, start.y}, glm::vec4(hue * 0.49f, 1)});
                        if (length > 0.24f) {
                            const vec3 bend = start + length * (island::up * 0.76f + lean * 0.35f);
                            for (float sign : {-1.f, 1.f})
                                field.vertices.push_back(
                                    {bend + sign * span * 0.62f, n, {0, start.y}, glm::vec4(hue * 1.08f, 1)});
                            island::join(field, first, 2);
                        }
                        const auto end = std::uint32_t(field.vertices.size());
                        field.vertices.push_back({tip, n, {0, start.y}, glm::vec4(hue * sod.uniform(1.13f, 2.1f), 1)});
                        field.indices.insert(field.indices.end(), {end - 2, end - 1, end});
                    }
                }
                if (field.indices.empty()) continue;
                const auto grass = addMesh(scene, field);
                if (!grass) return Error{grass.error()};
                scene.addInstance({.mesh = *grass,
                                   .material = thinLeaves,
                                   .custom = glm::vec4(0.54f, 3.8f, 0.012f, 2),
                                   .castsShadows = false});
            }
        Random verge{3721u};
        for (int j = 0; j < 196; ++j) {
            const vec2 p = kHouse + vec2(verge.uniform(-12.f, 11.f), verge.uniform(-10.f, -2.f));
            if (std::abs(p.x - kHouse.x - KeeperHouse::foot.x) < verge.uniform(0.8f, 1.4f) ||
                valueNoise(p * 0.52f) < 0.51f || glm::distance(p, kHill) < 4.4f)
                continue;
            const float size = verge.uniform(0.23f, 0.71f);
            scene.addInstance(
                {.mesh = blades[flora.next() % blades.size()],
                 .material = thinLeaves,
                 .transform = placed({p.x, groundAt(p).height - 0.055f, p.y}, vec3(size), verge.uniform(0.f, 6.28f)),
                 .custom = glm::vec4(size, 2.1f, 0.017f, 1)});
        }
        for (int j = 0; j < 3200; ++j) {
            const vec2 p{rng.uniform(-154, 154), rng.uniform(-128, 131)};
            const auto g = groundAt(p);
            if (g.height < 1.04f || g.height > 5.1f || island::town(p) || valueNoise(p * 0.103f) < 0.42f) continue;
            const float size = rng.uniform(0.62f, 1.9f);
            const auto grass = blades[flora.next() % blades.size()];
            const float angle = rng.uniform(0, 6.28f);
            if (p.x > 102 && p.y < -78) continue; // Low salt grass replaces tall meadow tufts on the east dune.
            scene.addInstance({.mesh = grass,
                               .material = thinLeaves,
                               .transform = placed({p.x, g.height - 0.1f, p.y}, vec3(size), angle),
                               .custom = glm::vec4(size, 2.1f, 0.017f, 1),
                               .castsShadows = false});
        }
        // Salt scrub occupies pockets on the benches and overhangs their
        // edges. Root each clump on the higher of the ledge and the soil.
        Random scrub{725147u};
        for (int i = 0; i < 960; ++i) {
            const vec2 p{scrub.uniform(-159, -108), scrub.uniform(-123, -17)};
            if (glm::distance(p, kHill) < 7.5f || glm::distance(p, kHouse) < 8.7f) continue;
            const auto soil = strandHeight(p), h = std::max(soil, bluffs[0].topAt(p));
            if (h < 0.7f || h > 9.f || valueNoise(p / 6.7f) < 0.42f) continue;
            const float size = scrub.uniform(0.32f, 1.18f);
            shrubAt(p, h, size, scrub);
        }
        // Trailing growth follows damp cracks in the steep bare banks.
        for (int i = 0; i < 520; ++i) {
            const vec2 p{scrub.uniform(-153, -131), scrub.uniform(-92, -48)};
            const float y = strandHeight(p);
            if (y < 1.6f || y > 7.5f || bluffs[0].topAt(p) > y || valueNoise(p * 0.68f) < 0.36f) continue;
            if (y - strandHeight(p - vec2(0.7f, 0)) < 0.24f) continue;
            shrubAt(p, y, scrub.uniform(0.35f, 1.26f), scrub);
        }
        // Salt grass spreads out of the dune in patches. Vary density,
        // colour and height independently. Anchor each runner on the drawn bed.
        Random oats{4733u};
        MeshData meadow;
        m_runners = 0;
        // Reuse small windblown clumps to fill in the heart of a stand.
        // Leave the outlying blades individually rooted.
        std::array<MeshId, 5> bunches;
        Random fill{52189u};
        for (auto& id : bunches) {
            island::Plant plant;
            plant.tuft(fill, fill.uniform(0.37f, 0.93f));
            for (auto& v : plant.leaves.vertices) {
                v.position.x *= 0.71f;
                v.position.z *= 0.71f;
                v.normal = glm::normalize(v.normal + island::up * 1.27f);
                v.color = glm::vec4(glm::vec3(v.color) * vec3(1.46f, 1.32f, 0.82f) + vec3(0.054f, 0.039f, 0.007f), 1);
            }
            const auto mesh = addMesh(scene, plant.leaves);
            if (!mesh) return Error{mesh.error()};
            id = *mesh;
        }
        for (int i = 0; i < 12100; ++i) {
            const vec2 p{oats.uniform(107.f, 158.f), oats.uniform(-126.f, -86.f)};
            const float h = strandHeight(p);
            if (h < 0.35f || h > 2.42f || bluffs[1].topAt(p) > h || glm::distance(p, vec2(149, -108)) < 7.7f) continue;
            const float patch = valueNoise(p / 4.7f) + 0.48f * (valueNoise(p * 0.86f) - 0.5f);
            const float full = glm::smoothstep(0.23f, 0.84f, h) * glm::smoothstep(0.19f, 0.64f, patch);
            if (oats.uniform() > full) continue;
            if (h < 1.69f && full > 0.34f) {
                const float rise = fill.uniform(0.26f, 0.51f) * (0.48f + full);
                scene.addInstance(
                    {.mesh = bunches[fill.next() % bunches.size()],
                     .material = thinLeaves,
                     .transform = placed({p.x, h, p.y}, {rise * 1.52f, rise, rise * 1.25f}, fill.uniform(0, 6.28f)),
                     .custom = {rise, 2.1f, 0.01f, 1.25f}});
            }
            if (h > 0.82f && patch > 0.56f && i % 18 == 0) shrubAt(p, h, oats.uniform(0.4f, 1.18f), oats);
            const float dry = glm::clamp(0.81f + 0.28f * valueNoise(p * 0.67f) - 0.29f * h, 0.f, 1.f);
            const vec3 base = glm::mix(vec3(0.129f, 0.168f, 0.043f), vec3(0.58f, 0.458f, 0.145f), dry);
            for (int j = 0; j < 2 + int(4 * full); ++j) {
                const vec2 q = p + vec2(oats.uniform(-0.49f, 0.49f), oats.uniform(-0.31f, 0.31f));
                const float y = strandHeight(q);
                if (y < 0.315f) continue;
                ++m_runners;
                const vec3 root(q.x, y - 0.017f, q.y);
                const float size = (0.19f + 0.28f * full) * oats.uniform(0.52f, 1.34f);
                const int count = 4 + int(oats.next() % 6);
                for (int k = 0; k < count; ++k) {
                    const auto axis = island::radial(k * 2.4f + j + oats.uniform(-0.43f, 0.42f));
                    const float length = size * oats.uniform(0.54f, 1.23f);
                    const auto lean = axis * oats.uniform(0.12f, 0.95f) + vec3(0.24f, 0, 0.06f);
                    const auto span = glm::cross(axis, island::up) * oats.uniform(0.006f, 0.014f);
                    const vec3 tint = base * oats.uniform(0.59f, 1.19f);
                    const auto first = std::uint32_t(meadow.vertices.size());
                    const vec3 normal = glm::normalize(island::up * 1.35f + axis);
                    for (float t : {0.f, 0.57f, 1.f}) {
                        const auto v = root + length * t * (island::up * (1.17f - 0.42f * t * t) + lean * t);
                        const vec3 c = tint * (0.39f + t * 1.03f) + vec3(0.089f, 0.073f, 0.031f) * t * t;
                        for (float side : {-1.f, 1.f})
                            meadow.vertices.push_back(
                                {v + span * side * (1.f - t * t * 0.96f), normal, {0, root.y}, glm::vec4(c, 1)});
                    }
                    island::join(meadow, first, 2);
                    island::join(meadow, first + 2, 2);
                }
            }
        }
        auto cover = addMesh(scene, meadow);
        if (!cover) return Error{cover.error()};
        scene.addInstance({.mesh = *cover, .material = thinLeaves, .custom = {0.53f, 2.1f, 0.007f, 2}});
        // Short, dense groundcover at the forest edge. Bury the branching
        // point, leaving just the overlapping outer leaves above the sand.
        for (int i = 0; i < 3800; ++i) {
            const vec2 p{rng.uniform(-138, 138), rng.uniform(-116, 85)};
            const auto g = groundAt(p);
            if (g.height < 1.6f || g.height > 6.8f || island::town(p) || valueNoise(p * 0.17f) < 0.38f) continue;
            const float size = rng.uniform(0.085f, 0.268f);
            const auto& type = types[palmCount + rng.next() % hardwoodCount].reduced;
            if (nearStrand(p)) {
                const auto& bluff = bluffs[p.x < 0 ? 0 : 1];
                shrubAt(p, std::max(strandHeight(p), bluff.topAt(p)), size * 5.2f, flora);
                continue;
            }
            const auto root =
                placed({p.x, g.height - size * 3.47f, p.y}, {size * 1.65f, size, size * 1.65f}, rng.uniform(0, 6.28f));
            scene.addInstance({.mesh = type.crown,
                               .material = leaves,
                               .transform = root,
                               .color = glm::vec4(1.24f, 1.05f, 0.67f, 1.f),
                               .custom = glm::vec4(size * 10.f, 5.f, 0.012f, 0)});
        }
        // Broken limestone along the exposed ends. Keep the navigable
        // shallows clear and seat every block in the same heightfield.
        for (int i = 0; i < 2300; ++i) {
            const vec2 p{rng.uniform(-163, 164), rng.uniform(-130, 147)};
            const auto g = groundAt(p);
            if (g.height < 0.1f || g.height > 14.f || (std::abs(p.x) < 83 && p.y < 0) || island::town(p)) continue;
            const float mass = fbm(p / 39.f, 3);
            if (mass < 0.46f || (p.x > 110 && p.y < -60) || (p.x < -104 && p.y < 10)) continue;
            const float radius = rng.uniform(0.46f, 5.9f) * (mass - 0.32f) * 2.9f;
            const vec3 size(radius * 1.41f, radius * rng.uniform(0.55f, 1.31f), radius);
            const float yaw = rng.uniform(-0.45f, 0.45f);
            // Leave an approach from the tower door to the house.
            if (glm::distance(p, kHouse + vec2(-7.f, -7.f)) < 4.2f + size.x) continue;
            if (glm::distance(p, kHill) < 6.f + size.x || glm::distance(p, kHouse) < 8.6f + size.x) continue;
            scene.addInstance({.mesh = rubble[std::size_t(i) % rubble.size()],
                               .material = stone,
                               .transform = placed({p.x, g.height - size.y * 0.23f, p.y}, size, yaw)});
        }
        // Pale coral fragments among smaller, darker seeds on the open beach.
        Random shells{42141u};
        MeshData wash;
        for (int i = 0; i < 3750; ++i) {
            const vec2 p{shells.uniform(119.f, 159.f), shells.uniform(-127.f, -87.f)};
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
        for (int i = 0; i < 6700; ++i) {
            const vec2 p{litter.uniform(103, 159), litter.uniform(-131, -85)};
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
        const auto debris = addMesh(scene, wash);
        if (!debris) return Error{debris.error()};
        scene.addInstance({.mesh = *debris, .material = scene.addMaterial({.roughness = 0.93f, .name = "shell grit"})});
        // Bleached limbs settle almost parallel to the high-water mark.
        // Sample along each limb so its forks rest on uneven sand.
        island::Plant drift;
        for (int i = 0; i < 520; ++i) {
            const vec2 p{dune.uniform(105, 161), dune.uniform(-129, -91)};
            const float h = strandHeight(p);
            if (h < 0.31f || h > 0.52f || valueNoise(p / 6.f) < 0.56f) continue;
            const auto v = vec2(strandHeight(p + vec2(0, 0.9f)) - h, h - strandHeight(p + vec2(0.9f, 0)));
            if (glm::dot(v, v) < 0.0004f) continue;
            const auto axis = glm::normalize(v) * dune.uniform(0.34f, 1.26f);
            const auto side = vec2(-axis.y, axis.x);
            const auto sand = [](vec2 q, float y) { return vec3(q.x, strandHeight(q) + y, q.y); };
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
        for (const auto& bluff : bluffs) {
            const auto part = addMesh(scene, bluff.rock);
            if (!part) return Error{part.error()};
            m_bed.push_back(scene.addInstance({.mesh = *part, .material = stone, .waterBed = true}));
        }
        return {};
    }

    void setCruiser(bool on) {
        if (m_cruiser == on) return;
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
        m_cruiser = on;
        m_boat = old;
        m_boat.halfLength = on ? 4.5f : kBoatLength * 0.36f;
        m_boat.halfWidth = on ? 1.34f : kBoatBeam * 0.6f;
        if (docked) m_boat.position = mooring();
        if (running) {
            setSail(true);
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
        m_scene->restartParticles(m_spray);
        m_scene->setVisible(m_boat.instance, !on);
        for (auto id : m_boat.fittings)
            if (id) m_scene->setVisible(id, !on);
        for (auto id : m_bowParts) m_scene->setVisible(id, !on);
        for (auto part : m_cruiserParts) m_scene->setVisible(part, on);
        for (auto fan : m_fans) {
            m_scene->setParticlesVisible(fan.drops, on);
            m_scene->setParticlesVisible(fan.veil, on);
        }
        m_scene->setParticlesVisible(m_spray, !on);
        m_scene->setWake(on ? m_wake : m_cruiserWake, {}, {0, -1}, 0);
        setLamps(m_lampsOn);
        m_trailTime = -1;
    }

    void launch(glm::vec2 at, float yaw) {
        setCruiser(true);
        m_boat.position = at;
        m_boat.yaw = glm::radians(yaw);
        m_surface.evaluate(m_waves, sectionTime);
        place(m_boat);
        setSail(true);
        m_throttle = 1;
        m_follow = true;
    }

    void sternView() {
        m_follow = true;
        camera.distance = m_cruiser ? 12.25f : 7.0f;
        camera.pitch = glm::radians(7.f);
        camera.yaw = m_boat.yaw - glm::radians(16.f);
    }

    void waterfront(bool close = false) {
        setSail(false);
        m_minute = -1;
        m_freeze = m_night = false;
        m_clouds = true;
        m_elevation = close ? 38.f : 52.f;
        m_azimuth = close ? 39.f : 97.f;
        m_look = 5;
        m_caps = 0.36f;
        m_murk = 1.36f;
        m_foam = 0.74f;
        if (settings.water == Water::Off) settings.water = Water::Medium;
        setSea(0);
        setSky(skyIndex("trades"));
        setLamps(false);
        setCruiser(!close);
        m_boat.position = mooring();
        m_boat.yaw = kMooredYaw;
        setView(View::Island);
        if (close) {
            camera.target = {kMooring.x, 0.85f, kMooring.y};
            settings.shadowDistance = 60.f;
            camera.distance = 8.7f;
            camera.pitch = glm::radians(22.f);
            camera.yaw = glm::radians(133.f);
        }
    }

    void chaseView() {
        m_follow = true;
        camera.distance = 14.8f;
        camera.pitch = glm::radians(14.f);
        camera.fovY = glm::radians(43.f);
        camera.yaw = m_boat.yaw;
        camera.target = {m_boat.position.x, m_desc.level + m_boat.height + 1.58f, m_boat.position.y};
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
        camera.target = {look.x, glm::mix(camera.target.y, m_desc.level + 1.58f + m_boat.height, blend(3.2f)), look.y};
        m_lastView = camera;
    }

    void releaseHelm() {
        m_menu.open = false;
        m_helm = false;
        m_throttle = m_rudder = 0.f;
    }

    void nightCruise(bool drive) {
        waterfront(true);
        setView(View::Yacht);
        setTimeOfDay(0);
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

    void dayCruise(bool morning = false, bool byTown = false) {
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
        if (byTown)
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
        m_minute = -1;
        m_clouds = m_night = true;
        m_elevation = 16.0f;
        m_azimuth = 350.0f;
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
        setSky(skyIndex("tempest"));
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
        if (coastalView() && night && !tempest()) {
            e.skyHorizon = {0.037f, 0.071f, 0.137f};
            e.skyZenith = {0.006f, 0.016f, 0.049f};
            e.fogColor = {0.055f, 0.085f, 0.141f};
            e.fogDensity = 0.0026f;
            e.skyAmbient = {0.067f, 0.104f, 0.181f};
            e.groundAmbient = {0.024f, 0.029f, 0.05f};
            e.exposure = 1.14f;
        }
        if (coastalView() && !night) {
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
        auto day = palette(m_night, towardSun);
        auto& e = day.environment;
        // Let the sky and indirect light pass through twilight before changing the shadow direction.
        if (m_minute >= 0 && !m_night && m_elevation < 0.f) {
            const float t = glm::smoothstep(0.f, 9.f, -m_elevation);
            const auto moon = palette(true, towardSun).environment;
            const auto blend = [&](auto member) { e.*member = glm::mix(e.*member, moon.*member, t); };
            blend(&Environment::skyHorizon);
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
            e.sunGlow *= 1.f - t;
        } else if (m_minute >= 0 && m_night) {
            const float rise = glm::smoothstep(8.f + 18.f * 9.f / 68.f, 13.f, m_elevation);
            day.sunColor *= rise;
            e.sunGlow *= rise;
            e.sunDisc *= rise;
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
    Buoyancy::Water cruiserWater(glm::vec2 centre, glm::vec2 forward, float speed) const {
        const glm::vec2 right(-forward.y, forward.x);
        float area = 0, first = 0, second = 0, level = 0, moment = 0, beamMoment = 0, beamSecond = 0;
        for (int i = -2; i <= 2; ++i) {
            const float x = float(i) * 2.5f;
            const float w = i == 2 ? 0.75f : i == 1 ? 1.26f : 1.44f;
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

    void place(Floater& f) {
        const glm::vec3 forward(-std::sin(f.yaw), 0.0f, -std::cos(f.yaw));
        const glm::vec3 right(std::cos(f.yaw), 0.0f, -std::sin(f.yaw));
        const auto level = [&](float along, float across) {
            const glm::vec3 p = forward * along + right * across;
            return waterAt(f.position + glm::vec2(p.x, p.z));
        };
        glm::vec3 up;
        if (m_cruiser && &f == &m_boat) {
            const auto plane = cruiserWater(f.position, {forward.x, forward.z}, 0.f);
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
        const bool lit = m_lampsOn && (!l.onBoat || m_cruiser == l.cruiserOnly);
        if (!lit) d.intensity = 0.0f;
        m_scene->setLight(l.light, d);
        if (l.bulb) {
            m_scene->setTransform(l.bulb, placed(d.position, glm::vec3(l.radius)));
            m_scene->setVisible(l.bulb, lit);
        }
    }

    bool coastalView() const {
        return m_view == View::Island || m_view == View::Lighthouse || m_view == View::Spit || m_view == View::Cay ||
               m_view == View::Keys || m_view == View::Reef || m_view == View::Sound || m_view == View::Yacht ||
               m_view == View::Palms;
    }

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
        for (const InstanceId instance : m_bed) m_scene->setWaterBed(instance, on);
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
        m_scene->setInstanceColor(m_house, glm::vec4(1), glm::vec4(m_houseBase, on ? 1.f : 0.f));
        for (const auto id : m_district)
            m_scene->setInstanceColor(id, glm::vec4(1), glm::vec4(on ? 1.f : 0.f, 0, 0, 0));
        m_scene->setVisible(m_strips, on && m_cruiser);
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
        m_scene->setInstanceColor(m_island, glm::vec4(1), glm::vec4(light, 0, 0, 0));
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
        for (Floater& tender : m_tenders) {
            place(tender);
            bounce(tender, 0.f);
        }
        if (m_lampsOn)
            for (const Lamp& l : m_lamps)
                if (l.onBoat && m_cruiser == l.cruiserOnly) placeLamp(l);
    }

    void floatThings() {
        const float t = float(sectionTime);
        const auto drift = m_poolAnchor + glm::vec3(0.29f * std::sin(0.38f * t), 0.013f * std::sin(2.78f * t),
                                                    0.19f * std::sin(t * 0.57f));
        m_scene->setTransform(m_poolRing, glm::rotate(placed(drift, glm::vec3(1), 0.22f + 0.37f * std::sin(0.32f * t)),
                                                      0.036f * std::sin(2.14f * t), glm::vec3(1, 0, 0)));
        m_surface.evaluate(m_waves, sectionTime);
        if (m_sail)
            sail();
        else
            place(m_boat);
        for (Floater& buoy : m_buoys) place(buoy);
        shadeBoats();

        // The boat's wake and its spray follow its speed through the water: the body's when it is one, else what its
        // place changed by over the section's clock (a script that moves it).
        const glm::vec2 heading(-std::sin(m_boat.yaw), -std::cos(m_boat.yaw));
        const double passed = sectionTime - m_trailTime;
        const bool jumped =
            passed < -1e-5 || passed > 0.5 || m_trailTime < 0.0 || glm::distance(m_boat.position, m_trailFrom) > 3.0f;
        if (tempest() && settings.water != Water::Off && passed > 0 && !jumped) spindrift(passed);
        if (!m_sail && (passed > 1e-5 || jumped))
            m_boatSpeed = jumped ? 0.0f : glm::dot(m_boat.position - m_trailFrom, heading) / float(passed);
        m_trailTime = sectionTime;
        m_trailFrom = m_boat.position;
        if (!m_cruiser) {
            if (m_sail && !jumped && passed > 0.0)
                m_propPhase = std::fmod(m_propPhase + float(passed) * m_throttle * 131.f, glm::two_pi<float>());
            driveBowrider();
        }
        float bowContact = 1.f;
        if (m_cruiser && m_boatSpeed > 1.f && settings.waterWakes && settings.water != Water::Off) {
            // At the raked stem, sample nearer the keel than the spray roots.
            // A rising bow can clear a trough while the propellers keep churning.
            const glm::vec3 stem(m_boat.transform * glm::vec4(0, -0.65f, -5.55f, 1));
            const float depth = m_desc.level + waterAt({stem.x, stem.z}) - stem.y;
            bowContact = glm::smoothstep(-0.02f, 0.56f, depth);
        }
        const glm::vec3 wakeAt(m_boat.position.x, m_desc.level, m_boat.position.y);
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
                if (dt > 0.f) shedSpray(j, heading, out, pose, force, hit, dt);
            }
            m_scene->setWakeWithLoads(m_cruiserWake, wakeAt, heading, m_boatSpeed, bowContact, loads);
            return;
        }
        m_scene->setWake(m_wake, wakeAt, heading, m_boatSpeed);
        // The spray leaves the bow's waterline, more of it the faster the boat goes, none below a walk.
        m_scene->setParticleTransform(m_spray, m_boat.transform * placed({0.0f, 0.08f, -2.2f}), jumped);
        m_scene->setParticlesEmitting(m_spray, m_boatSpeed > 2.2f);
    }

    // ---- the boat under way

    void setSail(bool on) {
        if (on == m_sail || !m_scene) return;
        if (!on && m_helm) releaseHelm();
        m_sail = on;
        if (on) {
            if (!m_world) {
                m_world = std::make_unique<PhysicsWorld>(m_jobs);
                // The pier, one block down into the bed: the boat does not pass through it.
                const JPH::BodyCreationSettings pier(
                    new JPH::BoxShape(JPH::Vec3(Pier::halfWidth + 0.25f, 4.0f, Pier::length * 0.5f + 0.12f)),
                    JPH::RVec3(kPierFoot.x, kPierFoot.y - 4.0f, kPierFoot.z - Pier::length * 0.5f - 0.12f),
                    JPH::Quat::sIdentity(), JPH::EMotionType::Static, PhysicsLayers::kStatic);
                m_world->bodies().CreateAndAddBody(pier, JPH::EActivation::DontActivate);
            }
            JPH::BodyCreationSettings hull(
                new JPH::BoxShape(JPH::Vec3(hullSpec().half.x, hullSpec().half.y, hullSpec().half.z)),
                JPH::RVec3(m_boat.position.x, m_desc.level + m_boat.height + kHullCentre, m_boat.position.y),
                JPH::Quat::sRotation(JPH::Vec3::sAxisY(), m_boat.yaw), JPH::EMotionType::Dynamic,
                PhysicsLayers::kMoving);
            hull.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            hull.mMassPropertiesOverride.mMass = hullSpec().mass;
            // The water's own drag is quadratic and leaves a slow bobbing for long: some damping calms it.
            hull.mLinearDamping = 0.12f;
            hull.mAngularDamping = 0.9f;
            hull.mAllowSleeping = false;
            m_hull = m_world->bodies().CreateAndAddBody(hull, JPH::EActivation::Activate);
            // The mass and the box's volume give the buoyancy; the cruiser supplies its own water plane.
            m_buoyancy.add(m_hull, {.linearDrag = 0.25f, .angularDrag = 0.3f, .footprint = hullSpec().footprint});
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
            m_boat.position = mooring();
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
            if (m_cruiser) {
                const auto bow = m_from.rotation * JPH::Vec3(0, 0, -1);
                const auto f = JPH::Vec3(bow.GetX(), 0, bow.GetZ()).NormalizedOr(JPH::Vec3(0, 0, -1));
                return cruiserWater(xz, {f.GetX(), f.GetZ()}, m_boatSpeed);
            }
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
        bodies.AddForce(
            m_hull, (ahead * (m_throttle * hullSpec().thrust) - starboard * (across * hullSpec().mass * 3.0f)) * grip);
        JPH::Vec3 spin = bodies.GetAngularVelocity(m_hull);
        if (m_cruiser) {
            // Dynamic lift grows with headway. Leave the hull ballistic when clear
            // of the surface. Damp heave and both rocking modes independently of yaw.
            const float mass = kCruiser.mass * grip;
            const float run = glm::clamp(along * std::max(0.f, along) / 100.f, 0.f, 1.f);
            const float lift = 4.38f * run;
            bodies.AddForce(m_hull, JPH::Vec3(0, mass * lift, 0), at + ahead * 1.36f);
            bodies.AddForce(m_hull, JPH::Vec3(0, -mass * 3.1f * v.GetY(), 0));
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
        }
        // The rudder turns the boat by the water that flows past it.
        const float turn = -m_rudder * along / hullSpec().turnRadius;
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
        case View::Eelgrass:
            camera.target = {18.f, strandHeight({18, -162}) + 0.44f, -162.f};
            camera.distance = 3.2f;
            camera.pitch = glm::radians(10.f);
            camera.yaw = glm::radians(160.f);
            settings.shadowDistance = 55.f;
            break;
        case View::Palms:
            camera.target = {-131, 3.f, -449};
            camera.distance = 171.f;
            camera.pitch = glm::radians(-0.7f);
            camera.yaw = glm::radians(-5.f);
            settings.shadowDistance = 250.f;
            break;
        case View::Yacht:
            camera.target = {84, 2.45f, -352};
            camera.distance = 40.f;
            camera.pitch = glm::radians(14.f);
            camera.yaw = glm::radians(-153.f);
            settings.shadowDistance = 70.f;
            break;
        case View::Quay:
            camera.target = {-20.f, 3.26f, -74.85f};
            camera.distance = 10.f;
            camera.pitch = glm::radians(0.3f);
            camera.yaw = glm::radians(-98.f);
            camera.fovY = glm::radians(42.f);
            settings.shadowDistance = 108;
            break;
        case View::Street:
            camera.target = {5, 3.13f, -29};
            camera.distance = 16;
            camera.pitch = glm::radians(1.f);
            camera.yaw = glm::radians(153.f);
            camera.fovY = glm::radians(39.f);
            settings.shadowDistance = 108;
            break;
        case View::Sound:
            camera.target = {405, 5.f, -255};
            camera.distance = 437;
            camera.pitch = glm::radians(1.f);
            camera.yaw = glm::radians(-95.f);
            settings.shadowDistance = 570;
            break;
        case View::Lighthouse:
            camera.target = {kHill.x, 18, kHill.y};
            camera.distance = 53;
            camera.pitch = glm::radians(8.f);
            camera.yaw = glm::radians(152.f);
            settings.shadowDistance = 92;
            break;
        case View::Cay:
            camera.target = {141, 0, -106};
            camera.distance = 12;
            camera.pitch = glm::radians(14.f);
            camera.yaw = glm::radians(115.f);
            settings.shadowDistance = 74;
            break;
        case View::Reef:
            camera.target = {-110, 0, 373};
            camera.distance = 207;
            camera.pitch = glm::radians(49.f);
            camera.yaw = glm::radians(-39.f);
            settings.shadowDistance = 290;
            break;
        case View::Keys:
            camera.target = {-48, 0, 515};
            camera.distance = 434;
            camera.pitch = glm::radians(18.f);
            camera.yaw = glm::radians(-31.f);
            settings.shadowDistance = 540;
            break;
        case View::Spit:
            camera.target = {133, 1.7f, -97};
            camera.distance = 107;
            camera.pitch = glm::radians(38.f);
            camera.yaw = glm::radians(146.f);
            settings.shadowDistance = 192;
            break;
        case View::Island:
            camera.target = {-32.f, 9.5f, -100.f};
            camera.distance = 76;
            camera.pitch = glm::radians(11.f);
            camera.yaw = glm::radians(-147.f);
            settings.shadowDistance = 250;
            break;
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
            camera.target = glm::vec3(kPierFoot.x + 3.0f, 0.4f, kPierFoot.z - Pier::length + 7.0f);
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
            camera.target = glm::vec3(kPierFoot.x + 3.0f, -1.0f, kPierFoot.z - Pier::length + 11.0f);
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
    std::array<assets::AssetRef<TextureAsset>, 3> m_poleMaps, m_plasterMaps, m_pavingMaps;
    struct TreeParts {
        InstanceId stem, leaves;
    };
    struct TreeDetail {
        TreeParts full, reduced;
        glm::vec3 crown;
        float scale;
        bool distant = false;
    };
    std::vector<TreeDetail> m_trees;
    // Use projected size with a dead band and staggered thresholds. A boat
    // rocking on the boundary should not change an entire row every frame.
    void updateTreeDetail() {
        const auto eye = camera.eye();
        const float range =
            78.f * std::sqrt(glm::clamp(settings.renderScale, 0.25f, 1.5f)) / std::tan(0.5f * camera.fovY);
        for (auto& tree : m_trees) {
            if (!tree.reduced.stem) continue;
            const auto offset = tree.crown - eye;
            const float limit = range * tree.scale * (tree.distant ? 0.88f : 1.f);
            const bool distant = glm::dot(offset, offset) > limit * limit;
            if (distant == tree.distant) continue;
            tree.distant = distant;
            for (auto id : {tree.full.stem, tree.full.leaves}) m_scene->setVisible(id, !distant);
            for (auto id : {tree.reduced.stem, tree.reduced.leaves}) m_scene->setVisible(id, distant);
        }
    }
    struct PalmWind {
        std::size_t tree;
        glm::vec3 at, tint;
        glm::vec4 sway;
        float windLimit = 32;
        bool first = true;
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
        const float trunk = -std::expm1(-1.25f * dt), leaf = -std::expm1(-6.7f * dt);
        for (auto& palm : m_palmWind) {
            const auto& tree = m_trees[palm.tree];
            const float speed = std::min(palm.windLimit, palmSpeed(palm, tree.distant));
            auto& sway = palm.sway;
            const bool snap = palm.first || speed == 0.f;
            sway.y = glm::mix(sway.y, speed, snap ? 1.f : trunk);
            sway.z = glm::mix(sway.z, speed, snap ? 1.f : leaf);
            palm.first = false;
            const auto parts = tree.distant ? tree.reduced : tree.full;
            auto filtered = sway;
            if (tree.distant) filtered.z *= 0.44f;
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
    std::vector<Floater> m_tenders;
    Floater m_boat{};
    std::vector<Floater> m_buoys;
    RenderStats m_stats{};
    glm::vec3 m_poolAnchor{};
    InstanceId m_poolRing, m_island;
    InstanceId m_lens, m_beam, m_house;
    std::vector<InstanceId> m_district;
    LightId m_beacon;
    glm::vec3 m_lightBase{}, m_houseBase{}, m_beaconAxis{};
    std::size_t m_sconceCount = 0;
    std::size_t m_jettyLights = 0;
    int m_mangroves = 0, m_runners = 0;
    int m_bankRocks = 0, m_specimens = 0, m_slopeBlades = 0;
    int m_blocks = 0, m_fanPalms = 0, m_turnarounds = 0;
    float m_streetRun = 0;
    int m_palms = 0, m_thickets = 0, m_homes = 0;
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
    WakeId m_cruiserWake;
    int m_minute = -1; // Manual angles outside the time slider.
    float m_elevation = 40.0f;
    float m_azimuth = 105.0f;
    bool m_clouds = true;
    bool m_night = false;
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
    std::vector<InstanceId> m_bed; // the island and its rocks
    bool m_shores = true;
    // The boat's wake and spray, and the boat under way (a body, an engine, a rudder).
    struct Pose {
        JPH::RVec3 position = JPH::RVec3::sZero();
        JPH::Quat rotation = JPH::Quat::sIdentity();
    };
    WakeId m_wake;
    ParticleSystemId m_spray;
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
