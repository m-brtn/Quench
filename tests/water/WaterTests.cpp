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
QUENCH_TEST(water_optics_in_world_space) {
    WaterLook look;
    const glm::vec2 bank(-2200, 170);
    CHECK(glm::vec3(look.at(bank).absorption) == look.absorption, "empty map keeps the original look");
    const glm::vec3 dye(0.02f, 0.06f, 0.1f), silt(0.01f, 0.09f, 0.04f);
    look.patches[1] = {bank, {400, 200}, dye, silt};
    look.patches[2] = {bank, {0, 100}, dye, silt};
    const auto at = [&](float x, float z) { return look.at(bank + glm::vec2(x, z)); };
    CHECK(glm::distance(glm::vec3(at(0, 0).absorption), look.absorption + dye) < 1e-6f, "peak at centre");
    CHECK(glm::vec3(at(400, 0).scattering) == look.scattering, "back to open water at rim");
    CHECK(glm::vec3(at(0, -201).scattering) == look.scattering, "inactive and outside patches add nothing");
    CHECK(glm::distance(glm::vec3(at(0, -100).scattering), look.scattering + 0.5625f * silt) < 1e-6f, "soft edge");
    CHECK(at(200, 0).scattering == at(0, -100).scattering, "normalised by the two radii");
    look.patches.back() = {bank + glm::vec2(200, 0), {150, 100}, dye, silt};
    CHECK(glm::distance(glm::vec3(at(200, 0).scattering), look.scattering + 1.5625f * silt) < 1e-6f,
          "overlap sums the contributions");
    CHECK(look.opticalMap().scattering.w == look.whitecaps, "foam stays independent");
}

// A murky water that clears over a deep bed: the shallows keep the look, the change is smooth and ends, what a patch
// adds floats over any depth and what it takes away is a share of what is there.
QUENCH_TEST(water_optics_clear_with_the_depth) {
    WaterLook look;
    look.absorption = {0.3f, 0.12f, 0.08f};
    look.scattering = {0.01f, 0.03f, 0.02f};
    const glm::vec2 out(900, -300);
    const auto absorbed = [&](glm::vec2 xz, float depth) { return glm::vec3(look.at(xz, depth).absorption); };
    const auto scattered = [&](glm::vec2 xz, float depth) { return glm::vec3(look.at(xz, depth).scattering); };
    CHECK(!look.clears() && absorbed(out, 200) == look.absorption && scattered(out, 200) == look.scattering,
          "the same water over every depth by default");
    look.deepAbsorption = {1.0f, 0.6f, 0.5f};
    look.deepScattering = {0.2f, 0.25f, 0.4f};
    look.clearDepths = {4.0f, 24.0f};
    CHECK(look.clears(), "a look that clears says so");
    CHECK(look.at(out).absorption == look.at(out, 4).absorption && absorbed(out, 4) == look.absorption &&
              absorbed(out, -3) == look.absorption && scattered(out, 4) == look.scattering,
          "the shallows and the land keep the look");
    const glm::vec3 deepA = look.absorption * look.deepAbsorption, deepS = look.scattering * look.deepScattering;
    CHECK(glm::distance(absorbed(out, 24), deepA) < 1e-6f && glm::distance(scattered(out, 24), deepS) < 1e-6f,
          "the whole change at the far depth");
    CHECK(absorbed(out, 256) == absorbed(out, 24), "and no more below it");
    CHECK(glm::distance(scattered(out, 14), 0.5f * (look.scattering + deepS)) < 1e-6f, "half way in the middle");
    float last = look.scattering.y, step = 0;
    for (float d = 4; d <= 24.01f; d += 0.5f) {
        const float now = scattered(out, d).y;
        CHECK(now <= last + 1e-7f, "clears steadily, %.1f m", double(d));
        step = std::max(step, last - now);
        last = now;
    }
    CHECK(step < 0.05f * look.scattering.y, "without a step, the largest %.5f", double(step));

    const glm::vec2 inlet(0, 0);
    const glm::vec3 dye(0.02f, 0.03f, 0.05f), half = -0.5f * look.scattering;
    look.patches[0] = {inlet, {100, 100}, dye, half};
    CHECK(glm::distance(absorbed(inlet, 0), look.absorption + dye) < 1e-6f &&
              glm::distance(absorbed(inlet, 100), deepA + dye) < 1e-6f,
          "what is added stays over any depth");
    CHECK(glm::distance(scattered(inlet, 0), 0.5f * look.scattering) < 1e-6f &&
              glm::distance(scattered(inlet, 100), 0.5f * deepS) < 1e-6f,
          "what is taken away is a share");
    look.patches[0].scattering = -3.0f * look.scattering;
    CHECK(scattered(inlet, 0) == glm::vec3(0) && scattered(inlet, 100) == glm::vec3(0), "never below clear water");
}

