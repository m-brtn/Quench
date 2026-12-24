#include "BarFit.h"

#include "MeshKit.h"

#include <quench/core/Log.h>
#include <quench/render/MeshBuilder.h>
#include <quench/render/Renderer.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace squall {
namespace {
using namespace quench::render;
using glm::mat4;
using glm::vec2;
using glm::vec3;
using glm::vec4;
using kit::grain;
using kit::kPi;
using kit::pose;

constexpr vec3 kTeak{1.75f, 1.47f, 1.05f}, kBronze{0.23f, 0.175f, 0.11f}, kLinen{0.79f, 0.75f, 0.64f};

// ---- Profiles for the lathes ----

// A corner of a profile and how far back along both of its sides it is rounded off (m); a round is drawn with
// `steps` segments, or by its size when 0.
struct Knot {
    vec2 at;
    float round = 0.0f;
    int steps = 0;
};

// The points of a profile of corners with rounds, for kit::lathePoints: straight runs as single segments, each round
// as a curve from the point `round` before the corner to the point `round` after it. Rounds take only as many points
// as their size asks for, so a thin glass's lip and a seat's edge are smooth without a hundred rows on its sides.
std::vector<vec2> profileOf(std::initializer_list<Knot> list) {
    const std::vector<Knot> k(list);
    std::vector<vec2> out{k.front().at};
    for (std::size_t i = 1; i + 1 < k.size(); ++i) {
        const vec2 a = k[i - 1].at, p = k[i].at, b = k[i + 1].at;
        const float r = std::min({k[i].round, 0.45f * glm::distance(a, p), 0.45f * glm::distance(p, b)});
        if (r <= 0.0f) {
            out.push_back(p);
            continue;
        }
        const int steps = k[i].steps > 0 ? k[i].steps : r < 0.0025f ? 1 : r < 0.009f ? 2 : 4;
        const vec2 s = p + glm::normalize(a - p) * r, e = p + glm::normalize(b - p) * r;
        for (int j = 0; j <= steps; ++j) {
            const float t = float(j) / float(steps);
            out.push_back((1 - t) * (1 - t) * s + 2 * t * (1 - t) * p + t * t * e);
        }
    }
    out.push_back(k.back().at);
    std::vector<vec2> kept;
    for (vec2 p : out)
        if (kept.empty() || glm::distance(p, kept.back()) > 1e-5f) kept.push_back(p);
    return kept;
}

// A part turned about the y axis from such a profile (outside on the right: up the outside from the foot, inward
// over the top), about the origin.
MeshData turned(const std::vector<vec2>& profile, int sides, vec3 tint = vec3(1)) {
    MeshData m;
    kit::lathePoints(m, vec3(0), profile, tint, sides);
    return m;
}

// Each vertex's colour (rgb) by its place.
template <class Colour>
void paint(MeshData& m, Colour colourOf) {
    for (auto& v : m.vertices) v.color = vec4(colourOf(v.position), v.color.a);
}

// Each vertex's opacity by its distance from the axis and its height: glass is clearer where it is thin.
template <class Opacity>
void clarity(MeshData& m, Opacity opacityOf) {
    for (auto& v : m.vertices) v.color.a = opacityOf(glm::length(vec2(v.position.x, v.position.z)), v.position.y);
}

// Appends a part through a frame.
void add(MeshData& to, const MeshData& part, const mat4& model, vec3 tint = vec3(1)) {
    kit::append(to, part, model, tint);
}

// A closed section in the plane, counter-clockwise, its corners rounded as profileOf rounds a profile's.
std::vector<vec2> loopOf(std::initializer_list<Knot> list) {
    const std::vector<Knot> k(list);
    const std::size_t n = k.size();
    std::vector<vec2> out;
    for (std::size_t i = 0; i < n; ++i) {
        const vec2 a = k[(i + n - 1) % n].at, p = k[i].at, b = k[(i + 1) % n].at;
        const float r = std::min({k[i].round, 0.45f * glm::distance(a, p), 0.45f * glm::distance(p, b)});
        if (r <= 0.0f) {
            out.push_back(p);
            continue;
        }
        const int steps = k[i].steps > 0 ? k[i].steps : 4;
        const vec2 s = p + glm::normalize(a - p) * r, e = p + glm::normalize(b - p) * r;
        for (int j = 0; j <= steps; ++j) {
            const float t = float(j) / float(steps);
            out.push_back((1 - t) * (1 - t) * s + 2 * t * (1 - t) * p + t * t * e);
        }
    }
    return out;
}

// A bar of such a section (x, y) from z0 to z1: smooth across its rounds, sharp at its unrounded corners, its ends
// closed. The uv runs around the section and along the bar.
MeshData extruded(const std::vector<vec2>& section, float z0, float z1, vec3 tint) {
    MeshData m;
    const std::size_t n = section.size();
    std::vector<vec2> normal(n);
    for (std::size_t i = 0; i < n; ++i) {
        const vec2 d = glm::normalize(section[(i + 1) % n] - section[i]);
        normal[i] = vec2(d.y, -d.x);
    }
    const auto at = [&](std::size_t vertex, std::size_t edge) {
        const vec2 before = normal[(vertex + n - 1) % n], after = normal[vertex % n];
        return glm::dot(before, after) > 0.82f ? glm::normalize(before + after) : normal[edge];
    };
    float run = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const vec2 p = section[i], q = section[(i + 1) % n];
        const float next = run + glm::distance(p, q);
        const vec3 np(at(i, i), 0), nq(at(i + 1, i), 0);
        kit::corners(m,
                     {{{{p.x, p.y, z0}, np, {run / 0.3f, z0 / 0.3f}, vec4(0, 0, 1, 1)},
                       {{q.x, q.y, z0}, nq, {next / 0.3f, z0 / 0.3f}, vec4(0, 0, 1, 1)},
                       {{q.x, q.y, z1}, nq, {next / 0.3f, z1 / 0.3f}, vec4(0, 0, 1, 1)},
                       {{p.x, p.y, z1}, np, {run / 0.3f, z1 / 0.3f}, vec4(0, 0, 1, 1)}}},
                     tint);
        run = next;
    }
    const std::vector<std::uint32_t> fan = kit::upwardTriangles(section);
    for (const float z : {z0, z1}) {
        const vec3 facing(0, 0, z == z0 ? -1.0f : 1.0f);
        const auto first = static_cast<std::uint32_t>(m.vertices.size());
        for (vec2 p : section) m.vertices.push_back({vec3(p, z), facing, p / 0.3f, vec4(tint, 1), vec4(1, 0, 0, 1)});
        for (std::size_t t = 0; t + 2 < fan.size(); t += 3) {
            const vec2 a = section[fan[t]], b = section[fan[t + 1]], c = section[fan[t + 2]];
            const float turn = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            if ((turn > 0) == (facing.z > 0))
                m.indices.insert(m.indices.end(), {first + fan[t], first + fan[t + 1], first + fan[t + 2]});
            else
                m.indices.insert(m.indices.end(), {first + fan[t], first + fan[t + 2], first + fan[t + 1]});
        }
    }
    return m;
}

// A thin board from its middle: width along x, thickness along y, depth along z, its own texture's uv on the face
// that looks +z (u to +x, v down) and on the others a corner of it (an edge of the picture's background).
MeshData board(float width, float height, float thick) {
    MeshData m;
    const float x = 0.5f * width, y = 0.5f * height, z = 0.5f * thick;
    const vec2 edge(0.004f, 0.004f);
    const auto face = [&](vec3 n, vec3 u, vec3 v, float du, float dv, bool front) {
        const vec3 c = n * (std::abs(n.x) * x + std::abs(n.y) * y + std::abs(n.z) * z);
        std::array<kit::Corner, 4> k{};
        const std::array<vec2, 4> s{{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}};
        for (std::size_t i = 0; i < 4; ++i) {
            const vec3 p = c + u * (s[i].x * du) + v * (s[i].y * dv);
            const vec2 uv = front ? vec2(0.5f + 0.5f * s[i].x, 0.5f - 0.5f * s[i].y) : edge;
            k[i] = {p, n, uv, kit::tangentFrame(n, u, -v)};
        }
        kit::corners(m, k);
    };
    face({0, 0, 1}, {1, 0, 0}, {0, 1, 0}, x, y, true);
    face({0, 0, -1}, {-1, 0, 0}, {0, 1, 0}, x, y, false);
    face({1, 0, 0}, {0, 0, -1}, {0, 1, 0}, z, y, false);
    face({-1, 0, 0}, {0, 0, 1}, {0, 1, 0}, z, y, false);
    face({0, 1, 0}, {1, 0, 0}, {0, 0, -1}, x, z, false);
    face({0, -1, 0}, {1, 0, 0}, {0, 0, 1}, x, z, false);
    return m;
}

// ---- Chalk and ink: the menus' lettering ----

// Single-stroke capitals and figures on a cap height of 100 (x to the right, y up from the baseline). Strokes are
// parted by '|'; a stroke that begins with 's' is drawn as a smooth curve through its points.
struct Glyph {
    char c;
    float width;
    const char* strokes;
};
constexpr std::array kGlyphs{
    Glyph{'A', 60, "0 0 30 100 60 0|13 38 47 38"},
    Glyph{'C', 60, "s58 82 48 96 32 100 16 95 5 80 0 50 5 20 16 5 32 0 48 4 58 18"},
    Glyph{'D', 60, "0 0 0 100|s0 100 28 100 48 90 58 68 59 34 50 10 30 0 0 0"},
    Glyph{'E', 56, "56 100 0 100 0 0 58 0|0 52 44 52"},
    Glyph{'F', 54, "56 100 0 100 0 0|0 52 44 52"},
    Glyph{'G', 62, "s58 82 48 96 32 100 16 95 5 80 0 50 5 20 16 5 32 0 48 3 60 14 60 42|60 42 34 42"},
    Glyph{'I', 14, "6 0 6 100"},
    Glyph{'J', 50, "s46 100 46 30 42 10 28 0 14 0 4 8 0 22"},
    Glyph{'K', 56, "0 0 0 100|56 100 0 38|16 54 58 0"},
    Glyph{'L', 50, "0 100 0 0 52 0"},
    Glyph{'M', 72, "0 0 0 100 36 30 72 100 72 0"},
    Glyph{'N', 60, "0 0 0 100 60 0 60 100"},
    Glyph{'O', 64, "s32 100 12 92 2 70 0 50 2 28 12 8 32 0 52 8 62 28 64 50 62 72 52 92 32 100 18 97"},
    Glyph{'P', 56, "0 0 0 100 30 100|s30 100 48 96 57 84 57 66 48 54 30 50 0 50"},
    Glyph{'R', 58, "0 0 0 100 30 100|s30 100 48 96 57 84 57 66 48 54 30 50 0 50|28 50 58 0"},
    Glyph{'S', 56, "s56 86 44 98 26 100 8 92 4 74 14 60 34 52 52 42 58 24 50 6 30 0 10 4 0 16"},
    Glyph{'T', 62, "0 100 64 100|32 100 32 0"},
    Glyph{'U', 58, "s0 100 0 30 6 8 28 0 50 8 58 30 58 100"},
    Glyph{'Z', 58, "2 100 58 100 0 0 60 0"},
    Glyph{'1', 36, "6 78 26 100 26 0"},
    Glyph{'2', 56, "s4 80 14 96 30 100 46 96 54 82 52 66 40 48 0 0|0 0 56 0"},
    Glyph{'3', 54, "s4 90 18 100 36 100 50 90 52 74 42 60 24 54|s24 54 44 50 56 36 56 18 44 4 26 0 10 2 0 12"},
    Glyph{'4', 58, "44 0 44 100 0 30 60 30"},
    Glyph{'5', 56, "54 100 8 100 4 56|s4 56 22 62 40 60 54 48 58 28 50 8 32 0 14 2 2 12"},
    Glyph{'6', 56, "s50 96 34 100 16 92 4 70 2 44 6 18 20 2 36 0 50 8 56 26 52 42 38 52 20 52 6 42"},
    Glyph{'7', 54, "0 100 56 100 18 0"},
    Glyph{'9', 56, "s8 4 24 0 42 8 54 30 56 56 52 82 38 98 22 100 8 92 2 74 6 58 20 48 38 48 52 58"},
};

