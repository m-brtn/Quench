#include "Test.h"

#include <quench/water/Shelter.h>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numbers>
#include <vector>

using namespace quench;
using namespace quench::water;

namespace {

constexpr double kPi = std::numbers::pi;

// A build without optimization takes fifty times as long for a field: there the cases below try fewer of them.
#ifdef NDEBUG
constexpr bool kEveryField = true;
#else
constexpr bool kEveryField = false;
#endif
constexpr int kCells = kEveryField ? 512 : 256; // per side, of the cases that compare with the theory

SeaState wind(float speed, float degrees = 0.0f) {
    SeaState s;
    s.windSpeed = speed;
    s.windDirection = {std::cos(glm::radians(degrees)), std::sin(glm::radians(degrees))};
    return s;
}

SeaState swell(float period, float degrees = 0.0f) {
    SeaState s;
    s.windSpeed = 0.0f;
    s.swellHeight = 1.0f;
    s.swellPeriod = period;
    s.swellDirection = {std::cos(glm::radians(degrees)), std::sin(glm::radians(degrees))};
    return s;
}

Waves wavesOf(const SeaState& sea) { return Waves(sea, {.cascades = 2, .resolution = 64}); }

ShelterDesc deep(float side, int resolution = kCells, glm::vec2 centre = glm::vec2(0.0f)) {
    ShelterDesc desc;
    desc.resolution = resolution;
    desc.openFetch = 0.0f;
    desc.squares.push_back({centre, side, {}});
    return desc;
}

ShelterField solved(const ShelterDesc& desc, const Waves& waves) {
    Shelter shelter(desc);
    shelter.solve(waves);
    return shelter.field();
}

// What is left of the whole sea's significant height at a place.
double heightLeft(const Waves& waves, const ShelterField& field, glm::vec2 p) {
    return double(waves.heightFrom(0, field.at(p)) / waves.heightFrom(0));
}

// Sommerfeld's wave behind the edge of a half plane, the part of the sea that comes in alone (a breakwater that sends
// nothing back): `r` wavelengths from the edge, `a` radians into the shadow.
double edge(double r, double a) {
    const double u = -std::sqrt(8.0 * r) * std::sin(0.5 * a);
    const int steps = int(400.0 + std::abs(u) * 400.0);
    const double h = u / double(steps);
    double c = 0.5, s = 0.5;
    for (int i = 0; i < steps; ++i) {
        const double t = (double(i) + 0.5) * h;
        c += std::cos(0.5 * kPi * t * t) * h;
        s += std::sin(0.5 * kPi * t * t) * h;
    }
    return std::abs(std::complex<double>(0.5, 0.5) * std::complex<double>(c, -s));
}

// A point of a diagram: `across` and `behind` in its own unit, the height's share there.
struct Point {
    double across, behind, share;
};

struct Errors {
    double squares = 0.0, worst = 0.0;
    int count = 0;
    void add(double got, double want) {
        squares += (got - want) * (got - want);
        worst = std::max(worst, std::abs(got - want));
        ++count;
    }
    double rms() const { return std::sqrt(squares / double(std::max(count, 1))); }
};

} // namespace

// Without maps nothing changes, to the last bit.
QUENCH_TEST(water_shelter_off_changes_nothing) {
    const Waves waves = wavesOf(wind(10.0f));
    Surface plain, unsheltered;
    plain.evaluate(waves, 3.0);
    unsheltered.evaluate(waves, 3.0);
    unsheltered.setShelter({});
    Shelter none;
    none.solve(waves);
    CHECK(none.field().empty(), "a shelter without squares has no field");
    bool same = true;
    for (int i = 0; i < 200; ++i) {
        const glm::vec2 p(float(i) * 7.3f, float(i) * -3.1f);
        same = same && plain.height(p) == unsheltered.height(p) && plain.normal(p) == unsheltered.normal(p);
    }
    CHECK(same, "the surface without a shelter is the one it was");
    for (const float share : none.field().at({3.0f, 4.0f})) CHECK(share == 1.0f, "no field leaves every wave");
}

