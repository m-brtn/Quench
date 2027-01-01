# AGENTS.md

Instructions for coding agents working on Quench. Human-facing documentation is in `README.md` (the front page, for
people who want to make games: what the engine does and where it runs; verification notes, dates and internals go to
`docs/` and the release notes) and `docs/` (index `docs/README.md`). The daily development log is in `devlog/`.

## Project overview

**Current release (2026-12-31) · [0.47.2](docs/releases/v0.47.2.md).** Restores reflections, waves and distant
tree shadows in Live, improves sunlight through glass and reduces trails and uneven lighting during fast turns.
The maintainer requested publication without further checks. The notes list the development runs.

**Previous release (2026-12-30) · [0.47.1](docs/releases/v0.47.1.md).** Fixes water that clears over a deep bed when a game
switches it on under a camera at rest: the shallows had the deep colour too. Released without the full checks at the maintainer's
request. The notes list what ran.

**Earlier release (2026-12-30) · [0.47.0](docs/releases/v0.47.0.md).** Water can clear over a deep bed
(`WaterLook::deepAbsorption`, `deepScattering`, `clearDepths`), so its colour follows the depth up to 6 km away. The game
chooses the texture filter, `RenderSettings::flickerFilter` calms gratings that flash from afar and `WaterLook::windPatches`
draws fields of wind on the open sea. Released without the full checks at the maintainer's request. The notes list what ran.

**Earlier release (2026-12-30) · [0.46.2](docs/releases/v0.46.2.md).** The open sea's filtered image of a shore leans
towards the viewer as the sky's does, so crests no longer show the foot of the shore as bright threads. The path tracer
meets water, clear coat and haze, and with `Upscaling::TemporalDenoised` finishes each frame by itself. The notes list
what ran.

**Earlier release (2026-12-30) · [0.46.1](docs/releases/v0.46.1.md).** Rain and snow streak by the way they move past
the camera, so in fast flight they come at the windscreen. Released without tests at the maintainer's request; the
notes say what was looked at.

**Earlier release (2026-12-30) · [0.46.0](docs/releases/v0.46.0.md).** Use `HullSlam` to detect hard landings
and `Scene::strikeWater` to send a ring of waves across the water. A dry hull can follow a keel and raised decks.
`WaterLook::patches` changes the clarity and colour of local water. Gather steadies the light along narrow seams.

**Earlier release (2026-12-28) · [0.45.1](docs/releases/v0.45.1.md).** Relinking the host tool leaves cooked
assets in place. Bump the relevant revision in `cmake/QuenchCook.cmake` when changing conversion or validation
rules, codec behavior or file formats. Desktop games can stage their assets separately.

**Earlier release (2026-12-28) · [0.45.0](docs/releases/v0.45.0.md).** Clouds are built of thermals and lit as vapour, and
they hide the land behind them. New for games: `Clouds::Relief` (the marched clouds for less), `MaterialDesc::onSurface` for
blended marks on the ground, `weather::Cell::reach` and `shape` for showers with a tower of their own, one flash of
lightning at a time, storm foam in crests and rows. Lamp shadows stay connected under thin casters. Finished music tracks are
freed. The notes list what ran where.

**Earlier release (2026-12-27) · [0.44.0](docs/releases/v0.44.0.md).** Games can vary the weight of highlights
in the exposure meter with `RenderSettings::eyeHighlightWeight`. It helps when looking out of a dark room into
daylight. The default preserves existing exposure. The maintainer requested this release without another test run.
The notes give the measurements made during development.

**Earlier release (2026-12-27) · [0.43.0](docs/releases/v0.43.0.md).** The waves of a wake travel at the speed of their
length, the hollow behind a transom closes as measured behind a model, and the track of foam stays for hundreds of
metres. `WakeDesc::planing` takes effect by the speed over the hull's length. A game started in the terminal of another
app on macOS raises its window, but does not always get the keyboard. Released without tests at the maintainer's request;
the notes list what ran before.

**Earlier release (2026-12-26) · [0.42.0](docs/releases/v0.42.0.md).** Stern waves spread and cross as the wash
settles into the water. Surface shaders can opt into mesh coordinates with `QUENCH_SURFACE_LOCAL`.
`SceneAssets::setInstanceColor` carries colour and custom data to parts that load later. The notes list the
checks completed before the maintainer requested release.

**Earlier release (2026-12-25) · [0.41.1](docs/releases/v0.41.1.md).** Planing hulls of `BoatDynamics` push their transom
through the water when they go astern. New for games: `BoatDynamics::Drive::gateSteers` for a waterjet whose reverse
bucket turns with the nozzle. Released without the full checks at the maintainer's request; the notes list what ran
where.

**Earlier release (2026-12-25) · [0.41.0](docs/releases/v0.41.0.md).** Boats on `BoatDynamics` turn at low speed: the
hold of a hull afloat follows its way through the water. New for games: `BoatDynamics::Drive::idle` keeps a waterjet
steering with the throttle released. Released without the full checks at the maintainer's request; the notes list what
ran where.

**Earlier release (2026-12-25) · [0.40.0](docs/releases/v0.40.0.md).** New for games: `InstanceDesc::rayTraced = false`
keeps an instance out of the ray tracing structures and their memory, for what rays cannot meet as it is drawn. Released
without the full checks at the maintainer's request; the notes list what ran where.

**Earlier release (2026-12-25) · [0.39.0](docs/releases/v0.39.0.md).** New for games: `gpu::Device::setCompileRunner`
hands every pipeline's compile to a function of the game, so that a loading screen can put it on a worker and keep
moving. The notes list what ran where.

**Earlier release (2026-12-24) · [0.38.1](docs/releases/v0.38.1.md).** Ray-traced reflections and the soft shadows of
local lights no longer flicker in a still scene, and `RenderSettings::reflectionRoughness` no longer changes the noise
of smoother surfaces. Released without the full checks at the maintainer's request; the notes list what ran where.

**Earlier release (2026-12-24) · [0.38.0](docs/releases/v0.38.0.md).** Ray tracing on Windows is on by default on
discrete graphics cards (`QUENCH_DXR=0`, `QUENCH_VKRT=0`: off). Direct3D 12 no longer crashes with it, reports GPU time
per pass, and hidden leaves are not shaded where the main pass starts from the prepass's depth. Measured on an NVIDIA
L4. The notes list what ran where.

**Earlier release (2026-12-24) · [0.37.0](docs/releases/v0.37.0.md).** The sea mirrors mountains kilometres away, up to
the sides of the screen, and with `RenderSettings::waterNearReach` also what an aircraft or a boat hides. New for games
with ray-traced sun shadows: `RenderSettings::backlightRange` and `QUENCH_SURFACE_TRACED_SUN`. Released without the
checks at the maintainer's request; the notes list what ran where.

**Earlier release (2026-12-24) · [0.36.0](docs/releases/v0.36.0.md).** Textures by distance:
`SceneAssetsSettings::textureFit` with `SceneAssets::fitTextures()` every frame. Also new for games:
`changeTextureSkipLevels`, `RenderSettings::rayHoldFrames`, `App::setLoading` and `WEB_PAGE` in `quench_add_game()`.
Cooked models use compact vertices. Released without the checks at the maintainer's request; the notes list what ran where.

**Earlier release (2026-12-23) · [0.35.1](docs/releases/v0.35.1.md).** The light of
`IndirectLight::Gather` holds still from frame to frame, and a relocated probe settles in a narrow gap.
Released without the checks at the maintainer's request.

**Earlier release (2026-12-23) · [0.35.0](docs/releases/v0.35.0.md).** `IndirectLight::Gather` lights the frame from a
probe on every 8 x 8 pixels, traced into the ray tracing structures with the probe grid behind them. The
clouds have marched cirrus and altocumulus, twilight and a bright air over the sea. New for games:
`RenderSettings::sunGlare` and `eyeAdaptation`, `MaterialDesc::clearCoat`, `waterLight` and `softness` (spray fades
out in front of what it touches), `Scene::setWakeTransom` and `wakeHollow` (the hollow behind a planing hull),
`WakePropellers::lift` and `foam`, `PassContext::renderDepth` (the scene's depth at its own size below 100% render
scale), `QUENCH_SURFACE_CUT(i)` and `Buoyancy::Water::velocity.y` (how fast the surface rises there, so that a fast
hull rides a wave instead of running through it). Native Metal on the Mac shades passes of up to 4 million pixels in
tiles of 16 x 16. Released without the checks at the maintainer's request: the last full run was on `a57f811`, five
fixes came after it. The notes list what ran where.

**Earlier release (2026-12-21) · [0.34.0](docs/releases/v0.34.0.md).** Set
`RenderSettings::waterReflectionFilter` to filter the scene image on the open sea.
Screen and ray hits share the same direction. Short waves still modulate Fresnel.

**Earlier release (2026-12-21) · [0.33.0](docs/releases/v0.33.0.md).** Screen-space
gather and moving probe volumes support indirect lighting in vehicle interiors.

**Earlier release (2026-12-19) · [0.32.1](docs/releases/v0.32.1.md).** Moving hulls and jets
advance together on each wake step. The water surface filters bow crests across grid rings.

