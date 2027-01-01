#include "SeaBands.h"

#include <quench/water/Water.h>

#include <quench/core/Assert.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace quench::water {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kGravity = 9.81;
// The water's surface tension over its density (m^3/s^2): it speeds up waves shorter than about 2 cm.
constexpr double kTension = 7.4e-5;
// The wind sea's and the swell's peak enhancement (JONSWAP's gamma), and the swell's directional spreading (the
// power of cos^2s: a narrow fan).
constexpr double kWindGamma = 3.3;
constexpr double kSwellGamma = 8.0;
constexpr double kSwellSpread = 40.0;
// The fan of ways (rad) that hold a swell's energy (over 99.5 % of that spreading), for the shelter's solver.
constexpr double kSwellFan = 1.4;
// The shortest wave of the spectrum's integrals (m): shorter ripples are damped by the water's viscosity.
constexpr double kShortestWave = 0.01;

double sq(double v) { return v * v; }

// omega(k) of gravity-capillary waves in water of a depth, and its derivative (the group velocity).
struct Dispersion {
    double omega = 0.0;
    double group = 0.0;
};

Dispersion dispersion(double k, double depth) {
    const double kh = std::min(k * depth, 30.0);
    const double th = std::tanh(kh);
    const double g = kGravity + kTension * k * k;
    const double omega = std::sqrt(g * k * th);
    const double d = (kGravity + 3.0 * kTension * k * k) * th + g * k * depth * (1.0 - th * th);
    return {omega, omega > 0.0 ? d / (2.0 * omega) : 0.0};
}

// The wave number of an angular frequency (gravity waves; a few steps of a fixed point from deep water's).
double waveNumber(double omega, double depth) {
    double k = omega * omega / kGravity;
    for (int i = 0; i < 24; ++i) k = omega * omega / (kGravity * std::tanh(std::min(k * depth, 30.0)));
    return k;
}

// JONSWAP: the variance of the height per rad/s.
double jonswap(double w, double alpha, double peak, double gamma) {
    if (w <= 0.0 || peak <= 0.0) return 0.0;
    const double sigma = w <= peak ? 0.07 : 0.09;
    const double r = std::exp(-sq(w - peak) / (2.0 * sq(sigma * peak)));
    return alpha * sq(kGravity) / (w * w * w * w * w) * std::exp(-1.25 * sq(sq(peak / w))) * std::pow(gamma, r);
}

// The TMA correction (Kitaigorodskii's depth attenuation): what water of a depth leaves of a deep-water spectrum.
double tma(double w, double depth) {
    const double wh = w * std::sqrt(depth / kGravity);
    if (wh <= 1.0) return 0.5 * wh * wh;
    if (wh < 2.0) return 1.0 - 0.5 * sq(2.0 - wh);
    return 1.0;
}

// The wind's speed over the peak waves' at which a sea's spreading stops narrowing its short waves' (Spectrum).
constexpr double kYoungestSea = 2.5;
// The peak enhancement of the youngest seas (Spectrum).
constexpr double kYoungestGamma = 5.9;
// A basin's slosh has no waves of a frequency much over this many times its peak's.
constexpr double kSloshCut = 2.2;
// A basin's stir (WaterDesc::stir): the length of its dominant waves (m), and no waves of a frequency much over
// kStirCut times theirs.
constexpr double kStirLength = 0.3;
constexpr double kStirCut = 2.2;

// The share of a frequency's energy per radian of direction, `theta` from the mean direction: cos^2s(theta / 2),
// normalized over the circle.
double spreading(double theta, double s) {
    const double q = std::tgamma(s + 1.0) / (2.0 * std::sqrt(kPi) * std::tgamma(s + 0.5));
    return q * std::pow(std::abs(std::cos(theta * 0.5)), 2.0 * s);
}