// A swell behind a long breakwater, beside Sommerfeld's solution summed over the swell's ways. The solution itself is
// checked against a published table (Silvester and Lim, Application of wave diffraction data, 1980, table 1).
QUENCH_TEST(water_shelter_breakwater_follows_the_theory) {
    const double table[][3] = {{1, 10, 0.392}, {5, 20, 0.189}, {10, 0, 0.5}, {10, 30, 0.096}, {20, 45, 0.046}};
    for (const auto& t : table)
        CHECK(std::abs(edge(t[0], t[1] * kPi / 180.0) - t[2]) < 0.0015, "the theory at %g lengths, %g degrees: %.3f",
              t[0], t[1], edge(t[0], t[1] * kPi / 180.0));
    for (const double cells : {4.0, 8.0}) {
        for (const float way : {0.0f, 20.0f, 65.0f}) {
            if (!kEveryField && (cells != 4.0 || way != 20.0f)) continue;
            const SeaState sea = swell(10.0f, way);
            const Waves waves = wavesOf(sea);
            const double length = 9.81 * 100.0 / (2.0 * kPi);
            const auto side = float(length / cells * double(kCells));
            const glm::vec2 on = sea.swellDirection, aside(-on.y, on.x);
            const glm::vec2 tip = -0.22f * side * on;
            ShelterDesc desc = deep(side);
            desc.barriers.push_back({tip, tip - aside * side * 2.0f, 4.0f});
            const ShelterField field = solved(desc, waves);
            Errors errors;
            for (const double r : {5.0, 10.0, 15.0}) {
                for (const double a : {-20.0, -10.0, 0.0, 10.0, 20.0, 30.0, 45.0}) {
                    double energy = 0.0, whole = 0.0;
                    for (int i = -140; i <= 140; ++i) {
                        const double theta = double(i) * 0.01, part = std::pow(std::cos(0.5 * theta), 80.0);
                        const double k = edge(r, a * kPi / 180.0 + theta);
                        energy += part * k * k;
                        whole += part;
                    }
                    const auto turn = float(a * kPi / 180.0);
                    const glm::vec2 p = tip + float(r * length) * (std::cos(turn) * on - std::sin(turn) * aside);
                    errors.add(heightLeft(waves, field, p), std::sqrt(energy / whole));
                }
            }
            std::printf("breakwater, swell at %.0f degrees, %.0f cells a length: rms %.3f, worst %.3f\n", double(way),
                        cells, errors.rms(), errors.worst);
            CHECK(errors.rms() < 0.05, "rms %.3f", errors.rms());
            CHECK(errors.worst < 0.11, "worst %.3f", errors.worst);
        }
    }
}

