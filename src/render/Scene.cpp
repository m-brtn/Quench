#include <quench/render/Scene.h>

#include "SceneImpl.h"
#include "quench/WaterField.h"
#include "shaders/WaterUniforms.h"

#include <quench/core/Log.h>
#include <quench/gpu/Device.h>
#include <quench/render/MeshBuilder.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <format>
#include <string>
#include <vector>

namespace quench::render {

using detail::InstanceEntry;
using detail::MaterialEntry;
using detail::MeshEntry;

namespace {

constexpr std::uint32_t kMaxJoints = 65536; // SkinVertex::joints are 16 bits
constexpr std::uint32_t kMaxMorphTargets = 256;

// Stale or null handles are programming errors: asserted, then ignored in release builds.
template <class Map, class Id>
auto* lookup(Map& map, Id id, [[maybe_unused]] const char* what) {
    auto* entry = map.get(id);
    QUENCH_ASSERT(entry, what);
    return entry;
}

} // namespace

Scene::Scene(gpu::Device& device, bool compactVertices) : m_impl(std::make_unique<detail::SceneImpl>()) {
    static std::atomic<std::uint64_t> serials{0};
    m_impl->device = &device;
    m_impl->compactVertices = compactVertices && device.caps().indexedCommandLists;
    m_impl->serial = ++serials;
}
Scene::Scene(Scene&& other) noexcept = default;
Scene& Scene::operator=(Scene&& other) noexcept = default;
Scene::~Scene() = default;

bool Scene::compactVertices() const { return m_impl->compactVertices; }

gpu::Device& Scene::device() const { return *m_impl->device; }

namespace {
// Texture coordinates per metre where the mesh stretches its texture most: a tenth of the area lies below. A large mesh
// is judged by some thousand of its triangles.
float uvPerMetre(const MeshDesc& desc) {
    std::array<float, 64> bins{}; // half octaves from 2^-16
    float total = 0;
    const std::size_t step = 3 * (desc.indices.size() / (3 * 8192) + 1);
    for (std::size_t i = 0; i + 2 < desc.indices.size(); i += step) {
        const Vertex &a = desc.vertices[desc.indices[i]], &b = desc.vertices[desc.indices[i + 1]],
                     &c = desc.vertices[desc.indices[i + 2]];
        const float area = glm::length(glm::cross(b.position - a.position, c.position - a.position));
        const glm::vec2 u = b.uv - a.uv, v = c.uv - a.uv;
        const float uv = std::abs(u.x * v.y - u.y * v.x);
        if (!(area > 1e-10f) || !(uv > 1e-12f)) continue;
        bins[std::size_t(std::clamp(std::log2(uv / area) + 32.0f, 0.0f, 63.0f))] += area;
        total += area;
    }
    float below = 0;
    for (std::size_t i = 0; i < bins.size() && total > 0; ++i)
        if ((below += bins[i]) >= 0.1f * total) return std::exp2((float(i) - 32.0f) * 0.5f);
    return 0;
}
} // namespace

Result<MeshId> Scene::addMesh(const MeshDesc& desc) { return addMeshImpl(desc, nullptr, compactVertices()); }

Result<MeshId> Scene::addMeshImpl(const MeshDesc& desc, detail::ClusterTree* prepared, bool pack) {
    const std::string name(desc.name.empty() ? std::string_view("mesh") : desc.name);
    if (desc.vertices.empty() || desc.indices.empty() || desc.indices.size() % 3 != 0)
        return Error{std::format("mesh '{}': {} vertices, {} indices (need a triangle list)", name,
                                 desc.vertices.size(), desc.indices.size())};
    const auto vertexCount = std::uint32_t(desc.vertices.size());
    if (const auto bad =
            std::ranges::find_if(desc.indices, [vertexCount](std::uint32_t i) { return i >= vertexCount; });
        bad != desc.indices.end())
        return Error{std::format("mesh '{}': index {} out of range ({} vertices)", name, *bad, vertexCount)};
    const bool skinned = !desc.skin.empty();
    if (skinned && desc.skin.size() != desc.vertices.size())
        return Error{std::format("mesh '{}': {} skin entries for {} vertices", name, desc.skin.size(), vertexCount)};
    if (skinned && (desc.jointCount == 0 || desc.jointCount > kMaxJoints))
        return Error{std::format("mesh '{}': {} joints (1..{})", name, desc.jointCount, kMaxJoints)};
    if (desc.morphTargetCount > kMaxMorphTargets ||
        desc.morphs.size() != std::size_t(desc.morphTargetCount) * desc.vertices.size())
        return Error{std::format("mesh '{}': {} morph offsets for {} targets of {} vertices (at most {} targets)", name,
                                 desc.morphs.size(), desc.morphTargetCount, vertexCount, kMaxMorphTargets)};
    const bool morphed = desc.morphTargetCount > 0;

    MeshEntry mesh;
    if (desc.clusterTriangles && !skinned && !morphed && desc.clusterTriangles < desc.indices.size() / 3) {
        const auto group = std::size_t(desc.clusterTriangles) * 3;
        for (std::size_t first = 0; first < desc.indices.size(); first += group) {
            const auto part = desc.indices.subspan(first, std::min(group, desc.indices.size() - first));
            glm::vec3 low = desc.vertices[part.front()].position, high = low;
            for (auto k : part) {
                low = glm::min(low, desc.vertices[k].position);
                high = glm::max(high, desc.vertices[k].position);
            }
            mesh.clusters.push_back(
                {(low + high) * 0.5f, (high - low) * 0.5f, std::uint32_t(first), std::uint32_t(part.size())});
        }
    }
    glm::vec3 lo(desc.vertices[0].position), hi(lo);
    for (const Vertex& v : desc.vertices) {
        lo = glm::min(lo, v.position);
        hi = glm::max(hi, v.position);
    }
    mesh.center = (lo + hi) * 0.5f;
    mesh.halfExtent = (hi - lo) * 0.5f;
    mesh.uvPerMetre = uvPerMetre(desc);
    for (const Vertex& v : desc.vertices) mesh.radius = std::max(mesh.radius, glm::length(v.position - mesh.center));

    // Joints of zero weight are moved to joint 0, so the shader reads only valid matrices.
    std::vector<SkinVertex> skin(desc.skin.begin(), desc.skin.end());
    if (skinned) {
        std::vector<glm::vec3> jointLo(desc.jointCount, glm::vec3(1e30f)), jointHi(desc.jointCount, glm::vec3(-1e30f));
        for (std::size_t v = 0; v < skin.size(); ++v)
            for (int k = 0; k < 4; ++k) {
                if (skin[v].weights[std::size_t(k)] == 0) {
                    skin[v].joints[std::size_t(k)] = 0;
                    continue;
                }
                const std::uint32_t joint = skin[v].joints[std::size_t(k)];
                if (joint >= desc.jointCount)
                    return Error{
                        std::format("mesh '{}': vertex {} uses joint {} of {}", name, v, joint, desc.jointCount)};
                jointLo[joint] = glm::min(jointLo[joint], desc.vertices[v].position);
                jointHi[joint] = glm::max(jointHi[joint], desc.vertices[v].position);
            }
        mesh.jointBounds.assign(desc.jointCount, glm::vec4(0.0f, 0.0f, 0.0f, -1.0f));
        for (std::size_t v = 0; v < skin.size(); ++v)
            for (int k = 0; k < 4; ++k) {
                if (skin[v].weights[std::size_t(k)] == 0) continue;
                const std::uint32_t joint = skin[v].joints[std::size_t(k)];
                glm::vec4& b = mesh.jointBounds[joint];
                const glm::vec3 c = (jointLo[joint] + jointHi[joint]) * 0.5f;
                b = glm::vec4(c, std::max(b.w, glm::length(desc.vertices[v].position - c)));
            }
        mesh.jointCount = desc.jointCount;
    }
    mesh.vertexCount = vertexCount;

    gpu::Device& device = *m_impl->device;
    if (morphed) {
        std::vector<glm::vec4> rows;
        rows.reserve(desc.morphs.size() * 3);
        mesh.morphReach.assign(desc.morphTargetCount, 0.0f);
        for (std::size_t i = 0; i < desc.morphs.size(); ++i) {
            const MorphVertex& m = desc.morphs[i];
            rows.push_back(glm::vec4(m.position, m.normal.x));
            rows.push_back(glm::vec4(m.normal.y, m.normal.z, m.tangent.x, m.tangent.y));
            rows.push_back(glm::vec4(m.tangent.z, 0.0f, 0.0f, 0.0f));
            float& reach = mesh.morphReach[i / vertexCount];
            reach = std::max(reach, glm::length(m.position));
        }
        const std::span<const std::byte> morphBytes = std::as_bytes(std::span(rows));
        Result<gpu::Buffer> mb = device.createBuffer(
            {.usage = gpu::BufferUsage::ComputeStorageRead, .size = std::uint32_t(morphBytes.size()), .name = name});
        if (!mb) return Error{std::format("mesh '{}': {}", name, mb.error())};
        if (Result<void> r = device.upload(*mb, 0, morphBytes); !r)
            return Error{std::format("mesh '{}': {}", name, r.error())};
        mesh.morphs = std::move(*mb);
        mesh.morphTargetCount = desc.morphTargetCount;
    }
    if (!mesh.clusters.empty() && device.caps().computeShaders && device.caps().indirectDraw) {
        static_assert(sizeof(detail::MeshCluster) == 32);
        const auto bounds = std::as_bytes(std::span(mesh.clusters));
        auto b = device.createBuffer({.usage = gpu::BufferUsage::ComputeStorageRead,
                                      .size = std::uint32_t(bounds.size()),
                                      .name = "render cluster bounds"});
        if (b && device.upload(*b, 0, bounds))
            mesh.clusterBounds = std::move(*b);
        else
            log::warning("render", "{}: using CPU cluster bounds", name);
    }
    std::shared_ptr<detail::ClusterTree> local;
    if (desc.clusterLod && !desc.clusterTriangles && !skinned && !morphed && !desc.computeDeformation) {
        local = detail::buildClusterLod(desc.vertices, desc.indices);
        prepared = local.get();
    }
    // Asset workers have already chosen the layout and accounted for it in their budgets.
    std::vector<detail::CompactVertex> scratch;
    if (pack && !skinned && !morphed && !desc.computeDeformation) scratch = detail::packVertices(desc.vertices);
    const auto& packed = prepared && !pack ? prepared->compact : scratch;
    mesh.compact = !packed.empty();
    const auto vertexBytes = mesh.compact ? std::as_bytes(std::span(packed)) : std::as_bytes(desc.vertices);
    if (prepared && prepared->gpuNodeBytes() && device.caps().computeShaders && device.caps().indirectDraw) {
        auto tree = device.createBuffer({.usage = gpu::BufferUsage::ComputeStorageRead,
                                         .size = std::uint32_t(prepared->gpuNodeBytes()),
                                         .name = "cluster LOD tree"});
        if (tree && device.upload(*tree, 0, std::as_bytes(std::span(prepared->packed))))
            mesh.lodTree = std::move(*tree);
    }
    if (prepared) mesh.lodNodes = std::move(prepared->nodes);
    const auto indexBytes = std::as_bytes(prepared ? std::span<const std::uint32_t>(prepared->indices) : desc.indices);
    const gpu::BufferUsage vertexUsage = skinned || morphed || (desc.computeDeformation && device.caps().computeShaders)
                                             ? gpu::BufferUsage::Vertex | gpu::BufferUsage::ComputeStorageRead
                                             : gpu::BufferUsage::Vertex;
    Result<gpu::Buffer> vb =
        device.createBuffer({.usage = vertexUsage, .size = std::uint32_t(vertexBytes.size()), .name = name});
    if (!vb) return Error{std::format("mesh '{}': {}", name, vb.error())};
    if (skinned) {
        const std::span<const std::byte> skinBytes = std::as_bytes(std::span(skin));
        Result<gpu::Buffer> sb = device.createBuffer(
            {.usage = gpu::BufferUsage::ComputeStorageRead, .size = std::uint32_t(skinBytes.size()), .name = name});
        if (!sb) return Error{std::format("mesh '{}': {}", name, sb.error())};
        if (Result<void> r = device.upload(*sb, 0, skinBytes); !r)
            return Error{std::format("mesh '{}': {}", name, r.error())};
        mesh.skin = std::move(*sb);
    }
    gpu::BufferDesc indexDesc{.usage = gpu::BufferUsage::Index, .size = std::uint32_t(indexBytes.size()), .name = name};
    if (mesh.lodTree) indexDesc.usage = indexDesc.usage | gpu::BufferUsage::ComputeStorageRead;
    auto ib = device.createBuffer(indexDesc);
    if (!ib && mesh.lodTree) {
        mesh.lodTree = {};
        indexDesc.usage = gpu::BufferUsage::Index;
        ib = device.createBuffer(indexDesc);
    }
    if (!ib) return Error{std::format("mesh '{}': {}", name, ib.error())};
    if (Result<void> r = device.upload(*vb, 0, vertexBytes); !r)
        return Error{std::format("mesh '{}': {}", name, r.error())};
    if (Result<void> r = device.upload(*ib, 0, indexBytes); !r)
        return Error{std::format("mesh '{}': {}", name, r.error())};
    mesh.vertices = std::move(*vb);
    if (prepared && !mesh.lodTree) prepared->packed.clear();
    mesh.indices = std::move(*ib);
    mesh.indexCount = std::uint32_t(desc.indices.size());
    return m_impl->meshes.add(std::move(mesh));
}

void Scene::setOccluders(std::span<const Occluder> walls) { m_impl->occluders.assign(walls.begin(), walls.end()); }

void Scene::setShadowMesh(MeshId mesh, MeshId proxy, float texelSize) {
    auto* entry = lookup(m_impl->meshes, mesh, "setShadowMesh: stale or null mesh");
    if (!entry) return;
    entry->shadowProxy = proxy;
    entry->proxyTexelSize = texelSize;
}

void Scene::removeMesh(MeshId mesh) {
    const MeshEntry* entry = lookup(m_impl->meshes, mesh, "removeMesh: stale or null mesh");
    if (!entry) return;
    QUENCH_ASSERT(entry->users == 0, "removeMesh: instances still use the mesh");
    m_impl->meshes.remove(mesh);
}

namespace {

Result<gpu::Texture> createTexture(gpu::Device& device, const TextureData& data) {
    const std::string name(data.name.empty() ? std::string_view("texture") : data.name);
    if (data.width == 0 || data.height == 0 || data.pixels.size() != std::size_t(data.width) * data.height * 4)
        return Error{std::format("texture '{}': {} x {} needs {} bytes of RGBA8, got {}", name, data.width, data.height,
                                 std::size_t(data.width) * data.height * 4, data.pixels.size())};
    gpu::TextureUsage usage = gpu::TextureUsage::Sampled;
    if (data.mipmaps) usage |= gpu::TextureUsage::ColorTarget;
    const gpu::TextureFormat format = data.srgb ? gpu::TextureFormat::Rgba8UnormSrgb : gpu::TextureFormat::Rgba8Unorm;
    Result<gpu::Texture> texture = device.createTexture({
        .format = format,
        .usage = usage,
        .width = data.width,
        .height = data.height,
        .mipLevels = data.mipmaps ? gpu::fullMipCount(data.width, data.height) : 1u,
        .name = name,
    });
    if (!texture) return Error{std::format("texture '{}': {}", name, texture.error())};
    if (Result<void> r = device.upload(gpu::TextureRegion{.texture = *texture}, data.pixels); !r)
        return Error{std::format("texture '{}': {}", name, r.error())};
    if (data.mipmaps && texture->desc().mipLevels > 1) {
        gpu::CommandBuffer commands = device.acquireCommandBuffer();
        if (!commands) return Error{std::format("texture '{}': no command buffer for the mipmaps", name)};
        commands.generateMipmaps(*texture);
        if (Result<void> r = commands.submit(); !r) return Error{std::format("texture '{}': {}", name, r.error())};
    }
    return std::move(*texture);
}

gpu::TextureFormat gpuFormat(assets::PixelFormat format) {
    switch (format) {
    case assets::PixelFormat::Rgba8: return gpu::TextureFormat::Rgba8Unorm;
    case assets::PixelFormat::Rgba8Srgb: return gpu::TextureFormat::Rgba8UnormSrgb;
    case assets::PixelFormat::Bc7: return gpu::TextureFormat::Bc7RgbaUnorm;
    case assets::PixelFormat::Bc7Srgb: return gpu::TextureFormat::Bc7RgbaUnormSrgb;
    case assets::PixelFormat::Astc4x4: return gpu::TextureFormat::Astc4x4Unorm;
    case assets::PixelFormat::Astc4x4Srgb: return gpu::TextureFormat::Astc4x4UnormSrgb;
    case assets::PixelFormat::Etc2Rgb8: return gpu::TextureFormat::Etc2Rgb8Unorm;
    case assets::PixelFormat::Etc2Rgb8Srgb: return gpu::TextureFormat::Etc2Rgb8UnormSrgb;
    case assets::PixelFormat::Etc2Rgba8: return gpu::TextureFormat::Etc2Rgba8Unorm;
    case assets::PixelFormat::Etc2Rgba8Srgb: return gpu::TextureFormat::Etc2Rgba8UnormSrgb;
    }
    return gpu::TextureFormat::Invalid;
}

// Every level through one transfer buffer and one copy pass.
Result<gpu::Texture> createTexture(gpu::Device& device, const assets::TextureImage& image, std::string_view label) {
    const std::string name(label.empty() ? std::string_view("texture") : label);
    const gpu::TextureFormat format = gpuFormat(image.format);
    if (image.width == 0 || image.height == 0 || image.mipLevels == 0 ||
        image.mipLevels > gpu::fullMipCount(image.width, image.height))
        return Error{
            std::format("texture '{}': {} x {} with {} levels", name, image.width, image.height, image.mipLevels)};
    if (image.levelOffset(image.mipLevels) != image.data.size())
        return Error{std::format("texture '{}': {} bytes of data, the levels need {}", name, image.data.size(),
                                 image.levelOffset(image.mipLevels))};
    if (image.data.size() > 0xffffffffu)
        return Error{std::format("texture '{}': {} bytes is too large to upload at once", name, image.data.size())};
    if (!device.supportsFormat(format, gpu::TextureType::Texture2D, gpu::TextureUsage::Sampled))
        return Error{std::format("texture '{}': the device cannot sample {}", name, gpu::formatInfo(format).name)};
    Result<gpu::Texture> texture = device.createTexture({
        .format = format,
        .usage = gpu::TextureUsage::Sampled,
        .width = image.width,
        .height = image.height,
        .mipLevels = image.mipLevels,
        .name = name,
    });
    if (!texture) return Error{std::format("texture '{}': {}", name, texture.error())};
    Result<gpu::TransferBuffer> staging = device.createTransferBuffer(
        {gpu::TransferDirection::Upload, std::uint32_t(image.data.size()), "texture upload"});
    if (!staging) return Error{std::format("texture '{}': {}", name, staging.error())};
    std::span<std::byte> mapped = staging->map();
    if (mapped.size() < image.data.size()) return Error{std::format("texture '{}': cannot map the upload", name)};
    std::memcpy(mapped.data(), image.data.data(), image.data.size());
    staging->unmap();
    gpu::CommandBuffer commands = device.acquireCommandBuffer();
    if (!commands) return Error{std::format("texture '{}': no command buffer for the upload", name)};
    {
        gpu::CopyPass copy = commands.beginCopyPass();
        for (std::uint32_t level = 0; level < image.mipLevels; ++level)
            copy.upload(*staging, std::uint32_t(image.levelOffset(level)),
                        gpu::TextureRegion{.texture = *texture, .mipLevel = level});
    }
    if (Result<void> r = commands.submit(); !r) return Error{std::format("texture '{}': {}", name, r.error())};
    return std::move(*texture);
}

} // namespace

Result<TextureId> Scene::addTexture(const TextureData& data) {
    Result<gpu::Texture> texture = createTexture(*m_impl->device, data);
    if (!texture) return Error{texture.error()};
    return m_impl->textures.add({std::move(*texture)});
}

Result<TextureId> Scene::addTexture(const assets::TextureImage& image, std::string_view name) {
    Result<gpu::Texture> texture = createTexture(*m_impl->device, image, name);
    if (!texture) return Error{texture.error()};
    return m_impl->textures.add({std::move(*texture)});
}

TextureId Scene::addEmptyTexture() { return m_impl->textures.add({}); }

Result<void> Scene::setTexture(TextureId texture, const TextureData& data) {
    detail::TextureEntry* entry = lookup(m_impl->textures, texture, "setTexture: stale or null texture");
    if (!entry) return Error{"setTexture: stale or null texture"};
    Result<gpu::Texture> created = createTexture(*m_impl->device, data);
    if (!created) return Error{created.error()};
    entry->texture = std::move(*created);
    return {};
}

Result<void> Scene::setTexture(TextureId texture, const assets::TextureImage& image, std::string_view name) {
    detail::TextureEntry* entry = lookup(m_impl->textures, texture, "setTexture: stale or null texture");
    if (!entry) return Error{"setTexture: stale or null texture"};
    Result<gpu::Texture> created = createTexture(*m_impl->device, image, name);
    if (!created) return Error{created.error()};
    entry->texture = std::move(*created);
    return {};
}

void Scene::removeTexture(TextureId texture) {
    const bool removed = m_impl->textures.remove(texture);
    QUENCH_ASSERT(removed, "removeTexture: stale or null handle");
    (void)removed;
}

MaterialId Scene::addMaterial(const MaterialDesc& desc) {
    MaterialEntry entry{desc, 0};
    entry.desc.name = {};
    return m_impl->materials.add(std::move(entry));
}

void Scene::setMaterial(MaterialId material, const MaterialDesc& desc) {
    MaterialEntry* entry = lookup(m_impl->materials, material, "setMaterial: stale or null material");
    if (!entry) return;
    entry->desc = desc;
    entry->desc.name = {};
}

void Scene::removeMaterial(MaterialId material) {
    const MaterialEntry* entry = lookup(m_impl->materials, material, "removeMaterial: stale or null material");
    if (!entry) return;
    QUENCH_ASSERT(entry->users == 0, "removeMaterial: instances still use the material");
    m_impl->materials.remove(material);
}

namespace {

// With linear skinning every vertex is a weighted mean of its joints' images of it, so it lies in the hull of the
// joints' transformed bind-pose spheres. Dual quaternion skinning moves a vertex by a blend of rigid motions, which can
// swing it out of that hull along an arc around the joint: a margin of the largest sphere covers it for vertices
// blended near their joints, as in a skeleton (not a proof for any palette). Blend shapes move a vertex before
// skinning by at most the weighted sum of their largest offsets, which the joints scale by at most their largest
// axis.
void updatePoseBounds(InstanceEntry& entry, const MeshEntry& mesh) {
    entry.center = mesh.center;
    entry.radius = mesh.radius;
    glm::vec3 lo(1e30f), hi(-1e30f);
    float largest = 0.0f, scale = entry.palette.empty() ? 1.0f : 0.0f;
    for (std::size_t j = 0; j < entry.palette.size(); ++j) {
        const glm::vec4& b = mesh.jointBounds[j];
        if (b.w < 0.0f) continue;
        const glm::mat4& m = entry.palette[j];
        const glm::vec3 c(m * glm::vec4(glm::vec3(b), 1.0f));
        const float s =
            std::sqrt(std::max({glm::dot(glm::vec3(m[0]), glm::vec3(m[0])), glm::dot(glm::vec3(m[1]), glm::vec3(m[1])),
                                glm::dot(glm::vec3(m[2]), glm::vec3(m[2]))}));
        const float r = b.w * s;
        lo = glm::min(lo, c - r);
        hi = glm::max(hi, c + r);
        largest = std::max(largest, r);
        scale = std::max(scale, s);
    }
    if (lo.x <= hi.x) {
        entry.center = (lo + hi) * 0.5f;
        entry.radius = glm::length(hi - lo) * 0.5f;
        if (entry.desc.skinning == Skinning::DualQuaternion) entry.radius += largest;
    }
    float reach = 0.0f;
    for (std::size_t k = 0; k < entry.morphWeights.size() && k < mesh.morphReach.size(); ++k)
        reach += std::abs(entry.morphWeights[k]) * mesh.morphReach[k];
    entry.radius += reach * scale;
}

} // namespace

InstanceId Scene::addInstance(const InstanceDesc& desc) {
    MeshEntry* mesh = lookup(m_impl->meshes, desc.mesh, "addInstance: stale or null mesh");
    MaterialEntry* material = lookup(m_impl->materials, desc.material, "addInstance: stale or null material");
    if (!mesh || !material) return {};
    mesh->users++;
    material->users++;
    InstanceEntry entry;
    entry.desc = desc;
    entry.previous = desc.transform;
    entry.center = mesh->center;
    entry.radius = mesh->radius;
    return m_impl->instances.add(std::move(entry));
}

void Scene::setJointPalette(InstanceId instance, std::span<const glm::mat4> palette, bool teleport) {
    InstanceEntry* entry = lookup(m_impl->instances, instance, "setJointPalette: stale or null instance");
    if (!entry) return;
    const MeshEntry* mesh = m_impl->meshes.get(entry->desc.mesh);
    QUENCH_ASSERT(mesh && palette.size() == mesh->jointCount, "setJointPalette: one matrix per joint of the mesh");
    if (!mesh || palette.size() != mesh->jointCount || palette.empty()) return;
    // The same pose (a held animation): no motion, and the renderer copies the vertices it skinned last frame.
    if (!teleport && std::ranges::equal(palette, entry->palette)) return;
    entry->palette.assign(palette.begin(), palette.end());
    entry->posed = !teleport;
    if (teleport) entry->skinnedFrame = ~0ull;
    updatePoseBounds(*entry, *mesh);
}

void Scene::setSkinning(InstanceId instance, Skinning skinning) {
    InstanceEntry* entry = lookup(m_impl->instances, instance, "setSkinning: stale or null instance");
    if (!entry || entry->desc.skinning == skinning) return;
    entry->desc.skinning = skinning;
    entry->skinnedFrame = ~0ull; // skinned again, not copied from the last frame
    if (const MeshEntry* mesh = m_impl->meshes.get(entry->desc.mesh); mesh && !entry->palette.empty())
        updatePoseBounds(*entry, *mesh);
}

void Scene::setMorphWeights(InstanceId instance, std::span<const float> weights) {
    InstanceEntry* entry = lookup(m_impl->instances, instance, "setMorphWeights: stale or null instance");
    if (!entry) return;
    const MeshEntry* mesh = m_impl->meshes.get(entry->desc.mesh);
    if (!mesh || mesh->morphTargetCount == 0) return;
    QUENCH_ASSERT(weights.size() <= mesh->morphTargetCount, "setMorphWeights: more weights than the mesh's targets");
    std::vector<float> w(mesh->morphTargetCount, 0.0f);
    std::copy_n(weights.begin(), std::min<std::size_t>(weights.size(), w.size()), w.begin());
    const bool zero = std::ranges::all_of(w, [](float v) { return v == 0.0f; });
    if (zero ? entry->morphWeights.empty() : w == entry->morphWeights) return;
    if (zero)
        entry->morphWeights.clear();
    else
        entry->morphWeights = std::move(w);
    entry->posed = true;
    updatePoseBounds(*entry, *mesh);
}

void Scene::setTransform(InstanceId instance, const glm::mat4& transform, bool teleport) {
    InstanceEntry* entry = lookup(m_impl->instances, instance, "setTransform: stale or null instance");
    if (!entry) return;
    if (teleport) {
        entry->previous = transform;
        entry->moved = false;
    } else if (!entry->moved) {
        entry->previous = entry->desc.transform;
        entry->moved = true;
    }
    if (entry->page && entry->desc.transform != transform) {
        auto& root = m_impl->pageRoots[entry->page - 1];
        root.place(transform);
        m_impl->changePage(root);
    }
    entry->desc.transform = transform;
    for (auto id : m_impl->children(*entry))
        if (id) setTransform(id, transform, teleport);
}

void Scene::setVisible(InstanceId instance, bool visible) {
    if (InstanceEntry* entry = lookup(m_impl->instances, instance, "setVisible: stale or null instance")) {
        if (entry->page && visible != entry->desc.visible) {
            auto& root = m_impl->pageRoots[entry->page - 1];
            root.visible = visible;
            m_impl->changePage(root);
        }
        entry->desc.visible = visible;
        for (auto id : m_impl->children(*entry))
            if (id) setVisible(id, visible);
    }
}

void Scene::setCastsShadows(InstanceId instance, bool castsShadows) {
    if (InstanceEntry* entry = lookup(m_impl->instances, instance, "setCastsShadows: stale or null instance")) {
        entry->desc.castsShadows = castsShadows;
        for (auto id : m_impl->children(*entry))
            if (id) setCastsShadows(id, castsShadows);
    }
}

void Scene::setWaterBed(InstanceId instance, bool waterBed) {
    if (InstanceEntry* entry = lookup(m_impl->instances, instance, "setWaterBed: stale or null instance")) {
        entry->desc.waterBed = waterBed;
        for (auto id : m_impl->children(*entry))
            if (id) setWaterBed(id, waterBed);
    }
}

void Scene::setInstanceMaterial(InstanceId instance, MaterialId material) {
    InstanceEntry* entry = lookup(m_impl->instances, instance, "setInstanceMaterial: stale or null instance");
    MaterialEntry* next = lookup(m_impl->materials, material, "setInstanceMaterial: stale or null material");
    if (!entry || !next) return;
    next->users++;
    if (MaterialEntry* old = m_impl->materials.get(entry->desc.material)) old->users--;
    entry->desc.material = material;
    for (auto id : m_impl->children(*entry))
        if (id) setInstanceMaterial(id, material);
}

void Scene::setInstanceColor(InstanceId instance, const glm::vec4& color, const glm::vec4& custom) {
    InstanceEntry* entry = lookup(m_impl->instances, instance, "setInstanceColor: stale or null instance");
    if (!entry) return;
    entry->desc.color = color;
    entry->desc.custom = custom;
    for (auto id : m_impl->children(*entry))
        if (id) setInstanceColor(id, color, custom);
}

void Scene::removeInstance(InstanceId instance) {
    InstanceEntry* entry = lookup(m_impl->instances, instance, "removeInstance: stale or null instance");
    if (!entry) return;
    if (MeshEntry* mesh = m_impl->meshes.get(entry->desc.mesh)) mesh->users--;
    if (MaterialEntry* material = m_impl->materials.get(entry->desc.material)) material->users--;
    for (auto child : m_impl->children(*entry))
        if (child) removeInstance(child);
    m_impl->unbindPage(*entry);
    m_impl->instances.remove(instance);
}

namespace detail {

bool isAreaLight(LightType type) {
    return type == LightType::Rect || type == LightType::Disk || type == LightType::Tube;
}

AreaLightFrame areaLightFrame(const LightDesc& desc) {
    AreaLightFrame f;
    const auto unit = [](const glm::vec3& v, const glm::vec3& fallback) {
        const float l = glm::length(v);
        return l > 1e-6f ? v / l : fallback;
    };
    const auto across = [](const glm::vec3& n) {
        return glm::normalize(glm::cross(n, std::abs(n.y) < 0.99f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
    };
    if (desc.type == LightType::Tube) {
        f.tangent = unit(desc.tangent, glm::vec3(1, 0, 0));
        f.normal = across(f.tangent);
        f.half = glm::vec2(std::max(desc.size.x, 0.0f) * 0.5f, std::max(desc.size.y, 1e-4f));
    } else {
        f.normal = unit(desc.direction, glm::vec3(0, -1, 0));
        f.tangent = unit(desc.tangent - f.normal * glm::dot(f.normal, desc.tangent), across(f.normal));
        f.half = desc.type == LightType::Rect ? glm::max(desc.size * 0.5f, glm::vec2(1e-4f))
                                              : glm::vec2(std::max(desc.size.x, 1e-4f));
    }
    f.bitangent = glm::cross(f.normal, f.tangent);
    f.radius = desc.type == LightType::Disk ? f.half.x : glm::length(f.half);
    return f;
}

} // namespace detail

namespace {

// The shape of an area light: a unit mesh per type, placed by the light's frame (its local y is the rect's and the
// disk's normal, the tube's axis).
glm::mat4 areaShapeTransform(const LightDesc& desc) {
    const detail::AreaLightFrame f = detail::areaLightFrame(desc);
    glm::mat4 m(1.0f);
    if (desc.type == LightType::Tube) {
        const glm::vec3 x = f.normal, z = glm::cross(x, f.tangent);
        m[0] = glm::vec4(x * f.half.y, 0.0f);
        m[1] = glm::vec4(f.tangent * (f.half.x * 2.0f), 0.0f);
        m[2] = glm::vec4(z * f.half.y, 0.0f);
    } else {
        const float scale = desc.type == LightType::Rect ? 2.0f : 1.0f;
        m[0] = glm::vec4(f.tangent * (f.half.x * scale), 0.0f);
        m[1] = glm::vec4(f.normal, 0.0f);
        m[2] = glm::vec4(glm::cross(f.tangent, f.normal) * (f.half.y * scale), 0.0f);
    }
    m[3] = glm::vec4(desc.position, 1.0f);
    return m;
}

MaterialDesc areaShapeMaterial(const LightDesc& desc) {
    MaterialDesc m;
    m.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    m.emissive = desc.color * desc.intensity;
    m.roughness = 1.0f;
    m.doubleSided = true; // the back of a one-sided shape is drawn black (MaterialEntry::lightTwoSided)
    m.shadows = ShadowMode::None;
    return m;
}

void dropAreaShape(Scene& scene, detail::SceneImpl& impl, detail::LightEntry& light) {
    if (light.shape) {
        scene.removeInstance(light.shape);
        --impl.ownInstances;
    }
    if (light.shapeMaterial) {
        scene.removeMaterial(light.shapeMaterial);
        --impl.ownMaterials;
    }
    light.shape = {};
    light.shapeMaterial = {};
}

// Makes, updates or removes the shape of a light after its description changed.
void syncAreaShape(Scene& scene, detail::SceneImpl& impl, LightId id) {
    detail::LightEntry* light = impl.lights.get(id);
    if (!light) return;
    const LightDesc desc = light->desc;
    if (!detail::isAreaLight(desc.type)) {
        dropAreaShape(scene, impl, *light);
        return;
    }
    const auto shape = std::size_t(desc.type) - std::size_t(LightType::Rect);
    MeshId& mesh = impl.areaShapes[shape];
    if (!mesh) {
        const MeshData data = desc.type == LightType::Rect   ? planeMesh(glm::vec2(0.5f))
                              : desc.type == LightType::Disk ? diskMesh(1.0f)
                                                             : cylinderMesh(1.0f, 0.5f, 24);
        Result<MeshId> made = scene.addMesh(data.desc("area light"));
        if (!made) {
            log::error("render", "area light shape: {}", made.error());
            return;
        }
        mesh = *made;
        ++impl.ownMeshes;
    }
    if (light->shape) {
        const InstanceEntry* instance = impl.instances.get(light->shape);
        if (!instance || instance->desc.mesh != mesh) dropAreaShape(scene, impl, *light);
    }
    MaterialDesc material = areaShapeMaterial(desc);
    if (!light->shapeMaterial) {
        light->shapeMaterial = scene.addMaterial(material);
        ++impl.ownMaterials;
    } else {
        scene.setMaterial(light->shapeMaterial, material);
    }
    detail::MaterialEntry* entry = impl.materials.get(light->shapeMaterial);
    entry->light = id.index + 1;
    entry->lightTwoSided = desc.twoSided && desc.type != LightType::Tube;
    const glm::mat4 transform = areaShapeTransform(desc);
    if (!light->shape) {
        light->shape = scene.addInstance(
            {.mesh = mesh, .material = light->shapeMaterial, .transform = transform, .castsShadows = false});
        ++impl.ownInstances;
    } else {
        scene.setTransform(light->shape, transform);
    }
}

} // namespace

LightId Scene::addLight(const LightDesc& desc) {
    const LightId id = m_impl->lights.add({desc});
    if (detail::isAreaLight(desc.type)) syncAreaShape(*this, *m_impl, id);
    return id;
}

void Scene::setLight(LightId light, const LightDesc& desc) {
    detail::LightEntry* entry = lookup(m_impl->lights, light, "setLight: stale or null light");
    if (!entry) return;
    entry->desc = desc;
    if (detail::isAreaLight(desc.type) || entry->shape) syncAreaShape(*this, *m_impl, light);
}

void Scene::removeLight(LightId light) {
    detail::LightEntry* entry = lookup(m_impl->lights, light, "removeLight: stale or null handle");
    if (!entry) return;
    dropAreaShape(*this, *m_impl, *entry);
    m_impl->lights.remove(light);
}

void Scene::setEnvironment(const Environment& environment) { m_impl->environment = environment; }
const Environment& Scene::environment() const { return m_impl->environment; }

void Scene::setWeather(const weather::Weather& weather) { m_impl->weather = weather; }
void Scene::clearWeather() { m_impl->weather.reset(); }
const weather::Weather* Scene::weather() const { return m_impl->weather ? &*m_impl->weather : nullptr; }

void Scene::setWater(const water::WaterDesc& water) { m_impl->water = water; }
void Scene::clearWater() { m_impl->water.reset(); }
void Scene::setWaterShelter(const water::ShelterField& shelter) { m_impl->waterShelter = shelter; }
const water::ShelterField& Scene::waterShelter() const { return m_impl->waterShelter; }
void Scene::setWaterSurf(const water::Surf& surf) {
    // Shores that come and go at the edge of the reach neither switch the surf nor make it blink.
    constexpr double kHolds = 5.0, kFades = 2.0; // s
    const double now = surf.time(), passed = std::clamp(now - m_impl->surfTime, 0.0, kFades);
    m_impl->surfTime = now;
    if (!surf.places().empty() || now < m_impl->surfSeen) m_impl->surfSeen = now;
    const double since = now - m_impl->surfSeen;
    if (!surf.places().empty() && !m_impl->waterSurf) {
        m_impl->waterSurf = true;
        m_impl->surfStrength = 1.0f;
    } else if (m_impl->waterSurf) {
        m_impl->surfStrength += float((since > kHolds ? -passed : passed) / kFades);
        m_impl->waterSurf = m_impl->surfStrength > 0.0f;
    }
    m_impl->surfStrength = std::clamp(m_impl->surfStrength, 0.0f, 1.0f);
    if (surf.count() < m_impl->surfSerial) m_impl->surfSerial = 0; // another water::Surf
    const auto thrown = [&](const water::SurfBlow& blow, std::uint32_t seed, float wider) {
        burstWater({.position = blow.position,
                    .out = blow.out,
                    .way = blow.way,
                    .halfLength = wider * blow.halfLength,
                    .speed = blow.speed,
                    .volume = blow.volume,
                    // Rubble throws it every way, a wall straight up.
                    .spread = glm::mix(0.46f, 0.26f, blow.upright),
                    .time = blow.time,
                    .seed = seed});
    };
    const auto spills = surf.spills();
    if (!spills.empty() && spills.back().serial < m_impl->spillSerial) m_impl->spillSerial = 0;
    for (const water::SurfBlow& spill : spills) {
        if (spill.serial <= m_impl->spillSerial) continue;
        m_impl->spillSerial = spill.serial;
        thrown(spill, spill.serial * 7u + 3u, 1.0f);
    }
    for (const water::SurfBlow& blow : surf.blows()) {
        if (blow.serial <= m_impl->surfSerial) continue;
        m_impl->surfSerial = blow.serial;
        // Out to both sides it runs over into what its neighbours throw up.
        thrown(blow, blow.serial, 1.5f);
    }
}
void Scene::clearWaterSurf() {
    m_impl->waterSurf = false;
    m_impl->surfSerial = 0;
    m_impl->spillSerial = 0;
    m_impl->bursts.clear();
}
bool Scene::waterSurf() const { return m_impl->waterSurf; }

void Scene::burstWater(const WaterBurst& burst) {
    if (!(burst.speed > 0.0f && burst.halfLength > 0.0f && burst.volume > 0.0f)) return;
    auto& bursts = m_impl->bursts;
    if (bursts.size() >= detail::kMostBursts) bursts.erase(bursts.begin());
    bursts.push_back(burst);
    WaterBurst& added = bursts.back();
    const float length = glm::length(burst.out);
    added.out = length > 1e-6f ? burst.out / length : glm::vec2(1.0f, 0.0f);
    const float way = glm::length(burst.way);
    added.way = way > 1e-6f ? burst.way / way : glm::vec3(0.0f, 1.0f, 0.0f);
}

const water::WaterDesc* Scene::water() const { return m_impl->water ? &*m_impl->water : nullptr; }

WakeId Scene::addWake(const WakeDesc& desc) { return m_impl->wakes.add({desc}); }

void Scene::setWake(WakeId wake, const glm::vec3& position, const glm::vec2& forward, float speed) {
    setWakeWithBowContact(wake, position, forward, speed, 1.0f);
}

void Scene::setWakeWithBowContact(WakeId wake, const glm::vec3& position, const glm::vec2& forward, float speed,
                                  float bowContact) {
    setWakeWithLoads(wake, position, forward, speed, bowContact, glm::vec2(1.0f));
}

void Scene::setWakeWithLoads(WakeId wake, const glm::vec3& position, const glm::vec2& forward, float speed,
                             float bowContact, glm::vec2 chineLoads, const WakePropellers& propellers) {
    detail::WakeEntry* entry = lookup(m_impl->wakes, wake, "setWake: stale or null wake");
    if (!entry) return;
    entry->chineLoads = glm::clamp(chineLoads, 0.0f, 1.5f);
    entry->position = glm::vec2(position.x, position.z);
    const float length = glm::length(forward);
    if (length > 1e-6f) entry->forward = forward / length;
    entry->speed = speed;
    entry->bowContact = std::clamp(bowContact, 0.0f, 1.0f);
    entry->propellers = propellers;
    auto& jets = entry->propellers;
    const float axis = glm::length(jets.direction);
    jets.radius = std::max(jets.radius, 0.0f);
    jets.lift = glm::clamp(jets.lift, 0.0f, 1.0f);
    if (jets.radius > 0.0f && axis > 1e-6f) {
        jets.direction /= axis;
        jets.thrust = glm::clamp(jets.thrust, 0.0f, 1.0f);
    } else {
        jets = {};
    }
    entry->placed = true;
}

void Scene::setWakeTransom(WakeId wake, const WakeTransom& transom) {
    detail::WakeEntry* entry = lookup(m_impl->wakes, wake, "setWakeTransom: stale or null wake");
    if (!entry) return;
    entry->transom = transom;
    entry->transom.depth = transom.halfWidth > 0.0f ? std::max(transom.depth, 0.0f) : 0.0f;
}

float Scene::wakeHollow(const glm::vec2& at) const {
    float hollow = 0.0f;
    const std::uint32_t slots = m_impl->wakes.capacity();
    for (std::uint32_t i = 0; i < slots; ++i) {
        const detail::WakeEntry* wake = m_impl->wakes.slot(i);
        if (!wake || !wake->placed || wake->transom.depth <= 0.0f) continue;
        const glm::vec2 behind = wake->transom.edge - at;
        const glm::vec2 lateral(-wake->forward.y, wake->forward.x);
        hollow =
            std::max(hollow, shader::quenchTransomHollow(glm::dot(behind, wake->forward),
                                                         glm::dot(behind, lateral) / wake->transom.halfWidth,
                                                         wake->transom.halfWidth, wake->transom.depth, wake->speed));
    }
    return hollow;
}

void Scene::removeWake(WakeId wake) {
    if (lookup(m_impl->wakes, wake, "removeWake: stale or null wake")) m_impl->wakes.remove(wake);
}

void Scene::strikeWater(const WaterStrike& strike) {
    if (!(strike.halfLength > 0.0f && strike.halfWidth > 0.0f)) return;
    auto& waiting = m_impl->strikes;
    if (waiting.size() >= QUENCH_WATER_STRIKES) waiting.erase(waiting.begin());
    waiting.push_back(strike);
    WaterStrike& added = waiting.back();
    const float length = glm::length(strike.along);
    added.along = length > 1e-6f ? strike.along / length : glm::vec2(1.0f, 0.0f);
    added.depth = std::max(strike.depth, 0.0f);
    added.foam = std::clamp(strike.foam, 0.0f, 1.0f);
}

bool Scene::contains(WakeId wake) const { return m_impl->wakes.get(wake) != nullptr; }
bool Scene::contains(MeshId mesh) const { return m_impl->meshes.get(mesh) != nullptr; }
bool Scene::contains(TextureId texture) const { return m_impl->textures.get(texture) != nullptr; }
bool Scene::contains(MaterialId material) const { return m_impl->materials.get(material) != nullptr; }
bool Scene::contains(InstanceId instance) const { return m_impl->instances.get(instance) != nullptr; }
bool Scene::contains(LightId light) const { return m_impl->lights.get(light) != nullptr; }
std::uint32_t Scene::meshUsers(MeshId mesh) const {
    const MeshEntry* entry = m_impl->meshes.get(mesh);
    return entry ? entry->users : 0;
}
std::uint32_t Scene::materialUsers(MaterialId material) const {
    const MaterialEntry* entry = m_impl->materials.get(material);
    return entry ? entry->users : 0;
}
std::uint32_t Scene::jointCount(MeshId mesh) const {
    const MeshEntry* entry = m_impl->meshes.get(mesh);
    return entry ? entry->jointCount : 0;
}

std::uint32_t Scene::morphTargetCount(MeshId mesh) const {
    const MeshEntry* entry = m_impl->meshes.get(mesh);
    return entry ? entry->morphTargetCount : 0;
}
std::uint32_t Scene::meshCount() const { return m_impl->meshes.size() - m_impl->ownMeshes; }
std::uint32_t Scene::textureCount() const { return m_impl->textures.size(); }
std::uint32_t Scene::materialCount() const { return m_impl->materials.size() - m_impl->ownMaterials; }
std::uint32_t Scene::instanceCount() const { return m_impl->instances.size() - m_impl->ownInstances; }
std::uint32_t Scene::lightCount() const { return m_impl->lights.size(); }

} // namespace quench::render
