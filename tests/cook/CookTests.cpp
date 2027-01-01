// quench_cook's library: textures (mips, BC7, ASTC 4x4, the RGBA8 fallback, KTX2 pass-through), models (the demo's
// glTF and GLB sources), skeletons, clips and skinned models (a small glTF written by the test), retargeting (small
// skeletons in memory, and the demo's mannequin's walk on its strider), and that the output does not depend on the
// number of threads.

#include "Test.h"

#include "../assets/BasisTestImages.h"
#include "Cook.h"

#include <quench/animation/AnimationSystem.h>
#include <quench/assets/AssetManager.h>
#include <quench/assets/Model.h>
#include <quench/assets/Texture.h>
#include <quench/core/FileSystem.h>
#include <quench/core/Jobs.h>
#include <quench/navigation/NavQuery.h>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

using namespace quench;
using namespace quench::cook;

namespace {

const std::filesystem::path kDemoSources = std::filesystem::path(QUENCH_TEST_SOURCE_DIR) / "examples/demo/assets_src";

std::vector<std::uint8_t> readFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// Smooth gradients with a few hard edges, opaque.
Image testImage(std::uint32_t width, std::uint32_t height) {
    Image image{width, height, {}};
    for (std::uint32_t y = 0; y < height; ++y)
        for (std::uint32_t x = 0; x < width; ++x) {
            const bool stripe = (x / 8 + y / 8) % 2 == 0;
            image.rgba.insert(image.rgba.end(),
                              {std::uint8_t(x * 255 / std::max(width - 1, 1u)),
                               std::uint8_t(y * 255 / std::max(height - 1, 1u)), std::uint8_t(stripe ? 200 : 40), 255});
        }
    return image;
}

std::vector<std::uint8_t> modelBytes(const assets::ModelData& model) {
    Result<std::vector<std::uint8_t>> bytes = assets::writeModel(model);
    CHECK(bytes, "writeModel: %s", bytes ? "" : bytes.error().c_str());
    return bytes ? *bytes : std::vector<std::uint8_t>{};
}

// Peak signal to noise ratio of two RGBA8 images over all four channels, in dB (99 when they are the same).
double psnr(std::span<const std::uint8_t> a, std::span<const std::uint8_t> b) {
    if (a.size() != b.size() || a.empty()) return 0.0;
    double sum = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const double d = double(a[i]) - double(b[i]);
        sum += d * d;
    }
    return sum == 0.0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / (sum / double(a.size())));
}

} // namespace

QUENCH_TEST(cook_bc7_matches_the_source) {
    JobSystem jobs;
    const Image image = testImage(64, 32);
    Result<assets::TextureImage> cooked = cookImage(image, {.format = TextureFormat::Bc7, .srgb = false}, jobs);
    REQUIRE(cooked, "%s", cooked.error().c_str());
    CHECK(cooked->format == assets::PixelFormat::Bc7 && cooked->width == 64 && cooked->height == 32 &&
              cooked->mipLevels == 7,
          "%s %ux%u, %u levels", assets::pixelFormatInfo(cooked->format).name, cooked->width, cooked->height,
          cooked->mipLevels);
    Result<assets::TextureImage> decoded = assets::decodeBc7(*cooked);
    REQUIRE(decoded, "%s", decoded.error().c_str());
    const std::span<const std::uint8_t> level0 = decoded->level(0);
    REQUIRE(level0.size() == image.rgba.size(), "%zu bytes", level0.size());
    double sum = 0.0;
    int largest = 0;
    for (std::size_t i = 0; i < level0.size(); ++i) {
        const int d = std::abs(int(level0[i]) - int(image.rgba[i]));
        sum += d;
        largest = std::max(largest, d);
    }
    const double mean = sum / double(level0.size());
    CHECK(mean < 2.0 && largest < 32, "BC7 error: mean %.3f, largest %d", mean, largest);
}

QUENCH_TEST(cook_astc_matches_the_source) {
    JobSystem jobs;
    Result<Image> planks = decodeImage(readFile(kDemoSources / "models/crate_planks.png"));
    REQUIRE(planks, "%s", planks ? "" : planks.error().c_str());
    const std::pair<const char*, Image> images[] = {{"gradients", testImage(64, 32)}, {"planks", *planks}};
    for (const auto& [name, image] : images)
        for (const bool srgb : {true, false}) {
            Result<assets::TextureImage> astc =
                cookImage(image, {.format = TextureFormat::Astc4x4, .srgb = srgb}, jobs);
            Result<assets::TextureImage> bc7 = cookImage(image, {.format = TextureFormat::Bc7, .srgb = srgb}, jobs);
            REQUIRE(astc && bc7, "%s: cook failed", name);
            CHECK(astc->format == (srgb ? assets::PixelFormat::Astc4x4Srgb : assets::PixelFormat::Astc4x4) &&
                      astc->width == image.width && astc->mipLevels == bc7->mipLevels &&
                      astc->data.size() == bc7->data.size(),
                  "%s: %s %ux%u, %u levels, %zu bytes", name, assets::pixelFormatInfo(astc->format).name, astc->width,
                  astc->height, astc->mipLevels, astc->data.size());
            Result<Image> decoded = decodeAstc(*astc, 0);
            Result<assets::TextureImage> bc7Decoded = assets::decodeBc7(*bc7);
            REQUIRE(decoded && bc7Decoded, "%s: decode failed", name);
            const double astcDb = psnr(decoded->rgba, image.rgba), bc7Db = psnr(bc7Decoded->level(0), image.rgba);
            std::printf("%s %s: PSNR ASTC 4x4 %.2f dB, BC7 %.2f dB\n", name, srgb ? "sRGB" : "linear", astcDb, bc7Db);
            CHECK(astcDb >= 40.0, "%s %s: ASTC PSNR %.2f dB", name, srgb ? "sRGB" : "linear", astcDb);
            // The smallest level is one block of the source's average.
            Result<Image> last = decodeAstc(*astc, astc->mipLevels - 1);
            REQUIRE(last && last->width == 1 && last->height == 1, "%s: last level", name);
        }

    // A KTX2 file of ASTC blocks reads back the same and is passed through by the cook.
    Result<assets::TextureImage> astc = cookImage(testImage(16, 16), {.format = TextureFormat::Astc4x4}, jobs);
    REQUIRE(astc, "%s", astc.error().c_str());
    Result<std::vector<std::uint8_t>> file = assets::writeKtx2(*astc);
    REQUIRE(file, "%s", file.error().c_str());
    Result<assets::TextureImage> read = assets::readKtx2(*file);
    REQUIRE(read, "%s", read.error().c_str());
    CHECK(read->format == assets::PixelFormat::Astc4x4Srgb && read->mipLevels == 5 && read->data == astc->data,
          "KTX2: %s, %u levels", assets::pixelFormatInfo(read->format).name, read->mipLevels);
    Result<assets::TextureImage> passed = cookTexture(*file, {.format = TextureFormat::Bc7}, jobs);
    CHECK(passed && passed->data == astc->data, "an ASTC KTX2 file is passed through");
    CHECK(!encodeAstc(Image{4, 4, {}}, true, jobs), "an empty image is an error");
}

QUENCH_TEST(cook_mips_filter_in_linear_light) {
    JobSystem jobs(JobSystemDesc{.workerThreads = 0});
    // 4 x 4 black and white texels: the 1 x 1 level is the average.
    Image image{4, 4, {}};
    for (int i = 0; i < 16; ++i) {
        const std::uint8_t v = (i % 4 + i / 4) % 2 ? 255 : 0;
        image.rgba.insert(image.rgba.end(), {v, v, v, 255});
    }
    Result<assets::TextureImage> srgb = cookImage(image, {.format = TextureFormat::Rgba8, .srgb = true}, jobs);
    Result<assets::TextureImage> linear = cookImage(image, {.format = TextureFormat::Rgba8, .srgb = false}, jobs);
    REQUIRE(srgb && linear, "cook failed");
    CHECK(srgb->format == assets::PixelFormat::Rgba8Srgb && srgb->mipLevels == 3, "%s, %u levels",
          assets::pixelFormatInfo(srgb->format).name, srgb->mipLevels);
    // Half of the light: 0.5 linear is 188 in sRGB, 128 in a linear texture.
    const std::uint8_t s = srgb->level(2)[0], l = linear->level(2)[0];
    CHECK(std::abs(int(s) - 188) <= 1 && std::abs(int(l) - 128) <= 1 && srgb->level(2)[3] == 255,
          "1 x 1 level: sRGB %d, linear %d", s, l);
}

QUENCH_TEST(cook_mips_keep_cutout_coverage) {
    JobSystem jobs(JobSystemDesc{.workerThreads = 0});
    // One solid column in four, as thin as a needle: averaged alpha is 0.25 from the third level on.
    Image image{64, 64, {}};
    for (int i = 0; i < 64 * 64; ++i) image.rgba.insert(image.rgba.end(), {40, 90, 20, std::uint8_t(i % 4 ? 0 : 255)});
    // Leave a bare half, so that the coarse levels have something to choose from.
    for (int i = 0; i < 64 * 64; ++i)
        if (i / 64 >= 32) image.rgba[std::size_t(i) * 4 + 3] = 0;
    const auto passing = [](const assets::TextureImage& texture, std::uint32_t level) {
        const auto texels = texture.level(level);
        int count = 0;
        for (std::size_t i = 3; i < texels.size(); i += 4) count += texels[i] >= 128;
        return float(count) / float(texels.size() / 4);
    };
    Result<assets::TextureImage> plain = cookImage(image, {.format = TextureFormat::Rgba8}, jobs);
    Result<assets::TextureImage> kept = cookImage(image, {.format = TextureFormat::Rgba8, .alphaCutoff = 0.5f}, jobs);
    REQUIRE(plain && kept, "cook failed");
    CHECK(passing(*kept, 0) == 0.125f && plain->level(0)[0] == kept->level(0)[0], "level 0 is untouched: %.3f",
          passing(*kept, 0));
    for (std::uint32_t level = 1; level < 5; ++level) {
        CHECK(passing(*kept, level) >= 0.12f && passing(*kept, level) <= 0.51f, "level %u keeps %.3f of 0.125", level,
              passing(*kept, level));
        if (level >= 2)
            CHECK(passing(*plain, level) == 0.0f, "level %u without it: %.3f", level, passing(*plain, level));
    }
    // Colour is averaged as before.
    CHECK(kept->level(3)[1] == plain->level(3)[1], "colour %d and %d", kept->level(3)[1], plain->level(3)[1]);
}

QUENCH_TEST(cook_rgba8_when_not_a_multiple_of_4) {
    JobSystem jobs;
    std::vector<std::string> notes;
    Result<assets::TextureImage> cooked = cookImage(testImage(6, 5), {}, jobs, &notes);
    REQUIRE(cooked, "%s", cooked.error().c_str());
    CHECK(cooked->format == assets::PixelFormat::Rgba8Srgb && cooked->mipLevels == 3 && notes.size() == 1,
          "%s, %u levels, %zu notes", assets::pixelFormatInfo(cooked->format).name, cooked->mipLevels, notes.size());
    CHECK(cooked->levelWidth(1) == 3 && cooked->levelHeight(1) == 2 && cooked->levelWidth(2) == 1 &&
              cooked->levelHeight(2) == 1,
          "level 1 %ux%u", cooked->levelWidth(1), cooked->levelHeight(1));
    notes.clear();
    cooked = cookImage(testImage(6, 8), {.format = TextureFormat::Astc4x4}, jobs, &notes);
    REQUIRE(cooked, "%s", cooked.error().c_str());
    CHECK(cooked->format == assets::PixelFormat::Rgba8Srgb && notes.size() == 1 &&
              notes[0].find("ASTC") != std::string::npos,
          "ASTC: %s, %zu notes", assets::pixelFormatInfo(cooked->format).name, notes.size());

    Result<assets::TextureImage> small = cookImage(testImage(64, 64), {.maxSize = 16}, jobs);
    REQUIRE(small, "%s", small.error().c_str());
    CHECK(small->width == 16 && small->height == 16 && small->mipLevels == 5, "max size 16: %ux%u, %u levels",
          small->width, small->height, small->mipLevels);
    CHECK(!cookImage(Image{4, 4, {}}, {}, jobs), "an empty image is an error");
}

QUENCH_TEST(cook_ktx2_sources) {
    JobSystem jobs;
    Result<assets::TextureImage> bc7 = cookImage(testImage(16, 16), {}, jobs);
    REQUIRE(bc7, "%s", bc7.error().c_str());
    Result<std::vector<std::uint8_t>> file = assets::writeKtx2(*bc7);
    REQUIRE(file, "%s", file.error().c_str());
    // A block-compressed file is passed through unchanged.
    std::vector<std::string> notes;
    Result<assets::TextureImage> passed = cookTexture(*file, {.srgb = false}, jobs, &notes);
    REQUIRE(passed, "%s", passed.error().c_str());
    CHECK(passed->format == bc7->format && passed->data == bc7->data && notes.size() == 1,
          "pass-through: %s, %zu notes", assets::pixelFormatInfo(passed->format).name, notes.size());

    // RGBA8 level 0 is cooked again, with the file's transfer function.
    assets::TextureImage rgba{.format = assets::PixelFormat::Rgba8, .width = 8, .height = 8, .mipLevels = 1};
    rgba.data = testImage(8, 8).rgba;
    file = assets::writeKtx2(rgba);
    REQUIRE(file, "%s", file.error().c_str());
    Result<assets::TextureImage> recooked = cookTexture(*file, {}, jobs);
    REQUIRE(recooked, "%s", recooked.error().c_str());
    CHECK(recooked->format == assets::PixelFormat::Bc7 && recooked->mipLevels == 4, "re-cooked: %s, %u levels",
          assets::pixelFormatInfo(recooked->format).name, recooked->mipLevels);

    const std::uint8_t garbage[] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(!cookTexture(garbage, {}, jobs), "garbage is an error");
}

QUENCH_TEST(cook_png_and_jpeg) {
    JobSystem jobs;
    Result<Image> png = decodeImage(readFile(kDemoSources / "tiles/tile_0.png"));
    REQUIRE(png, "%s", png.error().c_str());
    CHECK(png->width == 64 && png->height == 64 && png->rgba.size() == 64 * 64 * 4, "tile_0.png %ux%u", png->width,
          png->height);
    // pillar.glb embeds a JPEG base color and a PNG metallic-roughness texture.
    Result<CookedModel> pillar = cookModel(kDemoSources / "models/pillar.glb", "models/pillar", {}, jobs);
    REQUIRE(pillar, "%s", pillar.error().c_str());
    REQUIRE(pillar->textures.size() == 2, "%zu textures", pillar->textures.size());
    const CookedTexture& color = pillar->textures[0];
    const CookedTexture& data = pillar->textures[1];
    Result<assets::TextureImage> colorImage = assets::readKtx2(color.file);
    Result<assets::TextureImage> dataImage = assets::readKtx2(data.file);
    REQUIRE(colorImage && dataImage, "the cooked textures do not read back");
    CHECK(color.assetPath == "models/pillar_0.ktx2" && colorImage->format == assets::PixelFormat::Bc7Srgb &&
              colorImage->width == 128 && colorImage->height == 64,
          "base color %s: %s %ux%u", color.assetPath.c_str(), assets::pixelFormatInfo(colorImage->format).name,
          colorImage->width, colorImage->height);
    CHECK(data.assetPath == "models/pillar_1_linear.ktx2" && dataImage->format == assets::PixelFormat::Bc7,
          "metallic-roughness %s: %s", data.assetPath.c_str(), assets::pixelFormatInfo(dataImage->format).name);
    REQUIRE(pillar->model.materials.size() == 1, "%zu materials", pillar->model.materials.size());
    const assets::ModelMaterial& material = pillar->model.materials[0];
    CHECK(material.baseColorTexture == color.assetPath && material.metallicRoughnessTexture == data.assetPath,
          "material textures '%s', '%s'", material.baseColorTexture.c_str(), material.metallicRoughnessTexture.c_str());
    CHECK(!decodeImage(std::span<const std::uint8_t>()), "an empty file is an error");
}