QUENCH_TEST(water_current_independent_targets) {
    WaterDesc sea;
    auto& flow = sea.current;
    CHECK(flow.wakeVelocity() == glm::vec2(0), "default water has no drift");
    flow.velocity = {0.5f, -0.25f};
    CHECK(flow.bodyVelocity() == glm::vec3(0), "a visual current must not move ships");
    CHECK(flow.wakeVelocity() == flow.velocity, "wake follows the current");
    CHECK(flow.particleVelocity() == glm::vec3(0.5f, 0, -0.25f), "particle velocity in world xz");
    flow.affectsParticles = false;
    flow.affectsBodies = true;
    CHECK(flow.wakeVelocity() == flow.velocity && flow.particleVelocity() == glm::vec3(0), "disable particles only");
    flow.affectsWakes = false;
    CHECK(flow.wakeVelocity() == glm::vec2(0), "disable wake transport");
    CHECK(flow.bodyVelocity() == glm::vec3(0.5f, 0, -0.25f), "buoyancy can use current on its own");
}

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

namespace {

// A pool of 12.1 x 20.1 m, 1.6 m deep, in a 13.5 m/s wind blowing mostly across it (Serein Baths' pool).
WaterDesc squallPool(float reflection) {
    WaterDesc pool;
    pool.centre = {3.0f, -2.0f};
    pool.halfExtent = {6.05f, 10.05f};
    pool.sea.windSpeed = 13.5f;
    pool.sea.windDirection = {0.94f, 0.34f};
    pool.sea.depth = 1.6f;
    pool.wallReflection = reflection;
    return pool;
}

// The root mean square of a query over a line of points from a to b, at three times.
template <class F>
float lineRms(const Waves& waves, glm::vec2 a, glm::vec2 b, F&& query) {
    double sum = 0.0;
    int count = 0;
    for (const double time : {3.0, 11.5, 27.25, 40.5, 63.0, 91.75}) {
        Surface surface;
        surface.evaluate(waves, time, waves.cascades(), waves.resolution());
        for (int i = 0; i <= 240; ++i) {
            const float v = query(surface, a + (b - a) * (float(i) / 240.0f));
            sum += double(v) * double(v);
            ++count;
        }
    }
    return float(std::sqrt(sum / double(count)));
}

} // namespace

