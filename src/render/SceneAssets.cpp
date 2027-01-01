#include <quench/render/SceneAssets.h>

#include "ClusterLod.h"
#include "SceneImpl.h"
#include "SlotMap.h"

#include <quench/assets/Model.h>
#include <quench/core/Assert.h>
#include <quench/core/Log.h>
#include <quench/gpu/Device.h>
#include <quench/render/MeshBuilder.h>

#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <optional>
#include <utility>

namespace quench::render {

namespace {

// 8 x 8 magenta and dark gray squares of 1 texel: the texture of a failed load.
std::vector<std::byte> checkerPixels() {
    std::vector<std::byte> pixels(8 * 8 * 4);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            const bool on = ((x ^ y) & 1) != 0;
            std::byte* p = &pixels[std::size_t(y * 8 + x) * 4];
            p[0] = std::byte(on ? 255 : 40);
            p[1] = std::byte(on ? 0 : 40);
            p[2] = std::byte(on ? 255 : 40);
            p[3] = std::byte(255);
        }
    return pixels;
}

} // namespace

struct SceneAssets::Impl {
    struct Placed {
        assets::AssetRef<ModelAsset> model;
        glm::mat4 transform{1.0f};
        bool visible = true;
        bool castsShadows = true;
        bool waterBed = false;
        glm::vec4 color{1.0f};
        glm::vec4 custom{0.0f};
        std::vector<InstanceId> instances;
        std::vector<int> instanceSkins;               // per instance: the part's skin (-1: rigid, placeholder)
        std::vector<std::uint32_t> instanceJoints;    // per instance: its mesh's joints
        std::vector<std::vector<glm::mat4>> palettes; // per skin: the last setJointPalette
        std::vector<Skinning> skinnings;              // per skin: the last setSkinning
        std::vector<std::string> morphNames;          // the model's blend shapes at the last setMorphWeights
        std::vector<float> morphWeights;              // their weights then
        bool morphSet = false;                        // setMorphWeights was called
        bool placeholder = false;
        bool built = false;
        assets::AssetState builtState = assets::AssetState::Loading;
        std::uint32_t builtVersion = 0;
    };

    detail::SlotMap<ModelInstanceId, Placed> placed;
    std::vector<MeshId> retiredMeshes;
    std::vector<MaterialId> retiredMaterials;
    MeshId box;
    MaterialId loadingMaterial;
    MaterialId failedMaterial;
    std::vector<std::byte> checker = checkerPixels();
    std::vector<TextureAsset*> textures; // every cached one
    std::uint32_t texturesChanging = 0;
    std::uint32_t texturesReplaced = 0; // by the change of size that is going on, for its log line
    bool sizesAsked = false;            // by changeTextureSkipLevels(): worth that line
    // fitTextures()
    TextureFitStats fit;
    float fitWait = 0.0f, fitSince = 0.0f; // s to the next check, since the last one
    std::optional<glm::vec3> fitEye;       // at the last check
    struct Seen {
        float pixels, ahead, distance; // the most that one unit of its coordinates covers, now and soon; the nearest
        bool unmapped;
    };
    std::vector<Seen> seen; // per texture of the scene, kept for its memory
    assets::AssetRef<ModelAsset> none;
};

// ------------------------------------------------------------------ textures

namespace {
// How often a side can be halved that is `times` as long as needed, at most `most` times.
std::uint32_t spareLevels(float times, std::uint32_t most) {
    return times > 1.0f ? std::uint32_t(std::min(std::log2(times), float(most))) : 0u;
}
} // namespace

TextureAsset::TextureAsset(SceneAssets& owner, std::string_view path)
    : m_owner(owner), m_texture(owner.m_scene.addEmptyTexture()), m_wantedSkip(owner.textureSkip(path)),
      m_minSize(owner.m_settings.textureMinSize), m_support(owner.m_support) {
    const TextureFitSettings& fit = owner.m_settings.textureFit;
    if (fit.levels > 0 && !(fit.rule && fit.rule(path).by == TextureFitRule::By::Whole))
        m_fit = {fit.levels, fit.minSize, 0.0f};
    owner.m_impl->textures.push_back(this);
}

TextureAsset::~TextureAsset() { std::erase(m_owner.m_impl->textures, this); }

std::uint32_t TextureAsset::skipFor(const assets::TextureSource& source, std::uint32_t wanted, const Fit& fit) const {
    std::uint32_t levels = fit.levels;
    if (fit.pixels > 0.0f) levels = spareLevels(float(std::max(source.width, source.height)) / fit.pixels, fit.levels);
    return std::max(source.skipLevels(wanted, m_minSize), source.skipLevels(levels, fit.minSize));
}

void TextureAsset::begin() {
    m_jobSkip = m_wantedSkip;
    m_jobFit = m_fit;
}

Result<void> TextureAsset::decode(fs::Bytes bytes) {
    const auto start = std::chrono::steady_clock::now();
    Result<assets::PreparedTexture> prepared = assets::prepareTexture(
        bytes, m_support, [this](const assets::TextureSource& source) { return skipFor(source, m_jobSkip, m_jobFit); });
    if (!prepared) return Error{prepared.error()};
    m_pending = std::move(*prepared);
    m_pendingMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return {};
}

