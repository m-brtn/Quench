#pragma once

// The renderer's ray tracing (gpu::Caps::rayTracing): the acceleration structures of the scene, the tables the
// shaders read for every instance (triangles, materials, the hit texture arrays), the prepass targets, and the passes
// that trace into what the surfaces read: the sun's visibility and ambient occlusion, local light shadows,
// reflections, indirect light and the probe grid, each with its filter. docs/render.md, "Ray-traced shadows" and
// "Ray-traced lighting".

#include "SceneImpl.h"
#include "TemporalFilter.h"
#include "shaders/RayTracingUniforms.h"

#include <quench/SceneUniforms.h>
#include <quench/gpu/CommandBuffer.h>
#include <quench/gpu/Device.h>
#include <quench/gpu/ShaderBlob.h>

#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace quench::render::detail {

// The size of a table that has to hold `bytes` and does not (capacity: its size so far): doubled while it is small,
// then in steps with an eighth to spare over the last one, so that a scene that streams its meshes in does not make
// a new table every frame. 0: over the limit.
constexpr std::uint32_t rayTableSize(std::uint32_t capacity, std::uint32_t bytes, std::uint32_t step,
                                     std::uint32_t limit) {
    if (bytes > limit) return 0;
    std::uint64_t size = capacity > 256u ? capacity : 256u;
    if (bytes <= step) {
        while (size < bytes) size *= 2;
    } else {
        const std::uint64_t spare = std::uint64_t(capacity) + capacity / 8u;
        size = spare > bytes ? spare : bytes;
        size = (size + step - 1) / step * step;
    }
    return size < limit ? std::uint32_t(size) : limit;
}

// An instance in the top level this frame.
struct RayCaster {
    std::uint32_t slot = 0; // instance slot
    InstanceEntry* instance = nullptr;
    MeshEntry* mesh = nullptr;
    const MaterialEntry* material = nullptr;
    gpu::BufferBinding skinned{}; // this frame's posed vertices (Vertex); empty: the mesh's own
    bool caster = true;           // casts shadows (else only seen by reflection, indirect and path rays)
    bool translucent = false;     // ShadowMode::Translucent: tints the rays it crosses
    bool doubleSided = false;
    std::uint32_t rayHit = 0; // the surface function that shades its hits (SurfaceDesc::rayHit; 0: the standard one)
    // Its surface has a vertex function (SurfaceDesc::shadowVertexShader): it is drawn away from where its mesh, and
    // so its bottom level, is. Rays pass the back of such an instance when it is single-sided.
    bool moved = false;
    float size = 0.0f;    // from the eye (radius over distance, less outside the view): whose textures hits keep first
    bool hitOnly = false; // its look is known to rayHit alone: the prepass has the material's values
};

// The rays of a frame by what they meet.
struct RayKinds {
    bool exact = true;  // shadows, occlusion, reflections, per-pixel indirect light, paths: the surfaces as they are
    bool light = false; // the probe grid and the screen's probes: QUENCH_RT_MASK_LIGHT
};

struct RayTracingStats {
    std::uint32_t instances = 0;
    std::uint32_t builds = 0; // bottom levels
    std::uint32_t refits = 0;
    std::uint32_t compactions = 0;
    std::uint64_t compactedBytes = 0; // saved by this frame's compactions
    bool topRefit = false;
    std::uint32_t hitTextures = 0;
    std::uint32_t hitColorWanted = 0;
    std::uint32_t hitDataWanted = 0;
    std::uint32_t surfaceHits = 0; // instances whose hits run their surface's function
    std::uint32_t solidLeaves = 0; // cut-out instances that the rays of the diffuse light meet as solid triangles
};

