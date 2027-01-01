---
name: quench-game
description: >-
  Builds, extends and verifies a game on the Quench C++20 engine: tools/new_game.py and templates/game, the pinned
  engine (FetchContent and the local override), the quench::app::Game interface and fixed-step loop,
  quench_add_game, input actions, ImGui, the retained render::Scene, cooked assets (quench_cook_assets,
  SceneAssets), weather, clouds, rain, snow, wind and lightning, particles and trails, physics, audio, animation,
  navigation, jobs, water, visibility, TAA, mesh and simulation LOD, predictive streaming,
  quench::fs, iOS builds, scripted offscreen checks with captures and golden images, and Tracy profiles recorded without its GUI. Use when creating a
  game on Quench, working in a repository whose CMakeLists.txt fetches Quench or calls quench_add_game, or when the
  user asks how to make a game with the engine.
---

# Building a game on Quench

Quench owns `main` and the frame loop. A game is one `quench::app::Game` in an executable built with
`quench_add_game()`. This skill takes a game from nothing to a running, checked build. Working code for every module
is in [reference.md](reference.md).

## Where the engine is

- In the engine repository: its root. In a game: the commit pinned by `GIT_TAG` in the game's `CMakeLists.txt`;
  after the first configure its source is `build/<preset>/_deps/quench-src/`, or the checkout named by
  `-DFETCHCONTENT_SOURCE_DIR_QUENCH`.
- Paths below (`docs/`, `include/quench/`, `cmake/`, `tools/`, `templates/`, `examples/`) are in that engine source.
  The headers are the truth for names and signatures: read the header before using a call.
- Depth: `docs/app.md` (game interface, flags, scenarios, captures, `quench_add_game()`, iOS runs, web runs), `docs/render.md`,
  `docs/assets.md`, `docs/audio.md`, `docs/animation.md`, `docs/navigation.md`, `docs/weather.md`,
  `docs/particles.md`, `docs/performance.md`, `docs/platforms.md`. Working code: `templates/game/src/Game.cpp` and
  `examples/hello/Hello.cpp` (drawing with `quench::gpu`), `examples/demo/sections/` (renderer, physics, audio,
  animation, assets, navigation, weather, particles).

## Workflow

```
- [ ] 1. Create the game, build it, run its smoke check
- [ ] 2. Shape the Game: simulation in fixedStep, drawing in render
- [ ] 3. Add the modules it needs (render, assets, weather, particles, physics, audio, animation, navigation)
- [ ] 4. A scenario with checks and a capture for every feature, run by ctest
- [ ] 5. Gates: debug and release builds, ctest, captures looked at, devlog
```

### 1. Create the game

From the engine checkout:

```sh
python3 tools/new_game.py "My Game" ../my-game   # also --id --bundle-id --organization --engine-commit --no-check
cd ../my-game && git init
```

`tools/new_game.py` copies `templates/game`, replaces its names, pins `GIT_TAG` to the engine's HEAD (or
`--engine-commit`), copies this skill into `.agents/skills/quench-game/`, then configures and builds `debug` against
the checkout and starts the game once with `--quit-after 1` (offscreen). A pin that is not on a remote branch builds
only with the local override; the script says so.

| Path in the game | What |
|---|---|
| `CMakeLists.txt` | FetchContent of the engine at `GIT_TAG`, `quench_add_game()`, `quench_add_shaders()`, the `smoke` test |
| `CMakePresets.json` | `debug`, `release`, `host-tools`, `ios-sim-release`, `ios-xcode` |
| `src/Game.cpp` | `createGame()` and the `Game`: a cube on a grid drawn with `quench::gpu`, input actions, ImGui, settings |
| `shaders/` | HLSL; `GameUniforms.h` holds the uniform structs shared with C++ |
| `assets/` | files copied as they are (`settings.json`), read through `quench::fs` |
| `scenarios/smoke.txt` | the scripted check `ctest` runs |
| `AGENTS.md`, `devlog/` | the game's agent rules and development log |

```sh
cmake --preset debug && cmake --build --preset debug && ctest --preset debug
build/debug/my_game --capture /tmp/my_game.png --capture-at 1 --quit-after 1   # offscreen; then look at the PNG
build/debug/my_game --help                                                     # every engine flag
```

Engine and game changed together: configure with `-DFETCHCONTENT_SOURCE_DIR_QUENCH=<engine checkout>`. The value
stays in the build directory's cache. Before committing the game, pin a pushed engine commit and build in a fresh
build directory without the override.

### 2. The game interface

`include/quench/app/App.h`; `docs/app.md`, "Game interface".

- `quench::app::createGame(AppDesc& desc, std::span<const std::string_view> args)` runs before SDL and the GPU
  exist. Fill `desc` (`name = QUENCH_GAME_NAME`, `organization`, `version = QUENCH_GAME_VERSION`, `fixedStep`,
  `audio`, `hdr`), handle the game's own flags (print them when `--help` comes), return an `Error` for unknown ones.
  Create nothing on the GPU there or in the `Game` constructor: keep such members in `std::optional` or
  `std::unique_ptr` and create them in `init`.
- `Game::init(App&)` creates the game's objects; an `Error` ends the app with a failure exit code.
- Per frame: events, input, scenario, `fixedStep` zero or more times (`AppDesc::fixedStep`, 1/120 s by default),
  `update` once (after the app updated `app.assets()`), the audio update, `ui` (ImGui), `render` into
  `Frame::target`, then ImGui on top and present.
- Simulate only in `fixedStep(app, dt)`. Keep the previous and the current state of what moves and interpolate with
  `app.alpha()` when drawing. Read one-frame input (`pressed`, `released`) in `update`, not in `fixedStep`: a frame
  runs zero or several ticks.