std::uint64_t TextureAsset::uploadBytes() const { return m_pending ? m_pending->image.data.size() : 0; }

Result<void> TextureAsset::finish() {
    if (!m_pending) return Error{"nothing decoded"};
    const assets::PreparedTexture prepared = std::move(*m_pending);
    m_pending.reset();
    const assets::TextureImage& image = prepared.image;
    if (Result<void> set = m_owner.m_scene.setTexture(m_texture, image, path()); !set) return set;
    m_width = image.width;
    m_height = image.height;
    m_mipLevels = image.mipLevels;
    if (!m_source.width) m_owner.m_impl->fitWait = 0.0f; // a new texture: the next fitTextures() looks at it
    m_source = prepared.source;
    m_skippedLevels = prepared.skippedLevels;
    m_format = image.format;
    m_gpuBytes = image.data.size();
    m_decodedOnCpu = prepared.decodedOnCpu;
    m_basis = prepared.basis;
    m_decodeMs = m_pendingMs;
    if (m_basis && m_decodedOnCpu) {
        const assets::TextureSupport& support = m_support;
        if (support.bc7 || support.astc4x4 || support.etc2) {
            log::info("assets",
                      "{}: Basis Universal file of {} x {} transcoded to RGBA8 (block formats need sides "
                      "that are multiples of 4)",
                      path(), image.width, image.height);
        } else if (!m_owner.m_loggedBasisRgba8) {
            m_owner.m_loggedBasisRgba8 = true;
            log::warning("assets",
                         "{}: the device samples none of BC7, ASTC 4x4 and ETC2: Basis Universal files are "
                         "transcoded to RGBA8 (4 times the memory; logged once)",
                         path());
        }
    }
    return {};
}

void TextureAsset::failed() {
    m_pending.reset();
    const std::vector<std::byte>& checker = m_owner.m_impl->checker;
    if (Result<void> set = m_owner.m_scene.setTexture(
            m_texture,
            TextureData{.width = 8, .height = 8, .pixels = checker, .mipmaps = false, .name = "missing texture"});
        set) {
        m_width = m_height = 8;
        m_mipLevels = 1;
        m_format = assets::PixelFormat::Rgba8Srgb;
        m_gpuBytes = checker.size();
    }
}

void TextureAsset::unload() {
    m_pending.reset();
    if (m_owner.m_scene.contains(m_texture)) m_owner.m_scene.removeTexture(m_texture);
    m_texture = {};
    m_gpuBytes = 0;
}

assets::AssetMemory TextureAsset::residentMemory() const { return {0, m_gpuBytes}; }

// ------------------------------------------------------------------ models

ModelAsset::ModelAsset(SceneAssets& owner) : m_owner(owner), m_wantedLod(owner.m_settings.modelLod) {}

std::uint32_t ModelAsset::triangles() const {
    std::uint32_t n = 0;
    for (const Part& part : m_parts) n += part.triangles;
    return n;
}

bool ModelAsset::requestLod(std::uint32_t level) {
    if (state() != assets::AssetState::Ready || reloading() || !m_lodCount) return false;
    level = std::min(level, m_lodCount - 1);
    if (level == m_lod) return false;
    m_wantedLod = level;
    m_owner.manager().reload(id());
    return reloading();
}

