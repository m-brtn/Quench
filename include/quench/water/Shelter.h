#pragma once

// The lee of a coast (docs/water.md, "Shelter"): how much of each cascade's waves gets to every place behind headlands,
// islands, breakwaters and quays. A game describes the water's depth on a few squares and what stands in it, and hands
// over its waves every frame; the solver works in the background and gives a field of shares (ShelterField) that the
// queries of water::Surface and the renderer read alike.
//
// The sea's energy is marched over each square in some sixty ways at once, from the open sea at the edge of the widest.
// Land and closed walls stop it, piled piers and low mounds let a share through, and behind an edge it spreads to the
// side: waves that a square's cells can show by the parabolic wave equation, so that long waves turn round a pier head
// and short ones hardly do, the shorter ones along their way. Over open water behind an obstacle the wind raises its
// waves again, the short ones first. Shares count the height alone: the waves of a lee still run the sea's way.
//
// Headless and deterministic: the same description and sea give the same field on every platform that rounds alike,
// whatever the number of threads.

#include <quench/core/Jobs.h>
#include <quench/water/Water.h>

#include <glm/vec2.hpp>

#include <memory>
#include <utility>
#include <vector>

namespace quench::water {

// A square of world xz with the water's depth.
struct ShelterSquare {
    glm::vec2 centre{0.0f}; // world xz (m)
    float side = 0.0f;      // m
    // The depth (m, negative: land) at the middles of ShelterDesc::resolution cells per side, row by row (z, then x).
    std::vector<float> depth;
    // ShelterDesc::openFetch (m, over 0) by place, in the order of `depth`, where one number does not suit a coast: long
    // in a harbour or an arm of a bay, short where the open sea has to stand. A metre of the waves' way counts by the
    // number at its place, so a sea that stands again runs on into the next arm. Let it change gently and give every
    // square the same at the same place. Empty: the one number everywhere.
    std::vector<float> openFetch{};
};

// Something too narrow for a grid of depths: a breakwater, a mole, a quay, a pier on piles. A straight piece.
struct ShelterBarrier {
    glm::vec2 from{0.0f};
    glm::vec2 to{0.0f};
    float width = 4.0f; // m, across
    // The share of the waves' height that comes through or over it: 0 a closed wall, 0.05 to 0.3 a mound of rubble
    // whose crest stands well over the waves to one they wash over (moundTransmission), 0.7 to 0.95 a pier on piles.
    float lets = 0.0f;
    // The share of the height that its face sends back: about 0.9 an upright concrete or sheet pile wall, 0.3 to 0.6 a
    // mound of rubble, 0 (the default) nothing. It raises the chop in front of the wall within a few wavelengths.
    float reflects = 0.0f;
};

struct ShelterDesc {
    // The widest first: a bay with a good margin of open sea around it. The others lie in it (over harbours), at most
    // QUENCH_WATER_SHELTER_MAPS together.
    std::vector<ShelterSquare> squares;
    std::vector<ShelterBarrier> barriers;
    // Cells per side of every square, 64 to 1024.
    int resolution = 512;
    // The distance over open water (m) after which the sea behind an obstacle stands again as if there were none, swell
    // and all. The physical sea needs tens to hundreds of kilometres for that; a game's sea keeps its open water with
    // some thousands. 0: as far as the wind raises it, and a swell that is gone stays gone.
    float openFetch = 4000.0f;
    // Water no deeper than this (m) stops the waves as land does.
    float dryDepth = 0.3f;
    // How long a new field takes to come in (s), and the shortest time between two solutions while the sea changes.
    float fadeTime = 4.0f;

    // A square whose depths come from a function of world xz, called resolution x resolution times.
    template <class Depth>
    void addSquare(glm::vec2 centre, float side, Depth&& depth) {
        squares.push_back({centre, side, sampled(centre, side, depth), {}});
    }
    // And the open fetch from another one (ShelterSquare::openFetch).
    template <class Depth, class OpenFetch>
    void addSquare(glm::vec2 centre, float side, Depth&& depth, OpenFetch&& open) {
        squares.push_back({centre, side, sampled(centre, side, depth), sampled(centre, side, open)});
    }

private:
    template <class Value>
    std::vector<float> sampled(glm::vec2 centre, float side, Value&& value) const {
        std::vector<float> values;
        values.reserve(std::size_t(resolution) * std::size_t(resolution));
        const float cell = side / float(resolution);
        for (int z = 0; z < resolution; ++z)
            for (int x = 0; x < resolution; ++x)
                values.push_back(float(value(centre - 0.5f * side + (glm::vec2(float(x), float(z)) + 0.5f) * cell)));
        return values;
    }
};

// The share of the waves' height behind a mound of rubble (d'Angremond, van der Meer and de Jong 1996): `freeboard` is
// how far its crest stands over the water (m, negative: under it), `crest` how wide the crest is (m), `height` and
// `length` the significant height and the dominant waves' length of the sea in front of it (m), `slope` the tangent of
// its seaward face. For ShelterBarrier::lets.
float moundTransmission(float freeboard, float crest, float height, float length, float slope = 0.5f);

// Makes the field of a coast and keeps it up with the sea. Not thread-safe: one thread calls it, the one that created
// the job system where there is one.
class Shelter {
public:
    Shelter();
    explicit Shelter(ShelterDesc desc);
    ~Shelter();
    Shelter(Shelter&&) noexcept;
    Shelter& operator=(Shelter&&) noexcept;

    // A new description (a breakwater is built, a fine square follows the player to the next harbour): the next
    // update() solves for it, and the field goes over to it.
    void setDesc(ShelterDesc desc);
    const ShelterDesc& desc() const;

    // Every frame, with the waves that the game's Surface evaluates: takes over a field that is done, lets it come in
    // over ShelterDesc::fadeTime, and starts a solution where the description or the sea (its wind, its fetch, its
    // swell) is another than the last one's. `seconds` since the last call. The work runs as jobs of low priority;
    // without worker threads in JobSystem::runFor. The first field shows at once.
    void update(const Waves& waves, double seconds, JobSystem& jobs);
    // The field of these waves now, on the calling thread: for tests, captures and a level's loading screen.
    void solve(const Waves& waves);

    // For Surface::setShelter and render::Scene::setWaterShelter, every frame after update(). Empty before the first
    // solution and without squares.
    const ShelterField& field() const;
    // ShelterField::paint of the field from now on.
    void setPaint(int paint);
    // The field is not yet that of the last update's sea: a solution waits or runs, or its field is coming in.
    bool changing() const;
    // The work of the last solution, every thread's together (ms).
    double lastWork() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace quench::water