QUENCH_TEST(cook_models) {
    JobSystem jobs;
    // crate.gltf: a separate .bin and PNG, one material, base at y = 0.
    Result<CookedModel> crate = cookModel(kDemoSources / "models/crate.gltf", "models/crate", {}, jobs);
    REQUIRE(crate, "%s", crate.error().c_str());
    REQUIRE(crate->model.meshes.size() == 1, "%zu meshes", crate->model.meshes.size());
    const assets::ModelMesh& box = crate->model.meshes[0];
    CHECK(box.lods.size() >= 1 && box.lods[0].indexCount == 36, "crate: %zu LODs, LOD 0 %u indices", box.lods.size(),
          box.lods.empty() ? 0u : box.lods[0].indexCount);
    CHECK(std::abs(crate->model.boundsMin.y) < 1e-4f && std::abs(crate->model.boundsMax.y - 1.0f) < 1e-4f,
          "crate bounds y %.3f..%.3f", crate->model.boundsMin.y, crate->model.boundsMax.y);
    CHECK(crate->inputs.size() == 3 && crate->textures.size() == 1 &&
              crate->textures[0].assetPath == "models/crate_0.ktx2",
          "crate: %zu inputs, %zu textures", crate->inputs.size(), crate->textures.size());

    // ball.gltf: a data URI buffer, vertex colors, no normals (computed), 1280 triangles simplified into LODs.
    Result<CookedModel> ball = cookModel(kDemoSources / "models/ball.gltf", "models/ball", {.lods = 3}, jobs);
    REQUIRE(ball, "%s", ball.error().c_str());
    REQUIRE(ball->model.meshes.size() == 1 && !ball->model.meshes[0].lods.empty(), "%zu meshes",
            ball->model.meshes.size());
    const assets::ModelMesh& sphere = ball->model.meshes[0];
    CHECK(sphere.lods[0].indexCount == 1280 * 3, "ball LOD 0: %u indices", sphere.lods[0].indexCount);
    CHECK(sphere.lods.size() >= 2 && sphere.lods[1].indexCount < sphere.lods[0].indexCount * 3 / 4 &&
              sphere.lods[1].firstIndex == sphere.lods[0].indexCount,
          "ball: %zu LODs, LOD 1 %u indices", sphere.lods.size(),
          sphere.lods.size() > 1 ? sphere.lods[1].indexCount : 0u);
    bool unitNormals = true, colored = false;
    for (const assets::ModelVertex& v : sphere.vertices) {
        unitNormals = unitNormals && std::abs(glm::length(v.normal) - 1.0f) < 1e-3f;
        colored = colored || v.color.r != v.color.g;
        // Outward normals: the sphere's center is 0.5 m above the origin.
        unitNormals = unitNormals && glm::dot(v.normal, v.position - glm::vec3(0.0f, 0.5f, 0.0f)) > 0.0f;
    }
    CHECK(unitNormals && colored, "ball vertices: unit outward normals %d, vertex colors %d", unitNormals, colored);

    // What the cook writes reads back as the same model.
    const std::vector<std::uint8_t> bytes = modelBytes(ball->model);
    Result<assets::ModelData> read = assets::readModel(bytes);
    REQUIRE(read, "%s", read.error().c_str());
    CHECK(read->meshes.size() == 1 && read->meshes[0].vertices.size() == sphere.vertices.size() &&
              read->meshes[0].lods.size() == sphere.lods.size(),
          "read back %zu meshes", read->meshes.size());

    CHECK(!cookModel(kDemoSources / "models/missing.gltf", "models/missing", {}, jobs), "a missing file is an error");
}

QUENCH_TEST(cook_models_share_a_texture_cache) {
    namespace fs = std::filesystem;
    JobSystem jobs;
    const fs::path cache = fs::temp_directory_path() / "quench-cook-texture-cache";
    fs::remove_all(cache);
    const fs::path crate = kDemoSources / "models/crate.gltf";
    const auto entries = [&] { return std::distance(fs::directory_iterator(cache), fs::directory_iterator()); };
    Result<CookedModel> plain = cookModel(crate, "a", {}, jobs);
    Result<CookedModel> first = cookModel(crate, "a", {.textureCache = cache}, jobs);
    REQUIRE(plain && first, "cook failed");
    REQUIRE(plain->textures.size() == 1 && first->textures.size() == 1, "one texture each");
    CHECK(plain->textures[0].cached.empty() && first->textures[0].file == plain->textures[0].file,
          "the cache changes no byte");
    CHECK(readFile(first->textures[0].cached) == plain->textures[0].file, "the entry holds the cooked file");

    // Another model with the same image takes the entry, also when it has another name there.
    Result<CookedModel> second = cookModel(crate, "b", {.textureCache = cache}, jobs);
    REQUIRE(second && second->textures.size() == 1, "cook failed");
    CHECK(second->textures[0].assetPath == "b_0.ktx2" && second->textures[0].cached == first->textures[0].cached &&
              second->textures[0].file == plain->textures[0].file && entries() == 1,
          "%d entries", int(entries()));

    // Every option that changes the file makes an entry of its own, and so do other bytes.
    Result<CookedModel> small = cookModel(crate, "a", {.textureMaxSize = 64, .textureCache = cache}, jobs);
    REQUIRE(small && small->textures.size() == 1, "cook failed");
    CHECK(small->textures[0].cached != first->textures[0].cached && entries() == 2, "%d entries", int(entries()));
    const std::vector<std::uint8_t> bytes = readFile(kDemoSources / "models/crate_planks.png");
    std::vector<std::uint8_t> other = bytes;
    other.back() ^= 1;
    const std::string name = textureCacheName(bytes, {});
    CHECK(name == textureCacheName(bytes, {}) && name != textureCacheName(other, {}) &&
              name != textureCacheName(bytes, {.srgb = false}) && name != textureCacheName(bytes, {.mips = false}) &&
              name != textureCacheName(bytes, {.alphaCutoff = 0.5f}) &&
              name != textureCacheName(bytes, {.format = TextureFormat::Astc4x4}) &&
              textureCacheName(bytes, {.format = TextureFormat::Basis, .basis = BasisMode::Uastc}) !=
                  textureCacheName(bytes, {.format = TextureFormat::Basis, .basis = BasisMode::Etc1s}),
          "a name of its own for each result");

    // What no model is linked to goes after a day, as soon as something new comes in. A linked entry stays.
    const fs::path linked = cache.parent_path() / "quench-cook-texture-cache-link";
    fs::remove(linked);
    fs::create_hard_link(first->textures[0].cached, linked);
    const auto past = fs::file_time_type::clock::now() - std::chrono::hours(48);
    fs::last_write_time(first->textures[0].cached, past);
    fs::last_write_time(small->textures[0].cached, past);
    Result<CookedModel> third = cookModel(crate, "a", {.textureMaxSize = 32, .textureCache = cache}, jobs);
    REQUIRE(third, "cook failed");
    CHECK(fs::exists(first->textures[0].cached) && !fs::exists(small->textures[0].cached) && entries() == 2,
          "%d entries", int(entries()));
    fs::remove(linked);
    fs::remove_all(cache);
}

QUENCH_TEST(cook_output_independent_of_threads) {
    JobSystem one(JobSystemDesc{.workerThreads = 0});
    JobSystem many(JobSystemDesc{.workerThreads = 3});
    const Image image = testImage(128, 64);
    Result<assets::TextureImage> a = cookImage(image, {}, one);
    Result<assets::TextureImage> b = cookImage(image, {}, many);
    REQUIRE(a && b, "cook failed");
    Result<std::vector<std::uint8_t>> fileA = assets::writeKtx2(*a), fileB = assets::writeKtx2(*b);
    REQUIRE(fileA && fileB, "writeKtx2 failed");
    CHECK(*fileA == *fileB, "texture: %zu and %zu bytes differ", fileA->size(), fileB->size());
    for (const bool srgb : {true, false}) {
        Result<assets::TextureImage> c = cookImage(image, {.format = TextureFormat::Astc4x4, .srgb = srgb}, one);
        Result<assets::TextureImage> d = cookImage(image, {.format = TextureFormat::Astc4x4, .srgb = srgb}, many);
        REQUIRE(c && d, "ASTC cook failed");
        CHECK(c->data == d->data, "ASTC %s: the blocks differ", srgb ? "sRGB" : "linear");
    }

    for (const char* name : {"models/pillar.glb", "models/ball.gltf"}) {
        Result<CookedModel> x = cookModel(kDemoSources / name, "models/m", {}, one);
        Result<CookedModel> y = cookModel(kDemoSources / name, "models/m", {}, many);
        REQUIRE(x && y, "%s: cook failed", name);
        CHECK(modelBytes(x->model) == modelBytes(y->model), "%s: the models differ", name);
        bool same = x->textures.size() == y->textures.size();
        for (std::size_t i = 0; same && i < x->textures.size(); ++i) same = x->textures[i].file == y->textures[i].file;
        CHECK(same, "%s: the textures differ", name);
    }

    // Basis Universal encodes on the calling thread: both codecs, a model's textures in Basis Universal.
    for (const BasisMode mode : {BasisMode::Etc1s, BasisMode::Uastc}) {
        const TextureOptions options{.format = TextureFormat::Basis, .basis = mode};
        Result<std::vector<std::uint8_t>> e = cookImageFile(image, options, one);
        Result<std::vector<std::uint8_t>> f = cookImageFile(image, options, many);
        REQUIRE(e && f, "Basis Universal cook failed");
        CHECK(*e == *f, "Basis Universal %s: %zu and %zu bytes differ", mode == BasisMode::Uastc ? "UASTC" : "ETC1S",
              e->size(), f->size());
    }
    Result<CookedModel> x =
        cookModel(kDemoSources / "models/pillar.glb", "models/m", {.textureFormat = TextureFormat::Basis}, one);
    Result<CookedModel> y =
        cookModel(kDemoSources / "models/pillar.glb", "models/m", {.textureFormat = TextureFormat::Basis}, many);
    REQUIRE(x && y && x->textures.size() == 2 && y->textures.size() == 2, "pillar.glb in Basis Universal");
    CHECK(x->textures[0].file == y->textures[0].file && x->textures[1].file == y->textures[1].file,
          "pillar.glb: the Basis Universal textures differ");
    Result<assets::BasisInfo> color = assets::readBasisInfo(x->textures[0].file);
    Result<assets::BasisInfo> data = assets::readBasisInfo(x->textures[1].file);
    REQUIRE(color && data, "pillar.glb: not Basis Universal files");
    CHECK(color->codec == assets::BasisCodec::Etc1s && color->srgb && data->codec == assets::BasisCodec::Uastc &&
              !data->srgb && data->zstd,
          "pillar.glb: base color %s, metallic-roughness %s", assets::basisCodecName(color->codec),
          assets::basisCodecName(data->codec));
}

// ---- Basis Universal

