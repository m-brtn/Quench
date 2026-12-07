#include "Finish.h"

#include <quench/core/FileSystem.h>
#include <quench/gpu/Device.h>

#include <format>

namespace squall {
using namespace quench;

Result<FinishTextures> loadFinish(render::Scene& scene, std::string_view stem) {
    const auto& caps = scene.device().caps();
    const assets::TextureSupport support{
        .bc7 = caps.bcTextures, .astc4x4 = caps.astcTextures, .etc2 = caps.etc2Textures};
    constexpr std::array suffixes{"color", "mr", "normal"};
    FinishTextures maps{};
    for (std::size_t i = 0; i < suffixes.size(); ++i) {
        const auto path = std::format("materials/{}_{}.ktx2", stem, suffixes[i]);
        auto bytes = fs::readAsset(path);
        if (!bytes) return Error{bytes.error()};
        auto image = assets::prepareTexture(*bytes, support);
        if (!image) return Error{std::format("{}: {}", path, image.error())};
        auto texture = scene.addTexture(image->image, path);
        if (!texture) return Error{texture.error()};
        maps[i] = *texture;
    }
    return maps;
}
} // namespace squall