// A water with an end is a basin: the wind's waves grow with how far it has blown over the water, none at the wall
// it comes over and a fetch-limited sea of the rectangle's length along the wind at the far one (the sea state's
// fetch is the longest), their height about as the root of the fetch. A sea is not a basin.
QUENCH_TEST(water_basin_fetch) {
    const WaterDesc desc = squallPool(0.0f);
    const Waves waves(desc, {.cascades = 4, .resolution = 64});
    const Basin& basin = waves.basin();
    REQUIRE(basin.active, "a water with an end has a basin");
    const glm::vec2 wind = glm::normalize(desc.sea.windDirection);
    const float chord = 2.0f * desc.halfExtent.x / wind.x;
    std::printf("basin: longest fetch %.2f m, significant height %.3f m, peak %.3f m and %.2f s, patches %.2f to "
                "%.3f m\n",
                double(basin.longestFetch), double(waves.significantHeight()), double(waves.peakLength()),
                double(waves.peakPeriod()), double(waves.patchLength(0)), double(waves.patchLength(3)));
    CHECK(std::abs(basin.longestFetch - chord) < 0.01f && waves.sea().fetch == basin.longestFetch,
          "the longest fetch %.3f m, the rectangle's length along the wind %.3f m, the waves' %.3f m",
          double(basin.longestFetch), double(chord), double(waves.sea().fetch));
    CHECK(waves.significantHeight() > 0.015f && waves.significantHeight() < 0.04f,
          "a 13.5 m/s wind over %.1f m of water raises %.3f m", double(chord), double(waves.significantHeight()));

    const glm::vec2 c = desc.centre, h = desc.halfExtent;
    CHECK(basin.fetch({c.x - h.x, c.y}) < 1e-4f, "no fetch at the wall the wind comes over: %.4f m",
          double(basin.fetch({c.x - h.x, c.y})));
    CHECK(std::abs(basin.fetch({c.x + h.x, c.y}) - chord) < 1e-3f, "the whole chord at the far wall: %.3f m",
          double(basin.fetch({c.x + h.x, c.y})));
    const float corner = basin.fetch({c.x + h.x, c.y - h.y + 1.0f});
    CHECK(std::abs(corner - 1.0f / wind.y) < 1e-3f, "a metre from the side the wind comes over: %.3f m",
          double(corner));
    // The cascades that hold the pool's waves (the first patch holds 16 of the dominant ones, the last holds waves
    // shorter than 5 mm: none, and a share of nothing is 1) are none of them with no fetch and all of them with the
    // longest.
    for (int k = 0; k < kFetchSteps; k += 3) {
        const BandShares& s = basin.fetchShares[std::size_t(k)];
        std::printf("fetch step %2d: %.3f %.3f %.3f %.3f\n", k, double(s[0]), double(s[1]), double(s[2]), double(s[3]));
    }
    const BandShares none = basin.sharesAt(0.0f), whole = basin.sharesAt(basin.longestFetch);
    for (int k = 0; k < kMaxCascades - 1; ++k) {
        CHECK(none[std::size_t(k)] < 1e-6f && std::abs(whole[std::size_t(k)] - 1.0f) < 1e-5f,
              "cascade %d: %.6f with no fetch, %.6f with the longest", k, double(none[std::size_t(k)]),
              double(whole[std::size_t(k)]));
    }

    // The waves along lines across the wind (along z), farther and farther from the wall it comes over.
    const auto height = [](const Surface& s, glm::vec2 p) { return s.height(p); };
    float before = 0.0f, last = 0.0f;
    float first = 0.0f;
    std::printf("fetch (m)  rms height (m)  4 x rms over sqrt(fetch)\n");
    for (const float from : {0.1f, 1.0f, 3.0f, 6.0f, 11.5f}) {
        const float x = c.x - h.x + from;
        const float rms = lineRms(waves, {x, c.y - 9.0f}, {x, c.y + 9.0f}, height);
        const float run = basin.fetch({x, c.y});
        std::printf("%9.2f  %14.4f  %.4f\n", double(run), double(rms), double(4.0f * rms / std::sqrt(run)));
        CHECK(rms > before * 0.9f, "the waves do not grow with the fetch: %.4f m at %.2f m, %.4f before", double(rms),
              double(run), double(before));
        if (from == 0.1f) first = rms;
        before = rms;
        last = rms;
    }
    CHECK(first < 0.25f * last, "a strip of calm water along the wall the wind comes over: %.4f m against %.4f m",
          double(first), double(last));

    // A lee: the wind's run starts that far from the wall it comes over, and the longest is that much shorter.
    WaterDesc sheltered = desc;
    sheltered.lee = 1.5f;
    const Waves lee(sheltered, {.cascades = 4, .resolution = 32});
    CHECK(lee.basin().fetch({c.x - h.x + 1.4f, c.y}) == 0.0f &&
              std::abs(lee.basin().fetch({c.x - h.x + 2.5f, c.y}) - (2.5f / wind.x - 1.5f)) < 1e-3f &&
              std::abs(lee.basin().longestFetch - (chord - 1.5f)) < 0.01f,
          "a lee of 1.5 m: %.3f m at 1.4 m from the wall, %.3f m at 2.5 m, %.3f m the longest",
          double(lee.basin().fetch({c.x - h.x + 1.4f, c.y})), double(lee.basin().fetch({c.x - h.x + 2.5f, c.y})),
          double(lee.basin().longestFetch));

    // A sea is not a basin: the same waves as from its sea state.
    WaterDesc sea;
    sea.sea = breeze();
    const Waves open(sea, {.cascades = 2, .resolution = 32});
    const Waves plain(sea.sea, {.cascades = 2, .resolution = 32});
    CHECK(!open.basin().active && open.patchLength(0) == plain.patchLength(0) &&
              open.spectrum(1)[37].amplitude == plain.spectrum(1)[37].amplitude,
          "a sea's waves are its sea state's");
}

