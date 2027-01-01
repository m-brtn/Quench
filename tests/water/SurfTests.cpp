#include "Test.h"

#include <quench/water/Surf.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace quench;
using namespace quench::water;

namespace {

SeaState seaToward(float speed, float degrees = 0.0f, float swell = 0.0f) {
    SeaState s;
    s.windSpeed = speed;
    s.windDirection = {std::cos(glm::radians(degrees)), std::sin(glm::radians(degrees))};
    s.fetch = 120000.0f;
    s.swellHeight = swell;
    s.swellPeriod = 9.0f;
    s.swellDirection = s.windDirection;
    return s;
}

// A straight shore along z: land from x = 0 on, water before it that gets deeper by `slope` down to `deep`.
SurfDesc shore(float slope, float deep = 7.0f) {
    SurfDesc desc;
    desc.depth = [=](glm::vec2 p) { return std::clamp(-p.x * slope, -6.0f, deep); };
    desc.reach = 150.0f;
    return desc;
}

struct Run {
    std::vector<SurfBlow> blows;
    std::vector<float> peaks; // of the run-up at the places near the camera, one per crest (m)
    float wave = 0.0f;        // the sea's height there
    float wet = 0.0f, white = 0.0f;
    std::size_t places = 0;
};

Run run(const SurfDesc& desc, const SeaState& sea, double seconds, double step = 1.0 / 60.0,
        glm::vec3 camera = {-20.0f, 4.0f, 0.0f}, const ShelterField& field = {}) {
    const Waves waves(sea, {.cascades = 2, .resolution = 64});
    Surface surface;
    Surf surf(desc);
    Run out;
    struct Crest {
        float top = 0.0f;
        bool up = false;
    };
    std::vector<Crest> crests;
    for (double t = 0.0; t <= seconds; t += step) {
        surface.evaluate(waves, 10.0 + t);
        surface.setShelter(field);
        surf.update(waves, surface, camera);
        out.blows.insert(out.blows.end(), surf.blows().begin(), surf.blows().end());
        const auto places = surf.places();
        crests.resize(places.size());
        for (std::size_t i = 0; i < places.size(); ++i) {
            Crest& c = crests[i];
            if (places[i].runup > 0.0f) {
                c.up = true;
                c.top = std::max(c.top, places[i].runup);
            } else if (c.up) {
                out.peaks.push_back(c.top);
                c = {};
            }
        }
    }
    out.places = surf.places().size();
    for (const SurfPlace& p : surf.places()) {
        out.wave = std::max(out.wave, p.wave);
        out.wet = std::max(out.wet, p.wet);
        out.white = std::max(out.white, p.white);
    }
    std::ranges::sort(out.peaks);
    return out;
}

// What two in a hundred crests climb over (m).
float highest2(const Run& r) {
    return r.peaks.empty() ? 0.0f : r.peaks[std::min(r.peaks.size() - 1, std::size_t(0.98 * double(r.peaks.size())))];
}

float meanSpeed(const Run& r) {
    float sum = 0.0f;
    for (const SurfBlow& b : r.blows) sum += b.speed;
    return r.blows.empty() ? 0.0f : sum / float(r.blows.size());
}

} // namespace

// Blows come from the surface: none without waves, and none while its time stands still, however often it is looked at.
QUENCH_TEST(water_surf_has_no_timer) {
    const SurfDesc desc = shore(3.0f);
    const Run calm = run(desc, seaToward(0.0f), 30.0);
    CHECK(calm.places > 20, "a cliff has places");
    CHECK(calm.blows.empty(), "a flat sea strikes nothing");
    CHECK(calm.wet < 0.1f && calm.white == 0.0f, "nor does it wet the stone or whiten");

    const Waves waves(seaToward(16.0f), {.cascades = 2, .resolution = 64});
    Surface surface;
    Surf surf(desc);
    std::uint32_t before = 0;
    for (int i = 0; i < 1200; ++i) {
        // Ten seconds of the sea, then ten in which its time stands, then it goes on.
        const double t = i < 600 ? i / 60.0 : i < 1000 ? 10.0 : 10.0 + (i - 1000) / 60.0;
        surface.evaluate(waves, t);
        surf.update(waves, surface, {-20.0f, 4.0f, 0.0f});
        if (i == 600) before = surf.count();
        if (i > 600 && i < 1000) CHECK(surf.blows().empty() && surf.count() == before, "no blow in a sea that stands");
    }
    CHECK(before > 10, "a gale strikes the cliff");
    CHECK(surf.count() > before, "and goes on with the sea's time");
}