const Glyph* glyphOf(char c) {
    for (const Glyph& g : kGlyphs)
        if (g.c == c) return &g;
    return nullptr;
}

struct Stroke {
    bool smooth = false;
    std::vector<vec2> points;
};

std::vector<Stroke> strokesOf(const Glyph& g) {
    std::vector<Stroke> out;
    std::string_view s(g.strokes);
    while (!s.empty()) {
        const std::size_t bar = s.find('|');
        std::string_view part = s.substr(0, bar);
        s = bar == std::string_view::npos ? std::string_view{} : s.substr(bar + 1);
        Stroke stroke;
        if (!part.empty() && part.front() == 's') {
            stroke.smooth = true;
            part.remove_prefix(1);
        }
        std::vector<float> numbers;
        float value = 0;
        bool reading = false;
        for (char c : part) {
            if (c >= '0' && c <= '9') {
                value = value * 10 + float(c - '0');
                reading = true;
            } else if (reading) {
                numbers.push_back(value);
                value = 0;
                reading = false;
            }
        }
        if (reading) numbers.push_back(value);
        for (std::size_t i = 0; i + 1 < numbers.size(); i += 2) stroke.points.push_back({numbers[i], numbers[i + 1]});
        out.push_back(std::move(stroke));
    }
    return out;
}

// A repeatable number in [0, 1) for three integers.
float hash(int a, int b, int salt) { return grain(a * 7919 + salt * 104729, b * 31337 + salt); }

// Coverage of strokes on a picture, 0..1 per texel (rows from the top).
struct Ink {
    int width, height;
    std::vector<float> cover;
    Ink(int w, int h) : width(w), height(h), cover(std::size_t(w * h), 0.0f) {}

    // A segment of a stroke from p to q, `wp` and `wq` wide (texels, the half widths) at its ends.
    void segment(vec2 p, vec2 q, float wp, float wq, float strength) {
        const float reach = std::max(wp, wq) + 1.5f;
        const int x0 = std::max(0, int(std::floor(std::min(p.x, q.x) - reach)));
        const int x1 = std::min(width - 1, int(std::ceil(std::max(p.x, q.x) + reach)));
        const int y0 = std::max(0, int(std::floor(std::min(p.y, q.y) - reach)));
        const int y1 = std::min(height - 1, int(std::ceil(std::max(p.y, q.y) + reach)));
        const vec2 e = q - p;
        const float ee = std::max(glm::dot(e, e), 1e-6f);
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const vec2 c(float(x) + 0.5f, float(y) + 0.5f);
                const float t = std::clamp(glm::dot(c - p, e) / ee, 0.0f, 1.0f);
                const float d = glm::distance(c, p + t * e), w = std::lerp(wp, wq, t);
                const float a = std::clamp(w - d + 0.5f, 0.0f, 1.0f) * strength;
                float& here = cover[std::size_t(y * width + x)];
                here = std::max(here, a);
            }
        }
    }

    // A stroke through points (texels), its width varying along it by `seed`.
    void stroke(const std::vector<vec2>& points, float halfWidth, float strength, int seed) {
        float run = 0;
        for (std::size_t i = 0; i + 1 < points.size(); ++i) {
            const float l = glm::distance(points[i], points[i + 1]);
            const auto widthAt = [&](float s) {
                const float n = 0.5f + 0.5f * std::sin(s * 0.11f + float(seed)) * std::cos(s * 0.037f + 1.3f * seed);
                return halfWidth * (0.78f + 0.36f * n);
            };
            segment(points[i], points[i + 1], widthAt(run), widthAt(run + l), strength);
            run += l;
        }
    }
};

// A Catmull-Rom curve through the points, `per` segments between each two.
std::vector<vec2> smoothed(const std::vector<vec2>& p, int per) {
    if (p.size() < 3) return p;
    std::vector<vec2> out;
    for (std::size_t i = 0; i + 1 < p.size(); ++i) {
        const vec2 a = p[i ? i - 1 : 0], b = p[i], c = p[i + 1], d = p[std::min(i + 2, p.size() - 1)];
        for (int j = 0; j < per; ++j) {
            const float t = float(j) / float(per), t2 = t * t, t3 = t2 * t;
            out.push_back(0.5f * (2.0f * b + (c - a) * t + (2.0f * a - 5.0f * b + 4.0f * c - d) * t2 +
                                  (3.0f * b - a - 3.0f * c + d) * t3));
        }
    }
    out.push_back(p.back());
    return out;
}

// The width of a line of text in texels at a cap height (without the hand's wobble).
float textWidth(std::string_view text, float cap) {
    float w = 0;
    for (char c : text) {
        const Glyph* g = glyphOf(c);
        w += g ? (g->width + 22.0f) * 0.01f * cap : 0.45f * cap;
    }
    return w - 0.22f * cap;
}

// Writes a line of capitals by hand from `origin` (texels: its left end on the baseline): every letter a little
// differently sized, set and slanted, every point of a stroke a little off, as chalk or a pen held by a person.
void write(Ink& ink, std::string_view text, vec2 origin, float cap, float halfWidth, float strength, int seed,
           float wobble = 1.0f) {
    float x = origin.x;
    int index = 0;
    for (char c : text) {
        ++index;
        const Glyph* g = glyphOf(c);
        if (!g) {
            x += 0.45f * cap;
            continue;
        }
        const float scale = 1.0f + 0.06f * wobble * (hash(seed, index, 1) - 0.5f);
        const float rise = 0.05f * wobble * cap * (hash(seed, index, 2) - 0.5f);
        const float slant = 0.06f + 0.08f * wobble * (hash(seed, index, 3) - 0.5f);
        int k = 0;
        for (const Stroke& s : strokesOf(*g)) {
            std::vector<vec2> points;
            for (vec2 p : s.points) {
                ++k;
                const vec2 jitter(hash(seed * 31 + index, k, 4) - 0.5f, hash(seed * 31 + index, k, 5) - 0.5f);
                const vec2 q = p + jitter * 4.0f * wobble;
                points.push_back(
                    {x + 0.01f * cap * scale * (q.x + slant * q.y), origin.y - rise - 0.01f * cap * scale * q.y});
            }
            ink.stroke(s.smooth ? smoothed(points, 8) : points, halfWidth,
                       strength * (0.86f + 0.14f * hash(seed, index * 7 + k, 6)), seed * 13 + index * 5 + k);
        }
        x += (g->width + 22.0f + 6.0f * wobble * (hash(seed, index, 7) - 0.5f)) * 0.01f * cap * scale;
    }
}

// Value noise on texels, `cell` texels a cell, 0..1.
float valueNoise(vec2 p, float cell, int salt) {
    const vec2 q = p / cell;
    const int x = int(std::floor(q.x)), y = int(std::floor(q.y));
    const vec2 t = glm::smoothstep(vec2(0), vec2(1), glm::fract(q));
    return std::lerp(std::lerp(hash(x, y, salt), hash(x + 1, y, salt), t.x),
                     std::lerp(hash(x, y + 1, salt), hash(x + 1, y + 1, salt), t.x), t.y);
}

std::uint8_t srgbByte(float linear) {
    const float c = std::clamp(linear, 0.0f, 1.0f);
    const float s = c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return static_cast<std::uint8_t>(std::clamp(s, 0.0f, 1.0f) * 255.0f + 0.5f);
}

struct Picture {
    int width = 0, height = 0;
    std::vector<std::uint8_t> pixels; // sRGB RGBA8, rows from the top
};

// The drinks of the menus: a name and a price (whole units, no currency).
constexpr std::array<std::pair<std::string_view, std::string_view>, 8> kDrinks{{{"SPRITZ", "12"},
                                                                                {"MOJITO", "13"},
                                                                                {"NEGRONI", "14"},
                                                                                {"PALOMA", "12"},
                                                                                {"LEMONADE", "6"},
                                                                                {"ICED TEA", "5"},
                                                                                {"COFFEE", "4"},
                                                                                {"COCONUT", "7"}}};

// The chalk board: the drinks written by hand in white chalk with their prices in a warm yellow chalk, under a
// heading with a wavy rule, on dark slate with the dust of earlier menus wiped off it.
Picture chalkBoard() {
    constexpr int W = 512, H = 704;
    Ink white(W, H), yellow(W, H), ghost(W, H);
    const float headCap = 58.0f;
    const std::string_view head = "DRINKS";
    write(white, head, {0.5f * (W - textWidth(head, headCap)), 104.0f}, headCap, 3.4f, 1.0f, 11);
    std::vector<vec2> rule;
    for (int i = 0; i <= 40; ++i) {
        const float t = float(i) / 40.0f;
        rule.push_back({std::lerp(150.0f, 362.0f, t), 132.0f + 4.0f * std::sin(t * 6.0f * kPi) + 2.0f * t});
    }
    white.stroke(rule, 2.2f, 0.9f, 5);
    constexpr float cap = 30.0f;
    for (std::size_t i = 0; i < kDrinks.size(); ++i) {
        const float y = 212.0f + 61.0f * float(i);
        const auto [name, price] = kDrinks[i];
        write(white, name, {46.0f, y}, cap, 2.1f, 0.95f, 101 + int(i));
        const float priceX = 468.0f - textWidth(price, cap);
        write(yellow, price, {priceX, y}, cap, 2.1f, 0.95f, 301 + int(i));
        // A row of dots from the name to its price.
        const float from = 46.0f + textWidth(name, cap) + 16.0f, to = priceX - 14.0f;
        for (float x = from; x < to; x += 15.0f) {
            const vec2 at(x + 2.0f * hash(int(i), int(x), 8), y - 3.0f + 2.0f * hash(int(i), int(x), 9));
            white.segment(at, at + vec2(1.2f, 0.4f), 1.7f, 1.5f, 0.75f);
        }
    }
    // Wiped-off chalk: broad, faint swirls.
    for (int s = 0; s < 9; ++s) {
        std::vector<vec2> swirl;
        const vec2 c(W * hash(s, 1, 21), H * hash(s, 2, 21));
        const float r = 40.0f + 90.0f * hash(s, 3, 21), a0 = 6.0f * hash(s, 4, 21);
        for (int i = 0; i <= 30; ++i) {
            const float a = a0 + 3.4f * float(i) / 30.0f;
            swirl.push_back(c + r * vec2(std::cos(a), 0.6f * std::sin(a)));
        }
        ghost.stroke(swirl, 16.0f + 10.0f * hash(s, 5, 21), 0.22f, s);
    }
    Picture out{W, H, std::vector<std::uint8_t>(std::size_t(W * H * 4))};
    const vec3 slate(0.026f, 0.031f, 0.030f), chalk(0.80f, 0.79f, 0.75f), warm(0.80f, 0.62f, 0.30f);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const vec2 p{float(x), float(y)};
            const std::size_t i = std::size_t(y * W + x);
            // The board's tooth: chalk catches on its high grains and leaves the low ones dark.
            const float tooth = glm::smoothstep(0.18f, 0.62f, 0.55f * valueNoise(p, 2.3f, 31) + 0.45f * hash(x, y, 32));
            const float bite = std::lerp(0.42f, 1.0f, tooth);
            const float dust = 0.035f * valueNoise(p, 90.0f, 33) * valueNoise(p, 23.0f, 34) +
                               0.10f * ghost.cover[i] * valueNoise(p, 6.0f, 35);
            vec3 c = slate * (0.9f + 0.2f * valueNoise(p, 4.0f, 36)) + vec3(dust);
            c = glm::mix(c, chalk, white.cover[i] * bite);
            c = glm::mix(c, warm, yellow.cover[i] * bite);
            for (int k = 0; k < 3; ++k) out.pixels[i * 4 + std::size_t(k)] = srgbByte(c[k]);
            out.pixels[i * 4 + 3] = 255;
        }
    }
    return out;
}