Result<void> ModelAsset::decode(fs::Bytes bytes) {
    Result<assets::ModelData> model = assets::readModel(bytes);
    if (!model) return Error{model.error()};
    if (model->meshes.empty()) return Error{"the model has no meshes"};
    Pending pending;
    pending.materials = std::move(model->materials);
    pending.skins = std::move(model->skins);
    pending.boundsMin = model->boundsMin;
    pending.boundsMax = model->boundsMax;
    const auto& paths = m_owner.settings().clusterLodModels;
    const bool adaptive = m_owner.settings().clusterAllRigidModels || std::ranges::find(paths, path()) != paths.end();
    for (assets::ModelMesh& mesh : model->meshes) {
        const auto lodCount = std::uint32_t(mesh.lods.size());
        const std::uint32_t lod = std::min(m_wantedLod, lodCount - 1);
        pending.lod = std::max(pending.lod, lod);
        pending.lodCount = std::max(pending.lodCount, lodCount);
        const assets::ModelLod& range = mesh.lods[lod];
        // Only the vertices this LOD uses, in the order it first uses them.
        std::vector<std::uint32_t> remap(mesh.vertices.size(), ~0u);
        PendingMesh out;
        out.name = std::move(mesh.name);
        out.material = mesh.material;
        out.skin = mesh.skin;
        out.indices.reserve(range.indexCount);
        std::vector<std::uint32_t> source;
        for (std::uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount; ++i) {
            std::uint32_t& mapped = remap[mesh.indices[i]];
            if (mapped == ~0u) {
                mapped = std::uint32_t(out.vertices.size());
                source.push_back(mesh.indices[i]);
                const assets::ModelVertex& v = mesh.vertices[mesh.indices[i]];
                out.vertices.push_back({v.position, v.normal, v.uv, v.color, v.tangent});
                if (mesh.skin >= 0) {
                    const assets::ModelSkinVertex& w = mesh.skinning[mesh.indices[i]];
                    out.skinning.push_back({{w.joints[0], w.joints[1], w.joints[2], w.joints[3]},
                                            {w.weights[0], w.weights[1], w.weights[2], w.weights[3]}});
                }
            }
            out.indices.push_back(mapped);
        }
        if (out.indices.empty()) continue;
        out.morphs.reserve(mesh.morphTargets.size() * source.size());
        for (const assets::ModelMorphTarget& target : mesh.morphTargets) {
            for (const std::uint32_t v : source) {
                const assets::ModelMorphVertex& m = target.offsets[v];
                out.morphs.push_back({m.position, m.normal, m.tangent});
            }
            const auto known = std::ranges::find(pending.morphTargets, target.name);
            out.morphTargets.push_back(std::uint32_t(known - pending.morphTargets.begin()));
            out.morphDefaults.push_back(target.weight);
            if (known == pending.morphTargets.end()) {
                pending.morphTargets.push_back(target.name);
                pending.morphDefaults.push_back(target.weight);
            }
        }
        const bool rigid = mesh.skin < 0 && mesh.morphTargets.empty();
        const bool compact = m_owner.scene().compactVertices();
        if (adaptive && rigid && pending.materials[mesh.material].alphaMode == assets::AlphaMode::Opaque)
            out.clusters = detail::buildClusterLod(out.vertices, out.indices, compact);
        // Without a hierarchy: a tree with no nodes carries the packed vertices.
        if (compact && rigid && !out.clusters)
            if (auto packed = detail::packVertices(out.vertices); !packed.empty()) {
                out.clusters = std::make_shared<detail::ClusterTree>();
                out.clusters->compact = std::move(packed);
                out.clusters->indices = out.indices;
            }
        pending.meshes.push_back(std::move(out));
    }
    if (pending.meshes.empty()) return Error{"the model's level of detail has no triangles"};
    m_pending = std::move(pending);
    return {};
}

std::uint64_t ModelAsset::uploadBytes() const {
    if (!m_pending) return 0;
    std::uint64_t bytes = 0;
    for (const PendingMesh& mesh : m_pending->meshes)
        bytes += mesh.vertices.size() * (mesh.clusters ? mesh.clusters->stride() : sizeof(Vertex)) +
                 (mesh.clusters ? mesh.clusters->uploadBytes() : mesh.indices.size() * sizeof(std::uint32_t)) +
                 mesh.skinning.size() * sizeof(SkinVertex) + mesh.morphs.size() * 3 * sizeof(glm::vec4);
    return bytes;
}

Result<void> ModelAsset::finish() {
    if (!m_pending) return Error{"nothing decoded"};
    Pending pending = std::move(*m_pending);
    m_pending.reset();
    Scene& scene = m_owner.m_scene;

    // The textures load on their own (the same paths as before a reload: cached, not loaded again).
    std::vector<assets::AssetRef<TextureAsset>> textures;
    const auto texture = [&](const std::string& texturePath) -> TextureId {
        if (texturePath.empty()) return {};
        assets::AssetRef<TextureAsset> ref = m_owner.loadTexture(texturePath, priority());
        const TextureId id = ref ? ref->texture() : TextureId{};
        textures.push_back(std::move(ref));
        return id;
    };
    std::vector<MaterialId> materials;
    for (const assets::ModelMaterial& m : pending.materials) {
        MaterialDesc desc;
        desc.baseColor = m.baseColor;
        desc.emissive = m.emissive;
        desc.roughness = m.roughness;
        desc.metallic = m.metallic;
        desc.alphaCutoff = m.alphaMode == assets::AlphaMode::Mask ? std::max(m.alphaCutoff, 1e-3f) : 0.0f;
        desc.blend = m.alphaMode == assets::AlphaMode::Blend ? BlendMode::AlphaBlend : BlendMode::Opaque;
        desc.doubleSided = m.doubleSided;
        desc.clearCoat = m.clearCoat;
        if (m.clearCoat > 0.0f) desc.clearCoatRoughness = m.clearCoatRoughness;
        desc.textures[0] = texture(m.baseColorTexture);
        desc.textures[1] = texture(m.metallicRoughnessTexture);
        desc.textures[2] = texture(m.normalTexture);
        desc.textures[3] = texture(m.emissiveTexture);
        desc.name = m.name;
        if (m_owner.m_settings.configureMaterial) m_owner.m_settings.configureMaterial(path(), desc);
        materials.push_back(scene.addMaterial(desc));
    }
    std::vector<Part> parts;
    std::uint64_t gpuBytes = 0;
    std::uint64_t clusterBytes = 0;
    for (const PendingMesh& mesh : pending.meshes) {
        if (mesh.clusters) clusterBytes += mesh.clusters->nodes.capacity() * sizeof(detail::ClusterNode);
        const auto joints =
            mesh.skin >= 0 ? std::uint32_t(pending.skins[std::size_t(mesh.skin)].joints.size()) : std::uint32_t(0);
        Result<MeshId> id = scene.addMeshImpl({.vertices = mesh.vertices,
                                               .indices = mesh.indices,
                                               .name = mesh.name.empty() ? path() : mesh.name,
                                               .skin = mesh.skinning,
                                               .jointCount = joints,
                                               .morphs = mesh.morphs,
                                               .morphTargetCount = std::uint32_t(mesh.morphTargets.size())},
                                              mesh.clusters.get());
        if (!id) {
            for (const Part& part : parts) scene.removeMesh(part.mesh);
            for (MaterialId material : materials) scene.removeMaterial(material);
            return Error{id.error()};
        }
        parts.push_back({*id, materials[mesh.material], std::uint32_t(mesh.indices.size() / 3), mesh.skin,
                         mesh.morphTargets, mesh.morphDefaults});
        gpuBytes += mesh.vertices.size() * (mesh.clusters ? mesh.clusters->stride() : sizeof(Vertex)) +
                    (mesh.clusters ? mesh.clusters->uploadBytes() : mesh.indices.size() * sizeof(std::uint32_t)) +
                    mesh.skinning.size() * sizeof(SkinVertex) + mesh.morphs.size() * 3 * sizeof(glm::vec4);
    }

    retireParts();
    m_parts = std::move(parts);
    m_skins = std::move(pending.skins);
    m_morphTargets = std::move(pending.morphTargets);
    m_morphDefaults = std::move(pending.morphDefaults);
    m_materials = std::move(materials);
    m_textures = std::move(textures);
    m_boundsMin = pending.boundsMin;
    m_boundsMax = pending.boundsMax;
    m_lod = pending.lod;
    m_lodCount = pending.lodCount;
    m_gpuBytes = gpuBytes;
    m_clusterBytes = clusterBytes;
    return {};
}

