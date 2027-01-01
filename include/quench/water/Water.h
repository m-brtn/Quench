#pragma once

// The water of a world (docs/water.md): a sea whose waves follow the wind. Headless: the renderer draws it
// (render::Scene::setWater), a game asks it where the surface is (Surface: height, normal, the water's motion) for
// buoyancy and its own rules.
//
// The waves are a pure function of the sea state and the time: the same SeaState gives the same waves in every run
// and on every platform, on the CPU here and on the GPU in the renderer (the modes' motion is shared with the
// shaders, shaders/quench/WaterField.h). They are a sum of plane waves from a wind sea's spectrum (JONSWAP with the
// TMA correction for the water's depth and a directional spreading, after Horvath, "Empirical directional wave
// spectra for computer graphics", 2015) and, when asked for, a swell from elsewhere, sampled in cascades: square
// patches that repeat over the plane, each about five times smaller than the one before and holding the waves of its
// own band of lengths. Not thread-safe: one thread changes an object; const queries may run on several threads at once
// while nothing changes it.

#include <quench/WaterField.h>
#include <quench/WaterOptics.h>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace quench::water {

inline constexpr int kMaxCascades = QUENCH_WATER_MAX_CASCADES;
// The clock of the waves wraps after this many seconds (and the waves repeat).
inline constexpr float kPeriod = QUENCH_WATER_PERIOD;
// A cascade's patch is this many times shorter than the one before; a cascade holds the waves of which at least
// kWavesAcross fit into its patch and fewer than that into the next one (the first also the longer ones).
inline constexpr float kCascadeRatio = 4.87f;
inline constexpr float kWavesAcross = 6.0f;
// A number per cascade, the longest waves' first: what a shore's bed leaves of each one's waves (Waves::shoals), or
// what the wind's run over a basin leaves of them (Basin::shares).
using BandShares = std::array<float, kMaxCascades>;
// Steps of a basin's table of what the wind's run over it leaves of each cascade's waves (Basin::fetchShares).
inline constexpr int kFetchSteps = QUENCH_WATER_FETCH_STEPS;

// What the wind has made of the sea.
struct SeaState {
    float windSpeed = 8.0f;              // m/s, 10 m above the water; 0: no wind sea
    glm::vec2 windDirection{1.0f, 0.0f}; // world xz, the way the air (and the waves) move; normalized where used
    // How far the wind has blown over open water (m): a short fetch gives short, steep waves, a long one a developed
    // sea (the waves stop growing where the sea is fully developed for the wind's speed).
    float fetch = 150000.0f;
    // The water's depth for the waves (m): shallow water slows long waves and takes them out of the spectrum. One
    // number for the whole sea; the bottom's shape does not change the waves.
    float depth = 400.0f;
    // 0..1: how long the crests are. 0: a wind sea's short crests in many directions around the wind's; toward 1 the
    // waves line up with the wind, as far from where they were made.
    float alignment = 0.25f;
    // A swell from a storm elsewhere, on top of the wind sea: long, even waves of this significant height (m; 0:
    // none) and period (s) that move along swellDirection.
    float swellHeight = 0.0f;
    float swellPeriod = 11.0f;
    glm::vec2 swellDirection{1.0f, 0.0f};
    // The horizontal motion of the water toward the crests, which makes them sharp: 0 none (smooth swells), 1 as the
    // waves' theory has it; above about 1.2 steep waves fold over themselves.
    float choppiness = 1.0f;
    float amplitude = 1.0f; // scales every wave's height (1: as the spectrum has it)
    std::uint32_t seed = 1; // the waves' phases
    bool operator==(const SeaState&) const = default;
};

