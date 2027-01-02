#include "Water.h"

#include "RayTracing.h"
#include "shaders/WaterUniforms.h"

#include <quench/core/Log.h>
#include <quench/core/Profile.h>

#include <render_frame_shaders.h>
#include <render_water_shaders.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>
#include <tuple>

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
constexpr TextureFormat kBedFormat = TextureFormat::R16Float;
constexpr TextureFormat kShoreFormat = TextureFormat::Rgba16Float; // the bed map's with surf
constexpr TextureFormat kShelterFormat = TextureFormat::Rgba8Unorm;
// The sides of the bed map's squares (m), finest first.
constexpr float kBedSides[QUENCH_WATER_BED_LAYERS] = {256.0f, 2048.0f, 12288.0f};
static_assert(WaterRenderer::kBedLayers == QUENCH_WATER_BED_LAYERS);
static_assert(WaterRenderer::kMaxWakes == QUENCH_WATER_WAKES);
static_assert(water::kMaxCascades == QUENCH_WATER_NEAR_LAYER);
// The wake map: its side (m), the step it is simulated by (s), what a second leaves of the water's motion and of the
// foam, and how long it runs on after the last body wrote into it (s).
constexpr float kWakeSide = 128.0f;
constexpr double kWakeStep = 1.0 / 60.0;
constexpr float kWakeKept = 0.93f;
// What calm water wears a wave down by (m^2/s). Short crests lose energy faster than the broad swell.
constexpr float kWakeViscosity = 0.02f;
constexpr float kWakeFoamKept = 0.955f;
// What a second leaves of the air a body has beaten into the water, and how fast its foam and that air spread
// (m^2/s).
constexpr float kWakeAirKept = 0.975f;
constexpr float kWakeFoamSpread = 0.06f;
constexpr float kWakeAirSpread = 0.25f;
constexpr double kWakeRunsOn = 30.0;
// The surface lets go of it over the last of that time.
constexpr double kWakeFades = 6.0;
// The trail map: its side (m), how often it is stepped (s) and how long it stays after the last body (s).
constexpr float kTrailSide = 768.0f;
constexpr double kTrailStep = 0.1;
constexpr double kTrailRunsOn = 150.0;
// The surf map: its side (m), how often it is stepped (s), what a second leaves of its foam and of the air in the
// water, how long wet stone takes to dry (s), and the share of a wave that a steep shore sends back (estimates).
constexpr float kSurfSide = 192.0f;
constexpr double kSurfStep = 1.0 / 30.0;
constexpr float kSurfFoamKept = 0.955f;
constexpr float kSurfAirKept = 0.80f;
constexpr float kSurfDries = 150.0f;
constexpr float kSurfSentBack = 0.45f;
// The width of the map's rim, over which the surface lets go of it (m; wakeEnvelope in water.hlsl).
constexpr float kWakeRim = 24.0f;
// m/s: a body slower than this through the water leaves it alone unless it is pumping a jet.
constexpr float kWakeRest = 0.05f;
// The grid's triangles as the rasterizer sees them from under the water (SV_IsFrontFace there).
constexpr bool kUndersideIsFront = false;
constexpr int kWakeMaxSteps = 3;
// By default the map's centre lies this share of its side ahead of the camera.
constexpr float kWakeAhead = 0.25f;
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

// The share of the light entering a deep water that comes back out of it, a third of scattering / extinction
// (water_fs).
glm::vec3 deepReflectance(const water::WaterLook& look) {
    const glm::vec3 scattering = glm::max(look.scattering * look.deepScattering, glm::vec3(0.0f));
    const glm::vec3 absorption = glm::max(look.absorption * look.deepAbsorption, glm::vec3(0.0f));
    return 0.33f * scattering / glm::max(absorption + scattering, glm::vec3(1e-6f));
}

struct Detail {
    int modes;  // per side of a cascade
    int cells;  // per side of a ring
    float cell; // the innermost ring's (m)
    int bed;    // texels per side of a layer of the bed map
    int wake;   // texels per side of the wake map
    int trail;  // and of the trail map
    int surf;   // and of the surf map
};

Detail detailOf(Water quality) {
    switch (quality) {
    // The waves of Medium: with half its modes the waves of a few metres stood about half as high, on cells too large
    // for them, and a storm looked flatter than it threw a boat about. Low saves on the maps and on what the light does.
    case Water::Low: return {128, 96, 0.5f, 256, 256, 512, 256};
    case Water::High: return {QUENCH_WATER_FFT_LINE, 256, 0.125f, 1024, 1024, 1024, 768};
    default: return {128, 128, 0.25f, 512, 512, 768, 512};
    }
}

int log2Of(int v) {
    int bits = 0;
    while ((1 << bits) < v) ++bits;
    return bits;
}

// Strength and reciprocal length of the patches in both views of the open sea.
glm::vec2 windPatch(const water::WaterDesc& desc) {
    return {desc.bounded() ? 0.0f : std::clamp(desc.look.windPatches, 0.0f, 1.0f),
            1.0f / std::max(desc.look.windPatchSize, 10.0f)};
}

// The dry inside of a hull for WaterHull.hlsli, in the block of whichever shader reads it.
template <class Uniforms>
void placeHull(Uniforms& wd, const water::DryHull& hull) {
    if (hull.halfLength <= 0 || hull.halfHeight <= 0) return;
    const auto& pose = hull.transform;
    const auto& w = hull.halfWidths;
    wd.hullCentre = glm::vec4(glm::vec3(pose[3]), hull.halfLength);
    wd.hullRight = glm::vec4(glm::vec3(pose[0]), w[0]);
    wd.hullUp = glm::vec4(glm::vec3(pose[1]), hull.halfHeight);
    wd.hullAft = glm::vec4(glm::vec3(pose[2]), 2.f / hull.halfLength);
    wd.hullWidths = glm::vec4(w[1], w[2], w[3], w[4]);
    // Upright sides are a vee as wide at the bottom as at the top.
    const auto& keel = hull.veeHeight > 0 ? hull.keelWidths : hull.halfWidths;
    wd.hullVee = glm::vec4(keel[0], hull.veeHeight > 0 ? 1.f / hull.veeHeight : 0.f, hull.halfLength, 0.f);
    wd.hullKeel = glm::vec4(keel[1], keel[2], keel[3], keel[4]);
    static_assert(std::tuple_size_v<decltype(hull.shelves)> == glm::vec4::length());
    for (int i = 0; i < glm::vec4::length(); ++i) {
        const auto& shelf = hull.shelves[i];
        if (shelf.outer <= 0 || shelf.stern <= shelf.bow) continue;
        wd.hullVee.z = std::max({wd.hullVee.z, -shelf.bow, shelf.stern});
        wd.hullVee.w = std::max(wd.hullVee.w, shelf.outer);
        wd.shelfInner[i] = shelf.inner;
        wd.shelfSlope[i] = shelf.innerSlope;
        wd.shelfOuter[i] = shelf.outer;
        wd.shelfBottom[i] = shelf.bottom;
        wd.shelfBow[i] = shelf.bow;
        wd.shelfStern[i] = shelf.stern;
    }
}

} // namespace

bool WaterRenderer::supported(const gpu::Device& device) {
    const TextureUsage target = TextureUsage::ColorTarget | TextureUsage::Sampled;
    return device.supportsFormat(kFieldFormat, gpu::TextureType::Texture2DArray, target) &&
           device.supportsFormat(kExtraFormat, gpu::TextureType::Texture2DArray, target) &&
           device.supportsFormat(kBehindDepthFormat, gpu::TextureType::Texture2D, target);
}