// The menu card in its stand on the counter: the same drinks printed small in dark ink on cream card.
Picture menuCard() {
    constexpr int W = 256, H = 384;
    Ink ink(W, H);
    const std::string_view head = "MENU";
    write(ink, head, {0.5f * (W - textWidth(head, 34.0f)), 66.0f}, 34.0f, 1.9f, 1.0f, 51, 0.25f);
    ink.segment({70, 86}, {186, 86}, 0.8f, 0.8f, 0.9f);
    for (std::size_t i = 0; i < kDrinks.size(); ++i) {
        const float y = 128.0f + 30.0f * float(i);
        write(ink, kDrinks[i].first, {30.0f, y}, 14.0f, 0.95f, 1.0f, 61 + int(i), 0.2f);
        write(ink, kDrinks[i].second, {226.0f - textWidth(kDrinks[i].second, 14.0f), y}, 14.0f, 0.95f, 1.0f,
              81 + int(i), 0.2f);
    }
    Picture out{W, H, std::vector<std::uint8_t>(std::size_t(W * H * 4))};
    const vec3 paper(0.78f, 0.73f, 0.62f), black(0.02f, 0.022f, 0.026f);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const vec2 p{float(x), float(y)};
            const std::size_t i = std::size_t(y * W + x);
            const float fibre = 0.94f + 0.06f * valueNoise(p, 3.0f, 41);
            // A narrow border a little in from the edge.
            const float inX = std::min(float(x), float(W - 1 - x)), inY = std::min(float(y), float(H - 1 - y));
            const float border = std::abs(std::min(inX, inY) - 12.0f) < 0.8f ? 0.7f : 0.0f;
            const vec3 c = glm::mix(paper * fibre, black, std::max(ink.cover[i], border));
            for (int k = 0; k < 3; ++k) out.pixels[i * 4 + std::size_t(k)] = srgbByte(c[k]);
            out.pixels[i * 4 + 3] = 255;
        }
    }
    return out;
}

// ---- The pieces ----

// The bar stool, its seat 0.765 m over the floor: a teak seat turned with a dish and a rounded, chamfered edge, on
// four splayed bronze legs that bow a little outward, joined under the seat by a ring and above the floor by a ring
// for the feet; glides under the feet.
constexpr float kSeatTop = 0.765f, kSeatRadius = 0.19f, kFootRing = 0.30f;
constexpr float kLegTop = 0.125f, kLegFoot = 0.205f, kLegTopY = 0.70f, kLegFootY = 0.012f;

MeshData stoolSeat() {
    auto seat = turned(profileOf({{{0.003f, 0.712f}},
                                  {{0.150f, 0.712f}, 0.016f, 2},
                                  {{0.188f, 0.728f}, 0.010f, 2},
                                  {{0.190f, 0.752f}, 0.012f, 3},
                                  {{0.162f, kSeatTop - 0.001f}, 0.020f, 3},
                                  {{0.118f, 0.7605f}},
                                  {{0.075f, 0.7550f}},
                                  {{0.036f, 0.7522f}},
                                  {{0.003f, 0.7515f}}}),
                       64, kTeak);
    // The grain runs straight across the seat, as in a board.
    for (auto& v : seat.vertices) {
        v.uv = vec2(v.position.x, v.position.z) * 1.6f + vec2(0.37f, 0.11f);
        vec3 t = vec3(1, 0, 0) - v.normal * v.normal.x;
        if (glm::length(t) < 1e-3f) t = vec3(0, 0, 1) - v.normal * v.normal.z;
        t = glm::normalize(t);
        v.tangent = kit::tangentFrame(v.normal, t, glm::normalize(glm::cross(v.normal, t)));
    }
    return seat;
}

// The leg's axis at a height between its top and its foot: a straight splay that bows outward by up to 12 mm.
vec2 legAt(float t) {
    return {std::lerp(kLegTop, kLegFoot, t) + 0.012f * std::sin(kPi * t), std::lerp(kLegTopY, kLegFootY, t)};
}

MeshData stoolFrame() {
    MeshData m;
    // The ring under the seat.
    add(m,
        turned(
            profileOf({{{0.105f, 0.712f}}, {{0.105f, 0.688f}, 0.003f}, {{0.142f, 0.688f}, 0.003f}, {{0.142f, 0.712f}}}),
            48, kBronze),
        mat4(1));
    for (int k = 0; k < 4; ++k) {
        const float a = 0.25f * kPi + 0.5f * kPi * float(k);
        const vec3 radial(std::cos(a), 0, std::sin(a)), across(-std::sin(a), 0, std::cos(a));
        std::vector<vec3> path;
        for (int s = 0; s <= 6; ++s) {
            const vec2 p = legAt(float(s) / 6.0f);
            path.push_back(radial * p.x + vec3(0, p.y, 0));
        }
        MeshData leg;
        kit::pipe(leg, path, across, 0.0115f, 16);
        add(m, leg, mat4(1), kBronze);
        const vec2 foot = legAt(1.0f);
        add(m,
            turned(profileOf({{{0.002f, 0.0f}},
                              {{0.0135f, 0.0f}, 0.002f, 1},
                              {{0.0148f, 0.005f}, 0.003f, 1},
                              {{0.0128f, 0.013f}, 0.003f, 1},
                              {{0.002f, 0.0142f}}}),
                   12, kBronze * 0.55f),
            glm::translate(mat4(1), radial * foot.x));
    }
    // The foot ring, through the legs.
    float t = 0.5f;
    for (int i = 0; i < 30; ++i) t += (legAt(t).y - kFootRing) * 0.9f / (kLegTopY - kLegFootY);
    auto ring = torusMesh(legAt(t).x, 0.0095f, 48, 6);
    add(m, ring, glm::translate(mat4(1), {0, kFootRing, 0}), kBronze);
    return m;
}

// The high table: a honed limestone top 0.60 m across, 1.05 m over the floor, with eased arrises; under it a bronze
// plate on a column that swells into a weighted, domed cast foot.
constexpr float kTableTop = 1.05f, kTableRadius = 0.30f;

MeshData tableTop() {
    auto top = turned(profileOf({{{0.002f, 1.012f}},
                                 {{0.284f, 1.012f}, 0.004f},
                                 {{0.300f, 1.021f}, 0.006f},
                                 {{0.300f, 1.042f}, 0.006f},
                                 {{0.289f, kTableTop}, 0.004f},
                                 {{0.002f, kTableTop}}}),
                      72);
    kit::layScan(top, {0.262f, 0.327f}, 0.36f, 0.0f, 1.03f);
    return top;
}

MeshData tableBase() {
    MeshData m;
    add(m,
        turned(profileOf({{{0.002f, 0.994f}},
                          {{0.126f, 0.994f}, 0.003f},
                          {{0.129f, 0.999f}, 0.002f},
                          {{0.129f, 1.012f}},
                          {{0.002f, 1.012f}}}),
               48, kBronze),
        mat4(1));
    add(m,
        turned(profileOf({{{0.052f, 0.052f}},
                          {{0.037f, 0.078f}, 0.02f},
                          {{0.0325f, 0.13f}, 0.03f},
                          {{0.0325f, 0.94f}, 0.03f},
                          {{0.041f, 0.975f}, 0.01f},
                          {{0.041f, 0.994f}},
                          {{0.002f, 0.995f}}}),
               48, kBronze),
        mat4(1));
    add(m,
        turned(profileOf({{{0.002f, 0.0f}},
                          {{0.228f, 0.0f}, 0.003f},
                          {{0.241f, 0.011f}, 0.008f},
                          {{0.237f, 0.026f}, 0.014f},
                          {{0.150f, 0.049f}, 0.05f, 4},
                          {{0.064f, 0.061f}, 0.02f},
                          {{0.002f, 0.064f}}}),
               72, kBronze),
        mat4(1));
    return m;
}

// Drinking glasses: thin walls, a lip rounded over and a heavy base or a stem; clearer where the glass is thin.
MeshData highball() {
    auto m = turned(profileOf({{{0.002f, 0.0f}},
                               {{0.031f, 0.0f}, 0.002f},
                               {{0.0335f, 0.003f}, 0.003f},
                               {{0.0345f, 0.150f}, 0.0011f, 3},
                               {{0.0325f, 0.1505f}, 0.0011f, 3},
                               {{0.0318f, 0.0112f}, 0.006f},
                               {{0.002f, 0.0112f}}}),
                    64);
    // The walls are as clear as the glass is, the inner face clearer than the outer, which carries the reflections;
    // the lip and the heavy base show. A vertex's opacity shows far stronger than its value (walls of 0.05 read as a
    // grey band, with the cause not found): these values were chosen by looking at stills.
    clarity(m, [](float r, float y) {
        return y < 0.012f || r < 0.02f ? 0.2f : y > 0.148f ? 0.2f : r < 0.033f ? 0.005f : 0.009f;
    });
    return m;
}

MeshData rocks() {
    auto m = turned(profileOf({{{0.002f, 0.0f}},
                               {{0.0395f, 0.0f}, 0.002f},
                               {{0.0415f, 0.003f}, 0.003f},
                               {{0.0425f, 0.092f}, 0.0015f, 3},
                               {{0.0395f, 0.0925f}, 0.0015f, 3},
                               {{0.0388f, 0.0153f}, 0.008f},
                               {{0.002f, 0.0153f}}}),
                    64);
    clarity(m, [](float r, float y) {
        return y < 0.016f || r < 0.03f ? 0.19f : y > 0.090f ? 0.14f : r < 0.0405f ? 0.004f : 0.006f;
    });
    return m;
}

MeshData coupe() {
    auto m = turned(profileOf({{{0.002f, 0.0008f}},
                               {{0.040f, 0.0f}, 0.0015f},
                               {{0.0412f, 0.0022f}, 0.0012f},
                               {{0.033f, 0.004f}, 0.004f},
                               {{0.008f, 0.0085f}, 0.006f},
                               {{0.0042f, 0.016f}, 0.004f},
                               {{0.0040f, 0.086f}, 0.005f},
                               {{0.026f, 0.0985f}, 0.02f, 4},
                               {{0.0565f, 0.128f}, 0.012f},
                               {{0.0590f, 0.1335f}, 0.0008f, 3},
                               {{0.0575f, 0.1338f}, 0.0008f, 3},
                               {{0.0545f, 0.1290f}, 0.012f},
                               {{0.0255f, 0.1010f}, 0.02f, 4},
                               {{0.002f, 0.0965f}}}),
                    64);
    clarity(m, [](float r, float y) {
        return y < 0.005f || (r < 0.0065f && y < 0.098f) ? 0.45f : y > 0.131f ? 0.5f : 0.14f;
    });
    return m;
}