namespace {

using Clock = std::chrono::steady_clock;

double millisecondsSince(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

Image toImage(const test::BasisTestImage& image) { return {image.width, image.height, image.rgba}; }

// Level `level` of a texture in any of the formats the runtime samples, as RGBA8.
Result<Image> decodeAny(const assets::TextureImage& texture, std::uint32_t level) {
    const assets::PixelFormatInfo& info = assets::pixelFormatInfo(texture.format);
    if (texture.format >= assets::PixelFormat::Etc2Rgb8) return decodeEtc2(texture, level);
    if (texture.format == assets::PixelFormat::Astc4x4 || texture.format == assets::PixelFormat::Astc4x4Srgb)
        return decodeAstc(texture, level);
    if (info.blockSize == 1) {
        const std::span<const std::uint8_t> bytes = texture.level(level);
        return Image{texture.levelWidth(level), texture.levelHeight(level), {bytes.begin(), bytes.end()}};
    }
    Result<assets::TextureImage> rgba = assets::decodeBc7(texture);
    if (!rgba) return Error{rgba.error()};
    const std::span<const std::uint8_t> bytes = rgba->level(level);
    return Image{rgba->levelWidth(level), rgba->levelHeight(level), {bytes.begin(), bytes.end()}};
}

// The formats a Basis Universal file is transcoded to, with the ETC2 variant for its alpha.
std::vector<assets::PixelFormat> basisTargets(bool alpha) {
    return {assets::PixelFormat::Bc7, assets::PixelFormat::Astc4x4,
            alpha ? assets::PixelFormat::Etc2Rgba8 : assets::PixelFormat::Etc2Rgb8, assets::PixelFormat::Rgba8};
}

const char* targetName(assets::PixelFormat format) { return assets::pixelFormatInfo(format).name; }

// The quality of `decoded` against the source: PSNR over RGB (and alpha with `alpha`), or for a normal map the mean
// angle between the normals (in degrees, as a negative number so that larger is better for both).
struct Quality {
    double rgbDb = 0.0, alphaDb = 99.0, normalMean = 0.0, normalMax = 0.0;
};
Quality quality(const Image& decoded, const Image& source) {
    Quality q;
    q.rgbDb = test::basisPsnr(decoded.rgba, source.rgba, 3);
    std::vector<std::uint8_t> a, b;
    for (std::size_t i = 3; i < decoded.rgba.size() && i < source.rgba.size(); i += 4) {
        a.insert(a.end(), {decoded.rgba[i], 0, 0, 0});
        b.insert(b.end(), {source.rgba[i], 0, 0, 0});
    }
    q.alphaDb = test::basisPsnr(a, b, 1);
    std::tie(q.normalMean, q.normalMax) = test::basisNormalError(decoded.rgba, source.rgba);
    return q;
}

} // namespace

QUENCH_TEST(cook_basis_round_trips) {
    JobSystem jobs;
    Result<Image> planks = decodeImage(readFile(kDemoSources / "models/crate_planks.png"));
    REQUIRE(planks, "%s", planks ? "" : planks.error().c_str());
    // Floors about 2 dB (or degrees) under the measured quality: RGB PSNR for ETC1S and UASTC, or with `normals` the
    // largest mean normal error. The procedural images are harder than the demo's textures.
    struct Case {
        const char* name;
        Image image;
        bool srgb, alpha, normals;
        double floor[2];
    };
    const Case cases[] = {
        {"planks", *planks, true, false, false, {28.0, 45.0}},
        {"color", toImage(test::basisColorImage(96, 64)), true, false, false, {19.0, 41.0}},
        {"alpha", toImage(test::basisAlphaImage(64, 64)), true, true, false, {19.0, 37.0}},
        {"normals", toImage(test::basisNormalImage(64, 64)), false, false, true, {12.5, 4.0}},
    };
    for (const Case& c : cases)
        for (const BasisMode mode : {BasisMode::Etc1s, BasisMode::Uastc}) {
            const bool uastc = mode == BasisMode::Uastc;
            const char* codec = uastc ? "UASTC" : "ETC1S";
            Result<std::vector<std::uint8_t>> file =
                cookImageFile(c.image, {.format = TextureFormat::Basis, .srgb = c.srgb, .basis = mode}, jobs);
            REQUIRE(file, "%s %s: %s", c.name, codec, file ? "" : file.error().c_str());
            Result<assets::BasisInfo> info = assets::readBasisInfo(*file);
            REQUIRE(info, "%s %s: %s", c.name, codec, info ? "" : info.error().c_str());
            const std::uint32_t levels = std::uint32_t(std::bit_width(std::max(c.image.width, c.image.height)));
            const assets::BasisCodec expected = uastc ? assets::BasisCodec::Uastc : assets::BasisCodec::Etc1s;
            CHECK(assets::isBasisKtx2(*file) && info->codec == expected && info->width == c.image.width &&
                      info->height == c.image.height && info->mipLevels == levels && info->srgb == c.srgb &&
                      info->alpha == c.alpha && info->zstd == uastc,
                  "%s %s: %s %ux%u, %u levels, sRGB %d, alpha %d, zstd %d", c.name, codec,
                  assets::basisCodecName(info->codec), info->width, info->height, info->mipLevels, info->srgb,
                  info->alpha, info->zstd);
            Result<assets::TextureImage> plain = assets::readKtx2(*file);
            CHECK(!plain && plain.error().find("Basis Universal") != std::string::npos,
                  "%s %s: readKtx2 of a Basis Universal file: %s", c.name, codec,
                  plain ? "read" : plain.error().c_str());

            for (const assets::PixelFormat target : basisTargets(c.alpha)) {
                const Clock::time_point start = Clock::now();
                Result<assets::TextureImage> texture = assets::transcodeBasis(*file, target);
                const double ms = millisecondsSince(start);
                REQUIRE(texture, "%s %s to %s: %s", c.name, codec, targetName(target),
                        texture ? "" : texture.error().c_str());
                const bool srgb = assets::pixelFormatInfo(texture->format).srgb;
                CHECK(srgb == c.srgb &&
                          assets::pixelFormatInfo(texture->format).blockBytes ==
                              assets::pixelFormatInfo(target).blockBytes &&
                          texture->mipLevels == levels && texture->data.size() == texture->levelOffset(levels),
                      "%s %s to %s: %s, %u levels, %zu bytes", c.name, codec, targetName(target),
                      targetName(texture->format), texture->mipLevels, texture->data.size());
                Result<Image> decoded = decodeAny(*texture, 0);
                Result<Image> last = decodeAny(*texture, levels - 1);
                REQUIRE(decoded && last, "%s %s to %s: does not decode", c.name, codec, targetName(target));
                CHECK(last->width == 1 && last->height == 1, "%s: last level %ux%u", c.name, last->width, last->height);
                const Quality q = quality(*decoded, c.image);
                std::printf("%-8s %s to %-10s %6zu bytes, %6.3f ms: RGB %5.2f dB, alpha %5.2f dB, normals %.2f / "
                            "%.2f deg\n",
                            c.name, codec, targetName(target), file->size(), ms, q.rgbDb, q.alphaDb, q.normalMean,
                            q.normalMax);
                // UASTC to ETC2 (ETC1 color blocks, EAC alpha) is about ETC1S's quality.
                const double floor = c.floor[uastc && target < assets::PixelFormat::Etc2Rgb8 ? 1 : 0];
                if (c.normals)
                    CHECK(q.normalMean < floor, "%s %s to %s: mean normal error %.2f deg", c.name, codec,
                          targetName(target), q.normalMean);
                else
                    CHECK(q.rgbDb > floor, "%s %s to %s: RGB %.2f dB", c.name, codec, targetName(target), q.rgbDb);
                if (c.alpha)
                    CHECK(q.alphaDb > 36.0, "%s %s to %s: alpha %.2f dB", c.name, codec, targetName(target), q.alphaDb);
            }

            // Left-out levels, as readKtx2 drops them.
            Result<assets::TextureImage> skipped = assets::transcodeBasis(*file, assets::PixelFormat::Rgba8, 2);
            REQUIRE(skipped, "%s %s: skip 2: %s", c.name, codec, skipped ? "" : skipped.error().c_str());
            CHECK(skipped->width == c.image.width / 4 && skipped->height == c.image.height / 4 &&
                      skipped->mipLevels == levels - 2,
                  "%s %s: skip 2: %ux%u, %u levels", c.name, codec, skipped->width, skipped->height,
                  skipped->mipLevels);
        }

    // Not a multiple of 4: a Basis Universal file still, RGBA8 at load time.
    std::vector<std::string> notes;
    Result<std::vector<std::uint8_t>> odd =
        cookImageFile(testImage(6, 5), {.format = TextureFormat::Basis, .basis = BasisMode::Uastc}, jobs, &notes);
    REQUIRE(odd, "6 x 5: %s", odd ? "" : odd.error().c_str());
    Result<assets::BasisInfo> oddInfo = assets::readBasisInfo(*odd);
    REQUIRE(oddInfo, "6 x 5: %s", oddInfo ? "" : oddInfo.error().c_str());
    const assets::TextureSupport all{.bc7 = true, .astc4x4 = true, .etc2 = true};
    CHECK(oddInfo->width == 6 && oddInfo->height == 5 && notes.size() == 1 &&
              assets::basisTarget(*oddInfo, all) == assets::PixelFormat::Rgba8Srgb,
          "6 x 5: %ux%u, %zu notes, target %s", oddInfo->width, oddInfo->height, notes.size(),
          targetName(assets::basisTarget(*oddInfo, all)));
    CHECK(!assets::transcodeBasis(*odd, assets::PixelFormat::Bc7), "6 x 5 transcoded to BC7");
    Result<assets::TextureImage> oddRgba = assets::transcodeBasis(*odd, assets::PixelFormat::Rgba8);
    REQUIRE(oddRgba, "6 x 5 to RGBA8: %s", oddRgba ? "" : oddRgba.error().c_str());
    CHECK(oddRgba->width == 6 && oddRgba->mipLevels == 3 &&
              test::basisPsnr(oddRgba->level(0), testImage(6, 5).rgba) > 36.0,
          "6 x 5 to RGBA8: %ux%u, %u levels", oddRgba->width, oddRgba->height, oddRgba->mipLevels);

    // A Basis Universal source: passed through for Basis Universal, transcoded for another format.
    const Image color = toImage(test::basisColorImage(32, 32));
    Result<std::vector<std::uint8_t>> basis = cookImageFile(color, {.format = TextureFormat::Basis}, jobs);
    REQUIRE(basis, "%s", basis ? "" : basis.error().c_str());
    Result<std::vector<std::uint8_t>> passed = cookTextureFile(*basis, {.format = TextureFormat::Basis}, jobs);
    CHECK(passed && *passed == *basis, "a Basis Universal source is not passed through");
    Result<assets::TextureImage> bc7 = cookTexture(*basis, {.format = TextureFormat::Bc7}, jobs);
    CHECK(bc7 && bc7->format == assets::PixelFormat::Bc7Srgb && bc7->mipLevels == 6, "Basis Universal to BC7: %s",
          bc7 ? targetName(bc7->format) : bc7.error().c_str());
    // A BC7 source is decoded and encoded again, with a note.
    Result<std::vector<std::uint8_t>> bc7File = cookImageFile(color, {}, jobs);
    REQUIRE(bc7File, "%s", bc7File ? "" : bc7File.error().c_str());
    notes.clear();
    Result<std::vector<std::uint8_t>> again =
        cookTextureFile(*bc7File, {.format = TextureFormat::Basis, .basis = BasisMode::Uastc}, jobs, &notes);
    Result<assets::BasisInfo> againInfo = again ? assets::readBasisInfo(*again) : Result<assets::BasisInfo>(Error{});
    CHECK(againInfo && againInfo->codec == assets::BasisCodec::Uastc && againInfo->mipLevels == 6 && notes.size() == 1,
          "BC7 to Basis Universal: %s, %zu notes", again ? describeTexture(*again).c_str() : again.error().c_str(),
          notes.size());
    CHECK(describeTexture(*basis) == "32 x 32, 6 levels, basis etc1s, srgb", "describeTexture: %s",
          describeTexture(*basis).c_str());
    CHECK(!encodeBasis({}, true, assets::BasisCodec::Uastc), "no levels encoded");
}

// The Basis Universal files the assets cases embed (tests/assets/data): the header of a fresh encode and nearly its
// pixels (other builds may round the encoder's floating point differently). QUENCH_UPDATE_TEST_DATA=1 writes them.
QUENCH_TEST(cook_basis_test_data) {
    JobSystem jobs;
    const std::filesystem::path dir = std::filesystem::path(QUENCH_TEST_SOURCE_DIR) / "tests/assets/data";
    const char* update = std::getenv("QUENCH_UPDATE_TEST_DATA");
    for (const test::BasisTestFile& entry : test::basisTestFiles()) {
        Result<std::vector<std::uint8_t>> fresh =
            cookImageFile(toImage(entry.image),
                          {.format = TextureFormat::Basis,
                           .srgb = entry.srgb,
                           .basis = entry.uastc ? BasisMode::Uastc : BasisMode::Etc1s},
                          jobs);
        REQUIRE(fresh, "%s: %s", entry.name, fresh ? "" : fresh.error().c_str());
        const std::filesystem::path path = dir / entry.name;
        if (update && std::string_view(update) == "1") {
            std::ofstream(path, std::ios::binary)
                .write(reinterpret_cast<const char*>(fresh->data()), std::streamsize(fresh->size()));
            std::printf("wrote %s: %s, %zu bytes\n", entry.name, describeTexture(*fresh).c_str(), fresh->size());
            continue;
        }
        const std::vector<std::uint8_t> stored = readFile(path);
        Result<assets::BasisInfo> info = assets::readBasisInfo(stored);
        REQUIRE(info, "%s: %s (QUENCH_UPDATE_TEST_DATA=1 writes it)", entry.name, info ? "" : info.error().c_str());
        CHECK(describeTexture(stored) == describeTexture(*fresh) && info->alpha == entry.alpha &&
                  info->srgb == entry.srgb && (info->codec == assets::BasisCodec::Uastc) == entry.uastc,
              "%s: %s, a fresh encode %s", entry.name, describeTexture(stored).c_str(),
              describeTexture(*fresh).c_str());
        Result<assets::TextureImage> a = assets::transcodeBasis(stored, assets::PixelFormat::Rgba8);
        Result<assets::TextureImage> b = assets::transcodeBasis(*fresh, assets::PixelFormat::Rgba8);
        REQUIRE(a && b, "%s: does not transcode", entry.name);
        const double db = test::basisPsnr(a->level(0), b->level(0), 4);
        CHECK(db > 40.0, "%s: %.2f dB from a fresh encode (QUENCH_UPDATE_TEST_DATA=1 writes it again)", entry.name, db);
        std::printf("%s: %s, %zu bytes, %s\n", entry.name, describeTexture(stored).c_str(), stored.size(),
                    stored == *fresh ? "the bytes of a fresh encode"
                                     : std::format("{:.2f} dB from a fresh encode", db).c_str());
    }
}

// The size and quality of the demo's textures cooked to BC7, ASTC 4x4 and Basis Universal ETC1S and UASTC, the
// encode times and the transcode times per target (docs/assets.md, "Basis Universal").
QUENCH_TEST(cook_basis_compared_on_demo_textures) {
#ifndef NDEBUG
    QUENCH_SKIP("times the encoders: Release builds only");
#endif
    struct Source {
        std::filesystem::path path;
        bool srgb, normals;
    };
    std::vector<Source> sources;
    for (int i = 0; i < 8; ++i) sources.push_back({kDemoSources / std::format("tiles/tile_{}.png", i), true, false});
    sources.push_back({kDemoSources / "models/crate_planks.png", true, false});
    const std::filesystem::path tunnel = QUENCH_TEST_TUNNEL_DIR;
    if (!tunnel.empty()) {
        for (const char* name : {"panel_color", "asphalt_color", "puddle"})
            sources.push_back({tunnel / std::format("{}.png", name), true, false});
        for (const char* name : {"panel_mr", "asphalt_mr", "brushed_mr"})
            sources.push_back({tunnel / std::format("{}.png", name), false, false});
        for (const char* name : {"panel_normal", "asphalt_normal", "plastic_normal", "rubber_normal"})
            sources.push_back({tunnel / std::format("{}.png", name), false, true});
    }
    JobSystem jobs;
    enum Kind { kBc7, kAstc, kEtc1s, kUastc, kKinds };
    constexpr const char* kNames[kKinds] = {"BC7", "ASTC 4x4", "Basis ETC1S", "Basis UASTC"};
    // Per group, weighted by level-0 texels: the squared error behind the PSNR, or the mean normal error.
    enum Group { kColor, kData, kNormals, kGroups };
    constexpr const char* kGroupNames[kGroups] = {"sRGB color", "linear data", "normal maps"};
    std::size_t bytes[kGroups][kKinds] = {}, texels[kGroups] = {}, sourceTexels = 0;
    double encodeMs[kKinds] = {}, error[kGroups][kKinds][4] = {}, transcodeMs[2][4] = {};
    int count[kGroups] = {};
    for (const Source& source : sources) {
        Result<Image> image = decodeImage(readFile(source.path));
        REQUIRE(image, "%s: %s", source.path.string().c_str(), image ? "" : image.error().c_str());
        const std::size_t n = std::size_t(image->width) * image->height;
        const Group group = source.normals ? kNormals : source.srgb ? kColor : kData;
        sourceTexels += n;
        texels[group] += n;
        count[group] += 1;
        std::printf("%s (%ux%u, %s):\n", source.path.filename().string().c_str(), image->width, image->height,
                    source.normals ? "normals"
                    : source.srgb  ? "sRGB"
                                   : "linear");
        for (int kind = 0; kind < kKinds; ++kind) {
            TextureOptions options{.srgb = source.srgb};
            options.format = kind == kBc7    ? TextureFormat::Bc7
                             : kind == kAstc ? TextureFormat::Astc4x4
                                             : TextureFormat::Basis;
            options.basis = kind == kUastc ? BasisMode::Uastc : BasisMode::Etc1s;
            const Clock::time_point start = Clock::now();
            Result<std::vector<std::uint8_t>> file = cookImageFile(*image, options, jobs);
            encodeMs[kind] += millisecondsSince(start);
            REQUIRE(file, "%s %s: %s", source.path.filename().string().c_str(), kNames[kind],
                    file ? "" : file.error().c_str());
            bytes[group][kind] += file->size();
            std::vector<std::pair<assets::PixelFormat, Result<assets::TextureImage>>> textures;
            if (kind < kEtc1s) {
                textures.emplace_back(assets::PixelFormat::Rgba8, assets::readKtx2(*file));
            } else {
                Result<assets::BasisInfo> info = assets::readBasisInfo(*file);
                REQUIRE(info, "%s", info ? "" : info.error().c_str());
                const std::vector<assets::PixelFormat> targets = basisTargets(info->alpha);
                for (std::size_t t = 0; t < targets.size(); ++t) {
                    const Clock::time_point begin = Clock::now();
                    textures.emplace_back(targets[t], assets::transcodeBasis(*file, targets[t]));
                    transcodeMs[kind - kEtc1s][t] += millisecondsSince(begin);
                }
            }
            std::string line;
            for (std::size_t t = 0; t < textures.size(); ++t) {
                REQUIRE(textures[t].second, "%s %s: %s", source.path.filename().string().c_str(), kNames[kind],
                        textures[t].second ? "" : textures[t].second.error().c_str());
                Result<Image> decoded = decodeAny(*textures[t].second, 0);
                REQUIRE(decoded, "%s %s: %s", source.path.filename().string().c_str(), kNames[kind],
                        decoded ? "" : decoded.error().c_str());
                const Quality q = quality(*decoded, *image);
                if (source.normals) {
                    error[group][kind][t] += q.normalMean * double(n);
                    line += std::format("  {}{} {:.2f} deg", kind < kEtc1s ? "" : "to ",
                                        kind < kEtc1s ? "" : targetName(textures[t].first), q.normalMean);
                } else {
                    error[group][kind][t] += 255.0 * 255.0 / std::pow(10.0, q.rgbDb / 10.0) * double(n);
                    line += std::format("  {}{} {:.2f} dB", kind < kEtc1s ? "" : "to ",
                                        kind < kEtc1s ? "" : targetName(textures[t].first), q.rgbDb);
                }
            }
            std::printf("  %-12s %7zu bytes%s\n", kNames[kind], file->size(), line.c_str());
        }
    }
    // The group's quality: PSNR of the summed squared error, or the texel-weighted mean normal error.
    const auto groupQuality = [&](int group, int kind, int target) {
        const double mean = error[group][kind][target] / double(std::max<std::size_t>(texels[group], 1));
        return group == kNormals ? mean : 10.0 * std::log10(255.0 * 255.0 / std::max(mean, 1e-12));
    };
    std::size_t total[kKinds] = {};
    for (int group = 0; group < kGroups; ++group) {
        std::printf("%s: %d textures, %.2f Mtexels in level 0\n", kGroupNames[group], count[group],
                    double(texels[group]) / 1e6);
        for (int kind = 0; kind < kKinds; ++kind) {
            total[kind] += bytes[group][kind];
            std::printf("  %-12s %8zu bytes (%5.2f bits per level-0 texel)", kNames[kind], bytes[group][kind],
                        8.0 * double(bytes[group][kind]) / double(std::max<std::size_t>(texels[group], 1)));
            for (int t = 0; t < (kind < kEtc1s ? 1 : 4); ++t)
                std::printf("%s%s %.2f %s",
                            kind < kEtc1s ? " "
                            : t           ? ", to "
                                          : " to ",
                            kind < kEtc1s ? "" : targetName(basisTargets(false)[std::size_t(t)]),
                            groupQuality(group, kind, t), group == kNormals ? "deg" : "dB");
            std::printf("\n");
        }
    }
    std::printf("%zu textures, %.2f Mtexels in level 0:\n", sources.size(), double(sourceTexels) / 1e6);
    for (int kind = 0; kind < kKinds; ++kind)
        std::printf("  %-12s %8zu bytes (%5.2f bits per level-0 texel), encode %7.1f ms (%.1f ms per Mtexel)\n",
                    kNames[kind], total[kind], 8.0 * double(total[kind]) / double(sourceTexels), encodeMs[kind],
                    encodeMs[kind] / (double(sourceTexels) / 1e6));
    for (int codec = 0; codec < 2; ++codec) {
        std::printf("  transcode %s:", codec ? "UASTC" : "ETC1S");
        for (int t = 0; t < 4; ++t)
            std::printf(" to %s %.2f ms (%.2f ms per Mtexel)", targetName(basisTargets(false)[std::size_t(t)]),
                        transcodeMs[codec][t], transcodeMs[codec][t] / (double(sourceTexels) / 1e6));
        std::printf("\n");
    }
    CHECK(total[kEtc1s] < total[kUastc] && total[kUastc] < total[kBc7], "sizes: ETC1S %zu, UASTC %zu, BC7 %zu",
          total[kEtc1s], total[kUastc], total[kBc7]);
    // UASTC to BC7 close to BC7 cooked directly; ETC1S is the small, lossier codec.
    for (const int group : {kColor, kData})
        CHECK(groupQuality(group, kUastc, 0) > groupQuality(group, kBc7, 0) - 5.0,
              "%s: UASTC to BC7 %.2f dB, BC7 %.2f dB", kGroupNames[group], groupQuality(group, kUastc, 0),
              groupQuality(group, kBc7, 0));
    CHECK(groupQuality(kNormals, kUastc, 0) < groupQuality(kNormals, kBc7, 0) + 0.3,
          "normal maps: UASTC to BC7 %.2f deg, BC7 %.2f deg", groupQuality(kNormals, kUastc, 0),
          groupQuality(kNormals, kBc7, 0));
}

// ---- skins and animations

namespace {

// A small skinned glTF with a separate .bin: root > hip > knee > socket (no mesh, below a joint), a body mesh
// skinned to root, hip and knee, and two animations: "bend" (the knee's rotation linear, the hip's translation
// step, the root's translation a cubic spline with zero tangents) and "pose" (one key).
struct GltfWriter {
    std::vector<std::uint8_t> bin;
    std::vector<std::string> views, accessors;