bool WaterRenderer::init(gpu::Device& device, TextureFormat hdrFormat, TextureFormat depthFormat,
                         TextureFormat bedDepthFormat, TextureFormat motionFormat, std::uint32_t& pipelines) {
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
    // The view from under the water is an extra: without its pipeline the water is as seen from above only.
    if (made && !make(m_underPipeline, {.vertexShader = fullscreen,
                                        .fragmentShader = set.find("water_under_fs"),
                                        .colorTargets = {&drawTarget, 1},
                                        .depthFormat = depthFormat,
                                        .name = "render water under"}))
        log::warning("render", "no view from under the water (logged)");
    // Keep early depth rejection on open water when there is no interior to clip.
    if (made && !make(m_hullPipeline, {.vertexShader = set.find("water_vs"),
                                       .fragmentShader = set.find("water_hull_fs"),
                                       .depth = {.test = true, .write = true},
                                       .colorTargets = {&drawTarget, 1},
                                       .depthFormat = depthFormat,
                                       .name = "render water around hull"}))
        log::warning("render", "water hull clipping unavailable");
    // A water with an end has a fragment shader of its own (it discards what lies outside the rectangle).
    if (made && !make(m_boundedPipeline, {.vertexShader = set.find("water_vs"),
                                          .fragmentShader = set.find("water_bounded_fs"),
                                          .depth = {.test = true, .write = true},
                                          .colorTargets = {&drawTarget, 1},
                                          .depthFormat = depthFormat,
                                          .name = "render water bounded"}))
        log::warning("render", "a water with an end is not drawn (logged)");
    const gpu::ColorTargetDesc lightTarget{kFieldFormat, gpu::BlendState::additive()};
    if (made && !make(m_lightPipeline, {.vertexShader = set.find("water_light_vs"),
                                        .fragmentShader = set.find("water_light_fs"),
                                        .colorTargets = {&lightTarget, 1},
                                        .name = "render water light"}))
        log::warning("render", "the waves throw no light at what stands over them (logged)");
    Result<gpu::Sampler> waves = device.createSampler({.maxAnisotropy = 8.0f, .name = "render water waves"});
    Result<gpu::Sampler> vertex = device.createSampler({.name = "render water vertices"});
    Result<gpu::Sampler> floor = device.createSampler({.addressU = gpu::AddressMode::ClampToEdge,
                                                       .addressV = gpu::AddressMode::ClampToEdge,
                                                       .addressW = gpu::AddressMode::ClampToEdge,
                                                       .name = "render water floor"});
    if (!made || !waves || !vertex || !floor) {
        if (made)
            log::error("render", "water samplers: {}",
                       !waves    ? waves.error()
                       : !vertex ? vertex.error()
                                 : floor.error());
        *this = WaterRenderer{};
        log::error("render", "water pipelines failed (logged); no water");
        return false;
    }
    m_wavesSampler = std::move(*waves);
    m_vertexSampler = std::move(*vertex);
    m_floorSampler = std::move(*floor);
    // The wake map's step: without it, no wakes.
    const gpu::ColorTargetDesc wakeTarget{kFieldFormat, {}};
    const gpu::ColorTargetDesc trailTarget{kExtraFormat, {}};
    if (!make(m_wakePipeline, {.vertexShader = fullscreen,
                               .fragmentShader = set.find("water_wake_fs"),
                               .colorTargets = {&wakeTarget, 1},
                               .name = "render water wake"}) ||
        !make(m_trailPipeline, {.vertexShader = fullscreen,
                                .fragmentShader = set.find("water_trail_fs"),
                                .colorTargets = {&trailTarget, 1},
                                .name = "render water trail"})) {
        log::warning("render", "water's wake map: its pipeline failed; no wakes");
        m_wakePipeline = {};
    }
    // The water close to the camera, for frames that trace rays: without it they meet the water at its level.
    if (device.caps().rayTracing && !make(m_nearPipeline, {.vertexShader = fullscreen,
                                                           .fragmentShader = set.find("water_near_fs"),
                                                           .colorTargets = {&wakeTarget, 1},
                                                           .name = "render water near"}))
        log::warning("render", "rays meet the water at its level only (logged)");
    // The bed map: where its formats can be drawn and read, else the waves reach every shore whole.
    if (bedDepthFormat != TextureFormat::Invalid &&
        device.supportsFormat(kBedFormat, gpu::TextureType::Texture2DArray,
                              TextureUsage::ColorTarget | TextureUsage::Sampled) &&
        device.supportsFormat(bedDepthFormat, gpu::TextureType::Texture2D,
                              TextureUsage::DepthStencilTarget | TextureUsage::Sampled)) {
        const gpu::ColorTargetDesc bedTarget{kBedFormat, {}};
        Result<gpu::Sampler> bed = device.createSampler({.mipmapMode = gpu::MipmapMode::Nearest,
                                                         .addressU = gpu::AddressMode::ClampToEdge,
                                                         .addressV = gpu::AddressMode::ClampToEdge,
                                                         .name = "render water bed"});
        if (bed && make(m_bedPipeline, {.vertexShader = fullscreen,
                                        .fragmentShader = set.find("water_bed_fs"),
                                        .colorTargets = {&bedTarget, 1},
                                        .name = "render water bed"})) {
            m_bedSampler = std::move(*bed);
            m_bedDepthFormat = bedDepthFormat;
        } else {
            log::warning("render", "water's bed map: {}; the waves do not fade at shores",
                         bed ? "its pipeline failed" : bed.error());
            m_bedPipeline = {};
        }
    }
    // Surf on steep shores: what measures them, the surf map's step and the wet stone. Without them no surf.
    if (m_bedPipeline && device.supportsFormat(kShoreFormat, gpu::TextureType::Texture2DArray,
                                               TextureUsage::ColorTarget | TextureUsage::Sampled)) {
        const gpu::ColorTargetDesc shoreTarget{kShoreFormat, {}};
        // The stone's own light, less what the water in it keeps, and what the water adds.
        const gpu::ColorTargetDesc stoneTarget{hdrFormat,
                                               {.enabled = true,
                                                .srcColor = gpu::BlendFactor::One,
                                                .dstColor = gpu::BlendFactor::SrcAlpha,
                                                .srcAlpha = gpu::BlendFactor::Zero,
                                                .dstAlpha = gpu::BlendFactor::One}};
        if (!make(m_shoreRowsPipeline, {.vertexShader = fullscreen,
                                        .fragmentShader = set.find("water_shore_rows_fs"),
                                        .colorTargets = {&shoreTarget, 1},
                                        .name = "render water shore rows"}) ||
            !make(m_shorePipeline, {.vertexShader = fullscreen,
                                    .fragmentShader = set.find("water_shore_fs"),
                                    .colorTargets = {&shoreTarget, 1},
                                    .name = "render water shore"}) ||
            !make(m_surfPipeline, {.vertexShader = fullscreen,
                                   .fragmentShader = set.find("water_surf_fs"),
                                   .colorTargets = {&shoreTarget, 1},
                                   .name = "render water surf"})) {
            log::warning("render", "no surf on steep shores (logged)");
            m_surfPipeline = {};
        } else if (!make(m_stonePipeline, {.vertexShader = fullscreen,
                                           .fragmentShader = set.find("water_stone_fs"),
                                           .colorTargets = {&stoneTarget, 1},
                                           .name = "render water stone"})) {
            log::warning("render", "the surf does not wet the stone (logged)");
        }
    }
    if (device.supportsFormat(motionFormat, gpu::TextureType::Texture2D,
                              TextureUsage::ColorTarget | TextureUsage::Sampled)) {
        const gpu::ColorTargetDesc motionTarget{motionFormat, {}};
        if (!make(m_motionPipeline, {.vertexShader = fullscreen,
                                     .fragmentShader = set.find("water_motion_fs"),
                                     .colorTargets = {&motionTarget, 1},
                                     .name = "render water motion"}))
            log::warning("render", "the waves' own motion stays out of the motion vectors (logged)");
    }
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
    m_before = {};
    m_beforeFailed = false;
    m_moves = false;
    m_derivatives = {};
    m_extra[0] = {};
    m_extra[1] = {};
    m_slopeMap = {};
    m_slopesFailed = false;
    m_light = {};
    m_lightIndices = {};
    m_lightCount = 0;
    m_lightFailed = false;
    m_behind = {};
    m_behindDepth = {};
    m_far = {};
    m_farDepth = {};
    m_bed = {};
    m_bedDepth = {};
    m_bedLayers = {};
    m_bedWanted = {};
    takeShelter(nullptr);
    releaseSurf();
    m_shoreRows = {};
    releaseWakes();
    m_fullIndices = {};
    m_ringIndices = {};
    m_skirtIndices = {};
    m_fullCount = m_ringCount = 0;
    m_cells = 0;
    m_modes = 0;
    m_history = false;
    m_spectrumUploaded = false;
}

bool WaterRenderer::ensureWaves(const water::WaterDesc& desc, int modes) {
    // What the waves are made of: the sea state and, for a water with an end, its basin.
    water::WaterDesc basin;
    basin.sea = desc.sea;
    basin.centre = desc.centre;
    basin.halfExtent = desc.halfExtent;
    basin.wallReflection = desc.wallReflection;
    basin.lee = desc.lee;
    basin.gustiness = desc.gustiness;
    basin.stir = desc.stir;
    basin.buildUp = desc.buildUp;
    if (m_wavesMade && m_basinDesc == basin && m_waves.resolution() == modes) return true;
    QUENCH_PROFILE_ZONE("render.water.waves");
    m_waves = water::Waves(basin, {.cascades = kCascades, .resolution = modes});
    m_basinDesc = basin;
    m_wavesMade = true;
    m_seaMade = true;
    m_spectrumUploaded = false;
    return m_waves.cascades() == kCascades && m_waves.resolution() == modes;
}

