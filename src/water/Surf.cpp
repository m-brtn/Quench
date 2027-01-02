#include <quench/water/Surf.h>

#include <quench/core/Assert.h>
#include <quench/core/Profile.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace quench::water {

namespace {

constexpr float kGravity = 9.81f;
// The shores are kept in square tiles of this many places per side near the camera.
constexpr int kAcross = 16;
constexpr int kTiers = 3;
// From how far on (m) a tile is kept in places twice and four times as far apart, and how much farther a tile has to
// go before it changes over.
constexpr std::array<float, kTiers> kTierFrom{0.0f, 90.0f, 240.0f};
constexpr float kTierHold = 1.12f;
// The least time (s) between two looks at a tile's waves, by its tier.
constexpr std::array<float, kTiers> kTierStep{0.0f, 0.045f, 0.09f};
// Questions about the ground in one update, once the first one has seen all of it.
constexpr int kGroundPerUpdate = 700;
// How often (s) a place looks up what of the sea gets to it.
constexpr double kShareEvery = 0.7;
// A jump of the surface's time by more than this (s), or back, starts the waves anew.
constexpr double kJump = 0.6;
// Waves lower than this (m), and water thrown slower than this (m/s), only slop against the stone.
constexpr float kLeastWave = 0.35f;
constexpr float kLeastSpeed = 2.3f;
// How far from the camera every piece of shore throws up water of its own (m).
constexpr float kSpillsWithin = 220.0f;
constexpr float kFastest = 21.0f;
// How many times its own height, from the trough to the crest, a wave runs up over the water at rest: on rubble that
// lets water in, on bare steep rock, at a wall and on ground that hardly counts as steep. The 2 % run-up of EurOtop
// (2018, equations 6.1, 5.6 and 7.24) over the height that two waves in a hundred pass, 1.4 times the significant one.
// How fast a steep front throws its water, in units of sqrt(g H): before deep water and where the wave breaks on the
// stone.
constexpr float kRunsUp = 1.55f, kBursts = 2.35f;
constexpr float kUpRubble = 1.25f, kUpRock = 1.7f, kUpWall = 1.3f, kUpShelf = 0.5f;
// The surface of a sea of height H (m) rises no faster than about half of this times the root of H (m/s; the fastest in
// hours of wind seas and swells of 0.7 to 2.8 m). What does is no wave: another sea, or another level of the water.
constexpr float kRisesAtMost = 4.0f;

float smooth(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// What a place remembers from one look to the next.
struct Memory {
    BandShares left{};     // what the ground in front of the stone leaves of each cascade
    float gain = 1.0f;     // how much higher than the sea the water stands at the stone
    double shared = -1e9;  // when `left` was looked up
    bool seen = false;     // `height` is that of the last look
    float height = 0.0f;   // of the surface in front of the stone
    float low = 0.0f;      // the trough before the crest that comes
    float high = 0.0f;     // the crest since the last blow
    float steepest = 0.0f; // the fastest rise since `low` (m/s) ...
    float at = 0.0f;       // ... the height where it was ...
    float pushed = 0.0f;   // ... and how far the wave had moved the water toward the stone there
    bool struck = false;   // this crest has been counted
    float climb = 0.0f;    // m/s of the sheet of water that runs down the stone (below 0)
    float slopped = 0.0f;  // how high the water stood as it last slopped up between the stones (Surf::spills) ...
    float slops = 0.2f;    // ... and how much higher it has to come for the next time, in heights of the sea
};

struct Tile {
    glm::ivec2 key{0};
    int tier = -1;
    double looked = -1e9;
    std::uint32_t sea = 0; // Impl::seas at that look
    bool turning = false;  // the sea was another one at that look than at the one before
    std::vector<SurfPlace> places;
    std::vector<Memory> memories;
};

} // namespace

struct Surf::Impl {
    SurfDesc desc;
    std::vector<Tile> tiles; // those with places or whose ground is known, by their key
    std::vector<SurfPlace> places;
    std::vector<SurfBlow> blows;
    std::vector<SurfBlow> recent; // of the last moments: two blows side by side are one
    std::uint32_t serial = 0;
    std::vector<SurfBlow> spills;
    std::uint32_t spilled = 0; // their serials
    double time = 0.0;
    SeaState sea; // of the last update, and how many of its cascades
    int cascades = 0;
    std::uint32_t seas = 0; // counts the changes of it
    bool started = false;
    bool first = true;
    float tokens = 0.0f;