// How finely the waves are sampled.
struct WaveSettings {
    int cascades = kMaxCascades; // 1..kMaxCascades; fewer leave out the shortest waves
    // Modes per side of a cascade: a power of two, 32..512. 64 holds every cascade's band but the last one's, whose
    // shortest waves are two of its texels long.
    int resolution = 128;
    // The first cascade's patch (m); 0: ten of the wind sea's dominant waves or four of the swell's, whichever is
    // longer, between 250 m and 6 km.
    float patchLength = 0.0f;
    bool operator==(const WaveSettings&) const = default;
};

struct WaterPatch {
    glm::vec2 centre{};     // world xz (m)
    glm::vec2 radii{};      // along x and z (m), inactive if either is nonpositive
    glm::vec3 absorption{}; // extra absorption and backscatter at the centre (1/m); below 0: clearer than around it
    glm::vec3 scattering{};
    bool operator==(const WaterPatch&) const = default;
};

// How the water looks: what it does to the light that enters it. The defaults are clear sea water.
struct WaterLook {
    // What a metre of water takes from light passing through it, per colour (1/m): red goes within a few metres,
    // blue last, which makes shallows over sand turquoise and the deep blue.
    glm::vec3 absorption{0.42f, 0.063f, 0.019f};
    // What a metre of water scatters back (1/m): its own colour where no bottom shows. More of it (silt, plankton)
    // makes the water milky and brighter; green and brown waters scatter more green and red.
    glm::vec3 scattering{0.0018f, 0.0052f, 0.0074f};
    float foam = 1.0f;      // how much foam the breaking crests leave (0: none)
    float foamDecay = 0.5f; // 1/s: how fast it fades
    glm::vec3 foamColor{0.92f, 0.95f, 0.96f};
    float whitecaps = 1.0f; // scales crest foam independently of wakes and surf
    // On a sea without end: fields of wind and lulls between them, seen from the air as darker and paler patches
    // where single waves are smaller than a pixel (0: none, 1: strong). They roughen and calm the short waves of the
    // picture alone. `windPatchSize`: how wide the patches are across the wind (m); they are longer along it.
    float windPatches = 0.0f;
    float windPatchSize = 160.0f;
    // Broad, overlapping plumes. Added after the base look, independent of waves, foam and currents.
    std::array<WaterPatch, QUENCH_WATER_PATCHES> patches{};
    // Waves stir the bed of a shallow, so water is as a rule murkiest there and clears offshore: how much of the
    // absorption and the scattering is left where the bed (InstanceDesc::waterBed) lies deeper than `clearDepths.y`.
    // Up to `clearDepths.x` metres the water is as above. 1 (the default): the same over every depth.
    glm::vec3 deepAbsorption{1.0f};
    glm::vec3 deepScattering{1.0f};
    glm::vec2 clearDepths{6.0f, 30.0f};
    bool clears() const { return deepAbsorption != glm::vec3(1.0f) || deepScattering != glm::vec3(1.0f); }
    shader::QuenchWaterMap opticalMap() const;
    // The water at a place over a bed `depth` metres down.
    shader::QuenchWaterOptics at(glm::vec2 xz, float depth = 0.0f) const {
        return shader::quenchWaterAt(opticalMap(), xz.x, xz.y, depth);
    }
    bool operator==(const WaterLook&) const = default;
};

// A sealed interior in the rendered surface only. Rigid frame at its centre, +X across,
// +Y up, +Z aft. Half widths in metres at the bow, quarter, middle, three quarters and
// stern. Keep the edges inside the hull skin. Zero dimensions disable the cutout.
// The sides stand upright by default. For the vee of a hull, let them draw in over the lowest `veeHeight` metres,
// straight from `halfWidths` to `keelWidths` at the bottom.
struct DryHull {
    glm::mat4 transform{1.f};
    float halfLength = 0.f, halfHeight = 0.f;
    std::array<float, 5> halfWidths{};
    std::array<float, 5> keelWidths{};
    float veeHeight = 0.f;
    // Optional raised decks, mirrored across X = 0. All coordinates are metres from the same centre as the hull.
    // Between bow and stern, from bottom to the hull's top, also cut from inner to outer on either side. The
    // inboard edge starts at inner and moves out by innerSlope metres per metre aft. Zero outer disables a shelf.
    struct Shelf {
        float inner = 0.f, outer = 0.f, bottom = 0.f, bow = 0.f, stern = 0.f, innerSlope = 0.f;
        bool operator==(const Shelf&) const = default;
    };
    std::array<Shelf, 4> shelves{};
    bool operator==(const DryHull&) const = default;
};