bool WaterRenderer::ensureTextures(int modes) {
    if (m_displacement && m_modes == modes) return true;
    m_displacement = {};
    m_before = {};
    m_beforeFailed = false;
    m_derivatives = {};
    m_extra[0] = {};
    m_extra[1] = {};
    m_history = false;
    m_near = glm::vec4(0.0f);
    const auto n = std::uint32_t(modes);
    const auto make = [&](gpu::Texture& out, TextureFormat format, const char* name, int layers = kCascades) {
        Result<gpu::Texture> t = m_device->createTexture({.type = gpu::TextureType::Texture2DArray,
                                                          .format = format,
                                                          .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                                          .width = n,
                                                          .height = n,
                                                          .layers = std::uint32_t(layers),
                                                          .mipLevels = gpu::fullMipCount(n, n),
                                                          .name = name});
        if (!t) {
            log::error("render", "{} ({} x {} x {}): {}; no water", name, n, n, layers, t.error());
            return false;
        }
        out = std::move(*t);
        return true;
    };
    if (!make(m_displacement, kFieldFormat, "render water displacement") ||
        !make(m_derivatives, kFieldFormat, "render water derivatives", kCascades + (m_nearPipeline ? 1 : 0)) ||
        !make(m_extra[0], kExtraFormat, "render water extra 0") ||
        !make(m_extra[1], kExtraFormat, "render water extra 1")) {
        m_displacement = {};
        return false;
    }
    m_modes = modes;
    m_slopesFailed = false;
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
    const auto run = [&](const gpu::ComputePipeline& pipeline, const gpu::Buffer& source, const gpu::Buffer& target,
                         std::uint32_t groupsX, std::uint32_t groupsY) {
        const gpu::StorageBufferWrite writes[] = {{.buffer = target}};
        gpu::ComputePass pass = commands.beginComputePass(writes);
        if (!pass) return false;
        pass.bindPipeline(pipeline);
        const gpu::BufferRef read = source;
        pass.bindStorageBuffers(0, {&read, 1});
        pass.pushUniforms(0, u);
        pass.dispatch(groupsX, groupsY, std::uint32_t(kCascades));
        pass.end();
        return true;
    };
    u.stage = glm::vec4(turn, 0.0f, 0.0f, 0.0f);
    if (!run(m_spectrumPipeline, m_spectrum, m_work[0], groups, groups)) return false;
    u.stage = glm::vec4(0.0f);
    if (!run(m_fftPipeline, m_work[0], m_work[1], n, 1)) return false;
    u.stage.y = 1.0f;
    return run(m_fftPipeline, m_work[1], m_work[0], n, 1);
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

WaterRenderer::SlopeMap WaterRenderer::castLight(gpu::CommandBuffer& commands, float level, glm::vec3 towardSun) {
    constexpr int kCells = 128;
    constexpr float kBeyond = 0.25f; // light from facets beyond the patch's edge lands inside it too
    if (m_lightFailed || !m_lightPipeline || m_waves.cascades() < kCascades || !m_derivatives || towardSun.y <= 0.0f)
        return {};
    if (!m_light) {
        const auto side = std::uint32_t(QUENCH_WATER_LIGHT_TILE + 2.0f * QUENCH_WATER_LIGHT_BORDER);
        Result<gpu::Texture> map = m_device->createTexture({.format = kFieldFormat,
                                                            .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                                            .width = 2 * side,
                                                            .height = side,
                                                            .name = "render water light"});
        std::vector<std::uint32_t> indices;
        indices.reserve(std::size_t(kCells * kCells) * 6);
        for (std::uint32_t j = 0; j < kCells; ++j)
            for (std::uint32_t i = 0; i < kCells; ++i) {
                const std::uint32_t v = j * (kCells + 1) + i, w = v + kCells + 1;
                indices.insert(indices.end(), {v, w, v + 1, v + 1, w, w + 1});
            }
        const std::span<const std::byte> bytes = std::as_bytes(std::span(indices));
        Result<gpu::Buffer> grid = m_device->createBuffer(
            {.usage = BufferUsage::Index, .size = std::uint32_t(bytes.size()), .name = "render water light grid"});
        if (grid)
            if (Result<void> r = m_device->upload(*grid, 0, bytes); !r) grid = Error{r.error()};
        if (!map || !grid) {
            log::warning("render", "the light the waves throw back: {}", !map ? map.error() : grid.error());
            m_lightFailed = true;
            return {};
        }
        m_light = std::move(*map);
        m_lightIndices = std::move(*grid);
        m_lightCount = std::uint32_t(indices.size());
    }
    // quenchWaterLightWay
    const glm::vec3 L = glm::normalize(towardSun);
    const float y = std::max(L.y, QUENCH_WATER_LIGHT_LOW);
    const glm::vec2 flat = glm::vec2(L.x, L.z) * std::sqrt((1.0f - y * y) / std::max(L.x * L.x + L.z * L.z, 1e-6f));
    const gpu::ColorTarget target{.texture = m_light, .clear = {0.0f, 0.0f, 0.0f, 0.0f}, .cycle = true};
    gpu::RenderPass pass = commands.beginRenderPass(target);
    if (!pass) return {};
    pass.bindPipeline(m_lightPipeline);
    pass.bindSampler(kVertex, 0, {m_derivatives, m_vertexSampler});
    pass.bindIndexBuffer({m_lightIndices, 0}, gpu::IndexFormat::Uint32);
    for (int tile = 0; tile < 2; ++tile) {
        const int cascade = kCascades - 2 + tile;
        const float side = m_waves.patchLength(cascade);
        // Waves of less than two of the grid's cells would only make noise.
        const float mip = std::log2(std::max(float(m_modes) * (1.0f + 2.0f * kBeyond) / float(kCells), 1.0f));
        for (int channel = 0; channel < 4; ++channel) {
            shader::WaterLightUniforms wl{};
            wl.way = glm::vec4(flat.x, y, flat.y, QUENCH_WATER_LIGHT_RUN * std::exp(float(channel)));
            wl.patch = glm::vec4(side, float(cascade), 1.0f / float(m_modes), mip);
            wl.grid = glm::vec4(float(kCells), kBeyond, float(tile), 0.0f);
            wl.channel[channel] = 1.0f;
            pass.pushUniforms(kVertex, 1, wl);
            pass.pushUniforms(kFragment, 1, wl);
            pass.drawIndexed(m_lightCount);
        }
    }
    pass.end();
    return {{m_light, m_floorSampler},
            {1.0f / m_waves.patchLength(kCascades - 2), 1.0f / m_waves.patchLength(kCascades - 1), 1.0f, level}};
}

WaterRenderer::SlopeMap WaterRenderer::copySlopes(gpu::CommandBuffer& commands, float level) {
    // Use the shortest non-terminal band for a stable, band-limited slope field. The last
    // cascade extends to the Nyquist limit and would flicker on even a slow camera move.
    constexpr int band = kCascades - 2;
    const unsigned mip = m_modes > 128 ? 1u : 0u;
    const auto size = std::uint32_t(m_modes) >> mip;
    if (m_slopesFailed) return {};
    if (!m_slopeMap || m_slopeMap.desc().width != size) {
        auto made = m_device->createTexture({.format = kFieldFormat,
                                             .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                             .width = size,
                                             .height = size,
                                             .name = "open water slopes for materials"});
        if (!made) {
            m_slopesFailed = true;
            log::warning("render", "water slope map: {}", made.error());
            return {};
        }
        m_slopeMap = std::move(*made);
    }
    commands.blit({.source = {.texture = m_derivatives, .mipLevel = mip, .layer = band},
                   .destination = {.texture = m_slopeMap},
                   .filter = gpu::Filter::Nearest});
    const float length = m_waves.patchLength(band);
    // Mip filtering centres a coarse pixel over the contributing fine texels.
    return {{m_slopeMap, m_vertexSampler}, {1.f / length, length / float(size), 0.5f / float(m_modes), level}};
}

bool WaterRenderer::simulate(gpu::CommandBuffer& commands, const water::WaterDesc& desc, const Frame& frame,
                             const gpu::Sampler& pointClamp, RenderStats& stats) {
    QUENCH_PROFILE_ZONE("render.water.simulate");
    if (!ready() || (desc.bounded() && !m_boundedPipeline)) return false;
    const Detail detail = detailOf(frame.quality);
    const bool compute = frame.compute && computes();
    const int modes = compute ? detail.modes : std::min(detail.modes, kCpuModes);
    if (!ensureWaves(desc, modes) || !ensureTextures(modes) || !ensureBuffers(modes, compute) ||
        !ensureMesh(detail.cells))
        return false;
    // A basin's chop is far shorter than a sea's: its nearest cells take about eight to its dominant wave, so that
    // the crests stand up in the mesh rather than only in the light (the rings are as many, the far ones smaller).
    m_firstCell = detail.cell;
    if (m_waves.basin().active)
        m_firstCell = std::min(detail.cell, std::max(m_waves.peakLength() / 8.0f, detail.cell / 8.0f));

    const double turns = frame.time / double(water::kPeriod);
    const bool evaluated =
        compute ? evaluateOnGpu(commands, float(turns - std::floor(turns))) : evaluateOnCpu(commands, frame.time);
    if (!evaluated) return false;

    // The waves of the frame before, for their motion across the image.
    const double since = frame.time - m_lastTime;
    m_moves = frame.motion && m_motionPipeline && m_history && !m_seaMade && since >= 0.0 && since < 0.2;
    m_seaMade = false;
    if (!frame.motion || !m_motionPipeline) {
        m_before = {};
    } else {
        if (!m_before) m_moves = false;
        if (!m_before && !m_beforeFailed) {
            Result<gpu::Texture> made = m_device->createTexture(m_displacement.desc());
            if (made) m_before = std::move(*made);
            else {
                m_beforeFailed = true;
                log::error("render", "the waves of the frame before: {}", made.error());
            }
        }
        if (m_before) std::swap(m_displacement, m_before);
    }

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
    takeShelter(desc.bounded() ? nullptr : frame.shelter);
    stats.waterShelter = std::uint32_t(m_shelterField.state.x);
    m_near = glm::vec4(0.0f);
    if (frame.rays && m_nearPipeline && !m_waves.basin().active) mapForRays(commands, desc, frame, pointClamp);
    commands.generateMipmaps(m_derivatives);
    commands.generateMipmaps(m_extra[write]);
    m_extraIndex = write;
    m_history = true;
    m_lastTime = frame.time;
    stats.waterModes = std::uint32_t(modes);
    stats.waterHeight = m_waves.significantHeight();
    return true;
}

void WaterRenderer::takeShelter(const water::ShelterField* field) {
    m_shelterField = {};
    if (!field || field->empty() || field->maps->count <= 0) {
        m_shelter = {};
        m_shelterMaps = {};
        m_shelterFailed = false;
        return;
    }
    if (m_shelterFailed) return;
    const std::shared_ptr<const water::ShelterMaps>& maps = field->maps;
    // Maps of another resolution do not lie in the same texture: the new ones show at once.
    const bool same = !field->before || field->before->resolution == maps->resolution;
    const std::shared_ptr<const water::ShelterMaps> before = field->shown < 1.0f && same ? field->before : nullptr;
    const auto side = std::uint32_t(maps->resolution);
    const int wanted = std::max(maps->count, before ? before->count : 0);
    if (!m_shelter || m_shelter.desc().width != side || int(m_shelter.desc().layers) < 2 * wanted) {
        m_shelterMaps = {};
        Result<gpu::Texture> made = m_device->createTexture({.type = gpu::TextureType::Texture2DArray,
                                                             .format = kShelterFormat,
                                                             .usage = TextureUsage::Sampled,
                                                             .width = side,
                                                             .height = side,
                                                             .layers = std::uint32_t(2 * wanted),
                                                             .name = "render water shelter"});
        if (!made) {
            log::error("render", "water's shelter ({} x {} x {}): {}; the sea is open everywhere", side, side,
                       2 * wanted, made.error());
            m_shelter = {};
            m_shelterFailed = true;
            return;
        }
        m_shelter = std::move(*made);
    }
    const int half = int(m_shelter.desc().layers) / 2;
    const auto upload = [&](const std::shared_ptr<const water::ShelterMaps>& from, int to) {
        for (int i = 0; i < from->count; ++i) {
            const std::span<const std::byte> texels =
                std::as_bytes(std::span(from->texels))
                    .subspan(from->squareBytes() * std::size_t(i), from->squareBytes());
            if (Result<void> r =
                    m_device->upload({.texture = m_shelter, .layer = std::uint32_t(to * half + i)}, texels);
                !r) {
                log::error("render", "water's shelter: {}; the sea is open everywhere", r.error());
                m_shelter = {};
                m_shelterMaps = {};
                m_shelterFailed = true;
                return false;
            }
        }
        m_shelterMaps[std::size_t(to)] = from;
        return true;
    };
    int now = m_shelterMaps[0] == maps ? 0 : m_shelterMaps[1] == maps ? 1 : -1;
    if (now < 0) {
        now = before && m_shelterMaps[0] == before ? 1 : 0;
        if (!upload(maps, now)) return;
    }
    if (before && m_shelterMaps[std::size_t(now ^ 1)] != before && !upload(before, now ^ 1)) return;

    shader::WaterShelterUniforms& ws = m_shelterField;
    ws.state = glm::vec4(float(maps->count), before ? float(before->count) : 0.0f,
                         same ? std::clamp(field->shown, 0.0f, 1.0f) : 1.0f, float(field->paint));
    ws.layers = glm::vec4(float(now * half), float((now ^ 1) * half), 0.0f, 0.0f);
    const float whole = m_waves.heightFrom(0);
    for (int c = 0; c < kCascades; ++c) {
        water::BandShares own{};
        own[std::size_t(c)] = 1.0f;
        const float height = whole > 0.0f ? m_waves.heightFrom(0, own) / whole : 0.0f;
        ws.bands[c] = height * height;
    }
    for (int i = 0; i < maps->count; ++i) ws.places[now * half + i] = maps->places[std::size_t(i)];
    if (before)
        for (int i = 0; i < before->count; ++i) ws.places[(now ^ 1) * half + i] = before->places[std::size_t(i)];
}

gpu::TextureSamplerBinding WaterRenderer::shelterBinding() const {
    // Without a field its samplers read a texture of the right kind that the shader never looks at.
    return m_shelterField.state.x > 0.0f ? gpu::TextureSamplerBinding{m_shelter, m_floorSampler}
                                         : gpu::TextureSamplerBinding{m_extra[0], m_vertexSampler};
}

void WaterRenderer::placeSurface(shader::WaterDrawUniforms& wd, const water::WaterDesc& desc) const {
    wd.place = glm::vec4(desc.level, float(m_waves.drawnCascades()), float(m_modes),
                         float(m_displacement.desc().mipLevels - 1));
    for (int c = 0; c < kCascades; ++c) {
        wd.patches[c] = 1.0f / m_waves.patchLength(c);
        wd.shoal[c] = 1.0f / m_waves.wholeDepth(c);
    }
    wd.shore.w = bedLayers() > 0 ? 1.0f : 0.0f;
    if (wd.shore.w > 0.0f)
        for (int layer = 0; layer < kBedLayers; ++layer) {
            const BedLayer& has = m_bedLayers[std::size_t(layer)];
            if (has.valid) wd.bed[layer] = glm::vec4(has.square.centre, 1.0f / has.square.side, 0.0f);
        }
    wd.foam = glm::vec4(desc.look.foamColor, std::max(desc.look.foam, 0.0f));
    wd.shelter = m_shelterField;
    if (m_wakeLive && m_wake[m_wakeIndex]) wd.wake = glm::vec4(m_wakeCentre, 1.0f / kWakeSide, m_wakeTexel);
    if (m_trailHistory)
        wd.trail = glm::vec4(m_trailCentre, 1.0f / m_trailSide,
                             float(std::clamp((kWakeRunsOn - m_wakeQuiet) / kWakeFades, 0.0, 1.0)));
    if (m_surfOn && wd.shore.w > 0.0f && m_bed.desc().format == kShoreFormat && !desc.bounded()) {
        wd.surf = glm::vec4(1.0f, kSurfSentBack, m_surfStrength, float(m_bed.desc().width));
        if (m_surfHistory)
            wd.surfMap = glm::vec4(m_surfCentre, 1.0f / kSurfSide, kSurfSide / float(m_surf[0].desc().width));
    }
}

void WaterRenderer::setSurf(bool on, float strength) {
    m_surfOn = on && m_surfPipeline;
    m_surfStrength = std::clamp(strength, 0.0f, 2.0f);
    if (!m_surfOn && m_surf[0]) releaseSurf();
}

void WaterRenderer::releaseSurf() {
    m_surf[0] = {};
    m_surf[1] = {};
    m_surfHistory = false;
}

bool WaterRenderer::stepSurf(gpu::CommandBuffer& commands, const water::WaterDesc& desc, const SurfFrame& frame,
                             std::span<const Blow> blows) {
    if (!m_surfOn || m_surfFailed || !m_displacement || bedLayers() == 0 || m_bed.desc().format != kShoreFormat ||
        desc.bounded())
        return false;
    const auto n = std::uint32_t(detailOf(frame.quality).surf);
    if (!m_surf[0] || m_surf[0].desc().width != n) {
        releaseSurf();
        for (int i = 0; i < 2; ++i) {
            Result<gpu::Texture> t =
                m_device->createTexture({.format = kShoreFormat,
                                         .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                         .width = n,
                                         .height = n,
                                         .name = i == 0 ? "render water surf 0" : "render water surf 1"});
            if (!t) {
                log::error("render", "water's surf map ({} x {}): {}; no surf", n, n, t.error());
                releaseSurf();
                m_surfFailed = true;
                return false;
            }
            m_surf[i] = std::move(*t);
        }
    }
    const float texel = kSurfSide / float(n);
    const glm::vec2 wanted = glm::vec2(frame.camera.x, frame.camera.z) + frame.ahead * (0.25f * kSurfSide);
    const glm::vec2 apart = glm::abs(wanted - m_surfCentre);
    // After a pause or a jump of the clock, and far from where it was, the map starts as the sea would have left it.
    if (m_surfHistory &&
        (frame.time < m_surfTime || frame.time - m_surfTime > 2.0 || std::max(apart.x, apart.y) > 0.9f * kSurfSide))
        m_surfHistory = false;
    const double since = m_surfHistory ? frame.time - m_surfTime : 0.0;
    // A clock that stands still does not step it, but a camera that goes on takes it along.
    const bool leaves = std::max(apart.x, apart.y) > 0.08f * kSurfSide;
    if (m_surfHistory && since < kSurfStep - 1e-6 && !(since == 0.0 && leaves)) return true;
    const glm::vec2 scroll = m_surfHistory ? glm::round((wanted - m_surfCentre) / texel) : glm::vec2(0.0f);
    m_surfCentre = m_surfHistory ? m_surfCentre + scroll * texel : glm::round(wanted / texel) * texel;

    shader::WaterDrawUniforms wd{};
    placeSurface(wd, desc);
    wd.surfMap = glm::vec4(m_surfCentre, 1.0f / kSurfSide, texel);
    wd.waves = glm::vec4(0.0f, m_waves.significantHeight(), 0.0f, washReach());
    wd.shore.y = m_waves.spectrumHeight() + 0.25f;
    const float length = glm::length(desc.sea.windDirection);
    wd.basin = glm::vec4(-1.0f, length > 1e-4f ? desc.sea.windDirection / length : glm::vec2(1.0f, 0.0f), 0.0f);
    shader::WaterSurfUniforms ws{};
    const float dt = float(since);
    ws.step = glm::vec4(scroll / float(n), dt, m_surfHistory ? 1.0f : 0.0f);
    std::size_t count = 0;
    for (const Blow& blow : blows) {
        if (count == std::size_t(QUENCH_WATER_BLOWS)) break;
        ws.blowAt[count] = glm::vec4(blow.position, blow.halfLength, blow.age);
        ws.blowHow[count] = glm::vec4(blow.out, blow.speed, blow.volume);
        ++count;
    }
    ws.drift = glm::vec4(0.012f * frame.wind, float(std::fmod(frame.time, 4096.0)), float(count));
    ws.keep = glm::vec4(std::pow(kSurfFoamKept, dt), std::pow(kSurfAirKept, dt), 1.0f / kSurfDries, 0.0f);
    const int write = m_surfIndex ^ 1;
    const gpu::ColorTarget target{.texture = m_surf[write], .load = gpu::LoadOp::DontCare};
    gpu::RenderPass pass = commands.beginRenderPass({&target, 1});
    if (!pass) return false;
    const gpu::TextureSamplerBinding sources[] = {{m_displacement, m_vertexSampler},
                                                  {m_bed, m_bedSampler},
                                                  shelterBinding(),
                                                  {m_surf[m_surfIndex], m_floorSampler}};
    pass.bindPipeline(m_surfPipeline);
    pass.bindSamplers(kFragment, 0, sources);
    pass.pushUniforms(kFragment, 1, wd);
    pass.pushUniforms(kFragment, 2, ws);
    pass.draw(3);
    pass.end();
    m_surfIndex = write;
    m_surfTime = frame.time;
    m_surfHistory = true;
    return true;
}

bool WaterRenderer::makeStoneNoise(gpu::CommandBuffer& commands) {
    if (m_stoneNoise) return true;
    if (m_stoneNoiseFailed) return false;
    m_stoneNoiseFailed = true; // until all of it stands
    constexpr std::uint32_t n = 64, bytes = n * n * n;
    Result<gpu::Sampler> sampler = m_device->createSampler({.name = "render water stone noise"}); // linear, repeating
    Result<gpu::Texture> noise = m_device->createTexture({.type = gpu::TextureType::Texture3D,
                                                          .format = gpu::TextureFormat::R8Unorm,
                                                          .usage = gpu::TextureUsage::Sampled,
                                                          .width = n,
                                                          .height = n,
                                                          .layers = n,
                                                          .name = "render water stone noise"});
    Result<gpu::TransferBuffer> transfer = m_device->createTransferBuffer({.size = bytes, .name = "render water stone noise"});
    if (!sampler || !noise || !transfer) {
        log::error("render", "the noise of wet stone: {}; the surf does not wet the stone",
                   !sampler ? sampler.error() : !noise ? noise.error() : transfer.error());
        return false;
    }
    const std::span<std::byte> mapped = transfer->map();
    if (mapped.size() < bytes) return false;
    std::uint32_t state = 0x9e3779b9u;
    for (std::uint32_t i = 0; i < bytes; ++i) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        mapped[i] = std::byte(state >> 24);
    }
    transfer->unmap();
    gpu::CopyPass copy = commands.beginCopyPass();
    if (!copy) return false;
    for (std::uint32_t z = 0; z < n; ++z)
        copy.upload(*transfer, z * n * n, {.texture = *noise, .z = z, .width = n, .height = n});
    copy.end();
    m_stoneNoise = std::move(*noise);
    m_stoneNoiseSampler = std::move(*sampler);
    m_stoneNoiseFailed = false;
    return true;
}

