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

// Water is thrown as high as the field has it: some two of the wave's heights before deep water, where the wave runs up
// and down, and up to four where it breaks on the stone. So a small sea throws no tall water.
QUENCH_TEST(water_surf_throws_by_the_wave) {
    const SeaState sea = seaToward(14.0f);
    float means[2] = {};
    for (const bool deep : {true, false}) {
        SurfDesc desc = shore(3.0f);
        desc.depth = [deep](glm::vec2 p) { return std::clamp(-3.0f * p.x, -6.0f, deep ? 14.0f : 2.0f); };
        const Run r = run(desc, sea, 60.0);
        REQUIRE(r.blows.size() > 30, "blows: %zu", r.blows.size());
        float most = 0.0f;
        for (const SurfBlow& b : r.blows) {
            const float times = b.speed * b.speed / 19.62f / b.wave;
            most = std::max(most, times);
            means[deep ? 0 : 1] += times / float(r.blows.size());
        }
        std::printf("  before %s water: %.1f times the wave on the mean, %.1f at most\n", deep ? "deep" : "shallow",
                    double(means[deep ? 0 : 1]), double(most));
        CHECK(most < (deep ? 2.2f : 4.2f), "no higher than in the field: %.1f", double(most));
    }
    CHECK(means[1] > 1.2f * means[0], "a wave that breaks on the stone throws higher");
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

// The run-up against what EurOtop (2018) has for rubble that lets water in (equation 6.1), bare steep rock (5.6) and a
// wall (7.24), in two seas: what two waves in a hundred climb over, over the height of such a wave from its trough to
// its crest, and over the significant height of the sea. The second follows from the first where the heights of the
// waves spread as in a flume, where two in a hundred pass 1.4 times the significant one. In a short-crested wind sea
// they pass less.
QUENCH_TEST(water_surf_climbs_as_measured) {
    struct Shore {
        const char* name;
        float slope, reflects, ofWave, ofSea;
        std::vector<float> tops{}, heights{}; // per wave, from one rise through the level to the next
        struct Now {
            float low = 0.0f, high = 0.0f, top = 0.0f;
            bool over = true;
        };
        std::vector<Now> now{};
        float sea = 0.0f;
    };
    const auto share = [](std::vector<float>& of, double part) {
        std::ranges::sort(of);
        return of.empty() ? 0.0f : of[std::size_t(part * double(of.size() - 1))];
    };
    for (const SeaState& sea : {seaToward(14.0f), seaToward(9.0f, 0.0f, 2.0f)}) {
        std::vector<Shore> shores{{"rubble", 0.67f, 0.35f, 1.25f, 1.75f},
                                  {"rock", 1.0f, 0.5f, 1.7f, 2.4f},
                                  {"a wall", 8.0f, 0.5f, 1.3f, 1.8f}};
        std::vector<Surf> surfs;
        for (const Shore& s : shores) {
            SurfDesc desc = shore(s.slope, 9.0f);
            desc.reflects = s.reflects;
            surfs.emplace_back(desc);
        }
        const Waves waves(sea, {.cascades = 2, .resolution = 64});
        Surface surface;
        for (double t = 0.0; t < 240.0; t += 1.0 / 30.0) {
            surface.evaluate(waves, 10.0 + t);
            for (std::size_t k = 0; k < shores.size(); ++k) {
                Shore& s = shores[k];
                surfs[k].update(waves, surface, {-20.0f, 4.0f, 0.0f});
                const auto places = surfs[k].places();
                s.now.resize(places.size());
                for (std::size_t i = 0; i < places.size(); i += 4) {
                    const SurfPlace& p = places[i];
                    Shore::Now& n = s.now[i];
                    s.sea = std::max(s.sea, p.wave);
                    const glm::vec2 before = glm::vec2(p.position.x, p.position.z) + p.out * 1.5f;
                    const float height = surface.displacement(before, waves.shoals(p.depth)).y;
                    if (height > 0.0f && !n.over) {
                        if (n.high > 0.0f) {
                            s.heights.push_back(n.high - n.low);
                            s.tops.push_back(n.top);
                        }
                        n = {};
                    }
                    n.over = height > 0.0f || (n.over && height > -0.02f);
                    n.low = std::min(n.low, height);
                    n.high = std::max(n.high, height);
                    n.top = std::max(n.top, p.runup);
                }
            }
        }
        for (Shore& s : shores) {
            const float top = share(s.tops, 0.98), ofWave = top / share(s.heights, 0.98), ofSea = top / s.sea;
            std::printf(
                "  sea %.2f m on %s: two in a hundred of %zu waves climb %.2f of their height (published %.2f), %.2f "
                "of the sea's (%.2f), ten in a hundred %.2f, the highest %.2f\n",
                double(s.sea), s.name, s.tops.size(), double(ofWave), double(s.ofWave), double(ofSea), double(s.ofSea),
                double(share(s.tops, 0.9) / s.sea), double(s.tops.back() / s.sea));
            CHECK(s.tops.size() > 300, "enough waves");
            CHECK(std::abs(ofWave / s.ofWave - 1.0f) < 0.12f, "as high for its height as published");
            CHECK(ofSea > 0.72f * s.ofSea && ofSea < 1.1f * s.ofSea, "and for the sea's");
        }
    }
}

// Another sea from one frame to the next, and a lee that is taken away at once: the whole surface stands at another
// height, and that is no wave. Nothing is flung up by it, and the water climbs no higher than in the seas themselves.
QUENCH_TEST(water_surf_takes_no_jump_for_a_wave) {
    const SurfDesc desc = shore(3.0f);
    SeaState sea = seaToward(14.0f);
    const Run steady = run(desc, sea, 120.0, 1.0 / 30.0);
    float fastest = 0.0f;
    for (const SurfBlow& b : steady.blows) fastest = std::max(fastest, b.speed);
    REQUIRE(!steady.peaks.empty(), "waves");

    ShelterMaps maps;
    maps.resolution = 2;
    maps.count = 1;
    maps.places[0] = {0.0f, 0.0f, 1.0f / 4000.0f, 1.0f};
    maps.texels.assign(16, std::uint8_t(std::lround(0.05f * 255.0f / QUENCH_WATER_SHELTER_TOP)));
    ShelterField field;
    field.maps = std::make_shared<const ShelterMaps>(maps);

    for (const bool lees : {false, true}) {
        Surface surface;
        Surf surf(desc);
        Waves waves(sea, {.cascades = 2, .resolution = 64});
        float highest = 0.0f, hardest = 0.0f;
        int atOnce = 0;
        for (int i = 0; i < 30 * 60; ++i) {
            // Every two seconds the waves of another seed, or the lee over the same ones, there and gone again.
            const int turn = i / 60;
            const bool jumps = i > 0 && i % 60 == 0;
            if (jumps && !lees) {
                sea.seed = std::uint32_t(turn + 1);
                waves = Waves(sea, {.cascades = 2, .resolution = 64});
            }
            surface.evaluate(waves, 10.0 + i / 30.0);
            surface.setShelter(lees && turn % 2 == 0 ? field : ShelterField{});
            surf.update(waves, surface, {-20.0f, 4.0f, 0.0f});
            if (jumps) atOnce += int(surf.blows().size());
            for (const SurfBlow& b : surf.blows()) hardest = std::max(hardest, b.speed);
            for (const SurfPlace& p : surf.places()) highest = std::max(highest, p.runup);
        }
        std::printf("  30 %s: water up to %.2f m (%.2f m in a steady sea), blows up to %.1f m/s (%.1f), %d as it "
                    "jumps\n",
                    lees ? "changes of the lee" : "other seas", double(highest), double(steady.peaks.back()),
                    double(hardest), double(fastest), atOnce);
        CHECK(highest < 1.3f * steady.peaks.back(), "no run-up from a jump");
        CHECK(hardest < 1.2f * fastest, "no harder blow");
        // A lee that comes may cut off the top of a crest that was about to strike.
        CHECK(lees || atOnce == 0, "and none in the frame of the jump");
    }
}

// A wind that freshens with every frame makes another sea of each of them. Its crests strike and climb as those of a
// steady wind do.
QUENCH_TEST(water_surf_goes_on_while_the_sea_turns) {
    const SurfDesc desc = shore(3.0f);
    const auto most = [](const Run& r) { return r.peaks.empty() ? 0.0f : r.peaks.back(); };
    const Run steady = run(desc, seaToward(14.0f), 40.0, 1.0 / 30.0);
    Surface surface;
    Surf surf(desc);
    std::size_t blows = 0;
    float highest = 0.0f;
    for (int i = 0; i < 40 * 30; ++i) {
        const Waves waves(seaToward(13.0f + float(i) / 1200.0f), {.cascades = 2, .resolution = 64});
        surface.evaluate(waves, 10.0 + i / 30.0);
        surf.update(waves, surface, {-20.0f, 4.0f, 0.0f});
        blows += surf.blows().size();
        for (const SurfPlace& p : surf.places()) highest = std::max(highest, p.runup);
    }
    std::printf("  %zu blows and water up to %.2f m while the wind freshens, %zu and %.2f m in a steady one\n", blows,
                double(highest), steady.blows.size(), double(most(steady)));
    CHECK(2 * blows > steady.blows.size(), "crests strike");
    CHECK(highest > 0.6f * most(steady) && highest < 1.3f * most(steady), "and climb as in a steady sea");
}

// A shelter's field holds the chop that a wall sends back, on top of the waves that come. They climb no higher for it.
QUENCH_TEST(water_surf_climbs_by_the_waves_that_come) {
    const SurfDesc desc = shore(8.0f);
    ShelterMaps maps;
    maps.resolution = 2;
    maps.count = 1;
    maps.places[0] = {0.0f, 0.0f, 1.0f / 4000.0f, 1.0f};
    maps.texels.assign(16, std::uint8_t(std::lround(1.4f * 255.0f / QUENCH_WATER_SHELTER_TOP)));
    ShelterField field;
    field.maps = std::make_shared<const ShelterMaps>(maps);
    const Run open = run(desc, seaToward(12.0f), 120.0, 1.0 / 30.0),
              held = run(desc, seaToward(12.0f), 120.0, 1.0 / 30.0, {-20.0f, 4.0f, 0.0f}, field);
    REQUIRE(!open.peaks.empty() && !held.peaks.empty(), "waves");
    const float without = open.peaks[open.peaks.size() * 98 / 100], with = held.peaks[held.peaks.size() * 98 / 100];
    std::printf("  two in a hundred climb %.2f m, %.2f m where the field holds what the wall sends back\n",
                double(without), double(with));
    CHECK(std::abs(with / without - 1.0f) < 0.06f, "as high with such a field");
}

// What a game knows of the way to a place (SurfDesc::lets): nothing strikes where nothing of the waves gets to.
QUENCH_TEST(water_surf_asks_what_gets_there) {
    SurfDesc desc = shore(3.0f);
    desc.lets = [](glm::vec2 stone, glm::vec2 out) {
        CHECK(std::abs(glm::length(out) - 1.0f) < 1e-3f && out.x < -0.9f, "the way to the sea");
        return stone.y > 0.0f ? 0.0f : 1.0f;
    };
    const Waves waves(seaToward(15.0f), {.cascades = 2, .resolution = 64});
    Surface surface;
    Surf surf(desc);
    int open = 0, shut = 0;
    for (int i = 0; i < 900; ++i) {
        surface.evaluate(waves, i / 30.0);
        surf.update(waves, surface, {-20.0f, 4.0f, 0.0f});
        for (const SurfBlow& b : surf.blows()) ++(b.position.z > 0.0f ? shut : open);
    }
    float wet = 0.0f, wave = 0.0f;
    for (const SurfPlace& p : surf.places())
        if (p.position.z > 0.0f) {
            wet = std::max(wet, p.runup);
            wave = std::max(wave, p.wave);
        }
    std::printf("  %d blows where the sea gets to, %d behind what stops it\n", open, shut);
    CHECK(open > 60 && shut == 0, "blows only where the sea gets to");
    CHECK(wave == 0.0f && wet < 0.05f, "still water at the stone behind it");
}

// Long walls are laid of pieces that overlap. A face that lies inside another piece looks at no water: it is no place
// and nothing strikes it.
QUENCH_TEST(water_surf_skips_faces_inside_walls) {
    SurfDesc desc;
    desc.reach = 200.0f;
    const auto wall = [&](glm::vec2 from, glm::vec2 to, float width) {
        desc.barriers.push_back({.from = from, .to = to, .width = width, .lets = 0.0f, .reflects = 0.9f});
    };
    // A wall along z of two pieces that overlap by 4 m, and a wing that leaves it on the side of the waves.
    wall({0.0f, -40.0f}, {0.0f, 2.0f}, 6.0f);
    wall({0.0f, -2.0f}, {0.0f, 40.0f}, 6.0f);
    wall({-30.0f, 20.0f}, {0.0f, 20.0f}, 8.0f);
    const Waves waves(seaToward(18.0f), {.cascades = 2, .resolution = 64});
    Surface surface;
    Surf surf(desc);
    const auto inside = [&](glm::vec2 p) {
        return (std::abs(p.x) < 2.9f && std::abs(p.y) < 39.9f) ||
               (p.x > -29.9f && p.x < 0.0f && std::abs(p.y - 20.0f) < 3.9f);
    };
    int wrong = 0, blows = 0;
    for (int i = 0; i < 900; ++i) {
        surface.evaluate(waves, i / 30.0);
        surf.update(waves, surface, {-20.0f, 4.0f, 0.0f});
        for (const SurfBlow& b : surf.blows()) {
            ++blows;
            wrong += int(inside(glm::vec2(b.position.x, b.position.z) + b.out * 1.5f));
        }
    }
    int buried = 0, ends = 0;
    for (const SurfPlace& p : surf.places()) {
        const glm::vec2 at(p.position.x, p.position.z);
        buried += int(inside(at + p.out * 1.5f));
        ends += int(std::abs(p.out.y) > 0.9f && std::abs(at.x) < 3.0f);
        if (std::abs(p.out.y) > 0.9f && std::abs(at.x) < 3.0f) CHECK(std::abs(at.y) > 39.0f, "an end in the middle");
    }
    std::printf("  %zu places, %d of them on the two ends, %d in a wall, %d of %d blows in a wall\n",
                surf.places().size(), ends, buried, wrong, blows);
    CHECK(ends >= 2 && buried == 0, "only faces that look at water");
    CHECK(blows > 60 && wrong == 0, "and only they are struck");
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

// While the sea rises against a shore every piece of it slops, not only the few that a crest strikes at the moment:
// with the blows alone the water flew in single heaps with bare stone between them. No timer does it either, and it
// stays low.
QUENCH_TEST(water_surf_slops_all_along_the_stone) {
    const auto spills = [](const SurfDesc& desc, const SeaState& sea, double step, bool stands = false) {
        const Waves waves(sea, {.cascades = 2, .resolution = 64});
        Surface surface;
        Surf surf(desc);
        std::vector<SurfBlow> all;
        for (double t = 0.0; t <= 40.0; t += step) {
            surface.evaluate(waves, stands ? 10.0 + 1e-9 * t : 10.0 + t);
            surf.update(waves, surface, {-20.0f, 4.0f, 0.0f});
            all.insert(all.end(), surf.spills().begin(), surf.spills().end());
        }
        return all;
    };
    const SurfDesc desc = shore(1.5f);
    const SeaState gale = seaToward(14.0f);
    const std::vector<SurfBlow> all = spills(desc, gale, 1.0 / 60.0);
    const Run struck = run(desc, gale, 40.0);
    constexpr int kPieces = 20; // of 4 m
    int counts[kPieces] = {};
    float fastest = 0.0f, blown = 0.0f;
    bool ordered = true;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const int piece = int(std::floor(all[i].position.z / 4.0f)) + kPieces / 2;
        if (piece >= 0 && piece < kPieces) ++counts[piece];
        fastest = std::max(fastest, all[i].speed);
        ordered = ordered && all[i].serial == std::uint32_t(i + 1);
    }
    for (const SurfBlow& b : struck.blows) blown = std::max(blown, b.speed);
    const auto [least, most] = std::ranges::minmax(counts);
    std::printf("  in 40 s: %zu blows, %zu spills, %d to %d on each 4 m; %.1f m/s at most, a blow %.1f\n",
                struck.blows.size(), all.size(), least, most, double(fastest), double(blown));
    CHECK(least >= 3, "no piece of the shore stays bare: %d in 40 s", least);
    CHECK(fastest < 0.9f * blown, "they are the small water");
    CHECK(ordered, "counted on their own");
    const float rate = float(spills(desc, gale, 1.0 / 30.0).size()) / float(spills(desc, gale, 1.0 / 120.0).size());
    CHECK(rate > 0.75f && rate < 1.3f, "about as many at any frame rate: %.2f", double(rate));
    CHECK(spills(desc, seaToward(0.0f), 1.0 / 60.0).empty(), "none in a calm");
    CHECK(spills(desc, gale, 1.0 / 60.0, true).empty(), "none in a sea that stands");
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
