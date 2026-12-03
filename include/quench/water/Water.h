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

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cmath>
#include <cstdint>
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
// A number per cascade, the longest waves' first: what a shore's bed leaves of each one's waves (Waves::shoals).
using BandShares = std::array<float, kMaxCascades>;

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
    bool operator==(const WaterLook&) const = default;
};

// The water of a scene (render::Scene::setWater): a sea at a height, endless in x and z.
struct WaterDesc {
    float level = 0.0f; // the height of the water at rest (world y, m)
    SeaState sea{};
    WaterLook look{};
    // A water with an end (a lake, a pond): only inside this rectangle of world xz, around `centre`; a half extent of
    // 0 (the default): a sea without end. Its waves are still the sea state's: give a lake its fetch and its depth.
    // What the rectangle cuts off should lie in the ground (the lake's basin), and a game asks contains() before it
    // floats something.
    glm::vec2 centre{0.0f};
    glm::vec2 halfExtent{0.0f};
    bool bounded() const { return halfExtent.x > 0.0f && halfExtent.y > 0.0f; }
    bool contains(glm::vec2 xz) const {
        return !bounded() || (std::abs(xz.x - centre.x) <= halfExtent.x && std::abs(xz.y - centre.y) <= halfExtent.y);
    }
    bool operator==(const WaterDesc&) const = default;
};

// The waves of a sea state: the cascades and their spectra at time 0. Making one costs a few milliseconds (every
// mode of every band is drawn from the spectrum).
class Waves {
public:
    Waves() = default; // no cascades: a flat sea
    explicit Waves(const SeaState& sea, const WaveSettings& settings = {});

    const SeaState& sea() const { return m_sea; }
    int cascades() const { return m_cascades; }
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
    SeaState m_sea{};
    int m_cascades = 0;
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

// The sea's surface at a time, evaluated on the CPU from a Waves: for buoyancy, for what a game asks about the
// water, and what a renderer without compute shaders draws. Positions are world xz relative to the water's own
// origin, heights relative to its level (WaterDesc::level).
class Surface {
public:
    // Takes the first `cascades` cascades of the waves (the longest waves) with `resolution` modes per side of each
    // (a power of two, at most the waves'): 2 and 64 hold every wave longer than about a fiftieth of the first
    // patch, in about a millisecond; the short waves left out barely move a boat. `time` in seconds (any value;
    // the waves repeat after kPeriod).
    void evaluate(const Waves& waves, double time, int cascades = 2, int resolution = 64);

    bool empty() const { return m_layers.empty(); }
    double time() const { return m_time; }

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

    std::vector<Layer> m_layers;
    std::vector<float> m_work; // the transforms' scratch memory, kept between evaluations
    float m_choppiness = 1.0f;
    double m_time = 0.0;
};

} // namespace quench::water