bool WaterRenderer::wetStone(gpu::CommandBuffer& commands, const gpu::Texture& hdr, const gpu::Texture& depth,
                             const water::WaterDesc& desc, const Draw& draw) {
    if (!m_stonePipeline || !m_surfOn || !m_surfHistory || !draw.pointClamp || !makeStoneNoise(commands)) return false;
    shader::WaterDrawUniforms wd{};
    placeSurface(wd, desc);
    if (wd.surf.x == 0.0f) return false;
    wd.lens = glm::vec4(0.5f * draw.proj[0][0], 0.5f * draw.proj[1][1], draw.nearPlane, 0.0f);
    wd.waves = glm::vec4(0.0f, m_waves.significantHeight(), 0.0f, washReach());
    const bool faces = draw.normals && *draw.normals && draw.normals->desc().width == depth.desc().width &&
                       draw.normals->desc().height == depth.desc().height;
    if (faces) wd.surf.x = 2.0f;
    const gpu::ColorTarget target{.texture = hdr, .load = gpu::LoadOp::Load};
    gpu::RenderPass pass = commands.beginRenderPass({&target, 1});
    if (!pass) return false;
    const gpu::TextureSamplerBinding sources[] = {{depth, *draw.pointClamp},
                                                  {m_bed, m_bedSampler},
                                                  {m_surf[m_surfIndex], m_floorSampler},
                                                  draw.shadowMap,
                                                  draw.weatherMaps,
                                                  draw.skyCube,
                                                  shelterBinding(),
                                                  faces ? gpu::TextureSamplerBinding{*draw.normals, *draw.pointClamp}
                                                        : draw.weatherMaps,
                                                  {m_displacement, m_vertexSampler},
                                                  {m_stoneNoise, m_stoneNoiseSampler}};
    pass.bindPipeline(m_stonePipeline);
    pass.bindSamplers(kFragment, 0, sources);
    pass.pushUniforms(kFragment, 1, wd);
    pass.draw(3);
    pass.end();
    return true;
}

bool WaterRenderer::drawMotion(gpu::CommandBuffer& commands, const gpu::Texture& velocity, const gpu::Texture& depth,
                               const water::WaterDesc& desc, const glm::mat4& proj, const gpu::Sampler& pointClamp) {
    if (!m_moves || !m_before || !m_behindDepth || desc.bounded() || m_waves.basin().active) return false;
    if (m_behindDepth.desc().width != depth.desc().width || m_behindDepth.desc().height != depth.desc().height)
        return false;
    shader::WaterDrawUniforms wd{};
    placeSurface(wd, desc);
    wd.waves = glm::vec4(0.0f, m_waves.significantHeight(), 0.0f, washReach());
    // y: the image's halves over the slope of a sight line, w: how far off the motion counts (m): there the water of a
    // high sea crosses a twentieth of a pixel in a sixtieth of a second.
    const float pixels = 0.5f * proj[1][1] * float(depth.desc().height);
    const float speed = 0.6f + 1.1f * std::sqrt(m_waves.significantHeight()); // m/s, of its water
    wd.lens = glm::vec4(0.5f * proj[0][0], 0.5f * proj[1][1], 0.0f, pixels * speed / (60.0f * 0.05f));
    const gpu::ColorTarget target{.texture = velocity, .load = gpu::LoadOp::Load};
    gpu::RenderPass pass = commands.beginRenderPass({&target, 1});
    if (!pass) return false;
    const gpu::TextureSamplerBinding sources[] = {
        {depth, pointClamp},
        {m_behindDepth, pointClamp},
        {m_displacement, m_vertexSampler},
        {m_before, m_vertexSampler},
        wd.shore.w > 0.0f ? gpu::TextureSamplerBinding{m_bed, m_bedSampler}
                          : gpu::TextureSamplerBinding{m_extra[0], pointClamp},
        shelterBinding()};
    pass.bindPipeline(m_motionPipeline);
    pass.bindSamplers(kFragment, 0, sources);
    pass.pushUniforms(kFragment, 1, wd);
    pass.draw(3);
    pass.end();
    return true;
}

void WaterRenderer::mapForRays(gpu::CommandBuffer& commands, const water::WaterDesc& desc, const Frame& frame,
                               const gpu::Sampler& pointClamp) {
    // The finer the waves' textures, the wider: 48, 64 and 96 m.
    const float side = 0.25f * float(m_modes) + 32.0f, texel = side / float(m_modes);
    const glm::vec2 centre = glm::round(glm::vec2(frame.camera.x, frame.camera.z) / texel) * texel;
    shader::WaterDrawUniforms wd{};
    placeSurface(wd, desc);
    wd.ring = glm::vec4(centre, texel, 0.0f);
    const gpu::ColorTarget target{
        .texture = m_derivatives, .layer = QUENCH_WATER_NEAR_LAYER, .load = gpu::LoadOp::DontCare};
    gpu::RenderPass pass = commands.beginRenderPass({&target, 1});
    if (!pass) return;
    // Without a bed or a wake their samplers read a texture of the right kind that the shader never looks at.
    const gpu::TextureSamplerBinding textures[] = {
        {m_displacement, m_vertexSampler},
        wd.shore.w > 0.0f ? gpu::TextureSamplerBinding{m_bed, m_bedSampler}
                          : gpu::TextureSamplerBinding{m_extra[0], pointClamp},
        wd.wake.z > 0.0f ? gpu::TextureSamplerBinding{m_wake[m_wakeIndex], m_floorSampler}
                         : gpu::TextureSamplerBinding{frame.blank, pointClamp},
        wd.trail.z > 0.0f ? gpu::TextureSamplerBinding{m_trail[m_trailIndex], m_floorSampler}
                          : gpu::TextureSamplerBinding{frame.blank, pointClamp},
        shelterBinding()};
    pass.bindPipeline(m_nearPipeline);
    pass.bindSamplers(kFragment, 0, textures);
    pass.pushUniforms(kFragment, 1, wd);
    pass.draw(3);
    pass.end();
    // Where the rays begin to look for the waves: over all but a rare crest, and over the wave at a fast bow.
    const float crest = 0.9f * m_waves.significantHeight() + (wd.wake.z > 0.0f ? 0.4f : 0.05f);
    m_near = glm::vec4(centre, 1.0f / side, crest);
}