// The variance of the sea's height per unit of wave vector area: S(kx, kz) in m^2 / (rad/m)^2.
class Spectrum {
public:
    // `sloshHeight` (m, significant) and `sloshLength` (m, its dominant waves'): a basin's slosh, none at 0;
    // `stirHeight` and `stirLength` the same of its stir.
    explicit Spectrum(const SeaState& sea, double sloshHeight = 0.0, double sloshLength = 0.0, double stirHeight = 0.0,
                      double stirLength = 0.0)
        : m_depth(std::max(double(sea.depth), 0.5)), m_scale(sq(double(sea.amplitude))),
          m_alignment(std::clamp(double(sea.alignment), 0.0, 1.0)) {
        const double speed = std::max(double(sea.windSpeed), 0.0);
        if (speed > 0.05) {
            // Fetch-limited growth (JONSWAP), up to the fully developed sea of the wind's speed (Pierson-Moskowitz).
            const double fetch = std::max(double(sea.fetch), 1.0);
            m_speed = speed;
            m_alpha = std::max(0.076 * std::pow(sq(speed) / (fetch * kGravity), 0.22), 0.0081);
            m_peak = std::max(22.0 * std::cbrt(sq(kGravity) / (speed * fetch)), 0.855 * kGravity / speed);
            // A young sea's peak stands higher and narrower over the rest of its spectrum: the peak enhancement by
            // the wind's speed over the peak waves' (Donelan, Hamilton and Hui 1985: 1.7 + 6 log10(U / c_p), fitted
            // up to U / c_p = 5), never under JONSWAP's mean 3.3, so seas up to U / c_p = 1.85 are as they were. A
            // basin's chop (U / c_p of 20 and more) takes the fit's last value, 5.9: its crests march in trains,
            // and its height comes nearer to the fetch laws' (which the mean enhancement leaves a third short).
            m_gamma = std::clamp(1.7 + 6.0 * std::log10(std::max(speed * m_peak / kGravity, 1.0)), kWindGamma,
                                 kYoungestGamma);
        }
        const glm::dvec2 wind = glm::dvec2(sea.windDirection);
        m_windAngle = glm::length(wind) > 1e-9 ? std::atan2(wind.y, wind.x) : 0.0;
        const glm::dvec2 swell = glm::dvec2(sea.swellDirection);
        m_swellAngle = glm::length(swell) > 1e-9 ? std::atan2(swell.y, swell.x) : 0.0;
        if (sea.swellHeight > 0.0f && sea.swellPeriod > 1.0f) {
            m_swellPeak = 2.0 * kPi / double(sea.swellPeriod);
            m_swellScale = 1.0;
            const double m0 = integrate([&](double w, double) { return swellOmega(w); });
            m_swellScale = m0 > 0.0 ? sq(double(sea.swellHeight) / 4.0) / m0 : 0.0;
        }
        if (sloshHeight > 0.0 && sloshLength > 0.0) {
            m_sloshPeak = dispersion(2.0 * kPi / sloshLength, m_depth).omega;
            m_sloshScale = 1.0;
            const double m0 = integrate([&](double w, double) { return sloshOmega(w); });
            m_sloshScale = m0 > 0.0 ? sq(sloshHeight / 4.0) / m0 : 0.0;
        }
        if (stirHeight > 0.0 && stirLength > 0.0) {
            m_stirPeak = dispersion(2.0 * kPi / stirLength, m_depth).omega;
            m_stirScale = 1.0;
            const double m0 = integrate([&](double w, double) { return stirOmega(w); });
            m_stirScale = m0 > 0.0 ? sq(stirHeight / 4.0) / m0 : 0.0;
        }
    }

    double depth() const { return m_depth; }
    double windPeak() const { return m_peak; }
    double swellPeak() const { return m_swellScale > 0.0 ? m_swellPeak : 0.0; }

    double at(double kx, double kz) const {
        const double k = std::hypot(kx, kz);
        if (k < 1e-9) return 0.0;
        const Dispersion d = dispersion(k, m_depth);
        const double theta = std::atan2(kz, kx);
        double s = 0.0;
        if (m_alpha > 0.0) s += windOmega(d.omega) * spreading(theta - m_windAngle, windSpread(d.omega));
        if (m_swellScale > 0.0) s += swellOmega(d.omega) * spreading(theta - m_swellAngle, kSwellSpread);
        // The slosh and the stir run every way alike.
        if (m_sloshScale > 0.0) s += sloshOmega(d.omega) / (2.0 * kPi);
        if (m_stirScale > 0.0) s += stirOmega(d.omega) / (2.0 * kPi);
        return s * d.group / k * m_scale;
    }

    // Calls f(omega, k, dOmega) for the steps of the integral over the waves with a wave number from `from` on.
    template <class F>
    void sweep(F&& f, double from = 0.0) const {
        const double lo = std::log(std::max(from, 1e-4));
        const double hi = std::log(2.0 * kPi / kShortestWave);
        if (hi <= lo) return;
        constexpr int kSteps = 2048;
        const double step = (hi - lo) / double(kSteps);
        for (int i = 0; i < kSteps; ++i) {
            const double k = std::exp(lo + (double(i) + 0.5) * step);
            const Dispersion d = dispersion(k, m_depth);
            f(d.omega, k, d.group * k * step);
        }
    }
    // The integral of f(omega, k) d omega over the waves with a wave number from `from` on (f: a density per rad/s
    // of every direction together, as omegaDensity).
    template <class F>
    double integrate(F&& f, double from = 0.0) const {
        double sum = 0.0;
        sweep([&](double w, double k, double dw) { sum += f(w, k) * dw; }, from);
        return sum;
    }
    // The variance of the height per rad/s, of every direction together: of the wind sea and of the waves the wind
    // over the water did not raise as a sea (the swell and a basin's slosh and stir), and of each.
    double omegaDensity(double w) const {
        return (windOmega(w) + swellOmega(w) + sloshOmega(w) + stirOmega(w)) * m_scale;
    }
    double windDensity(double w) const { return windOmega(w) * m_scale; }
    // The shares of the wind sea's and the swell's energy at a frequency per radian, `theta` from their own ways.
    double windFan(double w, double theta) const { return spreading(theta, windSpread(w)); }
    static double swellFan(double theta) { return spreading(theta, kSwellSpread); }
    double swellDensity(double w) const { return (swellOmega(w) + sloshOmega(w) + stirOmega(w)) * m_scale; }

private:
    double windOmega(double w) const {
        return m_alpha > 0.0 ? jonswap(w, m_alpha, m_peak, m_gamma) * tma(w, m_depth) : 0.0;
    }
    // A basin's slosh: a broad hump at its dominant waves (Pierson and Moskowitz's shape), without the waves much
    // shorter than them (those are the wind's chop).
    double sloshOmega(double w) const {
        if (m_sloshScale <= 0.0) return 0.0;
        return m_sloshScale * jonswap(w, 1.0, m_sloshPeak, 1.0) * std::exp(-sq(sq(w / (kSloshCut * m_sloshPeak))));
    }
    // A basin's stir: the same shape at its own dominant waves.
    double stirOmega(double w) const {
        if (m_stirScale <= 0.0) return 0.0;
        return m_stirScale * jonswap(w, 1.0, m_stirPeak, 1.0) * std::exp(-sq(sq(w / (kStirCut * m_stirPeak))));
    }
    double swellOmega(double w) const {
        return m_swellScale > 0.0 ? m_swellScale * jonswap(w, 1.0, m_swellPeak, kSwellGamma) * tma(w, m_depth) : 0.0;
    }
    // Hasselmann's spreading power (1980): widest at the peak's low side and far above it; the alignment narrows
    // every frequency toward the wind (Horvath's swell term). Its exponent above the peak falls with the wind's speed
    // over the peak waves' (the sea's inverse age), 0.86 for a developed sea, about 2 for a long fetch in a gale, but
    // 25 for a basin's young chop, where it would spread every wave a little shorter than the peak's over every
    // direction (an even grain with no crests): the inverse age is held at kYoungestSea, a young sea's crests are
    // no shorter than that sea's (they are longer: Donelan, Hamilton and Hui 1985).
    double windSpread(double w) const {
        const double x = w / m_peak;
        double s = 0.0;
        if (x < 1.05) {
            s = 6.97 * std::pow(x, 4.06);
        } else {
            const double mu = -2.33 - 1.45 * (std::min(m_speed * m_peak / kGravity, kYoungestSea) - 1.17);
            s = 9.77 * std::pow(x, mu);
        }
        s += 16.0 * std::tanh(m_peak / w) * sq(m_alignment);
        return std::clamp(s, 0.05, 80.0);
    }

