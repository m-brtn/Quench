#pragma once

// The data of a render::Scene, read by the Renderer.

#include "ClusterLod.h"
#include "SlotMap.h"

#include <quench/gpu/Device.h>
#include <quench/particles/Emitter.h>
#include <quench/particles/Simulation.h>
#include <quench/particles/Trail.h>
#include <quench/render/Scene.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace quench::render::detail {

inline constexpr std::size_t kMostBursts = 192; // Scene::burstWater

struct MeshCluster {
    glm::vec3 center, halfExtent;
    std::uint32_t first, count;
};

struct MeshEntry {
    std::vector<MeshCluster> clusters;
    gpu::Buffer clusterBounds;
    std::vector<ClusterNode> lodNodes;
    gpu::Buffer lodTree;
    MeshId shadowProxy{};
    float proxyTexelSize = 0;
    bool compact = false;
    gpu::Buffer vertices; // skinned meshes: in the bind pose, also read by the skinning pass
    gpu::Buffer indices;
    std::uint32_t indexCount = 0;
    glm::vec3 center{0.0f}; // bounding sphere in object space (skinned: of the bind pose)
    float radius = 0.0f;
    float uvPerMetre = 0.0f;    // of its most stretched tenth by area, 0: unknown
    glm::vec3 halfExtent{0.0f}; // of the box around `center` that holds the vertices
    std::uint32_t users = 0;    // instances
    std::uint32_t vertexCount = 0;
    // Skinned meshes
    gpu::Buffer skin; // SkinVertex per vertex
    std::uint32_t jointCount = 0;
    std::vector<glm::vec4> jointBounds; // per joint: the bind-pose sphere of the vertices it moves (w < 0: none)
    // Blend shapes: three float4 per offset (position.xyz normal.x | normal.yz tangent.xy | tangent.z), target-major,
    // read by the skinning pass; per target the length of its largest position offset.
    gpu::Buffer morphs;
    std::uint32_t morphTargetCount = 0;
    std::vector<float> morphReach;
    // Ray tracing (gpu::Caps::rayTracing): the bottom level of a rigid mesh, built when it first casts a ray-traced
    // shadow, then replaced by its compacted copy.
    gpu::AccelerationStructure rayStructure;
    enum class Compaction : std::uint8_t { None, Queried, Done } rayCompaction = Compaction::None;
    // The leaves of a cut-out mesh as solid triangles (rthin.hlsl), for the rays that gather diffuse light: made for
    // the first material the mesh is met with, again when its texture is another one.
    struct SolidLeaves {
        gpu::AccelerationStructure structure;
        Compaction compaction = Compaction::None;
        const void* texture = nullptr;
        float cutoff = 0.0f, alpha = 1.0f;
        std::uint32_t builds = 0;
    } solid;
};

// Posed by the skinning pass: skinned, with blend shapes, or both.
inline bool deformed(const MeshEntry& mesh) { return mesh.jointCount > 0 || mesh.morphTargetCount > 0; }

struct TextureEntry {
    gpu::Texture texture;
};

struct MaterialEntry {
    MaterialDesc desc; // without the name
    std::uint32_t users = 0;
    std::uint32_t light = 0;    // the shape of an area light: 1 + the light's slot (LocalLight::shape.w), else 0
    bool lightTwoSided = false; // the shape emits from both faces (else its back is black)
};

// Conservative maximum stretch including shear, shared by streamed and resident nodes.
inline float clusterStretch(const glm::mat4& model) {
    const auto gram = glm::transpose(glm::mat3(model)) * glm::mat3(model);
    float stretch2 = 0;
    for (int i = 0; i < 3; ++i) stretch2 = std::max(stretch2, glm::dot(glm::abs(gram[i]), glm::vec3(1)));
    return std::sqrt(stretch2);
}

struct PageDemand {
    std::uint32_t slot = 0;
    float priority = 0;
    std::uint64_t changed = 0;
    bool yield = false; // still wanted, but a page needed far more waits for its place in the pool
};

struct PageRoot {
    std::shared_ptr<PageDemand> demand;
    glm::vec3 center{};
    float radius = 0, error = 0, priority = 0;
    bool visible = false, detailed = false;
    InstanceId owner{};
    std::array<InstanceId, 2> children{};
    glm::vec3 localCenter{};
    float localRadius = 0, localError = 0;

