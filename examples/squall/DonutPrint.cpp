#include "DonutPrint.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace squall {
namespace {
using glm::vec2;
using glm::vec3;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kTau = 2.0f * kPi;

// A repeatable number in [0, 1) for two integers and a salt.
float random(int a, int b, int salt) {
    std::uint32_t h =
        std::uint32_t(a) * 0x8da6b343u ^ std::uint32_t(b) * 0xd8163841u ^ std::uint32_t(salt) * 0xcb1ab31fu;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return float(h >> 8) / 16777216.0f;
}

float toLinear(float s) { return s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f); }
vec3 color(int r, int g, int b) { return {toLinear(r / 255.0f), toLinear(g / 255.0f), toLinear(b / 255.0f)}; }

// Linear light to sRGB bytes and back, by tables.
struct Srgb {
    std::array<std::uint8_t, 4096> encode{};
    std::array<float, 256> decode{};
    Srgb() {
        for (int i = 0; i < 4096; ++i) {
            const float c = float(i) / 4095.0f;
            const float s = c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
            encode[std::size_t(i)] = std::uint8_t(std::clamp(s, 0.0f, 1.0f) * 255.0f + 0.5f);
        }
        for (int i = 0; i < 256; ++i) decode[std::size_t(i)] = toLinear(float(i) / 255.0f);
    }
    std::uint8_t operator()(float c) const { return encode[std::size_t(std::clamp(c, 0.0f, 1.0f) * 4095.0f + 0.5f)]; }
};

// The shorter way round the ring between two places, in turns.
float turns(float du) { return du - std::round(du); }

// A drip of icing: a round-ended tongue down from the icing's edge, as long as it reaches past the edge.
struct Drip {
    float at;     // turns round the ring
    float radius; // m
    float length; // m past the edge
};

// Drips spread round the ring, one to each of `count` stretches: broad round lobes and a few long narrow tongues.
std::vector<Drip> drips(int count, int salt, float lobe, float tongue, float shortest, float longest) {
    std::vector<Drip> d;
    for (int i = 0; i < count; ++i) {
        const bool narrow = random(i, salt, 4) < 0.3f;
        const float r = (narrow ? tongue : lobe) * (0.8f + 0.4f * random(i, salt, 2));
        const float h = random(i, salt, 3);
        d.push_back({(float(i) + 0.2f + 0.6f * random(i, salt, 1)) / float(count), r,
                     narrow ? std::lerp(0.6f, 1.0f, h) * longest : std::lerp(shortest, 0.5f * longest, h)});
    }
    return d;
}

// The smooth minimum of two distances: their shapes joined with a fillet of about k.
float smoothMin(float a, float b, float k) {
    const float h = std::max(k - std::abs(a - b), 0.0f) / k;
    return std::min(a, b) - h * h * k * 0.25f;
}

// The signed distance (m, negative inside) to the icing on one side of an edge with its drips: the edge at `edge` m
// up the tube, the icing toward `inward` (+1 up, -1 down), at a place `u` turns round the ring and `y` m up the tube.
float iced(const std::vector<Drip>& ds, float u, float around, float y, float edge, float inward) {
    float d = (edge - y) * inward;
    for (const Drip& drip : ds) {
        const float x = turns(u - drip.at) * around;
        if (std::abs(x) > drip.radius + 0.02f) continue;
        // The drip's axis runs from inside the icing to the centre of its round end.
        const float top = edge + inward * drip.radius, tip = edge - inward * (drip.length - drip.radius);
        const float axis = std::clamp(y, std::min(top, tip), std::max(top, tip));
        d = smoothMin(d, std::hypot(x, y - axis) - drip.radius, 0.012f);
    }
    return d;
}