    double m_depth;
    double m_scale;
    double m_alignment;
    double m_speed = 0.0;
    double m_alpha = 0.0;
    double m_peak = 0.0;
    double m_windAngle = 0.0;
    double m_swellAngle = 0.0;
    double m_swellPeak = 0.0;
    double m_swellScale = 0.0;
    double m_gamma = kWindGamma;
    double m_sloshPeak = 0.0;
    double m_sloshScale = 0.0;
    double m_stirPeak = 0.0;
    double m_stirScale = 0.0;
};

// Modes with wave numbers below this (in both directions) take the spectrum's mean over their cell.
constexpr int kMeanModes = 16;

// Two uniform numbers in (0, 1] and [0, 1) from a mode's place: the same for every resolution a cascade is sampled
// at.
std::uint32_t hashBits(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
    std::uint32_t h = a * 0x8da6b343u;
    h ^= b * 0xd8163841u;
    h ^= c * 0xcb1ab31fu;
    h ^= d * 0x9e3779b9u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

// A complex number with independent standard normal parts (Box-Muller).
glm::dvec2 gaussian(int cascade, int n, int m, std::uint32_t seed) {
    const std::uint32_t place = seed * 4u + std::uint32_t(cascade);
    const std::uint32_t b1 = hashBits(std::uint32_t(n), std::uint32_t(m), place, 0x51u);
    const std::uint32_t b2 = hashBits(std::uint32_t(n), std::uint32_t(m), place, 0xa7u);
    const double u1 = (double(b1 >> 8) + 1.0) / 16777216.0;
    const double u2 = double(b2 >> 8) / 16777216.0;
    const double r = std::sqrt(-2.0 * std::log(u1));
    return {r * std::cos(2.0 * kPi * u2), r * std::sin(2.0 * kPi * u2)};
}

bool powerOfTwo(int v) { return v > 0 && (v & (v - 1)) == 0; }

// The water's kinematic viscosity (m^2/s).
constexpr double kViscosity = 1.0e-6;
// A basin's fetch shorter than this (m) leaves its waves as tall as this fetch would, times the root of the fetch's
// share of it: the fetch-limited spectrum's formulas hold from about a metre on, and its height grows with the root
// of the fetch.
constexpr double kShortestFetch = 1.0;
// The dominant waves of a basin's sea across its first patch.
constexpr double kBasinPeakWaves = 16.0;
// The slosh of a basin (WaterDesc::gustiness). The gusts' pressure on the water is about the air's density times
// the wind's speed times the gusts' (rho U u'); as a head of water that is (rho_air / rho_water) U^2 I / g, 1.6 cm
// in a 21 m/s wind with gusts of 0.3 of it. Of that pressure the part whose eddies travel at a wave's speed drives
// that wave (Phillips 1957), taken as a half, and walls that send the waves back let them build up, by the root of
// 1 / (1 - R^2) for walls that send back R of their height (at most 3). An estimate of the order, not a
// measurement. Its dominant waves are a fifth of the basin's shorter side long (the eddies of a court are metres
// wide, and waves near the basin's own size are its seiches, which are not drawn), and its first patch holds eight
// of them.
constexpr double kAirOverWater = 1.2e-3;
constexpr double kSloshResonance = 0.5;
constexpr double kSloshBuildUp = 3.0;
constexpr double kSloshOfSide = 0.2;
constexpr double kSloshWaves = 8.0;
// The cat's paws of a basin (WaterDesc::gustiness): the eddies that come down on the water are about 0.3 of its
// shorter side wide and drawn out along the wind by 1 / kPawAcross; they travel at 0.3 of the wind's speed (the air
// right over the water of a court, half as fast as the weather's gusts above it: at their pace a patch crossed a
// 12 m pool in under a second in a squall, which read as a flutter of the whole water), and go as far from the mean
// as three times the gustiness says (at most wholly). A wave follows
// a paw by how far the wind grows it while the paw passes: its growth rate is about 0.04 (u* / c)^2 omega (Plant
// 1982) with a friction velocity u* of a 25th of the wind's speed. An estimate of the order, chosen for the look.
constexpr double kPawOfSide = 0.3;
constexpr double kPawAcross = 0.6;
constexpr double kPawStrength = 3.0;
constexpr double kPawTravel = 0.3;
constexpr double kPawGrowth = 0.04;
constexpr double kFrictionOfWind = 1.0 / 25.0;

// How fast a wave's height fades on still water (1/s). A pool's or a pond's water carries a film (oils, sunscreen,
// dust) that holds its surface still, and the shear under the film takes far more of the wave's energy than the
// water's viscosity alone: Lamb's estimate for an inextensible film, k sqrt(nu omega / 8), on top of 2 nu k^2. An
// estimate: a clean surface damps several times less, rain more.
double damping(double k, double depth) {
    const double w = dispersion(k, depth).omega;
    return 2.0 * kViscosity * k * k + k * std::sqrt(kViscosity * w / 8.0);
}

// The variance of the height in each cascade's band of wave numbers (from bandFrom[c] to bandFrom[c + 1]): x the
// wind sea's, y the swell's.
std::array<glm::dvec2, kMaxCascades> bandVariances(const Spectrum& spectrum,
                                                   const std::array<double, kMaxCascades + 1>& bandFrom) {
    std::array<glm::dvec2, kMaxCascades> sums{};
    int band = 0;
    spectrum.sweep([&](double w, double k, double dw) {
        while (band < kMaxCascades - 1 && k >= bandFrom[std::size_t(band) + 1]) ++band;
        sums[std::size_t(band)] += glm::dvec2(spectrum.windDensity(w), spectrum.swellDensity(w)) * dw;
    });
    return sums;
}

} // namespace

