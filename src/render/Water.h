#pragma once

// The scene's water (Scene::setWater, RenderSettings::water, docs/water.md): the waves of its sea evaluated every
// frame into the cascades' textures (compute passes where the device has them: the spectrum at the frame's time and
// an inverse FFT between two buffers; else water::Surface on the CPU, uploaded), and the surface drawn from them
// in the HDR pass after the opaque surfaces and the sky: rings of a grid around the camera that take their place
// and their light from those textures, over copies of the image and the depth made just before.
//
// The bed map (docs/water.md, "Shores"): the water's depth over the instances a game marks as its bed
// (InstanceDesc::waterBed), in two squares around the camera, drawn from straight above only when a square moves
// or the bed changes. The waves fade over its shallows and the surf's foam lies along its waterline.

#include "shaders/RayTracingUniforms.h"
#include "shaders/WaterUniforms.h"

#include <quench/SceneUniforms.h>
#include <quench/gpu/CommandBuffer.h>
#include <quench/gpu/Device.h>
#include <quench/render/Renderer.h>
#include <quench/render/Scene.h>
#include <quench/water/Water.h>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace quench::render::detail {

class RayTracing;

class WaterRenderer {
public:
    // The cascades' textures and the copies can be rendered to and sampled.
    static bool supported(const gpu::Device& device);
    // The pipelines (false when one of the draws' fails, logged: no water); computes() is false when the waves'
    // compute pipelines fail or the device has no compute shaders (the waves on the CPU). `pipelines` counts the
    // ones made.
    // `bedDepthFormat`: the depth format the shadow casters' pipelines draw into (the bed is drawn with them);
    // Invalid: no bed map. `motionFormat`: of the motion vectors' texture (drawMotion).
    bool init(gpu::Device& device, gpu::TextureFormat hdrFormat, gpu::TextureFormat depthFormat,
              gpu::TextureFormat bedDepthFormat, gpu::TextureFormat motionFormat, std::uint32_t& pipelines);
    bool ready() const { return static_cast<bool>(m_drawPipeline); }
    bool computes() const { return static_cast<bool>(m_fftPipeline); }

    struct Frame {
        Water quality = Water::Medium;
        bool compute = true; // the waves on the GPU (where computes())
        double time = 0.0;   // View::time
        glm::vec3 camera{0.0f};
        // The next frame's rays may meet this water: also the map of the water close to the camera. `blank` (any 2D
        // texture) is bound there while no wake is on the water.
        bool rays = false;
        gpu::TextureRef blank{};
        const water::ShelterField* shelter = nullptr; // Scene::setWaterShelter (null: none; a basin has its own)
        bool motion = false; // drawMotion() will be asked for: the waves of the frame before are kept
    };
    // Outside passes: the waves at the frame's time into the cascades' textures. False when something could not be
    // made (logged): no water this frame.
    bool simulate(gpu::CommandBuffer& commands, const water::WaterDesc& desc, const Frame& frame,
                  const gpu::Sampler& pointClamp, RenderStats& stats);
    struct SlopeMap {
        gpu::TextureSamplerBinding binding{};
        glm::vec4 mapping{0.f};
    };
    // After simulate succeeds: the light its waves throw back (quench/WaterLight.hlsli) for materials that ask for it.
    // `mapping`: xy: 1 / the sides of the two tiles' patches, z: 1, w: the level; all 0 when it could not be made.
    SlopeMap castLight(gpu::CommandBuffer& commands, float level, glm::vec3 towardSun);
    // After simulate succeeds. Make a 2D view of one band for material samplers.
    SlopeMap copySlopes(gpu::CommandBuffer& commands, float level);
    // Outside passes, after the opaque surfaces and the sky: the copies of the image and the depth the surface shows
    // behind it. False when they could not be made (logged).
    // withoutNear: the second pair, taken before what is near the camera is drawn (Draw::behindNear).
    bool copyBehind(gpu::CommandBuffer& commands, const gpu::Texture& hdr, const gpu::Texture& depth,
                    const gpu::Sampler& pointClamp, bool withoutNear = false);

