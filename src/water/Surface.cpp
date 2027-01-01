#include <quench/water/Water.h>

#include <quench/core/Assert.h>
#include <quench/core/Profile.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace quench::water {

shader::QuenchWaterMap WaterLook::opticalMap() const {
    shader::QuenchWaterMap map{};
    int count = 0;
    for (const auto& patch : patches) {
        if (patch.radii.x <= 0.0f || patch.radii.y <= 0.0f) continue;
        auto& dst = map.patches[count++];
        dst.ellipse = glm::vec4(patch.centre, 1.0f / patch.radii);
        dst.absorption = glm::vec4(patch.absorption, 0.0f);
        dst.scattering = glm::vec4(patch.scattering, 0.0f);
    }
    map.absorption = glm::vec4(glm::max(absorption, glm::vec3(0)), float(count));
    map.scattering = glm::vec4(glm::max(scattering, glm::vec3(0)), std::max(whitecaps, 0.0f));
    map.deepAbsorption = glm::vec4(glm::max(deepAbsorption, glm::vec3(0)), clearDepths.x);
    map.deepScattering =
        glm::vec4(glm::max(deepScattering, glm::vec3(0)), 1.0f / std::max(clearDepths.y - clearDepths.x, 0.1f));
    return map;
}

namespace {

constexpr double kTwoPi = 6.28318530717958647692;

// The unnormalized transform with exp(+i 2 pi j k / n), in place: n complex numbers `stride` floats apart (real,
// imaginary). `twiddles`: n / 2 pairs (cos, sin) of 2 pi k / n.
void transform(float* data, int n, std::ptrdiff_t stride, const float* twiddles) {
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; (j & bit) != 0; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            std::swap(data[i * stride], data[j * stride]);
            std::swap(data[i * stride + 1], data[j * stride + 1]);
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        const int step = n / len;
        const int halfLen = len / 2;
        for (int i = 0; i < n; i += len) {
            for (int k = 0; k < halfLen; ++k) {
                const float wr = twiddles[2 * k * step], wi = twiddles[2 * k * step + 1];
                float* a = data + (i + k) * stride;
                float* b = data + (i + k + halfLen) * stride;
                const float tr = b[0] * wr - b[1] * wi;
                const float ti = b[0] * wi + b[1] * wr;
                b[0] = a[0] - tr;
                b[1] = a[1] - ti;
                a[0] += tr;
                a[1] += ti;
            }
        }
    }
}

int wrap(int v, int size) { return v & (size - 1); }

} // namespace

void Surface::evaluate(const Waves& waves, double time, int cascades, int resolution) {
    QUENCH_PROFILE_ZONE("water.surface.evaluate");
    QUENCH_ASSERT(resolution > 0 && (resolution & (resolution - 1)) == 0, "Surface::evaluate: a power of two");
    m_time = time;
    m_choppiness = waves.sea().choppiness;
    m_basin = waves.basin();
    const int count = std::clamp(cascades, 0, waves.cascades());
    m_drawn = std::size_t(std::min(count, waves.drawnCascades()));
    m_layers.resize(std::size_t(count));
    if (count == 0) return;
    const int source = waves.resolution();
    const int size = std::min(resolution, source);
    const int half = size / 2;
    const double turns = time / double(kPeriod);
    const auto turn = float(turns - std::floor(turns));

    // The work memory: the twiddles, then four planes of size * size complex numbers.
    const std::size_t plane = std::size_t(size) * std::size_t(size) * 2;
    m_work.resize(std::size_t(size) + plane * 4);
    float* twiddles = m_work.data();
    for (int k = 0; k < half; ++k) {
        const double angle = kTwoPi * double(k) / double(size);
        twiddles[2 * k] = float(std::cos(angle));
        twiddles[2 * k + 1] = float(std::sin(angle));
    }
    float* planes = m_work.data() + size;

    for (int c = 0; c < count; ++c) {
        const std::span<const shader::QuenchWaveMode> modes = waves.spectrum(c);
        std::fill(planes, planes + plane * 4, 0.0f);
        for (int j = 0; j < size; ++j) {
            const int m = j < half ? j : j - size;
            if (m == -half) continue; // no partner at the opposite wave number at this resolution
            const int sourceRow = m >= 0 ? m : m + source;
            for (int i = 0; i < size; ++i) {
                const int n = i < half ? i : i - size;
                if (n == -half) continue;
                const int sourceColumn = n >= 0 ? n : n + source;
                const shader::QuenchWaveMode& mode =
                    modes[std::size_t(sourceRow) * std::size_t(source) + std::size_t(sourceColumn)];
                const shader::QuenchWaveSignals s = shader::quenchWaveSignals(mode, turn);
                const std::size_t at = (std::size_t(j) * std::size_t(size) + std::size_t(i)) * 2;
                planes[at] = s.a.x;
                planes[at + 1] = s.a.y;
                planes[plane + at] = s.a.z;
                planes[plane + at + 1] = s.a.w;
                planes[plane * 2 + at] = s.b.x;
                planes[plane * 2 + at + 1] = s.b.y;
                planes[plane * 3 + at] = s.b.z;
                planes[plane * 3 + at + 1] = s.b.w;
            }
        }
        for (int p = 0; p < 4; ++p) {
            float* data = planes + plane * std::size_t(p);
            for (int j = 0; j < size; ++j) transform(data + std::size_t(j) * std::size_t(size) * 2, size, 2, twiddles);
            for (int i = 0; i < size; ++i)
                transform(data + std::size_t(i) * 2, size, std::ptrdiff_t(size) * 2, twiddles);
        }
        Layer& layer = m_layers[std::size_t(c)];
        layer.size = size;
        layer.length = waves.patchLength(c);
        layer.a.resize(std::size_t(size) * std::size_t(size));
        layer.b.resize(layer.a.size());
        for (std::size_t t = 0; t < layer.a.size(); ++t) {
            layer.a[t] = glm::vec4(planes[t * 2], planes[t * 2 + 1], planes[plane + t * 2], planes[plane + t * 2 + 1]);
            layer.b[t] = glm::vec4(planes[plane * 2 + t * 2], planes[plane * 2 + t * 2 + 1], planes[plane * 3 + t * 2],
                                   planes[plane * 3 + t * 2 + 1]);
        }
    }
}