// The targets of a frame besides the depth and the sun's mask.
struct RayTargets {
    bool gbuffer = false; // normal and roughness, albedo and metallic (reflections, indirect light, MetalFX)
    bool local = false;   // local light shadows
    bool reflections = false;
    bool panes = false; // the nearest pane of glass of each pixel and its mirror image (tracePanes)
    bool indirect = false;
    bool gather = false;        // the screen's probes (gatherLight)
    bool water = false;         // the floor of a water with an end, seen through it (traceWater)
    bool waterMirror = false;   // displaced wave directions and reflected radiance
    int probeCascades = 0;      // the probe grid's atlases for this many cascades (0: no grid)
    bool probeData = false;     // with each probe's data (relocation, classification)
    bool temporal = false;      // the histories of RayDenoiser::Temporal
    bool denoiseInputs = false; // the albedos and roughness of the denoising upscaler (with gbuffer)
    bool path = false;          // with denoiseInputs: the path tracer writes them, with a normal of its own
    bool pathMarks = false;     // path tracing can reuse the idle sun mask for premultiplied surface marks
    friend bool operator==(const RayTargets&, const RayTargets&) = default;
};

// The samplers and placeholder the renderer owns, bound by the passes.
struct RaySamplers {
    const gpu::Sampler* point = nullptr;
    const gpu::Sampler* linear = nullptr;
    const gpu::Sampler* material = nullptr;
    const gpu::Texture* white = nullptr;
    const gpu::Texture* array = nullptr;     // a texture array, bound in place of the hit textures before there are any
    const gpu::Texture* areaTable = nullptr; // the area lights' table (quench/AreaLights.hlsli)
    const gpu::Texture* cube = nullptr;      // a cube texture, bound in place of the sky's
};

// What the rays meet besides the triangles of the scene (RaySea.hlsli): the sky's cube, the water's waves, its bed and
// its shelter. Those without a texture take a placeholder; RayHitUniforms and FrameUniforms say what there is.
struct RaySurroundings {
    gpu::TextureSamplerBinding sky, waves, bed, displacement, shelter;
};

// How the traced signals are filtered before the surfaces read them.
enum class RayFiltering : std::uint8_t {
    Raw,      // as traced (the denoising upscaler filters them with the frame)
    Spatial,  // RayDenoiser::Spatial
    Temporal, // RayDenoiser::Temporal
};

// What the screen's probes take from the last frame.
struct GatherInputs {
    gpu::TextureRef image;    // its HDR image, after everything was drawn; empty: every hit is lit on its own
    gpu::TextureRef velocity; // where each pixel's surface was in it (screen offset, uv units)
    bool reset = false;       // a camera cut: no history
};

// The probe grid's layout this frame (FrameUniforms probeGrid, probeCounts, probeAtlas).
struct ProbeGridState {
    std::array<glm::ivec3, QUENCH_MAX_PROBE_CASCADES> first{}; // per cascade
    glm::ivec3 counts{16, 8, 16};                              // per cascade
    float spacing = 2.0f;                                      // of cascade 0; each next one twice the one before
    int cascades = 1;
    bool local = false;
    std::uint32_t flags = 0; // FrameUniforms::probeAtlas.w: 1 relocation, 2 classification
    friend bool operator==(const ProbeGridState&, const ProbeGridState&) = default;
};

class RayTracing {
public:
    static constexpr int kProbeRays = 64;
    static constexpr int kIrradianceTile = 8; // texels per probe side with the border
    static constexpr int kDistanceTile = 16;
    static constexpr glm::ivec3 kProbeCounts{16, 8, 16};

    // The pipelines; false when the device or the build cannot trace (logged once). `pipelines` counts the ones made.
    bool init(gpu::Device& device, std::uint32_t& pipelines, const RaySamplers& samplers);
    bool available() const { return m_available; }
    // The reflection, indirect light, probe and path tracer passes (they need the rayquery shaders of raylight.hlsl).
    bool lighting() const { return m_lighting; }
    // An instance in this frame's top level has a normal map (valid after build()): the hit passes use the variants
    // that read them.
    bool normalMaps() const { return m_normalMaps; }
    // The tracing entries of the game's quench_add_ray_hits() set (SurfaceDesc::rayHitShaders; null: none). Their
    // pipelines are made in the first frame with an instance whose surface shades its hits (RayCaster::rayHit).
    void setSurfaceHits(const ShaderTable* table);
    // Such an instance is in this frame's tables and the set's pipelines exist (valid after build()): the hit passes
    // use them.
    bool surfaceHits() const { return m_surfaceHits; }

