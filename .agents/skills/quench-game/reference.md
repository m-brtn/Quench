# Quench game reference

Code for the modules in [SKILL.md](SKILL.md), as a game uses them. Names come from the engine's headers
(`include/quench/`); read them for everything not shown. `my_game` stands for the game's target.

## Contents

- CMake
- A lit scene with the renderer (and own surface shading)
- [Visibility and frame cost](#visibility-and-frame-cost)
- [Offscreen work](#offscreen-work)
- Cooked assets in the scene
- Weather and clouds
- Particles and trails
- Water
- Physics
- Audio
- Input and ImGui
- Animation
- Navigation
- Microphone
- HTTP requests
- Assistant
- Live session
- Jobs
- Heat
- Profiling
- Scenario checks, captures and golden images
- iOS
- Web

## CMake

The template's `CMakeLists.txt` fetches the engine and returns early in `host-tools` (`QUENCH_HEADLESS`). Add the
modules, the cooked assets and the tests after that return:

```cmake
quench_cook_assets(my_game_cooked
    SOURCE_DIR assets_src
    TEXTURES textures/ground.png            # sRGB color
    DATA_TEXTURES textures/ground_normal.png # linear data: normal, metallic-roughness, masks
    MODELS models/crate.gltf                # glTF or GLB; its textures are cooked next to it
    SOUNDS sounds/thud.wav)                 # WAV, FLAC, MP3, Ogg Vorbis: checked and copied

quench_add_game(my_game
    NAME "My Game"
    BUNDLE_ID com.example.my-game
    ICON icon/icon.png
    ASSETS assets                           # copied as they are
    COOKED_ASSETS my_game_cooked            # cooked files win over plain ones of the same name
    DEFERRED_ASSETS music/*.mp3             # web: beside the page in my_game.assets/, fetched while it runs
    MICROPHONE "My Game listens to your spoken commands."  # only a game that records; iOS's prompt shows it
    ORIENTATIONS landscape
    WEB_PAGE web/page.html                  # only for a loading screen of the game's own ("Web")
    SOURCES src/Game.cpp)
target_link_libraries(my_game PRIVATE quench_render quench_physics) # quench_animation for characters
```

`quench_add_game()` defines `QUENCH_GAME_NAME` and `QUENCH_GAME_VERSION` for the sources and copies the assets to
`assets/` next to the executable (into the bundle on iOS). `quench_add_shaders(my_game NAME <set> SOURCE <file>.hlsl
ENTRIES <entry>:vertex <entry>:fragment)` embeds a shader set: `#include <<set>_shaders.h>`, then
`quench::shaders::<set>.find("<entry>")`.

## A lit scene with the renderer

```cpp
#include <quench/app/App.h>
#include <quench/render/Daylight.h>
#include <quench/render/MeshBuilder.h>
#include <quench/render/Renderer.h>

#include <glm/ext/matrix_transform.hpp>

using namespace quench;

class MyGame final : public app::Game {
public:
    Result<void> init(app::App& app) override {
        Result<render::Renderer> renderer = render::Renderer::create(app.device());
        if (!renderer) return Error{renderer.error()};
        m_renderer.emplace(std::move(*renderer));
        m_scene.emplace(app.device());
        render::Scene& scene = *m_scene;

        Result<render::MeshId> ground = scene.addMesh(render::planeMesh(glm::vec2(10.0f), 10.0f).desc("ground"));
        Result<render::MeshId> box = scene.addMesh(render::boxMesh(glm::vec3(0.5f)).desc("box"));
        if (!ground) return Error{ground.error()};
        if (!box) return Error{box.error()};
        const render::MaterialId grey = scene.addMaterial({.baseColor = {0.5f, 0.5f, 0.5f, 1.0f}, .roughness = 0.8f});
        const render::MaterialId red = scene.addMaterial({.baseColor = {0.8f, 0.1f, 0.05f, 1.0f}, .roughness = 0.4f});
        scene.addInstance({.mesh = *ground, .material = grey});
        m_box = scene.addInstance({.mesh = *box, .material = red, .transform = boxTransform(1.0f)});

        const glm::vec3 towardSun = render::skyDirection(35.0f, 140.0f);
        const render::Daylight day = render::daylightFor(towardSun);
        scene.addLight({.type = render::LightType::Directional, .color = day.sunColor, .direction = -towardSun});
        // Optional linear red/blue camera gains relative to green, applied before the SDR or HDR tone curve.
        // day.environment.whiteBalance = {0.97f, 1.02f};
        scene.setEnvironment(day.environment);
        return {};
    }

    void update(app::App& app, double frameDt) override {
        (void)frameDt;
        m_scene->setTransform(m_box, boxTransform(float(m_previousY + (m_y - m_previousY) * app.alpha())));
    }

    void render(app::App& app, app::Frame& frame) override {
        (void)app;
        const render::View view{.view = glm::lookAt(glm::vec3(0.0f, 3.0f, 7.0f), glm::vec3(0.0f, 0.5f, 0.0f),
                                                    glm::vec3(0.0f, 1.0f, 0.0f)),
                                .fovY = glm::radians(50.0f),
                                .nearPlane = 0.1f};
        m_renderer->render(*m_scene, view, frame.commands, frame.target, frame.output);
    }

    void shutdown(app::App& app) override {
        (void)app;
        m_scene.reset(); // the scene before the renderer, both before the device
        m_renderer.reset();
    }

private:
    static glm::mat4 boxTransform(float y) { return glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, y, 0.0f)); }

    std::optional<render::Renderer> m_renderer;
    std::optional<render::Scene> m_scene;
    render::InstanceId m_box;
    double m_y = 1.0, m_previousY = 1.0; // set in fixedStep
};
```

- Settings: `m_renderer->setSettings(render::RenderSettings{...})` (anti-aliasing, shadows, bloom, tone curve,
  render scale, the traced effects). `effects()` is what runs after the device's fallbacks, `fallbacks()` says why.
- In checkouts with `IndirectLight::ScreenSpace`, `RenderSettings::screenBounceRadius` limits the diffuse gather
  in metres around each receiver. `indirectRange` limits its distance from the eye (zero keeps the whole view).
  `screenSpaceRange` independently bounds GTAO and screen reflections in metres. Only use finite ranges if
  the fade over the last quarter is acceptable. A shared depth pass respects the longest requested distance.
  `IndirectLight::Hybrid` also uses the probe grid for off-screen light on ray tracing devices. A rigid
  `View::indirectFrame` can carry the grid and screen history with a vehicle. Keep `probeCenter` in world
  space. `Renderer::stats().screenIndirect` is false while history warms up, including on a camera cut.
- **Indirect light for plants, rooms and boats.** Since 0.35.0 `IndirectLight::Gather` puts a probe on every
  8 x 8 pixels that sends rays from the surfaces in view (devices with ray tracing, else `ScreenSpace`). It keeps the
  direction of the light, so it comes through leaves. Bound it with `indirectRange` (a few tens of metres) and
  measure: `stats().gatherRays`, GPU range `gather`. Put a baked shade through `quenchBakedShade(share, i.world)`
  in the surface function, or crowns darken twice. Give every opaque surface its `surface_gbuffer_fs`.
- `RenderSettings::pathTracer` traces the frame with whole paths (native Metal). It is a mean over many frames for stills of a
  stopped scene, or with `Upscaling::TemporalDenoised` a live frame each time (`Renderer::effects().pathLive`), several times
  slower than the usual one. What it leaves out is in `docs/render.md`, "Path tracer".
- **Traced reflections.** Bound them with `reflectionRange` in metres (0: everywhere), as `indirectRange` bounds
  the light. With both set the prepass and the rays cover only what lies in reach, and `RenderStats::raysIdle`
  tells that nothing did. A surface function that discards by itself defines `QUENCH_SURFACE_CUT(i)` before
  `SurfaceEntries.hlsli`: a call that does only that.
- **What sticks to a moving object** (drops, dirt, wear). Define `QUENCH_SURFACE_LOCAL` before
  `quench/Surface.hlsli`: the surface function gets `i.local` and `i.localNormal` in the mesh's own frame, `mul(d, i.axes)`
  turns a direction of it into the world. A pattern on `i.world` slides over the object. Keep the fields out of ray
  hits with `#if !QUENCH_SURFACE_HIT`. A state per placed model (how wet it is) goes into `InstanceDesc::custom` with
  `SceneAssets::setInstanceColor(instance, color, custom)`, `Scene::setInstanceColor` for the game's own instances.
- **Ray data on the GPU.** `RenderSettings::rayHoldFrames` (600) frames after the last one that wanted rays their
  acceleration structures and tables are freed, and built again at once when rays return (a hitch). Set 0 where the
  game's own views switch rays off and on. `RenderStats::rayMemoryBytes` is what is held. Set
  `InstanceDesc::rayTraced = false` for what rays cannot meet as it is drawn (quads that a vertex shader spreads out
  of points): its mesh then takes no memory for them. It casts no traced shadow and shows in no traced reflection.
- **Textures of ray hits.** `RenderSettings::rayHitTextures` (64) is the room for material textures in each of two
  arrays, colors and glow, and roughness, metal and relief. In a scene that logs "material textures wanted in render
  hit" raise it to what `RenderStats::hitColorTexturesWanted` and `hitDataTexturesWanted` reach, when the scene is
  loaded. Without room a hit has its material's plain values: a white base color then shows white in mirrors.
- **Glossy paint and glass.** `MaterialDesc::clearCoat` (1 for lacquer or a pane), `clearCoatRoughness` (.03 to .1)
  and `clearCoatReflectance` (.04, a pane .08) add a reflecting layer over the material. A clear pane is an
  alpha-blended material of low opacity with a coat. A glTF's clear coat is cooked into the model.
  For a tinted sheet with opaque printing set `MaterialDesc::paneOpacity` at runtime to the clear
  part's alpha. The clear part absorbs light and keeps its reflection. Only the ink scatters diffuse light.
  Zero retains ordinary alpha blending. Shadow tint and the path tracer are independent of this raster option.
- **Marks on a surface.** Set `MaterialDesc::onSurface` on every blended material that lies on opaque ground or on the
  water (a stain, foam, a baked shade). It is drawn before the other blended ones, and the clouds in front of the scene
  cover it as they cover the ground. Without it an island's shade shows through a cloud as an outline. `Decals` have it.
  Leave it off for glass, smoke and all that stands free: clouds thin those by their own distance.
- **Spray, mist and smoke that touch things.** `MaterialDesc::softness` (metres along the view) fades an
  alpha-blended material out in front of what stands behind it, waves included, where it would end in a hard line. The
  standard surface does it by itself. A custom one defines `QUENCH_SURFACE_SOFT` before `SurfaceEntries.hlsli` or
  multiplies its opacity by `quenchClearance(i, metres)`.
- **Dark places.** `RenderSettings::eyeAdaptation` (0 off, about .5) lifts a dim picture. For a dark room with a
  bright window, try .8 and lower `RenderSettings::eyeHighlightWeight` from 1 to .25. This counts only a quarter
  of the stops above grey when metering. The window still brightens with the room. Keep `View::time` moving
  across a doorway and set `View::cut` on a jump. Check both directions. Turn adaptation down at night and in storms.
- **Sun and sea air.** `RenderSettings::sunGlare` (0 off, 1 a clean lens) with `sunGhosts` draws the dazzle of a sun
  in the picture; set it to 0 while the light is a moon. `Environment::hazeDensity` (about 4e-5 on a fair day over
  a sea) with `hazeHeight`, `hazeForward` and `hazeColor` gives the bright band at the horizon. `daylightFor` sets a
  fitting `hazeColor`.
- **Sunset.** `Environment::twilight` (about 1 at sunset, 0 when the sun is 9 degrees down) draws the orange arch over
  the sun and the rose band opposite, and lights high clouds after low ones. Let `skyHorizon` and `skyZenith` hold
  the blue alone, set `atmosphere` to 0 and keep the directional light the sun until the band is gone.
- Handles are plain values; removing a mesh or material needs its instances removed first. `setTransform(...,
  teleport = true)` for a respawn (no motion blur from the old place).
- `render::reversedPerspective(fovY, aspect, near)` is the renderer's projection, for picking and projecting points
  (`scenarioPoint`).

### Visibility and frame cost

Check the selected checkout. Quench 0.24.8 includes distance controls. Commit `3eae311` also
includes the visibility, shadow, wind and streaming options below. Use the same camera, scale,
time and quality settings to compare one change at a time. See `docs/render.md`.

```cpp
// DistanceDetail uses forward depth in metres. The game keeps wasReduced for each object.
settings.distanceDetail = {.start = 35.f, .end = 110.f, .blur = true, .lodScale = .9f, .stopMotion = true};
const auto& detail = settings.distanceDetail;
wasReduced = detail.reduced(depth, distanceToCenter, switchDistance, wasReduced);
const float windAmount = detail.motion(depth);
```

Use `DistanceDetail::weight(depth)` for the same smooth transition in custom effects. A negative start
or an end at or before the start disables the range. Only blur runs automatically.
Supply the reduced meshes, put decorative motion at rest once
at zero and sample the current time on return. Leave the controls at their neutral defaults
when disabled. Compare close silhouettes and distant foliage with blur on and off.

- **Walls.** Supply world-space `render::Occluder` panels to `Scene::setOccluders` and enable
  `RenderSettings::occlusionCulling`. Keep the panel spanned by `center`, `halfU` and `halfV` inside opaque walls,
  split around doors and windows and replace the list when walls move. `RenderStats::occluded`
  counts skipped camera instances. Offscreen objects can still cast shadows. Walls also hide together.
  Set `occlusionPadding` to the farthest a vertex function moves a vertex (metres) to cull plants as well.
- **Prepass depth.** `RenderStats::depthReused` tells that the main pass started from the depth of the traced
  effects' prepass, which spares hidden leaves their shading. It needs a `surface_gbuffer_fs` on every custom
  opaque surface that the prepass draws.
- **Draw order.** Solids draw first, then surfaces with a `shadowVertexShader`, cut-outs last. Set `alphaCutoff`
  only on materials with holes. `RenderStats::plantPass` tells that plants had a pass of their own (from a million
  triangles in view).
- **Resident cluster LOD (experimental).** Set `MeshDesc::clusterLod` with `clusterTriangles` zero,
  or put the exact cooked model paths in `SceneAssetsSettings::clusterLodModels` before loading.
  On rigid opaque meshes above 512 triangles, a positive `RenderSettings::clusterLodErrorPixels`
  selects spatial subtrees per instance. Zero draws the full resident mesh. With `gpuClusterLod`,
  the portable path compacts GPU jobs and CPU-matched runs in one dispatch.
  Native Metal with `gpuDrivenClusters` and `Caps::indexedCommandLists` matches cuts on the GPU
  and executes indirect command lists. Enable `clusterCulling` and `clusterLodHiZ` for current
  opaque depth visibility. Inspect `clusterLodLists`, `clusterLodCommands` and `clusterDepthLevels`.
  Enable `clusterLodTemporalHiZ` to replace a dedicated prepass with previous opaque depth.
  Check `clusterDepthTemporal` for capture and `clusterDepthReused` for use after warmup.
  Add `clusterLodAdaptiveHiZ` to pause temporal tests in open views and, while the eye moves, unless half of
  the triangles are hidden. Inspect `clusterDepthSavings` and `clusterDepthBypassed`. Track `clusterResidentBytes`,
  `clusterGeometryUploadBytes` and `clusterCutReused` for native arena and index reuse.
  Existing ray and screen-space prepasses retain current depth. Camera cuts reset history.
  CPU audit estimates exclude scene-depth refinement. After submission, `downloadListTriangles()`
  synchronously counts what the native lists of the frame drew. Keep it outside timing regions.
  Check `clusterLodDispatches`, `clusterLodShared`, `clusterLodSharedInput` and `clusterLodReservedBytes`.
  `clusterLodBudgetBytes` defaults to an automatic index budget based on render area.
  On checkouts with `clusterWorkspaceBytes`, zero allows 96 MiB of LOD buffer descriptors.
  Inspect `clusterMemoryLimited`, `clusterWorkspaceLimit`, `clusterPageEvictions` and `clusterVisibilityBytes`.
  Drivers, scene assets and jobs also use memory. For custom native lists use `prepareIndexedList` before
  the pass, followed by `drawIndexedList` on a compatible pipeline. Test capability and keep an indirect fallback.
  Each `MeshStream::Page` contains fallback geometry, spatial metadata and an optional independent detail file.
  Use `SceneAssetsSettings::clusterAllRigidModels` for automatic preparation of rigid opaque assets.
  On native lists, benchmark `clusterVisibilityBuffer` separately. It filters whole runs by pixel ownership.
  For independent rigid detail files use `MeshStream::bakePages` and `addPage`. With renderer feedback,
  call `bindCluster(instance, page, false, id)` on the proxy, then `update()` once a frame. Check `clusterWanted`
  and mesh readiness before calling `setClusterMesh`. Native GPU-driven views can reduce shared requests on
  the GPU with `gpuPageRequests`. Check `clusterPagesGpu`, `clusterPagesHiZ` and `clusterPagesRead`.
  On completed reads, `clusterPageRequests` counts unique requests and `clusterPagesHidden` counts placements
  rejected by depth. `clusterPageFeedbackBytes` includes the upload and downloads. For manual submission omit
  the ID and call `requestCluster` before updating. For manual prefetch use `requestPage`.
  For three levels, run `MeshStream::bakeBranch` on nonempty detail during cooking. Save `Branch::payload`
  and independent child files. Terminal pages use the normal swap. For a split use `addPage(path, 2)`,
  bind the parent and call `updateBranch(instance, id, children)` after each update with two ordered
  `MeshStream::Child` bounds and file IDs. Count `splits`, `refinements` and published file `sourceBytes`.
  Compression preserves positions and reduces attribute precision on disk. For compact uploads use
  `Scene scene(device, true)` and check `Scene::compactVertices()`. On native Metal indexed lists, rigid
  direct meshes, rigid model parts and prepared cluster trees can use a 44-byte stride with float positions and UVs,
  SNORM16 directions and half-float colours. Deformed or out-of-range data keep the full stride.
  Account for the uploaded stride and separate CPU staging. A branch swap can reuse a completed
  request mask for unchanged placements. Scene changes and camera cuts invalidate older results.
  See `docs/render.md`. Keep proxies resident and cap published detail with `MeshStream::Settings::residentBytes`.
  Portable `clusterLodHiZ` needs cluster and occlusion culling and solid occluders supplied with `setOccluders`.
  `clusterLodHiZCulled` reports additional hierarchy culls (audit GPU jobs).
  Unsupported devices, oversized trees and batches over budget use the CPU. Track `clusterLodGpuDraws`
  and `clusterLodGpuInput`. Enable `clusterLodAudit` to include CPU estimates for GPU geometry in
  the triangle and proxy counters. Disable it for timing. For streamed procedural meshes, set
  `MeshStream::Part::clusterLod`. The worker prepares the hierarchy and the stream evicts whole groups.
  `clusterCulling` also skips hidden branches. Shadows and rays retain their own detail policy.
  Compare `clusterLodInput - clusterLodCulled - clusterLodDrawn` (triangles saved by simplification),
  `clusterLodProxies`, `clusterLodDraws` and frame time. Budget for up to twice the index bytes and
  tree storage plus up to 32 MiB for compacted indices before cycling. The forward-declared `detail::ClusterTree` is internal to model loading.
  Avoid materials relying on triangle order. See `docs/render.md`.
- **Rigid meshes.** Set `MeshDesc::clusterTriangles` before upload (try 512 on spatially ordered terrain).
  Enable `clusterCulling` for CPU ranges. `gpuClusterCulling` prefers compute and indirect draws when
  supported, with wall tests at instance granularity. Compare `clusterTrianglesCulled` on CPU with
  timings. `gpuClusters` counts dispatched groups and `shadowTriangles` is an upper bound on GPU.
- **Sun caster culling (0.24.10).** `RenderSettings::shadowCasterCulling` defaults to true for rigid
  geometry in standard scenes. For a scene using any custom material, or to include skinned and morphing
  casters, set `shadowCasterPadding` to cover motion beyond mesh bounds plus custom lookup offsets in
  world metres. Zero explicitly allows culling without extra motion. Compare `shadowTriangles` and captures,
  including shadows entering from offscreen. The Water demo accepts `set shadow_culling 0` or
  `set shadow_culling 1` and reports `sun_triangles`.
  `shadowCasterMinSize` (0: off) also leaves casters out of the cascades beyond the first when their radius is a
  smaller share of their distance: .004 is under ten pixels at 1080p.
- **Sun shadows.** Register a smaller aligned proxy inside the original bounds with
  `Scene::setShadowMesh(mesh, proxy, texelSize)`. With `shadowLod`, the first cascade and those
  starting before `shadowLodMinDepth` retain the original. Check `shadowProxies`.
  `cacheStaticShadows` spends an extra depth map per repeating cascade. Watch `cachedShadowInstances`
  while moving the camera and sun. Disable caching when reuse is rare.
- **Shared wind.** Compile `surface_deform_cs:compute` with both surface vertex entries.
  Supply `SurfaceDesc::deformShader`, opt meshes into `MeshDesc::computeDeformation` before upload
  and set a nonzero `surfaceVertexBudget` in vertices (64 bytes each). Use a pass-independent
  deformation. Check `sharedSurfaceVertices` and draw counts. Splitting batches can cost more than it saves.
- **Predictive streaming.** With `include/quench/assets/StreamingGrid.h`, call
  `assets::StreamingGrid::updateAhead(focus, velocity, seconds, maxLead)` once per update.
  Use world XZ and metres per second. Cap the lookahead distance to fit memory. Submit the returned
  load and unload lists as for `update`. Current distance sets priority. Zero lead restores a single focus.

- **Procedural mesh streaming.** When `quench/render/MeshStream.h` is available, create
  `render::MeshStream stream(scene, app.jobs(), {.preload = 5, .keep = 12})` alongside the scene.
  Keep the stream next to its scene. Its copy constructor and assignment `operator=` are deleted.
  Register one `MeshStream::Build` per shape and level with `stream.add`. Share the returned
  `MeshStream::Id` across placements in that stream. Read `MeshStream::Stats` on the scene
  thread after the update. Each builder returns a vector of
  `MeshStream::Part` owning each part's `MeshData`. Capture seeds by value, as jobs can
  finish after teardown. Submit `stream.request(id, distance - switchDistance)` for every
  placement, then `stream.update()` once. The closest request wins. Keep a fallback while
  `stream.meshes(id)` is empty. Remove unused instances, including hidden ones, to allow
  eviction. Track `stats().bytes`, `pending`, `evictions` and `failures`. Test a camera cut,
  a shared shape and a return trip. See `docs/render.md`, “Streaming procedural meshes”.

**TAA.** Select `render::AntiAliasing::Taa` and check the effective mode. Supply an unjittered
camera and mark discontinuities with `View::cut`. Teleport instances on respawn. The built-in
resolve after `3eae311` reuses more history on still silhouettes and restores moving weights
by 0.25 pixels per frame. A stationary camera still needs moving object vectors. Temporal MetalFX
uses its own resolve. Compare the brightness range and edge contrast over an eight-frame jitter
cycle after settling, then pan and stop to check trails. Time the TAA pass and the whole frame.

### Offscreen work

This opt-in path needs sources newer than `3eae311`. For a game supporting both, guard the
include and all uses with `__has_include(<quench/SimulationLod.h>)`. Keep ordinary updates on
the older pin. The camera test schedules cosmetic work independently of draw culling.

```cpp
#include <quench/SimulationLod.h>
// Keep a quench::SimulationClock per decoration across frames.
quench::SimulationView visible(view.view, view.fovY, aspect, 0.18f, 18.f);
bool active = visible.relevant(center, radius, shadowOffset) || visibleInReflection;
if (decoration.clock.due(simulationSeconds, active, 6.0))
    decoration.sample(simulationSeconds);
```

Use the final rigid camera, radians and frame aspect. The example guards 18 metres in all
directions and widens the view by 0.18 radians. Include motion, shadows, reflections and other
views. A default view keeps everything active. Check `SimulationView::enabled` before using its
`eye` and `fovY`. Keep each `SimulationClock` alive between frames so `initialized` and `last`
track the most recent sample. Absolute time makes first samples, rewinds and re-entry immediate. Zero background Hz
holds the last sample. Keep gameplay, collisions and authoritative physics on their fixed tick.

- Enable `AnimationLod::enabled`, give background actors a positive `CharacterDesc::offscreenRadius`
  covering the pose at mid-height and call `AnimationSystem::setLodView` with the guarded view
  before each update. Outside it, actors sample every fourth frame without IK. Check
  `AnimationStats::offscreen`. Leave critical events and root motion at zero radius.
- Call `Scene::setParticleSimulationBounds(system, center, radius)` with a world sphere enclosing
  the entire effect including drift. Update it when moving. Outside the guarded camera, CPU and GPU
  systems hold ages and positions and skip drawing. `Emitter::pauseFrame` drops pending bursts and
  travel. Check `pausedParticleSystems`. Leave trails and unbounded effects at zero radius.

### Own surface shading

A surface shader is an HLSL function the engine lights; materials name it by `MaterialDesc::surface`:

```hlsl
#include "quench/Surface.hlsli"

#if defined(QUENCH_STAGE_FRAGMENT)
QuenchSurface stripes(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i); // the material's values and textures
    s.albedo *= frac(i.world.x) < 0.5 ? 1.0 : 0.4;
    return s;
}
#endif

#define QUENCH_SURFACE stripes
#include "quench/SurfaceEntries.hlsli"
```

```cmake
quench_add_shaders(my_game NAME my_surface SOURCE shaders/stripes.hlsl
    ENTRIES surface_vs:vertex surface_fs:fragment surface_basic_fs:fragment surface_local_shadows_fs:fragment
            surface_gbuffer_fs:fragment)
# Optional: the same function in ray hits (traced reflections, indirect light, the probe grid, the path tracer)
quench_add_ray_hits(my_game NAME my_hits SURFACES shaders/stripes.hlsl)
```

```cpp
#include <my_hits_shaders.h>
#include <my_surface_shaders.h>

Result<render::SurfaceId> stripes = m_renderer->addSurface({
    .vertexShader = quench::shaders::my_surface.find("surface_vs"),
    .fragmentShader = quench::shaders::my_surface.find("surface_fs"),
    .basicFragmentShader = quench::shaders::my_surface.find("surface_basic_fs"),
    .localShadowFragmentShader = quench::shaders::my_surface.find("surface_local_shadows_fs"),
    .gbufferShader = quench::shaders::my_surface.find("surface_gbuffer_fs"), // for traced effects, opaque surfaces
    .rayHitShaders = &quench::shaders::my_hits, // only with quench_add_ray_hits()
    .rayHit = 1,                                // the file's number in SURFACES, from 1
    .name = "stripes"});
```

- Fill a `QuenchSurface` from `quenchStandardSurface(i)` or `(QuenchSurface)0`: members are added over time (`coat`,
  `backlightTint`), and an unset one holds garbage.
- Without `rayHitShaders` the hits of its materials take the standard surface from the material's values (fine for
  most surfaces; the default). One `quench_add_ray_hits()` set per renderer lists every surface file that needs it.
- In the hits `QUENCH_SURFACE_HIT` is 1: textures read their 256 x 256 copies at level 0 (at the level of the
  ray's footprint in mirrors and for the rays to a water's floor), `ddx`, `ddy` and `fwidth`
  are 0 (filter by the footprint only in the raster), `pixel` is 0. A surface that declares resources of its own keeps
  them behind `#if !QUENCH_SURFACE_HIT`. The files of a set are compiled into one source: their macros must not
  clash.
- `RenderStats::rayHitSurfaces` counts the instances whose hits run their function (on a device that traces).
  `docs/render.md`, "Surface shaders" and "Ray hits of surfaces".

## Cooked assets in the scene

```cpp
#include <quench/render/SceneAssets.h>

// members, in this order (destroyed in reverse): the scene, then SceneAssets, then the references
std::optional<render::SceneAssets> m_sceneAssets;
assets::AssetRef<render::ModelAsset> m_crate;

// init, after the scene exists
m_sceneAssets.emplace(*m_scene, app.assets());
m_crate = m_sceneAssets->loadModel("models/crate.qmodel"); // loading; a grey box until it is ready
m_sceneAssets->addModel(m_crate, glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, 0.0f, 0.0f)));

// update, every frame (the app has updated app.assets() before Game::update)
m_sceneAssets->update();

// shutdown, before the scene
m_crate = {};
m_sceneAssets.reset();
```

`m_crate.ready()` turns true when the model is uploaded; a failed load shows a magenta box and logs one line. A
model's own textures are cooked next to it (`models/crate_0.ktx2`) and loaded with it.

With `SceneAssetsSettings::configureMaterial`, select a custom surface on the main thread
using the model path and `MaterialDesc::name`. The loader passes the populated description
on upload and every reload. Keep the texture bindings and PBR values you need. The path
and name are borrowed for this call.

On an engine with `render::ModelAsset::requestLod`, call `m_crate->requestLod(1)` on the main thread
to reload the next coarser cooked mesh. Check `m_crate.ready()` first. All placements of a path
share one level. Keep the highest detail needed by any placement and use hysteresis around
distance thresholds. While `m_crate->reloading()`, the old model stays visible and new requests
return false. See `docs/assets.md`.

For a texture quality setting call `m_sceneAssets->changeTextureSkipLevels(levels)` in the running game: 0 is
full size, each level halves the sides. Loaded textures are read again in the background under the same handles;
`texturesChanging()` counts the ones left. Set `SceneAssetsSettings::textureMinSize` (512, for example) so that small
maps stay whole, and `textureSkipLimit` to let instruments and lettering give up fewer levels. `setTextureSkipLevels`
changes later loads only. A texture's `source()` (`assets::TextureSource`: the file's `width`, `height`, `mipLevels`,
`blocks` for a block format, `skipLevels()` for how many levels can go) and `skippedLevels()` tell what is resident.
See `docs/assets.md`.