bool WaterRenderer::copyBehind(gpu::CommandBuffer& commands, const gpu::Texture& hdr, const gpu::Texture& depth,
                               const gpu::Sampler& pointClamp, bool withoutNear) {
    const std::uint32_t w = hdr.desc().width, h = hdr.desc().height;
    gpu::Texture& image = withoutNear ? m_far : m_behind;
    gpu::Texture& distance = withoutNear ? m_farDepth : m_behindDepth;
    if (!image || image.desc().width != w || image.desc().height != h) {
        image = {};
        distance = {};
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
        image = std::move(*color);
        distance = std::move(*far);
    }
    const gpu::ColorTarget targets[] = {{.texture = image, .load = gpu::LoadOp::DontCare, .cycle = true},
                                        {.texture = distance, .load = gpu::LoadOp::DontCare, .cycle = true}};
    gpu::RenderPass pass = commands.beginRenderPass(targets);
    if (!pass) return false;
    const gpu::TextureSamplerBinding sources[] = {{hdr, pointClamp}, {depth, pointClamp}};
    pass.bindPipeline(m_copyPipeline);
    pass.bindSamplers(kFragment, 0, sources);
    pass.draw(3);
    pass.end();
    return true;
}

void WaterRenderer::releaseWakes() {
    m_wake[0] = {};
    m_wake[1] = {};
    m_wakeHistory = false;
    m_wakeLive = false;
    m_wakeOwed = 0.0;
}

void WaterRenderer::releaseTrail() {
    m_trail[0] = {};
    m_trail[1] = {};
    m_trailHistory = false;
}

bool WaterRenderer::stepTrail(gpu::CommandBuffer& commands, const WakeFrame& frame, std::span<const WakeStamp> stamps,
                              const WakeStamp* followed) {
    const auto n = std::uint32_t(detailOf(frame.quality).trail);
    const float texel = kTrailSide / float(n);
    if (!m_trail[0] || m_trail[0].desc().width != n) {
        releaseTrail();
        for (int i = 0; i < 2; ++i) {
            Result<gpu::Texture> t =
                m_device->createTexture({.format = kExtraFormat,
                                         .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                         .width = n,
                                         .height = n,
                                         .name = i == 0 ? "render water trail 0" : "render water trail 1"});
            if (!t) {
                log::error("render", "water's trail map ({} x {}): {}; no wakes", n, n, t.error());
                return false;
            }
            m_trail[i] = std::move(*t);
        }
    }
    const bool history = m_trailHistory;
    const double passed = history ? std::max(frame.time - m_trailTime, 0.0) : 0.0;
    m_trailTime = frame.time;
    // Around the camera, or most of it astern of the one boat that is under way. It comes after a turn slowly: what
    // it drops at its far end is gone.
    const glm::vec2 eye(frame.camera.x, frame.camera.z);
    glm::vec2 wanted = eye + frame.ahead * (0.2f * kTrailSide);
    if (followed) wanted = followed->position - 0.25f * kTrailSide * glm::normalize(followed->forward);
    if (!history || glm::distance(wanted, m_trailAim) > 0.75f * kTrailSide)
        m_trailAim = wanted;
    else
        m_trailAim += (wanted - m_trailAim) * float(1.0 - std::exp(-passed / 3.0));
    // Its texels lie still in the water, which may flow.
    if (history) m_trailCentre += frame.current.wakeVelocity() * float(passed);
    const double since = frame.time - m_trailStepped;
    if (history && since < kTrailStep - 1e-6) return true;
    const glm::vec2 scroll = history ? glm::round((m_trailAim - m_trailCentre) / texel) : glm::vec2(0.0f);
    m_trailCentre = history ? m_trailCentre + scroll * texel : m_trailAim;
    const float dt = history ? float(since) : 0.0f;
    m_trailStepped = frame.time;

    shader::WaterTrailUniforms wt{};
    wt.step = glm::vec4(scroll / float(n), dt, history ? 1.0f : 0.0f);
    wt.place = glm::vec4(m_trailCentre, kTrailSide, 1.0f / float(n));
    const float perStep = 4.0f * dt / (texel * texel);
    wt.fade = glm::vec4(std::pow(kWakeFoamKept, dt), std::pow(kWakeAirKept, dt),
                        std::min(kWakeFoamSpread * perStep, 0.8f), std::min(kWakeAirSpread * perStep, 0.8f));
    std::size_t count = 0;
    for (const WakeStamp& s : stamps) {
        if (count == std::size_t(QUENCH_WATER_WAKES)) break;
        const float length = glm::length(s.forward), way = std::abs(s.speed);
        if (way < kWakeRest || length < 1e-4f) continue;
        const glm::vec2 forward = s.forward / length;
        // Narrow behind a hull that sails through the water, twice as wide as one that throws it aside.
        const float white = std::min(s.jetFoam, 1.0f) * glm::smoothstep(1.0f, 7.0f, way);
        wt.from[count] = glm::vec4(s.position - forward * s.halfLength, forward * (s.speed * dt));
        wt.shape[count] = glm::vec4(s.halfWidth * (1.2f + 1.3f * s.planing), 0.8f * white, 0.0f, 0.0f);
        ++count;
    }
    wt.wake = glm::vec4(m_wakeCentre, m_wakeLive ? 1.0f / kWakeSide : 0.0f, float(count));
    const int write = m_trailIndex ^ 1;
    const gpu::ColorTarget target{.texture = m_trail[write], .load = gpu::LoadOp::DontCare};
    gpu::RenderPass p = commands.beginRenderPass({&target, 1});
    if (!p) return false;
    const gpu::TextureSamplerBinding sources[] = {
        {m_trail[m_trailIndex], m_floorSampler},
        {m_wakeLive ? gpu::TextureRef(m_wake[m_wakeIndex]) : gpu::TextureRef(m_trail[m_trailIndex]), m_floorSampler}};
    p.bindPipeline(m_trailPipeline);
    p.bindSamplers(kFragment, 0, sources);
    p.pushUniforms(kFragment, 1, wt);
    p.draw(3);
    p.end();
    m_trailIndex = write;
    m_trailSide = kTrailSide;
    m_trailHistory = true;
    return true;
}