// Uniform horizontal flow, independent of wind and swell. The renderer transports the wake map.
// Particles and physics are opt-in at their point of use: add particleVelocity() to the initial
// velocity of waterborne particles and supply bodyVelocity() to the game's buoyancy callback.
struct WaterCurrent {
    glm::vec2 velocity{0.0f}; // world xz, m/s towards the destination
    float turbulence = 0.0f;  // 0..1, local eddies in wake foam and entrained air
    bool affectsWakes = true;
    bool affectsParticles = true;
    bool affectsBodies = false;

    glm::vec2 wakeVelocity() const { return affectsWakes ? velocity : glm::vec2(0); }
    glm::vec3 particleVelocity() const {
        return affectsParticles ? glm::vec3(velocity.x, 0, velocity.y) : glm::vec3(0);
    }
    glm::vec3 bodyVelocity() const { return affectsBodies ? glm::vec3(velocity.x, 0, velocity.y) : glm::vec3(0); }
    bool operator==(const WaterCurrent&) const = default;
};

// The water of a scene (render::Scene::setWater): a sea at a height, endless in x and z.
struct WaterDesc {
    float level = 0.0f; // the height of the water at rest (world y, m)
    SeaState sea{};
    WaterLook look{};
    // A water with an end (a pool, a pond, a lake): only inside this rectangle of world xz, around `centre`; a half
    // extent of 0 (the default): a sea without end. The rectangle is the water's basin (docs/water.md, "Basins"):
    // the wind raises its waves over it, none where the wind comes over its edge and more the farther it has blown
    // (the sea state's fetch is the longest it can be, the rectangle's own length along the wind the longest it is).
    // What the rectangle cuts off should lie in the ground or in the basin's walls, and a game asks contains() before
    // it floats something.
    glm::vec2 centre{0.0f};
    glm::vec2 halfExtent{0.0f};
    // What a basin's edges send back of the waves that run into them (0..1): about 0.9 for a pool's smooth upright
    // walls, a few tenths for a gutter that swallows them or a rough stone bank, 0 (the default) for banks and beaches,
    // where a bed map fades the waves instead (render::InstanceDesc::waterBed).
    float wallReflection = 0.0f;
    // How far from a basin's edge the water lies in the lee of what the wind crosses before it (m): the wind leaves
    // the bank, a pool's coping or a hedge and comes down to the water again some five to ten times their height over
    // it further on, and its run over the water starts there. 0 (the default): at the edge.
    float lee = 0.0f;
    // How unsteady the wind over a basin is: the root mean square of its gusts over its mean speed, about 0.1 over
    // open flat ground, 0.3 and more in a court among walls and trees. The gusts' pressure rocks the whole basin
    // (docs/water.md, "Basins": the slosh): waves of metres that run every way between the walls and are everywhere
    // on the water, whatever the fetch; and with a scene's weather its eddies cross the water as cat's paws, patches
    // of ripples with smooth lanes between them. 0 (the default): none.
    float gustiness = 0.0f;
    // What keeps a basin's water moving whatever the wind (docs/water.md, "Basins": the stir): a pool's pumps and
    // returns, the eddies of the air over its walls, the people in it. The significant height (m) of waves about
    // 0.3 m long that run every way: a few millimetres of them gather the sun into the net of light on a pool's floor
    // (its caustics), which the wind's chop of a calm day, a few millimetres long, does not. 0 (the default): none.
    float stir = 0.0f;
    // How much more of the wind's energy a basin's chop holds than the wind's one run over it gives a sea (the
    // fetch's law; docs/water.md, "Basins": the build-up): walls that send the waves back keep what the wind gave
    // them for it to drive again (about 1 / (1 - R^2) for walls that send back R of their height), and the gusts
    // that come down on the water of a court in a storm drive it harder than a steady wind. The chop is drawn as the
    // sea of a fetch that many times longer: higher by the root of it, its dominant waves longer by its power 2/3
    // (about twice as long at 3). 1 (the default): the fetch's law, a pool's ripple in ordinary weather.
    float buildUp = 1.0f;
    DryHull dryHull{}; // follows the visible pose, independent of waves and buoyancy
    WaterCurrent current{};
    bool bounded() const { return halfExtent.x > 0.0f && halfExtent.y > 0.0f; }
    bool contains(glm::vec2 xz) const {
        return !bounded() || (std::abs(xz.x - centre.x) <= halfExtent.x && std::abs(xz.y - centre.y) <= halfExtent.y);
    }
    bool operator==(const WaterDesc&) const = default;
};