In a large scene keep each texture only as large as the view needs. Set `levels` in
`SceneAssetsSettings::textureFit` (`render::TextureFitSettings`; 3 is a good start, 0 is off) and call this every frame
after `m_sceneAssets->update()`:

```cpp
m_sceneAssets->fitTextures({.eye = eye, .fovY = fovY, .height = renderHeight, .seconds = float(frameDt)}); // TextureView
```

Its `rule` returns a `render::TextureFitRule` per path: `By::Distance` for textures that a surface shader lays by position
or cuts out of a sheet, `By::Whole` for those that only a pass of the game samples, `stretch` for those that a shader lays
longer than the mesh does. Compare close views with `changeTextureFit(0)` (everything whole) before shipping: a
missing rule shows as a blurred texture. `textureFit()` (`render::TextureFitStats`) has the memory and `tooCoarse`, the
textures whose next size is still on its way. For files read without `SceneAssets`, `assets::prepareTexture` also takes a
function that chooses the levels to leave out from the file's size.

Textures for the game's own materials: the handle is valid at once (white until loaded), so the material can be
added in `init`. Keep the references as members, released before `SceneAssets` like the models.

```cpp
m_groundColor = m_sceneAssets->loadTexture("textures/ground.ktx2");         // AssetRef<render::TextureAsset>
m_groundNormal = m_sceneAssets->loadTexture("textures/ground_normal.ktx2"); // cooked from DATA_TEXTURES
render::MaterialDesc ground{.baseColor = {0.8f, 0.8f, 0.8f, 1.0f}, .roughness = 0.8f};
ground.textures[0] = m_groundColor->texture(); // 0 base color, 1 metallic-roughness, 2 normal map, 3 emissive
ground.textures[2] = m_groundNormal->texture();
const render::MaterialId groundMaterial = m_scene->addMaterial(ground);
```