// Each blow is a crest that comes at the stone there: the surface in front of it rises, and it is thrown up and back.
QUENCH_TEST(water_surf_strikes_where_a_crest_comes) {
    const SurfDesc desc = shore(3.0f);
    const SeaState sea = seaToward(15.0f);
    const Waves waves(sea, {.cascades = 2, .resolution = 64});
    const Run gale = run(desc, sea, 60.0);
    CHECK(gale.blows.size() > 60, "a minute of a gale has many blows");
    Surface now, later;
    int rising = 0;
    for (const SurfBlow& b : gale.blows) {
        const glm::vec2 p = glm::vec2(b.position.x, b.position.z) + b.out * 1.5f;
        now.evaluate(waves, b.time - 0.1);
        later.evaluate(waves, b.time);
        rising += int(later.displacement(p).y > now.displacement(p).y);
        CHECK(std::abs(b.position.x) < 0.4f, "on the waterline");
        CHECK(b.out.x < -0.95f, "out of the stone, to the sea");
        CHECK(b.way.y > 0.8f && std::abs(glm::length(b.way) - 1.0f) < 1e-3f, "up");
        CHECK(b.speed > 2.0f && b.speed < 22.0f && b.volume > 0.0f && b.halfLength > 0.5f, "within what water does");
    }
    CHECK(rising == int(gale.blows.size()), "the surface rises at every blow");
    // The same shore in front of waves that leave it, and with waves that run along it.
    const Run leaving = run(desc, seaToward(15.0f, 180.0f), 60.0);
    const Run along = run(desc, seaToward(15.0f, 90.0f), 60.0);
    std::printf("  blows: %zu head on (%.1f m/s), %zu along (%.1f m/s), %zu leaving (%.1f m/s)\n", gale.blows.size(),
                double(meanSpeed(gale)), along.blows.size(), double(meanSpeed(along)), leaving.blows.size(),
                double(meanSpeed(leaving)));
    CHECK(leaving.blows.size() * 8 < gale.blows.size(), "waves that leave a shore hardly strike it");
    CHECK(along.blows.size() < gale.blows.size(), "waves that run along it strike it less");
}

// It rises with the sea, and a lee takes it away.
QUENCH_TEST(water_surf_follows_the_sea) {
    const SurfDesc desc = shore(3.0f);
    const Run breeze = run(desc, seaToward(6.0f), 60.0), fresh = run(desc, seaToward(11.0f), 60.0),
              storm = run(desc, seaToward(20.0f), 60.0);
    std::printf("  height %.2f %.2f %.2f m, mean speed %.1f %.1f %.1f m/s, white %.2f %.2f %.2f\n", double(breeze.wave),
                double(fresh.wave), double(storm.wave), double(meanSpeed(breeze)), double(meanSpeed(fresh)),
                double(meanSpeed(storm)), double(breeze.white), double(fresh.white), double(storm.white));
    CHECK(breeze.wave < fresh.wave && fresh.wave < storm.wave, "the sea at the stone");
    CHECK(meanSpeed(breeze) < meanSpeed(fresh) && meanSpeed(fresh) < meanSpeed(storm), "the blows");
    CHECK(breeze.white < fresh.white && fresh.white <= storm.white, "the white water");
    CHECK(breeze.wet < fresh.wet && fresh.wet < storm.wet, "the wet stone");

    // A field that lets a tenth of the waves through.
    ShelterMaps maps;
    maps.resolution = 2;
    maps.count = 1;
    maps.places[0] = {0.0f, 0.0f, 1.0f / 4000.0f, 1.0f};
    maps.texels.assign(16, std::uint8_t(std::lround(0.1f * 255.0f / QUENCH_WATER_SHELTER_TOP)));
    ShelterField field;
    field.maps = std::make_shared<const ShelterMaps>(maps);
    const Run lee = run(desc, seaToward(11.0f), 60.0, 1.0 / 60.0, {-20.0f, 4.0f, 0.0f}, field);
    CHECK(lee.blows.empty(), "nothing strikes in a lee");
    std::printf("  in the lee: height %.2f m, wet to %.2f m, white %.3f\n", double(lee.wave), double(lee.wet),
                double(lee.white));
    CHECK(lee.white < 0.05f && lee.wet < 0.6f, "and the water's edge stays quiet");
}