**Earlier release (2026-12-19) · [0.32.0](docs/releases/v0.32.0.md).** Use one
[BoatDynamics](docs/water.md#boat-dynamics) per boat to combine hulls, foils,
sails and drives. Apply its force and torque once per fixed tick. Skip the
separate buoyancy pass on that body. Games decide what happens after a capsize.

**Earlier release (2026-12-19) · [0.31.0](docs/releases/v0.31.0.md).** Use one
[BowSpray](docs/water.md#bow-spray) per moving hull. Supply WakePropellers
to Scene::setWakeWithLoads for individual jets. The Water demo shows the
three profiles at the helm. Game code supplies the running trim.

**Earlier release (2026-12-18) · [0.30.1](docs/releases/v0.30.1.md).** The playable
[Water demo](docs/water.md#demo-and-tests) uses procedural sound on all three boats.
The Moon uses a baked near-side albedo lookup and preserves the sky on the unlit limb.

**Earlier release (2026-12-18) · [0.30.0](docs/releases/v0.30.0.md).** Use one
[EngineSynth](docs/audio.md#procedural-engines) per motor and WaterFlow per hull side
or float. The Audio demo lets you vary throttle and speed independently.

**Earlier release (2026-12-18) · [0.29.0](docs/releases/v0.29.0.md).** Trees respond to wind
across weather presets. Use the shared stem and branch functions and optional filtered loads
for custom plant surfaces. Strong winds also drive sea foam and distant rain.

**Earlier release (2026-12-18) · [0.28.0](docs/releases/v0.28.0.md).** Keep the view clear
through clouds and tune the density of distant precipitation. High cameras no longer
project the rain map boundary onto the ground or water.

**Earlier release (2026-12-17) · [0.27.0](docs/releases/v0.27.0.md).** Stream
[paired child proxies](docs/render.md#spatial-detail-pages) and refine each child independently.
Opt into compact rigid vertices on native Metal. The driver list cache has a separate limit.

**Earlier release (2026-12-17) · [0.26.0](docs/releases/v0.26.0.md).** Bind rigid page IDs to
[renderer feedback](docs/render.md#spatial-detail-pages). Native Metal can select visible pages
and merge requests on the GPU. Other backends use CPU selection.

**Earlier release (2026-12-17) · [0.25.0](docs/releases/v0.25.0.md).** Opt into
[cluster LOD and spatial streaming](docs/render.md#spatial-detail-pages) for rigid scenery.
The indexed command lists and adaptive depth path require native Metal.

**Earlier release (2026-12-16) · [0.24.18](docs/releases/v0.24.18.md).** Set
[`WaterDesc::current`](docs/water.md#water-current) to carry wakes away from their source.
Games can opt particles and bodies into the flow independently.

**Earlier release (2026-12-16) · [0.24.17](docs/releases/v0.24.17.md).** Nearby waves can
[reflect geometry outside the view](docs/water.md#ray-traced-reflections-on-nearby-water).
Enable `RenderSettings::waterRayReflections` and check `RenderStats::waterReflectionsTraced`.

**Earlier release (2026-12-16) · [0.24.16](docs/releases/v0.24.16.md).** The sea and bounded water
receive [ray-traced sunlight](docs/water.md#ray-traced-sun-shadows) on displaced waves.
Use `RenderStats::waterSunTraced` to check whether the pass ran.

**Earlier release (2026-12-15) · [0.24.15](docs/releases/v0.24.15.md).** The Windows SDL drivers
support optional [hardware ray queries](docs/windows-ray-queries.md) on D3D12 and Vulkan.

**Earlier release (2026-12-15) · [0.24.14](docs/releases/v0.24.14.md).** Water adds a catalogue
sky, moonlight and marine twilight. Games can switch cooked model detail in the background
with `render::ModelAsset::requestLod`. See [the night sky guide](docs/render.md#night-sky).

**Earlier release (2026-12-15) · [0.24.13](docs/releases/v0.24.13.md).** The renderer reuses sun
maps across resolution changes. Games can stream shared procedural meshes with `render::MeshStream`
and keep a lightweight silhouette ready. See [the rendering guide](docs/render.md#streaming-procedural-meshes).

**Earlier release (2026-12-15) · [0.24.12](docs/releases/v0.24.12.md).** Water keeps individual
leaves visible across the channel with a third mesh level for palms and hardwood trees.
The distance scenario checks selection and wind as the camera approaches.

**Earlier release (2026-12-15) · [0.24.11](docs/releases/v0.24.11.md).** Water shows the
bowrider's outboard, twin stern drives on the cruiser and fixed shafts and rudders on the yacht.
Each drive leaves surface froth and a submerged jet.

**Earlier release (2026-12-15) · [0.24.10](docs/releases/v0.24.10.md).** Sun cascades skip rigid
casters whose shadows cannot reach the view. Scenes with custom surfaces supply a motion and lookup
allowance. Water uses 18 m. The comparison checkbox is available in Debug.

**Earlier release (2026-12-15) · [0.24.9](docs/releases/v0.24.9.md).** TAA stabilizes fine edges
in still views. Games can limit rendering and decorative updates outside the camera view.
The release check now compares the game skill with public API additions and the Cruiser copy.

**Earlier release (2026-12-15) · [0.24.8](docs/releases/v0.24.8.md).** Distance controls soften
far scenery, reduce mesh detail and let decorative motion rest. The Water demo looks across
a channel at a second island. The maintainer selected focused checks without a live site comparison.

**Earlier release (2026-12-15) · [0.24.7](docs/releases/v0.24.7.md).** Water now features Sand Cay,
revised boat handling and navigation lights. A moving dry hull keeps waves out of the cockpit.
The maintainer selected builds, focused checks and publication checks.

**Earlier release (2026-12-14) · [0.24.6](docs/releases/v0.24.6.md).** The Water demo models individual
palm leaflets, pleated fans and mangrove roots. Wind moves leaves independently of the trunk.
Thin leaves transmit shadowed sunlight. The release notes record the checks and limitations.

**Earlier release (2026-12-14) · [0.24.5](docs/releases/v0.24.5.md).** Short wake crests dissipate faster.
The cruiser sheds drops and fine spray from a curved crest on each side. The Water demo also updates
the marina streets and adds a pedestrian view. The maintainer requested builds and publication checks only.

**Earlier release (2026-12-13) · [0.24.4](docs/releases/v0.24.4.md).** Distant rain moves with the wind.
The wake follows a single planing hull and fades towards the edges of its simulation area.
The maintainer requested builds and publication checks only.

**Earlier release (2026-12-13) · [0.24.3](docs/releases/v0.24.3.md).** The Water demo adds an anchored fleet,
night lighting and a coastal grade. The maintainer requested builds and publication checks only.
Custom raster materials can request an open-water slope
band with `MaterialDesc::waterSlopes` (see `docs/water.md`). `RenderSettings::localShadowMapsOnly`
selects raster lamp shadows on devices with ray tracing (see `docs/render.md`). The Water
demo uses both on its offshore yachts. Its daylight grade uses the new camera controls
`Environment::shadowGain` and `Environment::saturation` (see `docs/render.md`).

Quench is a C++20 game engine for games of different genres. Its first code comes from two games by the same author,
which carry their own copy of an engine today:

- **TrailForge** (`/Users/mbrtn/Projects/trailforge-public`, https://github.com/m-brtn/trailforge, public): a driving
  simulator. The engine was written for it (first commit 2026-10-24). Namespace `tf`, CMake prefix `TRAILFORGE_`,
  shader entry guards `TF_ENTRY_<name>`.
- **Ashfall** (`/Users/mbrtn/Projects/strategy`, https://github.com/m-brtn/strategy, private): a top-down action
  shooter. Its engine part was copied from TrailForge on 2026-11-02 and has diverged since. Namespace `af`, prefix
  `ASHFALL_`, guards `AF_ENTRY_<name>`. It is private only because of the licences of its bought model and texture
  packs, which live in its git-ignored `assets_local/`: its code and documentation may be moved and quoted here, the
  packs may not (see "Asset licences").

Both games are to build on the engine, and future games start from it. Long-term features (hardware ray tracing,
skeletal animation, navigation, asset streaming) are listed in `docs/roadmap.md`.

**Before it (2026-12-13): 0.24.2 adds independent foam loads to planing wakes and updates the
cruiser demo with shore reflections, patch reefs and cheaper distant vegetation. The pre-release Mac
and web demos linked. The maintainer requested no release tests. See [the release notes](docs/releases/v0.24.2.md)
for offscreen frame times and limitations.**

**Before it (2026-12-13): 0.24.1 fixes the missing bow wave and stray spray in the cruiser demo,
replaces placeholder channel marks and reduces repeated palm shapes and distant tree geometry. The Mac
Release demo linked. The maintainer requested no tests. See [the release notes](docs/releases/v0.24.1.md).**

**Before it (2026-12-13): 0.24.0 adds marine clouds and a storm sky with lightning, planing wakes,
surface lighting hooks and the Water demo's island town and playable cruiser. The maintainer requested a release
without testing. See [the release notes](docs/releases/v0.24.0.md) for scope and limits.**

**Before it (2026-12-11): 0.23.6, the sixth patch of 0.23.0 of the same day, the look of a basin's water in a
storm, after the user's screen recording of another game's pool: a basin's chop can be built up
(`WaterDesc::buildUp`), cat's paws cross a basin with `WaterDesc::gustiness`, the rain's rings on a bounded water
are wider and fewer, a water with an end mirrors the scene only where it is smooth enough to be a mirror, and
Serein Baths builds its chop up in a storm and lights its pool lamps from dusk to dawn only (`docs/water.md`,
"Basins", "The scene's reflection"). See [the release notes](docs/releases/v0.23.6.md). Released without the gate
at the maintainer's request: on its code before the version number changed `tools/check.sh quick water render
squall demo physics` passed (381 tests on the Mac's two Metal backends) and `step wasm` (363 tests under Node.js,
12 skipped); nothing of it ran on Vulkan through MoltenVK, in the Debug or sanitizer builds, in a browser or in
the iOS Simulator; its cost was not measured. The user looked at it in the game's window: "seems fine".**

**Before it (2026-12-11): 0.23.5, the fifth patch of 0.23.0 of the same day, one fix: the rays that trace a
bounded water's floor start in open water (`rt_water_fs`; `docs/water.md`, "The floor by rays"). The ray of a pixel
of a ladder's rail or of the near coping started at the foot of what the pixel shows, at the rail's steel or under
the deck behind the wall, and the waves moved those bright values about as patches of light in the water around
Serein Baths' west ladder at night; 0.23.4 had not fixed them. See [the release notes](docs/releases/v0.23.5.md).
Released without the gate at the maintainer's request: on the fix's code before the version number changed
`tools/check.sh quick render squall demo water` passed (366 tests on the Mac's two Metal backends); nothing of it
ran on Vulkan through MoltenVK, in the Debug or sanitizer builds, under Node.js, in a browser or in the iOS
Simulator; the cost of the extra short ray was not measured.**

**Before it (2026-12-11): 0.23.4, the fourth patch of 0.23.0 of the same day, one fix: the hits of the rays
that trace a bounded water's floor are lit by every light of the frame (up to 64), not by the 16 nearest the
camera (`rtShadeUnderWater`); in Serein Baths at night in the squall the light on the pool's floor around a ladder
came and went as the swinging festoon bulbs reordered that list. See [the release
notes](docs/releases/v0.23.4.md). Released without the gate at the maintainer's request: on the fix's code before
the version number changed `tools/check.sh quick render squall demo water` passed (366 tests on the Mac's two Metal
backends); nothing of it ran on Vulkan through MoltenVK, in the Debug or sanitizer builds, under Node.js, in a
browser or in the iOS Simulator; the cost of the longer loop was not measured.**

**Before it (2026-12-11): 0.23.3, the third patch of 0.23.0 of the same day, one fix: the rays that trace a
bounded water's floor shade their hits as seen through the water, without the sky's image in them
(`rtShadeUnderWater`), and start before what stands in front of the level; Serein Baths' pool showed a pale band
in the water along a wall at dusk. See [the release notes](docs/releases/v0.23.3.md). Released without the gate at
the maintainer's request: on the fix's code before the version number changed `tools/check.sh quick render squall
demo water` passed (366 tests on the Mac's two Metal backends); nothing of it ran on Vulkan through MoltenVK, in
the Debug or sanitizer builds, under Node.js, in a browser or in the iOS Simulator.**

**Before it (2026-12-11): 0.23.2, the second patch of 0.23.0 of the same day: the edge of a translucent
caster's tinted shadow is no longer a staircase of the transmittance map's texels (`shadowTransmittance`), and
Serein Baths has dirt at its court's joints, better cushions, stone side tables with real cups and a drink can that
a squall blows off its table. See [the release notes](docs/releases/v0.23.2.md). Released without the gate at the
maintainer's request: on its code before the version number changed `tools/check.sh quick render squall demo`
passed (350 tests on the Mac's two Metal backends) and, after the cups, `quick squall` (3 tests); nothing of it ran
on Vulkan through MoltenVK, in the Debug or sanitizer builds, under Node.js, in a browser or in the iOS Simulator.
The pale band the user saw in the pool's water along a wall at dusk in the squall is not fixed in 0.23.2 but in
0.23.3.**

**Before it (2026-12-11): 0.23.1, a patch of 0.23.0 of the same day, fixes two defects the user found in
Serein Baths' window: rays pass the back of the single-sided instances of a surface that moves its vertices (a
swaying palm's lee side was black under ray-traced occlusion), and the hems of the game's parasols no longer take
the sun on their inner face. See [the release notes](docs/releases/v0.23.1.md). Released without the gate at the
maintainer's request: on the fixes' code before the version number changed `tools/check.sh quick render squall
demo` passed (350 tests on the Mac's two Metal backends, 25 skipped); nothing of it ran on Vulkan through MoltenVK,
in the Debug or sanitizer builds, under Node.js or in the iOS Simulator.**

**Before it (2026-12-11): 0.23.0 makes a water with an end a basin, shows its floor through the water (by rays
where the device traces them), draws lamps' images in smooth surfaces and extends Serein Baths (the paragraph on
`examples/squall` below describes it). See [the release notes](docs/releases/v0.23.0.md). Its gate: `tools/check.sh
full` step by step on the release's tree (Debug, ASan and TSan 957 tests each with 72 skipped, Release 1124 with 71
skipped on the Mac's three backends, Vulkan through MoltenVK, of which `demo_raytracing_screen_metal` failed once and
passed alone; `wasm-node` 362 with 12 skipped under Node.js; the Xcode project; a new game) and `step web` in headless
Chrome on the Mac (the demo's batch 1176 passed, 0 failed, 49 captures within the thresholds). The iOS Simulator's
tests ran twenty minutes after the tag, once a simulator runtime was installed again (the Mac had none on 2026-12-11):
740 with 72 skipped, none failed.**

**Before that (2026-12-08): 0.22.0 added Serein Baths, refractive rain impacts, bounded-water rendering improvements and camera white balance. See [the release notes](docs/releases/v0.22.0.md). The release gate was skipped at the maintainer’s request.**

**Earlier state (2026-12-04, version 0.21.1, a patch of the water's look and of the demo (`docs/releases/v0.21.1.md`, its own paragraph below), after 0.21.0 of 2026-12-03 (`docs/releases/v0.21.0.md`): stage 16, water, and the demo's Music on demand and Assistant sections, described in their own paragraphs below; before it 2026-11-15, version 0.20.2, a patch of `quench_ui` (`docs/releases/v0.20.2.md`), after 0.20.1: 0.20.0 added `quench_ecs` (`docs/ecs.md`), 64 local lights a frame
shaded by screen tiles and flat decals (`docs/render.md`, "Many lights", "Decals") and `quench_ui` (`docs/ui.md`),
each with a demo section (16 to 19), and 0.20.1 fixed three defects of the demo; both were released without the
full gate by the user's decision (`docs/releases/v0.20.0.md`, `v0.20.1.md`); what follows describes 0.19.1): stages 1 to 3 and 5 to 10 of `docs/roadmap.md` are in place, stage 4
for TrailForge only, stage 11 (full ray tracing) and stage 12 (area lights and anisotropic GGX) except their runs on
the iPhone 18 Pro Max and the checks by eye, stage 13 (weather) parts 1 (the weather map, the clouds and their
light), 2 (rain, wetness, puddles, ripples, the rain's sound), 3 (snow: flakes, a snow cover that builds and melts,
white shafts, quiet; 2026-11-08) and 4 (wind: gusts and eddies, plants' sway, drag on chosen bodies, lightning,
thunder, the wind's sound; 2026-11-08) except their costs on a phone and their runs on the iPhone 18 Pro Max (the
user looked at them and listened to them on the Mac and the iPhone 17 on 2026-11-08: fine), stage 14 (particles and
trails, 2026-11-08, released with 0.12.0) except its runs on a phone and the checks by eye; the
plan the user left (stages 6 to 10) and stages 11 and 12 have been
worked through, apart from the remaining work listed at the end of this paragraph, the stage 11 and 12 runs on the
iPhone 18 Pro Max and the checks by eye and ear:
the CMake
skeleton and presets,
`quench_core` (`Result`, `QUENCH_ASSERT`, `quench::log`, `FixedStepClock`, JSON, `quench::fs` with its standard
library backend, worker thread priority, the job system `quench::JobSystem` on enkiTS, profiling macros in
`quench/core/Profile.h`: Tracy's on-demand client with `QUENCH_TRACY`, off by default, the `profile` preset; zones of
the app loop, the timed ranges (GPU zones on the native backend), jobs, physics, animation, assets and audio;
captures recorded offscreen and summed up without Tracy's GUI by `tools/tracy_capture.py`; the user's live session
with Tracy's GUI on the Mac, 2026-11-08: "everything works great"; not run on a phone),
`quench_physics`
(`PhysicsWorld` on Jolt, its jobs on the engine's job system), `quench_assets` (asset IDs, the `AssetManager` cache
with reference counts, placeholders, budgets, loads on jobs, a per-frame upload budget, hot reload on the Mac and,
in development builds, on a device through an asset overlay in the user directory filled by `tools/push_assets.sh`
(checked on the iPhone 17), streaming by distance; KTX2 textures (also Basis Universal ETC1S and UASTC, transcoded
on the loading job to BC7, ASTC 4x4, ETC2 or RGBA8 by `gpu::Caps`; ETC2 on the native backend only; not yet run on
an iPhone) and cooked `.qmodel` models, version 4 with skins, blend shapes and MikkTSpace tangents in a
64-byte vertex), `quench_cook` (the host
tool: glTF, GLB, PNG, JPEG, KTX2 to BC7, ASTC 4x4 (iOS builds, through astc-encoder), RGBA8 or, as an option, Basis
Universal KTX2 with mips and meshoptimizer models with tangents and blend shapes; sounds; skeletons and clips
(with morph target weights) from glTF, clips retargeted onto another skeleton by a bone map; navmeshes (`.qnav`) from
models and settings; `quench_cook_assets()`), the shader build (`quench_shaderc`, `quench_add_shaders()`, compute
entries, ray query entries through DXC built from source, a manifest per set for shader hot reload) and the engine
shader library in `shaders/quench/` (uniform structs
shared by C++ and HLSL), `quench_gpu` (the GPU layer over SDL GPU, with swapchain compositions for HDR and compute;
shader hot reload on desktops with `--hot-reload`, pipelines created again behind their handles, checked on the
Mac's three backends;
beside it, the default on Apple platforms since 2026-11-07 (SDL GPU with `--gpu-backend sdl`, and where the native
one fails to start), a native Metal backend with GPU timestamps per pass, acceleration
structures with top-level refits and compaction, ray queries, and MetalFX upscaling and denoising), `quench_app`
and `quench_main` (SDL main callbacks,
the game interface, input actions, ImGui, common flags (`--orientation`, `--user-dir` among them), offscreen
automated runs (no window on the screen, no input from real devices, `--onscreen` to show one), scenarios with
parts (`include`) and points in window points, percent or names a game gives (`Game::scenarioPoint`), HDR display
output (`--hdr auto|on|off`, an HDR tone curve up to the display's headroom, read every frame on Apple platforms; the UI at paper
white; SDR captures), captures, perf regions a game starts (`App::beginPerf` / `endPerf`), the process's memory
footprint, the system's thermal state (read on Apple platforms) and a game's opt-in reaction to it
(`App::thermalGovernor()`: frame rate and render scale limits with hysteresis, never above the player's; a fake
state through `--thermal-state` and the scenario command `thermal_state`; checked offscreen only, not on a hot
phone), a game's opt-in reaction to frames that come late (`App::loadGovernor()`, 2026-11-10: a factor for the
render scale that goes down while frames on the screen miss their interval and back up when they fit, for devices
without a thermal state such as a browser; fake frames through the scenario command `frame_load`; checked with
those and in runs on the Mac whose frames are not late, not on a slow or hot device), `App::mobile()` (a phone or
tablet, also in its browser; `--mobile` anywhere), a frame rate limit (`App::setMaxFrameRate`,
`--max-frame-rate`), a relaunch with other arguments on desktops), `quench_render` (the
retained scene: meshes, textures, materials, instances and lights by handle; the standard frame of cascaded sun
shadows (cut-out shadows with holes, translucent tinted shadows through a transmittance map or dithered), the HDR
pass with reversed depth, sky and atmosphere, height fog, normal and emissive maps, bloom, ACES or AgX tone mapping
and TAA or FXAA, with fallbacks by device capability; where `gpu::Caps` allow it, ray-traced sun shadows and ambient
occlusion and MetalFX upscaling, and since stage 11 ray-traced shadows of up to 4 local lights, reflections,
indirect light by a probe grid (DDGI-like; on request traced in turns, in cascades, with probes moved out of geometry
and left out in the open) or per-pixel rays, the engine's temporal denoiser (the default; a spatial
one), MetalFX's denoising upscaler and a reference path tracer, falling back to shadow maps, no occlusion (or, as an
option, screen-space GTAO),
unshadowed local lights (or, as an option, shadow maps for point, spot and area lights), the sky's reflection (or, as an option, screen-space reflections) and ambient light and bilinear scaling; since stage 12 area lights
(rect, disk, tube: LTC shading, soft traced shadows, in the path tracer; unshadowed as the fallback, or, as an
option, soft shadows from shadow maps read in screen space) and anisotropic
GGX; game passes and surface
shaders (with a G-buffer entry for the rays and, through `quench_add_ray_hits()`, their own shading in ray hits); GPU skinning by compute (linear or dual quaternion; blend shapes before it; unchanged poses copied); `SceneAssets` puts asset textures and models
into the scene),
`quench_audio` (headless: a float stereo 48 kHz mixer, buses with volume, mute, pause and meters, reverb buses with
per-sound sends, sounds as an asset
type (WAV, FLAC, MP3, Ogg Vorbis), streamed music with crossfades, game-generated sources, 3D sound with Doppler and voice stealing,
panned or through an HRTF for headphones (off by default), WAV writing
and signal analysis; since 2026-11-13 (0.18.0) the microphone's recording side: `audio::Microphone`,
a lock-free ring the input fills, resampling to 16 kHz on the main thread, a level meter, a length limit, 16-bit WAV
in memory, a fake source for tests and scenarios; since 2026-11-14 (0.19.0) its streaming mode (pieces while it
records, no limit, a mute that keeps the input open) and `audio::VoiceStream`, streamed playback with a jitter buffer
and fades, checked offline only, not listened to), `quench_audio_device` (output through miniaudio, the iOS audio
session; `App::audio()`, `--no-audio`, `--audio-device`, `--audio-capture`, the scenario command `audio_measure`;
the microphone's input: miniaudio's capture opened and closed on jobs, the permission through AVFoundation on macOS
and iOS, `PlayAndRecord` on iOS while recording, `getUserMedia` in a browser; `App::microphone()`, `--microphone`,
`quench_add_game(... MICROPHONE "reason")`, the `mic_*` scenario commands; run with the fake source, on miniaudio's
null backend and in headless Chrome with Chrome's fake media device, no real input opened yet, iOS only compiled;
`docs/audio.md`, "Microphone"), `quench_animation`
(headless, on ozz-animation: skeletons, clips and graphs as assets, blend trees, 2D blend spaces, JSON state machines with
cross-fades, events, root motion, masked and additive layers, float channels in clips for blend shape weights, two-bone and aim IK, look-at, foot placement, bone
attachments, the update in parallel on the job system, animation LOD by screen size), `quench_navigation` (headless,
on Recast & Detour, 2026-11-07, the user's queue item 4: tiled navmeshes built at run time on the job system across
frames or cooked into `.qnav` assets, area types with costs, off-mesh links, obstacles and geometry changes that
rebuild only their tiles, paths, raycasts and random points, crowds with avoidance and link events, debug geometry;
run on the Mac, in the iOS Simulator and as WebAssembly under Node.js, the demo's Navigation section offscreen on the
three backends; the user looked at that section in motion on the Mac and the iPhone 17 on 2026-11-08: "yes,
everything is fine"; its tests not run on an iPhone), `quench_weather` (headless, 2026-11-07, stage 13 part 1: a
deterministic weather map of cloud coverage, type, precipitation and cirrus that the wind moves and that changes
shape, with cells a game places, queries for precipitation, cover and wind; since part 2 the wetness of the ground
it remembers around a focus, wetting and drying deterministically; since part 3 a temperature that turns it to snow
and the snow cover it remembers, building and melting into wet ground; since part 4 the wind's gusts and eddies
that travel with the air and lightning where a cumulonimbus rains heavily, both pure functions of the weather and its
time; the field shared with the shaders in `shaders/quench/WeatherField.h`), the clouds in `quench_render` (off by default: volumetric, after Nubis, at half
size accumulated over frames, or a 2D layer as the fallback; their shadows with shadow maps and traced sun shadows,
the sun dimmed and the sky's light greyed under overcast, a sky cube with the clouds for reflections), the rain in
`quench_render` (stage 13 part 2, off by default, three quality levels: a rain occlusion map against roofs and the
cover over the camera, procedural streaks and splashes, wet surfaces with puddles and ripples in the surface entries
(`QUENCH_SURFACE_NO_RAIN` opts out), shafts of rain from afar at a reduced size and an optional rainbow), the snow
in `quench_render` (part 3, off by default, three quality levels: flakes that flutter and drift, the snow cover on
surfaces that face up where the snow reaches (`QUENCH_SURFACE_NO_SNOW` opts out), denser white shafts), the wind
in `quench_render` (part 4: the drops and flakes carried by the gusts, plants swaying through a surface shader's
vertex function and `shaders/quench/Wind.hlsli`, unbent for motion vectors and rays; the lightning's light on the
clouds and the scene, off by default), `WindDrag` in `quench_physics` (the wind's drag on the bodies a game adds) and
the weather's sound (`audio::WeatherAudio`: light, heavy, distant and roof layers, a light and a strong wind,
thunder delayed by the distance, replaceable, procedural defaults cooked by `quench_weather_sounds()`; snow is
quiet); the weather run on the Mac's three backends offscreen, in the iOS Simulator's tests and, the headless part,
as WebAssembly under Node.js; the user looked at it in motion and listened to the rain, the wind and the thunder in
the demo on the Mac and the iPhone 17 on 2026-11-08: "yes, everything is fine"; later that day the user found the
rain unrealistic, the clouds hatched in motion and the shafts dotted on the Mac: the streaks, the clouds'
accumulation and the shafts were changed the same day, checked in offscreen captures only, not looked at again by
the user; on 2026-11-10 the user found the rain's sound synthetic and melodic under a roof, the drops' rings
unrealistic, the sky brown during snow and the clouds not realistic enough: the default rain sounds (noise only),
the clouds' light and the light under them (the scene's units), the rings (capillary wave packets) and the clouds'
shapes and light steps (level lines gone, bumps, shadow sides) were changed after 0.13.2, checked by measurement
and in still offscreen captures on the Mac's native Metal backend only, without CTest (the user's decision):
nobody has heard the sound or seen any of it in motion; the same
evening (0.14.0) the clouds are drawn in front of surfaces where the camera or the scene reaches the cloud base
(the HDR pass cut in two: the opaque surfaces and the sky, the clouds over the surfaces by where the march found
them along each ray, then the transparent surfaces; `RenderStats::cloudsOverScene`), a surface above its column's
clouds is in the sun, and no rain or snow falls or lies at or above the cloud base; the demo's Weather section has
a mountain for it: still offscreen captures on the Mac's native Metal backend, one view also on SDL GPU's Metal
driver and on Vulkan through MoltenVK with validation, the weather scenarios, no CTest;
its tests and costs not run on a phone, nothing on the iPhone 18 Pro Max), `quench_particles` (headless, 2026-11-08, stage 14: particle system
descs, spawns by rate, distance, bursts and the game's points in a point, sphere, box, disc or along a path,
deterministic and frame-rate independent, the CPU simulation of gravity, drag, curl noise and the weather's wind
from `shaders/quench/ParticleField.h`, which the GPU's step shares, trails behind moving points on centripetal
Catmull-Rom curves, paths) and the particles and trails in `quench_render` (systems and trails in the retained
scene by handle, 65536 slots per system and 262144 per scene; stepped by compute where `gpu::Caps::computeShaders`,
else on the CPU; drawn after TAA and upscaling against the scene's depth, soft, fogged, glowing through bloom:
size and HDR color over the life, twinkle, additive, alpha and lit blending, camera-facing or stretched along the
motion, procedural sprites; trails thin and fade toward the tail, a glow at the head, sparkles shed into a system;
not in the ray tracing structures, off in the path tracer's frames; run on the Mac's three backends offscreen, in
the iOS Simulator's tests and, the headless part, as WebAssembly under Node.js; nobody has looked at it in motion,
nothing of it on a phone), `quench_net` (headless, 2026-11-13, released with 0.18.0; the user's request for an
in-game AI assistant: asynchronous HTTPS requests with streamed bodies, cancel, timeouts and a size limit, delivered
on the main thread by `net::Client::update()`, HTTPS only except the loopback address, a log without header values
or query strings, secret headers dropped on redirects to another origin, no cookies; NSURLSession on Apple
platforms, the browser's fetch in web builds, none elsewhere yet, `net::FakeNetwork` for tests; run on the Mac
against a local server and in headless Chrome on the Mac, against a real provider only through the assistant's manual
check (OpenRouter, on the Mac, with a server-sent event stream that arrived piece by piece), in the iOS Simulator only
with the fake network, not on an iPhone; since 2026-11-14 (0.19.0) a WebSocket client
(`net::WebSocket`: wss only except loopback, whole messages, pings, closes with codes, a message limit;
NSURLSessionWebSocketTask on Apple platforms, none elsewhere, the browser included; `net::FakeWebSocketServer`;
run on the Mac against a WebSocket in the local test server and, through the live session, against GPT-Live);
`docs/net.md`), `quench_assistant` (headless, 2026-11-13, released with 0.18.0;
on `quench_net`: a language model that operates a game through tools it registers, for OpenAI-compatible APIs
(OpenRouter, OpenAI, a local server by settings only): tools in MCP's shape (`tools/list` and `tools/call` results,
annotations, a JSON Schema check before a handler runs, bad calls as error results), the chat request and an
incremental parser of its streamed answer, the turn of rounds of tool calls on the main thread (a round limit,
cancel at any stage, one operation at a time, a bounded history, states and counters for a UI), speech-to-text
(JSON or multipart) and text-to-speech (PCM or MP3 to mono samples), the voice turn in one call, the key in memory
only; its tests with `net::FakeNetwork` on the Mac and under Node.js, its manual check
(`quench-assistant-check`) against OpenRouter on the Mac and, since 0.19.1, its chat with tools against OpenAI's own
API on the Mac; not run in a browser against a provider, on iOS, against OpenAI's transcription and speech or a local
server; `docs/assistant.md`; since 2026-11-14 (0.19.0) `assistant::LiveSession`: a
live, full-duplex spoken conversation with OpenAI's GPT-Live over the WebSocket, the game's tools through Responses
delegation, transcripts, context appends, an uplink gate for loudspeakers, an idle close, a reconnect with the
history; its tests with the fake WebSocket server, its manual check (`quench-live-check`, which costs money for
every open second: run it only when asked) against the real service on the Mac with spoken files, not with a real
microphone, not on iOS or in a browser; `docs/live.md`)
and `quench_add_game()` (macOS executables, iOS bundles,
cooked assets, sounds, skeletons, clips and navmeshes).
`examples/hello` is the minimal sample, `examples/demo` the engine demo (finished in stage 10: a section per feature,
each in its own file with a scripted check and golden captures of the scene, checked in one batch run per GPU
backend; one panel layout and one camera control for every
section; a wide layout and a compact one for phones with touch-sized controls; a tour, a check mode over the checks
waiting for a person (`checks.json` in the user directory, kept across launches) and a benchmark of every section
(`benchmark.json`); About, versioned settings; `tools/package_demo.sh` packages it into `dist/`); `templates/game` and
`tools/new_game.py` start a new game. Tests run on the Mac (Metal, and Vulkan through MoltenVK), in the iOS Simulator,
on the user's iPhones (one signed test app; signed by the user's paid team; on both backends, 2026-11-06: the stage
10 code on the iPhone 18 Pro Max and the iPhone 17, the stage 11 code on the iPhone 17) and, for the headless modules, as WebAssembly under Node.js. HDR output was looked at on the
iPhone (the user, 2026-11-05: "everything is fine"), never on a Mac display (this Mac's has no HDR range). Audio's
checks run on miniaudio's null backend and offline (mix checks by measurement); the user listened to the demo's
weather sounds on the Mac and the iPhone 17 (2026-11-08: fine), to nothing else of it yet.
Animation is checked by numbers and still captures; apart from the Navigation section's walking crowds (the user,
2026-11-08) nobody has looked at it in motion yet. The native Metal backend,
ray tracing and MetalFX ran on the Mac and on both iPhones (2026-11-06: the device tests, the demo's benchmarks at
120 Hz; ray-traced shadows with occlusion 8.0 ms GPU p50 on the iPhone 18 Pro Max, over the phone's 7.5 ms budget,
about 100 frames per second on the iPhone 17), the native
backend also in the iOS Simulator (without ray tracing or MetalFX); builds of the Xcode generator compiled its
Objective-C++ without ARC until 2026-11-06, so the 0.8.0 iOS package crashes on the native backend (SDL GPU, that
package's default, works there). The stage 11 effects (0.9.0) ran on the Mac and on the iPhone 17 (2026-11-06: the device
tests on both backends, 0 failed; the cost of each effect, about 3 times the M4 Pro's; the demo's ray tracing
section defaults on phones chosen from them: half size with MetalFX spatial, no probe grid, 60 Hz), not on the
iPhone 18 Pro Max; the user played with that section at its phone defaults on the iPhone 17 (2026-11-06: "it's
fine"), nobody has looked at the other effects in motion. The default backend on Apple platforms is the native one
since 2026-11-07 (the user's decision; checked on the Mac, in the iOS Simulator and on the iPhone 17, where the user
also looked at it in the ray tracing section; not yet on the iPhone 18 Pro Max), SDL GPU
elsewhere; the default stays shadow maps, every stage 11 effect off, until the user has looked at them on the
iPhone. The stage 12 area lights (the demo's
tunnel, whose lamps move and whose camera drives a loop since the same day) ran on the Mac and on the iPhone 17
(2026-11-06: costs and captures, still and in motion; the tunnel's phone defaults at 60 Hz; ten minutes of the ray
tracing section's and the tunnel's phone defaults, where the tunnel missed a few intervals after about 8 minutes),
not on the iPhone 18 Pro Max, and nobody has looked at them in motion or on a phone's screen. The demo's compact layout and touch controls were
looked at in the iOS Simulator and, in the ray tracing section, used by the user on the iPhone 17. The checks waiting for a person (on the iPhone, by ear, in motion) are the demo's check mode
(`docs/demo.md`, "Check mode on the iPhone"). TrailForge builds on the engine's
`quench_core` (`FixedStepClock`, JSON), `quench_physics` and shader build, renders its own passes through
`quench_gpu` (not through `quench_render`),
and runs on `quench_main` / `quench_app` (the engine's window, loop, flags, scenario runner and captures; pinned
`d708783`, not yet moved to a release) with its own input layer fed through `Game::event` and its own physics clock;
Ashfall is not being migrated for now (user decision, 2026-11-05) and still uses its own code;
`tools/check_games.sh` builds both games against this checkout and starts them; neither game uses the job system,
the asset system, the engine's audio, animation, navigation, weather or particles yet. Browser audio (stage 7
remaining work) is built with the web build below and not listened to; what comes next is listed in
`docs/roadmap.md`, "What is next".**
`docs/migration.md` describes what exists in the two games; `docs/app.md`, `docs/render.md`, `docs/assets.md`,
`docs/audio.md`, `docs/animation.md`, `docs/navigation.md`, `docs/weather.md`, `docs/particles.md`, `docs/water.md`, `docs/net.md`,
`docs/assistant.md`, `docs/live.md`, `docs/demo.md`,
`docs/performance.md` and `docs/platforms.md` describe what is built, `docs/architecture.md` the design with the
native backend and ray tracing as built; the rest of `docs/` is design and plan beyond stage 14. Update this paragraph whenever that changes.

The 0.12.1 patch stabilizes the screen-facing frame of wide trails driven by a jittering attachment: neighbouring
segments share the same endpoint frame, direction is estimated over the ribbon's width, and sharp reversals taper
instead of folding into spikes. Its native Metal regression on the Mac reduces the fan from 260 to 7 pixels while
retaining a broad side view (737 to 673 lit pixels). Its release gate is complete: Debug/ASan/TSan each 596 passed
and 70 skipped, Release 737 passed and 69 skipped after the known Vulkan demo retry, iOS Simulator 434 passed and
70 skipped, WebAssembly under Node.js 196 passed and 9 skipped; the local package smoke passed 22 checks. The
offscreen trail draw cost rose by 0.006–0.008 ms GPU p50. The additional HDR demo correction (opaque glowing panels
cast sunlight shadows) passed 21 assertions on each Mac backend, Debug demo 5/5 and Release quick demo 91/91;
four intentional HDR golden changes and the refreshed package's smoke capture were inspected. Details and
measurement limits are in
`devlog/2026-11-09.md` and `docs/releases/v0.12.1.md`; no phone run or onscreen performance claim for this patch.
The earlier platform claims above describe 0.12.0. Version 0.13.0 (2026-11-10) adds the Windows build and the
web build below and fixes the intermittent Vulkan validation error of `demo_batch_vulkan` (SDL GPU's defragmentation
moved resources of the open frame: `SdlVulkanDefrag.cmake`, libsdl-org/SDL#16685) (`docs/releases/v0.13.0.md`).
The 0.13.1 patch (2026-11-10) works around Safari's black web page (frames rendered but not shown until a resize)
in the WebGPU backend (`docs/releases/v0.13.1.md`). The 0.13.2 patch (2026-11-10) accumulates the screen-space
ambient occlusion over frames (its blotches crawled on evenly lit surfaces) and lets instances and placed models
stop casting shadows (`Scene::setCastsShadows`, `SceneAssets::setCastsShadows`: an outline shell shadowed its own
model); released without the full gates (user decision, 2026-11-10: the render and demo tests of the Mac's three
backends only; `docs/releases/v0.13.2.md`), seen by nobody in motion on a screen at the time of the release.
Version 0.14.0 (2026-11-10) is the weather's look and sound described above (the rain's sound, the light under the
clouds, the rings, the clouds' shapes, the clouds in front of the scene, no rain above the clouds), released
without any gate (the user's decision; `docs/releases/v0.14.0.md`): at the tag the golden captures of the demo's
Weather section (the weather, rain, snow and wind parts, 14 images per backend) are stale and the render case
`renderer_cloud_shadow_height` still expects the old shadow above the clouds, so those checks and
`tools/check.sh step web` fail there. Both were put right after the tag (2026-11-10 evening, on `main`): the 28
golden images renewed (each pair looked at), the case updated; since then the Release CTest passes on the Mac's
three backends (818 tests, 69 skipped) and `step web` passes in headless Chrome on the Mac (the demo's batch 762
passed, 0 failed, 41 captures within the thresholds). Debug, the sanitizers, `wasm-node` and the iOS Simulator
had not run since 0.13.1 until the gate below. Version 0.15.0 (2026-11-10, late evening;
`docs/releases/v0.15.0.md`) is phones in a browser: the reaction to late frames, `App::mobile()` in a phone's browser with `--mobile`, a frame rate limit
that keeps a browser's frames on `requestAnimationFrame`, the demo's Adapt to load setting with its `load` part in
the batches, and, after the tag, Outpost's low detail for phones. On its code before the version number changed
(nothing ran on the tagged commit, the user's decision) `tools/check.sh full` passes (Debug, ASan and TSan 689
tests each with 70 skipped, Release 832 with 69 skipped on the Mac's three backends, Vulkan through MoltenVK,
`wasm-node` 205 under Node.js with 9 skipped, the iOS Simulator 523 with 70 skipped, the Xcode project, a new
game) and `step web` passes in headless Chrome on the Mac (the demo's batch 806 passed, 0 failed, 41 captures
within the thresholds). None of it has run on a phone. Version 0.16.0 (2026-11-13; `docs/releases/v0.16.0.md`)
keeps the default user directory of a browser build in IndexedDB (IDBFS, one database per app, loaded before the
game's `init` within 5 s, stored after each write; in memory without IndexedDB): asked for after Outpost 0.2.0's
save was lost at a reload of its page. On its tree before the commit `tools/check.sh release` passes (Debug, ASan and
TSan 689 tests each with 70 skipped, Release 832 with 69 skipped on the Mac's three backends, `wasm-node` 205 with 9
skipped, the iOS Simulator 523 with 70 skipped, the Xcode project, a new game, the demo's package) and `step web`
passes in headless Chrome on the Mac (the demo's batch 806 passed, 41 captures within the thresholds, the user files
kept across three loads of the demo). Version 0.17.0 (2026-11-13; `docs/releases/v0.17.0.md`) adds deferred assets:
`quench_add_game(... DEFERRED_ASSETS <pattern>...)` leaves files out of a web page's `.data` package, beside the
page in `<name>.assets/`, fetched while the program runs (`fs::requestAsset`, `fs::assetState`; at most two at a
time, one retry): asked for so that Outpost's page loads 21 MB before its first frame instead of 87 MB (its music
fetched later). On its code before the version number changed `tools/check.sh full` passes (Debug, ASan and TSan 690
tests each with 70 skipped, Release 833 with 69 skipped, `wasm-node` 206 with 9 skipped, the iOS Simulator 524 with
70 skipped, the Xcode project, a new game) and `step web` passes in headless Chrome on the Mac (the deferred case
10 of 10: one file fetched and read, one answered with 404 ends failed). Version 0.18.0 (2026-11-13;
`docs/releases/v0.18.0.md`) adds the foundation of an in-game assistant, asked for Outpost (a player's own API key, a
typed or spoken request, a language model that operates the game through tools the game registers): `quench_net`,
microphone capture (`audio::Microphone`, `quench_add_game(... MICROPHONE "reason")`) and `quench_assistant`, and
`quench::json` decodes `\u` surrogate pairs. On its code before the version number changed `tools/check.sh full`
passes (Debug, ASan and TSan 771 tests each with 70 skipped, Release 917 with 69 skipped, `wasm-node` 275 with 11
skipped, the iOS Simulator 594 with 70 skipped after one test's bound was fixed, the Xcode project, a new game) and
`step web` passes in headless Chrome on the Mac (hello's network check 18 of 18, the fake microphone 13 of 13). Version 0.19.0 (2026-11-14; `docs/releases/v0.19.0.md`) adds a live,
full-duplex spoken conversation with OpenAI's GPT-Live, asked for by the user for Outpost: a WebSocket client in
`quench_net`, the microphone's streaming mode, `audio::VoiceStream` and `assistant::LiveSession`. On its code before
the version number changed the full gate passes step by step (Debug, ASan and TSan 820 tests each with 70 skipped,
Release 967 with 69 skipped, `wasm-node` 317 with 12 skipped, the iOS Simulator 636 with 70 skipped, the Xcode project,
a new game) and `step web` passes; four short sessions against the real service on the Mac. The 0.19.1 patch
(2026-11-14; `docs/releases/v0.19.1.md`) fixes two defects Outpost found against the real providers: every text a
provider sends passes through one scrubbing function (`net::scrubSecrets`, `assistant::redact`: the key, any `sk-`
token masked or whole, any `Bearer` token become `<key>`) before it is logged, kept or handed to the game, and the
OpenAI preset sends `max_completion_tokens` and `reasoning_effort: "none"` (new settings `maxTokensField`,
`reasoningEffort`; a model that does not know the effort gets its round again without it); its gate was the format
check, the Release tests and `wasm-node` (no debug, sanitizers, iOS, xcode, new game, package or web: no platform
code changed).

Stage 16, water (since 2026-12-03, the user's request; part 1 of 4, the sea's surface and its light, committed on the
branch `water` (`892c17f`), parts 2 to 4 below it committed after it on the same branch in the evening; released with
0.21.0 the same night, see the paragraph after this one): `quench_water` (headless: a sea state of wind, fetch, depth, swell and
choppiness, a JONSWAP spectrum with the TMA depth correction and a directional spreading sampled in up to 4 cascades,
deterministic and periodic, the surface by an inverse FFT on the CPU with height, normal, displacement and rest
position queries on the moved surface, the modes' motion shared with the shaders in `shaders/quench/WaterField.h`) and
the water in `quench_render` (`Scene::setWater`, `RenderSettings::water` with three quality levels; nothing of it runs
until a scene has a water: the waves by compute where `gpu::Caps::computeShaders`, else from the CPU with 64 modes at
most; rings of one grid around the camera to the horizon; drawn after the opaque surfaces and the sky with copies of
the image and the depth: Fresnel reflection of the sky and the sun, refraction, absorption and scattering by depth,
light through crests, crest foam, shadow maps, the clouds' shadow, fog; the frame's point and spot lights on it by
their screen tiles: a glint, their light on the foam and the light the water scatters toward the viewer, so a lamp
under the water glows in the water's colour, without shadows; not in the ray tracing structures or the path tracer's
frame), the demo's Water section (20) with its batch part, two golden captures per backend and a check item (its
Weather presets put the engine's rain, snow and a thunderstorm over the sea; they fall through the air and on the
island, the water does not know them yet; a Night with a moon, Lamps on the pier, on the boat and under the water, a
Storm sea of 28 m/s and a camera that follows the boat), `docs/water.md`. Run on the Mac only, offscreen: its tests
and render cases on the three backends (Vulkan through MoltenVK), the headless part under Node.js, costs on the native
Metal backend (`Medium` 1.3 to 1.8 ms of GPU time at 1080p, `High` about 5; `docs/performance.md`, "Water"). Its tests
and render cases also pass in the iOS Simulator (SDL GPU's Metal driver and the native backend there), and `step web`
passes in headless Chrome on the Mac (the demo's batch 920 passed, 0 failed, 47 captures within the thresholds, the
water's two among them, its waves by compute). The lights on the water, the night, the lamps and the Storm sea were
added in the afternoon of 2026-12-03, after those gates: a render case and the demo's batch on the Mac's three
backends, the render case in the iOS Simulator (both Metal backends there) and `step web` once more in headless Chrome
on the Mac (the demo's batch 940 passed, 0 failed, 47 captures within the thresholds), not in the Debug or sanitizer
builds; 12 lamps over the water in view add 1.6 to 1.8 ms to the water's GPU time at 1080p on the native Metal
backend (`docs/water.md`, "Cost"). Offscreen clips of it were shown
to the user on 2026-12-03; nobody has looked at it in a window. Not built or run with it: an iPhone, Windows. Parts 2
to 4 (the same afternoon, the user's request to go on with everything of the water that was not built;
`docs/water.md`): shores (`InstanceDesc::waterBed`, `Scene::setWaterBed`: a bed map of the depth over the marked
instances in two squares around the camera, the waves fading toward the waterline as `water::Waves::shoal` has it,
surf foam, a soft waterline), the scene's reflection by a march through the copied depth and caustics from the
surface's curvature (`Medium` and `High`; `RenderSettings::waterReflections`, `waterCaustics`), the rain's rings and
the gusts on the water with a scene's weather, wakes (`Scene::addWake`, `setWake`, `removeWake`: a simulated map of
128 m around the camera that up to 16 bodies write into; `RenderSettings::waterWakes`), `quench::Buoyancy` in
`quench_physics` (on Jolt's buoyancy impulse; a game hands it the water at a point), the view from under the surface
(a fullscreen pass for the water between the eye and the scene, the underside with the sky in Snell's window and the
mirror outside it) and a water with an end (`WaterDesc::centre`, `halfExtent`; its own fragment entry and pipeline);
the demo's section marks its island as the bed, casts its boat off as a floating body with a throttle, a rudder, a
wake and spray, and has a view under the water (its batch part 86 checks; `demo_water.png` renewed on purpose). Run
on the Mac only, offscreen: the 11 water render cases, the 10 headless water cases and the 8 buoyancy cases in
Release on the three backends (Vulkan through MoltenVK) and, by `ctest -L "water|physics|render"`, in the Debug, ASan
and TSan builds (333 tests each, 46 skipped; not those presets as a whole); the demo's water part on the three
backends and in the Debug build on both Metal backends; the whole Release CTest before the last changes (1056 tests,
69 skipped) and the water, buoyancy and demo tests after them (203, of which `demo_cycle_vulkan` failed its memory
bound); the headless parts under Node.js (351 tests, 12 skipped); the iOS Simulator's tests (697, 70 skipped; both
Metal backends there); `step web` in headless Chrome on the Mac (the demo's batch 982 passed, 0 failed, 47 captures
within the thresholds); `step new-game`. With them the water at `Medium` takes 2.9 ms of GPU time over the demo's
lagoon at 1080p on the native Metal backend (1.2 in part 1) and 2.1 to 2.3 on its open sea. Offscreen clips of parts
2 to 4 were recorded on 2026-12-03 (the user has seen the earlier clips of part 1, not these); nobody has looked at
them in a window, and nothing of the water has run on an iPhone or on Windows. Not built: rivers along a path with a flow map, more than one water in a scene, the
water in the ray tracing structures. Open after its gate and fixed before the release (`devlog/2026-12-03.md`): `demo_cycle_vulkan`'s memory
bound failed on Vulkan through MoltenVK with 20 sections in the cycle (unstable since 0.18.0), and the Debug, ASan and
TSan demo smoke runs aborted in the ECS section on a Flecs assertion that was there since 0.20.0 (those gates did not
run for 0.20.0 to 0.20.2). The evening of 2026-12-03, after the user's look at the night clips (`docs/water.md`,
`docs/weather.md`): a lamp's glow in the water no longer steps in brightness over high waves (its share of the way
in the water follows the lamp's depth, not the surface's height at the pixel); the rain's streaks and splashes take
from what is behind them at most as much light as they send themselves (no dark lines over a glow at night; one copy
of the image a frame while drops are near); the frame's point and spot lights light the drops, their splashes and
the snow's flakes (no shadows; a lamp under a sea through the water), so rain shows in a lamp's light at night; and
on a scene's water each drop leaves a splash beside its rings (drawn by the water, lit as the foam, near the
camera). Four render cases for them; `ctest -L "render|water|demo|physics|weather"` in Release on the Mac's three
backends (Vulkan through MoltenVK): 517 tests, none failed; the demo's three rain captures stay within the
thresholds of their golden images (at most 0.033 levels apart on average, largest 8), which were kept. Not run
with them: Debug and the sanitizer builds, the iOS Simulator, a browser; stills were shown to the user, nobody has
seen them in motion. Later that evening (the user found the shoreline too sharp and geometric; `docs/water.md`,
"Shores"): the wash (the water runs up a shore as a thin sheet and drains back: the surface's mesh stands the
washes' reach over the level near a shore, `RenderStats::waterWash`, and each pixel takes the water that is there at
the moment; a line of foam at its edge, wet ground and a film that mirrors the sky behind it), thinner surf foam, the
demo's island with a beach profile, cusps along its waterline and a sand surface of its own
(`examples/demo/shaders/sand.hlsl`), and, after the user found the foam to look like cracked ice, the foam drawn as
round bubbles that open in a cover (soft flakes and torn strands instead of a net of cell walls) for the whitecaps,
the surf, the wakes and what a wash leaves. Also `AudioSystem::stopMusic` ends every track of the music (it left the
track under a crossfade, or under a track that had not started, playing; `docs/audio.md`). A render case for the
wash, an audio case for the stop, the demo's water part (89 checks) and `ctest -L "render|water|demo|weather"` in
Release on the Mac's three backends (Vulkan through MoltenVK): 506 tests, failed only the known `demo_cycle_vulkan`
after `demo_water.png` and `demo_water_sea.png` were renewed on purpose. Stills were shown to the user; nobody has
seen it in motion.

Version 0.21.0 (2026-12-03, late evening; `docs/releases/v0.21.0.md`) is the water above and two more sections of the
demo: 21 `music` (Music on demand: three tracks in `examples/demo/assets/music/`, generated by the author in Suno,
with their own `CREDITS.md`; deferred in the web build, fetched when asked for, streamed and crossfaded; its checks
measure the mix, nobody has listened to it) and 22 `assistant` (a language model operating a small workshop scene
through six tools the section registers; by default a scripted provider that answers through `net::FakeNetwork`, so
the request, the stream parser, the tool calls and the schema check run and nothing leaves the device; Live asks an
OpenAI-compatible provider with the player's own key, which stays in memory, is never written or logged, and cannot
start in an automated run: it has sent no request yet). With it came the fixes its gate asked for: a system of
`quench_ecs` writes through its stage (`it.stage()`; the demo's ECS section wrote through the world and aborted in
Debug builds since 0.20.0), the app runs every frame and event inside an autorelease pool on Apple platforms
(`src/app/AutoreleasePoolApple.m`: SDL's main callbacks have none on macOS, and a frame's objects stayed alive under
Metal's validation layer), and the demo's memory check has three bounds (the scenario values `memory_cpu_mb` and
`memory_unpooled_mb`: SDL GPU's Vulkan driver keeps GPU memory in blocks of 64 MiB). On its code before the version
number changed `tools/check.sh full` passes (Debug, ASan and TSan 915 tests each with 70 skipped, Release 1082 with
69 skipped on the Mac's three backends, Vulkan through MoltenVK, `wasm-node` 356 with 12 skipped under Node.js, the
iOS Simulator 712 with 70 skipped, the Xcode project, a new game) and `step web` passes in headless Chrome on the Mac
(the demo's batch 1168 passed, 0 failed, 49 captures within the thresholds; the Music on demand page 62 passed). The
README shows two frames of the demo's water and links a video of offscreen frames that is attached to the GitHub
release. As released the water adds 3.2, 5.9 to 6.0 and 9.5 ms of GPU time to a 1080p frame over the demo's lagoon at
`Low`, `Medium` and `High` on the native Metal backend and 2.0, 3.9 and 7.3 ms on its open sea (offscreen, two runs
after the gate; 1.5 ms more at `Medium` over the lagoon than in the afternoon, of which half reads in ranges whose
work did not change, not looked into; `docs/water.md`, "Cost"); the rain's range reads what it did before the lamps
lit it. Not run with it: an iPhone, Windows (MSVC has not compiled it), a window on a screen; nobody has listened to
anything of it.

The 0.21.1 patch (2026-12-04; `docs/releases/v0.21.1.md`; `docs/water.md`, "Shores" and "Wakes") is three fixes
of the water's look, all found by the user, and one of the demo. In the video of 0.21.0 the user found the wash
"very mathematical" (its foam filled a stretch of shore at once, twice a turn: caught in space-time images of a
60 Hz offscreen recording) and the boat's wake a sharp white stripe: the wash is now one wash a turn whose front
runs up from the waterline and slows, leaves its foam at the top and drains, with foam that travels with the water
and the surf's lines arriving with it; a wake is a stern wash as wide as the hull, uneven, over paler aerated water
that outlives it (the wake map's fourth channel). In the demo's window (2026-12-04, the first look at the water in a
window) the user found that the higher the sea, the farther out from a shore all of its water lay flat: one share
faded every wave by the whole sea's height. Now a bed takes the long waves first: each cascade's waves are whole
from 1.25 times the height of the sea that they and every shorter wave make (`Waves::heightFrom`, `wholeDepth`,
`shoal(depth, cascade)`, `shoals(depth)`; `water::BandShares`; `Surface`'s queries take the shares; the uniform
`WaterDrawUniforms::shoal`), so a storm's swell ends far out over a shelf and its chop reaches the beach. The demo's
Music section turns its records clockwise seen from above and moves a deck's needle from the record's edge to its
label over the track (they turned the other way, the needle in one place).
On its tree before the commit `tools/check.sh full` passes (Debug, ASan and TSan 918 tests each with 70 skipped,
Release 1085 with 69 skipped on the Mac's three backends, Vulkan through MoltenVK, `wasm-node` 356 with 12 skipped
under Node.js, the iOS Simulator 714 with 70 skipped, the Xcode project, a new game); `demo_water.png` was renewed
on purpose, for the wash and again for the waves over the shallows; the water over the demo's lagoon costs about
0.6, 0.8 and 1.5 ms more of GPU time than in 0.21.0 at `Low`, `Medium` and `High` at 1080p on the native Metal
backend (offscreen; nothing where no marked bed is in view); its `step web` run and the deployment are in
`devlog/2026-12-04.md`. Not run with it: an iPhone,
Windows; nobody has seen the waves over the shallows or the decks in a window (offscreen stills and clips only; the
user looked at clips of the wash and the wake on 2026-12-03: "all fine, better"). The tag, the web demo, the Mac
package and the release video are of this version.

Windows (since 2026-11-09, the user's request; developed in the branch `windows-build`): the engine, the sample and
the demo build with MSVC (`/W4 /WX`) on GitHub's `windows-2025` runner (`.github/workflows/windows.yml`, the
`windows-release` preset). There the headless tests pass, and the GPU, app and demo tests, the demo's weather,
particles, navigation and mix checks and the packaged demo's smoke run pass on SDL GPU's Direct3D 12 driver over the
runner's only adapter, Microsoft's software rasterizer (WARP), with the Direct3D 12 debug layer. Nothing has run on
real Windows hardware, on Vulkan on Windows or with ray tracing there yet. Next: the user's run on their PC (an
NVIDIA RTX GPU), then a native Vulkan backend with ray queries and a native Direct3D 12 backend with DXR (stage 15
of `docs/roadmap.md`; `docs/platforms.md`, "Windows and Linux"). On 2026-12-04 the user said that they have
no Windows PC of their own: a machine rented by the hour takes its place (an AWS instance with an NVIDIA GPU;
`tools/windows/setup_machine.ps1` sets it up, `tools/windows/check.ps1` builds and checks the engine there;
`docs/platforms.md`, "A rented Windows machine with a GPU"). Neither script has run yet, and no machine has been
rented: the user's AWS account has a budget alert and a role for the machine since 2026-12-04, and its request for
a GPU quota (4 vCPUs in Stockholm) was refused by AWS that day and granted on appeal (the quota is 4 vCPUs since
2026-12-10: one `xlarge` GPU machine at a time). On 2026-12-10 every launch of `g4dn.xlarge`, `g6.xlarge` and
`g5.xlarge` there was refused by AWS for capacity (13 tries, every zone; the security group `quench-ssh` was made for
it): none has been launched yet.

The web (since 2026-11-10, the user's request; experimental; published at <https://m-brtn.github.io/Quench/> by
`tools/publish_web.sh`, at every release; the site's `games/outpost/` is the page of Outpost, an experimental
micro game whose source is `games/outpost`, published by its own
`tools/publish_web.sh` and kept by the engine's script): the `web` preset builds
the engine, the sample and the demo as single-threaded WebAssembly for a browser, on a WebGPU backend of the
engine's own (`src/gpu/webgpu`, on Emscripten's `emdawnwebgpu` port; SDL GPU has no WebGPU driver, and the open pull
request libsdl-org/SDL#16020 was tried and dropped), with WGSL shaders translated from the SPIR-V by Tint at build
time and sound through miniaudio's Web Audio backend. Run only in Chromium on the Mac (WebGPU over Metal):
`tools/check.sh step web` runs hello's check scenario (21 passed) and the demo's whole batch (757 passed, 0 failed,
no WebGPU error; 41 captures within the thresholds of the Mac's Metal golden images) in headless Google Chrome 157,
and a few seconds of each page on the path a person's page takes; every demo section was also opened once in
Cursor's built-in Chromium. No ray tracing, GPU timing, HDR output or threads there; the user directory is in
memory. In Safari 27.0.1 on the user's Mac the
user saw the demo run (2026-11-10, with a patch of SDL's canvas probe, since replaced by a CSS size the app gives
the canvas; that build, 0.13.0, stayed black in about 1 of 3 to 5 loads until a resize, frames rendered but not
shown by Safari: since then the WebGPU backend configures the canvas once more after 20 frames, none of 9 pages
black in Safari afterwards); Playwright's headless WebKit 27.2 passed the demo's batch. Not run in Firefox or on another system. On a phone only by the user, Outpost's page on an iPhone (user report, 2026-11-10: 30 to 40 frames per second, the phone gets warm; before the changes for phones above, which have not run on one); nobody has listened to it in a browser (`docs/platforms.md`, "Web (WebAssembly)";
`docs/app.md`, "Web runs").

The stack: SDL3 (window, input), SDL GPU (Metal on Apple platforms), Metal directly (the native backend, MetalFX)
and, in web builds, WebGPU directly (Emscripten's `emdawnwebgpu` port)
with one HLSL shader source compiled at build time (glslang; DXC, built from source, for ray queries; Tint, built
from source, for the web's WGSL), Jolt Physics,
Dear ImGui (diagnostics), GLM, enkiTS (jobs), xxHash (asset IDs), meshoptimizer, bc7enc_rdo's BC7 decoder,
mikktspace and Basis Universal's transcoder (assets), miniaudio (sound decoding, Vorbis through its stb_vorbis, the reverb through its verblib, and device output),
the SADIE HRTF set (from Resonance Audio's repository, reduced to a table in `quench_audio`), ozz-animation (the animation runtime and the offline library
that builds skeletons and clips), Tracy (profiling, only with `QUENCH_TRACY`; its `tracy-capture` and
`tracy-csvexport` with capstone, Zstandard and PPQSort); the cooker adds fastgltf, stb_image, astc-encoder and Basis
Universal's encoder at build time. Pins, planned additions and
their licences: `docs/dependencies.md`.

`examples/squall` is Serein Baths, a standalone pool court in a coastal squall. It uses the retained renderer,
weather audio, bounded water, wind-driven palms and scanned surface materials. Its controls and build target are in
`examples/squall/README.md`, its asset credits in `examples/squall/materials/CREDITS.md`, and its scenarios are
`squall_storm`, `squall_settings` and `squall_options`. Since 2026-12-09 (after 0.22.0; all of this paragraph was released with 0.23.0 on 2026-12-11) a bounded water is a basin
(`docs/water.md`, "Basins": waves by the fetch over it, walls that send them back, a first patch of 16 dominant
waves read three times with random shifts so that its repeats do not show; a young sea's spreading held at an
inverse age of 2.5 and its peak sharper; a slosh of waves of metres that gusts rock the whole basin by,
`WaterDesc::gustiness`, and the wind's chop rising and falling with the weather's gusts) and Serein Baths has a settings menu (graphics quality, the GPU backend, which starts the game again with the menu's
choices as start options, render scale, six weather presets, four times of day); run on the Mac only, offscreen
(`devlog/2026-12-09.md`). The same evening: a point or spot light draws its lamp's image in smooth surfaces beyond
its range (`LightDesc::highlightRange`; `docs/render.md`, "Lamps' images in smooth surfaces": reflection rays pass
the lamp, and the resolve of the screen-space reflections holds a lone bright ray down), so Serein Baths' bulbs and
pendants show in the wet court as streaks where reflection rays gave dots that changed every frame, and its
thunderstorm flashes about every 12 s within 15 km (it was a strobe); offscreen stills on the Mac only, nobody has
seen it in motion. The user found that first image unreal (it was as bright as the light is strong, far brighter
than the lamp): since 2026-12-10 the image is as bright as the lamp glows (`LightDesc::highlightRadiance`) and
takes the place of the light's own highlight on smooth surfaces, Serein Baths' globes glow 8 times as bright, and
the streaks were compared with the mean of 240 frames of reflection rays (`devlog/2026-12-10.md`); offscreen on the
Mac only. The user then looked at the game's window on the Mac (2026-12-10) and found the same dots in the pool's
water and the image's missing shadow a mistake: since then a frame that traces rays shadows the image by what
hides the lamp (`RenderSettings::lampImageShadows`, one channel of the local lights' ray-traced shadows; without
ray tracing ambient occlusion only), and a scene's water passes such a lamp's globe in its reflection of the screen
and draws the lamp's glint itself; offscreen stills and a clip on the Mac's native Metal backend, the two render
cases on the Mac's three backends, not looked at in a window. The user then found the wet daybed and paving
shimmering with dark patches: since then wetness, puddles and the snow cover follow how far down the rain has
reached lately (a memory of the rain occlusion map; `docs/weather.md`, "Rain"), not this frame's shadow of the
swaying palms, and the rays of the indirect light take neither glow nor light from a lamp's own mesh (a probe ray
that met a pool lamp's lens lit the court for seconds; `docs/render.md`, "Lamps in the indirect light"); measured in
offscreen series and the render, demo, weather, water and game tests on the Mac's three backends, not looked at in
a window (`devlog/2026-12-10.md`). After the user's references the same day its pool has a round south end with
curved entry steps of white render and cobalt nosing tiles, a coping, grating and deck cut to the curve, and water
about as clear as pure water (its murky water hid the floor across the pool); the water is still the engine's
rectangle under the deck at the round end's corners. Offscreen stills on the Mac only. Then (the user's request) the
steps' ends have their row of tiles on top too, and an air mattress and a swim ring drift on the pool: `quench_physics`'
`Buoyancy` on the CPU copy of the pool's long waves (`water::Surface`, its first cascade at 32 modes a side; the
water damps their bobbing and tilting, which shivered with the chop; glossy colourful vinyl) and
`WindDrag` in the weather's wind, the pool's walls and ladders as static bodies; offscreen stills and a clip on the
Mac's native Metal backend and the game's checks, not looked at in a window. After the user's photos the mattress is a
yellow welded one and the ring a donut whose print the game paints at startup (`DonutPrint.cpp`), of vinyl that the
light shines through, and gusts of about 7 m/s lift them as flat plates out of the water onto the court, where its
furniture stops them (`float_flights`); offscreen stills, a clip and the game's checks, not looked at in a window.
After the user's photo of a classic pool mattress it is one of translucent lemon vinyl (1.83 x 0.69 m, five flat
tubes, a puffy pillow, a thin flange; an alpha-blended material with its own tinted shadow), and a float that the
wind presses against the downwind wall no longer leans on the coping: the air climbs the wall's step and presses on
the part of it over the deck, so it tips onto the deck (in the squall and the thunderstorm within about a second;
in rain and calm it stays afloat); 60 s logs in four weathers, a clip and stills offscreen, the game's checks, not
looked at in a window.
The user then found the pool still clear by the wall and murky toward the middle, and its floor without the light of
the waves: a bounded water at `Medium` and `High` now follows the line of sight bent at its surface to the floor
(`docs/water.md`, "Seen to the floor"), a basin can have a stir of decimetre ripples in any weather
(`WaterDesc::stir`; a basin's caustics take its first cascade), and Serein Baths has caustics on and a stir of 8 mm;
offscreen stills and clips, the water, render, physics, game and demo tests on the Mac, its cost not yet measured.
The user then found the garden's broadleaf trees modelled like those of very old games, and a first rework stamped
and as dated: the garden now has four species (tropical almond, Alexandrian laurel, sea grape tree and shrub) in 15
meshes, each grown from a plan of foliage clumps toward which its limbs divide, with the scanned leaflets of the
deck's planting darkened by the sky each leaf sees, planted at random in groves with a shade of green per tree
(`examples/squall/Vegetation.cpp`); about 3 to 4 ms more GPU time at Ultra in views of the garden on the Mac's native
Metal backend, offscreen stills and clips and the game's checks, not looked at in a window.
The user then found the refraction broken on the round end's steps (teeth along the wall, cut nosings): a basin has
no wash now (its least reach lifted the mesh over shallow steps and by the walls, where the view was not bent), and
a water with an end has the bed map's finer square over itself (`docs/water.md`, "Shores"); offscreen stills, the
water, render, game and demo tests on the Mac.
In the game's window (2026-12-11) the user still found the nosings broken, seen from the west deck about 15 m away:
there the near wall hides from the camera what the bent line of sight reaches, and the bend is now taken toward
the last place the image shows under the water as it is at the screen's edge (`docs/water.md`, "Seen to the
floor"); an offscreen clip of that view, the water, render, game and demo tests on the Mac, not looked at in a
window. The same night the user asked why its frame is so slow: the rain's occlusion map is no longer drawn in a dry
spell (`docs/weather.md`, "Rain"; 1 to 3 ms of a 1080p frame), and the rest was measured, not changed: at 1080p in
the view from the west deck the frame takes about 47 ms at `Ultra` (its ray-traced reflections, probes and
occlusion together about 25 ms, the palms and broadleaf trees 13 to 19 ms, the pool at `Water::High` 9 to 10 ms)
and about 25 ms at `High`; in a window on a Retina screen the game renders at the screen's pixels (98 ms at
2812 x 2036); `devlog/2026-12-11.md`. Then (the user's request to make that adjustable) its settings have a Details
part with each of a level's parts on its own (shadows, occlusion, indirect light, reflections, the water, its
reflection of the court, caustics, clouds, rain, palms and trees; Custom when one differs from the level; what the
device cannot run greyed out; `--graphics KEY=VALUE,...`, the scenario command `graphics`), a render scale from 25 %
and an upscaler (bilinear or MetalFX's), a window of far more pixels than 1080p (a Retina screen's) starts at about
1080p's pixels with MetalFX's temporal upscaling, and each palm and broadleaf tree has three meshes chosen by how
long its leaves look on the screen (Full, High, Ultra's choice, Medium, Low): at 1080p in the west deck's view
Ultra's frame takes about 45 ms with High plants against 48 with every plant whole (8 against 12 million
triangles; 43 against 49 ms in the second viewpoint), and at 2812 x 2036 its frame about 51 ms against 112;
offscreen on the Mac's native Metal backend while other programs used the GPU, the game's checks, not looked at in
a window. A screenshot of the user's window then showed the round end's steps spread far out from the wall, as
offscreen frames show them at `Water::Low` and, until then, with the scene's reflection off (which the new menu can
do: the water's bent view of its floor was taken only where that reflection was marched); it is now taken at
`Medium` and `High` either way (`docs/water.md`, "Seen to the floor"; offscreen stills; the user's settings at the
time are not known). Four more screenshots from the west deck then showed the steps' nosings in dashes
and streaks by the near wall ("I don't think our refraction works right"): what the bent line reaches there is
hidden by the coping or off the screen, so the frame's image does not hold it. Since then a frame that can trace
rays traces the floor of a water with an end (`RenderSettings::waterRefraction = WaterRefraction::RayTraced`,
default `Screen`; `rt_water_fs`, one ray a pixel bent by flat water, its hit shaded as a reflection ray's with
textures at the mip level of the ray's footprint; the water's waves choose which pixel's ray a fragment reads, the
waves the screen resolves bending the view and finer ones blurring it; `docs/water.md`, "The floor by rays"), and
Serein Baths has it in its Details ("Pool floor through the water", `water-refraction=screen|traced`; traced at
Ultra and High). Offscreen stills of four deck views in a clear day, a squall and at night on the Mac's native Metal
backend, both ways side by side; 1 to 5 ms of a 1080p frame at High and up to 10 at Ultra, measured while the
game's window was open on the same GPU; not looked at in a window or in motion. After 0.23.0 (2026-12-11, released
as 0.23.1 the same day), from the user's screenshots of the game's window: the inner face of an open parasol's hem no longer
takes the sun (the sailcloth's tinted shadow leaves out what hangs right behind it, and the sun came through in
teeth of the shadow map's texels; a rule of the game's cloth shader), and rays pass the back of the single-sided
instances of a surface that moves its vertices (`SurfaceDesc::shadowVertexShader`; `docs/render.md`, "Surface
shaders"): a swaying palm's lee side is drawn inside the trunk the rays meet and was black under ray-traced
occlusion. Offscreen stills on the Mac's native Metal backend, the render, game and demo tests on the Mac's two
Metal backends; not looked at in a window. After 0.23.1 (2026-12-11, released as 0.23.2 the same day; the user's request for a few
imperfections): dust and dirt where things stand on the court's paving, by a contact map baked at startup from the
architecture's meshes (a thin broken line in most joints, a film in some stretches, soil, a green cast, splashes and a
few runs by the planting beds and the palms' wells; `contactMap` in its `Architecture.cpp`, the stone's shader,
`shaders/GardenBeds.h`), its chaises' cushions have a finer mesh, uneven folds and arms that clear them, its side tables and parasol bases are
turned limestone with two espresso cups on their saucers on some, a nearly empty drink can stands on one table until a squall's gusts take it (the floats' physics
world, `can_adrift`), and the edge of a translucent caster's tinted shadow is no longer a staircase of texels
(`shadowTransmittance`); offscreen
stills on the Mac's native Metal backend and the game's checks, not looked at in a window.
After 0.23.5 (2026-12-11, released as 0.23.6 the same day; the user's screen recording of another game's pool in a storm, "ours does
not look like theirs yet"): a basin can hold more of the wind's energy than one run of the wind gives a sea
(`WaterDesc::buildUp`: the chop of a fetch that many times longer; `docs/water.md`, "Basins", the build-up), the
eddies of a court cross a basin's water as cat's paws, patches of ripples with smooth lanes between them (with
`WaterDesc::gustiness` and a scene's weather; "Cat's paws"), and the rain's rings on a bounded water spread to two
to four decimetres, fewer of them; a water with an end mirrors the scene only where it is smooth enough to be a
mirror (one ray a pixel broke the image into a grain all over a storm's chop; "The scene's reflection"). Serein
Baths builds its chop up in a storm (4 times in the squall: about 7 cm
high in crests 0.6 m apart, against 3 cm and 0.25 m) and lights its pool lamps from dusk to dawn only. Offscreen
stills and clips on the Mac's native Metal backend beside the user's recording, the water, render, physics, game and
demo tests on the Mac's two Metal backends (381, none failed), the headless tests under Node.js (363, 12 skipped);
its cost not measured; the user looked at the game's window afterwards ("seems fine"). The squall's water is
still paler than the reference's (its sky and haze are), which was not changed.
After 0.23.6 (2026-12-12, not released; the user's request with reference screenshots of real hotels' pool
courts): the court is no longer a square on one level (`examples/squall/Court.h`: the outline, a bar terrace 0.39 m
and a north terrace 0.65 m over the deck, flights of steps, 17 rendered planters, piers, a pergola), with clipped
hedges on 16 runs, hibiscus, bananas, agapanthus and bromeliads in the planters and 14 pots, a fitted-out bar
(`BarFit.cpp`), café tables with hurricane candles (`TerraceSets.cpp`), pool fittings, a shower and 10 lanterns
(`CourtProps.cpp`); the old loungers, tables, parasols and daybeds placed again. Built by staged agent workflows with
an independent critic per module; offscreen stills and two clips on the Mac's native Metal backend, `ctest -L
squall`; not looked at in a window. Its frame costs about 6 ms more at High and Ultra in the court's views at 1080p
than before (`devlog/2026-12-12.md`), over its plan's +3 ms.

## Platforms

macOS and iOS come first: the available hardware is a Mac with an Apple M4 Pro and an iPhone 18 Pro Max. Windows,
Linux, Android and the web (WebAssembly) are later targets. Their foundations are laid now (see "Portability rules"),
but they are not worked on until the user asks. The user asked for Windows on 2026-11-09 (Direct3D 12 and Vulkan,
hardware ray tracing required; the user has a Windows PC with an NVIDIA RTX GPU: not so, the user on 2026-12-04, see
"Windows" above) and for a web build on 2026-11-10
(experimental).

Claim only platforms that were actually run, and say how (for example "iOS Simulator only" or "Vulkan through MoltenVK
on the Mac"). Status, constraints and open questions per platform: `docs/platforms.md`.

How each backend is verified:

- **Metal**: on the Mac and on the iPhone. Agents can install and launch apps on the iPhone through `devicectl` (ask
  the user first; the phone must be unlocked) and read their console and the files they write, but cannot see the
  device screen: ask the user to check what is on it and record their report as a user report in the devlog.
- **Vulkan**: on the Mac only through MoltenVK, a translation layer over Metal (Homebrew's `vulkan-loader`,
  `molten-vk` and `vulkan-validationlayers`; the `gpu_vulkan.*` CTest variant). It checks the SPIR-V path and the
  Khronos validation layer's core checks, not real Vulkan drivers: say so whenever Vulkan results are mentioned.
- **Web**: the headless modules are built with Emscripten and run as CTest under Node.js on the Mac (the
  `wasm-node` preset, single-threaded, with stack overflow checks). Node.js is not a browser: say "under Node.js"
  whenever those results are mentioned. The browser build (the `web` preset: the engine's WebGPU backend, since the
  pinned SDL 3.4.18 has none in SDL GPU) is verified by `tools/check.sh step web`: `tools/web_check.mjs` runs the
  pages' scripted checks in headless Google Chrome on the Mac (no window; WebGPU over Metal there) and compares the
  demo's captures with the Mac's Metal golden images. Say "in headless Chrome on the Mac" whenever these results
  are mentioned: no other browser, system or phone has run it, and what a page looks, plays and sounds like is the
  user's to check.
- **Direct3D 12**: on GitHub's Windows runner only (`.github/workflows/windows.yml`), whose only adapter is WARP, a
  software rasterizer, with the Direct3D 12 debug layer; on real hardware only by the user, on their PC. Say "on
  GitHub's runner, WARP" whenever these results are mentioned.

## Build and test

Requirements: CMake 3.28+, Ninja, Xcode with its command line tools, and the Metal toolchain for precompiled
metallibs (`xcodebuild -downloadComponent MetalToolchain`; without it the MSL source is embedded and compiled at
startup). The first configure of every preset downloads the pinned dependencies; the first configure with shaders on
a machine also builds the pinned DXC from source for the ray query shaders, once per machine (about 2 minutes on the
M4 Pro, about 365 MB of scratch space while it builds, 27 MB kept in `~/Library/Caches/Quench`; do not delete that
cache to save space, the next configure builds it again; `docs/dependencies.md`, "Added in stage 9").

```sh
tools/check.sh quick              # a small change: format, incremental release build, ctest of the touched labels
tools/check.sh full               # shared foundations, the end of a stage; tools/check.sh release adds the package
cmake --preset debug && cmake --build --preset debug && ctest --preset debug -j8   # also release, asan, tsan
cmake --preset headless && cmake --build --preset headless && ctest --preset headless -j8   # no SDL, no GPU
tools/format.sh --check            # tools/format.sh without arguments formats in place
# iOS: the shaders and assets are compiled by a macOS quench_shaderc and quench_cook from the host-tools preset
cmake --preset host-tools && cmake --build --preset host-tools
cmake --preset ios-sim-release && cmake --build --preset ios-sim-release        # or ios-device-release (libraries)
# Tests in the iOS Simulator, run through `xcrun simctl spawn booted` (build and ctest need a booted Simulator;
# `simctl boot` starts it without the Simulator app's window)
xcrun simctl boot "iPhone 18 Pro Max"
cmake --preset ios-sim-tests && cmake --build --preset ios-sim-tests && ctest --preset ios-sim-tests -j4
# Web check: headless tests as WebAssembly under Node.js, single-threaded (needs host-tools and Homebrew's
# emscripten; the preset points EMSDK_PYTHON at Homebrew's python3, Xcode's is too old)
emcmake cmake --preset wasm-node && cmake --build --preset wasm-node && ctest --preset wasm-node -j8
# The browser build (experimental; needs host-tools; the first configure builds Tint, about a minute): the sample
# and the demo as .html, served over HTTP (docs/app.md, "Web runs"); its checks in headless Chrome: step web
emcmake cmake --preset web && cmake --build --preset web
python3 -m http.server 8000 --bind 127.0.0.1 --directory build/web # examples/demo/quench-demo.html?--section&sky
# The sample: flags with --help; the benchmark (docs/performance.md) in Release with vsync, in a window on the screen
build/release/examples/hello/hello --onscreen --frame-size 1920x1080 \
    --script examples/hello/scenarios/benchmark.txt --audio-device null
# iPhone: an Xcode project with Automatic signing; install and launch with devicectl (docs/app.md, "iOS runs").
# The user's paid team (Xcode's accounts) with plain bundle ids; a free Personal Team: 3 apps, 7-day profiles
cmake --preset ios-xcode -DQUENCH_IOS_TEAM=<team id> -DQUENCH_IOS_BUNDLE_ID_SUFFIX=
xcodebuild -project build/ios-xcode/Quench.xcodeproj -scheme quench_device_tests -configuration Release \
    -destination id=<device udid> -allowProvisioningUpdates build                  # also -scheme quench_hello
# A new game from templates/game, built against this checkout and started once (offscreen)
python3 tools/new_game.py "My Game" ../my-game
# The engine demo (docs/demo.md), one section or the menu; its package for dist/ at the end of a stage
build/release/examples/demo/quench-demo --section shadows   # --gpu-backend metal: the native Metal backend
# Ray tracing and MetalFX options one by one on the native backend (docs/performance.md), on the screen
build/release/examples/demo/quench-demo --onscreen --frame-size 1920x1080 --gpu-backend metal --audio-device null \
    --script examples/demo/scenarios/raytracing_benchmark.txt
tools/package_demo.sh                    # --ios also builds a development-signed .ipa (ios-xcode, not installed)
# Tracy profiling (docs/performance.md, "Profiling with Tracy"): Release with QUENCH_TRACY, a capture offscreen and
# its zones per perf region in a CSV; never start Tracy's GUI (it opens a window)
cmake --preset profile && cmake --build --preset profile && ctest --preset profile -L "core|hello" -j8
python3 tools/tracy_capture.py --output build/profile/tracy/rt -- build/profile/examples/demo/quench-demo \
    --gpu-backend metal --frame-size 1920x1080 --audio-device null \
    --script examples/demo/scenarios/raytracing_profile.txt
# The asset cooker (docs/assets.md); games and the demo cook at build time through quench_cook_assets()
build/debug/quench_cook --help
```

Every test case is its own CTest test (`core.json_round_trip`, `physics.physics_sphere_settles`, ...) with its
module's label (`ctest -L animation`; labels: core, physics, assets, audio, animation, navigation, weather, particles, water, ecs, net, assistant, cook,
gpu, app, render, hello, demo; the variants on Vulkan through MoltenVK also have `vulkan`). A test executable runs one case by
name (`build/debug/tests/quench_core_tests json_round_trip`), all cases
without arguments, and lists them with `--list`. A case that cannot run in a build (threads in the single-threaded
web build) calls `QUENCH_SKIP` and is reported as skipped, not passed.

**Automated runs show nothing on the screen** (user decision, 2026-11-06): app runs with `--script`, `--capture` or
`--quit-after` are offscreen on desktops (a hidden window, frames rendered offscreen, no Dock icon, also as a bundled
app, no focus), take no input from real devices and make no sound (`docs/app.md`, "Offscreen runs"); test
executables create hidden windows only. Never start a run that shows a window (`--onscreen`, the benchmarks,
`QUENCH_WINDOW_TESTS=1`) without telling the user first. **No automated run or test opens a real microphone**
(2026-11-13): scripted runs use the fake source, the tests miniaudio's null backend, the web check Chrome's fake
media device; on this Mac a real input can put a permission prompt on the user's screen. The manual check
(`hello --mic-check SECONDS`, `docs/audio.md`) is the user's to run.

GPU tests (`quench_gpu_device_tests`) render small offscreen targets and check the pixels they read back. On the Mac
every case runs twice: `gpu_device.*` on the default driver (Metal, with the Metal API validation layer,
`MTL_DEBUG_LAYER=1`) and `gpu_vulkan.*` on Vulkan through MoltenVK (registered when Homebrew's `vulkan-loader` is
found; with `vulkan-validationlayers` installed, a validation error or warning in the output fails the case). With
the driver named in `QUENCH_TEST_GPU_DRIVER` (set by CTest) a missing device fails the case instead of
skipping it. On Apple platforms the GPU device and render cases run a third time on the native Metal backend
(`gpu_metal_native.*`, `render_metal_native.*`: `QUENCH_GPU_BACKEND=metal` with `MTL_DEBUG_LAYER=1`; also in
`ios-sim-tests`). The window cases (`window_present`, `window_swapchain_compositions`) need a window on the screen
for a swapchain: they are skipped unless `QUENCH_WINDOW_TESTS=1` is set (never in a default run or in
`tools/check.sh`), skipped in the iOS Simulator test executables (no app lifecycle there), and run in the iPhone test
app, which runs every case as `SDL_main`.

The apps' checks run in batches (`docs/app.md`, "Captures and golden images"): one offscreen process per GPU backend
runs every check of an app as a part of one scenario (`include`), and a CTest test per part checks the part's result
and compares its capture with `tests/golden/<backend>/<device>/<name>.png`. Hello: `hello_batch_<backend>` with
`hello_frame_*` (the frame at 1 s, `hello.png`) and `hello_input_*`; the demo: `demo_batch_<backend>` with
`demo_<part>_<backend>` per section, the layouts, the menu, the mix checks and the switch cycle (`docs/demo.md`,
"Checks"). Backends: `metal` (SDL GPU's Metal driver), `metal_native` (the native Metal backend, compared with the
same `metal` images except `demo_raytracing_native.png`, where ray tracing runs) and `vulkan` (through MoltenVK). The
section captures show the scene without the demo's windows; `demo_ui` and the compact layouts show the UI. Batches
and captures run in Release builds only (`QUENCH_TEST_CAPTURES`); Debug and the sanitizer builds run the unit and
headless tests and one demo smoke run. The renderer's own cases are `render.*` and `render_vulkan.*`.

All checks run locally; there is no CI (user decision, 2026-11-05). The one workflow on GitHub,
`.github/workflows/windows.yml` (on a push to `windows-build` or by hand; about an hour), builds the Windows
version and tries it on the runner's software adapter, with the demo as an artifact: a build, not a gate (user
decision, 2026-11-09). The gates are proportional to the change (user
decision, 2026-11-06); `tools/check.sh` runs them, offscreen:

- **A change inside a module, an example or a test (the default): `tools/check.sh quick`.** The format of the
 changed C and C++ files, an incremental build of `release` and `ctest -L` for the labels the changed files map to
 (`tools/check.sh quick demo render` names them; `--preset debug` for assertions), without the variants on Vulkan
 through MoltenVK (`gpu_vulkan.*`, `render_vulkan.*`, `hello_*_vulkan`, `demo_*_vulkan`: label `vulkan`, left out
 with `-LE vulkan`; user decision, 2026-11-06; `full` and `release` run them). Seconds, at most about a minute.
  Look at a capture when its check fails or its golden image changes, not at all of them every time. Add the one step
  that can break where the change can: `tools/check.sh step asan` or `step tsan` (threaded code), `step wasm` (a
  headless module), `step ios` (platform code), `step new-game` (what a game's build uses: `cmake/QuenchGame.cmake`,
  the template, the game skill), `step web` (the WebGPU backend, the WGSL shader path, the web parts of the app and
  of `quench_add_game()`, `quench_net`'s fetch backend; about 2 minutes after the first build; not a part of `full`). A change to profiling code (`Profile.h`, `cmake/QuenchTracy.cmake`, the zones)
  also builds the `profile` preset and runs its `ctest -L "core|hello"` (`hello_tracy_capture` records a capture).
- **Shared foundations (core, the job system and threads, the GPU layer, the app loop, the build and CMake) and the
  end of a stage: `tools/check.sh full`.** format; `debug`, `release`, `asan` and `tsan` (build and ctest each; the
  captures of every backend in `release`); `wasm-node`; `host-tools`, `ios-sim-release` and `ios-sim-tests`; the
  `ios-xcode` project generated into `build/ios-xcode-check` (`step xcode`: configure only, no build, no signing, no
  team; about 11 s, the first time about 4 minutes); `tools/new_game.py` into a temporary directory. `quick` says
  when a change touches a shared foundation, and when it touches other CMake files (then `step xcode`).
- **The end of a stage and a release: `tools/check.sh release`.** `full`, then `tools/package_demo.sh` (it reuses
  the release ctest's demo checks). The stage adds its section to the demo (`examples/demo`, with its part in the
  batches and golden captures for Metal and Vulkan through MoltenVK), and the package goes to `dist/` (user decision,
  2026-11-05): Release, `dist/QuenchDemo-<version>-<shorthash>-macos.zip` with the app, `LICENSE` and
  `THIRD_PARTY_LICENSES`; the script unzips the archive, starts the app once (offscreen) and saves a capture next to
  it (look at it). `--ios` also builds a development-signed `.ipa` into `dist/QuenchDemo-<version>-<shorthash>-ios.zip`
  (`ios-xcode`, signed by a paid team: `--team ID` or `QUENCH_IOS_TEAM`; it refuses a free Personal Team and installs
  nothing). `dist/` is not committed; say in the devlog which files it holds.
- **Code that can behave differently on the device:** also the device test app and the sample on the iPhone
  (`ios-xcode`, `devicectl`) after asking the user, and ask the user to check what is on the screen.
- **Rendering or frame-time-sensitive code:** the benchmark, compared with the numbers before the change (see
  "Verification"); it runs in a window on the screen (`--onscreen`).
- **The games are not built or tested in engine work** (user decision, 2026-11-05 21:34): neither
  `tools/check_games.sh` nor the games' own gates run unless the user asks. The engine is verified by its own tests,
  the samples and the demo. When asked: `tools/check_games.sh` builds every game against the local engine and checks
  only that each one starts, renders and quits with exit code 0 (`[--preset NAME] [trailforge] [ashfall]`; checkouts
  from `TRAILFORGE_DIR` and `ASHFALL_DIR`, default `../trailforge-public` and `../strategy`; each game builds in its
  own `build/quench-check-<preset>`); the games' full gates are TrailForge: `debug` + `release`, `ctest`,
  `tools/scenarios/full_check.txt`; Ashfall: `debug` + `release`, `ctest`, the capture check in its `AGENTS.md`;
  captures compared before and after with `compare_captures.py`. Problems inside a game are not fixed in engine
  work.

## Architecture rules

Details and rationale: `docs/architecture.md`.

- **Designed for any game, not copied from one.** The games are where code comes from, not the model for the engine.
  Code moved from a game is generalized: game concepts (vehicles, levels, combat, fixed material enums, game
  command-line flags) stay in the game, and the engine's names, layout and APIs are designed for any genre. A game
  keeps its behaviour when it switches to engine code (its gates and captures show it); the engine side does not have
  to keep the game's structure.
- **Names.** Namespace `quench`; CMake prefix `QUENCH_`; targets `quench_<module>`; shader entry guards
  `QUENCH_ENTRY_<name>` and `QUENCH_STAGE_VERTEX` / `QUENCH_STAGE_FRAGMENT` / `QUENCH_STAGE_COMPUTE`. Games keep
  their own namespaces and prefixes.
- **Headless core.** Simulation, physics, assets, animation, navigation, weather, particles, water, network requests, the assistant and the audio mixer must not depend on
  windowing, the GPU or rendering, so they run in CTest without a window (and under Node.js for the web check).
- **Graphics goes through `quench::gpu`.** Backends: SDL GPU (portable, the first one, the default off Apple
  platforms, `--gpu-backend sdl`), native Metal (since stage 9, `--gpu-backend metal`; the default on Apple
  platforms since 2026-11-07, chosen in `gpu::defaultBackend()` only, falling back to SDL GPU with one log line when
  it fails to start) and native WebGPU (since 2026-11-10, experimental; web builds only and their only one: SDL GPU
  does not reach a browser). The Metal backend exists for hardware ray tracing, GPU timestamps and
  MetalFX: SDL GPU does not offer them, and its maintainers decline to expose native object handles
  (libsdl-org/SDL#11147, #12094). SDL GPU types never appear in public engine headers, and games do not call SDL GPU
  directly. A new backend or a native feature is added only for a named need and verified on real hardware.
- **Rendering.** The engine renders a standard frame (shadows, main HDR pass, sky, post-processing chain) assembled
  from modules a game enables; games add their own passes and material shading through engine APIs. The scene is
  retained in the engine: meshes, instances, materials and lights are registered, not resubmitted as per-frame draw
  lists, so that ray tracing can build acceleration structures. Effects are slots with fallbacks chosen by device
  capabilities (`gpu::Caps`), never by platform `#ifdef` (for example shadow maps or ray-traced shadows, SSR or
  ray-traced reflections).
- **Shaders.** HLSL compiled at build time to SPIR-V, MSL / metallib, DXIL and, for web builds, WGSL. Shared shader code comes
  from the engine shader library by `#include`. Uniform structs are defined once, in headers read by both C++ and
  HLSL; uniform blocks use only 16-byte members (`vec4`, `mat4`), so the C++ and HLSL layouts match without padding
  rules.
- **Main loop.** SDL main callbacks (`SDL_AppInit`, `SDL_AppIterate`, `SDL_AppEvent`, `SDL_AppQuit`): the engine owns
  `main`, a game implements the engine's game interface. No blocking `while (running)` loop: browsers and mobile
  lifecycles do not allow it.
- **Files.** Engine and game runtime code reads assets and writes user files only through `quench::fs`: relative
  paths with '/' and no '..', assets read-only, writes only to the user directory. Its default backend uses the
  standard library (host tests and tools); the app installs an SDL_IOStream backend (assets from the bundle, the APK
  or the browser's virtual file system; the user directory from `SDL_GetPrefPath`). No `std::ifstream`,
  `std::ofstream` or `fopen` for assets or saves elsewhere. Host-only tools and tests may use the standard library.
- **Threads.** Only through the engine job system (`quench::JobSystem` on enkiTS, `App::jobs()` in a game), which
  also runs Jolt's jobs through a `JPH::JobSystemWithBarrier` implementation, so there is one thread pool
  (`PhysicsWorld(&jobs)`; a `PhysicsWorld` without one runs single-threaded). It must also work with a single thread
  (the web without cross-origin isolation). Every worker thread calls `quench::raiseWorkerThreadPriority()`
  (user-interactive QoS on Apple platforms): the frame thread waits for the workers, and a lower QoS would be a
  priority inversion. The one exception is the audio device's callback thread, owned by the operating system's audio
  API (Core Audio through miniaudio) and scheduled by it with a real-time deadline: it only mixes
  (`AudioSystem::render`), with no allocation, freeing, locks, logging, file access or waits, and talks to the game
  thread through lock-free queues and atomics (the microphone's capture callback only copies into a lock-free ring
  that `audio::Microphone::update()` drains on the main thread); decoding and stream refills run on the job system
  (`docs/architecture.md`, "Threads and jobs"; `docs/audio.md`, "Threads"). The other is NSURLSession's delegate
  queue (`quench_net` on Apple platforms): it only copies a request's headers and body pieces into a locked queue
  that `net::Client::update()` takes on the main thread (`docs/net.md`).
- **No ECS in the core, no plugin system.** Engine APIs take plain handles; a game may put an ECS on top:
  `quench_ecs` (Flecs, optional, since 2026-11-14, `docs/ecs.md`), which no other engine module links. Flecs starts
  no thread there (see "Threads"). Modules are linked statically.
- **No abstraction without a concrete need.** The GPU layer above is the decided exception, for the reasons given.
- Resources are released via RAII; member order defines destruction order.
- Fixed simulation step 1/120 s by default; rendering interpolates between ticks.

## Portability rules

These keep the later platforms reachable without rewriting the games. They apply now, even while only macOS and iOS
are built:

- Nothing outside a platform backend may assume Apple (or any single OS): platform code lives in clearly named
  backend files or behind `QUENCH_PLATFORM_*` checks, which only `src/core/Platform.h` defines.
- Keep the SPIR-V, DXIL and MSL outputs of the shader build working even where only Metal is run.
- Texture formats are chosen by device capability: BC7 and ASTC 4x4 cooked per platform, or Basis Universal files
  transcoded at load time to what `gpu::Caps` allow (the way to Android and the web).
- No blocking waits on the main thread for loading; long work goes to the job system and finishes across frames.

## Coordinate system and units

- Right-handed, **Y up**; SI units: meters, kilograms, seconds.
- Jolt and GLM matrices are column-major; NDC depth range 0..1 (`GLM_FORCE_DEPTH_ZERO_TO_ONE`).
- The scene is rendered with reversed depth (near 1, far 0) for depth precision; shadow maps use standard depth.

## Code rules

### Style

- `.clang-format` at the repository root is the format of all engine code (`xcrun clang-format` from Xcode works).
  Code moved from a game is formatted as part of the move.
- Naming: types and enum values `PascalCase`; functions and variables `camelCase`; members `m_name`; constants
  `kName`; file-local globals `g_name` in an anonymous namespace; macros `QUENCH_UPPER_CASE`. A file is named after its
  main type (`PhysicsWorld.h`, `PhysicsWorld.cpp`).
- Headers use `#pragma once`. Include order, separated by blank lines: the file's own header, engine headers,
  third-party headers, the standard library.
- Engine targets build with `-Wall -Wextra`, plus `-Werror` when the engine is the top-level project (`QUENCH_WERROR`;
  inside a game, a warning from a newer compiler must not break the game's build). `/W4 /WX` under MSVC
  (`cmake/QuenchTargets.cmake`).
  Public headers must also compile without warnings under the games' flags (both use `-Wall -Wextra` today).
  Third-party code is built without `-Werror`.

### Errors and assertions

- Engine APIs do not throw. A failure the caller can handle is returned as a value: `quench::Result<T>` (a value or an
  error message), to be replaced by `std::expected` if the engine moves to C++23.
- Bad data at run time (a missing or corrupt asset, an unsupported format or device feature) is an error with a
  fallback (placeholder, disabled feature) and a log line, never a crash.
- Programming errors (broken invariants, wrong use of an API) are `QUENCH_ASSERT(condition, "message")`: active in
  debug and development builds, compiled out in release; it logs the file, line and message and stops in the debugger.
- Exceptions from third-party code do not cross engine APIs. Engine targets build with exceptions enabled (decided in
  stage 1): both games build Jolt with exceptions and throw their own (TrailForge's renderer throws
  `std::runtime_error`), and a game exception passing through engine frames must still run their destructors. Engine
  runtime code does not throw; host tools may (SPIRV-Cross reports errors by throwing).

### Logging

- Engine runtime code logs only through `quench::log`: levels error, warning, info and debug, a category per module
  (`gpu`, `assets`, `physics`, `audio`, `app`, ...). No `printf`, `std::cout` or `std::cerr` in engine runtime code;
  host tools and tests may print.
- Output goes to stderr (a default sink) and, once the app module adds its sink, to SDL_Log (the Xcode console and the
  device log on iOS, logcat on Android, the browser console on the web). Games can add sinks (an on-screen console, a
  file in the user directory).
- One line per message, with the values that explain it (path, size, count, device feature). Messages that could
  repeat every frame are rate-limited. The debug level is compiled out in release builds.

### Public API

- Public headers live in `include/quench/<module>/`; sources and internal headers in `src/<module>/`. Games include
  only `include/`.
- Public headers may use the standard library, GLM, and the library a module wraps where a wrapper would add nothing
  (Jolt in `quench_physics`, ImGui in the debug UI). Never SDL GPU types and never platform headers (Metal, Windows,
  Android).
- Every public header compiles on its own (a test builds each header in its own translation unit).
- The engine is linked statically: no ABI promises. While the version is 0.x, breaking API changes are allowed; each
  one is listed under "Changes for games" in the release notes.

## Verification

- **Golden captures.** Reference images of the sample and of the visual tests live in
  `tests/golden/<backend>/<device>/`: small PNGs of procedural content only, stored in git directly. They are compared
  with `quench_image_compare` (`tools/imagecompare`: mean absolute difference at most 0.5, at most 0.1% of the pixels
  differing by more than 16 levels; the tool takes other thresholds as flags). A golden image changes only with an
  intentional rendering change, in the same commit, after looking at both images, with the before and after numbers
  in the devlog. References are per backend and device (Metal and Vulkan through MoltenVK on the Mac today). Two
  Metal runs of the same binary have been identical so far; TrailForge's captures differ slightly between runs, so
  identity claims about a game need a same-process A/B.
- **Performance.** The sample's benchmark scenario (`examples/hello/scenarios/benchmark.txt` with `--onscreen`, a
  10 s region in real time, so the frame count follows the display) reports frame, CPU and GPU time (average and
  percentiles; GPU time per frame, per pass later). Budgets per device and how to compare runs: `docs/performance.md`. A change that makes the CPU median or 99th percentile
  more than 5% worse is explained in the devlog or not made. Timings drift between runs: compare before and after in
  the same session. iPhone numbers come from runs on the user's iPhone (launched through `devicectl` after asking the
  user, or by the user).
- **Sanitizers.** Presets `asan` (AddressSanitizer and UndefinedBehaviorSanitizer) and `tsan` (ThreadSanitizer) run
  the headless tests on the Mac; when they are required is in "Build and test".

## Dependencies

- Pinned archives of a specific commit + SHA256 through CMake FetchContent; no floating branches. The first configure
  needs internet.
- Shared dependencies keep the pins of the games; when a pin changes, say which games are affected.
- Permissive licences only (MIT, zlib, BSD, Apache-2.0, public domain). The licence texts (including Apache-2.0
  NOTICE files) are collected in `THIRD_PARTY_LICENSES` and shipped with every package.
- The current and planned list with versions and verified capabilities: `docs/dependencies.md`. When citing what a
  library can do, check its source or documentation first, not memory.

## How games use the engine

- Games fetch this repository with FetchContent at a pinned commit (normally a release tag's commit). For local work
  they set `FETCHCONTENT_SOURCE_DIR_QUENCH=/Users/mbrtn/Projects/engine`. An engine change must not work only with
  the local override.
- Games stay on their pinned engine commit, so an engine change cannot break them until they move the pin. Breaking
  API changes are listed under "Changes for games" in the release notes; a game is moved to a newer engine only when
  the user asks, with its own gates.
- Changes inside a game follow that game's `AGENTS.md` (its devlog, its gates, its commit rules). The migration
  procedure is in `docs/migration.md`.
- Commit order: the engine first, then each game with its engine pin updated.
- The agent skill `.agents/skills/quench-game/` says how to build a game on the engine, and `tools/new_game.py`
  copies it into every new game: a change that affects how a game is built (public API, `quench_add_game()` and
  `cmake/QuenchGame.cmake`, the template, `tools/new_game.py`, common flags, scenario commands, asset cooking)
  updates the skill in the same commit. `tools/check.sh step skill` checks the skill's references, new public
  names, options and scenario commands since the latest reachable version tag, and the sibling Cruiser copy
  when present. Review behaviour, examples and overloads manually. See `docs/app.md` for copy selection.
  `tools/check.sh step new-game` also verifies that a new game receives the same files.

## Versioning and releases

- Run `tools/check.sh step skill` before tagging even on a shortened release. The full and release commands
  run it automatically before building. Fix stale copies and missing coverage in the release changes.
- The version is set in `project(Quench VERSION x.y.z)`. While it is 0.x: minor for a finished stage or a breaking
  change, patch for fixes only.
- A release is a git tag `v<version>` with notes in `docs/releases/v<version>.md`: what changed, what was verified
  (numbers from the devlog) and "Changes for games" (renamed or removed APIs and what each game has to change).
  Releases are source only, no binaries.
- Tags and GitHub releases are created only when the user asks.
- **Every release also deploys the web demo** (user decision, 2026-11-10): after the release commit is merged into
  `main` and tagged, `tools/check.sh step web` passes on that commit and `tools/publish_web.sh --no-build --push`
  (a clean working tree, the tagged commit checked out) publishes it to the `gh-pages` branch, which GitHub Pages
  serves at <https://m-brtn.github.io/Quench/>. Check that the published page loads and that its `version.txt`
  names the release's version and commit; the release notes and the devlog say that it was deployed and how it was
  checked. A release whose web build fails is not deployed: say so in the notes, and the page keeps the last release.

## Licence

The engine is MIT licensed (`LICENSE`). Code moved from the games comes from the same author and is released under the
engine's licence when it lands here. Code derived from third-party sources (library samples, papers with code) keeps
its original licence notice; record the source in a comment and in `THIRD_PARTY_LICENSES`.

## Conventions

### Language

All repository content is English only: code, comments, identifiers, UI strings, log and console messages, tests,
commit messages, docs and the devlog.

### Devlog

Every agent doing work in the project keeps a devlog in `devlog/YYYY-MM-DD.md` (local date).

- If there is no file for today, create it from the template in `devlog/README.md`.
- If the file exists, append to it. Never rewrite or delete other agents' entries; you may only add to them (for
  example, replace an **IN PROGRESS** status with the outcome and the time).
- Sections, in this order:
  1. `# Devlog — YYYY-MM-DD (weekday)`
  2. `## Goal of the day`
  3. `## Stages` — chronological, with `HH:MM` times
  4. `## Problems and solutions` — problem, cause, solution
  5. `## Results` — only what was actually verified, with numbers
  6. `## Limitations and open questions` — unverified items, anomalies, simplifications
  7. `## Next steps`
- Keep verified and unverified items clearly separate. Never present a plan or an expectation as a result.
- Update the entry after each significant stage (build, fix, tests, new feature) and at the end of the work. Mark an
  unfinished stage as **IN PROGRESS**.
- Work done inside a game is logged in that game's devlog; the engine devlog links to it in one line.
- Do not write in plans or the devlog whether work is committed or pushed (user decision, 2026-12-25): commits happen
  all the time, so such notes are out of date at once. Git has the answer.
- Write briefly and factually.

Example stage entry:

```markdown
- **14:30 — Physics wrapper moved.** `PhysicsWorld` from TrailForge `0188a3a`; TrailForge Release ctest 113/113,
  full_check 0 failed.
```

### Asset licences

The repository will be public. Every asset in it (test models, textures, sounds, fonts, animations) must be CC0
(Poly Haven, ambientCG, Kenney, Quaternius) or carry a licence that allows redistribution, listed in a `CREDITS.md`
next to the files. Check the licence of every file, not only of the pack. Do not add content of unknown licence,
content extracted from games or mods, or models of real vehicles with manufacturer marks, not even temporarily: it
stays in the git history after deletion. Never copy anything from Ashfall's `assets_local/` (bought packs licensed
for use only) or TrailForge's `external_assets/` into this repository. Prefer small procedural test content; use Git
LFS only when unavoidable and keep it small.

### Honesty

- Do not claim features, platforms or performance that were not verified. Results come with numbers; visual quality
  claims only from a capture that was actually looked at.
- Say when something is a stub, a fallback, a heuristic or a simplification.
- When code moves from a game, record the source repository and commit in the devlog.

### Commits and pushing

- Commit and push finished work without being asked, once it is validated (user decision, 2026-12-26). Validated means
  that the gates above for this kind of change passed. Mention the verified numbers in the devlog.
- Keep no work on the disk alone: what is not finished or not validated yet goes to a branch of its own, not to `main`,
  and its commit message says what is missing.
- Small, focused commits with a descriptive English message (imperative subject line, body with what was verified).
- Tags, releases and the web demo's deployment still wait for the user (see "Versioning and releases").
- Do not commit build output, captures or local files (`build/`, `dist/`, `*.bmp`, `*.png` outside `tests/golden/`,
  `docs/images/` (a few small README screenshots) and asset folders, `imgui.ini`, `compile_commands.json`).
- Never commit secrets (API keys live only in the environment).
- Never write personal identifiers into repository files, commit messages or tag and release texts: the user's name,
  Apple ID emails, Apple team IDs, certificate IDs, device UDIDs or device names (user decision, 2026-11-05). They go
  only into configure options and the environment (`-DQUENCH_IOS_TEAM=<team id>`, `QUENCH_IOS_TEAM`, `--team`);
  docs and the devlog use placeholders (`<team id>`, `<udid>`, "the user's paid team", "the user's iPhone"), also
  when they quote tool output (`codesign`, `devicectl`, Xcode's accounts, `tools/package_demo.sh`'s team line).
- Push with a normal push. Rewrite history or force push only when the user explicitly asks.

## Layout

```
AGENTS.md              these rules
.github/workflows/     windows.yml: the Windows build on GitHub's runner (MSVC, Ninja), its tries on the software
                       adapter and the demo as an artifact
.agents/skills/        quench-game/: the agent skill on building a game on the engine (SKILL.md, reference.md),
                       copied into every new game by tools/new_game.py
README.md              short overview
LICENSE                MIT licence of the engine; THIRD_PARTY_LICENSES: licences of the libraries it ships
CMakeLists.txt         engine targets; CMakePresets.json: configure, build and test presets
cmake/                 Dependencies (runtime pins), ShaderToolchain (shader compiler pins), CookToolchain (asset
                       cooker pins), QuenchDxc and BuildDxc (DXC for ray query shaders, built from source into a
                       per-machine tool cache), QuenchTint and BuildTint (Tint for the web's WGSL shaders, built
                       the same way), QuenchBasisu (Basis Universal's sources, kept in that cache, and its
                       transcoder), QuenchToolCache (the cache's place), QuenchShaders (quench_add_shaders,
                       quench_add_ray_hits), QuenchCook (quench_cook_assets,
                       quench_weather_sounds), EmbedShaders, QuenchTargets (warnings,
                       include directories), QuenchGame (quench_add_game), QuenchTracy (with QUENCH_TRACY:
                       Tracy's client, tracy-capture and tracy-csvexport, their pins)
                       and Info.ios.plist.in, shell.web.html (the page of a web build), page.web.js (the
                       script every such page carries), patches/ (SdlIosSimulator: the SDL GPU patch for the iOS Simulator;
                       MikkTSpaceRotate: a shift by 32 in MikkTSpace masked; DetourAlign8: Detour's tile sections
                       aligned to 8 bytes with 64-bit references; TracyPpqsort: Tracy's changes to PPQSort;
                       SdlVulkan3d: SDL GPU's 3D textures 2D-array compatible only as color targets, for MoltenVK;
                       SdlLevelSize: SDL GPU's shader blit and render passes with levels at least 1 x 1;
                       SdlVulkanDefrag: no Vulkan defragmentation while another command buffer is open;
                       SdlVulkanVolumes: that defragmentation copies the mips of 3D textures at their own depth;
                       SdlTracking: Direct3D 12 and Vulkan without a search through a command buffer's resources;
                       SdlDescriptorHeaps: Direct3D 12 changes its descriptor heaps before they overflow;
                       SdlVulkanUniforms: Vulkan binds blocks of uniforms of up to 16 KiB, not of 4)
include/quench/        public headers per module: core/, physics/, assets/, audio/, animation/, navigation/,
                       weather/, particles/, water/, net/, assistant/, gpu/, app/, render/
src/                   sources and internal headers per module (src/core/Platform.h: QUENCH_PLATFORM_*;
                       src/core/Jobs.cpp: the job system; src/physics/JoltJobSystem: Jolt's jobs on it;
                       src/physics/WindDrag: the wind's drag on chosen bodies; src/physics/Buoyancy: what floats
                       in a water a game describes;
                       src/assets/: the asset manager, KTX2, Basis Universal (Basis.cpp; BasisTranscoder.cpp and
                       BasisZstd.c build the transcoder), cooked models, tangents, streaming; src/audio/: the mixer,
                       decoders, streams, the HRTF (Hrtf; HrtfTable.inc: the reduced SADIE set), the weather's
                       sounds (WeatherAudio), the device and the iOS audio session (AudioSessionApple.m), the
                       microphone (Microphone.cpp and MicBackend.h: the recording and the fake source;
                       MicrophoneDevice.cpp: miniaudio's capture; MicrophoneWeb.cpp: getUserMedia;
                       MicPermissionApple.m: the permission);
                       src/animation/: skeletons, clips, graphs, the character update, IK, the animation system
                       (ozz-animation inside); src/navigation/: navmesh builds on jobs (Build.cpp), tiles and
                       obstacles (NavMesh.cpp), .qnav data and the asset type, queries, the crowd, debug geometry
                       (Recast & Detour inside); src/weather/: the weather map, its cells, queries, wetness,
                       the wind and lightning; src/water/: the sea's spectrum and its cascades (Waves.cpp), the
                       surface on the CPU and its queries (Surface.cpp), what coasts and breakwaters leave of it (Shelter.cpp);
                       src/particles/: descs and curves (Particles.cpp), spawns
                       (Emitter.cpp), the CPU simulation, trails, paths; src/net/: the HTTP client, its rules and
                       log (Client.cpp, Rules.cpp), the backend interface (Backend.h), NSURLSession
                       (AppleBackend.m and .cpp), fetch (WebBackend.cpp), none (NoneBackend.cpp,
                       NonePlatform.cpp), the fake (FakeNetwork.cpp); src/assistant/: the provider settings
                       and errors (Provider.cpp), the tools and their schema check (Tools.cpp), the chat request
                       and its stream parser (Chat.cpp), transcription and speech (Speech.cpp), the turn
                       (Assistant.cpp), text helpers (Text.cpp);
                       src/gpu/Backend.h: the backend interface; src/gpu/sdlgpu/: the
                       SDL GPU backend; src/gpu/metal/: the native Metal backend (Objective-C++, ARC; Apple
                       platforms); src/gpu/webgpu/: the WebGPU backend (web builds); src/gpu/shaders/: the backends' own shaders (blit); src/app/Main.cpp: quench_main;
                       src/render/: the scene, SceneAssets, the frame modules and their shaders, GPU skinning,
                       RayTracing: acceleration structures, hit data, the probe grid and the traced effects;
                       TemporalFilter: the temporal denoiser; PathTracer: the reference path tracer; ScreenSpace:
                       the screen-space fallbacks (GTAO, after XeGTAO; SSR, after Ashfall's); LtcTable.inc:
                       the area lights' fitted table; Clouds: the cloud noise, the weather and cloud shadow maps,
                       the volumetric march and its accumulation, the 2D layer and the sky cube; Rain: the rain
                       occlusion map, the weather maps' rain regions, streaks, splashes, the snow's flakes and the
                       shafts of rain and snow (rain.hlsl, RainUniforms.h); Particles: the particles' step, the
                       trails' strips and their draws (particles.hlsl, ParticleUniforms.h); SceneParticles: the
                       scene's systems and trails; Water: the sea's waves on the GPU (the spectrum and the FFT by
                       compute) or from the CPU, their textures, the surface's rings and its draw, the bed map,
                       the wake map and the view from under the water (water.hlsl, WaterUniforms.h); SkyAir: the sky
                       around the horizon worked out once a frame on the CPU for every surface's haze (the formulas
                       of quench/Sky.hlsli a second time); SkyCube: the clear sky in a cube for reflections
                       where the clouds draw none; SunGlare, EyeAdaptation: the sun in the lens, the lift of
                       dark views; WallDepth: what authored walls hide, on the CPU; gather.hlsl, GatherRays.hlsli:
                       the screen's probes (IndirectLight::Gather); rthin.hlsl: leaves shrunk to what their texture
                       covers, for the rays; RaySea.hlsli: the sea that rays meet; WaterShelter.hlsli, ShelterUniforms.h: the
                       lee of coasts in all of the water's shaders)
shaders/quench/        the engine shader library (#include "quench/..."): BRDF (also anisotropic), shadows, sky, fog,
                       tone curves, surface shaders, the probe grid, area lights (AreaLights.hlsli: LTC), the
                       clouds' shadow and the sky cube (Clouds.hlsli, Cube.hlsli), the rain and snow on surfaces
                       (Rain.hlsli: wetness, puddles, ripples, the snow cover), plants in the wind (Wind.hlsli:
                       the field in a shader, sway), the light waves throw on what stands over them
                       (WaterLight.hlsli), the screen probes' light on a surface (Gather.hlsli); SceneUniforms.h, the
                       uniform structs shared by C++ and HLSL;
                       WeatherField.h, the weather and wind field shared by quench_weather and the shaders;
                       ParticleField.h, the particles' motion and look shared by quench_particles and the shaders;
                       WaterField.h, the waves' modes and their motion shared by quench_water and the shaders
examples/hello/        the sample game: lit mesh, ImGui, input and benchmark scenarios, icon; NetCheck.h: HTTP requests
                       for the web check (scenarios/net_web.txt); MicCheck.h: the manual microphone check
                       (--mic-check SECONDS); scenarios/mic.txt (the fake microphone), mic_web.txt (Chrome's fake
                       device)
examples/assistant_check/ quench-assistant-check: the assistant's manual check against OpenRouter (macOS, no window;
                       the key from OPENROUTER_API_KEY)
examples/squall/       Serein Baths: a pool court in driving rain, with eight free-camera viewpoints
examples/demo/         the engine demo: a menu of sections (rendering features, HDR output, physics, input, assets,
                       audio, animation, ray tracing, the tunnel, navigation, weather, particles, the ECS, many lights,
                       the game UI, decals, water, music on demand, the assistant), one file each in sections/ behind
                       Demo.h's Section interface (shaders/: the checker, plant and sand surfaces); the app around them (DemoGame.h: the layouts in Ui.cpp, the camera in
                       Camera.cpp, the tour, check and benchmark modes in Modes.cpp and Checks.cpp, the settings); per
                       section a scenario with a golden capture, scenarios for the menu, the modes, the settings and the
                       switch cycle; smoke and benchmark scenarios (raytracing_benchmark.txt: ray tracing, denoising and
                       MetalFX options and the tunnel; raytracing_phone*.txt, tunnel_phone*.txt: the same on a phone;
                       weather_cost.txt, rain_cost.txt, snow_cost.txt and wind_cost.txt: the clouds', the rain's,
                       the snow's and the wind's cost per quality level, offscreen; particles_cost.txt: the
                       particles' on the GPU and the CPU, by density and by part; water_cost.txt: the water's per
                       quality level, with its waves on the GPU and the CPU, and with lamps on it at night);
                       assets_src/ (procedural sources cooked at build time) and assets/ (files used as they are;
                       assets/music/: the Music on demand section's three tracks, deferred in the web build, with
                       their own CREDITS.md)
templates/game/        starting point for a new game (copied by tools/new_game.py)
tools/shaderc/         quench_shaderc, the build-time shader compiler
tools/cook/            quench_cook, the build-time asset cooker (glTF, GLB, PNG, JPEG, KTX2 -> KTX2 (also Basis
                       Universal: CookBasis.cpp), .qmodel;
                       glTF, GLB -> .qskel skeletons, .qanim clip sets, also retargeted by a bone map; WAV, FLAC,
                       MP3 checked or converted to WAV; a navmesh .json of models and settings -> .qnav:
                       CookNavigation.cpp)
tools/assets/          make_demo_assets.py: writes the demo's procedural source assets; make_demo_sounds.py: the
                       demo's procedural sounds; make_demo_character.py: the demo's animated mannequin as glTF;
                       make_demo_strider.py: its second character (other names and proportions) and bone map;
                       make_demo_blob.py: the blend shape creature; make_demo_tunnel.py: the tunnel's textures
                       (the last five run at build time); make_weather_sounds.py: the engine's default rain,
                       wind and thunder sounds (run at build time by quench_weather_sounds)
tools/imagecompare/    quench_image_compare: capture against golden image
tools/icon/            make_icon.py: draws the icons of the sample and the demo
tools/make_ltc_table.py writes src/render/LtcTable.inc from selfshadow/ltc_code's fit (checks its SHA256)
tools/make_hrtf_table.py writes src/audio/HrtfTable.inc from Resonance Audio's SADIE set (checks its SHA256)
tools/new_game.py      creates a game from templates/game, with the quench-game skill
tools/check_skill.py   checks that the paths, flags and names the quench-game skill uses exist (step new-game)
tools/tracy_capture.py records a profile build with tracy-capture (offscreen, no GUI), zone statistics to CSV
tools/check.sh         the gates: quick (a small change), full, release, single steps
tools/web_check.mjs    runs a web build's page in headless Chrome: its scripted checks, log and captures (step web)
tools/check_games.sh   builds every game against this checkout, starts it, checks exit code 0 and a capture
tools/windows/         setup_machine.ps1: sets up a rented Windows machine with an NVIDIA GPU (an AWS instance: OpenSSH,
                       the Visual Studio Build Tools, Git, Python, AWS's NVIDIA gaming driver, an idle shutdown);
                       check.ps1: builds the windows-release preset there and runs the tests, the demo's smoke run
                       and its benchmark on the GPU (neither has run yet)
tools/package_demo.sh  builds the demo into dist/ (macOS .app in a zip; --ios: a development-signed .ipa)
tools/package_web.py   packs a web build of a game for a website (gzip that the page unpacks, one progress)
tools/publish_web.sh   assembles the web demo and sample in dist/web, checks it in headless Chrome; --push: gh-pages
tools/format.sh        clang-format over the C and C++ sources (--check)
tests/                 harness/, core/ (job system included), physics/, assets/ (data/: CC0 Basis Universal test files
                       written by cook.cook_basis_test_data), audio/ (mixer, streams, decoders, device; data/: CC0 test
                       sounds; MicrophoneTests.cpp: the microphone with the fake source), animation/, navigation/,
                       weather/, particles/, water/, net/ (the fake's cases; the
                       NSURLSession cases and net_test_server.py, their local HTTP server), assistant/ (the fake's
                       turns, the stream parser, the tools, speech; Rig.h; data/: two streams in the shape of
                       recorded ones), cook/ (and CookCli.cmake), gpu/ (shader tests; GPU
                       device tests and their shaders; RayTracingTests: acceleration structures, MetalFX;
                       VolumeTests: 3D textures from 2D array layers, cube faces), app/, render/ (scene,
                       scene assets, skinning, particle, water and frame tests), header check, RunBatch.cmake and CheckPart.cmake (the
                       apps' batch runs and their parts); golden/ (reference captures)
docs/                  documentation (index docs/README.md): architecture, app shell, jobs, assets and the cook, audio,
                       animation, navigation, weather, particles, water, network, the assistant, render module, engine demo, performance, platforms, dependencies,
                       migration, roadmap, releases/
docs/images/           the README's screenshots (a few small JPEG files from the demo, each under about 300 KB)
dist/                  demo packages from tools/package_demo.sh, the web site from tools/publish_web.sh (not committed)
devlog/                daily development log (template in devlog/README.md)
.clang-format          code format; .editorconfig for editors
```

Modules and directories that do not exist yet are planned in `docs/architecture.md`.