// The diagrams for a sea of many ways and lengths: Goda, Takayama and Suzuki, Diffraction diagrams for directional
// random waves, 1978, figures 6, 11 and 13, read off to about 0.02. Their spreading of wind waves (Smax 10) is close to
// the engine's, that of their swells (25 and 75) lies on both sides of the engine's.
QUENCH_TEST(water_shelter_follows_the_random_wave_diagrams) {
    // Lengths of the peak's wave: across into the shadow, behind the breakwater.
    const std::vector<Point> windWall = {{0, 5, 0.7},     {0, 10, 0.7},   {0, 20, 0.7},     {4.4, 20, 0.6},
                                         {8.7, 20, 0.5},  {10, 14, 0.4},  {10, 8.9, 0.3},   {10, 4.8, 0.2},
                                         {-4.6, 20, 0.8}, {-10, 17, 0.9}, {-10, 10.4, 0.95}};
    const std::vector<Point> swellWall = {{0, 10, 0.7},    {3.3, 20, 0.5},  {7.4, 20, 0.3},
                                          {10, 17.7, 0.2}, {-1.6, 20, 0.8}, {-4.3, 20, 0.9}};
    // On the axis of a gap, in gap widths.
    const std::vector<Point> windOne = {{0, 0.35, 0.9}, {0, 0.62, 0.8}, {0, 0.95, 0.7}, {0, 1.35, 0.6},
                                        {0, 2.1, 0.5},  {0, 3.3, 0.4},  {0, 6, 0.3},    {0, 14, 0.2}};
    const std::vector<Point> windFour = {{0, 0.4, 0.9}, {0, 0.7, 0.8}, {0, 1.1, 0.7},
                                         {0, 1.6, 0.6}, {0, 2.4, 0.5}, {0, 3.8, 0.4}};
    const std::vector<Point> swellOne = {{0, 0.45, 1.0}, {0, 0.8, 0.9}, {0, 1.2, 0.8}, {0, 1.7, 0.7},
                                         {0, 2.35, 0.6}, {0, 3.5, 0.5}, {0, 5.5, 0.4}, {0, 10, 0.3}};
    const std::vector<Point> swellFour = {{0, 0.7, 1.0}, {0, 1.35, 0.9}, {0, 2.05, 0.8}, {0, 2.9, 0.7},
                                          {0, 3.9, 0.6}, {0, 6, 0.5},    {0, 9.5, 0.4}};
    for (const bool swells : {false, true}) {
        const Waves waves = wavesOf(swells ? swell(10.0f) : wind(10.0f));
        // Theirs is the length of the significant period: 0.95 of the peak's.
        const float length = 0.907f * (swells ? 156.0f : waves.peakLength());
        const float side = length / 5.0f * float(kCells);
        const glm::vec2 tip(-0.38f * side, 0.0f);
        const auto compare = [&](const char* name, const ShelterDesc& desc, const std::vector<Point>& points,
                                 float unit, double rms, double worst) {
            const ShelterField field = solved(desc, waves);
            Errors errors;
            for (const Point& p : points)
                errors.add(heightLeft(waves, field, tip + glm::vec2(float(p.behind), float(-p.across)) * unit),
                           p.share);
            std::printf("%s, %s: rms %.3f, worst %.3f\n", name, swells ? "swell" : "wind sea", errors.rms(),
                        errors.worst);
            CHECK(errors.rms() < rms, "%s: rms %.3f", name, errors.rms());
            CHECK(errors.worst < worst, "%s: worst %.3f", name, errors.worst);
        };
        ShelterDesc wall = deep(side);
        wall.barriers.push_back({tip, tip - glm::vec2(0.0f, 3.0f * side)});
        compare("breakwater", wall, swells ? swellWall : windWall, length, 0.06, 0.1);
        for (const float gap : {1.0f, 4.0f}) {
            if (!kEveryField && gap != 1.0f) continue;
            ShelterDesc two = deep(side);
            const glm::vec2 half(0.0f, 0.5f * gap * length), far(0.0f, 3.0f * side);
            two.barriers.push_back({tip - half, tip - far});
            two.barriers.push_back({tip + half, tip + far});
            const auto& points = gap == 1.0f ? (swells ? swellOne : windOne) : (swells ? swellFour : windFour);
            compare(gap == 1.0f ? "gap of a length" : "gap of four lengths", two, points, gap * length, 0.06, 0.13);
        }
    }
}

// The open sea stays whole to the last step of a texel, also over a shallow bed and in front of a coast.
QUENCH_TEST(water_shelter_leaves_the_open_sea) {
    const Waves waves = wavesOf(wind(12.0f));
    const ShelterField open = solved(deep(4000.0f, 128), waves);
    int others = 0;
    for (const std::uint8_t t : open.maps->texels) others += t != 170;
    CHECK(others == 0, "%d texels of an open sea are not whole", others);

    ShelterDesc beach;
    beach.resolution = 128;
    beach.addSquare({}, 2000.0f, [](glm::vec2 p) { return (600.0f - p.x) * 0.02f; });
    const ShelterField coast = solved(beach, waves);
    for (const float x : {-800.0f, 0.0f, 400.0f, 560.0f})
        for (const float z : {-500.0f, 0.0f, 500.0f})
            CHECK(coast.at({x, z})[0] > 0.97f, "the sea reaches a straight beach: %.2f at %g",
                  double(coast.at({x, z})[0]), double(x));
}