    float side() const { return desc.spacing * float(kAcross); }

    float depthAt(glm::vec2 p, int& asked) const {
        ++asked;
        return desc.depth ? desc.depth(p) : 1e3f;
    }

    // The point between a place in the water and one on land where the ground comes out of the water.
    glm::vec2 shore(glm::vec2 wet, glm::vec2 dry, int& asked) const {
        for (int i = 0; i < 6; ++i) {
            const glm::vec2 middle = 0.5f * (wet + dry);
            (depthAt(middle, asked) > 0.0f ? wet : dry) = middle;
        }
        return 0.5f * (wet + dry);
    }

    static float slopeWeight(const SurfDesc& d, float slope) { return smooth(d.steep.x, d.steep.y, slope); }

    // How high a wave climbs (SurfPlace::climbs). Loose stones swallow more of it than bare rock does, and send less
    // back.
    static float climbsOf(float steep, float upright, float reflects) {
        const float slope = glm::mix(kUpRubble, kUpRock, smooth(0.35f, 0.5f, reflects));
        return glm::mix(kUpShelf, glm::mix(slope, kUpWall, upright), steep);
    }

    void addGround(Tile& tile, glm::vec2 a, glm::vec2 b, float cell, int& asked) const {
        const float length = glm::distance(a, b);
        if (length < 0.12f * cell) return;
        const glm::vec2 along = (b - a) / length;
        glm::vec2 out{along.y, -along.x};
        glm::vec2 p = 0.5f * (a + b);
        const float probe = std::min(0.35f * cell, 1.5f);
        float ahead = depthAt(p + out * probe, asked), behind = depthAt(p - out * probe, asked);
        if (ahead < behind) {
            out = -out;
            std::swap(ahead, behind);
        }
        if (ahead > 0.0f && behind <= 0.0f) p = shore(p + out * probe, p - out * probe, asked);
        const float foot = depthAt(p + out * 2.5f, asked), before = depthAt(p + out * 5.0f, asked);
        const float slope = std::max(foot / 2.5f, before / 5.0f);
        const float steep = slopeWeight(desc, slope);
        if (steep <= 0.01f) return;
        const float far = depthAt(p + out * 9.0f, asked);
        // Land on both sides of the water in front: a gully. Water on both sides of the stone behind: a head.
        const float aside = 2.6f;
        const int walls = int(depthAt(p + out * 1.6f + along * aside, asked) < 0.0f) +
                          int(depthAt(p + out * 1.6f - along * aside, asked) < 0.0f);
        const int open = int(depthAt(p - out * 1.6f + along * aside, asked) > 0.0f) +
                         int(depthAt(p - out * 1.6f - along * aside, asked) > 0.0f);
        SurfPlace place;
        place.position = {p.x, desc.level, p.y};
        place.out = out;
        place.length = length;
        // The waves come over the ground some metres out; the last steps of a steep shore do not hold them up.
        place.depth = std::max(foot, 0.5f * (std::max(before, 0.0f) + std::max(far, 0.0f)));
        place.steep = steep;
        place.upright = smooth(0.8f, 2.4f, foot / 2.5f);
        place.hollow = 0.5f * float(walls - open);
        place.climbs = climbsOf(steep, place.upright, desc.reflects);
        tile.places.push_back(place);
    }

    // Whether another wall stands there. Long walls are laid of short pieces that meet or overlap: only the faces that
    // look at open water are struck.
    bool walled(glm::vec2 p, const ShelterBarrier& own) const {
        return std::ranges::any_of(desc.barriers, [&](const ShelterBarrier& b) {
            if (&b == &own || b.lets > 0.5f) return false;
            const glm::vec2 d = b.to - b.from;
            const float t = glm::clamp(glm::dot(p - b.from, d) / std::max(glm::dot(d, d), 1e-6f), 0.0f, 1.0f);
            return glm::distance(p, b.from + t * d) < 0.5f * b.width;
        });
    }