bool WaterRenderer::simulateWakes(gpu::CommandBuffer& commands, const WakeFrame& frame,
                                  std::span<const WakeStamp> stamps, const gpu::Sampler& pointClamp,
                                  RenderStats& stats) {
    if (!m_wakePipeline || m_wakeFailed) return false;
    const auto n = std::uint32_t(detailOf(frame.quality).wake);
    const float texel = kWakeSide / float(n);
    const glm::vec2 eye(frame.camera.x, frame.camera.z);
    glm::vec2 wanted = eye + frame.ahead * (kWakeAhead * kWakeSide);
    // Keep a lone planing hull and its trailing fan in the map through camera orbits and fly-ins.
    // In traffic the camera still decides which wakes share the map.
    const auto active = [](const WakeStamp& s) {
        return std::abs(s.speed) >= kWakeRest || s.propellers.thrust.x > 0.0f || s.propellers.thrust.y > 0.0f;
    };
    const WakeStamp* moving = nullptr;
    const WakeStamp* followed = nullptr;
    for (const WakeStamp& s : stamps) {
        if (!active(s)) continue;
        if (moving) {
            moving = nullptr;
            break;
        }
        moving = &s;
    }
    if (moving && moving->planes && glm::length(moving->forward) > 1e-4f) {
        const float follow = glm::smoothstep(1.f, 4.f, moving->speed) *
                             (1.f - glm::smoothstep(200.f, 320.f, glm::distance(eye, moving->position)));
        // As far ahead of it as its track is long: the bow's waves stay clear of the map's fading rim.
        const float astern = glm::clamp(0.5f * kWakeSide - kWakeRim - moving->halfLength - 8.f, 12.f, 32.f);
        wanted = glm::mix(wanted, moving->position - astern * glm::normalize(moving->forward), follow);
        if (follow > 0.5f) followed = moving;
    }
    const glm::vec2 anchor = glm::round(wanted / texel) * texel;
    // The bodies that move through the water inside the map: one at rest leaves the water alone, one outside the
    // map is too far to see its wake.
    shader::WaterWakeUniforms ww{};
    static_assert(kMaxJets == QUENCH_WATER_JETS);
    m_jetCount = 0;
    const float way = m_sheet.w;
    m_sheet = glm::vec4(0.0f);
    float nearest = 60.f; // m: beyond, the froth on the sheet is finer than a pixel
    std::size_t count = 0;
    for (const WakeStamp& s : stamps) {
        if (count == std::size_t(QUENCH_WATER_WAKES)) break;
        const glm::vec2 from = glm::abs(s.position - anchor);
        const float reach = 0.5f * kWakeSide + std::max(s.halfLength, s.halfWidth);
        if (!active(s) || from.x > reach || from.y > reach) continue;
        const float length = glm::length(s.forward);
        ww.chines[count] = glm::vec4(s.chineLoads, s.propellers.radius, s.jetFoam);
        const auto& props = s.propellers;
        const glm::vec2 run = props.direction * std::max(props.run, 0.f);
        ww.outlets[count] = glm::vec4(props.port + run, props.starboard + run);
        if (props.run > 0.f && props.radius > 0.f && s.jetFoam > 0.f) {
            for (int j = 0; j < 2 && m_jetCount < kMaxJets; ++j) {
                if (props.thrust[j] <= 0.f) continue;
                const auto p = j == 0 ? props.port : props.starboard;
                const glm::vec3 hub(p.x, props.rotorY[j], p.y);
                const float fade = 1.f - glm::smoothstep(26.f, 42.f, glm::distance(hub, frame.camera));
                if (fade > 0.f)
                    m_jets[m_jetCount++] = {{hub, props.radius}, {run, props.thrust[j] * s.jetFoam * fade, 0.f}};
            }
        }
        ww.jets[count] = glm::vec4(s.propellers.direction, s.propellers.thrust);
        ww.transoms[count] = glm::vec4(s.transom.edge, std::max(s.transom.halfWidth, texel), s.transom.depth);
        ww.boils[count] = glm::vec4(s.propellers.lift, std::max(s.propellers.foam, 0.0f), s.draft, 0.0f);
        const float depth = s.transom.depth, off = glm::distance(s.transom.edge, eye);
        const float dry = shader::quenchTransomDry(depth, s.speed);
        if (dry > 0.0f && off < nearest && s.transom.halfWidth > 0.0f) {
            nearest = off;
            const float passed = std::clamp(float(frame.time - m_wakeTime), 0.0f, 0.25f);
            m_sheetEdge = glm::vec4(s.transom.edge, s.forward / std::max(length, 1e-4f));
            m_sheet = glm::vec4(1.0f / s.transom.halfWidth, 1.0f / (1.5f * std::sqrt(depth / 4.905f) * s.speed), dry,
                                std::fmod(way + s.speed * passed, 512.0f));
        }
        ww.from[count] = glm::vec4(s.position, length > 1e-4f ? s.forward / length : glm::vec2(0.0f, -1.0f));
        ww.shape[count] = glm::vec4(std::max(s.halfLength, texel), std::max(s.halfWidth, texel),
                                    1.5f * s.draft * (1.0f - dry), s.foam);
        ww.wash[count] = glm::vec4(s.planing, std::min(s.speed * 0.29f, 3.6f) / texel, s.speed, s.bowContact);
        ++count;
    }
    // Blows farther off than the map reaches leave no trace that could be seen from here.
    std::erase_if(m_strikes, [&](const Struck& blow) {
        const glm::vec2 from = glm::abs(blow.position - anchor);
        return std::max(from.x, from.y) > 0.5f * kWakeSide + 2.0f * std::max(blow.halfLength, blow.halfWidth);
    });
    // Nothing in the water and nothing left of the last wakes: no map. What they left on the water stays longer.
    const bool stirred = count > 0 || !m_strikes.empty();
    bool any = stirred;
    for (const WakeStamp& s : stamps) any = any || (active(s) && glm::distance(s.position, eye) < 0.5f * kTrailSide);
    const double since = m_trailHistory ? frame.time - m_trailTime : 0.0;
    if (since < -1e-6 || since > 1.0) m_trailHistory = false;
    m_wakeQuiet = stirred ? 0.0 : m_wakeQuiet + std::max(since, 0.0);
    m_trailQuiet = any ? 0.0 : m_trailQuiet + std::max(since, 0.0);
    if (!stirred && (!m_wakeLive || m_wakeQuiet > kWakeRunsOn)) {
        if (m_wake[0]) releaseWakes();
        if ((!any && !m_trailHistory) || m_trailQuiet > kTrailRunsOn) {
            if (m_trail[0]) releaseTrail();
            return true;
        }
        return stepTrail(commands, frame, stamps, followed);
    }
    if (!m_wake[0] || m_wake[0].desc().width != n) {
        releaseWakes();
        for (int i = 0; i < 2; ++i) {
            Result<gpu::Texture> t =
                m_device->createTexture({.format = kFieldFormat,
                                         .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                         .width = n,
                                         .height = n,
                                         .name = i == 0 ? "render water wake 0" : "render water wake 1"});
            if (!t) {
                log::error("render", "water's wake map ({} x {}): {}; no wakes", n, n, t.error());
                releaseWakes();
                m_wakeFailed = true;
                return false;
            }
            m_wake[i] = std::move(*t);
        }
    }
    // A jump of the clock (a pause, a scenario that sets it) starts the map anew; the time between two frames is
    // simulated in whole steps, what is left over is owed to the next frame.
    const double passed = frame.time - m_wakeTime;
    const bool history = m_wakeHistory && passed >= -1e-6 && passed <= 1.0;
    if (!history) m_wakeOwed = 0.0;
    m_wakeOwed += history ? std::max(passed, 0.0) : kWakeStep;
    int steps = std::min(int(m_wakeOwed / kWakeStep + 1e-6), kWakeMaxSteps);
    m_wakeOwed = std::min(m_wakeOwed - double(steps) * kWakeStep, kWakeStep);
    // Keep the grid attached to the water. Scroll by whole texels only, carrying the fraction
    // in the grid origin. Repeated bilinear resampling would erase narrow foam and short crests.
    if (!history) m_wakeTravel = glm::dvec2(0.0);
    const glm::vec2 flow = frame.current.wakeVelocity();
    const float swirl = std::clamp(frame.current.turbulence, 0.f, 1.f) * glm::length(flow) / texel;
    const bool scrolled = glm::any(glm::greaterThan(glm::abs(anchor - m_wakeCentre), glm::vec2(texel * 0.5f)));
    m_wakeTime = frame.time;

    ww.wave = glm::vec4(9.81f, std::pow(kWakeKept, float(kWakeStep)), std::pow(kWakeFoamKept, float(kWakeStep)),
                        float(count));
    // The share a texel takes from its four neighbours in a step, for a spread in m^2/s.
    const float perStep = 4.0f * float(kWakeStep) / (texel * texel);
    ww.churned = glm::vec4(std::pow(kWakeAirKept, float(kWakeStep)), std::min(kWakeFoamSpread * perStep, 0.8f),
                           std::min(kWakeAirSpread * perStep, 0.8f), 4.0f * kWakeViscosity);
    // The first pass moves the map to its new centre; a frame without a step (the clock stands) only moves it.
    const int passes = std::max(steps, scrolled || !history ? 1 : 0);
    for (int pass = 0; pass < passes; ++pass) {
        const int write = m_wakeIndex ^ 1;
        const gpu::ColorTarget target{.texture = m_wake[write], .load = gpu::LoadOp::DontCare};
        gpu::RenderPass p = commands.beginRenderPass({&target, 1});
        if (!p) return false;
        const bool read = history || pass > 0;
        const double dt = pass < steps ? kWakeStep : 0.0;
        const glm::dvec2 shift = glm::dvec2(flow) * dt;
        m_wakeTravel += shift;
        const glm::dvec2 cells = m_wakeTravel / double(texel);
        const glm::vec2 centre = anchor + glm::vec2(cells - glm::round(cells)) * texel;
        const auto scroll = glm::round((centre - m_wakeCentre - glm::vec2(shift)) / texel);
        ww.step = glm::vec4(read ? scroll / float(n) : glm::vec2(0), float(dt), read ? 1.f : 0.f);
        ww.place = glm::vec4(centre, kWakeSide, 1.0f / float(n));
        ww.flow = glm::vec4(glm::vec2(m_wakeTravel), swirl, 0.f);
        // Backtrack the outlets on multi-step frames. Each step releases a different piece of the trail.
        const double lag = m_wakeOwed + double(steps - pass - 1) * dt;
        if (m_trailHistory) ww.trail = glm::vec4(m_trailCentre, 1.0f / m_trailSide, 0.0f);
        ww.pulse = glm::vec4(float(std::fmod(frame.time - lag, 128.0)), float(lag), 0.f, 0.f);
        // A blow drives the water down in the first step after it and in no other: from there on its waves run by
        // themselves. Its foam comes up over a few steps, or a white patch would appear from one frame to the next.
        if (dt > 0.0 && !m_strikes.empty()) {
            for (std::size_t k = 0; k < m_strikes.size(); ++k) {
                Struck& blow = m_strikes[k];
                const bool first = blow.age == 0.0;
                const auto risen = [&] {
                    if (blow.rise <= 0.0f) return blow.age > 0.0 ? 1.0f : 0.0f;
                    return glm::smoothstep(0.0f, blow.rise, float(blow.age));
                };
                const glm::vec2 half = glm::max(glm::vec2(blow.halfLength, blow.halfWidth), glm::vec2(1.5f * texel));
                ww.strikeAt[k] = glm::vec4(blow.position, blow.along);
                // Struck water swings like a wave as long as the hollow is wide: the speed that takes it `depth` down.
                const float down = first ? blow.depth * std::sqrt(9.81f / std::min(half.x, half.y)) : 0.0f;
                ww.strikeHow[k] = glm::vec4(half, down, blow.foam);
                const float before = risen();
                blow.age += dt;
                ww.strikeWhen[k] = glm::vec4(before, risen(), 0.0f, 0.0f);
                if (first) ++stats.waterStrikes;
            }
            ww.pulse.z = float(m_strikes.size());
            std::erase_if(m_strikes, [](const Struck& blow) { return blow.age >= double(blow.rise); });
        }
        m_wakeCentre = centre;
        p.bindPipeline(m_wakePipeline);
        const gpu::TextureSamplerBinding sources[] = {
            {m_wake[m_wakeIndex], pointClamp},
            m_trailHistory ? gpu::TextureSamplerBinding{m_trail[m_trailIndex], m_floorSampler}
                           : gpu::TextureSamplerBinding{m_wake[m_wakeIndex], pointClamp}};
        p.bindSamplers(kFragment, 0, sources);
        p.pushUniforms(kFragment, 1, ww);
        p.draw(3);
        p.end();
        m_wakeIndex = write;
    }
    m_wakeTexel = texel;
    m_wakeHistory = true;
    m_wakeLive = true;
    stats.waterWakes = std::uint32_t(count);
    stats.waterWakeSteps = std::uint32_t(steps);
    return stepTrail(commands, frame, stamps, followed);
}

bool WaterRenderer::cameraNearSurface(const water::WaterDesc& desc, glm::vec3 camera, float nearPlane) const {
    if (!m_underPipeline || !desc.contains({camera.x, camera.z})) return false;
    // The highest crests stand about a significant height over the level; the lens reaches a little lower than the
    // camera.
    return camera.y - desc.level < m_waves.significantHeight() + 4.0f * nearPlane + 0.3f;
}

WaterRenderer::BedSquare WaterRenderer::bedSquare(int layer, glm::vec3 camera, const water::WaterDesc* water) {
    if (layer == 0 && water && water->bounded()) {
        // The square fades into the next layer over the last sixteenth of its side (waterBedDepth): a margin of a
        // quarter of the water's half side and a metre keeps its ends inside the square's fine part.
        const float side = 2.0f * std::max(water->halfExtent.x, water->halfExtent.y) * 1.25f + 2.0f;
        return {water->centre, std::min(side, kBedSides[0])};
    }
    const float side = kBedSides[layer];
    const float snap = side / 8.0f;
    return {glm::round(glm::vec2(camera.x, camera.z) / snap) * snap, side};
}

std::array<bool, WaterRenderer::kBedLayers> WaterRenderer::prepareBed(const water::WaterDesc& desc, glm::vec3 camera,
                                                                      Water quality, std::uint64_t stamp) {
    std::array<bool, kBedLayers> stale{};
    if (stamp == 0 || !m_bedPipeline) {
        m_bed = {};
        m_bedDepth = {};
        m_bedLayers = {};
        return stale;
    }
    const auto n = std::uint32_t(detailOf(quality).bed);
    const TextureFormat format = m_surfOn && !desc.bounded() ? kShoreFormat : kBedFormat;
    if (!m_bed || m_bed.desc().width != n || m_bed.desc().format != format) {
        m_bedLayers = {};
        m_bed = {};
        Result<gpu::Texture> map = m_device->createTexture({.type = gpu::TextureType::Texture2DArray,
                                                            .format = format,
                                                            .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                                            .width = n,
                                                            .height = n,
                                                            .layers = std::uint32_t(kBedLayers),
                                                            .name = "render water bed"});
        Result<gpu::Texture> depth =
            m_device->createTexture({.format = m_bedDepthFormat,
                                     .usage = TextureUsage::DepthStencilTarget | TextureUsage::Sampled,
                                     .width = n,
                                     .height = n,
                                     .name = "render water bed depth"});
        if (!map || !depth) {
            log::error("render", "water's bed map ({} x {} x {}): {}; the waves do not fade at shores", n, n,
                       kBedLayers, map ? depth.error() : map.error());
            m_bed = {};
            m_bedDepth = {};
            m_bedPipeline = {};
            return stale;
        }
        m_bed = std::move(*map);
        m_bedDepth = std::move(*depth);
    }
    for (int layer = 0; layer < kBedLayers; ++layer) {
        const auto l = std::size_t(layer);
        if (layer >= QUENCH_WATER_BED_SHORES && !desc.look.clears()) {
            m_bedLayers[l] = {};
            continue;
        }
        m_bedWanted[l] = {bedSquare(layer, camera, &desc), desc.level, stamp, true};
        const BedLayer& has = m_bedLayers[l];
        stale[l] = !has.valid || has.square.centre != m_bedWanted[l].square.centre || has.level != desc.level ||
                   has.stamp != stamp;
    }
    return stale;
}

