#include "Test.h"

#include <quench/water/Water.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace quench;
using namespace quench::water;

namespace {

SeaState breeze() {
    SeaState s;
    s.windSpeed = 10.0f;
    return s;
}

// The standard deviation of the height the surface's layers hold: their bands are independent, so their variances
// add.
float heightDeviation(const Surface& surface) {
    double variance = 0.0;
    for (const Surface::Layer& layer : surface.layers()) {
        double sum = 0.0, squares = 0.0;
        for (const glm::vec4& t : layer.a) {
            sum += double(t.z);
            squares += double(t.z) * double(t.z);
        }
        const double n = double(layer.a.size());
        variance += squares / n - (sum / n) * (sum / n);
    }
    return float(std::sqrt(std::max(variance, 0.0)));
}

// Points on a lattice of prime spacings (no alignment with the patches' texels).
std::vector<glm::vec2> lattice(int side, float spacing) {
    std::vector<glm::vec2> points;
    for (int z = 0; z < side; ++z)
        for (int x = 0; x < side; ++x)
            points.emplace_back(float(x) * spacing * 1.013f - 37.7f, float(z) * spacing * 0.991f + 11.3f);
    return points;
}

} // namespace

// The waves a sea state gives are as high as its spectrum says: the modes drawn add up to the spectrum's integral,
// the evaluated surface to the modes, and a 10 m/s wind over 150 km of water raises a sea of 2 to 3 m.
QUENCH_TEST(water_height_follows_the_spectrum) {
    const Waves waves(breeze(), {.cascades = 4, .resolution = 128});
    REQUIRE(waves.cascades() == 4 && waves.resolution() == 128, "%d cascades of %d", waves.cascades(),
            waves.resolution());
    const float sampled = waves.significantHeight(), whole = waves.spectrumHeight();
    std::printf("significant height: %.3f m sampled, %.3f m of the spectrum; peak %.1f m, %.2f s\n", double(sampled),
                double(whole), double(waves.peakLength()), double(waves.peakPeriod()));
    CHECK(whole > 1.8f && whole < 3.0f, "the spectrum's height %.3f m", double(whole));
    CHECK(std::abs(sampled - whole) < 0.08f * whole, "sampled %.3f m, the spectrum %.3f m", double(sampled),
          double(whole));
    CHECK(waves.peakLength() > 40.0f && waves.peakLength() < 110.0f, "peak length %.1f m", double(waves.peakLength()));
    for (int c = 1; c < waves.cascades(); ++c) {
        const float ratio = waves.patchLength(c - 1) / waves.patchLength(c);
        CHECK(std::abs(ratio - kCascadeRatio) < 1e-3f, "cascade %d is %.3f times shorter", c, double(ratio));
    }

    Surface surface;
    surface.evaluate(waves, 12.5, 4, 128);
    REQUIRE(surface.layers().size() == 4, "%zu layers", surface.layers().size());
    const float evaluated = 4.0f * heightDeviation(surface);
    std::printf("evaluated: %.3f m\n", double(evaluated));
    CHECK(std::abs(evaluated - sampled) < 0.12f * sampled, "evaluated %.3f m, sampled %.3f m", double(evaluated),
          double(sampled));
}

// A gust crossing a narrow pool has less room to raise waves than the same gust over a pond.
QUENCH_TEST(water_pool_fetch) {
    SeaState sea = breeze();
    sea.fetch = 12.0f;
    sea.depth = 1.6f;
    const Waves pool(sea);
    sea.fetch = 100.0f;
    const Waves pond(sea);
    CHECK(pool.peakLength() > 0.04f && pool.peakLength() < 0.40f * pond.peakLength(),
          "peak length at 12 m and 100 m fetch: %.3f and %.3f m", double(pool.peakLength()), double(pond.peakLength()));
    CHECK(pool.significantHeight() > 0.005f && pool.significantHeight() < 0.55f * pond.significantHeight(),
          "wave height at 12 m and 100 m fetch: %.3f and %.3f m", double(pool.significantHeight()),
          double(pond.significantHeight()));
}