    void addFace(Tile& tile, const ShelterBarrier& wall, glm::vec2 a, glm::vec2 b, glm::vec2 out, float upright,
                 float cell, int& asked) const {
        // The part of the face in this tile.
        const glm::vec2 low = glm::vec2(tile.key) * side(), high = low + side(), d = b - a;
        float t0 = 0.0f, t1 = 1.0f;
        for (int k = 0; k < 2; ++k) {
            if (std::abs(d[k]) < 1e-6f) {
                if (a[k] < low[k] || a[k] >= high[k]) return;
                continue;
            }
            const float u = (low[k] - a[k]) / d[k], v = (high[k] - a[k]) / d[k];
            t0 = std::max(t0, std::min(u, v));
            t1 = std::min(t1, std::max(u, v));
        }
        const float length = glm::length(d) * (t1 - t0);
        if (t1 <= t0 || length < 0.3f) return;
        const int pieces = std::max(1, int(std::lround(length / cell)));
        for (int i = 0; i < pieces; ++i) {
            const glm::vec2 p = a + d * glm::mix(t0, t1, (float(i) + 0.5f) / float(pieces));
            const float foot = depthAt(p + out * 1.0f, asked);
            if (foot < 0.3f || depthAt(p - out * 0.5f, asked) < -0.3f) continue; // the ground stands there already
            if (walled(p + out * 1.5f, wall)) continue;
            SurfPlace place;
            place.position = {p.x, desc.level, p.y};
            place.out = out;
            place.length = length / float(pieces);
            place.depth = std::max(foot, depthAt(p + out * 5.0f, asked));
            place.steep = 1.0f;
            place.upright = upright;
            place.climbs = climbsOf(1.0f, upright, wall.reflects);
            tile.places.push_back(place);
        }
    }

    void build(Tile& tile, int tier, int& asked) const {
        QUENCH_PROFILE_ZONE("surf ground");
        std::vector<SurfPlace> before = std::move(tile.places);
        std::vector<Memory> knew = std::move(tile.memories);
        tile.places.clear();
        tile.memories.clear();
        tile.tier = tier;
        const int n = kAcross >> tier;
        const float cell = side() / float(n);
        const glm::vec2 corner = glm::vec2(tile.key) * side();
        if (desc.depth) {
            std::array<float, std::size_t((kAcross + 1) * (kAcross + 1))> depth{};
            const auto at = [&](int x, int z) -> float& { return depth[std::size_t(z * (n + 1) + x)]; };
            const auto place = [&](int x, int z) { return corner + glm::vec2(float(x), float(z)) * cell; };
            for (int z = 0; z <= n; ++z)
                for (int x = 0; x <= n; ++x) at(x, z) = depthAt(place(x, z), asked);
            for (int z = 0; z < n; ++z) {
                for (int x = 0; x < n; ++x) {
                    const std::array<glm::ivec2, 4> corners{{{x, z}, {x + 1, z}, {x + 1, z + 1}, {x, z + 1}}};
                    std::array<glm::vec2, 4> cuts;
                    int found = 0;
                    for (int k = 0; k < 4; ++k) {
                        const glm::ivec2 p = corners[std::size_t(k)], q = corners[std::size_t((k + 1) % 4)];
                        const bool wetP = at(p.x, p.y) > 0.0f, wetQ = at(q.x, q.y) > 0.0f;
                        if (wetP == wetQ) continue;
                        cuts[std::size_t(found++)] = wetP ? shore(place(p.x, p.y), place(q.x, q.y), asked)
                                                          : shore(place(q.x, q.y), place(p.x, p.y), asked);
                    }
                    if (found >= 2) addGround(tile, cuts[0], cuts[1], cell, asked);
                    if (found == 4) addGround(tile, cuts[2], cuts[3], cell, asked);
                }
            }
        }
        for (const ShelterBarrier& wall : desc.barriers) {
            if (wall.lets > 0.5f) continue;
            const glm::vec2 d = wall.to - wall.from;
            const float length = glm::length(d);
            const glm::vec2 along = length > 1e-3f ? d / length : glm::vec2(1.0f, 0.0f);
            const glm::vec2 across{-along.y, along.x};
            const float half = 0.5f * wall.width;
            const float upright = smooth(0.35f, 0.85f, wall.reflects);
            addFace(tile, wall, wall.from + across * half, wall.to + across * half, across, upright, cell, asked);
            addFace(tile, wall, wall.from - across * half, wall.to - across * half, -across, upright, cell, asked);
            addFace(tile, wall, wall.from - across * half, wall.from + across * half, -along, upright, cell, asked);
            addFace(tile, wall, wall.to - across * half, wall.to + across * half, along, upright, cell, asked);
        }
        // A shore that the camera comes closer to keeps its wet stone and its waves.
        tile.memories.resize(tile.places.size());
        for (std::size_t i = 0; i < tile.places.size() && !before.empty(); ++i) {
            std::size_t best = 0;
            float nearest = 1e9f;
            for (std::size_t k = 0; k < before.size(); ++k) {
                const float d = glm::distance(before[k].position, tile.places[i].position);
                if (d < nearest) {
                    nearest = d;
                    best = k;
                }
            }
            tile.memories[i] = knew[best];
            tile.memories[i].shared = -1e9;
            tile.memories[i].seen = false;
            tile.places[i].wave = before[best].wave;
            tile.places[i].runup = before[best].runup;
            tile.places[i].wet = before[best].wet;
            tile.places[i].white = before[best].white;
        }
    }