// A closed wall is closed at every slant to the grid and the sea, and where two pieces meet; a mound of rubble lets its
// share through there and no more, as does a pier on piles.
QUENCH_TEST(water_shelter_walls_do_not_leak) {
    for (const float way : {0.0f, 17.0f, 45.0f, 80.0f, 200.0f}) {
        const Waves waves = wavesOf(swell(6.0f, way));
        const glm::vec2 on = waves.sea().swellDirection, aside(-on.y, on.x);
        for (const float slant : {0.0f, 9.0f, 30.0f, 45.0f, 70.0f}) {
            if (!kEveryField && slant != 9.0f) continue;
            // A pool behind four thin walls (1 m, where a cell is 4 m).
            const glm::vec2 u(std::cos(glm::radians(slant)), std::sin(glm::radians(slant))), v(-u.y, u.x);
            const glm::vec2 corners[4] = {-u - v, u - v, u + v, v - u};
            ShelterDesc desc = deep(1000.0f, 256);
            for (int i = 0; i < 4; ++i)
                desc.barriers.push_back({corners[i] * 120.0f, corners[(i + 1) % 4] * 120.0f, 1.0f});
            for (const float lets : {0.0f, 0.1f}) {
                for (ShelterBarrier& wall : desc.barriers) wall.lets = lets;
                const ShelterField field = solved(desc, waves);
                float most = 0.0f;
                for (const float a : {-90.0f, -40.0f, 0.0f, 40.0f, 90.0f})
                    for (const float b : {-90.0f, -40.0f, 0.0f, 40.0f, 90.0f})
                        most = std::max(most, field.at(u * a + v * b)[0]);
                CHECK(most < lets + 0.03f, "sea at %g, walls at %g that let %.1f through: %.3f", double(way),
                      double(slant), double(lets), double(most));
            }
        }
        ShelterDesc pier = deep(1000.0f, 256);
        pier.barriers.push_back({aside * -3000.0f, aside * 3000.0f, 5.0f, 0.8f});
        const BandShares behind = solved(pier, waves).at(on * 25.0f);
        CHECK(behind[0] > 0.75f && behind[0] < 0.86f, "a pier on piles lets 0.8 of a sea through: %.2f",
              double(behind[0]));
        // A mound in twenty pieces takes from a wave what it takes in one.
        for (const float turn : {0.0f, 30.0f, 50.0f}) {
            if (!kEveryField && turn != 30.0f) continue;
            const float c = std::cos(glm::radians(turn)), s = std::sin(glm::radians(turn));
            const glm::vec2 along = aside * c + on * s, across = on * c - aside * s;
            ShelterDesc whole = deep(1000.0f, 256), pieces = whole;
            whole.barriers.push_back({along * -700.0f, along * 700.0f, 20.0f, 0.4f});
            for (int i = 0; i < 20; ++i)
                pieces.barriers.push_back({along * (-700.0f + 70.0f * float(i)), along * (-630.0f + 70.0f * float(i)), 20.0f, 0.4f});
            const ShelterField one = solved(whole, waves), many = solved(pieces, waves);
            float least = 1.0f, most = 0.0f, off = 0.0f;
            for (const float a : {-100.0f, -73.0f, -41.0f, 0.0f, 22.0f, 58.0f, 90.0f}) {
                const glm::vec2 p = along * a + across * 30.0f;
                least = std::min(least, many.at(p)[0]), most = std::max(most, many.at(p)[0]);
                off = std::max(off, std::abs(many.at(p)[0] - one.at(p)[0]));
            }
            CHECK(off < 0.02f && least > 0.37f && most < 0.43f,
                  "sea at %g, a mound of 0.4 turned by %g: %.3f to %.3f in pieces, %.3f off the one in one piece",
                  double(way), double(turn), double(least), double(most), double(off));
        }
    }
}