void ModelAsset::retireParts() {
    for (const Part& part : m_parts) m_owner.retire(part.mesh, {});
    for (MaterialId material : m_materials) m_owner.retire({}, material);
    m_parts.clear();
    m_skins.clear();
    m_morphTargets.clear();
    m_morphDefaults.clear();
    m_materials.clear();
}

void ModelAsset::unload() {
    m_pending.reset();
    retireParts();
    m_textures.clear();
    m_gpuBytes = m_clusterBytes = 0;
}

assets::AssetMemory ModelAsset::residentMemory() const { return {m_clusterBytes, m_gpuBytes}; }

// ------------------------------------------------------------------ SceneAssets

SceneAssets::SceneAssets(Scene& scene, assets::AssetManager& manager, const SceneAssetsSettings& settings)
    : m_scene(scene), m_manager(manager), m_settings(settings), m_impl(std::make_unique<Impl>()) {
    const gpu::Caps& caps = scene.device().caps();
    m_support = {.bc7 = caps.bcTextures, .astc4x4 = caps.astcTextures, .etc2 = caps.etc2Textures};
    const MeshData box = boxMesh(glm::vec3(0.5f));
    if (Result<MeshId> mesh = scene.addMesh(box.desc("asset placeholder")); mesh)
        m_impl->box = *mesh;
    else
        log::error("assets", "placeholder box: {}", mesh.error());
    m_impl->loadingMaterial =
        scene.addMaterial({.baseColor = glm::vec4(0.55f, 0.57f, 0.6f, 1.0f), .roughness = 0.8f, .name = "loading"});
    m_impl->failedMaterial = scene.addMaterial({.baseColor = glm::vec4(0.9f, 0.0f, 0.9f, 1.0f),
                                                .emissive = glm::vec3(0.25f, 0.0f, 0.25f),
                                                .roughness = 0.6f,
                                                .name = "missing"});
    manager.registerType<TextureAsset>(
        "texture",
        [this](std::string_view path) { return std::unique_ptr<TextureAsset>(new TextureAsset(*this, path)); },
        settings.textureBudget);
    manager.registerType<ModelAsset>(
        "model", [this](std::string_view) { return std::unique_ptr<ModelAsset>(new ModelAsset(*this)); },
        settings.modelBudget);
    const auto basisTarget = [this](assets::BasisCodec codec) {
        return assets::pixelFormatInfo(assets::basisTarget({.codec = codec, .width = 4, .height = 4}, m_support)).name;
    };
    log::info("assets", "scene assets: BC7 {}, ASTC {}, ETC2 {}; Basis Universal UASTC to {}, ETC1S to {}",
              m_support.bc7 ? "sampled" : "decoded to RGBA8 on load", m_support.astc4x4 ? "sampled" : "not supported",
              m_support.etc2 ? "sampled" : "not supported", basisTarget(assets::BasisCodec::Uastc),
              basisTarget(assets::BasisCodec::Etc1s));
}