    float distanceTo(glm::ivec2 key, glm::vec3 camera) const {
        const glm::vec2 low = glm::vec2(key) * side(), eye{camera.x, camera.z};
        const glm::vec2 near = glm::clamp(eye, low, low + side());
        return glm::length(glm::vec3(near.x - eye.x, desc.level - camera.y, near.y - eye.y));
    }

    int tierAt(float distance, int now) const {
        int tier = 0;
        for (int k = 1; k < kTiers; ++k)
            if (distance > kTierFrom[std::size_t(k)] * (now >= 0 && now < k ? kTierHold : 1.0f)) tier = k;
        return tier;
    }

    // The tiles in reach, each in the places its distance asks for; new ground a little at a time.
    void follow(glm::vec3 camera) {
        if (!desc.depth && desc.barriers.empty()) return;
        struct Wanted {
            float distance;
            glm::ivec2 key;
            int tier;
        };
        std::vector<Wanted> wanted;
        std::erase_if(tiles, [&](const Tile& t) { return distanceTo(t.key, camera) > desc.reach * kTierHold; });
        const int radius = int(std::ceil(desc.reach / side()));
        const glm::ivec2 middle(glm::floor(glm::vec2(camera.x, camera.z) / side()));
        for (int z = -radius; z <= radius; ++z) {
            for (int x = -radius; x <= radius; ++x) {
                const glm::ivec2 key = middle + glm::ivec2(x, z);
                const float distance = distanceTo(key, camera);
                if (distance > desc.reach) continue;
                const auto it = std::ranges::find(tiles, key, &Tile::key);
                const int now = it == tiles.end() ? -1 : it->tier;
                const int tier = tierAt(distance, now);
                if (tier != now) wanted.push_back({distance, key, tier});
            }
        }
        std::ranges::sort(wanted, [](const Wanted& a, const Wanted& b) {
            return a.distance != b.distance ? a.distance < b.distance
                                            : std::pair(a.key.y, a.key.x) < std::pair(b.key.y, b.key.x);
        });
        int asked = 0;
        for (const Wanted& w : wanted) {
            if (!first && asked >= kGroundPerUpdate) break;
            auto it = std::ranges::find(tiles, w.key, &Tile::key);
            if (it == tiles.end()) {
                tiles.push_back({.key = w.key});
                it = tiles.end() - 1;
            }
            build(*it, w.tier, asked);
        }
        if (!wanted.empty())
            std::ranges::sort(tiles, [](const Tile& a, const Tile& b) {
                return std::pair(a.key.y, a.key.x) < std::pair(b.key.y, b.key.x);
            });
        first = false;
    }