// Long waves bend round an island, short ones leave a longer shadow, the wind raises the short ones again first, and
// after the open fetch a game asks for the whole sea stands.
QUENCH_TEST(water_shelter_sea_stands_again) {
    const Waves waves = wavesOf(wind(12.0f));
    ShelterDesc desc;
    desc.resolution = 256;
    desc.openFetch = 0.0f;
    desc.addSquare({1500.0f, 0.0f}, 5120.0f, [](glm::vec2 p) { return glm::length(p) - 250.0f; });
    const ShelterField lee = solved(desc, waves);
    const BandShares close = lee.at({320.0f, 0.0f}), far = lee.at({1500.0f, 0.0f}), farther = lee.at({3200.0f, 0.0f});
    CHECK(close[0] < 0.4f && close[1] < 0.55f, "close in the lee %.2f, %.2f", double(close[0]), double(close[1]));
    CHECK(close[3] > close[1], "the shortest waves stand again first: %.2f", double(close[3]));
    CHECK(far[2] > 0.9f && far[0] < 0.95f && far[0] > close[0], "1.2 km behind: %.2f of the long ones, %.2f",
          double(far[0]), double(far[2]));
    CHECK(farther[0] >= far[0] - 0.01f, "and %.2f two kilometres on", double(farther[0]));

    desc.openFetch = 2000.0f;
    const ShelterField game = solved(desc, waves);
    CHECK(game.at({320.0f, 0.0f})[0] < 0.5f, "the lee stays with an open fetch");
    const BandShares whole = game.at({2600.0f, 0.0f});
    for (const float share : whole)
        CHECK(std::abs(share - 1.0f) < 0.004f, "the whole sea after it: %.3f", double(share));

    // The same distance given by place is the same field.
    const auto island = [](glm::vec2 p) { return glm::length(p) - 250.0f; };
    ShelterDesc even = desc;
    even.squares.clear();
    even.addSquare({1500.0f, 0.0f}, 5120.0f, island, [](glm::vec2) { return 2000.0f; });
    const ShelterField placed = solved(even, waves);
    float off = 0.0f;
    for (float z = -900.0f; z <= 900.0f; z += 100.0f)
        for (float x = -900.0f; x <= 3900.0f; x += 100.0f) {
            const BandShares a = game.at({x, z}), b = placed.at({x, z});
            for (std::size_t c = 0; c < a.size(); ++c) off = std::max(off, std::abs(a[c] - b[c]));
        }
    CHECK(off < 0.03f, "a distance by place beside the one number: %.3f", double(off));
    // An arm behind a long shore, open water, then another arm: calm until the open water, whole from there to the end.
    ShelterDesc arms = desc;
    arms.squares.clear();
    arms.addSquare({1500.0f, 0.0f}, 5120.0f, [](glm::vec2 p) { return p.x; },
                   [](glm::vec2 p) { return p.x > 800.0f && p.x < 1800.0f ? 500.0f : 20000.0f; });
    const ShelterField bay = solved(arms, waves);
    CHECK(bay.at({700.0f, 0.0f})[0] < 0.2f, "calm in the arm: %.2f", double(bay.at({700.0f, 0.0f})[0]));
    for (const float x : {1400.0f, 1900.0f, 2600.0f, 3900.0f})
        CHECK(bay.at({x, 0.0f})[0] > 0.98f, "the sea that stands again runs on, at %.0f: %.2f", double(x),
              double(bay.at({x, 0.0f})[0]));

    // A mole and a pier in a sea that has come half way back take the same share from it as from a whole one. Behind the
    // mole it stays calm, behind the pier the sea goes on as it did.
    ShelterDesc half = desc;
    half.squares.clear();
    half.openFetch = 4000.0f;
    half.addSquare({1500.0f, 0.0f}, 5120.0f, [](glm::vec2 p) { return p.x; });
    const ShelterField before = solved(half, waves);
    for (const float lets : {0.1f, 0.4f, 0.9f}) {
        half.barriers = {{.from = {1900.0f, -9000.0f}, .to = {1900.0f, 9000.0f}, .width = 10.0f, .lets = lets}};
        const ShelterField after = solved(half, waves);
        const auto left = [&](float x, std::size_t c) { return after.at({x, 0.0f})[c] / before.at({x, 0.0f})[c]; };
        CHECK(before.at({1900.0f, 0.0f})[0] > 0.5f && before.at({1900.0f, 0.0f})[0] < 0.9f, "half way back: %.2f",
              double(before.at({1900.0f, 0.0f})[0]));
        for (const std::size_t c : {0u, 1u}) // the shorter waves rise anew at once
            CHECK(std::abs(left(1940.0f, c) - lets) < 0.04f, "%.2f gets on, cascade %zu: %.2f", double(lets), c,
                  double(left(1940.0f, c)));
        if (lets < 0.5f) CHECK(left(2300.0f, 0) < lets + 0.05f, "still calm farther on: %.2f", double(left(2300.0f, 0)));
        else CHECK(left(2300.0f, 0) > lets, "and the rest comes back: %.2f", double(left(2300.0f, 0)));
    }
}