float Basin::fetch(glm::vec2 xz) const {
    if (!active) return longestFetch;
    return shader::quenchWaterFetch(xz, glm::vec4(centre, halfExtent), wind, lee);
}

BandShares Basin::sharesAt(float run) const {
    BandShares out{};
    if (!active) {
        out.fill(1.0f);
        return out;
    }
    const float s = shader::quenchWaterFetchStep(run, longestFetch > 0.0f ? 1.0f / longestFetch : 0.0f);
    const int i = std::min(int(s), kFetchSteps - 2);
    const float f = s - float(i);
    for (std::size_t c = 0; c < out.size(); ++c)
        out[c] =
            fetchShares[std::size_t(i)][c] + (fetchShares[std::size_t(i) + 1][c] - fetchShares[std::size_t(i)][c]) * f;
    return out;
}

int Basin::echoes(glm::vec2 xz, std::array<Echo, 3>& out) const {
    if (!active) return 0;
    const glm::vec4 bounds(centre, halfExtent);
    const shader::QuenchWaterWalls w = shader::quenchWaterWalls(xz, bounds);
    const BandShares& sendX = walls[w.sides.x > 0.0f ? 0 : 1];
    const BandShares& sendZ = walls[w.sides.y > 0.0f ? 2 : 3];
    bool any = false;
    for (std::size_t c = 0; c < sendX.size(); ++c) any = any || sendX[c] > 0.0f || sendZ[c] > 0.0f;
    if (!any) return 0;
    const glm::vec2 corner(w.lines.x, w.lines.y);
    const glm::vec2 feet[3] = {{corner.x, xz.y}, {xz.x, corner.y}, corner};
    const float distances[3] = {w.lines.z, w.lines.w, w.lines.z + w.lines.w};
    out[0].at = {2.0f * corner.x - xz.x, xz.y};
    out[0].flip = {-1.0f, 1.0f};
    out[1].at = {xz.x, 2.0f * corner.y - xz.y};
    out[1].flip = {1.0f, -1.0f};
    out[2].at = 2.0f * corner - xz;
    out[2].flip = {-1.0f, -1.0f};
    for (int e = 0; e < 3; ++e) {
        const BandShares feetShares = shares(feet[e]);
        // Toward the basin's middle lines the other wall takes over (quenchWaterWalls).
        const float left = e == 0 ? w.sides.z : e == 1 ? w.sides.w : w.sides.z * w.sides.w;
        for (std::size_t c = 0; c < sendX.size(); ++c) {
            const float send = e == 0 ? sendX[c] : e == 1 ? sendZ[c] : sendX[c] * sendZ[c];
            out[std::size_t(e)].weight[c] = send * std::exp(-distances[e] * echo[c]) * feetShares[c] * left;
        }
    }
    return 3;
}

Waves::Waves(const SeaState& sea, const WaveSettings& settings) { make(sea, settings, 0.0, 0.0f); }