    // One look at the surface in front of a place, `dt` s after the last one.
    void look(SurfPlace& place, Memory& m, const Waves& waves, const Surface& surface, float dt, double now,
              bool swapped, glm::vec3 camera, std::vector<SurfBlow>& found, std::vector<SurfBlow>& slopped) const {
        const glm::vec2 stone{place.position.x, place.position.z}, before = stone + place.out * 1.5f;
        const float sends = glm::mix(desc.reflects, 0.9f, place.upright);
        if (swapped || now - m.shared > kShareEvery || now < m.shared) {
            m.left = waves.shoals(place.depth);
            BandShares lee = surface.shelter().at(before);
            // What the stone sends back stands on what comes in. A shelter's field has some of it in front of its
            // walls.
            m.gain = (1.0f + sends) / std::clamp(lee[0], 1.0f, 1.0f + sends);
            const float lets = desc.lets ? std::clamp(desc.lets(stone, place.out), 0.0f, 1.0f) : 1.0f;
            for (float& left : m.left) left *= lets;
            for (std::size_t k = 0; k < lee.size(); ++k) lee[k] *= m.left[k];
            place.wave = waves.cascades() > 0 ? waves.heightFrom(0, lee) : 0.0f;
            // Not all places at once.
            m.shared = now - kShareEvery * 0.4 * double(std::uint32_t(stone.x * 7.0f + stone.y * 13.0f) % 16u) / 16.0;
        }
        const glm::vec3 moved = surface.displacement(before, m.left);
        const float height = moved.y;
        const float gain = m.gain;
        if (!m.seen || dt <= 0.0f) {
            if (!m.seen) {
                m.low = m.high = m.height = m.slopped = height;
                m.steepest = 0.0f;
                m.struck = true; // whatever comes up now has begun before anyone looked
                place.runup = std::max(place.runup, height * gain);
                m.climb = 0.0f;
                m.seen = true;
            }
            return;
        }
        const float scale = std::max(place.wave, 0.05f);
        const float jump = height - m.height, rise = jump / dt;
        m.height = height;
        if (swapped || std::abs(rise) > kRisesAtMost * std::sqrt(scale)) {
            if (std::abs(jump) < 0.25f * scale) {
                // A sea that changes little by little: the wave that comes goes on from the new height.
                m.low += jump;
                m.high += jump;
                m.at += jump;
                m.slopped += jump;
            } else {
                m.low = m.high = m.slopped = height;
                m.steepest = 0.0f;
                m.struck = true;
            }
            return;
        }

        // While the water comes up it slops between the stones all along the shore, again and again and not only where
        // a crest strikes: low, by how fast it rises.
        m.slopped = std::min(m.slopped, height);
        if (place.wave > kLeastWave && rise > 0.22f * std::sqrt(scale) && height - m.slopped > m.slops * scale &&
            glm::distance(glm::vec3(stone.x, desc.level, stone.y), camera) < kSpillsWithin) {
            std::uint32_t n = std::uint32_t(std::int32_t(stone.x * 16.0f)) * 73856093u ^
                              std::uint32_t(std::int32_t(stone.y * 16.0f)) * 19349663u ^
                              std::uint32_t(std::int64_t(now * 240.0)) * 83492791u;
            const auto chance = [&] {
                n = (n ^ (n >> 15u)) * 2246822519u + 3266489917u;
                return float((n ^ (n >> 13u)) >> 8u) * (1.0f / 16777216.0f);
            };
            SurfBlow slop;
            slop.time = now;
            const glm::vec2 along(-place.out.y, place.out.x);
            const glm::vec2 at =
                stone + place.out * (0.9f * (1.0f - place.upright)) + along * (place.length * (chance() - 0.5f));
            slop.position = {at.x, desc.level + height * m.gain, at.y};
            slop.out = place.out;
            const float lean = glm::mix(0.47f, 0.06f, place.upright);
            slop.way = glm::normalize(glm::vec3(-place.out.x * lean, 1.0f, -place.out.y * lean));
            slop.halfLength = place.length * glm::mix(0.45f, 1.1f, chance());
            const float hard = chance();
            slop.speed = std::min(0.9f * rise + glm::mix(0.42f, 1.05f, hard * hard) * std::sqrt(kGravity * scale),
                                  0.6f * kFastest);
            slop.volume = 0.02f * slop.speed * slop.speed * slop.halfLength * 0.2f;
            slop.wave = height - m.slopped;
            slop.upright = place.upright;
            slop.distance = glm::distance(slop.position, camera);
            if (slop.speed > 0.7f * kLeastSpeed) slopped.push_back(slop);
            m.slopped = height;
            m.slops = glm::mix(0.10f, 0.30f, chance());
        }

        // The crest that comes: from the last trough up to where it rises fastest.
        if (m.struck) {
            m.high = std::max(m.high, height);
            if (height < m.high - std::max(0.22f * scale, 0.05f)) {
                m.struck = false;
                m.low = height;
                m.steepest = 0.0f;
            }
        } else {
            if (height <= m.low) {
                m.low = height;
                m.steepest = 0.0f;
            }
            if (rise > m.steepest) {
                m.steepest = rise;
                m.at = height;
                m.pushed = -glm::dot(place.out, glm::vec2(moved.x, moved.z));
            }
            // Its front is at the stone as its rise slows down.
            if (m.steepest > 0.0f && rise < 0.86f * m.steepest && height - m.low > 0.3f * scale) {
                m.struck = true;
                m.high = height;
                const float wave = std::max(2.0f * (m.at - m.low), height - m.low);
                // Ahead of a crest the water has been drawn toward it: away from the stone it is running at.
                const float chop = std::max(waves.sea().choppiness, 0.3f);
                const float head = std::clamp(-m.pushed / (0.5f * wave * chop), -1.0f, 1.0f);
                const float toward = smooth(0.02f, 0.62f, head);
                const float pace = std::sqrt(kGravity * wave);
                // A long low swell lifts the water, a steep front breaks on the stone. Before deep water even that only
                // runs up it: a wave bursts where the water at the foot is no deeper than some two of its heights.
                // The factors are fitted to the heights of spray in the field (docs/water.md, "Surf on rocks and
                // walls"). Waves of a hand or two slop up and down at it, however steep they are.
                const float bursts = smooth(0.18f, 0.48f, wave / std::max(place.depth, 0.3f));
                const float front = smooth(0.11f, 0.33f, m.steepest / std::max(pace, 1e-3f)) *
                                    glm::mix(0.3f, 1.0f, smooth(kLeastWave, 0.9f, wave));
                const float speed = std::min(pace * glm::mix(0.8f, glm::mix(kRunsUp, kBursts, bursts), front) *
                                                 (0.25f + 0.75f * toward) * glm::mix(0.95f, 1.05f, place.upright) *
                                                 (1.0f + 0.15f * place.hollow) * glm::mix(0.6f, 1.0f, place.steep),
                                             kFastest);
                if (wave > kLeastWave && toward > 0.05f && speed > kLeastSpeed) {
                    SurfBlow blow;
                    blow.time = now;
                    // Over loose stones it starts at the outer ones.
                    const glm::vec2 at = stone + place.out * (0.9f * (1.0f - place.upright));
                    blow.position = {at.x, desc.level + height * gain, at.y};
                    blow.out = place.out;
                    // Up a wall, over a slope: the sheet keeps the wave's own way where the stone lets it.
                    const float lean = glm::mix(0.47f, 0.06f, place.upright);
                    blow.way = glm::normalize(glm::vec3(-place.out.x * lean, 1.0f, -place.out.y * lean));
                    blow.halfLength = std::clamp(0.5f * place.length + 0.55f * wave, 0.8f, 9.0f);
                    blow.speed = speed;
                    blow.volume = 0.3f * wave * wave * (0.35f + 0.65f * toward) * (0.55f + 0.45f * front) *
                                  place.steep * 2.0f * blow.halfLength;
                    blow.wave = wave;
                    blow.upright = place.upright;
                    blow.distance = glm::distance(blow.position, camera);
                    found.push_back(blow);
                }
            }
        }

        // The water on the stone: the wave carries it up as far as its height since the trough sends it, and it drains
        // more slowly than the wave falls. A field that holds what the walls send back has raised the surface by it:
        // the wave that comes is lower than that.
        const float stands = height * (height > 0.0f ? gain : 1.0f + 0.4f * sends);
        const float comes = gain / (1.0f + sends);
        const float sent = comes * (height + std::max(height - m.low, 0.0f) * (place.climbs - 0.5f));
        const float drains = 1.1f + 0.45f * std::sqrt(scale);
        m.climb = std::max(m.climb - 5.2f * dt, -drains);
        place.runup += m.climb * dt;
        const float lifted = std::max(stands, rise > 0.0f ? sent : stands);
        if (place.runup <= lifted) {
            // Its front is no faster than a fall from where it ends.
            const float front = 1.5f * std::sqrt(kGravity * std::max(lifted, 0.1f));
            place.runup = std::max(stands, std::min(lifted, std::max(place.runup, stands) + front * dt));
            m.climb = 0.0f;
        }
        // Stone dries over some minutes, the last of it slowly.
        place.wet = std::max(place.wet * std::exp(-dt / 150.0f) - 0.002f * dt, std::max(place.runup, 0.0f) + 0.04f);
        const float churned =
            place.steep * smooth(0.12f, 1.7f, place.wave) * (0.3f + 0.7f * smooth(-0.1f, 0.35f, height / scale));
        place.white = std::max(place.white * std::exp(-dt / 5.0f), churned);
    }