// A fine square over a harbour shows what the wide one cannot, and lies in it without a step.
QUENCH_TEST(water_shelter_fine_square_lies_in_the_wide_one) {
    SeaState sea = wind(12.0f, 20.0f);
    sea.swellHeight = 1.0f;
    sea.swellPeriod = 9.0f;
    sea.swellDirection = {1.0f, 0.1f};
    const Waves waves = wavesOf(sea);
    const auto depth = [](glm::vec2 p) {
        return std::min(glm::length(p - glm::vec2(-1400.0f, 100.0f)) - 320.0f, 1600.0f - p.x) * 0.1f;
    };
    ShelterDesc desc;
    desc.resolution = kCells / 2;
    desc.openFetch = 3000.0f;
    desc.addSquare({}, 5120.0f, depth);
    ShelterDesc both = desc;
    both.addSquare({0.0f, 0.0f}, 640.0f, depth);
    const ShelterField wide = solved(desc, waves), nested = solved(both, waves);
    // Open water: both say the same, in the lee of the island outside the fine square.
    Errors errors;
    for (float z = -300.0f; z <= 300.0f; z += 50.0f)
        for (float x = -300.0f; x <= 300.0f; x += 50.0f) {
            const BandShares a = wide.at({x, z}), b = nested.at({x, z});
            for (std::size_t c = 0; c < 3; ++c) errors.add(double(a[c]), double(b[c]));
        }
    std::printf("a fine square in open water: rms %.3f, worst %.3f beside the wide one's\n", errors.rms(),
                errors.worst);
    CHECK(errors.rms() < 0.03 && errors.worst < 0.08, "rms %.3f, worst %.3f", errors.rms(), errors.worst);
    // Across the edge with a breakwater in the fine square: no step between two places a tenth of a cell apart.
    both.barriers.push_back({{0.0f, -200.0f}, {0.0f, 200.0f}, 6.0f});
    const ShelterField harbour = solved(both, waves);
    double step = 0.0;
    for (float x = -400.0f; x < 400.0f; x += 0.25f) {
        const float z = 260.0f + 0.1f * x;
        step = std::max(step, double(std::abs(harbour.at({x + 0.25f, z + 0.025f})[1] - harbour.at({x, z})[1])));
    }
    CHECK(step < 0.03, "the field steps by %.3f within 0.25 m", step);
    CHECK(harbour.at({20.0f, 0.0f})[1] < 0.3f * nested.at({20.0f, 0.0f})[1], "the breakwater's lee is there");
}

