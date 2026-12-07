#include "RainShelter.h"
#include "shaders/ShelterVolume.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace squall {
namespace {
using glm::vec2;
using glm::vec3;
using quench::render::MeshData;

constexpr float kCellsPerMetre = 25.0f; // Resolves the pavilion's 7 cm louvres before averaging their coverage.
constexpr float kClearance = 0.015f;
constexpr int kVolumeStride = 4; // One volume sample every four fine cells horizontally (16 cm).
constexpr int kSlices = SQUALL_SHELTER_COLUMNS * SQUALL_SHELTER_ROWS;
using Pixel = std::array<std::uint8_t, 4>;

struct Triangle {
    vec3 a, b, c;
};

vec2 horizontal(vec3 point) { return {point.x, point.z}; }

bool collectTriangles(std::vector<Triangle>& triangles, const RainShelterMesh& range) {
    if (!range.mesh || range.firstIndex > range.mesh->indices.size() ||
        range.indexCount > range.mesh->indices.size() - range.firstIndex || range.indexCount % 3 != 0)
        return false;
    const auto& mesh = *range.mesh;
    const auto end = range.firstIndex + range.indexCount;
    for (std::size_t i = range.firstIndex; i < end; i += 3) {
        const auto a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
        if (std::max({a, b, c}) >= mesh.vertices.size()) return false;
        triangles.push_back({mesh.vertices[a].position, mesh.vertices[b].position, mesh.vertices[c].position});
    }
    return true;
}

struct Grid {
    vec2 origin;
    int width;
    int height;

    std::size_t count() const { return std::size_t(width) * height; }
};

// Store the highest intersection on each parallel rain ray. With this shear, a point and every drop
// passing through it share a cell, regardless of their height. Both windings cast rain shelter.
void rasterize(const Triangle& triangle, const Grid& grid, vec2 fall, std::vector<float>& height) {
    auto project = [&](vec3 p) { return (horizontal(p) + fall * p.y - grid.origin) * kCellsPerMetre; };
    const vec2 a = project(triangle.a), b = project(triangle.b), c = project(triangle.c);
    const vec2 ab = b - a, ac = c - a;
    const float area = ab.x * ac.y - ab.y * ac.x;
    if (std::abs(area) < 1e-6f) return;

    const int x0 = std::max(0, int(std::ceil(std::min({a.x, b.x, c.x}) - 0.5f)));
    const int x1 = std::min(grid.width - 1, int(std::floor(std::max({a.x, b.x, c.x}) - 0.5f)));
    const int y0 = std::max(0, int(std::ceil(std::min({a.y, b.y, c.y}) - 0.5f)));
    const int y1 = std::min(grid.height - 1, int(std::floor(std::max({a.y, b.y, c.y}) - 0.5f)));
    const vec2 du = vec2(ac.y, -ac.x) / area, dv = vec2(-ab.y, ab.x) / area;
    for (int y = y0; y <= y1; ++y) {
        const vec2 start = vec2(x0 + 0.5f, y + 0.5f) - a;
        float u = glm::dot(start, du), v = glm::dot(start, dv);
        for (int x = x0; x <= x1; ++x, u += du.x, v += dv.x) {
            if (u < -1e-5f || v < -1e-5f || u + v > 1.00001f) continue;
            const float h = triangle.a.y + u * (triangle.b.y - triangle.a.y) + v * (triangle.c.y - triangle.a.y);
            float& cell = height[y * grid.width + x];
            cell = std::max(cell, h);
        }
    }
}

// Splash and seepage smear a rain edge over roughly half a metre. A separable Gaussian also integrates
// the alternating gaps of a bank of louvres without softening depth across unrelated surfaces.
void spreadMoisture(const Grid& grid, std::vector<float>& exposure) {
    constexpr int radius = 12;
    constexpr float sigma = 0.22f * kCellsPerMetre;
    std::array<float, 2 * radius + 1> weight{};
    float total = 0;
    for (int i = -radius; i <= radius; ++i) {
        weight[i + radius] = std::exp(-float(i * i) / (2 * sigma * sigma));
        total += weight[i + radius];
    }
    for (float& w : weight) w /= total;
    std::vector<float> scan(grid.count());
    for (int y = 0; y < grid.height; ++y) {
        for (int x = 0; x < grid.width; ++x) {
            for (int i = -radius; i <= radius; ++i)
                scan[y * grid.width + x] +=
                    weight[i + radius] * exposure[y * grid.width + std::clamp(x + i, 0, grid.width - 1)];
        }
    }
    for (int y = 0; y < grid.height; ++y) {
        for (int x = 0; x < grid.width; ++x) {
            float sum = 0;
            for (int i = -radius; i <= radius; ++i)
                sum += weight[i + radius] * scan[std::clamp(y + i, 0, grid.height - 1) * grid.width + x];
            exposure[y * grid.width + x] = sum;
        }
    }
}

// The same sheared rain map answers all the receivers at one elevation with a single horizontal shift.
void accumulateVolume(const Grid& volume, vec2 firstRay, vec2 fall, const Grid& rays, std::span<const float> height,
                      float weight, std::vector<float>& exposure) {
    for (int slice = 0; slice < kSlices; ++slice) {
        const float y = slice * SQUALL_SHELTER_STEP;
        const vec2 ray = firstRay + fall * (y * kCellsPerMetre);
        const int x0 = int(ray.x), z0 = int(ray.y);
        for (int z = 0; z < volume.height; ++z) {
            const auto* roof = height.data() + (z0 + z * kVolumeStride) * rays.width + x0;
            auto* row = exposure.data() + slice * volume.count() + z * volume.width;
            for (int x = 0; x < volume.width; ++x) {
                if (roof[x * kVolumeStride] <= y + kClearance) row[x] += weight;
            }
        }
    }
}

// Average the visibility classifications, including those just above and below a lintel. The one-voxel
// standard deviation represents the local spread of rain and keeps small profiles from printing on the wall.
void smoothVolumeAxis(std::vector<float>& values, std::vector<float>& scratch, int length, int stride) {
    constexpr std::array weights{1.f / 16, 4.f / 16, 6.f / 16, 4.f / 16, 1.f / 16};
    std::fill(scratch.begin(), scratch.end(), 0.0f);
    for (std::size_t block = 0; block < values.size(); block += length * stride) {
        for (int i = 0; i < length; ++i) {
            auto* out = scratch.data() + block + i * stride;
            for (int tap = -2; tap <= 2; ++tap) {
                const auto* in = values.data() + block + std::clamp(i + tap, 0, length - 1) * stride;
                for (int j = 0; j < stride; ++j) out[j] += weights[tap + 2] * in[j];
            }
        }
    }
    std::swap(values, scratch);
}

Pixel linearPixel(float coverage) {
    const auto value = static_cast<std::uint8_t>(std::lround(std::clamp(coverage, 0.0f, 1.0f) * 255));
    return {value, value, value, 255};
}

quench::Result<quench::render::TextureId> uploadVolume(quench::render::Scene& scene, const Grid& volume,
                                                       std::vector<float>& exposure, float samples) {
    std::vector<float> scratch(exposure.size());
    smoothVolumeAxis(exposure, scratch, volume.width, 1);
    smoothVolumeAxis(exposure, scratch, volume.height, volume.width);
    smoothVolumeAxis(exposure, scratch, kSlices, int(volume.count()));
    const int width = volume.width * SQUALL_SHELTER_COLUMNS, height = volume.height * SQUALL_SHELTER_ROWS;
    std::vector<Pixel> pixels(exposure.size());
    for (int slice = 0; slice < kSlices; ++slice) {
        const int tileX = (slice % SQUALL_SHELTER_COLUMNS) * volume.width;
        const int tileY = (slice / SQUALL_SHELTER_COLUMNS) * volume.height;
        for (int z = 0; z < volume.height; ++z) {
            const auto* row = exposure.data() + slice * volume.count() + z * volume.width;
            auto* out = pixels.data() + (tileY + z) * width + tileX;
            for (int x = 0; x < volume.width; ++x) out[x] = linearPixel(row[x] / samples);
        }
    }
    return scene.addTexture({std::uint32_t(width), std::uint32_t(height), std::as_bytes(std::span(pixels)), false,
                             false, "Pavilion rain exposure by elevation"});
}
} // namespace