// No wind and no swell: a flat sea. A swell alone: waves of its height.
QUENCH_TEST(water_calm_and_swell) {
    SeaState calm;
    calm.windSpeed = 0.0f;
    const Waves flat(calm);
    CHECK(flat.significantHeight() == 0.0f, "a calm sea of %.4f m", double(flat.significantHeight()));
    Surface surface;
    surface.evaluate(flat, 3.0);
    CHECK(surface.height({12.0f, -7.0f}) == 0.0f, "height %.5f", double(surface.height({12.0f, -7.0f})));
    CHECK(surface.normal({12.0f, -7.0f}).y == 1.0f, "normal y %.5f", double(surface.normal({12.0f, -7.0f}).y));

    SeaState swell = calm;
    swell.swellHeight = 1.5f;
    swell.swellPeriod = 10.0f;
    const Waves rolling(swell);
    std::printf("swell: %.3f m sampled, %.3f m of the spectrum\n", double(rolling.significantHeight()),
                double(rolling.spectrumHeight()));
    CHECK(std::abs(rolling.spectrumHeight() - 1.5f) < 0.03f, "the swell's spectrum: %.3f m",
          double(rolling.spectrumHeight()));
    CHECK(std::abs(rolling.significantHeight() - 1.5f) < 0.25f, "the swell's modes: %.3f m",
          double(rolling.significantHeight()));
}

// The same sea state gives the same waves; another seed gives others; the waves repeat after their period.
QUENCH_TEST(water_is_deterministic_and_periodic) {
    const Waves a(breeze(), {.cascades = 2, .resolution = 64});
    const Waves b(breeze(), {.cascades = 2, .resolution = 64});
    SeaState other = breeze();
    other.seed = 2;
    const Waves c(other, {.cascades = 2, .resolution = 64});
    bool same = true, differs = false;
    for (int cascade = 0; cascade < 2; ++cascade) {
        const auto ma = a.spectrum(cascade), mb = b.spectrum(cascade), mc = c.spectrum(cascade);
        for (std::size_t i = 0; i < ma.size(); ++i) {
            same = same && ma[i].amplitude == mb[i].amplitude && ma[i].wave == mb[i].wave;
            differs = differs || ma[i].amplitude != mc[i].amplitude;
        }
    }
    CHECK(same, "two Waves of one sea state differ");
    CHECK(differs, "another seed gives the same waves");

    Surface now, later, moved;
    now.evaluate(a, 7.25);
    later.evaluate(a, 7.25 + double(kPeriod));
    moved.evaluate(a, 8.25);
    float worst = 0.0f, motion = 0.0f;
    for (const glm::vec2 p : lattice(12, 9.7f)) {
        worst = std::max(worst, std::abs(now.height(p) - later.height(p)));
        motion = std::max(motion, std::abs(now.height(p) - moved.height(p)));
    }
    CHECK(worst < 2e-3f, "a period later the height differs by %.5f m", double(worst));
    CHECK(motion > 0.1f, "a second later the height differs by only %.5f m", double(motion));
}