float smoothstep(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

DonutPrint paintDonut(int width, int height, float ringRadius, float tubeRadius) {
    const Srgb srgb;
    DonutPrint print{width, height, std::vector<std::uint8_t>(std::size_t(width) * std::size_t(height) * 4)};
    const float tube = kTau * tubeRadius;
    const auto around = [&](float phi) { return kTau * (ringRadius + tubeRadius * std::cos(phi)); };
    // Radians round the tube from the outer equator at a row, from under the outer side (-pi/2) to under the inner.
    const auto phiAt = [&](float v) {
        const float phi = v * kTau;
        return phi >= 1.5f * kPi ? phi - kTau : phi;
    };
    const vec3 vinyl = color(240, 172, 202), icing = color(222, 40, 118), cream = color(252, 250, 246);

    // The icing's edges (m up the tube from the outer equator): a little over the outer equator with a slow wave and
    // round drips down the outside, and down the inside of the hole; how deep inside the icing a place is (m).
    const std::vector<Drip> outerDrips = drips(17, 1, 0.036f, 0.015f, 0.02f, 0.075f);
    const std::vector<Drip> innerDrips = drips(8, 2, 0.022f, 0.011f, 0.012f, 0.04f);
    const auto outerEdge = [&](float u) {
        return (0.12f + 0.05f * std::sin(kTau * 5.0f * u + 1.3f) + 0.025f * std::sin(kTau * 12.0f * u + 0.4f)) *
               tubeRadius;
    };
    const auto innerEdge = [&](float u) {
        return (kPi - 0.3f + 0.045f * std::sin(kTau * 4.0f * u + 2.1f)) * tubeRadius;
    };
    const auto insideIcing = [&](float u, float phi) {
        const float y = phi * tubeRadius;
        return -std::max(iced(outerDrips, u, around(0.0f), y, outerEdge(u), 1.0f),
                         iced(innerDrips, u, around(kPi), y, innerEdge(u), -1.0f));
    };

    // White drizzle: strokes from the inside of the hole over the top and down the outside, each swinging and leaning
    // its own way with soft turns; how much of each texel they cover.
    std::vector<float> drizzle(std::size_t(width) * std::size_t(height), 0.0f);
    constexpr int strokes = 10;
    for (int k = 0; k < strokes; ++k) {
        const float start = (float(k) + 0.5f * random(k, 0, 7)) / float(strokes);
        const float lean = (random(k, 1, 7) - 0.5f) * 0.2f;
        const float swing = 0.025f + 0.03f * random(k, 2, 7);
        const float phase = random(k, 3, 7);
        const float bends = 0.8f + 1.0f * random(k, 4, 7);
        const float wobble = 0.006f + 0.008f * random(k, 5, 7);
        const float from = kPi - 0.05f, to = 0.0f;
        const float thick = 0.003f + 0.0007f * random(k, 6, 7);
        // A swing with soft turns, between a wave and a zigzag, and a small quicker wobble.
        const auto zigzag = [](float s) { return (2.0f / kPi) * std::asin(0.8f * std::sin(kTau * s)); };
        const auto point = [&](float t) {
            const float x = lean * t + swing * zigzag(bends * t + phase) + wobble * std::sin(kTau * (3.1f * t + phase));
            return vec2(start + x / around(0.5f * kPi), std::lerp(from, to, t) / kTau);
        };
        const auto halfWidth = [&](float t) { return thick * (0.55f + 0.45f * std::sqrt(std::sin(kPi * t))); };
        constexpr int steps = 200;
        for (int i = 0; i < steps; ++i) {
            const float ta = float(i) / steps, tb = float(i + 1) / steps;
            const vec2 a = point(ta), b = point(tb);
            const float wa = halfWidth(ta), wb = halfWidth(tb);
            const float pad = std::max(wa, wb) + 0.002f;
            const int y0 = int(std::floor((std::min(a.y, b.y) - pad / tube) * float(height)));
            const int y1 = int(std::ceil((std::max(a.y, b.y) + pad / tube) * float(height)));
            const float du = pad / around(kPi);
            const int x0 = int(std::floor((std::min(a.x, b.x) - du) * float(width)));
            const int x1 = int(std::ceil((std::max(a.x, b.x) + du) * float(width)));
            for (int y = y0; y <= y1; ++y) {
                const float v = (float(y) + 0.5f) / float(height);
                const float ring = around(v * kTau);
                const float texel = std::max(ring / float(width), tube / float(height));
                const vec2 seg((b.x - a.x) * ring, (b.y - a.y) * tube);
                const int row = ((y % height) + height) % height;
                for (int x = x0; x <= x1; ++x) {
                    const vec2 p(((float(x) + 0.5f) / float(width) - a.x) * ring, (v - a.y) * tube);
                    const float h = std::clamp(glm::dot(p, seg) / std::max(glm::dot(seg, seg), 1e-12f), 0.0f, 1.0f);
                    const float distance = glm::length(p - seg * h);
                    const float cover = std::clamp((std::lerp(wa, wb, h) - distance) / texel + 0.5f, 0.0f, 1.0f);
                    float& d =
                        drizzle[std::size_t(row) * std::size_t(width) + std::size_t(((x % width) + width) % width)];
                    d = std::max(d, cover);
                }
            }
        }
    }

    // Vinyl, icing (a little deeper in colour at its edge, where it is thick), drizzle and the welds' creases.
    for (int y = 0; y < height; ++y) {
        const float phi = phiAt((float(y) + 0.5f) / float(height));
        const float texel = std::max(around(phi) / float(width), tube / float(height));
        const float weld = std::min(std::abs(phi), std::abs(phi - kPi)) * tubeRadius;
        const float crease = std::clamp((0.0008f - weld) / texel + 0.5f, 0.0f, 1.0f);
        for (int x = 0; x < width; ++x) {
            const float inside = insideIcing((float(x) + 0.5f) / float(width), phi);
            const float iced = std::clamp(inside / texel + 0.5f, 0.0f, 1.0f);
            vec3 c = glm::mix(vinyl, icing * (0.84f + 0.16f * smoothstep(0.0f, 0.006f, inside)), iced);
            const std::size_t i = std::size_t(y) * std::size_t(width) + std::size_t(x);
            c = glm::mix(c, cream, drizzle[i] * iced);
            c *= 1.0f - 0.25f * crease;
            std::uint8_t* p = &print.pixels[i * 4];
            p[0] = srgb(c.r);
            p[1] = srgb(c.g);
            p[2] = srgb(c.b);
            p[3] = 255;
        }
    }

    // Sprinkles over it all: about one in each 5.5 cm square of the icing, clear of its edge and of the drizzle; rods
    // about 3 cm long and a few round dots, in pastel colours.
    const std::array<vec3, 8> palette{color(252, 222, 80),  color(250, 168, 62),  color(146, 224, 112),
                                      color(112, 200, 246), color(170, 132, 246), color(252, 252, 250),
                                      color(255, 236, 140), color(94, 150, 240)};
    constexpr float cell = 0.055f;
    const int rows = std::max(1, int(std::lround(tube / cell)));
    for (int j = 0; j < rows; ++j) {
        const int columns = std::max(1, int(std::lround(around((float(j) + 0.5f) / float(rows) * kTau) / cell)));
        for (int i = 0; i < columns; ++i) {
            if (random(i, j, 11) > 0.9f) continue;
            const vec2 at((float(i) + 0.15f + 0.7f * random(i, j, 12)) / float(columns),
                          (float(j) + 0.15f + 0.7f * random(i, j, 13)) / float(rows));
            const int cx = std::min(int(at.x * float(width)), width - 1);
            const int cy = std::min(int(at.y * float(height)), height - 1);
            const float phi = phiAt(at.y);
            if (insideIcing(at.x, phi) < 0.012f) continue;
            if (drizzle[std::size_t(cy) * std::size_t(width) + std::size_t(cx)] > 0.1f) continue;
            const bool dot = random(i, j, 14) < 0.12f;
            const float radius = dot ? 0.006f + 0.0015f * random(i, j, 15) : 0.0034f + 0.0006f * random(i, j, 15);
            const float half = dot ? 0.0f : 0.010f + 0.004f * random(i, j, 16);
            const float angle = kPi * random(i, j, 17);
            const vec2 along(std::cos(angle), std::sin(angle));
            // Its whole length on the icing, not over its edge.
            const vec2 end(along.x * half / around(phi), along.y * half / tube);
            if (insideIcing(at.x + end.x, phiAt(std::fmod(at.y + end.y + 1.0f, 1.0f))) < radius + 0.003f ||
                insideIcing(at.x - end.x, phiAt(std::fmod(at.y - end.y + 1.0f, 1.0f))) < radius + 0.003f)
                continue;
            const vec3 hue = palette[std::size_t(random(i, j, 18) * float(palette.size())) % palette.size()];
            const float reach = half + radius + 0.002f;
            const int y0 = int(std::floor((at.y - reach / tube) * float(height)));
            const int y1 = int(std::ceil((at.y + reach / tube) * float(height)));
            const float du = reach / around(kPi);
            const int x0 = int(std::floor((at.x - du) * float(width))), x1 = int(std::ceil((at.x + du) * float(width)));
            for (int y = y0; y <= y1; ++y) {
                const float v = (float(y) + 0.5f) / float(height);
                const float ring = around(v * kTau);
                const float texel = std::max(ring / float(width), tube / float(height));
                const int row = ((y % height) + height) % height;
                for (int x = x0; x <= x1; ++x) {
                    const vec2 p(turns((float(x) + 0.5f) / float(width) - at.x) * ring, (v - at.y) * tube);
                    const float t = std::clamp(glm::dot(p, along), -half, half);
                    const float cover = std::clamp((radius - glm::length(p - t * along)) / texel + 0.5f, 0.0f, 1.0f);
                    if (cover <= 0.0f) continue;
                    const std::size_t index =
                        (std::size_t(row) * std::size_t(width) + std::size_t(((x % width) + width) % width)) * 4;
                    for (int c = 0; c < 3; ++c) {
                        std::uint8_t& texelByte = print.pixels[index + std::size_t(c)];
                        texelByte = srgb(std::lerp(srgb.decode[texelByte], hue[c], cover));
                    }
                }
            }
        }
    }
    return print;
}

} // namespace squall
