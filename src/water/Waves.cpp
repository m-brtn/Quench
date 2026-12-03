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

// The share of a frequency's energy per radian of direction, `theta` from the mean direction: cos^2s(theta / 2),
// normalized over the circle.
double spreading(double theta, double s) {
    const double q = std::tgamma(s + 1.0) / (2.0 * std::sqrt(kPi) * std::tgamma(s + 0.5));
    return q * std::pow(std::abs(std::cos(theta * 0.5)), 2.0 * s);
}

// The variance of the sea's height per unit of wave vector area: S(kx, kz) in m^2 / (rad/m)^2.
class Spectrum {
public:
    explicit Spectrum(const SeaState& sea)
        : m_depth(std::max(double(sea.depth), 0.5)), m_scale(sq(double(sea.amplitude))),
          m_alignment(std::clamp(double(sea.alignment), 0.0, 1.0)) {
        const double speed = std::max(double(sea.windSpeed), 0.0);
        if (speed > 0.05) {
            // Fetch-limited growth (JONSWAP), up to the fully developed sea of the wind's speed (Pierson-Moskowitz).
            const double fetch = std::max(double(sea.fetch), 100.0);
            m_speed = speed;
            m_alpha = std::max(0.076 * std::pow(sq(speed) / (fetch * kGravity), 0.22), 0.0081);
            m_peak = std::max(22.0 * std::cbrt(sq(kGravity) / (speed * fetch)), 0.855 * kGravity / speed);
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
        return s * d.group / k * m_scale;
    }

    // The integral of f(omega, k) d omega over the waves with a wave number from `from` on (f: a density per rad/s
    // of every direction together, as omegaDensity).
    template <class F>
    double integrate(F&& f, double from = 0.0) const {
        const double lo = std::log(std::max(from, 1e-4));
        const double hi = std::log(2.0 * kPi / kShortestWave);
        if (hi <= lo) return 0.0;
        constexpr int kSteps = 2048;
        const double step = (hi - lo) / double(kSteps);
        double sum = 0.0;
        for (int i = 0; i < kSteps; ++i) {
            const double k = std::exp(lo + (double(i) + 0.5) * step);
            const Dispersion d = dispersion(k, m_depth);
            sum += f(d.omega, k) * d.group * k * step;
        }
        return sum;
    }
    // The variance of the height per rad/s, of every direction together.
    double omegaDensity(double w) const { return (windOmega(w) + swellOmega(w)) * m_scale; }

private:
    double windOmega(double w) const {
        return m_alpha > 0.0 ? jonswap(w, m_alpha, m_peak, kWindGamma) * tma(w, m_depth) : 0.0;
    }
    double swellOmega(double w) const {
        return m_swellScale > 0.0 ? m_swellScale * jonswap(w, 1.0, m_swellPeak, kSwellGamma) * tma(w, m_depth) : 0.0;
    }
    // Hasselmann's spreading power (1980): widest at the peak's low side and far above it; the alignment narrows
    // every frequency toward the wind (Horvath's swell term).
    double windSpread(double w) const {
        const double x = w / m_peak;
        double s = 0.0;
        if (x < 1.05) {
            s = 6.97 * std::pow(x, 4.06);
        } else {
            const double mu = -2.33 - 1.45 * (m_speed * m_peak / kGravity - 1.17);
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

} // namespace

Waves::Waves(const SeaState& sea, const WaveSettings& settings) : m_sea(sea) {
    QUENCH_ASSERT(powerOfTwo(settings.resolution) && settings.resolution >= 32 && settings.resolution <= 512,
                  "WaveSettings::resolution is a power of two from 32 to 512");
    m_cascades = std::clamp(settings.cascades, 1, kMaxCascades);
    m_resolution = powerOfTwo(settings.resolution) ? std::clamp(settings.resolution, 32, 512) : 128;
    const Spectrum spectrum(sea);
    const double depth = spectrum.depth();

    if (spectrum.windPeak() > 0.0) {
        m_peakPeriod = float(2.0 * kPi / spectrum.windPeak());
        m_peakLength = float(2.0 * kPi / waveNumber(spectrum.windPeak(), depth));
    }
    // The first patch holds ten of the wind sea's dominant waves; of a swell, whose waves are all much alike, four
    // are enough (a longer patch would leave the last cascade fewer of the short waves).
    double span = 10.0 * double(m_peakLength);
    if (spectrum.swellPeak() > 0.0) span = std::max(span, 4.0 * 2.0 * kPi / waveNumber(spectrum.swellPeak(), depth));
    const double first = settings.patchLength > 0.0f ? double(settings.patchLength) : std::clamp(span, 250.0, 6000.0);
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
    // What no texture holds: the waves shorter than two texels of the last cascade's.
    const double finest = kPi * double(size) / double(m_lengths[std::size_t(m_cascades) - 1]);
    m_subgridSlopes =
        float(spectrum.integrate([&](double w, double k) { return k * k * spectrum.omegaDensity(w); }, finest));
}

std::span<const shader::QuenchWaveMode> Waves::spectrum(int cascade) const {
    QUENCH_ASSERT(cascade >= 0 && cascade < m_cascades, "Waves::spectrum: no such cascade");
    return m_modes[std::size_t(cascade)];
}

float Waves::heightFrom(int cascade) const {
    return m_heightsFrom[std::size_t(std::clamp(cascade, 0, kMaxCascades - 1))];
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

} // namespace quench::water