// Fewer cascades and fewer modes are the same long waves: what a game evaluates for its boats (2 cascades of 64) is
// the first two cascades of what the renderer draws (4 of 128 or more).
QUENCH_TEST(water_coarse_surface_is_the_long_waves) {
    const Waves fine(breeze(), {.cascades = 4, .resolution = 128});
    const Waves coarse(breeze(), {.cascades = 2, .resolution = 64});
    Surface a, b;
    a.evaluate(fine, 31.0, 2, 128);
    b.evaluate(coarse, 31.0, 2, 64);
    float worst = 0.0f;
    for (int c = 0; c < 2; ++c) {
        // Texel (i, j) of the coarse layer is texel (2i, 2j) of the fine one.
        const Surface::Layer& la = a.layers()[std::size_t(c)];
        const Surface::Layer& lb = b.layers()[std::size_t(c)];
        REQUIRE(la.size == 128 && lb.size == 64 && la.length == lb.length, "layer %d: %d and %d texels", c, la.size,
                lb.size);
        for (int j = 0; j < 64; ++j)
            for (int i = 0; i < 64; ++i) {
                const glm::vec4 d = la.a[std::size_t(j) * 2 * 128 + std::size_t(i) * 2] - lb.a[std::size_t(j) * 64 + i];
                worst = std::max({worst, std::abs(d.x), std::abs(d.y), std::abs(d.z)});
            }
    }
    CHECK(worst < 2e-3f, "the coarse surface is %.5f m off the fine one's long waves", double(worst));
}

// Waves move the way the wind blows, at the speed of waves of their length.
QUENCH_TEST(water_waves_travel_downwind) {
    SeaState sea = breeze();
    sea.windDirection = {0.6f, 0.8f};
    sea.alignment = 0.6f;
    sea.choppiness = 0.0f;
    const Waves waves(sea, {.cascades = 1, .resolution = 64});
    Surface before, after;
    const double dt = 0.75;
    before.evaluate(waves, 40.0, 1, 64);
    after.evaluate(waves, 40.0 + dt, 1, 64);
    const float speed = waves.peakLength() / waves.peakPeriod();
    const glm::vec2 shift = glm::normalize(sea.windDirection) * (speed * float(dt));
    double with = 0.0, against = 0.0, still = 0.0;
    for (const glm::vec2 p : lattice(40, 7.3f)) {
        const double h = double(after.height(p));
        with += h * double(before.height(p - shift));
        against += h * double(before.height(p + shift));
        still += h * h;
    }
    std::printf("correlation with the surface %.2f s before: %.3f moved downwind, %.3f upwind\n", dt, with / still,
                against / still);
    CHECK(with > 0.85 * still, "moved with the wind: %.3f of the surface's own", with / still);
    CHECK(against < 0.6 * with, "moved against the wind: %.3f of that with it", against / with);
}

// The horizontal motion gathers the water at the crests (sharp crests, wide troughs): where the surface is high the
// stretch is negative.
QUENCH_TEST(water_crests_are_sharp) {
    const Waves waves(breeze(), {.cascades = 2, .resolution = 64});
    Surface surface;
    surface.evaluate(waves, 5.0, 2, 64);
    const Surface::Layer& layer = surface.layers()[0];
    double hh = 0.0, ss = 0.0, hs = 0.0;
    for (std::size_t i = 0; i < layer.a.size(); ++i) {
        const double h = double(layer.a[i].z), s = double(layer.b[i].z + layer.b[i].w);
        hh += h * h;
        ss += s * s;
        hs += h * s;
    }
    const double correlation = hs / std::sqrt(hh * ss);
    CHECK(correlation < -0.5, "height and stretch correlate by %.3f", correlation);
}

