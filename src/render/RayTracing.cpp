#include "RayTracing.h"

#include <quench/core/Log.h>

#include <render_frame_shaders.h>
#include <render_raydenoise_shaders.h>
#include <render_raylight_shaders.h>
#include <render_raytrace_shaders.h>
#include <render_water_shaders.h>

#include <glm/matrix.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <initializer_list>

namespace quench::render::detail {
namespace {

using gpu::TextureFormat;
using gpu::TextureUsage;

constexpr ShaderStage kFragment = ShaderStage::Fragment;
constexpr TextureFormat kMaskFormat = TextureFormat::Rgba8Unorm;
constexpr TextureFormat kLightFormat = TextureFormat::Rgba16Float;
constexpr TextureFormat kNormalFormat = TextureFormat::Rgba16Float;
constexpr TextureFormat kDistanceFormat = TextureFormat::Rg16Float;
// A skinned bottom level is refitted to each pose and built again after this many refits: refits keep the build's
// tree, which loosens as limbs move away from the pose it was built in. The top level likewise as instances move.
constexpr std::uint32_t kRefitsPerBuild = 60;
constexpr std::uint32_t kTopRefitsPerBuild = 30;
// The hit texture arrays: every material texture once, scaled to one size with mip levels.
constexpr std::uint32_t kHitTextureSize = QUENCH_RT_HIT_TEXTURE_SIZE;
constexpr std::uint32_t kMaxHitLayers = 64;
constexpr std::uint32_t kWaterFloorLevels = 6; // of the water's traced floor: a blur of up to 32 pixels

std::array<float, 12> rowsOf(const glm::mat4& m) {
    std::array<float, 12> t{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c) t[std::size_t(r * 4 + c)] = m[c][r];
    return t;
}

std::uint32_t grown(std::uint32_t capacity, std::size_t needed, std::uint32_t minimum) {
    std::uint32_t c = std::max(capacity, minimum);
    while (c < needed) c *= 2;
    return c;
}

bool idLess(MeshId a, MeshId b) { return a.index != b.index ? a.index < b.index : a.generation < b.generation; }

std::uint64_t textureBytes(const gpu::Texture& t) {
    if (!t) return 0;
    const gpu::TextureDesc& d = t.desc();
    return gpu::levelByteSize(d.format, d.width, d.height, d.layers);
}

} // namespace

bool RayTracing::init(gpu::Device& device, std::uint32_t& pipelines, const RaySamplers& samplers) {
    m_device = &device;
    m_pipelineCount = &pipelines;
    m_samplers = samplers;
    m_available = false;
    m_lighting = false;
    if (!device.caps().rayTracing) return false;
    const ShaderBlob* trace = shaders::render_raytrace.find("rt_shadow_fs");
    if (!trace) {
        log::warning("render", "ray tracing: this build has no ray query shaders (QUENCH_RAY_QUERY_SHADERS, DXC); "
                               "shadow maps");
        return false;
    }
    const ShaderBlob* fullscreen = shaders::render_frame.find("fullscreen_vs");
    const auto make = [&](gpu::GraphicsPipeline& out, const ShaderBlob* shader,
                          std::span<const gpu::ColorTargetDesc> targets, const char* name) {
        if (!shader) {
            log::error("render", "pipeline '{}': the shader is not in this build", name);
            return false;
        }
        Result<gpu::GraphicsPipeline> p = device.createPipeline(
            {.vertexShader = fullscreen, .fragmentShader = shader, .colorTargets = targets, .name = name});
        if (!p) {
            log::error("render", "pipeline '{}': {}", name, p.error());
            return false;
        }
        out = std::move(*p);
        ++pipelines;
        return true;
    };
    const gpu::ColorTargetDesc mask{kMaskFormat};
    const gpu::ColorTargetDesc maskAndLocal[] = {{kMaskFormat}, {kMaskFormat}};
    const gpu::ColorTargetDesc denoiseInputs[] = {{kAlbedoFormat}, {kAlbedoFormat}, {kRoughnessFormat}};
    if (!make(m_tracePipeline, trace, {&mask, 1}, "render ray trace") ||
        !make(m_denoiseInputsPipeline, shaders::render_raydenoise.find("rt_denoise_inputs_fs"), denoiseInputs,
              "render denoise inputs") ||
        !make(m_traceLocalPipeline, shaders::render_raytrace.find("rt_shadow_local_fs"), maskAndLocal,
              "render ray trace local") ||
        !make(m_denoisePipeline, shaders::render_raytrace.find("rt_denoise_fs"), {&mask, 1}, "render ray denoise") ||
        !m_maskFilter.init(device, kMaskFormat, "ray mask", pipelines) ||
        !m_localFilter.init(device, kMaskFormat, "ray local shadows", pipelines)) {
        log::error("render", "ray tracing pipelines failed (logged); shadow maps");
        return false;
    }
    // Bound when no instance needs them.
    if (!ensureBuffer(m_vertices, m_vertexBytes, 256, "render ray vertices") ||
        !ensureBuffer(m_indices, m_indexBytes, 256, "render ray indices") ||
        !ensureBuffer(m_instanceTable, m_instanceBytes, 256, "render ray instances"))
        return false;
    m_available = true;

    if (!shaders::render_raylight.find("rt_reflect_fs")) {
        log::warning("render", "ray tracing: this build has no ray query shaders for reflections, indirect light "
                               "and the path tracer; sky reflections and ambient light");
        return true;
    }
    const gpu::ColorTargetDesc light{kLightFormat}, distance{kDistanceFormat};
    m_lighting =
        make(m_reflectPipelines[0][0], shaders::render_raylight.find("rt_reflect_fs"), {&light, 1},
             "render ray reflect") &&
        make(m_indirectPipelines[0][0], shaders::render_raylight.find("rt_indirect_fs"), {&light, 1},
             "render ray indirect") &&
        make(m_probeTracePipelines[0][0], shaders::render_raylight.find("rt_probe_trace_fs"), {&light, 1},
             "render probe rays") &&
        make(m_probeDataPipeline, shaders::render_raylight.find("rt_probe_data_fs"), {&light, 1},
             "render probe data") &&
        make(m_probeIrradiancePipeline, shaders::render_raylight.find("rt_probe_irradiance_fs"), {&light, 1},
             "render probe irradiance") &&
        make(m_probeDistancePipeline, shaders::render_raylight.find("rt_probe_distance_fs"), {&distance, 1},
             "render probe distance") &&
        make(m_reflectPipelines[0][1], shaders::render_raylight.find("rt_reflect_maps_fs"), {&light, 1},
             "render ray reflect (normal maps)") &&
        make(m_indirectPipelines[0][1], shaders::render_raylight.find("rt_indirect_maps_fs"), {&light, 1},
             "render ray indirect (normal maps)") &&
        make(m_probeTracePipelines[0][1], shaders::render_raylight.find("rt_probe_trace_maps_fs"), {&light, 1},
             "render probe rays (normal maps)") &&
        make(m_waterPipelines[0][0], shaders::render_raylight.find("rt_water_fs"), {&light, 1}, "render water rays") &&
        make(m_waterPipelines[0][1], shaders::render_raylight.find("rt_water_maps_fs"), {&light, 1},
             "render water rays (normal maps)") &&
        m_reflectionFilter.init(device, kLightFormat, "ray reflections", pipelines) &&
        m_indirectFilter.init(device, kLightFormat, "ray indirect", pipelines, true);
    if (!m_lighting)
        log::error("render", "ray-traced lighting pipelines failed (logged); sky reflections and ambient light");
    return true;
}

Result<gpu::GraphicsPipeline> RayTracing::hitPipeline(const char* entry, TextureFormat format, const char* name,
                                                      bool surfaces) {
    const ShaderTable* table = surfaces ? m_surfaceTable : &shaders::render_raylight;
    const ShaderBlob* shader = table ? table->find(entry) : nullptr;
    if (!shader)
        return Error{std::format("the shader '{}' is not in {}", entry,
                                 surfaces ? "the quench_add_ray_hits() set" : "this build")};
    const gpu::ColorTargetDesc color{format};
    Result<gpu::GraphicsPipeline> p =
        m_device->createPipeline({.vertexShader = shaders::render_frame.find("fullscreen_vs"),
                                  .fragmentShader = shader,
                                  .colorTargets = {&color, 1},
                                  .name = name});
    if (p && m_pipelineCount) ++*m_pipelineCount;
    return p;
}

void RayTracing::setSurfaceHits(const ShaderTable* table) {
    if (table == m_surfaceTable) return;
    m_surfaceTable = table;
    for (HitVariants* v : {&m_reflectPipelines, &m_indirectPipelines, &m_probeTracePipelines, &m_waterPipelines})
        (*v)[1] = {};
    m_surfacePipelines = m_surfaceFailed = m_surfaceHits = false;
}

bool RayTracing::ensureSurfacePipelines() {
    if (m_surfacePipelines) return true;
    if (m_surfaceFailed || !m_surfaceTable || !m_lighting) return false;
    struct Pass {
        HitVariants& pipelines;
        const char* entries[2];
        const char* names[2];
    };
    const Pass passes[] = {
        {m_reflectPipelines,
         {"rt_reflect_fs", "rt_reflect_maps_fs"},
         {"render ray reflect (surfaces)", "render ray reflect (surfaces, normal maps)"}},
        {m_indirectPipelines,
         {"rt_indirect_fs", "rt_indirect_maps_fs"},
         {"render ray indirect (surfaces)", "render ray indirect (surfaces, normal maps)"}},
        {m_probeTracePipelines,
         {"rt_probe_trace_fs", "rt_probe_trace_maps_fs"},
         {"render probe rays (surfaces)", "render probe rays (surfaces, normal maps)"}},
        {m_waterPipelines,
         {"rt_water_fs", "rt_water_maps_fs"},
         {"render water rays (surfaces)", "render water rays (surfaces, normal maps)"}},
    };
    for (const Pass& pass : passes) {
        for (int maps = 0; maps < 2; ++maps) {
            Result<gpu::GraphicsPipeline> p = hitPipeline(pass.entries[maps], kLightFormat, pass.names[maps], true);
            if (!p) {
                log::error("render", "ray hits of surfaces: pipeline '{}': {}; their hits take the standard surface",
                           pass.names[maps], p.error());
                for (HitVariants* v :
                     {&m_reflectPipelines, &m_indirectPipelines, &m_probeTracePipelines, &m_waterPipelines})
                    (*v)[1] = {};
                m_surfaceFailed = true;
                return false;
            }
            pass.pipelines[1][std::size_t(maps)] = std::move(*p);
        }
    }
    m_surfacePipelines = true;
    return true;
}

bool RayTracing::ensureBuffer(gpu::Buffer& buffer, std::uint32_t& capacity, std::uint32_t bytes, const char* name) {
    if (buffer && capacity >= bytes) return true;
    // Rounding the Saltmarsh vertex table to 1 GiB made both Windows drivers return zeroes on reads.
    // Grow large buffers in 64 MiB steps and keep the descriptor below that boundary.
    constexpr std::uint32_t step = 64u << 20;
    constexpr std::uint32_t limit = (1u << 30) - 256u;
    const bool sdl = m_device->caps().backend == gpu::Backend::SdlGpu;
    if (sdl && bytes > limit) {
        log::error("render", "{} needs {} bytes, exceeding the ray table limit of {}", name, bytes, limit);
        return false;
    }
    const std::uint32_t size =
        sdl && bytes > step ? std::min(limit, (bytes + step - 1) & ~(step - 1)) : grown(capacity, bytes, 256);
    Result<gpu::Buffer> b =
        m_device->createBuffer({.usage = gpu::BufferUsage::GraphicsStorageRead, .size = size, .name = name});
    if (!b) {
        log::error("render", "{} ({} bytes): {}", name, size, b.error());
        return false;
    }
    buffer = std::move(*b);
    capacity = size;
    return true;
}

bool RayTracing::createTarget(gpu::Texture& out, TextureFormat format, std::uint32_t width, std::uint32_t height,
                              const char* name, TextureUsage usage, std::uint32_t mipLevels) {
    Result<gpu::Texture> t = m_device->createTexture(
        {.format = format, .usage = usage, .width = width, .height = height, .mipLevels = mipLevels, .name = name});
    if (!t) {
        log::error("render", "target '{}' {} x {}: {}", name, width, height, t.error());
        return false;
    }
    out = std::move(*t);
    return true;
}

bool RayTracing::ensureTargets(std::uint32_t width, std::uint32_t height, TextureFormat depthFormat,
                               const RayTargets& targets) {
    if (m_mask && m_width == width && m_height == height && m_targets == targets) return true;
    releaseTargets();
    const TextureUsage depthUsage = TextureUsage::DepthStencilTarget | TextureUsage::Sampled;
    bool ok = createTarget(m_depth[0], depthFormat, width, height, "render ray depth 0", depthUsage) &&
              createTarget(m_depth[1], depthFormat, width, height, "render ray depth 1", depthUsage) &&
              createTarget(m_raw, kMaskFormat, width, height, "render ray trace") &&
              createTarget(m_mask, kMaskFormat, width, height, "render ray mask") &&
              m_maskFilter.ensureTargets(width, height);
    if (ok && targets.gbuffer)
        ok = createTarget(m_gbufferNormal, kNormalFormat, width, height, "render gbuffer normal") &&
             createTarget(m_gbufferAlbedo, TextureFormat::Rgba8Unorm, width, height, "render gbuffer albedo");
    if (ok && targets.gbuffer && targets.denoiseInputs)
        ok = createTarget(m_diffuseAlbedo, kAlbedoFormat, width, height, "render diffuse albedo") &&
             createTarget(m_specularAlbedo, kAlbedoFormat, width, height, "render specular albedo") &&
             createTarget(m_roughness, kRoughnessFormat, width, height, "render roughness");
    if (ok && targets.local)
        ok = createTarget(m_localRaw, kMaskFormat, width, height, "render ray local trace") &&
             createTarget(m_local, kMaskFormat, width, height, "render ray local shadows") &&
             m_localFilter.ensureTargets(width, height);
    if (ok && targets.reflections)
        ok = createTarget(m_reflectionsRaw, kLightFormat, width, height, "render ray reflections trace") &&
             createTarget(m_reflections, kLightFormat, width, height, "render ray reflections") &&
             m_reflectionFilter.ensureTargets(width, height);
    if (ok && targets.indirect)
        ok = createTarget(m_indirectRaw, kLightFormat, width, height, "render ray indirect trace") &&
             createTarget(m_indirect, kLightFormat, width, height, "render ray indirect") &&
             m_indirectFilter.ensureTargets(width, height);
    if (ok && targets.waterMirror)
        ok = createTarget(m_waterDirections, kLightFormat, width, height, "render water directions") &&
             createTarget(m_waterMirror, kLightFormat, width, height, "render water reflection");
    // With mip levels: the water's draw reads the floor blurred by the waves too short to bend its picture.
    if (ok && targets.water)
        ok = createTarget(m_waterFloor, kLightFormat, width, height, "render water rays",
                          TextureUsage::ColorTarget | TextureUsage::Sampled,
                          std::min<std::uint32_t>(kWaterFloorLevels, std::bit_width(std::min(width, height))));
    if (ok && targets.probeCascades > 0) {
        // Per cascade a band of rays and a row of tiles in each atlas; the probes' data (a texel each) also below the
        // irradiance atlas's tiles (Probes.hlsli).
        const auto cascades = std::uint32_t(targets.probeCascades);
        const auto probes = std::uint32_t(kProbeCounts.x * kProbeCounts.y * kProbeCounts.z) * cascades;
        const auto columns = std::uint32_t(kProbeCounts.x * kProbeCounts.y);
        const auto rows = std::uint32_t(kProbeCounts.z) * cascades;
        const std::uint32_t dataRows = targets.probeData ? rows : 0;
        ok = createTarget(m_probeRays, kLightFormat, kProbeRays, probes, "render probe rays");
        for (int i = 0; ok && i < 2; ++i)
            ok = createTarget(m_probeIrradiance[std::size_t(i)], kLightFormat, columns * kIrradianceTile,
                              rows * kIrradianceTile + dataRows, "render probe irradiance") &&
                 createTarget(m_probeDistance[std::size_t(i)], kDistanceFormat, columns * kDistanceTile,
                              rows * kDistanceTile, "render probe distance") &&
                 (!targets.probeData ||
                  createTarget(m_probeData[std::size_t(i)], kLightFormat, columns, rows, "render probe data"));
    }
    if (!ok) {
        releaseTargets();
        return false;
    }
    m_width = width;
    m_height = height;
    m_targets = targets;
    m_recreated = true;
    return true;
}

void RayTracing::releaseTargets() {
    m_depth = {};
    m_gbufferNormal = {};
    m_gbufferAlbedo = {};
    m_diffuseAlbedo = {};
    m_specularAlbedo = {};
    m_roughness = {};
    m_raw = {};
    m_mask = {};
    m_localRaw = {};
    m_local = {};
    m_reflectionsRaw = {};
    m_reflections = {};
    m_indirectRaw = {};
    m_indirect = {};
    m_waterFloor = {};
    m_waterDirections = {};
    m_waterMirror = {};
    m_probeRays = {};
    m_probeIrradiance = {};
    m_probeDistance = {};
    m_probeData = {};
    m_probesValid = false;
    m_maskFilter.release();
    m_localFilter.release();
    m_reflectionFilter.release();
    m_indirectFilter.release();
    m_width = m_height = 0;
    m_targets = {};
}

// The vertices and indices of the meshes the shaders read: every instance's for the hit passes, else those of
// cut-out and translucent casters; copied once per set of meshes.
bool RayTracing::updateTables(gpu::CommandBuffer& commands, std::uint64_t scene, std::span<const RayCaster> casters,
                              bool all) {
    std::vector<TableMesh> meshes;
    for (const RayCaster& c : casters) {
        const bool cutOut = c.material->desc.alphaCutoff > 0.0f;
        if (!all && !c.translucent && !cutOut) continue;
        meshes.push_back({c.instance->desc.mesh, c.mesh});
    }
    std::sort(meshes.begin(), meshes.end(), [](const TableMesh& a, const TableMesh& b) { return idLess(a.id, b.id); });
    meshes.erase(
        std::unique(meshes.begin(), meshes.end(), [](const TableMesh& a, const TableMesh& b) { return a.id == b.id; }),
        meshes.end());
    std::uint32_t vertexBytes = 0, indices = 0;
    for (TableMesh& m : meshes) {
        if (std::uint64_t(vertexBytes) + m.mesh->vertices.desc().size > UINT32_MAX ||
            std::uint64_t(indices) + m.mesh->indexCount > UINT32_MAX / sizeof(std::uint32_t)) {
            log::error("render", "ray geometry exceeds the buffer address range");
            return false;
        }
        m.firstVertex = (vertexBytes / 4u) | (m.mesh->compact ? 0x80000000u : 0u);
        m.firstIndex = indices;
        vertexBytes += m.mesh->vertices.desc().size;
        indices += m.mesh->indexCount;
    }
    const bool same = scene == m_tableScene && meshes.size() == m_tableMeshes.size() &&
                      std::equal(meshes.begin(), meshes.end(), m_tableMeshes.begin(),
                                 [](const TableMesh& a, const TableMesh& b) { return a.id == b.id; });
    if (same) return true;
    m_tableScene = scene;
    const auto indexBytes = std::uint32_t(indices * sizeof(std::uint32_t));
    if (!ensureBuffer(m_vertices, m_vertexBytes, vertexBytes, "render ray vertices") ||
        !ensureBuffer(m_indices, m_indexBytes, indexBytes, "render ray indices")) {
        m_tableMeshes.clear();
        return false;
    }
    if (!meshes.empty()) {
        gpu::CopyPass copy = commands.beginCopyPass();
        for (const TableMesh& m : meshes) {
            copy.copy({m.mesh->vertices}, 0, {m_vertices}, (m.firstVertex & 0x7fffffffu) * 4u,
                      m.mesh->vertices.desc().size);
            copy.copy({m.mesh->indices}, 0, {m_indices}, m.firstIndex * std::uint32_t(sizeof(std::uint32_t)),
                      m.mesh->indexCount * std::uint32_t(sizeof(std::uint32_t)));
        }
        copy.end();
    }
    m_tableMeshes = std::move(meshes);
    return true;
}

void RayTracing::updateHitArray(gpu::CommandBuffer& commands, HitArray& array, std::uint64_t scene,
                                std::span<const std::pair<TextureId, const gpu::Texture*>> wanted,
                                std::vector<int>& layers) {
    layers.assign(wanted.size(), -1);
    // Apply the request order before marking cached layers as used. Otherwise a cached opaque
    // texture could block a newly loaded cut-out even though the cut-out has priority.
    if (wanted.size() > kMaxHitLayers) {
        if (!m_hitLayersLogged) {
            log::warning("render",
                         "ray tracing: more than {} material textures in {}. Additional hits use material values only",
                         kMaxHitLayers, array.name);
            m_hitLayersLogged = true;
        }
        wanted = wanted.first(kMaxHitLayers);
    }
    for (HitLayer& l : array.layers) l.used = false;
    const auto find = [&](TextureId id, const gpu::Texture* t) {
        for (std::size_t i = 0; i < array.layers.size(); ++i) {
            const HitLayer& l = array.layers[i];
            if (l.scene == scene && l.id == id && l.native == gpu::TextureRef(*t).native) return int(i);
        }
        return -1;
    };
    std::vector<std::size_t> missing;
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        const int layer = find(wanted[i].first, wanted[i].second);
        if (layer >= 0) {
            array.layers[std::size_t(layer)].used = true;
            layers[i] = layer;
        } else {
            missing.push_back(i);
        }
    }
    if (missing.empty()) return;
    // Grow when the textures of this frame do not fit; the copies are made again into the new array.
    const std::size_t count = wanted.size();
    const std::uint32_t capacity = array.texture ? array.texture.desc().layers : 0;
    if (count > capacity) {
        const std::uint32_t layersNeeded = std::min(grown(capacity, count, 4), kMaxHitLayers);
        Result<gpu::Texture> t = m_device->createTexture({.type = gpu::TextureType::Texture2DArray,
                                                          .format = array.format,
                                                          .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                                          .width = kHitTextureSize,
                                                          .height = kHitTextureSize,
                                                          .layers = layersNeeded,
                                                          .mipLevels = std::bit_width(kHitTextureSize),
                                                          .name = array.name});
        if (!t) {
            log::error("render", "hit texture array ({} layers): {}; hits read their material's values only",
                       layersNeeded, t.error());
            return;
        }
        array.texture = std::move(*t);
        array.layers.assign(layersNeeded, {});
        std::fill(layers.begin(), layers.end(), -1);
        missing.clear();
        for (std::size_t i = 0; i < wanted.size(); ++i) missing.push_back(i);
    }
    bool copied = false;
    for (const std::size_t i : missing) {
        // A layer not used this frame, empty ones first.
        int free = -1;
        for (std::size_t l = 0; l < array.layers.size(); ++l) {
            if (array.layers[l].used) continue;
            if (free < 0 || !array.layers[l].native) free = int(l);
            if (!array.layers[l].native) break;
        }
        if (free < 0) continue;
        const gpu::Texture& source = *wanted[i].second;
        const gpu::TextureDesc& d = source.desc();
        // The mip level nearest the array's size (at least its size where there is one).
        std::uint32_t level = 0;
        while (level + 1 < d.mipLevels && std::min(d.width >> (level + 1), d.height >> (level + 1)) >= kHitTextureSize)
            ++level;
        commands.blit({.source = {.texture = source, .mipLevel = level},
                       .destination = {.texture = array.texture,
                                       .layer = std::uint32_t(free),
                                       .width = kHitTextureSize,
                                       .height = kHitTextureSize},
                       .filter = gpu::Filter::Linear});
        array.layers[std::size_t(free)] = {scene, wanted[i].first, gpu::TextureRef(source).native, true};
        layers[i] = free;
        copied = true;
    }
    // The levels under the copies, for rays as narrow as a pixel (rtHitFootprint).
    if (copied) commands.generateMipmaps(array.texture);
}

