#pragma once

#include <quench/assets/Model.h>
#include <quench/core/FileSystem.h>
#include <quench/render/Scene.h>

#include <array>
#include <map>
#include <string>
#include <vector>

namespace demo {

// Saltwind keeps each stem and its crown on the same ground pivot.
// Materials can change at every level, including the shoot atlas at range.
struct WaterTrees {
    struct Part {
        quench::render::MeshId mesh{};
        quench::render::MaterialId material{};
    };
    struct Level {
        Part stem, crown;
        float height = 0;
    };
    using Tree = std::array<Level, 3>;
    std::vector<Tree> coconuts, fans, woods;

    quench::Result<void> load(quench::render::Scene& scene, quench::render::SurfaceId plants, auto scan) {
        using namespace quench;
        using namespace quench::render;
        auto file = fs::readAsset("vegetation/groves.qmodel");
        if (!file) return Error{file.error()};
        auto model = assets::readModel(*file);
        if (!model) return Error{model.error()};
        std::map<std::string, Tree> trees;
        std::map<std::string, TextureId> maps;
        const auto texture = [&](const std::string& path) {
            if (path.empty()) return TextureId{};
            auto [it, inserted] = maps.try_emplace(path);
            if (inserted) it->second = scan(path.c_str());
            return it->second;
        };
        for (const auto& mesh : model->meshes) {
            const auto& mat = model->materials[mesh.material];
            const auto split = mat.name.find('/');
            if (split == std::string::npos || mesh.lods.empty()) return Error{"Invalid Saltwind tree mesh"};
            auto& tree = trees[mat.name.substr(0, split)];
            const auto tag = mat.name.substr(split, 6);
            const int index = tag == "/lod1/" ? 0 : tag == "/lod2/" ? 1 : tag == "/lod3/" ? 2 : -1;
            if (index < 0) return Error{"Unknown Saltwind level " + mat.name};
            const bool leaf = mat.name.ends_with("/crown");
            auto& level = tree[index];
            auto& part = leaf ? level.crown : level.stem;
            if (leaf) level.height = mesh.boundsMax.y;
            std::vector<Vertex> vertices;
            vertices.reserve(mesh.vertices.size());
            for (const auto& v : mesh.vertices) vertices.push_back({v.position, v.normal, v.uv, v.color, v.tangent});
            const auto& lod = mesh.lods.front();
            MeshDesc desc{vertices, std::span(mesh.indices).subspan(lod.firstIndex, lod.indexCount), mat.name};
            desc.computeDeformation = true;
            auto id = scene.addMesh(desc);
            if (!id) return Error{id.error()};
            part.mesh = *id;
            part.material =
                scene.addMaterial({.surface = plants,
                                   .baseColor = mat.baseColor,
                                   .roughness = mat.roughness,
                                   .metallic = mat.metallic,
                                   .alphaCutoff = mat.alphaMode == assets::AlphaMode::Mask ? mat.alphaCutoff : 0.f,
                                   .doubleSided = mat.doubleSided,
                                   .textures = {texture(mat.baseColorTexture), texture(mat.metallicRoughnessTexture),
                                                texture(mat.normalTexture)},
                                   .params = {glm::vec4(leaf ? .5f : 0.f, 0, 0, 0)},
                                   .name = mat.name});
        }
        for (const auto& [name, tree] : trees) {
            for (const auto& level : tree)
                if (!level.stem.mesh || !level.crown.mesh || level.height <= 0)
                    return Error{"Missing Saltwind tree part in " + name};
            // Only bark can reuse the distant geometry with its current material.
            for (int i = 0; i < 2; ++i) { scene.setShadowMesh(tree[i].stem.mesh, tree[2].stem.mesh, .028f); }
            if (name.starts_with("fan-palm-"))
                fans.push_back(tree);
            else if (name.starts_with("coconut-palm-"))
                coconuts.push_back(tree);
            else if (name.starts_with("island-tree-"))
                woods.push_back(tree);
            else
                return Error{"Unknown Saltwind tree " + name};
        }
        if (woods.empty() || coconuts.empty() || fans.empty()) return Error{"Incomplete Saltwind vegetation pack"};
        return {};
    }
};

} // namespace demo