    template <class T>
    int add(const std::vector<T>& data, int count, const char* type, int componentType, const std::string& extra = "") {
        while (bin.size() % 4 != 0) bin.push_back(0);
        const std::size_t offset = bin.size();
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(data.data());
        bin.insert(bin.end(), bytes, bytes + data.size() * sizeof(T));
        views.push_back(
            std::format(R"({{"buffer": 0, "byteOffset": {}, "byteLength": {}}})", offset, data.size() * sizeof(T)));
        accessors.push_back(std::format(R"({{"bufferView": {}, "componentType": {}, "count": {}, "type": "{}"{}}})",
                                        views.size() - 1, componentType, count, type, extra));
        return int(accessors.size() - 1);
    }
};

constexpr int kFloat = 5126, kUnsignedByte = 5121, kUnsignedShort = 5123;

std::string join(const std::vector<std::string>& items) {
    std::string out;
    for (const std::string& item : items) out += (out.empty() ? "" : ", ") + item;
    return out;
}

std::filesystem::path writeSkinnedGltf(const std::filesystem::path& dir, std::string_view settings) {
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    GltfWriter w;
    const int positions = w.add(std::vector<float>{0, 0, 0, 0.1f, 0, 0, 0, 1, 0, 0.1f, 1, 0}, 4, "VEC3", kFloat,
                                R"(, "min": [0, 0, 0], "max": [0.1, 1, 0])");
    const int normals = w.add(std::vector<float>{0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1}, 4, "VEC3", kFloat);
    const int joints =
        w.add(std::vector<std::uint8_t>{2, 1, 0, 0, 2, 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, 4, "VEC4", kUnsignedByte);
    const int weights =
        w.add(std::vector<float>{0.75f, 0.25f, 0, 0, 0.75f, 0.25f, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, 4, "VEC4", kFloat);
    const int indices = w.add(std::vector<std::uint16_t>{0, 1, 2, 2, 1, 3}, 6, "SCALAR", kUnsignedShort);
    std::vector<float> ibm;
    for (const float y : {0.0f, -1.0f, -0.5f}) // the joints' bind positions are y 0, 1 and 0.5
        ibm.insert(ibm.end(), {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, y, 0, 1});
    const int inverseBind = w.add(ibm, 3, "MAT4", kFloat);
    const float s = std::sqrt(0.5f);
    const int linearTimes = w.add(std::vector<float>{0, 1}, 2, "SCALAR", kFloat, R"(, "min": [0], "max": [1])");
    const int kneeRotations = w.add(std::vector<float>{0, 0, 0, 1, s, 0, 0, s}, 2, "VEC4", kFloat);
    const int stepTimes = w.add(std::vector<float>{0, 0.5f}, 2, "SCALAR", kFloat, R"(, "min": [0], "max": [0.5])");
    const int hipTranslations = w.add(std::vector<float>{0, 1, 0, 0, 1.2f, 0}, 2, "VEC3", kFloat);
    const int cubicTimes = w.add(std::vector<float>{0, 1}, 2, "SCALAR", kFloat, R"(, "min": [0], "max": [1])");
    const int rootCubic =
        w.add(std::vector<float>{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0}, 6, "VEC3", kFloat);
    const int poseTimes = w.add(std::vector<float>{0}, 1, "SCALAR", kFloat, R"(, "min": [0], "max": [0])");
    const int poseRotation = w.add(std::vector<float>{s, 0, 0, s}, 1, "VEC4", kFloat);

    const std::string json = std::format(
        R"({{"asset": {{"version": "2.0"}}, "scene": 0, "scenes": [{{"nodes": [0, 4]}}],
"nodes": [{{"name": "root", "children": [1]}}, {{"name": "hip", "translation": [0, 1, 0], "children": [2]}},
  {{"name": "knee", "translation": [0, -0.5, 0], "children": [3]}}, {{"name": "socket", "translation": [0.1, 0, 0]}},
  {{"name": "body", "mesh": 0, "skin": 0}}],
"skins": [{{"joints": [0, 1, 2], "inverseBindMatrices": {}}}],
"meshes": [{{"primitives": [{{"attributes": {{"POSITION": {}, "NORMAL": {}, "JOINTS_0": {}, "WEIGHTS_0": {}}},
  "indices": {}, "material": 0}}]}}],
"materials": [{{"name": "m"}}],
"animations": [
  {{"name": "bend", "channels": [{{"sampler": 0, "target": {{"node": 2, "path": "rotation"}}}},
    {{"sampler": 1, "target": {{"node": 1, "path": "translation"}}}},
    {{"sampler": 2, "target": {{"node": 0, "path": "translation"}}}}],
   "samplers": [{{"input": {}, "output": {}, "interpolation": "LINEAR"}},
    {{"input": {}, "output": {}, "interpolation": "STEP"}}, {{"input": {}, "output": {}, "interpolation": "CUBICSPLINE"}}]}},
  {{"name": "pose", "channels": [{{"sampler": 0, "target": {{"node": 2, "path": "rotation"}}}}],
   "samplers": [{{"input": {}, "output": {}}}]}}],
"buffers": [{{"uri": "skinned.bin", "byteLength": {}}}],
"bufferViews": [{}],
"accessors": [{}]}})",
        inverseBind, positions, normals, joints, weights, indices, linearTimes, kneeRotations, stepTimes,
        hipTranslations, cubicTimes, rootCubic, poseTimes, poseRotation, w.bin.size(), join(w.views),
        join(w.accessors));
    std::ofstream(dir / "skinned.gltf", std::ios::binary) << json;
    std::ofstream(dir / "skinned.bin", std::ios::binary)
        .write(reinterpret_cast<const char*>(w.bin.data()), std::streamsize(w.bin.size()));
    if (!settings.empty()) std::ofstream(dir / "skinned.anim.json", std::ios::binary) << settings;
    return dir / "skinned.gltf";
}

constexpr std::string_view kSettings =
    R"({"clips": {"bend": {"loop": false, "events": [{"time": 0.5, "name": "step", "value": 2}]}}})";

std::filesystem::path tmpPath(const char* name) { return std::filesystem::path(quench::test::tmpDir()) / name; }

// Model-space joint positions of a cooked clip at normalized times, through the asset system.
struct Sampled {
    glm::vec3 root, hip;
    glm::vec3 kneeUp; // the knee's y axis
};

// Writes a cooked skeleton and clip set into `dir` and calls fn(manager, animation, character) with a character
// whose one state plays `clip`, after its assets have loaded.
template <class F>
void withCooked(const std::filesystem::path& dir, const CookedAnimation& skeleton, const CookedAnimation& clips,
                std::string_view clip, bool loop, F&& fn) {
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "s.qskel", std::ios::binary)
        .write(reinterpret_cast<const char*>(skeleton.file.data()), std::streamsize(skeleton.file.size()));
    std::ofstream(dir / "s.qanim", std::ios::binary)
        .write(reinterpret_cast<const char*>(clips.file.data()), std::streamsize(clips.file.size()));
    std::ofstream(dir / "g.json", std::ios::binary) << std::format(
        R"({{"layers": [{{"name": "base", "states": [{{"name": "s", "clip": "{}", "loop": {}}}]}}]}})", clip, loop);
    fs::setBackend(fs::makeStdBackend(dir, {}));
    {
        JobSystem jobs(JobSystemDesc{.workerThreads = 0});
        assets::AssetManager manager(jobs);
        animation::AnimationSystem anim(manager, jobs);
        animation::CharacterDesc desc;
        desc.skeleton = anim.loadSkeleton("s.qskel");
        desc.clips.push_back(anim.loadClips("s.qanim"));
        desc.graph = anim.loadGraph("g.json");
        const animation::CharacterId id = anim.addCharacter(std::move(desc));
        for (int i = 0; i < 100 && !manager.idle(); ++i) manager.update();
        fn(manager, anim, id);
    }
    fs::setBackend(nullptr);
}

std::vector<Sampled> sampleCooked(const std::filesystem::path& dir, const CookedAnimation& skeleton,
                                  const CookedAnimation& clips, std::span<const float> phases) {
    std::vector<Sampled> out;
    withCooked(dir, skeleton, clips, "bend", false,
               [&](assets::AssetManager& manager, animation::AnimationSystem& anim, animation::CharacterId id) {
                   for (const float phase : phases) {
                       anim.setPhase(id, phase);
                       manager.update();
                       anim.update(0.0f);
                       const std::span<const glm::mat4> m = anim.modelMatrices(id);
                       const auto at = [&](const char* name) { return m[std::size_t(anim.findJoint(id, name))]; };
                       if (!anim.state(id).bound || m.empty()) break;
                       out.push_back({glm::vec3(at("root")[3]), glm::vec3(at("hip")[3]), glm::vec3(at("knee")[1])});
                   }
               });
    return out;
}

// Plays a cooked clip for `frames` updates of `dt` and records the named joints' world positions per frame: their
// model positions moved by the root motion added up (the clips played here do not turn).
std::vector<std::vector<glm::vec3>> playCooked(const std::filesystem::path& dir, const CookedAnimation& skeleton,
                                               const CookedAnimation& clips, std::string_view clip,
                                               std::span<const char* const> joints, int frames, float dt) {
    std::vector<std::vector<glm::vec3>> out;
    withCooked(dir, skeleton, clips, clip, true,
               [&](assets::AssetManager& manager, animation::AnimationSystem& anim, animation::CharacterId id) {
                   glm::vec3 moved(0.0f);
                   for (int frame = 0; frame <= frames; ++frame) {
                       manager.update();
                       anim.update(frame == 0 ? 0.0f : dt);
                       const std::span<const glm::mat4> m = anim.modelMatrices(id);
                       if (!anim.state(id).bound || m.empty()) return;
                       moved += anim.rootMotion(id).translation;
                       std::vector<glm::vec3>& row = out.emplace_back();
                       for (const char* name : joints) {
                           const int joint = anim.findJoint(id, name);
                           CHECK(joint >= 0, "%s: no joint %s", std::string(clip).c_str(), name);
                           row.push_back(joint >= 0 ? moved + glm::vec3(m[std::size_t(joint)][3]) : glm::vec3(0.0f));
                       }
                   }
               });
    return out;
}