// The same field whatever the number of threads; the first one shows at once, a change comes in over the fade time.
QUENCH_TEST(water_shelter_runs_in_the_background) {
    ShelterDesc desc;
    desc.resolution = 128;
    desc.fadeTime = 2.0f;
    desc.addSquare({}, 2000.0f, [](glm::vec2 p) { return glm::length(p) - 200.0f; });
    desc.addSquare({300.0f, 0.0f}, 400.0f, [](glm::vec2 p) { return glm::length(p) - 200.0f; });
    desc.barriers.push_back({{300.0f, -50.0f}, {350.0f, 80.0f}, 4.0f, 0.1f, 0.9f});
    const Waves waves = wavesOf(wind(9.0f, 10.0f));
    const ShelterField want = solved(desc, waves);
    for (const int workers : {0, 5}) {
        JobSystem jobs({.workerThreads = workers});
        Shelter shelter(desc);
        shelter.update(waves, 0.016, jobs);
        CHECK(shelter.field().empty() && shelter.changing(), "nothing shows before the first solution");
        for (int i = 0; i < 100000 && shelter.changing(); ++i) {
            jobs.waitAll();
            shelter.update(waves, 0.016, jobs);
        }
        CHECK(!shelter.field().empty() && shelter.field().shown == 1.0f, "the first field shows at once");
        CHECK(!shelter.field().empty() && shelter.field().maps->texels == want.maps->texels,
              "%d workers: the same field", workers);
        CHECK(shelter.lastWork() > 0.0, "it says what it took");

        // The wind turns: the old field goes over into the new one.
        const Waves turned = wavesOf(wind(9.0f, 60.0f));
        const glm::vec2 p(-40.0f, 260.0f);
        const float was = shelter.field().at(p)[1];
        for (int i = 0; i < 1000 && shelter.field().shown == 1.0f; ++i) {
            shelter.update(turned, 0.1, jobs);
            jobs.waitAll();
        }
        const float after = solved(desc, turned).at(p)[1];
        CHECK(std::abs(after - was) > 0.1f, "the place changes with the wind: %.2f, %.2f", double(was), double(after));
        CHECK(std::abs(shelter.field().at(p)[1] - was) < 1e-3f, "the new field starts at the old one");
        float last = was, step = 0.0f;
        for (int i = 0; i < 25; ++i) {
            shelter.update(turned, 0.1, jobs);
            const float now = shelter.field().at(p)[1];
            step = std::max(step, std::abs(now - last));
            last = now;
        }
        CHECK(std::abs(last - after) < 1e-3f && !shelter.changing(), "and ends at the new one");
        CHECK(step < 1.2f * std::abs(after - was) / 20.0f, "without a jump: %.3f", double(step));
        shelter.update(turned, 10.0, jobs);
        CHECK(!shelter.changing(), "the same sea starts no new solution");
    }
}

// Every query of the surface sees the shares, together with those of the bed.
QUENCH_TEST(water_shelter_calms_the_surface) {
    const Waves waves = wavesOf(wind(12.0f));
    ShelterDesc desc = deep(1000.0f, 128);
    desc.barriers.push_back({{0.0f, -400.0f}, {0.0f, 400.0f}, 8.0f});
    Surface open, sheltered;
    open.evaluate(waves, 5.0);
    sheltered.evaluate(waves, 5.0);
    sheltered.setShelter(solved(desc, waves));
    double before = 0.0, lee = 0.0, windward = 0.0, off = 0.0;
    for (int i = 0; i < 400; ++i) {
        const glm::vec2 aside(0.0f, float(i) * 0.7f - 140.0f);
        const glm::vec2 behind = aside + glm::vec2(30.0f, 0.0f), ahead = aside - glm::vec2(60.0f, 0.0f);
        before += std::pow(double(open.height(behind)), 2.0);
        lee += std::pow(double(sheltered.height(behind)), 2.0);
        windward += std::pow(double(sheltered.height(ahead) - open.height(ahead)), 2.0);
        // The same as the shares handed over by hand.
        const glm::vec2 rest = behind;
        const glm::vec3 a = sheltered.displacement(rest), b = open.displacement(rest, sheltered.shelter().at(rest));
        off = std::max(off, double(glm::length(a - b)));
    }
    CHECK(lee < 0.05 * before, "the lee has %.3f of the sea's energy", lee / before);
    CHECK(windward < 0.02 * before, "the sea in front stays");
    CHECK(off < 1e-5, "the shelter's shares are those of a query's own: %.6f", off);
    const BandShares half{0.5f, 0.5f, 0.5f, 0.5f};
    CHECK(std::abs(waves.heightFrom(0, half) - 0.5f * waves.heightFrom(0)) < 1e-4f, "half of every band is half a sea");
}