bool RayTracing::build(gpu::CommandBuffer& commands, const SceneImpl& scene, std::span<const RayCaster> casters,
                       bool hitData, bool shadowQueries, const gpu::BufferRef& skinned, RayTracingStats& stats) {
    m_instances.clear();
    m_data.clear();
    m_alphaTextures.clear();
    m_normalMaps = false;
    m_surfaceHits = false;
    m_skinned = skinned;
    if (!m_available || casters.empty()) return false;
    if (!updateTables(commands, scene.serial, casters, hitData)) return false;
    m_tableAll = hitData;

    // The hit texture arrays: base color and emissive (sRGB), metallic-roughness and normal maps (linear).
    std::vector<int> colorLayers, linearLayers;
    std::vector<std::pair<TextureId, const gpu::Texture*>> colorWanted, linearWanted;
    const auto want = [&scene](std::vector<std::pair<TextureId, const gpu::Texture*>>& list, TextureId id) {
        const TextureEntry* t = scene.textures.get(id);
        if (!t || !t->texture) return; // unset or still loading
        for (const auto& w : list)
            if (w.first == id) return;
        list.emplace_back(id, &t->texture);
    };
    // Keep the first masks at native resolution. Extra masks share the hit color array and its cache.
    // Request them before ordinary colors so opaque scenery cannot crowd out holes in the canopy.
    for (const RayCaster& c : casters) {
        const MaterialDesc& m = c.material->desc;
        if (!c.translucent && m.alphaCutoff <= 0.0f) continue;
        if (shadowQueries && c.caster) {
            const TextureEntry* t = scene.textures.get(m.textures[0]);
            if (!t || !t->texture) continue;
            const auto it = std::find(m_alphaTextures.begin(), m_alphaTextures.end(), &t->texture);
            if (it != m_alphaTextures.end()) continue;
            if (m_alphaTextures.size() < QUENCH_RT_ALPHA_TEXTURES) {
                m_alphaTextures.push_back(&t->texture);
                if (!hitData) continue;
            }
        }
        want(colorWanted, m.textures[0]);
    }
    if (hitData) {
        // Keep silhouettes first, then the base colours of large subjects
        // in the view. A late upload should not lose its paint to a distant
        // prop. Leave TLAS order, layer count and cached assignments intact.
        for (const RayCaster& c : casters)
            if (c.prominent) want(colorWanted, c.material->desc.textures[0]);
        for (const RayCaster& c : casters) {
            const MaterialDesc& m = c.material->desc;
            if (!c.prominent) want(colorWanted, m.textures[0]);
            want(colorWanted, m.textures[3]);
            want(linearWanted, m.textures[1]);
            want(linearWanted, m.textures[2]);
        }
    }
    if (hitData || !colorWanted.empty()) {
        if (m_hitColor.format == TextureFormat::Invalid) {
            m_hitColor.format = TextureFormat::Rgba8UnormSrgb;
            m_hitColor.name = "render hit colors";
            m_hitLinear.format = TextureFormat::Rgba8Unorm;
            m_hitLinear.name = "render hit data";
        }
        updateHitArray(commands, m_hitColor, scene.serial, colorWanted, colorLayers);
        updateHitArray(commands, m_hitLinear, scene.serial, linearWanted, linearLayers);
        stats.hitTextures =
            std::uint32_t(std::count_if(colorLayers.begin(), colorLayers.end(), [](int l) { return l >= 0; }) +
                          std::count_if(linearLayers.begin(), linearLayers.end(), [](int l) { return l >= 0; }));
    }
    const auto layerOf = [](const std::vector<std::pair<TextureId, const gpu::Texture*>>& list,
                            const std::vector<int>& layers, TextureId id) {
        for (std::size_t i = 0; i < list.size(); ++i)
            if (list[i].first == id) return float(layers[i]);
        return -1.0f;
    };

    // The bottom levels and the top level in passes of their own, timed as "blas" and "tlas"; a frame that builds,
    // refits or compacts no bottom level has no "blas" pass.
    gpu::AccelerationStructurePass bottomPass;
    bool bottomFailed = false;
    const auto bottomLevels = [&]() -> gpu::AccelerationStructurePass* {
        if (!bottomPass && !bottomFailed) {
            commands.beginTiming("blas");
            bottomPass = commands.beginAccelerationStructurePass();
            if (!bottomPass) {
                commands.endTiming();
                bottomFailed = true;
            }
        }
        return bottomPass ? &bottomPass : nullptr;
    };
    const auto endBottomLevels = [&] {
        if (!bottomPass) return;
        bottomPass.end();
        commands.endTiming();
    };
    const auto create = [this](const gpu::AccelerationStructureDesc& desc) -> gpu::AccelerationStructure {
        Result<gpu::AccelerationStructure> s = m_device->createAccelerationStructure(desc);
        if (!s) {
            log::error("render", "acceleration structure '{}': {}", desc.name, s.error());
            return {};
        }
        return std::move(*s);
    };
    bool replaced = false; // a bottom level the top level's last build had is another object now
    for (const RayCaster& c : casters) {
        MeshEntry& mesh = *c.mesh;
        const std::uint32_t triangles = mesh.indexCount / 3;
        if (triangles == 0) continue;
        gpu::RayGeometry geometry{.vertices = {mesh.vertices},
                                  .vertexStride = std::uint32_t(mesh.compact ? sizeof(CompactVertex) : sizeof(Vertex)),
                                  .vertexCount = mesh.vertexCount,
                                  .indices = {mesh.indices},
                                  .triangleCount = triangles};
        const gpu::AccelerationStructure* bottom = nullptr;
        if (c.skinned.buffer) {
            InstanceEntry& inst = *c.instance;
            geometry.vertices = c.skinned.buffer;
            geometry.vertexOffset = c.skinned.offset;
            const bool fresh = !inst.rayStructure || inst.rayStructure.desc().vertexCount != mesh.vertexCount ||
                               inst.rayStructure.desc().triangleCount != triangles;
            if (fresh) {
                inst.rayStructure = create({.vertexCount = mesh.vertexCount,
                                            .triangleCount = triangles,
                                            .allowRefit = true,
                                            .name = "render ray skinned"});
                replaced = true;
            }
            if (!inst.rayStructure) continue;
            gpu::AccelerationStructurePass* pass = bottomLevels();
            if (!pass) return false;
            if (fresh || inst.rayRefits >= kRefitsPerBuild) {
                pass->build(inst.rayStructure, geometry);
                // A crowd made in one frame would otherwise build again all in one frame.
                inst.rayRefits = fresh ? m_skinnedBuilds++ % kRefitsPerBuild : 0;
                ++stats.builds;
            } else {
                pass->refit(inst.rayStructure, geometry);
                ++inst.rayRefits;
                ++stats.refits;
            }
            bottom = &inst.rayStructure;
        } else {
            using Compaction = MeshEntry::Compaction;
            if (!mesh.rayStructure) {
                mesh.rayStructure =
                    create({.vertexCount = mesh.vertexCount, .triangleCount = triangles, .name = "render ray mesh"});
                if (!mesh.rayStructure) continue;
                gpu::AccelerationStructurePass* pass = bottomLevels();
                if (!pass) return false;
                pass->build(mesh.rayStructure, geometry);
                // Rigid meshes do not change: a compacted copy replaces the built one once its size is known.
                pass->queryCompactedSize(mesh.rayStructure);
                mesh.rayCompaction = Compaction::Queried;
                ++stats.builds;
                replaced = true;
            } else if (mesh.rayCompaction == Compaction::Queried) {
                if (const std::optional<std::uint32_t> size = m_device->compactedSize(mesh.rayStructure)) {
                    gpu::AccelerationStructure compacted =
                        *size > 0 ? create({.compactedSize = *size, .name = "render ray mesh"})
                                  : gpu::AccelerationStructure{};
                    mesh.rayCompaction = Compaction::Done;
                    gpu::AccelerationStructurePass* pass = compacted ? bottomLevels() : nullptr;
                    if (compacted && !pass) return false;
                    if (compacted) {
                        pass->copyAndCompact(mesh.rayStructure, compacted);
                        stats.compactedBytes +=
                            std::max(mesh.rayStructure.bytes(), compacted.bytes()) - compacted.bytes();
                        mesh.rayStructure = std::move(compacted); // the command buffer keeps the source alive
                        ++stats.compactions;
                        replaced = true;
                    }
                }
            }
            bottom = &mesh.rayStructure;
        }

        const MaterialDesc& m = c.material->desc;
        const bool cutOut = m.alphaCutoff > 0.0f;
        std::uint8_t mask = 0;
        const bool emitter = c.material->light > 0;
        if (c.caster) mask |= c.translucent ? QUENCH_RT_MASK_TRANSLUCENT : QUENCH_RT_MASK_CASTER;
        if (hitData)
            mask |= emitter         ? QUENCH_RT_MASK_EMITTER
                    : c.translucent ? QUENCH_RT_MASK_SEE_THROUGH
                                    : QUENCH_RT_MASK_VISIBLE;
        if (mask == 0) continue;
        // A surface with a vertex function is drawn away from its mesh, which is what the bottom level holds: a ray
        // from where a closed, single-sided mesh is drawn can start inside the one the rays meet, and would end on
        // the inside of its own far wall. The back of such an instance is not there for the rays, as it is not for
        // the rasterizer: its hits are candidates, and the shaders pass the back-facing ones (RayInstanceData::maps).
        const bool frontOnly = c.moved && !m.doubleSided && !c.translucent && !emitter;
        gpu::RayInstance instance{.bottomLevel = bottom,
                                  .transform = rowsOf(c.instance->desc.transform),
                                  .mask = mask,
                                  .flags = c.translucent || cutOut || frontOnly ? gpu::RayInstanceFlags::NonOpaque
                                                                                : gpu::RayInstanceFlags::Opaque};
        if (hitData || c.translucent || cutOut || frontOnly) {
            // Only what the shaders read of a mesh is in the tables: none of an opaque one's without hit shading.
            const auto found = std::lower_bound(m_tableMeshes.begin(), m_tableMeshes.end(), c.instance->desc.mesh,
                                                [](const TableMesh& t, MeshId id) { return idLess(t.id, id); });
            const TableMesh none{};
            const TableMesh* table =
                found != m_tableMeshes.end() && found->id == c.instance->desc.mesh ? &*found : &none;
            int alphaSlot = -1;
            if (shadowQueries && c.caster && (c.translucent || cutOut)) {
                if (const TextureEntry* t = scene.textures.get(m.textures[0])) {
                    const auto it = std::find(m_alphaTextures.begin(), m_alphaTextures.end(), &t->texture);
                    if (it != m_alphaTextures.end()) alphaSlot = int(it - m_alphaTextures.begin());
                }
            }
            const std::uint32_t skinnedFirst =
                c.skinned.buffer ? 1 + c.skinned.offset / std::uint32_t(sizeof(Vertex)) : 0;
            const glm::mat3 normal = glm::transpose(glm::inverse(glm::mat3(c.instance->desc.transform)));
            shader::RayInstanceData d{};
            d.geometry = glm::vec4(std::bit_cast<float>(table->firstIndex), std::bit_cast<float>(table->firstVertex),
                                   std::bit_cast<float>(skinnedFirst),
                                   c.translucent ? 2.0f
                                   : cutOut      ? 1.0f
                                                 : 0.0f);
            d.color = m.baseColor * c.instance->desc.color;
            d.emissive = glm::vec4(m.emissive, cutOut ? m.alphaCutoff : 0.0f);
            // The shape of a one-sided area light: its back is a black surface (RtSurface::back).
            const bool twoSided = c.material->light > 0 ? c.material->lightTwoSided : m.doubleSided;
            d.surface = glm::vec4(m.roughness, m.metallic, float(alphaSlot), twoSided ? 1.0f : 0.0f);
            d.layers = glm::vec4(layerOf(colorWanted, colorLayers, m.textures[0]),
                                 layerOf(linearWanted, linearLayers, m.textures[1]),
                                 layerOf(colorWanted, colorLayers, m.textures[3]), float(c.material->light));
            d.normal0 = glm::vec4(normal[0][0], normal[1][0], normal[2][0], std::clamp(m.anisotropy, 0.0f, 1.0f));
            d.normal1 = glm::vec4(normal[0][1], normal[1][1], normal[2][1], std::cos(m.anisotropyRotation));
            d.normal2 = glm::vec4(normal[0][2], normal[1][2], normal[2][2], std::sin(m.anisotropyRotation));
            d.maps = glm::vec4(layerOf(linearWanted, linearLayers, m.textures[2]), 0.0f, 0.0f, frontOnly ? 1.0f : 0.0f);
            m_normalMaps = m_normalMaps || d.maps.x >= 0.0f;
            if (c.rayHit > 0 && hitData) {
                // What the surface's function reads of the material (textures: the ones in the hit arrays).
                const float layers[] = {d.layers.x, d.layers.y, d.maps.x, d.layers.z};
                std::uint32_t textures = 0;
                for (std::uint32_t t = 0; t < 4; ++t)
                    if (layers[t] >= 0.0f) textures |= 1u << t;
                d.maps.y = float(c.rayHit);
                d.maps.z = float(textures);
                d.base = m.baseColor;
                d.tint = c.instance->desc.color;
                d.custom = c.instance->desc.custom;
                for (std::size_t p = 0; p < 4; ++p) d.params[p] = m.params[p];
                m_surfaceHits = true;
                ++stats.surfaceHits;
            }
            instance.id = std::uint32_t(m_data.size());
            m_data.push_back(d);
        }
        m_instances.push_back(instance);
    }
    endBottomLevels();
    if (m_surfaceHits && !ensureSurfacePipelines()) {
        m_surfaceHits = false;
        stats.surfaceHits = 0;
    }
    if (m_instances.empty()) return false;
    const auto needed = std::uint32_t(m_instances.size());
    if (!m_top || m_top.desc().instanceCapacity < needed) {
        m_top = create({.level = gpu::AccelerationStructureLevel::Top,
                        .instanceCapacity = grown(m_top ? m_top.desc().instanceCapacity : 0, needed, 64),
                        .allowRefit = true,
                        .name = "render ray scene"});
        if (!m_top) return false;
        m_topBottoms.clear();
    }
    // The same bottom levels in the same order (instances that only moved): a refit, and a build now and then, as
    // a refitted top level grows worse the farther its instances move.
    const bool refit = !replaced && m_topRefits < kTopRefitsPerBuild &&
                       std::ranges::equal(m_instances, m_topBottoms, {}, &gpu::RayInstance::bottomLevel);
    commands.beginTiming("tlas");
    gpu::AccelerationStructurePass pass = commands.beginAccelerationStructurePass();
    if (!pass) {
        commands.endTiming();
        return false;
    }
    if (refit) {
        pass.refit(m_top, m_instances);
        ++m_topRefits;
    } else {
        pass.build(m_top, m_instances);
        m_topBottoms.clear();
        for (const gpu::RayInstance& i : m_instances) m_topBottoms.push_back(i.bottomLevel);
        m_topRefits = 0;
        std::vector<const gpu::AccelerationStructure*> distinct = m_topBottoms;
        std::ranges::sort(distinct);
        const auto [last, end] = std::ranges::unique(distinct);
        distinct.erase(last, end);
        m_structureBytes = m_top.bytes();
        for (const gpu::AccelerationStructure* b : distinct) m_structureBytes += b->bytes();
    }
    pass.end();
    commands.endTiming();
    stats.instances = needed;
    stats.topRefit = refit;

    if (!m_data.empty()) {
        const auto bytes = std::uint32_t(m_data.size() * sizeof(shader::RayInstanceData));
        if (!ensureBuffer(m_instanceTable, m_instanceBytes, bytes, "render ray instances")) return false;
        if (!m_transfer || m_transferBytes < bytes) {
            const std::uint32_t size = grown(m_transferBytes, bytes, 1024);
            Result<gpu::TransferBuffer> t = m_device->createTransferBuffer({.size = size, .name = "render ray"});
            if (!t) {
                log::error("render", "ray tracing transfer buffer: {}", t.error());
                return false;
            }
            m_transfer = std::move(*t);
            m_transferBytes = size;
        }
        std::span<std::byte> mapped = m_transfer.map(true);
        if (mapped.size() < bytes) return false;
        std::memcpy(mapped.data(), m_data.data(), bytes);
        m_transfer.unmap();
        gpu::CopyPass copy = commands.beginCopyPass();
        copy.upload(m_transfer, 0, m_instanceTable, 0, bytes, true);
    }
    stats.memoryBytes = memoryBytes();
    return true;
}