const std::filesystem::path kCharacters = QUENCH_TEST_CHARACTER_DIR; // empty when the build had no Python

} // namespace

QUENCH_TEST(cook_skeleton_from_skins) {
    const std::filesystem::path gltf = writeSkinnedGltf(tmpPath("cook_skeleton"), "");
    Result<CookedAnimation> cooked = cookSkeleton(gltf);
    REQUIRE(cooked, "%s", cooked ? "" : cooked.error().c_str());
    CHECK(cooked->names == (std::vector<std::string>{"root", "hip", "knee", "socket"}),
          "joints: the skin's, and the socket below the knee (%zu)", cooked->names.size());
    Result<std::shared_ptr<const animation::Skeleton>> skeleton = animation::readSkeleton(cooked->file);
    REQUIRE(skeleton, "%s", skeleton ? "" : skeleton.error().c_str());
    const animation::Skeleton& s = **skeleton;
    CHECK(s.parent(s.findJoint("socket")) == s.findJoint("knee") && s.parent(s.findJoint("hip")) == s.findJoint("root"),
          "parents");
    CHECK(std::abs(s.restModelMatrices()[std::size_t(s.findJoint("knee"))][3].y - 0.5f) < 1e-6f, "the knee at rest");
    CHECK(cooked->inputs.size() == 2, "inputs: the glTF and its .bin (%zu)", cooked->inputs.size());
    Result<CookedAnimation> again = cookSkeleton(gltf);
    CHECK(again && again->file == cooked->file, "two cooks write the same bytes");
    CHECK(!cookSkeleton(tmpPath("cook_skeleton") / "missing.gltf"), "a missing file is an error");
}

QUENCH_TEST(cook_animation_keys_and_settings) {
    const std::filesystem::path dir = tmpPath("cook_animation");
    const std::filesystem::path gltf = writeSkinnedGltf(dir, kSettings);
    Result<CookedAnimation> skeleton = cookSkeleton(gltf);
    Result<CookedAnimation> clips = cookAnimation(gltf, {});
    REQUIRE(skeleton && clips, "%s", !skeleton ? skeleton.error().c_str() : clips ? "" : clips.error().c_str());
    CHECK(clips->names == (std::vector<std::string>{"bend", "pose"}), "%zu clips", clips->names.size());
    CHECK(std::ranges::any_of(clips->notes, [](const std::string& n) { return n.find("one pose") != n.npos; }),
          "the one-key clip is noted");
    CHECK(std::ranges::any_of(clips->inputs, [](const auto& p) { return p.filename() == "skinned.anim.json"; }),
          "the settings are an input (%zu inputs)", clips->inputs.size());
    Result<std::shared_ptr<const animation::ClipSet>> set = animation::readClipSet(clips->file);
    REQUIRE(set, "%s", set ? "" : set.error().c_str());
    const animation::Clip* bend = (*set)->find("bend");
    REQUIRE(bend && (*set)->find("pose"), "both clips");
    CHECK(std::abs(bend->duration() - 1.0f) < 1e-6f && !bend->loops() && (*set)->find("pose")->loops(),
          "bend: %.3f s, loops %d", bend->duration(), bend->loops());
    CHECK(bend->events().size() == 1 && bend->events()[0].name == "step" && bend->events()[0].value == 2.0f,
          "bend's event from the settings");
    Result<CookedAnimation> again = cookAnimation(gltf, {});
    CHECK(again && again->file == clips->file, "two cooks write the same bytes");

    // Linear (the knee), step (the hip) and the cubic spline (the root, h01(t) = 3t^2 - 2t^3) at a quarter, half and
    // three quarters.
    const float phases[] = {0.25f, 0.5f, 0.75f};
    const std::vector<Sampled> s = sampleCooked(dir, *skeleton, *clips, phases);
    REQUIRE(s.size() == 3, "sampled %zu times", s.size());
    const float rootX[] = {0.15625f, 0.5f, 0.84375f}, hipY[] = {1.0f, 1.2f, 1.2f};
    const float kneeAngle[] = {0.25f * 1.5707964f, 0.5f * 1.5707964f, 0.75f * 1.5707964f};
    for (int i = 0; i < 3; ++i) {
        const float angle = std::atan2(s[std::size_t(i)].kneeUp.z, s[std::size_t(i)].kneeUp.y);
        CHECK(std::abs(s[std::size_t(i)].root.x - rootX[i]) < 3e-3f, "t %.2f: root x %.4f, expected %.4f", phases[i],
              s[std::size_t(i)].root.x, rootX[i]);
        CHECK(std::abs(s[std::size_t(i)].hip.y - s[std::size_t(i)].root.y - hipY[i]) < 3e-3f,
              "t %.2f: hip y %.4f, expected %.4f", phases[i], s[std::size_t(i)].hip.y, hipY[i]);
        CHECK(std::abs(angle - kneeAngle[i]) < 0.01f, "t %.2f: knee angle %.4f, expected %.4f", phases[i], angle,
              kneeAngle[i]);
    }
}

QUENCH_TEST(cook_animation_errors) {
    const std::filesystem::path dir = tmpPath("cook_animation_errors");
    const std::filesystem::path gltf = writeSkinnedGltf(dir, R"({"clips": {"bend": {"loops": true}}})");
    Result<CookedAnimation> unknownKey = cookAnimation(gltf, {});
    CHECK(!unknownKey && unknownKey.error().find("loops") != std::string::npos, "an unknown setting: %s",
          unknownKey ? "accepted" : unknownKey.error().c_str());
    std::ofstream(dir / "skinned.anim.json", std::ios::binary) << R"({"clips": {"walk": {"loop": true}}})";
    CHECK(!cookAnimation(gltf, {}), "settings for a clip the file does not have");
    std::ofstream(dir / "skinned.anim.json", std::ios::binary) << R"({"clips": )";
    CHECK(!cookAnimation(gltf, {}), "broken JSON");
    CHECK(!cookAnimation(dir / "missing.gltf", {}), "a missing file");
    AnimationOptions otherSkeleton;
    otherSkeleton.skeleton = dir / "missing.gltf";
    CHECK(!cookAnimation(gltf, otherSkeleton), "a missing skeleton file");
    std::filesystem::remove(dir / "skinned.anim.json");
    CHECK(cookAnimation(gltf, {}), "without settings");
}

// Morph target weights: a mesh node without a skin ("face", which becomes the skeleton's joint) with two targets
// ("smile" from extras.targetNames, the second unnamed: "face.target1"), animated linear (smile 0 to 1, the other 1 to
// 0), step (smile 0.2, 0.8, 0.4) and as a cubic spline with zero tangents (smile to 1, the other to 0.5); weights of
// a node without a mesh are dropped with a note.
QUENCH_TEST(cook_animation_morph_weights) {
    const std::filesystem::path dir = tmpPath("cook_animation_weights");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    GltfWriter w;
    const int positions = w.add(std::vector<float>{0, 0, 0, 1, 0, 0, 0, 1, 0}, 3, "VEC3", kFloat,
                                R"(, "min": [0, 0, 0], "max": [1, 1, 0])");
    const int up = w.add(std::vector<float>{0, 0, 0, 0, 0, 0, 0, 0.5f, 0}, 3, "VEC3", kFloat,
                         R"(, "min": [0, 0, 0], "max": [0, 0.5, 0])");
    const int side = w.add(std::vector<float>{0, 0, 0, 0.5f, 0, 0, 0, 0, 0}, 3, "VEC3", kFloat,
                           R"(, "min": [0, 0, 0], "max": [0.5, 0, 0])");
    const int indices = w.add(std::vector<std::uint16_t>{0, 1, 2}, 3, "SCALAR", kUnsignedShort);
    const int linearTimes = w.add(std::vector<float>{0, 1}, 2, "SCALAR", kFloat, R"(, "min": [0], "max": [1])");
    const int linearWeights = w.add(std::vector<float>{0, 1, 1, 0}, 4, "SCALAR", kFloat);
    const int stepTimes = w.add(std::vector<float>{0, 0.5f, 1}, 3, "SCALAR", kFloat, R"(, "min": [0], "max": [1])");
    const int stepWeights = w.add(std::vector<float>{0.2f, 0, 0.8f, 0, 0.4f, 0}, 6, "SCALAR", kFloat);
    const int cubicWeights = w.add(std::vector<float>{0, 0, 0, 0, 0, 0, 0, 0, 1, 0.5f, 0, 0}, 12, "SCALAR", kFloat);
    const std::string json = std::format(
        R"({{"asset": {{"version": "2.0"}}, "scene": 0, "scenes": [{{"nodes": [0, 1]}}],
"nodes": [{{"name": "face", "mesh": 0}}, {{"name": "empty"}}],
"meshes": [{{"name": "face", "extras": {{"targetNames": ["smile"]}},
  "primitives": [{{"attributes": {{"POSITION": {}}}, "indices": {}, "targets": [{{"POSITION": {}}}, {{"POSITION": {}}}]}}]}}],
"animations": [
  {{"name": "linear", "channels": [{{"sampler": 0, "target": {{"node": 0, "path": "weights"}}}},
    {{"sampler": 0, "target": {{"node": 1, "path": "weights"}}}}],
   "samplers": [{{"input": {}, "output": {}}}]}},
  {{"name": "step", "channels": [{{"sampler": 0, "target": {{"node": 0, "path": "weights"}}}}],
   "samplers": [{{"input": {}, "output": {}, "interpolation": "STEP"}}]}},
  {{"name": "cubic", "channels": [{{"sampler": 0, "target": {{"node": 0, "path": "weights"}}}}],
   "samplers": [{{"input": {}, "output": {}, "interpolation": "CUBICSPLINE"}}]}}],
"buffers": [{{"uri": "face.bin", "byteLength": {}}}], "bufferViews": [{}], "accessors": [{}]}})",
        positions, indices, up, side, linearTimes, linearWeights, stepTimes, stepWeights, linearTimes, cubicWeights,
        w.bin.size(), join(w.views), join(w.accessors));
    std::ofstream(dir / "face.gltf", std::ios::binary) << json;
    std::ofstream(dir / "face.bin", std::ios::binary)
        .write(reinterpret_cast<const char*>(w.bin.data()), std::streamsize(w.bin.size()));

    Result<CookedAnimation> skeleton = cookSkeleton(dir / "face.gltf");
    Result<CookedAnimation> clips = cookAnimation(dir / "face.gltf", {});
    REQUIRE(skeleton && clips, "%s", !skeleton ? skeleton.error().c_str() : clips ? "" : clips.error().c_str());
    CHECK(std::ranges::any_of(skeleton->names, [](const std::string& n) { return n == "face"; }),
          "the animated mesh node is a joint");
    CHECK(std::ranges::any_of(clips->notes,
                              [](const std::string& n) { return n.find("without blend shapes") != n.npos; }),
          "the weights of a node without a mesh are noted");
    Result<std::shared_ptr<const animation::ClipSet>> set = animation::readClipSet(clips->file);
    REQUIRE(set && (*set)->find("linear") && (*set)->find("step") && (*set)->find("cubic"), "%s",
            set ? "the three clips" : set.error().c_str());
    CHECK(std::ranges::equal((*set)->find("linear")->channels(), std::vector<std::string>{"smile", "face.target1"}),
          "channels named like the model's blend shapes");
    Result<CookedAnimation> again = cookAnimation(dir / "face.gltf", {});
    CHECK(again && again->file == clips->file, "two cooks write the same bytes");

    struct Expected {
        const char* clip;
        float phase, smile, other;
    };
    const Expected expected[] = {{"linear", 0.25f, 0.25f, 0.75f}, {"linear", 0.75f, 0.75f, 0.25f},
                                 {"step", 0.25f, 0.2f, 0.0f},     {"step", 0.75f, 0.8f, 0.0f},
                                 {"step", 1.0f, 0.4f, 0.0f},      {"cubic", 0.25f, 0.15625f, 0.078125f},
                                 {"cubic", 0.5f, 0.5f, 0.25f},    {"cubic", 0.75f, 0.84375f, 0.421875f}};
    for (const Expected& e : expected)
        withCooked(dir / e.clip, *skeleton, *clips, e.clip, false,
                   [&](assets::AssetManager& manager, animation::AnimationSystem& anim, animation::CharacterId id) {
                       const int channels = anim.addChannels(id, std::vector<std::string>{"smile", "face.target1"});
                       anim.setPhase(id, e.phase);
                       manager.update();
                       anim.update(0.0f);
                       const std::span<const float> v = anim.channels(id, channels);
                       REQUIRE(anim.state(id).bound && v.size() == 2, "%s: bound", e.clip);
                       CHECK(std::abs(v[0] - e.smile) < 3e-3f && std::abs(v[1] - e.other) < 3e-3f,
                             "%s at %.2f: %.4f, %.4f (expected %.4f, %.4f)", e.clip, e.phase, v[0], v[1], e.smile,
                             e.other);
                   });
}

// ---- retargeting