// The basin of a water with an end (docs/water.md, "Basins"), as Waves makes it from a WaterDesc: what the wind's run
// over the rectangle leaves of each cascade's waves at a place, and what its walls send back. Water::Surface's queries
// and the renderer read the same numbers.
struct Basin {
    bool active = false; // false: a sea without end (every share 1, no walls)
    glm::vec2 centre{0.0f};
    glm::vec2 halfExtent{0.0f};
    glm::vec2 wind{1.0f, 0.0f}; // the sea state's wind direction, unit
    float lee = 0.0f;           // WaterDesc::lee (m)
    // The longest fetch over the basin that the waves were drawn for (m): the rectangle's length along the wind less
    // the lee, or the sea state's fetch, whichever is shorter.
    float longestFetch = 0.0f;
    // WaterDesc::buildUp: the wind's waves at a place are those of a sea whose fetch is the run to it times this.
    float buildUp = 1.0f;
    // Per step of the fetch (shader::quenchWaterFetchStep: from none to longestFetch), per cascade: what a fetch that
    // long leaves of the cascade's waves, as a share of their height (a young sea's short waves may stand higher
    // than an older one's).
    std::array<BandShares, kFetchSteps> fetchShares{};
    // Per wall (+x, -x, +z, -z: the one at centre plus or minus the half extent along x, then along z), per cascade:
    // how much of the cascade's waves the wall sends back, as a share of their height (WaterDesc::wallReflection
    // times the root of the share of their energy that runs toward that wall).
    std::array<BandShares, 4> walls{};
    // Per cascade: 1 / the distance (m) over which the waves a wall sent back fade, as a film on the water damps
    // them (shorter waves sooner).
    BandShares echo{};
    // Per cascade: how much of a gust its waves follow (0..1): the share of its height that the wind over the basin
    // raised (those waves are young and grow and fade with the wind within seconds; the slosh and a swell do not).
    BandShares gusts{};
    // The cat's paws (WaterDesc::gustiness; docs/water.md, "Basins"): the patches of ripples that a court's eddies
    // lay on the water as they come down on it, and the smooth lanes between them. `pawSize` is how wide they are
    // (m; 0: none), `pawStrength` how far they go from the mean (0..1), `paws` per cascade how much of one its waves
    // follow: the wind's own waves (gusts), by how far they grow while a paw passes (the ripples wholly, the chop's
    // dominant waves a little).
    // `pawTravel` is how fast they travel over the water, as a share of the wind's speed.
    float pawSize = 0.0f;
    float pawStrength = 0.0f;
    float pawTravel = 0.0f;
    BandShares paws{};
    // The slosh (WaterDesc::gustiness): its significant height and its dominant waves' length (m; 0: none).
    float sloshHeight = 0.0f;
    float sloshLength = 0.0f;
    // The stir (WaterDesc::stir): its significant height and its dominant waves' length (m; 0: none).
    float stirHeight = 0.0f;
    float stirLength = 0.0f;