std::uint64_t RayTracing::memoryBytes() const {
    return m_structureBytes + m_vertexBytes + m_indexBytes + m_instanceBytes + textureBytes(m_hitColor.texture) +
           textureBytes(m_hitLinear.texture) + textureBytes(m_probeIrradiance[0]) * 2 +
           textureBytes(m_probeDistance[0]) * 2 + textureBytes(m_probeData[0]) * 2 + textureBytes(m_probeRays);
}

void RayTracing::bindHits(gpu::RenderPass& pass, bool probes, gpu::TextureRef directions) {
    const gpu::Sampler& point = *m_samplers.point;
    const gpu::Sampler& linear = *m_samplers.linear;
    const gpu::Sampler& material = *m_samplers.material;
    const gpu::TextureRef white(*m_samplers.white), array(*m_samplers.array);
    const bool grid = probes && m_probesValid;
    const gpu::TextureSamplerBinding samplers[] = {
        {depth(), point},
        {directions ? directions : (m_gbufferNormal ? gpu::TextureRef(m_gbufferNormal) : white), point},
        {m_hitColor.texture ? gpu::TextureRef(m_hitColor.texture) : array, material},
        {m_hitLinear.texture ? gpu::TextureRef(m_hitLinear.texture) : array, material},
        {grid ? gpu::TextureRef(probeIrradiance()) : white, linear},
        {grid ? gpu::TextureRef(probeDistance()) : white, linear},
        {*m_samplers.areaTable, point}};
    pass.bindSamplers(kFragment, 0, samplers);
    const std::array<gpu::BufferRef, 4> buffers{m_instanceTable, m_vertices,
                                                m_skinned ? m_skinned : gpu::BufferRef(m_vertices), m_indices};
    pass.bindStorageBuffers(kFragment, 0, buffers);
    pass.bindAccelerationStructure(kFragment, 0, m_top);
}