    struct Draw {
        glm::vec3 camera{0.0f};
        glm::mat4 proj{1.0f}; // without the jitter
        float nearPlane = 0.1f;
        gpu::TextureSamplerBinding shadowMap;   // the sun's cascades (or the renderer's dummy)
        gpu::TextureSamplerBinding weatherMaps; // the clouds' shadow
        gpu::TextureSamplerBinding skyCube;
        const gpu::Texture* normals =
            nullptr; // of the surfaces in the depth (the prepass's G-buffer), where it has them
        // The frame's local lights and their tiles: the point and spot lights among them light the water.
        const shader::LightUniforms* lights = nullptr;
        const gpu::Sampler* linearClamp = nullptr;
        const gpu::Sampler* pointClamp = nullptr;
        float anisotropy = 8.0f;      // of the waves' sampler (at least 8)
        float footprint = 1.0f;       // times the pixel's size on the water where the waves' mips are picked
        int reflectionSteps = 0;      // of the scene's reflection (0: the sky's only)
        float reflectionHeight = 0.f; // top of the reflected scene above sea level (m), 0 without filtering
        bool behindNear = false;      // this frame has copies without what is near the camera
        bool refractToFloor = false;  // a water with an end: the bent line of sight followed to its floor
        // RayTracing::waterFloor() of this frame, for a water with an end (null: the frame's image only).
        gpu::TextureRef tracedFloor;
        float caustics = 0.0f; // 0: none
        bool rain = false;     // the rain's rings (the frame has the rain's maps)
        bool gusts = false;    // the wind's gusts (the frame has a weather's wind)
        // The camera is in the water or within a wave's reach over it: the surface is shaded from below too, and
        // the pixels whose place on the lens is under it take the water between (the frame has depth to copy).
        bool under = false;
        RayTracing* sunRays = nullptr; // valid TLAS and sun shadow rays for this frame
        glm::vec4 shadow{};            // RayTracingUniforms::shadow
        RayTracing* mirrorRays = nullptr;
        const shader::RayHitUniforms* hit = nullptr;
    };
    // After simulate and copyBehind, with the frame uniforms in slot 0 of both stages.
    // The optional sun visibility pass and the HDR pass draw the same displaced mesh.
    bool draw(gpu::CommandBuffer& commands, const gpu::Texture& hdr, const gpu::Texture& depth, bool storeDepth,
              const water::WaterDesc& desc, const Draw& draw, RenderStats& stats);
    // Outside passes, after draw, with the frame uniforms in slot 0: the motion of the open sea's surface since the frame
    // before into `velocity`, which holds the camera's, where `depth` has the water in front. False when nothing is known
    // of the frame before.
    bool drawMotion(gpu::CommandBuffer& commands, const gpu::Texture& velocity, const gpu::Texture& depth,
                    const water::WaterDesc& desc, const glm::mat4& proj, const gpu::Sampler& pointClamp);
    // The water as the rays meet it (RaySea.hlsli): the waves of the last simulate() and the bed map as it stands,
    // their numbers in `uniforms` (sea*). Before the first simulate() a flat water.
    struct RayView {
        gpu::TextureSamplerBinding waves, bed, displacement, shelter;
    };
    RayView describeToRays(const water::WaterDesc& desc, shader::RayHitUniforms& uniforms) const;
    // What the path tracer needs besides that: the dry inside of a hull, the angle of a pixel (radians), the caustics.
    static shader::PathWaterUniforms describeToPaths(const water::WaterDesc& desc, float pixelAngle, float caustics);
    // The open sea as it is seen from afar (CloudUniforms::sea): rgb: the share of the light that comes back from its
    // depth, w: the mean square slope of all its waves. 0 for a water with an end.
    glm::vec4 fromAfar(const water::WaterDesc& desc) const;
    // Whether a camera at that height may have water on its lens: under the level, or within the reach of the
    // highest waves over it (after simulate of this frame).
    bool cameraNearSurface(const water::WaterDesc& desc, glm::vec3 camera, float nearPlane) const;

