#include "Water.h"

#include "shaders/WaterUniforms.h"

#include <quench/core/Log.h>
#include <quench/core/Profile.h>

#include <render_frame_shaders.h>
#include <render_water_shaders.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>

namespace quench::render::detail {
namespace {

using gpu::BufferUsage;
using gpu::TextureFormat;
using gpu::TextureUsage;

constexpr ShaderStage kVertex = ShaderStage::Vertex;
constexpr ShaderStage kFragment = ShaderStage::Fragment;

constexpr TextureFormat kFieldFormat = TextureFormat::Rgba16Float;
constexpr TextureFormat kExtraFormat = TextureFormat::Rg16Float;
constexpr TextureFormat kBehindDepthFormat = TextureFormat::R32Float;
constexpr int kCascades = water::kMaxCascades;
// Rings around the camera, each with cells twice the size of the one inside it; the skirt goes on to the horizon.
constexpr int kRings = 10;
// A ring's vertices are on the next ring's grid from this many cells before its rim (the finer ring inside may end
// up to four cells short of it), and start to move there at this share of that distance.
constexpr float kMorphMargin = 4.0f;
constexpr float kMorphStart = 0.65f;
// The camera's height above the water counts as this much distance: seen from high up, the fine rings are left out.
constexpr float kHeightTerm = 0.6f;
// The longest step of the foam's history; a longer gap between frames (a pause, a jump of the clock) starts it again.
constexpr double kMaxStep = 0.25;
// How fast the mark of folded water recovers, per second and unit of WaterLook::foamDecay.
constexpr float kFoamRecover = 0.2f;
// The waves on the CPU have this many modes per side at most (a transform of four fields per cascade every frame).
constexpr int kCpuModes = 64;

struct Detail {
    int modes;  // per side of a cascade
    int cells;  // per side of a ring
    float cell; // the innermost ring's (m)
};

Detail detailOf(Water quality) {
    switch (quality) {
    case Water::Low: return {64, 64, 0.5f};
    case Water::High: return {256, 256, 0.125f};
    default: return {128, 128, 0.25f};
    }
}

int log2Of(int v) {
    int bits = 0;
    while ((1 << bits) < v) ++bits;
    return bits;
}

} // namespace

bool WaterRenderer::supported(const gpu::Device& device) {
    const TextureUsage target = TextureUsage::ColorTarget | TextureUsage::Sampled;
    return device.supportsFormat(kFieldFormat, gpu::TextureType::Texture2DArray, target) &&
           device.supportsFormat(kExtraFormat, gpu::TextureType::Texture2DArray, target) &&
           device.supportsFormat(kBehindDepthFormat, gpu::TextureType::Texture2D, target);
}

bool WaterRenderer::init(gpu::Device& device, TextureFormat hdrFormat, TextureFormat depthFormat,
                         std::uint32_t& pipelines) {
    m_device = &device;
    m_hdrFormat = hdrFormat;
    const auto& set = shaders::render_water;
    const ShaderBlob* fullscreen = shaders::render_frame.find("fullscreen_vs");
    const auto make = [&](gpu::GraphicsPipeline& out, gpu::GraphicsPipelineDesc desc) {
        if (!desc.vertexShader || !desc.fragmentShader) {
            log::error("render", "pipeline '{}': the shader is not in this build", desc.name);
            return false;
        }
        Result<gpu::GraphicsPipeline> p = device.createPipeline(desc);
        if (!p) {
            log::error("render", "pipeline '{}': {}", desc.name, p.error());
            return false;
        }
        out = std::move(*p);
        ++pipelines;
        return true;
    };
    const gpu::ColorTargetDesc resolveTargets[] = {{kFieldFormat, {}}, {kFieldFormat, {}}, {kExtraFormat, {}}};
    const gpu::ColorTargetDesc copyTargets[] = {{hdrFormat, {}}, {kBehindDepthFormat, {}}};
    const gpu::ColorTargetDesc drawTarget{hdrFormat, {}};
    const bool made = make(m_resolvePipeline, {.vertexShader = fullscreen,
                                               .fragmentShader = set.find("water_resolve_fs"),
                                               .colorTargets = resolveTargets,
                                               .name = "render water resolve"}) &&
                      make(m_copyPipeline, {.vertexShader = fullscreen,
                                            .fragmentShader = set.find("water_copy_fs"),
                                            .colorTargets = copyTargets,
                                            .name = "render water copy"}) &&
                      make(m_drawPipeline, {.vertexShader = set.find("water_vs"),
                                            .fragmentShader = set.find("water_fs"),
                                            .depth = {.test = true, .write = true},
                                            .colorTargets = {&drawTarget, 1},
                                            .depthFormat = depthFormat,
                                            .name = "render water"});
    Result<gpu::Sampler> waves = device.createSampler({.maxAnisotropy = 8.0f, .name = "render water waves"});
    Result<gpu::Sampler> vertex = device.createSampler({.name = "render water vertices"});
    if (!made || !waves || !vertex) {
        if (made) log::error("render", "water samplers: {}", waves ? vertex.error() : waves.error());
        *this = WaterRenderer{};
        log::error("render", "water pipelines failed (logged); no water");
        return false;
    }
    m_wavesSampler = std::move(*waves);
    m_vertexSampler = std::move(*vertex);
    if (device.caps().computeShaders) {
        const auto compute = [&](gpu::ComputePipeline& out, const char* entry, const char* name) {
            const ShaderBlob* shader = set.find(entry);
            Result<gpu::ComputePipeline> p = shader ? device.createComputePipeline({.shader = shader, .name = name})
                                                    : Result<gpu::ComputePipeline>(Error{"not in this build"});
            if (!p) {
                log::error("render", "pipeline '{}': {}; the water's waves are evaluated on the CPU", name, p.error());
                return false;
            }
            out = std::move(*p);
            ++pipelines;
            return true;
        };
        if (!compute(m_spectrumPipeline, "water_spectrum_cs", "render water spectrum") ||
            !compute(m_fftPipeline, "water_fft_cs", "render water fft")) {
            m_spectrumPipeline = {};
            m_fftPipeline = {};
        }
    }
    return true;
}

void WaterRenderer::release() {
    m_spectrum = {};
    m_work[0] = {};
    m_work[1] = {};
    m_transfer = {};
    m_transferSize = 0;
    m_displacement = {};
    m_derivatives = {};
    m_extra[0] = {};
    m_extra[1] = {};
    m_behind = {};
    m_behindDepth = {};
    m_fullIndices = {};
    m_ringIndices = {};
    m_skirtIndices = {};
    m_fullCount = m_ringCount = 0;
    m_cells = 0;
    m_modes = 0;
    m_history = false;
    m_spectrumUploaded = false;
}

bool WaterRenderer::ensureWaves(const water::SeaState& sea, int modes) {
    if (m_wavesMade && m_sea == sea && m_waves.resolution() == modes) return true;
    QUENCH_PROFILE_ZONE("render.water.waves");
    m_waves = water::Waves(sea, {.cascades = kCascades, .resolution = modes});
    m_sea = sea;
    m_wavesMade = true;
    m_spectrumUploaded = false;
    return m_waves.cascades() == kCascades && m_waves.resolution() == modes;
}

bool WaterRenderer::ensureTextures(int modes) {
    if (m_displacement && m_modes == modes) return true;
    m_displacement = {};
    m_derivatives = {};
    m_extra[0] = {};
    m_extra[1] = {};
    m_history = false;
    const auto n = std::uint32_t(modes);
    const auto make = [&](gpu::Texture& out, TextureFormat format, const char* name) {
        Result<gpu::Texture> t = m_device->createTexture({.type = gpu::TextureType::Texture2DArray,
                                                          .format = format,
                                                          .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                                          .width = n,
                                                          .height = n,
                                                          .layers = std::uint32_t(kCascades),
                                                          .mipLevels = gpu::fullMipCount(n, n),
                                                          .name = name});
        if (!t) {
            log::error("render", "{} ({} x {} x {}): {}; no water", name, n, n, kCascades, t.error());
            return false;
        }
        out = std::move(*t);
        return true;
    };
    if (!make(m_displacement, kFieldFormat, "render water displacement") ||
        !make(m_derivatives, kFieldFormat, "render water derivatives") ||
        !make(m_extra[0], kExtraFormat, "render water extra 0") ||
        !make(m_extra[1], kExtraFormat, "render water extra 1")) {
        m_displacement = {};
        return false;
    }
    m_modes = modes;
    return true;
}

bool WaterRenderer::ensureBuffers(int modes, bool compute) {
    // Two float4 per mode, every cascade one after the other.
    const std::uint32_t size = std::uint32_t(kCascades) * std::uint32_t(modes) * std::uint32_t(modes) * 32u;
    if (m_work[0] && m_work[0].desc().size == size && m_workComputes == compute) return true;
    m_spectrum = {};
    m_work[0] = {};
    m_work[1] = {};
    m_spectrumUploaded = false;
    const auto make = [&](gpu::Buffer& out, BufferUsage usage, const char* name) {
        Result<gpu::Buffer> b = m_device->createBuffer({.usage = usage, .size = size, .name = name});
        if (!b) {
            log::error("render", "{} ({} bytes): {}; no water", name, size, b.error());
            return false;
        }
        out = std::move(*b);
        return true;
    };
    const BufferUsage both = BufferUsage::ComputeStorageRead | BufferUsage::ComputeStorageWrite;
    const bool made = compute ? make(m_spectrum, BufferUsage::ComputeStorageRead, "render water spectrum") &&
                                    make(m_work[0], both | BufferUsage::GraphicsStorageRead, "render water fields") &&
                                    make(m_work[1], both, "render water transform")
                              : make(m_work[0], BufferUsage::GraphicsStorageRead, "render water fields");
    if (!made) {
        m_work[0] = {};
        return false;
    }
    m_workComputes = compute;
    return true;
}

bool WaterRenderer::ensureMesh(int cells) {
    if (m_fullIndices && m_cells == cells) return true;
    m_fullIndices = {};
    m_ringIndices = {};
    m_skirtIndices = {};
    const auto grid = [](int side, int holeFrom, int holeTo) {
        std::vector<std::uint32_t> indices;
        indices.reserve(std::size_t(side) * std::size_t(side) * 6);
        const auto row = std::uint32_t(side + 1);
        for (int j = 0; j < side; ++j)
            for (int i = 0; i < side; ++i) {
                if (i >= holeFrom && i < holeTo && j >= holeFrom && j < holeTo) continue;
                // Counter-clockwise seen from above, every cell cut along the same diagonal (the cells a ring's
                // vertices form once they are on the next ring's grid are cut as that ring's).
                const std::uint32_t v00 = std::uint32_t(j) * row + std::uint32_t(i), v10 = v00 + 1;
                const std::uint32_t v01 = v00 + row, v11 = v01 + 1;
                indices.insert(indices.end(), {v00, v01, v10, v10, v01, v11});
            }
        return indices;
    };
    const auto make = [&](gpu::Buffer& out, const std::vector<std::uint32_t>& indices, const char* name) {
        const auto bytes = std::uint32_t(indices.size() * sizeof(std::uint32_t));
        Result<gpu::Buffer> b = m_device->createBuffer({.usage = BufferUsage::Index, .size = bytes, .name = name});
        if (b)
            if (Result<void> r = m_device->upload(*b, 0, std::as_bytes(std::span(indices))); !r) b = Error{r.error()};
        if (!b) {
            log::error("render", "{} ({} bytes): {}; no water", name, bytes, b.error());
            return false;
        }
        out = std::move(*b);
        return true;
    };
    // The finer ring inside covers this ring's middle but for one cell on any side (the two are snapped to their own
    // grids).
    const int hole = cells / 4 - 1;
    const std::vector<std::uint32_t> full = grid(cells, 0, 0);
    const std::vector<std::uint32_t> ring = grid(cells, cells / 2 - hole, cells / 2 + hole);
    const std::vector<std::uint32_t> skirt = grid(3, 1, 2);
    if (!make(m_fullIndices, full, "render water grid") || !make(m_ringIndices, ring, "render water ring") ||
        !make(m_skirtIndices, skirt, "render water skirt")) {
        m_fullIndices = {};
        return false;
    }
    m_fullCount = std::uint32_t(full.size());
    m_ringCount = std::uint32_t(ring.size());
    m_cells = cells;
    return true;
}

bool WaterRenderer::evaluateOnGpu(gpu::CommandBuffer& commands, float turn) {
    const int n = m_modes;
    if (!m_spectrumUploaded) {
        // Rare (the sea state changed): the cascades' spectra, one upload each.
        const std::uint32_t bytes = std::uint32_t(n) * std::uint32_t(n) * 32u;
        for (int c = 0; c < kCascades; ++c) {
            const std::span<const shader::QuenchWaveMode> modes = m_waves.spectrum(c);
            if (modes.size_bytes() != bytes) return false;
            if (Result<void> r = m_device->upload(m_spectrum, std::uint32_t(c) * bytes, std::as_bytes(modes)); !r) {
                log::error("render", "water spectrum upload: {}; no water this frame", r.error());
                return false;
            }
        }
        m_spectrumUploaded = true;
    }
    const int bits = log2Of(n);
    const auto groups = std::uint32_t(n / QUENCH_WATER_GROUP);
    shader::WaterSimUniforms u{};
    u.grid = glm::vec4(float(n), float(bits), float(kCascades), 0.0f);
    const auto run = [&](const gpu::ComputePipeline& pipeline, const gpu::Buffer& source, const gpu::Buffer& target) {
        const gpu::StorageBufferWrite writes[] = {{.buffer = target}};
        gpu::ComputePass pass = commands.beginComputePass(writes);
        if (!pass) return false;
        pass.bindPipeline(pipeline);
        const gpu::BufferRef read = source;
        pass.bindStorageBuffers(0, {&read, 1});
        pass.pushUniforms(0, u);
        pass.dispatch(groups, groups, std::uint32_t(kCascades));
        pass.end();
        return true;
    };
    u.stage = glm::vec4(turn, 0.0f, 0.0f, 0.0f);
    if (!run(m_spectrumPipeline, m_spectrum, m_work[0])) return false;
    // Rows, then columns: an even number of stages, so the fields end where they started, in the first buffer.
    int from = 0;
    for (int column = 0; column < 2; ++column)
        for (int stage = 0; stage < bits; ++stage) {
            u.stage = glm::vec4(float(stage), float(column), 0.0f, 0.0f);
            if (!run(m_fftPipeline, m_work[from], m_work[from ^ 1])) return false;
            from ^= 1;
        }
    return true;
}

bool WaterRenderer::evaluateOnCpu(gpu::CommandBuffer& commands, double time) {
    QUENCH_PROFILE_ZONE("render.water.cpu");
    const int n = m_modes;
    m_surface.evaluate(m_waves, time, kCascades, n);
    const std::uint32_t texels = std::uint32_t(n) * std::uint32_t(n);
    const std::uint32_t total = std::uint32_t(kCascades) * texels * 32u;
    if (!m_transfer || m_transferSize != total) {
        Result<gpu::TransferBuffer> t = m_device->createTransferBuffer({.size = total, .name = "render water fields"});
        if (!t) {
            log::error("render", "water transfer buffer ({} bytes): {}; no water this frame", total, t.error());
            return false;
        }
        m_transfer = std::move(*t);
        m_transferSize = total;
    }
    const std::span<const water::Surface::Layer> layers = m_surface.layers();
    if (layers.size() != std::size_t(kCascades)) return false;
    std::span<std::byte> mapped = m_transfer.map(true);
    if (mapped.size() < total) return false;
    auto* out = reinterpret_cast<float*>(mapped.data());
    for (const water::Surface::Layer& layer : layers) {
        if (layer.size != n) {
            m_transfer.unmap();
            return false;
        }
        for (std::uint32_t t = 0; t < texels; ++t) {
            std::memcpy(out, &layer.a[t], 16);
            std::memcpy(out + 4, &layer.b[t], 16);
            out += 8;
        }
    }
    m_transfer.unmap();
    gpu::CopyPass copy = commands.beginCopyPass();
    if (!copy) return false;
    copy.upload(m_transfer, 0, m_work[0], 0, total, true);
    copy.end();
    return true;
}

bool WaterRenderer::simulate(gpu::CommandBuffer& commands, const water::WaterDesc& desc, const Frame& frame,
                             const gpu::Sampler& pointClamp, RenderStats& stats) {
    QUENCH_PROFILE_ZONE("render.water.simulate");
    if (!ready()) return false;
    const Detail detail = detailOf(frame.quality);
    const bool compute = frame.compute && computes();
    const int modes = compute ? detail.modes : std::min(detail.modes, kCpuModes);
    if (!ensureWaves(desc.sea, modes) || !ensureTextures(modes) || !ensureBuffers(modes, compute) ||
        !ensureMesh(detail.cells))
        return false;
    m_firstCell = detail.cell;

    const double turns = frame.time / double(water::kPeriod);
    const bool evaluated =
        compute ? evaluateOnGpu(commands, float(turns - std::floor(turns))) : evaluateOnCpu(commands, frame.time);
    if (!evaluated) return false;

    // The cascades' layers from the fields, the folded water's mark against the frame before, then the mips.
    // A step of up to a second either way keeps the marks (a clock set back a little); a longer one starts them
    // anew.
    const double step = frame.time - m_lastTime;
    const bool history = m_history && std::abs(step) <= 1.0;
    const int write = m_extraIndex ^ 1;
    shader::WaterResolveUniforms wr{};
    wr.foam.x = kFoamRecover * std::max(desc.look.foamDecay, 0.0f) * float(std::clamp(step, 0.0, kMaxStep));
    const gpu::BufferRef fields = m_work[0];
    for (int c = 0; c < kCascades; ++c) {
        const auto layer = std::uint32_t(c);
        const gpu::ColorTarget targets[] = {{.texture = m_displacement, .layer = layer, .load = gpu::LoadOp::DontCare},
                                            {.texture = m_derivatives, .layer = layer, .load = gpu::LoadOp::DontCare},
                                            {.texture = m_extra[write], .layer = layer, .load = gpu::LoadOp::DontCare}};
        gpu::RenderPass pass = commands.beginRenderPass(targets);
        if (!pass) return false;
        wr.grid = glm::vec4(float(modes), float(c), desc.sea.choppiness, history ? 1.0f : 0.0f);
        pass.bindPipeline(m_resolvePipeline);
        pass.bindSampler(kFragment, 0, {m_extra[m_extraIndex], pointClamp});
        pass.bindStorageBuffers(kFragment, 0, {&fields, 1});
        pass.pushUniforms(kFragment, 1, wr);
        pass.draw(3);
        pass.end();
    }
    commands.generateMipmaps(m_displacement);
    commands.generateMipmaps(m_derivatives);
    commands.generateMipmaps(m_extra[write]);
    m_extraIndex = write;
    m_history = true;
    m_lastTime = frame.time;
    stats.waterModes = std::uint32_t(modes);
    stats.waterHeight = m_waves.significantHeight();
    return true;
}

bool WaterRenderer::copyBehind(gpu::CommandBuffer& commands, const gpu::Texture& hdr, const gpu::Texture& depth,
                               const gpu::Sampler& pointClamp) {
    const std::uint32_t w = hdr.desc().width, h = hdr.desc().height;
    if (!m_behind || m_behind.desc().width != w || m_behind.desc().height != h) {
        m_behind = {};
        m_behindDepth = {};
        const TextureUsage usage = TextureUsage::ColorTarget | TextureUsage::Sampled;
        Result<gpu::Texture> color = m_device->createTexture(
            {.format = m_hdrFormat, .usage = usage, .width = w, .height = h, .name = "render water behind"});
        Result<gpu::Texture> far = m_device->createTexture(
            {.format = kBehindDepthFormat, .usage = usage, .width = w, .height = h, .name = "render water depth"});
        if (!color || !far) {
            log::error("render", "water's copies of the image and the depth ({} x {}): {}; no water", w, h,
                       color ? far.error() : color.error());
            return false;
        }
        m_behind = std::move(*color);
        m_behindDepth = std::move(*far);
    }
    const gpu::ColorTarget targets[] = {{.texture = m_behind, .load = gpu::LoadOp::DontCare, .cycle = true},
                                        {.texture = m_behindDepth, .load = gpu::LoadOp::DontCare, .cycle = true}};
    gpu::RenderPass pass = commands.beginRenderPass(targets);
    if (!pass) return false;
    const gpu::TextureSamplerBinding sources[] = {{hdr, pointClamp}, {depth, pointClamp}};
    pass.bindPipeline(m_copyPipeline);
    pass.bindSamplers(kFragment, 0, sources);
    pass.draw(3);
    pass.end();
    return true;
}

void WaterRenderer::draw(gpu::RenderPass& pass, const water::WaterDesc& desc, const Draw& draw, RenderStats& stats) {
    if (!ready() || !m_displacement || !m_behind || !m_fullIndices || !draw.linearClamp || !draw.pointClamp ||
        !draw.lights)
        return;
    // The detail the mesh was made for (simulate, this frame).
    const int cells = m_cells;

    shader::WaterDrawUniforms wd{};
    wd.place = glm::vec4(desc.level, float(kCascades), float(m_modes), float(m_displacement.desc().mipLevels - 1));
    for (int c = 0; c < kCascades; ++c) wd.patches[c] = 1.0f / m_waves.patchLength(c);
    wd.lens = glm::vec4(0.5f * draw.proj[0][0], 0.5f * draw.proj[1][1], draw.nearPlane, 0.0f);
    wd.absorption = glm::vec4(glm::max(desc.look.absorption, glm::vec3(0.0f)), 0.0f);
    wd.scattering = glm::vec4(glm::max(desc.look.scattering, glm::vec3(0.0f)), 0.0f);
    wd.foam = glm::vec4(desc.look.foamColor, std::max(desc.look.foam, 0.0f));
    // The share of the sea that breaking waves whiten for a wind (Monahan and O'Muircheartaigh 1980).
    const float whitecaps =
        std::min(3.84e-6f * std::pow(std::max(desc.sea.windSpeed, 0.0f), 3.41f), 0.3f) * desc.sea.choppiness;
    wd.waves = glm::vec4(m_waves.subgridSlopes(), m_waves.significantHeight(), whitecaps, 0.0f);
    for (int level = 0; level < QUENCH_WATER_SLOPE_LEVELS; ++level)
        for (int c = 0; c < kCascades; ++c) wd.slopes[level][c] = m_waves.unresolvedSlopes(c, level);

    pass.bindPipeline(m_drawPipeline);
    pass.bindSampler(kVertex, 0, {m_displacement, m_vertexSampler});
    const gpu::TextureSamplerBinding textures[] = {{m_derivatives, m_wavesSampler},
                                                   {m_extra[m_extraIndex], m_wavesSampler},
                                                   {m_behind, *draw.linearClamp},
                                                   {m_behindDepth, *draw.pointClamp},
                                                   draw.shadowMap,
                                                   draw.weatherMaps,
                                                   draw.skyCube};
    pass.bindSamplers(kFragment, 0, textures);
    pass.pushUniforms(kFragment, 2, *draw.lights);
    const int lights = int(draw.lights->count.x);
    for (int k = 0; k < lights; ++k) {
        const int type = int(draw.lights->lights[k].color.w);
        if (type == 1 || type == 2) ++stats.waterLights;
    }

    // The rings from the first whose vertices are not all on the next one's grid already (the camera's height).
    const float height = kHeightTerm * std::abs(draw.camera.y - desc.level);
    const auto endOf = [&](float cell) { return (0.5f * float(cells) - kMorphMargin) * cell; };
    float cell = m_firstCell;
    while (endOf(cell) <= height && cell < 4096.0f) cell *= 2.0f;
    const glm::vec2 camera(draw.camera.x, draw.camera.z);
    glm::vec2 centre{0.0f};
    for (int ring = 0; ring < kRings; ++ring, cell *= 2.0f) {
        const float snap = 2.0f * cell;
        centre = glm::round(camera / snap) * snap;
        const float end = endOf(cell), start = kMorphStart * end;
        const bool last = ring == kRings - 1;
        wd.ring = glm::vec4(centre, cell, float(cells));
        wd.morph = glm::vec4(start, 1.0f / (end - start), height, last ? 1.0f : 0.0f);
        pass.pushUniforms(kVertex, 1, wd);
        pass.pushUniforms(kFragment, 1, wd);
        const std::uint32_t count = ring == 0 ? m_fullCount : m_ringCount;
        pass.bindIndexBuffer({ring == 0 ? gpu::BufferRef(m_fullIndices) : gpu::BufferRef(m_ringIndices), 0},
                             gpu::IndexFormat::Uint32);
        pass.drawIndexed(count);
        stats.waterTriangles += count / 3;
        ++stats.waterRings;
    }
    // The skirt: from just inside the last ring's rim, where its waves have faded out, to far beyond the horizon.
    const float rim = 0.5f * float(cells) * (cell * 0.5f);
    wd.ring = glm::vec4(centre, rim * 0.96f, 3.0f);
    wd.morph = glm::vec4(rim * 512.0f, 0.0f, 0.0f, 2.0f);
    pass.pushUniforms(kVertex, 1, wd);
    pass.pushUniforms(kFragment, 1, wd);
    pass.bindIndexBuffer({m_skirtIndices, 0}, gpu::IndexFormat::Uint32);
    pass.drawIndexed(48);
    stats.waterTriangles += 16;
}

} // namespace quench::render::detail