void RayTracing::filter(gpu::CommandBuffer& commands, TemporalFilter& f, const gpu::Texture& raw,
                        const gpu::Texture& output, const FilterInputs& inputs, const FilterParams& params,
                        RayFiltering filtering) {
    FilterInputs in = inputs;
    in.reset = in.reset || m_frameReset;
    f.run(commands, raw, output, in, params, filtering == RayFiltering::Temporal, *m_samplers.point,
          *m_samplers.linear);
}

void RayTracing::bindShadowScene(gpu::RenderPass& pass, const gpu::Texture& sceneDepth) {
    std::array<gpu::TextureSamplerBinding, 2 + QUENCH_RT_ALPHA_TEXTURES> samplers{};
    samplers[0] = {sceneDepth, *m_samplers.point};
    for (std::size_t i = 0; i < QUENCH_RT_ALPHA_TEXTURES; ++i)
        samplers[i + 1] = {i < m_alphaTextures.size() ? gpu::TextureRef(*m_alphaTextures[i])
                                                      : gpu::TextureRef(*m_samplers.white),
                           *m_samplers.material};
    samplers.back() = {m_hitColor.texture ? gpu::TextureRef(m_hitColor.texture) : gpu::TextureRef(*m_samplers.array),
                       *m_samplers.material};
    const std::array<gpu::BufferRef, 3> buffers{m_instanceTable, m_vertices, m_indices};
    pass.bindSamplers(kFragment, 0, samplers);
    pass.bindStorageBuffers(kFragment, 0, buffers);
    pass.bindAccelerationStructure(kFragment, 0, m_top);
}