Waves::Waves(const WaterDesc& water, const WaveSettings& settings) {
    if (!water.bounded()) {
        make(water.sea, settings, 0.0, 0.0f);
        return;
    }
    // A basin: the wind blows over the rectangle, so no wave of it has a longer fetch than the rectangle's length
    // along the wind (its longest chord that way) less the lee, and none longer than the sea state says.
    Basin& basin = m_basin;
    basin.active = true;
    basin.centre = water.centre;
    basin.halfExtent = water.halfExtent;
    const glm::vec2 wind = water.sea.windDirection;
    basin.wind = glm::length(wind) > 1e-6f ? glm::normalize(wind) : glm::vec2(1.0f, 0.0f);
    basin.lee = std::max(water.lee, 0.0f);
    float chord = 1.0e9f;
    if (std::abs(basin.wind.x) > 1.0e-4f) chord = std::min(chord, 2.0f * water.halfExtent.x / std::abs(basin.wind.x));
    if (std::abs(basin.wind.y) > 1.0e-4f) chord = std::min(chord, 2.0f * water.halfExtent.y / std::abs(basin.wind.y));
    SeaState sea = water.sea;
    sea.fetch = std::max(std::min(sea.fetch, chord - basin.lee), float(kShortestFetch));
    basin.longestFetch = sea.fetch;
    // The build-up: the chop of a basin that keeps its waves is the sea of a longer fetch.
    basin.buildUp = std::clamp(water.buildUp, 1.0f, 16.0f);
    sea.fetch *= basin.buildUp;
    // The slosh: what the gusts' pressure rocks the basin by (kSloshResonance and the constants with it).
    const float reflection = std::clamp(water.wallReflection, 0.0f, 1.0f);
    const double gustiness = std::clamp(double(water.gustiness), 0.0, 1.0);
    const double speed = std::max(double(sea.windSpeed), 0.0);
    const double buildUp = std::min(std::sqrt(1.0 / std::max(1.0 - sq(double(reflection)), 1e-3)), kSloshBuildUp);
    const double slosh = 4.0 * kSloshResonance * buildUp * kAirOverWater * sq(speed) * gustiness / kGravity;
    const double shorter = 2.0 * double(std::min(water.halfExtent.x, water.halfExtent.y));
    if (slosh > 1e-4) {
        basin.sloshHeight = float(slosh);
        basin.sloshLength = float(kSloshOfSide * shorter);
    }
    if (gustiness > 0.0 && speed > 0.0) {
        basin.pawSize = float(kPawOfSide * shorter);
        basin.pawStrength = float(std::min(kPawStrength * gustiness, 1.0));
        basin.pawTravel = float(kPawTravel);
    }
    // The stir: what keeps the water moving whatever the wind.
    if (water.stir > 0.0f) {
        basin.stirHeight = water.stir;
        basin.stirLength = float(kStirLength);
    }
    // The first patch holds the basin's dominant waves (Waves::make), at most twice its longer side.
    const double side = 2.0 * double(std::max(water.halfExtent.x, water.halfExtent.y));
    make(sea, settings, 2.0 * side, reflection, double(basin.sloshHeight), double(basin.sloshLength),
         double(basin.stirHeight), double(basin.stirLength));
}