    // The prepass and the traced targets at the render size; false on failure (logged).
    bool ensureTargets(std::uint32_t width, std::uint32_t height, gpu::TextureFormat depthFormat,
                       const RayTargets& targets);
    void releaseTargets();
    // A new frame: the depth written last frame becomes the previous depth of the temporal filters.
    void beginFrame() {
        m_depthIndex ^= 1;
        m_frameReset = m_recreated;
        m_recreated = false;
    }
    // A frame that traces nothing for now: what the last one left is no history for the next that does.
    void rest() { m_recreated = true; }
    // Frees what build() made, apart from the bottom levels, which are the scene's (SceneImpl::releaseRayStructures).
    // The next build() makes it again.
    void releaseData();
    const gpu::Texture& depth() const { return m_depth[std::size_t(m_depthIndex)]; }
    const gpu::Texture& previousDepth() const { return m_depth[std::size_t(m_depthIndex ^ 1)]; }
    const gpu::Texture& gbufferNormal() const { return m_gbufferNormal; }
    const gpu::Texture& gbufferAlbedo() const { return m_gbufferAlbedo; }
    static gpu::TextureFormat gbufferNormalFormat() { return gpu::TextureFormat::Rgba16Float; }
    static gpu::TextureFormat gbufferAlbedoFormat() { return gpu::TextureFormat::Rgba8Unorm; }
    // rgb: the sun's visibility (translucent casters tint it), a: ambient occlusion. Valid after traceShadows().
    const gpu::Texture& mask() const { return m_mask; }
    const gpu::Texture& localShadows() const { return m_local; }
    const gpu::Texture& reflections() const { return m_reflections; }
    const gpu::Texture& indirect() const { return m_indirect; }
    // What each pixel's surface takes from the screen's probes (quenchGathered in quench/Gather.hlsli). Valid after
    // gatherLight().
    const gpu::Texture& gathered() const { return m_gathered[std::size_t(m_gatheredIndex)]; }
    // Reflection direction and eye distance on the displaced grid (zero distance skips the pixel).
    const gpu::Texture& waterDirections() const { return m_waterDirections; }
    gpu::TextureRef traceWaterMirror(gpu::CommandBuffer& commands, shader::RayHitUniforms uniforms,
                                     const shader::LightUniforms& lights);
    // rgb: what lies under the water as the eye sees it through the water's level, a: the way through the water (m;
    // 0: no water under the pixel). Valid after traceWater().
    const gpu::Texture& waterFloor() const { return m_waterFloor; }
    // The panes of glass in front of the scene: what their prepass draws into, and their mirror image (rgb; a: the
    // pane's view depth, 0: none).
    const gpu::Texture& paneDepth() const { return m_paneDepth; }
    const gpu::Texture& paneNormal() const { return m_paneNormal; }
    const gpu::Texture& paneAlbedo() const { return m_paneAlbedo; }
    const gpu::Texture& paneMirror() const { return m_paneMirror; }
    // The probe atlases of this frame (valid after updateProbes()).
    const gpu::Texture& probeIrradiance() const { return m_probeIrradiance[std::size_t(m_probeIndex)]; }
    const gpu::Texture& probeDistance() const { return m_probeDistance[std::size_t(m_probeIndex)]; }
    // Upscaling::TemporalDenoised's inputs besides the G-buffer normal, valid after writeDenoiseInputs().
    const gpu::Texture& diffuseAlbedo() const { return m_diffuseAlbedo; }
    const gpu::Texture& specularAlbedo() const { return m_specularAlbedo; }
    const gpu::Texture& roughness() const { return m_roughness; }
    static constexpr gpu::TextureFormat kAlbedoFormat = gpu::TextureFormat::Rgba8Unorm;
    static constexpr gpu::TextureFormat kRoughnessFormat = gpu::TextureFormat::R16Float;