gpu::RenderPass RayTracing::beginWaterShadows(gpu::CommandBuffer& commands, const gpu::Texture& depth,
                                              const gpu::Texture& behindDepth, glm::vec4 shadow) {
    if (!m_waterShadowTried) {
        m_waterShadowTried = true;
        const gpu::ColorTargetDesc mask{kMaskFormat};
        const auto* fs = shaders::render_raytrace.find("rt_water_shadow_fs");
        if (!fs) {
            log::warning("render", "Missing water shadow ray shader");
            return {};
        }
        auto pipeline = m_device->createPipeline({.vertexShader = shaders::render_water.find("water_vs"),
                                                  .fragmentShader = fs,
                                                  .depth = {.test = true, .write = true},
                                                  .colorTargets = {&mask, 1},
                                                  .depthFormat = depth.desc().format,
                                                  .name = "render water sun rays"});
        if (!pipeline) {
            log::warning("render", "Water sun rays unavailable: {}", pipeline.error());
            return {};
        }
        m_waterShadowPipeline = std::move(*pipeline);
        ++*m_pipelineCount;
    }
    if (!m_waterShadowPipeline) return {};
    // The colour pass has the same vertices and GreaterOrEqual test. Only the nearest wave
    // survives in the mask. Refraction still uses the depth copied before this pass.
    const gpu::ColorTarget color{.texture = m_raw, .clear = {0, 0, 0, 0}};
    const gpu::DepthTarget dt{.texture = depth, .load = gpu::LoadOp::Load, .store = gpu::StoreOp::Store};
    auto pass = commands.beginRenderPass(color, &dt);
    if (pass) {
        pass.bindPipeline(m_waterShadowPipeline);
        bindShadowScene(pass, behindDepth);
        shader::RayTracingUniforms u{};
        u.shadow = shadow;
        pass.pushUniforms(kFragment, 1, u);
    }
    return pass;
}