SceneAssets::~SceneAssets() {
    for (std::uint32_t i = 0; i < m_impl->placed.capacity(); ++i)
        if (m_impl->placed.slot(i)) removeModel(m_impl->placed.idOf(i));
    // Models first: they hold their textures.
    m_manager.unregisterType<ModelAsset>();
    m_manager.unregisterType<TextureAsset>();
    update();
    if (m_impl->box && m_scene.meshUsers(m_impl->box) == 0) m_scene.removeMesh(m_impl->box);
    for (MaterialId material : {m_impl->loadingMaterial, m_impl->failedMaterial})
        if (m_scene.materialUsers(material) == 0) m_scene.removeMaterial(material);
}

gpu::Device& SceneAssets::device() { return m_scene.device(); }

assets::AssetRef<TextureAsset> SceneAssets::loadTexture(std::string_view path, float priority) {
    return m_manager.load<TextureAsset>(path, priority);
}

assets::AssetRef<ModelAsset> SceneAssets::loadModel(std::string_view path, float priority) {
    return m_manager.load<ModelAsset>(path, priority);
}

std::uint32_t SceneAssets::textureSkip(std::string_view path) const {
    const std::uint32_t levels = m_settings.textureSkipLevels;
    return levels > 0 && m_settings.textureSkipLimit ? std::min(levels, m_settings.textureSkipLimit(path)) : levels;
}

void SceneAssets::changeTextureSkipLevels(std::uint32_t levels) {
    m_settings.textureSkipLevels = levels;
    m_impl->sizesAsked = true;
    for (TextureAsset* texture : m_impl->textures) {
        const std::uint32_t wanted = textureSkip(texture->path());
        if (wanted == texture->m_wantedSkip) continue;
        texture->m_wantedSkip = wanted;
        texture->m_changing = true;
        texture->m_asked = false;
    }
    updateTextureSizes();
}

const TextureFitStats& SceneAssets::textureFit() const { return m_impl->fit; }

void SceneAssets::changeTextureFit(std::uint32_t levels) {
    if (levels == m_settings.textureFit.levels) return;
    m_settings.textureFit.levels = levels;
    m_impl->fitWait = 0.0f;
    if (levels > 0) return; // the next fitTextures() finds the sizes
    m_impl->fit = {};
    for (TextureAsset* texture : m_impl->textures) texture->fit({});
    updateTextureSizes();
}

void TextureAsset::fit(const Fit& fit) {
    if (fit == m_fit) return;
    m_fit = fit;
    // One that is loading takes the latest request when its job starts, or is looked at again when it is there.
    if (m_source.width && target() == m_skippedLevels && !reloading()) return;
    m_changing = true;
    m_asked = false;
}