One texture set for every device (Basis Universal, transcoded on the loading job to what the GPU samples):

```cmake
quench_cook_assets(my_game_portable SOURCE_DIR assets_src
    TEXTURES textures/ground.png DATA_TEXTURES textures/ground_normal.png
    TEXTURE_FORMAT basis)  # BASIS_CODEC auto (default: UASTC for data, ETC1S for color), etc1s or uastc
```

Loaded the same way; `m_groundColor->basisCodec()` names the file's codec and `format()` what it became.

## Weather and clouds

For a clear night, set `render::Environment::starIntensity` to 1 and fade it to zero
through twilight. Enable `render::Environment::moonDisc` to place the moon along the
directional light. Set its colour with `sunDisc`, its angular radius in radians with
`sunAngularRadius` and use `atmosphere = 0` for the night gradient. The catalogue
has a fixed orientation. The lunar phase is fixed. The built-in near-side map works
even when star intensity is zero. Keep the sky visible on the dark limb and tune the
lit face with `sunDisc`. See the night sky section in `docs/render.md` and the lunar
data attribution in `src/render/stars/CREDITS.md`.

The weather is headless (`quench_weather`, which `quench_render` links); the renderer draws its clouds and their
shadows. It is a pure function of its settings, cells and clock, so scripted runs give the same sky every time.

```cpp
#include <quench/render/Renderer.h>
#include <quench/render/Scene.h>
#include <quench/weather/Weather.h>

weather::Weather m_weather; // member

// init
weather::Settings s;
s.coverage = 0.35f;                         // 0 clear .. 1 overcast
s.type = weather::CloudType::Cumulus;       // Stratus, Cumulus, Towering, Cumulonimbus
s.wind = {.direction = {1, 0}, .speed = 10}; // m/s at the clouds, the way the air moves
m_weather.setSettings(s);
m_weather.setTime(1200.0);                  // a start that is not the field's first shape
m_shower = m_weather.addCell({.position = {2000, -8000}, .radius = 3000, .precipitation = 1}); // one raining cloud
render::RenderSettings rs = m_renderer->settings();
rs.clouds = render::Clouds::Volumetric;     // off by default; Relief: the same for less, smoother flanks (after
                                            // 0.44.0); Layer: the cheap 2D layer and the fallback.
                                            // render::marchedClouds(stats().clouds): bodies in the air, not a sheet
rs.cloudResolution = 0.5f;                  // half size, accumulated over frames
m_renderer->setSettings(rs);

// Game::update, every frame
m_weather.update(frameDt);
m_scene->setWeather(m_weather);             // a copy: set it again after each update
const float rain = m_weather.precipitation(playerPosition);                 // 0..1 above a point
const float far = m_weather.distanceToPrecipitation({playerPosition.x, playerPosition.z}); // m, for distant rain
```

