#pragma once

// The sea against steep shores (docs/water.md, "Surf on rocks and walls"): where it meets rock, a mound of rubble or a
// quay around the camera, how high the water climbs the stone there and how far up the stone is wet, and the crests
// that strike it: when, where, how hard and which way. For the spray they throw (render::Scene::burstWater), their
// sound and whatever else a game hangs on them.
//
// Nothing here runs on a timer. Every frame the places read the game's own water::Surface in front of them: a crest
// strikes where the surface rises fast, comes toward the stone and stands high, and a surface that stands still, or a
// sea that does not get there (the shelter's field), gives nothing.
//
// Headless and deterministic: the same ground, sea and steps of time give the same blows.

#include <quench/water/Shelter.h>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace quench::water {

struct SurfDesc {
    // The water's depth (m, negative: land) at a world xz. Asked while the camera comes over new ground, on the thread
    // that calls update(): a few hundred times a frame.
    std::function<float(glm::vec2)> depth;
    // Breakwaters, moles and quays that the depths do not show: the shelter's own list. What lets more than half of
    // the waves through (a pier on piles) has no face to strike.
    std::vector<ShelterBarrier> barriers;
    float level = 0.0f; // the height of the water at rest (world y, m)

    // How far from the camera the shores are followed (m), and how far apart their places are near it. Beyond 90 m
    // they are twice as far apart, beyond 240 m four times.
    float reach = 640.0f;
    float spacing = 3.0f;
    // The tangent of the shore's slope from which it starts to count as steep, and from which it is. Flatter shores
    // are beaches: the washes' (docs/water.md, "Shores").
    glm::vec2 steep{0.2f, 0.5f};
    // The share of the waves' height that steep ground of `depth` sends back (ShelterBarrier::reflects for the walls).
    float reflects = 0.5f;
    // At most this many blows a second, the near and the hard ones first.
    float blowsPerSecond = 14.0f;
    // What of the waves' height gets to a place besides what the shelter's field knows (0..1): less where a ship lies
    // before the wall, none under a deck on piles. Asked for the stone's world xz and its way to the sea about every
    // 0.7 s on the thread that calls update(). Empty: all of it.
    std::function<float(glm::vec2 stone, glm::vec2 out)> lets;

    // The depths and the barriers that a shelter was made from, so that a game describes its coast once. Where its
    // squares lie in one another the finest counts; outside all of them the water is deep.
    static SurfDesc of(const ShelterDesc& coast);
};

// A piece of a steep shore, a few metres long.
struct SurfPlace {
    glm::vec3 position{0.0f};  // on the waterline at rest, in the middle of the piece
    glm::vec2 out{1.0f, 0.0f}; // unit, world xz: from the stone to the sea
    float length = 0.0f;       // m along the shore
    float depth = 0.0f;        // m of water at its foot
    float steep = 0.0f;        // 0..1 over SurfDesc::steep
    float upright = 0.0f;      // 0 a slope of rubble or ledges .. 1 a wall
    float hollow = 0.0f;       // -1 a head that stands out .. 1 a gully that gathers the water
    float climbs = 1.3f;       // how many times its own height (trough to crest) a wave runs up the stone
    float wave = 0.0f;         // m, the significant height of the sea that gets here
    float runup = 0.0f;        // m over the water at rest: how high the water stands on the stone now
    float wet = 0.0f;          // m over the water at rest: up to where the stone is wet
    float white = 0.0f;        // 0..1: how much white water lies in front of it
};

// A crest that strikes a steep shore.
struct SurfBlow {
    std::uint32_t serial = 0;        // counts up from 1
    double time = 0.0;               // of the surface (Surface::time) when it struck
    glm::vec3 position{0.0f};        // where it met the stone: the middle of the struck line, on the water
    glm::vec2 out{1.0f, 0.0f};       // unit, world xz: from the stone to the sea
    glm::vec3 way{0.0f, 1.0f, 0.0f}; // unit: where the middle of the water is thrown
    float halfLength = 0.0f;         // m of the struck line, to each side of `position`
    float speed = 0.0f;              // m/s of the fastest water: it rises speed² / 2 g
    float volume = 0.0f;             // m³ thrown
    float wave = 0.0f;               // m, the height of the wave that struck
    float upright = 0.0f;            // the stone's (SurfPlace::upright)
    float distance = 0.0f;           // m from the camera
};

// Follows the shores around the camera. One per sea, called from one thread.
class Surf {
public:
    Surf();
    explicit Surf(SurfDesc desc);
    ~Surf();
    Surf(Surf&&) noexcept;
    Surf& operator=(Surf&&) noexcept;

    // Another coast, or the same with something built in it: every place is looked up again.
    void setDesc(SurfDesc desc);
    const SurfDesc& desc() const;

    // Every frame, after Surface::evaluate and setShelter: `waves` are those that the surface was evaluated with. Time
    // goes by the surface's own (Surface::time): it may stand still, and after a jump the shores start anew.
    void update(const Waves& waves, const Surface& surface, glm::vec3 camera);

    // The pieces of steep shore in reach, as the last update left them.
    std::span<const SurfPlace> places() const;
    // The crests that struck in the last update.
    std::span<const SurfBlow> blows() const;
    // The small water of the last update, within 220 m: what slops up between the stones all along a shore as long as
    // the sea rises against it, and the crests that struck close beside a blow or over the budget. With these the water
    // flies along the whole stone and not in single heaps. They are for the picture: a sound for each of them makes all
    // waves alike. Their serials count on their own.
    std::span<const SurfBlow> spills() const;
    // How many struck since the start.
    std::uint32_t count() const;
    // Surface::time of the last update.
    double time() const;

    // How high the stone is wet, and how high the water stands on it now, at a world xz (m over the water at rest),
    // from the pieces of steep shore within `within` m of it. 0 where there is none.
    float wetAt(glm::vec2 xz, float within = 4.0f) const;
    float runupAt(glm::vec2 xz, float within = 4.0f) const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace quench::water