quench::Result<RainShelter> bakeRainShelter(quench::render::Scene& scene, const MeshData& floor,
                                            std::span<const RainShelterMesh> occluders, vec2 meanFallDisplacement) {
    std::vector<Triangle> tops, shelters;
    if (!collectTriangles(tops, {&floor, 0, floor.indices.size()})) return quench::Error{"Invalid pavilion floor mesh"};
    std::erase_if(tops, [](const Triangle& t) { return glm::cross(t.b - t.a, t.c - t.a).y <= 0; });
    if (tops.empty()) return quench::Error{"Pavilion rain shelter requires upward-facing floor triangles"};
    for (const RainShelterMesh& range : occluders)
        if (!collectTriangles(shelters, range)) return quench::Error{"Invalid pavilion rain shelter triangle range"};

    vec2 lo = horizontal(tops.front().a), hi = lo;
    float maxHeight = 0.0f;
    for (const Triangle& t : tops) {
        for (vec3 p : {t.a, t.b, t.c}) {
            lo = glm::min(lo, horizontal(p));
            hi = glm::max(hi, horizontal(p));
            maxHeight = std::max(maxHeight, std::abs(p.y));
        }
    }
    // Include a metre of the adjoining flat apron so filtering remains continuous at the bottom tread.
    lo = glm::floor((lo - 1.0f) * kCellsPerMetre) / kCellsPerMetre;
    const vec2 cells = glm::ceil((hi + 1.0f - lo) * kCellsPerMetre);
    const Grid floorGrid{lo, int(cells.x), int(cells.y)};
    std::vector<float> receiver(floorGrid.count(), 0.0f);
    for (const Triangle& t : tops) rasterize(t, floorGrid, vec2(0.0f), receiver);

    // Include overhangs and projecting trim. Align the coarse volume with the fine grid and leave a
    // metre of air around the masonry so filtering near an outer face stays inside its atlas tile.
    vec2 volumeLo = lo, volumeHi = lo + cells / kCellsPerMetre;
    for (const Triangle& t : shelters) {
        for (vec3 p : {t.a, t.b, t.c}) {
            volumeLo = glm::min(volumeLo, horizontal(p) - 1.f);
            volumeHi = glm::max(volumeHi, horizontal(p) + 1.f);
        }
    }
    const float volumeCellsPerMetre = kCellsPerMetre / kVolumeStride;
    const vec2 volumeStart = glm::floor((volumeLo - lo) * volumeCellsPerMetre) * float(kVolumeStride);
    const vec2 volumeEnd = glm::ceil((volumeHi - lo) * volumeCellsPerMetre) * float(kVolumeStride);
    const vec2 volumeSize = (volumeEnd - volumeStart) / float(kVolumeStride);
    const Grid volume{lo + volumeStart / kCellsPerMetre, int(volumeSize.x), int(volumeSize.y)};
    std::vector<float> volumeExposure(volume.count() * kSlices, 0.0f);

    // Vary the slant and bearing that brought rain to the stone. Short lulls admit steep drops,
    // while the stronger and more frequent trade winds push them under the exposed eave.
    constexpr std::array speed{0.10f, 0.42f, 0.72f, 1.0f, 1.24f};
    constexpr std::array frequency{1.0f, 2.0f, 3.0f, 4.0f, 3.0f};
    constexpr std::array bearings{-0.64f, -0.32f, 0.0f, 0.32f, 0.64f};
    const vec2 across(-meanFallDisplacement.y, meanFallDisplacement.x);
    const float highest = std::max(maxHeight, (kSlices - 1) * SQUALL_SHELTER_STEP);
    std::vector<float> height, exposure(floorGrid.count(), 0.0f);
    float samples = 0;
    for (std::size_t i = 0; i < speed.size(); ++i) {
        for (std::size_t j = 0; j < bearings.size(); ++j) {
            const float bearing = bearings[j];
            const vec2 fall = (meanFallDisplacement * std::cos(bearing) + across * std::sin(bearing)) * speed[i];
            // Subpixel phases integrate the thin slats even if several historical drops fell vertically.
            const vec2 phase = (vec2((j + 2 * i) % 5, (2 * j + 3 * i) % 5) + 0.5f) / 5.0f - 0.5f;
            const vec2 shift = fall * (highest * kCellsPerMetre);
            const vec2 first = volumeStart + glm::floor(glm::min(shift, vec2(0))) - 1.f;
            const vec2 last = volumeEnd + glm::ceil(glm::max(shift, vec2(0))) + 1.f;
            const Grid rainGrid{lo + (first + phase) / kCellsPerMetre, int(last.x - first.x), int(last.y - first.y)};
            height.assign(rainGrid.count(), -std::numeric_limits<float>::infinity());
            for (const Triangle& t : shelters) rasterize(t, rainGrid, fall, height);
            const vec2 offset = -first - phase;
            accumulateVolume(volume, offset + volumeStart + float(kVolumeStride) * 0.5f, fall, rainGrid, height,
                             frequency[i], volumeExposure);
            for (int y = 0; y < floorGrid.height; ++y) {
                for (int x = 0; x < floorGrid.width; ++x) {
                    const int cell = y * floorGrid.width + x;
                    const float surface = receiver[cell];
                    const vec2 ray = vec2(x + 0.5f, y + 0.5f) + offset + fall * (surface * kCellsPerMetre);
                    if (height[int(ray.y) * rainGrid.width + int(ray.x)] <= surface + kClearance)
                        exposure[cell] += frequency[i];
                }
            }
            samples += frequency[i];
        }
    }
    spreadMoisture(floorGrid, exposure);
    std::vector<Pixel> pixels(floorGrid.count());
    for (std::size_t i = 0; i < pixels.size(); ++i) pixels[i] = linearPixel(exposure[i] / samples);
    auto id = scene.addTexture({std::uint32_t(floorGrid.width), std::uint32_t(floorGrid.height),
                                std::as_bytes(std::span(pixels)), false, true, "Pavilion accumulated rain exposure"});
    if (!id) return quench::Error{id.error()};
    auto volumeId = uploadVolume(scene, volume, volumeExposure, samples);
    if (!volumeId) {
        scene.removeTexture(*id);
        return quench::Error{volumeId.error()};
    }
    const vec2 uvScale = kCellsPerMetre / cells;
    const vec2 volumeScale = volumeCellsPerMetre / volumeSize;
    return RainShelter{*id, glm::vec4(uvScale, -lo * uvScale), *volumeId,
                       glm::vec4(volumeScale, -volume.origin * volumeScale)};
}

} // namespace squall