// The run-up against what is published for rock armour and smooth steep faces: two in a hundred climb to some 1.3 to 2
// times the sea's height on a mound of rubble, up to 3 times on a smooth one (van der Meer and Stam 1992, EurOtop).
QUENCH_TEST(water_surf_climbs_as_measured) {
    SurfDesc mound = shore(0.67f, 8.0f), wall = shore(8.0f, 8.0f);
    mound.reflects = 0.35f;
    for (const float wind : {9.0f, 14.0f}) {
        const Run rubble = run(mound, seaToward(wind), 240.0, 1.0 / 30.0),
                  face = run(wall, seaToward(wind), 240.0, 1.0 / 30.0);
        const float onRubble = highest2(rubble) / rubble.wave, onFace = highest2(face) / face.wave;
        std::printf("  sea %.2f m: two in a hundred climb %.2f of it on rubble, %.2f on a wall\n", double(rubble.wave),
                    double(onRubble), double(onFace));
        CHECK(onRubble > 1.1f && onRubble < 2.1f, "on rubble");
        CHECK(onFace > 1.4f && onFace < 3.0f, "on a wall");
        CHECK(onFace > onRubble, "higher on a wall");
    }
}

// Beaches are the washes', and a game without steep shores pays for the look at the ground alone.
QUENCH_TEST(water_surf_leaves_beaches_alone) {
    CHECK(run(shore(0.08f), seaToward(15.0f), 10.0).places == 0, "a beach has no places");
    int asked = 0;
    SurfDesc desc = shore(3.0f);
    const auto depth = desc.depth;
    desc.depth = [&](glm::vec2 p) {
        ++asked;
        return depth(p);
    };
    const Waves waves(seaToward(12.0f), {.cascades = 2, .resolution = 64});
    Surface surface;
    Surf surf(desc);
    surface.evaluate(waves, 1.0);
    surf.update(waves, surface, {-20.0f, 4.0f, 0.0f});
    const int first = asked;
    CHECK(first > 0, "the first update looks at the ground");
    for (int i = 0; i < 100; ++i) {
        surface.evaluate(waves, 1.0 + i / 60.0);
        surf.update(waves, surface, {-20.0f, 4.0f, 0.0f});
    }
    CHECK(asked == first, "and no other, with the camera where it was");
    // A camera that runs along the shore asks for the new ground in portions.
    int most = 0;
    for (int i = 0; i < 600; ++i) {
        const int before = asked;
        surface.evaluate(waves, 3.0 + i / 60.0);
        surf.update(waves, surface, {-20.0f, 4.0f, 0.4f * float(i)});
        most = std::max(most, asked - before);
    }
    std::printf("  ground: %d questions at first, at most %d in a later update\n", first, most);
    CHECK(most < 2500, "in portions");
    Surf none;
    none.update(waves, surface, glm::vec3(0.0f));
    CHECK(none.places().empty() && none.blows().empty(), "without a coast there is nothing");
}

// The same run twice, and at another frame rate about the same.
QUENCH_TEST(water_surf_is_deterministic) {
    const SurfDesc desc = shore(1.5f);
    const Run a = run(desc, seaToward(13.0f), 40.0), b = run(desc, seaToward(13.0f), 40.0);
    bool same = a.blows.size() == b.blows.size();
    for (std::size_t i = 0; same && i < a.blows.size(); ++i)
        same = a.blows[i].time == b.blows[i].time && a.blows[i].position == b.blows[i].position &&
               a.blows[i].speed == b.blows[i].speed && a.blows[i].serial == std::uint32_t(i + 1);
    CHECK(same, "the same steps give the same blows");
    const Run slow = run(desc, seaToward(13.0f), 40.0, 1.0 / 30.0),
              fast = run(desc, seaToward(13.0f), 40.0, 1.0 / 120.0);
    const float counts = float(slow.blows.size()) / float(std::max<std::size_t>(fast.blows.size(), 1));
    std::printf("  blows at 30, 60 and 120 frames a second: %zu %zu %zu, mean speed %.2f %.2f %.2f\n",
                slow.blows.size(), a.blows.size(), fast.blows.size(), double(meanSpeed(slow)), double(meanSpeed(a)),
                double(meanSpeed(fast)));
    CHECK(counts > 0.75f && counts < 1.35f, "about as many at any frame rate");
    CHECK(std::abs(meanSpeed(slow) / meanSpeed(fast) - 1.0f) < 0.15f, "and about as hard");
}