MeshData wineGlass() {
    auto m = turned(profileOf({{{0.002f, 0.0008f}},
                               {{0.036f, 0.0f}, 0.0015f},
                               {{0.0372f, 0.0022f}, 0.0012f},
                               {{0.030f, 0.0037f}, 0.004f},
                               {{0.0075f, 0.008f}, 0.006f},
                               {{0.0036f, 0.015f}, 0.004f},
                               {{0.0034f, 0.070f}, 0.005f},
                               {{0.022f, 0.086f}, 0.02f, 3},
                               {{0.0425f, 0.130f}, 0.03f, 4},
                               {{0.0352f, 0.200f}, 0.0007f, 2},
                               {{0.0338f, 0.2003f}, 0.0007f, 2},
                               {{0.0410f, 0.131f}, 0.03f, 4},
                               {{0.0210f, 0.0885f}, 0.02f, 3},
                               {{0.002f, 0.0835f}}}),
                    32);
    clarity(m, [](float r, float y) {
        return y < 0.0045f || (r < 0.006f && y < 0.086f) ? 0.45f : y > 0.198f ? 0.5f : 0.14f;
    });
    return m;
}

// What is left in a glass: opaque and glossy, its colour by height (a foam on a sour).
template <class Colour>
MeshData drink(std::initializer_list<Knot> knots, Colour colourOf) {
    auto m = turned(profileOf(knots), 48);
    paint(m, colourOf);
    return m;
}

// A wheel of citrus, `radius` across, 4.4 mm thick: rind, pith and flesh in segments by the vertices' colours.
MeshData wheel(float radius, vec3 rind, vec3 pith, vec3 flesh, vec3 skin) {
    const float t = 0.0022f;
    auto m = turned(profileOf({{{0.002f, -t}},
                               {{radius * 0.45f, -t}},
                               {{radius * 0.8f, -t}},
                               {{radius - 0.0035f, -t}},
                               {{radius - 0.002f, -t}},
                               {{radius - 0.0006f, -t}, 0.0008f, 2},
                               {{radius, 0.0f}},
                               {{radius - 0.0006f, t}, 0.0008f, 2},
                               {{radius - 0.002f, t}},
                               {{radius - 0.0035f, t}},
                               {{radius * 0.8f, t}},
                               {{radius * 0.45f, t}},
                               {{0.002f, t}}}),
                    36);
    for (std::size_t i = 0; i < m.vertices.size(); ++i) {
        auto& v = m.vertices[i];
        const float r = glm::length(vec2(v.position.x, v.position.z));
        const int around = int(i % 37);
        vec3 c = flesh;
        if (r > radius - 0.0021f)
            c = std::abs(v.position.y) < t * 0.9f ? rind : skin;
        else if (r > radius - 0.0036f)
            c = pith;
        else if (around % 4 == 0 || r < 0.0025f)
            c = glm::mix(flesh, pith, 0.75f);
        v.color = vec4(c, 1);
    }
    return m;
}

// ---- Bottles ----

// A bottle's form: its body's radius, where its shoulder begins, how its shoulder is rounded, its neck's radius,
// where the neck begins and its lip; and its stopper or cap.
enum class Closure { Cork, Screw, Lacquer, Stopper, Ball };
struct BottleForm {
    float radius, shoulder, shoulderRound, neckRadius, neck, lip;
    Closure closure;
};
// A: a square-shouldered spirit, B: a long-necked aperitif, C: a squat liqueur, D: a tall gin, E: a rum's flask.
constexpr std::array<BottleForm, 5> kBottleForms{{{0.040f, 0.195f, 0.018f, 0.0145f, 0.228f, 0.268f, Closure::Cork},
                                                  {0.036f, 0.165f, 0.05f, 0.0135f, 0.240f, 0.300f, Closure::Screw},
                                                  {0.047f, 0.105f, 0.035f, 0.0135f, 0.160f, 0.192f, Closure::Lacquer},
                                                  {0.034f, 0.215f, 0.012f, 0.0160f, 0.238f, 0.272f, Closure::Stopper},
                                                  {0.050f, 0.125f, 0.03f, 0.0180f, 0.165f, 0.196f, Closure::Ball}}};

MeshData bottleGlass(const BottleForm& f) {
    const float n = f.neckRadius;
    auto m = turned(profileOf({{{0.002f, 0.004f}},
                               {{f.radius - 0.010f, 0.0f}, 0.004f},
                               {{f.radius, 0.010f}, 0.007f, 3},
                               {{f.radius, f.shoulder}, f.shoulderRound, 4},
                               {{n, f.neck}, 0.012f, 3},
                               {{n, f.lip - 0.010f}, 0.002f, 1},
                               {{n + 0.0028f, f.lip - 0.007f}, 0.0015f, 1},
                               {{n + 0.0028f, f.lip - 0.001f}, 0.0015f, 1},
                               {{n + 0.0005f, f.lip}},
                               {{0.002f, f.lip}}}),
                    24);
    clarity(m, [&](float r, float y) {
        return y < 0.010f ? 0.55f : y > f.neck ? 0.42f : r < f.radius - 0.004f ? 0.3f : 0.24f;
    });
    return m;
}

// A unit column of liquid in the body: scaled in y to its level.
MeshData bottleLiquid(const BottleForm& f) {
    const float r = f.radius - 0.0025f;
    return turned(
        profileOf({{{0.002f, 0.006f / 0.2f}}, {{r - 0.006f, 0.006f / 0.2f}, 0.004f}, {{r, 1.0f}}, {{0.002f, 1.0f}}}),
        24);
}

MeshData bottleClosure(const BottleForm& f) {
    const float n = f.neckRadius, l = f.lip;
    switch (f.closure) {
    case Closure::Cork:
        return turned(profileOf({{{0.002f, l}},
                                 {{0.020f, l}, 0.002f},
                                 {{0.0215f, l + 0.004f}, 0.003f},
                                 {{0.0215f, l + 0.019f}, 0.004f},
                                 {{0.017f, l + 0.023f}, 0.006f},
                                 {{0.002f, l + 0.024f}}}),
                      16);
    case Closure::Screw:
    case Closure::Lacquer: {
        const float r = n + (f.closure == Closure::Screw ? 0.0036f : 0.0046f);
        const float h = f.closure == Closure::Screw ? 0.032f : 0.024f;
        return turned(profileOf({{{0.002f, l - h}},
                                 {{r - 0.0008f, l - h}, 0.0006f},
                                 {{r, l - h + 0.002f}, 0.0008f},
                                 {{r, l + 0.002f}, 0.002f},
                                 {{0.002f, l + 0.003f}}}),
                      16);
    }
    case Closure::Stopper:
        return turned(profileOf({{{0.002f, l}},
                                 {{0.0165f, l}, 0.001f},
                                 {{0.0178f, l + 0.003f}, 0.002f},
                                 {{0.0178f, l + 0.026f}, 0.003f},
                                 {{0.002f, l + 0.0265f}}}),
                      16);
    case Closure::Ball: {
        std::vector<vec2> p = profileOf({{{0.002f, l}}, {{0.012f, l}, 0.002f}, {{0.0095f, l + 0.007f}}});
        for (int i = 1; i <= 12; ++i) {
            const float a = glm::radians(std::lerp(-62.0f, 90.0f, float(i) / 12.0f));
            p.push_back(vec2(std::max(0.002f, 0.020f * std::cos(a)), l + 0.025f + 0.020f * std::sin(a)));
        }
        return turned(p, 16);
    }
    }
    return {};
}

// A plain paper label wrapped round the front of the body: a darker band at its top and a thin rule near its foot,
// no text. Its colour is the instance's.
MeshData bottleLabel(const BottleForm& f) {
    MeshData m;
    const float r = f.radius + 0.0006f, low = 0.25f * f.shoulder + 0.01f, high = 0.86f * f.shoulder;
    const float half = f.radius > 0.045f ? 0.85f : 1.0f;
    const auto strip = [&](float v0, float v1, float tone) {
        auto s = kit::sheet(12, 1, [&](float u, float v) {
            const float a = 0.5f * kPi + half * (1.0f - 2.0f * u);
            return vec3(r * std::cos(a), std::lerp(high, low, std::lerp(v0, v1, v)), r * std::sin(a));
        });
        add(m, s, mat4(1), vec3(tone));
    };
    strip(0.0f, 0.17f, 0.38f);
    strip(0.17f, 0.84f, 1.0f);
    strip(0.84f, 0.89f, 0.38f);
    strip(0.89f, 1.0f, 1.0f);
    return m;
}

// A bottle on a shelf: its form, its place (x, z), its turn and the lot it belongs to (bottles of one lot are of
// one spirit and carry one label).
struct ShelfBottle {
    std::size_t form;
    vec2 at;
    float yaw;
    int lot;
};

// One shelf's bottles, laid out as a bar keeps them: in the front row lots of two to four bottles of one kind close
// together with wider gaps between the lots, and behind them a few tall bottles standing in the gaps; eight to twelve
// in all, every bottle turned a little its own way.
std::vector<ShelfBottle> shelfBottles(float middle, int seed) {
    int draws = 0;
    const auto roll = [&] { return grain(seed * 131 + 7, 400 + draws++); };
    constexpr float kFrontZ = -23.592f, kBackZ = -23.718f, kHalf = 0.98f;
    const int back = 3 + (roll() < 0.45f ? 1 : 0);
    const int front = 5 + int(roll() * 3.99f);
    std::vector<ShelfBottle> out;
    // The front row's lots, first packed from x = 0.
    std::vector<ShelfBottle> row;
    std::size_t last = 99;
    float x = 0.0f;
    int lot = seed * 16;
    while (int(row.size()) < front) {
        std::size_t f = std::size_t(roll() * 4.999f);
        if (f == last) f = (f + 1 + std::size_t(roll() * 3.99f)) % kBottleForms.size();
        last = f;
        const float r = kBottleForms[f].radius;
        const int count = std::min(2 + int(roll() * 2.999f), front - int(row.size()));
        if (!row.empty()) x += kBottleForms[row.back().form].radius + 0.15f + 0.15f * roll() + r;
        for (int k = 0; k < count; ++k) {
            if (k > 0) x += std::max(2.0f * r + 0.008f, 0.09f + 0.03f * roll());
            row.push_back({f, {x, kFrontZ + 0.024f * (roll() - 0.5f)}, 1.2f * (roll() - 0.5f), lot});
        }
        ++lot;
    }
    // Then squeezed to the shelf if it is too long, and set at a random place along it.
    const float r0 = kBottleForms[row.front().form].radius, r1 = kBottleForms[row.back().form].radius;
    const float width = x + r0 + r1, room = 2.0f * kHalf;
    const float squeeze = width > room ? (room - r0 - r1) / x : 1.0f;
    const float start = middle - kHalf + r0 + std::max(0.0f, room - width) * roll();
    for (ShelfBottle& b : row) {
        b.at.x = start + b.at.x * squeeze;
        out.push_back(b);
    }
    // The tall bottles behind them, each in its own share of the shelf.
    constexpr std::array<std::size_t, 3> kTall{1, 3, 0};
    for (int k = 0; k < back; ++k, ++lot) {
        const float share = 2.0f * kHalf / float(back);
        const std::size_t f = kTall[std::size_t(roll() * 2.999f)];
        const float bx = middle - kHalf + share * (float(k) + 0.5f + 0.5f * (roll() - 0.5f));
        out.push_back({f, {bx, kBackZ + 0.016f * (roll() - 0.5f)}, 1.2f * (roll() - 0.5f), lot});
    }
    return out;
}