    // The wind's run over the water to a world xz (m; 0 at the wall it comes over and in its lee).
    float fetch(glm::vec2 xz) const;
    // What a run that long leaves of each cascade's waves (every share 1 without a basin).
    BandShares sharesAt(float fetch) const;
    BandShares shares(glm::vec2 xz) const { return sharesAt(fetch(xz)); }
    // The waves the nearest walls send back to a world xz, each seen as the waves at a mirror image of the place:
    // across the nearer wall along x, along z, and from their corner. `flip` is the mirror's sign along x and z,
    // `weight` per cascade what reaches the place of what the wall sent back (0: nothing). Returns how many are in
    // `out` (0 without walls).
    struct Echo {
        glm::vec2 at{0.0f};
        glm::vec2 flip{1.0f};
        BandShares weight{};
    };
    int echoes(glm::vec2 xz, std::array<Echo, 3>& out) const;
};

// The waves of a sea state: the cascades and their spectra at time 0. Making one costs a few milliseconds (every
// mode of every band is drawn from the spectrum).
class Waves {
public:
    Waves() = default; // no cascades: a flat sea
    explicit Waves(const SeaState& sea, const WaveSettings& settings = {});
    // The waves of a water: a sea's as above; those of a water with an end in its basin (docs/water.md, "Basins"):
    // drawn for the longest fetch the rectangle has along the wind (no longer than the sea state's), with a first
    // patch twice its longer side unless the settings name one, the shares of every fetch over it and its walls.
    explicit Waves(const WaterDesc& water, const WaveSettings& settings = {});

    // The sea state the waves were drawn for: a basin's fetch is its longest (Basin::longestFetch) times its
    // build-up (Basin::buildUp).
    const SeaState& sea() const { return m_sea; }
    // The basin of a water with an end (inactive for a sea).
    const Basin& basin() const { return m_basin; }
    int cascades() const { return m_cascades; }
    // The cascades worth drawing, the longest waves' first: all of a sea's; of a basin's, not the last ones whose
    // waves add under half a percent to the variance of its slopes (a pool's shortest patch holds waves of a few
    // millimetres).
    int drawnCascades() const { return m_drawnCascades; }
    int resolution() const { return m_resolution; }
    // The side of a cascade's patch (m).
    float patchLength(int cascade) const { return m_lengths[std::size_t(cascade)]; }
    // A cascade's modes: resolution() * resolution() of them in the order of shaders/quench/WaterField.h.
    std::span<const shader::QuenchWaveMode> spectrum(int cascade) const;