void RayTracing::traceShadows(gpu::CommandBuffer& commands, const shader::RayTracingUniforms& uniforms,
                              const shader::LightUniforms& lights, const FilterInputs& inputs, RayFiltering filtering) {
    const bool local = uniforms.local.x > 0.0f && m_local;
    // Nothing to filter in the sun's mask (hard shadows, no occlusion): the rays write it directly.
    const bool soft = uniforms.denoise.x > 0.0f || uniforms.denoise.z > 0.0f;
    const bool rawMask = filtering == RayFiltering::Raw || !soft;
    // The local channels hold hard shadows only (the lamps' images'): nothing to filter there either.
    const bool rawLocal = filtering == RayFiltering::Raw || uniforms.local.y > 0.0f;
    commands.beginTiming("rays");
    std::array<gpu::ColorTarget, 2> targets{
        gpu::ColorTarget{.texture = rawMask ? m_mask : m_raw, .load = gpu::LoadOp::DontCare, .cycle = true},
        gpu::ColorTarget{.texture = rawLocal ? m_local : m_localRaw, .load = gpu::LoadOp::DontCare, .cycle = true}};
    if (gpu::RenderPass pass = commands.beginRenderPass(std::span(targets.data(), local ? 2 : 1))) {
        pass.bindPipeline(local ? m_traceLocalPipeline : m_tracePipeline);
        bindShadowScene(pass, depth());
        pass.pushUniforms(kFragment, 1, uniforms);
        if (local) pass.pushUniforms(kFragment, 2, lights);
        pass.draw(3);
        pass.end();
    }
    commands.endTiming();
    if (filtering == RayFiltering::Raw) return;
    commands.beginTiming("denoise");
    if (!soft) {
        m_maskFilter.invalidate();
    } else if (filtering == RayFiltering::Temporal) {
        // Sun penumbrae and occlusion: a short history (moving casters), clamped; two a-trous passes.
        filter(commands, m_maskFilter, m_raw, m_mask, inputs,
               {.maxHistory = 16.0f, .clampGamma = 1.5f, .steps = 2, .planeTolerance = uniforms.denoise.y}, filtering);
    } else {
        const gpu::ColorTarget color{.texture = m_mask, .load = gpu::LoadOp::DontCare, .cycle = true};
        if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
            const gpu::TextureSamplerBinding samplers[] = {{m_raw, *m_samplers.point}, {depth(), *m_samplers.point}};
            pass.bindPipeline(m_denoisePipeline);
            pass.bindSamplers(kFragment, 0, samplers);
            pass.pushUniforms(kFragment, 1, uniforms);
            pass.draw(3);
            pass.end();
        }
    }
    if (local && rawLocal)
        m_localFilter.invalidate();
    else if (local)
        filter(commands, m_localFilter, m_localRaw, m_local, inputs,
               {.maxHistory = 16.0f, .clampGamma = 1.5f, .steps = 2, .planeTolerance = uniforms.denoise.y}, filtering);
    commands.endTiming();
}