// A basin's patches would repeat in plain view (its chop is short and even): its field is three reads of each patch
// blended by a noise that does not repeat, so the water one patch along is another, and as high. A sea's repeats.
QUENCH_TEST(water_basin_does_not_repeat) {
    WaterDesc desc = squallPool(0.0f);
    desc.sea.windDirection = {1.0f, 0.0f}; // the same fetch all along z
    const WaveSettings settings{.cascades = 4, .resolution = 64};
    const Waves basin(desc, settings);
    const float patch = basin.patchLength(0);
    std::printf("basin: peak %.3f m, first patch %.2f m (%.1f peak waves), %d of %d cascades drawn\n",
                double(basin.peakLength()), double(patch), double(patch / basin.peakLength()), basin.drawnCascades(),
                basin.cascades());
    CHECK(basin.drawnCascades() == 3, "the pool's waves are in its first three cascades: %d drawn",
          basin.drawnCascades());
    CHECK(patch > 10.0f * basin.peakLength() && patch < 2.0f * 2.0f * desc.halfExtent.y,
          "the first patch holds the dominant waves: %.2f m for waves of %.3f m", double(patch),
          double(basin.peakLength()));
    // The height here and a patch along z, over the middle of the pool.
    const auto correlation = [&](const Waves& waves, glm::vec2 from, float shift) {
        Surface surface;
        surface.evaluate(waves, 17.0, waves.cascades(), waves.resolution());
        double ab = 0.0, aa = 0.0, bb = 0.0;
        for (int j = 0; j < 40; ++j) {
            for (int i = 0; i < 40; ++i) {
                const glm::vec2 p = from + glm::vec2(float(i), float(j)) * 0.071f;
                const double a = surface.displacement(p).y, b = surface.displacement(p + glm::vec2(0.0f, shift)).y;
                ab += a * b;
                aa += a * a;
                bb += b * b;
            }
        }
        return std::pair{float(ab / std::sqrt(aa * bb)), float(std::sqrt(bb / aa))};
    };
    const glm::vec2 from = desc.centre + glm::vec2(1.0f, -4.5f);
    const auto [repeat, ratio] = correlation(basin, from, patch);
    std::printf("the heights a patch apart: correlation %.3f, rms ratio %.3f\n", double(repeat), double(ratio));
    CHECK(repeat < 0.6f, "the water a patch along is the same water: correlation %.3f", double(repeat));
    CHECK(ratio > 0.8f && ratio < 1.25f, "a patch along the waves are %.3f times as high", double(ratio));

    WaterDesc sea;
    sea.sea = desc.sea;
    const Waves open(sea, settings);
    // A sea's widest patch, which holds most of its height, repeats (the others are not whole parts of it).
    const float same = correlation(open, from, open.patchLength(0)).first;
    std::printf("a sea's heights a patch apart: correlation %.4f\n", double(same));
    CHECK(same > 0.95f, "a sea's patches repeat: correlation %.4f", double(same));
}