    // The bottom levels, the top level and the tables; false when there is nothing to trace against. hitData: the
    // triangles and textures of every instance for the hit passes (else of cut-out and translucent casters only).
    // shadowQueries: the sun, occlusion or local lights use the direct shadow samplers.
    // rays: which rays the frame has; an instance that they meet in different shapes is in the top level twice.
    // skinned: this frame's skinned vertex buffer (read by hit shading).
    // hitTextures: the most layers of each hit texture array (RenderSettings::rayHitTextures).
    bool build(gpu::CommandBuffer& commands, const SceneImpl& scene, std::span<const RayCaster> casters, bool hitData,
               bool shadowQueries, RayKinds rays, const gpu::BufferRef& skinned, std::uint32_t hitTextures,
               RayTracingStats& stats);

    // The passes below run after the prepass, with the frame uniforms pushed; lights: the frame's, with the channels
    // of the local lights with ray-traced shadows (LocalLight::cone.y).
    // The prepass depth traced into the mask and, with uniforms.local.x > 0, the local light shadows; then filtered.
    void traceShadows(gpu::CommandBuffer& commands, const shader::RayTracingUniforms& uniforms,
                      const shader::LightUniforms& lights, const FilterInputs& inputs, RayFiltering filtering);
    // After filtering the opaque receivers, reuse the unfiltered mask for the water.
    gpu::RenderPass beginWaterShadows(gpu::CommandBuffer& commands, const gpu::Texture& depth,
                                      const gpu::Texture& behindDepth, glm::vec4 shadow);
    const gpu::Texture& waterSunMask() const { return m_raw; }
    // The probe grid's rays, then its probes' data (with relocation or classification), irradiance and distance
    // maps (a grid that moved keeps the probes it still holds). reset: drop the history of every probe; turns: trace
    // the probes in that many turns, one per frame (RenderSettings::probeUpdatePeriod). Returns the probes traced.
    std::uint32_t updateProbes(gpu::CommandBuffer& commands, shader::RayHitUniforms uniforms,
                               const shader::LightUniforms& lights, bool reset, int turns);
    void traceReflections(gpu::CommandBuffer& commands, shader::RayHitUniforms uniforms,
                          const shader::LightUniforms& lights, const FilterInputs& inputs, RayFiltering filtering);
    // After the panes' prepass: a mirror ray for each pixel of the nearest pane.
    // area: the pixels they can cover (0 wide: all of them).
    void tracePanes(gpu::CommandBuffer& commands, shader::RayHitUniforms uniforms, const shader::LightUniforms& lights,
                    const gpu::Rect& area = {});
    void traceIndirect(gpu::CommandBuffer& commands, const shader::RayHitUniforms& uniforms,
                       const shader::LightUniforms& lights, const FilterInputs& inputs, RayFiltering filtering);
    // The screen's probes: a place for each on the surfaces of the prepass, their rays, and their light smoothed over
    // the surfaces and the frames. Returns the rays traced at most (0: nothing ran).
    std::uint32_t gatherLight(gpu::CommandBuffer& commands, shader::RayHitUniforms uniforms,
                              const shader::LightUniforms& lights, const GatherInputs& inputs);
    // The floor of a water with an end (uniforms.water, waterBounds): a ray per pixel bent at the water's level, not
    // filtered (it has no noise but that of translucent instances). After the opaque surfaces of the frame.
    void traceWater(gpu::CommandBuffer& commands, const shader::RayHitUniforms& uniforms,
                    const shader::LightUniforms& lights);
    // The denoising upscaler's albedos and roughness from the G-buffer of this frame's prepass; prepass false (no
    // prepass ran): the sky's values everywhere, the G-buffer normal cleared. False without the targets.
    bool writeDenoiseInputs(gpu::CommandBuffer& commands, bool prepass);
    // Binds what RayHit.hlsli reads (samplers 0..6, the tables and the top level); probes: the grid's atlases
    // (else placeholders); surroundings: also samplers 7..10 (RaySea.hlsli), for the entries that read them.
    // `sceneDepth`: in place of depth().
    void bindHits(gpu::RenderPass& pass, bool probes, gpu::TextureRef directions = {}, bool surroundings = false,
                  gpu::TextureRef sceneDepth = {});
    // Path tracing uses the probe distance slot for the open sea's displacement.
    void bindPathHits(gpu::RenderPass& pass);
    // The sky and the water of this frame's rays, before its passes.
    void setSurroundings(const RaySurroundings& surroundings) { m_surroundings = surroundings; }
    // A pipeline of a hit pass of raylight.hlsl (surfaces: of the game's set) into one target of `format`; counted
    // with the others. masked: it runs only where a mask in the pass's depth lets it (traceMirrors).
    Result<gpu::GraphicsPipeline> hitPipeline(const char* entry, gpu::TextureFormat format, const char* name,
                                              bool surfaces = false, bool masked = false);
    // The same into several targets and a depth that every pixel writes.
    Result<gpu::GraphicsPipeline> hitPipeline(const char* entry, std::span<const gpu::ColorTargetDesc> colors,
                                              gpu::TextureFormat depthFormat, const char* name, bool surfaces);
    // The formats of the path tracer's live frame: the image, the diffuse and specular albedo, the roughness, the
    // normal. The last four are targets of ours (RayTargets::path).
    static std::array<gpu::ColorTargetDesc, 5> pathFormats(gpu::TextureFormat image);
    const gpu::Texture& pathNormal() const { return m_pathNormal; }

