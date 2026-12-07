#include "Furniture.h"

#include "Finish.h"

#include <quench/render/MeshBuilder.h>
#include <quench/render/Renderer.h>

#include <squall_cloth_shaders.h>

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace squall {
namespace {
using namespace quench::render;
using glm::mat4;
using glm::vec2;
using glm::vec3;
using glm::vec4;
constexpr float kPi = std::numbers::pi_v<float>;
constexpr vec3 kTeak{1.75f, 1.47f, 1.05f}, kBronze{0.23f, 0.175f, 0.11f}, kLinen{0.79f, 0.75f, 0.64f},
    kSeaGlass{0.28f, 0.42f, 0.405f};
constexpr vec3 kUp{0, 1, 0};

mat4 pose(vec3 origin, float yaw = 0.0f) { return glm::rotate(glm::translate(mat4(1.0f), origin), yaw, kUp); }

enum Finish { Timber, Hardware, Canvas, Sling, Stone, Count };

// Each canopy retains its own hub transform for the wind field and its own radial sewing pattern.
struct ParasolCover {
    MeshData mesh;
    mat4 placement;
    float radius;
    bool folded;

    void panel(MeshData cloth, vec3 yarn) {
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        for (auto& v : cloth.vertices) {
            v.color *= vec4(yarn, 1);
            mesh.vertices.push_back(v);
        }
        for (auto i : cloth.indices) mesh.indices.push_back(first + i);
    }
};

// The fixed furniture is merged by finish.
struct Furniture {
    std::vector<ParasolCover> covers;
    std::array<MeshData, Count> batches;
    MeshData tube = cylinderMesh(1.0f, 0.5f, 16), cap = diskMesh(1.0f, 16);
    mat4 placement{1.0f};

    void append(Finish finish, const MeshData& part, const mat4& local, vec3 tint) {
        auto& batch = batches[finish];
        auto first = static_cast<std::uint32_t>(batch.vertices.size());
        const mat4 model = placement * local;
        const glm::mat3 linear(model), normals = glm::transpose(glm::inverse(linear));
        for (auto v : part.vertices) {
            v.position = vec3(model * vec4(v.position, 1));
            v.normal = glm::normalize(normals * v.normal);
            v.tangent = vec4(glm::normalize(linear * vec3(v.tangent)), v.tangent.w);
            v.color *= vec4(tint, 1);
            batch.vertices.push_back(v);
        }
        for (auto index : part.indices) batch.indices.push_back(first + index);
    }

    mat4 frame(vec3 a, vec3 b) const {
        const vec3 axis = glm::normalize(b - a);
        const vec3 across = std::abs(axis.x) > 0.97f ? vec3(0, 0, 1) : vec3(1, 0, 0);
        const vec3 side = glm::normalize(glm::cross(across, axis));
        return {vec4(glm::cross(axis, side), 0), vec4(axis, 0), vec4(side, 0), vec4((a + b) * 0.5f, 1)};
    }

    void beam(vec3 a, vec3 b, float width, float depth, vec3 color) {
        // Milled timber with eased corners. Keep the grain parallel to the length at the scale of the scan.
        const float x = width * 0.5f, z = depth * 0.5f, bevel = 0.0035f, h = glm::length(b - a) * 0.5f;
        const std::array<vec2, 8> rim{{{x - bevel, z},
                                       {-x + bevel, z},
                                       {-x, z - bevel},
                                       {-x, -z + bevel},
                                       {-x + bevel, -z},
                                       {x - bevel, -z},
                                       {x, -z + bevel},
                                       {x, z - bevel}}};
        MeshData mesh;
        float perimeter = 0;
        for (std::size_t j = 0; j < rim.size(); ++j) {
            const auto p = rim[j], q = rim[(j + 1) % rim.size()], edge = q - p;
            const vec3 n = glm::normalize(vec3(edge.y, 0, -edge.x));
            const vec4 tangent(glm::normalize(vec3(edge.x, 0, edge.y)), -1);
            const float next = perimeter + glm::length(edge);
            const float offset = glm::dot(a, vec3(0.39f, 0.71f, 0.19f));
            const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
            mesh.vertices.push_back(
                {{p.x, -h, p.y}, n, {perimeter / 0.6f + offset, offset + h / 0.6f}, vec4(1), tangent});
            mesh.vertices.push_back(
                {{p.x, h, p.y}, n, {perimeter / 0.6f + offset, offset - h / 0.6f}, vec4(1), tangent});
            mesh.vertices.push_back({{q.x, h, q.y}, n, {next / 0.6f + offset, offset - h / 0.6f}, vec4(1), tangent});
            mesh.vertices.push_back({{q.x, -h, q.y}, n, {next / 0.6f + offset, offset + h / 0.6f}, vec4(1), tangent});
            mesh.indices.insert(mesh.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
            perimeter = next;
        }
        // Fan the ends of the stock separately to keep a crisp cut face.
        for (const float side : {-1.0f, 1.0f}) {
            const auto start = static_cast<std::uint32_t>(mesh.vertices.size());
            for (auto p : rim)
                mesh.vertices.push_back({{p.x, h * side, p.y}, {0, side, 0}, p / 0.6f, vec4(1), {1, 0, 0, side}});
            for (std::uint32_t j = 2; j < rim.size(); ++j) {
                if (side > 0)
                    mesh.indices.insert(mesh.indices.end(), {start, start + j, start + j - 1});
                else
                    mesh.indices.insert(mesh.indices.end(), {start, start + j - 1, start + j});
            }
        }
        append(Timber, mesh, frame(a, b), color);
    }

    void rod(Finish finish, vec3 a, vec3 b, float radius, vec3 color) {
        const mat4 model = glm::scale(frame(a, b), {radius, glm::length(b - a), radius});
        append(finish, tube, model, color);
        append(finish, cap, glm::translate(model, {0, 0.5f, 0}), color);
        append(finish, cap, glm::rotate(glm::translate(model, {0, -0.5f, 0}), kPi, {1, 0, 0}), color);
    }
};

// Generate a smooth sheet from its sewing pattern. Each panel owns its edge normals so the tension seams stay visible.
template <class Position>
MeshData sheet(int columns, int rows, Position position) {
    MeshData data;
    for (int j = 0; j <= rows; ++j) {
        for (int i = 0; i <= columns; ++i) {
            const float u = float(i) / float(columns), v = float(j) / float(rows);
            constexpr float e = 0.001f;
            const vec3 along = position(u + e, v) - position(u - e, v), down = position(u, v + e) - position(u, v - e);
            data.vertices.push_back({position(u, v),
                                     glm::normalize(glm::cross(down, along)),
                                     {u, v},
                                     vec4(1),
                                     vec4(glm::normalize(along), 1)});
            if (i > 0 && j > 0) {
                const auto d = static_cast<std::uint32_t>(data.vertices.size() - 1), c = d - 1, b = d - columns - 1,
                           a = b - 1;
                data.indices.insert(data.indices.end(), {a, c, b, b, c, d});
            }
        }
    }
    return data;
}

// The coloured bands follow the warp of the fabric through its folds. Geometry shares the same scan across seams.
template <class Position>
void ticking(Furniture& f, Position position, float length) {
    constexpr std::array<float, 6> boundaries{0, 0.105f, 0.155f, 0.47f, 0.50f, 1};
    constexpr std::array<bool, 5> dyed{true, false, true, false, false};
    for (int repeat = 0; repeat < 4; ++repeat) {
        for (std::size_t band = 0; band < dyed.size(); ++band) {
            const float a = (repeat + boundaries[band]) / 4.0f, b = (repeat + boundaries[band + 1]) / 4.0f;
            auto mesh = sheet(2, 14, [&](float u, float v) { return position(std::lerp(a, b, u), v); });
            for (auto& v : mesh.vertices) v.uv = {std::lerp(a, b, v.uv.x) * 4.4f, v.uv.y * length * 6.2f};
            f.append(Sling, mesh, mat4(1), dyed[band] ? vec3(0.09f, 0.205f, 0.191f) : kLinen);
        }
    }
}

// Round the foam and its sewn cover in metres. The broad face has a slight loft, compression at the
// quilting lines and gathers where the cover is pulled around the corners.
void upholsteredPad(Furniture& f, const mat4& pose, vec3 half, vec3 yarn) {
    constexpr float radius = 0.046f;
    const auto surface = [=](vec3 p) {
        const vec3 core = glm::clamp(p, -half + radius, half - radius);
        vec3 q = core + radius * glm::normalize(p - core);
        const float x = q.x / half.x, z = q.z / half.z;
        const float loft = std::max(0.0f, (1 - x * x) * (1 - z * z));
        const float upper = glm::smoothstep(0.0f, half.y, q.y);
        const float tuck = std::sin(2 * kPi * (z * 0.75f + 0.03f * std::sin(3.8f * x)));
        const float seam = std::exp(-50.0f * tuck * tuck);
        const float gather = 0.0045f * std::sin(50.0f * z + 10 * x * x) * std::pow(std::abs(x), 5.0f);
        q.y += upper * (loft * (0.034f - 0.014f * seam) + gather);
        return q;
    };
    auto face = [&](vec3 origin, vec3 u, vec3 v, int cols, int rows) {
        auto mesh = sheet(cols, rows, [&](float a, float b) {
            return surface(origin + (2.0f * a - 1.0f) * u + (2.0f * b - 1.0f) * v);
        });
        const vec2 repeats = 10.0f * vec2(glm::length(u), glm::length(v));
        for (auto& vertex : mesh.vertices) vertex.uv *= repeats;
        f.append(Sling, mesh, pose, yarn);
    };
    const vec3 x(half.x, 0, 0), y(0, half.y, 0), z(0, 0, half.z);
    face(y, x, z, 32, 46);
    face(-y, -x, z, 16, 24);
    face(z, -x, y, 32, 8);
    face(-z, x, y, 32, 8);
    face(x, z, y, 46, 8);
    face(-x, -z, y, 46, 8);
    // The piping bends around each of the four corners in the same plane as the stitched side panel.
    auto pipe = sheet(144, 8, [=](float u, float v) {
        const float a = 2 * kPi * u, b = 2 * kPi * v;
        const vec2 dir(std::cos(a), std::sin(a));
        const vec2 h = vec2(half.x, half.z) - radius;
        const vec2 edge = dir / std::max(std::abs(dir.x) / h.x, std::abs(dir.y) / h.y);
        const vec2 normal = glm::normalize(edge - glm::clamp(edge, -h + 0.04f, h - 0.04f));
        const vec2 p = edge + normal * (radius - 0.002f + 0.0045f * std::cos(b));
        return vec3(p.x, half.y - radius + 0.009f + 0.0045f * std::sin(b), p.y);
    });
    f.append(Canvas, pipe, pose, yarn * 0.82f);
}

// An unevenly rolled bath sheet. Its exposed ends show the wound layers and its outer turn folds onto the seat.
void bathSheet(Furniture& f, const mat4& placement) {
    constexpr float turns = 2.6f;
    const auto cloth = [](float across, float winding) {
        const float a = 2.0f * kPi * turns * winding;
        const float r = 0.018f + 0.073f * winding + 0.002f * std::sin(11.0f * across + 0.6f * a);
        return vec3((across - 0.5f) * (0.57f + 0.010f * std::cos(a)), 0.085f + r * std::cos(a),
                    r * std::sin(a) + 0.016f * std::sin(3.3f * across));
    };
    auto wrap = sheet(20, 112, cloth);
    for (auto& v : wrap.vertices) v.uv *= vec2(3.6f, 8.0f);
    f.append(Canvas, wrap, placement, {0.71f, 0.65f, 0.51f});
    for (const float u : {0.0f, 1.0f}) {
        auto layers = sheet(112, 4, [=](float a, float b) {
            const float phase = 2.0f * kPi * turns * a;
            return cloth(u, a) - (0.016f * b) * vec3(0, std::cos(phase), std::sin(phase));
        });
        for (auto& v : layers.vertices) v.color *= 0.71f + 0.29f * (1.0f - v.uv.y);
        f.append(Canvas, layers, placement, kLinen);
    }
}

// A single bent lamination widens into the hand rest. Its two ends turn down and seat in the chaise's side rail.
void chaiseArm(Furniture& f, float side) {
    constexpr float run = 0.94f, lift = 0.27f;
    auto rest = sheet(28, 16, [&](float t, float v) {
        const float s = 2.0f * t - 1.0f, arch = 1.0f - s * s * s * s;
        const float slope = -8.0f * s * s * s;
        const vec3 centre(side * (0.365f + 0.062f * arch), 0.346f + lift * arch, 0.57f - run * t);
        const vec3 tangent = glm::normalize(vec3(side * 0.062f * slope, lift * slope, -run));
        const vec3 up = glm::normalize(glm::cross(tangent, vec3(-1, 0, 0)));
        const vec3 across = glm::cross(tangent, up);
        const float angle = -2.0f * kPi * v;
        return centre + across * ((0.018f + 0.013f * arch) * std::cos(angle)) + up * (0.013f * std::sin(angle));
    });
    // +u of the timber scan runs round the section. The sheet builder's original tangent ran along the arm.
    for (auto& vertex : rest.vertices) {
        vertex.uv = {0.37f + vertex.uv.y * 0.23f, vertex.uv.x * 1.98f};
        vertex.tangent = vec4(glm::normalize(glm::cross(vec3(vertex.tangent), vertex.normal)), -1);
    }
    f.append(Timber, rest, mat4(1), kTeak * 1.06f);
    for (float z : {0.57f, 0.57f - run}) {
        f.rod(Hardware, {side * 0.386f, 0.346f, z}, {side * 0.394f, 0.346f, z}, 0.012f, kBronze);
    }
}

void chaise(Furniture& f, float rise, bool padded, bool towel) {
    const float backRun = std::sqrt(0.83f * 0.83f - rise * rise);
    for (const float x : {-0.365f, 0.365f}) {
        f.beam({x, 0.35f, -0.94f}, {x, 0.35f, 1.04f}, 0.049f, 0.084f, kTeak);
        f.beam({x, 0.068f, -0.83f}, {x, 0.36f, -0.7f}, 0.047f, 0.052f, kTeak * 0.86f);
        f.beam({x, 0.008f, 0.92f}, {x, 0.36f, 0.80f}, 0.047f, 0.052f, kTeak * 0.86f);
        const vec3 hub(x * 1.115f, 0.077f, -0.83f), axle(0.015f, 0, 0);
        f.rod(Timber, hub - axle, hub + axle, 0.077f, kTeak * 0.86f);
        f.rod(Hardware, hub - axle * 1.14f, hub + axle * 1.14f, 0.019f, kBronze);
        f.beam({x, 0.40f, -0.17f}, {x, 0.40f + rise, -0.17f - backRun}, 0.043f, 0.050f, kTeak);
        f.rod(Hardware, {x, 0.35f, -0.88f}, {x, 0.40f + rise * 0.62f, -0.17f - backRun * 0.62f}, 0.012f, kBronze);
        f.rod(Hardware, {x - 0.027f, 0.38f, -0.17f}, {x + 0.027f, 0.38f, -0.17f}, 0.023f, kBronze);
    }
    for (float z : {-0.84f, 0.93f}) f.beam({-0.37f, 0.34f, z}, {0.37f, 0.34f, z}, 0.045f, 0.055f, kTeak);
    const vec3 top(0, 0.39f + rise, -0.17f - backRun);
    f.beam(top - vec3(0.36f, 0, 0), top + vec3(0.36f, 0, 0), 0.043f, 0.045f, kTeak);
    // Seat edges stay tensioned around their timber rails. The centre sags between them.
    const auto seat = [](float u, float v) {
        const float x = 2 * u - 1;
        return vec3(x * 0.355f,
                    0.415f -
                        (1 - x * x) * (0.026f + 0.043f * std::sin(kPi * v) + 0.006f * std::sin(16.0f * v + 3.0f * x)),
                    -0.154f + v * 1.17f);
    };
    const auto back = [=](float u, float v) {
        const float x = 2 * u - 1,
                    sag = (0.053f + 0.007f * std::sin(15.0f * v + 3 * x)) * (1 - x * x) * std::sin(kPi * v);
        return vec3(x * 0.355f, 0.421f + (1 - v) * rise - sag, -0.172f - (1 - v) * backRun - sag * rise);
    };
    if (padded) {
        for (float side : {-1.0f, 1.0f}) chaiseArm(f, side);
        const vec3 yarn = towel ? vec3(0.50f, 0.53f, 0.43f) : vec3(0.73f, 0.67f, 0.54f);
        upholsteredPad(f, pose({0, 0.464f, 0.453f}), {0.393f, 0.061f, 0.586f}, yarn);
        const vec3 hinge(0, 0.439f, -0.165f);
        const auto tilt = glm::rotate(pose(hinge), std::atan2(rise, backRun), vec3(1, 0, 0));
        upholsteredPad(f, glm::translate(tilt, {0, 0.053f, -0.415f}), {0.393f, 0.061f, 0.413f}, yarn);
        if (towel) bathSheet(f, pose({0.048f, 0.553f, 0.685f}, -0.14f));
        return;
    }
    ticking(f, seat, 1.17f);
    ticking(f, back, 0.83f);
    for (float u : {0.0f, 1.0f}) {
        f.rod(Canvas, seat(u, 0), seat(u, 1), 0.009f, kLinen);
        f.rod(Canvas, back(u, 0), back(u, 1), 0.009f, kLinen);
    }
    if (towel) {
        const vec3 center = back(0.5f, 0.17f) + vec3(0, 0.018f, 0.045f);
        f.rod(Canvas, center - vec3(0.245f, 0, 0), center + vec3(0.245f, 0, 0), 0.070f, kLinen * 0.85f);
    }
}

void table(Furniture& f, bool tray) {
    f.rod(Stone, {0, 0.415f, 0}, {0, 0.449f, 0}, 0.274f, {0.49f, 0.465f, 0.396f});
    f.rod(Hardware, {0, 0.385f, 0}, {0, 0.414f, 0}, 0.226f, kBronze);
    for (int i = 0; i < 3; ++i) {
        const float a = 2 * kPi * i / 3;
        const vec3 r{std::cos(a), 0, std::sin(a)};
        f.beam(r * 0.23f + kUp * 0.005f, r * 0.145f + kUp * 0.40f, 0.033f, 0.036f, kTeak);
    }
    if (tray) {
        // A small stack of saucers, inverted espresso cups left to dry.
        for (const float x : {-0.095f, 0.084f}) {
            const vec3 p{x, 0.45f, x * 0.3f};
            f.rod(Stone, p, p + kUp * 0.009f, 0.058f, kLinen);
            f.rod(Stone, p + kUp * 0.01f, p + kUp * 0.064f, 0.032f, kLinen * 0.96f);
        }
    }
}

void parasol(Furniture& f, float radius, bool banded, bool folded) {
    constexpr float crown = 2.72f;
    constexpr int wedges = 9;
    f.rod(Stone, {0, 0, 0}, {0, 0.074f, 0}, 0.23f, vec3(0.37f, 0.37f, 0.33f));
    f.rod(Hardware, {0, 0.07f, 0}, {0, 0.25f, 0}, 0.053f, kBronze);
    f.rod(Timber, {0, 0.18f, 0}, {0, crown, 0}, 0.029f, kTeak);
    f.rod(Hardware, {0, crown - 0.024f, 0}, {0, crown + 0.045f, 0}, 0.040f, kBronze);
    auto& cover = f.covers.emplace_back(ParasolCover{{}, f.placement, radius, folded});
    if (folded) {
        const auto drape = [](float u, float v) {
            const float a = 2 * kPi * u, pleat = std::cos(9 * a + 0.8f * v);
            const float radius = (0.03f + 0.16f * std::sin(1.6f * v) + 0.05f * v * pleat) *
                                 (1 - 0.66f * std::exp(-65 * (v - 0.47f) * (v - 0.47f)));
            return vec3(radius * std::cos(a), crown - 1.62f * v + 0.035f * pleat * v, radius * std::sin(a));
        };
        cover.panel(sheet(72, 32, drape), kLinen * 0.85f);
        f.rod(Canvas, {0, 1.916f, 0}, {0, 1.963f, 0}, 0.064f, kSeaGlass);
        return;
    }
    for (int sector = 0; sector < wedges; ++sector) {
        const auto surface = [=](float u, float r) {
            const float a = -2 * kPi * sector / wedges, b = a - 2 * kPi / wedges;
            const vec2 edge = glm::mix(vec2(std::cos(a), std::sin(a)), vec2(std::cos(b), std::sin(b)), u);
            const float bay = std::sin(kPi * u), sag = (0.013f + 0.045f * r) * bay * r;
            const float seam = std::sin(kPi * u);
            const float folds = 0.016f * r * r * seam * std::sin(9.0f * u + 3.0f * r + sector);
            const float leeward = 0.075f * r * r * std::cos(std::lerp(a, b, u) + 0.45f) * (0.35f + 0.65f * seam);
            return vec3(edge.x * radius * r, crown - r * (0.20f + 0.24f * r) - sag + folds + leeward,
                        edge.y * radius * r);
        };
        const auto panel = [&](float inner, float outer, vec3 color) {
            auto mesh = sheet(12, 5, [&](float u, float v) { return surface(u, glm::mix(inner, outer, v)); });
            for (auto& v : mesh.vertices) v.uv = vec2(v.position.x, v.position.z) * 5.0f;
            cover.panel(std::move(mesh), color * (0.97f + 0.009f * (sector % 5)));
        };
        panel(0.006f, 0.69f, kLinen);
        panel(0.69f, 0.73f, banded ? kSeaGlass : kLinen);
        panel(0.73f, 0.795f, kLinen);
        panel(0.795f, 0.91f, banded ? kSeaGlass : kLinen);
        panel(0.91f, 1.0f, kLinen);
        auto valance = sheet(
            12, 4, [&](float u, float v) { return surface(u, 1) - kUp * v * (0.031f + 0.034f * std::sin(kPi * u)); });
        for (auto& vertex : valance.vertices) {
            const float u = vertex.uv.x, drop = surface(u, 1).y - vertex.position.y;
            // The valance is a separate strip sewn to the same edge samples as the roof. Its distance
            // below that seam drives the loose hem, and its weave is measured in the same metres.
            vertex.color.a = 2 + drop;
            vertex.uv = {5.f * glm::distance(surface(0, 1), surface(u, 1)), 5.f * drop};
        }
        cover.panel(std::move(valance), banded ? kSeaGlass * 0.92f : kLinen * 0.85f);
        for (int section = 0; section < 4; ++section) {
            const vec3 under(0, 0.018f, 0);
            f.rod(Hardware, surface(0, section / 4.0f) - under, surface(0, (section + 1) / 4.0f) - under, 0.009f,
                  kBronze);
        }
        f.rod(Hardware, {0, crown - 0.51f, 0}, surface(0, 0.48f) - kUp * 0.022f, 0.009f, kBronze);
    }
    f.rod(Hardware, {0, crown - 0.56f, 0}, {0, crown - 0.47f, 0}, 0.044f, kBronze);
}

struct Group {
    vec3 center;
    float yaw, radius;
    bool stripes, folded;
};

// Upholstery on a low oval platform. The rolled seam catches a thin highlight on the wet fabric, while the
// cushion flattens toward its edge. The gaps between the hardwood slats stay open to the light.
void daybed(Furniture& f, vec3 centre, float angle) {
    f.placement = pose(centre, angle);
    constexpr float rx = 1.08f, rz = 0.84f;
    for (int j = -8; j <= 8; ++j) {
        const float z = j * 0.095f;
        const float x = rx * std::sqrt(1.0f - z * z / (rz * rz));
        f.beam({-x, 0.16f, z}, {x, 0.16f, z}, 0.090f, 0.085f, kTeak);
    }
    for (float x : {-0.62f, 0.62f})
        for (float z : {-0.42f, 0.42f}) f.rod(Hardware, {x, 0.012f, z}, {x, 0.135f, z}, 0.050f, kBronze);
    const auto edge = [](float u, float v) {
        const float a = 2.0f * kPi * u;
        const float rounding = 0.035f * std::sin(kPi * v);
        return vec3((rx + rounding) * std::cos(a), 0.215f + 0.17f * v, (rz + rounding) * std::sin(a));
    };
    auto skirt = sheet(90, 8, edge);
    for (auto& v : skirt.vertices) v.uv *= vec2(22.0f, 0.72f);
    f.append(Canvas, skirt, mat4(1), kSeaGlass * 0.54f);
    for (float y : {0.0f, 1.0f}) {
        auto seam = sheet(90, 6, [&](float u, float v) {
            const float a = 2 * kPi * u, b = 2 * kPi * v;
            return edge(u, y) + 0.007f * vec3(std::cos(a) * std::cos(b), std::sin(b), std::sin(a) * std::cos(b));
        });
        f.append(Canvas, seam, mat4(1), kLinen * 0.60f);
    }
    // The seam closes the top at full radius; a tiny central disk avoids a degenerate pole in the parametric grid.
    auto cushion = sheet(90, 16, [](float u, float v) {
        const float a = -2 * kPi * u, r = std::lerp(0.009f, 1.0f, v);
        const float gathered = 0.005f * std::sin(27 * a + 3 * r) * r * r * r * r;
        return vec3(rx * r * std::cos(a), 0.385f + 0.069f * (1 - r * r) + gathered * r * (1 - r), rz * r * std::sin(a));
    });
    for (auto& v : cushion.vertices) v.uv = vec2(v.position.x, v.position.z) * 3.8f;
    f.append(Canvas, cushion, mat4(1), kLinen);
    f.rod(Canvas, {0, 0.45f, 0}, {0, 0.454f, 0}, 0.011f, kLinen);
}

} // namespace

quench::Result<void> addFurniture(Scene& scene, Renderer& renderer, const FinishTextures& timber) {
    Furniture f;
    constexpr Group groups[] = {
        {{9.5f, 0, 7.2f}, -1.52f, 1.50f, false, true},      {{9.2f, 0, 1.75f}, -1.64f, 1.66f, true, false},
        {{10.35f, 0, -5.7f}, -1.35f, 1.60f, false, false},  {{4.25f, 0, -12.4f}, -0.16f, 1.53f, true, true},
        {{-3.55f, 0, -12.55f}, 0.23f, 1.72f, false, false}, {{-10.6f, 0, 4.5f}, 1.31f, 1.65f, true, false}};
    int index = 0;
    for (const auto& group : groups) {
        const mat4 origin = pose(group.center, group.yaw);
        for (const int side : {-1, 1}) {
            f.placement = origin * pose({side * 0.80f, 0, side * 0.055f}, (index % 2 ? 0.13f : 0.065f) * side);
            chaise(f, 0.52f + 0.073f * ((index + side + 1) % 3), index == 5 || (index + side + 1) % 3 == 0, side == 1);
        }
        f.placement = origin * pose({0.02f, 0, 0.38f});
        table(f, index % 2 == 1);
        f.placement = origin * pose({0, 0, -0.66f}, 0.17f * index);
        parasol(f, group.radius, group.stripes, group.folded);
        ++index;
    }
    daybed(f, {-6.75f, 0, 12.2f}, -0.34f);
    daybed(f, {1.30f, 0, 13.3f}, 0.60f);
    auto textile = loadFinish(scene, "linen");
    if (!textile) return quench::Error{textile.error()};
    std::array<MaterialDesc, Count> materials{
        {{.roughness = 0.85f, .textures = timber, .name = "Oiled teak", .wetness = 0.6f},
         {.roughness = 0.33f, .metallic = 0.78f, .name = "Bronze fittings", .wetness = 0.45f},
         {.roughness = 0.91f, .doubleSided = true, .textures = *textile, .name = "Parasol sailcloth", .wetness = 0.42f},
         {.roughness = 0.76f, .doubleSided = true, .textures = *textile, .name = "Deckchair ticking", .wetness = 0.6f},
         {.roughness = 0.47f, .name = "Ceramic and cast stone", .wetness = 0.65f}}};
    auto cloth = renderer.addSurface({.vertexShader = quench::shaders::squall_cloth.find("surface_vs"),
                                      .fragmentShader = quench::shaders::squall_cloth.find("surface_fs"),
                                      .basicFragmentShader = quench::shaders::squall_cloth.find("surface_basic_fs"),
                                      .shadowVertexShader = quench::shaders::squall_cloth.find("surface_shadow_vs"),
                                      .gbufferShader = quench::shaders::squall_cloth.find("surface_gbuffer_fs"),
                                      .name = "Rain-soaked linen"});
    if (!cloth) return quench::Error{cloth.error()};
    materials[Canvas].surface = materials[Sling].surface = *cloth;
    std::array<MaterialId, Count> finishIds;
    for (std::size_t i = 0; i < f.batches.size(); ++i) {
        auto mesh = scene.addMesh(f.batches[i].desc(materials[i].name));
        if (!mesh) return quench::Error{mesh.error()};
        finishIds[i] = scene.addMaterial(materials[i]);
        scene.addInstance({.mesh = *mesh, .material = finishIds[i]});
    }
    // Woven sailcloth transmits a little light. Its moving shadow map follows the fabric and its rain
    // mask stays solid. The opaque-only AO rays must not hit the undeformed sail above or below it.
    auto sailcloth = materials[Canvas];
    sailcloth.shadows = ShadowMode::Translucent;
    sailcloth.baseColor.a = 0.94f;
    const auto sailMaterial = scene.addMaterial(sailcloth);
    for (const auto& cover : f.covers) {
        const auto mesh = scene.addMesh(cover.mesh.desc("Parasol cover"));
        if (!mesh) return quench::Error{mesh.error()};
        scene.addInstance({.mesh = *mesh,
                           .material = sailMaterial,
                           .transform = cover.placement,
                           .custom = {cover.radius, cover.folded ? 1.f : 0.f, 0.f, 0.f}});
    }
    return {};
}
} // namespace squall