// A wall sends back the waves that run into it, seen as the waves at the place's mirror image behind it. At a wall
// that sends back all of them, against a wind straight at it, the surface meets the wall level (no slope across it),
// the water does not move through it, and it rises and falls about twice as high as the open water's waves: the
// crests of standing waves. The wall the wind blows away from sends back little.
QUENCH_TEST(water_basin_walls) {
    WaterDesc desc = squallPool(1.0f);
    desc.sea.windDirection = {1.0f, 0.0f};
    desc.sea.alignment = 1.0f;
    const WaveSettings settings{.cascades = 4, .resolution = 64};
    const Waves walled(desc, settings);
    desc.wallReflection = 0.0f;
    const Waves open(desc, settings);
    const Basin& basin = walled.basin();
    for (int k = 0; k < kMaxCascades - 1; ++k) {
        std::printf("cascade %d: the walls send back %.3f (+x) %.3f (-x) %.3f (+z) %.3f (-z); echo %.3f 1/m\n", k,
                    double(basin.walls[0][std::size_t(k)]), double(basin.walls[1][std::size_t(k)]),
                    double(basin.walls[2][std::size_t(k)]), double(basin.walls[3][std::size_t(k)]),
                    double(basin.echo[std::size_t(k)]));
        CHECK(basin.walls[0][std::size_t(k)] > 0.85f && basin.walls[1][std::size_t(k)] < 0.4f,
              "cascade %d: the downwind wall sends back %.3f, the upwind one %.3f", k,
              double(basin.walls[0][std::size_t(k)]), double(basin.walls[1][std::size_t(k)]));
    }
    CHECK(open.basin().walls[0][3] == 0.0f, "banks send nothing back");

    const glm::vec2 c = desc.centre, h = desc.halfExtent;
    const glm::vec2 a{c.x + h.x, c.y - 6.0f}, b{c.x + h.x, c.y + 6.0f}; // along the downwind wall
    const auto height = [](const Surface& s, glm::vec2 p) { return s.height(p); };
    const auto across = [](const Surface& s, glm::vec2 p) {
        const glm::vec3 n = s.normal(p);
        return -n.x / n.y;
    };
    const auto through = [](const Surface& s, glm::vec2 p) { return s.displacement(p).x; };
    const float risen = lineRms(walled, a, b, height) / lineRms(open, a, b, height);
    const float slope = lineRms(walled, a, b, across) / lineRms(open, a, b, across);
    const float moved = lineRms(walled, a, b, through) / lineRms(open, a, b, through);
    std::printf("at the downwind wall, walled over open: height %.3f, slope across %.3f, motion through %.3f\n",
                double(risen), double(slope), double(moved));
    // About twice; the side walls' waves, which the dominant ones carry far, add a little.
    CHECK(risen > 1.6f && risen < 2.15f, "the water at the wall rises %.3f times as high", double(risen));
    CHECK(slope < 0.3f, "the slope across the wall is %.3f of the open water's", double(slope));
    CHECK(moved < 0.3f, "the motion through the wall is %.3f of the open water's", double(moved));

    // Away from the wall what it sent back fades: the short waves' within a few metres.
    const glm::vec2 a5 = a - glm::vec2(5.0f, 0.0f), b5 = b - glm::vec2(5.0f, 0.0f);
    const float away = lineRms(walled, a5, b5, across) / lineRms(open, a5, b5, across);
    std::printf("5 m from it, the slope across: %.3f of the open water's\n", double(away));
    CHECK(away > 0.75f && away < 1.6f, "5 m from the wall the slopes are %.3f of the open water's", double(away));
}