// The height query finds the water point that is above a position now, and the normal is the slope of those heights.
QUENCH_TEST(water_queries_follow_the_moved_surface) {
    SeaState sea;
    sea.windSpeed = 7.0f;
    // Fine enough that the heights between the texels follow the waves (the normal is the waves' own slope, the
    // heights are interpolated between the texels).
    const Waves waves(sea, {.cascades = 2, .resolution = 256});
    Surface surface;
    surface.evaluate(waves, 17.0, 2, 256);
    float worstPlace = 0.0f, worstHeight = 0.0f, worstAngle = 0.0f;
    const float e = 0.25f;
    for (const glm::vec2 p : lattice(16, 5.3f)) {
        const glm::vec2 q = surface.restPosition(p);
        const glm::vec3 d = surface.displacement(q);
        worstPlace = std::max(worstPlace, glm::length(q + glm::vec2(d.x, d.z) - p));
        worstHeight = std::max(worstHeight, std::abs(surface.height(p) - d.y));
        const float dx = (surface.height(p + glm::vec2(e, 0.0f)) - surface.height(p - glm::vec2(e, 0.0f))) / (2.0f * e);
        const float dz = (surface.height(p + glm::vec2(0.0f, e)) - surface.height(p - glm::vec2(0.0f, e))) / (2.0f * e);
        const glm::vec3 fromHeights = glm::normalize(glm::vec3(-dx, 1.0f, -dz));
        worstAngle = std::max(worstAngle, std::acos(std::min(glm::dot(fromHeights, surface.normal(p)), 1.0f)));
    }
    std::printf("worst: %.4f m off the position, %.5f m of height, %.2f degrees of normal\n", double(worstPlace),
                double(worstHeight), double(worstAngle) * 57.29578);
    CHECK(worstPlace < 0.02f, "the rest position is %.4f m off", double(worstPlace));
    CHECK(worstHeight < 1e-4f, "the height is %.5f m off", double(worstHeight));
    CHECK(worstAngle < 0.07f, "the normal is %.2f degrees off the heights' slope", double(worstAngle) * 57.29578);
}

// The slopes a mip level cannot show grow with the level, none at the full resolution; all of a sea's slopes are
// about what Cox and Munk measured for its wind (0.003 + 0.00512 U).
QUENCH_TEST(water_unresolved_slopes) {
    const Waves waves(breeze(), {.cascades = 4, .resolution = 128});
    float total = waves.subgridSlopes();
    for (int c = 0; c < waves.cascades(); ++c) {
        CHECK(waves.unresolvedSlopes(c, 0) == 0.0f, "cascade %d hides slopes at its full resolution", c);
        float last = 0.0f;
        for (int mip = 1; mip <= 8; ++mip) {
            const float v = waves.unresolvedSlopes(c, mip);
            CHECK(v >= last, "cascade %d: mip %d hides %.6f, mip %d %.6f", c, mip, double(v), mip - 1, double(last));
            last = v;
        }
        CHECK(last == waves.slopes(c) && last > 0.0f, "cascade %d: %.6f of %.6f at its last mip", c, double(last),
              double(waves.slopes(c)));
        std::printf("cascade %d (%.1f m): mean square slope %.5f\n", c, double(waves.patchLength(c)),
                    double(waves.slopes(c)));
        total += waves.slopes(c);
    }
    std::printf("shorter than the textures: %.5f; all: %.5f (Cox and Munk: %.5f)\n", double(waves.subgridSlopes()),
                double(total), 0.003 + 0.00512 * 10.0);
    CHECK(total > 0.02f && total < 0.12f, "mean square slope %.5f", double(total));
}