    void place(const glm::mat4& model) {
        const float stretch = clusterStretch(model);
        center = glm::vec3(model * glm::vec4(localCenter, 1));
        radius = localRadius * stretch;
        error = localError * stretch;
        priority = 0;
    }
};

struct InstanceEntry {
    std::uint32_t page = 0; // one-based index in pageRoots
    InstanceDesc desc;
    glm::mat4 previous{1.0f}; // the transform at the last render
    bool moved = false;       // desc.transform differs from `previous`
    // Skinned meshes
    std::vector<glm::mat4> palette; // empty: the bind pose
    glm::vec3 center{0.0f};         // object-space bounds of the current pose (the mesh's until a palette is set)
    float radius = 0.0f;
    std::vector<float> morphWeights;    // per target of the mesh; empty: all 0
    bool posed = false;                 // the palette or the morph weights changed since the last render
    std::uint32_t skinnedOffset = 0;    // first vertex in the renderer's skinned vertex buffer of the last render
    std::uint64_t skinnedFrame = ~0ull; // the renderer's frame index of that render; ~0: none
    // Ray tracing of a skinned instance: the bottom level of its pose, refitted every frame it is traced.
    gpu::AccelerationStructure rayStructure;
    std::uint32_t rayRefits = 0; // since its last build
};

struct LightEntry {
    LightDesc desc;
    // An area light's shape, drawn with its radiance: the scene's own (not in its counts).
    InstanceId shape{};
    MaterialId shapeMaterial{};
};

// Where a system's slots hold particles: not yet, the GPU's (the scene's state buffer) or the CPU's (`cpu`).
enum class ParticleHome : std::uint8_t { None, Gpu, Cpu };

struct ParticleEntry {
    particles::Emitter emitter;
    particles::ParticleUniforms uniforms{}; // the desc's parts (particles::uniformsOf)
    std::uint32_t offset = 0;               // its first slot in the scene's pool
    bool visible = true;
    glm::vec3 simulationCenter{};
    float simulationRadius = 0.f;
    bool paused = false;
    ParticleHome home = ParticleHome::None;
    std::unique_ptr<particles::Simulation> cpu;
};

struct WakeEntry {
    WakeDesc desc;
    glm::vec2 position{0.0f}; // world xz
    glm::vec2 forward{1.0f, 0.0f};
    float speed = 0.0f;
    float bowContact = 1.0f;
    glm::vec2 chineLoads{1.0f};
    WakePropellers propellers{};
    WakeTransom transom{};
    bool placed = false; // setWake was called
};

struct TrailEntry {
    particles::Trail trail;
    bool visible = true;
    ParticleSystemId sparkles{};
    float sparklesPerMeter = 0.0f;
    float sparkleCarry = 0.0f; // the fraction of a sparkle left over from the last move
    // The trail's clock against View::time: at the frame that first saw move number `anchoredMove`, View::time was
    // anchorView and the trail's last move time anchorTrail.
    std::uint64_t moves = 0;
    std::uint64_t anchoredMove = ~0ull;
    double anchorView = 0.0;
    double anchorTrail = 0.0;
};

// The scene's particle slots: ranges given to systems, their state on the GPU (made and grown by the renderer).
struct ParticlePool {
    struct Range {
        std::uint32_t offset;
        std::uint32_t size;
    };
    std::vector<Range> free; // by offset, merged
    std::uint32_t end = 0;   // slots up to here are given out or free
    std::uint32_t used = 0;
    // Three float4 per slot each (quench/ParticleField.h): the particles and what the draw reads of them.
    gpu::Buffer state, instances;
    std::uint32_t capacity = 0;
    double lastTime = 0.0; // View::time of the last frame that stepped the particles
    bool stepped = false;

    // A range of `size` slots, or nothing when the scene's slots would be exceeded.
    std::optional<std::uint32_t> allocate(std::uint32_t size);
    void release(std::uint32_t offset, std::uint32_t size);
};

bool isAreaLight(LightType type);

// An area light's unit frame (tangent: rect along the width, tube the axis; normal: rect and disk; bitangent:
// cross(normal, tangent)), its half extents (rect: half width and height; disk: the radius twice; tube: half length
// and radius) and the radius of the sphere around its shape.
struct AreaLightFrame {
    glm::vec3 tangent{1.0f, 0.0f, 0.0f};
    glm::vec3 normal{0.0f, -1.0f, 0.0f};
    glm::vec3 bitangent{0.0f, 0.0f, 1.0f};
    glm::vec2 half{0.5f};
    float radius = 0.0f;
};
AreaLightFrame areaLightFrame(const LightDesc& desc);