// ---- Places ----

struct Place {
    vec3 at;
    float yaw;
};

// The counter's eight stools, two of them pulled out and turned, and the stools of the high tables.
std::array<Place, 8> counterStools() {
    constexpr std::array<float, 8> xs{-6.35f, -5.70f, -5.05f, -4.40f, -2.70f, -2.05f, -1.40f, -0.75f};
    std::array<Place, 8> out{};
    for (std::size_t i = 0; i < xs.size(); ++i) {
        float z = bar::kCounterEdge + 0.32f, yaw = 0.31f * (grain(int(i), 3) - 0.5f);
        if (i == 2) {
            z += 0.40f;
            yaw = 0.55f;
        }
        if (i == 6) {
            z += 0.30f;
            yaw = -0.42f;
        }
        out[i] = {{xs[i] + (i == 2 ? 0.12f : i == 6 ? -0.10f : 0.0f), bar::kFloor, z}, yaw};
    }
    return out;
}

// The high tables on the terrace in front of the pavilion, clear of the way from the bay's steps to the counter,
// and the angles (rad, about the table, 0 toward +x) at which their stools stand.
struct HighTable {
    vec2 at;
    std::array<float, 3> stools;
    int count;
};
constexpr std::array<HighTable, 3> kHighTables{{{{-4.05f, -14.78f}, {{3.55f, 5.55f, 1.45f}}, 3},
                                                {{-5.95f, -15.78f}, {{0.0f, 3.25f, 0.0f}}, 2},
                                                {{3.45f, -14.92f}, {{0.6f, 3.2f, 0.0f}}, 2}}};
constexpr float kTableStoolReach = 0.56f;

std::vector<Place> tableStools() {
    std::vector<Place> out;
    int k = 0;
    for (const HighTable& t : kHighTables) {
        for (int i = 0; i < t.count; ++i, ++k) {
            const float a = t.stools[std::size_t(i)];
            const float reach = kTableStoolReach + (k == 4 ? 0.12f : 0.0f);
            const vec2 p = t.at + reach * vec2(std::cos(a), std::sin(a));
            out.push_back({{p.x, court::floorAt(p), p.y}, 1.3f * float(k) + grain(k, 17)});
        }
    }
    return out;
}

// The foot rail: 0.20 m out from the counter's face and 0.20 m over the floor, turning back into the face at its
// ends, on brackets.
constexpr float kRailY = bar::kFloor + 0.20f, kRailZ = bar::kCounterFace + 0.20f, kRailWest = -6.80f, kRailEast = 2.60f,
                kRailRadius = 0.025f;
constexpr std::array<float, 5> kRailBrackets{-5.375f, -3.55f, -1.725f, 0.30f, 1.60f};

// ---- Building ----

struct Builder {
    Scene& scene;
    std::string error;
    std::vector<std::pair<MeshId, std::size_t>> triangles{};
    std::size_t drawn = 0, instances = 0;

    MeshId mesh(const MeshData& m, std::string_view name) {
        auto id = scene.addMesh(m.desc(name));
        if (!id) {
            if (error.empty()) error = id.error();
            return {};
        }
        triangles.push_back({*id, m.indices.size() / 3});
        return *id;
    }
    void place(MeshId mesh, MaterialId material, const mat4& transform, vec4 color = vec4(1)) {
        if (!error.empty()) return;
        scene.addInstance({.mesh = mesh, .material = material, .transform = transform, .color = color});
        for (const auto& [id, count] : triangles)
            if (id == mesh) drawn += count;
        ++instances;
    }
};

} // namespace