// The slosh of a basin (WaterDesc::gustiness): the gusts' pressure rocks the whole basin, so its waves are on the
// water everywhere, the lee of the wall the wind comes over included, and run every way alike; the wind's own chop
// is the part that follows a gust. Without gustiness there is none, and the basin is as it was.
QUENCH_TEST(water_basin_slosh) {
    WaterDesc desc = squallPool(0.9f);
    desc.sea.windSpeed = 21.0f;
    desc.lee = 0.5f;
    const WaveSettings settings{.cascades = 4, .resolution = 64};
    const Waves still(desc, settings);
    desc.gustiness = 0.3f;
    const Waves rocked(desc, settings);
    const Basin& basin = rocked.basin();
    std::printf("slosh: %.3f m high, its waves %.2f m long; the sea %.3f m with it, %.3f m without; patches %.2f "
                "and %.2f m; gusts take %.2f %.2f %.2f %.2f of the cascades\n",
                double(basin.sloshHeight), double(basin.sloshLength), double(rocked.significantHeight()),
                double(still.significantHeight()), double(rocked.patchLength(0)), double(still.patchLength(0)),
                double(basin.gusts[0]), double(basin.gusts[1]), double(basin.gusts[2]), double(basin.gusts[3]));
    CHECK(still.basin().sloshHeight == 0.0f, "no slosh without gustiness");
    CHECK(basin.sloshHeight > 0.04f && basin.sloshHeight < 0.12f, "the slosh is %.3f m high",
          double(basin.sloshHeight));
    CHECK(std::abs(basin.sloshLength - 0.2f * 2.0f * desc.halfExtent.x) < 1e-3f, "the slosh's waves are %.3f m long",
          double(basin.sloshLength));
    CHECK(rocked.patchLength(0) > 6.0f * basin.sloshLength && rocked.patchLength(0) < 4.0f * desc.halfExtent.y,
          "the first patch, %.2f m, holds the slosh's waves", double(rocked.patchLength(0)));
    // The slosh is the first cascade's, the wind's chop the others': the chop follows a gust.
    CHECK(basin.gusts[0] < 0.5f && basin.gusts[1] > 0.8f && basin.gusts[2] > 0.8f,
          "gusts take %.2f of the first cascade and %.2f, %.2f of the next", double(basin.gusts[0]),
          double(basin.gusts[1]), double(basin.gusts[2]));
    CHECK(still.basin().gusts[0] > 0.99f, "without a slosh every wave is the wind's");
    // It runs every way: each wall gets about half of its energy, where the chop's goes to the downwind wall.
    CHECK(basin.walls[0][0] > 0.5f && basin.walls[1][0] > 0.5f && basin.walls[2][0] > 0.5f && basin.walls[3][0] > 0.5f,
          "the walls send back %.2f %.2f %.2f %.2f of the first cascade", double(basin.walls[0][0]),
          double(basin.walls[1][0]), double(basin.walls[2][0]), double(basin.walls[3][0]));
    CHECK(still.basin().walls[1][0] < 0.4f, "the chop alone hardly runs upwind: %.2f",
          double(still.basin().walls[1][0]));

    // In the lee of the wall the wind comes over (30 cm from it) and near the wall it blows at, away from the side
    // walls.
    const glm::vec2 c = desc.centre, h = desc.halfExtent;
    const auto height = [](const Surface& s, glm::vec2 p) { return s.height(p); };
    const glm::vec2 leeA{c.x - h.x + 0.3f, c.y - 3.0f}, leeB{c.x - h.x + 0.3f, c.y + 3.0f};
    const glm::vec2 farA{c.x + h.x - 1.5f, c.y - 3.0f}, farB{c.x + h.x - 1.5f, c.y + 3.0f};
    const float leeStill = lineRms(still, leeA, leeB, height), leeRocked = lineRms(rocked, leeA, leeB, height);
    const float farRocked = lineRms(rocked, farA, farB, height);
    std::printf("root mean square height in the lee: %.4f m without the slosh, %.4f m with it; near the far wall "
                "%.4f m\n",
                double(leeStill), double(leeRocked), double(farRocked));
    CHECK(leeStill < 0.002f, "the lee without a slosh is calm: %.4f m", double(leeStill));
    CHECK(leeRocked > 0.008f, "the slosh reaches the lee: %.4f m", double(leeRocked));
    CHECK(leeRocked > 0.4f * farRocked, "the lee, %.4f m, is rocked as the far side, %.4f m", double(leeRocked),
          double(farRocked));

    // On a middle line of the basin neither wall's waves are left (the other wall takes over there): no seam.
    std::array<Basin::Echo, 3> echoes{};
    CHECK(basin.echoes({c.x - 0.001f, c.y + 4.0f}, echoes) == 3, "a basin with walls has echoes");
    CHECK(echoes[0].weight[0] < 1e-3f, "the wall across x leaves %.4f on the middle line", double(echoes[0].weight[0]));
    CHECK(basin.echoes({c.x + h.x - 0.5f, c.y + 4.0f}, echoes) == 3 && echoes[0].weight[0] > 0.3f,
          "near a wall its waves are there: %.3f", double(echoes[0].weight[0]));
}