`m_renderer->effects().clouds` says what the device allows (Volumetric falls back to Layer by `gpu::Caps`; clouds need
`RenderSettings::sky`), `stats().clouds` what the frame drew (also Relief or Layer for lack of memory),
`stats().cloudCover` how overcast it is above the camera. The sun's light on surfaces goes
through the clouds' shadow (`cloudShadows`; `cloudShadowHeight`: the plane its map lies on, the ground's height
for a world above the clouds; a surface above its column's clouds is in the sun either way), the clouds are drawn
in front of surfaces that reach into them or lie under a camera above them (`stats().cloudsOverScene`; transparent
surfaces and particles are thinned by the clouds in front of them, marks on a surface need `MaterialDesc::onSurface`,
and a game's Transparent-stage pass then runs in a render pass of its own after them, with the bindings of the blended
surfaces: what it draws hides the clouds unless it multiplies its color and cover by `1 - quenchCloudsTaken(...)`, whose
map is at fragment sampler 9 while bit 1024 of `quenchFrame.options.w` is set, as in `quench/SurfaceEntries.hlsli`), no
rain or snow falls at or above the cloud base, the sky's ambient light and the fog grey with the cover, and surfaces
reflect a cube of the sky with its clouds (`skyCubeSize`, `skyCubeFacesPerFrame`). A closed cover lets a third of a
clear day's light through, a storm a tenth: `cloudAdaptation` (0.35) says how far the exposure follows. Raise it to
about 0.6 for snow, lower it to 0.1 or less for a storm that shall stay dark. A game that sets its sky and sun by the
weather and lets the camera climb over the clouds gives them back up there: over a deck or a storm the sun shines. Other
weather is drawn over some 40 frames, so a view that jumps shows it a moment later. Costs and phone settings:
`docs/weather.md`, "Phones and fallbacks"; `examples/demo/sections/WeatherSection.cpp` (presets, a shower cell, the
sun's day).

Rain falls where the weather's precipitation does (a cell, or `Settings::precipitation`); the renderer draws it,
the weather remembers how wet the ground got, and `audio::WeatherAudio` plays it:

```cpp
#include <quench/audio/WeatherAudio.h>

std::optional<audio::WeatherAudio> m_rainSound; // member; destroyed before the AudioSystem

// init
rs.rain = render::Rain::Medium;             // off by default; Low on phones (no splashes); High for close-ups
rs.cloudsOverScene = false;                // tactical view through clouds, keeping the sky and reflections
rs.rainShaftDensity = 0.15f;                // thinner distant rain and snow, default 1
rs.rainShafts = true;                       // with clouds: the shafts under raining clouds from afar
m_puddles = m_scene->addMaterial({.baseColor = {0.4f, 0.4f, 0.4f, 1}, .roughness = 0.7f, .puddles = 1.0f});
m_lake = m_scene->addMaterial({.baseColor = {0.05f, 0.08f, 0.1f, 1}, .roughness = 0.05f, .water = true});
m_rainSound.emplace(app.audio());           // the engine's default sounds (below), bus "effects"

// Game::update, every frame, before setWeather
m_weather.setWetnessFocus({cameraPosition.x, cameraPosition.z}); // the remembered wetness follows the camera
m_rainSound->update({.precipitation = m_weather.precipitation(listener),
                     .distanceToRain = m_weather.distanceToPrecipitation({listener.x, listener.z}),
                     .cover = std::max(m_renderer->stats().rainCover, 0.0f)}, frameDt);
```

```cmake
quench_weather_sounds(my_game_weather_sounds)                    # the defaults: quench/weather/rain_*.wav
quench_add_game(my_game ... COOKED_ASSETS my_game_cooked my_game_weather_sounds)
```

- `MaterialDesc::wetness` (1 by default) scales how wet a material gets, `puddles` (0..1) collects standing water
  in its hollows, `water` (a lake) shows only the drops' rings. Surfaces under a roof stay dry through the rain
  occlusion map (the shadow casters, 64 m around the camera); wetness follows where the rain has reached in the last
  minutes, so a swaying tree's shadow leaves no moving dry patches. A surface file that defines
  `QUENCH_SURFACE_NO_RAIN` before `quench/SurfaceEntries.hlsli` is never wet unless it wets itself:
  `quenchRainExposureLately(maps, sampler, P)` for its wetness, `quenchRainExposure` for drops falling on it now.
- `weather.wetness(xz)` gives `{ground, water}` for a game's own use (tyres, footsteps); `Settings::wettingTime`,
  `dryingTime`, `puddleFillTime`, `puddleDryTime` set how fast. `setTime` estimates the wetness of that time, so a
  scripted check that jumps in time gets the same ground.
- The sound's layers (`audio::WeatherLayer`): `RainLight`, `RainHeavy` (crossfaded by the precipitation),
  `RainFar` (the nearest rain within `farDistance`), `RainCover` (on the roof, by the cover; the open-air layers play at
  0.35 under it). `setSound(layer,
  "sounds/my_rain.wav")` replaces one (a cooked sound; "" silences it), `setEnabled(false)` turns the engine's off
  and `WeatherAudio::targetGains(state, farDistance)` gives its mix rules to a game's own sounds.
- `effects().rain` says what is drawn (none in the path tracer's frame), `stats().rainAtCamera`, `rainStreaks`,
  `rainCover` what happened. Costs and phone settings: `docs/weather.md`, "Cost"; the demo's Weather section, view
  Ground.

Snow falls where the precipitation meets cold air: the weather's temperature (15 degrees C at the ground by
default, 6.5 less per km, so no snow) decides rain or snow, the renderer draws flakes and lays the snow cover the
weather remembers on surfaces that face up:

```cpp
s.temperature = -4.0f;                      // degrees C at y = 0: snow at or below 0, rain from 2.5, sleet between
s.wind.speed = 2.0f;                        // flakes drift far in a strong wind
m_weather.setSettings(s);
rs.snow = render::Snow::Medium;             // off by default; Low on phones
m_snowy = m_scene->addMaterial({.baseColor = {0.4f, 0.4f, 0.4f, 1}, .roughness = 0.7f}); // snow = 1 by default

// Game::update, the sound: snow is quiet, so tell it the snow's share and the distance to rain only
const float share = m_weather.snowShare(listener);
m_rainSound->update({.precipitation = m_weather.precipitation(listener),
                     .distanceToRain = m_weather.distanceToPrecipitation({listener.x, listener.z}, 0.1f, 20000.0f,
                                                                         weather::Precipitation::Rain),
                     .cover = std::max(m_renderer->stats().rainCover, 0.0f),
                     .snow = share}, frameDt);
```

- `weather.wetness(xz).snow` is the cover on open ground (0..1, for footsteps, tyres, a game's own effects);
  `Settings::snowTime` (600 s of snowfall 1 to a full cover) and `meltTime` (900 s at 5 degrees) set how fast.
  `Cell::snow` (0..1) gives a cell its own share whatever the temperature (a snow shower on a mild day).
  `Cell::reach` (after 0.44.0; 0.55): the share of a cell's radius that its rain covers, 0.85 for one that rains from
  nearly its whole base.
  `Cell::shape` (after 0.44.0; 0: none): any other number gives a cell a great heap of its own over a sky of heaps, a
  different one for each number up to 1023. It rises and falls with the cell's coverage, so a shower comes out of a
  tower. Change the number while the cell has no coverage. None is drawn under `stormSky`.
- `MaterialDesc::snow = 0` keeps a material bare (a warm roof, a moving vehicle); `QUENCH_SURFACE_NO_SNOW` before
  `quench/SurfaceEntries.hlsli` keeps a surface file bare. Floors under roofs stay bare through the rain occlusion
  map; walls never take snow.
- `effects().snow`, `stats().snowAtCamera`, `snowShareAtCamera`, `snowFlakes` say what happened;
  `docs/weather.md`, "Snow"; the demo's Weather section, presets Snowfall, Thaw and Snow showers.

The wind is one field for everything: the mean wind with its profile near the ground, gusts and eddies that travel
with the air. The renderer's drops and flakes follow it by themselves; plants, physics bodies and the sound are the
game's to hook up:

```cpp
s.wind = {.direction = {1, 0}, .speed = 20, .gusts = 0.6f, .turbulence = 0.4f}; // 0 and 0: a steady wind
s.lightning = 1.0f;                         // how often storms flash (where a cumulonimbus rains heavily)
rs.lightning = true;                        // off by default: flashes light the clouds and the scene

// a plant surface (shaders/plants.hlsl, built with quench_add_shaders and registered with addSurface like any
// surface; InstanceDesc::custom carries its height, stiffness and flutter):
//   #include "quench/Surface.hlsli"
//   #include "quench/Wind.hlsli"
//   void sway(inout QuenchVertexIn v, InstanceData instance) {
//       quenchWindSway(v.position, v.normal, instance, instance.custom.x, instance.custom.y, instance.custom.z);
//   }
//   #define QUENCH_SURFACE_VERTEX sway
//   #include "quench/SurfaceEntries.hlsli"

#include <quench/physics/WindDrag.h>
quench::WindDrag m_drag;                    // member
m_drag.add(leafBody, 0.02f, 1.2f);          // area facing the wind (m^2), drag coefficient; only these feel it
// Game::fixedStep, before m_world->step(dt)
m_drag.apply(*m_world, [this](glm::vec3 p) { return m_weather.windAt(p); });

// Game::update: the wind's sound and each flash's thunder, passed once
std::vector<weather::Strike> strikes;
m_weather.strikes({listener.x, listener.z}, 25000.0f, m_heardUntil, m_weather.time(), strikes);
for (const weather::Strike& strike : strikes)
    m_rainSound->strike(glm::distance(strike.position, glm::vec2(listener.x, listener.z)), strike.brightness);
m_heardUntil = m_weather.time();
m_rainSound->update({.precipitation = m_weather.precipitation(listener), // as above
                     .wind = glm::length(m_weather.windAt(listener))}, frameDt);
```

- For a custom tree surface, include `<quench/weather/TreeWind.h>`. Construct `weather::TreeWindResponse(weather, dt)`
  once per step. Store `weather::TreeWind` across LODs and pass it to `step(previous, speed, kind, phase, detail)`
  with horizontal crown speed in m/s, `weather::TreeKind` (Palm, Broadleaf or Mangrove), stable phase in radians
  and detail in [0,1]. For independent fronds use `filterLoads` and `palmBend`. In `quench/Wind.hlsli` apply
  `quenchTreeStem` to the root-relative world offset and normal using the filtered `bend` in radians, then
  `quenchTreeBranches` using `crownSpeed` in m/s. Stateless hardwoods can take the angle from `quenchTreeBend`.
  See docs/weather.md, Wind. Use the same inputs for every part of the tree and its shadow.
- `quenchWindSway` turns a plant about its object's origin; `quenchWindSwayAbout(p, n, instance, root, ...)` takes
  a root per vertex (`float3(v.position.x, 0, v.position.z)` for a patch of grass in one instance). Stiffness 1 is
  grass, about 3 a bush, 8 or more a tree's crown. Motion vectors, acceleration structures and rays see the plant
  unbent. Build the shadow entry (`surface_shadow_vs`) too and the shadows sway; rays then pass the back of the
  surface's single-sided instances (a trunk's lee side is drawn inside the trunk the rays meet), so give a moving
  surface's single-sided meshes closed shapes.
- After 0.44.0: half of the flashes reach the ground (`weather::Strike::ground`), and none starts within
  `Weather::kFlashApart` (1.5 s) and `Weather::kFlashNear` (20 km) of another. `weather::Weather::stroke(strike, time)`
  gives a `weather::Stroke`: the light now, the place of the channel, its number (`channel`, -1: none) and
  how much its side `branches` glow.
- `windAt` includes the gusts, `meanWindAt` is the profile alone, `windOffset` how far the gusts moved the air.
  `WindDrag` has no torque, lift or shelter: lower the wind a game passes for a body behind a wall.
- The sound's `WindLight` and `WindStrong` layers and the thunder's `Thunder::Near` and `Far` sounds come with
  `quench_weather_sounds()`; `setSound` and `setThunderSound` replace them. `stats().lightning` and
  `lightningFlashes` say what was lit; `docs/weather.md`, "Wind"; the demo's Weather section, preset Windy storm,
  view Meadow, and its Physics section's wind.

## Particles and trails

Systems and trails live in the scene by handle, like instances; the renderer steps and draws them. Spawns are
deterministic (the seed and the spawn's index) and frame-rate independent, so scripted captures compare.

```cpp
#include <quench/particles/Path.h>
#include <quench/render/Scene.h>

namespace particles = quench::particles;

std::optional<render::ParticleSystemId> m_sparkles; // members
render::TrailId m_trail;
particles::Path m_course;

// init: sparkles a trail sheds (no rate: they come from the trail), drifting down and twinkling
particles::ParticleDesc d;
d.maxParticles = 2048;                      // slots; a quality preset lowers this, not only the density
d.rate = 0.0f;
d.lifetime = {0.8f, 1.6f};
d.speed = {0.05f, 0.3f};
d.spread = 3.14159f;                        // every direction
d.gravity = {0.0f, -0.4f, 0.0f};
d.drag = 1.5f;
d.noise = 0.3f;                             // curl noise, m/s
d.wind = 0.5f;                              // half the scene's weather wind (Scene::setWeather)
d.size = {0.015f, 0.035f};
d.color = {1.6f, 2.0f, 3.2f};               // linear HDR: above 1 blooms
d.twinkle = 0.7f;
d.sprite = particles::Sprite::Star;
Result<render::ParticleSystemId> s = m_scene->addParticles(d);
if (!s) return Error{s.error()};            // the scene's slots are limited (particles::kMaxSceneParticles)
m_sparkles = *s;

particles::TrailDesc t;
t.lifetime = 1.5f;                          // s
t.width = 0.08f;                            // m, thinning toward the tail by widthOverAge
t.color = {1.0f, 1.6f, 3.0f};
t.headSize = 0.15f;                         // the bright head
m_trail = m_scene->addTrail(t);
m_scene->setTrailSparkles(m_trail, *m_sparkles, 6.0f); // per metre the head moves
const std::vector<glm::vec3> points{{0, 3, 0}, {6, 5, -4}, {0, 7, -8}, {-6, 5, -4}};
m_course = particles::Path(points, true);   // closed, centripetal Catmull-Rom

// Game::update, every frame: the head on the game's clock
const double now = app.time();
m_scene->moveTrail(m_trail, m_course.at(float(now) * 4.0f), now); // 4 m/s along the course

// a fire: a disc of flames and sparks stretched along their motion, a burst on a hit
particles::ParticleDesc sparks;
sparks.rate = 30.0f;
sparks.shape = particles::Shape::Disc;
sparks.extent = glm::vec3(0.3f);
sparks.speed = {2.0f, 4.0f};
sparks.gravity = {0.0f, -2.0f, 0.0f};
sparks.color = {6.0f, 2.4f, 0.6f};
sparks.facing = particles::Facing::Velocity;
Result<render::ParticleSystemId> fire = m_scene->addParticles(sparks, glm::translate(glm::mat4(1.0f), firePlace));
if (fire && hit) m_scene->burstParticles(*fire, 40);
```

- `RenderSettings::particles` is `Gpu` (compute, the default), `Cpu` or `Off`; `particleDensity` times every rate
  (not bursts). `effects().particles` and `fallbacks()` say what runs; `stats().particles`, `particleSlots`,
  `trails`, `trailVertices` what was drawn; the GPU ranges `particles_sim` and `particles` on the native backend.
- `setParticlesEmitting(id, false)` stops spawning (live particles go on); `setParticlesVisible(id, false)` hides and
  pauses a system. `setTrailEmitting(trail, false)` lets a trail fade where it is (a character landing); `teleport`
  on `moveTrail` or `setParticleTransform` breaks the strip or skips spawns along a jump.
- Smoke and dust: `Blend::Alpha` with `lit = true` and `Sprite::Puff`; particles within a system are not sorted, so
  keep them faint. Particles are not in the ray tracing structures and light nothing: a fire wants a point light.
- `docs/particles.md` (costs: about 0.12 ms of compute and 0.35 to 0.39 ms of draws for 23488 slots and 20 trails on
  the M4 Pro); the demo's Particles section (`examples/demo/sections/ParticlesSection.cpp`).

## Water

A sea on the scene: its waves follow a sea state and the clock a game passes with the view, the same in every run.

```cpp
#include <quench/render/Scene.h>
#include <quench/water/Water.h>

namespace water = quench::water;

water::WaterDesc m_sea;
water::Waves m_waves;       // the same waves on the CPU, for what floats
water::Surface m_surface;

// init: a fresh breeze from the west and a swell; clear water over the scene's own seabed
m_sea.level = 0.0f;
m_sea.sea.windSpeed = 9.0f;
m_sea.sea.windDirection = {1.0f, 0.0f};     // the way the air moves (world xz)
m_sea.sea.swellHeight = 0.6f;
m_sea.sea.swellPeriod = 11.0f;
m_sea.look.absorption = {0.42f, 0.063f, 0.019f};
// Engines with water::WaterCurrent support independent visual and physical flow.
m_sea.current = {.velocity = {0.5f, 0.f}, .turbulence = 0.25f,
                 .affectsWakes = true, .affectsParticles = true, .affectsBodies = false};
m_scene->setWater(m_sea);
m_waves = water::Waves(m_sea, {.cascades = 2, .resolution = 64}); // a pond's basin too

// update: where the surface is under a boat, at the time the frame is drawn with
m_surface.evaluate(m_waves, m_time);
const float y = m_sea.level + m_surface.height({boat.x, boat.z});
const glm::vec3 up = m_surface.normal({boat.x, boat.z});

// render: the waves' clock
m_renderer->render(*m_scene, {.view = view, .fovY = fov, .time = m_time}, frame.commands, frame.target);
```

- `RenderSettings::water` is `Off`, `Low`, `Medium` (the default) or `High` (128, 128 or 256 modes per side of the
  waves' cascades, 96, 128 or 256 cells per side of the surface's rings: the same waves to cross at every level, `Low`
  without reflections of the scene and caustics); `waterCompute = false` evaluates the waves on the CPU with 64 modes.
  `effects().water` and `fallbacks()` say what runs; `stats().water`, `waterModes`, `waterTriangles`,
  `waterHeight` what was drawn; the GPU ranges `water_waves` and `water` on the native backend. A scene without
  water costs nothing.
- The water shows what is under it: a pale seabed makes shallows turquoise, deep water is blue by itself. Murkier
  water: more `look.absorption` and `look.scattering`. `look.foam = 0` leaves the whitecaps out.
- An open sea that is seen from the air: `look.windPatches` (0..1, 0.7 for a natural sea) draws fields of wind and lulls,
  `look.windPatchSize` says how wide. Without it the distance is a smooth gradient.
- A new `SeaState` makes the waves anew (milliseconds, on the calling thread) and the surface jumps to them: follow
  the weather in steps (`m_sea.sea.windSpeed = glm::length(weather.windAt(p))` when it has changed by a metre a
  second, say), and make the game's own `water::Waves` again from the same state.
- `Surface::height` and `normal` take a world xz position relative to the water's own origin and return heights
  relative to `level`. Two cascades of 64 modes are the waves that move a boat; the ripples the renderer adds are
  not in them.

Shores, wakes, what floats and a pond:

```cpp
#include <quench/physics/Buoyancy.h>

// init: the ground under the water is its bed (not what stands over it: a pier, a boat)
m_scene->addInstance({.mesh = island, .material = sand, .transform = place, .waterBed = true});
m_wake = m_scene->addWake({.halfLength = 2.4f, .halfWidth = 0.8f, .draft = 0.25f}); // the hull's part in the water
m_buoyancy.add(m_hull, {.linearDrag = 0.25f, .angularDrag = 0.3f, .footprint = 1.8f}); // a Jolt body of the game's

// tick (fixed step), before m_world->step(step): the same surface the frame draws
m_surface.evaluate(m_waves, m_time);
m_buoyancy.apply(*m_world, [&](glm::vec3 p) {
    const glm::vec2 xz(p.x, p.z);
    // What the bed leaves of each cascade's waves there (all of them over deep water)
    const quench::water::BandShares left = m_waves.shoals(m_sea.level - groundHeight(xz));
    return quench::Buoyancy::Water{.height = m_sea.level + m_surface.height(xz, left),
                                   .normal = m_surface.normal(xz, left),
                                   .velocity = m_sea.current.bodyVelocity()};
}, float(step));
m_world->step(float(step));

// wakeVelocity() carries the rendered track. For selected water particles add particleVelocity()
// to emission velocity. Use bodyVelocity() for water-relative hull speed if body drift is enabled.
// update: the wake follows the hull (its speed through the water, along its heading)
m_scene->setWake(m_wake, hullPosition, hullForwardXz, speed);

// a pond instead of a sea: only inside a rectangle of world xz, a basin whose wind raises its own waves (they grow
// with the run over the water; no swell), make m_waves from it again
m_sea.centre = {40.0f, -10.0f};
m_sea.halfExtent = {25.0f, 12.0f};
m_sea.sea.swellHeight = 0.0f;
m_sea.wallReflection = 0.0f; // banks; 0.9 for a pool's upright walls, which send the waves back
m_sea.lee = 2.0f;            // the calm strip behind the bank the wind comes over (m)
m_sea.gustiness = 0.1f;      // the gusts' share of the wind's speed: they rock the whole basin (0.3 in a walled court)
m_sea.stir = 0.0f;           // ripples of decimetres that pumps and eddies keep up (m; 0.008 for a pool: its caustics)
```

- **The lee of a coast** (after 0.47.2). Without it a sea runs through breakwaters, piers and islands at full height.

  ```cpp
  #include <quench/water/Shelter.h>

  // init: the widest square first, with open sea around the coast; then fine ones over harbours (1 to 2 m a cell)
  water::ShelterDesc coast;
  const auto depth = [&](glm::vec2 p) { return m_sea.level - groundHeight(p); }; // m, negative: land
  coast.addSquare({0, 0}, 12000, depth);
  coast.addSquare(harbour, 768, depth);
  coast.barriers.push_back({.from = a, .to = b, .width = 12, .lets = 0.1f, .reflects = 0.4f}); // a rubble mound
  coast.barriers.push_back({.from = c, .to = d, .width = 3, .lets = 0.9f});                    // a pier on piles
  coast.openFetch = 4000;                                                                      // whole again after (m)
  m_shelter = water::Shelter(std::move(coast));

  // update, every frame: solved in the background when the wind or the swell changes, then crossed over in 4 s
  m_shelter.update(m_waves, dt, app.jobs());
  m_surface.evaluate(m_waves, m_time);
  m_surface.setShelter(m_shelter.field());     // height, normal: what floats is calm in there too
  m_scene->setWaterShelter(m_shelter.field()); // the picture
  ```

  `m_shelter.solve(m_waves)` has the field at once (a loading screen, a test). `field().at(xz)` are the shares per cascade,
  `m_waves.heightFrom(0, field.at(xz))` the significant height there. `setPaint(1)` shows the field on the water.
  `setDesc` changes the coast. Check `stats().waterShelter`. Only the height changes, not the waves' direction.
- **Surf on rocks, breakwaters and quays** (after 0.47.2). Steep stone that is marked `waterBed` gets it. Beaches have their washes.

  ```cpp
  #include <quench/water/Surf.h>

  // init: the same ground as the bed instances, and the shelter's walls
  water::SurfDesc steep;
  steep.depth = [&](glm::vec2 p) { return m_sea.level - groundHeight(p); }; // m, negative: land
  steep.barriers = m_barriers;                                              // std::vector<water::ShelterBarrier>
  steep.level = m_sea.level;
  m_surf = water::Surf(std::move(steep));

  // update, every frame, after m_surface.evaluate() and setShelter()
  m_surf.update(m_waves, m_surface, camera);
  m_scene->setWaterSurf(m_surf); // foam, wet stone and the water of every new blow
  for (const water::SurfBlow& blow : m_surf.blows()) playBlow(blow.position, blow.speed, blow.volume);
  const float wet = m_surf.wetAt(xz); // the stone there is wet up to here (m over the level)
  ```

  Rubble and rock differ by `SurfDesc::reflects` and `ShelterBarrier::reflects` (0.35 and 0.5). `SurfDesc::lets` keeps the sea
  from places that a ship or a deck covers. `reach` and `spacing` say how far and how closely the shores are followed,
  `blowsPerSecond` how many crests strike at most, near and hard ones first. `places()` are `SurfPlace`s, pieces of shore:
  the sea's height there (`wave`), the water on the stone now (`runup`, also `runupAt(xz)`), how high a wave runs up by its
  own height (`climbs`), head or gully (`hollow`), and how much foam lies before it (`white`, for the hiss). A blow's `serial`
  counts up. `spills()` is the small water between the blows, which `setWaterSurf` draws too. Give it no sounds. `m_scene->burstWater(render::WaterBurst{...})` throws up water without a shore. The surf ends some seconds after
  the last steep shore, `clearWaterSurf()` ends it at once. `RenderSettings::waterSurf` is the player's setting,
  `stats().waterSurf` and `waterBursts` tell what was drawn. See `docs/water.md`, "Surf on rocks and walls".
- **Light the waves throw back.** Set `MaterialDesc::waterLight` on hulls, quays and bridges over an open sea: the
  moving net of sunlight on their shaded sides (with caustics on). Leave texture 3 unset, emissive at zero and
  `params[3]` to the renderer. Any surface that ends in `quenchShade` has it.
- **Wave slopes for a surface of your own.** Custom raster surfaces can set `MaterialDesc::waterSlopes` to
  sample an open sea slope band with caustics on, instead of `waterLight`. Keep texture 3 unset, leave emissive at zero
  and reserve `params[3]` for the renderer. See `docs/water.md` for sampling and fallbacks.
- **Lamp shadows.** `RenderSettings::localShadowMapsOnly` selects raster local shadows even on
  ray tracing hardware. Supply a nonzero map size and check for depth array support.
- **Colour.** `Environment::shadowGain` and `Environment::saturation` default to unity and
  apply before tone mapping in SDR and HDR. See `docs/render.md`.
- **Shores.** `InstanceDesc::waterBed` (or `scene.setWaterBed(id, true)`) on the seabed, an island, a beach, rocks.
  Without a marked instance the sea is deep everywhere: the waves run through a beach at full height and there is
  no surf. The waves only lose their height toward the waterline; they do not roll over. At the waterline the water
  runs up the marked ground in washes and leaves it wet (darker, a film that mirrors the sky behind a wash that
  drains) up to `stats().waterWash` m over the level (0.06 to 0.45 m by the sea's height), so its edge is not the
  ground's contour: give a beach a slope of a few centimetres a metre or more. What is finer is the ground's own
  surface shader (damp sand, ripple marks: the demo's `examples/demo/shaders/sand.hlsl`).
- **Reflections and caustics** are on at `Medium` and `High` (`RenderSettings::waterReflections`, `waterCaustics`).
  The default reflection uses screen space. TAA helps resolve thin objects in the image.
  Set `RenderSettings::waterReflectionFilter` to true on the open sea to filter the scene ray by
  distance and wave scale. Short waves still modulate reflectance. The setting defaults to false,
  applies to both screen and traced hits and leaves Low and bounded water unchanged.
  With it, set `RenderSettings::waterNearReach` (metres, 0 by default) where an aircraft, a mast or a cabin stands
  between the camera and a shore: the sea then also mirrors what those hide. Take a distance that holds the player's
  craft whole (Cruiser: 80). Check `renderer.stats().waterNearInstances`, and measure the frame.
  Set `RenderSettings::waterRayReflections` as well for nearby geometry outside the view when ray lighting
  is available. Check `renderer.effects().waterRayReflections`, `renderer.stats().waterReflectionsTraced`
  and the GPU range `water_reflections`. Misses and distant water use screen space and the sky.
  Budget for two RGBA16F targets and the ray scene. This choice is independent of ray-traced sunlight.
- **Traced sun and leaves**. With `SunShadows::RayTraced` what faces away from the sun gets no light, so leaves with
  `QUENCH_SURFACE_BACKLIGHT` stay dark against it. Set `RenderSettings::backlightRange` (metres from the eye, 0 by
  default) as far as leaves are drawn as leaves. Pictures of trees that turn to the camera define
  `QUENCH_SURFACE_TRACED_SUN` before `quench/Surface.hlsli` and return their own shade.
- **Sun shadows on waves**. Set `RenderSettings::sunShadows = SunShadows::RayTraced` and keep
  `shadowCascades` above zero. The sea and bounded water receive traced sunlight at the displaced surface
  when ray queries are active. Check `renderer.stats().waterSunTraced` and the GPU range `water_sun_rays`.
  Backends without ray queries use shadow maps. This works independently of the floor setting.
- **A pool's floor by rays**: `RenderSettings::waterRefraction = WaterRefraction::RayTraced` (default `Screen`)
  traces what a water with an end shows of its floor where the device traces rays (the native Metal backend;
  elsewhere the frame's image, named in `Renderer::fallbacks`), so steps and walls that the deck hides from the
  camera show whole. A few milliseconds of a 1080p frame on an M4 Pro; `stats().waterFloorTraced` says when it ran.
- **Wakes.** With `RenderSettings::waterWakes` up to 16 nearby bodies share a 128 m square centred
  32 m ahead of the camera by default. For a single planing hull the centre shifts up to 32 m
  astern between 1 and 4 m/s forward speed. Since 0.43.0 a square of 768 m around it keeps the foam and the pale
  water of the tracks. Set `WakeDesc::foam` and `WakeDesc::planing` on creation. `planing` takes effect from a speed of
  0.45 times the root of 9.81 times the hull's length, whole at 1. Give `WakeDesc::draft` the depth of the keel: the
  hull presses that much water aside.
  Call `Scene::setWakeWithLoads(id, position, forwardXz, speed, bowContact, chineLoads)` each frame
  for independent port and starboard foam loads (0 dry, 1 nominal, up to 1.5 on impact).
  On engine versions with `WakePropellers`, the optional final argument supplies `port`
  and `starboard` surface outlets in world XZ metres, downstream `direction`, `thrust`
  per side (0–1 after immersion) and plume `radius` in metres. A single screw uses port and zero
  starboard thrust. Reverse the direction for astern thrust. This writes height, foam
  and air even before the hull moves. Omit the argument for the generic stern wash.
  For submerged jets, supply the downstream rotors' XZ positions instead, their
  world heights in `rotorY` and a positive horizontal `run` in metres to the boil.
  Since 0.35.0 set `WakePropellers::lift` (0–1, default 1) lower for a jet that the game draws as a body of
  its own, so that no mound of water covers it. `WakePropellers::foam` (default 1) says how white the
  wash is: about 2.6 for a pump's jet, 4 for a small outboard behind a slow boat, whose track is then one
  band that stays in the water and thins out astern. Behind a planing hull call
  `Scene::setWakeTransom(id, WakeTransom{edge, halfWidth, depth})` each frame with the transom's lower edge
  (world XZ, metres under the sea at the keel, 0 while the stern flies): at speed the drawn water dips there in a V,
  clear and smooth, and closes 0.61 times the root of the beam over gravity later into a ridge and two crests.
  Put what lies on the drawn water `Scene::wakeHollow(xz)` metres lower. Physics ignores the hollow.
  Keep airborne spray separate. Check takeoff, reverse and decay after stopping.
- **Blows on the water.** `Scene::strikeWater(WaterStrike{position, along, halfLength, halfWidth, depth, foam, rise})` strikes
  the sea once: a pit with a ring that runs out in the wake map, and torn foam that comes up over `rise` seconds. `depth` 0
  leaves foam alone. It needs
  no wake, only `RenderSettings::waterWakes`. Check `RenderStats::waterStrikes`. For a boat step one
  `quench::HullSlam` (`quench/physics/HullSlam.h`) per hull and physics tick with
  `HullSlam::Hull{centre, length, beam, draft, deadrise}`, the `BoatDynamics::Motion` and the water at a point. Its two
  `Impact`s (port, starboard) give `count` (a new number is a new blow), `running`, `age`, `speed` in m/s, `volume` in
  m³ pushed aside, `place` and `halfLength`. It applies no force. Calm running reports nothing. Call `reset()` after a
  teleport. The water in the air is the game's to draw.
- **Bow spray.** With `quench/render/BowSpray.h`, register `render::BowSpray::addSurface(renderer)`
  once and call `spray.create(scene, surface)` per hull. Choose `BowSprayProfile::Runabout`,
  `Planing` or `Displacement` for 6.4, 14.6 or 40 m reference hulls. Pass matching `scale`
  (beam, height, length) to `BowSpray::wakeDesc` for `Scene::addWake` and to `BowSprayInput`.
  Each frame call `spray.update(scene, input, sampleHeight)` with a rigid waterline pose
  (−Z forward), signed m/s, elapsed seconds, density and wakes enabled. Sample absolute Y at
  world XZ. Feed its two loads to `setWakeWithLoads`, then call `spray.finishFrame(scene, submerged)`
  after moving the camera. Set `jumped` after teleport. Use `reset(scene)` on hull switches
  and `remove(scene)` to retire the effect. Check `sheets()` and `drops(scene)` during turns,
  after disabling wakes and underwater.
- **Dry cockpit.** From 0.24.7, fill `WaterDesc::dryHull` with one `water::DryHull` before
  `Scene::setWater` each frame. Its rigid transform follows the interpolated visual pose with
  pitch and roll, centred on the interior, X across, Y up, Z aft. Give half length and half height
  in metres and five `halfWidths` evenly spaced from bow to stern. For a vee add `keelWidths` at the
  bottom and `veeHeight` (after 0.45.1), over which the sides open. Add up to four pairs of
  `DryHull::Shelf` in `shelves` for raised decks or steps. In metres from that same centre, each runs
  from `bow` to `stern` and from `bottom` to the top of the cut. The strip spans `inner` to `outer` on
  both sides (zero inner spans the centreline, zero outer disables it). `innerSlope` moves the inner
  edge out by that many metres per metre aft from `bow`. Keep the cut inside the skin. Check beneath
  the steps and between them in turns and on crests. Reset the hull to `{}` when switching boats.
  This clips water and the underwater lens. CPU queries, buoyancy and wakes stay unchanged.
- **Buoyancy** floats the bodies a game adds, by the shape's volume and the body's mass (`BodyDesc::buoyancy = 0`),
  or by a factor the game names (2 floats half under). Give a hull a `footprint` of about half its length and some
  damping of its own (the water's drag is quadratic and leaves a slow bobbing). Thrust, keel and rudder are the
  game's forces. `submerged(body)` says how much of it is under water.
- **Water that varies across a scene.** In engines with `WaterLook::patches`, set up to six overlapping
  ellipses, e.g. `m_sea.look.patches[0] = {{120, -40}, {350, 240}, {.05f, .01f, .06f}, {.01f, .02f, .005f}};`.
  Each `water::WaterPatch` gives its centre and `radii` along world xz in metres. The last two vectors add
  RGB absorption and backscatter per metre. `WaterLook::opticalMap` packs active patches for the shader.
  Leave radii zero to disable a patch. Query `m_sea.look.at(xz)` for the local coefficients in the first
  three channels. Set the patch once per place and keep its centre fixed when the eye moves. Check two
  columns together from sea level and from the air. Include a submerged view and a change of weather.
  Waves and buoyancy are independent of this map. Negative values make a place clearer than around it.
- **Water that turns blue offshore.** `look.deepAbsorption` and `look.deepScattering` are the shares left over a deep bed, e.g.
  `{1.f, .62f, .50f}` and `{.16f, .22f, .36f}`, from `look.clearDepths.x` to `.y` metres. Mark the bed with
  `waterBed`, also far tiles. Pass the depth to `look.at(xz, depth)` for effects that need the local water. `look.clears()`
  says whether it is on. A shader that calls `quenchWaterAt` passes the depth as its last argument.
- **A pond or a lake**: `WaterDesc::centre` and `halfExtent`; the edge is a straight cut that should lie in the
  banks, which are its bed. `desc.contains(xz)` before floating something. One water per scene.
- **Under water** needs nothing: when the camera goes under the surface the frame shows the water's fog, the
  caustics on the bed and the sky in a disc overhead. A game that limits its camera decides whether it may dive.
- `stats().waterBedInstances`, `waterBedLayers`, `waterWash` (how high the water runs up a shore in its washes, m),
  `waterReflectionSteps`, `waterCaustics`, `waterWakes`, `waterWakeMap` and `waterUnder` say what ran.
- Not there: rivers, a current in the picture, two waters in a scene (a sea and a lake), waves that break, a splash
  when a body falls in, or waves as geometry in the acceleration structures.
  `docs/water.md`, "Limitations"; the demo's Water section (`examples/demo/sections/WaterSection.cpp`).

### Composable boats

Link `quench_physics` and include `<quench/physics/BoatDynamics.h>`. Keep
a `quench::BoatDynamics` per boat. Set `mass` in kg. Put one `Hull` per
displacement centre in `hulls`, each keel or rudder as a `Foil` in `foils`,
and each `Sail` in `sails`. Each `Drive` in `drives` selects
`Propulsion::Propeller` or `Propulsion::Waterjet`. Local stations use metres from the centre of mass,
X starboard, Y up, bow along negative Z. Set mass to the rigid body mass.

Call `step` once per fixed tick with `Motion` (world pose and velocities), `Control`,
downwind velocity and a `Buoyancy::Water` sampler. Return the current in its `velocity` and, in `velocity.y`,
how fast the surface rises at that place (two frames' `water::Surface` heights over the time between them), or a
fast hull cuts the crests instead of climbing them. Apply the force and torque from
`Loads` at the centre of mass before integration. Skip the regular
buoyancy pass for that hull. The sails and auxiliary have separate controls.
Use `Control::canvas` for area, `Control::sheetLimit` for maximum sheet angle
and `Drive::command` for signed throttle. Set `Drive::idle` (about .16) on a waterjet that should steer with the
throttle released, and `Drive::gateSteers` where the reverse bucket turns with the nozzle: the stern then follows the
helm astern, instead of the bow. A hull without a `Foil` can wander at low speed: give a jet boat a small fixed one
under the stern. At low speed the hull resists a turn in proportion to its way, so keep a body's constant angular
damping out of the yaw there. Where available, `Drive::exitSpeed` (m/s) and
`Drive::massFlow` (kg/s) drive nozzle effects before the reverse bucket redirects the flow.
Set `Control::balance` to the transverse
weight shift in metres for crew hiking or leaning. Check both tacks, a dead run, zero
wind, a dry intake and reverse. See `docs/water.md`, Boat dynamics.

## Physics

```cpp
#include <quench/physics/PhysicsWorld.h>

#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <glm/gtc/quaternion.hpp> // glm::quat, glm::slerp, glm::mat4_cast

struct Pose {
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
};

// members
std::unique_ptr<PhysicsWorld> m_world;
JPH::BodyID m_body;
Pose m_previous{.position = {0.0f, 4.0f, 0.0f}}, m_current = m_previous;

// init
m_world = std::make_unique<PhysicsWorld>(&app.jobs());
JPH::BodyInterface& bodies = m_world->bodies();
bodies.CreateAndAddBody(JPH::BodyCreationSettings(new JPH::BoxShape(JPH::Vec3(10.0f, 0.5f, 10.0f)),
                                                  JPH::RVec3(0.0f, -0.5f, 0.0f), JPH::Quat::sIdentity(),
                                                  JPH::EMotionType::Static, PhysicsLayers::kStatic),
                        JPH::EActivation::DontActivate);
m_body = bodies.CreateAndAddBody(JPH::BodyCreationSettings(new JPH::BoxShape(JPH::Vec3::sReplicate(0.5f)),
                                                           JPH::RVec3(0.0f, 4.0f, 0.0f), JPH::Quat::sIdentity(),
                                                           JPH::EMotionType::Dynamic, PhysicsLayers::kMoving),
                                 JPH::EActivation::Activate);
m_world->optimizeBroadPhase();

// fixedStep
m_previous = m_current;
m_world->step(float(dt));
JPH::RVec3 p;
JPH::Quat q;
m_world->bodies().GetPositionAndRotation(m_body, p, q);
m_current = {glm::vec3(p.GetX(), p.GetY(), p.GetZ()), glm::quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ())};

// update: between the last two ticks
const float alpha = float(app.alpha());
const glm::vec3 position = glm::mix(m_previous.position, m_current.position, alpha);
const glm::quat rotation = glm::slerp(m_previous.rotation, m_current.rotation, alpha);
m_scene->setTransform(m_box, glm::translate(glm::mat4(1.0f), position) * glm::mat4_cast(rotation));
```

Changes from one-frame input (a jump on `pressed`) are queued in `update` and applied to the bodies in the next
`fixedStep` (`JPH::BodyInterface::SetLinearVelocity`, `JPH::BodyInterface::AddImpulse`).

`examples/demo/sections/PhysicsSection.cpp` has the whole loop (stacks, impulses, removal). Destroy the world in
`shutdown` or with the game; the job system outlives the game.

## Audio

```cpp
#include <quench/audio/AudioSystem.h>

assets::AssetRef<audio::SoundAsset> m_thud; // member: released before the app's audio system goes

// init
audio::AudioSystem& a = app.audio();
m_thud = a.load("sounds/thud.wav"); // decoded on a job

// update, when something lands
a.play(m_thud, {.bus = a.bus("effects"), .volume = 0.8f, .spatial = true,
                .emitter = {.position = position}});
a.setListener({.position = cameraPosition, .forward = cameraForward});
```

`play(path)` loads and plays in one call; a one-shot whose sound is still loading starts when it is ready (dropped
after `AudioSettings::maxStartDelay`). Music streams: `a.playMusic("music/theme.ogg", {.crossfade = 2.0f})`. The
buses come from `AppDesc::audio.buses` (default `music`, `effects`, `ui` under the master bus).

## Input and ImGui

```cpp
#include <quench/app/Input.h>
#include <imgui.h>

using app::Binding;
using app::GamepadButton;
// init
m_jump = app.input().addAction("jump", {*Binding::key("Space"), Binding::gamepad(GamepadButton::South)});
// update (one-frame states belong here, not in fixedStep)
if (app.input().pressed(m_jump)) m_jumpQueued = true;
// ui
const app::WindowRect safe = app.safeArea();
ImGui::SetNextWindowPos(ImVec2(float(safe.x) + 12.0f, float(safe.y) + 12.0f), ImGuiCond_FirstUseEver);
ImGui::Begin(QUENCH_GAME_NAME, nullptr, ImGuiWindowFlags_AlwaysAutoResize);
if (!app.deterministic()) ImGui::Text("%.1f fps", app.stats().fps);
ImGui::End();
```

While ImGui wants the keyboard or the mouse, key and mouse bindings read as up. The scenario value `action:jump` is
the action's value.

## Animation

Link `quench_animation`. The game owns the system (it registers the skeleton, clip and graph asset types on the
app's asset manager):

```cpp
#include <quench/animation/AnimationSystem.h>

std::optional<animation::AnimationSystem> m_animation; // member, before the AssetRefs it hands out
m_animation.emplace(app.assets(), app.jobs());          // init
m_animation->update(frameDt);                           // Game::update, after setting parameters
```

Characters, graphs, skins, root motion, IK and blend shapes: `docs/animation.md`, "Use";
`examples/demo/sections/AnimationSection.cpp`.

## Navigation

Link `quench_navigation`. The mesh is built on the app's jobs, tile by tile across frames; crowds and queries keep a
reference to it:

```cpp
#include <quench/navigation/Crowd.h>
#include <quench/navigation/NavMesh.h>
#include <quench/navigation/NavQuery.h>

// members, in this order (destroyed in reverse): the mesh, then what uses it
std::optional<navigation::NavMesh> m_navMesh;
std::optional<navigation::Crowd> m_crowd;

// init: the level's walkable triangles (counter-clockwise from above), area types with costs, links
navigation::Geometry level = levelTriangles();               // vertices, indices, an area id per triangle
level.boxes.push_back({.min = {-3, -0.5f, 2}, .max = {4, 0.5f, 7}, .area = 1}); // mud
level.links.push_back({.start = {-6.5f, 2.4f, -3.8f}, .end = {-6.5f, 0, -1.6f}, .id = 1}); // a jump down
navigation::BuildSettings settings;
settings.agent = {.radius = 0.35f, .height = 1.8f, .maxClimb = 0.4f, .maxSlope = 45};
settings.areas = {{"ground", 1.0f}, {"mud", 5.0f}};
Result<navigation::NavMesh> mesh = navigation::NavMesh::build(std::move(level), settings, app.jobs());
if (!mesh) return false; // mesh.error() says why
m_navMesh.emplace(std::move(*mesh));
m_crowd.emplace(*m_navMesh);
m_guard = *m_crowd->addAgent({0, 0, 5}, {.radius = 0.35f, .maxSpeed = 2.0f});
m_crowd->setTarget(m_guard, {8, 0, 7});

// Game::update, every frame: adds finished tiles and starts queued builds; never waits
m_navMesh->update();
// Game::fixedStep
m_crowd->update(float(dt));
for (const navigation::CrowdEvent& e : m_crowd->events())
    if (e.type == navigation::CrowdEvent::Type::LinkStarted) startJump(e.agent, e.start, e.end); // e.link: Link::id
```

An agent placed before its tiles are in is `AgentMove::Lost` and stands until they are. Moving crates and doors are
obstacles (`addObstacle`, `setObstacle`, `removeObstacle`: only their tiles are rebuilt); paths, raycasts and random
points come from a `navigation::NavQuery` (one per thread); `navigation::DebugGeometry` draws the mesh, paths and
agents with any renderer. A level cooked ahead (`NAVMESHES` in `quench_cook_assets()`, a `.json` of model files and
settings, `docs/assets.md`) loads as an asset:

```cpp
#include <quench/navigation/NavMeshAsset.h>

navigation::registerNavMeshAsset(app.assets());                               // init, once
m_levelNav = app.assets().load<navigation::NavMeshAsset>("levels/yard.qnav"); // loads on jobs
if (!m_navMesh && m_levelNav->data())                                         // a later frame
    if (Result<navigation::NavMesh> mesh = navigation::NavMesh::create(m_levelNav->data(), app.jobs()))
        m_navMesh.emplace(std::move(*mesh));
```

`docs/navigation.md`; `examples/demo/sections/NavigationSection.cpp` (two groups, links, obstacles, debug lines).

## Microphone

Push to talk: hold a key, speak, release; the recording goes to a speech-to-text service as a 16 kHz mono WAV.

```cpp
#include <quench/audio/Microphone.h>

void update(App& app, double) override {
    audio::Microphone& mic = app.microphone();
    if (input.pressed(m_talk)) {
        if (mic.permission() == audio::MicPermission::NotAsked) mic.requestPermission(); // the prompt, once
        else if (Result<void> r = mic.start({.sampleRate = 16000, .maxSeconds = 15.0}); !r) m_hint = r.error();
    }
    if (input.released(m_talk)) mic.stop();
    if (std::optional<audio::MicRecording> r = mic.takeRecording(); r && r->seconds() > 0.3)
        upload(r->wav()); // fs::Bytes: a WAV file in memory (quench_net's Request::body)
}
void ui(App& app) override {
    const audio::Microphone& mic = app.microphone();
    if (mic.permission() == audio::MicPermission::Denied) ImGui::TextUnformatted("Microphone off in the settings");
    if (mic.active()) ImGui::ProgressBar(std::sqrt(mic.level()), ImVec2(120, 0), "");
}
```

`state()`: `Idle`, `Opening` (the device opens on a job, or the browser waits for a gesture), `Recording`,
`Finished` (by `stop()`, the limit, `limitReached()`, or a lost input, `error()`), `Failed`. `Unknown` permission
(Windows, Linux) may start. A scenario of the game speaks through the fake source:

```
mic_request
until mic_permission == 3 1
mic_feed voice/open_the_door.wav     # a sound asset of the game
mic_start
until mic_seconds >= 1.5 3
mic_stop
expect mic_state == 3                # finished: the game takes it in its next update
```

A unit test of the game's own code makes an `audio::Microphone` (the fake source), calls
`audio::declareMicrophoneUsage("test")`, `setFakePermission(audio::MicPermission::Granted)`, `feed(...)`, and drives
it with `update(dt)`. `docs/audio.md`, "Microphone" (per platform: the prompt, the iOS session, the browser).

## HTTP requests

```cpp
#include <quench/net/Http.h>

net::Client m_net; // member; m_net.update() first thing in Game::update

void ask(const std::string& apiKey, std::string json) {
    net::Request request;
    request.method = "POST";
    request.url = "https://api.example.com/v1/chat/completions";
    request.headers = {{"Authorization", "Bearer " + apiKey}, {"Content-Type", "application/json"}};
    request.setBody(json);
    request.streamBody = true;    // server-sent events, piece by piece
    request.timeoutSeconds = 60.0;
    const Result<net::RequestId> id = m_net.send(std::move(request), {
        .onHeaders = [this](const net::Response& head) { m_streaming = head.status == 200; },
        .onChunk = [this](std::span<const std::uint8_t> chunk) { m_sse.append(chunk.begin(), chunk.end()); },
        .onDone = [this](const net::Response& r) {
            if (!r.ok()) log::warning("game", "assistant: {} ({})", net::errorKindName(r.error), r.message);
        },
    });
    if (!id) log::warning("game", "assistant: {}", id.error()); // a refused URL, no backend on this platform
    else m_request = *id;  // m_net.cancel(m_request) stops it; onDone then gets ErrorKind::Cancelled
}
```

A test of the game's own code against canned answers, with time it moves itself:

```cpp
#include <quench/net/FakeNetwork.h>

net::FakeNetwork fake;
double now = 0.0;
net::Client client(net::ClientDesc{.fake = &fake, .clock = [&] { return now; }});
net::FakeResponse sse;
sse.headers = {{"Content-Type", "text/event-stream"}};
sse.body = {{0.1, "data: {...}\n\n"}, {0.2, "data: [DONE]\n\n"}}; // each piece's delay after the previous one
fake.respond("POST", "https://api.example.com/v1/chat/completions", sse);
// ... send, then now += 0.1; client.update(); ... and check fake.last()->request (its headers and body)
```

`docs/net.md` (the rules, the backends per platform, what is not there).

## Assistant

```cpp
#include <quench/assistant/Assistant.h>

assistant::Assistant m_assistant; // member; m_assistant.update() once a frame in Game::update

void initAssistant(const std::string& playerKey) {
    m_assistant.settings() = assistant::openRouterPreset(); // or openAiPreset(), localPreset("http://localhost:8080/v1")
    m_assistant.settings().apiKey = playerKey;              // memory only: never in a save or a log line
    m_assistant.setSystemPrompt("You are the station's assistant. Use the tools. Answer in one short sentence.");
    m_assistant.setStateSummary([this] { return colonySummary(); }); // once per turn, before the player's words
    (void)m_assistant.tools().add({.name = "get_power",
                                   .description = "The colony's power balance in kW.",
                                   .annotations = {.readOnly = true},
                                   .handler = [this](const json::Value&) {
                                       return assistant::ToolResult::ok(json::parse(powerJson()).value());
                                   }});
    (void)m_assistant.tools().add(
        {.name = "order_collect",
         .description = "Send a walker to collect an energy cell by its id.",
         .inputSchema = json::parse(R"({"type":"object","properties":{"unit":{"type":"string"},)"
                                    R"("item":{"type":"string"}},"required":["unit","item"]})")
                            .value(),
         .handler = [this](const json::Value& a) {
             if (!hasUnit(a["unit"].string)) return assistant::ToolResult::error("no such walker; walkers: 1, 2");
             return assistant::ToolResult::ok(collect(a["unit"].string, a["item"].string));
         }});
}

void onTyped(std::string text) {
    if (Result<void> r = m_assistant.ask(std::move(text)); !r) showError(r.error()); // busy, not configured
}
void onRecording(const audio::MicRecording& recording) {
    (void)m_assistant.askByVoice(recording.wav()); // transcribe, the turn, speech
}
// A turn the game starts: the model reads "Game event (not the player): Rover 2 arrived at E7" (setEventHeading to
// rename it), may answer or act, at most 2 rounds and 1 call of a tool not marked readOnly (more are refused to it).
void onRoverArrived(const std::string& rover, const std::string& cell) {
    if (m_assistant.busy()) { m_pendingEvents.push_back(rover + " arrived at " + cell + "."); return; } // queue it
    (void)m_assistant.ask(rover + " arrived at " + cell + ".",
                          {.speak = true, .source = assistant::InputSource::Event, .maxRounds = 2, .maxActions = 1});
}
// The history: m_assistant.limits().historyTokens (6000 estimated tokens, 3 characters each), the oldest turns first;
// event turns 3 turns old keep only their first line and answer. stats().usage.cachedTokens: the provider's cache;
// settings().cacheMarker = true for Anthropic's models (they cache only from a marker).
// settings().maxTokens is sent as settings().maxTokensField (the OpenAI preset: max_completion_tokens) and
// settings().reasoningEffort as reasoning_effort (the OpenAI preset: "none", so gpt-6-luna takes the tools; a model
// that does not know it gets the round again without it). Failure messages, events and the engine's log lines have
// key material scrubbed ("<key>"); assistant::redact(text, key) does the same for the game's own lines.
// Each frame: m_assistant.state() (assistant::stateName), toolName(), partialText(), answer(), failure().message;
// takeSpeech() once it is ready: mono float samples at their sampleRate, for a game-generated source.
```

Tests of the game's tools and prompts against canned answers: `assistant::Assistant a({.fake = &fake, .clock =
[&] { return now; }})` and `fake.respond("POST", ".../chat/completions", ...)` with server-sent events as in "HTTP
requests" above; `tests/assistant/Rig.h` in the engine builds such answers (`tests/assistant/EventTests.cpp`: event turns, the caps,
the budget). `docs/assistant.md` (settings, the turn and its states, event turns, the history, caching, errors,
privacy, what is not there).

## Live session

A spoken conversation that runs all the time (OpenAI's GPT-Live; the player's own OpenAI key), with the same tools:

```cpp
#include <quench/assistant/Live.h>
#include <quench/audio/VoiceStream.h>

assistant::LiveSession m_live;  // members
std::shared_ptr<audio::VoiceStream> m_voice = std::make_shared<audio::VoiceStream>();
std::vector<float> m_buf;

void startLive(app::App& app, const std::string& playerKey) {
    m_live.settings().apiKey = playerKey; // memory only
    m_live.settings().instructions = "You are the station's computer. Speak briefly. Speak English unless asked.";
    m_live.settings().backendInstructions = "Operate the station through its tools; check get_power first.";
    (void)m_live.tools().add(getPowerTool());   // assistant::Tool, as above
    (void)m_live.tools().add(orderCollectTool());
    m_live.setStateSummary([this] { return colonySummary(); });
    app.audio().playGenerator(m_voice, {.bus = app.audio().bus("voice")});
    (void)app.microphone().start({.sampleRate = 24000, .stream = true});
    if (Result<void> r = m_live.start(); !r) showError(r.error());
}

void updateLive(app::App& app) { // each frame in Game::update
    m_buf.clear(); app.microphone().takeStream(m_buf); m_live.sendAudio(m_buf);
    m_live.update();
    m_buf.clear(); m_live.takeAudio(m_buf); m_voice->push(m_buf);
    m_live.setPlaybackActive(m_voice->audible()); // the uplink gate on loudspeakers, the idle timer
    for (const assistant::LiveEvent& e : m_live.takeEvents())
        if (e.kind == assistant::LiveEventKind::OutputTranscript) captions.append(e.text);
}
// The game's own events: m_live.appendCommentary("Rover 2 has arrived."); appendThinking() for silent facts.
```

It bills every open second (0.05 US dollars a minute, silence included) and closes itself after
`settings().idleSeconds` without speech (`start()` again resumes with the text history); show the player when it
is open. `settings().uplinkGate = false` with headphones lets the player interrupt. Tests:
`assistant::LiveDesc{.fake = &server, .clock = ...}` with a `net::FakeWebSocketServer` that answers `session.start`
(`tests/assistant/LiveTests.cpp` in the engine). `docs/live.md`.

## Jobs

```cpp
Job m_bake; // member
m_bake = app.jobs().run([this] { bakeNavigation(); }, JobPriority::Low); // starts now
if (m_bake.valid() && m_bake.done()) useNavigation();                   // a later frame
app.jobs().parallelFor(count, 64, [&](std::uint32_t begin, std::uint32_t end) { work(begin, end); });
```

`parallelFor` returns a `Job`; `app.jobs().wait(job)` runs queued jobs on the main thread meanwhile, so it suits
work this frame needs, not loads. With `--worker-threads 0` every job runs on the main thread: check the game
still works so.

## Heat

The thermal reaction is opt-in (the template turns it on with `"adapt_to_heat": true` in its settings). The defaults:
nothing at fair; 60 Hz and 0.8 of the render scale from serious on; 30 Hz, 0.6 and `reduceEffects()` at critical;
lifted after 60 s at a lower state. The App applies the frame rate; the game applies the rest to what the renderer
gets, never to the player's settings:

```cpp
#include <quench/app/ThermalGovernor.h> // also through App.h

// init, or when the player turns the setting on (disable() lifts every limit at once)
app.thermalGovernor().enable({.serious = {.maxFrameRate = 60.0, .renderScaleFactor = 0.75f}});
// update: the player's settings stay as they are; the renderer gets the reduced copy
render::RenderSettings s = m_playerSettings;
const app::ThermalGovernor& heat = app.thermalGovernor();
s.renderScale = std::max(heat.renderScale(s.renderScale), 0.25f);
if (heat.reduceEffects()) s.reflections = render::Reflections::Sky;
m_renderer->setSettings(s);
```

Checks without a hot device: `--thermal-state serious`, or in a scenario `thermal_state serious` (`thermal_state
system` gives it back), then `expect thermal_reaction == 2` and `expect frame_rate_limit == 60`.

## Slow devices

`app.mobile()` says the game runs on a phone or tablet (iOS, Android, a browser on one; `--mobile` makes it true on
a desktop, for checks). The reaction to late frames is opt-in and works everywhere, also in a browser, which has
no thermal state:

```cpp
#include <quench/app/LoadGovernor.h> // also through App.h

// init: lighter defaults on a phone, and the reaction for devices that still do not keep up
if (app.mobile()) {
    m_playerSettings.renderScale = 0.67f;
    app.setMaxFrameRate(60.0); // heat
}
app.loadGovernor().enable(); // LoadGovernorDesc: .frameRate (0: the limit in effect, else the display's), .minScale
// update: the factor goes into what the renderer gets
render::RenderSettings s = m_playerSettings;
s.renderScale = std::max(app.loadGovernor().renderScale(s.renderScale), 0.25f);
if (!(s == m_renderer->settings())) m_renderer->setSettings(s);
```

A window of a second with a quarter of its frames late (more than 1.25 intervals) takes a step down (x0.85, two
steps when far off, to x0.5); 10 s without one bring a step back up, later after tries that failed. It holds while
the main thread alone makes the frames late. Offscreen and scripted frames feed it nothing: a scenario fakes them,
`frame_load 30` (every frame counts as 30 ms; `frame_load 40 36`: 36 ms of it on the main thread; `frame_load
system` ends it), then `until load_scale < 1 5` and the game's own value for its render scale. Measure what a
frame costs before choosing the lighter defaults (`perf_begin`, `--gpu-pass-timing` on the native Metal backend,
`--frame-size` for the phone's frame): the main pass's light per pixel is usually the largest part.

**A big window.** A Retina window holds several times the pixels of 1080p, and a frame with ray tracing costs about in
proportion. Draw it at a `renderScale` below 1 with `RenderSettings::upscaling = render::Upscaling::Temporal`
(`device.caps().temporalUpscaling`: MetalFX on the native Metal backend; elsewhere the image is stretched). The game's
own `PassStage::PostHdr` passes then get the image at the window's size and no `PassContext::depth`: read
`PassContext::renderDepth`, the depth at the size it was drawn at, by uv.

**The texture filter is the game's choice.** Put it into the graphics menu: `RenderSettings::textureFilter`
(`render::TextureFilter::Bilinear`, `Trilinear`, `Anisotropic`) with `textureAnisotropy` from 1 to 16. The default of 4 blurs a
floor from about 7 m on for someone who stands on it, 16 from about 27 m. With a temporal upscaler set `textureUpscaleBias` as
well, so that it gets the texture detail of the window's size, and pass the window's height to `SceneAssets::fitTextures()`.
`textureMipBias` adds a bias of your own. Both need `gpu::Caps::samplerLodBias`. `RenderStats::textureAnisotropy` and
`textureMipBias` report the frame's filter. See `docs/render.md`, "Texture filter".

**Gratings that flash from afar.** Louvres, railings and stairs flash as a whole where their spacing nears a pixel, with TAA and
with a temporal upscaler. `RenderSettings::flickerFilter = 1` calms them. See `docs/render.md`, "Flicker filter".

## Profiling

Configure the game with the engine's Tracy client (a preset of its own, as the engine's `profile`: Release with
`"QUENCH_TRACY": "ON"`); the build also gets `tracy-capture` and `tracy-csvexport` in its build directory. Zones in
the game's code:

```cpp
#include <quench/core/Profile.h>

void MyGame::fixedStep(quench::app::App& app, double dt) {
    QUENCH_PROFILE_ZONE("game.fixed_step");                // to the end of the scope; a literal name
    {
        QUENCH_PROFILE_ZONE("game.ai");
        updateEnemies(dt);
    }
    QUENCH_PROFILE_PLOT("game.enemies", m_enemies.size()); // a value over time
}
// A name made at run time, text on the zone, a named job:
QUENCH_PROFILE_ZONE_DYNAMIC(level.name);
QUENCH_PROFILE_ZONE_TEXT(path);
m_bake = app.jobs().run("game.bake", [this] { bakeNavigation(); }, JobPriority::Low);
```

Without `QUENCH_TRACY` the macros are nothing and their arguments are not evaluated: no work for the profile alone
inside them. Record an offscreen scenario and get the zones per perf region (the script is in the engine's
checkout: the local override's path, or `build/<preset>/_deps/quench-src`):

```sh
python3 <engine>/tools/tracy_capture.py --build-dir build/profile --output build/profile/tracy/run -- \
    build/profile/my_game --script scenarios/perf.txt --audio-device null
```

It writes `run.tracy` and `run_zones.csv` (count and time per frame, mean, p50, p99 and self time per zone) and
prints the top zones; `--expect game.ai` fails the run without that zone. The user opens `run.tracy` in Tracy's
GUI (0.15.0 or newer); agents never start the GUI.

## Scenario checks, captures and golden images

A scenario (`scenarios/frame.txt`):

```scenario
# The box falls, Space lifts it again; the landing plays a sound; the crate model loads; the frame is captured.
until box_y < 0.55 3
expect box_y > 0.45
until audio_played >= 1 1
until crate_ready == 1 2
mark box_y
tap Space
wait 0.1
expect d_box_y > 0.5
capture frame.png
quit
```

`box_y` and `crate_ready` come from `Game::scenarioValue` (`m_crate.ready() ? 1.0 : 0.0`): wait for what loads
before capturing it. `until NAME OP VALUE TIMEOUT` waits up to TIMEOUT seconds of app time. `audio_measure 0.3`
measures the newest 0.3 s of the mix and sets `audio_rms`, `audio_peak`, `audio_freq` (the strongest frequency) for
`expect`; the mix is real in offscreen runs, only not played.

The tests (`CMakeLists.txt`, inside the template's `if(NOT CMAKE_CROSSCOMPILING)`):

```cmake
set(capture_dir ${CMAKE_CURRENT_BINARY_DIR}/captures)
add_test(NAME frame COMMAND my_game --window 640x360 --frame-size 1280x720 --user-dir ${capture_dir}
         --script ${CMAKE_CURRENT_SOURCE_DIR}/scenarios/frame.txt)
set_tests_properties(frame PROPERTIES FAIL_REGULAR_EXPRESSION "FAIL line" FIXTURES_SETUP frame_capture)

# The engine's image compare tool, built in the game: mean channel difference at most 0.5, at most 0.1% of the
# pixels off by more than 16 (flags change both); exit code 1 when the images differ, 2 when one cannot be read.
add_executable(my_game_image_compare ${quench_SOURCE_DIR}/tools/imagecompare/ImageCompare.cpp)
target_link_libraries(my_game_image_compare PRIVATE SDL3::SDL3-static)
add_test(NAME frame_golden COMMAND my_game_image_compare ${capture_dir}/frame.png
         ${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/metal/frame.png --diff ${capture_dir}/frame_diff.png)
set_tests_properties(frame_golden PROPERTIES FIXTURES_REQUIRED frame_capture)
```

The first time, run the `frame` test, look at `build/<preset>/captures/frame.png`, and copy it to
`tests/golden/metal/frame.png` if it is right. Captures are SDR PNGs with ImGui; `--frame-size` fixes their size.
A one-off capture without a script: `my_game --capture /tmp/frame.png --capture-at 2 --quit-after 2`.

## iOS

```sh
cmake --preset host-tools && cmake --build --preset host-tools    # macOS quench_shaderc and quench_cook
cmake --preset ios-sim-release && cmake --build --preset ios-sim-release
xcrun simctl boot "iPhone 18 Pro Max"                               # boots without the Simulator app's window
xcrun simctl install booted build/ios-sim-release/my_game.app
xcrun simctl launch --console --terminate-running-process booted com.example.my-game \
    --capture /tmp/my_game.png --capture-at 2 --quit-after 2.5 --no-audio
cmake --preset ios-xcode -DQUENCH_IOS_TEAM=<team id>               # device: Xcode project, Automatic signing
```

In the Simulator host paths work for `--capture` and `--script`. Device builds, `devicectl` installs and launches,
bundle id suffixes and the user directory on the phone: `docs/app.md`, "iOS runs". Ask the user before using their
phone, and ask them to check what is on its screen.

## Web

Experimental; needs Homebrew's `emscripten`, and for the check Node.js 22 or newer and Google Chrome.

```sh
cmake --preset host-tools && cmake --build --preset host-tools    # macOS quench_shaderc and quench_cook
emcmake cmake --preset web && cmake --build --preset web          # build/web/my_game.html, .js, .wasm, .data
python3 -m http.server 8000 --bind 127.0.0.1 --directory build/web
# open http://127.0.0.1:8000/my_game.html in a browser with WebGPU; flags in the query string, separated by '&':
#   my_game.html?--frame-size&1280x720
# A scenario in headless Chrome (no window): the engine's script serves build/web at / and the game at /repo/
node <engine>/tools/web_check.mjs --build build/web --repo . --page my_game.html --out build/web/check -- \
    --script /repo/scenarios/smoke.txt
```

`web_check.mjs` adds `--offscreen` (in a browser not the default for scripted runs), prints the log, saves it and
the captures of the user directory into `--out`, and exits with 1 when a check failed or WebGPU reported an error;
`--golden DIR --compare TOOL` (the image compare tool of the section above) compares the captures with golden
images of the same names, and
`--onscreen` with a `--quit-after` runs the page as a person's browser would. `<engine>` is the engine checkout
(`FETCHCONTENT_SOURCE_DIR_QUENCH`, or `build/<preset>/_deps/quench-src`).

**The loading screen** shows the download and the pipelines the browser compiles, and goes with the first frame. Hold
it while models load (other platforms ignore the call):

```cpp
app.setLoading(true);                          // in init
app.setLoading(!m_boat.ready());               // in render, until the first view is complete
```

On other platforms a loading screen is the game's own. Pipelines can take much of a cold start there: put their
compiles on a worker with a `gpu::Device::CompileRunner` and draw frames while they run (not with shader hot reload).

```cpp
device.setCompileRunner([&](const std::function<void()>& compile) { // on the thread that creates a pipeline
    if (app.jobs().workerCount() == 0) return compile(); // nobody else would run it
    const Job job = app.jobs().run("pipeline", compile, JobPriority::High);
    while (!job.done()) drawLoadingFrame();    // the game's: a command buffer, a pass, its submit
});
// ... create the renderer and the surfaces, load the scene ...
device.setCompileRunner({});                   // in place again
```

A page of the game's own (`WEB_PAGE web/page.html` in `quench_add_game()`) starts from a copy of the engine's
`cmake/shell.web.html`. It needs a canvas with the id `canvas` and this at the end of its body:

```html
<script>
var quenchPage = {                             // every member is optional
    pipelines: 121,                            // about how many come before the first frame (see the page's log)
    loading: function (stage, done, total) {}, // 'download' (bytes), 'shaders' (pipelines), then 'start'
    ready: function () {},                     // the first frame is there: hide the cover
    stopped: function (reason, detail) {}      // 'webgpu', 'download', 'error' with a message, 'ended' with the code
};
</script>
<script>
@QUENCH_WEB_SCRIPT@
</script>
{{{ SCRIPT }}}
```

Keep the cover `position: absolute`: Safari tints its bars with a fixed element along the edges and keeps that colour.
Engine `docs/app.md`, "The loading screen".

**Publishing.** `python3 <engine>/tools/package_web.py --build build/web --name my_game --out dist/web` writes the page
(`--page index.html` renames it), the script, `my_game.code`, `my_game.pack` and `my_game.assets/`. Check the packed page
with `web_check.mjs --build dist/web --page my_game.html --onscreen --out build/web/packed -- --quit-after 5`.

Deferred assets (`DEFERRED_ASSETS` above; engine `docs/assets.md`, "Deferred assets"): the web build copies them to
`build/web/my_game.assets/`, which `web_check.mjs` serves beside the page and a site must publish with it. The game
asks for them and looks at them through `quench::fs`:

```cpp
// At startup, in the order they are wanted (the highest priority first; at most two downloads at a time):
quench::fs::requestAsset("music/menu.mp3", 10);
quench::fs::requestAsset("music/level1.mp3", 5);
// Each frame, before using one (Present on the desktop and iOS at once; nothing waits):
if (quench::fs::assetState("music/menu.mp3") == quench::fs::AssetState::Present) startMenuMusic();
```

A scenario sees them with `asset_state:PATH` (0 missing, 1 present, 2 deferred, 3 fetching, 4 failed) and
`asset_size:PATH`, and asks with `asset_request PATH [PRIORITY]`; `web_check.mjs --not-found PATH` answers a file
with 404 to check the failure path.

### Four-stroke engine audio

`<quench/audio/EngineSynth.h>` defines `audio::EngineSynth` (`EngineSynth`), a mono `Generator`.
Choose `EngineProfile` fields `type` (enum `Type`, `Aircraft` or `Marine`), `cylinders`, propeller
`blades`, `ratedRpm` and a distinct `seed` per motor. Call `setInput` with `EngineInput` on game updates.
Supply crank `rpm`, normalized `load`, shaft `propRpm`, `airSpeed` and `waterSpeed` in m/s, and
`cabin` from 0 outside to 1 inside. The mixer calls `generate` at 48 kHz. See `docs/audio.md`.

`<quench/audio/WaterFlow.h>` provides `WaterFlow` for moving hulls. Give each side a different
seed. Drive `setFlow` with immersed speed in m/s and wave activity (0..1), then call `splash`
once per water entry with strength in [0, 1]. The mixer calls `generate` continuously.

For an `EngineProfile` with counter-rotating propellers use `secondaryBlades` and `ratedPropRpm`.
Set `rpmResponse` in seconds and `washGain` as a linear multiplier for propeller spray and wake.
For marine slip-driven wash, set `EngineProfile::propPitch` in m/turn and pass signed
`propRpm` and axial `waterSpeed` (positive ahead). Set `EngineInput::propImmersion` from
hub depth (0 dry, 1 wet). Use `EngineProfile::wetExhaust` (0..1) for submerged outlets.
Both optional profile controls default to zero.

`EngineProfile::hullResonance` (`hullResonance`, 0..1) emphasizes the marine engine's low
firing orders. Raise `EngineProfile::exhaustPresence` (0..1, default 0) to emphasize
even firing harmonics on a loaded marine engine. `EngineProfile::lowPassHz` filters the
whole engine voice including the propeller wash. Zero keeps default smoothing.
The optional third `WaterFlow` argument `streamGain` reduces sustained
flow and foam while keeping `splash` audible. The fourth argument `sprayGain` (0..1, default 1)
trims splash hiss independently of low impacts and bubbles. Pass `WaterFlow::Texture::Rolling`
as the fifth argument for softer, overlapping ripples. The default is `WaterFlow::Texture::Open`.
Use distinct gains for stern wash and bow flow. A floatplane needs one aircraft motor and a
WaterFlow at each float. Reduce contact to zero in flight and keep the motor running.
For twin drives use separate seeds and sample the water at each hub, including steering.
Test acceleration at rest, coasting, reversing and a dry hub. The Quench demo's
`examples/demo/scenarios/audio_engines.txt` shows how to compare throttle and speed,
trigger an impact, isolate the dry engine and check for clipping or leftover voices.