quench::Result<void> addBarFit(Scene& scene, Renderer&, const FinishTextures& timber, const FinishTextures& stone) {
    using namespace bar;
    Builder b{scene, {}};
    // The materials: the furniture's teak, bronze and limestone, and the bar's own.
    const MaterialId teak =
        scene.addMaterial({.roughness = 0.85f, .textures = timber, .name = "Bar teak", .wetness = 0.6f});
    const MaterialId bronze =
        scene.addMaterial({.roughness = 0.33f, .metallic = 0.78f, .name = "Bar bronze", .wetness = 0.45f});
    const MaterialId limestone = scene.addMaterial(
        {.roughness = 0.62f, .textures = stone, .name = "Bar limestone", .wetness = 0.9f, .puddles = 0.2f});
    const MaterialId steel = scene.addMaterial({.baseColor = {0.86f, 0.86f, 0.88f, 1},
                                                .roughness = 0.17f,
                                                .metallic = 1.0f,
                                                .name = "Bar steel",
                                                .wetness = 0.2f});
    // Glass is drawn with a dark base, so that what lies behind it shows through it and its own light is the
    // reflection on its surface: a white base turned the bottles to milk.
    const MaterialId glass = scene.addMaterial({.baseColor = {0.055f, 0.06f, 0.06f, 1},
                                                .roughness = 0.03f,
                                                .blend = BlendMode::AlphaBlend,
                                                .name = "Bar glass",
                                                .wetness = 0.0f,
                                                .snow = 0.0f});
    // The drinking glasses cast no shadow of their own: the sun's transmittance map takes a glass's densest part
    // (its heavy base and lip) for all of it, and the stone behind a glass's clear wall was seen in that dark shadow
    // as a grey band. What is in the glass still casts its shadow.
    const MaterialId glassware = scene.addMaterial({.baseColor = {0.055f, 0.06f, 0.06f, 1},
                                                    .roughness = 0.03f,
                                                    .blend = BlendMode::AlphaBlend,
                                                    .shadows = ShadowMode::None,
                                                    .name = "Bar glassware",
                                                    .wetness = 0.0f,
                                                    .snow = 0.0f});
    const MaterialId liquid = scene.addMaterial({.roughness = 0.07f, .name = "Drinks and spirits", .wetness = 0.0f});
    const MaterialId ice = scene.addMaterial(
        {.baseColor = {0.40f, 0.46f, 0.49f, 1}, .roughness = 0.04f, .name = "Ice", .wetness = 0.0f, .snow = 0.0f});
    const MaterialId fruit = scene.addMaterial({.roughness = 0.38f, .name = "Citrus and cherries", .wetness = 0.0f});
    const MaterialId ceramic = scene.addMaterial({.roughness = 0.3f, .name = "Bar glazed ceramic", .wetness = 0.0f});
    const MaterialId paper = scene.addMaterial({.roughness = 0.86f, .name = "Paper", .wetness = 0.0f});
    const MaterialId straw =
        scene.addMaterial({.roughness = 0.7f, .doubleSided = true, .name = "Paper straws", .wetness = 0.0f});
    const MaterialId caps =
        scene.addMaterial({.roughness = 0.32f, .metallic = 0.65f, .name = "Foil and lacquer caps", .wetness = 0.0f});

    // The stools: one seat and one frame for all of them.
    const MeshId seat = b.mesh(stoolSeat(), "Bar stool seat");
    const MeshId frame = b.mesh(stoolFrame(), "Bar stool frame");
    std::vector<Place> stools;
    for (const Place& p : counterStools()) stools.push_back(p);
    for (const Place& p : tableStools()) stools.push_back(p);
    int index = 0;
    for (const Place& p : stools) {
        const mat4 t = pose(p.at, p.yaw);
        const float tone = 0.9f + 0.18f * grain(index++, 5);
        b.place(seat, teak, t, vec4(vec3(tone), 1));
        b.place(frame, bronze, t);
    }

    // The high tables.
    const MeshId top = b.mesh(tableTop(), "High table top");
    const MeshId base = b.mesh(tableBase(), "High table base");
    index = 0;
    for (const HighTable& t : kHighTables) {
        const mat4 m = pose({t.at.x, court::floorAt(t.at), t.at.y}, 1.9f * float(index++));
        b.place(top, limestone, m, vec4(0.86f, 1.02f, 1.52f, 1));
        b.place(base, bronze, m);
    }

    // The foot rail with its returns, roses and brackets.
    {
        MeshData rail;
        std::vector<vec3> path;
        constexpr float bend = 0.12f, into = bar::kCounterFace - 0.012f;
        path.push_back({kRailWest, kRailY, into});
        for (int s = 0; s <= 10; ++s) {
            const float a = kPi - 0.5f * kPi * float(s) / 10.0f;
            path.push_back({kRailWest + bend + bend * std::cos(a), kRailY, kRailZ - bend + bend * std::sin(a)});
        }
        for (int s = 0; s <= 10; ++s) {
            const float a = 0.5f * kPi - 0.5f * kPi * float(s) / 10.0f;
            path.push_back({kRailEast - bend + bend * std::cos(a), kRailY, kRailZ - bend + bend * std::sin(a)});
        }
        path.push_back({kRailEast, kRailY, into});
        kit::pipe(rail, path, {0, 1, 0}, kRailRadius, 40);
        for (auto& v : rail.vertices) v.color = vec4(kBronze, 1);
        const auto rose = turned(profileOf({{{0.002f, 0.0f}},
                                            {{0.036f, 0.0f}, 0.002f},
                                            {{0.0375f, 0.005f}, 0.003f},
                                            {{0.026f, 0.012f}, 0.006f},
                                            {{0.019f, 0.018f}, 0.004f},
                                            {{0.002f, 0.019f}}}),
                                 32, kBronze);
        const mat4 facing = glm::rotate(mat4(1), 0.5f * kPi, vec3(1, 0, 0));
        for (float x : {kRailWest, kRailEast})
            add(rail, rose, glm::translate(mat4(1), {x, kRailY, bar::kCounterFace}) * facing);
        kit::RodStock stock(24);
        for (float x : kRailBrackets) {
            add(rail, rose, glm::translate(mat4(1), {x, kRailY, bar::kCounterFace}) * facing);
            kit::rod(rail, stock, mat4(1), {x, kRailY, bar::kCounterFace}, {x, kRailY, kRailZ}, 0.0105f, kBronze);
            // A saddle under the rail.
            add(rail,
                turned(profileOf({{{0.002f, -0.004f}},
                                  {{0.019f, -0.004f}, 0.003f},
                                  {{0.019f, 0.012f}, 0.003f},
                                  {{0.002f, 0.013f}}}),
                       24, kBronze),
                glm::translate(mat4(1), {x, kRailY - kRailRadius - 0.008f, kRailZ}));
        }
        b.place(b.mesh(rail, "Bar foot rail"), bronze, mat4(1));
    }

    // ---- On the counter ----
    const float y = kCounterTop;
    // Cocktail napkins: a stack by the menu, and one under each drink.
    MeshData napkin;
    kit::box(napkin, {-0.055f, 0.0f, -0.055f}, {0.055f, 0.0014f, 0.055f}, vec3(0.92f, 0.91f, 0.87f));
    const MeshId napkinMesh = b.mesh(napkin, "Cocktail napkin");
    {
        MeshData stack;
        for (int i = 0; i < 16; ++i) {
            const mat4 layer = glm::rotate(glm::translate(mat4(1), {0.0012f * (grain(i, 1) - 0.5f), 0.0015f * float(i),
                                                                    0.0012f * (grain(i, 2) - 0.5f)}),
                                           0.035f * (grain(i, 3) - 0.5f), vec3(0, 1, 0));
            add(stack, napkin, layer, vec3(0.97f + 0.03f * grain(i, 4)));
        }
        b.place(b.mesh(stack, "Napkin stack"), paper, pose({-3.58f, y, -21.18f}, 0.3f));
    }
    // The menu card in a bronze stand.
    {
        const Picture card = menuCard();
        auto texture = scene.addTexture({std::uint32_t(card.width), std::uint32_t(card.height),
                                         std::as_bytes(std::span(card.pixels)), true, true, "Bar menu card"});
        if (!texture) return quench::Error{texture.error()};
        const MaterialId cardMaterial =
            scene.addMaterial({.roughness = 0.82f, .textures = {*texture}, .name = "Menu card", .wetness = 0.0f});
        MeshData stand = turned(profileOf({{{0.002f, 0.0f}},
                                           {{0.034f, 0.0f}, 0.002f},
                                           {{0.035f, 0.006f}, 0.003f},
                                           {{0.024f, 0.013f}, 0.006f},
                                           {{0.0045f, 0.018f}, 0.003f},
                                           {{0.0035f, 0.045f}},
                                           {{0.002f, 0.046f}}}),
                                48, kBronze);
        kit::RodStock stock(16);
        for (float x : {-0.012f, 0.012f})
            kit::rod(stand, stock, mat4(1), {x, 0.043f, -0.003f}, {x, 0.060f, -0.003f}, 0.0022f, kBronze);
        kit::rod(stand, stock, mat4(1), {-0.014f, 0.046f, -0.003f}, {0.014f, 0.046f, -0.003f}, 0.0025f, kBronze);
        const mat4 at = pose({-3.30f, y, -21.00f}, 0.18f);
        b.place(b.mesh(stand, "Menu stand"), bronze, at);
        b.place(b.mesh(board(0.105f, 0.158f, 0.0012f), "Menu card"), cardMaterial,
                at * glm::translate(mat4(1), {0, 0.04f + 0.079f, 0.0f}));
    }
    // The drinks.
    const MeshId highballMesh = b.mesh(highball(), "Highball glass");
    const MeshId rocksMesh = b.mesh(rocks(), "Rocks glass");
    const MeshId coupeMesh = b.mesh(coupe(), "Coupe glass");
    const MeshId spritz =
        b.mesh(drink({{{0.002f, 0.0115f}}, {{0.0313f, 0.0115f}, 0.005f}, {{0.0313f, 0.112f}}, {{0.002f, 0.112f}}},
                     [](vec3 p) { return p.y > 0.111f ? vec3(0.62f, 0.16f, 0.03f) : vec3(0.55f, 0.12f, 0.02f); }),
               "Spritz");
    const MeshId tea =
        b.mesh(drink({{{0.002f, 0.0115f}}, {{0.0313f, 0.0115f}, 0.005f}, {{0.0313f, 0.104f}}, {{0.002f, 0.104f}}},
                     [](vec3) { return vec3(0.20f, 0.07f, 0.012f); }),
               "Iced tea");
    const MeshId negroni =
        b.mesh(drink({{{0.002f, 0.0156f}}, {{0.0384f, 0.0156f}, 0.007f}, {{0.0386f, 0.058f}}, {{0.002f, 0.058f}}},
                     [](vec3) { return vec3(0.30f, 0.018f, 0.014f); }),
               "Negroni");
    const MeshId sour =
        b.mesh(drink({{{0.002f, 0.0969f}}, {{0.0254f, 0.1013f}, 0.012f}, {{0.0468f, 0.1220f}}, {{0.002f, 0.1220f}}},
                     [](vec3 p) { return p.y > 0.1215f ? vec3(0.86f, 0.74f, 0.70f) : vec3(0.62f, 0.16f, 0.20f); }),
               "Sour");
    const MeshId orange = b.mesh(
        wheel(0.026f, {0.80f, 0.20f, 0.01f}, {0.92f, 0.80f, 0.55f}, {0.85f, 0.30f, 0.03f}, {0.70f, 0.16f, 0.01f}),
        "Orange wheel");
    const MeshId lemon = b.mesh(
        wheel(0.024f, {0.82f, 0.58f, 0.03f}, {0.94f, 0.90f, 0.68f}, {0.90f, 0.74f, 0.18f}, {0.70f, 0.48f, 0.02f}),
        "Lemon wheel");
    const MeshId lime = b.mesh(
        wheel(0.021f, {0.10f, 0.32f, 0.03f}, {0.78f, 0.82f, 0.50f}, {0.36f, 0.58f, 0.08f}, {0.06f, 0.20f, 0.02f}),
        "Lime wheel");
    MeshData strawData;
    {
        const std::array<vec3, 2> path{vec3(0, 0, 0), vec3(0, 0.205f, 0)};
        kit::pipe(strawData, path, {1, 0, 0}, 0.003f, 16);
    }
    const MeshId strawMesh = b.mesh(strawData, "Paper straw");
    MeshData cherryData = sphereMesh(0.0095f, 8, 16);
    paint(cherryData, [](vec3) { return vec3(0.26f, 0.006f, 0.012f); });
    {
        MeshData stem;
        std::vector<vec3> path;
        for (int s = 0; s <= 6; ++s) {
            const float t = float(s) / 6.0f;
            path.push_back({0.006f * std::sin(2.2f * t), 0.008f + 0.034f * t, 0.0f});
        }
        kit::pipe(stem, path, {0, 0, 1}, 0.0011f, 8);
        add(cherryData, stem, mat4(1), vec3(0.18f, 0.16f, 0.05f));
    }
    const MeshId cherry = b.mesh(cherryData, "Cherry");
    // A citrus wheel over a glass's rim: half in it, half outside, cut to the middle and slipped on.
    const auto onRim = [](const mat4& glassAt, float rim, float lip, float turn, float radius) {
        const vec3 radial(std::cos(turn), 0, std::sin(turn));
        return glassAt * glm::translate(mat4(1), radial * rim + vec3(0, lip - 0.35f * radius, 0)) *
               glm::rotate(mat4(1), -turn, vec3(0, 1, 0)) * glm::rotate(mat4(1), 0.5f * kPi, vec3(1, 0, 0));
    };
    struct Served {
        vec2 at;
        float turn;
    };
    // A spritz with an orange and a straw, a negroni, a sour in a coupe with a cherry and an iced tea with lemon.
    const std::array<Served, 4> served{
        {{{-5.66f, -20.93f}, 0.4f}, {{-4.43f, -20.97f}, 1.1f}, {{-2.02f, -20.91f}, 2.0f}, {{-0.78f, -20.95f}, 0.7f}}};
    for (std::size_t i = 0; i < served.size(); ++i) {
        const Served& s = served[i];
        b.place(napkinMesh, paper, pose({s.at.x, y, s.at.y}, s.turn * 0.7f));
        const mat4 at = pose({s.at.x, y + 0.0014f, s.at.y}, s.turn);
        if (i == 0 || i == 3) {
            b.place(highballMesh, glassware, at);
            b.place(i == 0 ? spritz : tea, liquid, at);
            b.place(i == 0 ? orange : lemon, fruit, onRim(at, 0.0335f, 0.1505f, 0.6f, i == 0 ? 0.026f : 0.024f));
            const mat4 strawAt = at * glm::translate(mat4(1), {-0.014f, 0.013f, -0.008f}) *
                                 glm::rotate(mat4(1), 0.17f, glm::normalize(vec3(0.5f, 0, -1.0f)));
            b.place(strawMesh, straw, strawAt, i == 0 ? vec4(0.06f, 0.26f, 0.24f, 1) : vec4(0.85f, 0.83f, 0.78f, 1));
        } else if (i == 1) {
            b.place(rocksMesh, glassware, at);
            b.place(negroni, liquid, at);
            b.place(orange, fruit,
                    at * glm::translate(mat4(1), {0.006f, 0.0585f, 0.004f}) *
                        glm::rotate(mat4(1), 0.12f, vec3(1, 0, 0)));
        } else {
            b.place(coupeMesh, glassware, at);
            b.place(sour, liquid, at);
            b.place(cherry, fruit,
                    at * glm::translate(mat4(1), {0.012f, 0.1225f, 0.006f}) *
                        glm::rotate(mat4(1), 0.5f, vec3(0, 0, 1)));
        }
    }

    // The service end: an unbranded tap tower with two taps over a drip tray, an ice bucket with tongs, a shaker, a
    // jigger and a tray of garnishes on a teak board. The tower's taps face the bartender.
    {
        MeshData tower;
        add(tower,
            turned(profileOf({{{0.002f, 0.0f}},
                              {{0.064f, 0.0f}, 0.002f},
                              {{0.066f, 0.004f}, 0.003f},
                              {{0.058f, 0.010f}, 0.006f},
                              {{0.036f, 0.022f}, 0.010f},
                              {{0.031f, 0.045f}, 0.012f},
                              {{0.030f, 0.37f}},
                              {{0.002f, 0.37f}}}),
                   64),
            mat4(1));
        const auto crossbar = turned(profileOf({{{0.002f, -0.166f}},
                                                {{0.032f, -0.155f}, 0.013f, 6},
                                                {{0.032f, 0.155f}, 0.013f, 6},
                                                {{0.002f, 0.166f}}}),
                                     64);
        add(tower, crossbar, glm::translate(mat4(1), {0, 0.37f, 0}) * glm::rotate(mat4(1), -0.5f * kPi, vec3(0, 0, 1)));
        MeshData handles;
        for (float x : {-0.085f, 0.085f}) {
            std::vector<vec3> path{{x, 0.37f, 0.0f}, {x, 0.37f, 0.07f}};
            for (int s = 1; s <= 8; ++s) {
                const float a = 0.5f * kPi * float(s) / 8.0f;
                path.push_back({x, 0.37f - 0.024f * (1.0f - std::cos(a)), 0.07f + 0.024f * std::sin(a)});
            }
            path.push_back({x, 0.33f, 0.094f});
            kit::pipe(tower, path, {1, 0, 0}, 0.0105f, 24);
            add(tower,
                turned(profileOf({{{0.002f, 0.0f}},
                                  {{0.0095f, 0.0f}, 0.001f},
                                  {{0.0118f, 0.003f}, 0.001f},
                                  {{0.0118f, 0.013f}},
                                  {{0.0105f, 0.015f}}}),
                       32),
                glm::translate(mat4(1), {x, 0.318f, 0.094f}));
            add(tower,
                turned(profileOf({{{0.002f, 0.0f}},
                                  {{0.014f, 0.0f}, 0.002f},
                                  {{0.014f, 0.012f}, 0.003f},
                                  {{0.008f, 0.018f}},
                                  {{0.002f, 0.0185f}}}),
                       40),
                glm::translate(mat4(1), {x, 0.398f, 0.0f}));
            add(handles,
                turned(profileOf({{{0.002f, 0.016f}},
                                  {{0.0072f, 0.016f}},
                                  {{0.0082f, 0.032f}, 0.004f},
                                  {{0.0128f, 0.118f}, 0.012f},
                                  {{0.0135f, 0.150f}, 0.008f},
                                  {{0.002f, 0.158f}}}),
                       40, kTeak * 0.7f),
                glm::translate(mat4(1), {x, 0.398f, 0.0f}));
        }
        // The drip tray: a steel pan with a slotted grille.
        MeshData tray;
        kit::box(tray, {-0.20f, 0.0f, 0.068f}, {0.20f, 0.004f, 0.182f});
        for (float z : {0.068f, 0.178f}) kit::box(tray, {-0.20f, 0.004f, z}, {0.20f, 0.022f, z + 0.004f});
        for (float x : {-0.20f, 0.196f}) kit::box(tray, {x, 0.004f, 0.072f}, {x + 0.004f, 0.022f, 0.178f});
        for (int i = 0; i < 9; ++i) {
            const float z = 0.078f + 0.0115f * float(i);
            kit::box(tray, {-0.196f, 0.016f, z}, {0.196f, 0.0205f, z + 0.0045f});
        }
        add(tower, tray, mat4(1));
        const mat4 at = pose({0.45f, y, -21.22f}, kPi);
        b.place(b.mesh(tower, "Tap tower"), steel, at);
        b.place(b.mesh(handles, "Tap handles"), teak, at);
    }
    {
        // The ice bucket, double-walled, with ring handles; ice heaped in it and tongs leaning in the ice.
        MeshData bucket = turned(profileOf({{{0.002f, 0.0f}},
                                            {{0.074f, 0.0f}, 0.003f},
                                            {{0.078f, 0.006f}, 0.004f},
                                            {{0.094f, 0.188f}, 0.004f},
                                            {{0.099f, 0.193f}, 0.0025f},
                                            {{0.0985f, 0.199f}, 0.002f, 3},
                                            {{0.093f, 0.198f}, 0.002f},
                                            {{0.089f, 0.190f}, 0.004f},
                                            {{0.0735f, 0.012f}, 0.006f},
                                            {{0.002f, 0.012f}}}),
                                 64);
        for (float s : {-1.0f, 1.0f}) {
            add(bucket, torusMesh(0.026f, 0.0032f, 40, 8),
                glm::translate(mat4(1), {s * 0.1015f, 0.142f, 0}) * glm::rotate(mat4(1), 0.5f * kPi, vec3(0, 0, 1)));
            add(bucket, sphereMesh(0.0065f, 8, 16), glm::translate(mat4(1), {s * 0.097f, 0.17f, 0}));
        }
        std::vector<vec3> path;
        for (float s : {-1.0f, 1.0f}) {
            if (s > 0)
                for (int k = 1; k < 10; ++k) {
                    const float a = kPi * (1.0f - float(k) / 10.0f);
                    path.push_back({0.0075f * std::cos(a), 0.165f + 0.0075f * std::sin(a), 0});
                }
            const vec3 tip(s * 0.013f, 0.0f, 0), hinge(s * 0.0075f, 0.165f, 0);
            if (s < 0) {
                path.push_back(tip);
                path.push_back(glm::mix(tip, hinge, 0.5f));
                path.push_back(hinge);
            } else {
                path.push_back(hinge);
                path.push_back(glm::mix(hinge, tip, 0.5f));
                path.push_back(tip);
            }
        }
        MeshData tongs;
        kit::pipe(tongs, path, {0, 0, 1}, 0.0026f, 12);
        add(bucket, tongs,
            glm::translate(mat4(1), {-0.025f, 0.065f, 0.02f}) * glm::rotate(mat4(1), -0.5f, vec3(0, 0, 1)));
        const mat4 at = pose({1.32f, y, -21.28f}, 0.4f);
        b.place(b.mesh(bucket, "Ice bucket"), steel, at);
        MeshData cubes;
        add(cubes,
            turned(profileOf({{{0.002f, 0.150f}}, {{0.086f, 0.150f}}, {{0.0885f, 0.160f}}, {{0.002f, 0.160f}}}), 48),
            mat4(1));
        const MeshData cube = [] {
            MeshData c = sphereMesh(1.0f, 6, 12);
            for (auto& v : c.vertices) {
                const vec3 s = glm::abs(v.position), sign = glm::sign(v.position);
                v.position = 0.0135f * sign * glm::pow(s, vec3(0.3f));
                v.normal = glm::normalize(sign * glm::pow(s, vec3(1.7f)));
            }
            return c;
        }();
        for (int i = 0; i < 17; ++i) {
            const float a = 2.0f * kPi * grain(i, 61), r = 0.072f * std::sqrt(grain(i, 62));
            const vec3 p(r * std::cos(a), 0.163f + 0.016f * grain(i, 63) + 0.01f * (1.0f - r / 0.072f),
                         r * std::sin(a));
            add(cubes, cube,
                glm::rotate(glm::rotate(glm::translate(mat4(1), p), 3.0f * grain(i, 64), vec3(0, 1, 0)),
                            0.7f * grain(i, 65), glm::normalize(vec3(1, 0, 1))));
        }
        b.place(b.mesh(cubes, "Ice"), ice, at);
    }
    {
        // The cocktail shaker and the jigger.
        const auto shaker = turned(profileOf({{{0.002f, 0.0f}},
                                              {{0.034f, 0.0f}, 0.002f},
                                              {{0.036f, 0.004f}, 0.003f},
                                              {{0.0425f, 0.122f}, 0.004f},
                                              {{0.0445f, 0.128f}, 0.002f},
                                              {{0.0445f, 0.140f}, 0.003f},
                                              {{0.040f, 0.162f}, 0.012f},
                                              {{0.0175f, 0.188f}, 0.008f},
                                              {{0.0165f, 0.200f}},
                                              {{0.0185f, 0.202f}, 0.0015f},
                                              {{0.0190f, 0.222f}, 0.004f},
                                              {{0.002f, 0.2235f}}}),
                                   64);
        b.place(b.mesh(shaker, "Cocktail shaker"), steel, pose({1.74f, y, -21.44f}));
        const auto jigger = turned(profileOf({{{0.002f, 0.0440f}},
                                              {{0.0070f, 0.0440f}, 0.002f},
                                              {{0.0200f, 0.0012f}, 0.0008f},
                                              {{0.0215f, 0.0f}, 0.0008f},
                                              {{0.0222f, 0.0016f}, 0.001f},
                                              {{0.0090f, 0.0470f}, 0.004f},
                                              {{0.0090f, 0.0505f}, 0.004f},
                                              {{0.0198f, 0.0942f}, 0.001f},
                                              {{0.0200f, 0.0960f}, 0.0008f},
                                              {{0.0188f, 0.0955f}, 0.0008f},
                                              {{0.0080f, 0.0525f}, 0.002f},
                                              {{0.002f, 0.0525f}}}),
                                   64);
        b.place(b.mesh(jigger, "Jigger"), steel, pose({1.88f, y, -21.26f}));
    }
    {
        // The garnish tray: three glazed ramekins on a teak board, with lime and lemon wheels and cherries.
        MeshData boardData = kit::beam({-0.16f, 0.009f, 0.0f}, {0.16f, 0.009f, 0.0f}, 0.125f, 0.018f);
        MeshData tray;
        add(tray, boardData, kit::spanFrame({-0.16f, 0.009f, 0.0f}, {0.16f, 0.009f, 0.0f}), kTeak);
        const mat4 at = pose({2.36f, y, -21.30f}, -0.25f);
        b.place(b.mesh(tray, "Garnish board"), teak, at);
        const auto ramekin = turned(profileOf({{{0.002f, 0.0f}},
                                               {{0.034f, 0.0f}, 0.002f},
                                               {{0.036f, 0.004f}, 0.002f},
                                               {{0.037f, 0.040f}, 0.0015f, 3},
                                               {{0.034f, 0.041f}, 0.0015f, 3},
                                               {{0.032f, 0.008f}, 0.005f},
                                               {{0.002f, 0.0075f}}}),
                                    48, kLinen);
        const MeshId ramekinMesh = b.mesh(ramekin, "Ramekin");
        for (int i = 0; i < 3; ++i) {
            const mat4 dish = at * glm::translate(mat4(1), {-0.10f + 0.10f * float(i), 0.018f, 0.0f});
            b.place(ramekinMesh, ceramic, dish);
            for (int k = 0; k < (i == 2 ? 6 : 4); ++k) {
                const float a = 2.0f * kPi * (float(k) / (i == 2 ? 6.0f : 4.0f)) + grain(i, k);
                const vec3 p(0.013f * std::cos(a), 0.016f + 0.006f * float(k % 2), 0.013f * std::sin(a));
                if (i == 2) {
                    b.place(cherry, fruit, dish * glm::translate(mat4(1), p) * glm::rotate(mat4(1), a, vec3(0, 1, 0)));
                } else {
                    const mat4 lay = dish * glm::translate(mat4(1), p) * glm::rotate(mat4(1), a, vec3(0, 1, 0)) *
                                     glm::rotate(mat4(1), 0.9f + 0.4f * grain(k, i), vec3(1, 0, 0));
                    b.place(i == 0 ? lime : lemon, fruit, lay);
                }
            }
        }
    }

    // ---- The back bar ----
    int bottles = 0;
    // The bottles on the shelves of the two niches behind the counter: five forms, grouped as a bar keeps them.
    {
        struct Spirit {
            vec4 glass;
            vec3 liquid;
            vec3 cap;
            std::array<vec3, 3> labels;
        };
        // For each form: the glass's tint and how much more opaque it is, the liquid (black: none) and the cap.
        const std::array<std::array<Spirit, 2>, 5> spirits{{
            {{{{0.93f, 0.96f, 0.94f, 1.0f},
               {0.30f, 0.12f, 0.02f},
               kTeak * 0.55f,
               {{{0.86f, 0.80f, 0.62f}, {0.05f, 0.05f, 0.05f}, {0.06f, 0.18f, 0.10f}}}},
              {{0.93f, 0.96f, 0.94f, 1.0f},
               {0.20f, 0.07f, 0.012f},
               kTeak * 0.4f,
               {{{0.30f, 0.03f, 0.05f}, {0.86f, 0.80f, 0.62f}, {0.08f, 0.08f, 0.10f}}}}}},
            {{{{0.26f, 0.45f, 0.26f, 2.4f},
               {0.33f, 0.02f, 0.02f},
               {0.75f, 0.55f, 0.22f},
               {{{0.88f, 0.84f, 0.72f}, {0.86f, 0.86f, 0.84f}, {0.70f, 0.10f, 0.06f}}}},
              {{0.55f, 0.32f, 0.10f, 2.2f},
               {0.45f, 0.26f, 0.03f},
               {0.45f, 0.05f, 0.04f},
               {{{0.86f, 0.86f, 0.84f}, {0.88f, 0.84f, 0.72f}, {0.05f, 0.05f, 0.05f}}}}}},
            {{{{0.95f, 0.96f, 0.95f, 1.0f},
               {0.70f, 0.20f, 0.01f},
               {0.03f, 0.03f, 0.03f},
               {{{0.90f, 0.78f, 0.25f}, {0.86f, 0.86f, 0.84f}, {0.05f, 0.05f, 0.05f}}}},
              {{0.95f, 0.96f, 0.95f, 1.0f},
               {0.12f, 0.32f, 0.03f},
               {0.75f, 0.58f, 0.24f},
               {{{0.86f, 0.86f, 0.84f}, {0.30f, 0.03f, 0.06f}, {0.05f, 0.12f, 0.06f}}}}}},
            {{{{0.72f, 0.94f, 0.94f, 1.3f},
               {0, 0, 0},
               kTeak * 0.9f,
               {{{0.90f, 0.90f, 0.88f}, {0.03f, 0.05f, 0.15f}, {0.86f, 0.80f, 0.62f}}}},
              {{0.42f, 0.62f, 0.92f, 1.8f},
               {0, 0, 0},
               kTeak * 0.75f,
               {{{0.90f, 0.90f, 0.88f}, {0.86f, 0.80f, 0.62f}, {0.03f, 0.05f, 0.15f}}}}}},
            {{{{0.93f, 0.95f, 0.94f, 1.0f},
               {0.17f, 0.055f, 0.01f},
               kTeak * 0.6f,
               {{{0.05f, 0.05f, 0.05f}, {0.86f, 0.80f, 0.62f}, {0.30f, 0.03f, 0.05f}}}},
              {{0.93f, 0.95f, 0.94f, 1.0f},
               {0.45f, 0.22f, 0.04f},
               kTeak * 0.5f,
               {{{0.86f, 0.80f, 0.62f}, {0.05f, 0.05f, 0.05f}, {0.06f, 0.18f, 0.10f}}}}}},
        }};
        std::array<MeshId, 5> glassOf{}, liquidOf{}, closureOf{}, labelOf{};
        for (std::size_t f = 0; f < kBottleForms.size(); ++f) {
            glassOf[f] = b.mesh(bottleGlass(kBottleForms[f]), "Bottle");
            liquidOf[f] = b.mesh(bottleLiquid(kBottleForms[f]), "Spirit in a bottle");
            closureOf[f] = b.mesh(bottleClosure(kBottleForms[f]), "Bottle closure");
            labelOf[f] = b.mesh(bottleLabel(kBottleForms[f]), "Bottle label");
        }
        // The labels: plain paper and cream on most, a colour on about a third; a lot shares its label.
        constexpr std::array<vec3, 8> kLabels{{{0.88f, 0.87f, 0.84f},
                                               {0.86f, 0.79f, 0.58f},
                                               {0.90f, 0.89f, 0.86f},
                                               {0.34f, 0.04f, 0.05f},
                                               {0.04f, 0.04f, 0.045f},
                                               {0.07f, 0.21f, 0.11f},
                                               {0.04f, 0.06f, 0.18f},
                                               {0.72f, 0.48f, 0.13f}}};
        int n = 0;
        for (int niche = 0; niche < 2; ++niche) {
            for (int shelf = 0; shelf < 2; ++shelf) {
                for (const ShelfBottle& bottle : shelfBottles(kNicheX[std::size_t(niche)], 3 + niche * 2 + shelf)) {
                    const std::size_t f = bottle.form;
                    const BottleForm& form = kBottleForms[f];
                    const Spirit& s = spirits[f][std::size_t(grain(bottle.lot, 71) < 0.5f ? 0 : 1)];
                    const mat4 at = pose({bottle.at.x, kShelfTops[std::size_t(shelf)], bottle.at.y}, bottle.yaw);
                    if (s.liquid.r + s.liquid.g + s.liquid.b > 0) {
                        const float level = form.shoulder * (0.35f + 0.6f * grain(n, 75));
                        b.place(liquidOf[f], liquid, at * glm::scale(mat4(1), {1, level, 1}), vec4(s.liquid, 1));
                    }
                    b.place(glassOf[f], glass, at, s.glass);
                    const bool wooden = form.closure == Closure::Cork || form.closure == Closure::Stopper ||
                                        form.closure == Closure::Ball;
                    b.place(closureOf[f], wooden ? teak : caps, at, vec4(s.cap, 1));
                    const int pick = grain(n, 77) < 0.75f ? bottle.lot : n + 1000;
                    const float u = grain(pick, 76);
                    const std::size_t label =
                        u < 0.62f ? std::size_t(u / 0.62f * 2.999f) : 3 + std::size_t((u - 0.62f) / 0.38f * 4.999f);
                    b.place(labelOf[f], paper, at, vec4(kLabels[label], 1));
                    ++n;
                }
            }
        }
        bottles = n;
    }
    // The stemware rack: bronze rails of an inverted tee, thin lips with rounded edges on a web, the outer two with a
    // lip on their inner side only; wine glasses hung upside down by their feet in about two thirds of its places.
    int hung = 0;
    {
        constexpr float lip = 0.5f * (kRackPitch - kRackGap), web = 0.003f, thick = 0.004f,
                        h = kRackWebTop - kRackFlange;
        const vec3 warm(1.0f);
        const auto full = extruded(loopOf({{{-lip, -thick}, 0.0015f, 2},
                                           {{lip, -thick}, 0.0015f, 2},
                                           {{lip, 0.0f}, 0.0015f, 2},
                                           {{web, 0.0f}, 0.002f, 3},
                                           {{web, h}, 0.0025f, 3},
                                           {{-web, h}, 0.0025f, 3},
                                           {{-web, 0.0f}, 0.002f, 3},
                                           {{-lip, 0.0f}, 0.0015f, 2}}),
                                   kRackBack, kRackFront, warm);
        const auto west = extruded(loopOf({{{-web, -thick}, 0.0015f, 2},
                                           {{lip, -thick}, 0.0015f, 2},
                                           {{lip, 0.0f}, 0.0015f, 2},
                                           {{web, 0.0f}, 0.002f, 3},
                                           {{web, h}, 0.0025f, 3},
                                           {{-web, h}, 0.0025f, 3}}),
                                   kRackBack, kRackFront, warm);
        const auto east = extruded(loopOf({{{-lip, -thick}, 0.0015f, 2},
                                           {{web, -thick}, 0.0015f, 2},
                                           {{web, h}, 0.0025f, 3},
                                           {{-web, h}, 0.0025f, 3},
                                           {{-web, 0.0f}, 0.002f, 3},
                                           {{-lip, 0.0f}, 0.0015f, 2}}),
                                   kRackBack, kRackFront, warm);
        MeshData rails;
        for (int k = 0; k <= kRackSlots; ++k) {
            const mat4 at = glm::translate(mat4(1), {kRackWest + kRackPitch * float(k), kRackFlange, 0});
            if (k == 0)
                add(rails, west, at);
            else if (k == kRackSlots)
                add(rails, east, at);
            else
                add(rails, full, at);
        }
        // Polished bronze, warmer and brighter than the stools' cast bronze, so that it reads as metal in the shade.
        const MaterialId rackBronze = scene.addMaterial({.baseColor = {0.70f, 0.42f, 0.17f, 1},
                                                         .roughness = 0.34f,
                                                         .metallic = 0.85f,
                                                         .name = "Rack bronze",
                                                         .wetness = 0.0f});
        b.place(b.mesh(rails, "Stemware rack rails"), rackBronze, mat4(1));
        const MeshId wine = b.mesh(wineGlass(), "Wine glass");
        int k = 0;
        for (int slot = 0; slot < kRackSlots; ++slot) {
            for (int row = 0; row < 3; ++row, ++k) {
                if (grain(k, 83) < 0.52f) continue;
                const vec3 at(kRackWest + kRackPitch * (float(slot) + 0.5f), kRackFlange + 0.0042f,
                              kRackBack + 0.08f + 0.15f * float(row) + 0.012f * (grain(k, 84) - 0.5f));
                b.place(wine, glassware, glm::rotate(glm::translate(mat4(1), at), kPi, vec3(1, 0, 0)));
                ++hung;
            }
        }
    }

    // The chalk menu board on the west screen, in a teak frame on two bronze brackets.
    {
        const Picture chalk = chalkBoard();
        auto texture = scene.addTexture({std::uint32_t(chalk.width), std::uint32_t(chalk.height),
                                         std::as_bytes(std::span(chalk.pixels)), true, true, "Bar chalk board"});
        if (!texture) return quench::Error{texture.error()};
        const MaterialId slate =
            scene.addMaterial({.roughness = 0.93f, .textures = {*texture}, .name = "Chalk board", .wetness = 0.2f});
        constexpr float w = 0.62f, h = 0.86f, border = 0.045f;
        const mat4 at = pose({-7.873f + 0.016f, 2.06f, -19.56f}, 0.5f * kPi);
        b.place(b.mesh(board(w, h, 0.012f), "Chalk board"), slate, at);
        MeshData rim;
        const auto piece = [&](vec3 a, vec3 c, float width) {
            add(rim, kit::beam(a, c, width, 0.03f), kit::spanFrame(a, c), kTeak * 0.8f);
        };
        piece({-0.5f * w - 0.5f * border, -0.5f * h - border, 0.006f},
              {-0.5f * w - 0.5f * border, 0.5f * h + border, 0.006f}, border);
        piece({0.5f * w + 0.5f * border, -0.5f * h - border, 0.006f},
              {0.5f * w + 0.5f * border, 0.5f * h + border, 0.006f}, border);
        piece({-0.5f * w, 0.5f * h + 0.5f * border, 0.006f}, {0.5f * w, 0.5f * h + 0.5f * border, 0.006f}, border);
        piece({-0.5f * w, -0.5f * h - 0.5f * border, 0.006f}, {0.5f * w, -0.5f * h - 0.5f * border, 0.006f}, border);
        b.place(b.mesh(rim, "Chalk board frame"), teak, at);
        MeshData brackets;
        kit::RodStock stock(24);
        for (float x : {-0.22f, 0.22f}) {
            kit::rod(brackets, stock, mat4(1), {x, 0.5f * h + border - 0.01f, -0.018f},
                     {x, 0.5f * h + border - 0.01f, 0.024f}, 0.007f, kBronze);
            kit::rod(brackets, stock, mat4(1), {x, 0.5f * h + border - 0.035f, 0.022f},
                     {x, 0.5f * h + border + 0.006f, 0.022f}, 0.006f, kBronze);
        }
        b.place(b.mesh(brackets, "Chalk board brackets"), bronze, at);
    }
    if (!b.error.empty()) return quench::Error{b.error};
    quench::log::info("squall",
                      "Bar fit-out: {} triangles drawn in {} instances of {} meshes ({} bottles, {} hanging glasses), "
                      "no lights",
                      b.drawn, b.instances, b.triangles.size(), bottles, hung);
    return {};
}