void Waves::make(const SeaState& sea, const WaveSettings& settings, double firstPatch, float wallReflection,
                 double sloshHeight, double sloshLength, double stirHeight, double stirLength) {
    QUENCH_ASSERT(powerOfTwo(settings.resolution) && settings.resolution >= 32 && settings.resolution <= 512,
                  "WaveSettings::resolution is a power of two from 32 to 512");
    m_sea = sea;
    m_cascades = std::clamp(settings.cascades, 1, kMaxCascades);
    m_resolution = powerOfTwo(settings.resolution) ? std::clamp(settings.resolution, 32, 512) : 128;
    const Spectrum spectrum(sea, sloshHeight, sloshLength, stirHeight, stirLength);
    const double depth = spectrum.depth();

    if (spectrum.windPeak() > 0.0) {
        m_peakPeriod = float(2.0 * kPi / spectrum.windPeak());
        m_peakLength = float(2.0 * kPi / waveNumber(spectrum.windPeak(), depth));
    }
    // The first patch holds ten of the wind sea's dominant waves; of a swell, whose waves are all much alike, four
    // are enough (a longer patch would leave the last cascade fewer of the short waves).
    double span = 10.0 * double(m_peakLength);
    if (spectrum.swellPeak() > 0.0) span = std::max(span, 4.0 * 2.0 * kPi / waveNumber(spectrum.swellPeak(), depth));
    // A basin's waves are short and even: its first patch holds kBasinPeakWaves of the dominant ones, so that they
    // lie in its widest cascade and not in a patch of a few of them whose repeats would show, and as many of its
    // stir's; with a slosh, kSloshWaves of its dominant waves (the wind's chop then lies in the next cascade); no
    // wider than `firstPatch`, twice the basin's longer side.
    const double basinSpan =
        std::max({kBasinPeakWaves / 10.0 * span, kSloshWaves * sloshLength, kBasinPeakWaves * stirLength});
    const double first = settings.patchLength > 0.0f ? double(settings.patchLength)
                         : firstPatch > 0.0          ? std::clamp(std::max(basinSpan, 1.0), 1.0, firstPatch)
                                                     : std::clamp(span, 250.0, 6000.0);
    // Every cascade's patch and band, whether sampled here or not: fewer cascades are the same waves without the
    // shortest.
    std::array<double, kMaxCascades + 1> bandFrom{};
    for (int c = 0; c < kMaxCascades; ++c) {
        const double length = first / std::pow(double(kCascadeRatio), double(c));
        m_lengths[std::size_t(c)] = float(length);
        bandFrom[std::size_t(c)] = c == 0 ? 0.0 : double(kWavesAcross) * 2.0 * kPi / length;
    }
    bandFrom[kMaxCascades] = 1e30;
    // What a shore leaves of a band goes by the height of the sea from that band on (Waves::wholeDepth): from the
    // spectrum, so the same for every number of cascades and modes.
    for (int c = 0; c < kMaxCascades; ++c) {
        m_heightsFrom[std::size_t(c)] =
            float(4.0 * std::sqrt(spectrum.integrate([&](double w, double) { return spectrum.omegaDensity(w); },
                                                     bandFrom[std::size_t(c)])));
    }

    const int size = m_resolution;
    const int half = size / 2;
    const double baseOmega = 2.0 * kPi / double(kPeriod);
    std::vector<glm::dvec2> h0(std::size_t(size) * std::size_t(size));
    double variance = 0.0;
    // Per cascade: the power of its modes that run toward each wall of a basin (+x, -x, +z, -z), of all of them,
    // and that power times the wave number.
    std::array<std::array<double, 4>, kMaxCascades> toward{};
    std::array<double, kMaxCascades> bandPower{}, bandPowerK{};
    for (int c = 0; c < m_cascades; ++c) {
        const double dk = 2.0 * kPi / double(m_lengths[std::size_t(c)]);
        const double from = bandFrom[std::size_t(c)], to = bandFrom[std::size_t(c) + 1];
        std::vector<double> slopesAt(std::size_t(half) + 1, 0.0);
        std::fill(h0.begin(), h0.end(), glm::dvec2(0.0));
        for (int j = 0; j < size; ++j) {
            const int m = j < half ? j : j - size;
            for (int i = 0; i < size; ++i) {
                const int n = i < half ? i : i - size;
                // The modes at half the side have no partner at the opposite wave number: left out.
                if (n == -half || m == -half) continue;
                const double kx = dk * double(n), kz = dk * double(m);
                const double k = std::hypot(kx, kz);
                if (k <= 0.0 || k < from || k >= to) continue;
                // A long mode's cell is wide for how fast the spectrum changes there (a swell's whole band is a few
                // cells): it takes the mean over its cell, not the value at its middle.
                const int sub = std::max(std::abs(n), std::abs(m)) < kMeanModes ? 4 : 1;
                double power = 0.0;
                for (int sj = 0; sj < sub; ++sj)
                    for (int si = 0; si < sub; ++si)
                        power += spectrum.at(kx + dk * ((double(si) + 0.5) / double(sub) - 0.5),
                                             kz + dk * ((double(sj) + 0.5) / double(sub) - 0.5));
                power *= dk * dk / double(sub * sub);
                if (power <= 0.0) continue;
                h0[std::size_t(j) * std::size_t(size) + std::size_t(i)] =
                    gaussian(c, n, m, sea.seed) * (0.5 * std::sqrt(power));
                variance += power;
                slopesAt[std::size_t(std::max(std::abs(n), std::abs(m)))] += k * k * power;
                // A mode runs along its wave vector.
                std::array<double, 4>& runs = toward[std::size_t(c)];
                runs[0] += kx > 0.0 ? power : 0.0;
                runs[1] += kx < 0.0 ? power : 0.0;
                runs[2] += kz > 0.0 ? power : 0.0;
                runs[3] += kz < 0.0 ? power : 0.0;
                bandPower[std::size_t(c)] += power;
                bandPowerK[std::size_t(c)] += power * k;
            }
        }
        std::vector<shader::QuenchWaveMode>& modes = m_modes[std::size_t(c)];
        modes.resize(h0.size());
        for (int j = 0; j < size; ++j) {
            const int m = j < half ? j : j - size;
            for (int i = 0; i < size; ++i) {
                const int n = i < half ? i : i - size;
                const double kx = dk * double(n), kz = dk * double(m);
                const double k = std::hypot(kx, kz);
                const glm::dvec2 a = h0[std::size_t(j) * std::size_t(size) + std::size_t(i)];
                const glm::dvec2 b =
                    h0[std::size_t((size - j) % size) * std::size_t(size) + std::size_t((size - i) % size)];
                shader::QuenchWaveMode& mode = modes[std::size_t(j) * std::size_t(size) + std::size_t(i)];
                mode.amplitude = glm::vec4(float(a.x), float(a.y), float(b.x), float(-b.y));
                const double turns = k > 0.0 ? std::max(std::round(dispersion(k, depth).omega / baseOmega), 1.0) : 0.0;
                mode.wave = glm::vec4(float(kx), float(kz), float(turns), k > 0.0 ? float(1.0 / k) : 0.0f);
            }
        }
        std::vector<float>& slopesFrom = m_slopesFrom[std::size_t(c)];
        slopesFrom.assign(std::size_t(half) + 1, 0.0f);
        double sum = 0.0;
        for (int r = half; r >= 0; --r) {
            sum += slopesAt[std::size_t(r)];
            slopesFrom[std::size_t(r)] = float(sum);
        }
    }
    m_significantHeight = float(4.0 * std::sqrt(variance));
    m_spectrumHeight = m_heightsFrom[0];
    // A basin's last cascades whose waves add under half a percent to the variance of its slopes (a quarter of a
    // percent to their spread) and next to nothing to its height are not drawn.
    m_drawnCascades = m_cascades;
    if (m_basin.active) {
        double slopes = 0.0;
        for (int c = 0; c < m_cascades; ++c) slopes += double(m_slopesFrom[std::size_t(c)][0]);
        while (m_drawnCascades > 1) {
            const int last = m_drawnCascades - 1;
            const bool flat = bandPower[std::size_t(last)] < 1e-4 * variance &&
                              double(m_slopesFrom[std::size_t(last)][0]) < 5e-3 * slopes;
            if (!flat) break;
            --m_drawnCascades;
        }
    }
    // What no texture holds: the waves shorter than two texels of the last cascade's.
    const double finest = kPi * double(size) / double(m_lengths[std::size_t(m_cascades) - 1]);
    m_subgridSlopes =
        float(spectrum.integrate([&](double w, double k) { return k * k * spectrum.omegaDensity(w); }, finest));

    if (!m_basin.active) return;
    Basin& basin = m_basin;
    // What a shorter fetch leaves of each band: the fetch-limited spectrum of that fetch over the one the modes were
    // drawn from (the swell, from elsewhere, is the same everywhere), as a share of the height. A young sea's peak is
    // shorter and its short waves steeper, so a short band may stand higher at a shorter fetch than at the longest.
    const std::array<glm::dvec2, kMaxCascades> drawn = bandVariances(spectrum, bandFrom);
    for (int step = 0; step < kFetchSteps; ++step) {
        const double t = double(step) / double(kFetchSteps - 1);
        const double run = double(basin.longestFetch) * t * t; // the inverse of quenchWaterFetchStep
        SeaState young = sea;
        young.fetch = float(std::max(run * double(basin.buildUp), kShortestFetch));
        const std::array<glm::dvec2, kMaxCascades> bands =
            bandVariances(Spectrum(young, sloshHeight, sloshLength, stirHeight, stirLength), bandFrom);
        const double grown = std::min(run / kShortestFetch, 1.0);
        for (int c = 0; c < kMaxCascades; ++c) {
            const double full = drawn[std::size_t(c)].x + drawn[std::size_t(c)].y;
            const double here = grown * bands[std::size_t(c)].x + bands[std::size_t(c)].y;
            basin.fetchShares[std::size_t(step)][std::size_t(c)] =
                full > 1e-14 ? float(std::clamp(std::sqrt(here / full), 0.0, 2.0)) : 1.0f;
        }
    }
    // What follows a gust: the wind's own young waves, by their share of each band's height.
    for (int c = 0; c < kMaxCascades; ++c) {
        const double full = drawn[std::size_t(c)].x + drawn[std::size_t(c)].y;
        basin.gusts[std::size_t(c)] = full > 1e-14 ? float(std::sqrt(drawn[std::size_t(c)].x / full)) : 0.0f;
    }
    // What the walls send back: a share of the waves that run into each wall, as the energy of a cascade's modes
    // splits by direction; and how far the waves sent back carry, by the cascade's mean wave number.
    for (int c = 0; c < m_cascades; ++c) {
        const double total = bandPower[std::size_t(c)];
        for (int wall = 0; wall < 4; ++wall) {
            const double share = total > 0.0 ? toward[std::size_t(c)][std::size_t(wall)] / total : 0.0;
            basin.walls[std::size_t(wall)][std::size_t(c)] = float(double(wallReflection) * std::sqrt(share));
        }
        if (total > 0.0) {
            const double k = bandPowerK[std::size_t(c)] / total;
            basin.echo[std::size_t(c)] = float(damping(k, depth) / std::max(dispersion(k, depth).group, 1e-6));
            // How far the wind grows the cascade's waves while a cat's paw passes over a place.
            if (basin.pawSize > 0.0f && sea.windSpeed > 0.0f) {
                const double omega = dispersion(k, depth).omega;
                const double speed = omega / k;
                const double passes = double(basin.pawSize) / kPawAcross / (kPawTravel * double(sea.windSpeed));
                const double grows = kPawGrowth * sq(kFrictionOfWind * double(sea.windSpeed) / speed) * omega;
                basin.paws[std::size_t(c)] = basin.gusts[std::size_t(c)] * float(1.0 - std::exp(-grows * passes));
            }
        } else {
            basin.echo[std::size_t(c)] = 1.0e3f;
        }
    }
}