void SceneAssets::fitTextures(const TextureView& view) {
    const TextureFitSettings& fit = m_settings.textureFit;
    if (fit.levels == 0) return;
    Impl& impl = *m_impl;
    impl.fitWait -= view.seconds;
    impl.fitSince += view.seconds;
    if (impl.fitWait > 0.0f) return;
    const auto start = std::chrono::steady_clock::now();
    // How much closer the camera may be when a texture asked for now has arrived. A cut to another place is no motion.
    constexpr float kFastest = 340.0f; // m/s
    const float moved = impl.fitEye ? glm::distance(view.eye, *impl.fitEye) : 0.0f;
    const float speed = moved / std::max(impl.fitSince, 1e-3f);
    const float lead = speed < kFastest ? speed * fit.lead : 0.0f;
    impl.fitEye = view.eye;
    impl.fitWait = fit.interval;
    impl.fitSince = 0.0f;

    // Every instance counts, in any direction and hidden or not: the camera turns faster than a texture loads.
    const detail::SceneImpl& scene = *m_scene.m_impl;
    const float pixelsAtOne = 0.5f * float(std::max(view.height, 1u)) / std::tan(0.5f * std::max(view.fovY, 1e-3f));
    impl.seen.assign(scene.textures.capacity(), {0.0f, 0.0f, 1e9f, false});
    for (std::uint32_t i = 0; i < scene.instances.capacity(); ++i) {
        const detail::InstanceEntry* instance = scene.instances.slot(i);
        if (!instance) continue;
        const detail::MeshEntry* mesh = scene.meshes.get(instance->desc.mesh);
        const detail::MaterialEntry* material = scene.materials.get(instance->desc.material);
        if (!mesh || !material) continue;
        if (std::ranges::none_of(material->desc.textures, [&](TextureId id) { return scene.textures.get(id); }))
            continue;
        const glm::mat4& m = instance->desc.transform;
        const float scale = std::max({glm::length(m[0]), glm::length(m[1]), glm::length(m[2]), 1e-6f});
        const float reach = scale * std::max(mesh->radius, instance->radius);
        float distance = glm::distance(view.eye, glm::vec3(m * glm::vec4(mesh->center, 1.0f))) - reach;
        if (distance < 2.0f * reach && !mesh->jointCount) { // large things are close at one end only: their box
            const glm::vec3 p = glm::vec3(glm::inverse(m) * glm::vec4(view.eye, 1.0f)) - mesh->center;
            distance = scale * glm::length(p - glm::clamp(p, -mesh->halfExtent, mesh->halfExtent));
        }
        const float unit = pixelsAtOne * scale / std::max(mesh->uvPerMetre, 1e-9f);
        const float pixels = unit / std::max(distance, 0.3f), ahead = unit / std::max(distance - lead, 0.3f);
        for (const TextureId id : material->desc.textures) {
            if (!scene.textures.get(id)) continue;
            Impl::Seen& seen = impl.seen[id.index];
            seen.pixels = std::max(seen.pixels, pixels);
            seen.ahead = std::max(seen.ahead, ahead);
            seen.distance = std::min(seen.distance, distance);
            seen.unmapped |= !(mesh->uvPerMetre > 0.0f);
        }
    }

    TextureFitStats stats;
    for (TextureAsset* texture : impl.textures) {
        if (!m_scene.contains(texture->m_texture)) continue;
        const TextureFitRule rule = fit.rule ? fit.rule(texture->path()) : TextureFitRule{};
        const Impl::Seen& seen = impl.seen[texture->m_texture.index];
        const bool known = texture->m_source.width > 0;
        const float size = float(std::max(texture->m_source.width, texture->m_source.height));
        const bool always = rule.by == TextureFitRule::By::Whole;
        const bool byDistance = seen.unmapped || rule.by == TextureFitRule::By::Distance;
        // How many times larger than needed the whole texture is, with and without the way ahead.
        const auto spare = [&](float margin, bool now) {
            if (always) return 0.0f;
            if (byDistance)
                return 2.0f * std::max(seen.distance - (now ? 0.0f : lead), 0.0f) * margin / fit.wholeWithin;
            return size * margin / std::max((now ? seen.pixels : seen.ahead) * rule.stretch * fit.margin, 1e-3f);
        };
        if (!known) {
            // Its size follows from the pixels once the file is read. By distance the levels do not depend on it.
            const float pixels = always || byDistance ? 0.0f : seen.ahead * rule.stretch * fit.margin;
            const std::uint32_t levels =
                always || byDistance ? spareLevels(spare(1.0f, false), fit.levels) : fit.levels;
            texture->fit({levels, fit.minSize, pixels});
            continue;
        }
        // Between the two bounds a texture stays as it is: a slow drift to and fro does not load it again and again.
        const std::uint32_t was = texture->m_fit.pixels > 0.0f ? texture->m_skippedLevels : texture->m_fit.levels;
        const std::uint32_t levels = std::clamp(was, spareLevels(spare(1.0f / 1.5f, false), fit.levels),
                                                spareLevels(spare(1.0f, false), fit.levels));
        texture->fit({levels, fit.minSize, 0.0f});
        if (texture->state() != assets::AssetState::Ready) continue;
        ++stats.textures;
        stats.smaller += texture->m_skippedLevels > 0;
        stats.bytes += texture->m_gpuBytes;
        stats.wholeBytes += texture->m_gpuBytes << (2 * texture->m_skippedLevels);
        const std::uint32_t needed =
            texture->skipFor(texture->m_source, texture->m_wantedSkip,
                             {spareLevels(spare(fit.margin, true), fit.levels), fit.minSize, 0.0f});
        stats.tooCoarse += texture->m_skippedLevels > needed;
    }
    updateTextureSizes();
    stats.cpuMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
    impl.fit = stats;
}

std::uint32_t SceneAssets::texturesChanging() const { return m_impl->texturesChanging; }

void SceneAssets::updateTextureSizes() {
    const std::uint32_t before = m_impl->texturesChanging;
    std::uint32_t changing = 0;
    // Decoded pixels wait in memory for their upload: only a few textures are asked for at a time.
    const auto atOnce = std::uint32_t(std::max(m_manager.settings().maxLoadsInFlight, 1));
    std::uint32_t reloading = 0;
    for (const TextureAsset* texture : m_impl->textures) reloading += texture->reloading() ? 1u : 0u;
    // What is too coarse goes before what only gives memory back.
    std::ranges::stable_partition(
        m_impl->textures, [](const TextureAsset* t) { return t->m_changing && t->target() < t->m_skippedLevels; });
    for (TextureAsset* texture : m_impl->textures) {
        if (!texture->m_changing) continue;
        // A load or reload under way: it uses the latest request if its job has not started, else this waits for it.
        if (texture->state() == assets::AssetState::Loading || texture->reloading()) {
            ++changing;
            continue;
        }
        const bool resident = texture->m_skippedLevels == texture->target();
        const bool failed =
            texture->state() == assets::AssetState::Failed ||
            (texture->m_asked && texture->m_jobSkip == texture->m_wantedSkip && texture->m_jobFit == texture->m_fit);
        if (resident || failed) {
            if (texture->m_asked && resident) ++m_impl->texturesReplaced;
            texture->m_changing = false;
            continue;
        }
        ++changing;
        if (reloading >= atOnce) continue;
        texture->m_asked = true;
        m_manager.reload(texture->id(), true);
        ++reloading;
    }
    m_impl->texturesChanging = changing;
    if (before == 0 || changing > 0) return;
    if (std::exchange(m_impl->sizesAsked, false)) {
        std::uint64_t bytes = 0;
        for (const TextureAsset* texture : m_impl->textures) bytes += texture->m_gpuBytes;
        log::info("assets", "texture sizes changed: {} largest levels left out, {} textures replaced, {} hold {} MiB",
                  m_settings.textureSkipLevels, m_impl->texturesReplaced, m_impl->textures.size(), bytes >> 20);
    }
    m_impl->texturesReplaced = 0;
}