namespace {

using animation::ClipDesc;
using animation::SkeletonDesc;

glm::quat axisAngle(float angle, glm::vec3 axis) { return glm::angleAxis(angle, glm::normalize(axis)); }

template <class V>
V sampleKeys(const std::vector<animation::Key<V>>& keys, float time, const V& rest) {
    if (keys.empty()) return rest;
    if (time <= keys.front().time) return keys.front().value;
    if (time >= keys.back().time) return keys.back().value;
    std::size_t b = 1;
    while (keys[b].time < time) ++b;
    const float u = (time - keys[b - 1].time) / (keys[b].time - keys[b - 1].time);
    if constexpr (std::is_same_v<V, glm::quat>) {
        const glm::quat to = glm::dot(keys[b - 1].value, keys[b].value) < 0.0f ? -keys[b].value : keys[b].value;
        return glm::normalize(keys[b - 1].value * (1.0f - u) + to * u);
    } else {
        return keys[b - 1].value + (keys[b].value - keys[b - 1].value) * u;
    }
}

// Model matrices of a clip description at a time (linear keys, normalized-linear rotations, as the runtime).
std::vector<glm::mat4> modelAt(const SkeletonDesc& skeleton, const ClipDesc& clip, float time) {
    std::vector<glm::mat4> out(skeleton.joints.size());
    for (std::size_t j = 0; j < out.size(); ++j) {
        const animation::Transform& rest = skeleton.joints[j].rest;
        const glm::mat4 m =
            glm::translate(glm::mat4(1.0f), sampleKeys(clip.tracks[j].translations, time, rest.translation)) *
            glm::mat4_cast(sampleKeys(clip.tracks[j].rotations, time, rest.rotation));
        const int p = skeleton.joints[j].parent;
        out[j] = p >= 0 ? out[std::size_t(p)] * m : m;
    }
    return out;
}

glm::vec3 at(const std::vector<glm::mat4>& model, int joint) { return glm::vec3(model[std::size_t(joint)][3]); }

// root > hip > knee > foot, and an arm hanging from the hip (arm > hand); one clip that walks, bends the knee,
// sways the hip and swings the arm, with root motion and an event.
SkeletonDesc sourceSkeleton() {
    SkeletonDesc s;
    s.joints = {{"root", -1, {}},
                {"hip", 0, {{0, 1, 0}}},
                {"knee", 1, {{0, -0.5f, 0}}},
                {"foot", 2, {{0, -0.5f, 0}}},
                {"arm", 1, {{0.2f, 0.5f, 0}}},
                {"hand", 4, {{0, -0.3f, 0}}}};
    return s;
}

ClipDesc sourceClip() {
    ClipDesc c;
    c.name = "walk";
    c.duration = 1.0f;
    c.tracks.resize(6);
    c.tracks[0].translations = {{0.0f, {0, 0, 0}}, {1.0f, {1, 0, 0}}};
    c.tracks[1].translations = {{0.0f, {0, 1, 0}}, {0.5f, {0, 0.9f, 0}}, {1.0f, {0, 1, 0}}};
    c.tracks[1].rotations = {
        {0.0f, {1, 0, 0, 0}}, {0.5f, axisAngle(0.3f, {0, 1, 0}) * axisAngle(0.1f, {0, 0, 1})}, {1.0f, {1, 0, 0, 0}}};
    c.tracks[2].rotations = {
        {0.0f, {1, 0, 0, 0}}, {0.5f, axisAngle(0.8f, {1, 0, 0})}, {1.0f, axisAngle(0.2f, {1, 0, 0})}};
    c.tracks[4].rotations = {{0.0f, axisAngle(0.2f, {0, 0, 1})}, {1.0f, axisAngle(-0.6f, {1, 0, 0})}};
    c.events = {{0.25f, "footstep", 1.0f}};
    c.rootMotion = animation::RootMotionDesc{"root", false};
    return c;
}

} // namespace

QUENCH_TEST(cook_retarget_map_and_errors) {
    Result<RetargetMap> map = parseRetargetMap(
        R"({"joints": {"Root": "root", "Hips": "pelvis"}, "translations": ["Root", "Hips"], "scale": "Hips"})");
    REQUIRE(map, "%s", map ? "" : map.error().c_str());
    CHECK(map->joints.size() == 2 &&
              std::ranges::find(map->joints, std::pair<std::string, std::string>{"Hips", "pelvis"}) !=
                  map->joints.end(),
          "joints: %zu", map->joints.size());
    CHECK(map->translations == (std::vector<std::string>{"Root", "Hips"}) && map->scaleJoint == "Hips" &&
              map->scale == 0.0f,
          "translations and the scale joint");
    Result<RetargetMap> number = parseRetargetMap(R"({"joints": {"a": "b"}, "scale": 1.5})");
    CHECK(number && number->scale == 1.5f && number->scaleJoint.empty(), "a scale as a number");
    for (const char* text :
         {R"({"joints": {"a": "b"}, "scales": 2})", R"({"joints": {}})", R"({"joints": {"a": 3}})",
          R"({"joints": {"a": "b"}, "translations": ["c"]})", R"({"joints": {"a": "b"}, "scale": -1})",
          R"({"joints": {"a": "b"}, "scale": "c"})", R"({"joints": )", R"(["a"])"})
        CHECK(!parseRetargetMap(text), "accepted: %s", text);

    const SkeletonDesc source = sourceSkeleton();
    const ClipDesc clip = sourceClip();
    const auto retarget = [&](std::string_view text, std::span<const ClipDesc> clips) -> Result<std::vector<ClipDesc>> {
        Result<RetargetMap> m = parseRetargetMap(text);
        if (!m) return Error{"the map: " + m.error()};
        return retargetClips(source, source, clips, *m, nullptr);
    };
    const ClipDesc one[] = {clip};
    Result<std::vector<ClipDesc>> missingTarget = retarget(R"({"joints": {"Ankle": "foot", "root": "root"}})", one);
    CHECK(!missingTarget && missingTarget.error().find("Ankle") != std::string::npos, "a joint the target lacks: %s",
          missingTarget ? "accepted" : missingTarget.error().c_str());
    Result<std::vector<ClipDesc>> missingSource = retarget(R"({"joints": {"foot": "ankle", "root": "root"}})", one);
    CHECK(!missingSource && missingSource.error().find("ankle") != std::string::npos, "a joint the source lacks: %s",
          missingSource ? "accepted" : missingSource.error().c_str());
    Result<std::vector<ClipDesc>> noRootMotion = retarget(R"({"joints": {"hip": "hip"}})", one);
    CHECK(!noRootMotion && noRootMotion.error().find("root motion") != std::string::npos,
          "the root motion joint not mapped: %s", noRootMotion ? "accepted" : noRootMotion.error().c_str());
    ClipDesc short_ = clip;
    short_.tracks.pop_back();
    const ClipDesc shortOne[] = {short_};
    CHECK(!retarget(R"({"joints": {"root": "root"}})", shortOne), "a clip with too few tracks");
}

QUENCH_TEST(cook_retarget_onto_itself) {
    const SkeletonDesc skeleton = sourceSkeleton();
    ClipDesc walk = sourceClip();
    walk.channels = {{"blink", {{0.0f, 0.0f}, {0.5f, 1.0f}}}};
    const ClipDesc clips[] = {walk};
    Result<RetargetMap> map = parseRetargetMap(R"({"joints": {"root": "root", "hip": "hip", "knee": "knee",
        "foot": "foot", "arm": "arm", "hand": "hand"}, "translations": ["root", "hip"]})");
    REQUIRE(map, "%s", map ? "" : map.error().c_str());
    std::vector<std::string> notes;
    Result<std::vector<ClipDesc>> out = retargetClips(skeleton, skeleton, clips, *map, &notes);
    REQUIRE(out && out->size() == 1, "%s", out ? "" : out.error().c_str());
    const ClipDesc& c = (*out)[0];
    CHECK(notes.empty(), "no notes (%zu)", notes.size());
    CHECK(c.name == "walk" && c.duration == 1.0f && c.loop && c.events.size() == 1 && c.events[0].name == "footstep" &&
              c.rootMotion && c.rootMotion->joint == "root" && c.channels.size() == 1 &&
              c.channels[0].name == "blink" && c.channels[0].keys.size() == 2 && c.channels[0].keys[1].value == 1.0f,
          "name, duration, loop, events, root motion and channels copied");
    float worst = 0.0f;
    for (int i = 0; i <= 60; ++i) {
        const float t = float(i) / 60.0f;
        const std::vector<glm::mat4> a = modelAt(skeleton, clips[0], t), b = modelAt(skeleton, c, t);
        for (std::size_t j = 0; j < a.size(); ++j)
            for (int k = 0; k < 4; ++k) worst = std::max(worst, glm::length(a[j][k] - b[j][k]));
    }
    std::printf("retarget onto itself: largest difference %.7f\n", worst);
    CHECK(worst < 5e-4f, "the same pose at 61 times: largest difference %.6f", worst);
}

QUENCH_TEST(cook_retarget_proportions_and_rest_poses) {
    // The target: other names, 1.5 times the size, the knee's rest turned by half a turn about X (its child lies
    // along its +Y), an unmapped joint above a T-pose arm whose rest points along +X, 1.5 times as long.
    const SkeletonDesc source = sourceSkeleton();
    SkeletonDesc target;
    target.joints = {{"Root", -1, {}},
                     {"Hips", 0, {{0, 1.5f, 0}}},
                     {"Knee", 1, {{0, -0.75f, 0}, axisAngle(glm::pi<float>(), {1, 0, 0})}},
                     {"Foot", 2, {{0, 0.75f, 0}}},
                     {"Chest", 1, {{0, 0.2f, 0}}},
                     {"Arm", 4, {{0.3f, 0.25f, 0}, axisAngle(-0.5f * glm::pi<float>(), {0, 0, 1})}},
                     {"Hand", 5, {{0, 0.45f, 0}}}};
    const ClipDesc clips[] = {sourceClip()};
    Result<RetargetMap> map = parseRetargetMap(R"({"joints": {"Root": "root", "Hips": "hip", "Knee": "knee",
        "Foot": "foot", "Arm": "arm", "Hand": "hand"}, "translations": ["Root", "Hips"], "scale": "Hips"})");
    REQUIRE(map, "%s", map ? "" : map.error().c_str());
    std::vector<std::string> notes;
    Result<std::vector<ClipDesc>> out = retargetClips(source, target, clips, *map, &notes);
    REQUIRE(out && out->size() == 1, "%s", out ? "" : out.error().c_str());
    const ClipDesc& c = (*out)[0];
    CHECK(c.rootMotion && c.rootMotion->joint == "Root", "the root motion joint renamed");
    CHECK(notes.size() == 1 && notes[0].find("Chest") != std::string::npos, "the unmapped joint is noted");

    // At the keys (30 per second and the source's) and between them: the foot 1.5 times as far from the origin
    // (the root motion, the hips' height and the leg scaled), the hand 1.5 times as far from the arm's joint.
    float atKeys = 0.0f, between = 0.0f, chest = 0.0f;
    for (int i = 0; i <= 60; ++i) {
        const float t = float(i) / 60.0f;
        const std::vector<glm::mat4> s = modelAt(source, clips[0], t), r = modelAt(target, c, t);
        const float e = std::max(glm::length(at(r, 3) - 1.5f * at(s, 3)),
                                 glm::length((at(r, 6) - at(r, 5)) - 1.5f * (at(s, 5) - at(s, 4))));
        (i % 2 == 0 ? atKeys : between) = std::max(i % 2 == 0 ? atKeys : between, e);
        chest = std::max(
            chest, glm::length(glm::vec3(r[4] * glm::vec4(0, 1, 0, 0)) - glm::vec3(r[1] * glm::vec4(0, 1, 0, 0))));
    }
    std::printf("retarget proportions: end effectors at the keys %.7f m, between them %.7f m, unmapped joint %.7f\n",
                atKeys, between, chest);
    CHECK(atKeys < 1e-5f, "at the keys: largest end effector error %.6f m", atKeys);
    CHECK(between < 5e-4f, "between the keys: largest end effector error %.6f m", between);
    CHECK(chest < 1e-5f, "the unmapped joint keeps its rest relative to its parent (%.6f)", chest);
}

QUENCH_TEST(cook_retarget_mannequin_onto_strider) {
    if (kCharacters.empty()) QUENCH_SKIP("the build found no Python: the demo's characters were not written");
    const std::filesystem::path mannequin = kCharacters / "mannequin.gltf", strider = kCharacters / "strider.gltf";
    Result<CookedAnimation> mSkeleton = cookSkeleton(mannequin), sSkeleton = cookSkeleton(strider);
    Result<CookedAnimation> mClips = cookAnimation(mannequin, {});
    AnimationOptions options;
    options.skeleton = strider;
    options.retarget = kCharacters / "strider.retarget.json";
    Result<CookedAnimation> sClips = cookAnimation(mannequin, options);
    REQUIRE(mSkeleton && sSkeleton && mClips && sClips, "%s",
            !mSkeleton   ? mSkeleton.error().c_str()
            : !sSkeleton ? sSkeleton.error().c_str()
            : !mClips    ? mClips.error().c_str()
            : sClips     ? ""
                         : sClips.error().c_str());
    CHECK(sClips->names == mClips->names, "the same %zu clips", sClips->names.size());
    CHECK(std::ranges::any_of(sClips->notes, [](const std::string& n) { return n.find("Spine2") != n.npos; }),
          "the unmapped Spine2 is noted");
    CHECK(std::ranges::any_of(sClips->inputs, [](const auto& p) { return p.filename() == "strider.retarget.json"; }),
          "the bone map is an input (%zu inputs)", sClips->inputs.size());
    Result<CookedAnimation> again = cookAnimation(mannequin, options);
    CHECK(again && again->file == sClips->file, "two cooks write the same bytes");
    AnimationOptions noSkeleton;
    noSkeleton.retarget = options.retarget;
    CHECK(!cookAnimation(mannequin, noSkeleton), "a bone map without the target's skeleton");

    // Two cycles of the walk at 120 Hz on both characters, through the runtime.
    Result<std::shared_ptr<const animation::ClipSet>> set = animation::readClipSet(mClips->file);
    REQUIRE(set && (*set)->find("walk"), "the walk");
    const float dt = 1.0f / 120.0f, period = (*set)->find("walk")->duration();
    const int frames = int(std::lround(2.0f * period / dt));
    const char* const mJoints[] = {"pelvis",     "thigh_l", "foot_l",     "thigh_r", "foot_r",
                                   "upperarm_l", "hand_l",  "upperarm_r", "hand_r"};
    const char* const sJoints[] = {"Hips",    "LeftUpLeg", "LeftFoot", "RightUpLeg", "RightFoot",
                                   "LeftArm", "LeftHand",  "RightArm", "RightHand"};
    const auto m = playCooked(tmpPath("retarget_mannequin"), *mSkeleton, *mClips, "walk", mJoints, frames, dt);
    const auto s = playCooked(tmpPath("retarget_strider"), *sSkeleton, *sClips, "walk", sJoints, frames, dt);
    REQUIRE(m.size() == std::size_t(frames + 1) && s.size() == m.size(), "played %zu and %zu frames", m.size(),
            s.size());

    // The strider's legs and hips are 1.15 times the mannequin's, its arms 1.1 times: its hips' height, its feet in
    // world space (with the root motion), its feet from its hip joints and its hands from its shoulders scale so.
    constexpr float kLeg = 1.15f, kArm = 1.1f;
    float hips = 0.0f, feet = 0.0f, legs = 0.0f, arms = 0.0f;
    for (std::size_t f = 0; f < m.size(); ++f) {
        hips = std::max(hips, std::abs(s[f][0].y - kLeg * m[f][0].y));
        for (std::size_t side = 0; side < 2; ++side) {
            const std::size_t hip = 1 + 2 * side, foot = 2 + 2 * side, arm = 5 + 2 * side, hand = 6 + 2 * side;
            feet = std::max(feet, glm::length(s[f][foot] - kLeg * m[f][foot]));
            legs = std::max(legs, glm::length((s[f][foot] - s[f][hip]) - kLeg * (m[f][foot] - m[f][hip])));
            arms = std::max(arms, glm::length((s[f][hand] - s[f][arm]) - kArm * (m[f][hand] - m[f][arm])));
        }
    }
    const glm::vec3 mTravel = m.back()[0] - m.front()[0], sTravel = s.back()[0] - s.front()[0];
    // Foot contact: the frames where the mannequin's foot stays within 0.5 mm of the last frame's position (planted),
    // how far each foot moves per frame over them, and how far it gets from where its run of planted frames started
    // (the drift of a stance).
    int planted = 0, stances = 0;
    float mSlide = 0.0f, sSlide = 0.0f, mDrift = 0.0f, sDrift = 0.0f;
    for (const std::size_t foot : {std::size_t(2), std::size_t(4)}) {
        constexpr std::size_t kNone = ~std::size_t(0);
        std::size_t start = kNone;
        for (std::size_t f = 1; f < m.size(); ++f) {
            if (glm::length(m[f][foot] - m[f - 1][foot]) >= 5e-4f) {
                start = kNone;
                continue;
            }
            if (start == kNone) {
                start = f - 1;
                ++stances;
            }
            ++planted;
            mSlide = std::max(mSlide, glm::length(m[f][foot] - m[f - 1][foot]));
            sSlide = std::max(sSlide, glm::length(s[f][foot] - s[f - 1][foot]));
            mDrift = std::max(mDrift, glm::length(m[f][foot] - m[start][foot]));
            sDrift = std::max(sDrift, glm::length(s[f][foot] - s[start][foot]));
        }
    }
    std::printf("retarget walk: hips %.4f, feet %.4f, legs %.4f, arms %.4f m; travel %.4f / %.4f m; %d planted "
                "frames in %d stances, slide per frame %.5f / %.5f m, drift %.4f / %.4f m (strider / mannequin)\n",
                hips, feet, legs, arms, glm::length(sTravel), glm::length(mTravel), planted, stances, sSlide, mSlide,
                sDrift, mDrift);
    CHECK(hips < 3e-3f, "the hips' height: largest error %.4f m", hips);
    CHECK(legs < 5e-3f, "the feet from the hip joints: largest error %.4f m", legs);
    CHECK(arms < 5e-3f, "the hands from the shoulders: largest error %.4f m", arms);
    CHECK(feet < 1.5e-2f, "the feet in world space: largest error %.4f m", feet);
    CHECK(std::abs(glm::length(sTravel) - kLeg * glm::length(mTravel)) < 5e-3f, "two cycles: %.4f m, expected %.4f m",
          glm::length(sTravel), kLeg * glm::length(mTravel));
    CHECK(planted > frames / 2, "planted foot frames: %d of %d", planted, 2 * frames);
    CHECK(sSlide < 1e-3f, "the strider's planted feet: largest motion per frame %.5f m", sSlide);
    CHECK(sDrift < kLeg * mDrift + 3e-3f, "the strider's stances drift %.4f m, the mannequin's %.4f m", sDrift, mDrift);
}

