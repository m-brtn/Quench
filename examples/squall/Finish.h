#pragma once

#include <quench/render/Scene.h>

namespace squall {

using FinishTextures = std::array<quench::render::TextureId, 4>;

quench::Result<FinishTextures> loadFinish(quench::render::Scene& scene, std::string_view stem);

} // namespace squall