namespace {

glm::mat4 placeholderTransform(const glm::mat4& transform) {
    return transform * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.5f, 0.0f));
}

// A part's blend shape weights: what setMorphWeights gave for their names, else the file's defaults.
std::vector<float> partWeights(const ModelAsset& model, const ModelAsset::Part& part,
                               std::span<const std::string> names, std::span<const float> weights, bool set) {
    if (!set) return part.morphDefaults;
    std::vector<float> out;
    out.reserve(part.morphs.size());
    for (const std::uint32_t m : part.morphs) {
        const auto i = std::size_t(std::ranges::find(names, model.morphTargets()[m]) - names.begin());
        out.push_back(i < weights.size() ? weights[i] : 0.0f);
    }
    return out;
}

} // namespace

ModelInstanceId SceneAssets::addModel(assets::AssetRef<ModelAsset> model, const glm::mat4& transform, bool visible) {
    QUENCH_ASSERT(model, "addModel without a model");
    Impl::Placed placed;
    placed.model = std::move(model);
    placed.transform = transform;
    placed.visible = visible;
    const ModelInstanceId id = m_impl->placed.add(std::move(placed));
    update();
    return id;
}

void SceneAssets::setTransform(ModelInstanceId instance, const glm::mat4& transform, bool teleport) {
    Impl::Placed* placed = m_impl->placed.get(instance);
    QUENCH_ASSERT(placed, "setTransform: stale or null model instance");
    if (!placed) return;
    placed->transform = transform;
    const glm::mat4 world = placed->placeholder ? placeholderTransform(transform) : transform;
    for (InstanceId id : placed->instances) m_scene.setTransform(id, world, teleport);
}

void SceneAssets::setVisible(ModelInstanceId instance, bool visible) {
    Impl::Placed* placed = m_impl->placed.get(instance);
    QUENCH_ASSERT(placed, "setVisible: stale or null model instance");
    if (!placed) return;
    placed->visible = visible;
    for (InstanceId id : placed->instances) m_scene.setVisible(id, visible);
}

void SceneAssets::setCastsShadows(ModelInstanceId instance, bool castsShadows) {
    Impl::Placed* placed = m_impl->placed.get(instance);
    QUENCH_ASSERT(placed, "setCastsShadows: stale or null model instance");
    if (!placed) return;
    placed->castsShadows = castsShadows;
    for (InstanceId id : placed->instances) m_scene.setCastsShadows(id, castsShadows);
}

void SceneAssets::setWaterBed(ModelInstanceId instance, bool waterBed) {
    Impl::Placed* placed = m_impl->placed.get(instance);
    QUENCH_ASSERT(placed, "setWaterBed: stale or null model instance");
    if (!placed) return;
    placed->waterBed = waterBed;
    for (InstanceId id : placed->instances) m_scene.setWaterBed(id, waterBed);
}

void SceneAssets::setInstanceColor(ModelInstanceId instance, const glm::vec4& color, const glm::vec4& custom) {
    Impl::Placed* placed = m_impl->placed.get(instance);
    QUENCH_ASSERT(placed, "setInstanceColor: stale or null model instance");
    if (!placed) return;
    placed->color = color;
    placed->custom = custom;
    if (placed->placeholder) return;
    for (InstanceId id : placed->instances) m_scene.setInstanceColor(id, color, custom);
}

void SceneAssets::setJointPalette(ModelInstanceId instance, int skin, std::span<const glm::mat4> palette,
                                  bool teleport) {
    Impl::Placed* placed = m_impl->placed.get(instance);
    QUENCH_ASSERT(placed && skin >= 0, "setJointPalette: stale or null model instance, or a negative skin");
    if (!placed || skin < 0) return;
    if (placed->palettes.size() <= std::size_t(skin)) placed->palettes.resize(std::size_t(skin) + 1);
    placed->palettes[std::size_t(skin)].assign(palette.begin(), palette.end());
    for (std::size_t i = 0; i < placed->instances.size(); ++i)
        if (placed->instanceSkins[i] == skin && placed->instanceJoints[i] == palette.size())
            m_scene.setJointPalette(placed->instances[i], palette, teleport);
}

void SceneAssets::setSkinning(ModelInstanceId instance, int skin, Skinning skinning) {
    Impl::Placed* placed = m_impl->placed.get(instance);
    QUENCH_ASSERT(placed && skin >= 0, "setSkinning: stale or null model instance, or a negative skin");
    if (!placed || skin < 0) return;
    if (placed->skinnings.size() <= std::size_t(skin)) placed->skinnings.resize(std::size_t(skin) + 1);
    placed->skinnings[std::size_t(skin)] = skinning;
    for (std::size_t i = 0; i < placed->instances.size(); ++i)
        if (placed->instanceSkins[i] == skin) m_scene.setSkinning(placed->instances[i], skinning);
}