    void update(const Waves& waves, const Surface& surface, glm::vec3 camera) {
        QUENCH_PROFILE_ZONE("surf");
        blows.clear();
        spills.clear();
        const double now = surface.time();
        const double passed = now - time;
        const bool jumped = !started || passed < 0.0 || passed > kJump;
        if (waves.sea() != sea || waves.cascades() != cascades) ++seas;
        sea = waves.sea();
        cascades = waves.cascades();
        time = now;
        started = true;
        follow(camera);
        std::vector<SurfBlow> found, slopped;
        for (Tile& tile : tiles) {
            if (tile.places.empty()) continue;
            const double since = now - tile.looked;
            if (jumped || since < 0.0 || since > kJump) {
                for (Memory& m : tile.memories) m.seen = false;
            } else if (since <= 0.0 || since < double(kTierStep[std::size_t(tile.tier)])) {
                if (std::ranges::all_of(tile.memories, &Memory::seen)) continue;
            }
            tile.looked = now;
            // One that is another at every look turns little by little: its crests are judged by how fast they rise
            // alone.
            const bool other = std::exchange(tile.sea, seas) != seas;
            const bool swapped = other && !tile.turning;
            tile.turning = other;
            for (std::size_t i = 0; i < tile.places.size(); ++i)
                look(tile.places[i], tile.memories[i], waves, surface, float(since), now, swapped, camera, found,
                     slopped);
        }
        if (jumped) {
            recent.clear();
            tokens = desc.blowsPerSecond;
        } else {
            tokens = std::min(tokens + float(passed) * desc.blowsPerSecond, desc.blowsPerSecond);
        }
        // The hard and the near ones first; what strikes close beside another at the same moment belongs to it.
        const auto weight = [](const SurfBlow& b) {
            return b.speed * b.speed * std::sqrt(b.volume) / (20.0f + b.distance);
        };
        std::ranges::stable_sort(found, [&](const SurfBlow& a, const SurfBlow& b) { return weight(a) > weight(b); });
        std::erase_if(recent, [&](const SurfBlow& b) { return now - b.time > 0.45; });
        // What the other pieces of shore under the same crest throw up, each its own height and a little later or
        // sooner.
        const auto spill = [&](const SurfBlow& blow) {
            if (blow.distance > kSpillsWithin) return;
            SurfBlow& s = spills.emplace_back(blow);
            s.serial = ++spilled;
            const float own = float((s.serial * 2654435761u) >> 8u) * (1.0f / 16777216.0f);
            s.speed = std::max(blow.speed * glm::mix(0.42f, 0.80f, own * own), kLeastSpeed);
            s.volume = blow.volume * (s.speed * s.speed) / (blow.speed * blow.speed);
        };
        for (const SurfBlow& slop : slopped) {
            spills.push_back(slop);
            spills.back().serial = ++spilled;
        }
        for (const SurfBlow& blow : found) {
            const auto beside = std::ranges::find_if(recent, [&](const SurfBlow& b) {
                const glm::vec3 d = b.position - blow.position;
                return glm::length(glm::vec2(d.x, d.z)) < 0.42f * (b.halfLength + blow.halfLength) &&
                       glm::dot(b.out, blow.out) > 0.0f;
            });
            if (beside != recent.end()) {
                // One that is thrown up this very moment takes its water along.
                const auto same = std::ranges::find(blows, beside->serial, &SurfBlow::serial);
                if (same != blows.end())
                    same->volume = std::min(same->volume + 0.5f * blow.volume, 2.0f * beside->volume);
                spill(blow);
                continue;
            }
            if (tokens < 1.0f) {
                spill(blow);
                continue;
            }
            tokens -= 1.0f;
            blows.push_back(blow);
            blows.back().serial = ++serial;
            recent.push_back(blows.back());
        }
        places.clear();
        for (const Tile& tile : tiles) places.insert(places.end(), tile.places.begin(), tile.places.end());
    }

