#include <quench/render/Renderer.h>

#include "Clouds.h"
#include "ClusterDepth.h"
#include "Effects.h"
#include "EyeAdaptation.h"
#include "Particles.h"
#include "PathTracer.h"
#include "Rain.h"
#include "RayTracing.h"
#include "SceneImpl.h"
#include "ScreenSpace.h"
#include "SkyAir.h"
#include "SkyCube.h"
#include "SunGlare.h"
#include "Surf.h"
#include "WallDepth.h"
#include "Water.h"
#include "shaders/PostUniforms.h"

#include <quench/core/Log.h>
#include <quench/core/Profile.h>
#include <quench/render/Cascades.h>
#include <quench/render/Projection.h>

#include <render_cluster_lod_shaders.h>
#include <render_clusters_shaders.h>
#ifndef __EMSCRIPTEN__
#include <render_driven_shaders.h>
#endif
#include <render_frame_shaders.h>
#include <render_raylight_shaders.h>
#include <render_raytrace_shaders.h>
#include <render_skin_shaders.h>
#include <render_standard_shaders.h>
#include <render_visibility_shaders.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <span>
#include <tuple>
#include <vector>

namespace quench::render {
namespace detail {
namespace {

using gpu::TextureFormat;
using gpu::TextureUsage;

// A sparse list in the binary, a single nearest lookup on the GPU. Repeat a star in
// the half-texel margin of adjacent cells so a subpixel core can cross a cell edge.
Result<gpu::Texture> makeStars(gpu::Device& device) {
    struct Star {
        std::uint16_t x, y;
        std::uint8_t light, color;
    };
    static constexpr Star catalog[] = {
#include "stars/Catalog.inc"
    };
    constexpr int size = 384;
    std::vector<std::array<std::uint8_t, 4>> pixels(size * size);
    for (const auto& star : catalog) {
        for (int y = (star.y - 64) / 128; y <= (star.y + 64) / 128 && y < size; ++y) {
            for (int x = (star.x - 64) / 128; x <= (star.x + 64) / 128 && x < size; ++x) {
                const int u = star.x - x * 128 + 64, v = star.y - y * 128 + 64;
                if (u > 255 || v > 255) continue;
                auto& cell = pixels[std::size_t(y * size + x)];
                // Preserve both cores when a bright neighbour's margin reaches a faint star.
                const auto core = [](int a) { return a >= 64 && a < 192; };
                if (core(cell[0]) && core(cell[1]) && !(core(u) && core(v))) continue;
                cell = {std::uint8_t(u), std::uint8_t(v), star.light, star.color};
            }
        }
    }
    // The projected sky is a circle. Its four unused corners each fit a 48x48
    // quadrant of the Moon. Store each bilinear footprint in one point sample.
    constexpr int width = 96;
    static constexpr std::uint8_t lunar[] = {
#include "stars/LunarAlbedo.inc"
    };
    static_assert(sizeof(lunar) == width * width);
    static_assert(2 * (size / 2 - width / 2 - 1) * (size / 2 - width / 2 - 1) > size * size / 4);
    for (int y = 0; y < width - 1; ++y) {
        for (int x = 0; x < width - 1; ++x) {
            const int u = x < width / 2 ? x : x + size - width;
            const int v = y < width / 2 ? y : y + size - width;
            const auto* row = lunar + y * width + x;
            pixels[std::size_t(v * size + u)] = {row[0], row[1], row[width], row[width + 1]};
        }
    }
    auto texture = device.createTexture(
        {.format = TextureFormat::Rgba8Unorm, .width = size, .height = size, .name = "render stars"});
    if (!texture) return Error{texture.error()};
    auto upload = device.upload(gpu::TextureRegion{.texture = *texture}, std::as_bytes(std::span(pixels)));
    if (!upload) return Error{upload.error()};
    return texture;
}

constexpr ShaderStage kVertex = ShaderStage::Vertex;
constexpr ShaderStage kFragment = ShaderStage::Fragment;
constexpr int kBloomLevels = 5;
constexpr float kTaaCurrentWeight = 0.1f;
constexpr int kTaaEdgeSamples = 32;         // four cycles of the eight jitter positions
constexpr float kShadowNormalOffset = 1.6f; // in shadow texels of the cascade
constexpr std::uint32_t kSolid = 18;        // 3 blend modes x 2 culling modes x 3 lighting variants
constexpr std::uint32_t kVariants = kSolid + 6;
// The transmittance maps of translucent casters have 1 / kTransmittanceScale of the shadow map size per side: their
// shadows are soft, and a full-size Rgba16Float array would take twice the depth array's memory.
constexpr std::uint32_t kTransmittanceScale = 2;
constexpr float kTransmittanceBias = 2.0f; // in transmittance texels: receivers nearer behind a caster stay lit
// Local light shadow maps: a spot light has one up to this cone angle (its outer cone's cosine above it), six maps
// (a cube) beyond; a point light's six maps reach this many texels past the cube's faces, so that the filter's taps
// at a face's edge stay inside its map; the normal offset in texels of the map at the receiver's distance; the near
// plane at least the light's source radius, and at least this part of its range.
constexpr int kMaxLocalShadowMaps = kMaxRayLocalShadows * 6;
constexpr float kSpotMapMinCos = 0.5f;
constexpr float kLocalShadowEdge = 3.0f;
constexpr float kLocalShadowNormalOffset = 1.5f;
constexpr float kLocalShadowNear = 0.01f;
// Ray-traced shadows: how far rays toward the sun look (m), the ray origin's offset along the normal per meter of
// view distance (the depth's precision and the normal reconstructed from it), and the denoise pass.
constexpr float kRayShadowLength = 1000.0f;
constexpr float kRayNormalOffset = 0.002f;
// Soft sun shadows (a cone) are noisy in their penumbrae only; ambient occlusion is noisy everywhere.
constexpr int kRayDenoiseShadowRadius = 1;    // pixels: a 3 x 3 box (0 for hard shadows)
constexpr int kRayDenoiseOcclusionRadius = 2; // pixels: a 5 x 5 box
constexpr float kRayDenoiseTolerance = 0.02f; // relative view depth: neighbours further apart are other surfaces
// Reflection, indirect and probe rays: how far they look (m), and the probes' sampling bias per meter of spacing.
constexpr float kRayLightLength = 1000.0f;
constexpr float kProbeBias = 0.3f;
// GTAO (screenspace.hlsl): steps to either side of a slice, XeGTAO's radius multiplier, the longest screen radius
// (relative to the render height: without a depth MIP chain, far samples only miss the cache) and the blur's depth
// tolerance (relative view depth).
constexpr float kGtaoSteps = 4.0f;
constexpr float kGtaoRadiusMultiplier = 1.457f;
constexpr float kGtaoMaxRadius = 0.2f;
constexpr float kGtaoBlurTolerance = 0.02f;
constexpr float kGtaoHistory = 16.0f; // frames the term is accumulated over
// Screen-space reflections (screenspace.hlsl): march steps, the first step (relative to the view depth), the growth
// of each next step (48 steps reach about 4.8 view depths), the surfaces' thickness and the resolve's depth tolerance
// (relative to the view depth).
constexpr float kSsrSteps = 48.0f;
constexpr float kSsrFirstStep = 0.005f;
constexpr float kSsrGrowth = 1.1f;
constexpr float kSsrThickness = 0.03f;
constexpr float kSsrResolveTolerance = 0.02f;

#include "LtcTable.inc"
constexpr std::uint32_t kLtcSize = 64;
static_assert(std::size(kLtcMatrix) == std::size_t(kLtcSize) * kLtcSize * 4);

struct FramePipeline : gpu::GraphicsPipeline {
    // Keep only the recipe until a compact mesh actually uses this pipeline.
    // Shaders belong to the surface, and both vertex layouts have static storage.
    struct Pending {
        gpu::GraphicsPipelineDesc desc;
        std::string name;
        std::vector<gpu::ColorTargetDesc> targets;
    };
    mutable std::unique_ptr<Pending> pending;
    mutable gpu::GraphicsPipeline compact;
    // The same without writing depth, for a pass that starts from the depth of all it draws. A GPU tests the depth
    // before it shades a fragment that can be discarded only where that fragment writes none.
    mutable std::unique_ptr<Pending> keptPending;
    mutable gpu::GraphicsPipeline kept;
    static const gpu::GraphicsPipeline* made(std::unique_ptr<Pending>& from, gpu::GraphicsPipeline& variant,
                                             gpu::Device& device, std::uint32_t& count) {
        if (from) {
            auto recipe = std::move(from);
            auto created = device.createPipeline(recipe->desc);
            if (!created) {
                log::error("render", "pipeline '{}': {}", recipe->name, created.error());
                return nullptr;
            }
            variant = std::move(*created);
            ++count;
        }
        return variant ? &variant : nullptr;
    }
    const gpu::GraphicsPipeline* forMesh(const MeshEntry& mesh, gpu::Device& device, std::uint32_t& count) const {
        return mesh.compact ? made(pending, compact, device, count) : this;
    }
    const gpu::GraphicsPipeline* forKeptDepth(gpu::Device& device, std::uint32_t& count) const {
        const auto* variant = made(keptPending, kept, device, count);
        return variant ? variant : this;
    }
};
constexpr gpu::VertexBufferLayout kCompactLayout{.slot = 0, .stride = sizeof(CompactVertex)};
constexpr gpu::VertexAttribute kCompactAttributes[] = {
    {0, 0, gpu::VertexFormat::Float3, offsetof(CompactVertex, position)},
    {1, 0, gpu::VertexFormat::Short4Norm, offsetof(CompactVertex, normal)},
    {2, 0, gpu::VertexFormat::Float2, offsetof(CompactVertex, uv)},
    {3, 0, gpu::VertexFormat::Half4, offsetof(CompactVertex, color)},
    {4, 0, gpu::VertexFormat::Short4Norm, offsetof(CompactVertex, tangent)},
};
constexpr gpu::VertexBufferLayout kVertexLayout{.slot = 0, .stride = sizeof(Vertex)};
constexpr gpu::VertexAttribute kVertexAttributes[] = {
    {.location = 0, .slot = 0, .format = gpu::VertexFormat::Float3, .offset = offsetof(Vertex, position)},
    {.location = 1, .slot = 0, .format = gpu::VertexFormat::Float3, .offset = offsetof(Vertex, normal)},
    {.location = 2, .slot = 0, .format = gpu::VertexFormat::Float2, .offset = offsetof(Vertex, uv)},
    {.location = 3, .slot = 0, .format = gpu::VertexFormat::Float4, .offset = offsetof(Vertex, color)},
    {.location = 4, .slot = 0, .format = gpu::VertexFormat::Float4, .offset = offsetof(Vertex, tangent)},
};
// Shadow and motion vector shaders read only the position: a layout without the other attributes keeps the Vulkan
// validation layer from reporting attributes the shader does not consume.
constexpr gpu::VertexAttribute kPositionAttribute[] = {
    {.location = 0, .slot = 0, .format = gpu::VertexFormat::Float3, .offset = offsetof(Vertex, position)},
};
// Motion vectors of skinned instances: this frame's and the previous frame's skinned positions.
constexpr gpu::VertexBufferLayout kSkinVelocityLayouts[] = {{.slot = 0, .stride = sizeof(Vertex)},
                                                            {.slot = 1, .stride = sizeof(Vertex)}};
constexpr gpu::VertexAttribute kSkinVelocityAttributes[] = {
    {.location = 0, .slot = 0, .format = gpu::VertexFormat::Float3, .offset = offsetof(Vertex, position)},
    {.location = 1, .slot = 1, .format = gpu::VertexFormat::Float3, .offset = offsetof(Vertex, position)},
};
constexpr std::uint32_t kSkinGroup = 64;     // [numthreads] of skin_cs
constexpr std::uint32_t kNotSkinned = ~0u;   // RendererImpl::skinnedOffsets
constexpr std::size_t kSkinTimingFences = 4; // skinning passes whose GPU time is still to be read

// The fragment shader of a surface variant: surface_fs, surface_basic_fs (no area lights, no anisotropy) or
// surface_local_shadows_fs (surface_fs with the local lights' shadow maps).
enum class Shading : std::uint32_t { Full, Basic, LocalShadows };

std::uint32_t variantOf(BlendMode blend, bool doubleSided, Shading shading) {
    return std::uint32_t(blend) * 2 + (doubleSided ? 1 : 0) + std::uint32_t(shading) * 6;
}

ShadowMode shadowModeOf(const MaterialDesc& m) {
    if (m.shadows != ShadowMode::Auto) return m.shadows;
    switch (m.blend) {
    case BlendMode::Opaque: return ShadowMode::Solid;
    case BlendMode::AlphaBlend: return ShadowMode::Translucent;
    case BlendMode::Additive: return ShadowMode::None;
    }
    return ShadowMode::Solid;
}

enum class DepthPass { Cascade, Occluder, Local, Count };

const char* depthPassName(DepthPass pass) {
    if (pass == DepthPass::Occluder) return "rain occluder";
    return pass == DepthPass::Local ? "local shadow" : "shadow";
}

// Casters in the cascades' depth: standard depth with a slope bias; with depth clamp, casters in front of the
// cascade are flattened onto its near plane instead of clipped. The rain's occluders take no bias: the splashes stand
// on the depth they leave, which a slope bias would sink by decimetres under slanted rain (surfaces look the map up
// off themselves, so they need none against their own depth).
// A local lamp has a real near plane. Clamping a bezel inside the source radius to that plane hides
// everything the lamp should light. Clip it even on devices which can clamp the sun's casters.
gpu::RasterizerState shadowRasterizer(const gpu::Caps& caps, DepthPass pass) {
    if (pass == DepthPass::Occluder) return {.depthClip = !caps.depthClamp};
    return {.depthBias = true,
            .depthBiasConstant = 1.0f,
            .depthBiasSlope = 1.75f,
            .depthBiasClamp = caps.depthBiasClamp ? 0.01f : 0.0f,
            .depthClip = pass == DepthPass::Local || !caps.depthClamp};
}

struct SurfaceEntry {
    gpu::ComputePipeline deform;
    const ShaderBlob* vertex = nullptr;
    const ShaderBlob* fragment = nullptr;
    const ShaderBlob* basicFragment = nullptr;       // null: fragment draws the basic variants too
    const ShaderBlob* localShadowFragment = nullptr; // null: fragment draws frames with local shadow maps (unshadowed)
    const ShaderBlob* shadowVertex = nullptr;
    const ShaderBlob* shadowFragment = nullptr;        // null: the standard surface's
    const ShaderBlob* transmittanceFragment = nullptr; // null: the standard surface's
    const ShaderBlob* gbufferFragment = nullptr;       // null: the standard surface's
    std::uint32_t rayHit = 0;                          // SurfaceDesc::rayHit (0: the standard surface in hits)
    std::string name;
    std::array<FramePipeline, kVariants> pipelines;
    std::array<bool, kVariants> failed{};
    // Each depth pass may need a different rasterizer. A shadow vertex has both single and double sided draws.
    std::array<FramePipeline, 2 * std::size_t(DepthPass::Count)> shadowPipelines;
    std::array<bool, 2 * std::size_t(DepthPass::Count)> shadowFailed{};
    std::array<FramePipeline, std::size_t(DepthPass::Count)> maskPipelines;
    std::array<bool, std::size_t(DepthPass::Count)> maskFailed{};
    std::array<FramePipeline, 2> transmittancePipelines; // single / double sided
    std::array<bool, 2> transmittanceFailed{};
    // The ray tracing prepass (camera depth): [doubleSided]; with shadowVertex, and of cut-out materials.
    std::array<FramePipeline, 2> depthPipelines, depthMaskPipelines;
    std::array<bool, 2> depthFailed{}, depthMaskFailed{};
    // The prepass with the G-buffer (traced reflections and indirect light): [doubleSided].
    std::array<FramePipeline, 2> gbufferPipelines;
    std::array<bool, 2> gbufferFailed{};
};

struct PassEntry {
    PassStage stage = PassStage::Opaque;
    std::string name;
    PassFn fn;
};

// What a pass over the opaque batches draws of them. With a second look (revealDriven) every native list holds what
// is left of its batches, cut-outs whole. What is near the camera comes last where the sea keeps an image without it
// (RenderSettings::waterNearReach).
enum class OpaquePart { Solids, Plants, Revealed, Near };

// Plants and cut-outs of this many triangles get a pass of their own after the solids. A tile-based GPU shades a
// pass once all of its geometry is binned, so the plants' vertex work overlaps the solids' shading. Below it the
// extra load and store of the image costs as much as the overlap gains.
constexpr std::uint64_t kPlantPassTriangles = 1'000'000;

// A run of instances drawn with one call: same pipeline, material and mesh. A skinned instance is a batch of its own
// that draws its range of the skinned vertex buffer.
struct Batch {
    const FramePipeline* pipeline = nullptr;
    const MeshEntry* mesh = nullptr;
    const MaterialEntry* material = nullptr; // null: the pipeline reads no material (plain shadow casters)
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    gpu::BufferBinding vertices{};        // skinned: this frame's vertices; empty: the mesh's
    gpu::BufferBinding previous{};        // skinned motion vectors: the previous frame's vertices
    const FramePipeline* depth = nullptr; // the ray tracing prepass; null: not drawn there
    bool depthMaterial = false;           // the prepass pipeline reads the material (cut-outs)
    bool sharedVertices = false;
    bool fixedShadow = false;
    std::uint32_t indirect = 0; // 1 + byte offset into clusterDraws
    std::size_t lodFirst = 0, lodCount = 0;
    bool adaptive = false, lodGpu = false;
    bool plant = false; // drawn after the solids in a pass of its own (see kPlantPassTriangles)
    bool near = false;  // drawn after the sea's second image (RenderSettings::waterNearReach)
    MeshId meshId{};
    float lodScale = 0;
};

// The pose of one deformed instance (skinned, with blend shapes, or both) in the skinning pass.
struct SkinJob {
    const MeshEntry* mesh = nullptr;
    std::uint32_t firstRow = 0; // of its joints (three rows each) in the palette buffer
    std::uint32_t offset = 0;   // first vertex in the skinned vertex buffer
    // The palette and weights have not changed since the instance was skinned last frame at this offset: copied
    // from there.
    std::uint32_t reuseFrom = kNotSkinned;
    bool dualQuaternion = false;   // the palette's rows are dual quaternions (dualQuaternionRows)
    std::uint32_t weightRow = 0;   // its blend shapes' weights in the palette buffer: (target, weight) per row
    std::uint32_t weightCount = 0; // targets with a weight other than 0
};

// A palette matrix as three rows for Skinning::DualQuaternion: its rotation as a quaternion, the dual part (half the
// translation times the rotation) and its uniform scale in x. The scale is taken out first, so a joint with a uniform
// scale keeps it; a non-uniform scale or a shear is lost (the rotation is the nearest one quat_cast finds).
std::array<glm::vec4, 3> dualQuaternionRows(const glm::mat4& m) {
    const glm::mat3 linear(m);
    const float det = std::abs(glm::determinant(linear));
    const float scale = std::abs(det - 1.0f) < 1e-4f ? 1.0f : std::cbrt(det);
    const glm::quat q = scale > 1e-12f
                            ? glm::normalize(glm::quat_cast(scale == 1.0f ? linear : linear * (1.0f / scale)))
                            : glm::quat(1, 0, 0, 0);
    const glm::vec3 t(m[3]), v(q.x, q.y, q.z);
    return {glm::vec4(v, q.w), glm::vec4(0.5f * (q.w * t + glm::cross(t, v)), -0.5f * glm::dot(t, v)),
            glm::vec4(scale, 0.0f, 0.0f, 0.0f)};
}

struct Item {
    std::uint64_t key = 0; // sort key (opaque, shadows) or distance (transparent)
    float distance = 0.0f;
    std::uint32_t slot = 0; // instance slot
    const FramePipeline* pipeline = nullptr;
    bool material = true;                 // the pipeline reads the material
    const FramePipeline* depth = nullptr; // the ray tracing prepass; null: not drawn there
    bool depthMaterial = false;
    MeshId proxy{};
    bool near = false; // Batch::near
};

// Objects whose radius is a smaller share of their distance are not worth a place in the top level of rays that only
// look for reflections and bounced light (a grass tussock 200 m away, a tree at 700 m).
constexpr float kSmallestMirrored = 0.012f;
// How far the ambient occlusion reaches at most beside the screen's probes (m).
constexpr float kGatherOcclusion = 0.5f;

struct Plane {
    glm::vec3 n;
    float d;
};

std::array<Plane, 5> frustumPlanes(const glm::mat4& m) {
    // Gribb-Hartmann from the rows of the view-projection; no far plane (the projection is infinite).
    const glm::vec4 r0(m[0][0], m[1][0], m[2][0], m[3][0]), r1(m[0][1], m[1][1], m[2][1], m[3][1]),
        r2(m[0][2], m[1][2], m[2][2], m[3][2]), r3(m[0][3], m[1][3], m[2][3], m[3][3]);
    const glm::vec4 p[5] = {r3 + r0, r3 - r0, r3 + r1, r3 - r1, r3 - r2};
    std::array<Plane, 5> out{};
    for (int i = 0; i < 5; ++i) {
        const float len = glm::length(glm::vec3(p[i]));
        out[std::size_t(i)] = {glm::vec3(p[i]) / len, p[i].w / len};
    }
    return out;
}

bool sphereVisible(const std::array<Plane, 5>& planes, const glm::vec3& c, float r) {
    for (const Plane& p : planes)
        if (glm::dot(p.n, c) + p.d < -r) return false;
    return true;
}

// A point in a sun shadow lies down-sun from its caster. Clip that ray against the camera slice,
// expanding each plane by the caster's radius. An offscreen caster can still shadow a visible receiver.
// Nothing under the height `floor` shows a shadow, so the ray ends there.
bool reachesSlice(const std::array<Plane, 5>& planes, glm::vec3 eye, glm::vec3 forward, glm::vec3 towardSun,
                  glm::vec3 center, float radius, float start, float end, float floor) {
    float first = 0.f, last = 1e30f;
    if (towardSun.y > 0.f) {
        last = (center.y + radius - floor) / towardSun.y;
        if (last < 0.f) return false;
    }
    const auto clip = [&](float distance, float slope) {
        const float gap = distance + radius;
        if (slope > 0.f)
            last = std::min(last, gap / slope);
        else if (slope < 0.f)
            first = std::max(first, gap / slope);
        else if (gap < 0.f)
            return false;
        return first <= last;
    };
    const float depth = glm::dot(center - eye, forward);
    const float slope = glm::dot(forward, towardSun);
    if (!clip(depth - start, slope) || !clip(end - depth, -slope)) return false;
    for (std::size_t i = 0; i < 4; ++i) {
        const Plane& p = planes[i];
        if (!clip(glm::dot(p.n, center) + p.d, glm::dot(p.n, towardSun))) return false;
    }
    return true;
}

// Four planes through the eye and the wall edges, plus the back of the wall.
// If a corner crosses the near plane, the clipped wall cannot guarantee cover.
struct WallVolume {
    std::array<Plane, 5> faces;
    float score;

    bool hides(glm::vec3 p, float radius) const {
        for (const Plane& plane : faces)
            if (!(glm::dot(plane.n, p) + plane.d > radius + 0.002f)) return false;
        return true;
    }
};

struct Occlusion {
    std::array<WallVolume, 16> volumes;
    std::size_t count = 0;

    void add(const Occluder& wall, glm::vec3 eye, const std::array<Plane, 5>& planes) {
        const auto [p, u, v] = wall;
        if (!sphereVisible(planes, p, glm::length(u) + glm::length(v))) return;
        const auto& nearPlane = planes.back();
        if (glm::dot(nearPlane.n, p) + nearPlane.d <=
            std::abs(glm::dot(nearPlane.n, u)) + std::abs(glm::dot(nearPlane.n, v)) + 0.002f)
            return;
        const auto toWall = p - eye;
        const auto normal = glm::cross(u, v);
        const float area = glm::length(normal);
        const float facing = glm::dot(normal, toWall);
        if (!(std::abs(facing) > area * 0.002f)) return;
        const float distance = glm::length(toWall);
        const float score = std::abs(facing) / (distance * distance * distance);
        if (count == volumes.size() && score <= volumes[count - 1].score) return;
        WallVolume volume;
        volume.score = score;
        const glm::vec3 axis = normal * (facing > 0 ? 1.f : -1.f) / area;
        volume.faces[0] = {axis, -glm::dot(axis, p)};
        const glm::vec3 corner[] = {toWall - u - v, toWall + u - v, toWall + u + v, toWall - u + v};
        for (int i = 0; i < 4; ++i) {
            glm::vec3 n = glm::normalize(glm::cross(corner[i], corner[(i + 1) % 4]));
            if (glm::dot(n, toWall) < 0) n = -n;
            volume.faces[i + 1] = {n, -glm::dot(n, eye)};
        }
        count = std::min(count + 1, volumes.size());
        std::size_t k = count - 1;
        while (k && volumes[k - 1].score < score) {
            volumes[k] = volumes[k - 1];
            --k;
        }
        volumes[k] = volume;
    }
    bool hidden(glm::vec3 center, float radius) const {
        for (std::size_t i = 0; i < count; ++i)
            if (volumes[i].hides(center, radius)) return true;
        return false;
    }
};

// Bound a transformed box even under shear.
float boxRadius(const glm::mat4& model, glm::vec3 half) {
    return glm::length(glm::abs(glm::vec3(model[0])) * half.x + glm::abs(glm::vec3(model[1])) * half.y +
                       glm::abs(glm::vec3(model[2])) * half.z);
}

// The part of the image that what was added to it can cover, in normalized device coordinates.
struct ScreenArea {
    glm::vec2 low{1.0f}, high{-1.0f};

    bool whole() const { return low.x <= -1.0f && low.y <= -1.0f && high.x >= 1.0f && high.y >= 1.0f; }
    void fill() {
        low = glm::vec2(-1.0f);
        high = glm::vec2(1.0f);
    }
    // A mesh's box in the world. What reaches behind the camera can be anywhere.
    void add(const glm::mat4& viewProj, const glm::mat4& model, const glm::vec3& center, const glm::vec3& half) {
        if (whole()) return;
        const glm::vec4 c = viewProj * glm::vec4(center, 1.0f);
        const glm::vec4 x = viewProj * glm::vec4(glm::vec3(model[0]) * half.x, 0.0f);
        const glm::vec4 y = viewProj * glm::vec4(glm::vec3(model[1]) * half.y, 0.0f);
        const glm::vec4 z = viewProj * glm::vec4(glm::vec3(model[2]) * half.z, 0.0f);
        for (int i = 0; i < 8; ++i) {
            const glm::vec4 p = c + ((i & 1) ? x : -x) + ((i & 2) ? y : -y) + ((i & 4) ? z : -z);
            if (p.w < 0.05f) return fill();
            const glm::vec2 at = glm::vec2(p) / p.w;
            low = glm::min(low, at);
            high = glm::max(high, at);
        }
    }
    // In pixels, with a border for the filters' taps and the jitter of the frame.
    gpu::Rect pixels(std::uint32_t width, std::uint32_t height) const {
        constexpr float kBorder = 4.0f;
        const glm::vec2 size{float(width), float(height)};
        const glm::vec2 a =
            glm::clamp(glm::floor((glm::vec2(low.x, -high.y) * 0.5f + 0.5f) * size) - kBorder, glm::vec2(0.0f), size);
        const glm::vec2 b =
            glm::clamp(glm::ceil((glm::vec2(high.x, -low.y) * 0.5f + 0.5f) * size) + kBorder, glm::vec2(0.0f), size);
        return {std::int32_t(a.x), std::int32_t(a.y), std::max(std::int32_t(b.x - a.x), 1),
                std::max(std::int32_t(b.y - a.y), 1)};
    }
};

struct StaticCaster {
    MeshId mesh;
    glm::mat4 transform;
    bool operator==(const StaticCaster&) const = default;
};
struct ShadowCache {
    gpu::Texture depth;
    std::uint64_t scene = 0;
    glm::mat4 projection{0};
    std::vector<StaticCaster> previous, current;
    bool ready = false, failed = false;
};

float maxScale(const glm::mat4& m) {
    return std::sqrt(std::max({glm::dot(glm::vec3(m[0]), glm::vec3(m[0])), glm::dot(glm::vec3(m[1]), glm::vec3(m[1])),
                               glm::dot(glm::vec3(m[2]), glm::vec3(m[2]))}));
}

bool isSrgb(TextureFormat format) { return gpu::formatInfo(format).srgb; }

// A different rotation every frame (the probe rays): an axis and an angle from a hash of the frame.
glm::mat4 frameRotation(std::uint64_t frame) {
    const auto hash = [](std::uint32_t v) {
        v = v * 747796405u + 2891336453u;
        v = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u;
        return float((v >> 22u) ^ v) / 4294967296.0f;
    };
    const auto f = std::uint32_t(frame);
    const float z = hash(f * 3u) * 2.0f - 1.0f, a = hash(f * 3u + 1u) * 6.2831853f,
                angle = hash(f * 3u + 2u) * 6.2831853f;
    const float r = std::sqrt(std::max(1.0f - z * z, 0.0f));
    const glm::vec3 axis(r * std::cos(a), z, r * std::sin(a));
    const float c = std::cos(angle), s = std::sin(angle), t = 1.0f - c;
    glm::mat4 m(1.0f);
    m[0] = glm::vec4(t * axis.x * axis.x + c, t * axis.x * axis.y + s * axis.z, t * axis.x * axis.z - s * axis.y, 0.0f);
    m[1] = glm::vec4(t * axis.x * axis.y - s * axis.z, t * axis.y * axis.y + c, t * axis.y * axis.z + s * axis.x, 0.0f);
    m[2] = glm::vec4(t * axis.x * axis.z + s * axis.y, t * axis.y * axis.z - s * axis.x, t * axis.z * axis.z + c, 0.0f);
    return m;
}

// FNV-1a over plain values: what the path tracer's mean depends on.
struct StateHash {
    std::uint64_t value = 1469598103934665603ull;
    template <class T>
    void add(const T& v) {
        const auto* bytes = reinterpret_cast<const unsigned char*>(&v);
        for (std::size_t i = 0; i < sizeof(T); ++i) value = (value ^ bytes[i]) * 1099511628211ull;
    }
};

} // namespace

struct RendererImpl {
    gpu::Device* device = nullptr;
    RenderSettings settings;
    ActiveEffects effects;
    bool effectsChosen = false;
    std::vector<std::string> fallbacks; // Renderer::fallbacks
    RenderSettings fallbacksSettings;   // the settings `fallbacks` was made for
    DeviceSupport support;
    RenderStats stats;

    TextureFormat hdrFormat = TextureFormat::Invalid;
    TextureFormat depthFormat = TextureFormat::Invalid;
    TextureFormat shadowFormat = TextureFormat::Invalid;
    TextureFormat velocityFormat = TextureFormat::Rg16Float;
    TextureFormat transmittanceFormat = TextureFormat::Rgba16Float;
    TextureFormat ldrFormat = TextureFormat::Rgba8Unorm;                       // FXAA input; Rgba16Float for HDR output
    static constexpr TextureFormat kDepthCopyFormat = TextureFormat::R32Float; // depthBehind
    bool hdrOutputLogged = false;

    SurfaceEntry standard;
    SlotMap<SurfaceId, SurfaceEntry> surfaces;
    SlotMap<PassId, PassEntry> passes;
    std::vector<PassId> passOrder;
    std::uint32_t pipelineCount = 0;

    FramePipeline shadowPipeline, localCasterPipeline, rainOccluderPipeline, skyPipeline, velocityPipeline,
        velocityFrontPipeline, velocityObjPipeline, velocitySkinPipeline, velocityCutoutPipeline,
        velocitySkinCutoutPipeline, taaPipeline, steadyPipeline, bloomDownPipeline, bloomUpPipeline, depthCopyPipeline;
    std::array<FramePipeline, 2> depthPipelines; // the ray tracing prepass of plain surfaces: [doubleSided]
    std::array<bool, 2> depthFailed{};
    gpu::ComputePipeline skinPipeline;      // empty: skinned instances are drawn in their bind pose (logged at init)
    gpu::ComputePipeline skinMorphPipeline; // blend shapes, then skinning
    std::map<TextureFormat, FramePipeline> tonemapPipelines, farPipelines, fxaaPipelines;

    gpu::Sampler shadowSampler, linearClamp, pointClamp;
    gpu::Sampler materialSampler; // of shadow maps and rays, which choose their level by other footprints
    gpu::Sampler surfaceSampler;  // of the camera's passes: RenderSettings::textureFilter, bias included
    gpu::SamplerDesc surfaceFilter{};
    float surfaceBias = 0.0f; // of the mip level, also where samplers have none (the waves)
    gpu::Texture white, dummyShadow, dummyTransmittance, areaTable, noSkyCube;
    gpu::Texture stars;
    bool starsTried = false;

    // Targets
    std::uint32_t renderWidth = 0, renderHeight = 0, outputWidth = 0, outputHeight = 0;
    ActiveEffects targetEffects;
    std::uint32_t targetShadowSize = 0;
    TextureFormat targetLdrFormat = TextureFormat::Invalid;
    gpu::Texture hdr, depth, velocity, ldr, shadowMap;
    gpu::Texture depthBehind; // the depth behind the transparent surfaces (MaterialDesc::softness), made when wanted
    bool depthCopied = false; // it holds this frame's
    std::array<ShadowCache, kMaxCascades> shadowCache;
    gpu::Texture transmittanceMap; // made when a frame first has translucent casters
    gpu::Texture upscaled;         // Upscaling::Spatial and Temporal: the output-size image
    gpu::Upscaler upscaler;
    bool upscalerReset = true;
    std::array<gpu::Texture, 2> history;
    // RenderSettings::flickerFilter: the calmed image, and what the neighbourhoods did in the frames before.
    gpu::Texture steadyImage;
    std::array<gpu::Texture, 2> steadyMean, steadyTrend;
    std::array<gpu::Texture, kBloomLevels> bloom;
    int bloomLevels = 0;
    bool targetsFailed = false;
    bool transmittanceFailed = false;

    // Per-frame buffers
    gpu::Buffer instanceBuffer, velocityBuffer;
    gpu::TransferBuffer transfer;
    std::uint32_t instanceCapacity = 0, velocityCapacity = 0;
    std::vector<shader::InstanceData> instanceData;
    gpu::Buffer lodIndices, lodArguments, lodGeometry, lodJobs;
    gpu::TransferBuffer lodTransfer;
    ClusterDepth lodDepth;
    WallDepth wallDepth; // of the scene's occluders, in this frame's view
    std::vector<Batch> lodBatches;
    struct LodJob {
        glm::mat4 model;
        glm::uvec4 source, output;
        bool late() const { return source.x >> 31; } // drawn after the depth is kept, from the last list only
    };
    static_assert(sizeof(LodJob) == 96);
    std::vector<LodJob> lodWork;
    std::vector<glm::uvec4> lodSpans;
    gpu::ComputePipeline lodPipeline;
    gpu::ComputePipeline drivenSelect, drivenMeasure, drivenScan, drivenPack, drivenDepth, drivenReduce;
    gpu::Buffer drivenRanges, drivenZ;
    gpu::Texture visibilityIds;
    FramePipeline ownerPipeline[2];
    gpu::ComputePipeline ownerReset, ownerMark, ownerFilter;
    bool prepareOwners();
    bool resolveOwners(gpu::CommandBuffer& commands);
    void copyDepth(gpu::CommandBuffer& commands); // sets depthCopied
    std::uint64_t ownerBytes() const {
        return visibilityIds ? std::uint64_t(visibilityIds.desc().width) * visibilityIds.desc().height * 4 : 0;
    }
    bool drivenFailed = false, drivenReady = false;
    std::uint32_t drivenBase = 0;
    struct LodCamera {
        glm::vec4 eyeNear, forwardTolerance;
        glm::uvec4 visibility;
        glm::mat4 vp;
        glm::vec4 rowLength;
        glm::vec4 faces[85];
        glm::uvec4 dirty[4];
        glm::uvec4 cache;
    } drivenCamera{}, packedCamera{};
    // Immutable prefix of lodIndices. Only the tail is scratch. A scene-local
    // slot may be recycled, hence the generation check on every lookup.
    struct Resident {
        std::uint32_t generation = 0, tree = 0, indices = 0, length = 0;
        std::uint64_t lastUse = ~0ull;
    };
    std::vector<Resident> residents;
    std::uint64_t residentScene = 0;
    std::vector<LodJob> packedJobs;
    std::uint32_t packedBudget = 0;
    gpu::Buffer refinedArgs, refinedRanges, revealedArgs;
    bool refined = false, revealed = false;
    const gpu::Buffer& listArgs() const { return revealed ? revealedArgs : refined ? refinedArgs : lodArguments; }
    void resetArena() {
        residents.clear();
        packedJobs.clear();
        drivenBase = 0;
        refinedArgs = {};
        refinedRanges = {};
        revealedArgs = {};
    }
    struct PageFeedback {
        gpu::Buffer roots, requests;
        gpu::TransferBuffer upload;
        // A sparse set of visible bits can still be consumed after a branch swap.
        // Keep handles (including generations), never pointers into a mutable scene.
        struct Layout {
            struct Placement {
                InstanceId owner;
                std::uint32_t group;
            };
            std::vector<Placement> placements;
            std::uint32_t groups = 0;
        };
        std::shared_ptr<Layout> mapping;
        struct Slot {
            std::shared_ptr<const Layout> mapping;
            gpu::TransferBuffer data;
            gpu::Fence fence;
            std::uint64_t serial = 0, version = 0;
        };
        std::array<Slot, 3> slots;
        std::uint64_t scene = 0, layout = 0, uploaded = 0, consumed = 0;
        std::uint64_t bytes() const {
            return roots ? 2ull * roots.desc().size + (1 + slots.size()) * requests.desc().size : 0;
        }
    } pages;
    gpu::ComputePipeline pageClear, pageSelect;
    bool pagesFailed = false, pageDepthReady = false;
    bool preparePages(SceneImpl&, std::uint64_t);
    bool dispatchPages(SceneImpl&, gpu::CommandBuffer&, const glm::mat4&, float, bool);
    void releaseWorkspace() {
        pages = {};
        drivenZ = {};
        releaseDrawWorkspace();
    }
    void releaseDrawWorkspace() {
        resetArena();
        drivenRanges = {};
        lodIndices = {};
        lodArguments = {};
        lodGeometry = {};
        lodJobs = {};
        lodTransfer = {};
        probe = {};
        visibilityIds = {};
    }
    static std::uint32_t capacity(const auto& buffer) { return buffer ? buffer.desc().size : 0u; }
    std::uint64_t workspace() const {
        return std::uint64_t(capacity(lodIndices)) + capacity(lodJobs) + capacity(lodArguments) +
               capacity(lodGeometry) + capacity(lodTransfer) + capacity(drivenZ) + capacity(drivenRanges) +
               capacity(refinedArgs) + capacity(refinedRanges) + capacity(revealedArgs) + capacity(probe.data) +
               ownerBytes() + pages.bytes();
    }
    struct DepthProbe {
        gpu::TransferBuffer data;
        gpu::Fence fence;
        std::uint32_t count = 0;
        std::uint64_t scene = 0, next = 0, hold = 0; // frames: the next sample, the end of a decision on the way
        glm::vec3 eye{}, forward{};
        glm::mat4 projection{};
        bool bypass = false, again = false;
        std::vector<std::uint32_t> late; // listed twice, drawn once
        float savings = -1.f;
    } probe;
    bool skipDepth(bool, bool, std::uint64_t, glm::vec3, glm::vec3, const glm::mat4&);
    void sampleDepth(gpu::CommandBuffer&, std::uint32_t);
    // Baseline: the cut in the view volume. Refined: what of it a depth pyramid leaves. Revealed: what the refined
    // cut left out by an older depth and this frame's shows.
    enum class DrivenCut : std::uint32_t { Baseline, Refined, Revealed };
    bool encodeDriven(gpu::CommandBuffer&, DrivenCut, bool prepareList = true);
    bool revealDriven(gpu::CommandBuffer&, const glm::mat4& vp);
    bool buildDrivenDepth(gpu::CommandBuffer&, const gpu::Texture&);
    // Snapshot in scene-slot order. Removed objects have no current transform, so keep
    // their previous world bounds as well as the identity of the geometry they drew.
    struct DepthCaster {
        std::uint32_t slot;
        MeshId mesh;
        MaterialId material;
        glm::mat4 model;
        glm::vec4 sphere;
        SurfaceId surface;
        bool twoSided;
    };
    std::vector<DepthCaster> depthCasters, nextCasters;
    glm::mat4 historyVP{}, historyProjection{};
    std::uint64_t historyScene = 0;
    bool historyReady = false;
    bool lookAgain = false; // old depth only predicts this frame's list: complete it from the depth it draws
    glm::uvec4 dirtyRows[4]{};
    void invalidateDepth(const glm::vec4& sphere);
    bool lodFailed = false;
    void selectClusterLod(gpu::CommandBuffer&, SceneImpl&, const std::array<Plane, 5>&, const Occlusion&, glm::vec3,
                          glm::vec3, float, float, const glm::mat4&);
    gpu::Buffer clusterDraws;
    gpu::ComputePipeline clusterPipeline;
    bool clusterFailed = false;
    void cullClusters(gpu::CommandBuffer& commands, const glm::mat4& camera, const Cascades& shadow);
    gpu::Buffer surfaceVertices;
    std::vector<std::uint32_t> surfaceOffsets;
    std::vector<unsigned char> surfaceUses;
    void deformSurfaces(const SceneImpl& scene, gpu::CommandBuffer& commands, const shader::FrameUniforms& frame);
    std::vector<shader::VelocityInstance> velocityData;
    std::vector<glm::mat4> normalMatrices;
    std::vector<std::uint8_t> drawable;
    std::vector<Item> pathMarks;
    std::vector<Batch> pathMarkBatches;
    std::vector<Item> opaque, laid, transparent, moved; // laid: blended, on a surface (MaterialDesc::onSurface)
    std::array<std::vector<Item>, kMaxCascades> shadowItems, transmittanceItems;
    struct LodRange {
        std::uint32_t first, count;
        bool operator==(const LodRange&) const = default;
    };
    std::vector<LodRange> lodRanges;
    std::vector<Batch> opaqueBatches, laidBatches, transparentBatches, velocityBatches, velocityCutoutBatches;
    std::array<std::vector<Batch>, kMaxCascades> shadowBatches, transmittanceBatches;
    // Local light shadow maps (RenderSettings::localShadowMapSize, without ray tracing): one layer each.
    struct LocalShadowMap {
        glm::mat4 viewProj;
        std::array<Plane, 5> planes; // the sides and the far plane (the light's range)
    };
    std::vector<LocalShadowMap> localMaps;
    std::array<std::vector<Item>, kMaxLocalShadowMaps> localShadowItems;
    std::array<std::vector<Batch>, kMaxLocalShadowMaps> localShadowBatches;
    gpu::Texture localShadowMap;
    std::uint32_t localShadowFailedSize = 0; // the size whose maps could not be made

    // Skinning: every frame writes the skinned vertices of the instances it draws into skinned[frameIndex & 1], so the
    // other buffer still holds the previous frame's for the motion vectors.
    std::array<gpu::Buffer, 2> skinned;
    std::uint32_t skinnedCapacity = 0; // vertices
    bool skinnedReset = false;         // recreated this frame: no previous vertices
    gpu::Buffer paletteBuffer;
    gpu::TransferBuffer paletteTransfer;
    std::uint32_t paletteCapacity = 0;  // rows (float4)
    std::vector<glm::vec4> paletteData; // per job: its blend shape weights, then three rows per joint
    std::vector<SkinJob> skinJobs;
    std::vector<std::uint32_t> skinnedOffsets; // per instance slot; kNotSkinned
    std::uint32_t skinnedVertices = 0;
    std::uint32_t skinnedReusedCount = 0; // of the last skin(): jobs copied from the previous frame
    std::vector<gpu::Fence> skinFences;   // oldest first
    float skinningGpuMs = -1.0f;

    // Ray tracing (the RayTraced effects, the probe grid and the path tracer)
    RayTracing rayTracing;
    bool rayTracingTried = false;
    bool panesSeen = false; // blended glass with a clear layer was in view: its reflections keep their targets
    const ShaderTable* rayHitShaders = nullptr; // the surfaces' quench_add_ray_hits() set (SurfaceDesc)
    std::vector<RayCaster> rayCasters;
    PathTracer pathTracer;
    glm::mat4 pathView{1.0f}; // the camera that its mean stands for
    bool pathTracerTried = false;
    // The screen-space effects (AmbientOcclusion::ScreenSpace, and the fallbacks of the traced effects)
    ScreenSpace screenSpace;
    bool screenSpaceTried = false;
    // The clouds of the scene's weather (RenderSettings::clouds)
    CloudRenderer clouds;
    bool cloudsTried = false;
    // The rain (RenderSettings::rain), and the weather maps the clouds' shadow shares with it (surface sampler 14),
    // made when either first needs them.
    RainRenderer rain;
    bool rainTried = false;
    // The sky that surfaces reflect in frames without the clouds' cube of it.
    SkyCube skyCube;
    bool skyCubeTried = false;
    SunGlare sunGlare;
    bool sunGlareTried = false;
    EyeAdaptation adaptation;
    bool adaptationTried = false;
    // The scene's particles and trails (RenderSettings::particles), made when a scene first has some.
    ParticleRenderer particles;
    bool particlesTried = false;
    // The scene's water (RenderSettings::water), made when a scene first has some.
    WaterRenderer water;
    SurfRenderer surf; // what blows throw into the air
    bool surfTried = false;
    std::vector<WaterRenderer::Blow> surfBlows;
    bool waterTried = false;
    gpu::Texture weatherMaps;
    bool weatherMapsFailed = false;
    std::vector<Item> rainItems;
    std::vector<Batch> rainBatches;
    // The water's bed, by the layer of its map (drawn only when a layer is out of date).
    std::array<std::vector<Item>, WaterRenderer::kBedLayers> bedItems;
    std::array<std::vector<Batch>, WaterRenderer::kBedLayers> bedBatches;
    std::vector<WaterRenderer::WakeStamp> wakeStamps;
    bool targetSteady = false;
    bool targetVelocity = false; // the velocity target was made (TAA, or the temporal ray denoiser)
    // The light (scene slot + 1, 0: none) of each local shadow channel in the previous frame.
    std::array<std::uint32_t, QUENCH_RT_LOCAL_SHADOWS> shadowChannels{};

    // Temporal state
    std::uint64_t frameIndex = 0;
    bool rayData = false;            // rayTracing may hold what its build() makes
    std::uint32_t raylessFrames = 0; // since the last frame that wanted rays
    // Frames since the last cut: the jitter, the shaders' noise and the probe rays follow it, so a frame depends only
    // on the frames since the cut, not on how many came before (in scripted runs, waits for loads in real time).
    std::uint64_t sequenceIndex = 0;
    glm::mat4 prevViewProj{1.0f};
    glm::vec3 prevCameraPos{0.0f}, prevCameraFwd{0.0f, 0.0f, -1.0f};
    bool prevValid = false;
    bool imageDrawn = false; // hdr holds the last frame's image (the screen's probes read it)
    int historyIndex = 0;
    int historyFrames = 0;
    int steadyIndex = 0;
    bool steadyKnown = false; // steadyMean[steadyIndex] is the last frame's

    Result<void> init();
    void applySettings();
    void updateSurfaceSampler(float scale);
    Result<FramePipeline> createPipeline(const gpu::GraphicsPipelineDesc& desc);
    const FramePipeline* surfacePipeline(SurfaceEntry& surface, std::uint32_t variant);
    FramePipeline& plainCaster(DepthPass pass) {
        if (pass == DepthPass::Occluder) return rainOccluderPipeline;
        return pass == DepthPass::Local ? localCasterPipeline : shadowPipeline;
    }
    const FramePipeline* surfaceShadowPipeline(SurfaceEntry& surface, bool doubleSided,
                                               DepthPass pass = DepthPass::Cascade);
    const FramePipeline* surfaceMaskPipeline(SurfaceEntry& surface, DepthPass pass = DepthPass::Cascade);
    const FramePipeline* surfaceTransmittancePipeline(SurfaceEntry& surface, bool doubleSided);
    const FramePipeline* surfaceDepthPipeline(SurfaceEntry& surface, bool doubleSided, bool cutOut);
    const FramePipeline* surfaceGbufferPipeline(SurfaceEntry& surface, bool doubleSided);
    bool rayVelocity() const; // the temporal ray denoiser needs motion vectors
    // Whether a surface of the material can be smooth enough for traced reflections. One of the game's own can choose
    // another roughness than its material's.
    bool canMirror(const MaterialDesc& m, bool custom, bool raining) const;
    // Whether an opaque surface lies within `light` metres of the eye, or one that can mirror (or a pane of glass)
    // within `mirror`.
    bool surfaceInReach(const SceneImpl& scene, const glm::vec3& eye, float light, float mirror);
    bool screenProbes() const; // so do the screen's probes (IndirectLight::Gather)
    const FramePipeline* outputPipeline(std::map<TextureFormat, FramePipeline>& cache, const char* entry,
                                        TextureFormat format);
    bool ensureTargets(std::uint32_t rw, std::uint32_t rh, std::uint32_t ow, std::uint32_t oh, TextureFormat ldrTarget);
    bool ensureTransmittance();
    bool ensureLocalShadowMaps(std::uint32_t size, std::uint32_t layers);
    bool ensureWeatherMaps();
    bool ensureBuffers(gpu::CommandBuffer& commands);
    std::uint32_t skinnedOffset(const InstanceEntry& inst, std::uint32_t slot, const MeshEntry& mesh);
    bool skin(gpu::CommandBuffer& commands);
    gpu::BufferBinding skinnedVerticesOf(std::uint32_t slot) const;
    void runPasses(PassStage stage, PassContext& context, const shader::FrameUniforms& frame);
    void buildBatches(const SceneImpl& scene, std::vector<Item>& items, std::vector<Batch>& batches);
    // localMap: a local light's shadow map, where translucent casters are always dithered.
    void bindMaterial(gpu::RenderPass& pass, const SceneImpl& scene, const MaterialEntry& material, bool shadowPass,
                      bool localMap, const WaterRenderer::SlopeMap& slopes, const WaterRenderer::SlopeMap& waterLight);
    void render(SceneImpl& scene, const View& view, gpu::CommandBuffer& commands, const gpu::TextureRef& target,
                const gpu::DisplayOutput& output);
};

Result<FramePipeline> RendererImpl::createPipeline(const gpu::GraphicsPipelineDesc& desc) {
    auto pipeline = device->createPipeline(desc);
    if (!pipeline) return Error{pipeline.error()};
    FramePipeline result;
    static_cast<gpu::GraphicsPipeline&>(result) = std::move(*pipeline);
    ++pipelineCount;
    if (device->caps().indexedCommandLists && desc.vertexBuffers.data() == &kVertexLayout) {
        result.pending = std::make_unique<FramePipeline::Pending>();
        auto& pending = *result.pending;
        pending.name = std::format("{} (compact)", desc.name);
        pending.targets.assign(desc.colorTargets.begin(), desc.colorTargets.end());
        auto& packed = pending.desc;
        packed = desc;
        packed.name = pending.name;
        packed.colorTargets = pending.targets;
        packed.vertexBuffers = {&kCompactLayout, 1};
        if (desc.vertexAttributes.data() == kVertexAttributes) packed.vertexAttributes = kCompactAttributes;
    }
    return result;
}

Result<void> RendererImpl::init() {
    const gpu::Caps& caps = device->caps();
    const auto supports = [this](TextureFormat f, gpu::TextureType t, TextureUsage u) {
        return device->supportsFormat(f, t, u);
    };
    const TextureUsage targetSampled = TextureUsage::ColorTarget | TextureUsage::Sampled;
    const TextureUsage depthSampled = TextureUsage::DepthStencilTarget | TextureUsage::Sampled;
    for (const TextureFormat f : {TextureFormat::Rgba16Float, TextureFormat::Rg11b10Ufloat})
        if (supports(f, gpu::TextureType::Texture2D, targetSampled)) {
            hdrFormat = f;
            break;
        }
    if (hdrFormat == TextureFormat::Invalid) return Error{"render: no HDR color format (Rgba16Float, Rg11b10Ufloat)"};
    for (const TextureFormat f : {TextureFormat::Depth32Float, TextureFormat::Depth16Unorm})
        if (supports(f, gpu::TextureType::Texture2D, depthSampled)) {
            depthFormat = f;
            support.sampledDepth = true;
            break;
        }
    if (depthFormat == TextureFormat::Invalid)
        for (const TextureFormat f :
             {TextureFormat::Depth32Float, TextureFormat::Depth24UnormStencil8, TextureFormat::Depth16Unorm})
            if (supports(f, gpu::TextureType::Texture2D, TextureUsage::DepthStencilTarget)) {
                depthFormat = f;
                break;
            }
    if (depthFormat == TextureFormat::Invalid) return Error{"render: no depth format"};
    for (const TextureFormat f : {TextureFormat::Depth32Float, TextureFormat::Depth16Unorm})
        if (supports(f, gpu::TextureType::Texture2DArray, depthSampled)) {
            shadowFormat = f;
            support.shadowArray = true;
            break;
        }
    support.depthClamp = caps.depthClamp;
    support.velocityTarget = supports(velocityFormat, gpu::TextureType::Texture2D, targetSampled);
    support.transmittanceArray = supports(transmittanceFormat, gpu::TextureType::Texture2DArray, targetSampled);
    support.rayTracing =
        caps.rayTracing && support.sampledDepth && shaders::render_raytrace.find("rt_shadow_fs") != nullptr;
    support.rayLighting = support.rayTracing && shaders::render_raylight.find("rt_reflect_fs") != nullptr;
    support.screenSpace = support.sampledDepth &&
                          supports(TextureFormat::Rg16Float, gpu::TextureType::Texture2D, targetSampled) &&
                          supports(TextureFormat::Rgba16Float, gpu::TextureType::Texture2D, targetSampled);
    support.spatialUpscaling = caps.spatialUpscaling;
    support.temporalUpscaling = caps.temporalUpscaling;
    support.denoisedUpscaling = caps.denoisedUpscaling;
    support.cloudLayer = true; // until its pipelines fail (made when clouds are first drawn)
    support.cloudVolume = CloudRenderer::volumeSupported(*device);
    support.skyCube = CloudRenderer::cubeSupported(*device);
    support.rain = support.shadowArray && RainRenderer::supported(*device, shadowFormat);
    support.particles = support.sampledDepth; // and their pipelines, made when a scene first has particles
    support.particleCompute = caps.computeShaders;
    support.water = support.sampledDepth && WaterRenderer::supported(*device); // and its pipelines, made when needed
    support.waterCompute = caps.computeShaders;
    if (!supports(ldrFormat, gpu::TextureType::Texture2D, targetSampled))
        return Error{"render: Rgba8Unorm cannot be rendered to and sampled"};

    // Samplers and placeholder textures.
    struct SamplerSpec {
        gpu::Sampler* out;
        gpu::SamplerDesc desc;
    };
    const SamplerSpec samplers[] = {
        // Shadow maps are read with Gather and compared in the shader: MoltenVK cannot bind comparison samplers
        // through SDL GPU (its portability subset has no mutableComparisonSamplers).
        {&shadowSampler,
         {.minFilter = gpu::Filter::Nearest,
          .magFilter = gpu::Filter::Nearest,
          .mipmapMode = gpu::MipmapMode::Nearest,
          .addressU = gpu::AddressMode::ClampToEdge,
          .addressV = gpu::AddressMode::ClampToEdge,
          .addressW = gpu::AddressMode::ClampToEdge,
          .maxLod = 0.0f,
          .name = "render shadow"}},
        {&linearClamp,
         {.mipmapMode = gpu::MipmapMode::Nearest,
          .addressU = gpu::AddressMode::ClampToEdge,
          .addressV = gpu::AddressMode::ClampToEdge,
          .addressW = gpu::AddressMode::ClampToEdge,
          .maxLod = 0.0f,
          .name = "render linear"}},
        {&pointClamp,
         {.minFilter = gpu::Filter::Nearest,
          .magFilter = gpu::Filter::Nearest,
          .mipmapMode = gpu::MipmapMode::Nearest,
          .addressU = gpu::AddressMode::ClampToEdge,
          .addressV = gpu::AddressMode::ClampToEdge,
          .addressW = gpu::AddressMode::ClampToEdge,
          .maxLod = 0.0f,
          .name = "render point"}},
        {&materialSampler, {.maxAnisotropy = 4.0f, .name = "render material"}},
    };
    for (const SamplerSpec& s : samplers) {
        Result<gpu::Sampler> sampler = device->createSampler(s.desc);
        if (!sampler) return Error{std::format("render: sampler: {}", sampler.error())};
        *s.out = std::move(*sampler);
    }
    Result<gpu::Texture> white1 = device->createTexture({.name = "render white"});
    if (!white1) return Error{std::format("render: placeholder texture: {}", white1.error())};
    white = std::move(*white1);
    const std::uint8_t whitePixel[4] = {255, 255, 255, 255};
    if (Result<void> r = device->upload(gpu::TextureRegion{.texture = white}, std::as_bytes(std::span(whitePixel))); !r)
        return Error{std::format("render: placeholder texture: {}", r.error())};
    // Bound in place of the cascades when there are none: a depth texture array, as the shader declares.
    const TextureFormat dummyFormat = support.shadowArray ? shadowFormat : TextureFormat::Invalid;
    if (dummyFormat == TextureFormat::Invalid) return Error{"render: no depth texture array the device can sample"};
    Result<gpu::Texture> dummy = device->createTexture({.type = gpu::TextureType::Texture2DArray,
                                                        .format = dummyFormat,
                                                        .usage = depthSampled,
                                                        .name = "render no shadows"});
    if (!dummy) return Error{std::format("render: placeholder shadow map: {}", dummy.error())};
    dummyShadow = std::move(*dummy);
    {
        gpu::CommandBuffer commands = device->acquireCommandBuffer();
        if (!commands) return Error{"render: no command buffer"};
        const gpu::DepthTarget clear{.texture = dummyShadow, .store = gpu::StoreOp::Store, .clearDepth = 1.0f};
        commands.beginRenderPass(std::span<const gpu::ColorTarget>{}, &clear).end();
        if (Result<void> r = commands.submit(); !r) return Error{std::format("render: {}", r.error())};
    }
    // Bound in place of the transmittance maps when no cascade has translucent casters (not read then).
    Result<gpu::Texture> noTransmittance = device->createTexture(
        {.type = gpu::TextureType::Texture2DArray, .format = ldrFormat, .name = "render no transmittance"});
    if (!noTransmittance) return Error{std::format("render: placeholder texture: {}", noTransmittance.error())};
    dummyTransmittance = std::move(*noTransmittance);
    const std::uint8_t clearPixel[4] = {255, 255, 255, 0};
    if (Result<void> r =
            device->upload(gpu::TextureRegion{.texture = dummyTransmittance}, std::as_bytes(std::span(clearPixel)));
        !r)
        return Error{std::format("render: placeholder texture: {}", r.error())};
    // Bound in place of the sky cube when there is none (surface sampler 15; not read then).
    Result<gpu::Texture> noCube = device->createTexture(
        {.type = gpu::TextureType::Cube, .format = ldrFormat, .layers = 6, .name = "render no sky cube"});
    if (!noCube) return Error{std::format("render: placeholder cube: {}", noCube.error())};
    noSkyCube = std::move(*noCube);
    for (std::uint32_t face = 0; face < 6; ++face)
        if (Result<void> r = device->upload(gpu::TextureRegion{.texture = noSkyCube, .layer = face},
                                            std::as_bytes(std::span(whitePixel)));
            !r)
            return Error{std::format("render: placeholder cube: {}", r.error())};
    // The area lights' table (quench/AreaLights.hlsli): layer 0 the inverse transforms, layer 1 the lobe's magnitude
    // and Fresnel part.
    Result<gpu::Texture> ltc = device->createTexture({.type = gpu::TextureType::Texture2DArray,
                                                      .format = TextureFormat::Rgba32Float,
                                                      .width = kLtcSize,
                                                      .height = kLtcSize,
                                                      .layers = 2,
                                                      .name = "render area lights"});
    if (!ltc) return Error{std::format("render: area light table: {}", ltc.error())};
    areaTable = std::move(*ltc);
    std::vector<float> amplitude(std::size_t(kLtcSize) * kLtcSize * 4, 0.0f);
    for (std::size_t i = 0; i < std::size_t(kLtcSize) * kLtcSize; ++i) {
        amplitude[i * 4] = kLtcAmplitude[i * 2];
        amplitude[i * 4 + 1] = kLtcAmplitude[i * 2 + 1];
    }
    if (Result<void> r =
            device->upload(gpu::TextureRegion{.texture = areaTable, .layer = 0}, std::as_bytes(std::span(kLtcMatrix)));
        !r)
        return Error{std::format("render: area light table: {}", r.error())};
    if (Result<void> r =
            device->upload(gpu::TextureRegion{.texture = areaTable, .layer = 1}, std::as_bytes(std::span(amplitude)));
        !r)
        return Error{std::format("render: area light table: {}", r.error())};

    // The engine's pipelines.
    const auto& frame = shaders::render_frame;
    const gpu::ColorTargetDesc hdrTarget{hdrFormat};
    const gpu::ColorTargetDesc hdrAdd{hdrFormat, gpu::BlendState::additive()};
    const gpu::ColorTargetDesc velocityTarget{velocityFormat};
    const auto make = [this](FramePipeline& out, const gpu::GraphicsPipelineDesc& desc) -> Result<void> {
        Result<FramePipeline> p = createPipeline(desc);
        if (!p) return Error{std::format("render: pipeline '{}': {}", desc.name, p.error())};
        out = std::move(*p);
        return {};
    };
    if (support.shadowArray) {
        for (const auto pass : {DepthPass::Cascade, DepthPass::Occluder, DepthPass::Local}) {
            if (pass == DepthPass::Local && !caps.depthClamp) continue;
            const auto name = std::format("render {}", depthPassName(pass));
            if (Result<void> r = make(plainCaster(pass),
                                      {.vertexShader = frame.find("shadow_vs"),
                                       .fragmentShader = frame.find("shadow_fs"),
                                       .vertexBuffers = {&kVertexLayout, 1},
                                       .vertexAttributes = kPositionAttribute,
                                       .rasterizer = shadowRasterizer(caps, pass),
                                       .depth = {.test = true, .write = true, .compare = gpu::CompareOp::LessOrEqual},
                                       .depthFormat = shadowFormat,
                                       .name = name});
                !r)
                return r;
        }
    }
    const ShaderBlob* fullscreen = frame.find("fullscreen_vs");
    if (Result<void> r = make(skyPipeline, {.vertexShader = fullscreen,
                                            .fragmentShader = frame.find("sky_fs"),
                                            .depth = {.test = true, .write = false},
                                            .colorTargets = {&hdrTarget, 1},
                                            .depthFormat = depthFormat,
                                            .name = "render sky"});
        !r)
        return r;
    const gpu::ColorTargetDesc depthTarget{kDepthCopyFormat, {}};
    if (support.sampledDepth && supports(kDepthCopyFormat, gpu::TextureType::Texture2D, targetSampled))
        if (Result<void> r = make(depthCopyPipeline, {.vertexShader = fullscreen,
                                                      .fragmentShader = frame.find("depth_copy_fs"),
                                                      .colorTargets = {&depthTarget, 1},
                                                      .name = "render depth copy"});
            !r)
            return r;
    if (support.sampledDepth && support.velocityTarget) {
        if (Result<void> r = make(velocityPipeline, {.vertexShader = fullscreen,
                                                     .fragmentShader = frame.find("velocity_fs"),
                                                     .colorTargets = {&velocityTarget, 1},
                                                     .name = "render velocity"});
            !r)
            return r;
        if (Result<void> r = make(velocityFrontPipeline, {.vertexShader = fullscreen,
                                                          .fragmentShader = frame.find("velocity_front_fs"),
                                                          .colorTargets = {&velocityTarget, 1},
                                                          .name = "render velocity front"});
            !r)
            return r;
        if (Result<void> r = make(velocityObjPipeline, {.vertexShader = frame.find("velocity_obj_vs"),
                                                        .fragmentShader = frame.find("velocity_obj_fs"),
                                                        .vertexBuffers = {&kVertexLayout, 1},
                                                        .vertexAttributes = kPositionAttribute,
                                                        .depth = {.test = true, .write = false},
                                                        .colorTargets = {&velocityTarget, 1},
                                                        .depthFormat = depthFormat,
                                                        .name = "render velocity objects"});
            !r)
            return r;
        if (Result<void> r = make(velocitySkinPipeline, {.vertexShader = frame.find("velocity_skin_vs"),
                                                         .fragmentShader = frame.find("velocity_obj_fs"),
                                                         .vertexBuffers = kSkinVelocityLayouts,
                                                         .vertexAttributes = kSkinVelocityAttributes,
                                                         .depth = {.test = true, .write = false},
                                                         .colorTargets = {&velocityTarget, 1},
                                                         .depthFormat = depthFormat,
                                                         .name = "render velocity skinned"});
            !r)
            return r;
        if (Result<void> r = make(velocityCutoutPipeline, {.vertexShader = frame.find("velocity_obj_vs"),
                                                           .fragmentShader = frame.find("velocity_cutout_fs"),
                                                           .vertexBuffers = {&kVertexLayout, 1},
                                                           .vertexAttributes = kPositionAttribute,
                                                           .colorTargets = {&velocityTarget, 1},
                                                           .name = "render velocity cut-out"});
            !r)
            return r;
        if (Result<void> r = make(velocitySkinCutoutPipeline, {.vertexShader = frame.find("velocity_skin_vs"),
                                                               .fragmentShader = frame.find("velocity_cutout_fs"),
                                                               .vertexBuffers = kSkinVelocityLayouts,
                                                               .vertexAttributes = kSkinVelocityAttributes,
                                                               .colorTargets = {&velocityTarget, 1},
                                                               .name = "render velocity skinned cut-out"});
            !r)
            return r;
        if (Result<void> r = make(taaPipeline, {.vertexShader = fullscreen,
                                                .fragmentShader = frame.find("taa_fs"),
                                                .colorTargets = {&hdrTarget, 1},
                                                .name = "render taa"});
            !r)
            return r;
        const gpu::ColorTargetDesc steadyTargets[] = {
            {hdrFormat}, {TextureFormat::Rgba16Float}, {TextureFormat::Rgba16Float}};
        if (Result<void> r = make(steadyPipeline, {.vertexShader = fullscreen,
                                                   .fragmentShader = frame.find("steady_fs"),
                                                   .colorTargets = steadyTargets,
                                                   .name = "render flicker filter"});
            !r)
            return r;
    }
    if (Result<void> r = make(bloomDownPipeline, {.vertexShader = fullscreen,
                                                  .fragmentShader = frame.find("bloom_down_fs"),
                                                  .colorTargets = {&hdrTarget, 1},
                                                  .name = "render bloom down"});
        !r)
        return r;
    if (Result<void> r = make(bloomUpPipeline, {.vertexShader = fullscreen,
                                                .fragmentShader = frame.find("bloom_up_fs"),
                                                .colorTargets = {&hdrAdd, 1},
                                                .name = "render bloom up"});
        !r)
        return r;

    Result<gpu::ComputePipeline> skinning =
        device->createComputePipeline({.shader = shaders::render_skin.find("skin_cs"), .name = "render skin"});
    Result<gpu::ComputePipeline> morphing = device->createComputePipeline(
        {.shader = shaders::render_skin.find("skin_morph_cs"), .name = "render skin blend shapes"});
    if (skinning && morphing) {
        skinPipeline = std::move(*skinning);
        skinMorphPipeline = std::move(*morphing);
    } else {
        log::error("render", "skinning pipeline: {}; skinned meshes are drawn in their bind pose",
                   skinning ? morphing.error() : skinning.error());
    }

    standard.vertex = shaders::render_standard.find("surface_vs");
    standard.fragment = shaders::render_standard.find("surface_fs");
    standard.basicFragment = shaders::render_standard.find("surface_basic_fs");
    standard.localShadowFragment = shaders::render_standard.find("surface_local_shadows_fs");
    standard.shadowFragment = shaders::render_standard.find("surface_shadow_fs");
    standard.transmittanceFragment = shaders::render_standard.find("surface_transmittance_fs");
    standard.gbufferFragment = shaders::render_standard.find("surface_gbuffer_fs");
    standard.name = "standard";
    if (!surfacePipeline(standard, variantOf(BlendMode::Opaque, false, Shading::Full)) ||
        !surfacePipeline(standard, variantOf(BlendMode::Opaque, false, Shading::Basic)))
        return Error{"render: the standard surface pipeline failed (logged)"};
    applySettings();
    log::info("render",
              "HDR {}, depth {}{}, shadows {}, velocity {}, depth clamp {}, depth bias clamp {}, ray tracing {}, "
              "upscaling {}",
              gpu::formatInfo(hdrFormat).name, gpu::formatInfo(depthFormat).name,
              support.sampledDepth ? " (sampled)" : "",
              support.shadowArray ? gpu::formatInfo(shadowFormat).name : "unsupported",
              support.velocityTarget ? "Rg16Float" : "unsupported", caps.depthClamp ? "yes" : "no",
              caps.depthBiasClamp ? "yes" : "no", support.rayTracing ? "yes" : "no",
              support.denoisedUpscaling   ? "spatial, temporal, temporal denoised"
              : support.temporalUpscaling ? "spatial, temporal"
              : support.spatialUpscaling  ? "spatial"
                                          : "bilinear");
    return {};
}

void RendererImpl::applySettings() {
    const ActiveEffects next = selectEffects(settings, support);
    if (next == effects && effectsChosen && settings == fallbacksSettings) return;
    fallbacksSettings = settings;
    const char* noRays = device->caps().rayTracing ? "this build has no ray query shaders (cmake/QuenchDxc.cmake)"
                                                   : "the device has no ray tracing (gpu::Caps::rayTracing)";
    fallbacks.clear();
    if (settings.sunShadows == SunShadows::RayTraced && settings.shadowCascades > 0 &&
        next.sunShadows != SunShadows::RayTraced)
        fallbacks.push_back(std::format("ray-traced shadows: {}; shadow maps", noRays));
    if (settings.ambientOcclusion == AmbientOcclusion::RayTraced && next.ambientOcclusion != settings.ambientOcclusion)
        fallbacks.push_back(
            std::format("ray-traced ambient occlusion: {}; {}", noRays,
                        next.ambientOcclusion == AmbientOcclusion::ScreenSpace ? "screen space (GTAO)" : "none"));
    if ((settings.ambientOcclusion == AmbientOcclusion::ScreenSpace ||
         (settings.ambientOcclusion == AmbientOcclusion::RayTraced && settings.screenSpaceFallbacks &&
          next.ambientOcclusion != AmbientOcclusion::RayTraced)) &&
        next.ambientOcclusion == AmbientOcclusion::None)
        fallbacks.emplace_back("screen-space ambient occlusion: needs a depth buffer to sample and 16-bit float "
                               "targets, or its pipelines failed; none");
    if (settings.localLightShadows > 0 && settings.localShadowMapsOnly && next.localShadowMaps == 0)
        fallbacks.emplace_back("local shadow maps: need a nonzero size and a sampleable depth array; unshadowed");
    if (settings.localLightShadows > 0 && !settings.localShadowMapsOnly && next.localLightShadows == 0)
        fallbacks.push_back(std::format("ray-traced local light shadows: {}; {}", noRays,
                                        next.localShadowMaps > 0 ? "shadow maps" : "unshadowed"));
    const char* noLighting = support.rayTracing ? "this build has no ray query shaders for traced lighting" : noRays;
    if (settings.reflections == Reflections::RayTraced && next.reflections != Reflections::RayTraced)
        fallbacks.push_back(
            std::format("ray-traced reflections: {}; {}", noLighting,
                        next.reflections == Reflections::ScreenSpace ? "screen space (SSR)" : "the sky's"));
    if ((settings.reflections == Reflections::ScreenSpace ||
         (settings.reflections == Reflections::RayTraced && settings.screenSpaceFallbacks &&
          next.reflections != Reflections::RayTraced)) &&
        next.reflections == Reflections::Sky)
        fallbacks.emplace_back("screen-space reflections: need a depth buffer to sample and 16-bit float targets, or "
                               "their pipelines failed; the sky's");
    if (settings.indirectLight == IndirectLight::Hybrid && next.indirectLight != IndirectLight::Hybrid) {
        const auto active = next.indirectLight == IndirectLight::ScreenSpace ? "screen gather"
                            : next.indirectLight == IndirectLight::Probes    ? "probe grid"
                                                                             : "sky";
        fallbacks.push_back(std::format("hybrid light needs ray lighting and a screen gather, using {}", active));
    } else if (settings.indirectLight == IndirectLight::Gather && next.indirectLight != IndirectLight::Gather)
        fallbacks.push_back(
            std::format("screen probes need ray lighting and motion vectors, using {}",
                        next.indirectLight == IndirectLight::ScreenSpace ? "the screen gather" : "the sky"));
    else if (settings.indirectLight == IndirectLight::ScreenSpace && next.indirectLight == IndirectLight::Sky)
        fallbacks.emplace_back("screen gather needs sampleable depth and half-float targets, using sky");
    else if (settings.indirectLight != IndirectLight::Sky && next.indirectLight == IndirectLight::Sky)
        fallbacks.push_back(std::format("{}: {}; the sky's ambient light",
                                        settings.indirectLight == IndirectLight::Probes ? "the probe grid"
                                                                                        : "ray-traced indirect light",
                                        noLighting));
    if (settings.pathTracer && !next.pathTracer)
        fallbacks.push_back(std::format("path tracer: {}; the real-time frame", noLighting));
    if (settings.waterRayReflections && settings.waterReflections && !next.waterRayReflections &&
        next.water != Water::Off && next.water != Water::Low)
        fallbacks.push_back(std::format("ray-traced water reflections: {}; screen-space reflections", noLighting));
    if (settings.waterRefraction == WaterRefraction::RayTraced && next.waterRefraction != WaterRefraction::RayTraced &&
        next.water != Water::Off && next.water != Water::Low)
        fallbacks.push_back(std::format("ray-traced water floor: {}; the frame's image", noLighting));
    if (settings.rayDenoiser == RayDenoiser::Temporal && next.rayDenoiser != RayDenoiser::Temporal)
        fallbacks.emplace_back("temporal ray denoiser: needs a sampled depth buffer and Rg16Float targets; spatial");
    if (settings.upscaling == Upscaling::Spatial && next.upscaling != Upscaling::Spatial && settings.renderScale < 1.0f)
        fallbacks.emplace_back("spatial upscaling: not on this device (gpu::Caps::spatialUpscaling); bilinear");
    if (settings.upscaling == Upscaling::TemporalDenoised && next.upscaling != Upscaling::TemporalDenoised &&
        !next.pathTracer)
        fallbacks.emplace_back(next.upscaling == Upscaling::Temporal
                                   ? "denoising upscaler: not on this device (gpu::Caps::denoisedUpscaling) or no ray "
                                     "tracing; temporal upscaling with the engine's denoiser"
                                   : "denoising upscaler: not on this device (gpu::Caps::denoisedUpscaling, "
                                     "temporalUpscaling, TAA's inputs); bilinear");
    if (settings.upscaling == Upscaling::Temporal && next.upscaling != Upscaling::Temporal && !next.pathTracer)
        fallbacks.emplace_back("temporal upscaling: not on this device (gpu::Caps::temporalUpscaling, TAA's inputs); "
                               "bilinear");
    if (next.pathTracer && !next.pathLive &&
        (settings.upscaling == Upscaling::Temporal || settings.upscaling == Upscaling::TemporalDenoised))
        fallbacks.emplace_back("temporal upscaling: not with the path tracer (it accumulates its own samples); "
                               "spatial or bilinear");
    const bool temporalUpscaler =
        next.upscaling == Upscaling::Temporal || next.upscaling == Upscaling::TemporalDenoised;
    if (settings.antiAliasing != next.antiAliasing && !temporalUpscaler && !next.pathTracer)
        fallbacks.emplace_back("anti-aliasing: TAA needs a sampled depth buffer and Rg16Float targets; using FXAA");
    if (settings.shadowCascades > 0 && next.shadowCascades == 0 && next.sunShadows == SunShadows::ShadowMaps)
        fallbacks.emplace_back("shadows off: no depth texture array the device can sample and render to");
    if (next.shadowCascades > 0 && settings.translucentShadows != next.translucentShadows)
        fallbacks.push_back(
            std::format("translucent shadows: no {} texture array to render to; dithered into the depth map",
                        gpu::formatInfo(transmittanceFormat).name));
    if (settings.sky && marchedClouds(settings.clouds) && next.clouds == Clouds::Layer)
        fallbacks.emplace_back(
            "volumetric clouds: no Rgb10a2Unorm and R16Float 3D textures to sample or no Rgba16Float "
            "targets, or their pipelines failed; the 2D cloud layer");
    if (settings.sky && settings.clouds != Clouds::Off && next.clouds == Clouds::Off)
        fallbacks.emplace_back("clouds: their pipelines failed; none");
    if (next.clouds != Clouds::Off && settings.skyCubeSize > 0 && !next.skyCube)
        fallbacks.emplace_back("sky cube: no Rgba16Float cube to render to; surfaces reflect the sky's gradient");
    if (settings.rain != Rain::Off && next.rain == Rain::Off)
        fallbacks.emplace_back(next.pathTracer ? "rain: not in the path tracer's frame; none"
                                               : "rain: no Rgba16Float target and 2D depth texture to sample, or its "
                                                 "pipelines failed; none");
    if (settings.snow != Snow::Off && next.snow == Snow::Off)
        fallbacks.emplace_back(next.pathTracer ? "snow: not in the path tracer's frame; none"
                                               : "snow: no Rgba16Float target and 2D depth texture to sample, or its "
                                                 "pipelines failed; none");
    if ((next.rain != Rain::Off || next.snow != Snow::Off) && settings.rainShafts && !next.rainShafts)
        fallbacks.emplace_back("rain shafts: they read the clouds' weather map (RenderSettings::clouds); none");
    if (settings.particles != ParticleSimulation::Off && next.particles == ParticleSimulation::Off)
        fallbacks.emplace_back(next.pathTracer ? "particles: not in the path tracer's frame; none"
                                               : "particles: no depth texture to sample, or their pipelines failed; "
                                                 "none");
    if (settings.particles == ParticleSimulation::Gpu && next.particles == ParticleSimulation::Cpu)
        fallbacks.emplace_back(device->caps().computeShaders
                                   ? "particles on the GPU: the step's compute pipeline failed; on the CPU"
                                   : "particles on the GPU: no compute shaders (gpu::Caps); on the CPU");
    if (settings.water != Water::Off && next.water == Water::Off)
        fallbacks.emplace_back(
            "water: no depth texture to sample, no 16-bit float texture arrays or R32Float target to "
            "render to, or its pipelines failed; none");
    if (next.water != Water::Off && settings.waterCompute && !next.waterCompute)
        fallbacks.emplace_back(device->caps().computeShaders
                                   ? "water's waves on the GPU: their compute pipelines failed; on the CPU"
                                   : "water's waves on the GPU: no compute shaders (gpu::Caps); on the CPU");
    if (next == effects && effectsChosen) return;
    for (const std::string& line : fallbacks) log::warning("render", "{}", line);
    effects = next;
    effectsChosen = true;
}

const FramePipeline* RendererImpl::surfacePipeline(SurfaceEntry& surface, std::uint32_t variant) {
    if (surface.pipelines[variant]) return &surface.pipelines[variant];
    if (surface.failed[variant]) return nullptr;
    const auto blend = variant >= kSolid ? BlendMode::Opaque : BlendMode(variant % 6 / 2);
    const bool doubleSided = variant % 2 != 0;
    const auto shading = Shading(variant >= kSolid ? (variant - kSolid) / 2 : variant / 6);
    const ShaderBlob* fragment = surface.fragment;
    if (shading == Shading::Basic && surface.basicFragment) fragment = surface.basicFragment;
    if (shading == Shading::LocalShadows && surface.localShadowFragment) fragment = surface.localShadowFragment;
    if (variant >= kSolid)
        fragment = shaders::render_standard.find(shading == Shading::Basic          ? "surface_solid_basic_fs"
                                                 : shading == Shading::LocalShadows ? "surface_solid_local_shadows_fs"
                                                                                    : "surface_solid_fs");
    gpu::ColorTargetDesc color{hdrFormat};
    if (blend == BlendMode::AlphaBlend) color.blend = gpu::BlendState::alpha();
    if (blend == BlendMode::Additive) color.blend = gpu::BlendState::additive();
    const std::string name = std::format("surface {} ({})", surface.name, variant);
    Result<FramePipeline> p = createPipeline({
        .vertexShader = surface.vertex,
        .fragmentShader = fragment,
        .vertexBuffers = {&kVertexLayout, 1},
        .vertexAttributes = kVertexAttributes,
        .rasterizer = {.cull = doubleSided ? gpu::CullMode::None : gpu::CullMode::Back},
        .depth = {.test = true, .write = blend == BlendMode::Opaque},
        .colorTargets = {&color, 1},
        .depthFormat = depthFormat,
        .indexedCommandLists = blend == BlendMode::Opaque && !surface.shadowVertex,
        .name = name,
    });
    if (!p) {
        log::error("render", "pipeline '{}': {}", name, p.error());
        surface.failed[variant] = true;
        return nullptr;
    }
    // The GPUs with native lists find what is seen by tile, before they shade.
    if (blend == BlendMode::Opaque && !device->caps().indexedCommandLists) {
        p->keptPending = std::make_unique<FramePipeline::Pending>();
        auto& recipe = *p->keptPending;
        recipe.name = name + " on kept depth";
        recipe.targets = {color};
        recipe.desc = {
            .vertexShader = surface.vertex,
            .fragmentShader = fragment,
            .vertexBuffers = {&kVertexLayout, 1},
            .vertexAttributes = kVertexAttributes,
            .rasterizer = {.cull = doubleSided ? gpu::CullMode::None : gpu::CullMode::Back},
            .depth = {.test = true, .write = false},
            .colorTargets = recipe.targets,
            .depthFormat = depthFormat,
            .name = recipe.name,
        };
    }
    surface.pipelines[variant] = std::move(*p);
    return &surface.pipelines[variant];
}

const FramePipeline* RendererImpl::surfaceShadowPipeline(SurfaceEntry& surface, bool doubleSided, DepthPass pass) {
    if (!surface.shadowVertex) return &plainCaster(pass);
    const std::size_t i = std::size_t(pass) * 2 + std::size_t(doubleSided);
    if (surface.shadowPipelines[i]) return &surface.shadowPipelines[i];
    if (surface.shadowFailed[i]) return nullptr;
    const gpu::Caps& caps = device->caps();
    const std::string name = std::format("surface {} {}", surface.name, depthPassName(pass));
    Result<FramePipeline> p = createPipeline({
        .vertexShader = surface.shadowVertex,
        .fragmentShader = shaders::render_frame.find("shadow_fs"),
        .vertexBuffers = {&kVertexLayout, 1},
        .vertexAttributes = kVertexAttributes,
        .rasterizer = shadowRasterizer(caps, pass),
        .depth = {.test = true, .write = true, .compare = gpu::CompareOp::LessOrEqual},
        .depthFormat = shadowFormat,
        .name = name,
    });
    if (!p) {
        log::error("render", "pipeline '{}': {}", name, p.error());
        surface.shadowFailed[i] = true;
        return nullptr;
    }
    surface.shadowPipelines[i] = std::move(*p);
    return &surface.shadowPipelines[i];
}

// Cut-out and dithered casters: the surface function runs to discard, so they take the full vertex and the material.
const FramePipeline* RendererImpl::surfaceMaskPipeline(SurfaceEntry& surface, DepthPass pass) {
    const std::size_t i = std::size_t(pass);
    if (surface.maskPipelines[i]) return &surface.maskPipelines[i];
    if (surface.maskFailed[i]) return nullptr;
    const std::string name = std::format("surface {} {} mask", surface.name, depthPassName(pass));
    Result<FramePipeline> p = createPipeline({
        .vertexShader = surface.vertex,
        .fragmentShader = surface.shadowFragment ? surface.shadowFragment : standard.shadowFragment,
        .vertexBuffers = {&kVertexLayout, 1},
        .vertexAttributes = kVertexAttributes,
        .rasterizer = shadowRasterizer(device->caps(), pass),
        .depth = {.test = true, .write = true, .compare = gpu::CompareOp::LessOrEqual},
        .depthFormat = shadowFormat,
        .name = name,
    });
    if (!p) {
        log::error("render", "pipeline '{}': {}", name, p.error());
        surface.maskFailed[i] = true;
        return nullptr;
    }
    surface.maskPipelines[i] = std::move(*p);
    return &surface.maskPipelines[i];
}

// Translucent casters in the transmittance map, without depth: rgb is multiplied (the light left after every caster
// it passes), alpha keeps the largest 1 - depth (the caster nearest to the sun).
const FramePipeline* RendererImpl::surfaceTransmittancePipeline(SurfaceEntry& surface, bool doubleSided) {
    const std::size_t i = doubleSided ? 1 : 0;
    if (surface.transmittancePipelines[i]) return &surface.transmittancePipelines[i];
    if (surface.transmittanceFailed[i]) return nullptr;
    const gpu::ColorTargetDesc color{transmittanceFormat,
                                     {.enabled = true,
                                      .srcColor = gpu::BlendFactor::DstColor,
                                      .dstColor = gpu::BlendFactor::Zero,
                                      .srcAlpha = gpu::BlendFactor::One,
                                      .dstAlpha = gpu::BlendFactor::One,
                                      .alphaOp = gpu::BlendOp::Max}};
    const std::string name = std::format("surface {} transmittance ({})", surface.name, i);
    Result<FramePipeline> p = createPipeline({
        .vertexShader = surface.vertex,
        .fragmentShader =
            surface.transmittanceFragment ? surface.transmittanceFragment : standard.transmittanceFragment,
        .vertexBuffers = {&kVertexLayout, 1},
        .vertexAttributes = kVertexAttributes,
        .rasterizer = {.cull = doubleSided ? gpu::CullMode::None : gpu::CullMode::Back,
                       .depthClip = !device->caps().depthClamp},
        .colorTargets = {&color, 1},
        .name = name,
    });
    if (!p) {
        log::error("render", "pipeline '{}': {}", name, p.error());
        surface.transmittanceFailed[i] = true;
        return nullptr;
    }
    surface.transmittancePipelines[i] = std::move(*p);
    return &surface.transmittancePipelines[i];
}

// The ray tracing prepass: the camera's depth of opaque surfaces. Plain ones write it with the position only (or the
// surface's vertex function); cut-out ones run the surface to discard, as in the cascades.
const FramePipeline* RendererImpl::surfaceDepthPipeline(SurfaceEntry& surface, bool doubleSided, bool cutOut) {
    const std::size_t i = doubleSided ? 1 : 0;
    const bool custom = surface.shadowVertex != nullptr;
    FramePipeline& out = cutOut   ? surface.depthMaskPipelines[i]
                         : custom ? surface.depthPipelines[i]
                                  : depthPipelines[i];
    bool& failed = cutOut ? surface.depthMaskFailed[i] : custom ? surface.depthFailed[i] : depthFailed[i];
    if (out) return &out;
    if (failed) return nullptr;
    const std::string name =
        std::format("surface {} depth ({}{})", cutOut || custom ? surface.name : "plain", cutOut ? "cut-out, " : "", i);
    const bool full = cutOut || custom;
    Result<FramePipeline> p = createPipeline({
        .vertexShader = full ? surface.vertex : shaders::render_frame.find("depth_vs"),
        .fragmentShader = cutOut ? (surface.shadowFragment ? surface.shadowFragment : standard.shadowFragment)
                                 : shaders::render_frame.find("shadow_fs"),
        .vertexBuffers = {&kVertexLayout, 1},
        .vertexAttributes = full ? std::span<const gpu::VertexAttribute>(kVertexAttributes)
                                 : std::span<const gpu::VertexAttribute>(kPositionAttribute),
        .rasterizer = {.cull = doubleSided ? gpu::CullMode::None : gpu::CullMode::Back},
        .depth = {.test = true, .write = true},
        .depthFormat = depthFormat,
        .indexedCommandLists = !custom,
        .name = name,
    });
    if (!p) {
        log::error("render", "pipeline '{}': {}", name, p.error());
        failed = true;
        return nullptr;
    }
    out = std::move(*p);
    return &out;
}

// The prepass with the G-buffer: the surface's vertex function and its G-buffer function (or the standard surface's,
// which reads the material), cut-outs discarded.
const FramePipeline* RendererImpl::surfaceGbufferPipeline(SurfaceEntry& surface, bool doubleSided) {
    const std::size_t i = doubleSided ? 1 : 0;
    if (surface.gbufferPipelines[i]) return &surface.gbufferPipelines[i];
    if (surface.gbufferFailed[i]) return nullptr;
    const std::string name = std::format("surface {} gbuffer ({})", surface.name, i);
    const gpu::ColorTargetDesc colors[] = {{rayTracing.gbufferNormalFormat()}, {rayTracing.gbufferAlbedoFormat()}};
    Result<FramePipeline> p = createPipeline({
        .vertexShader = surface.vertex,
        .fragmentShader = surface.gbufferFragment ? surface.gbufferFragment : standard.gbufferFragment,
        .vertexBuffers = {&kVertexLayout, 1},
        .vertexAttributes = kVertexAttributes,
        .rasterizer = {.cull = doubleSided ? gpu::CullMode::None : gpu::CullMode::Back},
        .depth = {.test = true, .write = true},
        .colorTargets = colors,
        .depthFormat = depthFormat,
        .indexedCommandLists = !surface.shadowVertex,
        .name = name,
    });
    if (!p) {
        log::error("render", "pipeline '{}': {}", name, p.error());
        surface.gbufferFailed[i] = true;
        return nullptr;
    }
    surface.gbufferPipelines[i] = std::move(*p);
    return &surface.gbufferPipelines[i];
}

bool RendererImpl::canMirror(const MaterialDesc& m, bool custom, bool raining) const {
    if (m.clearCoat > 0.05f || (raining && m.wetness > 0.0f)) return true;
    if (custom) return m.roughness < settings.reflectionRoughness + 0.2f;
    return m.roughness < settings.reflectionRoughness || m.textures[1] != TextureId{};
}

bool RendererImpl::surfaceInReach(const SceneImpl& scene, const glm::vec3& eye, float light, float mirror) {
    const bool raining = scene.weather && (effects.rain != Rain::Off || effects.snow != Snow::Off);
    const float floor = scene.water && !scene.water->bounded() && eye.y > scene.water->level
                            ? scene.water->level - 0.6f
                            : -std::numeric_limits<float>::max();
    const float farthest = std::max(light, mirror);
    for (std::uint32_t i = 0; i < scene.instances.capacity(); ++i) {
        const InstanceEntry* inst = scene.instances.slot(i);
        if (!inst || !inst->desc.visible) continue;
        const glm::mat4& model = inst->desc.transform;
        const glm::vec3 d = eye - glm::vec3(model * glm::vec4(inst->center, 1.0f));
        const float radius = inst->radius * maxScale(model);
        if (glm::dot(d, d) > (farthest + radius) * (farthest + radius) || eye.y - d.y + radius < floor) continue;
        const MeshEntry* mesh = scene.meshes.get(inst->desc.mesh);
        const MaterialEntry* material = scene.materials.get(inst->desc.material);
        if (!mesh || !material || material->desc.blend == BlendMode::Additive) continue;
        // A wide ground's sphere reaches as high as it is wide: its box does not.
        float away = std::max(glm::length(d) - radius, 0.0f);
        if (!deformed(*mesh)) {
            float square = 0.0f;
            for (int k = 0; k < 3; ++k) {
                const glm::vec3 axis(model[k]);
                const float scale = glm::length(axis);
                if (scale <= 0.0f) continue;
                const float out = std::abs(glm::dot(d, axis)) / scale - mesh->halfExtent[k] * scale;
                if (out > 0.0f) square += out * out;
            }
            away = std::max(away, std::sqrt(square));
        }
        const MaterialDesc& m = material->desc;
        if (m.blend == BlendMode::Opaque && away <= light) return true;
        if (away <= mirror && (m.blend == BlendMode::Opaque || m.clearCoat > 0.05f) &&
            canMirror(m, surfaces.get(m.surface) != nullptr, raining))
            return true;
    }
    return false;
}

bool RendererImpl::rayVelocity() const {
    const bool traced = effects.sunShadows == SunShadows::RayTraced ||
                        effects.ambientOcclusion == AmbientOcclusion::RayTraced || effects.localLightShadows > 0 ||
                        effects.reflections == Reflections::RayTraced ||
                        effects.indirectLight == IndirectLight::RayTraced;
    return traced && !effects.pathTracer && effects.rayDenoiser == RayDenoiser::Temporal &&
           effects.upscaling != Upscaling::TemporalDenoised && support.velocityTarget;
}

bool RendererImpl::screenProbes() const {
    return effects.indirectLight == IndirectLight::Gather && !effects.pathTracer && support.velocityTarget;
}

const FramePipeline* RendererImpl::outputPipeline(std::map<TextureFormat, FramePipeline>& cache, const char* entry,
                                                  TextureFormat format) {
    if (auto it = cache.find(format); it != cache.end()) return it->second ? &it->second : nullptr;
    const gpu::ColorTargetDesc color{format};
    Result<FramePipeline> p = createPipeline({.vertexShader = shaders::render_frame.find("fullscreen_vs"),
                                              .fragmentShader = shaders::render_frame.find(entry),
                                              .colorTargets = {&color, 1},
                                              .name = entry});
    if (!p) {
        log::error("render", "pipeline '{}' for {}: {}", entry, gpu::formatInfo(format).name, p.error());
        cache.emplace(format, FramePipeline{});
        return nullptr;
    }
    return &(cache[format] = std::move(*p));
}

bool RendererImpl::ensureTargets(std::uint32_t rw, std::uint32_t rh, std::uint32_t ow, std::uint32_t oh,
                                 TextureFormat ldrTarget) {
    const bool sizeSame = rw == renderWidth && rh == renderHeight && ow == outputWidth && oh == outputHeight;
    const bool needVelocity = effects.antiAliasing == AntiAliasing::Taa || rayVelocity() || screenProbes();
    const bool needSteady = settings.flickerFilter > 0.0f && effects.antiAliasing == AntiAliasing::Taa &&
                            effects.upscaling != Upscaling::TemporalDenoised && !effects.pathTracer;
    const bool effectsSame = targetEffects.antiAliasing == effects.antiAliasing &&
                             targetEffects.shadowCascades == effects.shadowCascades &&
                             targetEffects.bloom == effects.bloom && targetEffects.upscaling == effects.upscaling &&
                             targetShadowSize == settings.shadowMapSize && targetLdrFormat == ldrTarget &&
                             targetVelocity == needVelocity && targetSteady == needSteady;
    if (sizeSame && effectsSame && hdr) return true;
    if (sizeSame && effectsSame && targetsFailed) return false;
    hdr = {};
    imageDrawn = false;
    depth = {};
    depthBehind = {};
    velocity = {};
    ldr = {};
    // Sun maps are independent of camera resolution. Replacing them during a scale
    // change would keep two sets alive while the preceding frame is still in flight.
    // Cached depth already checks the projection, scene and casters on every use.
    if (targetShadowSize != settings.shadowMapSize || targetEffects.shadowCascades != effects.shadowCascades) {
        shadowMap = {};
        shadowCache = {};
        transmittanceMap = {};
    }
    transmittanceFailed = false;
    history = {};
    steadyImage = {};
    steadyMean = {};
    steadyTrend = {};
    steadyKnown = false;
    bloom = {};
    bloomLevels = 0;
    historyFrames = 0;
    upscaled = {};
    upscaler = {};
    upscalerReset = true;
    renderWidth = rw;
    renderHeight = rh;
    outputWidth = ow;
    outputHeight = oh;
    targetEffects = effects;
    targetShadowSize = settings.shadowMapSize;
    targetLdrFormat = ldrTarget;
    targetVelocity = needVelocity;
    targetSteady = needSteady;
    targetsFailed = true;

    const auto create = [this](gpu::Texture& out, const gpu::TextureDesc& desc) {
        Result<gpu::Texture> t = device->createTexture(desc);
        if (!t) {
            log::error("render", "target '{}' {} x {}: {}", desc.name, desc.width, desc.height, t.error());
            return false;
        }
        out = std::move(*t);
        return true;
    };
    const TextureUsage targetSampled = TextureUsage::ColorTarget | TextureUsage::Sampled;
    if (!create(hdr, {.format = hdrFormat, .usage = targetSampled, .width = rw, .height = rh, .name = "render hdr"}))
        return false;
    TextureUsage depthUsage = TextureUsage::DepthStencilTarget;
    if (support.sampledDepth) depthUsage |= TextureUsage::Sampled;
    if (!create(depth, {.format = depthFormat, .usage = depthUsage, .width = rw, .height = rh, .name = "render depth"}))
        return false;
    if (needVelocity &&
        !create(
            velocity,
            {.format = velocityFormat, .usage = targetSampled, .width = rw, .height = rh, .name = "render velocity"}))
        return false;
    if (effects.antiAliasing == AntiAliasing::Taa) {
        if (effects.upscaling != Upscaling::Temporal && effects.upscaling != Upscaling::TemporalDenoised)
            for (gpu::Texture& h : history)
                if (!create(
                        h,
                        {.format = hdrFormat, .usage = targetSampled, .width = rw, .height = rh, .name = "render taa"}))
                    return false;
    }
    if (needSteady) {
        const auto make = [&](gpu::Texture& texture, TextureFormat format) {
            return create(
                texture,
                {.format = format, .usage = targetSampled, .width = rw, .height = rh, .name = "render flicker filter"});
        };
        if (!make(steadyImage, hdrFormat)) return false;
        for (gpu::Texture& mean : steadyMean)
            if (!make(mean, TextureFormat::Rgba16Float)) return false;
        for (gpu::Texture& trend : steadyTrend)
            if (!make(trend, TextureFormat::Rgba16Float)) return false;
    }
    if (effects.antiAliasing == AntiAliasing::Fxaa &&
        !create(ldr, {.format = ldrTarget, .usage = targetSampled, .width = ow, .height = oh, .name = "render ldr"}))
        return false;
    if (effects.upscaling != Upscaling::Bilinear) {
        const bool denoised = effects.upscaling == Upscaling::TemporalDenoised;
        const bool temporal = effects.upscaling == Upscaling::Temporal || denoised;
        const gpu::UpscalerType type = denoised   ? gpu::UpscalerType::TemporalDenoised
                                       : temporal ? gpu::UpscalerType::Temporal
                                                  : gpu::UpscalerType::Spatial;
        Result<gpu::Upscaler> u = device->createUpscaler({.type = type,
                                                          .colorFormat = hdrFormat,
                                                          .outputFormat = hdrFormat,
                                                          .depthFormat = depthFormat,
                                                          .motionFormat = velocityFormat,
                                                          .diffuseAlbedoFormat = RayTracing::kAlbedoFormat,
                                                          .specularAlbedoFormat = RayTracing::kAlbedoFormat,
                                                          .normalFormat = RayTracing::gbufferNormalFormat(),
                                                          .roughnessFormat = RayTracing::kRoughnessFormat,
                                                          .inputWidth = rw,
                                                          .inputHeight = rh,
                                                          .outputWidth = ow,
                                                          .outputHeight = oh,
                                                          .name = "render upscaler"});
        if (!u) {
            // Not for this size or format: the next kind down (the denoising upscaler: the temporal one with the
            // engine's denoiser; else scaled up in tone mapping) from now on.
            const char* kind = denoised ? "denoising" : temporal ? "temporal" : "spatial";
            log::error("render", "{} upscaler {} x {} -> {} x {}: {}; {}", kind, rw, rh, ow, oh, u.error(),
                       denoised ? "temporal" : "bilinear");
            (denoised   ? support.denoisedUpscaling
             : temporal ? support.temporalUpscaling
                        : support.spatialUpscaling) = false;
            return false;
        }
        upscaler = std::move(*u);
        if (!create(upscaled, {.format = hdrFormat,
                               .usage = targetSampled | TextureUsage::ShaderWrite,
                               .width = ow,
                               .height = oh,
                               .name = "render upscaled"}))
            return false;
    }
    if (effects.bloom) {
        const bool atOutput = effects.upscaling != Upscaling::Bilinear;
        std::uint32_t w = atOutput ? ow : rw, h = atOutput ? oh : rh;
        for (int i = 0; i < kBloomLevels && std::min(w, h) >= 16; ++i) {
            w = std::max(1u, w / 2);
            h = std::max(1u, h / 2);
            if (!create(bloom[std::size_t(i)],
                        {.format = hdrFormat, .usage = targetSampled, .width = w, .height = h, .name = "render bloom"}))
                return false;
            bloomLevels = i + 1;
        }
    }
    if (effects.shadowCascades > 0 && !shadowMap &&
        !create(shadowMap, {.type = gpu::TextureType::Texture2DArray,
                            .format = shadowFormat,
                            .usage = TextureUsage::DepthStencilTarget | TextureUsage::Sampled,
                            .width = settings.shadowMapSize,
                            .height = settings.shadowMapSize,
                            .layers = std::uint32_t(effects.shadowCascades),
                            .name = "render shadow cascades"}))
        return false;
    targetsFailed = false;
    return true;
}

// The cascades' transmittance maps, made with the first translucent caster after the targets; false: none (logged).
bool RendererImpl::ensureTransmittance() {
    if (transmittanceMap) return true;
    if (transmittanceFailed) return false;
    const std::uint32_t size = std::max(1u, settings.shadowMapSize / kTransmittanceScale);
    Result<gpu::Texture> t = device->createTexture({.type = gpu::TextureType::Texture2DArray,
                                                    .format = transmittanceFormat,
                                                    .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                                    .width = size,
                                                    .height = size,
                                                    .layers = std::uint32_t(effects.shadowCascades),
                                                    .name = "render shadow transmittance"});
    if (!t) {
        log::error("render", "target 'render shadow transmittance' {} x {}: {}; translucent casters cast no shadows",
                   size, size, t.error());
        transmittanceFailed = true;
        return false;
    }
    transmittanceMap = std::move(*t);
    return true;
}

// The local lights' shadow maps: grown to the layers a frame needs, made again when the size changes; false: none
// (logged once per size).
bool RendererImpl::ensureLocalShadowMaps(std::uint32_t size, std::uint32_t layers) {
    if (localShadowMap && localShadowMap.desc().width == size && localShadowMap.desc().layers >= layers) return true;
    if (localShadowFailedSize == size) return false;
    localShadowMap = {};
    Result<gpu::Texture> t = device->createTexture({.type = gpu::TextureType::Texture2DArray,
                                                    .format = shadowFormat,
                                                    .usage = TextureUsage::DepthStencilTarget | TextureUsage::Sampled,
                                                    .width = size,
                                                    .height = size,
                                                    .layers = layers,
                                                    .name = "render local shadow maps"});
    if (!t) {
        log::error("render", "target 'render local shadow maps' {} x {} x {}: {}; local lights unshadowed", size, size,
                   layers, t.error());
        localShadowFailedSize = size;
        return false;
    }
    localShadowMap = std::move(*t);
    return true;
}

// Cleared to 1: no cloud shadow, nothing over the rain, until their passes draw them.
bool RendererImpl::ensureWeatherMaps() {
    if (weatherMaps) return true;
    if (weatherMapsFailed) return false;
    Result<gpu::Texture> t = device->createTexture({.format = kWeatherMapsFormat,
                                                    .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                                    .width = QUENCH_WEATHER_MAPS_WIDTH,
                                                    .height = QUENCH_WEATHER_MAPS_HEIGHT,
                                                    .name = "render weather maps"});
    if (t) {
        gpu::CommandBuffer commands = device->acquireCommandBuffer();
        if (commands) {
            commands.beginRenderPass(gpu::ColorTarget{.texture = *t, .clear = {1.0f, 1.0f, 1.0f, 1.0f}}).end();
            if (Result<void> r = commands.submit(); !r) t = Error{r.error()};
        } else {
            t = Error{"no command buffer"};
        }
    }
    if (!t) {
        log::error("render", "weather maps {} x {}: {}; no cloud shadows or rain", QUENCH_WEATHER_MAPS_WIDTH,
                   QUENCH_WEATHER_MAPS_HEIGHT, t.error());
        weatherMapsFailed = true;
        return false;
    }
    weatherMaps = std::move(*t);
    return true;
}

bool RendererImpl::ensureBuffers(gpu::CommandBuffer& commands) {
    const auto grow = [](std::uint32_t capacity, std::size_t needed) {
        std::uint32_t c = std::max(capacity, 64u);
        while (c < needed) c *= 2;
        return c;
    };
    const std::uint32_t instances = grow(instanceCapacity, instanceData.size());
    const std::uint32_t velocities = grow(velocityCapacity, velocityData.size());
    if (instances != instanceCapacity || !instanceBuffer) {
        Result<gpu::Buffer> b = device->createBuffer({.usage = gpu::BufferUsage::GraphicsStorageRead,
                                                      .size = instances * std::uint32_t(sizeof(shader::InstanceData)),
                                                      .name = "render instances"});
        if (!b) {
            log::error("render", "instance buffer ({} instances): {}", instances, b.error());
            return false;
        }
        instanceBuffer = std::move(*b);
        instanceCapacity = instances;
        transfer = {};
    }
    if (velocities != velocityCapacity || !velocityBuffer) {
        Result<gpu::Buffer> b =
            device->createBuffer({.usage = gpu::BufferUsage::GraphicsStorageRead,
                                  .size = velocities * std::uint32_t(sizeof(shader::VelocityInstance)),
                                  .name = "render moved instances"});
        if (!b) {
            log::error("render", "velocity buffer ({} instances): {}", velocities, b.error());
            return false;
        }
        velocityBuffer = std::move(*b);
        velocityCapacity = velocities;
        transfer = {};
    }
    const std::uint32_t instanceBytes = instanceCapacity * std::uint32_t(sizeof(shader::InstanceData));
    const std::uint32_t velocityBytes = velocityCapacity * std::uint32_t(sizeof(shader::VelocityInstance));
    if (!transfer) {
        Result<gpu::TransferBuffer> t =
            device->createTransferBuffer({.size = instanceBytes + velocityBytes, .name = "render instances"});
        if (!t) {
            log::error("render", "instance transfer buffer: {}", t.error());
            return false;
        }
        transfer = std::move(*t);
    }
    const auto usedInstances = std::uint32_t(instanceData.size() * sizeof(shader::InstanceData));
    const auto usedVelocities = std::uint32_t(velocityData.size() * sizeof(shader::VelocityInstance));
    if (usedInstances + usedVelocities == 0) return true;
    std::span<std::byte> mapped = transfer.map(true);
    if (mapped.empty()) return false;
    std::memcpy(mapped.data(), instanceData.data(), usedInstances);
    std::memcpy(mapped.data() + instanceBytes, velocityData.data(), usedVelocities);
    transfer.unmap();
    gpu::CopyPass copy = commands.beginCopyPass();
    if (usedInstances > 0) copy.upload(transfer, 0, instanceBuffer, 0, usedInstances, true);
    if (usedVelocities > 0) copy.upload(transfer, instanceBytes, velocityBuffer, 0, usedVelocities, true);
    copy.end();
    return true;
}

// The instance's range of this frame's skinned vertices, given out when it is first drawn; kNotSkinned for rigid
// meshes without blend shapes and without the skinning pipeline.
std::uint32_t RendererImpl::skinnedOffset(const InstanceEntry& inst, std::uint32_t slot, const MeshEntry& mesh) {
    if (!deformed(mesh) || !skinPipeline) return kNotSkinned;
    std::uint32_t& offset = skinnedOffsets[slot];
    if (offset != kNotSkinned) return offset;
    offset = skinnedVertices;
    skinnedVertices += mesh.vertexCount;
    const bool unchanged = !inst.posed && inst.skinnedFrame != ~0ull && inst.skinnedFrame + 1 == frameIndex &&
                           inst.palette.size() == mesh.jointCount;
    const bool dualQuaternion = inst.desc.skinning == Skinning::DualQuaternion;
    SkinJob& job = skinJobs.emplace_back(SkinJob{&mesh, std::uint32_t(paletteData.size()), offset,
                                                 unchanged ? inst.skinnedOffset : kNotSkinned, dualQuaternion});
    for (std::size_t k = 0; k < inst.morphWeights.size(); ++k)
        if (inst.morphWeights[k] != 0.0f) {
            if (job.weightCount++ == 0) job.weightRow = std::uint32_t(paletteData.size());
            paletteData.push_back(glm::vec4(float(k), inst.morphWeights[k], 0.0f, 0.0f));
        }
    job.firstRow = std::uint32_t(paletteData.size());
    const auto row = [](const glm::mat4& m, int r) { return glm::vec4(m[0][r], m[1][r], m[2][r], m[3][r]); };
    if (inst.palette.size() != mesh.jointCount) {
        const glm::mat4 identity(1.0f);
        const std::array<glm::vec4, 3> rows = dualQuaternion
                                                  ? dualQuaternionRows(identity)
                                                  : std::array{row(identity, 0), row(identity, 1), row(identity, 2)};
        for (std::uint32_t j = 0; j < mesh.jointCount; ++j)
            paletteData.insert(paletteData.end(), rows.begin(), rows.end());
    } else if (dualQuaternion) {
        for (const glm::mat4& m : inst.palette) {
            const std::array<glm::vec4, 3> rows = dualQuaternionRows(m);
            paletteData.insert(paletteData.end(), rows.begin(), rows.end());
        }
    } else {
        for (const glm::mat4& m : inst.palette)
            paletteData.insert(paletteData.end(), {row(m, 0), row(m, 1), row(m, 2)});
    }
    return offset;
}

gpu::BufferBinding RendererImpl::skinnedVerticesOf(std::uint32_t slot) const {
    const std::uint32_t offset = skinnedOffsets[slot];
    if (offset == kNotSkinned) return {};
    return {skinned[frameIndex & 1], offset * std::uint32_t(sizeof(Vertex))};
}

// Uploads the palettes and poses the vertices of skinJobs. With GPU timing in its own command buffer, submitted
// before the frame's, whose GPU time is read from its fence a few frames later.
bool RendererImpl::skin(gpu::CommandBuffer& commands) {
    const bool timed = device->caps().gpuTiming;
    while (!skinFences.empty() && device->isSignaled(skinFences.front())) {
        if (const std::optional<double> ms = device->gpuMilliseconds(skinFences.front())) skinningGpuMs = float(*ms);
        skinFences.erase(skinFences.begin());
    }
    skinnedReset = false;
    skinnedReusedCount = 0;
    if (skinJobs.empty()) return true;
    const auto grow = [](std::uint32_t capacity, std::size_t needed) {
        std::uint32_t c = std::max(capacity, 1024u);
        while (c < needed) c *= 2;
        return c;
    };
    const std::uint32_t vertices = grow(skinnedCapacity, skinnedVertices);
    if (vertices != skinnedCapacity || !skinned[0]) {
        for (int i = 0; i < 2; ++i) {
            // Also read by the hit shading of ray-traced lighting (the posed normals).
            Result<gpu::Buffer> b =
                device->createBuffer({.usage = gpu::BufferUsage::Vertex | gpu::BufferUsage::ComputeStorageWrite |
                                               gpu::BufferUsage::GraphicsStorageRead,
                                      .size = vertices * std::uint32_t(sizeof(Vertex)),
                                      .name = i == 0 ? "render skinned vertices 0" : "render skinned vertices 1"});
            if (!b) {
                log::error("render", "skinned vertex buffer ({} vertices): {}", vertices, b.error());
                skinned = {};
                skinnedCapacity = 0;
                return false;
            }
            skinned[std::size_t(i)] = std::move(*b);
        }
        skinnedCapacity = vertices;
        skinnedReset = true;
    }
    const auto rows = std::uint32_t(paletteData.size());
    if (const std::uint32_t capacity = grow(paletteCapacity, rows); capacity != paletteCapacity || !paletteBuffer) {
        Result<gpu::Buffer> b = device->createBuffer({.usage = gpu::BufferUsage::ComputeStorageRead,
                                                      .size = capacity * std::uint32_t(sizeof(glm::vec4)),
                                                      .name = "render joint palettes"});
        Result<gpu::TransferBuffer> t = device->createTransferBuffer(
            {.size = capacity * std::uint32_t(sizeof(glm::vec4)), .name = "render joint palettes"});
        if (!b || !t) {
            log::error("render", "palette buffer ({} rows): {}", capacity, b ? t.error() : b.error());
            paletteCapacity = 0;
            return false;
        }
        paletteBuffer = std::move(*b);
        paletteTransfer = std::move(*t);
        paletteCapacity = capacity;
    }
    gpu::CommandBuffer own;
    if (timed) own = device->acquireCommandBuffer();
    gpu::CommandBuffer& target = own ? own : commands;
    // Empty when every job is a mesh without joints whose blend shapes are all at weight 0.
    if (const auto bytes = std::uint32_t(paletteData.size() * sizeof(glm::vec4)); bytes > 0) {
        std::span<std::byte> mapped = paletteTransfer.map(true);
        if (mapped.size() < bytes) return false;
        std::memcpy(mapped.data(), paletteData.data(), bytes);
        paletteTransfer.unmap();
        gpu::CopyPass copy = target.beginCopyPass();
        copy.upload(paletteTransfer, 0, paletteBuffer, 0, bytes, true);
    }
    // Unchanged palettes are copied from the previous frame's vertices, unless the buffers are new.
    const auto reused = [&](const SkinJob& job) { return !skinnedReset && job.reuseFrom != kNotSkinned; };
    {
        // Begun even when every job is a copy: it gives the buffer fresh memory (cycle) before the copies write it.
        const gpu::StorageBufferWrite write{.buffer = skinned[frameIndex & 1], .cycle = true};
        gpu::ComputePass pass = target.beginComputePass({&write, 1});
        if (!pass) return false;
        const gpu::ComputePipeline* boundPipeline = nullptr;
        const MeshEntry* bound = nullptr;
        for (const SkinJob& job : skinJobs) {
            if (reused(job)) {
                ++skinnedReusedCount;
                continue;
            }
            // Skinned meshes without weights take the plain entry; blend shapes (and meshes without joints, which
            // are written as they are) the other.
            const bool morph = job.weightCount > 0 || job.mesh->jointCount == 0;
            const gpu::ComputePipeline& pipeline = morph ? skinMorphPipeline : skinPipeline;
            if (&pipeline != boundPipeline) {
                pass.bindPipeline(pipeline);
                boundPipeline = &pipeline;
                bound = nullptr;
            }
            if (job.mesh != bound) {
                // A mesh without joints binds its morph offsets in the skin's slot (not read).
                const gpu::Buffer& skinBuffer = job.mesh->jointCount > 0 ? job.mesh->skin : job.mesh->morphs;
                const std::array<gpu::BufferRef, 4> inputs{job.mesh->vertices, skinBuffer, paletteBuffer,
                                                           job.mesh->morphs};
                pass.bindStorageBuffers(0, std::span(inputs).first(morph ? 4 : 3));
                bound = job.mesh;
            }
            pass.pushUniforms(0, shader::SkinUniforms{glm::vec4(float(job.mesh->vertexCount), float(job.firstRow),
                                                                float(job.offset), job.dualQuaternion ? 1.0f : 0.0f),
                                                      glm::vec4(float(job.weightCount), float(job.weightRow),
                                                                job.mesh->jointCount > 0 ? 1.0f : 0.0f, 0.0f)});
            pass.dispatch((job.mesh->vertexCount + kSkinGroup - 1) / kSkinGroup);
        }
    }
    if (skinnedReusedCount > 0) {
        gpu::CopyPass copy = target.beginCopyPass();
        constexpr auto stride = std::uint32_t(sizeof(Vertex));
        for (const SkinJob& job : skinJobs)
            if (reused(job))
                copy.copy(skinned[(frameIndex + 1) & 1], job.reuseFrom * stride, skinned[frameIndex & 1],
                          job.offset * stride, job.mesh->vertexCount * stride);
    }
    if (own) {
        Result<gpu::Fence> fence = own.submitWithFence();
        if (!fence) {
            log::error("render", "skinning: {}", fence.error());
            return false;
        }
        if (skinFences.size() >= kSkinTimingFences) skinFences.erase(skinFences.begin());
        skinFences.push_back(std::move(*fence));
    }
    return true;
}

void RendererImpl::runPasses(PassStage stage, PassContext& context, const shader::FrameUniforms& frame) {
    bool ran = false;
    for (const PassId id : passOrder) {
        PassEntry* entry = passes.get(id);
        if (!entry || entry->stage != stage) continue;
        context.commands.pushDebugGroup(entry->name.c_str());
        entry->fn(context);
        context.commands.popDebugGroup();
        ran = true;
    }
    if (!ran) return;
    if (context.pass) {
        context.pass->pushUniforms(kVertex, 0, frame);
        context.pass->pushUniforms(kFragment, 0, frame);
    } else {
        context.commands.pushUniforms(kVertex, 0, frame);
        context.commands.pushUniforms(kFragment, 0, frame);
    }
}

// Compare actual post-budget draws against their unoccluded per-instance
// counts. One outstanding sample at most, never wait on the frame fence.
void RendererImpl::sampleDepth(gpu::CommandBuffer& commands, std::uint32_t count) {
    if (probe.count || frameIndex < probe.next) return;
    const auto bytes = count * 28, again = revealed ? count * 20 : 0u;
    if (!probe.data || probe.data.desc().size < bytes + again) {
        auto buffer = device->createTransferBuffer(
            {.direction = gpu::TransferDirection::Download, .size = bytes + again, .name = "Hi-Z benefit"});
        if (!buffer) return;
        probe.data = std::move(*buffer);
    }
    auto copy = commands.beginCopyPass();
    if (!copy) return;
    copy.download(refinedArgs, 0, bytes, probe.data, 0);
    if (again) copy.download(revealedArgs, 0, again, probe.data, bytes);
    copy.end();
    probe.fence = commands.completionFence();
    if (probe.fence) probe.count = count;
    probe.again = again > 0;
    probe.late.clear();
    for (std::uint32_t i = 0; again && i < count; ++i)
        if (lodWork[i].late()) probe.late.push_back(i);
}

bool RendererImpl::skipDepth(bool enabled, bool cut, std::uint64_t scene, glm::vec3 eye, glm::vec3 forward,
                             const glm::mat4& projection) {
    if (!enabled) {
        if (probe.scene || probe.data) probe = {};
        return false;
    }
    // A changed view should not inherit another view's decision. A cooldown
    // also expires in a static view so that streamed occluders get a trial.
    // On the way a trial has 60 frames for its answer and the answer holds for 60 more: every trial costs a few
    // frames with depth, and at the speed of a plane the view changes before the first answer arrives.
    const bool elsewhere = glm::length(eye - probe.eye) > 3.f || glm::dot(forward, probe.forward) < .96f;
    if (cut || probe.scene != scene || probe.projection != projection || (elsewhere && frameIndex >= probe.hold)) {
        probe = {};
        probe.scene = scene;
        probe.projection = projection;
        probe.eye = eye;
        probe.forward = forward;
        probe.hold = frameIndex + 60;
    }
    bool sampled = false;
    if (probe.count && device->isSignaled(probe.fence)) {
        auto bytes = probe.data.map(false);
        if (!bytes.empty()) {
            const auto word = [&](std::uint32_t index) {
                std::uint32_t value;
                std::memcpy(&value, bytes.data() + index * 4, 4);
                return value;
            };
            std::uint64_t before = 0, after = 0;
            for (std::uint32_t i = 0; i < probe.count; ++i) {
                before += word(probe.count * 5 + i * 2 + 1);
                after += std::uint64_t(word(i * 5)) * word(i * 5 + 1);
                if (!probe.again) continue;
                const auto second = probe.count * 7 + i * 5;
                after += std::uint64_t(word(second)) * word(second + 1);
            }
            for (const auto i : probe.late) after -= std::uint64_t(word(i * 5)) * word(i * 5 + 1);
            probe.data.unmap();
            probe.savings = before && after < before ? float(before - after) / float(before) : 0.f;
            probe.hold = frameIndex + 60;
            sampled = true;
        }
        probe.count = 0;
        probe.fence = {};
    }
    stats.clusterDepthSavings = probe.savings;
    if (probe.savings < 0.f) return false; // on trial
    // For a still eye the old depth is exact and a few percent of the triangles pay for its pyramid. A moving eye takes
    // a second look and one more pass over the tiles, which cost an M4 Pro about as much as half of the triangles.
    // Hysteresis: require a larger win to leave the low-coverage state.
    const bool moving = eye != prevCameraPos;
    const float keep = moving ? .5f : .04f, resume = moving ? .6f : .06f;
    probe.bypass = probe.savings < (probe.bypass ? resume : keep);
    if (sampled) probe.next = frameIndex + (probe.bypass ? 180 : 60);
    return probe.bypass && frameIndex < probe.next;
}

// GPU list production keeps the initial cut alive through the opaque pass. A
// refined list may refer to those same indices if visibility was unchanged.
bool RendererImpl::encodeDriven(gpu::CommandBuffer& commands, DrivenCut cut, bool prepareList) {
    const auto count = std::uint32_t(lodWork.size());
    const bool refine = cut != DrivenCut::Baseline;
    // Refinement only appends scratch, leaving the baseline intact for reuse.
    // Copy the per-instance fallback offsets and scratch cursor, not the indices.
    auto& output = cut == DrivenCut::Revealed ? revealedArgs : refine ? refinedArgs : lodArguments;
    if (refine) {
        auto copy = commands.beginCopyPass();
        if (!copy) return false;
        copy.copy(cut == DrivenCut::Revealed ? refinedArgs : lodArguments, count * 20, output, count * 20,
                  count * 8 + 4, true);
        copy.end();
    }
    auto& ranges = refine ? refinedRanges : drivenRanges;
    const gpu::StorageBufferWrite spans{.buffer = ranges};
    auto select = commands.beginComputePass({&spans, 1});
    if (!select) return false;
    select.bindPipeline(drivenSelect);
    select.pushUniforms(0, drivenCamera);
    const gpu::BufferRef reads[] = {lodJobs, lodIndices, drivenZ};
    select.bindStorageBuffers(0, reads);
    select.dispatch(count);
    select.end();
    ++stats.clusterLodDispatches;

    const glm::uvec4 layout(count, drivenBase, stats.clusterLodReservedBytes / 4, std::uint32_t(cut));
    const gpu::BufferRef inputs[] = {lodJobs, ranges};
    const gpu::StorageBufferWrite args{.buffer = output};
    for (bool scan : {false, true}) {
        auto pass = commands.beginComputePass({&args, 1});
        if (!pass) return false;
        pass.bindPipeline(scan ? drivenScan : drivenMeasure);
        pass.pushUniforms(0, layout);
        if (!scan) pass.bindStorageBuffers(0, inputs);
        pass.dispatch(scan ? 1u : (count + 63) / 64);
        pass.end();
        ++stats.clusterLodDispatches;
    }
    const gpu::StorageBufferWrite writes[] = {{.buffer = lodIndices}, {.buffer = output}};
    auto pack = commands.beginComputePass(writes);
    if (!pack) return false;
    pack.bindPipeline(drivenPack);
    pack.pushUniforms(0, layout);

    pack.bindStorageBuffers(0, inputs);
    pack.dispatch(count);
    pack.end();
    ++stats.clusterLodDispatches;
    refined = refine;
    if (prepareList) drivenReady = commands.prepareIndexedList(output, lodIndices, count);
    return true;
}

// The first look culled with the depth of the last frame. An eye that moved can see past those blockers: test
// what was left out once more, now against the depth the first look has drawn, and list what shows.
bool RendererImpl::revealDriven(gpu::CommandBuffer& commands, const glm::mat4& vp) {
    drivenCamera.vp = vp;
    const auto rows = glm::transpose(vp);
    drivenCamera.rowLength = {glm::length(glm::vec3(rows[0])), glm::length(glm::vec3(rows[1])), 0, 0};
    drivenCamera.cache.w = 1;
    revealed = encodeDriven(commands, DrivenCut::Revealed);
    return revealed;
}

// A changed caster makes the old depth unreliable only where it used to be.
// Rasterize a conservative projected sphere onto a 32 x 16 tile mask.
void RendererImpl::invalidateDepth(const glm::vec4& sphere) {
    const auto h = historyVP * glm::vec4(glm::vec3(sphere), 1);
    const float r = sphere.w;
    if (h.w <= r) {
        for (auto& rows : dirtyRows) rows = glm::uvec4(~0u);
        return;
    }
    const auto rows = glm::transpose(historyVP);
    const auto d = r * glm::vec2(glm::length(glm::vec3(rows[0])), glm::length(glm::vec3(rows[1])));
    const auto a = glm::vec2(h) - d, b = glm::vec2(h) + d;
    const auto lo = glm::min(a / (h.w - r), a / (h.w + r));
    const auto hi = glm::max(b / (h.w - r), b / (h.w + r));
    const auto tile = [](glm::vec2 v) {
        return glm::ivec2(glm::clamp((v + 1.f) * glm::vec2(16, 8), glm::vec2(0), glm::vec2(31, 15)));
    };
    const auto l = tile(lo - .0001f), u = tile(hi + .0001f);
    const auto bits = (~0u << l.x) & (~0u >> (31 - u.x));
    for (int y = l.y; y <= u.y; ++y) dirtyRows[y / 4][y % 4] |= bits;
}

bool RendererImpl::prepareOwners() {
    constexpr auto format = TextureFormat::R32Float;
    constexpr auto usage = TextureUsage::ColorTarget | TextureUsage::Sampled;
    if (!device->supportsFormat(format, gpu::TextureType::Texture2D, usage)) return false;
    const gpu::ColorTargetDesc color{format};
    for (unsigned i = 0; i < 2; ++i) {
        if (ownerPipeline[i]) continue;
        auto p = createPipeline({
            .vertexShader = shaders::render_visibility.find("visibility_vs"),
            .fragmentShader = shaders::render_visibility.find("visibility_fs"),
            .vertexBuffers = {&kVertexLayout, 1},
            .vertexAttributes = kPositionAttribute,
            .rasterizer = {.cull = i ? gpu::CullMode::None : gpu::CullMode::Back},
            .depth = {.test = true, .write = true},
            .colorTargets = {&color, 1},
            .depthFormat = depthFormat,
            .indexedCommandLists = true,
            .name = "cluster owners",
        });
        if (!p) return false;
        ownerPipeline[i] = std::move(*p);
    }
    const auto make = [&](gpu::ComputePipeline& pipeline, const char* entry) {
        if (pipeline) return true;
        auto p = device->createComputePipeline({.shader = shaders::render_visibility.find(entry), .name = entry});
        if (!p) return false;
        pipeline = std::move(*p);
        return true;
    };
    if (!make(ownerReset, "visibility_reset_cs") || !make(ownerMark, "visibility_mark_cs") ||
        !make(ownerFilter, "visibility_filter_cs"))
        return false;
    if (!visibilityIds) {
        auto image = device->createTexture(
            {.format = format, .usage = usage, .width = renderWidth, .height = renderHeight, .name = "cluster owners"});
        if (!image) return false;
        visibilityIds = std::move(*image);
    }
    return true;
}

bool RendererImpl::resolveOwners(gpu::CommandBuffer& commands) {
    const auto n = stats.clusterLodCommands;
    auto copy = commands.beginCopyPass();
    if (!copy) return false;
    copy.copy(lodArguments, 0, refinedArgs, 0, n * 20);
    copy.end();
    const glm::uvec4 layout(renderWidth, renderHeight, n, 0);
    const gpu::StorageBufferWrite output{.buffer = refinedArgs};
    for (const auto* pipeline : {&ownerReset, &ownerMark, &ownerFilter}) {
        auto pass = commands.beginComputePass({&output, 1});
        if (!pass) return false;
        pass.bindPipeline(*pipeline);
        pass.pushUniforms(0, layout);
        if (pipeline == &ownerMark) {
            pass.bindSampler(0, {visibilityIds, pointClamp});
            pass.dispatch((renderWidth + 7) / 8, (renderHeight + 7) / 8);
        } else {
            pass.dispatch((n + 63) / 64);
        }
        pass.end();
        ++stats.clusterLodDispatches;
    }
    refined = true;
    drivenReady = commands.prepareIndexedList(refinedArgs, lodIndices, n);
    return true;
}

void RendererImpl::copyDepth(gpu::CommandBuffer& commands) {
    if (!depthBehind) {
        Result<gpu::Texture> t = device->createTexture({.format = kDepthCopyFormat,
                                                        .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                                        .width = renderWidth,
                                                        .height = renderHeight,
                                                        .name = "render depth copy"});
        if (!t) {
            log::error("render", "a copy of the depth ({} x {}): {}; soft edges stay hard", renderWidth, renderHeight,
                       t.error());
            depthCopyPipeline = {}; // not again every frame
            return;
        }
        depthBehind = std::move(*t);
    }
    gpu::RenderPass pass = commands.beginRenderPass(
        gpu::ColorTarget{.texture = depthBehind, .load = gpu::LoadOp::DontCare, .cycle = true});
    if (!pass) return;
    pass.bindPipeline(depthCopyPipeline);
    pass.bindSampler(kFragment, 0, {depth, pointClamp});
    pass.draw(3);
    pass.end();
    depthCopied = true;
}

bool RendererImpl::buildDrivenDepth(gpu::CommandBuffer& commands, const gpu::Texture& z) {
    if (z.desc().width != renderWidth || z.desc().height != renderHeight) return false;
    std::uint32_t w = renderWidth, h = renderHeight, from = 0, to = 0;
    do {
        const gpu::StorageBufferWrite write{.buffer = drivenZ};
        auto pass = commands.beginComputePass({&write, 1});
        if (!pass) return false;
        pass.bindPipeline(to ? drivenReduce : drivenDepth);
        if (!to) pass.bindSampler(0, {z, pointClamp});
        pass.pushUniforms(0, glm::uvec4(w, h, from, to));
        w = (w + 1) / 2;
        h = (h + 1) / 2;
        from = to;
        to += w * h;
        pass.dispatch((w + 7) / 8, (h + 7) / 8);
        pass.end();
        ++stats.clusterDepthLevels;
    } while (w > 1 || h > 1);
    pageDepthReady = true;
    return true;
}

// Streamed roots share the opaque cluster cut's camera and depth chain. The copy back is
// one priority per distinct page plus a placement mask, never the source geometry.
bool RendererImpl::preparePages(SceneImpl& scene, std::uint64_t capBytes) {
#ifdef __EMSCRIPTEN__
    (void)scene;
    (void)capBytes;
    return false;
#else
    if (!settings.gpuPageRequests || !settings.gpuDrivenClusters || !settings.gpuClusterLod ||
        !device->caps().indexedCommandLists || !settings.clusterCulling || !(settings.clusterLodErrorPixels > 0) ||
        drivenFailed || pagesFailed || scene.pageRoots.empty() || scene.pageRoots.size() > 65535u * 64u)
        return false;
    const auto count = std::uint32_t(scene.pageRoots.size());
    const auto groups = std::uint32_t(scene.pageGroups.size());
    const auto inputs = count * 24;
    const auto outputs = (1 + groups + (count + 31) / 32) * 4;
    if (2ull * inputs + (1 + pages.slots.size()) * outputs > capBytes) return false;
    if (!pageSelect) {
        auto clear = device->createComputePipeline(
            {.shader = shaders::render_driven.find("driven_pages_clear_cs"), .name = "clear page demand"});
        auto select = device->createComputePipeline(
            {.shader = shaders::render_driven.find("driven_pages_cs"), .name = "page demand"});
        if (!clear || !select) {
            pagesFailed = true;
            log::warning("render", "Page selection unavailable, using CPU");
            return false;
        }
        pageClear = std::move(*clear);
        pageSelect = std::move(*select);
    }
    if (pages.scene == scene.serial && pages.layout == scene.pageLayout && pages.bytes() <= capBytes) return true;
    // Round allocations, not the live dispatch. Allow churn within one bucket without
    // throwing away the download ring. Release excess storage after large unloads.
    auto rootSize = (inputs + 4095u) & ~4095u;
    auto resultSize = (outputs + 511u) & ~511u;
    if (2ull * rootSize + (1 + pages.slots.size()) * resultSize > capBytes) {
        rootSize = inputs;
        resultSize = outputs;
    }
    if (capacity(pages.roots) < inputs || capacity(pages.requests) < outputs || pages.bytes() > capBytes ||
        capacity(pages.roots) > 2 * rootSize || capacity(pages.requests) > 2 * resultSize) {
        pages = {};
        auto roots = device->createBuffer(
            {.usage = gpu::BufferUsage::ComputeStorageRead, .size = rootSize, .name = "page roots"});
        auto upload = device->createTransferBuffer({.size = rootSize, .name = "page root upload"});
        auto requests = device->createBuffer(
            {.usage = gpu::BufferUsage::ComputeStorageWrite, .size = resultSize, .name = "page requests"});
        if (!roots || !upload || !requests) return false;
        for (auto& slot : pages.slots) {
            auto next = device->createTransferBuffer(
                {.direction = gpu::TransferDirection::Download, .size = resultSize, .name = "page feedback"});
            if (!next) return false;
            slot.data = std::move(*next);
        }
        pages.roots = std::move(*roots);
        pages.upload = std::move(*upload);
        pages.requests = std::move(*requests);
    }
    if (pages.scene != scene.serial) pages.consumed = frameIndex;
    pages.scene = scene.serial;
    pages.layout = scene.pageLayout;
    pages.uploaded = 0;
    pages.mapping = std::make_shared<PageFeedback::Layout>();
    pages.mapping->groups = groups;
    pages.mapping->placements.reserve(count);
    for (const auto& r : scene.pageRoots) pages.mapping->placements.push_back({r.owner, r.demand->slot});
    return true;
#endif
}

bool RendererImpl::dispatchPages(SceneImpl& scene, gpu::CommandBuffer& commands, const glm::mat4& vp, float pixels,
                                 bool cut) {
    if (!pages.roots) return false;
    stats.clusterPageFeedbackBytes = std::uint32_t(pages.bytes());
    if (cut) pages.consumed = frameIndex;
    PageFeedback::Slot* free = nullptr;
    PageFeedback::Slot* latest = nullptr;
    for (auto& slot : pages.slots) {
        if (slot.fence && !device->isSignaled(slot.fence)) continue;
        if (slot.fence && slot.serial > pages.consumed && (!latest || slot.serial > latest->serial)) latest = &slot;
        slot.fence = {};
        free = &slot;
    }
    const auto count = std::uint32_t(scene.pageRoots.size());
    const auto groups = std::uint32_t(scene.pageGroups.size());
    if (latest) {
        auto bytes = latest->data.map(false);
        if (bytes.empty()) return false;
        const auto word = [&](std::uint32_t i) {
            std::uint32_t v;
            std::memcpy(&v, bytes.data() + i * 4, 4);
            return v;
        };
        stats.clusterPagesHidden = word(0);
        scene.pageBits.resize((count + 31) / 32);
        if (latest->mapping == pages.mapping) {
            for (std::uint32_t i = 0; i < groups; ++i) {
                auto& g = *scene.pageGroups[i];
                g.priority = g.changed <= latest->version ? std::bit_cast<float>(word(i + 1)) : 0.f;
                if (g.priority > 0) ++stats.clusterPageRequests;
            }
            std::memcpy(scene.pageBits.data(), bytes.data() + 4 * (1 + groups), scene.pageBits.size() * 4);
        } else {
            for (auto* g : scene.pageGroups) g->priority = 0;
            std::ranges::fill(scene.pageBits, 0u);
            const auto& old = *latest->mapping;
            for (std::uint32_t i = 0; i < old.placements.size(); i += 32) {
                auto bits = word(1 + old.groups + i / 32);
                for (; bits; bits &= bits - 1) {
                    const auto p = old.placements[i + std::countr_zero(bits)];
                    const auto* inst = scene.instances.get(p.owner);
                    if (!inst || !inst->page) continue;
                    const auto j = inst->page - 1;
                    auto& g = *scene.pageRoots[j].demand;
                    if (g.changed > latest->version) continue;
                    if (!g.priority) ++stats.clusterPageRequests;
                    g.priority = std::bit_cast<float>(word(1 + p.group));
                    scene.pageBits[j / 32] |= 1u << (j & 31);
                }
            }
        }
        latest->data.unmap();
        pages.consumed = latest->serial;
        stats.clusterPagesRead = true;
    }
    // Keep the most recent selection under backpressure. Never block or reuse an in-flight download.
    if (!free) return true;
    if (pages.uploaded != scene.pageVersion) {
        auto bytes = pages.upload.map(true);
        if (bytes.empty()) return false;
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto& r = scene.pageRoots[i];
            const float sphere[] = {r.center.x, r.center.y, r.center.z, r.radius, r.visible ? r.error : 0.f};
            const auto key = r.demand->slot | (r.detailed ? 0x80000000u : 0u);
            std::memcpy(bytes.data() + 24 * i, sphere, 20);
            std::memcpy(bytes.data() + 24 * i + 20, &key, 4);
        }
        pages.upload.unmap();
        auto copy = commands.beginCopyPass();
        if (!copy) return false;
        copy.upload(pages.upload, 0, pages.roots, 0, count * 24, true);
        copy.end();
        pages.uploaded = scene.pageVersion;
    }
    // The opaque pyramid is now for this frame, even when the draw cut used temporal Z.
    auto camera = drivenCamera;
    camera.vp = vp;
    const auto rows = glm::transpose(vp);
    camera.rowLength = {glm::length(glm::vec3(rows[0])), glm::length(glm::vec3(rows[1])), 0, 0};
    camera.visibility.z = pageDepthReady ? renderWidth : 0;
    camera.visibility.w = pageDepthReady ? renderHeight : 0;
    camera.cache = {count, groups, std::bit_cast<std::uint32_t>(pixels), 0};
    const auto size = (1 + groups + (count + 31) / 32) * 4;
    const gpu::StorageBufferWrite write{.buffer = pages.requests};
    auto clear = commands.beginComputePass({&write, 1});
    if (!clear) return false;
    clear.bindPipeline(pageClear);
    clear.pushUniforms(0, glm::uvec4(size / 4, 0, 0, 0));
    clear.dispatch((size / 4 + 63) / 64);
    clear.end();
    auto pass = commands.beginComputePass({&write, 1});
    if (!pass) return false;
    pass.bindPipeline(pageSelect);
    pass.pushUniforms(0, camera);
    const gpu::BufferRef reads[] = {pages.roots, drivenZ ? drivenZ : pages.roots};
    pass.bindStorageBuffers(0, reads);
    pass.dispatch((count + 63) / 64);
    pass.end();
    auto copy = commands.beginCopyPass();
    if (!copy) return false;
    copy.download(pages.requests, 0, size, free->data, 0);
    copy.end();
    free->fence = commands.completionFence();
    free->serial = frameIndex + 1;
    free->version = scene.pageVersion;
    free->mapping = pages.mapping;
    stats.clusterPagesHiZ = pageDepthReady;
    return bool(free->fence);
}

void RendererImpl::selectClusterLod(gpu::CommandBuffer& commands, SceneImpl& scene, const std::array<Plane, 5>& planes,
                                    const Occlusion& occlusion, glm::vec3 eye, glm::vec3 forward, float nearPlane,
                                    float pixels, const glm::mat4& vp) {
    refined = revealed = false;
    lodRanges.clear();
    lodWork.clear();
    lodSpans.clear();
    lodBatches.clear();
    if (!settings.clusterVisibilityBuffer ||
        (visibilityIds && (visibilityIds.desc().width != renderWidth || visibilityIds.desc().height != renderHeight)))
        visibilityIds = {};
    const std::uint64_t capBytes = settings.clusterWorkspaceBytes ? settings.clusterWorkspaceBytes : 96u << 20;
    stats.clusterWorkspaceLimit = capBytes;
    if (!settings.gpuClusterLod || !(settings.clusterLodErrorPixels > 0) || lodFailed || workspace() > capBytes) {
        releaseWorkspace();
        stats.clusterDepthReused = false;
    }
    const auto scaleOf = [&](const glm::mat4& model) { return pixels * clusterStretch(model); };
    pageDepthReady = false;
    scene.indexPages();
    if (!preparePages(scene, capBytes)) pages = {};
    if (!(settings.clusterLodErrorPixels > 0)) return;

    // The automatic budget allows three source triangles per pixel. Allocate
    // only the high-water mark, bounded even on very large render targets.
    const auto automatic =
        std::clamp<std::uint64_t>(std::uint64_t(renderWidth) * renderHeight * 36, 4u << 20, 128u << 20);
    const auto budget = settings.clusterLodBudgetBytes ? std::min(settings.clusterLodBudgetBytes, 128u << 20)
                                                       : std::uint32_t(automatic);
    stats.clusterLodBudgetBytes = budget;
    const auto limit = budget / 4;
    struct Source {
        std::uint32_t tree, indices;
    };
    std::map<const MeshEntry*, Source> sources;
    std::uint32_t words = 0, reserved = 0;
    // The exact cut is also the compatibility key for repeated instances. Comparing
    // ordered ranges protects boundaries, holes and per-instance projected errors.
    struct Cut {
        std::size_t first, count;
        std::uint32_t culled, hiZ, drawn, proxies;
    };
    auto select = [&](const Batch& b) {
        Cut cut{lodRanges.size(), 0, 0, 0, 0, 0};
        const auto& model = instanceData[b.first].model;
        const auto visit = [&](auto&& self, std::uint32_t index) -> void {
            const auto& node = b.mesh->lodNodes[index];
            const glm::vec3 center(model * glm::vec4(node.center, 1));
            const float radius = boxRadius(model, node.halfExtent);
            if (settings.clusterCulling) {
                if (!sphereVisible(planes, center, radius) || occlusion.hidden(center, radius)) {
                    cut.culled += node.fullCount / 3;
                    return;
                }
                if (lodDepth.hidden(center, radius)) {
                    cut.culled += node.fullCount / 3;
                    cut.hiZ += node.fullCount / 3;
                    return;
                }
            }
            const float ahead = glm::dot(center - eye, forward) - radius;
            if (node.left && (!node.count || ahead <= nearPlane ||
                              node.error * b.lodScale > settings.clusterLodErrorPixels * ahead)) {
                self(self, node.left);
                self(self, node.right);
                return;
            }
            cut.drawn += node.count / 3;
            if (node.left) ++cut.proxies;
            if (lodRanges.size() > cut.first && lodRanges.back().first + lodRanges.back().count == node.first)
                lodRanges.back().count += node.count;
            else
                lodRanges.push_back({node.first, node.count});
        };
        visit(visit, 0);
        cut.count = lodRanges.size() - cut.first;
        return cut;
    };
    const auto account = [&](const Batch& b, const Cut& cut) {
        const std::uint64_t n = b.count;
        stats.clusterLodInput += n * (b.mesh->indexCount / 3);
        stats.clusterLodCulled += n * cut.culled;
        stats.clusterLodHiZCulled += n * cut.hiZ;
        stats.clusterLodDrawn += n * cut.drawn;
        stats.clusterLodProxies += b.count * cut.proxies;
    };

    // Demand also runs on views with no eligible draw jobs or an overflowing draw arena.
    drivenCamera = {};
    drivenCamera.eyeNear = {eye, nearPlane};
    drivenCamera.forwardTolerance = {forward, settings.clusterLodErrorPixels};
    drivenCamera.vp = stats.clusterDepthReused ? historyVP : vp;
    const auto rows = glm::transpose(drivenCamera.vp);
    drivenCamera.rowLength = {glm::length(glm::vec3(rows[0])), glm::length(glm::vec3(rows[1])), 0, 0};
    if (settings.clusterCulling) {
        drivenCamera.visibility = {5, std::uint32_t(occlusion.count), 0, 0};
        unsigned j = 0;
        for (const auto& p : planes) drivenCamera.faces[j++] = {p.n, p.d};
        for (std::size_t w = 0; w < occlusion.count; ++w)
            for (const auto& p : occlusion.volumes[w].faces) drivenCamera.faces[j++] = {p.n, p.d};
    }
    std::uint64_t cells = 0;
    const bool ids = settings.clusterVisibilityBuffer;
    const bool refineDepth =
        !settings.clusterVisibilityBuffer && settings.clusterLodHiZ && settings.clusterCulling && support.sampledDepth;
    if (refineDepth) {
        std::uint32_t w = renderWidth, h = renderHeight;
        do {
            w = (w + 1) / 2;
            h = (h + 1) / 2;
            cells += std::uint64_t(w) * h;
        } while (w > 1 || h > 1);
    }

    // One command slot per rigid instance. Leave dynamic vertex streams and
    // custom displacement in their original pipelines, including the Z pass.
    const auto prepareDriven = [&]() -> bool {
        if (!settings.gpuDrivenClusters || !settings.gpuClusterLod || !device->caps().indexedCommandLists ||
            lodFailed || drivenFailed)
            return false;
#ifdef __EMSCRIPTEN__
        return false;
#else
        const auto make = [&](gpu::ComputePipeline& pipeline, const char* entry) {
            if (pipeline) return true;
            auto next = device->createComputePipeline({.shader = shaders::render_driven.find(entry), .name = entry});
            if (!next) {
                log::warning("render", "{} unavailable: {}", entry, next.error());
                drivenFailed = true;
                return false;
            }
            pipeline = std::move(*next);
            return true;
        };
        if (!make(drivenSelect, "driven_select_cs") || !make(drivenMeasure, "driven_measure_cs") ||
            !make(drivenScan, "driven_scan_cs") || !make(drivenPack, "driven_pack_cs") ||
            !make(drivenDepth, "driven_depth_cs") || !make(drivenReduce, "driven_reduce_cs"))
            return false;
#endif
        // A single synthetic leaf also subjects ordinary rigid meshes to
        // scene-depth occlusion. No mesh preprocessing is required for these.
        std::uint32_t spans = 0, simple = 0;
        const auto maxWords = std::uint32_t(std::min<std::uint64_t>(32u << 20, capBytes / 4));
        // A variable-size page is a tree and its contiguous source index range.
        // Mark every page before eviction so instance sort order cannot evict a later draw.
        const auto eligible = [&](const Batch& b) {
            if (!b.material || b.vertices.buffer || deformed(*b.mesh)) return false;
            const auto& m = b.material->desc;
            if (settings.clusterVisibilityBuffer && (m.surface || m.alphaCutoff > 0)) return false;
            const auto* custom = surfaces.get(m.surface);
            return !(custom && custom->shadowVertex) && !(b.mesh->lodTree && m.alphaCutoff > 0);
        };
        const auto nodeWords = [](const MeshEntry& mesh) { return mesh.lodTree ? mesh.lodTree.desc().size / 4 : 12u; };
        std::uint64_t active = 0, missing = 0;
        for (const auto& b : opaqueBatches) {
            if (!eligible(b)) continue;
            const auto id = b.meshId;
            if (id.index >= residents.size()) residents.resize(id.index + 1);
            auto& page = residents[id.index];
            if (page.lastUse == frameIndex) continue;
            if (page.generation != id.generation) {
                if (page.length) ++stats.clusterPageEvictions;
                page = {};
                missing += nodeWords(*b.mesh) + b.mesh->indices.desc().size / 4;
            } else {
                active += page.length;
            }
            page.lastUse = frameIndex;
        }
        if (active + missing > maxWords) {
            stats.clusterMemoryLimited = true;
            return false;
        }
        // Prefer useful scratch over cold geometry. Above the soft target keep
        // some slack for motion and release the least recently seen pages first.
        const auto targetWords = std::min<std::uint64_t>(maxWords, std::max(capBytes / 12, active + missing));
        std::multimap<std::uint32_t, std::uint32_t> holes;
        words = drivenBase;
        if (drivenBase + missing > std::min<std::uint64_t>(maxWords, targetWords + (1u << 20))) {
            std::vector<Resident*> live;
            std::uint64_t used = missing;
            for (auto& page : residents) {
                if (!page.length) continue;
                used += page.length;
                live.push_back(&page);
            }
            std::sort(live.begin(), live.end(), [](auto* a, auto* b) {
                return a->lastUse == b->lastUse ? a->tree < b->tree : a->lastUse < b->lastUse;
            });
            for (auto* page : live) {
                if (used <= targetWords || page->lastUse == frameIndex) break;
                used -= page->length;
                *page = {};
                ++stats.clusterPageEvictions;
            }
            std::sort(live.begin(), live.end(), [](auto* a, auto* b) { return a->tree < b->tree; });
            words = 0;
            for (auto* page : live) {
                if (!page->length) continue;
                if (page->tree > words) holes.emplace(page->tree - words, words);
                words = page->tree + page->length;
            }
            // A fragmented prefix can pin a long unused tail. Rebuild only the visible
            // pages when the largest possible append would exceed the target.
            if (words + missing > targetWords + (1u << 20) || words + missing > maxWords) {
                for (auto& page : residents) {
                    if (page.length && page.lastUse != frameIndex) ++stats.clusterPageEvictions;
                    page = {};
                }
                holes.clear();
                words = 0;
            }
            if (words != drivenBase) {
                drivenBase = words;
                packedJobs.clear();
            }
        }
        std::uint64_t total = 0;
        for (auto& b : opaqueBatches) {
            if (!eligible(b)) continue;
            auto* mesh = b.mesh;
            const bool tree = bool(mesh->lodTree);
            const auto leaves = tree ? std::uint32_t((mesh->lodNodes.size() + 1) / 2) : 1u;
            if (leaves > 512 || lodWork.size() + b.count > 65535 || spans + leaves * b.count > (8u << 20)) return false;
            const auto id = b.meshId;
            auto& src = residents[id.index];
            if (src.generation != id.generation) {
                const auto nodes = nodeWords(*mesh);
                const auto length = nodes + mesh->indices.desc().size / 4;
                auto offset = words;
                if (const auto it = holes.lower_bound(length); it != holes.end()) {
                    offset = it->second;
                    if (it->first > length) holes.emplace(it->first - length, offset + length);
                    holes.erase(it);
                } else {
                    words += length;
                }
                src = {id.generation, offset, offset + nodes, length, frameIndex};
                sources.emplace(mesh, Source{src.tree, src.indices});
                stats.clusterGeometryUploadBytes += length * 4;
                if (!tree) ++simple;
            }
            auto& out = lodBatches.emplace_back(b);
            out.adaptive = out.lodGpu = true;
            out.lodFirst = lodWork.size();
            if (tree) total += std::uint64_t(b.count) * mesh->indexCount;
            // Cutouts are drawn after the depth is kept (Batch::plant). The scale's sign tells the second look.
            const auto late = b.material->desc.alphaCutoff > 0 ? 0x80000000u : 0u;
            for (std::uint32_t i = 0; i < b.count; ++i) {
                const auto& model = instanceData[b.first + i].model;
                lodWork.push_back(
                    {model,
                     {std::bit_cast<std::uint32_t>(scaleOf(model)) | late, src.tree, src.indices, mesh->indexCount},
                     {spans, leaves, i, b.count}});
                spans += leaves;
            }
        }
        // Two passes can reserve up to twice the adaptive input. Avoid any
        // possibility of prefix sums wrapping on exceptionally large views.
        if (lodWork.empty() || total > 0x7fffffffu) return false;
        // Preserve the first cut while the refined one is being assembled.
        const auto cuts = refineDepth ? 2u : 1u;
        if (!settings.clusterLodBudgetBytes) stats.clusterLodBudgetBytes = std::min(budget * cuts, 128u << 20);
        reserved = std::uint32_t(std::min<std::uint64_t>(stats.clusterLodBudgetBytes / 4, cuts * total));
        const auto jobs = std::uint32_t(lodWork.size());
        const auto bytes = jobs * std::uint32_t(sizeof(LodJob));
        const auto upload = bytes + simple * 48 + 4;
        if (cells > (32u << 20)) return false;
        // Count actual retained capacities, including uploads and the largest pending readback.
        // Leave the immutable prefix intact and shorten scratch first. Overflow draws the
        // original index range, never a partial mesh. Avoid cycling large device-local writes.
        if (!cells) {
            if (!ids) refinedArgs = {};
            refinedRanges = {};
            drivenZ = {};
        }
        // Reserve the second list with the first, so that a camera that starts to move allocates nothing.
        const bool twice = cells && settings.clusterLodTemporalHiZ;
        if (!twice) revealedArgs = {};
        const auto drawBytes = (jobs * 7 + 1) * 4;
        const auto aux =
            pages.bytes() + std::uint64_t(std::max(capacity(lodJobs), bytes)) +
            std::max(capacity(lodTransfer), std::bit_ceil(upload)) + std::max(capacity(lodArguments), drawBytes) +
            std::max(capacity(drivenRanges), spans * 8) +
            std::max(capacity(drivenZ), std::max(1u, std::uint32_t(cells)) * 4) +
            std::max(capacity(probe.data), settings.clusterLodAdaptiveHiZ ? jobs * 48 : 0u) +
            (twice ? std::max(capacity(revealedArgs), drawBytes) : 0u) +
            (ids ? std::uint64_t(renderWidth) * renderHeight * 4 + std::max(capacity(refinedArgs), drawBytes) : 0) +
            (cells ? std::max(capacity(refinedArgs), drawBytes) + std::max(capacity(refinedRanges), spans * 8) : 0u);
        if (aux + words * 4 > capBytes) {
            stats.clusterMemoryLimited = true;
            return false;
        }
        // Keep the portable geometry while admission fails. Its contents are
        // overwritten on the next portable draw. Only now switch to the native arena.
        lodGeometry = {};
        // Quantise the ceiling as well as growth. A few new instance records
        // should not cause an almost full arena to be relocated every frame.
        const auto freeWords = std::uint32_t((capBytes - aux) / 4);
        constexpr auto bucket = 1u << 18; // 1 MiB in uints
        const auto available = freeWords >= words + bucket ? freeWords / bucket * bucket : freeWords;
        if (reserved > available - words) {
            reserved = available - words;
            stats.clusterMemoryLimited = true;
        }
        using U = gpu::BufferUsage;
        const auto ensure = [&](gpu::Buffer& buffer, U usage, std::uint32_t size, const char* name) {
            if (buffer && buffer.desc().size >= size && (buffer.desc().usage & usage) == usage) return true;
            auto next = device->createBuffer({.usage = usage, .size = size, .name = name});
            if (!next) return false;
            buffer = std::move(*next);
            return true;
        };
        // Preserve the immutable prefix on growth. A replacement buffer
        // invalidates all scratch offsets and the saved cut.
        gpu::Buffer oldArena;
        if (lodIndices && (lodIndices.desc().size < (words + reserved) * 4 || capacity(lodIndices) > available * 4 ||
                           (lodIndices.desc().usage & U::ComputeStorageRead) != U::ComputeStorageRead))
            oldArena = std::move(lodIndices);
        const auto required = words + reserved;
        // Allow small views to stay small. A growing scene gets at most 25% spare capacity.
        const auto growth = std::min(required / 4, 2u << 20);
        const auto arenaWords = oldArena ? std::min(available, required + growth) : required;
        if (!ensure(lodIndices, U::Index | U::ComputeStorageWrite | U::ComputeStorageRead, arenaWords * 4,
                    "scene indices and scratch") ||
            !ensure(lodJobs, U::ComputeStorageRead, bytes, "scene instances") ||
            !ensure(lodArguments, U::Indirect | U::ComputeStorageWrite, (jobs * 7 + 1) * 4, "scene draws") ||
            ((cells || ids) &&
             !ensure(refinedArgs, U::Indirect | U::ComputeStorageWrite, (jobs * 7 + 1) * 4, "refined draws")) ||
            (cells &&
             !ensure(refinedRanges, U::ComputeStorageRead | U::ComputeStorageWrite, spans * 8, "refined cuts")) ||
            (twice && !ensure(revealedArgs, U::Indirect | U::ComputeStorageWrite, drawBytes, "revealed draws")) ||
            !ensure(drivenRanges, U::ComputeStorageRead | U::ComputeStorageWrite, spans * 8, "scene cuts") ||
            !ensure(drivenZ, U::ComputeStorageRead | U::ComputeStorageWrite, std::max(1u, std::uint32_t(cells)) * 4,
                    "scene Hi-Z"))
            return false;
        if (ids && !prepareOwners()) return false;
        stats.clusterLodReservedBytes = reserved * 4;
        stats.clusterResidentBytes = words * 4;
        if (!sources.empty()) packedJobs.clear(); // a hole can be refilled at an identical offset
        // The baseline shader only reads the current eye, tolerance and
        // clipping planes. Jittered projection and depth are refinement inputs.
        const bool same = !oldArena && words == drivenBase && reserved == packedBudget && packedJobs.size() == jobs &&
                          packedCamera.eyeNear == drivenCamera.eyeNear &&
                          packedCamera.forwardTolerance == drivenCamera.forwardTolerance &&
                          packedCamera.visibility == drivenCamera.visibility &&
                          !std::memcmp(packedCamera.faces, drivenCamera.faces, sizeof(drivenCamera.faces)) &&
                          !std::memcmp(packedJobs.data(), lodWork.data(), bytes);
        stats.clusterCutReused = same;
        if (!same) {
            if (!lodTransfer || lodTransfer.desc().size < upload) {
                auto next = device->createTransferBuffer({.size = std::bit_ceil(upload), .name = "scene job upload"});
                if (!next) return false;
                lodTransfer = std::move(*next);
            }
            auto mapped = lodTransfer.map(true);
            if (mapped.empty()) return false;
            std::memcpy(mapped.data(), lodWork.data(), bytes);
            std::uint32_t offset = bytes;
            for (const auto& [mesh, src] : sources) {
                if (mesh->lodTree) continue;
                const glm::vec4 bounds[] = {{mesh->center, 0}, {mesh->halfExtent, 0}};
                const glm::uvec4 links{0, mesh->indexCount, 0, 0};
                std::memcpy(mapped.data() + offset, bounds, 32);
                std::memcpy(mapped.data() + offset + 32, &links, 16);
                offset += 48;
            }
            std::memset(mapped.data() + offset, 0, 4);
            lodTransfer.unmap();
            auto copy = commands.beginCopyPass();
            if (!copy) return false;
            copy.upload(lodTransfer, 0, lodJobs, 0, bytes, true);
            // With identical source offsets and job boundaries, each leaf
            // can compare its last span even when the camera or model moves.
            const bool incremental =
                !oldArena && words == drivenBase && packedJobs.size() == jobs &&
                std::equal(packedJobs.begin(), packedJobs.end(), lodWork.begin(), [](const LodJob& a, const LodJob& b) {
                    return a.output == b.output && a.source.y == b.source.y && a.source.z == b.source.z;
                });
            drivenCamera.cache.x = incremental ? 1u : 0u;
            copy.upload(lodTransfer, offset, lodArguments, jobs * 28, 4, !incremental);
            offset = bytes;
            if (oldArena && drivenBase) copy.copy(oldArena, 0, lodIndices, 0, drivenBase * 4);
            for (const auto& [mesh, src] : sources) {
                if (mesh->lodTree)
                    copy.copy(mesh->lodTree, 0, lodIndices, src.tree * 4, mesh->lodTree.desc().size);
                else {
                    copy.upload(lodTransfer, offset, lodIndices, src.tree * 4, 48);
                    offset += 48;
                }
                copy.copy(mesh->indices, 0, lodIndices, src.indices * 4, mesh->indices.desc().size);
            }
            copy.end();

            drivenBase = words;
            if (!encodeDriven(commands, DrivenCut::Baseline, !stats.clusterDepthReused)) return false;
            packedCamera = drivenCamera;
            packedBudget = reserved;
            packedJobs = lodWork;
        } else if (!stats.clusterDepthReused) {
            drivenReady = commands.prepareIndexedList(lodArguments, lodIndices, jobs);
        }
        if (stats.clusterDepthReused) {
            drivenCamera.visibility.z = renderWidth;
            drivenCamera.visibility.w = renderHeight;
            drivenCamera.rowLength.w = 1.f;
            // From a still eye the old depth is exact away from the casters that changed. From a moving one it is a
            // prediction that the second look completes, so nothing has to be kept here for safety.
            for (int i = 0; i < 4 && !lookAgain; ++i) {
                drivenCamera.dirty[i] = dirtyRows[i];
                if (dirtyRows[i] != glm::uvec4(0)) drivenCamera.rowLength.z = 1.f;
            }
            if (!encodeDriven(commands, DrivenCut::Refined)) return false;
        }
        stats.clusterLodCommands = jobs;
        std::size_t next = 0;
        for (auto& b : opaqueBatches) {
            if (next >= lodBatches.size() || lodBatches[next].first != b.first) continue;
            b = lodBatches[next++];
            if (!b.mesh->lodTree) continue;
            ++stats.clusterLodGpuDraws;
            ++stats.clusterLodDraws;
            stats.clusterLodGpuInput += std::uint64_t(b.mesh->indexCount / 3) * b.count;
            if (settings.clusterLodAudit) {
                auto one = b;
                one.count = 1;
                for (std::uint32_t i = 0; i < b.count; ++i) {
                    one.first = b.first + i;
                    one.lodScale = scaleOf(instanceData[one.first].model);
                    account(one, select(one));
                    lodRanges.clear();
                }
            }
        }
        return true;
    };
    if (prepareDriven()) return;
    // Keep requests and in-flight readbacks alive independently of the draw arena.
    // Page feedback can still own a depth pyramid during a portable draw.
    // It does not imply a native draw arena that needs to be discarded.
    if (drivenBase || drivenRanges || probe.data || visibilityIds ||
        (lodIndices &&
         (lodIndices.desc().usage & gpu::BufferUsage::ComputeStorageRead) == gpu::BufferUsage::ComputeStorageRead))
        releaseDrawWorkspace();
    stats.clusterDepthReused = false;
    const auto depthBytes = cells * 4;
    if (!pages.roots || !drivenDepth || !drivenReduce || !cells || cells > (32u << 20) ||
        pages.bytes() + depthBytes > capBytes) {
        drivenZ = {};
    } else if (capacity(drivenZ) != depthBytes) {
        using U = gpu::BufferUsage;
        drivenZ = {};
        auto z = device->createBuffer({.usage = U::ComputeStorageRead | U::ComputeStorageWrite,
                                       .size = std::uint32_t(depthBytes),
                                       .name = "page depth"});
        if (z) drivenZ = std::move(*z);
    }
    resetArena();
    refined = false;
    sources.clear();
    lodWork.clear();
    lodBatches.clear();
    words = reserved = 0;
    drivenRanges = {};
    stats.clusterLodReservedBytes = 0;
    stats.clusterResidentBytes = stats.clusterGeometryUploadBytes = 0;
    stats.clusterLodBudgetBytes = budget;

    // A group reserves at most one full source range, independent of its instance
    // count. A mesh's tree and index buffer appear only once in the input arena.
    const auto schedule = [&](Batch& b, const Cut* shared) {
        const auto capacity = shared ? shared->drawn * 3 : b.mesh->indexCount;
        if (!capacity || (shared && lodSpans.size() + shared->count > (1u << 20))) return false;
        if (!settings.gpuClusterLod || lodFailed || !b.mesh->lodTree || capacity > limit - reserved ||
            lodWork.size() >= 65535)
            return false;
        auto found = sources.find(b.mesh);
        if (found == sources.end()) {
            const auto treeWords = b.mesh->lodTree.desc().size / 4;
            const auto indexWords = b.mesh->indices.desc().size / 4;
            if (std::uint64_t(words) + treeWords + indexWords > (32u << 20)) return false;
            found = sources.emplace(b.mesh, Source{words, words + treeWords}).first;
            words += treeWords + indexWords;
        }
        const auto& src = found->second;
        b.lodGpu = true;
        b.lodFirst = lodWork.size();
        const auto leaves = std::uint32_t((b.mesh->lodNodes.size() + 1) / 2);
        lodWork.push_back({instanceData[b.first].model,
                           {std::bit_cast<std::uint32_t>(b.lodScale), src.tree, src.indices, b.count},
                           {reserved, std::uint32_t(b.lodFirst), leaves, 0}});
        if (shared) {
            // The CPU already compared these cuts. Reuse the exact spans to avoid
            // evaluating a representative twice at a floating-point boundary.
            auto& out = lodWork.back().output;
            out.z = std::uint32_t(shared->count);
            out.w = std::uint32_t(lodSpans.size() + 1);
            for (std::size_t k = 0; k < shared->count; ++k) {
                const auto& range = lodRanges[shared->first + k];
                lodSpans.emplace_back(range.first, range.count, 0, 0);
            }
            stats.clusterLodSharedInput += std::uint64_t(b.mesh->indexCount / 3) * b.count;
        }
        reserved += capacity;
        return true;
    };
    for (const auto& original : opaqueBatches) {
        const auto* custom = original.material ? surfaces.get(original.material->desc.surface) : nullptr;
        if (original.mesh->lodNodes.empty() || !original.material || original.material->desc.alphaCutoff > 0 ||
            original.vertices.buffer || (custom && custom->shadowVertex)) {
            lodBatches.push_back(original);
            continue;
        }
        const auto end = original.first + original.count;
        for (auto first = original.first; first < end;) {
            auto& b = lodBatches.emplace_back(original);
            b.first = first;
            b.count = 1;
            b.adaptive = true;
            b.lodScale = scaleOf(instanceData[first].model);
            const bool repeated = first + 1 < end;
            Cut cut{};
            if (repeated) {
                cut = select(b);
                while (first + b.count < end) {
                    auto candidate = b;
                    candidate.first += b.count;
                    candidate.lodScale = scaleOf(instanceData[candidate.first].model);
                    const auto other = select(candidate);
                    const bool same = cut.count == other.count && cut.culled == other.culled && cut.hiZ == other.hiZ &&
                                      std::equal(lodRanges.begin() + cut.first, lodRanges.begin() + other.first,
                                                 lodRanges.begin() + other.first);
                    lodRanges.resize(other.first);
                    if (!same) break;
                    ++b.count;
                }
                stats.clusterLodShared += b.count - 1;
            }
            first += b.count;
            if (schedule(b, b.count > 1 ? &cut : nullptr)) {
                if (settings.clusterLodAudit) account(b, repeated ? cut : select(b));
                if (repeated) lodRanges.resize(cut.first);
            } else {
                if (!repeated) cut = select(b);
                account(b, cut);
                b.lodFirst = cut.first;
                b.lodCount = cut.count;
                stats.clusterLodDraws += std::uint32_t(cut.count);
            }
        }
    }
    opaqueBatches.swap(lodBatches);
    if (lodWork.empty()) return;
    const auto dispatch = [&]() -> bool {
        if (!lodPipeline) {
            auto pipeline = device->createComputePipeline(
                {.shader = shaders::render_cluster_lod.find("cluster_lod_cs"), .name = "cluster LOD"});
            if (!pipeline) {
                log::warning("render", "cluster LOD: {}; using CPU", pipeline.error());
                lodFailed = true;
                return false;
            }
            lodPipeline = std::move(*pipeline);
        }
        const auto ensure = [&](gpu::Buffer& buffer, gpu::BufferUsage usage, std::uint32_t bytes, const char* name) {
            const auto cap = (&buffer == &lodIndices) ? budget : (128u << 20);
            if (buffer && buffer.desc().size >= bytes && buffer.desc().size <= cap) return true;
            auto next =
                device->createBuffer({.usage = usage, .size = std::min(cap, std::bit_ceil(bytes)), .name = name});
            if (!next) {
                log::warning("render", "cluster LOD: {}; using CPU", next.error());
                lodFailed = true;
                return false;
            }
            buffer = std::move(*next);
            return true;
        };
        using U = gpu::BufferUsage;
        const auto count = std::uint32_t(lodWork.size());
        const auto headerBytes = std::uint32_t(count * sizeof(LodJob));
        const auto jobBytes = headerBytes + std::uint32_t(lodSpans.size() * sizeof(glm::uvec4));
        const auto bytes =
            jobBytes + (lodDepth.valid ? std::uint32_t((sizeof(lodDepth.z) + 15) & ~std::size_t(15)) : 0u);
        const auto planned = [&](const auto& buffer, std::uint32_t size, std::uint32_t limitBytes = 128u << 20) {
            return std::max(capacity(buffer), std::min(limitBytes, std::bit_ceil(size)));
        };
        if (std::uint64_t(planned(lodIndices, reserved * 4, budget)) + planned(lodArguments, count * 20) +
                planned(lodGeometry, words * 4) + planned(lodJobs, bytes) + planned(lodTransfer, bytes) +
                pages.bytes() + capacity(drivenZ) >
            capBytes) {
            stats.clusterMemoryLimited = true;
            releaseDrawWorkspace();
            return false;
        }
        if (!ensure(lodIndices, U::Index | U::ComputeStorageWrite, reserved * 4, "compact LOD indices") ||
            !ensure(lodArguments, U::Indirect | U::ComputeStorageWrite, count * 20, "cluster LOD arguments") ||
            !ensure(lodGeometry, U::ComputeStorageRead, words * 4, "cluster LOD geometry") ||
            !ensure(lodJobs, U::ComputeStorageRead, bytes, "cluster LOD jobs"))
            return false;
        if (!lodTransfer || lodTransfer.desc().size < bytes) {
            auto next = device->createTransferBuffer({.size = std::bit_ceil(bytes), .name = "cluster LOD upload"});
            if (!next) return false;
            lodTransfer = std::move(*next);
        }
        for (auto& job : lodWork)
            if (job.output.w) job.output.w += headerBytes / 16;
        auto mapped = lodTransfer.map(true);
        if (mapped.empty()) return false;
        std::memcpy(mapped.data(), lodWork.data(), headerBytes);
        if (!lodSpans.empty()) std::memcpy(mapped.data() + headerBytes, lodSpans.data(), jobBytes - headerBytes);
        if (lodDepth.valid) {
            std::memset(mapped.data() + jobBytes, 0, bytes - jobBytes);
            std::memcpy(mapped.data() + jobBytes, lodDepth.z.data(), sizeof(lodDepth.z));
        }
        lodTransfer.unmap();
        {
            auto copy = commands.beginCopyPass();
            if (!copy) return false;
            copy.upload(lodTransfer, 0, lodJobs, 0, bytes, true);
            bool cycle = true;
            for (const auto& [mesh, src] : sources) {
                copy.copy(mesh->lodTree, 0, lodGeometry, src.tree * 4, mesh->lodTree.desc().size, cycle);
                cycle = false;
                copy.copy(mesh->indices, 0, lodGeometry, src.indices * 4, mesh->indices.desc().size);
            }
            copy.end();
        }
        const gpu::StorageBufferWrite writes[] = {{.buffer = lodIndices, .cycle = true},
                                                  {.buffer = lodArguments, .cycle = true}};
        auto pass = commands.beginComputePass(writes);
        if (!pass) return false;
        pass.bindPipeline(lodPipeline);
        LodCamera camera{};
        camera.eyeNear = {eye, nearPlane};
        camera.forwardTolerance = {forward, settings.clusterLodErrorPixels};
        camera.visibility = {0, 0, 0, 0};
        if (settings.clusterCulling) {
            camera.visibility = {5, std::uint32_t(occlusion.count), 0, 0};
            unsigned j = 0;
            for (const auto& p : planes) camera.faces[j++] = {p.n, p.d};
            for (std::size_t w = 0; w < occlusion.count; ++w)
                for (const auto& p : occlusion.volumes[w].faces) camera.faces[j++] = {p.n, p.d};
            if (lodDepth.valid) {
                camera.vp = lodDepth.vp;
                camera.rowLength = {lodDepth.rowLength, 0, 0};
                camera.visibility.w = ClusterDepth::side;
            }
        }
        camera.visibility.z = jobBytes / 16;
        pass.pushUniforms(0, camera);
        const gpu::BufferRef reads[] = {lodJobs, lodGeometry};
        pass.bindStorageBuffers(0, reads);
        pass.dispatch(count);
        ++stats.clusterLodDispatches;
        stats.clusterLodReservedBytes = reserved * 4;
        return true;
    };
    const bool ready = dispatch();
    if (!ready) stats.clusterLodSharedInput = 0;
    for (auto& b : opaqueBatches) {
        if (!b.lodGpu) continue;
        if (ready) {
            ++stats.clusterLodGpuDraws;
            ++stats.clusterLodDraws;
            stats.clusterLodGpuInput += std::uint64_t(b.mesh->indexCount / 3) * b.count;
        } else {
            b.lodGpu = false;
            const auto cut = select(b);
            if (!settings.clusterLodAudit) account(b, cut);
            b.lodFirst = cut.first;
            b.lodCount = cut.count;
            stats.clusterLodDraws += std::uint32_t(cut.count);
        }
    }
}

// Dispatch one work item per group. No CPU readback or previous-frame visibility state.
void RendererImpl::cullClusters(gpu::CommandBuffer& commands, const glm::mat4& camera, const Cascades& shadow) {
    if (!settings.clusterCulling || !settings.gpuClusterCulling || !device->caps().computeShaders ||
        !device->caps().indirectDraw || clusterFailed) {
        clusterDraws = {};
        return;
    }
    if (!clusterPipeline) {
        auto p = device->createComputePipeline(
            {.shader = shaders::render_clusters.find("clusters_cs"), .name = "render cluster culling"});
        if (!p) {
            log::warning("render", "cluster culling: {}; using CPU", p.error());
            clusterFailed = true;
            return;
        }
        clusterPipeline = std::move(*p);
    }
    struct Job {
        Batch* batch;
        const glm::mat4* projection;
    };
    constexpr std::uint32_t stride = 20; // indexed indirect arguments
    constexpr std::uint32_t limit = 1u << 20;
    std::uint32_t count = 0;
    std::vector<Job> jobs;
    auto collect = [&](std::vector<Batch>& batches, const glm::mat4& vp, bool sun) {
        for (auto& batch : batches) {
            if (batch.lodGpu || batch.count != 1 || !batch.mesh->clusterBounds ||
                batch.mesh->clusters.size() > limit - count)
                continue;
            const auto* surface = batch.material ? surfaces.get(batch.material->desc.surface) : nullptr;
            if (sun ? batch.pipeline != &shadowPipeline : (surface && surface->shadowVertex)) continue;
            jobs.push_back({&batch, &vp});
            count += std::uint32_t(batch.mesh->clusters.size());
        }
    };
    collect(opaqueBatches, camera, false);
    for (int c = 0; c < shadow.count; ++c)
        collect(shadowBatches[std::size_t(c)], shadow.viewProj[std::size_t(c)], true);
    if (!count) return;
    if (!clusterDraws || clusterDraws.desc().size < count * stride) {
        auto b = device->createBuffer({.usage = gpu::BufferUsage::Indirect | gpu::BufferUsage::ComputeStorageWrite,
                                       .size = std::bit_ceil(count) * stride,
                                       .name = "render cluster draws"});
        if (!b) {
            clusterFailed = true;
            log::warning("render", "cluster arguments: {}; using CPU", b.error());
            return;
        }
        clusterDraws = std::move(*b);
    }
    const gpu::StorageBufferWrite write{.buffer = clusterDraws, .cycle = true};
    auto pass = commands.beginComputePass({&write, 1});
    if (!pass) return;
    pass.bindPipeline(clusterPipeline);
    for (const auto& job : jobs) {
        auto& batch = *job.batch;
        const gpu::BufferRef bounds(batch.mesh->clusterBounds);
        const auto n = std::uint32_t(batch.mesh->clusters.size());
        batch.indirect = 1 + stats.gpuClusters * stride;
        struct Params {
            glm::mat4 clip;
            glm::uvec4 range;
        };
        pass.bindStorageBuffers(0, {&bounds, 1});
        pass.pushUniforms(0, Params{*job.projection * instanceData[batch.first].model, {stats.gpuClusters, n, 0, 0}});
        pass.dispatch((n + 63) / 64);
        stats.gpuClusters += n;
    }
}

// Share animated vertices only when the camera and/or several cascades draw the same source mesh.
// A shadow proxy has different topology and always evaluates its own vertex shader.
void RendererImpl::deformSurfaces(const SceneImpl& scene, gpu::CommandBuffer& commands,
                                  const shader::FrameUniforms& frame) {
    surfaceOffsets.clear();
    const auto budget = std::min(settings.surfaceVertexBudget, 2u * 1024 * 1024);
    if (!budget || !device->caps().computeShaders) {
        surfaceVertices = {};
        return;
    }
    const auto slots = scene.instances.capacity();
    surfaceUses.assign(slots, 0);
    for (const auto& item : opaque) ++surfaceUses[item.slot];
    for (const auto& list : shadowItems)
        for (const auto& item : list)
            if (!item.proxy) ++surfaceUses[item.slot];
    struct Job {
        const gpu::ComputePipeline* pipeline;
        const MeshEntry* mesh;
        std::uint32_t slot, offset;
    };
    std::vector<Job> jobs;
    std::uint32_t used = 0;
    for (int n = kMaxCascades + 1; n >= 2; --n) {
        for (std::uint32_t i = 0; i < slots; ++i) {
            if (surfaceUses[i] != n) continue;
            const auto& desc = scene.instances.slot(i)->desc;
            const auto* surf = surfaces.get(scene.materials.get(desc.material)->desc.surface);
            if (!surf || !surf->deform) continue;
            const auto* mesh = scene.meshes.get(desc.mesh);
            if (deformed(*mesh) || mesh->vertexCount > budget - used ||
                (mesh->vertices.desc().usage & gpu::BufferUsage::ComputeStorageRead) == gpu::BufferUsage::None)
                continue;
            jobs.push_back({&surf->deform, mesh, i, used});
            used += mesh->vertexCount;
        }
    }
    if (!used) return;
    const auto bytes = budget * std::uint32_t(sizeof(Vertex));
    if (!surfaceVertices || surfaceVertices.desc().size != bytes) {
        auto buffer = device->createBuffer({.usage = gpu::BufferUsage::Vertex | gpu::BufferUsage::ComputeStorageWrite,
                                            .size = bytes,
                                            .name = "render shared surface vertices"});
        if (!buffer) {
            log::warning("render", "surface vertices: {}; using vertex shaders", buffer.error());
            return;
        }
        surfaceVertices = std::move(*buffer);
    }
    const gpu::StorageBufferWrite write{.buffer = surfaceVertices, .cycle = true};
    auto pass = commands.beginComputePass({&write, 1});
    if (!pass) return;
    surfaceOffsets.assign(slots, kNotSkinned);
    for (const Job& job : jobs) {
        const auto& d = scene.instances.slot(job.slot)->desc;
        const gpu::BufferRef rest(job.mesh->vertices);
        pass.bindPipeline(*job.pipeline);
        pass.bindStorageBuffers(0, {&rest, 1});
        pass.pushUniforms(0, frame);
        struct Params {
            shader::InstanceData instance;
            glm::uvec4 range;
        };
        pass.pushUniforms(1, Params{{d.transform, normalMatrices[job.slot], d.color, d.custom},
                                    {job.mesh->vertexCount, job.offset, 0, 0}});
        pass.dispatch((job.mesh->vertexCount + 63) / 64);
        surfaceOffsets[job.slot] = job.offset;
    }
    stats.sharedSurfaceVertices = used;
}

// Sorted items -> instance data and batches of equal pipeline, material and mesh.
void RendererImpl::buildBatches(const SceneImpl& scene, std::vector<Item>& items, std::vector<Batch>& batches) {
    batches.clear();
    for (const Item& item : items) {
        const InstanceEntry& inst = *scene.instances.slot(item.slot);
        const MeshEntry* mesh = scene.meshes.get(item.proxy ? item.proxy : inst.desc.mesh);
        const MaterialEntry* material = item.material ? scene.materials.get(inst.desc.material) : nullptr;
        const bool shared = !item.proxy && !surfaceOffsets.empty() && surfaceOffsets[item.slot] != kNotSkinned;
        const bool fixed =
            settings.cacheStaticShadows && item.pipeline == &shadowPipeline && !inst.moved && !deformed(*mesh);
        const auto skinnedVb =
            shared ? gpu::BufferBinding{surfaceVertices, surfaceOffsets[item.slot] * std::uint32_t(sizeof(Vertex))}
                   : skinnedVerticesOf(item.slot);
        Batch* last = batches.empty() ? nullptr : &batches.back();
        if (!last || last->pipeline != item.pipeline || last->mesh != mesh || last->material != material ||
            skinnedVb.buffer || last->vertices.buffer || last->fixedShadow != fixed || last->depth != item.depth ||
            last->near != item.near)
            last = &batches.emplace_back(Batch{item.pipeline,
                                               mesh,
                                               material,
                                               std::uint32_t(instanceData.size()),
                                               0,
                                               skinnedVb,
                                               {},
                                               item.depth,
                                               item.depthMaterial,
                                               shared,
                                               fixed});
        last->meshId = item.proxy ? item.proxy : inst.desc.mesh;
        last->near = item.near;
        last->count++;
        instanceData.push_back({inst.desc.transform, normalMatrices[item.slot], inst.desc.color, inst.desc.custom});
    }
}

// The camera's filter of the materials' textures, made again when the settings or the scale ask for another one.
void RendererImpl::updateSurfaceSampler(float scale) {
    gpu::SamplerDesc want{.name = "render surface"};
    if (settings.textureFilter == TextureFilter::Bilinear) want.mipmapMode = gpu::MipmapMode::Nearest;
    if (settings.textureFilter == TextureFilter::Anisotropic)
        want.maxAnisotropy = std::floor(std::clamp(settings.textureAnisotropy, 1.0f, 16.0f));
    float bias = std::clamp(settings.textureMipBias, -4.0f, 4.0f);
    if (settings.textureUpscaleBias && scale < 1.0f &&
        (effects.upscaling == Upscaling::Temporal || effects.upscaling == Upscaling::TemporalDenoised))
        bias += std::log2(scale);
    surfaceBias = std::round(bias * 16.0f) / 16.0f; // a governor moves the scale in small steps
    if (device->caps().samplerLodBias) want.mipLodBias = surfaceBias;
    if (!surfaceSampler || want.mipmapMode != surfaceFilter.mipmapMode ||
        want.maxAnisotropy != surfaceFilter.maxAnisotropy || want.mipLodBias != surfaceFilter.mipLodBias) {
        surfaceFilter = want; // also when it fails: logged once, not every frame
        if (Result<gpu::Sampler> made = device->createSampler(want))
            surfaceSampler = std::move(*made);
        else
            log::error("render", "texture filter: {}; the last one stays", made.error());
    }
    stats.textureAnisotropy = surfaceFilter.maxAnisotropy;
    stats.textureMipBias = surfaceFilter.mipLodBias;
}

void RendererImpl::bindMaterial(gpu::RenderPass& pass, const SceneImpl& scene, const MaterialEntry& material,
                                bool shadowPass, bool localMap, const WaterRenderer::SlopeMap& slopes,
                                const WaterRenderer::SlopeMap& waterLight) {
    const MaterialDesc& m = material.desc;
    shader::MaterialUniforms u{};
    u.baseColor = m.baseColor;
    const bool dithered = shadowPass && shadowModeOf(m) == ShadowMode::Translucent &&
                          (localMap || effects.translucentShadows == TranslucentShadows::Dithered);
    const float softness =
        !shadowPass && depthCopied && m.blend != BlendMode::Opaque ? std::max(m.softness, 0.0f) : 0.0f;
    u.emissive = glm::vec4(m.emissive, dithered ? 1.0f : softness);
    std::array<gpu::TextureSamplerBinding, 4> bindings{};
    const gpu::Sampler& sampler = shadowPass || !surfaceSampler ? materialSampler : surfaceSampler;
    std::uint32_t mask = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        const TextureEntry* t = scene.textures.get(m.textures[i]);
        const bool bound = t && t->texture; // an empty texture (still loading) samples as unset
        bindings[i] = {bound ? gpu::TextureRef(t->texture) : gpu::TextureRef(white), sampler};
        if (bound) mask |= 1u << i;
    }
    if (!shadowPass && m.blend == BlendMode::AlphaBlend && m.clearCoat > 0.f && m.paneOpacity > 0.f)
        mask |= std::uint32_t(std::round(std::min(m.paneOpacity * 255.f, 254.f))) << 4;
    u.surface = glm::vec4(m.roughness, m.metallic, m.alphaCutoff, float(mask));
    for (std::size_t i = 0; i < 4; ++i) u.params[i] = m.params[i];
    const bool lit = m.waterLight && waterLight.mapping.x > 0.0f;
    if (m.waterLight) {
        u.params[3] = waterLight.mapping;
        if (lit)
            bindings[3] = waterLight.binding;
        else
            bindings[3] = {gpu::TextureRef(white), sampler};
        u.surface.w = float(mask & ~8u);
    } else if (m.waterSlopes) {
        u.params[3] = slopes.mapping;
        if (slopes.mapping.x > 0.f) {
            bindings[3] = slopes.binding;
            u.surface.w = float(mask | 8u);
        }
    }
    u.shading =
        glm::vec4(std::clamp(m.anisotropy, 0.0f, 1.0f), std::cos(m.anisotropyRotation), std::sin(m.anisotropyRotation),
                  material.light == 0      ? 0.0f
                  : material.lightTwoSided ? 2.0f
                                           : 1.0f);
    u.weather = glm::vec4(std::clamp(m.wetness, 0.0f, 1.0f), std::clamp(m.puddles, 0.0f, 1.0f), m.water ? 1.0f : 0.0f,
                          m.water ? 0.0f : std::clamp(m.snow, 0.0f, 1.0f));
    u.coat = glm::vec4(std::clamp(m.clearCoat, 0.0f, 1.0f), std::clamp(m.clearCoatRoughness, 0.03f, 1.0f),
                       std::clamp(m.clearCoatReflectance, 0.0f, 1.0f),
                       // Over 0.5: the light waves throw on it. -1 and 2: additive (SurfaceEntries.hlsli).
                       m.blend == BlendMode::Additive ? (lit ? 2.0f : -1.0f) : (lit ? 1.0f : 0.0f));
    pass.pushUniforms(kFragment, 2, u);
    pass.bindSamplers(kFragment, 1, bindings);
}

void RendererImpl::render(SceneImpl& scene, const View& view, gpu::CommandBuffer& commands,
                          const gpu::TextureRef& target, const gpu::DisplayOutput& output) {
    stats = {};
    const bool hadHistory = historyReady;
    historyReady = false; // including early exits, failed passes and disabled frames
    stats.pipelines = pipelineCount;
    const std::uint32_t ow = target.desc.width, oh = target.desc.height;
    if (!commands || !target || ow == 0 || oh == 0) return;
    bool hdrOut = output.composition == gpu::SwapchainComposition::HdrExtendedLinear;
    if ((output.composition == gpu::SwapchainComposition::Hdr10 ||
         (hdrOut && target.desc.format != TextureFormat::Rgba16Float)) &&
        !hdrOutputLogged) {
        log::warning("render", "{} output into {} is not supported: SDR values",
                     gpu::swapchainCompositionName(output.composition), gpu::formatInfo(target.desc.format).name);
        hdrOutputLogged = true;
    }
    hdrOut = hdrOut && target.desc.format == TextureFormat::Rgba16Float;
    const float scale = std::clamp(settings.renderScale, 0.25f, 1.0f);
    const auto rw = std::max(1u, std::uint32_t(std::lround(float(ow) * scale)));
    const auto rh = std::max(1u, std::uint32_t(std::lround(float(oh) * scale)));
    const bool sizeChanged = rw != renderWidth || rh != renderHeight;
    const TextureFormat ldrTarget = hdrOut ? TextureFormat::Rgba16Float : ldrFormat;
    if (!ensureTargets(rw, rh, ow, oh, ldrTarget)) {
        const ActiveEffects before = effects;
        applySettings(); // an upscaler that could not be made: bilinear
        if (effects == before || !ensureTargets(rw, rh, ow, oh, ldrTarget)) return;
    }
    stats.renderWidth = rw;
    stats.renderHeight = rh;
    updateSurfaceSampler(scale);
    // taa: the jittered projection and motion vectors; resolved by TAA or by the temporal upscaler.
    const bool taa = effects.antiAliasing == AntiAliasing::Taa;
    const bool upscaling = effects.upscaling != Upscaling::Bilinear;
    const bool taaResolve =
        taa && effects.upscaling != Upscaling::Temporal && effects.upscaling != Upscaling::TemporalDenoised;
    const bool fxaa = effects.antiAliasing == AntiAliasing::Fxaa;
    // Motion vectors: for TAA or the temporal upscaler, or for the temporal ray denoiser (drawn after the prepass).
    bool rayTemporal = rayVelocity() && velocity;
    const bool motion = (taa || rayTemporal || screenProbes()) && velocity;
    // The image after anti-aliasing and upscaling.
    const std::uint32_t iw = upscaling ? ow : rw, ih = upscaling ? oh : rh;
    commands.pushDebugGroup("quench render");

    // ---- Camera
    const float aspect = float(rw) / float(rh);
    const glm::mat4 proj = reversedPerspective(view.fovY, aspect, view.nearPlane);
    const glm::mat4 invView = glm::inverse(view.view);
    const glm::vec3 cameraPos(invView[3]);
    const glm::vec3 cameraFwd = -glm::normalize(glm::vec3(invView[2]));
    const bool cut = view.cut || !prevValid || sizeChanged || glm::length(cameraPos - prevCameraPos) > 6.0f ||
                     glm::dot(cameraFwd, prevCameraFwd) < 0.9f;
    if (cut) sequenceIndex = 0;
    glm::mat4 projJ = proj;
    if (taa) {
        const glm::vec2 j = subpixelJitter(sequenceIndex);
        projJ[2][0] += j.x * 2.0f / float(rw);
        projJ[2][1] += j.y * 2.0f / float(rh);
    } else if (effects.pathTracer) {
        // Each sample of the path tracer's mean goes through another point of the pixels (Halton 2, 3).
        const auto halton = [](std::uint32_t i, std::uint32_t base) {
            float f = 1.0f, r = 0.0f;
            for (++i; i > 0; i /= base) r += (f /= float(base)) * float(i % base);
            return r - 0.5f;
        };
        projJ[2][0] += halton(pathTracer.samples(), 2) * 2.0f / float(rw);
        projJ[2][1] += halton(pathTracer.samples(), 3) * 2.0f / float(rh);
    }
    const glm::mat4 viewProjStable = proj * view.view;

    shader::FrameUniforms fu{};
    fu.viewProj = projJ * view.view;
    fu.invViewProj = glm::inverse(fu.viewProj);
    fu.viewProjStable = viewProjStable;
    fu.prevViewProj = cut ? viewProjStable : prevViewProj;
    fu.view = view.view;
    fu.cameraPos = glm::vec4(cameraPos, float(view.time));
    fu.cameraFwd = glm::vec4(cameraFwd, view.nearPlane);
    fu.screen = glm::vec4(float(rw), float(rh), 1.0f / float(rw), 1.0f / float(rh));

    // ---- Environment and lights
    const Environment& env = scene.environment;
    if ((env.starIntensity > 0.f || env.moonDisc) && !starsTried) {
        starsTried = true;
        auto atlas = makeStars(*device);
        if (atlas)
            stars = std::move(*atlas);
        else
            log::warning("render", "stars unavailable: {}", atlas.error());
    }
    const auto& starMap = stars ? stars : white;
    fu.skyZenith = glm::vec4(env.skyZenith, stars ? std::max(0.f, env.starIntensity) : 0.f);
    const glm::vec3 twilight = glm::max(env.twilight, glm::vec3(0.0f));
    fu.skyHorizon = glm::vec4(env.skyHorizon, twilight.r);
    fu.skyGround = glm::vec4(env.skyGround, std::clamp(env.atmosphere, 0.0f, 1.0f));
    fu.sunGlow = glm::vec4(env.sunGlow, env.moonDisc ? 1.f : 0.f);
    fu.skyAmbient = glm::vec4(env.skyAmbient, twilight.g);
    fu.groundAmbient = glm::vec4(env.groundAmbient, twilight.b);
    fu.fogParams = glm::vec4(std::max(env.fogDensity, 0.0f), std::max(env.fogFalloff, 0.0f), env.fogBaseHeight,
                             std::clamp(env.fogSunScatter, 0.0f, 1.0f));
    fu.fogColor = glm::vec4(env.fogColor, std::clamp(env.fogMaxAmount, 0.0f, 1.0f));
    fu.seaHaze = glm::vec4(std::max(env.hazeDensity, 0.0f), 1.0f / std::max(env.hazeHeight, 1.0f),
                           std::clamp(env.hazeForward, 0.0f, 1.0f), 1.0f);
    fu.seaHazeColor = glm::vec4(glm::max(env.hazeColor, glm::vec3(0.0f)), 0.0f);
    fu.options = glm::vec4(env.exposure, float(sequenceIndex % 1024), taa ? 1.0f : 0.0f, 0.0f);

    const std::array<Plane, 5> planes = frustumPlanes(fu.viewProj);
    Occlusion occlusion;
    if (settings.occlusionCulling)
        for (const auto& wall : scene.occluders) occlusion.add(wall, cameraPos, planes);
    wallDepth.build(fu.viewProj, view.nearPlane,
                    settings.occlusionCulling ? std::span<const Occluder>(scene.occluders)
                                              : std::span<const Occluder>());
    const LightEntry* sun = nullptr;
    struct Candidate {
        float score;
        shader::LocalLight light;
        bool shadows = false; // LightDesc::castsShadows
        bool area = false;
        std::uint32_t key = 0; // scene slot + 1
        float reach = -1.0f;   // m around its position that it lights; negative: everywhere (a directional light)
        float lamp = 0.0f;     // a lamp that draws its own image: the radius (m) of what reflection rays pass
        bool lit = true;       // its light reaches the view (false: only its image may, and it is in no tile)
    };
    std::vector<Candidate> candidates;
    for (std::uint32_t i = 0; i < scene.lights.capacity(); ++i) {
        const LightEntry* light = scene.lights.slot(i);
        if (!light) continue;
        const LightDesc& l = light->desc;
        const glm::vec3 color = l.color * l.intensity;
        const glm::vec3 dir = glm::length(l.direction) > 0.0f ? glm::normalize(l.direction) : glm::vec3(0, -1, 0);
        if (l.type == LightType::Directional && !sun) {
            sun = light;
            continue;
        }
        if (std::max({color.r, color.g, color.b}) <= 0.0f) continue; // switched off
        if (l.type == LightType::Directional) {
            candidates.push_back({-1.0f,
                                  {glm::vec4(0.0f), glm::vec4(color, 0.0f), glm::vec4(dir, 0.0f), glm::vec4(0.0f),
                                   glm::vec4(0.0f), glm::vec4(0.0f)}});
            continue;
        }
        if (isAreaLight(l.type)) {
            const AreaLightFrame f = areaLightFrame(l);
            const float reach = l.range + f.radius;
            if (l.range <= 0.0f || !sphereVisible(planes, l.position, reach)) continue;
            shader::LocalLight local{};
            local.positionRange = glm::vec4(l.position, l.range);
            local.color = glm::vec4(color, float(QUENCH_LIGHT_RECT + int(l.type) - int(LightType::Rect)));
            local.direction = glm::vec4(f.normal, l.twoSided ? 1.0f : 0.0f);
            local.cone = glm::vec4(f.half.x, 0.0f, f.half.y, 0.0f);
            local.shape = glm::vec4(f.tangent, float(i + 1));
            candidates.push_back({std::max(0.0f, glm::length(l.position - cameraPos) - reach), local, l.castsShadows,
                                  true, i + 1, reach});
            continue;
        }
        // A lamp whose image shows farther than its light (LightDesc::highlightRange) is in the frame that far. Its
        // tiles stay those of its light: smooth surfaces find it by LightUniforms::images.
        const float highlight = l.highlightRange > l.range ? l.highlightRange : 0.0f;
        const float reach = std::max(l.range, highlight);
        if (l.range <= 0.0f || !sphereVisible(planes, l.position, reach)) continue;
        shader::LocalLight local{};
        local.positionRange = glm::vec4(l.position, l.range);
        local.color = glm::vec4(color, l.type == LightType::Spot ? 2.0f : 1.0f);
        const float cosOuter = std::cos(l.outerAngle), cosInner = std::cos(std::min(l.innerAngle, l.outerAngle));
        local.direction = glm::vec4(dir, cosOuter);
        local.cone =
            glm::vec4(1.0f / std::max(cosInner - cosOuter, 1e-4f), 0.0f, std::max(l.sourceRadius, 0.0f), highlight);
        // What the image reflects: a sphere of the radiance the game names, as an intensity, or the light's own.
        if (highlight > 0.0f) {
            const float disc = glm::pi<float>() * l.sourceRadius * l.sourceRadius;
            local.image = glm::vec4(
                l.highlightRadiance.x >= 0.0f ? glm::max(l.highlightRadiance, glm::vec3(0.0f)) * disc : color, 0.0f);
        }
        // Nearest by its light: an image does not put a lamp before a light that reaches the camera.
        candidates.push_back({std::max(0.0f, glm::length(l.position - cameraPos) - l.range), local, l.castsShadows,
                              false, i + 1, l.range, highlight > 0.0f ? 2.0f * std::max(l.sourceRadius, 0.0f) : 0.0f,
                              highlight <= 0.0f || sphereVisible(planes, l.position, l.range)});
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& a, const Candidate& b) { return a.score < b.score; });
    // The nearest lights, of which at most QUENCH_MAX_AREA_LIGHTS area lights.
    std::size_t areaCount = 0;
    std::erase_if(candidates, [&areaCount](const Candidate& c) {
        return c.area && ++areaCount > std::size_t(QUENCH_MAX_AREA_LIGHTS);
    });
    shader::LightUniforms lu{};
    const auto lightCount = std::min<std::size_t>(candidates.size(), QUENCH_MAX_LIGHTS);
    areaCount = 0;
    for (std::size_t i = 0; i < lightCount; ++i) {
        lu.lights[i] = candidates[i].light;
        if (candidates[i].area) ++areaCount;
    }
    lu.count = glm::vec4(float(lightCount), float(areaCount),
                         float(std::min<std::size_t>(lightCount, QUENCH_MAX_RAY_LIGHTS)), 0.0f);
    // The lamps that draw their own image: their set, and the nearest ones' shapes for the reflection rays.
    {
        constexpr std::uint64_t kWord = (std::uint64_t(1) << QUENCH_LIGHT_TILE_BITS) - 1;
        std::uint64_t set = 0;
        std::size_t lamps = 0;
        glm::vec3 low(0.0f), high(0.0f);
        for (std::size_t i = 0; i < lightCount; ++i) {
            if (candidates[i].area || candidates[i].light.cone.w <= 0.0f) continue;
            set |= std::uint64_t(1) << i;
            if (candidates[i].lamp <= 0.0f || lamps >= std::size_t(QUENCH_MAX_LAMPS)) continue;
            const glm::vec3 centre(candidates[i].light.positionRange);
            const glm::vec3 radius(candidates[i].lamp);
            low = lamps == 0 ? centre - radius : glm::min(low, centre - radius);
            high = lamps == 0 ? centre + radius : glm::max(high, centre + radius);
            lu.lamps[lamps++] = glm::vec4(centre, candidates[i].lamp);
        }
        lu.images = glm::vec4(float(set & kWord), float((set >> QUENCH_LIGHT_TILE_BITS) & kWord),
                              float(set >> (2 * QUENCH_LIGHT_TILE_BITS)), float(lamps));
        lu.lampLow = glm::vec4(low, 0.0f);
        lu.lampHigh = glm::vec4(high, 0.0f);
        stats.lampImages = std::uint32_t(std::popcount(set));
    }
    stats.lights = std::uint32_t(lightCount);
    stats.areaLights = std::uint32_t(areaCount);
    // The screen's tiles: each light's sphere of reach as a rectangle of tiles (its box in view space, projected:
    // never smaller than the sphere). A light that reaches the camera's plane, a directional light and, with
    // RenderSettings::lightTiles off, every light are in every tile.
    {
        constexpr int kTilesX = QUENCH_LIGHT_TILES_X, kTilesY = QUENCH_LIGHT_TILES_Y;
        std::array<std::uint64_t, kTilesX * kTilesY> sets{};
        std::uint32_t refs = 0;
        for (std::size_t i = 0; i < lightCount; ++i) {
            if (!candidates[i].lit) continue; // a lamp here for its image alone
            int x0 = 0, x1 = kTilesX - 1, y0 = 0, y1 = kTilesY - 1;
            const float r = candidates[i].reach;
            const glm::vec3 c(view.view * glm::vec4(glm::vec3(lu.lights[i].positionRange), 1.0f));
            const float nearest = -c.z - r, farthest = -c.z + r; // distances along the view direction
            if (settings.lightTiles && r >= 0.0f && nearest > view.nearPlane) {
                const auto span = [&](float center, float scale, float& lo, float& hi) {
                    const float a = center - r, b = center + r;
                    lo = scale * a / (a < 0.0f ? nearest : farthest);
                    hi = scale * b / (b > 0.0f ? nearest : farthest);
                };
                float xl, xr, yb, yt;
                span(c.x, proj[0][0], xl, xr);
                span(c.y, proj[1][1], yb, yt);
                // A margin for the sub-pixel jitter of the frame's projection.
                constexpr float kMargin = 0.01f;
                const auto tile = [](float ndc, int count) {
                    return std::clamp(int(std::floor((ndc * 0.5f + 0.5f) * float(count))), 0, count - 1);
                };
                x0 = tile(xl - kMargin, kTilesX);
                x1 = tile(xr + kMargin, kTilesX);
                y0 = tile(-yt - kMargin, kTilesY); // the target's rows run down
                y1 = tile(-yb + kMargin, kTilesY);
            }
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) sets[std::size_t(y * kTilesX + x)] |= std::uint64_t(1) << i;
            refs += std::uint32_t((x1 - x0 + 1) * (y1 - y0 + 1));
        }
        constexpr std::uint64_t kWord = (std::uint64_t(1) << QUENCH_LIGHT_TILE_BITS) - 1;
        for (std::size_t t = 0; t < sets.size(); ++t)
            lu.tiles[t] = glm::vec4(float(sets[t] & kWord), float((sets[t] >> QUENCH_LIGHT_TILE_BITS) & kWord),
                                    float(sets[t] >> (2 * QUENCH_LIGHT_TILE_BITS)), 0.0f);
        stats.lightTileRefs = refs;
    }

    glm::vec3 towardSun(0.0f, 1.0f, 0.0f);
    if (sun) {
        const LightDesc& l = sun->desc;
        towardSun = glm::length(l.direction) > 0.0f ? -glm::normalize(l.direction) : glm::vec3(0, 1, 0);
        fu.sunDir = glm::vec4(towardSun, 1.0f);
        fu.sunColor = glm::vec4(l.color * l.intensity, 0.0f);
        fu.sunDisc = glm::vec4(env.sunDisc, std::cos(std::clamp(env.sunAngularRadius, 1e-4f, 0.5f)));
        fu.seaHaze.w = glm::smoothstep(0.05f, 0.42f, towardSun.y);
    }
    const glm::vec3 sunColor = sun ? sun->desc.color * sun->desc.intensity : glm::vec3(0.0f);
    const bool sunLights = std::max({sunColor.r, sunColor.g, sunColor.b}) > 0.0f;
    const bool sunShadows = sunLights && sun->desc.castsShadows && towardSun.y > -0.1f;
    // The path tracer replaces the frame's lighting: none of the other traced effects, no shadow maps.
    bool pathTracing = effects.pathTracer;
    const int cascades = sunShadows && !pathTracing ? effects.shadowCascades : 0;
    bool rayShadows = sunShadows && effects.sunShadows == SunShadows::RayTraced && !pathTracing;
    // A roof keeps skylight off water even when the sun is down. In Gather we can also use
    // the diffuse rays' casters while the sun still uses maps.
    bool waterSky = !pathTracing && effects.sunShadows == SunShadows::RayTraced && scene.water &&
                    effects.water != Water::Off && glm::any(glm::greaterThan(env.skyAmbient, glm::vec3(0)));
    bool rayOcclusion = effects.ambientOcclusion == AmbientOcclusion::RayTraced && !pathTracing;
    int localShadows = pathTracing ? 0 : effects.localLightShadows;
    bool rayReflections = !pathTracing && effects.reflections == Reflections::RayTraced;
    bool probes = !pathTracing && effects.indirectLight != IndirectLight::Sky &&
                  effects.indirectLight != IndirectLight::ScreenSpace;
    const int probeCascades = std::clamp(settings.probeCascades, 1, kMaxProbeCascades);
    const std::uint32_t probeFlags = (settings.probeRelocation ? 1u : 0u) | (settings.probeClassification ? 2u : 0u);
    bool rayIndirect = !pathTracing && effects.indirectLight == IndirectLight::RayTraced;
    bool rayGather = !pathTracing && screenProbes() && velocity;
    // The floor of a water with an end, seen along rays bent at its level.
    bool rayWater = !pathTracing && effects.waterRefraction == WaterRefraction::RayTraced && scene.water &&
                    scene.water->bounded() && cameraPos.y > scene.water->level;
    bool rayMirror = !pathTracing && effects.waterRayReflections && scene.water && cameraPos.y > scene.water->level &&
                     hdrFormat == TextureFormat::Rgba16Float;
    // A frame that traces rays for its light (the water's floor alone does not make it one: it would bring the
    // lamps' images their shadow rays, the cost of another effect).
    const auto tracedLight = [&] {
        return rayShadows || rayOcclusion || localShadows > 0 || rayReflections || probes || pathTracing;
    };
    const auto anyTraced = [&] { return tracedLight() || rayWater || rayMirror || waterSky; };
    if (anyTraced() && !rayTracing.available()) {
        if (!rayTracingTried)
            rayTracing.init(
                *device, pipelineCount,
                {&pointClamp, &linearClamp, &materialSampler, &white, &dummyTransmittance, &areaTable, &noSkyCube});
        rayTracingTried = true;
        if (!rayTracing.available()) {
            support.rayTracing = support.rayLighting = false;
            applySettings();
            rayShadows = rayOcclusion = rayReflections = probes = rayIndirect = rayGather = pathTracing = rayWater =
                rayMirror = waterSky = false;
            localShadows = 0;
        }
    }
    if ((rayReflections || probes || pathTracing || rayWater || rayMirror) && !rayTracing.lighting()) {
        support.rayLighting = false; // the pipelines failed (logged)
        applySettings();
        rayReflections = probes = rayIndirect = rayGather = pathTracing = rayWater = rayMirror = false;
    }
    if (pathTracing && !pathTracer.ready()) {
        if (!pathTracerTried && !pathTracer.init(*device, rayTracing)) {
            support.rayLighting = false; // logged; the real-time frame from the next one
            applySettings();
        }
        pathTracerTried = true;
        if (!pathTracer.ready()) pathTracing = false;
    }
    if (!pathTracing) pathTracer.release();
    // Light that ends at a distance from the eye has nothing to do in a frame without a surface that near. The targets
    // and the acceleration structures stay for the next frame that has one.
    {
        const bool near =
            effects.indirectLight == IndirectLight::Hybrid || effects.indirectLight == IndirectLight::Gather;
        const bool bounded = (!probes || (near && settings.indirectRange > 0.0f)) &&
                             (!rayReflections || settings.reflectionRange > 0.0f);
        const bool others = rayShadows || waterSky || rayOcclusion || localShadows > 0 || rayIndirect || pathTracing ||
                            rayWater || rayMirror || effects.upscaling == Upscaling::TemporalDenoised;
        if ((probes || rayReflections) && bounded && !others &&
            !surfaceInReach(scene, cameraPos, probes ? settings.indirectRange : 0.0f,
                            rayReflections ? settings.reflectionRange : 0.0f)) {
            stats.raysIdle = true;
            rayReflections = probes = rayGather = rayTemporal = false;
            rayTracing.rest();
        }
    }
    bool screenOcclusion = !pathTracing && effects.ambientOcclusion == AmbientOcclusion::ScreenSpace;
    bool screenReflections = !pathTracing && effects.reflections == Reflections::ScreenSpace;
    bool screenDiffuse =
        !pathTracing && !stats.raysIdle &&
        (effects.indirectLight == IndirectLight::ScreenSpace || effects.indirectLight == IndirectLight::Hybrid);
    if ((screenOcclusion || screenReflections || screenDiffuse) && !screenSpace.ready()) {
        if (!screenSpaceTried && !screenSpace.init(*device, pipelineCount, pointClamp, linearClamp)) {
            support.screenSpace = false; // logged
            applySettings();
        }
        screenSpaceTried = true;
        screenOcclusion = screenOcclusion && screenSpace.ready();
        screenReflections = screenReflections && screenSpace.ready();
    }
    screenDiffuse = screenDiffuse && screenSpace.ready();
    if (screenDiffuse && !screenSpace.bounceReady() && !screenSpace.initBounce(pipelineCount)) {
        support.screenBounce = false;
        screenDiffuse = false;
        applySettings();
    }
    // The clouds of the scene's weather: their pipelines when they are first drawn.
    Clouds cloudMode = scene.weather ? effects.clouds : Clouds::Off;
    if (cloudMode != Clouds::Off && !clouds.ready()) {
        if (!cloudsTried && !clouds.init(*device, hdrFormat, depthFormat, pipelineCount)) {
            support.cloudLayer = support.cloudVolume = false; // logged
            applySettings();
        }
        cloudsTried = true;
        if (!clouds.ready()) cloudMode = Clouds::Off;
    }
    // The rain and snow of the scene's weather: their pipelines when they first fall; where the occlusion map is this
    // frame.
    Rain rainMode = scene.weather && (!pathTracing || effects.pathLive) ? effects.rain : Rain::Off;
    Snow snowMode = scene.weather && (!pathTracing || effects.pathLive) ? effects.snow : Snow::Off;
    if ((rainMode != Rain::Off || snowMode != Snow::Off) && !rain.ready()) {
        if (!rainTried && !rain.init(*device, hdrFormat, shadowFormat, pipelineCount)) {
            support.rain = false; // logged
            applySettings();
        }
        rainTried = true;
        if (!rain.ready()) {
            rainMode = Rain::Off;
            snowMode = Snow::Off;
        }
    }
    // The particles and trails: their pipelines when a scene first has some. Without them this frame the scene's
    // systems wait where they are.
    ParticleSimulation particleMode = ParticleRenderer::any(scene) ? effects.particles : ParticleSimulation::Off;
    if (particleMode != ParticleSimulation::Off && !particles.ready()) {
        if (!particlesTried) {
            if (!particles.init(*device, hdrFormat, pipelineCount)) support.particles = false; // logged
            support.particleCompute = particles.computes();
            applySettings();
        }
        particlesTried = true;
        particleMode = particles.ready() ? effects.particles : ParticleSimulation::Off;
    }
    if (particleMode == ParticleSimulation::Off && settings.particles == ParticleSimulation::Off) particles.release();
    // The water: its pipelines when a scene first has some.
    Water waterMode = scene.water ? effects.water : Water::Off;
    if (waterMode != Water::Off && !water.ready()) {
        if (!waterTried) {
            const TextureFormat bedFormat = support.shadowArray ? shadowFormat : TextureFormat::Invalid;
            if (!water.init(*device, hdrFormat, depthFormat, bedFormat, velocityFormat, pipelineCount))
                support.water = false; // logged
            support.waterCompute = water.computes();
            applySettings();
        }
        waterTried = true;
        waterMode = water.ready() ? effects.water : Water::Off;
    }
    if (waterMode == Water::Off && (settings.water == Water::Off || !scene.water)) water.release();
    if (waterMode == Water::Off || !settings.waterSurf) surf.release();
    // Surf on steep shores, and the water that blows throw up: a burst is in the air from the frame that first sees it.
    const bool surfOn = waterMode != Water::Off && settings.waterSurf && scene.waterSurf && !scene.water->bounded();
    water.setSurf(surfOn, scene.surfStrength);
    for (WaterBurst& burst : scene.bursts)
        if (burst.time < 0.0) burst.time = view.time;
    std::erase_if(scene.bursts, [&](const WaterBurst& burst) {
        const double age = view.time - burst.time;
        return age < -1.0 || age > double(SurfRenderer::lifeOf(burst));
    });
    const bool burstsOn = waterMode != Water::Off && settings.waterSurf && !scene.bursts.empty();
    if ((surfOn || burstsOn) && !surf.ready() && !surfTried) {
        surf.init(*device, hdrFormat, pipelineCount); // logged
        surfTried = true;
    }
    if (waterMode == Water::Off || waterMode == Water::Low) rayWater = rayMirror = false;
    if ((rainMode != Rain::Off || snowMode != Snow::Off || (cloudMode != Clouds::Off && settings.cloudShadows)) &&
        !ensureWeatherMaps()) {
        rainMode = Rain::Off;
        snowMode = Snow::Off;
    }
    const shader::WindUniforms wind = scene.weather ? scene.weather->windUniforms() : shader::WindUniforms{};
    fu.windAir = wind.air;
    fu.windSpeed = wind.speed;
    fu.windTime = wind.time;
    const bool raining = rain.prepare({.weather = scene.weather ? &*scene.weather : nullptr,
                                       .quality = rainMode,
                                       .snow = snowMode,
                                       .camera = cameraPos,
                                       .time = view.time,
                                       .scene = scene.serial},
                                      fu, stats);
    const std::array<Plane, 5> rainPlanes = raining ? frustumPlanes(rain.viewProj()) : std::array<Plane, 5>{};
    rainItems.clear();
    // The water's bed map: the instances marked as the bed, by the squares of its layers they reach into, and a
    // stamp of which they are and where (the map is drawn again when it changes).
    std::array<WaterRenderer::BedSquare, WaterRenderer::kBedLayers> bedSquares{};
    for (int layer = 0; layer < WaterRenderer::kBedLayers; ++layer) {
        bedSquares[std::size_t(layer)] =
            WaterRenderer::bedSquare(layer, cameraPos, scene.water ? &*scene.water : nullptr);
        bedItems[std::size_t(layer)].clear();
    }
    std::uint64_t bedStamp = 0;
    // Local lights with ray-traced shadows: the nearest ones that cast shadows, one channel each.
    int channels = 0;
    std::array<std::uint32_t, QUENCH_RT_LOCAL_SHADOWS> owners{};
    for (std::size_t i = 0; i < lightCount && channels < localShadows; ++i) {
        shader::LocalLight& l = lu.lights[i];
        if (int(l.color.w) == 0 || !candidates[i].shadows) continue;
        owners[std::size_t(channels)] = candidates[i].key;
        l.cone.y = float(++channels);
    }
    for (std::size_t c = 0; c < owners.size(); ++c)
        if (owners[c] != 0 && owners[c] != shadowChannels[c]) ++stats.localShadowChanges;
    shadowChannels = owners;
    // The lamps' images (LightDesc::highlightRange) share one more channel in a frame that traces rays: what hides
    // the lamp nearest a pixel's mirror direction (LightUniforms::lampLow.w = channel + 1).
    lu.lampLow.w = 0.0f;
    const int ownShadows = channels;
    if (settings.lampImageShadows && stats.lampImages > 0 && !pathTracing && tracedLight() && rayTracing.available() &&
        effects.localShadowMaps == 0 && channels < QUENCH_RT_LOCAL_SHADOWS)
        lu.lampLow.w = float(++channels);
    localShadows = channels;
    // The images' shadow is hard (one ray to the lamp's centre): alone, it needs no denoising.
    const bool hardLocalShadows = ownShadows == 0 && channels > 0;
    // Without ray tracing: shadow maps for the nearest lights that cast shadows.
    localMaps.clear();
    // Without depth clamp the sun's pipeline already clips to the near plane.
    const auto localPass = device->caps().depthClamp ? DepthPass::Local : DepthPass::Cascade;
    const int mapLights = pathTracing ? 0 : effects.localShadowMaps;
    const std::uint32_t mapSize = std::clamp(settings.localShadowMapSize, 64u, 4096u);
    const float cubeTan = 1.0f + 2.0f * kLocalShadowEdge / float(mapSize);
    for (std::size_t i = 0; i < lightCount && int(stats.localShadowLights) < mapLights; ++i) {
        shader::LocalLight& l = lu.lights[i];
        const int type = int(l.color.w);
        if (type == 0 || !candidates[i].shadows) continue;
        const glm::vec3 origin(l.positionRange);
        const auto addMap = [&](const glm::vec3& forward, const glm::vec3& up, float tanHalf, float near, float far) {
            const glm::mat4 viewProj = glm::perspectiveRH_ZO(2.0f * std::atan(tanHalf), 1.0f, near, far) *
                                       glm::lookAtRH(origin, origin + forward, up);
            localMaps.push_back({viewProj, frustumPlanes(viewProj)});
        };
        if (candidates[i].area) {
            // A cube in the light's frame (quenchAreaShadow, quench/Shadows.hlsli): its faces and up vectors as a
            // point light's in that frame, none behind a one-sided rect or disk.
            const glm::vec3 x(l.shape), y(l.direction), z = glm::cross(x, y);
            const float radius = type == QUENCH_LIGHT_DISK ? l.cone.x : glm::length(glm::vec2(l.cone.x, l.cone.z));
            const float far = l.positionRange.w + radius;
            const bool oneSided = type != QUENCH_LIGHT_TUBE && l.direction.w < 0.5f;
            l.cone.y = float(stats.localShadowLights + 1);
            l.cone.w = float(localMaps.size() + 1);
            for (int f = 0; f < 6; ++f) {
                if (oneSided && f == 3) continue;
                glm::vec3 forward(0.0f);
                forward[f / 2] = f % 2 == 0 ? 1.0f : -1.0f;
                const glm::vec3 up = f / 2 == 1 ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
                addMap(x * forward.x + y * forward.y + z * forward.z, x * up.x + y * up.y + z * up.z, cubeTan,
                       far * float(QUENCH_AREA_SHADOW_NEAR), far);
            }
            ++stats.localShadowLights;
            continue;
        }
        const float range = l.positionRange.w;
        const float near = std::min(std::max(l.cone.z, kLocalShadowNear * range), 0.5f * range);
        const bool single = type == 2 && l.direction.w > kSpotMapMinCos;
        const float spotTan = single ? std::tan(std::acos(l.direction.w)) * cubeTan : 0.0f;
        l.shape = glm::vec4(float(localMaps.size() + 1), spotTan, near, 0.0f);
        l.cone.y = float(stats.localShadowLights + 1); // a channel, as the traced shadows have
        if (single) {
            // The up vector of quenchLocalShadow (quench/Shadows.hlsli).
            const glm::vec3 forward(l.direction);
            addMap(forward, std::abs(forward.y) < 0.99f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0), spotTan, near,
                   range);
        } else {
            // +x, -x, +y, -y, +z, -z with quenchLocalShadow's up vectors.
            for (int f = 0; f < 6; ++f) {
                glm::vec3 forward(0.0f);
                forward[f / 2] = f % 2 == 0 ? 1.0f : -1.0f;
                addMap(forward, f / 2 == 1 ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0), cubeTan, near, range);
            }
        }
        ++stats.localShadowLights;
    }
    if (!localMaps.empty() && !ensureLocalShadowMaps(mapSize, std::uint32_t(localMaps.size()))) {
        for (std::size_t i = 0; i < lightCount; ++i) {
            shader::LocalLight& l = lu.lights[i];
            if (candidates[i].area ? l.cone.w > 0.0f : l.shape.x > 0.0f) {
                if (candidates[i].area)
                    l.cone.w = 0.0f;
                else
                    l.shape = glm::vec4(0.0f);
                l.cone.y = 0.0f;
            }
        }
        localMaps.clear();
        stats.localShadowLights = 0;
    }
    if (mapLights == 0) localShadowMap = {};
    // With an area light among them, every map is read in a screen-space pass (ScreenSpace::resolveLocalShadows): the
    // area lights' soft filter is too costly per surface fragment. Without its pipelines the lights are unshadowed.
    bool screenLocal = false;
    for (std::size_t i = 0; i < lightCount && !localMaps.empty(); ++i)
        screenLocal = screenLocal || (candidates[i].area && lu.lights[i].cone.w > 0.0f);
    if (screenLocal && !screenSpace.ready()) {
        if (!screenSpaceTried && !screenSpace.init(*device, pipelineCount, pointClamp, linearClamp)) {
            support.screenSpace = false; // logged
            applySettings();
        }
        screenSpaceTried = true;
        screenOcclusion = screenOcclusion && screenSpace.ready();
        screenReflections = screenReflections && screenSpace.ready();
        if (!screenSpace.ready()) {
            for (std::size_t i = 0; i < lightCount; ++i) {
                lu.lights[i].cone.y = 0.0f;
                if (candidates[i].area) lu.lights[i].cone.w = 0.0f;
            }
            localMaps.clear();
            stats.localShadowLights = 0;
            screenLocal = false;
        }
    }
    stats.localShadowMaps = std::uint32_t(localMaps.size());
    if (!localMaps.empty())
        fu.localShadows = glm::vec4(float(mapSize), 1.0f / float(mapSize), kLocalShadowNormalOffset, cubeTan);
    bool rayTraced = anyTraced();
    const bool shadowQueries = rayShadows || rayOcclusion || localShadows > 0;
    // Hits are shaded (not only tested for shadows): every visible instance is in the top level, with its material.
    const bool hitData = rayReflections || probes || pathTracing || rayWater || rayMirror;
    const bool denoisedUpscale = effects.upscaling == Upscaling::TemporalDenoised;
    const bool livePath = pathTracing && effects.pathLive;
    const bool gbuffer =
        pathTracing || rayReflections || rayIndirect || rayGather || denoisedUpscale || screenReflections;
    if (rayTraced || stats.raysIdle) {
        raylessFrames = scene.raylessFrames = 0;
        rayData = rayData || rayTraced;
        scene.rayStructures = scene.rayStructures || rayTraced;
    } else {
        rayTracing.releaseTargets();
        // The data stays for a while: a view that switches the rays off for a moment does not pay for a new build.
        const std::uint32_t hold = settings.rayHoldFrames;
        if (hold > 0 && rayData && ++raylessFrames >= hold) {
            rayTracing.releaseData();
            rayData = false;
        }
        // The scene's part goes when no other renderer traces it either.
        if (hold > 0 && scene.rayStructures && ++scene.raylessFrames >= hold) scene.releaseRayStructures();
    }
    stats.rayMemoryBytes = rayTracing.memoryBytes(); // what the last frames left
    // The screen-space effects read the ray tracing prepass's depth and G-buffer, or those of a prepass of their own.
    const bool sceneHiZ = !settings.clusterVisibilityBuffer && settings.gpuDrivenClusters && settings.gpuClusterLod &&
                          settings.clusterLodErrorPixels > 0 && settings.clusterLodHiZ && settings.clusterCulling &&
                          support.sampledDepth && device->caps().indexedCommandLists;
    const bool screenPrepass = (screenOcclusion || screenReflections || screenDiffuse || screenLocal) && !rayTraced;
    // The local solution has a finite support. Its outer shell supplies hits for the last receivers.
    // Never cut the depth or TLAS of another effect, Hi-Z build or denoiser down to that range.
    const bool nearLight = (screenDiffuse || rayGather) && settings.indirectRange > 0.0f;
    const float nearReach =
        std::max(settings.indirectRange, 0.1f) + std::clamp(settings.screenBounceRadius, 0.1f, 10.0f);
    const bool nearGrid = nearLight && !shadowQueries && !rayReflections && !rayWater && !rayMirror && !rayIndirect &&
                          !rayGather && !pathTracing;
    // Rays that only bring light to what is seen (no shadows, no occlusion): what is too small to make out in a mirror
    // stays out of their top level, and what lies under an open water, where they end.
    const bool lightRays = rayTraced && !shadowQueries && !pathTracing;
    const float seaFloor = scene.water && !scene.water->bounded() && waterMode != Water::Off && !pathTracing &&
                                   cameraPos.y > scene.water->level
                               ? scene.water->level - 0.6f
                               : -std::numeric_limits<float>::max();
    const float rayFloor = lightRays && !rayWater ? seaFloor : -std::numeric_limits<float>::max();
    // Mirror rays start on smooth surfaces: the rough ones beyond the reach of the effects around the camera need no
    // place in the prepass.
    const bool mirrorDepth = rayReflections && lightRays && !rayWater && !rayMirror && !rayIndirect;
    // The rays that start on what the prepass holds, no farther out than it reaches.
    const bool nearRays = mirrorDepth || (rayGather && lightRays && !rayWater && !rayMirror && !rayIndirect);
    const auto mirrors = [&](const MaterialDesc& m, bool custom) { return canMirror(m, custom, raining); };
    const float mirrorReach =
        settings.reflectionRange > 0.0f ? settings.reflectionRange : std::numeric_limits<float>::max();
    const bool screenDetail = screenOcclusion || screenReflections;
    const float detailRange = screenDetail ? std::max(0.f, settings.screenSpaceRange) : 0.f;
    const float invDetail2 = detailRange > 0 ? 1.f / std::max(1e-6f, detailRange * detailRange) : 0.f;
    // A full-view consumer (including unbounded GI) keeps the entire G-buffer. The tracing
    // acceleration structure and screen effects have independent supports.
    const bool nearDepth = (screenDiffuse || screenDetail || mirrorDepth || rayGather) &&
                           ((!screenDiffuse && !rayGather) || nearLight) && (!screenDetail || detailRange > 0) &&
                           (!rayTraced || nearGrid || nearRays) && !screenLocal && !sceneHiZ && !denoisedUpscale &&
                           (!rayTemporal || nearRays);
    // The screen's probes see what stands around by themselves: the occlusion adds what lies between them.
    const float occlusionReach =
        std::min(std::max(settings.occlusionRadius, .01f), rayGather ? kGatherOcclusion : 1000.f);
    const float aoShell = screenOcclusion ? occlusionReach * kGtaoRadiusMultiplier : 0.f;
    const float depthReach = std::max(nearLight ? nearReach : 0.f, detailRange + aoShell);
    // When effects already need current Z, keep using it. User opaque passes
    // can write arbitrary depth without scene bounds, so never cache them.
    bool temporal = sceneHiZ && settings.clusterLodTemporalHiZ && !pathTracing && !rayTraced && !screenPrepass;
    if (temporal) {
        for (const PassId id : passOrder)
            if (const auto* e = passes.get(id); e && e->stage == PassStage::Opaque) temporal = false;
    }
    stats.clusterDepthBypassed =
        skipDepth(temporal && settings.clusterLodAdaptiveHiZ, cut, scene.serial, cameraPos, cameraFwd, proj);
    const bool reuse = temporal && !stats.clusterDepthBypassed && hadHistory && !cut && historyScene == scene.serial &&
                       historyProjection == proj;
    std::size_t oldCaster = 0;
    nextCasters.clear();
    if (reuse)
        for (auto& rows : dirtyRows) rows = glm::uvec4(0);
    if (!screenOcclusion && !screenReflections && !screenDiffuse && !screenLocal && !stats.raysIdle)
        screenSpace.releaseTargets();
    Cascades shadow;
    if (cascades > 0)
        shadow = computeCascades(view.view, view.fovY, aspect, view.nearPlane, towardSun,
                                 {.count = cascades,
                                  .distance = settings.shadowDistance,
                                  .mapSize = settings.shadowMapSize,
                                  .splitMix = 0.72f,
                                  .casterDistance = 80.0f});
    fu.cascadeSplits = glm::vec4(1e9f);
    for (int c = 0; c < shadow.count; ++c) {
        fu.shadowViewProj[c] = shadow.viewProj[std::size_t(c)];
        fu.cascadeSplits[c] = shadow.splits[std::size_t(c)];
        fu.cascadeTexel[c] = shadow.texel[std::size_t(c)];
    }
    fu.shadowParams = glm::vec4(float(shadow.count), 1.0f / float(std::max(settings.shadowMapSize, 1u)),
                                float(std::clamp(settings.shadowFilter, 0, 2)), kShadowNormalOffset);

    bool panes = false;              // blended glass with a clear layer is in view and its reflections are traced
    ScreenArea paneArea, mirrorArea; // where the panes and the surfaces that can mirror are
    bool prepassExact = true;        // the prepass draws what the main pass draws, to the pixel
    bool wantsSlopes = false, wantsWaterLight = false, wantsBehind = false;
    depthCopied = false; // the passes before the copy draw soft edges hard
    // ---- Draw lists
    opaque.clear();
    laid.clear();
    transparent.clear();
    moved.clear();
    for (auto& s : shadowItems) s.clear();
    for (auto& s : transmittanceItems) s.clear();
    for (std::size_t f = 0; f < localMaps.size(); ++f) localShadowItems[f].clear();
    if (effects.translucentShadows != TranslucentShadows::Map) transmittanceMap = {};
    const std::uint32_t slots = scene.instances.capacity();
    normalMatrices.resize(slots);
    skinJobs.clear();
    paletteData.clear();
    skinnedVertices = 0;
    skinnedOffsets.assign(slots, kNotSkinned);
    rayCasters.clear();
    std::array<glm::vec2, kMaxCascades> lightScale{};
    std::array<float, kMaxCascades> lightScaleZ{};
    for (int c = 0; c < shadow.count; ++c) {
        const glm::mat4& m = shadow.viewProj[std::size_t(c)];
        lightScale[std::size_t(c)] = {glm::length(glm::vec3(m[0][0], m[1][0], m[2][0])),
                                      glm::length(glm::vec3(m[0][1], m[1][1], m[2][1]))};
        lightScaleZ[std::size_t(c)] = glm::length(glm::vec3(m[0][2], m[1][2], m[2][2]));
    }
    // A custom receiver can sample outside the camera slice, even for a standard caster.
    bool cullSun = shadow.count > 0 && settings.shadowCasterCulling;
    if (cullSun && !settings.shadowCasterPadding) {
        for (std::uint32_t i = 0; i < scene.materials.capacity(); ++i) {
            const auto* material = scene.materials.slot(i);
            if (material && material->users && material->desc.surface) {
                cullSun = false;
                break;
            }
        }
    }
    // How far beside a caster's shadow its map is read: normal offset, the widest PCF kernel, the bilinear footprint
    // (also at half resolution), and what the scene allows for.
    const auto sliceGuard = [&](std::size_t k) {
        return (kShadowNormalOffset + 5.f) * shadow.texel[k] +
               std::max(0.f, settings.shadowCasterPadding.value_or(0.f));
    };
    // From above an open sea a shadow this far (m) under its level is lost in the water.
    const float shadowFloor = seaFloor > -std::numeric_limits<float>::max() ? scene.water->level - 12.0f : seaFloor;
    // Whether an instance's own motion shows: under 1/64 of a pixel a frame the camera's motion vectors serve it.
    const auto stirs = [&, pixels = std::abs(proj[1][1]) * 0.5f * float(rh)](const InstanceEntry& inst,
                                                                             const MeshEntry& mesh, const Item& item) {
        if (deformed(mesh)) return true;
        const glm::mat4 step = inst.desc.transform - inst.previous;
        const float most =
            glm::length(glm::vec3(step * glm::vec4(inst.center, 1.0f))) + boxRadius(step, mesh.halfExtent);
        const float reach = inst.radius * maxScale(inst.desc.transform);
        return most * pixels * 64.0f > std::max(item.distance - reach, view.nearPlane);
    };
    // The sea's second image leaves out what lies wholly within this distance of the camera (m; 0: no second image).
    const float waterNear = scene.water && !scene.water->bounded() && settings.waterReflections &&
                                    settings.waterReflectionFilter && waterMode >= Water::Medium &&
                                    cameraPos.y > scene.water->level
                                ? settings.waterNearReach
                                : 0.0f;
    float sceneTop = -1e30f;    // the highest point of the opaque surfaces in view, by their bounding spheres (m)
    float standingTop = -1e30f; // and of the blended ones that stand free
    for (std::uint32_t i = 0; i < slots; ++i) {
        InstanceEntry* inst = scene.instances.slot(i);
        if (!inst || !inst->desc.visible || (inst->page && scene.pageRoots[inst->page - 1].children[0])) continue;
        MeshEntry* mesh = scene.meshes.get(inst->desc.mesh);
        const MaterialEntry* material = scene.materials.get(inst->desc.material);
        if (!mesh || !material) continue;
        const MaterialDesc& m = material->desc;
        SurfaceEntry* surface = surfaces.get(m.surface);
        const std::uint32_t surfaceIndex = surface ? m.surface.index + 1 : 0;
        if (!surface) surface = &standard;
        const glm::mat4& model = inst->desc.transform;
        const glm::vec3 center(model * glm::vec4(inst->center, 1.0f));
        const float radius = inst->radius * maxScale(model);
        const bool inFrustum = sphereVisible(planes, center, radius);
        // Vertex programs can move geometry outside the original bounds: they need the scene's allowance for it.
        bool hidden = false;
        if (inFrustum && (occlusion.count || wallDepth.valid()) && !deformed(*mesh) &&
            (!surface->shadowVertex || settings.occlusionPadding)) {
            const float allowance = surface->shadowVertex ? std::max(*settings.occlusionPadding, 0.0f) : 0.0f;
            hidden = occlusion.hidden(center, boxRadius(model, mesh->halfExtent) + allowance) ||
                     wallDepth.hides(model, mesh->halfExtent, center, allowance);
        }
        const bool inView = inFrustum && !hidden;
        // Its box, or all of the image where a pose or a vertex program can take it out of that.
        const auto cover = [&](ScreenArea& area) {
            if (deformed(*mesh) || (surface->shadowVertex && !settings.occlusionPadding)) return area.fill();
            area.add(fu.viewProj, model, center,
                     mesh->halfExtent + (surface->shadowVertex ? std::max(*settings.occlusionPadding, 0.0f) : 0.0f));
        };
        const bool needNormal = inView || ((cascades > 0 || !localMaps.empty() || raining) && inst->desc.castsShadows);
        if (needNormal) normalMatrices[i] = glm::transpose(glm::inverse(model));
        if (inView) {
            wantsSlopes |= m.waterSlopes && !m.waterLight;
            wantsWaterLight |= m.waterLight;
            wantsBehind |= m.softness > 0.0f && m.blend != BlendMode::Opaque;
            if (m.blend == BlendMode::Opaque || !m.onSurface) {
                // A rigid mesh by its box (a wide ground's sphere reaches as high as it is wide), others by their
                // sphere.
                float top = center.y + radius;
                if (mesh->jointCount == 0 && mesh->morphTargetCount == 0) {
                    const glm::vec3 h = mesh->halfExtent;
                    top = std::min(top, center.y + std::abs(model[0].y) * h.x + std::abs(model[1].y) * h.y +
                                            std::abs(model[2].y) * h.z);
                }
                float& highest = m.blend == BlendMode::Opaque ? sceneTop : standingTop;
                highest = std::max(highest, top);
            }
            const Shading shading =
                !localMaps.empty() && (!screenLocal || m.blend != BlendMode::Opaque) && surface->localShadowFragment
                    ? Shading::LocalShadows
                : areaCount == 0 && !(m.anisotropy > 0.0f) && material->light == 0 && surface->basicFragment
                    ? Shading::Basic
                    : Shading::Full;
            const auto variant = (device->caps().indexedCommandLists && surface == &standard &&
                                  m.blend == BlendMode::Opaque && m.alphaCutoff <= 0.f)
                                     ? kSolid + 2 * std::uint32_t(shading) + std::uint32_t(m.doubleSided)
                                     : variantOf(m.blend, m.doubleSided, shading);
            const FramePipeline* pipeline = surfacePipeline(*surface, variant);
            if (pipeline) {
                const bool skinnedHere = skinnedOffset(*inst, i, *mesh) != kNotSkinned;
                Item item{0, glm::length(center - cameraPos), i, pipeline};
                if ((rayTraced || screenPrepass || (sceneHiZ && !temporal)) && m.blend == BlendMode::Opaque &&
                    (!nearDepth || item.distance - radius <= depthReach ||
                     (mirrorDepth && item.distance - radius <= mirrorReach && mirrors(m, surface != &standard)))) {
                    const bool cutOut = m.alphaCutoff > 0.0f;
                    const bool withGbuffer = gbuffer && (rayTraced || screenReflections);
                    item.depth = withGbuffer ? surfaceGbufferPipeline(*surface, m.doubleSided)
                                             : surfaceDepthPipeline(*surface, m.doubleSided, cutOut);
                    item.depthMaterial = withGbuffer || cutOut;
                    // A surface of the game decides on its roughness by itself.
                    if (rayReflections && item.depth && item.distance - radius <= mirrorReach &&
                        (surface != &standard || mirrors(m, false)))
                        cover(mirrorArea);
                    // The main pass can start from this depth only where it cuts out the same pixels of the same
                    // vertices: a surface may discard in its own way, which the standard entries know nothing of.
                    if (item.depth && !(withGbuffer ? surface == &standard || surface->gbufferFragment
                                                    : surface == &standard && cutOut))
                        prepassExact = false;
                }
                if (m.blend == BlendMode::Opaque) {
                    // Solids first, then plants, cut-outs last. A leaf behind ground that is already drawn fails the
                    // depth test. Drawn before it, every one of its overlapping fragments is shaded, since no GPU
                    // can tell what a cut-out hides before its shader ran.
                    const std::uint64_t rank = m.alphaCutoff > 0.0f ? 2 : surface->shadowVertex ? 1 : 0;
                    item.key = (rank << 62) | (std::uint64_t(surfaceIndex & 0x1ff) << 53) |
                               (std::uint64_t(variant) << 48) |
                               (std::uint64_t(inst->desc.material.index & 0xffffff) << 24) |
                               std::uint64_t(inst->desc.mesh.index & 0xffffff);
                    // For the same reason cut-outs go from the near to the far across meshes and materials too, in
                    // bands that each reach half as far again: in a wood of a dozen kinds of trees the near crowns
                    // of one kind would otherwise be shaded over the far ones of all kinds before it.
                    if (rank == 2) {
                        const float octaves = std::log2(std::max(item.distance, 8.f) / 8.f);
                        const auto band = std::uint64_t(std::min(2.f * octaves, 15.f));
                        item.key = (rank << 62) | (band << 58) | (std::uint64_t(surfaceIndex & 0x1ff) << 49) |
                                   (std::uint64_t(variant) << 44) |
                                   (std::uint64_t(inst->desc.material.index & 0x3fffff) << 22) |
                                   std::uint64_t(inst->desc.mesh.index & 0x3fffff);
                    }
                    if (reuse) {
                        while (oldCaster < depthCasters.size() && depthCasters[oldCaster].slot < i)
                            invalidateDepth(depthCasters[oldCaster++].sphere);
                        if (oldCaster < depthCasters.size() && depthCasters[oldCaster].slot == i) {
                            const auto& old = depthCasters[oldCaster++];
                            if (old.mesh != inst->desc.mesh || old.material != inst->desc.material ||
                                old.model != model || old.twoSided != m.doubleSided || m.alphaCutoff > 0 ||
                                m.surface != old.surface)
                                invalidateDepth(old.sphere);
                        }
                    }
                    if (temporal && !stats.clusterDepthBypassed && !deformed(*mesh) && m.alphaCutoff <= 0 &&
                        !surface->shadowVertex)
                        nextCasters.push_back({i,
                                               inst->desc.mesh,
                                               inst->desc.material,
                                               model,
                                               {center, radius},
                                               m.surface,
                                               m.doubleSided});
                    // Not the ground, and no plants: the foliage of a wood is worth its early depth test.
                    item.near = item.distance + radius <= waterNear && !inst->desc.waterBed && rank == 0;
                    opaque.push_back(item);
                } else {
                    // The nearest pane of each pixel gets a mirror ray (RayTracing::tracePanes).
                    if (rayReflections && m.blend == BlendMode::AlphaBlend && m.clearCoat > 0.05f &&
                        m.clearCoatRoughness < settings.reflectionRoughness && item.distance - radius <= mirrorReach) {
                        item.depth = surfaceGbufferPipeline(*surface, m.doubleSided);
                        item.depthMaterial = true;
                        panes |= item.depth != nullptr;
                        if (item.depth) cover(paneArea);
                    }
                    (m.onSurface ? laid : transparent).push_back(item);
                }
                // What shows in and through a pane keeps its own motion: with the windscreen's, the view from the helm
                // of a pitching boat would smear. A pane has a clear coat or lets most of the light through.
                const bool covers = m.blend == BlendMode::Opaque ||
                                    (m.blend == BlendMode::AlphaBlend && m.baseColor.a >= 0.5f && m.clearCoat <= 0.0f);
                if (motion && covers && ((skinnedHere && inst->posed) || (inst->moved && stirs(*inst, *mesh, item))))
                    moved.push_back(item);
            }
        } else {
            if (hidden)
                ++stats.occluded;
            else
                ++stats.culled;
        }
        const ShadowMode shadowMode = shadowModeOf(m);
        const bool caster = inst->desc.castsShadows && shadowMode != ShadowMode::None;
        // Only path rays meet the shapes of area lights (the other rays get their light by shading) and see-through
        // surfaces that cast no shadow: the top level of other frames does without them.
        const bool seen = material->light > 0 || m.blend == BlendMode::AlphaBlend
                              ? pathTracing
                              : hitData && m.blend != BlendMode::Additive;
        const bool met = !lightRays ||
                         (center.y + radius > rayFloor && radius > kSmallestMirrored * glm::length(center - cameraPos));
        if (rayTraced && inst->desc.rayTraced && met && (caster || seen) &&
            (!nearGrid || glm::length(center - cameraPos) - radius <= nearReach)) {
            // Every caster is in the top level (and with hit shading every surface rays can see); skinned ones only
            // near the camera (they are posed for it).
            const bool skinnedMesh = deformed(*mesh) && skinPipeline;
            if (!skinnedMesh || glm::length(center - cameraPos) - radius < settings.shadowDistance) {
                if (skinnedMesh) skinnedOffset(*inst, i, *mesh);
                const bool translucent =
                    caster ? shadowMode == ShadowMode::Translucent : m.blend == BlendMode::AlphaBlend;
                const glm::vec3 range = center - cameraPos;
                const float size = radius / std::max(glm::length(range), 0.1f) * (inFrustum ? 1.0f : 0.25f);
                rayCasters.push_back({i,
                                      inst,
                                      mesh,
                                      material,
                                      {},
                                      caster,
                                      translucent,
                                      m.doubleSided,
                                      surface->rayHit,
                                      surface->shadowVertex != nullptr,
                                      size,
                                      surface->rayHit > 0 && !surface->gbufferFragment});
            }
        }
        if (waterMode != Water::Off && inst->desc.waterBed) {
            // Drawn from above as the rain's occluders are (no depth bias), cut-outs with their holes.
            Item item{0, 0.0f, i, nullptr, true};
            const std::uint64_t bedMesh = std::uint64_t(inst->desc.mesh.index & 0xffffff);
            if (m.alphaCutoff > 0.0f) {
                item.pipeline = surfaceMaskPipeline(*surface, DepthPass::Occluder);
                item.key = (std::uint64_t(1) << 62) | (std::uint64_t(surfaceIndex & 0xfff) << 48) |
                           (std::uint64_t(inst->desc.material.index & 0xffffff) << 24) | bedMesh;
            } else {
                item.pipeline = surfaceShadowPipeline(*surface, m.doubleSided, DepthPass::Occluder);
                item.key = (std::uint64_t(surface->shadowVertex ? surfaceIndex : 0) << 49) |
                           (std::uint64_t(m.doubleSided ? 1 : 0) << 48) | bedMesh;
                item.material = false;
            }
            if (item.pipeline) {
                const auto mix = [&](std::uint64_t v) {
                    bedStamp ^= v + 0x9e3779b97f4a7c15ull + (bedStamp << 6) + (bedStamp >> 2);
                };
                std::uint32_t words[16];
                std::memcpy(words, &model, sizeof words);
                mix((std::uint64_t(i) << 32) | inst->desc.mesh.index);
                for (int w = 0; w < 16; w += 2) mix((std::uint64_t(words[w]) << 32) | words[w + 1]);
                bedStamp |= 1;
                ++stats.waterBedInstances;
                for (std::size_t layer = 0; layer < bedSquares.size(); ++layer) {
                    const WaterRenderer::BedSquare& square = bedSquares[layer];
                    const float reach = 0.5f * square.side + radius;
                    if (std::abs(center.x - square.centre.x) > reach || std::abs(center.z - square.centre.y) > reach)
                        continue;
                    skinnedOffset(*inst, i, *mesh);
                    bedItems[layer].push_back(item);
                }
            }
        }
        if (!inst->desc.castsShadows || shadowMode == ShadowMode::None) continue;
        // Plain casters write depth with the position only; cut-out ones (and translucent ones dithered into the
        // depth) run the surface to discard; translucent ones go into the transmittance maps.
        const std::uint64_t materialKey = std::uint64_t(inst->desc.material.index & 0xffffff) << 24;
        const std::uint64_t meshKey = std::uint64_t(inst->desc.mesh.index & 0xffffff);
        const bool translucent = shadowMode == ShadowMode::Translucent;
        if (!localMaps.empty()) {
            // The local lights' maps have no transmittance: translucent casters are dithered into them.
            Item local{0, 0.0f, i, nullptr, true};
            if (translucent || m.alphaCutoff > 0.0f) {
                local.pipeline = surfaceMaskPipeline(*surface, localPass);
                local.key =
                    (std::uint64_t(1) << 62) | (std::uint64_t(surfaceIndex & 0xfff) << 48) | materialKey | meshKey;
            } else {
                local.pipeline = surfaceShadowPipeline(*surface, m.doubleSided, localPass);
                local.key = (std::uint64_t(surface->shadowVertex ? surfaceIndex : 0) << 49) |
                            (std::uint64_t(m.doubleSided ? 1 : 0) << 48) | meshKey;
                local.material = false;
            }
            for (std::size_t f = 0; local.pipeline && f < localMaps.size(); ++f) {
                if (!sphereVisible(localMaps[f].planes, center, radius)) continue;
                skinnedOffset(*inst, i, *mesh);
                localShadowItems[f].push_back(local);
            }
        }
        // The rain's occluders are the shadow casters, translucent ones solid (a glass roof keeps the rain off); none
        // while nothing falls or lies around the camera (RainRenderer::idle: the map is only cleared).
        if (raining && !rain.idle() && sphereVisible(rainPlanes, center, radius)) {
            Item item{0, 0.0f, i, nullptr, true};
            if (m.alphaCutoff > 0.0f) {
                item.pipeline = surfaceMaskPipeline(*surface, DepthPass::Occluder);
                item.key =
                    (std::uint64_t(1) << 62) | (std::uint64_t(surfaceIndex & 0xfff) << 48) | materialKey | meshKey;
            } else {
                item.pipeline = surfaceShadowPipeline(*surface, m.doubleSided, DepthPass::Occluder);
                item.key = (std::uint64_t(surface->shadowVertex ? surfaceIndex : 0) << 49) |
                           (std::uint64_t(m.doubleSided ? 1 : 0) << 48) | meshKey;
                item.material = false;
            }
            if (item.pipeline) {
                skinnedOffset(*inst, i, *mesh);
                rainItems.push_back(item);
            }
        }
        if (cascades == 0) continue;
        const float away = glm::length(center - cameraPos);
        const bool slight = radius < settings.shadowCasterMinSize * away;
        const bool mapped = translucent && effects.translucentShadows == TranslucentShadows::Map;
        if (mapped && !ensureTransmittance()) continue;
        Item item{0, 0.0f, i, nullptr, true};
        if (mapped) {
            item.pipeline = surfaceTransmittancePipeline(*surface, m.doubleSided);
            item.key = (std::uint64_t(surfaceIndex & 0xfff) << 49) | (std::uint64_t(m.doubleSided ? 1 : 0) << 48) |
                       materialKey | meshKey;
        } else if (translucent || m.alphaCutoff > 0.0f) {
            item.pipeline = surfaceMaskPipeline(*surface);
            item.key = (std::uint64_t(1) << 62) | (std::uint64_t(surfaceIndex & 0xfff) << 48) | materialKey | meshKey;
        } else {
            item.pipeline = surfaceShadowPipeline(*surface, m.doubleSided);
            item.key = (std::uint64_t(surface->shadowVertex ? surfaceIndex : 0) << 49) |
                       (std::uint64_t(m.doubleSided ? 1 : 0) << 48) | meshKey;
            item.material = false;
        }
        if (!item.pipeline) continue;
        auto& lists = mapped ? transmittanceItems : shadowItems;
        for (int c = 0; c < shadow.count; ++c) {
            if (slight && c > 0) break;
            const glm::vec4 p = shadow.viewProj[std::size_t(c)] * glm::vec4(center, 1.0f);
            const glm::vec2 s = lightScale[std::size_t(c)];
            if (std::abs(p.x) > 1.0f + radius * s.x || std::abs(p.y) > 1.0f + radius * s.y ||
                p.z > 1.0f + radius * lightScaleZ[std::size_t(c)])
                continue;
            if (cullSun && (settings.shadowCasterPadding || !deformed(*mesh))) {
                const auto layer = std::size_t(c);
                const float padded = radius + sliceGuard(layer);
                const float start = c ? shadow.splits[layer - 1] : view.nearPlane;
                if (!reachesSlice(planes, cameraPos, cameraFwd, towardSun, center, padded, start, shadow.splits[layer],
                                  shadowFloor))
                    continue;
            }
            skinnedOffset(*inst, i, *mesh); // every caster path draws the skinned vertices
            Item draw = item;
            if (settings.shadowLod && c > 0 && shadow.splits[std::size_t(c - 1)] >= settings.shadowLodMinDepth &&
                !item.material && mesh->shadowProxy && !deformed(*mesh) && mesh->proxyTexelSize > 0 &&
                shadow.texel[std::size_t(c)] >= mesh->proxyTexelSize * maxScale(model)) {
                const auto* proxy = scene.meshes.get(mesh->shadowProxy);
                if (proxy && !deformed(*proxy) && proxy->indexCount < mesh->indexCount) {
                    draw.proxy = mesh->shadowProxy;
                    draw.key = (draw.key & ~0xffffffull) | (draw.proxy.index & 0xffffffu);
                    ++stats.shadowProxies;
                }
            }
            lists[std::size_t(c)].push_back(draw);
        }
    }
    if (!skin(commands)) std::fill(skinnedOffsets.begin(), skinnedOffsets.end(), kNotSkinned); // the bind pose
    for (RayCaster& c : rayCasters) c.skinned = skinnedVerticesOf(c.slot);
    stats.skinnedInstances = std::uint32_t(skinJobs.size());
    stats.skinnedVertices = skinnedVertices;
    stats.skinnedReused = skinnedReusedCount;
    stats.skinningGpuMs = skinningGpuMs;
    lookAgain = false;
    if (reuse) {
        while (oldCaster < depthCasters.size()) invalidateDepth(depthCasters[oldCaster++].sphere);
        lookAgain = cameraPos != prevCameraPos ||
                    std::ranges::all_of(dirtyRows, [](const auto& row) { return row == glm::uvec4(~0u); });
    }
    depthCasters.swap(nextCasters);
    stats.clusterDepthReused = reuse;
    // Of what is drawn alike the instances with a place in the prepass come first, the near ones before the far.
    std::sort(opaque.begin(), opaque.end(), [](const Item& a, const Item& b) {
        return std::tuple(a.key, a.depth == nullptr, a.distance) < std::tuple(b.key, b.depth == nullptr, b.distance);
    });
    if (waterNear > 0.0f) std::ranges::stable_partition(opaque, [](const Item& item) { return !item.near; });
    for (std::vector<Item>* blended : {&laid, &transparent})
        std::sort(blended->begin(), blended->end(),
                  [](const Item& a, const Item& b) { return a.distance > b.distance; });
    deformSurfaces(scene, commands, fu);
    instanceData.clear();
    buildBatches(scene, opaque, opaqueBatches);
    lodDepth.valid = false;
    if ((!sceneHiZ || settings.clusterLodAudit) && settings.clusterLodErrorPixels > 0 && settings.clusterLodHiZ &&
        settings.clusterCulling && settings.occlusionCulling && !scene.occluders.empty())
        lodDepth.build(fu.viewProj, view.nearPlane, scene.occluders);
    if (residentScene != scene.serial) {
        resetArena();
        residentScene = scene.serial;
    }
    // A one-pixel guard contains the whole TAA sequence. Jitter must
    // not invalidate the packed baseline on a stationary camera.
    auto cutPlanes = planes;
    if (taa && settings.gpuDrivenClusters && device->caps().indexedCommandLists) {
        auto stable = viewProjStable;
        for (int i = 0; i < 4; ++i) {
            stable[i].x *= float(rw) / (float(rw) + 2.f);
            stable[i].y *= float(rh) / (float(rh) + 2.f);
        }
        cutPlanes = frustumPlanes(stable);
    }
    selectClusterLod(commands, scene, cutPlanes, occlusion, cameraPos, cameraFwd, view.nearPlane,
                     std::abs(proj[1][1]) * .5f * float(rh), fu.viewProj);
    stats.clusterWorkspaceBytes = workspace();
    const bool needDepth = stats.clusterLodCommands || (pages.roots && drivenZ);
    stats.clusterDepthTemporal = temporal && !stats.clusterDepthBypassed && needDepth;
    if (!stats.clusterDepthTemporal) stats.clusterDepthReused = false;
    // Projected marks such as a distant crown's shadow need their vertex shader. Keep the
    // order of the transparent pass and never draw a mark twice if rays can already meet it.
    pathMarks.clear();
    if (pathTracing && hdrFormat == TextureFormat::Rgba16Float) {
        for (const Item& item : laid) {
            const auto& d = scene.instances.slot(item.slot)->desc;
            const auto& m = scene.materials.get(d.material)->desc;
            if (!d.rayTraced && m.blend == BlendMode::AlphaBlend && m.softness == 0.0f) pathMarks.push_back(item);
        }
    }
    buildBatches(scene, pathMarks, pathMarkBatches);
    buildBatches(scene, laid, laidBatches);
    buildBatches(scene, transparent, transparentBatches);
    const auto byKey = [](const Item& a, const Item& b) { return a.key < b.key; };
    std::uint32_t transmittanceMask = 0;
    for (int c = 0; c < shadow.count; ++c) {
        const auto cascade = std::size_t(c);
        std::sort(shadowItems[cascade].begin(), shadowItems[cascade].end(), byKey);
        buildBatches(scene, shadowItems[cascade], shadowBatches[cascade]);
        stats.shadowInstances += std::uint32_t(shadowItems[cascade].size());
        std::sort(transmittanceItems[cascade].begin(), transmittanceItems[cascade].end(), byKey);
        buildBatches(scene, transmittanceItems[cascade], transmittanceBatches[cascade]);
        stats.transmittanceInstances += std::uint32_t(transmittanceItems[cascade].size());
        if (transmittanceItems[cascade].empty()) continue;
        transmittanceMask |= 1u << c;
        fu.transmittanceBias[c] =
            kTransmittanceBias * float(kTransmittanceScale) * shadow.texel[cascade] * lightScaleZ[cascade];
    }
    if (transmittanceMask != 0)
        fu.shadowTransmittance =
            glm::vec4(float(transmittanceMask), 1.0f / float(transmittanceMap.desc().width), 0.0f, 0.0f);
    // Where the prepass is read for more than its depth: around the eye, and above the bed of an open sea.
    fu.shadowTransmittance.w = denoisedUpscale ? -std::numeric_limits<float>::max() : seaFloor;
    if (gbuffer && !shadowQueries && !rayIndirect && !rayWater && !rayMirror && !denoisedUpscale && !pathTracing) {
        constexpr float kEverywhere = std::numeric_limits<float>::max();
        float read = 0.0f;
        if (rayReflections) read = std::max(read, mirrorReach);
        if (rayGather) read = std::max(read, settings.indirectRange > 0.0f ? settings.indirectRange : kEverywhere);
        if (screenReflections) read = std::max(read, detailRange > 0.0f ? detailRange : kEverywhere);
        if (read > 0.0f && read < kEverywhere) fu.shadowTransmittance.z = 1.0f / read;
    }
    for (std::size_t f = 0; f < localMaps.size(); ++f) {
        std::sort(localShadowItems[f].begin(), localShadowItems[f].end(), byKey);
        buildBatches(scene, localShadowItems[f], localShadowBatches[f]);
        stats.localShadowInstances += std::uint32_t(localShadowItems[f].size());
    }
    std::sort(rainItems.begin(), rainItems.end(), byKey);
    buildBatches(scene, rainItems, rainBatches);
    stats.rainOccluders = std::uint32_t(rainItems.size());
    // The layers of the water's bed map that are out of date (the camera moved on, the bed or the level changed).
    std::array<bool, WaterRenderer::kBedLayers> bedStale{};
    if (waterMode != Water::Off) bedStale = water.prepareBed(*scene.water, cameraPos, waterMode, bedStamp);
    for (std::size_t layer = 0; layer < bedItems.size(); ++layer) {
        bedBatches[layer].clear();
        if (!bedStale[layer]) continue;
        std::sort(bedItems[layer].begin(), bedItems[layer].end(), byKey);
        buildBatches(scene, bedItems[layer], bedBatches[layer]);
    }
    velocityData.clear();
    velocityBatches.clear();
    velocityCutoutBatches.clear();
    std::sort(moved.begin(), moved.end(), [&scene](const Item& a, const Item& b) {
        return scene.instances.slot(a.slot)->desc.mesh.index < scene.instances.slot(b.slot)->desc.mesh.index;
    });
    for (const Item& item : moved) {
        const InstanceEntry& inst = *scene.instances.slot(item.slot);
        const MeshEntry* mesh = scene.meshes.get(inst.desc.mesh);
        const MaterialEntry* material = scene.materials.get(inst.desc.material);
        const bool cutOut = material && material->desc.blend == BlendMode::Opaque && material->desc.alphaCutoff > 0.0f;
        std::vector<Batch>& batches = cutOut ? velocityCutoutBatches : velocityBatches;
        const gpu::BufferBinding current = skinnedVerticesOf(item.slot);
        if (current.buffer) {
            const bool hasPrevious = !skinnedReset && inst.skinnedFrame != ~0ull && inst.skinnedFrame + 1 == frameIndex;
            const gpu::BufferBinding previous =
                hasPrevious ? gpu::BufferBinding{skinned[(frameIndex & 1) ^ 1],
                                                 inst.skinnedOffset * std::uint32_t(sizeof(Vertex))}
                            : current;
            batches.push_back({cutOut ? &velocitySkinCutoutPipeline : &velocitySkinPipeline, mesh, nullptr,
                               std::uint32_t(velocityData.size()), 1, current, previous});
        } else {
            if (batches.empty() || batches.back().mesh != mesh || batches.back().vertices.buffer ||
                batches.back().first + batches.back().count != velocityData.size())
                batches.push_back({cutOut ? &velocityCutoutPipeline : &velocityObjPipeline, mesh, nullptr,
                                   std::uint32_t(velocityData.size()), 0});
            batches.back().count++;
        }
        velocityData.push_back({inst.desc.transform, inst.previous});
    }
    stats.instances = std::uint32_t(opaque.size() + laid.size() + transparent.size());
    stats.movedInstances = std::uint32_t(moved.size());
    // Timed ranges (gpu::Caps::gpuPassTiming): docs/render.md, "Statistics".
    commands.beginTiming("upload");
    const bool buffers = ensureBuffers(commands);
    commands.endTiming();
    if (!buffers) {
        commands.popDebugGroup();
        return;
    }

    panesSeen = rayReflections && (panesSeen || panes);
    // ---- 0. Ray tracing: the acceleration structures (skinned ones after the skinning pass) and the tables
    bool rayMask = false; // the top level and the prepass targets are ready
    if (rayTraced) {
        RayTracingStats rs;
        const RayTargets targets{.gbuffer = gbuffer,
                                 .local = localShadows > 0,
                                 .reflections = rayReflections,
                                 .panes = panesSeen,
                                 .indirect = rayIndirect,
                                 .gather = rayGather,
                                 .water = rayWater,
                                 .waterMirror = rayMirror,
                                 .probeCascades = probes ? probeCascades : 0,
                                 .probeData = probes && probeFlags != 0,
                                 .temporal = rayTemporal,
                                 .denoiseInputs = denoisedUpscale,
                                 .path = livePath,
                                 .pathMarks = !pathMarks.empty()};
        commands.beginTiming("accel");
        rayMask = rayTracing.ensureTargets(rw, rh, depthFormat, targets);
        if (rayMask) {
            rayTracing.beginFrame();
            const gpu::Buffer& posed = skinned[frameIndex & 1];
            const RayKinds kinds{.exact = shadowQueries || waterSky || pathTracing || rayReflections || rayIndirect ||
                                          rayWater || rayMirror,
                                 .light = probes && !pathTracing};
            rayMask = rayTracing.build(commands, scene, rayCasters, hitData, shadowQueries || waterSky, kinds,
                                       skinJobs.empty() || !posed ? gpu::BufferRef{} : gpu::BufferRef(posed),
                                       settings.rayHitTextures, rs);
        }
        commands.endTiming();
        stats.rayInstances = rs.instances;
        stats.rayBuilds = rs.builds;
        stats.rayRefits = rs.refits;
        stats.rayCompactions = rs.compactions;
        stats.rayTopRefit = rs.topRefit;
        stats.rayMemoryBytes = rayTracing.memoryBytes();
        stats.hitTextures = rs.hitTextures;
        stats.hitColorTexturesWanted = rs.hitColorWanted;
        stats.hitDataTexturesWanted = rs.hitDataWanted;
        stats.rayHitSurfaces = rs.surfaceHits;
    }
    const bool pathFrame = pathTracing && rayMask && (livePath || pathTracer.ensureTargets(rw, rh));
    std::uint32_t rayBits = pathFrame ? 2048u : 0u;
    if (nearLight) fu.rayLighting.z = 1.0f / std::max(settings.indirectRange, .1f);
    if (settings.reflectionRange > 0.0f) fu.rayLighting.w = 1.0f / settings.reflectionRange;
    if (rayMask && !pathFrame) {
        rayBits = (rayShadows ? 1u : 0u) | (rayOcclusion ? 2u : 0u) | (localShadows > 0 ? 4u : 0u) |
                  (rayReflections ? 8u : 0u) | (rayIndirect ? 16u : 0u) | (probes ? 32u : 0u);
        if (probes) {
            glm::vec3 center = view.probeCenter.value_or(cameraPos);
            const bool local = effects.indirectLight == IndirectLight::Hybrid && view.indirectFrame.has_value();
            if (local) {
                const auto& frame = *view.indirectFrame;
                center = glm::transpose(glm::mat3(frame)) * (center - glm::vec3(frame[3]));
                fu.probeX = glm::vec4(glm::vec3(frame[0]), frame[3].x);
                fu.probeY = glm::vec4(glm::vec3(frame[1]), frame[3].y);
                fu.probeZ = glm::vec4(glm::vec3(frame[2]), frame[3].z);
                fu.rayLighting.y = 1.0f;
            }
            fu.probeCenter = glm::vec4(center, 0.0f);
            const auto grid = rayTracing.placeProbes(center, settings.probeSpacing, probeCascades, probeFlags, local);
            float spacing = grid.spacing;
            for (std::size_t c = 0; c < std::size_t(grid.cascades); ++c, spacing *= 2.0f)
                fu.probeGrid[c] = glm::vec4(glm::vec3(grid.first[c]), spacing);
            fu.probeCounts = glm::vec4(glm::vec3(grid.counts), float(RayTracing::kIrradianceTile));
            fu.probeAtlas = glm::vec4(float(RayTracing::kDistanceTile), kProbeBias * grid.spacing, float(grid.cascades),
                                      float(grid.flags));
        }
        fu.rayLighting.x = std::clamp(settings.reflectionRoughness, 0.05f, 1.0f);
    }
    // Screen-space occlusion: into alpha of the traced mask (its rgb the sun's when traced), else of its own mask.
    // Screen-space reflections: read where the previous frame's image is there to take the hits' color from.
    const bool tracedPrepass = rayMask && !pathFrame;
    const bool screenTargets = (screenOcclusion || screenReflections || screenDiffuse || screenLocal) &&
                               (tracedPrepass || screenPrepass) &&
                               screenSpace.ensureTargets({.width = rw,
                                                          .height = rh,
                                                          .depthFormat = depthFormat,
                                                          .imageFormat = hdrFormat,
                                                          .ownDepth = !tracedPrepass,
                                                          .occlusion = screenOcclusion,
                                                          .reflections = screenReflections,
                                                          .diffuse = screenDiffuse,
                                                          .localShadows = screenLocal});
    const bool screenAo = screenOcclusion && screenTargets;
    const bool screenShadows = screenLocal && screenTargets;
    if (screenShadows) rayBits |= 4u;
    const bool gather = screenDiffuse && screenTargets;
    const bool screenHistory = (screenReflections || screenDiffuse) && screenTargets;
    const bool screenReflect = screenReflections && screenTargets && screenSpace.historyValid() && !cut;
    if (!gather || cut) screenSpace.dropBounceHistory();
    stats.screenIndirect = gather && screenSpace.bounceHistory(view.indirectFrame);
    if (stats.screenIndirect) rayBits |= 128u;
    if (screenAo) rayBits |= 2u;
    if (!screenAo) screenSpace.dropOcclusionHistory();
    if (screenReflect) {
        rayBits |= 64u;
        fu.rayLighting.x = std::clamp(settings.reflectionRoughness, 0.05f, 1.0f);
    }
    stats.screenOcclusion = screenAo;
    stats.screenReflections = screenReflect;
    // ---- 0b. The clouds: the weather map, their shadow, the march and the sky cube; then their fields of the frame
    // uniforms and the light under them, for every pass after.
    updateSkyAir(fu);
    clouds.render(commands, settings,
                  {.weather = scene.weather ? &*scene.weather : nullptr,
                   .mode = cloudMode,
                   .cube = effects.skyCube,
                   .renderWidth = rw,
                   .renderHeight = rh,
                   .viewProjStable = viewProjStable,
                   .prevViewProjStable = fu.prevViewProj,
                   .cut = cut,
                   .sequence = sequenceIndex,
                   .maps = weatherMaps ? &weatherMaps : nullptr,
                   .sea = scene.water && effects.water != Water::Off ? water.fromAfar(*scene.water) : glm::vec4(0.0f)},
                  fu, stats);
    const bool clearSkyCube = fu.skyCube.x <= 0.0f;
    if (clearSkyCube) {
        if (!skyCubeTried) {
            skyCubeTried = true;
            skyCube.init(*device, pipelineCount); // logged when it fails
        }
        stats.skyCubeFaces = skyCube.draw(commands, fu);
    }
    const gpu::TextureSamplerBinding reflectedSky =
        clearSkyCube && skyCube.ready() ? skyCube.binding() : clouds.cubeBinding(noSkyCube, linearClamp);
    fu.options.x *= clouds.exposure();
    fu.options.w = float(rayBits);
    commands.pushUniforms(kVertex, 0, fu);
    commands.pushUniforms(kFragment, 0, fu);
    commands.pushUniforms(kFragment, 1, lu);

    cullClusters(commands, fu.viewProj, shadow);
    WaterRenderer::SlopeMap slopes{}, waterLight{};
    // cascade: the shadow map layer the batches are drawn into; -1: the camera's passes. prepass: the batches'
    // depth pipelines (the ray tracing prepass). localMap: a local light's shadow map (projected as cascade 0).
    enum class SunDepth { None, All, Static, Dynamic };
    bool nearApart = false;    // the camera's passes leave out what is near until OpaquePart::Near
    bool allDepthKept = false; // the camera's passes start from the depth of every opaque surface
    // Native lists may be split between two looks, so what they draw stays with the rest.
    const auto isNear = [](const Batch& b) { return b.near && !b.lodGpu; };
    const auto drawBatches = [&](gpu::RenderPass& pass, const std::vector<Batch>& batches, int cascade,
                                 std::uint32_t& counter, bool prepass = false, bool localMap = false,
                                 SunDepth sunDepth = SunDepth::None, OpaquePart part = OpaquePart::Solids) {
        const bool shadowPass = cascade >= 0;
        const gpu::GraphicsPipeline* pipeline = nullptr;
        const MaterialEntry* material = nullptr;
        const MeshEntry* mesh = nullptr;
        for (const Batch& b : batches) {
            const bool again = revealed && b.lodGpu;
            if (nearApart && isNear(b) != (part == OpaquePart::Near)) continue;
            if (part != OpaquePart::Near &&
                (part == OpaquePart::Revealed ? !again : b.plant != (part == OpaquePart::Plants) || again))
                continue;
            const auto* variant = prepass ? b.depth : b.pipeline;
            if (!variant) continue;
            const auto* batchPipeline = allDepthKept && !prepass && !shadowPass && b.depth
                                            ? variant->forKeptDepth(*device, pipelineCount)
                                            : variant->forMesh(*b.mesh, *device, pipelineCount);
            if (!batchPipeline) continue;
            if ((sunDepth == SunDepth::Static && !b.fixedShadow) || (sunDepth == SunDepth::Dynamic && b.fixedShadow))
                continue;
            if (batchPipeline != pipeline) {
                pass.bindPipeline(*batchPipeline);
                pipeline = batchPipeline;
            }
            const MaterialEntry* batchMaterial = prepass && !b.depthMaterial ? nullptr : b.material;
            if (batchMaterial && batchMaterial != material) {
                bindMaterial(pass, scene, *batchMaterial, shadowPass, localMap, slopes, waterLight);
                material = batchMaterial;
            }
            if (b.lodGpu) {
                pass.bindVertexBuffer(0, {b.mesh->vertices});
                pass.bindIndexBuffer({lodIndices}, gpu::IndexFormat::Uint32);
                mesh = nullptr;
            } else if (b.vertices.buffer) {
                pass.bindVertexBuffer(0, b.vertices);
                if (b.previous.buffer) pass.bindVertexBuffer(1, b.previous);
                pass.bindIndexBuffer({b.mesh->indices}, gpu::IndexFormat::Uint32);
                mesh = nullptr;
            } else if (b.mesh != mesh) {
                pass.bindVertexBuffer(0, {b.mesh->vertices});
                pass.bindIndexBuffer({b.mesh->indices}, gpu::IndexFormat::Uint32);
                mesh = b.mesh;
            }
            const shader::DrawUniforms du{glm::vec4(float(b.first), shadowPass ? float(cascade) : 0.0f,
                                                    shadowPass ? 1.0f : 0.0f, b.sharedVertices ? 1.0f : 0.f)};
            pass.pushUniforms(kVertex, 1, du);
            if (b.lodGpu) {
                if (stats.clusterLodCommands && drivenReady &&
                    pass.drawIndexedList(std::uint32_t(b.lodFirst), b.count)) {
                    if (!prepass) ++stats.clusterLodLists;
                } else
                    pass.drawIndexedIndirect(listArgs(), std::uint32_t(b.lodFirst) * 20,
                                             stats.clusterLodCommands ? b.count : 1);
                ++counter;
                continue;
            }
            if (b.indirect) {
                const auto groups = std::uint32_t(b.mesh->clusters.size());
                pass.drawIndexedIndirect(clusterDraws, b.indirect - 1, groups);
                counter += groups;
                if (sunDepth != SunDepth::None) stats.shadowTriangles += b.mesh->indexCount / 3;
                continue;
            }
            const auto submit = [&](std::uint32_t first, std::uint32_t count) {
                if (!count) return;
                pass.drawIndexed(count, b.count, first);
                if (sunDepth != SunDepth::None) stats.shadowTriangles += std::uint64_t(count / 3) * b.count;
                ++counter;
            };
            if (b.adaptive) {
                for (std::size_t i = 0; i < b.lodCount; ++i) {
                    const auto& range = lodRanges[b.lodFirst + i];
                    submit(range.first, range.count);
                }
                continue;
            }
            // Only partition a single rigid instance. Keep instanced batches and custom deformation intact.
            const bool cameraPass = &batches == &opaqueBatches;
            const auto* custom =
                settings.clusterCulling && b.material ? surfaces.get(b.material->desc.surface) : nullptr;
            if (settings.clusterCulling && b.count == 1 && !b.mesh->clusters.empty() &&
                ((cameraPass && (!custom || !custom->shadowVertex)) ||
                 (b.pipeline == &shadowPipeline && sunDepth != SunDepth::None))) {
                const auto& model = instanceData[b.first].model;
                std::uint32_t first = 0, count = 0;
                for (const auto& group : b.mesh->clusters) {
                    const glm::vec3 center(model * glm::vec4(group.center, 1));
                    const float r = boxRadius(model, group.halfExtent);
                    bool skip;
                    if (cameraPass)
                        skip = !sphereVisible(planes, center, r) ||
                               (prepass && nearDepth && glm::length(center - cameraPos) - r > depthReach) ||
                               occlusion.hidden(center, r) || wallDepth.hides(model, group.halfExtent, center);
                    else {
                        const auto k = std::size_t(cascade);
                        const auto p = shadow.viewProj[k] * glm::vec4(center, 1);
                        skip =
                            std::abs(p.x) > 1 + r * lightScale[k].x || std::abs(p.y) > 1 + r * lightScale[k].y ||
                            p.z > 1 + r * lightScaleZ[k] ||
                            (cullSun && sunDepth != SunDepth::Static &&
                             !reachesSlice(planes, cameraPos, cameraFwd, towardSun, center, r + sliceGuard(k),
                                           k ? shadow.splits[k - 1] : view.nearPlane, shadow.splits[k], shadowFloor));
                    }
                    if (skip) {
                        stats.clusterTrianglesCulled += group.count / 3;
                        submit(first, count);
                        count = 0;
                    } else {
                        if (!count) first = group.first;
                        count += group.count;
                    }
                }
                submit(first, count);
            } else
                submit(0, b.mesh->indexCount);
        }
    };
    const gpu::BufferRef instances(instanceBuffer);
    const gpu::TextureSamplerBinding noShadowBinding{dummyShadow, shadowSampler};

    // ---- 0c. The rain occlusion map (the casters' depth along the rain, drawn as cascade 0 of a frame with its
    // projection), then the weather maps' rain regions; before every pass that runs the surfaces.
    if (raining) {
        commands.beginTiming("rain_map");
        shader::FrameUniforms mapFrame = fu;
        mapFrame.shadowViewProj[0] = rain.viewProj();
        const gpu::DepthTarget dt{
            .texture = rain.occlusion(), .store = gpu::StoreOp::Store, .clearDepth = 1.0f, .cycle = true};
        if (gpu::RenderPass pass = commands.beginRenderPass(std::span<const gpu::ColorTarget>{}, &dt)) {
            pass.pushUniforms(kVertex, 0, mapFrame);
            pass.pushUniforms(kFragment, 0, mapFrame);
            pass.bindStorageBuffers(kVertex, 0, {&instances, 1});
            pass.bindSampler(kFragment, 0, noShadowBinding);
            std::uint32_t draws = 0;
            drawBatches(pass, rainBatches, 0, draws);
            pass.end();
        }
        commands.pushUniforms(kVertex, 0, fu);
        commands.pushUniforms(kFragment, 0, fu);
        rain.updateMaps(commands, weatherMaps, *scene.weather, pointClamp, stats);
        commands.endTiming();
    }
    // ---- 0d. The water's bed map: the layers that are out of date, each from the depth of the bed's instances seen
    // from straight above (drawn as cascade 0 of a frame with the layer's projection).
    if (std::find(bedStale.begin(), bedStale.end(), true) != bedStale.end()) {
        commands.beginTiming("water_bed");
        for (int layer = 0; layer < WaterRenderer::kBedLayers; ++layer) {
            if (!bedStale[std::size_t(layer)]) continue;
            shader::FrameUniforms mapFrame = fu;
            mapFrame.shadowViewProj[0] = water.bedViewProj(layer);
            const gpu::DepthTarget dt{
                .texture = water.bedDepth(), .store = gpu::StoreOp::Store, .clearDepth = 1.0f, .cycle = true};
            if (gpu::RenderPass pass = commands.beginRenderPass(std::span<const gpu::ColorTarget>{}, &dt)) {
                pass.pushUniforms(kVertex, 0, mapFrame);
                pass.pushUniforms(kFragment, 0, mapFrame);
                pass.bindStorageBuffers(kVertex, 0, {&instances, 1});
                pass.bindSampler(kFragment, 0, noShadowBinding);
                std::uint32_t draws = 0;
                drawBatches(pass, bedBatches[std::size_t(layer)], 0, draws);
                pass.end();
                if (water.resolveBed(commands, layer, pointClamp)) ++stats.waterBedDraws;
            }
        }
        commands.pushUniforms(kVertex, 0, fu);
        commands.pushUniforms(kFragment, 0, fu);
        commands.endTiming();
    }
    // Surface sampler 14 (the clouds' shadow and the rain's maps) and the samplers of the HDR pass's frame that the
    // G-buffer entries declare before it, bound with placeholders in the prepasses.
    const gpu::TextureSamplerBinding weatherMapsBinding{
        (clouds.shadows() || raining) && weatherMaps ? gpu::TextureRef(weatherMaps) : gpu::TextureRef(white),
        linearClamp};
    const auto bindPrepassFrame = [&](gpu::RenderPass& pass) {
        pass.bindSampler(kFragment, 0, noShadowBinding);
        pass.bindSampler(kFragment, 5, {dummyTransmittance, linearClamp});
        const gpu::TextureSamplerBinding whites[] = {{white, pointClamp}, {white, pointClamp},  {white, pointClamp},
                                                     {white, pointClamp}, {white, linearClamp}, {white, linearClamp}};
        pass.bindSamplers(kFragment, 6, whites);
        pass.bindSampler(kFragment, 12, {areaTable, pointClamp});
        pass.bindSampler(kFragment, 13, noShadowBinding);
        pass.bindSampler(kFragment, 14, weatherMapsBinding);
        pass.bindSampler(kFragment, 15, {noSkyCube, linearClamp});
    };

    // Motion vectors from a depth of this frame: the camera's motion, then the instances that moved.
    bool velocityDrawn = false;
    const auto drawVelocity = [&](const gpu::Texture& depthTexture) {
        {
            // Equal unjittered projections give zero camera velocity at every depth. The clear
            // supplies it, and moved meshes still overwrite their pixels in the passes below.
            const bool cameraMoved = fu.viewProjStable != fu.prevViewProj;
            const gpu::ColorTarget color{
                .texture = velocity, .load = cameraMoved ? gpu::LoadOp::DontCare : gpu::LoadOp::Clear, .cycle = true};
            gpu::RenderPass pass = commands.beginRenderPass(color);
            if (pass) {
                if (cameraMoved) {
                    pass.bindPipeline(velocityPipeline);
                    pass.bindSampler(kFragment, 0, {depthTexture, pointClamp});
                    pass.draw(3);
                }
                pass.end();
            }
        }
        if (!velocityBatches.empty()) {
            const gpu::ColorTarget color{.texture = velocity, .load = gpu::LoadOp::Load};
            const gpu::DepthTarget dt{.texture = depthTexture, .load = gpu::LoadOp::Load, .store = gpu::StoreOp::Store};
            gpu::RenderPass pass = commands.beginRenderPass(color, &dt);
            if (pass) {
                const gpu::BufferRef movedBuffer(velocityBuffer);
                pass.bindStorageBuffers(kVertex, 0, {&movedBuffer, 1});
                std::uint32_t draws = 0;
                drawBatches(pass, velocityBatches, -1, draws);
                pass.end();
            }
        }
        if (!velocityCutoutBatches.empty()) {
            const gpu::ColorTarget color{.texture = velocity, .load = gpu::LoadOp::Load};
            gpu::RenderPass pass = commands.beginRenderPass(color);
            if (pass) {
                const gpu::BufferRef movedBuffer(velocityBuffer);
                pass.bindStorageBuffers(kVertex, 0, {&movedBuffer, 1});
                pass.bindSampler(kFragment, 0, {depthTexture, pointClamp});
                std::uint32_t draws = 0;
                drawBatches(pass, velocityCutoutBatches, -1, draws);
                pass.end();
            }
        }
        velocityDrawn = true;
    };

    // ---- 0. Ray tracing: the camera's depth (and G-buffer) of the opaque surfaces, then the traced effects
    glm::vec4 waterShadowRays{};
    bool waterFloorTraced = false; // RayTracing::waterFloor() holds this frame's
    bool panesTraced = false;      // RayTracing::paneMirror() does
    shader::RayHitUniforms hu{};
    hu.params =
        glm::vec4(std::clamp(settings.reflectionRoughness, 0.05f, 1.0f), kRayNormalOffset, kRayLightLength, 0.0f);
    hu.rotation = frameRotation(sequenceIndex);
    if (rayMask && !pathFrame) {
        WaterRenderer::RayView sea;
        if (scene.water && effects.water != Water::Off) sea = water.describeToRays(*scene.water, hu);
        rayTracing.setSurroundings({reflectedSky, sea.waves, sea.bed, sea.displacement, sea.shelter});
    }
    const gpu::Texture* sceneZ = nullptr;
    bool denoiseInputs = false; // the denoising upscaler's G-buffer inputs are written
    if (denoisedUpscale && !rayMask) denoiseInputs = rayTracing.writeDenoiseInputs(commands, false);
    if (rayMask) {
        commands.beginTiming("prepass");
        {
            const gpu::DepthTarget dt{
                .texture = rayTracing.depth(), .store = gpu::StoreOp::Store, .clearDepth = 0.0f, .cycle = true};
            const gpu::ColorTarget colors[] = {{.texture = rayTracing.gbufferNormal(), .cycle = true},
                                               {.texture = rayTracing.gbufferAlbedo(), .cycle = true}};
            gpu::RenderPass pass = commands.beginRenderPass(
                gbuffer ? std::span<const gpu::ColorTarget>(colors) : std::span<const gpu::ColorTarget>{}, &dt);
            if (pass) {
                pass.bindStorageBuffers(kVertex, 0, {&instances, 1});
                bindPrepassFrame(pass);
                std::uint32_t draws = 0;
                drawBatches(pass, opaqueBatches, -1, draws, true);
                sceneZ = &rayTracing.depth();
                pass.end();
            }
        }
        commands.beginTiming("motion");
        if (rayTemporal || rayGather || (livePath && velocity)) drawVelocity(rayTracing.depth());
        commands.endTiming();
        if (denoisedUpscale && !pathFrame) denoiseInputs = rayTracing.writeDenoiseInputs(commands, true);
        commands.endTiming();
        const float cone = std::clamp(env.sunAngularRadius * std::max(settings.shadowSoftness, 0.0f), 0.0f, 0.2f);
        const shader::RayTracingUniforms ru{
            glm::vec4(rayShadows ? float(std::clamp(settings.shadowRays, 1, 8)) : 0.0f, std::tan(cone),
                      kRayShadowLength, kRayNormalOffset),
            glm::vec4(rayOcclusion ? float(std::clamp(settings.occlusionRays, 1, 8)) : 0.0f, occlusionReach,
                      std::clamp(settings.occlusionStrength, 0.0f, 1.0f), 0.0f),
            glm::vec4(cone > 0.0f && settings.shadowRays > 0 ? float(kRayDenoiseShadowRadius) : 0.0f,
                      kRayDenoiseTolerance, rayOcclusion ? float(kRayDenoiseOcclusionRadius) : 0.0f, 0.0f),
            glm::vec4(float(localShadows), hardLocalShadows ? 1.0f : 0.0f, 0.0f,
                      std::max(settings.backlightRange, 0.0f))};
        if (rayShadows || waterSky || (rayGather && scene.water && !stats.raysIdle)) {
            waterShadowRays = ru.shadow;
            waterShadowRays.w = float(waterSky || rayShadows ? QUENCH_RT_MASK_CASTER : QUENCH_RT_MASK_LIGHT_CASTER);
        }
        const RayFiltering filtering = effects.upscaling == Upscaling::TemporalDenoised ? RayFiltering::Raw
                                       : rayTemporal                                    ? RayFiltering::Temporal
                                                                                        : RayFiltering::Spatial;
        const FilterInputs inputs{.depth = rayTracing.depth(),
                                  .previousDepth = rayTracing.previousDepth(),
                                  .velocity = rayTemporal ? gpu::TextureRef(velocity) : gpu::TextureRef(white),
                                  .reset = cut};
        commands.beginTiming("raytrace");
        if (shadowQueries) rayTracing.traceShadows(commands, ru, lu, inputs, filtering);
        if (probes) stats.probes = rayTracing.updateProbes(commands, hu, lu, cut, settings.probeUpdatePeriod);
        hu.params.w = probes && rayTracing.probesValid() ? 1.0f : 0.0f;
        if (rayReflections) {
            FilterInputs mirrored = inputs;
            if (!mirrorArea.whole()) mirrored.area = mirrorArea.pixels(rw, rh);
            rayTracing.traceReflections(commands, hu, lu, mirrored, filtering);
        }
        if (panes) {
            commands.beginTiming("panes");
            // The nearest pane of each pixel, on top of the opaque scene's depth: a town has more windows behind its
            // walls than in front of them. Pixels without one keep that depth and send no ray (rt_mirror_mask_fs).
            if (auto copy = commands.beginCopyPass()) {
                copy.copy(gpu::TextureRegion{.texture = rayTracing.depth()},
                          gpu::TextureRegion{.texture = rayTracing.paneDepth()}, true);
                copy.end();
            }
            const gpu::DepthTarget dt{
                .texture = rayTracing.paneDepth(), .load = gpu::LoadOp::Load, .store = gpu::StoreOp::Store};
            const gpu::ColorTarget colors[] = {{.texture = rayTracing.paneNormal(), .cycle = true},
                                               {.texture = rayTracing.paneAlbedo(), .cycle = true}};
            if (gpu::RenderPass pass = commands.beginRenderPass(colors, &dt)) {
                pass.bindStorageBuffers(kVertex, 0, {&instances, 1});
                bindPrepassFrame(pass);
                std::uint32_t draws = 0;
                drawBatches(pass, laidBatches, -1, draws, true);
                drawBatches(pass, transparentBatches, -1, draws, true);
                pass.end();
                rayTracing.tracePanes(commands, hu, lu, paneArea.whole() ? gpu::Rect{} : paneArea.pixels(rw, rh));
                panesTraced = true;
            }
            commands.endTiming();
        }
        if (rayIndirect) rayTracing.traceIndirect(commands, hu, lu, inputs, filtering);
        if (rayGather) {
            // The HDR target still holds the last frame's image: this frame's main pass is the next to write it.
            stats.gatherRays =
                rayTracing.gatherLight(commands, hu, lu,
                                       {.image = imageDrawn && !cut ? gpu::TextureRef(hdr) : gpu::TextureRef{},
                                        .velocity = velocity,
                                        .reset = cut});
            if (stats.gatherRays > 0) {
                rayBits |= 512u;
                fu.options.w = float(rayBits);
                commands.pushUniforms(kVertex, 0, fu);
                commands.pushUniforms(kFragment, 0, fu);
            }
        }
        if (rayWater) {
            const auto& w = *scene.water;
            // A floor deeper than this, or a way through the water longer than it, is not met (the screen's image
            // then).
            hu.water = glm::vec4(w.level, 1.0f / 1.333f, 64.0f, 0.0f);
            hu.waterBounds = glm::vec4(w.centre, w.halfExtent);
            rayTracing.traceWater(commands, hu, lu);
            waterFloorTraced = true;
        }
        commands.endTiming();
    }
    // ---- 0b. Screen-space effects: the depth (and G-buffer) of the opaque surfaces where nothing is traced (also read
    // by the local shadow maps' screen pass), then GTAO and the reflections. Positions are camera-relative (precise far
    // from the origin).
    const glm::mat4 relativeViewProj = projJ * glm::mat4(glm::mat3(view.view));
    if (screenPrepass && (screenAo || screenReflect || gather || screenShadows)) {
        commands.beginTiming("prepass");
        const gpu::DepthTarget dt{
            .texture = screenSpace.depth(), .store = gpu::StoreOp::Store, .clearDepth = 0.0f, .cycle = true};
        const gpu::ColorTarget colors[] = {{.texture = screenSpace.gbufferNormal(), .cycle = true},
                                           {.texture = screenSpace.gbufferAlbedo(), .cycle = true}};
        gpu::RenderPass pass = commands.beginRenderPass(
            screenReflections ? std::span<const gpu::ColorTarget>(colors) : std::span<const gpu::ColorTarget>{}, &dt);
        if (pass) {
            pass.bindStorageBuffers(kVertex, 0, {&instances, 1});
            bindPrepassFrame(pass);
            drawBatches(pass, opaqueBatches, -1, stats.screenPrepassDraws, true);
            sceneZ = &screenSpace.depth();
            pass.end();
        }
        commands.endTiming();
    }
    if (needDepth && sceneHiZ && !pathTracing && !temporal) {
        commands.beginTiming("scene Hi-Z");
        if (!sceneZ && !rayTraced && !screenPrepass) {
            const gpu::DepthTarget dt{.texture = depth, .store = gpu::StoreOp::Store, .clearDepth = 0.f, .cycle = true};
            auto pass = commands.beginRenderPass(std::span<const gpu::ColorTarget>{}, &dt);
            if (pass) {
                pass.bindStorageBuffers(kVertex, 0, {&instances, 1});
                bindPrepassFrame(pass);
                drawBatches(pass, opaqueBatches, -1, stats.clusterDepthDraws, true);
                pass.end();
                sceneZ = &depth;
            }
        }
        if (sceneZ && buildDrivenDepth(commands, *sceneZ) && stats.clusterLodCommands) {
            drivenCamera.visibility.z = renderWidth;
            drivenCamera.visibility.w = renderHeight;
            encodeDriven(commands, DrivenCut::Refined);
        }
        commands.endTiming();
    }
    if (screenAo || screenReflect || gather) {
        // The camera rays at reversed depth 1 from the jittered projection and the view's rotation.
        const glm::mat4 invProj = glm::inverse(projJ);
        const glm::mat3 rotation(invView);
        const auto rayAt = [&](float x, float y) {
            const glm::vec4 v =
                invProj * glm::vec4(x / float(rw) * 2.0f - 1.0f, 1.0f - y / float(rh) * 2.0f, 1.0f, 1.0f);
            return rotation * (glm::vec3(v) / v.w);
        };
        const glm::vec3 rayOrigin = rayAt(0.0f, 0.0f);
        const float noiseFrame = taa ? float(sequenceIndex % 64) : 0.0f;
        // The occlusion's term is accumulated over frames, so its noise changes every frame, with or without TAA.
        const glm::mat4 stableRelativeViewProj = proj * glm::mat4(glm::mat3(view.view));
        if (cut) screenSpace.dropOcclusionHistory();
        const bool occlusionHistory = screenAo && screenSpace.occlusionHistoryValid();
        const bool vectors = tracedPrepass && (rayTemporal || rayGather); // drawn after the traced prepass
        const shader::ScreenSpaceUniforms su{
            glm::vec4(float(std::clamp(settings.occlusionRays, 1, 8)), kGtaoSteps,
                      occlusionReach * kGtaoRadiusMultiplier, std::clamp(settings.occlusionStrength, 0.0f, 1.0f)),
            glm::vec4(float(screenSpace.occlusionFrame() % 64), kGtaoMaxRadius * float(rh), kGtaoBlurTolerance,
                      occlusionHistory ? kGtaoHistory : 0.0f),
            glm::vec4(rayOrigin, vectors ? 1.0f : 0.0f),
            glm::vec4((rayAt(float(rw), 0.0f) - rayOrigin) / float(rw), 0.0f),
            glm::vec4((rayAt(0.0f, float(rh)) - rayOrigin) / float(rh), 0.0f),
            glm::vec4(kSsrSteps, kSsrFirstStep, kSsrThickness, std::clamp(settings.reflectionRoughness, 0.05f, 1.0f)),
            glm::vec4(noiseFrame, kSsrResolveTolerance, kSsrGrowth, invDetail2),
            relativeViewProj,
            screenReflect ? screenSpace.historyViewProj(cameraPos) : relativeViewProj,
            stableRelativeViewProj,
            occlusionHistory ? screenSpace.occlusionHistoryViewProj(cameraPos) : stableRelativeViewProj,
            {},
            {},
            {}};
        const gpu::Texture& screenDepth = tracedPrepass ? rayTracing.depth() : screenSpace.depth();
        if (screenAo) {
            commands.beginTiming("gtao");
            screenSpace.occlusion(commands, screenDepth, tracedPrepass ? rayTracing.mask() : screenSpace.mask(),
                                  vectors ? gpu::TextureRef(velocity) : gpu::TextureRef(white),
                                  tracedPrepass && rayShadows, su, stableRelativeViewProj, cameraPos);
            commands.endTiming();
        }
        if (gather) {
            commands.beginTiming("gather");
            screenSpace.bounce(commands, screenDepth, su, cameraPos, view.indirectFrame, settings.screenBounceRadius);
            commands.endTiming();
        }
        if (screenReflect) {
            commands.beginTiming("ssr");
            screenSpace.reflect(commands, screenDepth,
                                tracedPrepass ? rayTracing.gbufferNormal() : screenSpace.gbufferNormal(), su, lu);
            commands.endTiming();
        }
    }

    // ---- 1. Sun shadow cascades (standard depth), then the transmittance of their translucent casters
    bool transmittanceCycled = false;
    commands.beginTiming("shadows");
    // Only the plain position-only pipeline has a complete, time-independent key.
    // Wait for a repeated projection before allocating a cache or splitting a pass.
    const auto restoreStatic = [&](int c) {
        const auto k = std::size_t(c);
        auto& cache = shadowCache[k];
        if (!settings.cacheStaticShadows || cache.failed) return false;
        cache.current.clear();
        for (const auto& item : shadowItems[k]) {
            if (item.pipeline != &shadowPipeline || scene.instances.slot(item.slot)->moved) continue;
            const auto& desc = scene.instances.slot(item.slot)->desc;
            const MeshId id = item.proxy ? item.proxy : desc.mesh;
            if (!deformed(*scene.meshes.get(id))) cache.current.push_back({id, desc.transform});
        }
        if (cache.current.empty() || cache.scene != scene.serial || cache.projection != shadow.viewProj[k] ||
            cache.previous != cache.current) {
            cache.scene = scene.serial;
            cache.projection = shadow.viewProj[k];
            cache.previous.swap(cache.current);
            cache.ready = false;
            return false;
        }
        if (!cache.depth) {
            auto tex = device->createTexture({.format = shadowFormat,
                                              .usage = TextureUsage::DepthStencilTarget | TextureUsage::Sampled,
                                              .width = settings.shadowMapSize,
                                              .height = settings.shadowMapSize,
                                              .name = "render static sun depth"});
            if (!tex) {
                cache.failed = true;
                log::warning("render", "static sun depth: {}; drawing all casters", tex.error());
                return false;
            }
            cache.depth = std::move(*tex);
        }
        const bool hit = cache.ready;
        if (!hit) {
            const gpu::DepthTarget dt{.texture = cache.depth, .store = gpu::StoreOp::Store, .clearDepth = 1.f};
            auto pass = commands.beginRenderPass(std::span<const gpu::ColorTarget>{}, &dt);
            if (!pass) return false;
            pass.bindStorageBuffers(kVertex, 0, {&instances, 1});
            pass.bindSampler(kFragment, 0, noShadowBinding);
            drawBatches(pass, shadowBatches[k], c, stats.shadowDraws, false, false, SunDepth::Static);
            pass.end();
            cache.ready = true;
        }
        auto copy = commands.beginCopyPass();
        if (!copy) return false;
        copy.copy(gpu::TextureRegion{.texture = cache.depth},
                  gpu::TextureRegion{.texture = shadowMap, .layer = std::uint32_t(c)}, c == 0);
        copy.end();
        if (hit) {
            stats.cachedShadowInstances += std::uint32_t(cache.previous.size());
            stats.shadowInstances -= std::uint32_t(cache.previous.size());
        }
        return true;
    };
    if (!settings.cacheStaticShadows)
        for (auto& cache : shadowCache)
            if (cache.scene) cache = {};
    for (int c = 0; c < shadow.count; ++c) {
        const bool restored = restoreStatic(c);
        const gpu::DepthTarget dt{.texture = shadowMap,
                                  .layer = std::uint32_t(c),
                                  .load = restored ? gpu::LoadOp::Load : gpu::LoadOp::Clear,
                                  .store = gpu::StoreOp::Store,
                                  .clearDepth = 1.0f,
                                  .cycle = !restored && c == 0};
        gpu::RenderPass pass = commands.beginRenderPass(std::span<const gpu::ColorTarget>{}, &dt);
        if (!pass) continue;
        pass.bindStorageBuffers(kVertex, 0, {&instances, 1});
        pass.bindSampler(kFragment, 0, noShadowBinding);
        drawBatches(pass, shadowBatches[std::size_t(c)], c, stats.shadowDraws, false, false,
                    restored ? SunDepth::Dynamic : SunDepth::All);
        PassContext ctx{commands,
                        &pass,
                        fu,
                        {},
                        shadowMap,
                        TextureFormat::Invalid,
                        shadowFormat,
                        settings.shadowMapSize,
                        settings.shadowMapSize,
                        c};
        runPasses(PassStage::Shadow, ctx, fu);
        pass.end();

        if ((transmittanceMask & (1u << c)) == 0) continue;
        const gpu::ColorTarget color{.texture = transmittanceMap,
                                     .layer = std::uint32_t(c),
                                     .clear = {1.0f, 1.0f, 1.0f, 0.0f},
                                     .cycle = !transmittanceCycled};
        transmittanceCycled = true;
        gpu::RenderPass tpass = commands.beginRenderPass(color);
        if (!tpass) continue;
        tpass.bindStorageBuffers(kVertex, 0, {&instances, 1});
        tpass.bindSampler(kFragment, 0, noShadowBinding);
        drawBatches(tpass, transmittanceBatches[std::size_t(c)], c, stats.transmittanceDraws);
        tpass.end();
    }
    commands.endTiming();
    // ---- 1b. The local lights' shadow maps: each drawn as cascade 0 of a frame with the map's projection.
    if (!localMaps.empty()) {
        commands.beginTiming("local_shadows");
        shader::FrameUniforms mapFrame = fu;
        for (std::size_t f = 0; f < localMaps.size(); ++f) {
            const gpu::DepthTarget dt{.texture = localShadowMap,
                                      .layer = std::uint32_t(f),
                                      .store = gpu::StoreOp::Store,
                                      .clearDepth = 1.0f,
                                      .cycle = f == 0};
            gpu::RenderPass pass = commands.beginRenderPass(std::span<const gpu::ColorTarget>{}, &dt);
            if (!pass) continue;
            mapFrame.shadowViewProj[0] = localMaps[f].viewProj;
            pass.pushUniforms(kVertex, 0, mapFrame);
            pass.pushUniforms(kFragment, 0, mapFrame);
            pass.bindStorageBuffers(kVertex, 0, {&instances, 1});
            pass.bindSampler(kFragment, 0, noShadowBinding);
            drawBatches(pass, localShadowBatches[f], 0, stats.localShadowDraws, false, true);
            pass.end();
        }
        commands.pushUniforms(kVertex, 0, fu);
        commands.pushUniforms(kFragment, 0, fu);
        commands.endTiming();
    }
    if (screenShadows) {
        commands.beginTiming("local_filter");
        screenSpace.resolveLocalShadows(commands, screenSpace.depth(), localShadowMap, shadowSampler, lu);
        commands.pushUniforms(kFragment, 1, lu);
        commands.endTiming();
    }

    // ---- 1w. The water's waves at the frame's time, into their textures (the surface is drawn in the HDR pass)
    bool waterDrawn = waterMode != Water::Off; // from below the wakes on: by the HDR pass
    // Nothing is mirrored where no opaque surface in view stands over the water (the open sea): no march then,
    // except from under the surface, which mirrors the bed.
    const bool mirrored =
        waterDrawn && !pathFrame && settings.waterReflections && waterMode != Water::Low &&
        (sceneTop > scene.water->level + 0.05f || water.cameraNearSurface(*scene.water, cameraPos, view.nearPlane));
    const int waterReflectionSteps = !mirrored ? 0 : waterMode == Water::High ? 24 : 12;
    const bool waterCaustics = settings.waterCaustics && waterMode != Water::Low;
    if (waterDrawn) {
        commands.beginTiming("water_waves");
        waterDrawn = water.simulate(commands, *scene.water,
                                    {.quality = waterMode,
                                     .compute = effects.waterCompute,
                                     .time = view.time,
                                     .camera = cameraPos,
                                     .rays = hitData,
                                     .blank = white,
                                     .shelter = &scene.waterShelter,
                                     .motion = taa && !pathFrame},
                                    pointClamp, stats);
        if (waterDrawn && !pathFrame && wantsSlopes && waterCaustics && !scene.water->bounded())
            slopes = water.copySlopes(commands, scene.water->level);
        if (waterDrawn && !pathFrame && wantsWaterLight && waterCaustics && !scene.water->bounded())
            waterLight = water.castLight(commands, scene.water->level, towardSun);
        commands.endTiming();
    }
    // The wakes of the scene's bodies in the water: the nearest to the camera write into the wake map.
    if (waterDrawn && settings.waterWakes) {
        wakeStamps.clear();
        const std::uint32_t wakeSlots = scene.wakes.capacity();
        for (std::uint32_t i = 0; i < wakeSlots; ++i) {
            const WakeEntry* wake = scene.wakes.slot(i);
            if (!wake || !wake->placed) continue;
            // The foam a body churns up grows with its speed through the water, from a slow walk on.
            const float churn = std::clamp((std::abs(wake->speed) - 0.6f) / 2.4f, 0.0f, 1.0f);
            wakeStamps.push_back(
                {.position = wake->position,
                 .forward = wake->forward,
                 .speed = wake->speed,
                 .halfLength = wake->desc.halfLength,
                 .halfWidth = wake->desc.halfWidth,
                 .draft = std::max(wake->desc.draft, 0.0f),
                 // By its speed over its length: a place is as long under the stern as that,
                 // so the cover the stern leaves is the same at every speed.
                 .foam = 3.2f * churn * std::max(wake->desc.foam, 0.0f) * std::abs(wake->speed) /
                         std::max(wake->desc.halfLength, 0.1f),
                 // A hull climbs out of the water by its speed over its length: from a Froude number of about 0.45
                 // on, and it runs on top at 1.
                 .planing = std::clamp(wake->desc.planing, 0.0f, 1.0f) *
                            glm::smoothstep(0.45f, 1.0f,
                                            wake->speed / std::sqrt(19.62f * std::max(wake->desc.halfLength, 0.1f))),
                 .planes = wake->desc.planing > 0.0f,
                 .bowContact = wake->bowContact,
                 .chineLoads = wake->chineLoads,
                 .propellers = wake->propellers,
                 .jetFoam = std::max(wake->desc.foam, 0.0f),
                 .transom = wake->transom});
        }
        const glm::vec2 eye(cameraPos.x, cameraPos.z);
        if (wakeStamps.size() > std::size_t(WaterRenderer::kMaxWakes)) {
            std::partial_sort(wakeStamps.begin(), wakeStamps.begin() + WaterRenderer::kMaxWakes, wakeStamps.end(),
                              [&](const WaterRenderer::WakeStamp& a, const WaterRenderer::WakeStamp& b) {
                                  const glm::vec2 da = a.position - eye, db = b.position - eye;
                                  return glm::dot(da, da) < glm::dot(db, db);
                              });
            wakeStamps.resize(std::size_t(WaterRenderer::kMaxWakes));
        }
        for (const WaterStrike& strike : scene.strikes) water.strike(strike);
        const glm::vec2 forward(-view.view[0][2], -view.view[2][2]);
        const float length = glm::length(forward);
        commands.beginTiming("water_wakes");
        water.simulateWakes(commands,
                            {.quality = waterMode,
                             .camera = cameraPos,
                             .ahead = length > 1e-4f ? forward / length : glm::vec2(0.0f),
                             .time = view.time,
                             .current = scene.water->current},
                            wakeStamps, pointClamp, stats);
        commands.endTiming();
    } else if (waterMode != Water::Off) {
        water.dropWakes();
    }
    scene.strikes.clear();
    if (waterDrawn && surfOn) {
        surfBlows.clear();
        for (auto burst = scene.bursts.rbegin(); burst != scene.bursts.rend(); ++burst) {
            const float age = float(view.time - burst->time);
            if (age < 0.0f || age > 0.28f * burst->speed + 0.6f) continue;
            surfBlows.push_back({.position = {burst->position.x, burst->position.z},
                                 .out = burst->out,
                                 .halfLength = burst->halfLength,
                                 .speed = burst->speed,
                                 .volume = burst->volume / (2.0f * burst->halfLength),
                                 .age = age});
        }
        const glm::vec2 forward(-view.view[0][2], -view.view[2][2]);
        const float length = glm::length(forward);
        commands.beginTiming("water_surf");
        stats.waterSurf = water.stepSurf(commands, *scene.water,
                                         {.quality = waterMode,
                                          .camera = cameraPos,
                                          .ahead = length > 1e-4f ? forward / length : glm::vec2(0.0f),
                                          .time = view.time,
                                          .wind = scene.water->sea.windSpeed * scene.water->sea.windDirection},
                                         surfBlows);
        commands.endTiming();
    }
    const bool waterInPaths = waterDrawn && pathFrame; // the path tracer meets it, no pass draws it
    if (pathFrame) waterDrawn = false;

    // ---- 2. HDR pass: opaque surfaces, game passes, sky, the water, transparent surfaces
    bool hasLaterPasses = false;
    for (const PassId id : passOrder)
        if (const PassEntry* e = passes.get(id);
            e && (e->stage == PassStage::PostHdr || e->stage == PassStage::Overlay))
            hasLaterPasses = true;
    const bool particlesDrawn = particleMode != ParticleSimulation::Off && (!pathFrame || livePath);
    // Not over the path tracer's mean: it would have to begin anew with every frame in which water flies.
    const bool burstsDrawn = burstsOn && (!pathFrame || livePath);
    if (surfOn || burstsDrawn) surf.prepare(commands);
    // The clouds in front of the scene's surfaces (a mountain in its clouds, the ground under a camera above them):
    // drawn over the image between the opaque surfaces with the sky and the transparent ones, which cuts the HDR
    // pass in two there. Only where they can be: with a camera or surfaces at the cloud base or higher.
    const bool cloudsOver = !pathFrame && settings.sky && settings.cloudsOverScene && support.sampledDepth &&
                            clouds.drawsSky() && clouds.drawsOver(cameraPos.y, std::max(sceneTop, standingTop));
    stats.cloudsOverScene = cloudsOver;
    // Transparent surfaces that fade in front of what stands behind them (MaterialDesc::softness) read a copy of the
    // depth, taken after the water.
    const bool copiesDepth = wantsBehind && !pathFrame && depthCopyPipeline;
    const auto& detail = settings.distanceDetail;
    const bool farBlur = !pathFrame && detail.blur && detail.valid();
    const bool keepDepth = farBlur || taa || hasLaterPasses || raining || particlesDrawn || burstsDrawn;
    const glm::vec3 clear = settings.sky ? glm::vec3(0.0f) : settings.clearColor;
    if (pathFrame) {
        // ---- 2. The path tracer's mean in place of the HDR pass (sky, lights and materials as the hits see them)
        StateHash h;
        // A camera on a spring creeps on by hundredths of a millimetre for a second: that is still the same picture.
        float turned = 0.0f;
        for (int k = 0; k < 3; ++k) turned = std::max(turned, glm::length(glm::vec3(invView[k] - pathView[k])));
        if (turned > 1e-5f || glm::length(glm::vec3(invView[3] - pathView[3])) > 1e-3f) pathView = invView;
        h.add(pathView);
        h.add(proj);
        h.add(fu.screen);
        h.add(fu.skyZenith);
        h.add(fu.skyHorizon);
        h.add(fu.skyGround);
        h.add(fu.sunGlow);
        h.add(fu.sunDir);
        h.add(fu.sunColor);
        h.add(fu.sunDisc);
        h.add(fu.seaHaze);
        h.add(fu.seaHazeColor);
        h.add(env.twilight);
        h.add(lu);
        h.add(scene.serial);
        h.add(std::clamp(settings.pathBounces, 1, 16));
        for (const RayCaster& c : rayCasters) {
            const MaterialDesc& m = c.material->desc;
            h.add(c.slot);
            h.add(c.instance->desc.transform);
            h.add(c.instance->desc.color);
            h.add(c.instance->desc.mesh);
            for (const glm::mat4& joint : c.instance->palette) h.add(joint);
            h.add(m.baseColor);
            h.add(m.emissive);
            h.add(m.roughness);
            h.add(m.metallic);
            h.add(m.alphaCutoff);
            h.add(m.textures);
            h.add(m.anisotropy);
            h.add(m.anisotropyRotation);
            h.add(m.clearCoat);
            h.add(m.clearCoatRoughness);
            h.add(m.clearCoatReflectance);
            h.add(m.doubleSided);
        }
        // No sun mask in a path frame. Use its storage for what lies on the opaque prepass,
        // with that pass's depth. The path shader applies it only when the eye meets that surface.
        if (!pathMarkBatches.empty()) {
            const gpu::ColorTarget color{.texture = rayTracing.mask(), .clear = {0, 0, 0, 0}, .cycle = true};
            const gpu::DepthTarget z{
                .texture = rayTracing.depth(), .load = gpu::LoadOp::Load, .store = gpu::StoreOp::Store};
            if (auto pass = commands.beginRenderPass(color, &z)) {
                pass.bindStorageBuffers(kVertex, 0, {&instances, 1});
                bindPrepassFrame(pass);
                pass.bindSampler(kFragment, 15, reflectedSky);
                pass.pushUniforms(kVertex, 0, fu);
                pass.pushUniforms(kFragment, 0, fu);
                pass.pushUniforms(kFragment, 1, lu);
                drawBatches(pass, pathMarkBatches, -1, stats.draws);
                pass.end();
                hu.path.w = 1.0f;
            }
        }
        h.add(hu.path.w);
        if (!livePath) {
            for (const Item& item : pathMarks) {
                const auto& d = scene.instances.slot(item.slot)->desc;
                h.add(item.slot);
                h.add(d.transform);
                h.add(d.color);
                h.add(d.custom);
                h.add(d.mesh);
                h.add(d.material);
                const auto& m = scene.materials.get(d.material)->desc;
                h.add(m.baseColor);
                h.add(m.emissive);
                h.add(m.metallic);
                h.add(m.roughness);
                h.add(m.params);
                h.add(m.textures);
            }
        }
        shader::PathWaterUniforms pw{};
        WaterRenderer::RayView sea;
        const float pixelAngle = 2.0f / (std::abs(proj[1][1]) * float(rh));
        pw.view.x = pixelAngle;
        if (waterInPaths) {
            sea = water.describeToRays(*scene.water, hu);
            pw = water.describeToPaths(*scene.water, pixelAngle, waterCaustics ? 1.0f : 0.0f);
            // The waves move with the time, and the wakes with every frame of it: the mean stands only on still water.
            h.add(view.time);
            h.add(hu.sea);
            h.add(hu.seaNear);
            h.add(hu.seaGrid);
            h.add(hu.seaPatches);
            h.add(hu.seaSlopes);
            h.add(hu.seaBounds);
            h.add(hu.seaFoam);
            h.add(hu.seaShelter);
            h.add(hu.seaOptics);
            h.add(fu.skyAmbient);
            h.add(pw);
            stats.water = waterMode;
            stats.waterCompute = effects.waterCompute;
            stats.waterBedLayers = std::uint32_t(water.bedLayers());
        }
        h.add(fu.fogParams);
        h.add(fu.fogColor);
        rayTracing.setSurroundings({reflectedSky, sea.waves, sea.bed, sea.displacement, sea.shelter});
        if (livePath)
            denoiseInputs = pathTracer.renderLive(commands, rayTracing, hu, lu, pw, settings.pathBounces, sequenceIndex,
                                                  hdr, hdrFormat, depth, depthFormat, pointClamp, starMap);
        else
            commands.blit({.source = {.texture = pathTracer.render(commands, rayTracing, hu, lu, pw, h.value,
                                                                   settings.pathBounces, settings.pathSamples,
                                                                   pointClamp, starMap)},
                           .destination = {.texture = hdr},
                           .filter = gpu::Filter::Nearest});
        stats.pathSamples = livePath ? 1 : pathTracer.samples();
    }
    commands.beginTiming("hdr");
    if (!pathFrame) {
        const gpu::ColorTarget color{.texture = hdr, .clear = {clear.r, clear.g, clear.b, 1.0f}, .cycle = true};
        // The visibility prepass uses the exact same camera and index cut as shading.
        bool loadDepth = false;
        if (visibilityIds && stats.clusterLodCommands) {
            const gpu::ColorTarget ids{.texture = visibilityIds, .clear = {0, 0, 0, 0}};
            const gpu::DepthTarget z{.texture = depth, .store = gpu::StoreOp::Store, .clearDepth = 0.f, .cycle = true};
            auto pre = commands.beginRenderPass(ids, &z);
            if (pre) {
                pre.bindStorageBuffers(kVertex, 0, {&instances, 1});
                pre.pushUniforms(kVertex, 0, fu);
                for (const auto& b : opaqueBatches) {
                    if (!b.lodGpu) continue;
                    const auto* owner =
                        ownerPipeline[b.material->desc.doubleSided ? 1 : 0].forMesh(*b.mesh, *device, pipelineCount);
                    if (!owner) continue;
                    pre.bindPipeline(*owner);
                    pre.bindVertexBuffer(0, {b.mesh->vertices});
                    pre.bindIndexBuffer({lodIndices}, gpu::IndexFormat::Uint32);
                    const shader::DrawUniforms du{glm::vec4(float(b.first), float(b.lodFirst), 0, 0)};
                    pre.pushUniforms(kVertex, 1, du);
                    if (!drivenReady || !pre.drawIndexedList(std::uint32_t(b.lodFirst), b.count))
                        pre.drawIndexedIndirect(lodArguments, std::uint32_t(b.lodFirst) * 20, b.count);
                    ++stats.clusterVisibilityDraws;
                }
                pre.end();
                loadDepth = resolveOwners(commands);
                if (loadDepth) stats.clusterVisibilityBytes = std::uint32_t(ownerBytes());
            }
        }
        if (waterDrawn && waterReflectionSteps > 0)
            for (const Batch& b : opaqueBatches)
                if (isNear(b)) stats.waterNearInstances += b.count;
        nearApart = stats.waterNearInstances > 0;
        // The prepass holds the depth of what this pass draws, cut out alike: with it only what is seen gets shaded.
        // It holds what is near too, which would leave holes in the sea's second image.
        if (sceneZ && sceneZ != &depth && prepassExact && !loadDepth && !stats.clusterDepthTemporal && !nearApart) {
            if (auto copy = commands.beginCopyPass()) {
                copy.copy(gpu::TextureRegion{.texture = *sceneZ}, gpu::TextureRegion{.texture = depth}, true);
                copy.end();
                loadDepth = stats.depthReused = true;
                allDepthKept = !nearDepth && !device->caps().indexedCommandLists;
            }
        }
        // What a cut-out thins or a vertex shader moves. A kept depth leaves it out as well: tracking rigid
        // transforms cannot validate the depth of an animation.
        const auto isPlant = [&](const Batch& b) {
            const auto& m = b.material->desc;
            const auto* custom = surfaces.get(m.surface);
            return m.alphaCutoff > 0 || (custom && custom->shadowVertex) ||
                   (stats.clusterDepthTemporal && deformed(*b.mesh));
        };
        std::uint64_t plantTriangles = 0;
        for (const auto& b : opaqueBatches)
            if (isPlant(b)) plantTriangles += std::uint64_t(b.mesh->indexCount / 3) * b.count;
        const bool plants = plantTriangles >= (stats.clusterDepthTemporal ? 1 : kPlantPassTriangles);
        if (plants)
            for (auto& b : opaqueBatches) b.plant = isPlant(b);
        stats.plantPass = plants;
        const bool keptDepth = keepDepth || cloudsOver || waterDrawn || copiesDepth; // by the opaque surfaces' passes
        const gpu::DepthTarget dt{.texture = depth,
                                  .load = loadDepth ? gpu::LoadOp::Load : gpu::LoadOp::Clear,
                                  .store = keptDepth || stats.clusterDepthTemporal || plants ? gpu::StoreOp::Store
                                                                                             : gpu::StoreOp::DontCare,
                                  .clearDepth = 0.0f,
                                  .cycle = !loadDepth};
        gpu::RenderPass pass = commands.beginRenderPass(color, &dt);
        if (pass) {
            const gpu::TextureSamplerBinding shadowBinding{
                shadow.count > 0 ? gpu::TextureRef(shadowMap) : gpu::TextureRef(dummyShadow), shadowSampler};
            const gpu::TextureSamplerBinding localMapBinding{
                !localMaps.empty() ? gpu::TextureRef(localShadowMap) : gpu::TextureRef(dummyShadow), shadowSampler};
            const gpu::TextureSamplerBinding transmittanceBinding{
                transmittanceMask != 0 ? gpu::TextureRef(transmittanceMap) : gpu::TextureRef(dummyTransmittance),
                linearClamp};
            // The traced targets are the opaque surfaces' (the prepass depth): transparent ones read white for the
            // sun's mask and no local shadows, reflections or traced indirect light; the probe grid lights both.
            const auto traced = [&](std::uint32_t bit, const gpu::Texture& texture) {
                return gpu::TextureSamplerBinding{
                    (rayBits & bit) != 0 ? gpu::TextureRef(texture) : gpu::TextureRef(white), pointClamp};
            };
            const gpu::TextureSamplerBinding opaqueTraced[] = {
                traced(3u, tracedPrepass ? rayTracing.mask() : screenSpace.mask()),
                (rayBits & 64u) != 0 ? traced(64u, screenSpace.reflections()) : traced(8u, rayTracing.reflections()),
                stats.screenIndirect    ? traced(128u, screenSpace.diffuse())
                : (rayBits & 512u) != 0 ? traced(512u, rayTracing.gathered())
                                        : traced(16u, rayTracing.indirect()),
                traced(4u, screenShadows ? screenSpace.localShadows() : rayTracing.localShadows())};
            const bool grid = (rayBits & 32u) != 0;
            const gpu::TextureSamplerBinding probeBindings[] = {
                {grid ? gpu::TextureRef(rayTracing.probeIrradiance()) : gpu::TextureRef(white), linearClamp},
                {grid ? gpu::TextureRef(rayTracing.probeDistance()) : gpu::TextureRef(white), linearClamp}};
            shader::FrameUniforms transparentFrame = fu;
            // Whether the clouds lie over the image already, so that blended surfaces have to find out what of them is
            // in front of themselves.
            bool cloudsLaid = false;
            const auto bindFrame = [&](bool opaqueSurfaces) {
                const gpu::TextureSamplerBinding cloudsAt = cloudsLaid ? clouds.where() : gpu::TextureSamplerBinding{};
                const gpu::TextureSamplerBinding paneTraced[] = {
                    {white, pointClamp},
                    {panesTraced ? gpu::TextureRef(rayTracing.paneMirror()) : gpu::TextureRef(white), pointClamp},
                    {white, pointClamp},
                    cloudsAt.texture ? cloudsAt : gpu::TextureSamplerBinding{white, pointClamp}};
                if (!opaqueSurfaces && (rayBits != 0 || cloudsAt.texture)) {
                    transparentFrame.options.w = float((rayBits & (1u | 2u | 32u)) | (panesTraced ? 256u : 0u) |
                                                       (cloudsAt.texture ? 1024u : 0u));
                    pass.pushUniforms(kFragment, 0, transparentFrame);
                }
                pass.pushUniforms(kFragment, 1, lu);
                pass.bindSampler(kFragment, 0, shadowBinding);
                pass.bindSampler(kFragment, 5, transmittanceBinding);
                pass.bindSamplers(kFragment, 6, opaqueSurfaces ? opaqueTraced : paneTraced);
                if (!opaqueSurfaces && depthCopied) pass.bindSampler(kFragment, 8, {depthBehind, pointClamp});
                pass.bindSamplers(kFragment, 10, probeBindings);
                pass.bindSampler(kFragment, 12, {areaTable, pointClamp});
                pass.bindSampler(kFragment, 13, localMapBinding);
                pass.bindSampler(kFragment, 14, weatherMapsBinding);
                pass.bindSampler(kFragment, 15, reflectedSky);
                pass.bindStorageBuffers(kVertex, 0, {&instances, 1});
            };
            // The pass again with the image and the depth as they are (the frame's uniforms stay pushed).
            const auto reopen = [&](bool storeDepth) {
                const gpu::ColorTarget moreColor{.texture = hdr, .load = gpu::LoadOp::Load};
                const gpu::DepthTarget moreDepth{.texture = depth,
                                                 .load = gpu::LoadOp::Load,
                                                 .store = storeDepth ? gpu::StoreOp::Store : gpu::StoreOp::DontCare};
                pass = commands.beginRenderPass(moreColor, &moreDepth);
                return static_cast<bool>(pass);
            };
            const auto drawPart = [&](OpaquePart part) {
                drawBatches(pass, opaqueBatches, -1, stats.draws, false, false, SunDepth::None, part);
            };
            bindFrame(true);
            drawPart(OpaquePart::Solids);
            if (plants && !stats.clusterDepthTemporal) {
                pass.end();
                if (reopen(keptDepth)) {
                    bindFrame(true);
                    drawPart(OpaquePart::Plants);
                }
            }
            PassContext ctx{commands, &pass, fu, hdr, depth, hdrFormat, depthFormat, rw, rh, -1};
            if (pass) {
                runPasses(PassStage::Opaque, ctx, fu);
                if (settings.sky && clouds.drawsSky()) {
                    clouds.drawSky(pass, {starMap, pointClamp});
                    bindFrame(true); // the samplers and uniforms the sky with the clouds took
                } else if (settings.sky) {
                    pass.bindPipeline(skyPipeline);
                    pass.bindSampler(kFragment, 0, {starMap, pointClamp});
                    pass.draw(3);
                }
            }
            bool transparentPasses = false;
            for (const PassId id : passOrder)
                if (const PassEntry* e = passes.get(id); e && e->stage == PassStage::Transparent)
                    transparentPasses = true;
            const bool more = !laidBatches.empty() || !transparentBatches.empty() || transparentPasses;
            if (stats.clusterDepthTemporal) {
                // Capture before the water writes depth. Share its pass boundary
                // (or the clouds') and only reopen for remaining transparency.
                pass.end();
                commands.beginTiming("Hi-Z history");
                if (buildDrivenDepth(commands, depth)) {
                    historyReady = true;
                    historyVP = fu.viewProj;
                    historyProjection = proj;
                    historyScene = scene.serial;
                    if (stats.clusterDepthReused && stats.clusterLodCommands) {
                        if (lookAgain) revealDriven(commands, fu.viewProj);
                        if (settings.clusterLodAdaptiveHiZ) sampleDepth(commands, stats.clusterLodCommands);
                    }
                }
                commands.endTiming();
                // The second look has a pass of its own after the plants: their vertex work must not wait for it.
                if (plants || (!revealed && !waterDrawn && !cloudsOver && !copiesDepth && more)) {
                    if (reopen(keptDepth || revealed)) {
                        bindFrame(true);
                        if (plants) drawPart(OpaquePart::Plants);
                    }
                }
                if (revealed) {
                    if (pass) pass.end();
                    if (reopen(keptDepth)) {
                        bindFrame(true);
                        drawPart(OpaquePart::Revealed);
                    }
                }
            }
            if (waterDrawn) {
                // The water shows what is behind it through itself: the pass is cut here for copies of the image and
                // the depth, and the surface is drawn in a pass of its own (it writes depth: what comes later, the
                // clouds over the scene, the transparent surfaces, TAA, the particles, sees the water).
                if (pass) pass.end();
                if (surfOn) {
                    // The stone that the surf wets, before the sea takes its copies of the image.
                    commands.beginTiming("water_stone");
                    water.wetStone(commands, hdr, depth, *scene.water,
                                   {.camera = cameraPos,
                                    .proj = proj,
                                    .nearPlane = view.nearPlane,
                                    .shadowMap = shadowBinding,
                                    .weatherMaps = weatherMapsBinding,
                                    .skyCube = reflectedSky,
                                    .normals = rayMask && gbuffer                   ? &rayTracing.gbufferNormal()
                                               : screenPrepass && screenReflections ? &screenSpace.gbufferNormal()
                                                                                    : nullptr,
                                    .linearClamp = &linearClamp,
                                    .pointClamp = &pointClamp});
                    commands.endTiming();
                }
                commands.beginTiming("water");
                const bool behindNear = nearApart && water.copyBehind(commands, hdr, depth, pointClamp, true);
                if (nearApart && reopen(true)) {
                    bindFrame(true);
                    drawPart(OpaquePart::Near);
                    pass.end();
                }
                if (water.copyBehind(commands, hdr, depth, pointClamp) &&
                    water.draw(
                        commands, hdr, depth, keepDepth || cloudsOver || more, *scene.water,
                        {.camera = cameraPos,
                         .proj = proj,
                         .nearPlane = view.nearPlane,
                         .shadowMap = shadowBinding,
                         .weatherMaps = weatherMapsBinding,
                         .skyCube = reflectedSky,
                         .lights = &lu,
                         .linearClamp = &linearClamp,
                         .pointClamp = &pointClamp,
                         .anisotropy = surfaceFilter.maxAnisotropy,
                         .footprint = std::exp2(surfaceBias),
                         .reflectionSteps = waterReflectionSteps,
                         .reflectionHeight = settings.waterReflectionFilter && (mirrored || rayMirror)
                                                 ? std::max(0.f, sceneTop - scene.water->level) + 1.f
                                                 : 0.f,
                         .behindNear = behindNear,
                         .refractToFloor = waterMode != Water::Low,
                         .tracedFloor = waterFloorTraced ? gpu::TextureRef(rayTracing.waterFloor()) : gpu::TextureRef{},
                         .caustics = waterCaustics ? 1.0f : 0.0f,
                         .rain = raining,
                         .gusts = static_cast<bool>(scene.weather),
                         .under = water.cameraNearSurface(*scene.water, cameraPos, view.nearPlane),
                         .sunRays = waterShadowRays.w > 0.0f ? &rayTracing : nullptr,
                         .shadow = waterShadowRays,
                         .mirrorRays = rayMask && rayMirror ? &rayTracing : nullptr,
                         .hit = &hu},
                        stats)) {
                    stats.water = waterMode;
                    stats.waterCompute = effects.waterCompute;
                    stats.waterBedLayers = std::uint32_t(water.bedLayers());
                    stats.waterWash = water.washReach();
                    stats.waterReflectionSteps = std::uint32_t(waterReflectionSteps);
                    stats.waterCaustics = waterCaustics;
                    stats.waterFloorTraced = waterFloorTraced;
                    stats.waterWakeMap = water.wakeMap();
                }
                commands.endTiming();
            }
            if (copiesDepth) {
                if (pass) pass.end();
                copyDepth(commands);
            }
            if ((waterDrawn || copiesDepth) && !cloudsOver && more && reopen(keepDepth)) bindFrame(true);
            const auto drawLaid = [&] {
                bindFrame(false);
                drawBatches(pass, laidBatches, -1, stats.draws);
            };
            if (cloudsOver) {
                // What lies on the surfaces is under the clouds with them.
                if (!laidBatches.empty() && (pass || reopen(true))) drawLaid();
                // The second half of the pass goes on with the image and the depth as they are (the frame's uniforms
                // stay pushed: Clouds::drawOver pushes the same ones).
                if (pass) pass.end();
                clouds.drawOver(commands, hdr, depth, fu);
                cloudsLaid = true;
                // A game's pass finds bound what a blended surface does: where the clouds are, at sampler 9, and in the
                // frame's uniforms the bit that says so.
                if ((!transparentBatches.empty() || transparentPasses) && reopen(keepDepth)) bindFrame(false);
            }
            if (pass) {
                if (!cloudsOver && !laidBatches.empty()) drawLaid();
                if (!transparentBatches.empty()) {
                    bindFrame(false);
                    drawBatches(pass, transparentBatches, -1, stats.draws);
                }
                runPasses(PassStage::Transparent, ctx, fu);
                pass.end();
            }
        }
    }
    commands.endTiming();
    // A camera under the water's level with water on its lens sees no rain or snow: they are drawn around a camera
    // in the air.
    const bool cameraInWater = stats.waterUnder && scene.water && cameraPos.y < scene.water->level;
    // ---- 2b. The rain's shafts and rainbow over the HDR image (they read the clouds' weather map)
    if (raining && !pathFrame && !cameraInWater && effects.rainShafts && clouds.drawsSky()) {
        commands.beginTiming("rain_shafts");
        // How far the camera has come from the clouds' base to where the rain leaves them. The clouds dim the shafts by
        // as much: a switch at either height would show.
        const float rainBase = clouds.cloudBase(), rainTop = clouds.rainTop();
        const float inClouds = rainTop > rainBase + 1.0f ? glm::smoothstep(rainBase, rainTop, cameraPos.y)
                                                         : (cameraPos.y >= rainTop ? 1.0f : 0.0f);
        rain.drawShafts(commands,
                        {.hdr = hdr,
                         .width = rw,
                         .height = rh,
                         .depth = &depth,
                         .weatherMap = clouds.weatherMap(),
                         .weatherMapUv = clouds.weatherMapPlace(),
                         .cloudMap = clouds.heapMap(),
                         .cloudMapPlace = clouds.heapPlace(),
                         .cloudBase = clouds.rainTop(),
                         .density = std::max(0.f, settings.rainShaftDensity),
                         .rainbow = settings.rainbow,
                         .sequence = sequenceIndex,
                         .seaLevel = scene.water ? scene.water->level : -1e6f,
                         .cloudsInFront = inClouds > 0.0f ? clouds.through() : gpu::TextureSamplerBinding{},
                         .cloudsInFrontShare = inClouds},
                        weatherMaps, pointClamp, linearClamp, fu);
        commands.endTiming();
        stats.rainShafts = true;
        stats.rainbow = settings.rainbow;
    }
    // The image the next frame's reflections and diffuse gather take their radiance from.
    if (screenHistory) {
        commands.beginTiming(screenReflections ? "ssr history" : "gather history");
        screenSpace.keepHistory(commands, hdr, relativeViewProj, cameraPos);
        commands.endTiming();
    } else {
        screenSpace.dropHistory();
    }

    // ---- 3. Motion vectors and TAA
    gpu::TextureRef image = hdr;
    if (taa) {
        commands.beginTiming("taa");
        // The rays' own prepass may have left the rough surfaces out: their motion needs the whole depth.
        if (!velocityDrawn || (nearRays && nearDepth)) {
            drawVelocity(depth);
        } else if ((waterDrawn || waterInPaths) && fu.viewProjStable != fu.prevViewProj) {
            // That was the motion of what is solid. The water has come in front of some of it.
            const gpu::ColorTarget color{.texture = velocity, .load = gpu::LoadOp::Load};
            gpu::RenderPass pass = commands.beginRenderPass(color);
            if (pass) {
                const gpu::TextureSamplerBinding depths[] = {{depth, pointClamp}, {rayTracing.depth(), pointClamp}};
                pass.bindPipeline(velocityFrontPipeline);
                pass.bindSamplers(kFragment, 0, depths);
                pass.draw(3);
                pass.end();
            }
        }
        // And the waves carry the water's surface, its foam and its glints with them.
        if (waterDrawn && !cut) {
            commands.beginTiming("water_motion");
            water.drawMotion(commands, velocity, depth, *scene.water, proj, pointClamp);
            commands.endTiming();
        }
        if (cut) historyFrames = 0;
        // The path tracer's frame and its denoiser's input swing by their own noise.
        if (targetSteady && steadyImage && !pathFrame) {
            commands.beginTiming("flicker filter");
            const int next = steadyIndex ^ 1;
            const gpu::ColorTarget colors[] = {
                {.texture = steadyImage, .load = gpu::LoadOp::DontCare, .cycle = true},
                {.texture = steadyMean[std::size_t(next)], .load = gpu::LoadOp::DontCare, .cycle = true},
                {.texture = steadyTrend[std::size_t(next)], .load = gpu::LoadOp::DontCare, .cycle = true}};
            if (gpu::RenderPass calm = commands.beginRenderPass(colors)) {
                const shader::PostUniforms pu{
                    glm::vec4(1.0f / float(rw), 1.0f / float(rh), float(rw), float(rh)),
                    glm::vec4(cut || !steadyKnown ? 1.f : 0.f, std::clamp(settings.flickerFilter, 0.f, 1.f), 0.f, 0.f),
                    glm::vec4(0.0f),
                    glm::vec4(0.0f),
                    glm::vec4(0.0f),
                    glm::vec4(0.f),
                    glm::vec4(0.f)};
                const gpu::TextureSamplerBinding bindings[] = {{hdr, linearClamp},
                                                               {steadyMean[std::size_t(steadyIndex)], linearClamp},
                                                               {steadyTrend[std::size_t(steadyIndex)], linearClamp},
                                                               {velocity, pointClamp},
                                                               {depth, pointClamp}};
                calm.bindPipeline(steadyPipeline);
                calm.bindSamplers(kFragment, 0, bindings);
                calm.pushUniforms(kFragment, 1, pu);
                calm.draw(3);
                calm.end();
                steadyIndex = next;
                steadyKnown = true;
                image = steadyImage;
            }
            commands.endTiming();
        } else {
            steadyKnown = false;
        }
        const int write = historyIndex ^ 1;
        const gpu::ColorTarget color{
            .texture = history[std::size_t(write)], .load = gpu::LoadOp::DontCare, .cycle = true};
        gpu::RenderPass pass = taaResolve ? commands.beginRenderPass(color) : gpu::RenderPass{};
        if (pass) {
            // Average the first jitter cycles after a cut so the first sample cannot dominate a still edge.
            const float edgeWeight = 1.f / float(std::min(historyFrames + 1, kTaaEdgeSamples));
            const shader::PostUniforms pu{glm::vec4(1.0f / float(rw), 1.0f / float(rh), float(rw), float(rh)),
                                          glm::vec4(historyFrames == 0 ? 1.f : 0.f, kTaaCurrentWeight, edgeWeight, 0.f),
                                          glm::vec4(0.0f),
                                          glm::vec4(0.0f),
                                          glm::vec4(0.0f),
                                          glm::vec4(0.f),
                                          glm::vec4(0.f)};
            const gpu::TextureSamplerBinding bindings[] = {{image, linearClamp},
                                                           {history[std::size_t(historyIndex)], linearClamp},
                                                           {velocity, pointClamp},
                                                           {depth, pointClamp}};
            pass.bindPipeline(taaPipeline);
            pass.bindSamplers(kFragment, 0, bindings);
            pass.pushUniforms(kFragment, 1, pu);
            pass.draw(3);
            pass.end();
        }
        commands.endTiming();
        if (taaResolve) {
            historyIndex = write;
            historyFrames = std::min(historyFrames + 1, kTaaEdgeSamples);
            image = history[std::size_t(write)];
        }
    } else {
        historyFrames = 0;
    }
    if (upscaling) {
        gpu::UpscaleDesc u{.color = image, .output = upscaled};
        if (effects.upscaling == Upscaling::Temporal || effects.upscaling == Upscaling::TemporalDenoised) {
            const glm::vec2 j = subpixelJitter(sequenceIndex);
            u.depth = depth;
            u.motion = velocity;
            // The image's shift by the jitter in input pixels, y down (the projection offset moves it by -j.x, +j.y;
            // the other signs measured worse against the native frame); the motion texture is current minus
            // previous uv.
            u.jitterX = -j.x;
            u.jitterY = j.y;
            u.motionScaleX = -float(rw);
            u.motionScaleY = -float(rh);
            u.reset = cut || upscalerReset;
        }
        if (effects.upscaling == Upscaling::TemporalDenoised) {
            u.diffuseAlbedo = rayTracing.diffuseAlbedo();
            u.specularAlbedo = rayTracing.specularAlbedo();
            u.normal = pathFrame ? rayTracing.pathNormal() : rayTracing.gbufferNormal();
            u.roughness = rayTracing.roughness();
            std::memcpy(u.worldToView.data(), &view.view[0][0], sizeof(u.worldToView));
            std::memcpy(u.viewToClip.data(), &proj[0][0], sizeof(u.viewToClip)); // without the jitter
        }
        commands.beginTiming("upscale");
        if (effects.upscaling != Upscaling::TemporalDenoised || denoiseInputs) {
            commands.upscale(upscaler, u);
            upscalerReset = false;
        } else {
            // No G-buffer this frame (the ray tracing targets failed): scaled up as by the bilinear path.
            commands.blit({.source = {.texture = image}, .destination = {.texture = upscaled}});
            upscalerReset = true;
        }
        commands.endTiming();
        image = upscaled;
    }
    // ---- 3a. The water that blows throw into the air, after TAA and upscaling (TAA's history is kept as it is)
    if (burstsDrawn && stats.water != Water::Off && surf.ready() && !cameraInWater) {
        commands.beginTiming("water_bursts");
        const glm::vec3 foam = scene.water->look.foamColor;
        const glm::vec2 wind = scene.water->sea.windSpeed * scene.water->sea.windDirection;
        image = surf.draw(
            commands,
            {.image = image,
             .keepImage = taaResolve && !upscaling,
             .depth = &depth,
             .viewProjStable = viewProjStable,
             .proj = proj,
             .nearPlane = view.nearPlane,
             .camera = cameraPos,
             .time = view.time,
             .wind = glm::vec3(wind.x, 0.0f, wind.y),
             .white = (foam.x + foam.y + foam.z) / 3.0f,
             .quality = waterMode,
             .shadowMap = {shadow.count > 0 ? gpu::TextureRef(shadowMap) : gpu::TextureRef(dummyShadow), shadowSampler},
             .weatherMaps = weatherMapsBinding,
             .pointClamp = &pointClamp,
             .view = view.view},
            scene.bursts, fu, stats);
        commands.endTiming();
    }
    // ---- 3b. The rain's streaks and splashes and the snow's flakes, after TAA and upscaling (TAA's history is kept
    // as it is)
    if (raining && (!pathFrame || livePath) && !cameraInWater) {
        // A lamp under a sea lights the drops through its water (a water with an end is left out: its level holds
        // only inside its bounds).
        glm::vec4 sea(0.0f, 0.0f, 0.0f, -1.0e9f);
        if (scene.water && !scene.water->bounded()) {
            const water::WaterLook& look = scene.water->look;
            sea = glm::vec4(glm::max(look.absorption, glm::vec3(0.0f)) + glm::max(look.scattering, glm::vec3(0.0f)),
                            scene.water->level);
        }
        const RainRenderer::Drops drops{
            .image = image,
            .keepImage = taaResolve && image.native == gpu::TextureRef(history[std::size_t(historyIndex)]).native,
            .depth = &depth,
            .viewProjStable = viewProjStable,
            .proj = proj,
            .lights = &lu,
            .water = sea};
        commands.beginTiming("rain");
        image = rain.drawDrops(commands, drops, weatherMaps, pointClamp, linearClamp, fu, stats);
        commands.endTiming();
        if (rain.snowing()) {
            commands.beginTiming("snow");
            rain.drawFlakes(commands,
                            {.image = image,
                             .depth = &depth,
                             .viewProjStable = viewProjStable,
                             .proj = proj,
                             .lights = &lu,
                             .water = sea},
                            weatherMaps, pointClamp, linearClamp, fu, stats);
            commands.endTiming();
        }
    }
    // ---- 3c. The particles and trails, after TAA and upscaling (TAA's history is kept as it is)
    if (particlesDrawn) {
        const bool intoHistory =
            taaResolve && image.native == gpu::TextureRef(history[std::size_t(historyIndex)]).native;
        // Also from the ground, where nothing else reaches up to the clouds.
        const bool behindClouds = settings.sky && settings.cloudsOverScene && support.sampledDepth && clouds.drawsSky();
        image = particles.render(commands, scene,
                                 {.mode = particleMode,
                                  .time = view.time,
                                  .density = std::max(settings.particleDensity, 0.0f),
                                  .image = image,
                                  .keepImage = intoHistory,
                                  .depth = &depth,
                                  .viewProjStable = viewProjStable,
                                  .proj = proj,
                                  .invView = invView,
                                  .nearPlane = view.nearPlane,
                                  .simulationView = SimulationView(view.view, view.fovY, aspect),
                                  .clouds = behindClouds ? clouds.where() : gpu::TextureSamplerBinding{},
                                  .cloudLight = behindClouds ? clouds.marched() : gpu::TextureSamplerBinding{},
                                  .cloudBase = clouds.cloudBase(),
                                  .white = {white, linearClamp}},
                                 pointClamp, fu, stats);
    }

    // ---- 4. Game passes on the HDR image
    {
        PassContext ctx{commands,
                        nullptr,
                        fu,
                        image,
                        upscaling || pathFrame ? gpu::TextureRef{} : gpu::TextureRef(depth),
                        hdrFormat,
                        upscaling || pathFrame ? TextureFormat::Invalid : depthFormat,
                        iw,
                        ih,
                        -1};
        if (support.sampledDepth && (!pathFrame || livePath)) ctx.renderDepth = depth;
        runPasses(PassStage::PostHdr, ctx, fu);
    }

    // ---- 5. Bloom
    const bool bloomOn = effects.bloom && bloomLevels > 0;
    if (bloomOn) {
        commands.beginTiming("bloom");
        for (int i = 0; i < bloomLevels; ++i) {
            const gpu::TextureRef src = i == 0 ? image : gpu::TextureRef(bloom[std::size_t(i - 1)]);
            const gpu::ColorTarget color{
                .texture = bloom[std::size_t(i)], .load = gpu::LoadOp::DontCare, .cycle = true};
            gpu::RenderPass pass = commands.beginRenderPass(color);
            if (!pass) continue;
            const shader::PostUniforms pu{
                glm::vec4(1.0f / float(src.desc.width), 1.0f / float(src.desc.height), 0.0f, 0.0f),
                glm::vec4(settings.bloomThreshold, 0.0f, 0.0f, i == 0 ? 1.0f : 0.0f),
                glm::vec4(0.0f),
                glm::vec4(0.0f),
                glm::vec4(0.0f),
                glm::vec4(0.f),
                glm::vec4(0.f)};
            pass.bindPipeline(bloomDownPipeline);
            pass.bindSampler(kFragment, 0, {src, linearClamp});
            pass.pushUniforms(kFragment, 1, pu);
            pass.draw(3);
            pass.end();
        }
        for (int i = bloomLevels - 1; i >= 1; --i) {
            const gpu::Texture& src = bloom[std::size_t(i)];
            const gpu::ColorTarget color{.texture = bloom[std::size_t(i - 1)], .load = gpu::LoadOp::Load};
            gpu::RenderPass pass = commands.beginRenderPass(color);
            if (!pass) continue;
            const shader::PostUniforms pu{
                glm::vec4(1.0f / float(src.desc().width), 1.0f / float(src.desc().height), 0.0f, 0.0f),
                glm::vec4(0.0f),
                glm::vec4(0.0f),
                glm::vec4(0.0f),
                glm::vec4(0.0f),
                glm::vec4(0.f),
                glm::vec4(0.f)};
            pass.bindPipeline(bloomUpPipeline);
            pass.bindSampler(kFragment, 0, {src, linearClamp});
            pass.pushUniforms(kFragment, 1, pu);
            pass.draw(3);
            pass.end();
        }
        commands.endTiming();
    }
    // The sun's glare in the lens, added to the bloom: after everything that can stand before the sun.
    const bool dazzled = bloomOn && !env.moonDisc && settings.sunGlare > 0.0f && settings.bloomStrength > 0.0f &&
                         settings.sky && sun && !pathFrame && !cameraInWater &&
                         std::max({env.sunDisc.x, env.sunDisc.y, env.sunDisc.z}) > 0.0f;
    if (dazzled && !sunGlare.ready() && !sunGlareTried) {
        sunGlareTried = true;
        sunGlare.init(*device, hdrFormat, pipelineCount); // logged when it fails
    }
    if (dazzled && sunGlare.ready()) {
        commands.beginTiming("glare");
        stats.sunGlare = sunGlare.draw(commands,
                                       {.picture = image,
                                        .bloom = bloom[0],
                                        .view = view.view,
                                        .proj = proj,
                                        .towardSun = glm::vec3(fu.sunDir),
                                        .angularRadius = env.sunAngularRadius,
                                        .light = glm::vec3(fu.sunColor) * settings.sunGlare / settings.bloomStrength,
                                        .ghosts = settings.sunGhosts,
                                        .time = view.time,
                                        .cut = cut},
                                       fu, linearClamp);
        commands.endTiming();
    } else {
        sunGlare.drop();
    }
    // The eye in the dark: a factor for the exposure, from the picture before bloom.
    const bool adapts = settings.eyeAdaptation > 0.0f;
    if (adapts && !adaptation.ready() && !adaptationTried) {
        adaptationTried = true;
        adaptation.init(*device, pipelineCount); // logged when it fails
    }
    const bool adapted = adapts && adaptation.look(commands, image, fu.options.x, settings.eyeAdaptation,
                                                   settings.eyeHighlightWeight, view.time, cut, linearClamp);
    if (!adapted) adaptation.drop();

    // ---- 6. Tone mapping (and FXAA) into the target, then the overlay passes
    const TextureFormat outFormat = target.desc.format;
    const TextureFormat toneFormat = fxaa ? (hdrOut ? TextureFormat::Rgba16Float : ldrFormat) : outFormat;
    const FramePipeline* tonemap = farBlur ? outputPipeline(farPipelines, "tonemap_far_fs", toneFormat) : nullptr;
    const bool useDepth = tonemap != nullptr;
    if (!tonemap) tonemap = outputPipeline(tonemapPipelines, "tonemap_fs", toneFormat);
    const FramePipeline* fxaaPipe = fxaa ? outputPipeline(fxaaPipelines, "fxaa_fs", outFormat) : nullptr;
    if (tonemap && (!fxaa || fxaaPipe)) {
        commands.beginTiming("tonemap");
        // Target encoding (quenchToTarget in frame.hlsl): 0 display values, 1 linear for sRGB formats, 2 HDR linear.
        const float targetMode = hdrOut ? 2.0f : isSrgb(outFormat) ? 1.0f : 0.0f;
        const HdrKnee knee = hdrKnee(settings.toneCurve);
        const shader::PostUniforms tu{
            glm::vec4(1.0f / float(iw), 1.0f / float(ih), glm::max(env.whiteBalance, glm::vec2(0.0f))),
            glm::vec4(taaResolve && !upscaling ? std::clamp(settings.sharpen, 0.0f, 1.0f) : 0.0f,
                      bloomOn ? settings.bloomStrength : 0.0f, fu.options.x,
                      settings.toneCurve == ToneCurve::Agx ? 1.0f : 0.0f),
            glm::vec4(settings.vignette, fxaa ? 1.0f : 0.0f, targetMode, settings.dither && !hdrOut ? 1.0f : 0.0f),
            hdrOut
                ? glm::vec4(std::max(output.headroom, 1.0f), std::max(output.paperWhite, 1e-3f), knee.scene, knee.slope)
                : glm::vec4(0.0f),
            useDepth ? glm::vec4(view.nearPlane / (detail.end - detail.start),
                                 detail.start / (detail.end - detail.start), float(rw), float(rh))
                     : glm::vec4(0.f),
            glm::vec4(glm::max(env.shadowGain, glm::vec3(0.f)), std::max(env.saturation, 0.f)),
            glm::vec4(settings.sky ? glm::smoothstep(0.f, 0.5f, fu.skyZenith.w) : 0.f, 0.f, 0.f, 0.f)};
        const gpu::TextureSamplerBinding bindings[] = {
            {image, linearClamp},
            {bloomOn ? gpu::TextureRef(bloom[0]) : gpu::TextureRef(white), linearClamp},
            {adapted ? gpu::TextureRef(adaptation.gain()) : gpu::TextureRef(white), linearClamp}};
        const auto drawTone = [&](gpu::RenderPass& pass) {
            pass.bindPipeline(*tonemap);
            pass.bindSamplers(kFragment, 0, bindings);
            if (useDepth) {
                pass.bindSampler(kFragment, 3, {depth, pointClamp});
                pass.bindSampler(kFragment, 4,
                                 {stats.waterBursts > 0 ? surf.open() : gpu::TextureRef(white), pointClamp});
            }
            pass.pushUniforms(kFragment, 1, tu);
            pass.draw(3);
        };
        const auto overlay = [&](gpu::RenderPass& pass) {
            PassContext ctx{commands, &pass, fu, target, depth, outFormat, TextureFormat::Invalid, ow, oh, -1, output};
            runPasses(PassStage::Overlay, ctx, fu);
        };
        if (fxaa) {
            {
                const gpu::ColorTarget color{.texture = ldr, .load = gpu::LoadOp::DontCare, .cycle = true};
                gpu::RenderPass pass = commands.beginRenderPass(color);
                if (pass) {
                    drawTone(pass);
                    pass.end();
                }
            }
            const gpu::ColorTarget color{.texture = target, .load = gpu::LoadOp::DontCare};
            gpu::RenderPass pass = commands.beginRenderPass(color);
            if (pass) {
                const shader::PostUniforms pu{glm::vec4(1.0f / float(ow), 1.0f / float(oh), 0.0f, 0.0f),
                                              glm::vec4(0.0f),
                                              glm::vec4(0.0f, 0.0f, targetMode, 0.0f),
                                              glm::vec4(0.0f),
                                              glm::vec4(0.0f),
                                              glm::vec4(0.f),
                                              glm::vec4(0.f)};
                pass.bindPipeline(*fxaaPipe);
                pass.bindSampler(kFragment, 0, {ldr, linearClamp});
                pass.pushUniforms(kFragment, 1, pu);
                pass.draw(3);
                overlay(pass);
                pass.end();
            }
        } else {
            const gpu::ColorTarget color{.texture = target, .load = gpu::LoadOp::DontCare};
            gpu::RenderPass pass = commands.beginRenderPass(color);
            if (pass) {
                drawTone(pass);
                overlay(pass);
                pass.end();
            }
        }
        commands.endTiming();
    }
    commands.popDebugGroup();

    if (!scene.pageRoots.empty()) {
        const float pagePixels = std::abs(proj[1][1]) * .5f * float(rh);
        stats.clusterPagesGpu = dispatchPages(scene, commands, fu.viewProj, pagePixels, cut);
        if (!stats.clusterPagesGpu) {
            scene.pageBits.clear();
            for (auto* group : scene.pageGroups) group->priority = 0;
            // Visit the baked roots even for a reused GPU cut or a fallback with no resident tree.
            // Test the full subtree bounds, independent of the mesh currently standing in for it.
            for (auto& root : scene.pageRoots) {
                root.priority = 0;
                if (!root.visible) continue;
                const float ahead = glm::dot(root.center - cameraPos, cameraFwd) - root.radius;
                const float error = root.error * pagePixels;
                // Keep a selected child through small changes of view. Zero tolerance requests full detail.
                const float tolerance = settings.clusterLodErrorPixels * (root.detailed ? .9f : 1.f);
                if (ahead > view.nearPlane && error <= tolerance * ahead) continue;
                if (!sphereVisible(cutPlanes, root.center, root.radius) || occlusion.hidden(root.center, root.radius) ||
                    (settings.clusterCulling && lodDepth.hidden(root.center, root.radius)))
                    continue;
                root.priority = error / std::max(view.nearPlane, ahead);
                root.demand->priority = std::max(root.demand->priority, root.priority);
            }
        }
    }

    // ---- Temporal state for the next frame
    prevViewProj = viewProjStable;
    prevCameraPos = cameraPos;
    prevCameraFwd = cameraFwd;
    prevValid = true;
    imageDrawn = !pathFrame;
    ++frameIndex;
    ++sequenceIndex;
    for (std::uint32_t i = 0; i < slots; ++i) {
        InstanceEntry* inst = scene.instances.slot(i);
        if (!inst) continue;
        if (inst->moved) {
            inst->previous = inst->desc.transform;
            inst->moved = false;
        }
        if (skinnedOffsets[i] != kNotSkinned) {
            inst->skinnedOffset = skinnedOffsets[i];
            inst->skinnedFrame = frameIndex - 1;
        }
        inst->posed = false;
    }
    stats.pipelines = pipelineCount;
}

} // namespace detail

Result<Renderer> Renderer::create(gpu::Device& device, const RenderSettings& settings) {
    Renderer renderer;
    renderer.m_impl = std::make_unique<detail::RendererImpl>();
    renderer.m_impl->device = &device;
    renderer.m_impl->settings = settings;
    if (Result<void> r = renderer.m_impl->init(); !r) return Error{r.error()};
    return renderer;
}

Renderer::Renderer(Renderer&& other) noexcept = default;
Renderer& Renderer::operator=(Renderer&& other) noexcept = default;
Renderer::~Renderer() = default;

void Renderer::setSettings(const RenderSettings& settings) {
    const auto& prior = m_impl->settings;
    if (prior.screenSpaceRange != settings.screenSpaceRange) m_impl->screenSpace.dropOcclusionHistory();
    if (prior.indirectLight != settings.indirectLight || prior.indirectRange != settings.indirectRange ||
        prior.screenBounceRadius != settings.screenBounceRadius)
        m_impl->screenSpace.dropBounceHistory();
    m_impl->settings = settings;
    m_impl->applySettings();
}

const RenderSettings& Renderer::settings() const { return m_impl->settings; }
const ActiveEffects& Renderer::effects() const { return m_impl->effects; }
std::span<const std::string> Renderer::fallbacks() const { return m_impl->fallbacks; }

Result<SurfaceId> Renderer::addSurface(const SurfaceDesc& desc) {
    const std::string name(desc.name.empty() ? std::string_view("surface") : desc.name);
    if (!desc.vertexShader || !desc.fragmentShader || desc.vertexShader->stage != ShaderStage::Vertex ||
        desc.fragmentShader->stage != ShaderStage::Fragment ||
        (desc.basicFragmentShader && desc.basicFragmentShader->stage != ShaderStage::Fragment) ||
        (desc.localShadowFragmentShader && desc.localShadowFragmentShader->stage != ShaderStage::Fragment) ||
        (desc.shadowVertexShader && desc.shadowVertexShader->stage != ShaderStage::Vertex) ||
        (desc.shadowFragmentShader && desc.shadowFragmentShader->stage != ShaderStage::Fragment) ||
        (desc.transmittanceShader && desc.transmittanceShader->stage != ShaderStage::Fragment) ||
        (desc.gbufferShader && desc.gbufferShader->stage != ShaderStage::Fragment))
        return Error{std::format("surface '{}': needs a vertex and a fragment shader", name)};
    if (desc.rayHit > 0 && !desc.rayHitShaders)
        return Error{std::format("surface '{}': rayHit {} without rayHitShaders", name, desc.rayHit)};
    if (desc.rayHitShaders && m_impl->rayHitShaders && desc.rayHitShaders != m_impl->rayHitShaders)
        return Error{std::format("surface '{}': another quench_add_ray_hits() set than the renderer's surfaces have "
                                 "(a renderer takes one)",
                                 name)};
    detail::SurfaceEntry entry;
    if (desc.deformShader && desc.shadowVertexShader && m_impl->device->caps().computeShaders) {
        if (desc.deformShader->stage != ShaderStage::Compute)
            return Error{"surface deformation requires a compute shader"};
        auto pipeline = m_impl->device->createComputePipeline({.shader = desc.deformShader, .name = name});
        if (pipeline)
            entry.deform = std::move(*pipeline);
        else
            log::warning("render", "surface deformation: {}; using vertex shaders", pipeline.error());
    }
    entry.vertex = desc.vertexShader;
    entry.fragment = desc.fragmentShader;
    entry.basicFragment = desc.basicFragmentShader;
    entry.localShadowFragment = desc.localShadowFragmentShader;
    entry.shadowVertex = desc.shadowVertexShader;
    entry.shadowFragment = desc.shadowFragmentShader;
    entry.transmittanceFragment = desc.transmittanceShader;
    entry.gbufferFragment = desc.gbufferShader;
    entry.rayHit = desc.rayHit;
    entry.name = name;
    if (!m_impl->surfacePipeline(entry, detail::variantOf(BlendMode::Opaque, false, detail::Shading::Full)) ||
        (entry.basicFragment &&
         !m_impl->surfacePipeline(entry, detail::variantOf(BlendMode::Opaque, false, detail::Shading::Basic))))
        return Error{std::format("surface '{}': the pipeline could not be created (logged)", name)};
    if (desc.rayHitShaders) {
        m_impl->rayHitShaders = desc.rayHitShaders;
        m_impl->rayTracing.setSurfaceHits(desc.rayHitShaders);
    }
    return m_impl->surfaces.add(std::move(entry));
}

PassId Renderer::addPass(PassStage stage, std::string name, PassFn fn) {
    const PassId id = m_impl->passes.add({stage, std::move(name), std::move(fn)});
    m_impl->passOrder.push_back(id);
    return id;
}

void Renderer::removePass(PassId pass) {
    const bool removed = m_impl->passes.remove(pass);
    QUENCH_ASSERT(removed, "removePass: stale or null handle");
    (void)removed;
    std::erase(m_impl->passOrder, pass);
}

void Renderer::render(Scene& scene, const View& view, gpu::CommandBuffer& commands, const gpu::TextureRef& target,
                      const gpu::DisplayOutput& output) {
    QUENCH_PROFILE_ZONE("render.frame");
    m_impl->render(*scene.m_impl, view, commands, target, output);
}

Result<std::uint64_t> Renderer::downloadListTriangles() const {
    const auto count = m_impl->stats.clusterLodCommands;
    if (!count) return Error{"no native draw list"};
    std::uint64_t triangles = 0;
    const auto add = [&](const gpu::Buffer& list, bool skipLate) -> Result<void> {
        const auto bytes = m_impl->device->download(list, 0, count * 20);
        if (!bytes) return Error{bytes.error()};
        for (std::uint32_t i = 0; i < count; ++i) {
            if (skipLate && m_impl->lodWork[i].late()) continue;
            std::uint32_t draw[2];
            std::memcpy(draw, bytes->data() + i * 20, sizeof(draw));
            triangles += std::uint64_t(draw[0] / 3) * draw[1];
        }
        return {};
    };
    if (auto first = add(m_impl->refined ? m_impl->refinedArgs : m_impl->lodArguments, m_impl->revealed); !first)
        return Error{first.error()};
    if (m_impl->revealed)
        if (auto second = add(m_impl->revealedArgs, false); !second) return Error{second.error()};
    return triangles;
}

const RenderStats& Renderer::stats() const { return m_impl->stats; }
gpu::TextureFormat Renderer::hdrFormat() const { return m_impl->hdrFormat; }
gpu::TextureFormat Renderer::depthFormat() const { return m_impl->depthFormat; }
gpu::TextureFormat Renderer::shadowFormat() const { return m_impl->shadowFormat; }

} // namespace quench::render