    // ---- the bed map
    static constexpr int kBedLayers = 3;
    static constexpr int kMaxWakes = 16; // the bodies that write into the wake map in a frame
    struct BedSquare {
        glm::vec2 centre{0.0f}; // world xz
        float side = 0.0f;      // m
    };
    // Where a layer's square is for a camera (the finest first): around it, moved in steps of an eighth of its side.
    // A water with an end (`water`, when it is bounded) has its finest square over itself and a little around it, so
    // that its texels are a few centimetres: a pool's steps and walls are much smaller than a sea's shore.
    static BedSquare bedSquare(int layer, glm::vec3 camera, const water::WaterDesc* water = nullptr);
    // The frame's bed, before its passes. `stamp` says which instances are the bed and where they are (0: none; the
    // map is dropped and the waves reach every shore whole). Returns the layers that have to be drawn again: for
    // each, the bed's depth into bedDepth() by bedViewProj(layer), then resolveBed(layer).
    std::array<bool, kBedLayers> prepareBed(const water::WaterDesc& desc, glm::vec3 camera, Water quality,
                                            std::uint64_t stamp);
    glm::mat4 bedViewProj(int layer) const;
    const gpu::Texture& bedDepth() const { return m_bedDepth; }
    // Outside passes: the layer from bedDepth(). False when the pass could not start (the layer stays out of date).
    bool resolveBed(gpu::CommandBuffer& commands, int layer, const gpu::Sampler& pointClamp);
    int bedLayers() const; // the layers the surface reads this frame
    // How high over its level the water runs up a shore (m): the reach of the washes; 0 without a bed map.
    // How high a wash runs up a shore over the level (m): 0 without a bed map, and in a basin, whose walls and steps
    // stand in the water (no beach for a wash to run up; its own waves rise and fall at the walls).
    float washReach() const;

    // ---- the wake map, and the trail map around it
    struct WakeStamp {
        glm::vec2 position{0.0f}; // world xz
        glm::vec2 forward{1.0f, 0.0f};
        float speed = 0.0f; // m/s through the water, along forward
        float halfLength = 1.0f, halfWidth = 0.5f;
        float draft = 0.0f;   // m
        float foam = 0.0f;    // cover per second
        float planing = 0.0f; // how far it is up on top of the water (0..1)
        bool planes = false;  // a hull that can
        float bowContact = 1.0f;
        glm::vec2 chineLoads{1.0f};
        WakePropellers propellers{};
        float jetFoam = 0.0f; // independent of hull speed
        WakeTransom transom{};
    };
    struct WakeFrame {
        Water quality = Water::Medium;
        glm::vec3 camera{0.0f};
        glm::vec2 ahead{0.0f}; // the way the camera looks (world xz, unit or zero)
        double time = 0.0;     // View::time
        water::WaterCurrent current{};
    };
    // Outside passes: the wake map repositioned and stepped to the frame's time with the frame's bodies (at
    // most QUENCH_WATER_WAKES). Without bodies the map runs on until its waves have died down, then the surface
    // leaves it out, and later the trail map with the foam and the pale water of the tracks. False when its textures
    // could not be made (logged once): no wakes.
    bool simulateWakes(gpu::CommandBuffer& commands, const WakeFrame& frame, std::span<const WakeStamp> stamps,
                       const gpu::Sampler& pointClamp, RenderStats& stats);
    // A blow for the next step of the wake map. Its foam comes up over the steps of its `rise`.
    void strike(const WaterStrike& strike) {
        if (m_strikes.size() >= QUENCH_WATER_STRIKES) m_strikes.erase(m_strikes.begin());
        m_strikes.push_back({strike});
    }
    // Forgets every wake and its track.
    void dropWakes() {
        m_strikes.clear();
        releaseWakes();
        releaseTrail();
        m_wakeQuiet = m_trailQuiet = 0.0;
    }
    bool wakeMap() const { return m_trailHistory; }

    // ---- surf on steep shores (docs/water.md, "Surf on rocks and walls")
    // Before prepareBed: whether the bed map measures the shores (waterShoreAt in the shaders), for the open sea, and
    // how strong the surf is drawn. Off, the bed map, the waves and the water are as without surf, to the bit.
    void setSurf(bool on, float strength);
    // A crest that struck the shore, or a burst that falls back into the water, for the surf map.
    struct Blow {
        glm::vec2 position{0.0f}; // world xz
        glm::vec2 out{1.0f, 0.0f};
        float halfLength = 1.0f, speed = 0.0f, volume = 0.0f; // m, m/s, m^3 per m
        float age = 0.0f;                                     // s
    };
    struct SurfFrame {
        Water quality = Water::Medium;
        glm::vec3 camera{0.0f};
        glm::vec2 ahead{0.0f}; // the way the camera looks (world xz, unit or zero)
        double time = 0.0;     // View::time
        glm::vec2 wind{0.0f};  // m/s
    };
    // Outside passes, after simulate: the surf map over the camera's surroundings, stepped to the frame's time. False
    // without surf or a bed.
    bool stepSurf(gpu::CommandBuffer& commands, const water::WaterDesc& desc, const SurfFrame& frame,
                  std::span<const Blow> blows);
    // Outside passes, with the frame uniforms in slot 0, before copyBehind: the stone that the surf wets, over the
    // image.
    bool wetStone(gpu::CommandBuffer& commands, const gpu::Texture& hdr, const gpu::Texture& depth,
                  const water::WaterDesc& desc, const Draw& draw);