    // The significant wave height (m): four times the standard deviation of the height, the mean height of the
    // highest third of the waves; what the modes drawn here add up to.
    float significantHeight() const { return m_significantHeight; }
    // The same of the spectrum itself, integrated over every length and direction: what significantHeight() nears as
    // the cascades cover more of it.
    float spectrumHeight() const { return m_spectrumHeight; }
    // The significant height (m) of the sea that a cascade's waves and every shorter wave make, sampled here or not
    // (the same whatever the settings); the first cascade's is spectrumHeight().
    float heightFrom(int cascade) const;
    // The same of a place where only these shares of the cascades' waves are left (ShelterField::at, shoals()).
    float heightFrom(int cascade, const BandShares& left) const;
    // The depth (m) from which a cascade's waves are whole over a bed: about 1.25 of heightFrom(). The bed takes the
    // long waves first (a wave is no higher than about 0.8 of the water's depth), and the short ones the wind
    // raises ride on what is left: the first cascade's waves are whole where the whole sea is, the last one's
    // nearly up to the waterline.
    float wholeDepth(int cascade) const { return shader::quenchWaterWholeDepth(heightFrom(cascade)); }
    // The share of a cascade's waves left over a bed `depth` m under the water's level (negative: land): 1 from
    // wholeDepth() on, 0 at the waterline. The renderer fades each cascade by it over what a scene names as the
    // water's bed (render::InstanceDesc::waterBed).
    float shoal(float depth, int cascade) const { return shader::quenchWaterShoal(depth, 1.0f / wholeDepth(cascade)); }
    // The same of the longest waves (the first cascade's), which a shore takes first.
    float shoal(float depth) const { return shoal(depth, 0); }
    // Of every cascade: what a game hands Surface's queries for the things it floats near a shore, so that they
    // ride the water the renderer draws there.
    BandShares shoals(float depth) const;
    // The wind sea's peak: the length (m) and the period (s) of its dominant waves; 0 without a wind sea.
    float peakLength() const { return m_peakLength; }
    float peakPeriod() const { return m_peakPeriod; }
    // The slopes a cascade's texture cannot show at a mip level (0: the full resolution; each next level halves the
    // side): the mean square slope (both axes summed) of the modes shorter than two of that level's texels. A
    // renderer turns it into the roughness of what it draws from that level.
    float unresolvedSlopes(int cascade, int mip) const;
    // The mean square slope of every mode of a cascade.
    float slopes(int cascade) const { return unresolvedSlopes(cascade, 31); }
    // The mean square slope of the spectrum's waves shorter than the last cascade's modes (never in any texture).
    float subgridSlopes() const { return m_subgridSlopes; }

private:
    void make(const SeaState& sea, const WaveSettings& settings, double firstPatch, float wallReflection,
              double sloshHeight = 0.0, double sloshLength = 0.0, double stirHeight = 0.0, double stirLength = 0.0);

    SeaState m_sea{};
    Basin m_basin{};
    int m_cascades = 0;
    int m_drawnCascades = 0;
    int m_resolution = 0;
    std::array<float, kMaxCascades> m_lengths{};
    std::array<std::vector<shader::QuenchWaveMode>, kMaxCascades> m_modes;
    // Per cascade and wave number n (the larger of a mode's two, 0..resolution / 2): the mean square slope of the
    // modes with that number or a larger one.
    std::array<std::vector<float>, kMaxCascades> m_slopesFrom;
    float m_significantHeight = 0.0f;
    float m_spectrumHeight = 0.0f;
    std::array<float, kMaxCascades> m_heightsFrom{};
    float m_peakLength = 0.0f;
    float m_peakPeriod = 0.0f;
    float m_subgridSlopes = 0.0f;
};

// What headlands, islands, breakwaters and quays leave of the sea around them (docs/water.md, "Shelter"): squares of
// world xz with the share of each cascade's waves that gets to every place, a wide one around a bay and finer ones in
// it over its harbours. water::Shelter (quench/water/Shelter.h) makes it; Surface::setShelter and
// render::Scene::setWaterShelter take it. The maps are shared and never change: a copy is cheap and may be read on any
// thread. Without maps (the default) every share is 1.
struct ShelterMaps {
    int resolution = 0; // texels per side of every square
    int count = 0;      // squares, the widest first
    // Per square: xy its centre (world xz, m), z 1 / its side (1/m).
    std::array<glm::vec4, QUENCH_WATER_SHELTER_MAPS> places{};
    // Square after square, row by row (z, then x): a byte per cascade, 255 for QUENCH_WATER_SHELTER_TOP.
    std::vector<std::uint8_t> texels;

    BandShares at(glm::vec2 xz) const;
    std::size_t squareBytes() const { return std::size_t(resolution) * std::size_t(resolution) * 4; }
};

struct ShelterField {
    std::shared_ptr<const ShelterMaps> maps;
    // While the field changes: the maps it comes from (null: the open sea) and how much of `maps` shows (0..1).
    std::shared_ptr<const ShelterMaps> before;
    float shown = 1.0f;
    // For looking at the field: the renderer paints the water by what is left of a cascade's waves (1..4: the first to
    // the last one; 5: of the first three as red, green and blue; 0: no paint).
    int paint = 0;