- `shutdown` releases GPU resources at the latest. The game's destructor runs after it, before the engine's audio,
  assets, jobs and device go. Members are destroyed in reverse order of declaration.
- Scripts reach the game through `scenarioValue` (names for `expect` and `until`), `scenarioCommand`,
  `scenarioPoint` (`@NAME` points) and `perfDetails`.
- `App` (main thread only): `device()`, `jobs()`, `assets()`, `audio()`, `input()`, `time()`, `alpha()`,
  `deterministic()`, `scripted()`, `stats()`, `safeArea()`, `requestCapture()`, `beginPerf()`, `endPerf()`,
  `setMaxFrameRate()`, `thermalGovernor()`, `loadGovernor()`, `frameRateLimit()`, `mobile()`, `quit()`.

### 3. Modules

Link what the game uses beside `quench_add_game()`:
`target_link_libraries(my_game PRIVATE quench_render quench_physics quench_animation)`. `quench_main` already brings
`quench_app`, `quench_assets`, `quench_audio`, `quench_gpu`, ImGui and GLM; `quench_add_game()` also links
`quench_net`.

- **Drawing.** The template draws with `quench::gpu` (its own pipeline; HLSL through `quench_add_shaders()`, uniform
  structs in `shaders/*.h` with 16-byte members only). For lit 3D use `quench_render`: `render::Renderer::create`,
  a retained `render::Scene` (meshes, materials, instances, lights and the environment registered once by handle;
  per frame only what moved), and `Renderer::render(scene, view, frame.commands, frame.target, frame.output)` in
  `Game::render`. Effects are `RenderSettings`; the renderer falls back by `gpu::Caps` and `effects()` and
  `fallbacks()` say what runs, so never choose effects by platform. The default backend is the native Metal one on
  Apple platforms (SDL GPU elsewhere, and with `--gpu-backend sdl`); the default effects (shadow maps, nothing
  traced) run on both. Ray-traced effects need a `RenderSettings` choice on the native backend and a GPU with ray
  tracing. Own shading: surface shaders
  (`Renderer::addSurface`, `docs/render.md`, "Surface shaders"; in ray hits too with `quench_add_ray_hits()` and
  `SurfaceDesc::rayHitShaders`, [reference.md](reference.md), "Own surface shading") and game passes
  (`Renderer::addPass`). Define `QUENCH_SURFACE_BACKLIGHT` for direct light through leaves or
  `QUENCH_SURFACE_SUN_FILTER` to filter cascaded visibility on a receiver
  (`QUENCH_SURFACE_TRACED_SUN`: what rays let through) before including `quench/Surface.hlsli` (see
  `docs/render.md`, "Surface shaders").