QUENCH_TEST(cook_skinned_model) {
    JobSystem jobs(JobSystemDesc{.workerThreads = 0});
    const std::filesystem::path gltf = writeSkinnedGltf(tmpPath("cook_skinned_model"), "");
    Result<CookedModel> cooked = cookModel(gltf, "m", {}, jobs);
    REQUIRE(cooked, "%s", cooked ? "" : cooked.error().c_str());
    const assets::ModelData& model = cooked->model;
    REQUIRE(model.skins.size() == 1 && model.meshes.size() == 1, "%zu skins, %zu meshes", model.skins.size(),
            model.meshes.size());
    CHECK(model.skins[0].joints == (std::vector<std::string>{"root", "hip", "knee"}), "the skin's joints");
    CHECK(model.skins[0].inverseBindMatrices.size() == 3 &&
              std::abs(model.skins[0].inverseBindMatrices[1][3].y + 1.0f) < 1e-6f,
          "inverse bind matrices");
    const assets::ModelMesh& mesh = model.meshes[0];
    REQUIRE(mesh.skin == 0 && mesh.skinning.size() == mesh.vertices.size(), "skinned mesh: skin %d, %zu weights",
            mesh.skin, mesh.skinning.size());
    bool sums = true, split = false;
    for (std::size_t v = 0; v < mesh.vertices.size(); ++v) {
        const assets::ModelSkinVertex& w = mesh.skinning[v];
        sums = sums && w.weights[0] + w.weights[1] + w.weights[2] + w.weights[3] == 65535;
        if (mesh.vertices[v].position.y < 0.5f)
            split = split || (w.joints[0] == 2 && w.weights[0] == 49151 && w.joints[1] == 1 && w.weights[1] == 16384);
    }
    CHECK(sums && split, "weights sum to 65535 (%d), 0.75 / 0.25 quantized (%d)", sums, split);
    Result<assets::ModelData> read = assets::readModel(modelBytes(model));
    CHECK(read && read->skins.size() == 1 && read->meshes[0].skinning.size() == mesh.skinning.size(),
          "a skinned model reads back");
    Result<CookedModel> scaled = cookModel(gltf, "m", {.scale = 2.0f}, jobs);
    CHECK(!scaled && scaled.error().find("--scale") != std::string::npos, "scale with skins: %s",
          scaled ? "accepted" : scaled.error().c_str());
}

// A quad with uvs: MikkTSpace tangents where the file has none (along +u, the bitangent toward -v), the file's own
// where it has TANGENT (here deliberately not MikkTSpace's), turned around under a mirroring node.
QUENCH_TEST(cook_model_tangents) {
    JobSystem jobs(JobSystemDesc{.workerThreads = 0});
    const std::filesystem::path dir = tmpPath("cook_tangents");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto write = [&](const char* name, bool tangents, const char* node) {
        GltfWriter w;
        const int positions = w.add(std::vector<float>{0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 1}, 4, "VEC3", kFloat,
                                    R"(, "min": [0, 0, 0], "max": [1, 0, 1])");
        const int normals = w.add(std::vector<float>{0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0}, 4, "VEC3", kFloat);
        const int uvs = w.add(std::vector<float>{0, 0, 1, 0, 0, 1, 1, 1}, 4, "VEC2", kFloat);
        const int given =
            w.add(std::vector<float>{0, 0, 1, -1, 0, 0, 1, -1, 0, 0, 1, -1, 0, 0, 1, -1}, 4, "VEC4", kFloat);
        const int indices = w.add(std::vector<std::uint16_t>{0, 2, 1, 1, 2, 3}, 6, "SCALAR", kUnsignedShort);
        const std::string attributes =
            std::format(R"("POSITION": {}, "NORMAL": {}, "TEXCOORD_0": {}{})", positions, normals, uvs,
                        tangents ? std::format(R"(, "TANGENT": {})", given) : std::string());
        const std::string json = std::format(
            R"({{"asset": {{"version": "2.0"}}, "scene": 0, "scenes": [{{"nodes": [0]}}], "nodes": [{{"mesh": 0{}}}],
"meshes": [{{"primitives": [{{"attributes": {{{}}}, "indices": {}}}]}}],
"buffers": [{{"uri": "{}.bin", "byteLength": {}}}], "bufferViews": [{}], "accessors": [{}]}})",
            node, attributes, indices, name, w.bin.size(), join(w.views), join(w.accessors));
        std::ofstream(dir / std::format("{}.gltf", name), std::ios::binary) << json;
        std::ofstream(dir / std::format("{}.bin", name), std::ios::binary)
            .write(reinterpret_cast<const char*>(w.bin.data()), std::streamsize(w.bin.size()));
        return dir / std::format("{}.gltf", name);
    };
    const auto tangentsOf = [&](const std::filesystem::path& gltf) {
        Result<CookedModel> cooked = cookModel(gltf, "m", {.lods = 1}, jobs);
        std::vector<glm::vec4> out;
        if (cooked && cooked->model.meshes.size() == 1)
            for (const assets::ModelVertex& v : cooked->model.meshes[0].vertices) out.push_back(v.tangent);
        return out;
    };
    const auto all = [](const std::vector<glm::vec4>& tangents, const glm::vec4& expected) {
        bool same = !tangents.empty();
        for (const glm::vec4& t : tangents) same = same && glm::length(t - expected) < 1e-4f;
        return same;
    };
    CHECK(all(tangentsOf(write("generated", false, "")), {1, 0, 0, 1}), "generated: +u with w 1");
    CHECK(all(tangentsOf(write("given", true, "")), {0, 0, 1, -1}), "the file's tangents kept");
    CHECK(all(tangentsOf(write("mirrored", true, R"(, "scale": [-1, 1, 1])")), {0, 0, 1, 1}),
          "a mirroring node turns w around");
}

// KHR_materials_clearcoat: factor and roughness survive the cook and the file, its textures are left out with a note.
QUENCH_TEST(cook_model_clear_coat) {
    JobSystem jobs(JobSystemDesc{.workerThreads = 0});
    const std::filesystem::path dir = tmpPath("cook_clear_coat");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    GltfWriter w;
    const int positions = w.add(std::vector<float>{0, 0, 0, 1, 0, 0, 0, 0, 1}, 3, "VEC3", kFloat,
                                R"(, "min": [0, 0, 0], "max": [1, 0, 1])");
    const int indices = w.add(std::vector<std::uint16_t>{0, 2, 1}, 3, "SCALAR", kUnsignedShort);
    const auto primitive = [&](int material) {
        return std::format(R"({{"attributes": {{"POSITION": {}}}, "indices": {}, "material": {}}})", positions, indices,
                           material);
    };
    std::ofstream(dir / "hull.gltf", std::ios::binary) << std::format(
        R"({{"asset": {{"version": "2.0"}}, "scene": 0, "scenes": [{{"nodes": [0]}}], "nodes": [{{"mesh": 0}}],
"extensionsUsed": ["KHR_materials_clearcoat"],
"materials": [{{"name": "matt"}}, {{"name": "lacquer", "extensions": {{"KHR_materials_clearcoat": {{
"clearcoatFactor": 0.8, "clearcoatRoughnessFactor": 0.2}}}}}}],
"meshes": [{{"primitives": [{}, {}]}}],
"buffers": [{{"uri": "hull.bin", "byteLength": {}}}], "bufferViews": [{}], "accessors": [{}]}})",
        primitive(0), primitive(1), w.bin.size(), join(w.views), join(w.accessors));
    std::ofstream(dir / "hull.bin", std::ios::binary)
        .write(reinterpret_cast<const char*>(w.bin.data()), std::streamsize(w.bin.size()));
    Result<CookedModel> cooked = cookModel(dir / "hull.gltf", "hull", {.lods = 1}, jobs);
    REQUIRE(cooked, "%s", cooked.error().c_str());
    Result<std::vector<std::uint8_t>> file = assets::writeModel(cooked->model);
    REQUIRE(file, "%s", file.error().c_str());
    Result<assets::ModelData> read = assets::readModel(*file);
    REQUIRE(read, "%s", read.error().c_str());
    int seen = 0;
    for (const assets::ModelMaterial& m : read->materials) {
        const bool lacquer = m.name == "lacquer";
        seen += lacquer;
        CHECK(std::abs(m.clearCoat - (lacquer ? 0.8f : 0.0f)) < 0.003f, "%s: coat %.3f", m.name.c_str(),
              double(m.clearCoat));
        if (lacquer)
            CHECK(std::abs(m.clearCoatRoughness - 0.2f) < 0.003f, "roughness %.3f", double(m.clearCoatRoughness));
    }
    CHECK(seen == 1 && read->materials.size() == 2, "%d of %zu materials", seen, read->materials.size());
}