glm::mat4 WaterRenderer::bedViewProj(int layer) const {
    // From straight above: the square onto the target (u along x, v along z), depth 0 at QUENCH_WATER_BED_ABOVE m
    // over the water's level and 1 QUENCH_WATER_BED_RANGE m below that.
    const BedLayer& wanted = m_bedWanted[std::size_t(layer)];
    const float scale = 2.0f / wanted.square.side;
    const float top = wanted.level + QUENCH_WATER_BED_ABOVE;
    glm::mat4 m(0.0f);
    m[0][0] = scale;
    m[2][1] = -scale;
    m[1][2] = -1.0f / QUENCH_WATER_BED_RANGE;
    m[3] =
        glm::vec4(-scale * wanted.square.centre.x, scale * wanted.square.centre.y, top / QUENCH_WATER_BED_RANGE, 1.0f);
    return m;
}

bool WaterRenderer::resolveBed(gpu::CommandBuffer& commands, int layer, const gpu::Sampler& pointClamp) {
    if (!m_bed || !m_bedDepth) return false;
    const gpu::ColorTarget target{.texture = m_bed, .layer = std::uint32_t(layer), .load = gpu::LoadOp::DontCare};
    if (m_bed.desc().format == kShoreFormat) {
        // With surf the layer also knows its shores. They are measured on half the texels of a fine map.
        const std::uint32_t n = std::min(m_bed.desc().width, 512u);
        if (!m_shoreRows || m_shoreRows.desc().width != n) {
            Result<gpu::Texture> rows =
                m_device->createTexture({.format = kShoreFormat,
                                         .usage = TextureUsage::ColorTarget | TextureUsage::Sampled,
                                         .width = n,
                                         .height = n,
                                         .name = "render water shore rows"});
            if (!rows) {
                log::error("render", "water's shores ({} x {}): {}; no surf", n, n, rows.error());
                m_surfPipeline = {};
                return false;
            }
            m_shoreRows = std::move(*rows);
        }
        shader::WaterShoreUniforms shore{};
        const float texel = m_bedWanted[std::size_t(layer)].square.side / float(n);
        shore.step = glm::vec4(1.0f / float(n), 0.0f, texel, 0.0f);
        const gpu::ColorTarget rowsTarget{.texture = m_shoreRows, .load = gpu::LoadOp::DontCare, .cycle = true};
        gpu::RenderPass rows = commands.beginRenderPass({&rowsTarget, 1});
        if (!rows) return false;
        rows.bindPipeline(m_shoreRowsPipeline);
        rows.bindSampler(kFragment, 0, {m_bedDepth, pointClamp});
        rows.pushUniforms(kFragment, 1, shore);
        rows.draw(3);
        rows.end();
        gpu::RenderPass pass = commands.beginRenderPass({&target, 1});
        if (!pass) return false;
        shore.step = glm::vec4(0.0f, 1.0f / float(n), texel, 0.0f);
        const gpu::TextureSamplerBinding sources[] = {{m_shoreRows, pointClamp}, {m_bedDepth, pointClamp}};
        pass.bindPipeline(m_shorePipeline);
        pass.bindSamplers(kFragment, 0, sources);
        pass.pushUniforms(kFragment, 1, shore);
        pass.draw(3);
        pass.end();
        m_bedLayers[std::size_t(layer)] = m_bedWanted[std::size_t(layer)];
        return true;
    }
    gpu::RenderPass pass = commands.beginRenderPass({&target, 1});
    if (!pass) return false;
    pass.bindPipeline(m_bedPipeline);
    pass.bindSampler(kFragment, 0, {m_bedDepth, pointClamp});
    pass.draw(3);
    pass.end();
    m_bedLayers[std::size_t(layer)] = m_bedWanted[std::size_t(layer)];
    return true;
}

float WaterRenderer::washReach() const {
    if (m_waves.basin().active) return 0.0f;
    return bedLayers() > 0 ? std::clamp(0.3f * m_waves.spectrumHeight() + 0.06f, 0.06f, 0.45f) : 0.0f;
}

int WaterRenderer::bedLayers() const {
    int count = 0;
    if (m_bed)
        for (const BedLayer& layer : m_bedLayers) count += layer.valid ? 1 : 0;
    return count;
}

glm::vec4 WaterRenderer::fromAfar(const water::WaterDesc& desc) const {
    if (desc.bounded()) return glm::vec4(0.0f);
    float slopes = m_waves.subgridSlopes();
    for (int c = 0; c < m_waves.drawnCascades(); ++c)
        slopes += m_waves.unresolvedSlopes(c, QUENCH_WATER_SLOPE_LEVELS - 1);
    return glm::vec4(deepReflectance(desc.look), std::max(slopes, 0.001f));
}

WaterRenderer::RayView WaterRenderer::describeToRays(const water::WaterDesc& desc,
                                                     shader::RayHitUniforms& uniforms) const {
    RayView view;
    if (!ready()) return view;
    const bool waves = m_wavesMade && m_derivatives && m_modes > 0;
    uniforms.sea = glm::vec4(desc.level, waves ? float(m_waves.drawnCascades()) : 0.0f,
                             waves ? m_waves.subgridSlopes() : 0.002f, 1.0f);
    uniforms.seaOptics = desc.look.opticalMap();
    const bool bed = bedLayers() > 0;
    uniforms.seaGrid = glm::vec4(float(m_modes), bed ? 1.0f : 0.0f, 0.0f, 0.0f);
    if (desc.bounded()) uniforms.seaBounds = glm::vec4(desc.centre, desc.halfExtent);
    if (waves) {
        for (int c = 0; c < kCascades; ++c) {
            uniforms.seaPatches[c] = 1.0f / m_waves.patchLength(c);
            uniforms.seaSlopes[c] = m_waves.unresolvedSlopes(c, QUENCH_WATER_SLOPE_LEVELS - 1);
            uniforms.seaShoal[c] = 1.0f / m_waves.wholeDepth(c);
        }
        view.waves = {m_derivatives, m_wavesSampler};
        if (!desc.bounded() && m_displacement) {
            view.displacement = {m_displacement, m_vertexSampler};
            uniforms.seaGrid.z = m_waves.significantHeight();
        }
    }
    if (bed) {
        for (int layer = 0; layer < kBedLayers; ++layer) {
            const BedLayer& has = m_bedLayers[std::size_t(layer)];
            if (has.valid) uniforms.seaBed[layer] = glm::vec4(has.square.centre, 1.0f / has.square.side, 0.0f);
        }
        view.bed = {m_bed, m_bedSampler};
    }
    if (waves && !desc.bounded() && m_shelterField.state.x > 0.0f) {
        uniforms.seaShelter = m_shelterField;
        view.shelter = {m_shelter, m_floorSampler};
    }
    uniforms.seaNear = waves ? m_near : glm::vec4(0.0f);
    uniforms.seaFoam = glm::vec4(desc.look.foamColor, 0.0f);
    return view;
}

shader::PathWaterUniforms WaterRenderer::describeToPaths(const water::WaterDesc& desc, float pixelAngle,
                                                         float caustics) {
    shader::PathWaterUniforms uniforms{};
    placeHull(uniforms, desc.dryHull);
    const float wind = glm::length(desc.sea.windDirection);
    uniforms.view =
        glm::vec4(pixelAngle, caustics, wind > 1e-4f ? desc.sea.windDirection / wind : glm::vec2(1.0f, 0.0f));
    uniforms.windPatch = glm::vec4(windPatch(desc), 0.0f, 0.0f);
    return uniforms;
}