// The waves fade toward a shore: none at the waterline and on land, all of them where the sea is deeper than about
// 1.25 of its height, more with every step out; a flat sea fades over its last quarter of a metre. The long waves
// go first: each cascade's are whole from about 1.25 of the height of the sea from that cascade on, so a storm's
// swell ends far out over a lagoon and its chop does not, and the surface a game asks takes each cascade's share.
// A water with an end holds what lies in its rectangle.
QUENCH_TEST(water_shoals_and_ends) {
    const Waves waves(breeze());
    const float whole = 1.25f * waves.spectrumHeight() + 0.25f;
    CHECK(waves.shoal(0.0f) == 0.0f && waves.shoal(-3.0f) == 0.0f, "no waves at the waterline or on land: %.3f, %.3f",
          double(waves.shoal(0.0f)), double(waves.shoal(-3.0f)));
    CHECK(waves.shoal(whole) == 1.0f && waves.shoal(1000.0f) == 1.0f, "the whole sea from %.2f m on: %.3f",
          double(whole), double(waves.shoal(whole)));
    CHECK(std::abs(waves.shoal(0.5f * whole) - 0.5f) < 1e-4f, "half of them half way: %.3f",
          double(waves.shoal(0.5f * whole)));
    float last = 0.0f;
    bool rising = true;
    for (int i = 1; i <= 20; ++i) {
        const float share = waves.shoal(whole * float(i) / 20.0f);
        rising = rising && share > last;
        last = share;
    }
    CHECK(rising, "the waves grow with the depth");
    std::printf("a sea of %.2f m is whole over %.2f m of water; %.3f of it over 1 m\n", double(waves.spectrumHeight()),
                double(whole), double(waves.shoal(1.0f)));
    const Waves flat;
    CHECK(flat.shoal(0.25f) == 1.0f && flat.shoal(0.125f) == 0.5f, "a flat sea: %.3f at 0.25 m, %.3f at 0.125 m",
          double(flat.shoal(0.25f)), double(flat.shoal(0.125f)));

    // The long waves first. The demo's storm (28 m/s, a swell of 4.5 m and 15 s) over a lagoon 2 m deep.
    SeaState gale;
    gale.windSpeed = 28.0f;
    gale.swellHeight = 4.5f;
    gale.swellPeriod = 15.0f;
    const Waves storm(gale);
    CHECK(storm.heightFrom(0) == storm.spectrumHeight() &&
              storm.wholeDepth(0) == 1.25f * storm.spectrumHeight() + 0.25f,
          "the first cascade's depth is the sea's: %.2f m of %.2f", double(storm.heightFrom(0)),
          double(storm.spectrumHeight()));
    bool shorter = true, sooner = true;
    for (int c = 1; c < kMaxCascades; ++c) {
        shorter = shorter && storm.heightFrom(c) < storm.heightFrom(c - 1) && storm.heightFrom(c) > 0.0f;
        for (const float depth : {0.2f, 1.0f, 2.0f, 5.0f})
            sooner = sooner && storm.shoal(depth, c) >= storm.shoal(depth, c - 1);
    }
    CHECK(shorter, "the sea from a later cascade on is lower");
    CHECK(sooner, "a later cascade's waves are whole nearer the waterline");
    const BandShares lagoon = storm.shoals(2.0f);
    std::printf("a storm of %.2f m: from each cascade on %.2f %.2f %.2f %.2f m, whole over %.2f %.2f %.2f %.2f m; over "
                "2 m of water %.3f %.3f %.3f %.3f of them\n",
                double(storm.spectrumHeight()), double(storm.heightFrom(0)), double(storm.heightFrom(1)),
                double(storm.heightFrom(2)), double(storm.heightFrom(3)), double(storm.wholeDepth(0)),
                double(storm.wholeDepth(1)), double(storm.wholeDepth(2)), double(storm.wholeDepth(3)),
                double(lagoon[0]), double(lagoon[1]), double(lagoon[2]), double(lagoon[3]));
    CHECK(lagoon[0] < 0.15f && lagoon[0] == storm.shoal(2.0f), "the storm's long waves are nearly gone there: %.3f",
          double(lagoon[0]));
    CHECK(lagoon[2] > 0.9f && lagoon[3] == 1.0f, "its chop is not: %.3f, %.3f", double(lagoon[2]), double(lagoon[3]));
    // The waves left there are no higher than the water can carry (about 0.8 of its depth; the fade's curve lets
    // them a little over it half way).
    for (const float depth : {0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f}) {
        const BandShares left = storm.shoals(depth);
        double variance = 0.0;
        for (int c = 0; c < kMaxCascades; ++c) {
            const double from = double(storm.heightFrom(c)),
                         next = c + 1 < kMaxCascades ? double(storm.heightFrom(c + 1)) : 0.0;
            variance += (from * from - next * next) * double(left[std::size_t(c)]) * double(left[std::size_t(c)]);
        }
        const double height = std::sqrt(std::max(variance, 0.0));
        std::printf("  over %.2f m of water %.2f m of waves are left (%.2f of the depth)\n", double(depth), height,
                    height / double(depth));
        CHECK(height < 1.0 * double(depth), "waves of %.2f m over %.2f m of water", height, double(depth));
    }
    // The same for every number of cascades and modes.
    const Waves coarse(gale, {.cascades = 2, .resolution = 64});
    CHECK(coarse.heightFrom(3) == storm.heightFrom(3) && coarse.wholeDepth(1) == storm.wholeDepth(1),
          "the depths do not follow the settings: %.3f and %.3f m", double(coarse.wholeDepth(1)),
          double(storm.wholeDepth(1)));

    // The surface with a shore's shares: all of every cascade is the open sea's, none is flat water, and a cascade
    // left out is the sum without it.
    Surface surface;
    surface.evaluate(storm, 3.0, 2, 64);
    BandShares all{}, none{}, first{}, second{};
    all.fill(1.0f);
    first[0] = 1.0f;
    second[1] = 1.0f;
    float apart = 0.0f, parts = 0.0f, high = 0.0f;
    for (const glm::vec2 p : lattice(8, 23.0f)) {
        apart = std::max(apart, std::abs(surface.height(p, all) - surface.height(p)));
        apart = std::max(apart, glm::length(surface.normal(p, all) - surface.normal(p)));
        apart = std::max(apart, std::abs(surface.height(p, none)));
        const glm::vec3 sum = surface.displacement(p, first) + surface.displacement(p, second);
        parts = std::max(parts, glm::length(sum - surface.displacement(p)));
        high = std::max(high, std::abs(surface.height(p, second)));
    }
    CHECK(apart == 0.0f, "all of every cascade is the open sea, none of them flat water: %.5f apart", double(apart));
    CHECK(parts < 1e-4f, "the cascades add up: %.6f m apart", double(parts));
    CHECK(high > 0.05f, "the second cascade alone still has waves: %.3f m", double(high));

    WaterDesc sea;
    CHECK(!sea.bounded() && sea.contains({1e6f, -1e6f}), "a sea has no end");
    WaterDesc lake;
    lake.centre = {40.0f, -10.0f};
    lake.halfExtent = {25.0f, 12.0f};
    CHECK(lake.bounded(), "a lake has one");
    CHECK(lake.contains({40.0f, -10.0f}) && lake.contains({65.0f, 2.0f}) && lake.contains({15.0f, -22.0f}),
          "its middle and its corners are in it");
    CHECK(!lake.contains({65.1f, -10.0f}) && !lake.contains({40.0f, 2.1f}) && !lake.contains({0.0f, 0.0f}),
          "what lies beyond its sides is not");
    lake.halfExtent.y = 0.0f;
    CHECK(!lake.bounded() && lake.contains({0.0f, 0.0f}), "half an extent is no end");
    CHECK(lake != sea, "the bounds are a part of the water's description");
}

// What making the waves and evaluating a surface cost (printed; a loose bound so that a regression shows).
QUENCH_TEST(water_costs) {
    using Clock = std::chrono::steady_clock;
    const auto ms = [](Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
    auto t0 = Clock::now();
    const Waves render(breeze(), {.cascades = 4, .resolution = 256});
    const double makeRender = ms(Clock::now() - t0);
    t0 = Clock::now();
    const Waves game(breeze(), {.cascades = 2, .resolution = 64});
    const double makeGame = ms(Clock::now() - t0);
    Surface surface;
    surface.evaluate(game, 0.0);
    t0 = Clock::now();
    constexpr int kRuns = 20;
    for (int i = 0; i < kRuns; ++i) surface.evaluate(game, double(i) * 0.016);
    const double evaluate = ms(Clock::now() - t0) / double(kRuns);
    std::printf("Waves: 4 x 256: %.2f ms, 2 x 64: %.2f ms; Surface::evaluate 2 x 64: %.3f ms\n", makeRender, makeGame,
                evaluate);
    CHECK(makeRender < 2000.0 && evaluate < 100.0, "%.1f ms to make, %.2f ms to evaluate", makeRender, evaluate);
}