ProbeGridState RayTracing::placeProbes(const glm::vec3& center, float spacing, int cascades, std::uint32_t flags,
                                       bool local) {
    ProbeGridState g;
    g.spacing = std::max(spacing, 0.1f);
    g.counts = kProbeCounts;
    g.cascades = std::clamp(cascades, 1, QUENCH_MAX_PROBE_CASCADES);
    g.flags = flags;
    g.local = local;
    float s = g.spacing;
    for (int c = 0; c < g.cascades; ++c, s *= 2.0f) {
        // An even grid has its centre between two probes. Snap to the closest
        // such point, keeping the continuous footprint within the last row's
        // trilinear support even at a half-cell crossing (see Probes.hlsli).
        const glm::ivec3 cell(glm::floor(center / s + .5f));
        g.first[std::size_t(c)] = cell - kProbeCounts / 2;
    }
    if (std::abs(g.spacing - m_grid.spacing) > 1e-4f || g.cascades != m_grid.cascades || g.flags != m_grid.flags ||
        g.local != m_grid.local)
        m_probesValid = false;
    m_grid = g;
    return g;
}

std::uint32_t RayTracing::updateProbes(gpu::CommandBuffer& commands, shader::RayHitUniforms uniforms,
                                       const shader::LightUniforms& lights, bool reset, int turns) {
    if (!m_lighting || !m_probeRays) return 0;
    const bool restart = reset || m_frameReset || !m_probesValid;
    const auto cascades = std::size_t(m_grid.cascades);
    const bool data = m_grid.flags != 0 && m_probeData[0];
    // A restart traces every probe, and so does a cascade that moved by more than a cell along an axis (a jump: most
    // of its probes are new; one that scrolls a cell at a time has a slice of new probes, left out until their turn).
    bool jumped = false;
    for (std::size_t c = 0; c < cascades; ++c) {
        const glm::ivec3 moved = glm::abs(m_grid.first[c] - m_previousFirst[c]);
        jumped = jumped || std::max({moved.x, moved.y, moved.z}) > 1;
    }
    const int n = restart || jumped ? 1 : turns >= 8 ? 8 : turns >= 4 ? 4 : turns >= 2 ? 2 : 1;
    const int turn = int(m_probeTurn++ % std::uint32_t(n));
    const std::uint32_t probes = std::uint32_t(kProbeCounts.x * kProbeCounts.y * kProbeCounts.z);
    const std::uint32_t band = probes / std::uint32_t(n);
    uniforms.probes =
        glm::vec4(float(kProbeRays), m_grid.spacing * 2.0f, m_grid.local ? 0.90f : 0.97f, restart ? 1.0f : 0.0f);
    for (std::size_t c = 0; c < cascades; ++c)
        uniforms.previousGrid[c] = glm::vec4(glm::vec3(m_previousFirst[c]), 0.0f);
    // Probes can be without a value in frames in turns (or after them) and where classification leaves them out.
    const bool gaps = n > 1 || m_probeTurns > 1 || (m_grid.flags & 2u) != 0;
    uniforms.probeTurns = glm::vec4(float(n), float(turn), gaps ? 1.0f : 0.0f, 0.0f);
    m_probeTurns = n;
    // The rays see the grid's last state (no probes in the first frame).
    uniforms.params.w = restart ? 0.0f : 1.0f;
    commands.beginTiming("probes");
    {
        const gpu::ColorTarget color{.texture = m_probeRays, .load = gpu::LoadOp::DontCare, .cycle = true};
        if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
            pass.bindPipeline(variant(m_probeTracePipelines));
            bindHits(pass, !restart);
            pass.pushUniforms(kFragment, 1, uniforms);
            pass.pushUniforms(kFragment, 2, lights);
            if (n == 1) {
                pass.draw(3);
            } else {
                // This turn's probes are one band of each cascade's rows (raylight.hlsl, rtProbeRow).
                for (std::size_t c = 0; c < cascades; ++c) {
                    pass.setScissor({0, std::int32_t(probes * c + band * std::uint32_t(turn)), std::int32_t(kProbeRays),
                                     std::int32_t(band)});
                    pass.draw(3);
                }
            }
            pass.end();
        }
    }
    const auto write = std::size_t(m_probeIndex ^ 1), read = std::size_t(m_probeIndex);
    const gpu::Texture& previousLight = m_probeIrradiance[read];
    const gpu::TextureRef newData = data ? gpu::TextureRef(m_probeData[write]) : gpu::TextureRef(*m_samplers.white);
    const auto update = [&](const gpu::GraphicsPipeline& pipeline, const gpu::Texture& target,
                            std::initializer_list<gpu::TextureRef> textures) {
        const gpu::ColorTarget color{.texture = target, .load = gpu::LoadOp::DontCare, .cycle = true};
        gpu::RenderPass pass = commands.beginRenderPass(color);
        if (!pass) return;
        std::array<gpu::TextureSamplerBinding, 4> samplers{};
        std::size_t count = 0;
        for (const gpu::TextureRef& t : textures) samplers[count++] = {t, *m_samplers.point};
        pass.bindPipeline(pipeline);
        pass.bindSamplers(kFragment, 0, std::span(samplers.data(), count));
        pass.pushUniforms(kFragment, 1, uniforms);
        pass.draw(3);
        pass.end();
    };
    // The probes' data first: the irradiance and distance updates read which probes are left out, and the
    // irradiance atlas keeps a copy for the shading and the next frame's rays.
    if (data) update(m_probeDataPipeline, m_probeData[write], {m_probeRays, m_probeData[read]});
    update(m_probeIrradiancePipeline, m_probeIrradiance[write], {m_probeRays, previousLight, newData});
    update(m_probeDistancePipeline, m_probeDistance[write],
           {m_probeRays, m_probeDistance[read], previousLight, newData});
    commands.endTiming();
    m_probeIndex = int(write);
    m_probesValid = true;
    m_previousFirst = m_grid.first;
    return band * std::uint32_t(cascades);
}

