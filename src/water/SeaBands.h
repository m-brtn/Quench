#pragma once

// What the shelter's solver (Shelter.cpp) asks of a sea's spectrum, which Waves.cpp keeps to itself: from where the
// energy of each cascade comes, how long its waves are and how much of it the wind raises over a stretch of water.

#include <quench/water/Water.h>

#include <array>
#include <vector>

namespace quench::water::detail {

// Steps per doubling of the distance and doublings of SeaBands::growth, from 1 m on.
inline constexpr int kGrowthPerOctave = 4;
inline constexpr int kGrowthSteps = 20 * kGrowthPerOctave;

// The part of the sea that runs one way.
struct SeaBeam {
    glm::dvec2 way{1.0, 0.0}; // unit, world xz
    bool swell = false;       // from elsewhere: the wind over the map does not raise it again
    BandShares energy{};      // of each cascade's variance (every beam's together: 1, 0 of a cascade without waves)
};

struct SeaBands {
    std::vector<SeaBeam> beams;
    // The wave number (rad/m) of each cascade's waves of mean length, the wind sea's and the swell's: behind an edge
    // the energy that gets round it goes with the length.
    std::array<double, kMaxCascades> windNumber{}, swellNumber{};
    // The share of each cascade's wind sea (of its variance) that a stretch of 2^(step / kGrowthPerOctave) metres of
    // open water raises.
    std::array<BandShares, kGrowthSteps> growth{};
};

// For the cascades of a Waves of this sea whose first patch is `patch` m long. The wind sea comes from `windBeams` ways
// over the half circle around the wind's (what the spreading holds beyond it runs against the wind: shared out over the
// others), the swell from `swellBeams` ways of a narrow fan.
SeaBands seaBands(const SeaState& sea, double patch, int windBeams, int swellBeams);

} // namespace quench::water::detail