    // Frees the textures and buffers (the scene has no water, or the water is off).
    void release();

private:
    bool ensureWaves(const water::WaterDesc& desc, int modes);
    bool ensureTextures(int modes);
    bool ensureBuffers(int modes, bool compute);
    bool ensureMesh(int cells);
    bool evaluateOnGpu(gpu::CommandBuffer& commands, float turn);
    bool evaluateOnCpu(gpu::CommandBuffer& commands, double time);
    // The shelter's maps into their texture, where they are new, and the numbers of the frame's field.
    void takeShelter(const water::ShelterField* field);
    gpu::TextureSamplerBinding shelterBinding() const;
    // What the shaders need to know to find the surface over a place: the waves, the bed under them and the wakes.
    void placeSurface(shader::WaterDrawUniforms& wd, const water::WaterDesc& desc) const;
    // Outside passes: the trail map moved after the bodies and, every kTrailStep, stepped to the frame's time.
    bool stepTrail(gpu::CommandBuffer& commands, const WakeFrame& frame, std::span<const WakeStamp> stamps,
                   const WakeStamp* followed);
    void releaseWakes();
    void releaseTrail();
    void releaseSurf();
    void mapForRays(gpu::CommandBuffer& commands, const water::WaterDesc& desc, const Frame& frame,
                    const gpu::Sampler& pointClamp);

    gpu::Device* m_device = nullptr;
    gpu::TextureFormat m_hdrFormat = gpu::TextureFormat::Invalid;
    gpu::TextureFormat m_bedDepthFormat = gpu::TextureFormat::Invalid;
    gpu::GraphicsPipeline m_drawPipeline, m_resolvePipeline, m_copyPipeline, m_bedPipeline, m_wakePipeline;
    gpu::GraphicsPipeline m_trailPipeline;
    gpu::GraphicsPipeline m_shoreRowsPipeline, m_shorePipeline, m_surfPipeline; // none: no surf
    gpu::GraphicsPipeline m_stonePipeline;                                      // none: the stone stays dry
    gpu::Texture m_stoneNoise; // what the stone pass draws its foam and its film from
    gpu::Sampler m_stoneNoiseSampler;
    bool m_stoneNoiseFailed = false;
    bool makeStoneNoise(gpu::CommandBuffer& commands);
    gpu::GraphicsPipeline m_motionPipeline; // none: the temporal filter takes the sea for still
    gpu::GraphicsPipeline m_hullPipeline;                                       // open sea with a dry interior
    gpu::GraphicsPipeline m_boundedPipeline; // m_drawPipeline for a water with an end
    gpu::GraphicsPipeline m_lightPipeline;   // none: the waves throw no light back
    gpu::GraphicsPipeline m_underPipeline;   // none: no view from under the water
    gpu::GraphicsPipeline m_nearPipeline;    // none: the rays meet the water at its level
    gpu::Sampler m_bedSampler;               // clamp, bilinear
    gpu::ComputePipeline m_spectrumPipeline, m_fftPipeline;
    float m_wavesAnisotropy = 8.0f;
    gpu::Sampler m_wavesSampler;  // repeat, trilinear, anisotropic: the pixels'
    gpu::Sampler m_vertexSampler; // repeat, trilinear: the vertices'
    gpu::Sampler m_floorSampler;  // clamp, trilinear: the traced floor of a water with an end

    // The sea the textures hold: its waves, and their spectrum on the GPU.
    water::Waves m_waves;
    water::WaterDesc m_basinDesc{}; // the sea state and the basin the waves were made for
    bool m_wavesMade = false;
    bool m_spectrumUploaded = false;
    water::Surface m_surface; // the waves on the CPU (no compute)
    gpu::Buffer m_spectrum;
    gpu::Buffer m_work[2]; // the transform's two buffers; the fields end in the first
    bool m_workComputes = false;
    gpu::TransferBuffer m_transfer;
    std::uint32_t m_transferSize = 0;