    // The probe grid's cascades around a point for this frame (FrameUniforms probeGrid, probeCounts, probeAtlas);
    // flags as ProbeGridState::flags. Another spacing, count of cascades or flags restarts the grid.
    ProbeGridState placeProbes(const glm::vec3& center, float spacing, int cascades, std::uint32_t flags, bool local);
    bool probesValid() const { return m_probesValid; }
    std::uint64_t memoryBytes() const;

private:
    struct TableMesh {
        MeshId id{};
        const MeshEntry* mesh = nullptr;
        std::uint32_t firstVertex = 0;
        std::uint32_t firstIndex = 0;
    };
    // A material texture in a layer of a hit texture array: the scene, its handle and the texture object it had
    // (Scene::setTexture replaces it).
    struct HitLayer {
        std::uint64_t scene = 0;
        TextureId id{};
        void* native = nullptr;
        bool used = false; // this frame
    };
    // A texture that this frame's hits want, once.
    struct HitWant {
        TextureId id{};
        const gpu::Texture* texture = nullptr;
        float size = 0.0f; // of the largest caster with it (RayCaster::size)
        bool mask = false; // a cut-out's or a translucent caster's: before all others
        int layer = -1;
    };
    struct HitArray {
        gpu::Texture texture;
        std::vector<HitLayer> layers;
        std::vector<HitWant> wanted;
        std::vector<std::uint32_t> places; // by the texture's index: 1 + its place in wanted
        std::uint32_t logged = 0;          // the most textures that a warning named
        bool full = false;                 // the device gave no larger array
        gpu::TextureFormat format = gpu::TextureFormat::Invalid;
        const char* name = "";
    };