struct SceneImpl {
    bool compactVertices = false;
    gpu::Device* device = nullptr;
    // Unique per scene in the process: handles of two scenes can be equal, caches keyed by them need it too.
    std::uint64_t serial = 0;
    // Ray tracing: whether entries may hold bottom levels, the frames any renderer drew since one last wanted rays, and
    // how often the bottom levels were all freed (a top level from before that has to be built again).
    bool rayStructures = false;
    std::uint32_t raylessFrames = 0;
    std::uint32_t rayReleases = 0;
    void releaseRayStructures();
    std::vector<Occluder> occluders;
    SlotMap<MeshId, MeshEntry> meshes;
    SlotMap<TextureId, TextureEntry> textures;
    SlotMap<MaterialId, MaterialEntry> materials;
    SlotMap<InstanceId, InstanceEntry> instances;
    // Dense world bounds keep root selection independent of the number of unrelated scene objects.
    std::vector<PageRoot> pageRoots;
    std::uint64_t pageLayout = 1, pageVersion = 1;
    std::vector<PageDemand*> pageGroups;
    std::vector<std::uint32_t> pageBits;
    float selectedPage(std::uint32_t page) const {
        const auto& root = pageRoots[page - 1];
        if (!root.visible) return 0.f;
        if (pageBits.empty()) return root.priority;
        return (pageBits[(page - 1) / 32] & (1u << ((page - 1) % 32))) ? root.demand->priority : 0.f;
    }
    void indexPages() {
        if (!pageGroups.empty()) return;
        for (auto& root : pageRoots) {
            auto* g = root.demand.get();
            if (g->slot < pageGroups.size() && pageGroups[g->slot] == g) continue;
            g->slot = std::uint32_t(pageGroups.size());
            pageGroups.push_back(g);
        }
    }
    void changePage(PageRoot& root) {
        root.priority = root.demand->priority = 0;
        root.demand->changed = ++pageVersion;
    }
    void invalidatePages() {
        ++pageLayout;
        pageGroups.clear();
        // Keep unaffected placements selected while a replacement layout is in flight.
        if (!pageBits.empty()) {
            const auto count = std::min(pageRoots.size(), pageBits.size() * 32);
            for (std::size_t i = 0; i < count; ++i) {
                auto& root = pageRoots[i];
                if (root.demand) root.priority = selectedPage(std::uint32_t(i + 1));
            }
            pageBits.clear();
        }
    }
    std::array<InstanceId, 2> children(const InstanceEntry& entry) const {
        return entry.page ? pageRoots[entry.page - 1].children : std::array<InstanceId, 2>{};
    }
    void unbindPage(InstanceEntry& entry) {
        if (!entry.page) return;
        changePage(pageRoots[entry.page - 1]);
        invalidatePages();
        if (entry.page != pageRoots.size()) {
            auto& moved = pageRoots[entry.page - 1];
            moved = pageRoots.back();
            instances.get(moved.owner)->page = entry.page;
        }
        pageRoots.pop_back();
        entry.page = 0;
    }
    SlotMap<LightId, LightEntry> lights;
    SlotMap<ParticleSystemId, ParticleEntry> particleSystems;
    SlotMap<TrailId, TrailEntry> trails;
    SlotMap<WakeId, WakeEntry> wakes;
    std::vector<WaterStrike> strikes; // since the last frame
    ParticlePool particlePool;
    Environment environment;
    std::optional<weather::Weather> weather;
    std::optional<water::WaterDesc> water;
    water::ShelterField waterShelter;
    bool waterSurf = false;
    float surfStrength = 0.0f; // of its white water: below 1 once no steep shore has been in reach for some seconds
    double surfSeen = 0.0, surfTime = 0.0; // on the water::Surf's clock: a steep shore in reach, the last call
    std::uint32_t surfSerial = 0;          // the last blow of the game's water::Surf that was taken
    std::uint32_t spillSerial = 0;         // and the last of its spills
    std::vector<WaterBurst> bursts;        // in the air, or waiting for the next frame (time < 0)
    // The area lights' shapes (rect, disk, tube), made with the first light of each, and the scene's own entries
    // in the maps above.
    std::array<MeshId, 3> areaShapes{};
    std::uint32_t ownMeshes = 0, ownMaterials = 0, ownInstances = 0;
};

} // namespace quench::render::detail