// Blend shapes: a 3 x 3 grid on the xz plane, its center vertex doubled (the copy used by one quad, its "bump" offset
// different, so welding must keep it), two targets ("bump" from extras.targetNames: the center up, normal and
// tangent offsets; the second unnamed: a shear in x, positions only), on two nodes (the second scaled by 2 in x, its
// own weights).
QUENCH_TEST(cook_model_morph_targets) {
    JobSystem jobs(JobSystemDesc{.workerThreads = 0});
    const std::filesystem::path dir = tmpPath("cook_morph_targets");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    std::vector<glm::vec3> grid;
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i) grid.push_back({0.5f * float(i), 0.0f, 0.5f * float(j)});
    grid.push_back(grid[4]);
    const auto bumpNormal = [](const glm::vec3& p) { return 0.6f * glm::vec3(p.x - 0.5f, 0.0f, p.z - 0.5f); };
    const auto write = [&](const char* name, bool given) {
        GltfWriter w;
        std::vector<float> positions, normals, uvs, tangents, bump, bumpNormals, bumpTangents, shear;
        for (std::size_t v = 0; v < grid.size(); ++v) {
            const glm::vec3 p = grid[v];
            positions.insert(positions.end(), {p.x, p.y, p.z});
            normals.insert(normals.end(), {0, 1, 0});
            uvs.insert(uvs.end(), {p.x, p.z});
            tangents.insert(tangents.end(), {1, 0, 0, 1});
            bump.insert(bump.end(), {0, v == 4 ? 0.5f : v == 9 ? 0.25f : 0.0f, 0});
            const glm::vec3 n = bumpNormal(p);
            bumpNormals.insert(bumpNormals.end(), {n.x, n.y, n.z});
            bumpTangents.insert(bumpTangents.end(), {0, 0, 0.5f});
            shear.insert(shear.end(), {0.1f * p.z, 0, 0});
        }
        std::vector<std::uint16_t> indices;
        for (int j = 0; j < 2; ++j)
            for (int i = 0; i < 2; ++i) {
                const auto at = [&](int x, int z) {
                    const int v = z * 3 + x;
                    return std::uint16_t(v == 4 && i == 1 && j == 1 ? 9 : v);
                };
                indices.insert(indices.end(),
                               {at(i, j), at(i, j + 1), at(i + 1, j), at(i + 1, j), at(i, j + 1), at(i + 1, j + 1)});
            }
        const int count = int(grid.size());
        const std::string bounds = R"(, "min": [0, 0, 0], "max": [1, 0, 1])";
        const int p = w.add(positions, count, "VEC3", kFloat, bounds);
        const int n = w.add(normals, count, "VEC3", kFloat);
        const int uv = w.add(uvs, count, "VEC2", kFloat);
        const int t = w.add(tangents, count, "VEC4", kFloat);
        const int b = w.add(bump, count, "VEC3", kFloat, R"(, "min": [0, 0, 0], "max": [0, 0.5, 0])");
        const int bn = w.add(bumpNormals, count, "VEC3", kFloat);
        const int bt = w.add(bumpTangents, count, "VEC3", kFloat);
        const int s = w.add(shear, count, "VEC3", kFloat, R"(, "min": [0, 0, 0], "max": [0.1, 0, 0])");
        const int i = w.add(indices, int(indices.size()), "SCALAR", kUnsignedShort);
        const std::string attributes =
            given ? std::format(R"("POSITION": {}, "NORMAL": {}, "TEXCOORD_0": {}, "TANGENT": {})", p, n, uv, t)
                  : std::format(R"("POSITION": {}, "TEXCOORD_0": {})", p, uv);
        const std::string bumpTarget =
            given ? std::format(R"({{"POSITION": {}, "NORMAL": {}, "TANGENT": {}}})", b, bn, bt)
                  : std::format(R"({{"POSITION": {}}})", b);
        const std::string json = std::format(
            R"({{"asset": {{"version": "2.0"}}, "scene": 0, "scenes": [{{"nodes": [0, 1]}}],
"nodes": [{{"mesh": 0}}, {{"mesh": 0, "translation": [3, 0, 0], "scale": [2, 1, 1], "weights": [0, 1]}}],
"meshes": [{{"name": "sheet", "weights": [0.25, 0], "extras": {{"targetNames": ["bump"]}},
  "primitives": [{{"attributes": {{{}}}, "indices": {}, "targets": [{}, {{"POSITION": {}}}]}}]}}],
"buffers": [{{"uri": "{}.bin", "byteLength": {}}}], "bufferViews": [{}], "accessors": [{}]}})",
            attributes, i, bumpTarget, s, name, w.bin.size(), join(w.views), join(w.accessors));
        std::ofstream(dir / std::format("{}.gltf", name), std::ios::binary) << json;
        std::ofstream(dir / std::format("{}.bin", name), std::ios::binary)
            .write(reinterpret_cast<const char*>(w.bin.data()), std::streamsize(w.bin.size()));
        return dir / std::format("{}.gltf", name);
    };

    Result<CookedModel> cooked = cookModel(write("given", true), "m", {}, jobs);
    REQUIRE(cooked, "%s", cooked ? "" : cooked.error().c_str());
    REQUIRE(cooked->model.meshes.size() == 2, "%zu meshes (one per node)", cooked->model.meshes.size());
    for (std::size_t node = 0; node < 2; ++node) {
        const assets::ModelMesh& mesh = cooked->model.meshes[node];
        REQUIRE(mesh.vertices.size() == 10 && mesh.morphTargets.size() == 2, "node %zu: %zu vertices, %zu targets",
                node, mesh.vertices.size(), mesh.morphTargets.size());
        const assets::ModelMorphTarget& bump = mesh.morphTargets[0];
        const assets::ModelMorphTarget& shear = mesh.morphTargets[1];
        CHECK(bump.name == "bump" && shear.name == "sheet.target1", "node %zu: target names '%s', '%s'", node,
              bump.name.c_str(), shear.name.c_str());
        const float scaleX = node == 0 ? 1.0f : 2.0f;
        CHECK(bump.weight == (node == 0 ? 0.25f : 0.0f) && shear.weight == (node == 0 ? 0.0f : 1.0f),
              "node %zu: default weights %.2f, %.2f (the mesh's, the node's own)", node, bump.weight, shear.weight);
        bool offsets = bump.offsets.size() == 10 && shear.offsets.size() == 10, centers = true;
        int up = 0, half = 0;
        float normalError = 0.0f, tangentError = 0.0f;
        for (std::size_t v = 0; offsets && v < 10; ++v) {
            const assets::ModelVertex& vertex = mesh.vertices[v];
            const glm::vec3 source((vertex.position.x - (node == 0 ? 0.0f : 3.0f)) / scaleX, 0.0f, vertex.position.z);
            const bool center = glm::length(source - grid[4]) < 1e-5f;
            const float dy = bump.offsets[v].position.y;
            if (center) {
                up += dy == 0.5f;
                half += dy == 0.25f;
            } else
                centers = centers && dy == 0.0f;
            offsets = offsets && bump.offsets[v].position.x == 0.0f &&
                      glm::length(shear.offsets[v].position - glm::vec3(scaleX * 0.1f * source.z, 0, 0)) < 1e-6f &&
                      shear.offsets[v].normal == glm::vec3(0.0f) && shear.offsets[v].tangent == glm::vec3(0.0f);
            // The renderer's normalize(n + dn) and normalize(t + dt) are the file's morphed vectors, transformed.
            const glm::vec3 inverseTranspose(1.0f / scaleX, 1.0f, 1.0f), linear(scaleX, 1.0f, 1.0f);
            const glm::vec3 normal = glm::normalize(inverseTranspose * (glm::vec3(0, 1, 0) + bumpNormal(source)));
            const glm::vec3 tangent = glm::normalize(linear * glm::vec3(1, 0, 0.5f));
            normalError =
                std::max(normalError, glm::length(glm::normalize(vertex.normal + bump.offsets[v].normal) - normal));
            tangentError =
                std::max(tangentError,
                         glm::length(glm::normalize(glm::vec3(vertex.tangent) + bump.offsets[v].tangent) - tangent));
        }
        CHECK(offsets && centers && up == 1 && half == 1,
              "node %zu: position offsets (the doubled center kept apart: %d at 0.5, %d at 0.25)", node, up, half);
        CHECK(normalError < 1e-5f && tangentError < 1e-5f, "node %zu: morphed normals off by %.2e, tangents by %.2e",
              node, normalError, tangentError);
    }
    Result<assets::ModelData> read = assets::readModel(modelBytes(cooked->model));
    CHECK(read && read->meshes.size() == 2 && read->meshes[1].morphTargets.size() == 2 &&
              read->meshes[1].morphTargets[1].offsets[3].position ==
                  cooked->model.meshes[1].morphTargets[1].offsets[3].position,
          "the cooked blend shapes read back");

    // Without the file's normals the targets' normals are computed like the base's, from the moved positions (the
    // shear keeps the plane flat); without its tangents (MikkTSpace) the tangent offsets are 0.
    Result<CookedModel> computed = cookModel(write("computed", false), "m", {.lods = 1}, jobs);
    REQUIRE(computed && computed->model.meshes.size() == 2, "%s",
            computed ? "not two meshes" : computed.error().c_str());
    const assets::ModelMesh& mesh = computed->model.meshes[0];
    REQUIRE(mesh.morphTargets.size() == 2 && mesh.morphTargets[0].offsets.size() == mesh.vertices.size(), "%zu targets",
            mesh.morphTargets.size());
    bool unit = true, flat = true, tangents = true, tilted = false;
    for (std::size_t v = 0; v < mesh.vertices.size(); ++v) {
        const glm::vec3 n = mesh.vertices[v].normal + mesh.morphTargets[0].offsets[v].normal;
        unit = unit && std::abs(glm::length(n) - 1.0f) < 1e-4f;
        flat = flat && glm::length(mesh.morphTargets[1].offsets[v].normal) < 1e-6f;
        tangents = tangents && mesh.morphTargets[0].offsets[v].tangent == glm::vec3(0.0f);
        // The edge's middle vertex at z = 0 faces away from the raised center.
        if (glm::length(mesh.vertices[v].position - glm::vec3(0.5f, 0.0f, 0.0f)) < 1e-5f) tilted = n.z < -0.1f;
    }
    CHECK(unit && flat && tangents && tilted, "computed: unit %d, the shear flat %d, tangent offsets 0 %d, tilted %d",
          unit, flat, tangents, tilted);

    // The rest of the cook is unchanged: a mesh without targets has none.
    Result<CookedModel> crate = cookModel(kDemoSources / "models/crate.gltf", "models/crate", {}, jobs);
    CHECK(crate && crate->model.meshes.size() == 1 && crate->model.meshes[0].morphTargets.empty(),
          "a model without blend shapes");
}

namespace {

// A 12 m floor, a mud patch on it (by material), a raised bush (left out by name) and the settings beside them.
std::filesystem::path writeNavLevel(const std::filesystem::path& dir) {
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    GltfWriter w;
    const auto square = [&](float half, float y) {
        return w.add(std::vector<float>{-half, y, -half, -half, y, half, half, y, half, half, y, -half}, 4, "VEC3",
                     kFloat, std::format(R"(, "min": [{0}, {1}, {0}], "max": [{2}, {1}, {2}])", -half, y, half));
    };
    const int floor = square(6.0f, 0.0f), patch = square(1.5f, 0.02f), bush = square(1.0f, 0.5f);
    const int indices = w.add(std::vector<std::uint16_t>{0, 1, 2, 0, 2, 3}, 6, "SCALAR", kUnsignedShort);
    const std::string json = std::format(
        R"({{"asset": {{"version": "2.0"}}, "scene": 0, "scenes": [{{"nodes": [0, 1, 2]}}],
"nodes": [{{"name": "ground", "mesh": 0}}, {{"name": "pit", "mesh": 1, "translation": [3.5, 0, 0]}},
  {{"name": "bush", "mesh": 2, "translation": [-4, 0, -4]}}],
"meshes": [{{"name": "floor", "primitives": [{{"attributes": {{"POSITION": {}}}, "indices": {}, "material": 0}}]}},
  {{"name": "patch", "primitives": [{{"attributes": {{"POSITION": {}}}, "indices": {}, "material": 1}}]}},
  {{"name": "bush", "primitives": [{{"attributes": {{"POSITION": {}}}, "indices": {}, "material": 2}}]}}],
"materials": [{{"name": "stone"}}, {{"name": "mud_mat"}}, {{"name": "leaves"}}],
"buffers": [{{"uri": "level.bin", "byteLength": {}}}], "bufferViews": [{}], "accessors": [{}]}})",
        floor, indices, patch, indices, bush, indices, w.bin.size(), join(w.views), join(w.accessors));
    std::ofstream(dir / "level.gltf", std::ios::binary) << json;
    std::ofstream(dir / "level.bin", std::ios::binary)
        .write(reinterpret_cast<const char*>(w.bin.data()), std::streamsize(w.bin.size()));
    std::ofstream(dir / "level.nav.json", std::ios::binary) << R"({
  "agent": {"radius": 0.3, "height": 1.8, "maxClimb": 0.35, "maxSlope": 40},
  "cellSize": 0.2, "cellHeight": 0.1, "tileSize": 32,
  "areas": [{"name": "ground", "cost": 1}, {"name": "mud", "cost": 4}],
  "surfaces": {"mud_mat": "mud", "bush": "ignore", "leaves": "ignore", "nothing": "ground"},
  "links": [{"start": [-5, 0, 5], "end": [5, 0, 5], "bidirectional": true, "id": 9}]
})";
    return dir / "level.gltf";
}

} // namespace

QUENCH_TEST(cook_navmesh) {
    JobSystem jobs;
    const std::filesystem::path source = writeNavLevel(tmpPath("cook_navmesh"));
    Result<CookedNavMesh> cooked = cookNavMesh(source, {}, jobs);
    REQUIRE(cooked, "%s", cooked ? "" : cooked.error().c_str());
    CHECK(cooked->triangles == 4 && cooked->tiles == 4 && cooked->inputs.size() == 3,
          "%zu triangles, %d tiles, %zu inputs", cooked->triangles, cooked->tiles, cooked->inputs.size());
    CHECK(std::ranges::find(cooked->notes, "surface 'nothing' names nothing") != cooked->notes.end(),
          "no note on a surface that names nothing");
    Result<CookedNavMesh> again = cookNavMesh(source, {}, jobs);
    CHECK(again && again->file == cooked->file, "two cooks differ");

    Result<std::shared_ptr<const navigation::NavMeshData>> data = navigation::readNavMeshData(cooked->file);
    REQUIRE(data, "%s", data ? "" : data.error().c_str());
    CHECK((*data)->settings.areas.size() == 2 && (*data)->settings.areas[1].cost == 4.0f &&
              (*data)->links.size() == 1 && (*data)->links[0].id == 9 && (*data)->links[0].bidirectional,
          "settings or links lost");
    const auto check = [&](const char* what, const std::shared_ptr<const navigation::NavMeshData>& nav) {
        Result<navigation::NavMesh> mesh = navigation::NavMesh::create(nav, jobs);
        REQUIRE(mesh, "%s: %s", what, mesh ? "" : mesh.error().c_str());
        mesh->finish();
        navigation::NavQuery query(*mesh);
        Result<navigation::NavPoint> mud = query.nearestPoint({3.5f, 0.0f, 0.0f});
        Result<navigation::NavPoint> stone = query.nearestPoint({-3.0f, 0.0f, 3.0f});
        Result<navigation::NavPoint> underBush = query.nearestPoint({-4.0f, 0.6f, -4.0f});
        REQUIRE(mud && stone && underBush, "%s: points", what);
        CHECK(mud->area == 1 && stone->area == 0, "%s: areas %d and %d", what, int(mud->area), int(stone->area));
        CHECK(std::abs(underBush->position.y) < 0.15f, "%s: the ignored bush is at y %.2f", what,
              underBush->position.y);
    };
    check("glTF", *data);

    // The same level from a cooked model (meshes merged by material: the materials' names count).
    Result<CookedModel> model = cookModel(source, "level", {.lods = 1}, jobs);
    REQUIRE(model, "%s", model ? "" : model.error().c_str());
    const std::vector<std::uint8_t> modelFile = modelBytes(model->model);
    std::ofstream(source.parent_path() / "level.qmodel", std::ios::binary)
        .write(reinterpret_cast<const char*>(modelFile.data()), std::streamsize(modelFile.size()));
    Result<CookedNavMesh> fromModel = cookNavMesh(source.parent_path() / "level.qmodel", {}, jobs);
    REQUIRE(fromModel, "%s", fromModel ? "" : fromModel.error().c_str());
    Result<std::shared_ptr<const navigation::NavMeshData>> modelData = navigation::readNavMeshData(fromModel->file);
    REQUIRE(modelData, "%s", modelData ? "" : modelData.error().c_str());
    check(".qmodel", *modelData);

    // Without settings: one default area, every surface walkable.
    std::filesystem::remove(source.parent_path() / "level.nav.json");
    Result<CookedNavMesh> plain = cookNavMesh(source, {}, jobs);
    REQUIRE(plain, "%s", plain ? "" : plain.error().c_str());
    CHECK(plain->triangles == 6, "%zu triangles without settings", plain->triangles);
}

QUENCH_TEST(cook_navmesh_errors) {
    CHECK(!parseNavMeshSettings(R"({"cellsize": 0.2})"), "an unknown key was accepted");
    CHECK(!parseNavMeshSettings(R"({"surfaces": {"a": "swamp"}})"), "an undefined area type was accepted");
    CHECK(!parseNavMeshSettings(R"({"tileSize": 32.5})"), "a fractional tile size was accepted");
    CHECK(!parseNavMeshSettings(R"({"links": [{"start": [0, 0], "end": [1, 0, 0]}]})"), "a 2D link was accepted");
    CHECK(!parseNavMeshSettings(R"({"links": [{"start": [0, 0, 0], "end": [1, 0, 0], "area": "none"}]})"),
          "a link of area none was accepted");
    CHECK(!parseNavMeshSettings("{"), "broken JSON was accepted");
    Result<NavMeshSettings> s = parseNavMeshSettings(
        R"({"areas": [{"name": "road"}, {"name": "grass", "cost": 2}], "surfaces": {"wall": "none", "x": "grass"},
            "boxes": [{"min": [0, 0, 0], "max": [1, 1, 1], "area": "grass"}]})");
    REQUIRE(s, "%s", s ? "" : s.error().c_str());
    CHECK(s->build.areas.size() == 2 && s->build.areas[1].cost == 2.0f && s->surfaces.size() == 2 &&
              s->boxes.size() == 1 && s->boxes[0].area == 1,
          "settings read wrong");
    const auto wall = std::ranges::find(s->surfaces, std::string("wall"), &std::pair<std::string, int>::first);
    CHECK(wall != s->surfaces.end() && wall->second == navigation::kNotWalkable, "'none' is not kNotWalkable");

    JobSystem jobs(JobSystemDesc{.workerThreads = 0});
    CHECK(!cookNavMesh(tmpPath("cook_navmesh_errors") / "missing.gltf", {}, jobs), "a missing file");
    const std::filesystem::path source = writeNavLevel(tmpPath("cook_navmesh_errors"));
    std::ofstream(source.parent_path() / "level.nav.json", std::ios::binary) << R"({"tileSize": 999})";
    Result<CookedNavMesh> bad = cookNavMesh(source, {}, jobs);
    CHECK(!bad && bad.error().find("tile") != std::string::npos, "%s",
          bad ? "a 999-cell tile cooked" : bad.error().c_str());
}