    bool ensureBuffer(gpu::Buffer& buffer, std::uint32_t& capacity, std::uint32_t bytes, const char* name);
    bool ensurePlaceholders();
    bool updateTables(gpu::CommandBuffer& commands, std::uint64_t scene, std::span<const RayCaster> casters, bool all);
    // The solid leaves of this frame's cut-out meshes that have none yet, as many as a frame has time for.
    void makeSolid(gpu::CommandBuffer& commands, const SceneImpl& scene, std::span<const RayCaster> casters);
    static void wantHitTexture(HitArray& array, const SceneImpl& scene, TextureId id, float size, bool mask);
    static float hitLayerOf(const HitArray& array, TextureId id); // -1: none
    // Gives the textures of array.wanted their layers, at most `most`, and copies new ones in.
    void updateHitArray(gpu::CommandBuffer& commands, HitArray& array, std::uint64_t scene, std::uint32_t most);
    // The tracing pipelines of the game's set; false when one fails (logged once: the engine's from then on).
    bool ensureSurfacePipelines();
    void bindShadowScene(gpu::RenderPass& pass, const gpu::Texture& sceneDepth);
    bool createTarget(gpu::Texture& out, gpu::TextureFormat format, std::uint32_t width, std::uint32_t height,
                      const char* name,
                      gpu::TextureUsage usage = gpu::TextureUsage::ColorTarget | gpu::TextureUsage::Sampled,
                      std::uint32_t mipLevels = 1);
    void filter(gpu::CommandBuffer& commands, TemporalFilter& filter, const gpu::Texture& raw,
                const gpu::Texture& output, const FilterInputs& inputs, const FilterParams& params,
                RayFiltering filtering);

    // What mirrors: the scene's surfaces or the panes in front of them (rt_mirror_mask_fs reads the first three).
    struct MirrorInputs {
        const gpu::Texture& depth;
        const gpu::Texture& normal;
        const gpu::Texture& other;
        gpu::Rect area;                       // of the target; 0 wide: all of it
        const gpu::Texture* sparse = nullptr; // the panes' picture of half the size (rt_pane_fill_fs reads it)
    };
    // A mask of the pixels that need a ray (in `mask`, of the target's size), then the rays, into `target`.
    bool traceMirrors(gpu::CommandBuffer& commands, const shader::RayHitUniforms& uniforms,
                      const shader::LightUniforms& lights, const gpu::Texture& target, const gpu::Texture& mask,
                      const MirrorInputs& in);

    // A tracing pass's pipelines by [the game's set][normal maps] (raylight.hlsl's _maps entries read them).
    using HitVariants = std::array<std::array<gpu::GraphicsPipeline, 2>, 2>;
    const gpu::GraphicsPipeline& variant(const HitVariants& v) const {
        return v[m_surfaceHits ? 1 : 0][m_normalMaps ? 1 : 0];
    }
    std::array<HitVariants*, 5> hitPasses() {
        return {&m_reflectPipelines, &m_indirectPipelines, &m_probeTracePipelines, &m_waterPipelines,
                &m_gatherPipelines};
    }