// The build-up of a basin (WaterDesc::buildUp): its chop is the sea of a fetch that many times longer, higher by
// about the root of it and with longer dominant waves, at every place by the run to it; 1 leaves the basin as it
// was. And the cat's paws (WaterDesc::gustiness): the ripples follow them, the chop's dominant waves hardly, the
// slosh not at all.
QUENCH_TEST(water_basin_build_up) {
    WaterDesc desc = squallPool(0.9f);
    desc.sea.windSpeed = 21.0f;
    desc.lee = 0.5f;
    const WaveSettings settings{.cascades = 4, .resolution = 64};
    const Waves plain(desc, settings);
    desc.buildUp = 4.0f;
    const Waves built(desc, settings);
    std::printf("chop: %.3f m high, its peak %.3f m and %.2f s; built up 4 times %.3f m, %.3f m and %.2f s\n",
                double(plain.significantHeight()), double(plain.peakLength()), double(plain.peakPeriod()),
                double(built.significantHeight()), double(built.peakLength()), double(built.peakPeriod()));
    CHECK(plain.basin().buildUp == 1.0f && plain.sea().fetch == plain.basin().longestFetch, "no build-up by default");
    CHECK(built.basin().longestFetch == plain.basin().longestFetch, "the basin's own fetch stays %.2f m",
          double(built.basin().longestFetch));
    CHECK(std::abs(built.sea().fetch - 4.0f * built.basin().longestFetch) < 1e-3f, "drawn for a fetch of %.2f m",
          double(built.sea().fetch));
    const float higher = built.significantHeight() / plain.significantHeight();
    const float longer = built.peakLength() / plain.peakLength();
    CHECK(higher > 1.6f && higher < 2.4f, "the chop is %.2f times as high", double(higher));
    CHECK(longer > 2.0f && longer < 3.0f, "its dominant waves are %.2f times as long", double(longer));
    // The lee is still calm and the chop still grows across the basin.
    const glm::vec2 c = desc.centre, h = desc.halfExtent;
    const auto height = [](const Surface& s, glm::vec2 p) { return s.height(p); };
    const float lee = lineRms(built, {c.x - h.x + 0.3f, c.y - 3.0f}, {c.x - h.x + 0.3f, c.y + 3.0f}, height);
    const float far = lineRms(built, {c.x + h.x - 3.0f, c.y - 3.0f}, {c.x + h.x - 3.0f, c.y + 3.0f}, height);
    std::printf("root mean square height in the lee %.4f m, 3 m before the far wall %.4f m\n", double(lee),
                double(far));
    CHECK(lee < 0.25f * far, "the lee, %.4f m, is calmer than the far side, %.4f m", double(lee), double(far));

    CHECK(built.basin().pawSize == 0.0f && built.basin().paws[2] == 0.0f, "no cat's paws without gustiness");
    desc.gustiness = 0.3f;
    const Waves gusty(desc, settings);
    const Basin& basin = gusty.basin();
    std::printf("cat's paws: %.2f m wide, strength %.2f; the cascades follow them by %.2f %.2f %.2f %.2f\n",
                double(basin.pawSize), double(basin.pawStrength), double(basin.paws[0]), double(basin.paws[1]),
                double(basin.paws[2]), double(basin.paws[3]));
    CHECK(std::abs(basin.pawSize - 0.3f * 2.0f * desc.halfExtent.x) < 1e-3f, "the paws are %.2f m wide",
          double(basin.pawSize));
    CHECK(basin.pawStrength > 0.85f && basin.pawStrength <= 1.0f, "their strength is %.2f", double(basin.pawStrength));
    CHECK(basin.paws[0] < 0.1f, "the slosh's cascade follows a paw by %.2f", double(basin.paws[0]));
    CHECK(basin.paws[1] > 0.02f && basin.paws[1] < 0.5f, "the chop's dominant waves follow by %.2f",
          double(basin.paws[1]));
    CHECK(basin.paws[2] > 0.6f && basin.paws[3] > 0.9f, "the ripples follow by %.2f and %.2f", double(basin.paws[2]),
          double(basin.paws[3]));
    for (int k = 0; k < 4; ++k)
        CHECK(basin.paws[std::size_t(k)] <= basin.gusts[std::size_t(k)] + 1e-6f,
              "a cascade follows a paw no more than a gust");
}