bool WaterRenderer::draw(gpu::CommandBuffer& commands, const gpu::Texture& hdr, const gpu::Texture& depth,
                         bool storeDepth, const water::WaterDesc& desc, const Draw& draw, RenderStats& stats) {
    if (!ready() || !m_displacement || !m_behind || !m_fullIndices || !draw.linearClamp || !draw.pointClamp ||
        !draw.lights)
        return false;
    // The detail the mesh was made for (simulate, this frame).
    const int cells = m_cells;

    shader::WaterDrawUniforms wd{};
    placeSurface(wd, desc);
    wd.lens = glm::vec4(0.5f * draw.proj[0][0], 0.5f * draw.proj[1][1], draw.nearPlane, 0.0f);
    wd.optics = desc.look.opticalMap();
    const float anisotropy = std::clamp(draw.anisotropy, 8.0f, 16.0f);
    if (anisotropy != m_wavesAnisotropy) {
        m_wavesAnisotropy = anisotropy; // also when it fails: logged once
        if (Result<gpu::Sampler> made =
                m_device->createSampler({.maxAnisotropy = anisotropy, .name = "render water waves"}))
            m_wavesSampler = std::move(*made);
        else
            log::error("render", "the waves' filter: {}; the last one stays", made.error());
    }
    wd.surface = glm::vec4(anisotropy, draw.footprint, windPatch(desc));
    // The share of the sea that breaking waves whiten for a wind (Monahan and O'Muircheartaigh 1980).
    const float whitecaps =
        std::min(3.84e-6f * std::pow(std::max(desc.sea.windSpeed, 0.0f), 3.41f), 0.3f) * desc.sea.choppiness;
    wd.waves = glm::vec4(m_waves.subgridSlopes(), m_waves.significantHeight(), whitecaps, 0.0f);
    for (int level = 0; level < QUENCH_WATER_SLOPE_LEVELS; ++level)
        for (int c = 0; c < kCascades; ++c) wd.slopes[level][c] = m_waves.unresolvedSlopes(c, level);
    // The shore: waves are no higher than about 0.8 of the water's depth (they break), the long ones first, so each
    // cascade's are whole from about 1.25 of the height of the sea from that cascade on and fade from there to the
    // waterline; the surf's foam washes over the shallower part of the sea's own depth, a wash every peak period
    // (within what looks like a wash).
    const bool bed = wd.shore.w > 0.0f;
    // The spectrum's heights, not the sampled modes': the same at every quality level, and what water::Waves::shoals
    // gives a game for the things it floats.
    const float height = m_waves.spectrumHeight();
    const bool tracedFloor = draw.refractToFloor && desc.bounded() && draw.tracedFloor;
    wd.shore = glm::vec4(tracedFloor           ? 2.0f
                         : draw.refractToFloor ? 1.0f
                                               : 0.0f,
                         1.0f * height + 0.25f, std::clamp(m_waves.peakPeriod(), 3.0f, 9.0f), bed ? 1.0f : 0.0f);
    // The wash up a shore: how high over the level the water runs up it (a calm sea laps a few centimetres; the
    // height is bounded so that the lifted mesh stays near the level).
    wd.waves.w = washReach();
    wd.under.w = desc.bounded() ? 0.f : draw.reflectionHeight;
    wd.mirror.x = draw.behindNear ? 1.f : 0.f;
    wd.effects = glm::vec4(float(std::max(draw.reflectionSteps, 0)), std::max(draw.caustics, 0.0f),
                           draw.rain ? 1.0f : 0.0f, draw.gusts ? 1.0f : 0.0f);
    const bool wakes = wd.wake.z > 0.0f;
    if (wakes) {
        wd.wakeTravel = glm::vec4(glm::vec2(m_wakeTravel), float(m_jetCount), 0.f);
        for (int i = 0; i < m_jetCount; ++i) {
            wd.jetStart[i] = m_jets[i].start;
            wd.jetFlow[i] = m_jets[i].flow;
            const float reach = glm::distance(draw.camera, glm::vec3(m_jets[i].start)) +
                                glm::length(glm::vec2(m_jets[i].flow)) + 2.f * m_jets[i].start.w;
            wd.wakeTravel.w = std::max(wd.wakeTravel.w, reach);
        }
    }
    if (wakes) {
        wd.sheetEdge = m_sheetEdge;
        wd.sheet = m_sheet;
    }
    if (desc.bounded()) wd.bounds = glm::vec4(desc.centre, desc.halfExtent);
    if (desc.bounded() || m_hullPipeline) placeHull(wd, desc.dryHull);
    // On the open sea only the way the wind blows, for the ripples.
    const float windLength = glm::length(desc.sea.windDirection);
    wd.basin = glm::vec4(-1.0f, windLength > 1e-4f ? desc.sea.windDirection / windLength : glm::vec2(1.0f, 0.0f), 0.0f);
    // A basin: what the wind's run over it leaves of each cascade, what its walls send back (water::Basin, which the
    // CPU's queries read too).
    const water::Basin& basin = m_waves.basin();
    if (basin.active) {
        static_assert(water::kFetchSteps == QUENCH_WATER_FETCH_STEPS, "one fetch table for the CPU and the shaders");
        wd.basin = glm::vec4(basin.lee, basin.wind, basin.longestFetch > 0.0f ? 1.0f / basin.longestFetch : 0.0f);
        for (int step = 0; step < water::kFetchSteps; ++step) {
            const water::BandShares& s = basin.fetchShares[std::size_t(step)];
            wd.fetchShares[step] = glm::vec4(s[0], s[1], s[2], s[3]);
        }
        for (int wall = 0; wall < 4; ++wall) {
            const water::BandShares& s = basin.walls[std::size_t(wall)];
            wd.walls[wall] = glm::vec4(s[0], s[1], s[2], s[3]);
        }
        wd.echo = glm::vec4(basin.echo[0], basin.echo[1], basin.echo[2], basin.echo[3]);
        wd.gusts = glm::vec4(basin.gusts[0], basin.gusts[1], basin.gusts[2], basin.gusts[3]);
        if (draw.gusts && basin.pawSize > 0.0f) {
            wd.paws = glm::vec4(1.0f / basin.pawSize, basin.pawStrength, 0.6f, basin.pawTravel);
            wd.pawShares = glm::vec4(basin.paws[0], basin.paws[1], basin.paws[2], basin.paws[3]);
        }
    }

    // Without a bed map its samplers read a texture of the right kind that the shader never looks at.
    const gpu::TextureSamplerBinding bedBinding =
        bed ? gpu::TextureSamplerBinding{m_bed, m_bedSampler} : gpu::TextureSamplerBinding{m_extra[0], m_vertexSampler};
    const gpu::TextureSamplerBinding wakeBinding =
        wakes ? gpu::TextureSamplerBinding{m_wake[m_wakeIndex], *draw.linearClamp}
              : gpu::TextureSamplerBinding{m_behind, *draw.linearClamp};
    const gpu::TextureSamplerBinding vertexTextures[] = {
        {m_displacement, m_vertexSampler}, bedBinding, wakeBinding, shelterBinding()};
    const auto drawGrid = [&](gpu::RenderPass& pass, bool shadow, bool measure = true) {
        pass.bindSamplers(kVertex, 0, vertexTextures);
        // The rings from the first whose vertices are not all on the next one's grid already (the camera's height).
        const float above = kHeightTerm * std::abs(draw.camera.y - desc.level);
        const auto endOf = [&](float cell) { return (0.5f * float(cells) - kMorphMargin) * cell; };
        float cell = m_firstCell;
        while (endOf(cell) <= above && cell < 4096.0f) cell *= 2.0f;
        const glm::vec2 camera(draw.camera.x, draw.camera.z);
        glm::vec2 centre{0.0f};
        for (int ring = 0; ring < kRings; ++ring, cell *= 2.0f) {
            const float snap = 2.0f * cell;
            centre = glm::round(camera / snap) * snap;
            const float end = endOf(cell), start = kMorphStart * end;
            const bool last = ring == kRings - 1;
            wd.ring = glm::vec4(centre, cell, float(cells));
            wd.morph = glm::vec4(start, 1.0f / (end - start), above, last ? 1.0f : 0.0f);
            pass.pushUniforms(kVertex, 1, wd);
            if (!shadow) pass.pushUniforms(kFragment, 1, wd);
            const std::uint32_t count = ring == 0 ? m_fullCount : m_ringCount;
            pass.bindIndexBuffer({ring == 0 ? gpu::BufferRef(m_fullIndices) : gpu::BufferRef(m_ringIndices), 0},
                                 gpu::IndexFormat::Uint32);
            pass.drawIndexed(count);
            if (!shadow && measure) {
                stats.waterTriangles += count / 3;
                ++stats.waterRings;
            }
        }
        // The skirt: from just inside the last ring's rim, where its waves have faded out, to far beyond the horizon.
        const float rim = 0.5f * float(cells) * (cell * 0.5f);
        wd.ring = glm::vec4(centre, rim * 0.96f, 3.0f);
        wd.morph = glm::vec4(rim * 512.0f, 0.0f, 0.0f, 2.0f);
        pass.pushUniforms(kVertex, 1, wd);
        if (!shadow) pass.pushUniforms(kFragment, 1, wd);
        pass.bindIndexBuffer({m_skirtIndices, 0}, gpu::IndexFormat::Uint32);
        pass.drawIndexed(48);
        if (!shadow && measure) stats.waterTriangles += 16;
    };
    gpu::TextureRef visibility = m_behind;
    if (draw.sunRays) {
        commands.beginTiming("water_sun_rays");
        if (auto mask = draw.sunRays->beginWaterShadows(commands, depth, m_behindDepth, draw.shadow)) {
            mask.pushUniforms(kFragment, 2, wd);
            drawGrid(mask, true);
            mask.end();
            visibility = draw.sunRays->waterSunMask();
            stats.waterSunTraced = draw.shadow.x > 0.0f;
            wd.lens.w = stats.waterSunTraced ? (draw.shadow.y > 0.0f ? 2.0f : 1.0f) : -1.0f;
        }
        commands.endTiming();
    }
    gpu::TextureSamplerBinding textures[] = {{m_derivatives, m_wavesSampler},
                                             {m_extra[m_extraIndex], m_wavesSampler},
                                             {m_behind, *draw.linearClamp},
                                             {m_behindDepth, *draw.pointClamp},
                                             draw.shadowMap,
                                             draw.weatherMaps,
                                             draw.skyCube,
                                             bedBinding,
                                             wakeBinding,
                                             {visibility, *draw.pointClamp},
                                             {m_behind, *draw.pointClamp}, // reflection placeholder
                                             // A sea's images without what is near the camera.
                                             {draw.behindNear ? m_far : m_behind, *draw.linearClamp},
                                             {draw.behindNear ? m_farDepth : m_behindDepth, *draw.pointClamp},
                                             {m_trailHistory ? m_trail[m_trailIndex] : m_behind, *draw.linearClamp},
                                             shelterBinding(),
                                             {m_surfHistory ? m_surf[m_surfIndex] : m_behind, *draw.linearClamp}};
    if (desc.bounded()) textures[11] = {tracedFloor ? draw.tracedFloor : gpu::TextureRef(m_behind), m_floorSampler};
    const auto bindSurface = [&](gpu::RenderPass& surface) {
        surface.bindPipeline(desc.bounded()        ? m_boundedPipeline
                             : wd.hullCentre.w > 0 ? m_hullPipeline
                                                   : m_drawPipeline);
        surface.bindSamplers(kFragment, 0, std::span(textures).first(desc.bounded() ? 12 : 16));
        surface.pushUniforms(kFragment, 2, *draw.lights);
    };
    // Use the surface shader itself so the rays see the same FFT, rain and wake slopes as the colour pass.
    // The depth copy for refraction already exists. Equal depth passes again in the final draw.
    if (draw.mirrorRays) {
        commands.beginTiming("water_reflections");
        const gpu::ColorTarget directions{
            .texture = draw.mirrorRays->waterDirections(), .clear = {0, 0, 0, 0}, .cycle = true};
        const gpu::DepthTarget z{.texture = depth, .load = gpu::LoadOp::Load, .store = gpu::StoreOp::Store};
        if (auto rays = commands.beginRenderPass(directions, &z)) {
            wd.under.z = -1.f;
            bindSurface(rays);
            drawGrid(rays, false, false);
            rays.end();
            wd.under.z = 0.f;
            if (auto image = draw.mirrorRays->traceWaterMirror(commands, *draw.hit, *draw.lights)) {
                textures[10] = {image, *draw.pointClamp};
                stats.waterReflectionsTraced = true;
            }
        }
        commands.endTiming();
    }
    const gpu::ColorTarget color{.texture = hdr, .load = gpu::LoadOp::Load};
    const gpu::DepthTarget dt{.texture = depth,
                              .load = gpu::LoadOp::Load,
                              .store = storeDepth ? gpu::StoreOp::Store : gpu::StoreOp::DontCare};
    auto pass = commands.beginRenderPass(color, &dt);
    if (!pass) return false;
    // A camera in the water: the water between the lens and what the image shows, over the image as it is, before
    // the surface (which is then shaded from below as well). Which of a triangle's faces is the surface's underside
    // follows from the grid's winding (wd.under.y: 1 when the underside is the front face).
    const bool under = draw.under && m_underPipeline;
    if (under) {
        wd.under.x = 1.f;
        wd.under.y = kUndersideIsFront ? 1.f : 0.f;
        wd.ring = glm::vec4(0.0f, 0.0f, m_firstCell, float(cells));
        const gpu::TextureSamplerBinding sources[] = {{m_behind, *draw.pointClamp},
                                                      {m_behindDepth, *draw.pointClamp},
                                                      {m_displacement, m_vertexSampler},
                                                      {m_derivatives, m_wavesSampler},
                                                      bedBinding,
                                                      draw.weatherMaps,
                                                      shelterBinding()};
        pass.bindPipeline(m_underPipeline);
        pass.bindSamplers(kFragment, 0, sources);
        pass.pushUniforms(kFragment, 1, wd);
        pass.draw(3);
        stats.waterUnder = true;
    }
    wd.under.z = stats.waterReflectionsTraced ? 1.f : 0.f;
    bindSurface(pass);
    const int lights = int(draw.lights->count.x);
    for (int k = 0; k < lights; ++k) {
        const int type = int(draw.lights->lights[k].color.w);
        if (type == 1 || type == 2) ++stats.waterLights;
    }

    drawGrid(pass, false);
    return true;
}

} // namespace quench::render::detail