namespace {
constexpr BandShares kWhole = [] {
    BandShares all{};
    for (float& share : all) share = 1.0f;
    return all;
}();
} // namespace

BandShares ShelterMaps::at(glm::vec2 xz) const {
    BandShares out = kWhole;
    for (int i = 0; i < count; ++i) {
        const glm::vec4 place = places[std::size_t(i)];
        const glm::vec2 uv = (xz - glm::vec2(place)) * place.z + 0.5f;
        const float weight = shader::quenchWaterShelterWeight(uv);
        if (weight <= 0.0f) continue;
        // Bilinear between the texels' centres, as a sampler reads them.
        const glm::vec2 p = glm::max(uv * float(resolution) - 0.5f, glm::vec2(0.0f));
        const int x0 = std::min(int(p.x), resolution - 1), z0 = std::min(int(p.y), resolution - 1);
        const int x1 = std::min(x0 + 1, resolution - 1), z1 = std::min(z0 + 1, resolution - 1);
        const float fx = p.x - float(x0), fz = p.y - float(z0);
        const std::uint8_t* square = texels.data() + squareBytes() * std::size_t(i);
        const auto texel = [&](int x, int z) {
            return square + (std::size_t(z) * std::size_t(resolution) + std::size_t(x)) * 4;
        };
        const std::uint8_t *a = texel(x0, z0), *b = texel(x1, z0), *c = texel(x0, z1), *d = texel(x1, z1);
        for (std::size_t band = 0; band < out.size(); ++band) {
            const float near = float(a[band]) + (float(b[band]) - float(a[band])) * fx;
            const float far = float(c[band]) + (float(d[band]) - float(c[band])) * fx;
            const float share = (near + (far - near) * fz) * (QUENCH_WATER_SHELTER_TOP / 255.0f);
            out[band] += (share - out[band]) * weight;
        }
    }
    return out;
}

BandShares ShelterField::at(glm::vec2 xz) const {
    if (!maps) return kWhole;
    BandShares out = maps->at(xz);
    if (shown < 1.0f) {
        const BandShares was = before ? before->at(xz) : kWhole;
        for (std::size_t c = 0; c < out.size(); ++c) out[c] = was[c] + (out[c] - was[c]) * shown;
    }
    return out;
}

Surface::Sample Surface::layerAt(std::size_t cascade, glm::vec2 rest) const {
    const Layer& layer = m_layers[cascade];
    const glm::vec2 p = rest * (float(layer.size) / layer.length);
    const glm::vec2 base = glm::vec2(std::floor(p.x), std::floor(p.y));
    const glm::vec2 f = p - base;
    const int x0 = wrap(int(base.x), layer.size), x1 = wrap(x0 + 1, layer.size);
    const int z0 = wrap(int(base.y), layer.size), z1 = wrap(z0 + 1, layer.size);
    const auto at = [&](const std::vector<glm::vec4>& texels, int x, int z) {
        return texels[std::size_t(z) * std::size_t(layer.size) + std::size_t(x)];
    };
    const auto bilinear = [&](const std::vector<glm::vec4>& texels) {
        const glm::vec4 near = at(texels, x0, z0) * (1.0f - f.x) + at(texels, x1, z0) * f.x;
        const glm::vec4 far = at(texels, x0, z1) * (1.0f - f.x) + at(texels, x1, z1) * f.x;
        return near * (1.0f - f.y) + far * f.y;
    };
    return {bilinear(layer.a), bilinear(layer.b)};
}