// The stir of a basin (WaterDesc::stir): waves of about 30 cm that run every way and are everywhere, the lee
// included, whatever the wind. On a calm day the wind's chop is millimetres long, and only the stir has the
// decimetre waves whose curvature gathers the sun on a pool's floor (the caustics take waves longer than about a
// twentieth of the depth). Without a stir the basin is as it was.
QUENCH_TEST(water_basin_stir) {
    WaterDesc desc = squallPool(0.9f);
    desc.sea.windSpeed = 2.0f;
    desc.lee = 0.5f;
    const WaveSettings settings{.cascades = 4, .resolution = 64};
    const Waves still(desc, settings);
    desc.stir = 0.008f;
    const Waves stirred(desc, settings);
    const Basin& basin = stirred.basin();
    // The curvature of the waves longer than 18 cm (the caustics' at a pool's depth), from the modes.
    const auto curvature = [](const Waves& waves) {
        double sum = 0.0;
        for (int c = 0; c < waves.cascades(); ++c) {
            for (const shader::QuenchWaveMode& m : waves.spectrum(c)) {
                const double k2 = double(m.wave.x) * m.wave.x + double(m.wave.y) * m.wave.y;
                if (k2 < 35.0 * 35.0) {
                    sum += (double(m.amplitude.x) * m.amplitude.x + double(m.amplitude.y) * m.amplitude.y) * k2 * k2;
                }
            }
        }
        return float(std::sqrt(2.0 * sum));
    };
    const float bentStill = curvature(still), bentStirred = curvature(stirred);
    const float expected = std::hypot(still.significantHeight(), desc.stir);
    // The cascade whose band holds the stir's dominant waves (kWavesAcross and more of them across its patch).
    std::size_t at = 0;
    for (int c = 1; c < stirred.cascades(); ++c) {
        if (stirred.patchLength(c) / kWavesAcross >= basin.stirLength) at = std::size_t(c);
    }
    std::printf("stir: %.3f m high, its waves %.2f m long, in cascade %d of a first patch of %.2f m (%.2f m without "
                "it); the water %.4f m with it, %.4f m without; the curvature of the waves over 18 cm %.3f /m with "
                "it, %.3f /m without; gusts take %.2f of its cascade\n",
                double(basin.stirHeight), double(basin.stirLength), int(at), double(stirred.patchLength(0)),
                double(still.patchLength(0)), double(stirred.significantHeight()), double(still.significantHeight()),
                double(bentStirred), double(bentStill), double(basin.gusts[at]));
    CHECK(still.basin().stirHeight == 0.0f && still.basin().stirLength == 0.0f, "no stir by default");
    CHECK(basin.stirHeight == desc.stir && std::abs(basin.stirLength - 0.3f) < 1e-6f, "the stir is %.3f m, %.2f m long",
          double(basin.stirHeight), double(basin.stirLength));
    CHECK(stirred.patchLength(0) >= 16.0f * basin.stirLength - 1e-3f,
          "the first patch, %.2f m, holds 16 of the stir's waves, so that their repeats do not show",
          double(stirred.patchLength(0)));
    CHECK(std::abs(stirred.significantHeight() - expected) < 0.2f * expected,
          "the water's height %.4f m adds the stir's to the chop's (%.4f m)", double(stirred.significantHeight()),
          double(expected));
    CHECK(bentStill < 0.05f, "a calm day's chop has no decimetre waves: %.3f /m", double(bentStill));
    CHECK(bentStirred > 0.4f && bentStirred < 2.0f, "the stir's decimetre waves bend %.3f /m", double(bentStirred));
    // The wind did not raise it: a gust does not change it.
    CHECK(basin.gusts[at] < 0.3f, "gusts take %.2f of the cascade that holds the stir", double(basin.gusts[at]));
    // It runs every way: each wall gets about half of its energy.
    CHECK(basin.walls[0][at] > 0.5f && basin.walls[1][at] > 0.5f && basin.walls[2][at] > 0.5f &&
              basin.walls[3][at] > 0.5f,
          "the walls send back %.2f %.2f %.2f %.2f of the stir's cascade", double(basin.walls[0][at]),
          double(basin.walls[1][at]), double(basin.walls[2][at]), double(basin.walls[3][at]));
    // In the lee of the wall the wind comes over (30 cm from it), where a calm day's chop has not started.
    const glm::vec2 c = desc.centre, h = desc.halfExtent;
    const auto height = [](const Surface& s, glm::vec2 p) { return s.height(p); };
    const glm::vec2 leeA{c.x - h.x + 0.3f, c.y - 3.0f}, leeB{c.x - h.x + 0.3f, c.y + 3.0f};
    const float leeStill = lineRms(still, leeA, leeB, height), leeStirred = lineRms(stirred, leeA, leeB, height);
    std::printf("root mean square height in the lee: %.5f m without the stir, %.5f m with it\n", double(leeStill),
                double(leeStirred));
    CHECK(leeStirred > 0.0012f && leeStirred > 4.0f * leeStill, "the stir reaches the lee: %.5f m (%.5f m without)",
          double(leeStirred), double(leeStill));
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