void SceneAssets::setMorphWeights(ModelInstanceId instance, std::span<const float> weights) {
    Impl::Placed* placed = m_impl->placed.get(instance);
    QUENCH_ASSERT(placed, "setMorphWeights: stale or null model instance");
    if (!placed) return;
    const ModelAsset& model = *placed->model;
    if (model.morphTargets().empty()) return;
    placed->morphNames.assign(model.morphTargets().begin(), model.morphTargets().end());
    placed->morphWeights.assign(weights.begin(),
                                weights.begin() + std::ptrdiff_t(std::min(weights.size(), placed->morphNames.size())));
    placed->morphSet = true;
    if (placed->placeholder) return;
    for (std::size_t i = 0; i < placed->instances.size() && i < model.parts().size(); ++i)
        if (const ModelAsset::Part& part = model.parts()[i]; !part.morphs.empty())
            m_scene.setMorphWeights(placed->instances[i],
                                    partWeights(model, part, placed->morphNames, placed->morphWeights, true));
}

void SceneAssets::removeModel(ModelInstanceId instance) {
    Impl::Placed* placed = m_impl->placed.get(instance);
    QUENCH_ASSERT(placed, "removeModel: stale or null model instance");
    if (!placed) return;
    for (InstanceId id : placed->instances) m_scene.removeInstance(id);
    m_impl->placed.remove(instance);
}

const assets::AssetRef<ModelAsset>& SceneAssets::model(ModelInstanceId instance) const {
    const Impl::Placed* placed = m_impl->placed.get(instance);
    return placed ? placed->model : m_impl->none;
}

std::uint32_t SceneAssets::modelInstanceCount() const { return m_impl->placed.size(); }

void SceneAssets::retire(MeshId mesh, MaterialId material) {
    if (mesh) m_impl->retiredMeshes.push_back(mesh);
    if (material) m_impl->retiredMaterials.push_back(material);
}

void SceneAssets::update() {
    if (m_impl->texturesChanging > 0) updateTextureSizes();
    for (std::uint32_t i = 0; i < m_impl->placed.capacity(); ++i) {
        Impl::Placed* placed = m_impl->placed.slot(i);
        if (!placed) continue;
        const ModelAsset& model = *placed->model;
        if (placed->built && placed->builtState == model.state() && placed->builtVersion == model.version()) continue;
        for (InstanceId id : placed->instances) m_scene.removeInstance(id);
        placed->instances.clear();
        placed->instanceSkins.clear();
        placed->instanceJoints.clear();
        placed->placeholder = model.parts().empty();
        if (placed->placeholder) {
            if (m_impl->box) {
                const MaterialId material =
                    model.state() == assets::AssetState::Failed ? m_impl->failedMaterial : m_impl->loadingMaterial;
                placed->instances.push_back(m_scene.addInstance({.mesh = m_impl->box,
                                                                 .material = material,
                                                                 .transform = placeholderTransform(placed->transform),
                                                                 .visible = placed->visible,
                                                                 .castsShadows = placed->castsShadows}));
                placed->instanceSkins.push_back(-1);
                placed->instanceJoints.push_back(0);
            }
        } else {
            m_impl->fitWait = 0.0f; // the next fitTextures() finds what it shows
            for (const ModelAsset::Part& part : model.parts()) {
                const bool known = part.skin >= 0 && std::size_t(part.skin) < placed->skinnings.size();
                const InstanceId id = m_scene.addInstance(
                    {.mesh = part.mesh,
                     .material = part.material,
                     .transform = placed->transform,
                     .color = placed->color,
                     .custom = placed->custom,
                     .visible = placed->visible,
                     .castsShadows = placed->castsShadows,
                     .skinning = known ? placed->skinnings[std::size_t(part.skin)] : Skinning::Linear,
                     .waterBed = placed->waterBed});
                placed->instances.push_back(id);
                const std::uint32_t joints = m_scene.jointCount(part.mesh);
                placed->instanceSkins.push_back(part.skin);
                placed->instanceJoints.push_back(joints);
                if (part.skin >= 0 && std::size_t(part.skin) < placed->palettes.size()) {
                    const std::vector<glm::mat4>& palette = placed->palettes[std::size_t(part.skin)];
                    if (!palette.empty() && palette.size() == joints) m_scene.setJointPalette(id, palette, true);
                }
                if (!part.morphs.empty())
                    m_scene.setMorphWeights(
                        id, partWeights(model, part, placed->morphNames, placed->morphWeights, placed->morphSet));
            }
        }
        placed->built = true;
        placed->builtState = model.state();
        placed->builtVersion = model.version();
    }
    std::erase_if(m_impl->retiredMeshes, [this](MeshId mesh) {
        if (!m_scene.contains(mesh)) return true;
        if (m_scene.meshUsers(mesh) != 0) return false;
        m_scene.removeMesh(mesh);
        return true;
    });
    std::erase_if(m_impl->retiredMaterials, [this](MaterialId material) {
        if (!m_scene.contains(material)) return true;
        if (m_scene.materialUsers(material) != 0) return false;
        m_scene.removeMaterial(material);
        return true;
    });
}

} // namespace quench::render