void RayTracing::traceReflections(gpu::CommandBuffer& commands, const shader::RayHitUniforms& uniforms,
                                  const shader::LightUniforms& lights, const FilterInputs& inputs,
                                  RayFiltering filtering) {
    if (!m_lighting || !m_reflections) return;
    commands.beginTiming("reflections");
    const gpu::ColorTarget color{.texture = filtering == RayFiltering::Raw ? m_reflections : m_reflectionsRaw,
                                 .load = gpu::LoadOp::DontCare,
                                 .cycle = true};
    if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
        pass.bindPipeline(variant(m_reflectPipelines));
        bindHits(pass, uniforms.params.w > 0.5f);
        pass.pushUniforms(kFragment, 1, uniforms);
        pass.pushUniforms(kFragment, 2, lights);
        pass.draw(3);
        pass.end();
    }
    // Smooth surfaces keep a short history and a narrow filter (their reflections are sharp), rough ones long ones.
    if (filtering != RayFiltering::Raw)
        filter(commands, m_reflectionFilter, m_reflectionsRaw, m_reflections, inputs,
               {.maxHistory = 24.0f, .clampGamma = 1.25f, .alphaScale = true, .steps = 2, .planeTolerance = 0.02f},
               filtering);
    commands.endTiming();
}

gpu::TextureRef RayTracing::traceWaterMirror(gpu::CommandBuffer& commands, shader::RayHitUniforms uniforms,
                                             const shader::LightUniforms& lights) {
    const gpu::ColorTarget color{.texture = m_waterMirror, .load = gpu::LoadOp::DontCare, .cycle = true};
    auto pass = commands.beginRenderPass(color);
    if (!pass) return {};
    pass.bindPipeline(variant(m_waterPipelines));
    bindHits(pass, uniforms.params.w > 0.5f, m_waterDirections);
    uniforms.water = glm::vec4(0.f, 0.f, 64.f, 1.f);
    pass.pushUniforms(kFragment, 1, uniforms);
    pass.pushUniforms(kFragment, 2, lights);
    pass.draw(3);
    pass.end();
    return m_waterMirror;
}

void RayTracing::traceWater(gpu::CommandBuffer& commands, const shader::RayHitUniforms& uniforms,
                            const shader::LightUniforms& lights) {
    if (!m_lighting || !m_waterFloor) return;
    commands.beginTiming("water_rays");
    const gpu::ColorTarget color{.texture = m_waterFloor, .load = gpu::LoadOp::DontCare, .cycle = true};
    if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
        pass.bindPipeline(variant(m_waterPipelines));
        bindHits(pass, uniforms.params.w > 0.5f);
        pass.pushUniforms(kFragment, 1, uniforms);
        pass.pushUniforms(kFragment, 2, lights);
        pass.draw(3);
        pass.end();
    }
    if (m_waterFloor.desc().mipLevels > 1) commands.generateMipmaps(m_waterFloor);
    commands.endTiming();
}

void RayTracing::traceIndirect(gpu::CommandBuffer& commands, const shader::RayHitUniforms& uniforms,
                               const shader::LightUniforms& lights, const FilterInputs& inputs,
                               RayFiltering filtering) {
    if (!m_lighting || !m_indirect) return;
    commands.beginTiming("indirect");
    const gpu::ColorTarget color{.texture = filtering == RayFiltering::Raw ? m_indirect : m_indirectRaw,
                                 .load = gpu::LoadOp::DontCare,
                                 .cycle = true};
    if (gpu::RenderPass pass = commands.beginRenderPass(color)) {
        pass.bindPipeline(variant(m_indirectPipelines));
        bindHits(pass, uniforms.params.w > 0.5f);
        pass.pushUniforms(kFragment, 1, uniforms);
        pass.pushUniforms(kFragment, 2, lights);
        pass.draw(3);
        pass.end();
    }
    // One ray per pixel is the noisiest signal: a long history, a loose clamp, no tighter than each pixel's own spread
    // (the filter's deviation, init), and the widest filter.
    if (filtering != RayFiltering::Raw)
        filter(commands, m_indirectFilter, m_indirectRaw, m_indirect, inputs,
               {.maxHistory = 32.0f, .clampGamma = 2.5f, .steps = 3, .planeTolerance = 0.03f}, filtering);
    commands.endTiming();
}

bool RayTracing::writeDenoiseInputs(gpu::CommandBuffer& commands, bool prepass) {
    if (!m_diffuseAlbedo || !m_gbufferNormal) return false;
    if (!prepass) {
        const gpu::ColorTarget sky[] = {{.texture = m_diffuseAlbedo, .clear = {1.0f, 1.0f, 1.0f, 1.0f}, .cycle = true},
                                        {.texture = m_specularAlbedo, .clear = {0.0f, 0.0f, 0.0f, 1.0f}, .cycle = true},
                                        {.texture = m_roughness, .clear = {1.0f, 0.0f, 0.0f, 0.0f}, .cycle = true},
                                        {.texture = m_gbufferNormal, .clear = {0.0f, 1.0f, 0.0f, 1.0f}, .cycle = true}};
        gpu::RenderPass pass = commands.beginRenderPass(sky);
        if (!pass) return false;
        pass.end();
        return true;
    }
    const gpu::ColorTarget targets[] = {{.texture = m_diffuseAlbedo, .load = gpu::LoadOp::DontCare, .cycle = true},
                                        {.texture = m_specularAlbedo, .load = gpu::LoadOp::DontCare, .cycle = true},
                                        {.texture = m_roughness, .load = gpu::LoadOp::DontCare, .cycle = true}};
    gpu::RenderPass pass = commands.beginRenderPass(targets);
    if (!pass) return false;
    const gpu::TextureSamplerBinding samplers[] = {
        {depth(), *m_samplers.point}, {m_gbufferNormal, *m_samplers.point}, {m_gbufferAlbedo, *m_samplers.point}};
    pass.bindPipeline(m_denoiseInputsPipeline);
    pass.bindSamplers(kFragment, 0, samplers);
    pass.draw(3);
    pass.end();
    return true;
}

} // namespace quench::render::detail