    gpu::Device* m_device = nullptr;
    std::uint32_t* m_pipelineCount = nullptr;
    RaySamplers m_samplers;
    RaySurroundings m_surroundings;
    bool m_available = false;
    bool m_lighting = false;
    bool m_waterShadowTried = false;
    gpu::GraphicsPipeline m_waterShadowPipeline;
    gpu::GraphicsPipeline m_sunMaskPipeline, m_tracePipeline, m_traceLocalPipeline, m_denoisePipeline,
        m_denoiseInputsPipeline;
    gpu::GraphicsPipeline m_probeDataPipeline, m_probeIrradiancePipeline, m_probeDistancePipeline;
    gpu::GraphicsPipeline m_mirrorMaskPipeline, m_paneFillPipeline;
    HitVariants m_reflectPipelines, m_indirectPipelines, m_probeTracePipelines, m_waterPipelines, m_gatherPipelines;
    gpu::GraphicsPipeline m_gatherPlacePipeline, m_gatherProjectPipeline, m_gatherTemporalPipeline,
        m_gatherSpatialPipeline, m_gatherResolvePipeline;
    gpu::ComputePipeline m_solidPipeline;
    bool m_normalMaps = false; // an instance in this frame's tables has a normal map
    const ShaderTable* m_surfaceTable = nullptr;
    bool m_surfacePipelines = false; // made from m_surfaceTable
    bool m_surfaceFailed = false;    // tried and failed (logged)
    bool m_surfaceHits = false;      // this frame's tables have an instance with RayCaster::rayHit
    TemporalFilter m_maskFilter, m_localFilter, m_reflectionFilter, m_indirectFilter;
    std::uint32_t m_width = 0, m_height = 0;
    RayTargets m_targets;
    std::array<gpu::Texture, 2> m_depth;
    int m_depthIndex = 0;
    bool m_recreated = false;  // the targets were made since the last frame
    bool m_frameReset = false; // this frame has no history
    gpu::Texture m_pathNormal, m_gbufferNormal, m_gbufferAlbedo, m_diffuseAlbedo, m_specularAlbedo, m_roughness;
    gpu::Texture m_raw, m_mask, m_localRaw, m_local, m_reflectionsRaw, m_reflections, m_indirectRaw, m_indirect;
    gpu::Texture m_marks; // the pixels that a pass's rays start from
    gpu::Texture m_waterFloor, m_waterDirections, m_waterMirror;
    // The screen's probes: where they stand, their rays, this frame's light and its mean of the last two frames.
    gpu::Texture m_gatherPlace, m_gatherRays, m_gatherLight;
    std::array<gpu::Texture, 2> m_gather;
    int m_gatherIndex = 0;
    std::array<gpu::Texture, 2> m_gathered; // what the pixels take from them, in this frame and in the last one
    int m_gatheredIndex = 0;
    bool m_gatherValid = false;
    // The nearest panes, what they mirror and the same from one ray in four, at half the size (rt_pane_fill_fs).
    gpu::Texture m_paneDepth, m_paneNormal, m_paneAlbedo, m_paneMirror, m_paneSparse, m_paneSparseMarks;

    gpu::AccelerationStructure m_top;
    std::vector<gpu::RayInstance> m_instances;
    std::vector<const gpu::AccelerationStructure*> m_topBottoms; // per instance, of the top level's last build
    std::uint32_t m_topRefits = 0;                               // since that build
    std::uint32_t m_topReleases = 0;                             // SceneImpl::rayReleases at that build
    std::uint64_t m_structureBytes = 0;                          // the acceleration structures in use
    // This frame's new solid leaves: the triangles and where each mesh has its own, for the build that follows.
    struct SolidPlace {
        MeshEntry* mesh = nullptr;
        std::uint32_t offset = 0; // bytes
    };
    std::vector<SolidPlace> m_solidPlaces;
    gpu::Buffer m_solidTriangles;
    // The meshes' vertices and indices, and per instance id what a hit reads.
    std::vector<TableMesh> m_tableMeshes;
    std::uint64_t m_tableScene = 0; // SceneImpl::serial of the scene the tables were copied from
    bool m_tableAll = false;        // the tables hold every mesh of the top level (hit data)
    gpu::Buffer m_vertices, m_indices, m_instanceTable;
    std::uint32_t m_vertexBytes = 0, m_indexBytes = 0, m_instanceBytes = 0;
    gpu::BufferRef m_skinned;
    gpu::TransferBuffer m_transfer;
    std::uint32_t m_transferBytes = 0;
    std::vector<shader::RayInstanceData> m_data;
    std::vector<const gpu::Texture*> m_alphaTextures;
    HitArray m_hitColor, m_hitLinear;
    std::uint32_t m_skinnedBuilds = 0; // staggers the periodic builds of skinned bottom levels made together

    // The probe grid
    std::array<gpu::Texture, 2> m_probeIrradiance, m_probeDistance, m_probeData;
    gpu::Texture m_probeRays;
    int m_probeIndex = 0;
    std::uint32_t m_probeTurn = 0; // counts the updates; this frame's turn is its remainder
    int m_probeTurns = 1;          // of the last update
    bool m_probesValid = false;    // the atlases hold a grid
    ProbeGridState m_grid;
    std::array<glm::ivec3, QUENCH_MAX_PROBE_CASCADES> m_previousFirst{};
};

} // namespace quench::render::detail