    gpu::Texture m_displacement, m_derivatives, m_slopeMap;
    gpu::Texture m_before;    // m_displacement of the frame before (Frame::motion)
    bool m_moves = false;     // m_before is the same sea's a moment ago
    bool m_beforeFailed = false; // no room for it: said once
    bool m_seaMade = false;   // ensureWaves has made another sea since the last frame
    bool m_slopesFailed = false;
    glm::vec4 m_near{0.0f};     // RayHitUniforms::seaNear: the map in the last layer of m_derivatives
    gpu::Texture m_light;       // the light the waves throw back: two tiles side by side
    gpu::Buffer m_lightIndices; // the grid of facets it is made of
    std::uint32_t m_lightCount = 0;
    bool m_lightFailed = false;
    gpu::Texture m_extra[2]; // this frame's and the one before (the folded water's mark is kept)
    int m_extraIndex = 0;
    bool m_history = false;
    double m_lastTime = 0.0;
    int m_modes = 0;

    // The shelter's maps (docs/water.md, "Shelter"): in one half of the layers those that show, in the other those they
    // come from, and what the halves hold.
    gpu::Texture m_shelter;
    std::array<std::shared_ptr<const water::ShelterMaps>, 2> m_shelterMaps{};
    shader::WaterShelterUniforms m_shelterField{}; // the last simulate()'s
    bool m_shelterFailed = false;

    gpu::Texture m_behind, m_behindDepth;
    gpu::Texture m_far, m_farDepth; // without what is near the camera (RenderSettings::waterNearReach)

    // The bed map: the layers the surface reads, the depth target they are drawn through, and what each layer holds.
    struct BedLayer {
        BedSquare square;
        float level = 0.0f;
        std::uint64_t stamp = 0;
        bool valid = false;
    };
    gpu::Texture m_bed, m_bedDepth;
    std::array<BedLayer, kBedLayers> m_bedLayers{};
    std::array<BedLayer, kBedLayers> m_bedWanted{};

    // The wake map: its two textures (the step reads one and writes the other), where it lies and the time it holds.
    gpu::Texture m_wake[2];
    int m_wakeIndex = 0;
    glm::vec2 m_wakeCentre{0.0f};
    // Only the near field needs the submerged segment between rotor and boil.
    static constexpr int kMaxJets = 4;
    struct Jet {
        glm::vec4 start, flow;
    };
    std::array<Jet, kMaxJets> m_jets{};
    int m_jetCount = 0;
    glm::vec4 m_sheetEdge{0.0f}, m_sheet{0.0f}; // of WaterDrawUniforms
    glm::dvec2 m_wakeTravel{0.0};               // integrated flow, independent of camera scrolling
    float m_wakeTexel = 0.25f;
    double m_wakeTime = 0.0;
    double m_wakeOwed = 0.0; // time not simulated yet (less than a step)
    struct Struck : WaterStrike {
        double age = 0.0; // s that the map has been stepped with it
    };
    std::vector<Struck> m_strikes; // whose foam is not all there yet
    double m_wakeQuiet = 0.0;      // time since a body last wrote into it
    bool m_wakeHistory = false;
    bool m_wakeLive = false;
    bool m_wakeFailed = false;

    // The trail map: what the wakes have left on and in the water, without waves.
    gpu::Texture m_trail[2];
    int m_trailIndex = 0;
    glm::vec2 m_trailCentre{0.0f};
    glm::vec2 m_trailAim{0.0f}; // where its centre is going
    float m_trailSide = 0.0f;
    double m_trailTime = 0.0;    // of the last frame
    double m_trailStepped = 0.0; // of its last step
    double m_trailQuiet = 0.0;   // time without a body on it
    bool m_trailHistory = false;

    // Surf: what measures the shores on the way into the bed map, and the surf map (its two textures, where it lies and
    // the time it holds).
    bool m_surfOn = false;
    float m_surfStrength = 1.0f;
    gpu::Texture m_shoreRows;
    gpu::Texture m_surf[2];
    int m_surfIndex = 0;
    glm::vec2 m_surfCentre{0.0f};
    double m_surfTime = 0.0;
    bool m_surfHistory = false;
    bool m_surfFailed = false;

    // The grid of a ring: every cell (the innermost ring), the cells around the hole the finer ring fills, and the
    // skirt's eight cells.
    gpu::Buffer m_fullIndices, m_ringIndices, m_skirtIndices;
    std::uint32_t m_fullCount = 0, m_ringCount = 0;
    int m_cells = 0;
    float m_firstCell = 0.25f; // the innermost ring's cell at the water's level (m)
};

} // namespace quench::render::detail
