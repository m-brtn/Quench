#include <quench/water/Shelter.h>

#include "SeaBands.h"

#include <quench/core/Assert.h>
#include <quench/core/Profile.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <mutex>

namespace quench::water {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kBands = kMaxCascades;
constexpr int kWindBeams = 48;
constexpr int kSwellBeams = 16;
constexpr int kBeams = kWindBeams + kSwellBeams;
constexpr int kBeamsPerJob = 2;
constexpr int kJobs = kBeams / kBeamsPerJob;
// Cells beside a march's window over which it takes over what comes from outside.
constexpr int kRim = 16;
// Waves at least this many cells long are marched as waves (the parabolic equation), shorter ones as energy.
constexpr double kShownCells = 1.3;
// At most this many of the cascades, the first ones, are marched as waves.
constexpr int kWaveBands = 2;
// How many cells of land beside the water take its shares.
constexpr int kAshore = 8;
// Less lost energy than this is none.
constexpr float kNoLoss = 1e-30f;
// The accumulators count energy in whole steps, so that the order in which threads add does not change the sum.
constexpr float kEnergySteps = float(1 << 28);

// What is closed on a square, row by row in both orders, so that a march reads its rows along memory.
struct Mask {
    glm::dvec2 corner{0.0}; // the middle of the first cell, world xz
    double cell = 1.0;
    // Per order (0: rows of z along x for a march along z, 1: rows of x along z): whether a cell is closed (255), and
    // whether a row has any such cell.
    std::array<std::vector<std::uint8_t>, 2> closed;
    std::array<std::vector<std::uint8_t>, 2> rowClosed;
    // ShelterSquare::openFetch, one over it, in the same two orders. Empty: the description's one number.
    std::array<std::vector<float>, 2> again;
};

// One state of a march at a cell: the energy lost of a beam of short waves, that energy times the distance since it was
// lost (m), the same with each metre over the open fetch at its place (Mask::again), what stands of it although it was
// lost, because it had stood again and came through a mound, and per marched wave its envelope (complex, 1 in the open
// sea).
constexpr std::size_t kEnvelopes = 4;
using State = std::array<float, kEnvelopes + 2 * std::size_t(kWaveBands)>;
constexpr State kOpen = [] {
    State s{};
    for (std::size_t b = 0; b < std::size_t(kWaveBands); ++b) s[kEnvelopes + 2 * b] = 1.0f;
    return s;
}();

// What a march over the widest square leaves for one over a finer square in it: the states around that square, by
// steps of the march and cells across it.
struct Window {
    int step = 0, across = 0, steps = 0, width = 0;
    std::vector<State> states;
    int waves = 0; // how many bands the envelopes hold
    State at(double s, double y) const {
        if (states.empty()) return kOpen;
        const double ps = std::clamp(s - double(step), 0.0, double(steps - 1));
        const double py = std::clamp(y - double(across), 0.0, double(width - 1));
        const int s0 = std::min(int(ps), steps - 1), y0 = std::min(int(py), width - 1);
        const int s1 = std::min(s0 + 1, steps - 1), y1 = std::min(y0 + 1, width - 1);
        const float fs = float(ps - s0), fy = float(py - y0);
        const auto& a = states[std::size_t(s0) * std::size_t(width) + std::size_t(y0)];
        const auto& b = states[std::size_t(s0) * std::size_t(width) + std::size_t(y1)];
        const auto& c = states[std::size_t(s1) * std::size_t(width) + std::size_t(y0)];
        const auto& d = states[std::size_t(s1) * std::size_t(width) + std::size_t(y1)];
        State out;
        for (std::size_t i = 0; i < out.size(); ++i) {
            const float near = a[i] + (b[i] - a[i]) * fy;
            const float far = c[i] + (d[i] - c[i]) * fy;
            out[i] = near + (far - near) * fs;
        }
        return out;
    }
};

float smooth(float from, float to, float v) {
    const float t = std::clamp((v - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// How much of the sea's energy stands again after this part of the open fetch, and the part after which so much does.
float standsAgain(float run) { return smooth(0.2f, 0.8f, run); }
float runFor(float stands) {
    return 0.5f - 0.6f * std::sin(std::asin(std::clamp(1.0f - 2.0f * stands, -1.0f, 1.0f)) / 3.0f);
}

// The same of the energy that a beam has lost, by the numbers of its State.
float raisedAgain(float lost, float opened, float passed) {
    if (lost <= kNoLoss) return 0.0f;
    const float came = passed / lost;
    return came + (1.0f - came) * standsAgain(opened / lost);
}

float segmentDistance(glm::vec2 p, glm::vec2 a, glm::vec2 b, float& along) {
    const glm::vec2 d = b - a;
    const float length2 = glm::dot(d, d);
    along = length2 > 1e-12f ? glm::dot(p - a, d) / length2 : 0.0f;
    return glm::length(p - (a + d * std::clamp(along, 0.0f, 1.0f)));
}

Mask makeMask(const ShelterDesc& desc, const ShelterSquare& square) {
    const int n = desc.resolution;
    const std::size_t cells = std::size_t(n) * std::size_t(n);
    Mask mask;
    mask.cell = double(square.side) / double(n);
    mask.corner = glm::dvec2(square.centre) - 0.5 * double(square.side) + 0.5 * mask.cell;
    std::vector<std::uint8_t>& closed = mask.closed[0];
    closed.assign(cells, 0);
    const auto at = [&](int x, int z) -> std::uint8_t& {
        return closed[std::size_t(z) * std::size_t(n) + std::size_t(x)];
    };
    const auto depthAt = [&](int x, int z) { return square.depth[std::size_t(z) * std::size_t(n) + std::size_t(x)]; };
    const bool deep = square.depth.size() != cells;
    if (!deep) {
        for (std::size_t i = 0; i < cells; ++i) closed[i] = square.depth[i] <= desc.dryDepth ? 255 : 0;
        // Land that holds together by a corner alone would let a slanting march through: it takes the shallower of the
        // two cells beside the corner.
        for (int z = 0; z + 1 < n; ++z) {
            for (int x = 0; x + 1 < n; ++x) {
                const bool a = at(x, z) != 0, b = at(x + 1, z) != 0, c = at(x, z + 1) != 0, d = at(x + 1, z + 1) != 0;
                if (a && d && !b && !c)
                    (depthAt(x + 1, z) < depthAt(x, z + 1) ? at(x + 1, z) : at(x, z + 1)) = 255;
                else if (b && c && !a && !d)
                    (depthAt(x, z) < depthAt(x + 1, z + 1) ? at(x, z) : at(x + 1, z + 1)) = 255;
            }
        }
    }
    // Barriers as wide as a few cells are land there. Every one is a line as well that no march passes
    // (Solution::march).
    const float cell = float(mask.cell);
    for (const ShelterBarrier& barrier : desc.barriers) {
        if (barrier.lets > 0.0f || barrier.width < 2.0f * cell) continue;
        const float half = 0.5f * barrier.width;
        const glm::vec2 low = (glm::min(barrier.from, barrier.to) - half - glm::vec2(mask.corner)) / cell;
        const glm::vec2 high = (glm::max(barrier.from, barrier.to) + half - glm::vec2(mask.corner)) / cell;
        for (int z = std::max(int(std::floor(low.y)), 0); z <= std::min(int(std::ceil(high.y)), n - 1); ++z) {
            for (int x = std::max(int(std::floor(low.x)), 0); x <= std::min(int(std::ceil(high.x)), n - 1); ++x) {
                const glm::vec2 p = glm::vec2(mask.corner) + glm::vec2(float(x), float(z)) * cell;
                float along = 0.0f;
                const float away = segmentDistance(p, barrier.from, barrier.to, along);
                if (away <= half && along >= 0.0f && along <= 1.0f) at(x, z) = 255;
            }
        }
    }
    const auto turn = [n](const auto& rows, auto& turned) {
        constexpr int kTile = 16;
        turned.resize(rows.size());
        for (int z0 = 0; z0 < n; z0 += kTile)
            for (int x0 = 0; x0 < n; x0 += kTile)
                for (int z = z0; z < std::min(z0 + kTile, n); ++z)
                    for (int x = x0; x < std::min(x0 + kTile, n); ++x)
                        turned[std::size_t(x) * std::size_t(n) + std::size_t(z)] =
                            rows[std::size_t(z) * std::size_t(n) + std::size_t(x)];
    };
    turn(mask.closed[0], mask.closed[1]);
    if (square.openFetch.size() == cells) {
        for (const float open : square.openFetch) mask.again[0].push_back(1.0f / std::max(open, 1.0f));
        turn(mask.again[0], mask.again[1]);
    }
    for (std::size_t order = 0; order < 2; ++order) {
        mask.rowClosed[order].assign(std::size_t(n), 0);
        for (int r = 0; r < n; ++r) {
            const auto row = mask.closed[order].begin() + std::ptrdiff_t(r) * n;
            mask.rowClosed[order][std::size_t(r)] = std::any_of(row, row + n, [](std::uint8_t c) { return c != 0; });
        }
    }
    return mask;
}

// A barrier that takes something from the waves.
struct Line {
    glm::dvec2 from{0.0}, to{0.0};
    double width = 0.0;
    double lets = 0.0;
};

std::vector<Line> linesOf(const ShelterDesc& desc) {
    std::vector<Line> lines;
    for (const ShelterBarrier& barrier : desc.barriers) {
        const double length = glm::length(glm::dvec2(barrier.to) - glm::dvec2(barrier.from));
        if (barrier.lets >= 1.0f || length < 1e-3) continue;
        lines.push_back({barrier.from, barrier.to, double(barrier.width), double(std::max(barrier.lets, 0.0f))});
    }
    return lines;
}

constexpr double kNowhere = 1e30;
constexpr double kMound = 0.5; // a barrier that lets more through is a screen of piles

// Where a march meets the barriers: the share of the height that gets on from a cell on the way out of a step.
struct Cut {
    int step = 0, cell = 0;
    float through = 1.0f;
};

// A solution on its way: the description, the sea, and what the jobs have found so far.
struct Solution {
    std::shared_ptr<const ShelterDesc> desc;
    std::shared_ptr<const std::vector<Mask>> masks; // made by the first job where they are not there yet
    SeaState sea{};
    double patch = 0.0; // the first cascade's (m)
    detail::SeaBands bands;
    std::vector<Line> lines;
    // The growth of the waves over open water, per step of detail::kGrowthPerOctave: the wind's and the swell's (none).
    std::array<std::array<BandShares, detail::kGrowthSteps>, 2> growth{};
    // Per finer square and beam: what the march over the widest square left.
    std::vector<std::array<Window, kBeams>> windows;
    // The energy of the square that is worked on, per order of the march (Mask::closed), and its lock.
    std::array<std::vector<std::uint32_t>, 2> energy;
    std::mutex adding;
    std::shared_ptr<ShelterMaps> maps;
    std::atomic<std::int64_t> work{0}; // ns
    std::atomic<bool> done{false};

    void prepare();
    void marchBeams(int square, int job);
    void finishSquare(int square);

private:
    void march(int square, int beam, std::vector<float>& sums);
};

class Stopwatch {
public:
    explicit Stopwatch(std::atomic<std::int64_t>& sum) : m_sum(sum) {}
    ~Stopwatch() {
        m_sum +=
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - m_from).count();
    }

private:
    std::atomic<std::int64_t>& m_sum;
    std::chrono::steady_clock::time_point m_from = std::chrono::steady_clock::now();
};

void Solution::prepare() {
    QUENCH_PROFILE_ZONE("water.shelter.prepare");
    const Stopwatch watch(work);
    if (!masks) {
        auto made = std::make_shared<std::vector<Mask>>();
        for (const ShelterSquare& square : desc->squares) made->push_back(makeMask(*desc, square));
        masks = std::move(made);
    }
    lines = linesOf(*desc);
    bands = detail::seaBands(sea, patch, kWindBeams, kSwellBeams);
    growth[0] = bands.growth;
    maps = std::make_shared<ShelterMaps>();
    maps->resolution = desc->resolution;
    maps->count = int(desc->squares.size());
    for (std::size_t i = 0; i < desc->squares.size(); ++i)
        maps->places[i] = glm::vec4(desc->squares[i].centre, 1.0f / desc->squares[i].side, 0.0f);
    maps->texels.assign(maps->squareBytes() * desc->squares.size(), 0);
    windows.resize(desc->squares.size() > 0 ? desc->squares.size() - 1 : 0);
}

// Crank and Nicolson's step of the parabolic wave equation for a beam's envelope A over cells that slide along with the
// beam: dA/dx = i k^2 / (2 kx^3) d2A/dy2, `ahead` of it implicit, which takes away what does not travel. The matrix is
// the same everywhere, so its elimination is kept.
struct WaveStep {
    float r = 0.0f, ahead = 0.5f;
    std::vector<glm::vec2> upper, pivot; // the elimination's coefficients, complex
    void make(double number, double slant, double cell, int cells) {
        // slant: across over along; the wave number along the march is k cos.
        const double cosine = 1.0 / std::sqrt(1.0 + slant * slant);
        r = float(1.0 / (2.0 * number * cell * cosine * cosine * cosine));
        ahead = float(0.5 + std::clamp(0.01 / (number * cell), 0.002, 0.06));
        upper.resize(std::size_t(cells));
        pivot.resize(std::size_t(cells));
        const glm::dvec2 a(0.0, -double(ahead) * double(r)), b(1.0, 2.0 * double(ahead) * double(r));
        glm::dvec2 before(0.0);
        for (std::size_t i = 0; i < upper.size(); ++i) {
            const glm::dvec2 m(b.x - (a.x * before.x - a.y * before.y), b.y - (a.x * before.y + a.y * before.x));
            const double size = glm::dot(m, m);
            const glm::dvec2 inverse(m.x / size, -m.y / size);
            before = {a.x * inverse.x - a.y * inverse.y, a.x * inverse.y + a.y * inverse.x};
            upper[i] = glm::vec2(before);
            pivot[i] = glm::vec2(inverse);
        }
    }
    // The cells from `from` to `to`; their neighbours are held, or walls where asked: the waves run along those as if
    // the water went on (the last value beside it stands for the wall's cell).
    void run(float* re, float* im, int from, int to, bool wallBefore, bool wallAfter, glm::vec2* work) const {
        const float e = (1.0f - ahead) * r; // explicit: A + i e (A- - 2 A + A+)
        const float a = -ahead * r;         // implicit: i a beside the diagonal
        const int cells = to - from + 1;
        const glm::vec2 low = wallBefore ? glm::vec2(re[from], im[from]) : glm::vec2(re[from - 1], im[from - 1]);
        const glm::vec2 high = wallAfter ? glm::vec2(re[to], im[to]) : glm::vec2(re[to + 1], im[to + 1]);
        glm::vec2 before = low; // explicit neighbour
        glm::vec2 here(re[from], im[from]);
        glm::vec2 done = low; // the elimination's last, at first the neighbour itself
        for (int j = 0; j < cells; ++j) {
            const int i = from + j;
            const glm::vec2 after = j + 1 < cells ? glm::vec2(re[i + 1], im[i + 1]) : high;
            const glm::vec2 bend = before - 2.0f * here + after;
            glm::vec2 d(here.x - e * bend.y, here.y + e * bend.x);
            if (j + 1 == cells) d -= glm::vec2(-a * high.y, a * high.x);
            d -= glm::vec2(-a * done.y, a * done.x);
            const glm::vec2 p = pivot[std::size_t(j)];
            done = {d.x * p.x - d.y * p.y, d.x * p.y + d.y * p.x};
            work[j] = done;
            before = here;
            here = after;
        }
        glm::vec2 next = work[cells - 1];
        re[to] = next.x;
        im[to] = next.y;
        for (int j = cells - 2; j >= 0; --j) {
            const glm::vec2 u = upper[std::size_t(j)];
            next = {work[j].x - (u.x * next.x - u.y * next.y), work[j].y - (u.x * next.y + u.y * next.x)};
            re[from + j] = next.x;
            im[from + j] = next.y;
        }
    }
};

void Solution::march(int square, int index, std::vector<float>& sums) {
    const detail::SeaBeam& beam = bands.beams[std::size_t(index)];
    if (std::max({beam.energy[0], beam.energy[1], beam.energy[2], beam.energy[3]}) < 1e-5f) return;
    const Mask& mask = (*masks)[std::size_t(square)];
    const int n = desc->resolution;
    // Along the axis nearest to the beam: u, the steps, and v across it.
    const bool alongX = std::abs(beam.way.x) >= std::abs(beam.way.y);
    const double u = alongX ? beam.way.x : beam.way.y, v = alongX ? beam.way.y : beam.way.x;
    const bool back = u < 0.0;
    const double slant = v / std::abs(u);
    const std::size_t order = alongX ? 1 : 0;
    const double cell = mask.cell;
    const auto stretch = float(cell * std::sqrt(1.0 + slant * slant)); // m per step
    // A beam stands for waves of one length. Every other beam has another one of the band's, or all of them would lay
    // the same fringes beside an edge, which the many lengths of a sea blur.
    std::array<double, kMaxCascades> numbers = beam.swell ? bands.swellNumber : bands.windNumber;
    const double turnOf = double(index) * 0.6180339887498949;
    for (double& number : numbers) number /= 0.7 + 0.6 * (turnOf - std::floor(turnOf));

    // Which bands are marched as waves: those that hold some of this beam's energy and that the cells can show.
    std::array<WaveStep, kWaveBands> steps;
    std::array<bool, kWaveBands> waved{};
    const int reach = int(std::ceil(std::abs(slant) * double(n - 1)));
    const int low = (slant > 0.0 ? reach : 0) + kRim + 2; // the index of across 0 at the first step
    const int cells = n + reach + 2 * kRim + 4;
    for (std::size_t b = 0; b < std::size_t(kWaveBands); ++b) {
        waved[b] = beam.energy[b] >= 1e-5f && 2.0 * kPi / numbers[b] >= kShownCells * cell;
        if (waved[b]) steps[b].make(numbers[b], slant, cell, n + 2 * kRim + 4);
    }

    // The spread of a beam of energy: as wide as the sector it stands for, or its neighbours would show as rays behind
    // an edge, and a little by diffraction (the width of the first zone of waves of its longest band).
    const double sector = beam.swell ? 1.4 / double(kSwellBeams) : kPi / double(kWindBeams);
    const double turn = (1.0 + slant * slant) * std::sqrt(1.0 + slant * slant); // over cells that lie slanted
    const auto fanning = float(sector * sector / 12.0 * turn / cell);           // per metre since the edge
    double longest = 0.0;
    for (std::size_t b = 0; b < std::size_t(kBands); ++b)
        if (beam.energy[b] >= 1e-5f && (b >= waved.size() || !waved[b])) {
            longest = 2.0 * kPi / numbers[b];
            break;
        }
    const auto bending = float(std::clamp(0.045 * longest / cell, 0.02, 0.2) * turn);

    const Window* outside = square > 0 ? &windows[std::size_t(square) - 1][std::size_t(index)] : nullptr;
    const Mask& wide = (*masks)[0];
    // Where a step and a cell of this march lie in the widest square's.
    const double firstU = alongX ? mask.corner.x : mask.corner.y, firstV = alongX ? mask.corner.y : mask.corner.x;
    const double wideU = alongX ? wide.corner.x : wide.corner.y, wideV = alongX ? wide.corner.y : wide.corner.x;
    const auto wideStep = [&](double step) {
        const double at = firstU + (back ? double(n - 1) - step : step) * cell;
        const double k = (at - wideU) / wide.cell;
        return back ? double(n - 1) - k : k;
    };
    const auto outsideAt = [&](double step, double across) {
        if (!outside) return kOpen;
        State s = outside->at(wideStep(step), (firstV + across * cell - wideV) / wide.cell);
        // A band that the wide cells could not show as waves comes in with its energy.
        for (std::size_t b = std::size_t(outside->waves); b < std::size_t(kWaveBands); ++b) {
            s[kEnvelopes + 2 * b] = std::sqrt(std::clamp(1.0f - s[0], 0.0f, 1.0f));
            s[kEnvelopes + 2 * b + 1] = 0.0f;
        }
        return s;
    };

    const std::size_t room = std::size_t(cells) + 2;
    std::vector<float> lost(room, 0.0f), since(room, 0.0f), lostNext(room, 0.0f), sinceNext(room, 0.0f);
    // The open fetch, by place or one number, and the numbers of a State for it. The rows lie as those of Mask::closed.
    const std::vector<float>& again = mask.again[order];
    const bool placed = !again.empty(), opens = placed || desc->openFetch > 0.0f;
    const float even = desc->openFetch > 0.0f ? 1.0f / desc->openFetch : 0.0f;
    std::vector<float> opened(opens ? room : 0, 0.0f), openedNext(opened), passed(opened), passedNext(opened);
    std::array<std::vector<float>, kWaveBands> re, im;
    for (std::size_t b = 0; b < std::size_t(kWaveBands); ++b) {
        re[b].assign(room, 1.0f);
        im[b].assign(room, 0.0f);
    }
    std::vector<glm::vec2> scratch(room);
    // The cells that a coast or a wall keeps apart from their neighbours on the way out of this row.
    std::vector<std::uint8_t> held(room, 0);
    bool holds = false;
    const auto put = [&](int i, const State& s, float share) {
        const std::size_t at = std::size_t(i);
        lost[at] += (s[0] - lost[at]) * share;
        since[at] += (s[1] - since[at]) * share;
        if (opens) {
            opened[at] += (s[2] - opened[at]) * share;
            passed[at] += (s[3] - passed[at]) * share;
        }
        for (std::size_t b = 0; b < std::size_t(kWaveBands); ++b) {
            re[b][at] += (s[kEnvelopes + 2 * b] - re[b][at]) * share;
            im[b][at] += (s[kEnvelopes + 2 * b + 1] - im[b][at]) * share;
        }
    };
    if (outside)
        for (int i = 0; i < cells; ++i) put(i, outsideAt(0.0, double(i - low)), 1.0f);

    // What the finer squares take from this march.
    std::vector<Window*> leave;
    if (square == 0) {
        for (std::size_t f = 0; f < windows.size(); ++f) {
            const Mask& fine = (*masks)[f + 1];
            Window& window = windows[f][std::size_t(index)];
            const double margin = double(kRim + 3) * fine.cell + 2.0 * cell;
            const double u0 = (alongX ? fine.corner.x : fine.corner.y) - margin;
            const double v0 = (alongX ? fine.corner.y : fine.corner.x) - margin;
            const double size = double(n - 1) * fine.cell + 2.0 * margin;
            double s0 = (u0 - firstU) / cell, s1 = (u0 + size - firstU) / cell;
            if (back) {
                std::swap(s0, s1);
                s0 = double(n - 1) - s0;
                s1 = double(n - 1) - s1;
            }
            const int stepFrom = std::clamp(int(std::floor(s0)), 0, n - 1);
            const int stepTo = std::clamp(int(std::ceil(s1)), 0, n - 1);
            const int acrossFrom = std::clamp(int(std::floor((v0 - firstV) / cell)), 0, n - 1);
            const int acrossTo = std::clamp(int(std::ceil((v0 + size - firstV) / cell)), 0, n - 1);
            window.step = stepFrom;
            window.steps = stepTo - stepFrom + 1;
            window.across = acrossFrom;
            window.width = acrossTo - acrossFrom + 1;
            window.waves = waved[1] ? 2 : waved[0] ? 1 : 0;
            window.states.resize(std::size_t(window.steps) * std::size_t(window.width));
            leave.push_back(&window);
        }
    }

    // The barriers. Along the way of the beam (the sheared cells of this march) each covers an interval across it, and
    // a cell meets it on the step in which the barrier's middle line passes the cell: once, however it slants, so that
    // nothing leaks between two rows; at an end a cell is covered by its part.
    std::vector<Cut> cuts, fronts; // fronts: the cells that a line keeps apart
    for (const Line& line : lines) {
        const auto place = [&](glm::dvec2 p) { // steps along, sheared cells across
            const double k = ((alongX ? p.x : p.y) - firstU) / cell;
            const double along = back ? double(n - 1) - k : k;
            return glm::dvec2(along, ((alongX ? p.y : p.x) - firstV) / cell - slant * along);
        };
        // A free end is half its width broad on both sides. Lines that meet go on a little into each other. Where the
        // other one carries on, it has the waves from there, or a mound in many pieces would cut them twice: two that
        // share an end meet at the border of a cell. At a bend that is the outermost place of both for this beam, the
        // first of them is broad.
        glm::dvec2 ends[2] = {line.from, line.to};
        double broad[2] = {1.0, 1.0}, border[2] = {kNowhere, kNowhere};
        const glm::dvec2 way = glm::normalize(line.to - line.from);
        for (int e = 0; e < 2; ++e) {
            const glm::dvec2 p = e == 0 ? line.from : line.to;
            const double here = place(p).y, mine = place(e == 0 ? line.to : line.from).y - here;
            bool meets = false;
            for (const Line& other : lines) {
                if (&other == &line) continue;
                const glm::dvec2 d = other.to - other.from;
                const glm::dvec2 q =
                    other.from + d * std::clamp(glm::dot(p - other.from, d) / glm::dot(d, d), 0.0, 1.0);
                const double apart = glm::length(p - q);
                if (apart > std::max(0.5 * (other.width + line.width), 0.25 * cell)) continue;
                meets = true;
                const double one = place(other.from).y - here, two = place(other.to).y - here;
                const double beyond = mine > 0.0 ? -std::min(one, two) : std::max(one, two);
                if (beyond > 0.5 || &other < &line) broad[e] = 0.0;
                if (beyond > 0.5 && apart < 0.1 * cell) border[e] = std::floor(0.5 * (here + place(q).y)) + 0.5;
            }
            if (meets) ends[e] += way * ((e == 0 ? -0.75 : 0.75) * cell);
        }
        const glm::dvec2 a = place(ends[0]), b = place(ends[1]);
        const glm::dvec2 normal = place(line.from + glm::dvec2(-way.y, way.x)) - place(line.from);
        const double half = 0.5 * line.width * std::abs(normal.y);
        const double low0 = border[0] == kNowhere ? a.y - half * broad[0] : border[0];
        const double low1 = border[1] == kNowhere ? b.y - half * broad[1] : border[1];
        const double high0 = border[0] == kNowhere ? a.y + half * broad[0] : border[0];
        const double high1 = border[1] == kNowhere ? b.y + half * broad[1] : border[1];
        const double from = std::min(low0, low1), to = std::max(high0, high1);
        // Rows of piles take more from waves that run through them at a slant. What gets over and through a mound hardly
        // depends on it (measured up to 60 degrees: van der Meer et al. 2005, doi.org/10.1016/j.coastaleng.2005.09.005).
        const double facing = std::abs(glm::dot(glm::dvec2(-way.y, way.x), beam.way));
        const double lets = line.lets > kMound ? std::pow(line.lets, 1.0 / std::max(facing, 0.3)) : line.lets;
        for (int i = std::max(int(std::floor(from)), -low); i <= std::min(int(std::ceil(to)), cells - 1 - low); ++i) {
            const double covered = std::min(double(i) + 0.5, to) - std::max(double(i) - 0.5, from);
            if (covered <= 0.0) continue;
            const double t = std::abs(b.y - a.y) > 1e-9 ? std::clamp((double(i) - a.y) / (b.y - a.y), 0.0, 1.0) : 0.5;
            const double at = a.x + (b.x - a.x) * t;
            if (at >= 0.0 && at < double(n - 1))
                cuts.push_back({int(at), i + low, float(1.0 - std::min(covered, 1.0) * (1.0 - lets))});
        }
        // Beside a slanting line lie cells that the march has already taken over it and cells still in front of it. What
        // spreads sideways between them would run through the line uncut, so a mole keeps them apart as a closed wall
        // does. Between piles the waves spread as in open water.
        if (line.lets > kMound) continue;
        // On every step the cells in which it lies, from where it enters the step to where it leaves it.
        const glm::dvec2 &p = a.x <= b.x ? a : b, &q = a.x <= b.x ? b : a;
        const auto acrossAt = [&](double step) {
            return q.x - p.x > 1e-9 ? p.y + (q.y - p.y) * std::clamp((step - p.x) / (q.x - p.x), 0.0, 1.0) : p.y;
        };
        for (int step = std::max(int(std::floor(p.x)), 0); step <= std::min(int(std::floor(q.x)), n - 2); ++step) {
            const double in = acrossAt(double(step)), out = q.x <= double(step + 1) ? q.y : acrossAt(double(step + 1));
            const double part = std::min(q.x, double(step + 1)) - std::max(p.x, double(step));
            if (part < 0.5 && std::abs(out - in) < 0.5) continue; // a short end
            const int from0 = std::max(int(std::lround(std::min(in, out))) + low, 0);
            const int to0 = std::min(int(std::lround(std::max(in, out))) + low, cells - 1);
            for (int i = from0; i <= to0; ++i) fronts.push_back({step, i, 0.0f});
        }
    }
    const auto sooner = [](const Cut& x, const Cut& y) { return x.step != y.step ? x.step < y.step : x.cell < y.cell; };
    std::sort(cuts.begin(), cuts.end(), sooner);
    std::sort(fronts.begin(), fronts.end(), sooner);
    auto cut = cuts.begin(), front = fronts.begin();

    const std::array<BandShares, detail::kGrowthSteps>& grows = growth[beam.swell ? 1u : 0u];
    const std::vector<std::uint8_t>& closed = mask.closed[order];
    const auto rowOf = [&](int step) { return back ? n - 1 - step : step; };
    for (int step = 0; step < n; ++step) {
        const double shift = slant * double(step); // where the cell of across 0 at the first step lies now
        // The window of this row, its rim included.
        const int first = low + int(std::ceil(-shift)) - kRim,
                  last = low + int(std::floor(double(n - 1) - shift)) + kRim;
        if (step > 0) {
            // Energy: what was lost spreads to both sides, more the farther from the edge it was lost at.
            for (int i = first; i <= last; ++i) {
                const std::size_t at = std::size_t(i);
                // Between two cells the nearer edge counts: the smaller distance of the two that have one.
                lostNext[at] = lost[at];
                sinceNext[at] = since[at];
                if (opens) {
                    openedNext[at] = opened[at];
                    passedNext[at] = passed[at];
                }
            }
            const auto away = [&](std::size_t at) { return lost[at] > kNoLoss ? since[at] / lost[at] : 1e9f; };
            float here = away(std::size_t(first));
            for (int i = first; i < last; ++i) {
                const std::size_t at = std::size_t(i);
                const float next = away(at + 1);
                const float edge = std::min(here, next);
                here = next;
                if (edge > 1e8f || (holds && (held[at] | held[at + 1]) != 0)) continue;
                const float share = std::min(bending + fanning * edge, 0.45f);
                const float flow = share * (lost[at + 1] - lost[at]), late = share * (since[at + 1] - since[at]);
                lostNext[at] += flow;
                lostNext[at + 1] -= flow;
                sinceNext[at] += late;
                sinceNext[at + 1] -= late;
                if (opens) {
                    const float open = share * (opened[at + 1] - opened[at]), came = share * (passed[at + 1] - passed[at]);
                    openedNext[at] += open;
                    openedNext[at + 1] -= open;
                    passedNext[at] += came;
                    passedNext[at + 1] -= came;
                }
            }
            const float* rate = placed ? again.data() + std::size_t(rowOf(step)) * std::size_t(n) : nullptr;
            const int nearest = int(std::lround(shift)) - low; // the square's own cell beside a sheared one
            for (int i = first; i <= last; ++i) {
                const std::size_t at = std::size_t(i);
                lost[at] = lostNext[at] > kNoLoss ? lostNext[at] : 0.0f;
                since[at] = lostNext[at] > kNoLoss ? sinceNext[at] + lost[at] * stretch : 0.0f;
                if (opens) {
                    const float each = placed ? rate[std::clamp(i + nearest, 0, n - 1)] : even;
                    opened[at] = lostNext[at] > kNoLoss ? openedNext[at] + lost[at] * stretch * each : 0.0f;
                    passed[at] = lostNext[at] > kNoLoss ? passedNext[at] : 0.0f;
                }
            }
            for (std::size_t b = 0; b < std::size_t(kWaveBands); ++b)
                if (waved[b])
                    for (int from = first + 1; from < last; ++from) {
                        if (held[std::size_t(from)] != 0) continue;
                        int to = from;
                        while (to + 1 < last && held[std::size_t(to) + 1] == 0) ++to;
                        steps[b].run(re[b].data(), im[b].data(), from, to, from > first + 1, to + 1 < last,
                                     scratch.data());
                        from = to;
                    }
            if (holds) {
                std::fill(held.begin(), held.end(), std::uint8_t(0));
                holds = false;
            }
        }
        // The rim takes over what comes from outside.
        for (int q = 0; q < kRim; ++q) {
            const float share = q < 2 ? 1.0f : float((kRim - q) * (kRim - q)) / float(kRim * kRim);
            put(first + q, outsideAt(double(step), double(first + q - low) + shift), share);
            put(last - q, outsideAt(double(step), double(last - q - low) + shift), share);
        }

        // What gets here: before the row's own obstacles, so that the face of a wall and a beach have the whole sea.
        const int base = low + int(std::floor(-shift));
        const auto part = float(-shift - std::floor(-shift));
        const std::size_t row = std::size_t(rowOf(step));
        float* sum = sums.data() + row * std::size_t(n) * kBands;
        for (int y = 0; y < n; ++y, sum += kBands) {
            const std::size_t at = std::size_t(base + y);
            const float gone = lost[at] + (lost[at + 1] - lost[at]) * part;
            BandShares stands;
            stands.fill(0.0f);
            if (gone > kNoLoss) {
                const float run = std::max((since[at] + (since[at + 1] - since[at]) * part) / gone, 1.0f);
                // The table's place from the number's own bits: steps that lie evenly between its powers of two.
                static_assert(detail::kGrowthPerOctave == 4);
                const std::uint32_t bits = std::bit_cast<std::uint32_t>(run) - (127u << 23);
                const std::uint32_t place = std::min(bits >> 21, std::uint32_t(detail::kGrowthSteps - 2));
                const float between = std::min(float(bits - (place << 21)) * (1.0f / float(1u << 21)), 1.0f);
                const BandShares &g0 = grows[place], &g1 = grows[place + 1];
                for (std::size_t b = 0; b < std::size_t(kBands); ++b) stands[b] = g0[b] + (g1[b] - g0[b]) * between;
                if (opens) {
                    const float raised = raisedAgain(gone, opened[at] + (opened[at + 1] - opened[at]) * part,
                                                     passed[at] + (passed[at + 1] - passed[at]) * part);
                    for (float& share : stands) share = std::max(share, raised);
                }
            }
            for (std::size_t b = 0; b < std::size_t(kBands); ++b) {
                float energy = 1.0f - gone;
                if (b < std::size_t(kWaveBands) && waved[b]) {
                    const float x = re[b][at] + (re[b][at + 1] - re[b][at]) * part;
                    const float z = im[b][at] + (im[b][at + 1] - im[b][at]) * part;
                    energy = x * x + z * z;
                }
                sum[b] += beam.energy[b] * (energy + (1.0f - energy) * stands[b]);
            }
        }
        for (Window* window : leave) {
            const int k = step - window->step;
            if (k < 0 || k >= window->steps) continue;
            State* to = window->states.data() + std::size_t(k) * std::size_t(window->width);
            for (int y = 0; y < window->width; ++y) {
                const std::size_t at = std::size_t(base + window->across + y);
                const auto mix = [&](const std::vector<float>& f) { return f[at] + (f[at + 1] - f[at]) * part; };
                to[y][0] = mix(lost);
                to[y][1] = mix(since);
                to[y][2] = opens ? mix(opened) : 0.0f;
                to[y][3] = opens ? mix(passed) : 0.0f;
                for (std::size_t b = 0; b < std::size_t(kWaveBands); ++b) {
                    to[y][kEnvelopes + 2 * b] = mix(re[b]);
                    to[y][kEnvelopes + 2 * b + 1] = mix(im[b]);
                }
            }
        }
        if (step + 1 == n) break;

        // What is closed on this row and on the way from it to the next one, and the barriers on that way.
        const auto pass = [&](std::size_t at, float t) {
            if (t >= 1.0f) return;
            const float kept = t * t, left = 1.0f - (1.0f - lost[at]) * kept;
            if (opens) {
                // The sea that had stood again meets the barrier too, and the same share of it gets on. Behind a mound
                // the way to the whole sea starts anew, behind piles it goes back to where so much stood.
                const float stood = kept > 0.0f ? kept * lost[at] * raisedAgain(lost[at], opened[at], passed[at]) : 0.0f;
                const float run = lost[at] > kNoLoss ? opened[at] / lost[at] : 0.0f;
                passed[at] = t > float(kMound) ? kept * passed[at] : stood;
                const float rest = (stood - passed[at]) / std::max(left - passed[at], kNoLoss);
                opened[at] = t > float(kMound) ? left * std::min(run, runFor(rest)) : 0.0f;
            }
            lost[at] = left;
            since[at] *= t > float(kMound) ? kept : 0.0f; // what the wind alone had raised
            for (std::size_t b = 0; b < std::size_t(kWaveBands); ++b) {
                re[b][at] *= t;
                im[b][at] *= t;
            }
        };
        for (; cut != cuts.end() && cut->step == step; ++cut) pass(std::size_t(cut->cell), cut->through);
        for (; front != fronts.end() && front->step == step; ++front) {
            held[std::size_t(front->cell)] = 1;
            holds = true;
        }
        const std::size_t next = std::size_t(rowOf(step + 1));
        if (mask.rowClosed[order][row] == 0 && mask.rowClosed[order][next] == 0) continue;
        const std::uint8_t* here = closed.data() + row * std::size_t(n);
        const std::uint8_t* there = closed.data() + next * std::size_t(n);
        // Between the cells of a row.
        const auto read = [&](const std::uint8_t* cellsOf, int y0, float f) {
            const float a = y0 >= 0 && y0 < n ? float(cellsOf[y0]) : 0.0f;
            const float b = y0 + 1 >= 0 && y0 + 1 < n ? float(cellsOf[y0 + 1]) : 0.0f;
            return (a + (b - a) * f) * (1.0f / 255.0f);
        };
        const double half = shift + 0.5 * slant, ahead = shift + slant; // half way to the next row, and on it
        const int own0 = int(std::floor(shift)) - low, half0 = int(std::floor(half)) - low;
        const int ahead0 = int(std::floor(ahead)) - low;
        const auto ownPart = float(shift - std::floor(shift)), halfPart = float(half - std::floor(half));
        const auto aheadPart = float(ahead - std::floor(ahead));
        for (int i = base; i <= base + n; ++i) {
            const float between = 0.5f * (read(here, i + half0, halfPart) + read(there, i + half0, halfPart));
            const float own = read(here, i + own0, ownPart);
            pass(std::size_t(i), std::clamp(1.5f - 2.0f * std::max(own, between), 0.0f, 1.0f));
            // Land that goes on into the next row: the waves beside it run along it and not through it.
            if (std::max(own, between) >= 0.75f &&
                std::max({read(there, i + ahead0, aheadPart), read(there, i + ahead0 - 1, aheadPart),
                          read(there, i + ahead0 + 1, aheadPart)}) >= 0.5f) {
                held[std::size_t(i)] = 1;
                holds = true;
            }
        }
    }
}

void Solution::marchBeams(int square, int job) {
    QUENCH_PROFILE_ZONE("water.shelter.march");
    const Stopwatch watch(work);
    const std::size_t size = std::size_t(desc->resolution) * std::size_t(desc->resolution) * std::size_t(kBands);
    std::vector<float> sums;
    // The beams of a job march along the same axis for the most part; each of the two orders has its own sum.
    for (std::size_t order = 0; order < 2; ++order) {
        bool any = false;
        for (int i = job * kBeamsPerJob; i < std::min((job + 1) * kBeamsPerJob, kBeams); ++i) {
            const detail::SeaBeam& beam = bands.beams[std::size_t(i)];
            const bool alongX = std::abs(beam.way.x) >= std::abs(beam.way.y);
            if ((alongX ? 1u : 0u) != order) continue;
            if (!any) sums.assign(size, 0.0f);
            any = true;
            march(square, i, sums);
        }
        if (!any) continue;
        const std::scoped_lock lock(adding);
        std::vector<std::uint32_t>& total = energy[order];
        if (total.size() != size) total.assign(size, 0);
        for (std::size_t i = 0; i < size; ++i)
            total[i] += std::uint32_t(std::clamp(sums[i], 0.0f, 2.0f) * kEnergySteps + 0.5f);
    }
}

void Solution::finishSquare(int square) {
    QUENCH_PROFILE_ZONE("water.shelter.finish");
    const Stopwatch watch(work);
    const int n = desc->resolution;
    const Mask& mask = (*masks)[std::size_t(square)];
    std::uint8_t* texels = maps->texels.data() + maps->squareBytes() * std::size_t(square);
    // The beams that a job left out as too weak are open sea: the shares add up over those that were marched.
    BandShares whole{};
    for (const detail::SeaBeam& beam : bands.beams)
        if (std::max({beam.energy[0], beam.energy[1], beam.energy[2], beam.energy[3]}) >= 1e-5f)
            for (std::size_t b = 0; b < whole.size(); ++b) whole[b] += beam.energy[b];
    std::array<bool, kBands> empty{};
    for (std::size_t b = 0; b < whole.size(); ++b) empty[b] = whole[b] < 0.5f; // a band without waves

    // The chop in front of walls that send waves back.
    struct Wall {
        glm::vec2 from, to;
        float back;
    };
    std::vector<Wall> walls;
    for (const ShelterBarrier& barrier : desc->barriers)
        if (barrier.reflects > 0.0f) walls.push_back({barrier.from, barrier.to, std::min(barrier.reflects, 1.0f)});
    BandShares carry{}; // how far what a wall sends back is seen (m): a wave and a half of the band's
    for (std::size_t b = 0; b < carry.size(); ++b) carry[b] = float(1.5 * 2.0 * kPi / bands.windNumber[b]);

    // What gets here, the root of it as the height goes.
    const std::size_t cells = std::size_t(n) * std::size_t(n);
    std::vector<BandShares> shares(cells);
    for (int z = 0; z < n; ++z) {
        for (int x = 0; x < n; ++x) {
            const std::size_t at = std::size_t(z) * std::size_t(n) + std::size_t(x);
            const std::size_t turned = std::size_t(x) * std::size_t(n) + std::size_t(z);
            for (std::size_t b = 0; b < std::size_t(kBands); ++b) {
                std::uint64_t sum = 0;
                if (!energy[0].empty()) sum += energy[0][at * kBands + b];
                if (!energy[1].empty()) sum += energy[1][turned * kBands + b];
                shares[at][b] = empty[b] ? 1.0f : std::sqrt(float(double(sum) / double(kEnergySteps)) / whole[b]);
            }
        }
    }
    // Land takes the shares of the water beside it, for the wash that runs up a beach and for the picture between the
    // middles of the cells.
    std::vector<std::uint8_t> known(cells);
    for (std::size_t i = 0; i < cells; ++i) known[i] = mask.closed[0][i] == 0;
    std::vector<std::size_t> shore, next;
    for (std::size_t i = 0; i < cells; ++i)
        if (known[i] == 0) shore.push_back(i);
    for (int pass = 0; pass < kAshore && !shore.empty(); ++pass) {
        std::vector<std::pair<std::size_t, BandShares>> found;
        next.clear();
        for (const std::size_t i : shore) {
            const int x = int(i % std::size_t(n)), z = int(i / std::size_t(n));
            BandShares sum{};
            int count = 0;
            for (int dz = -1; dz <= 1; ++dz)
                for (int dx = -1; dx <= 1; ++dx) {
                    if (x + dx < 0 || x + dx >= n || z + dz < 0 || z + dz >= n) continue;
                    const std::size_t j = std::size_t(z + dz) * std::size_t(n) + std::size_t(x + dx);
                    if (known[j] == 0) continue;
                    for (std::size_t b = 0; b < sum.size(); ++b) sum[b] += shares[j][b];
                    ++count;
                }
            if (count == 0) {
                next.push_back(i);
                continue;
            }
            for (float& share : sum) share /= float(count);
            found.emplace_back(i, sum);
        }
        for (const auto& [i, sum] : found) {
            shares[i] = sum;
            known[i] = 1;
        }
        std::swap(shore, next);
    }

    const auto cell = float(mask.cell);
    for (int z = 0; z < n; ++z) {
        for (int x = 0; x < n; ++x) {
            const std::size_t at = std::size_t(z) * std::size_t(n) + std::size_t(x);
            BandShares raised{};
            if (!walls.empty()) {
                const glm::vec2 p = glm::vec2(mask.corner) + glm::vec2(float(x), float(z)) * cell;
                for (const Wall& wall : walls) {
                    float along = 0.0f;
                    const float away = segmentDistance(p, wall.from, wall.to, along);
                    if (away > 3.0f * carry[0]) continue;
                    for (std::size_t b = 0; b < carry.size(); ++b)
                        if (carry[b] > cell)
                            raised[b] = std::max(raised[b], wall.back * wall.back * std::exp(-away / carry[b]));
                }
            }
            for (std::size_t b = 0; b < std::size_t(kBands); ++b) {
                const float share = shares[at][b] * std::sqrt(1.0f + raised[b]);
                texels[at * kBands + b] =
                    std::uint8_t(std::clamp(share * (255.0f / QUENCH_WATER_SHELTER_TOP) + 0.5f, 0.0f, 255.0f));
            }
        }
    }
    for (std::vector<std::uint32_t>& total : energy) std::fill(total.begin(), total.end(), 0u);
}

// The parts of a sea state that a field depends on.
bool sameSea(const SeaState& a, const SeaState& b) {
    return a.windSpeed == b.windSpeed && a.windDirection == b.windDirection && a.fetch == b.fetch &&
           a.depth == b.depth && a.alignment == b.alignment && a.swellHeight == b.swellHeight &&
           a.swellPeriod == b.swellPeriod && a.swellDirection == b.swellDirection;
}

} // namespace

struct Shelter::Impl {
    std::shared_ptr<const ShelterDesc> desc = std::make_shared<const ShelterDesc>();
    std::shared_ptr<const std::vector<Mask>> masks; // of `desc`, once the first solution has made them
    ShelterField field;
    std::shared_ptr<Solution> running;
    Job job; // the last of `running`
    bool solved = false;
    bool changed = true;
    bool waiting = false;  // another sea than the last solution's, not begun yet
    SeaState sea{};        // the last solution's
    float patch = 0.0f;    // and its first cascade's patch
    double waited = 1e9;   // since the last solution started (s)
    double lastWork = 0.0; // ms

    std::shared_ptr<Solution> begin(const Waves& waves) {
        auto solution = std::make_shared<Solution>();
        solution->desc = desc;
        solution->masks = masks;
        sea = waves.sea();
        patch = waves.patchLength(0);
        solution->sea = sea;
        solution->patch = double(patch);
        changed = false;
        waiting = false;
        waited = 0.0;
        return solution;
    }
    void take(const Solution& solution, bool fade) {
        masks = changed ? nullptr : solution.masks;
        lastWork = double(solution.work.load()) * 1e-6;
        field.before = fade ? field.maps : nullptr;
        field.maps = solution.maps;
        field.shown = fade && desc->fadeTime > 0.0f ? 0.0f : 1.0f;
        if (field.shown >= 1.0f) field.before = nullptr;
        solved = true;
    }
};

Shelter::Shelter() : m_impl(std::make_unique<Impl>()) {}
Shelter::Shelter(ShelterDesc desc) : Shelter() { setDesc(std::move(desc)); }
Shelter::~Shelter() = default;
Shelter::Shelter(Shelter&&) noexcept = default;
Shelter& Shelter::operator=(Shelter&&) noexcept = default;

void Shelter::setDesc(ShelterDesc desc) {
    desc.resolution = std::clamp(desc.resolution, 64, 1024);
    QUENCH_ASSERT(desc.squares.size() <= std::size_t(QUENCH_WATER_SHELTER_MAPS), "ShelterDesc: too many squares");
    if (desc.squares.size() > std::size_t(QUENCH_WATER_SHELTER_MAPS))
        desc.squares.resize(std::size_t(QUENCH_WATER_SHELTER_MAPS));
    const std::size_t cells = std::size_t(desc.resolution) * std::size_t(desc.resolution);
    const auto broken = std::erase_if(desc.squares, [&](const ShelterSquare& square) {
        return !(square.side > 0.0f) || (!square.depth.empty() && square.depth.size() != cells) ||
               (!square.openFetch.empty() && square.openFetch.size() != cells);
    });
    QUENCH_ASSERT(broken == 0, "ShelterSquare: a side and a depth per cell of ShelterDesc::resolution");
    (void)broken;
    m_impl->desc = std::make_shared<const ShelterDesc>(std::move(desc));
    m_impl->masks = nullptr;
    m_impl->changed = true;
}

const ShelterDesc& Shelter::desc() const { return *m_impl->desc; }
const ShelterField& Shelter::field() const { return m_impl->field; }
void Shelter::setPaint(int paint) { m_impl->field.paint = paint; }
bool Shelter::changing() const { return m_impl->waiting || m_impl->running != nullptr || m_impl->field.shown < 1.0f; }
double Shelter::lastWork() const { return m_impl->lastWork; }

void Shelter::solve(const Waves& waves) {
    Impl& m = *m_impl;
    m.running = nullptr;
    m.job = {};
    if (m.desc->squares.empty() || waves.cascades() == 0) {
        m.field = {.paint = m.field.paint};
        m.changed = false;
        m.solved = false;
        return;
    }
    const std::shared_ptr<Solution> solution = m.begin(waves);
    solution->prepare();
    for (int square = 0; square < int(m.desc->squares.size()); ++square) {
        for (int job = 0; job < kJobs; ++job) solution->marchBeams(square, job);
        solution->finishSquare(square);
    }
    m.take(*solution, false);
}

void Shelter::update(const Waves& waves, double seconds, JobSystem& jobs) {
    QUENCH_PROFILE_ZONE("water.shelter.update");
    Impl& m = *m_impl;
    seconds = std::max(seconds, 0.0);
    m.waited += seconds;
    if (m.field.shown < 1.0f) {
        m.field.shown =
            m.desc->fadeTime > 0.0f ? std::min(m.field.shown + float(seconds) / m.desc->fadeTime, 1.0f) : 1.0f;
        if (m.field.shown >= 1.0f) m.field.before = nullptr;
    }
    if (m.running) {
        if (!m.running->done.load(std::memory_order_acquire) || m.field.shown < 1.0f) return;
        m.take(*m.running, m.solved);
        m.running = nullptr;
        m.job = {};
    }
    if (m.desc->squares.empty() || waves.cascades() == 0) {
        m.field = {.paint = m.field.paint};
        m.solved = false;
        m.changed = false;
        m.waiting = false;
        return;
    }
    m.waiting = m.changed || !sameSea(m.sea, waves.sea()) || m.patch != waves.patchLength(0);
    if (!m.waiting || (m.solved && m.waited < double(m.desc->fadeTime))) return;
    const std::shared_ptr<Solution> solution = m.begin(waves);
    m.running = solution;
    Job before = jobs.run("water.shelter", [solution] { solution->prepare(); }, JobPriority::Low);
    for (int square = 0; square < int(m.desc->squares.size()); ++square) {
        before = jobs.parallelFor("water.shelter", std::uint32_t(kJobs), 1,
                                  [solution, square](std::uint32_t from, std::uint32_t to) {
                                      for (std::uint32_t job = from; job < to; ++job)
                                          solution->marchBeams(square, int(job));
                                  },
                                  JobPriority::Low, {&before, 1});
        before = jobs.run("water.shelter", [solution, square] { solution->finishSquare(square); }, JobPriority::Low,
                          {&before, 1});
    }
    m.job = jobs.run("water.shelter", [solution] { solution->done.store(true, std::memory_order_release); },
                     JobPriority::Low, {&before, 1});
}

float moundTransmission(float freeboard, float crest, float height, float length, float slope) {
    if (height <= 0.0f || length <= 0.0f) return 0.0f;
    const float steepness = slope / std::sqrt(height / length); // the breaker parameter of the seaward face
    const float through =
        0.64f * std::pow(std::max(crest, 0.1f) / height, -0.31f) * (1.0f - std::exp(-0.5f * steepness));
    return std::clamp(-0.4f * freeboard / height + through, 0.075f, 0.8f);
}

} // namespace quench::water