std::span<const shader::QuenchWaveMode> Waves::spectrum(int cascade) const {
    QUENCH_ASSERT(cascade >= 0 && cascade < m_cascades, "Waves::spectrum: no such cascade");
    return m_modes[std::size_t(cascade)];
}

float Waves::heightFrom(int cascade) const {
    return m_heightsFrom[std::size_t(std::clamp(cascade, 0, kMaxCascades - 1))];
}

float Waves::heightFrom(int cascade, const BandShares& left) const {
    // The heights from each cascade on are those of sums of independent waves: a band's own is their difference.
    float squares = 0.0f;
    for (int c = std::clamp(cascade, 0, kMaxCascades - 1); c < kMaxCascades; ++c) {
        const float from = m_heightsFrom[std::size_t(c)];
        const float next = c + 1 < kMaxCascades ? m_heightsFrom[std::size_t(c) + 1] : 0.0f;
        squares += std::max(from * from - next * next, 0.0f) * left[std::size_t(c)] * left[std::size_t(c)];
    }
    return std::sqrt(squares);
}

BandShares Waves::shoals(float depth) const {
    BandShares left{};
    for (int c = 0; c < kMaxCascades; ++c) left[std::size_t(c)] = shoal(depth, c);
    return left;
}

float Waves::unresolvedSlopes(int cascade, int mip) const {
    if (cascade < 0 || cascade >= m_cascades) return 0.0f;
    const std::vector<float>& from = m_slopesFrom[std::size_t(cascade)];
    const int side = mip >= 30 ? 0 : m_resolution >> std::max(mip, 0);
    return from[std::size_t(std::min(side / 2, m_resolution / 2))];
}