// Mounds of rubble by the formula for their transmission: a high one keeps a harbour calm, one at the water's height
// lets a third to a half of a sea over.
QUENCH_TEST(water_shelter_mounds) {
    const float high = moundTransmission(3.0f, 5.0f, 2.0f, 50.0f), awash = moundTransmission(0.0f, 5.0f, 2.0f, 50.0f);
    const float under = moundTransmission(-2.0f, 5.0f, 2.0f, 50.0f);
    CHECK(high < 0.1f, "3 m over the water: %.2f", double(high));
    CHECK(awash > 0.3f && awash < 0.5f, "awash: %.2f", double(awash));
    CHECK(under > 0.7f, "2 m under it: %.2f", double(under));
    // A wall that sends waves back raises the chop in front of it.
    const Waves waves = wavesOf(wind(12.0f));
    ShelterDesc desc = deep(600.0f, 256);
    desc.barriers.push_back({{0.0f, -250.0f}, {0.0f, 250.0f}, 6.0f});
    const ShelterField soft = solved(desc, waves);
    desc.barriers[0].reflects = 0.9f;
    const ShelterField hard = solved(desc, waves);
    CHECK(hard.at({-8.0f, 0.0f})[1] > 1.15f * soft.at({-8.0f, 0.0f})[1], "chop at a wall: %.2f, %.2f",
          double(hard.at({-8.0f, 0.0f})[1]), double(soft.at({-8.0f, 0.0f})[1]));
    CHECK(hard.at({-280.0f, 0.0f})[1] < 1.05f, "and none far from it");
}

QUENCH_TEST(water_shelter_costs) {
    SeaState sea = wind(12.0f, 15.0f);
    sea.swellHeight = 1.0f;
    sea.swellPeriod = 10.0f;
    const Waves waves = wavesOf(sea);
    const auto depth = [](glm::vec2 p) { return glm::length(p) - 500.0f; };
    for (const int squares : {1, 3}) {
        if (!kEveryField && squares > 1) continue;
        ShelterDesc desc;
        desc.resolution = kCells;
        desc.addSquare({}, 10240.0f, depth);
        for (int i = 1; i < squares; ++i) desc.addSquare({600.0f, float(i) * 300.0f}, 768.0f, depth);
        Shelter shelter(desc);
        shelter.solve(waves);
        std::printf("Shelter: %d x %d^2: %.0f ms of one thread, %.1f MB\n", squares, kCells, shelter.lastWork(),
                    double(shelter.field().maps->texels.size()) / 1e6);
        CHECK(shelter.lastWork() > 0.0, "the work is counted");

        // What a game's queries pay for it, half of them in a harbour's square.
        Surface surface;
        surface.evaluate(waves, 10.0);
        double took[2] = {};
        for (const bool on : {false, true}) {
            surface.setShelter(on ? shelter.field() : ShelterField{});
            const auto start = std::chrono::steady_clock::now();
            float sum = 0.0f;
            for (int i = 0; i < 20000; ++i)
                sum += surface.height({600.0f + float(i % 200) * 3.0f, 300.0f + float(i / 200) * 9.0f});
            took[on] = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
            CHECK(std::isfinite(sum), "%f", double(sum));
        }
        std::printf("Surface::height: %.3f us, with the field %.3f us\n", took[0] / 20000.0, took[1] / 20000.0);
    }
}