void notePavilionTriangles(std::size_t backBar, std::size_t rack, std::size_t whole) {
    quench::log::info("squall", "Pavilion: {} triangles, of them the back bar {} and the stemware rack's frame {}",
                      whole, backBar, rack);
}

void barSolids(std::vector<court::Solid>& solids) {
    using court::Solid;
    for (const Place& p : counterStools())
        solids.push_back(court::turnedBox(Solid::Kind::Fitting, p.at, p.yaw, {-kSeatRadius, 0, -kSeatRadius},
                                          {kSeatRadius, kSeatTop, kSeatRadius}));
    for (const Place& p : tableStools())
        solids.push_back(court::turnedBox(Solid::Kind::Fitting, p.at, p.yaw, {-kSeatRadius, 0, -kSeatRadius},
                                          {kSeatRadius, kSeatTop, kSeatRadius}));
    for (const HighTable& t : kHighTables) {
        const vec3 at(t.at.x, court::floorAt(t.at), t.at.y);
        solids.push_back(court::post(Solid::Kind::Fitting, at, 0.24f, 0.07f));
        solids.push_back(court::post(Solid::Kind::Fitting, at, 0.04f, kTableTop - 0.04f));
        solids.push_back(court::post(Solid::Kind::Fitting, at + vec3(0, kTableTop - 0.04f, 0), kTableRadius, 0.04f));
    }
    solids.push_back(court::box(Solid::Kind::Fitting, {kRailWest, kRailY - kRailRadius, bar::kCounterFace},
                                {kRailEast, kRailY + kRailRadius, kRailZ + kRailRadius}));
}

} // namespace squall