namespace detail {

SeaBands seaBands(const SeaState& sea, double patch, int windBeams, int swellBeams) {
    SeaBands out;
    const Spectrum spectrum(sea);
    std::array<double, kMaxCascades + 1> bandFrom{};
    for (int c = 1; c < kMaxCascades; ++c)
        bandFrom[std::size_t(c)] =
            double(kWavesAcross) * 2.0 * kPi * std::pow(double(kCascadeRatio), double(c)) / patch;
    bandFrom[kMaxCascades] = 1e30;

    // The energy and the mean length (over 2 pi) per band, and the wind sea's energy per band and way. The spreading
    // changes slowly with the frequency: it is asked for every few steps.
    const double windStep = kPi / double(windBeams), swellStep = kSwellFan / double(swellBeams);
    std::vector<double> fan(std::size_t(windBeams), 0.0);
    std::vector<std::array<double, kMaxCascades>> wind(std::size_t(windBeams), std::array<double, kMaxCascades>{});
    std::array<glm::dvec2, kMaxCascades> energy{}, lengths{};
    int band = 0, step = 0;
    spectrum.sweep([&](double w, double k, double dw) {
        while (band < kMaxCascades - 1 && k >= bandFrom[std::size_t(band) + 1]) ++band;
        const glm::dvec2 here = glm::dvec2(spectrum.windDensity(w), spectrum.swellDensity(w)) * dw;
        energy[std::size_t(band)] += here;
        lengths[std::size_t(band)] += here / k;
        if (step++ % 8 == 0 && spectrum.windPeak() > 0.0) {
            double sum = 0.0;
            for (int d = 0; d < windBeams; ++d) {
                fan[std::size_t(d)] = spectrum.windFan(w, (double(d) + 0.5) * windStep - 0.5 * kPi);
                sum += fan[std::size_t(d)];
            }
            for (double& share : fan) share /= sum;
        }
        for (int d = 0; d < windBeams; ++d) wind[std::size_t(d)][std::size_t(band)] += here.x * fan[std::size_t(d)];
    });

    const auto angleOf = [](glm::vec2 way) {
        return glm::length(way) > 1e-9f ? std::atan2(double(way.y), double(way.x)) : 0.0;
    };
    const auto wayOf = [](double angle) { return glm::dvec2(std::cos(angle), std::sin(angle)); };
    const auto total = [&](int c) { return energy[std::size_t(c)].x + energy[std::size_t(c)].y; };
    for (int c = 0; c < kMaxCascades; ++c) {
        const glm::dvec2 e = energy[std::size_t(c)], l = lengths[std::size_t(c)];
        const double typical = c == 0 ? 2.0 * kPi / patch * double(kWavesAcross) : 2.0 * bandFrom[std::size_t(c)];
        out.windNumber[std::size_t(c)] = e.x > 0.0 ? e.x / l.x : typical;
        out.swellNumber[std::size_t(c)] = e.y > 0.0 ? e.y / l.y : typical;
    }
    // A cascade that holds next to nothing of the sea is left as it is.
    constexpr double kNothing = 1e-12;
    for (int d = 0; d < windBeams; ++d) {
        SeaBeam beam;
        beam.way = wayOf(angleOf(sea.windDirection) + (double(d) + 0.5) * windStep - 0.5 * kPi);
        for (int c = 0; c < kMaxCascades; ++c)
            if (total(c) > kNothing)
                beam.energy[std::size_t(c)] = float(wind[std::size_t(d)][std::size_t(c)] / total(c));
        out.beams.push_back(beam);
    }
    double sum = 0.0;
    for (int d = 0; d < swellBeams; ++d) sum += Spectrum::swellFan((double(d) + 0.5) * swellStep - 0.5 * kSwellFan);
    for (int d = 0; d < swellBeams; ++d) {
        const double theta = (double(d) + 0.5) * swellStep - 0.5 * kSwellFan;
        SeaBeam beam;
        beam.swell = true;
        beam.way = wayOf(angleOf(sea.swellDirection) + theta);
        for (int c = 0; c < kMaxCascades; ++c)
            if (total(c) > kNothing)
                beam.energy[std::size_t(c)] =
                    float(energy[std::size_t(c)].y * Spectrum::swellFan(theta) / sum / total(c));
        out.beams.push_back(beam);
    }

    // What a shorter fetch raises of each band, as the shares of a basin (Waves::make).
    for (int i = 0; i < kGrowthSteps; ++i) {
        const double run = std::exp2(double(i) / double(kGrowthPerOctave));
        if (run >= double(sea.fetch)) {
            out.growth[std::size_t(i)].fill(1.0f);
            continue;
        }
        SeaState young = sea;
        young.swellHeight = 0.0f;
        young.fetch = float(run);
        const std::array<glm::dvec2, kMaxCascades> bands = bandVariances(Spectrum(young), bandFrom);
        for (std::size_t c = 0; c < bands.size(); ++c)
            out.growth[std::size_t(i)][c] =
                energy[c].x > kNothing ? float(std::clamp(bands[c].x / energy[c].x, 0.0, 1.0)) : 1.0f;
    }
    return out;
}

} // namespace detail

} // namespace quench::water