- **Experimental resident cluster LOD.** On checkouts with `RenderSettings::clusterLodErrorPixels`, try
  1.5 pixels for large rigid opaque meshes opted in at load time. Compare CPU selection with
  `gpuClusterLod` when available. `MeshStream::Part::clusterLod` enables background preparation.
  When available, set `clusterWorkspaceBytes` for render buffers and `MeshStream::Settings::residentBytes`
  for published meshes. Measure peak process memory independently. Compare against zero at the same camera
  and source LOD. See [Visibility and frame cost](reference.md#visibility-and-frame-cost).
- **Streaming rigid detail (0.26.0).** Bind a fallback and a shared detail ID with
  `MeshStream::bindCluster`. Call `update()` once per frame and use `clusterWanted` and mesh readiness
  to drive `setClusterMesh`. Native Metal can select and merge requests on GPU-driven views.
  Check `clusterPagesGpu` and `clusterPagesHiZ` separately. Test a camera turn and allow for readback
  latency. See [Visibility and frame cost](reference.md#visibility-and-frame-cost).
- **Hierarchical streaming (0.27.0).** Cook nonempty pages with `MeshStream::bakeBranch`. Register
  split payloads with `addPage(path, 2)` and call `updateBranch` with both children after each
  stream update. Keep terminal pages on the one-file path. Check `Scene::compactVertices()` after
  opting in on native Metal. Measure encoded bytes, resident payload and process footprint separately.
- **Distance and visibility.** Quench 0.24.8 has `RenderSettings::distanceDetail`. The renderer handles
  blur. The game switches meshes and scales decorative motion. From commit `3eae311`, profile
  `occlusionCulling`, `clusterCulling`, `gpuClusterCulling`, `shadowLod`, `cacheStaticShadows` and
  `surfaceVertexBudget` separately. Supply solid panels, ordered triangles, shadow proxies or a compute
  deformation entry as needed. Since 0.24.10, `shadowCasterCulling` defaults to on. For custom
  surfaces supply `shadowCasterPadding` in metres. See [Visibility and frame cost](reference.md#visibility-and-frame-cost).
- **Temporal stability.** With `AntiAliasing::Taa` use the final unjittered view. Set `View::cut` on
  a camera jump only. Compare a frozen view over at least eight consecutive frames, a pan and a stop.
  The improved still-edge resolve is newer than `3eae311` and automatic where built in.
- **Simulation LOD.** On checkouts with `include/quench/SimulationLod.h`, use `SimulationView` and
  one `SimulationClock` per decoration. Keep physics, collisions, interactions and timing-critical
  animation running. See [Offscreen work](reference.md#offscreen-work) for `setLodView` and
  `setParticleSimulationBounds`. Both require newer sources than `3eae311`.
- **Assets.** Sources are cooked at build time by `quench_cook_assets()` (`cmake/QuenchCook.cmake`: `TEXTURES`,
  `DATA_TEXTURES`, `MODELS`, `SOUNDS`, `SKELETONS`, `ANIMATIONS`, `NAVMESHES`, `FILES`) and merged into the game's
  assets by `quench_add_game(... COOKED_ASSETS <name>)`; `ASSETS <dir>` copies files as they are;
  `DEFERRED_ASSETS <pattern>...` leaves files out of a web page's package, to be fetched while it runs ("Web"). The runtime path is
  the path under `SOURCE_DIR` with the cooked extension: `models/crate.gltf` becomes `models/crate.qmodel`, textures
  `.ktx2`, navmeshes `.qnav`, sounds keep theirs. Load through `render::SceneAssets` (textures, models),
  `app.audio()` (sounds), `animation::AnimationSystem` or `navigation::NavMeshAsset`: loads run on jobs and show
  placeholders until ready (`AssetRef::ready()`); never wait for them. `--hot-reload` loads changed cooked files
  again. Textures are BC7 on the Mac and ASTC 4x4 in iOS builds by default (`TEXTURE_FORMAT auto`);
  `TEXTURE_FORMAT basis` cooks one Basis Universal set for every device, transcoded at load time (smaller with
  `BASIS_CODEC etc1s`, lower quality; slower to cook). `docs/assets.md`, "Basis Universal".
  With the incremental cook in `cmake/QuenchCook.cmake`, change `QUENCH_COOK_GENERATION` to force a fresh cook.
  A named cook target prepares only its own files. On desktop, `QUENCH_STAGE_DESKTOP_ASSETS=OFF` lets an explicit
  executable target reuse staged assets. Build `<game>_assets` to refresh them. Default builds still stage assets.
  For moving loads, `assets::StreamingGrid::updateAhead` (from `3eae311`) anticipates the path.
  Budget extra active cells and keep processing uploads asynchronously.
  For procedural rigid meshes, check for `quench/render/MeshStream.h` (after 0.24.12).
  Register shared recipes once, submit signed distances each frame and keep a permanent
  silhouette until the detailed group is ready. Remove old instances so their meshes can unload.
- **Weather and clouds.** `weather::Weather` (`include/quench/weather/Weather.h`, headless, linked with
  `quench_render`): `Settings` (coverage, cloud type, wind, evolution, precipitation, cirrus), `Cell`s a game places
  (a single raining cloud), `update(dt)` in `Game::update`, then `scene.setWeather(weather)` every frame (a copy).
  Clouds are off by default: `RenderSettings::clouds = render::Clouds::Volumetric`, or `Relief` (after 0.44.0), the
  same clouds with smoother flanks for less, or `Layer`, the cheapest, a flat sheet and the fallback, with `cloudResolution`, `cloudSteps`, `cloudShadows` and the sky cube for reflections.
  For tactical views set `RenderSettings::cloudsOverScene = false` to see terrain through the cloud layer.
  Adjust `rainShaftDensity` to thin distant rain and snow independently of local precipitation.
  For a low view under a storm deck use volumetric clouds with `RenderSettings::stormSky`. The wind moves the
  deck, the directional light shines through gaps and the sky cube shows the same clouds on the water. The game
  asks the weather what is above a point: `precipitation`, `distanceToPrecipitation`, `cover` (`coverAbove`: only the
  clouds above it), `windAt`. A world above the clouds (a sea of clouds below the camera): cloud bases are at y >= 0,
  so put the ground higher (bases at 700 m, the ground at 2.2 km), and set `cloudShadowHeight` to the ground's
  height (the clouds below it then cast no shadow). Mountains that reach into the clouds need nothing: the clouds
  are drawn in front of surfaces where the camera or the scene reaches the cloud base
  (`RenderStats::cloudsOverScene`), a summit above them is in the sun, and no rain or snow falls or lies at or above
  the base. Rain is off
  by default too: `RenderSettings::rain = render::Rain::Medium` (`Low` on phones) draws streaks, splashes, wet
  surfaces with puddles (`MaterialDesc::puddles`, `water`; `wetness = 0` or `QUENCH_SURFACE_NO_RAIN` keeps one dry)
  and, with clouds, shafts from afar; call `weather.setWetnessFocus(...)` with the camera's ground point. Its sound:
  `audio::WeatherAudio` fed each frame from the weather and `stats().rainCover`, the defaults cooked by
  `quench_weather_sounds(<name>)` and listed in `COOKED_ASSETS`, or a game's own (`setSound`, `setEnabled(false)`).
  Snow: `Settings::temperature` (15 degrees C by default: no snow) below freezing and `RenderSettings::snow =
  render::Snow::Medium` (`Low` on phones) draw flakes and a snow cover on surfaces that face up
  (`MaterialDesc::snow = 0` or `QUENCH_SURFACE_NO_SNOW` keeps one bare); give the sound `.snow =
  weather.snowShare(listener)`. Wind: `Wind::gusts` and `turbulence` (0 by default) move the drops and flakes;
  plants sway through a surface shader's `QUENCH_SURFACE_VERTEX` calling `quenchWindSway` (`quench/Wind.hlsli`);
  use stiffness 8 or higher for trees. For separate stems and crowns share one `weather::TreeWind` per tree
  across LODs and advance it with `weather::TreeWindResponse` (reference, wind). Use the same wind in shadows.
  `quench::WindDrag` pushes the physics bodies a game adds; `.wind = glm::length(weather.windAt(listener))` gives
  the sound its wind. Lightning: `RenderSettings::lightning = true` lights the storm, and each flash from
  `weather.strikes(...)` passed once to `WeatherAudio::strike(distance)` thunders later. Flashes within 20 km of each
  other come one after another; `Weather::stroke(strike, time)` says where the channel stands now.
  [reference.md](reference.md), "Weather and clouds"; `docs/weather.md`.
- **Particles and trails.** Headless `quench_particles` (linked with `quench_render`): a `particles::ParticleDesc`
  (`include/quench/particles/Particles.h`: slots, rate per second and per metre, a shape or a path, lifetime, speed,
  gravity, drag, curl noise, a share of the weather's wind, size and HDR color over the life, twinkle, blend, sprite,
  facing) registered once with `scene.addParticles(desc, transform)`; per frame only `setParticleTransform`,
  `burstParticles` or `emitParticles`. Trails: `scene.addTrail(particles::TrailDesc)` and `moveTrail(trail, head,
  time)` every frame on the game's clock (`teleport` for a jump), `setTrailSparkles` to shed a system's particles
  along it; `particles::Path` for curves to move heads along. The renderer steps systems by compute (or on the CPU:
  `RenderSettings::particles`) and draws them after TAA, so colors above 1 glow through bloom. Every slot costs
  whether alive or not: a quality preset lowers `maxParticles` (and `particleDensity`, the rates). Hidden systems
  are not stepped. [reference.md](reference.md), "Particles and trails"; `docs/particles.md`.
- **Water.** Headless `quench_water` (linked with `quench_render`): a sea with `scene.setWater(water::WaterDesc)`
  (`include/quench/water/Water.h`: a level, a `SeaState` of wind speed and direction, fetch, depth, swell,
  choppiness and a seed, and a `WaterLook` of absorption, scattering and foam); no asset or texture. The renderer
  evaluates its waves at `View::time` (by compute, or on the CPU) and draws it to the horizon, coloured by the
  depth of what is under it: give the seabed a mesh. The scene's point and spot lights light it (a glint, the
  foam), and one under the water makes the water around it glow in its own colour: a lamp on a seabed or under a
  hull needs nothing else. `RenderSettings::water` is `Off`, `Low`, `Medium` or `High`. `WaterLook::whitecaps`
  tunes crest foam separately from the wake. Use `WaterLook::patches` for smooth local changes of water
  absorption and scattering in world xz. Sample `WaterLook::at` at the object for matching game effects.
  Set `WakeDesc::planing` to 1 for a fast boat's spreading wash.
  Use `scene.setWakeWithBowContact(id, position, forwardXz, speed, contact)` to scale the bow wave
  with immersion (0 clear, 1 fully engaged). The ordinary `setWake` call assumes full contact.
  Use `Scene::setWakeWithLoads` for asymmetric foam. For a cockpit use `WaterDesc::dryHull`
  (0.24.7) with the interpolated visual pose. It clips the rendered water only. For a vee add
  `keelWidths` and `veeHeight`. Use `DryHull::shelves` for wide decks and paired steps. See
  [Water](reference.md#water) for dimensions and wake limits.
  A shore: mark the ground under the water (`InstanceDesc{.waterBed = true}`: a seabed, an island, rocks; not a pier
  or a boat) and the waves fade over the shallows and surf washes up the beach. At `Medium` and `High` the water
  mirrors what stands over it and the sun's caustics lie on the bed (`RenderSettings::waterReflections`,
  `waterCaustics`). On open seas, `RenderSettings::waterReflectionFilter` keeps the hull and shoreline
  coherent while the short waves still modulate their brightness. A moving hull leaves a wake: `scene.addWake({...})` once and `scene.setWake(id, position,
  forwardXz, speed)` every frame. A pond, a lake or a pool: `WaterDesc::centre` and `halfExtent` (one water per scene), a basin
  whose wind raises its own waves over it (leave the swell at 0), `wallReflection` for upright walls that send the
  waves back (0.9 for a pool), `lee` for the calm strip behind the edge the wind crosses, `gustiness` (the gusts'
  share of the wind's speed, 0.3 in a court among walls and trees) for the waves of metres that gusts rock the whole
  basin by: without it only the wind's own chop is there, which starts from nothing at the upwind edge; `stir` (m:
  8 mm for a pool) for the decimetre ripples that pumps and eddies keep on any basin, which lay the sun's caustics on
  its floor (a calm day's chop is too short to). The camera
  may go under the surface; nothing to set up.
  For what floats, make a `water::Waves` from the same `WaterDesc` (`Waves(desc)`: a basin's waves are not its sea
  state's) once and `water::Surface::evaluate(waves, time)`
  on the same clock, then `height(xz)` and `normal(xz)` (near a shore `height(xz, waves.shoals(depth))`: what the
  bed leaves of each cascade's waves there, the long ones first); bodies of the
  physics float with `quench::Buoyancy` (`quench/physics/Buoyancy.h`: `add(body)`, `apply(world, waterAt, step)`
  before each `PhysicsWorld::step`). Calm water behind headlands, islands, breakwaters and in harbours is a
  `water::Shelter` (`quench/water/Shelter.h`): describe the depths and the walls once, `update(waves, dt, jobs)` every frame,
  hand `field()` to `Surface::setShelter` and `Scene::setWaterShelter`. Change the sea state in steps (it makes the waves anew), not every frame. Not
  there: rivers and currents in the picture, two waters in a scene, waves that break, the water in ray tracing.
  [reference.md](reference.md), "Water"; `docs/water.md`.
- **Physics.** `quench::PhysicsWorld` on `&app.jobs()` (Jolt, its jobs on the engine's pool); bodies through
  `bodies()` with `PhysicsLayers::kStatic` or `kMoving`; `step(float(dt))` in `fixedStep`.
- **Audio.** `app.audio()`: `load`, `play` with `PlayParams` (buses `"music"`, `"effects"`, `"ui"` by default;
  `spatial` with an `Emitter`), `setListener`, `playMusic`. The app calls its `update()`. `docs/audio.md`.
  For piston aircraft and boats, keep one `audio::EngineSynth` per motor, call `setInput` on the game
  thread and update its spatial emitter. Fade the handle out when the scene ends.
  Use `audio::WaterFlow` per float or hull side for continuous flow and individual wave impacts.
  Keep shaft speed separate from crank rpm. Sample water velocity relative to each drive
  along its axis, and fade float contact as the aircraft lifts off. Compare throttle and speed
  separately in the Quench demo under Audio → Listen. For a moving boat see
  `examples/demo/sections/HelmAudio.h` and the helm update in `WaterSection.cpp`. Check for
  leftover voices on vehicle changes, pause and exit with `examples/demo/scenarios/helm_audio.txt`.
- **Microphone.** Only with `quench_add_game(... MICROPHONE "the reason shown to the player")` (without it the
  game has no usage string, which stores require to match a use, and recording fails with an error naming the
  option). `app.microphone()` (the app updates it before `Game::update`): `permission()` (`Unknown`, `NotAsked`,
  `Asking`, `Granted`, `Denied`, `Unavailable`), `requestPermission()` (the system's prompt; the answer comes in a
  later frame), `start({.sampleRate = 16000, .maxSeconds = 30})`, `level()` (0..1, for a meter), `seconds()`,
  `stop()`, then `takeRecording()` once `state()` is `Finished`: `MicRecording::wav()` is a 16-bit mono WAV in
  memory for an upload. Nothing blocks a frame; a refusal or no device is a state to show, not an error to crash
  on. In a browser call `start()` in the frame of the key press (a user gesture) and serve over https. Scripted
  runs use the fake source (never a real input or a prompt): `mic_feed PATH`, `mic_tone`, `mic_permission`,
  `mic_start`, `mic_stop`, `mic_take`. [reference.md](reference.md), "Microphone"; `docs/audio.md`, "Microphone".
- **Animation.** The game owns an `animation::AnimationSystem` on `app.assets()` and `app.jobs()` and calls its
  `update(dt)` in `Game::update`; skinned models come through `SceneAssets`. `docs/animation.md`, "Use".
- **Navigation.** Link `quench_navigation`. `navigation::NavMesh::build` on `app.jobs()` from the level's triangles
  (or a cooked `.qnav` through `navigation::NavMeshAsset`), `update()` every frame (it never waits; tiles appear as
  their jobs finish), `navigation::Crowd` stepped in `fixedStep`, `navigation::NavQuery` for paths. The mesh
  outlives its crowds and queries (declare it first). `docs/navigation.md`, "Use".
- **Decals.** `render::Decals decals(scene)` (declared after the scene): `decals.add({.position, .normal, .size,
  .shape = render::DecalShape::Scorch, .color, .life, .fade})` lays a lit mark on a flat surface, `decals.update(dt)`
  once a frame ages those with a life; at most 256, the oldest replaced. Flat: they do not wrap around edges.
  `docs/render.md`, "Decals".
- **Lamps over wet or polished ground.** A small bright lamp (a bulb, a lantern) that only reflection rays show
  breaks into dots that change every frame. Give its point or spot light `sourceRadius` (the lamp's size),
  `highlightRange` (how far its image shows, m) and `highlightRadiance` (the `emissive` of the lamp's material:
  without it the image is as bright as the light is strong and outshines the lamp): the engine draws the image
  itself on surfaces with a roughness below 0.3, a streak toward the viewer, in place of the light's own highlight,
  and on a scene's water as a glint, and reflection rays pass what is within twice `sourceRadius` of the lamp.
  In a frame that traces rays, what hides the lamp hides the image (`RenderSettings::lampImageShadows`, one of
  the four channels of the local lights' ray-traced shadows); without ray tracing it has ambient occlusion only.
  `docs/render.md`, "Lamps' images in smooth surfaces".
- **The game's interface.** Link `quench_ui` (Dear ImGui stays for debug panels). In `Game::ui`:
  `ui::Canvas canvas = ui::Canvas::screen(app);`, a `ui::Ui` member's `begin(app, canvas, dt)` and `end()` around
  the widgets. `ui::addFont(name, {base file, subset files...})` once, then `TextStyle{.font, .size, .color}`;
  sizes in `canvas.unit()` so they follow the window; `canvas.safe()` for the edges. `canvas.transform(pivot,
  angle, scale, alpha)` turns what is drawn while its result lives. Widgets: `button`, `area`, `panel`, `tip`,
  `slot` (drag and drop), `stick` and `touchButton` (touch), `presence` (pop in); `setNavigation(true)` for the
  gamepad's focus on a screen of widgets; `pointerOverUi()` before the game takes a click; `point(id)` for
  `Game::scenarioPoint`. Player-visible strings come from the game's string table. `docs/ui.md`.
- **Entities (ECS).** Optional: link `quench_ecs` for a game with many kinds of objects. An `ecs::World` member
  (declared after the scene and whatever else its components point at), `world.flecs()` is the Flecs world: its
  own C++ API for entities, components, queries, systems and observers. Systems made with
  `.kind<ecs::FixedStep>()` run in `world.fixedStep(dt)` (call it in `Game::fixedStep`), all others in
  `world.update(dt)` (in `Game::update`), each in the order they were made. Inside a system, make and change
  entities through its stage (`it.stage().entity()...`, or the iterator's entities), never through `world.flecs()`:
  the world is read-only while systems run (a Debug build aborts there, a Release build does not notice and breaks
  the tables under the running systems). Engine handles (a scene instance, a
  body) live in components; an observer on the component's removal gives them back. A `flecs::query` member is
  reset before the world goes (it ends itself in it: a crash at exit otherwise). No Flecs worker threads, no
  reflection or JSON. `docs/ecs.md`.
- **HTTP requests.** `quench_net`, linked into every game: a `net::Client` member, `client.update()` once a frame in
  `Game::update` (every handler runs there, on the main thread), `client.send(net::Request, net::Handlers)` with
  `onHeaders`, `onChunk` (with `Request::streamBody`: server-sent events, streamed audio) and `onDone` (once per
  sent request, also after `cancel(id)`; `Response::ok()` is the transport, `success()` a 2xx status). HTTPS only
  (plain http to `localhost`, `127.0.0.1`, `[::1]` only); `send` fails at once for a refused URL and on platforms
  without a backend (Linux, Windows, the Node.js build: `client.available()` is false; hide the feature there).
  Every request has a timeout (30 s) and a body limit (16 MB) by default. The log never shows a header's value or
  the query string, so keys go in headers; a player's API key is the player's: keep it in the user directory, never
  in the repository, a scenario or a log line. Tests use `net::FakeNetwork` (`ClientDesc::fake`, a manual
  `ClientDesc::clock`). In a browser the server must allow the page's origin (CORS). [reference.md](reference.md),
  "HTTP requests"; `docs/net.md`.
- **Assistant.** `quench_assistant`, linked into every game: a language model that operates the game through tools
  it registers (an OpenAI-compatible API: OpenRouter, OpenAI, a local server, by `assistant::ProviderSettings`
  only). An `assistant::Assistant` member, `update()` once a frame in `Game::update` (its requests' answers and the
  tool handlers run there); `tools().add(assistant::Tool{name, description, inputSchema (JSON Schema), annotations,
  handler})`, the handler returning `assistant::ToolResult::ok(text or JSON)` or `ToolResult::error("readable")`
  (bad arguments never reach it: they fail the schema and go back to the model as an error); `setSystemPrompt`,
  `setStateSummary` (called once per turn); `ask(text)` for a typed turn, `askByVoice(recording.wav())` for a
  recording to speech, `ask(text, {.source = assistant::InputSource::Event, .maxRounds = 2, .maxActions = 1})` for
  a turn the game starts on an event ("Rover 2 arrived at E7": marked to the model as not the player's words, under
  `setEventHeading`; `maxActions` caps calls of tools not marked `readOnly`), `cancel()`; one operation at a time
  (a second is refused with "busy": queue events in the game). The history is a budget of estimated tokens
  (`limits().historyTokens`, 6000). Show `state()`,
  `toolName()`, `partialText()`, `answer()`, `failure()` each frame; play `takeSpeech()` through the audio system.
  The player's key goes in `settings().apiKey` only: `settingsToJson()` and `historyJson()` leave it out; tell the
  player what leaves the machine (`docs/assistant.md`, "Privacy"). `stats().usage.cachedTokens` shows the provider's
  prompt cache; for Anthropic's models set `settings().cacheMarker = true`. Tests: `assistant::AssistantDesc::fake` with a
  manual clock. [reference.md](reference.md), "Assistant"; `docs/assistant.md`.
- **Live session.** `assistant::LiveSession`: a spoken conversation with OpenAI's GPT-Live that listens all the
  time, answers by voice and calls the same `assistant::Tool`s (through its backend model). Feed it the microphone's
  streaming mode (`app.microphone().start({.sampleRate = 24000, .stream = true})`, `takeStream()` into
  `sendAudio()`), play `takeAudio()` through an `audio::VoiceStream` on a bus, report
  `setPlaybackActive(voice->audible())`, show `state()` and the transcripts from `takeEvents()`, report the game's events with `appendCommentary()` (said) or
  `appendThinking()` (silent). It bills every open second; it closes itself after `settings().idleSeconds` without
  speech. macOS and iOS only (no WebSocket backend elsewhere; a browser needs WebRTC, not there).
  [reference.md](reference.md), "Live session"; `docs/live.md`.
- **Jobs.** `app.jobs()`: `run`, `parallelFor`; poll `Job::done()` across frames for long work, `wait` only for work
  the frame needs now. Jobs must not throw. `docs/assets.md`, "Job system".
- **Input.** `app.input().addAction(name, {bindings})` with `Binding::key("Space")` (returns an optional:
  dereference it), `Binding::gamepad`, `Binding::gamepadAxis`, `Binding::mouse`; read `value`, `down`, `pressed`,
  `released`, `axis(negative, positive)`; `fingers()` for touch. Key names are SDL scancode names.
  `docs/app.md`, "Input".
- **ImGui.** Windows in `Game::ui` (`#include <imgui.h>`), placed inside `app.safeArea()`. Hide timings when
  `app.deterministic()`, so captures compare.
- **Files.** `quench::fs` (`include/quench/core/FileSystem.h`): `readAsset`, `readAssetText` for the game's
  assets; `readUser`, `readUserText`, `writeUser`, `writeUserText` for settings and saves in the user directory
  (`SDL_GetPrefPath(organization, name)`; `--user-dir DIR` replaces it). In scripted runs (`app.scripted()`) start
  from defaults and leave the user's files alone.
- **Logging.** `quench::log::info("game", "...", args...)`, also `error`, `warning`, `debug`; `log::Throttle` for
  messages that could repeat every frame.
- **Heat (phones).** The engine reports the thermal state (`stats().thermal`) and changes nothing by itself. A game
  that wants to react enables `app.thermalGovernor()` (`ThermalGovernorDesc`: limits per state, the hold before
  they are lifted, an `onChange` callback), ideally behind a player setting (the template's `adapt_to_heat`, off).
  The App applies its frame rate limit on top of `setMaxFrameRate` (`frameRateLimit()` is the result); the game
  renders at `thermalGovernor().renderScale(playerScale)` and turns its own effects down while `reduceEffects()`.
  Never overwrite the player's settings with the limits. `docs/app.md`, "Thermal state".
- **Slow devices (phones, browsers).** `app.mobile()` is true on a phone or tablet, also in its browser, and with
  `--mobile` on a desktop: choose lighter defaults there (a render scale below 1 first: most of a frame's GPU time
  is per pixel) and consider `app.setMaxFrameRate(60)` against heat. A browser reports no thermal state, so for
  devices that do not keep up enable `app.loadGovernor()` (`LoadGovernorDesc`): while frames on the screen come
  late it lowers a factor for the render scale, and raises it again when they fit; the game renders at
  `loadGovernor().renderScale(playerScale)`. `docs/app.md`, "Frame load"; [reference.md](reference.md), "Slow
  devices".
- **Profiling.** `#include <quench/core/Profile.h>`: `QUENCH_PROFILE_ZONE("game.ai")` (a zone to the end of the
  scope, a literal name), `QUENCH_PROFILE_ZONE_DYNAMIC`, `QUENCH_PROFILE_ZONE_TEXT`, `QUENCH_PROFILE_PLOT`,
  `QUENCH_PROFILE_MESSAGE`, `QUENCH_PROFILE_THREAD_NAME`; a job's zone gets its name from
  `app.jobs().run(name, fn)`. They are nothing unless the engine is configured with `-DQUENCH_TRACY=ON`; the app
  already marks frames and times its loop, the renderer's passes and the engine's modules.
  [reference.md](reference.md), "Profiling".

### 4. Verify

`docs/app.md`, "Scenarios", "Offscreen runs", "Captures and golden images".

- **Offscreen.** Runs with `--script`, `--capture` or `--quit-after` show no window, take no input from real devices,
  play no sound (the mix runs offline) and open no microphone (the fake source). Never start a run with `--onscreen` or without those flags (it opens a
  window and plays sound) without asking the user.
- **Scenarios** (`--script FILE`): `wait`, `until`, `expect`, `mark` (then `d_NAME`), `down`, `up`, `tap`, `touch`,
  `click`, `mouse`, `gamepad`, `resize`, `capture`, `audio_measure`, `perf_begin`, `perf_end`, `max_frame_rate`,
  `thermal_state` (a fake thermal state, `system` ends it; also `--thermal-state NAME`), `frame_load` (fake frame
  times for the reaction to late frames, `system` ends it), the fake microphone's `mic_*` commands, `include`, `quit`.
  Values: the game's (`scenarioValue`), `time`, `action:NAME`, `audio_played`, `audio_rms`, `mic_state`,
  `mic_seconds`, `mic_recorded`, `gpu_resources`,
  `thermal_reaction`, `frame_rate_limit`, `load_scale`, `mobile`, `imgui_id_conflicts` (ImGui items sharing an ID in one frame, each also
  logged as an error: `expect imgui_id_conflicts == 0` after showing a panel) and more.
  Each check logs `ok` or `FAIL line N`; the exit code is 1 when one failed. Scripted runs are deterministic: one
  fixed step per frame. Points in percent (`50% 50%`) or `@NAME` work at any window size.
- **ctest.** One test per scenario with `FAIL_REGULAR_EXPRESSION "FAIL line"`, as the template's `smoke`.
- **Captures.** `--capture FILE.png --capture-at S --quit-after S`, or `capture NAME.png` in a scenario (relative
  paths go to the user directory: give tests `--user-dir`). `--frame-size WxH` makes captures independent of the
  display density. Look at every new capture (open the PNG) before calling a feature done.
- **Golden images.** Compare a capture with a reference in the game's repository with the engine's image compare
  tool built in the game (CMake in [reference.md](reference.md), "Scenario checks, captures and golden images").
  References depend on the GPU backend and the device; change one only on purpose, after looking at both images.
- **Performance.** `perf_begin LABEL` .. `perf_end` in a scenario (real time; logs a `perf:` line and sets `perf_*`
  values) or `App::beginPerf` / `endPerf`. Measurements need `--onscreen`: ask the user first. `docs/performance.md`.
  Where the time goes: a Tracy capture of an offscreen scenario with the engine's `tools/tracy_capture.py` (zones per
  perf region in a CSV, no GUI; never start Tracy's GUI, it opens a window). `docs/performance.md`, "Profiling with
  Tracy".

### 5. Gates

Before a commit in the game: build `debug` and `release`, `ctest --preset debug` and `ctest --preset release`, take a
capture and look at it, and log the numbers in the game's devlog (`devlog/README.md`). A change that can behave
differently on a phone also runs on the device (ask the user first; agents cannot see the device screen).

## iOS

The template's presets: `host-tools` (the macOS `quench_shaderc` and `quench_cook` the cross builds run),
`ios-sim-release` (Simulator, ad-hoc signed), `ios-xcode` (device: Xcode project with Automatic signing,
`-DQUENCH_IOS_TEAM=<team id>`). Commands in [reference.md](reference.md), "iOS"; device runs and signing in
`docs/app.md`, "iOS runs". Cooked textures are ASTC 4x4 in iOS builds and BC7 on the Mac (`TEXTURE_FORMAT auto`).
Never write team ids, device UDIDs or personal names into the repository.

## Web

Experimental (engine `docs/platforms.md`, "Web (WebAssembly)"; `docs/app.md`, "Web runs"): the template's `web`
preset builds the game as single-threaded WebAssembly on the browser's WebGPU, `<name>.html` with `.js`, `.wasm`
and the assets in `.data`, to be served over HTTP. Verified in Chrome and Safari on a Mac only (the engine's
demo; a template game in headless Chrome). What differs there:

- No ray tracing, GPU timing, HDR output or worker threads (`App::jobs()` runs jobs on the frame thread): effects
  take their fallbacks by `gpu::Caps` as on any device, so do not branch on the platform.
- **First visit and loading screen.** The browser compiles the pipelines beside the page, for seconds on the first visit.
  The page counts them ("Compiling shaders 41 / 121") and goes with the first frame. Hold it while the models of the
  first view load: `app.setLoading(true)` in `init`, `app.setLoading(false)` once `AssetRef::ready()`. Create
  pipelines and scenes at the start, not when they are first seen: a frame waits for a pipeline it draws with.
  `quench_add_game(... WEB_PAGE web/page.html)` gives a game its own page ([reference.md](reference.md), "Web").
- **WGSL allows 8192 bytes of variables in a function,** and Safari holds to that while Chrome does not. The shader
  build optimizes for it. A very large surface shader can still pass in Chrome and fail in Safari, so open the page in
  both.
- Never wait for the GPU in a frame on the screen (`Device::download`, `waitIdle`, `Fence::wait`, a `map()` before
  its fence): the frame comes late. Poll the fence across frames (a download
  recorded into the frame's command buffer: `commands.completionFence()`); take captures in offscreen runs.
- The default user directory (settings, saves) is kept in the browser's IndexedDB between visits (loaded before
  `init`, stored after each `fs::writeUser`; not the last moment before a tab closes, not across browsers or private
  windows; in memory when IndexedDB is missing or blocked; `docs/app.md`, "User files in a browser"); `--user-dir`
  stays in memory. Sound starts with the first click, key or touch; so does the microphone's input, which also
  needs an https page (or localhost) and the browser's own prompt.
- Everything in `.data` loads before the first frame. Large files the game can start without (music) go into
  `quench_add_game(... DEFERRED_ASSETS music/*.mp3)`: beside the page in `<name>.assets/`, fetched while the game
  runs. Ask for them early with `fs::requestAsset(path, priority)` and use one only once `fs::assetState(path)` is
  `fs::AssetState::Present` (`Deferred`, `Fetching`, `Failed`, `Missing` otherwise; never wait for it). On the
  desktop and iOS they are in the bundle, `Present` from the start, so the same code runs there. A site publishes
  the `<name>.assets/` folder with the page. `docs/assets.md`, "Deferred assets".
- **Publishing.** The engine's `tools/package_web.py` packs a build for a website (gzip that the page unpacks, addresses
  with the build's hash); add the licence texts of what the game ships. Publish only when the user asks.
- Cooked textures are BC7 there (`TEXTURE_FORMAT auto`), which desktop browsers have; phones' browsers need
  `TEXTURE_FORMAT basis` (run in Chrome and WebKit on a Mac, on no phone).
- Checks: the same scenarios, run in headless Chrome by the engine's `tools/web_check.mjs`
  ([reference.md](reference.md), "Web"). Say "in headless Chrome on the Mac" when reporting them; how the page
  looks, plays and sounds is the user's to check.

## Rules a game keeps

- No blocking loads and no blocking loop: assets, sounds and long work finish across frames; the engine owns `main`.
- Threads only through `app.jobs()`: no `std::thread`, no second thread pool. Jolt runs on it through
  `PhysicsWorld`.
- Files only through `quench::fs`: assets read-only, writes only into the user directory; no `std::ifstream`,
  `std::ofstream` or `fopen` in game code.
- Graphics only through `quench::gpu` and `quench::render`: no SDL GPU calls or types, no Metal or other platform
  headers in game code; effects by `gpu::Caps`, never by `#ifdef`.
- Right-handed, Y up, meters, kilograms, seconds; reversed depth (near 1, far 0).
- Errors are values (`quench::Result`, `Error`); bad data gets a fallback and a log line, never a crash.
- Every asset has a licence that allows its use, listed in a `CREDITS.md` next to it.

## Common pitfalls

- Replacing the template's player cube breaks `scenarios/smoke.txt`: it checks the template's values (`x`, `z`,
  `speed`). Change the scenario with the game.
- `Binding::key(name)` returns `std::optional<Binding>`: an unknown name is empty, and dereferencing it is undefined.
- `SceneAssets::update()` is the game's job, once per frame in `Game::update`; without it placed models stay
  placeholders.
- Declare `Scene`, then `SceneAssets`, then the `AssetRef`s, or reset them in reverse in `shutdown`:
  `SceneAssets` must go after every reference to its assets and before the scene.
- One `Renderer::render` per scene and frame; set `View::cut` when the camera jumps or the scene switches.
- A shell drawn around a model (an inverted-hull outline, a glow) shadows the model it surrounds, most visibly
  with the camera close up: take it out of the shadows with `SceneAssets::setCastsShadows(instance, false)`
  (`Scene::setCastsShadows` for an instance of the game's own), or give its material `ShadowMode::None`.
- Timings drawn in ImGui make captures differ between runs; hide them when `app.deterministic()`.
- A capture path without a directory lands in the user directory, which is the real one unless `--user-dir` is
  given.
- `FETCHCONTENT_SOURCE_DIR_QUENCH` stays in the cache: a build that looks pinned may still use the local checkout.
- The first configure of a build directory downloads every pinned dependency; the first configure on a machine
  also builds DXC for the ray query shaders (minutes, once, kept in `~/Library/Caches/Quench`).
- iOS and web builds need `host-tools` built first; a game that cooks assets needs `quench_cook` there as well (the
  template's presets build and pass both). The web preset is configured through `emcmake`.

## Keeping this skill current

Edit both documents in the engine's `.agents/skills/quench-game/` with changes to public APIs, game
templates, flags, scenario commands, cooking or build rules. Run `tools/check.sh step skill` in the
engine before release, including a shortened release. Review behaviour and examples by hand too.
New games get a copy through `tools/new_game.py`. Refresh existing copies when updating the engine.
If the skill describes newer features than the pin, check the selected headers and the CMake cache
before using them. A local override can expose APIs missing from a clean build.