    template <class Value>
    float highest(glm::vec2 xz, float within, Value value) const {
        float best = 0.0f;
        const glm::ivec2 from(glm::floor((xz - within) / side())), to(glm::floor((xz + within) / side()));
        for (const Tile& tile : tiles) {
            if (tile.key.x < from.x || tile.key.x > to.x || tile.key.y < from.y || tile.key.y > to.y) continue;
            for (const SurfPlace& p : tile.places) {
                const float d = glm::distance(glm::vec2(p.position.x, p.position.z), xz) - 0.5f * p.length;
                best = std::max(best, value(p) * (1.0f - smooth(0.6f * within, within, d)));
            }
        }
        return best;
    }
};

SurfDesc SurfDesc::of(const ShelterDesc& coast) {
    SurfDesc desc;
    desc.barriers = coast.barriers;
    if (coast.squares.empty()) return desc;
    const auto squares = std::make_shared<const std::vector<ShelterSquare>>(coast.squares);
    const int n = coast.resolution;
    desc.depth = [squares, n](glm::vec2 p) {
        for (auto it = squares->rbegin(); it != squares->rend(); ++it) {
            const glm::vec2 at = (p - it->centre + 0.5f * it->side) * (float(n) / it->side) - 0.5f;
            if (it->depth.size() != std::size_t(n) * std::size_t(n) || at.x < 0.0f || at.y < 0.0f ||
                at.x > float(n - 1) || at.y > float(n - 1))
                continue;
            const int x = std::min(int(at.x), n - 2), z = std::min(int(at.y), n - 2);
            const float fx = at.x - float(x), fz = at.y - float(z);
            const auto d = [&](int i, int k) { return it->depth[std::size_t(k) * std::size_t(n) + std::size_t(i)]; };
            return glm::mix(glm::mix(d(x, z), d(x + 1, z), fx), glm::mix(d(x, z + 1), d(x + 1, z + 1), fx), fz);
        }
        return 1e3f;
    };
    return desc;
}

Surf::Surf() : m_impl(std::make_unique<Impl>()) {}
Surf::Surf(SurfDesc desc) : Surf() { setDesc(std::move(desc)); }
Surf::~Surf() = default;
Surf::Surf(Surf&&) noexcept = default;
Surf& Surf::operator=(Surf&&) noexcept = default;

void Surf::setDesc(SurfDesc desc) {
    QUENCH_ASSERT(desc.spacing > 0.0f && desc.reach > 0.0f && desc.steep.y > desc.steep.x,
                  "a surf's spacing, reach and slopes");
    m_impl->desc = std::move(desc);
    m_impl->tiles.clear();
    m_impl->places.clear();
    m_impl->blows.clear();
    m_impl->spills.clear();
    m_impl->recent.clear();
    m_impl->first = true;
    m_impl->started = false;
}

const SurfDesc& Surf::desc() const { return m_impl->desc; }

void Surf::update(const Waves& waves, const Surface& surface, glm::vec3 camera) {
    m_impl->update(waves, surface, camera);
}

std::span<const SurfPlace> Surf::places() const { return m_impl->places; }
std::span<const SurfBlow> Surf::blows() const { return m_impl->blows; }
std::span<const SurfBlow> Surf::spills() const { return m_impl->spills; }
std::uint32_t Surf::count() const { return m_impl->serial; }
double Surf::time() const { return m_impl->time; }

float Surf::wetAt(glm::vec2 xz, float within) const {
    return m_impl->highest(xz, within, [](const SurfPlace& p) { return p.wet; });
}

float Surf::runupAt(glm::vec2 xz, float within) const {
    return m_impl->highest(xz, within, [](const SurfPlace& p) { return std::max(p.runup, 0.0f); });
}

} // namespace quench::water