Surface::Sample Surface::tappedAt(std::size_t cascade, glm::vec2 rest) const {
    if (!m_basin.active) return layerAt(cascade, rest);
    const float length = m_layers[cascade].length;
    const shader::QuenchWaterTaps taps = shader::quenchWaterTaps(rest, length, int(cascade));
    const std::array<glm::vec2, 3> shifts{glm::vec2(taps.shifts.x, taps.shifts.y),
                                          glm::vec2(taps.shifts.z, taps.shifts.w),
                                          glm::vec2(taps.shift.x, taps.shift.y)};
    Sample out;
    for (std::size_t j = 0; j < shifts.size(); ++j) {
        const float weight = taps.weights[int(j)];
        if (weight <= 0.0f) continue;
        const Sample s = layerAt(cascade, rest + shifts[j] * length);
        out.a += s.a * weight;
        out.b += s.b * weight;
    }
    return out;
}

Surface::Sample Surface::sample(glm::vec2 rest, const BandShares& left) const {
    // In a basin, what the wind's run to here leaves of each cascade, and the waves the nearest walls send back: the
    // field at the place's mirror image behind each wall, mirrored (a horizontal motion and a slope across the wall
    // change their sign, and with both the shear).
    BandShares own = left;
    std::array<Basin::Echo, 3> echoes{};
    int count = 0;
    if (m_basin.active) {
        const BandShares run = m_basin.shares(rest);
        for (std::size_t c = 0; c < own.size(); ++c) own[c] *= run[c];
        count = m_basin.echoes(rest, echoes);
    } else if (!m_shelter.empty()) {
        const BandShares lee = m_shelter.at(rest);
        for (std::size_t c = 0; c < own.size(); ++c) own[c] *= lee[c];
    }
    Sample out;
    for (std::size_t c = 0; c < m_drawn; ++c) {
        const std::size_t band = std::min(c, own.size() - 1);
        const float share = own[band];
        if (share > 0.0f) {
            const Sample s = tappedAt(c, rest);
            out.a += s.a * share;
            out.b += s.b * share;
        }
        for (int e = 0; e < count; ++e) {
            const Basin::Echo& echo = echoes[std::size_t(e)];
            const float weight = echo.weight[band] * left[band];
            if (weight <= 0.0f) continue;
            const Sample s = tappedAt(c, echo.at);
            const float fx = echo.flip.x, fz = echo.flip.y;
            out.a += glm::vec4(s.a.x * fx, s.a.y * fz, s.a.z, s.a.w * fx * fz) * weight;
            out.b += glm::vec4(s.b.x * fx, s.b.y * fz, s.b.z, s.b.w) * weight;
        }
    }
    return out;
}

glm::vec3 Surface::displacement(glm::vec2 rest) const { return displacement(rest, kWhole); }
glm::vec2 Surface::restPosition(glm::vec2 position) const { return restPosition(position, kWhole); }
float Surface::height(glm::vec2 position) const { return height(position, kWhole); }
glm::vec3 Surface::normal(glm::vec2 position) const { return normal(position, kWhole); }

glm::vec3 Surface::displacement(glm::vec2 rest, const BandShares& left) const {
    const Sample s = sample(rest, left);
    return {s.a.x * m_choppiness, s.a.z, s.a.y * m_choppiness};
}

glm::vec2 Surface::restPosition(glm::vec2 position, const BandShares& left) const {
    // The water point above `position` rests at q with q + choppiness D(q) = position: a few steps of a fixed point,
    // which converges while the waves do not fold (the stretch stays above -1).
    glm::vec2 q = position;
    for (int i = 0; i < 4; ++i) {
        const Sample s = sample(q, left);
        q = position - glm::vec2(s.a.x, s.a.y) * m_choppiness;
    }
    return q;
}

float Surface::height(glm::vec2 position, const BandShares& left) const {
    if (m_layers.empty()) return 0.0f;
    return sample(restPosition(position, left), left).a.z;
}

glm::vec3 Surface::normal(glm::vec2 position, const BandShares& left) const {
    if (m_layers.empty()) return {0.0f, 1.0f, 0.0f};
    const Sample s = sample(restPosition(position, left), left);
    // The height's slope over the moved water. A water point resting at q is above p = q + choppiness D(q), so the
    // slope over p is the slope over q through the inverse of dp/dq = 1 + choppiness dD/dq, which is symmetric (the
    // horizontal motion is a gradient). Where the waves fold (the determinant nears 0) the slope is held.
    const float c = m_choppiness;
    const float jxx = 1.0f + c * s.b.z, jzz = 1.0f + c * s.b.w, jxz = c * s.a.w;
    const float det = std::max(jxx * jzz - jxz * jxz, 0.1f);
    const float sx = (jzz * s.b.x - jxz * s.b.y) / det;
    const float sz = (jxx * s.b.y - jxz * s.b.x) / det;
    return glm::normalize(glm::vec3(-sx, 1.0f, -sz));
}

} // namespace quench::water