// Breakwaters and quays come from the shelter's list, a pier on piles has no face, and the budget holds.
QUENCH_TEST(water_surf_finds_walls) {
    SurfDesc desc;
    desc.reach = 200.0f;
    desc.barriers.push_back(
        {.from = {0.0f, -60.0f}, .to = {0.0f, 60.0f}, .width = 6.0f, .lets = 0.1f, .reflects = 0.4f});
    desc.barriers.push_back(
        {.from = {80.0f, -60.0f}, .to = {80.0f, 60.0f}, .width = 6.0f, .lets = 0.0f, .reflects = 0.9f});
    desc.barriers.push_back({.from = {-80.0f, -60.0f}, .to = {-80.0f, 60.0f}, .width = 4.0f, .lets = 0.9f});
    const Waves waves(seaToward(18.0f), {.cascades = 2, .resolution = 64});
    Surface surface;
    Surf surf(desc);
    std::size_t blows = 0;
    for (int i = 0; i < 1800; ++i) {
        surface.evaluate(waves, i / 60.0);
        surf.update(waves, surface, {-20.0f, 4.0f, 0.0f});
        blows += surf.blows().size();
    }
    int mound = 0, quay = 0;
    for (const SurfPlace& p : surf.places()) {
        CHECK(p.position.x > -60.0f, "no place on a pier of piles");
        mound += int(std::abs(std::abs(p.position.x) - 3.0f) < 0.01f && p.upright < 0.3f);
        quay += int(std::abs(std::abs(p.position.x - 80.0f) - 3.0f) < 0.01f && p.upright > 0.9f);
    }
    std::printf("  %zu places, %zu blows in 30 s\n", surf.places().size(), blows);
    CHECK(mound > 40 && quay > 20, "both sides of the mound and of the quay");
    CHECK(float(blows) <= desc.blowsPerSecond * 31.0f, "no more blows than the budget has");
    CHECK(blows > 60, "and plenty in a storm");
    CHECK(surf.wetAt({-3.5f, 10.0f}) > 1.0f, "the mound is wet");
    CHECK(surf.wetAt({-30.0f, 10.0f}) == 0.0f, "the open water has no stone to wet");

    // A game describes its coast once, for the lee and for the surf.
    ShelterDesc coast;
    coast.resolution = 128;
    coast.addSquare({0.0f, 0.0f}, 400.0f, [](glm::vec2 p) { return std::clamp(-p.x * 2.0f, -6.0f, 7.0f); });
    const SurfDesc same = SurfDesc::of(coast);
    CHECK(std::abs(same.depth({-1.0f, 20.0f}) - 2.0f) < 0.6f, "the squares' depths");
    CHECK(same.depth({900.0f, 0.0f}) > 100.0f, "deep outside them");
}

// What a frame costs on the thread that calls it, in a gale with shores all around.
QUENCH_TEST(water_surf_cost) {
    SurfDesc desc;
    desc.depth = [](glm::vec2 p) {
        const glm::vec2 q = glm::abs(glm::fract(p / 120.0f) - 0.5f) * 120.0f;
        return (glm::length(q) - 22.0f) * 1.2f;
    };
    const Waves waves(seaToward(16.0f), {.cascades = 2, .resolution = 64});
    Surface surface;
    Surf surf(desc);
    surface.evaluate(waves, 0.0);
    const auto clock = [] { return std::chrono::steady_clock::now(); };
    const auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    const auto t0 = clock();
    surf.update(waves, surface, glm::vec3(0.0f, 6.0f, 0.0f));
    const auto t1 = clock();
    double sum = 0.0, most = 0.0;
    for (int i = 1; i <= 300; ++i) {
        surface.evaluate(waves, i / 60.0);
        const auto a = clock();
        surf.update(waves, surface, glm::vec3(0.25f * float(i), 6.0f, 0.0f));
        const double spent = ms(a, clock());
        sum += spent;
        most = std::max(most, spent);
    }
    std::printf("  %zu places: the first update %.2f ms, then %.3f ms (at most %.3f)\n", surf.places().size(),
                ms(t0, t1), sum / 300.0, most);
    CHECK(surf.places().size() > 300, "shores all around");
#ifdef NDEBUG
    CHECK(sum / 300.0 < 1.0, "an update stays well under a millisecond");
#endif
}