    bool empty() const { return !maps; }
    // The share of each cascade's waves (of their height) at a world xz.
    BandShares at(glm::vec2 xz) const;
    bool operator==(const ShelterField&) const = default;
};

// The sea's surface at a time, evaluated on the CPU from a Waves: for buoyancy, for what a game asks about the
// water, and what a renderer without compute shaders draws. Positions are world xz relative to the water's own
// origin, heights relative to its level (WaterDesc::level). The queries of the waves of a water with an end take its
// basin into account (Waves::basin: the fetch's shares and what the walls send back), as the renderer draws them;
// the layers are the open water's.
class Surface {
public:
    // Takes the first `cascades` cascades of the waves (the longest waves) with `resolution` modes per side of each
    // (a power of two, at most the waves'): 2 and 64 hold every wave longer than about a fiftieth of the first
    // patch, in about a millisecond; the short waves left out barely move a boat. `time` in seconds (any value;
    // the waves repeat after kPeriod).
    void evaluate(const Waves& waves, double time, int cascades = 2, int resolution = 64);

    bool empty() const { return m_layers.empty(); }
    double time() const { return m_time; }

    // The shelter that the queries below count with from now on, as the renderer draws it (docs/water.md, "Shelter"):
    // set it again when the field changes. An empty one (the default) costs nothing. The water of a basin has its own.
    void setShelter(const ShelterField& shelter) { m_shelter = shelter; }
    const ShelterField& shelter() const { return m_shelter; }

    // Where the water point that rests at `rest` is now, relative to (rest.x, 0, rest.y).
    glm::vec3 displacement(glm::vec2 rest) const;
    // The height of the surface above a world position (the waves move the water sideways too, so this looks for the
    // water point that is above `position` now).
    float height(glm::vec2 position) const;
    // The unit normal of the surface above a world position.
    glm::vec3 normal(glm::vec2 position) const;
    // The rest position of the water point that is above `position` now.
    glm::vec2 restPosition(glm::vec2 position) const;
    // The same four over a shore's bed: `left` is what the bed under the place leaves of each cascade's waves
    // (Waves::shoals with the water's depth there), as the renderer draws them over a marked bed.
    glm::vec3 displacement(glm::vec2 rest, const BandShares& left) const;
    float height(glm::vec2 position, const BandShares& left) const;
    glm::vec3 normal(glm::vec2 position, const BandShares& left) const;
    glm::vec2 restPosition(glm::vec2 position, const BandShares& left) const;

    // The fields of a cascade as textures hold them (a renderer's upload, tests): size * size texels, row by row
    // (z, then x), texel (i, j) at the patch position (i, j) * length / size.
    struct Layer {
        int size = 0;
        float length = 0.0f;
        std::vector<glm::vec4> a; // Dx, Dz, Dy, dDx/dz (before the choppiness)
        std::vector<glm::vec4> b; // dDy/dx, dDy/dz, dDx/dx, dDz/dz
    };
    std::span<const Layer> layers() const { return m_layers; }

private:
    struct Sample {
        glm::vec4 a{0.0f};
        glm::vec4 b{0.0f};
    };
    Sample sample(glm::vec2 rest, const BandShares& left) const;

    Sample layerAt(std::size_t cascade, glm::vec2 rest) const;
    // A cascade at a rest place as the renderer reads it: in a basin three reads blended (quenchWaterTaps).
    Sample tappedAt(std::size_t cascade, glm::vec2 rest) const;

    std::vector<Layer> m_layers;
    Basin m_basin{};
    ShelterField m_shelter{};
    // The layers the queries take (Waves::drawnCascades): the picture's.
    std::size_t m_drawn = 0;
    std::vector<float> m_work; // the transforms' scratch memory, kept between evaluations
    float m_choppiness = 1.0f;
    double m_time = 0.0;
};

} // namespace quench::water
