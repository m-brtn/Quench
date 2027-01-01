# Roadmap

Stages from the empty repository to ray tracing. Nothing below is implemented unless marked done. The first iteration
agreed with the user covers stages 1 to 3. All documentation: [index](README.md).

## Stage 0: rules and documentation (done 2026-11-05)

`AGENTS.md`, `docs/`, `devlog/`. No code.

## Stage 1: skeleton and shared infrastructure (done 2026-11-05)

- Done: CMake project, presets (`debug`, `release`, `asan`, `tsan`, `host-tools`, `ios-sim-release`,
  `ios-device-release`), pinned dependencies, `THIRD_PARTY_LICENSES`, `-Wall -Wextra` on engine targets with
  `-Werror` when the engine is built on its own.
- Done: code rules in code: `quench::log`, `quench::Result<T>`, `QUENCH_ASSERT`, the header self-containment check,
  `tools/format.sh --check`; exceptions stay enabled ([AGENTS.md](../AGENTS.md#errors-and-assertions)).
- Done: shader toolchain: `quench_shaderc` (from TrailForge, entry guards `QUENCH_ENTRY_<name>`), `#include` with a
  depfile, resource counts in the blob table, `quench_add_shaders()` for engine and game shader sets.
- Done: `quench_core`: `FixedStepClock`, JSON, `quench::fs` (standard library backend), worker thread priority.
- Done: `quench_physics`: `PhysicsWorld` with both games' additions (Apple QoS for Jolt's workers, `tempAllocator()`).
- Done: CTest with headless tests, one CTest test per case.
- Done: the `wasm-node` preset: the headless targets and their tests built with Emscripten and run under Node.js,
  single-threaded (`PhysicsWorld` uses Jolt's `JobSystemSingleThreaded` there).
- Moved: a separate `headless` preset is only useful once non-headless targets exist; it came with stage 2.

## Stage 2: GPU layer (done 2026-11-05; the iPhone run came with stage 3)

- Done: `quench::gpu` over SDL GPU: device, buffers, textures, samplers, pipelines, command recording, uploads,
  downloads (render target captures), mipmap generation, blits, fences, presentation to a window, `gpu::Caps`.
- Done: GPU timing behind the layer (`SdlGpuTimingMetal.m`, isolated until the native Metal backend replaces it).
- Done: `quench_app` with the SDL backends of `quench::fs` (SDL_IOStream) and of the log (SDL_Log); the `headless`
  preset (`QUENCH_HEADLESS`: no SDL).
- Done: GPU tests on the Mac (Metal), in the iOS Simulator (the `ios-sim-tests` preset) and on Vulkan through MoltenVK
  on the Mac, with the Metal API validation layer and the Khronos validation layer.
- Moved to stage 3: the run on the iPhone. A test executable needs a signed app bundle to run on the device, and the
  iOS bundle CMake comes with stage 3; the sample app is checked there.

## Stage 3: app shell (done 2026-11-05, version 0.1.0)

- Done: SDL main callbacks (`quench_main`), window and lifecycle, the game interface, common flags (`--quit-after`,
  `--capture`, `--capture-at`, `--script`, `--window`, `--frame-size`, `--gpu-driver`, `--gpu-debug`,
  `--present-mode`), deterministic scripted runs, scenario runner with scripted input and `perf_begin` / `perf_end`,
  ImGui on `quench::gpu`, input actions (keyboard, mouse, gamepad, touch), iOS bundle and app icon CMake
  (`quench_add_game()`, Ninja and Xcode). Reference: [App shell](app.md).
- Done: the GPU tests and the sample on the iPhone (moved from stage 2): `quench_device_tests` and hello, built with
  the `ios-xcode` preset and run through `devicectl`; what is on the screen was checked by the user.
- Done: `examples/hello`: a lit mesh with ImGui, capture checks against `tests/golden/` (Metal, and Vulkan through
  MoltenVK), an input scenario and a benchmark scenario; first budgets in [Performance](performance.md).
- Done: `templates/game` and `tools/new_game.py`, which creates a game from it, pins the engine and checks that it
  builds and starts.
- Done: version 0.1.0, release notes in [docs/releases/v0.1.0.md](releases/v0.1.0.md).

## Stage 4: games on the engine (done for TrailForge 2026-11-05, version 0.2.0; Ashfall not now)

TrailForge first, then Ashfall: replace their copies of stages 1 to 3 with the engine, following
[Migration](migration.md). The games are not built or tested in engine work unless the user asks (user decision,
2026-11-05); then `tools/check_games.sh` (build against the local engine, start, quit cleanly) and each game's gates.

- Done: `tools/check_games.sh`.
- Done (TrailForge): `PhysicsWorld`, `FixedStepClock`, JSON and the shader build from the engine, pinned with
  FetchContent (2026-11-05; progress table in [Migration](migration.md)).
- Done (TrailForge): the renderer on `quench::gpu`, ImGui through the engine's `ImGuiRenderer`, first with
  TrailForge's own window and loop; pinned to engine `3dfb9f4` (TrailForge `658fd77`, 2026-11-05).
- Done (TrailForge): the app shell (`quench_main`, `quench_app`: SDL main callbacks, the engine's flags, scenario
  runner, captures, perf regions), run on the iPhone; pinned to engine `d708783` (TrailForge `b97883e`, 2026-11-05).
  TrailForge's input stays a game layer fed through `Game::event`, and its physics keeps its own clock inside
  `Game::update`.
- Not now (user decisions, 2026-11-05): TrailForge's physics through `Game::fixedStep` (game work), Ashfall, and
  the input layer generalized from both games.
- Done: version 0.2.0, release notes in [docs/releases/v0.2.0.md](releases/v0.2.0.md). TrailForge stays pinned to
  `d708783` until it moves to `v0.2.0`.

## Stage 5: render modules and the retained scene (done 2026-11-05, version 0.3.0; games not switched)

User decisions for this stage (2026-11-05): engine only (TrailForge and Ashfall are not switched to the modules; their
code may be moved), verified with the engine's tests and the engine demo; no version change. Released afterwards as
0.3.0 at the user's request (2026-11-05, 21:22).

- Done: `quench_render` ([Render module](render.md)): the retained scene (meshes, RGBA8 textures, materials,
  instances, lights, environment, by generation-checked handles); material registration replaces the fixed `MatId`
  enums.
- Done: the standard frame: sun shadow cascades (standard depth), the HDR pass with reversed depth, sky and atmosphere
  (TrailForge's daylight palette), height fog, motion vectors with TAA (TrailForge's) or FXAA, bloom, tone mapping
  (ACES, AgX); game passes at five stages and game surface shaders lit by the engine; fallbacks by device support.
- Done (added by the user to this stage, 2026-11-05): HDR display output with the tone mapping: the swapchain
  composition in `quench::gpu`, `--hdr auto|on|off` and the app API, an HDR tone curve up to the display's headroom,
  the UI at paper white, SDR captures. Checked on the Mac (Metal; Vulkan through MoltenVK) and in the iOS Simulator
  through readbacks and capture peaks only: this Mac's display has no HDR range. On the iPhone: the device test app,
  the demo's checks, the display headroom read every frame (current and potential), and the user's look. Also fixed
  after a user report: the sun disc was darker than its glow at a low sun ([Render module](render.md#sky-and-sun)).
- Done: scenario points in percent of the window or named by the game (`Game::scenarioPoint`), so the demo's checks
  pass at any window size (the portrait iPhone included).
- Done: the engine shader library (`shaders/quench/`) with the shared functions the frame needs (hashes, noise, BRDF
  terms, shadows, sky, fog, tone curves, the fullscreen triangle) and uniform structs shared by C++ and HLSL. The other
  shared functions of the games move when a module needs them.
- Done: render tests (CPU cases and offscreen renders, on Metal and on Vulkan through MoltenVK), the engine demo with
  one section per rendering feature (stage 10), its golden captures and `tools/package_demo.sh`.
- Changed: "every module moved with capture comparisons in the game it comes from" became the engine's own captures
  (the games are not switched). Switching TrailForge's renderer to `quench_render` is later work, when the user asks.
- Done later: cut-out shadows of alpha-tested materials and translucent, tinted shadows of alpha-blended ones
  (0.6.0, after the user's report from the iPhone); motion vectors of skinned meshes (stage 8); GPU timing per pass
  (stage 9, on the native Metal backend); normal maps (0.9.0); scripted gamepad input in the iOS Simulator (checked
  on 2026-11-06 after 0.9.0: hello's `input.txt` 14 passed, the demo's `physics.txt` 18, `input.txt` 22 and
  `menu.txt` 35, none failed; it did not attach there on 2026-11-05; the likely fix, not checked against an older
  build, is the offscreen runs' change that makes the virtual pad the only gamepad `Input` and ImGui use).
- Not done, remaining: Ashfall's screen-space bounce light and sun shafts (optional modules; GTAO in their place
  for the occlusion and Ashfall's reflections, generalized, as SSR since 2026-11-07);
  motion vectors for other vertex-deformed surfaces (custom vertex shaders); quality presets; GPU timing per pass on
  SDL GPU; HDR seen on a Mac HDR display (this Mac's display has no HDR range; on the iPhone the user looked at the
  demo's HDR section, on and off, on 2026-11-05: "everything is fine"); PQ encoding for `Hdr10` output; auto
  exposure.
- Done: version 0.3.0, release notes in [docs/releases/v0.3.0.md](releases/v0.3.0.md).

## Stage 6: assets (done 2026-11-05, version 0.4.0, shader hot reload and Basis Universal 2026-11-07; games not switched)

User decisions for this stage (2026-11-05): engine only (the games are not switched, built or tested), verified with
the engine's tests and the demo's new "Assets" section. Described in [Jobs, assets and the cook](assets.md).

- Done: the job system on enkiTS (`quench::JobSystem` in `quench_core`): one pool, tasks with dependencies,
  parallel-for, a wait that runs other jobs, a mode without workers (the single-threaded web build), worker priority
  through `raiseWorkerThreadPriority()`. Jolt's jobs run on it through a `JPH::JobSystemWithBarrier`
  (`PhysicsWorld(JobSystem*)`); the demo's physics capture is byte-identical with Jolt's old pool, with one thread and
  with the job system.
- Done: `quench_assets`: asset IDs (XXH64 of the path) and reference-counted handles (`AssetRef<T>`), a manager with
  a cache, placeholders while loading and on failure (an error and a log line, never a crash), memory budgets per type
  with eviction of unreferenced assets, reads and decodes on jobs, a per-frame GPU upload budget, and a time budget
  per frame for the jobs the frame thread runs when there are no workers. `quench_render`'s `SceneAssets` puts
  textures and models into the retained scene.
- Done: `quench_cook` (host tool, `quench_cook_assets()` and `quench_add_game(... COOKED_ASSETS ...)` in CMake): glTF
  and GLB through fastgltf, PNG and JPEG through stb_image, KTX2 in; cooked models (meshoptimizer: optimized,
  quantized, LODs, encoded streams) and KTX2 textures (BC7 where possible, else RGBA8; mipmaps filtered in linear
  light) out; byte-identical output for any number of workers; a depfile per asset. Generalized from TrailForge's
  `tools/texc` (`TexCore.h`) and `src/core/Ktx2.cpp`. TrailForge's `texc` / `modelc` and Ashfall's Python converters
  stay in the games until they switch.
- Done: asset hot reload on the Mac (with `--hot-reload` or `AssetManager::setHotReload`, a changed file in the asset
  directory reloads in place), checked by replacing files while the demo ran and by rebuilding `quench_demo_assets`.
- Done: streaming by distance (`StreamingGrid`, generalized from TrailForge's `TerrainTiles`): cells load and unload
  around a focus point with hysteresis, nearest first.
- Done (2026-11-07, 0.10.0): ASTC 4x4 textures for iOS. The cook encodes them through astc-encoder
  (`--format astc`), `quench_cook_assets(TEXTURE_FORMAT auto)` cooks ASTC in iOS builds and BC7 elsewhere, and the
  runtime samples them where `gpu::Caps::astcTextures` is set (otherwise an error and the placeholder). Checked by
  PSNR in the cook's tests, `render.scene_assets_texture_states` on the Mac's three backends and the Simulator's
  two, and the demo's Assets section in the Simulator and on the iPhone 17 on both backends.
- Done (2026-11-07, 0.10.0): asset hot reload on a device, without an asset server. Development builds read
  assets from an overlay in the user directory first (`fs::makeOverlayBackend`, CMake option
  `QUENCH_ASSET_OVERLAY`), and `tools/push_assets.sh` copies files whose content changed into it with `devicectl`.
  Checked on the iPhone 17 with the demo's Assets section (`scenarios/hot_reload_device.txt`: one texture pushed,
  reloaded about a second later). Normal and emissive textures in the standard surface came with stage 11.
- Done (2026-11-07, 0.10.0): shader hot reload on desktops. `quench_add_shaders()` writes a manifest per set
  (the source, the included files, the build's compile commands); with `--hot-reload` the app watches the sets of
  live pipelines, compiles a changed set again through `SDL_CreateProcess` without waiting for it and creates its
  pipelines again behind the same handles; after a compile error the old code stays. Checked by
  `gpu_device.shader_hot_reload` on the Mac's three backends and by an edit of the renderer's tone mapping in the
  running demo (offscreen) on SDL GPU and the native backend ([App shell](app.md#shader-hot-reload)).
- Done (2026-11-07, 0.11.0, on the Mac): Basis Universal textures, one cooked set for every device. The cook
  writes ETC1S or UASTC KTX2 files (`--format basis`, `quench_cook_assets(TEXTURE_FORMAT basis BASIS_CODEC ...)`;
  by default UASTC for data and normal maps, ETC1S for color), and the runtime transcodes them on the loading job
  to what `gpu::Caps` allow: UASTC to ASTC 4x4, BC7 or ETC2, ETC1S to ETC2, ASTC 4x4 or BC7, otherwise RGBA8 with a
  log line. ETC2 is sampled on the native Metal backend (SDL GPU has no ETC2). Transcoder in `quench_assets`
  (0.96 MB), encoder in the cook only; the transcoder's tests also run as WebAssembly under Node.js. The default stays
  BC7 on the Mac and ASTC on iOS: on the demo's textures ETC1S is 13 times smaller than BC7 but 19 dB worse on
  color, UASTC half the size (and no smaller once a package is compressed) and 1.5 dB below BC7, and both cost a
  slower cook and a transcode at load time ([Assets](assets.md#basis-universal)). The demo's Assets section loads
  two Basis sets of its tiles. Open: a run on an iPhone (transcode times, ETC2 on the native backend) and a look at
  the tiles on its screen.
- Done: version 0.4.0, release notes in [docs/releases/v0.4.0.md](releases/v0.4.0.md).

## Stage 7: audio (done 2026-11-06 except the checks on the iPhone and by ear, version 0.5.0; games not switched)

Requested as P0 by the user (2026-11-05), after stage 6 so that sound files load through the asset system and decode
on the job system. Written for the engine; TrailForge's miniaudio device and offline capture were read, its mixer is
game-specific and was not moved (both games keep their own audio until the user asks to switch them). Built while
the user was away: the decisions are in the devlog of 2026-11-06 ("decided without the user"). Described in
[Audio](audio.md).

- Done: `quench_audio`, a headless mixer: 32-bit float stereo at 48 kHz, voices resampled per voice, a bus tree
  with volume, mute, pause and meters, sounds as an asset type (decoded on jobs), streamed music with crossfades,
  generators and a PCM stream the game feeds, click-free parameter changes, 3D sound (one listener, four
  attenuation models, constant-power panning, Doppler) and a voice limit with priorities and stealing. Tested in
  CTest (also under the sanitizers), in the iOS Simulator and under Node.js.
- Done: device output through miniaudio (`quench_audio_device`, pinned at TrailForge's commit), with the audio
  callback thread as the one documented exception to the job-system rule; the iOS audio session (category,
  activation, interruptions, route changes; of these only setting the category ran, in the iOS Simulator), suspend
  and resume with the app lifecycle.
- Done: `App::audio()`, `--no-audio`, `--audio-device NAME`, `--audio-capture FILE.wav` (offline mixing on the
  frame clock, deterministic in scripted runs), the scenario command `audio_measure` (RMS per channel, peak, the
  strongest frequency) and the `audio_*` values; `quench_cook sound` and `quench_cook_assets(... SOUNDS ...)`.
- Done: the demo's "Audio" section with its scripted check (39 checks on the measured mix) and golden captures for
  Metal and Vulkan through MoltenVK.
- Done (2026-11-07, 0.10.0): Ogg Vorbis sounds and streams through miniaudio's stb_vorbis (no new
  archive), in the cook too; streamed Vorbis loops and crossfades without a length (checked by measurement, also
  under Node.js).
- Done (2026-11-07, 0.10.0): reverb buses with per-sound sends (Freeverb through miniaudio's
  verblib, no new archive), on the audio thread without allocation; the demo's reverb switch and room size, a mix
  check and a check mode item (checked by measurement: decay times by room size, bit-exact when unused, also under
  Node.js and ThreadSanitizer; not listened to).
- Done (2026-11-07, 0.10.0): HRTF for headphones from the SADIE KU100 set (Apache-2.0, as
  Resonance Audio distributes it, reduced to a 198 KB table in the repository), interpolated between directions with
  per-ear delays, direct convolution per voice for at most `hrtfVoices` sounds (the others panned), off by default
  and switched with a crossfade; the demo's HRTF switch, a mix check and a check mode item (checked by measurement:
  level and time differences between the ears at 48 and 44.1 kHz, bit-exact when off, no click when moving or
  switching, no allocation, also under Node.js and ThreadSanitizer; about 1.2 µs per voice and millisecond of audio
  on the M4 Pro; not listened to).
- Not done, remaining: listening (the Mac's output, headphones, the iPhone), the iPhone run of the stage 7 code
  (silent switch, interruptions, route changes, background and foreground), browser output by ear (Web Audio is
  built since 2026-11-10, not listened to),
  occlusion and filters, near-field or personal HRTFs, reverb zones and early reflections, virtual voices, Opus, gapless MP3 (encoder delay and padding are not trimmed). The release went ahead before the checks by ear and on the iPhone (decided without the user,
  2026-11-06, as recommended); they are listed as not verified in the release notes.
- Done: version 0.5.0, release notes in [docs/releases/v0.5.0.md](releases/v0.5.0.md).

## Stage 8: animation (done 2026-11-06, version 0.6.0; its remaining work on 2026-11-07, version 0.10.0; except the checks in motion and on the iPhone)

Requested as P0 (skinning, state machines, blending, events) and P1 (partial and additive blending, IK and foot
placement, retargeting, attachments) by the user (2026-11-05). Written for the engine: neither game has skeletal
animation to move. Built while the user was away: the decisions are in the devlog of 2026-11-06 ("decided without
the user"). Described in [Animation](animation.md).

- Done: `quench_animation` on ozz-animation 0.17.0, headless (tested in CTest, under the sanitizers, in the iOS
  Simulator and under Node.js): skeletons, clip sets and graphs as asset types (the rest pose and a log line while
  loading and after a failure; budgets), sampling and 1D blend trees with phase sync, JSON state machines (layers,
  conditions, triggers, exit times, cross-fades), masked and additive layers, events (in order, across loops, with
  large steps), root motion, two-bone and aim IK, foot placement on a game's ground query, look-at, bone attachments
  (`jointWorld`), the update of all characters in parallel on the job system (also with zero workers).
- Done: cooking in `quench_cook` (`skeleton`, `animation`, skins in `.qmodel` version 2; clip settings with loop,
  additive, events and root motion; deterministic) and `quench_cook_assets(... SKELETONS ... ANIMATIONS ...)`.
- Done: compute in `quench::gpu` and `quench_shaderc`; GPU skinning in `quench_render`'s retained scene (a joint
  palette per instance, a compute pass, motion vectors from the previous pose, culling bounds from the palette,
  `RenderStats` with the skinning GPU time), through `SceneAssets` for cooked models.
- Done: the demo's "Animation" section (speed blend, jump and wave, additive lean, look-at, a held torch, footstep
  sounds, foot placement on a ramp and a step, a crowd of up to 512 with its update and skinning times) with its
  scripted check and golden captures for Metal and Vulkan through MoltenVK; a benchmark region with 256 characters.
- Done (2026-11-07, 0.10.0): 2D blend spaces (`blend2d` states, gradient band weights, per-point phases) with
  the demo's steered character (walk back and strafe clips added to the mannequin) and its scripted check and golden
  captures.
- Done (2026-11-07, 0.10.0): animation LOD (`AnimationLod`: every frame, 2nd or 4th by screen size with
  hysteresis, interpolated or held, IK off when small, root motion spread over the frames) and the renderer's reuse
  of unchanged skinned vertices; the demo's option and its scripted check (no capture), measured on the crowd of 256.
- Done (2026-11-07, 0.10.0): dual quaternion skinning (per instance or per skin of a cooked model, linear the
  default) with the demo's twisted pair, its scripted check and golden captures.
- Done (2026-11-07, 0.10.0): retargeting at cook time (`quench_cook animation --retarget`, `quench_cook_assets(...
  RETARGET ...)`: a JSON bone map by name, rest pose and bone direction correction, root and hips translations
  scaled) with the demo's second character (the strider: other names, proportions and a T-pose) walking beside the
  mannequin, its scripted check and golden captures.
- Done (2026-11-07, 0.10.0): blend shapes (glTF morph targets cooked into `.qmodel` version 4, applied by the
  skinning pass before the joints, weights set per instance or by name for a cooked model) with the demo's blob, its
  scripted check and golden captures.
- Done (2026-11-07, 0.10.0): blend shape weights from clips (float channels in clips, cooked from glTF
  `weights` animations, blended like the pose, `AnimationSystem::addChannels`), the demo's blob squashed and
  stretched by its clip.
- Not done, remaining: the look in motion of animation LOD, of the retargeted walk and of the blend shapes; the check in motion by the user (foot sliding, blend pops, IK) and on
  the iPhone. The release went ahead before those checks (decided without the user, 2026-11-06, as recommended);
  the release notes list them as not verified.
- Done: version 0.6.0 (with the cut-out and translucent shadows), release notes in
  [docs/releases/v0.6.0.md](releases/v0.6.0.md).

## Stage 9: native Metal backend and ray tracing (done 2026-11-06 except reflections and indirect light, 0.7.0)

- Metal backend of `quench::gpu` (pixel comparison against the SDL GPU backend on the same Mac), GPU timestamps.
- Acceleration structures from the retained scene; ray-traced shadows first, then reflections, ambient occlusion and
  indirect light, each as a fallback slot. MetalFX upscaling.
- Shader path for ray queries decided by a test first ([Architecture](architecture.md#shaders)).

Where ray tracing runs (discussed with the user, 2026-11-05):

- At first only on the Metal backend: the Mac (M4 Pro) and the iPhone (A20 Pro) are the hardware it can be verified
  on. SDL GPU has no ray tracing and does not expose native handles (libsdl-org/SDL#11147, #12094).
- Every ray-traced effect is a slot with a fallback chosen by `gpu::Caps`, never by platform: shadow maps for shadows,
  screen-space reflections, screen-space or no ambient occlusion and indirect light. The SDL GPU backends (Vulkan
  through MoltenVK today; D3D12, Vulkan on Windows, Linux and Android later) and the WebGPU backend run the same
  game with the fallbacks.
- Later, only for a named need and verified on real hardware: a native D3D12 backend (DXR) on Windows, or a native
  Vulkan backend with the ray tracing extensions on Windows, Linux and the Android devices that have them. WebGPU has
  no ray tracing. Acceleration structures come from the retained scene and the shaders are HLSL (compiled to MSL,
  SPIR-V and DXIL), so games do not change when a backend gains ray tracing. Named by the user on 2026-11-09: both, on
  Windows ([stage 15](#stage-15-windows-part-1-the-build-on-sdl-gpu-2026-11-09-parts-2-to-4-not-started)).

TODO for stage 9:

- [x] Check in MoltenVK's source whether it exposes any Vulkan ray tracing extension (`VK_KHR_acceleration_structure`,
  `VK_KHR_ray_query`, `VK_KHR_ray_tracing_pipeline`). Checked 2026-11-06: no. MoltenVK's extension list,
  `MoltenVK/MoltenVK/Layers/MVKExtensions.def`, has none of the three, neither at tag `v1.4.2` (commit `db66022`,
  the version Homebrew installs here; 207 lines) nor on `main` at `a814250` (2026-10-03). Only prerequisites are
  there: `KHR_buffer_device_address` (line 47) and `KHR_deferred_host_operations` (line 52) at `v1.4.2`. The
  installed `libMoltenVK.dylib` contains no `VK_KHR_ray_*` or `VK_KHR_acceleration_structure` string either. Vulkan
  through MoltenVK therefore always takes the fallbacks.
- [x] Test the ray query shader path before writing ray tracing shaders (2026-11-06; details in
  [Architecture](architecture.md#shaders)). glslang's HLSL front end cannot: it fails on
  `RaytracingAccelerationStructure`. DXC can (SPIR-V and DXIL), and the pinned SPIRV-Cross turns DXC's SPIR-V into
  MSL that runs: a kernel with one `RayQuery` hit a triangle at t = 1.0 on the M4 Pro under the Metal API validation
  layer. Not kept as a CTest: the build has no DXC on macOS yet.
- [x] Design the `quench::gpu` surface for acceleration structures (one bottom level per registered mesh, a top level
  per frame from the scene's instances, refit or rebuild) in [Architecture](architecture.md#ray-tracing), with
  the fallback slots (2026-11-06; built the same day, below).
- [x] Native Metal backend of `quench::gpu` (`src/gpu/metal/`, selected with `--gpu-backend metal`; the default on
  Apple platforms since 2026-11-07, below) and GPU timestamps per pass (`Caps::gpuPassTiming`), 2026-11-06
  ([Architecture](architecture.md#graphics-layer)).
- [x] DXC for the shader entries with ray queries (2026-11-06): v1.9.2609 built from its pinned source archives
  once per machine (macOS has no DXC release binary; not the LunarG SDK); glslang stays for everything else
  ([Architecture](architecture.md#shaders)).
- [x] Acceleration structures in `quench::gpu` on the native Metal backend (`Caps::rayTracing`): a bottom level per
  mesh, a top level per frame, refits for skinned instances (2026-11-06).
- [x] Ray-traced sun shadows (fallback: shadow maps) with cut-out holes, translucent tints and posed skinned casters,
  and ray-traced ambient occlusion (fallback: none) as `quench_render` slots (2026-11-06,
  [Render module](render.md#ray-traced-shadows-and-ambient-occlusion)).
- [x] MetalFX upscaling, spatial and temporal, on the native Metal backend; the temporal one replaces TAA's resolve;
  fallback bilinear with TAA or FXAA (2026-11-06, [Render module](render.md#upscaling)).
- [x] Per-pass GPU timing off unless something reads it (`Device::setPassTiming`, `App::requestPassTiming`,
  `--gpu-pass-timing`); the native backend's CPU time without it checked against SDL GPU (2026-11-06,
  [Performance](performance.md#measurements)).
- [x] Demo section 11, "Ray tracing", with checks and golden images for the native backend and the fallbacks
  (2026-11-06, [Engine demo](demo.md)).
- [ ] Measure ray-traced shadows against shadow maps on the iPhone at 120 Hz and pick the default per device (the
  default stays shadow maps until then).
- [x] Run the native backend on the iPhone (the device test app with `QUENCH_GPU_BACKEND=metal`, the demo's
  benchmarks at 120 Hz, timestamps on the A20 Pro, `Caps::rayTracing` and MetalFX on the device; 2026-11-06), then
  make it the default on Apple platforms: done 2026-11-07 (the user's decision; SDL GPU with `--gpu-backend sdl`, a
  native device that fails to start falls back to it; [Architecture](architecture.md#native-metal-backend)). Not yet
  run on an iPhone as the default, nor looked at there with EDR.
- [ ] Look at the ray tracing section in motion (noise and ghosting with 1 and 2 shadow rays, with MetalFX
  temporal): by the user, on the Mac and the iPhone.
- [x] Ray-traced reflections (fallback: what exists, the sky reflection) and indirect light: done in stage 11 (below).
- [x] Bottom-level compaction and top-level refits: done in stage 11 (below).
- [x] Version 0.7.0, release notes in [docs/releases/v0.7.0.md](releases/v0.7.0.md). Released before the iPhone
  run and before anyone watched the section in motion (decided without the user, 2026-11-06, as recommended); the
  release notes list both under "What was not verified".

## Stage 10: engine demo (done 2026-11-06 except the iPhone run, version 0.8.0)

Requested by the user (2026-11-05). Started in stage 5 (user decision, 2026-11-05; it replaces the planned
`examples/scene`): every stage adds its section, with a scripted check and golden captures, and ends with a packaged
build of the demo in `dist/` (`tools/package_demo.sh`); stage 10 finishes and polishes it. Sections so far: materials
and lights, shadows, sky and fog, post-processing, HDR output, physics, input, assets, audio, animation, ray tracing
([Engine demo](demo.md)).

- One app built with the engine (`examples/demo`, "Quench Demo") for the Mac and iOS: a menu of sections, each a
  small interactive scene of primitives or procedural content (CC0 assets only where a feature needs real content,
  such as an animated character) showing one area of the engine with ImGui controls: rendering (scene, materials,
  lights, shadows, sky, fog, post-processing, anti-aliasing), physics, input (keyboard, mouse, gamepad, touch),
  audio (3D sound, buses, music), assets (asynchronous loading, hot reload, streaming), animation (blending, state
  machines, IK), ray tracing with its fallbacks, and the frame, CPU and GPU times.
- Every section has a scripted check and a golden capture, so the demo is also a test of the engine.

Finished on 2026-11-06 and released as 0.8.0 (Mac and iOS Simulator only, the iPhone was away):

- [x] A coverage audit in [Engine demo](demo.md#coverage), with the gaps that mattered filled: the job pool's
  activity and a job test, hot reload and streaming made visible (a reload note, the streaming rings), memory and
  GPU resources, section load and switch times, a frame-time graph, and the backend with every fallback and its
  reason (`Renderer::fallbacks()`).
- [x] One panel layout for every section (title, description, controls, stats, frame and fallbacks, reset buttons)
  and the same camera on mouse and keyboard, gamepad and touch (one finger orbits, two pan and pinch); the menu by
  keyboard and gamepad.
- [x] Phones: sizes by display density, the safe area, a compact layout (a bar and one sheet at a time, docked at
  the bottom in portrait and on the right in landscape), touch-sized controls. Looked at in the iOS Simulator
  (iPhone 18 Pro Max, portrait and landscape); not on the iPhone.
- [x] Modes: a check mode over the devlog's checks waiting for the user (OK, problem or skip with a note; results as
  JSON in the user directory), a tour and a benchmark of every section into one JSON report; flags in
  [Engine demo](demo.md#flags).
- [x] An About panel (version, build, commit, backend, device, the licences, the controls), settings as versioned JSON
  with a fallback to the defaults for a corrupt file (`--no-settings`; scripted runs ignore them), sections made when
  first shown and switched without growth (checked by `demo_cycle`), a relaunch with the other GPU backend on the Mac.
- [x] Each section in its own file behind one interface (`examples/demo/sections/`); the scenes render the same as
  before (every capture with the windows hidden identical to the stage 9 demo's, Metal and Vulkan through MoltenVK).
- [x] Engine additions the demo needed, for any game: perf regions a game starts (`App::beginPerf` / `endPerf`),
  the memory footprint and live GPU resources as scenario values, a relaunch with other arguments on desktops,
  `--orientation` and `--user-dir`, `Renderer::fallbacks()`, `gpu::backendAvailable()`,
  `quench_cook_assets(... FILES ...)`; Mac trackpad touches are no longer fingers.
- [ ] The iPhone: the check mode, the layouts and the touch controls on the device (by the user).
- [x] Version 0.8.0, release notes in [docs/releases/v0.8.0.md](releases/v0.8.0.md). Released before the iPhone run
  (decided without the user, 2026-11-06, as recommended); the release notes list it under "What was not verified".

## Stage 11: full ray tracing (done 2026-11-06 except the checks by eye and the iPhone 18 Pro Max, version 0.9.0)

Requested by the user on 2026-11-06. Order: foundations, the reference path tracer and the temporal denoiser come
before reflections and indirect light (1-sample effects need temporal accumulation, and the path tracer is their
numeric reference). New effects stay off by default until measured on the user's iPhone. Fallbacks are chosen by
`gpu::Caps`, never by platform. User decisions (2026-11-06): plan the iPhone around render scale 0.67 or 0.5 with
MetalFX; MikkTSpace tangents in the vertices; the engine's own temporal denoiser plus the MetalFX temporal denoised
scaler.

- [x] iPhone baseline (the user, 2026-11-06): the native backend and the stage 9 ray tracing section on the device;
  ray-traced shadows and occlusion at the native 1320x2868 cost 8.02 ms GPU p50 (over the 7.5 ms budget); MetalFX
  temporal within 120 Hz at scale 0.67 and 0.5; the MetalFX temporal denoised scaler is supported on the A20 Pro
  ([Performance](performance.md#measurements)).
- [x] Normal and emissive maps in the standard surface (slots 2 and 3) with MikkTSpace tangents in the vertex
  (`.qmodel` version 3, a 64-byte vertex; the cook generates tangents where a glTF has none; `computeTangents`
  for procedural meshes); `SceneAssets` maps both textures (2026-11-06).
- [x] G-buffer prepass when ray tracing needs it (normal + roughness, base color + metallic, from a surface's
  `surface_gbuffer_fs` or the standard surface); motion vectors in the prepass for the temporal denoiser and MetalFX
  (2026-11-06, [Render module](render.md#ray-traced-lighting)).
- [x] Hit material access for every instance (`RayHit.hlsli`): the triangle, the material's values and its base
  color, metallic-roughness and emissive textures in 256 x 256 texture arrays.
- [x] Normal maps in ray hits and the path tracer (after stage 12, 2026-11-07): the material's texture 2 in the
  linear hit array, read in the raster's tangent frame, by variants of the tracing passes used only in frames where
  an instance has a normal map ([Render module](render.md#ray-traced-lighting)); test
  `renderer_ray_hits_read_normal_maps`.
- [x] A game's surface shaders in ray hits (stage 11's remaining work; 2026-11-07, 0.11.0, on the Mac):
  `quench_add_ray_hits()` compiles the tracing entries again with the game's surface files and a generated switch
  over them; `SurfaceDesc::rayHitShaders` and `rayHit` select the function per surface, the standard surface stays
  the default; `QUENCH_SURFACE_HIT` in the surface file; the demo's checker in the traced mirror (native batch part
  `raytracing_mirror`); test `renderer_ray_hits_run_surface_functions`
  ([Render module](render.md#ray-hits-of-surfaces), [Performance](performance.md#surface-functions-in-ray-hits)).
  Open: the iPhone.
- [x] Counter-clockwise front faces through mirroring transforms in the Metal backend, with a test
  (`ray_query_front_faces`).
- [x] Top-level refit when only transforms change, bottom-level compaction, `rayMemoryBytes`, `rayCompactions`,
  `rayTopRefit` (2026-11-06).
- [x] Split the `accel` timing into `blas` / `tlas` (after stage 12, 2026-11-06): ranges inside `accel`, the bottom
  levels' builds, refits and compactions, and the top level's build or refit.
- [x] Reference path tracer: progressive, next event estimation toward the sun and one local light, furnace test,
  restarts on any change including a new skinned pose ([Render module](render.md#path-tracer)).
- [x] Temporal ray denoiser (SVGF-like without the variance estimate, with anti-lag; `RenderSettings::rayDenoiser`,
  the default) on every traced signal ([Render module](render.md#denoising)).
- [x] Ray-traced shadows for up to 4 local lights (`localLightShadows`, `LightDesc::sourceRadius`); fallback
  unshadowed.
- [x] Shadow maps for spot and point lights as that fallback (0.10.0, 2026-11-07, on the Mac):
  `RenderSettings::localShadowMapSize` (off by default) gives the same lights one map per narrow spot light and six
  (a cube) per point or wide spot light, filtered 4 x 4, through their own surface variant so frames without them
  pay nothing; 7 maps cost 0.3 to 0.4 ms of the M4 Pro's 1080p frame on SDL GPU
  ([Render module](render.md#local-light-shadow-maps), [Performance](performance.md#local-light-shadow-maps)).
  Area lights take them too since the same day (stage 12, below). Open: the cost on a phone.
- [x] GTAO as the screen-space fallback of the traced occlusion (0.10.0, 2026-11-07, on the Mac):
  `AmbientOcclusion::ScreenSpace`, and `RenderSettings::screenSpaceFallbacks` (off by default) for `RayTraced` where
  the device cannot trace; adapted from XeGTAO (MIT), at half resolution with a depth-aware 4 x 4 blur, after a
  depth prepass of its own where nothing is traced; 0.17 to 0.41 ms of the M4 Pro's 1080p frame on the native
  backend ([Render module](render.md#screen-space-ambient-occlusion),
  [Performance](performance.md#screen-space-ambient-occlusion)). Open: the cost on a phone
  (`scenarios/gtao_phone.txt`), a look in motion.
- [x] Ray-traced reflections with hit lighting and a roughness cut-off; sky fallback (no SSR this stage).
- [x] SSR as the screen-space fallback of the traced reflections (0.10.0, 2026-11-07, on the Mac):
  `Reflections::ScreenSpace`, and `RenderSettings::screenSpaceFallbacks` (the same flag as GTAO's) for `RayTraced`
  where the device cannot trace; Ashfall's march generalized (a GGX ray per 2 x 2 pixels, steps relative to the view
  depth), the hit's color from the previous frame's image, a depth-aware resolve; after a prepass with the G-buffer
  where nothing is traced; on the native backend 0.09 to 0.18 ms of the M4 Pro's 1080p frame in the demo's sections
  and 0.70 ms in the tunnel (in place of 3.65 ms of traced reflections), on SDL GPU about 1.9 ms in the tunnel at
  1080p ([Render module](render.md#screen-space-reflections),
  [Performance](performance.md#screen-space-reflections)). Open: the cost on a phone (`scenarios/ssr_phone.txt`), a
  look in motion.
- [x] Indirect light: DDGI-like probes (16 x 8 x 16, 64 rays each per frame), then per-pixel rays; sky ambient
  fallback; furnace test against the sky's light.
- [x] The probe grid in turns for phones (0.10.0, 2026-11-07, on the Mac): `RenderSettings::probeUpdatePeriod`
  traces 1/2, 1/4 or 1/8 of the probes per frame (a fixed round-robin over sub-lattices), probes that come into a
  scrolling grid left out until traced, a jump traces all; on the M4 Pro the probes cost 1.16 ms every frame and
  0.68, 0.43, 0.32 ms in turns, and light settles to within 10 % in 70, 166, 276, 629 frames
  ([Performance](performance.md#probe-grid-in-turns)). Open: the run on the iPhone 17
  (`scenarios/raytracing_phone_probes.txt`) and the phone default chosen from it; priority by distance or change.
- [x] Probe cascades, relocation and classification (stage 11's remaining work; 2026-11-07, 0.11.0, on the
  Mac): `RenderSettings::probeCascades` (1 to 4 grids of 16 x 8 x 16 around the same point, each twice the spacing
  of the one before, blended over the last cell), `probeRelocation` (probes move out of geometry within their cell)
  and `probeClassification` (probes with no surface near them left out: a quarter of their rays, no light), all off
  by default; on the M4 Pro a cascade costs about 1 ms of probes, classification takes 40 to 45 % off them,
  relocation 0.06 to 0.07 ms; native batch part `raytracing_probes` (1 m in 3 cascades: the ground lit out to the
  horizon); tests `renderer_probe_cascades`, `renderer_probe_relocation` ([Render module](render.md#ray-traced-lighting),
  [Performance](performance.md#probe-cascades-relocation-and-classification)). Open: the iPhone
  (`raytracing_phone_probes.txt`, proposed phone default: classification in 4 turns), a look in motion.
- [x] MetalFX temporal denoised scaler (`Caps::denoisedUpscaling`, `UpscalerType::TemporalDenoised`,
  `Upscaling::TemporalDenoised`); exposure passed to the MetalFX temporal scalers.
- [x] Demo: the ray tracing scene grew (mirror, roughness strip, colored corner, emissive panel, shadowed lamps), the
  Graphics panel's "Ray-traced lighting" options, scenarios and golden captures (native, the fallbacks on Metal and
  on Vulkan through MoltenVK), benchmark regions per effect, five check mode items (29 in all).
- [x] Per-pass GPU costs at 1080p on the M4 Pro in `docs/performance.md`.
- [x] The same on an iPhone, the device test app on both backends with the stage 11 code, and the phone defaults
  chosen from them (2026-11-06, on the iPhone 17 (A19); [Performance](performance.md#stage-11-on-the-iphone)): the
  device tests 215 cases on each backend, 0 failed; every effect costs 2.8 to 3.1 times the M4 Pro's 1080p frame at
  the phone's 1.5 times the pixels, everything 34.4 ms at the native size; the ray tracing section's defaults on
  phones and tablets that trace (`App::mobile()`): sun and lamp shadows, occlusion and reflections without the probe
  grid, render scale 0.5 (not 0.67) with MetalFX spatial (temporal costs three times as much there), at 60 Hz
  (held for a minute at the nominal thermal state; at the display's rate 117 frames per second cold, fair after
  34 s). The iPhone 18 Pro Max has not run the stage 11 code.
- [x] The system's thermal state (`app::ThermalState`: frame stats, perf lines, the scenario value `thermal_state`,
  the demo's Performance panel, About and `benchmark.json`) and a frame rate limit (`App::setMaxFrameRate`,
  `--max-frame-rate`, the scenario command `max_frame_rate`), 2026-11-06. The engine does not react to the thermal
  state by itself; a game may opt in to a reaction since 2026-11-07 ("What is next", item 2).
- [x] Xcode builds copy re-cooked assets into the app (found on the iPhone: the demo's mannequin stayed in the old
  model format): the merged `assets/` folder is touched when a file in it changes, and `<game>_assets` is built
  first ([App shell](app.md#ios-runs)).
- [ ] The phone defaults on the iPhone 18 Pro Max, a ten-minute run at 60 Hz, and whether that phone should start
  at 120 Hz. On the iPhone 17 (2026-11-06, `scenarios/phone_sustained.txt`): the ray tracing defaults held 60 Hz
  for five minutes; the tunnel's, after them, missed a few intervals per 20 s after about 8 minutes of load and the
  phone turned serious at about 9 ([Performance](performance.md#ten-minutes-on-the-iphone)).
- [ ] Look at the effects in motion (noise, lag of the temporal denoiser, MetalFX denoising, reflections and
  probe light while the sun turns): by the user, on the Mac and the iPhone (the demo's check mode).
- [x] Full test tier, `tools/package_demo.sh` (macOS), release notes [docs/releases/v0.9.0.md](releases/v0.9.0.md);
  after the iPhone 17 runs again with `--ios` (2026-11-06 19:07, the macOS zip and the development-signed `.ipa`).

## Stage 12: area lights and anisotropic GGX (done 2026-11-06 except the checks by eye, version 0.10.0)

Requested by the user on 2026-11-06 (19:20): a futuristic tunnel with lamps of different colors and shapes (strips
in the floor, squares in the ceiling, panels, tubes, spots), metal and wet materials, rubber, embossed plastic and
brushed aluminium. User decisions: real area lights (not emissive geometry with point lights) and an anisotropic
BRDF; own procedural content only. Released with 0.10.0 ([docs/releases/v0.10.0.md](releases/v0.10.0.md)).

- [x] Area lights in `quench_render`: `LightType::Rect`, `Disk` and `Tube` (`LightDesc::size`, `tangent`,
  `twoSided`), at most 8 of a frame's 16 lights; their shapes drawn in the scene with the light's radiance on their
  emitting faces ([Render module](render.md#area-lights)). Raster shading by linearly transformed cosines (LTC):
  the fitted GGX table and the polygon, disk and line integrals of selfshadow/ltc_code (BSD-2-Clause,
  [Dependencies](dependencies.md)), diffuse and specular, against a CPU integral -2.3 % (rect), -1.2 % (disk),
  -4.7 % (tube, no end caps) on all three backends.
- [x] Soft ray-traced shadows of area lights (one ray per pixel per light toward a point of the shape, through the
  temporal denoiser), in the same 4 channels as the lamp shadows; ray hits shade area lights by the same LTC.
- [x] The path tracer samples area lights by a point of their shape and by the BRDF's rays that hit the shape,
  weighted by multiple importance sampling; within 2.4 % of the integral after 1024 samples.
- [x] Fallback without ray tracing (`gpu::Caps`): the LTC shading without shadows; reflections of the sky.
- [x] Anisotropic GGX (`MaterialDesc::anisotropy`, `anisotropyRotation`, along the vertex tangent) in the raster,
  the ray hits and the path tracer, with the anisotropic visible-normal sampling in the path tracer; a highlight of
  6 x 6 pixels stretches to 58 x 6 at anisotropy 0.8 ([Render module](render.md#anisotropic-ggx)).
- [x] `RenderStats::areaLights`, the scenario value `area_lights`.
- [x] Demo section 12, "Tunnel" ([Engine demo](demo.md#sections)): eight area lights and two spots, metal panels,
  wet asphalt with a puddle, rubber, embossed plastic and brushed aluminium from textures written at build time
  (`tools/assets/make_demo_tunnel.py`); its options in its panel and the Graphics panel; scenarios and golden
  captures (native with ray tracing, the fallback on Metal and on Vulkan through MoltenVK; the path tracer without a
  golden image); benchmark regions; three check mode items (32 in all).
- [x] Costs on the M4 Pro and the iPhone 17, the phone defaults chosen from them (60 Hz on every phone; with ray
  tracing two lamp shadows, no traced reflections, half size with MetalFX spatial; held 40 s at nominal), and the
  cost of the new shader paths in frames that do not use them (5 to 8 % of the M4 Pro's unpaced frame rate;
  [Performance](performance.md#the-tunnel)).
- [x] The tunnel in motion (requested by the user after stage 12, 2026-11-06): the lamps move (the violet tube on
  ceiling rails, the orange tube in its bay, the amber spot's cone turning, the white spot circling the sphere, the
  portal breathing) with their fixtures (instances refitted in the top level), the camera drives a loop through the
  tunnel by default (a drag hands it to the free camera), everything stands still while the path tracer runs;
  scripts set the clock, so captures stay deterministic. `RenderStats::localShadowChanges`. The motion costs the M4
  Pro about 0.05 ms of GPU and CPU time; the iPhone 17 held 60 Hz in motion at the nominal thermal state on both
  backends, after phones without ray tracing went to three quarters of the size
  ([Performance](performance.md#the-tunnel-in-motion)). A check mode item (33 in all).
- [x] Surface shader variants without the area light and anisotropy paths, for frames and materials that do not
  use them (`surface_basic_fs`, `SurfaceDesc::basicFragmentShader`; after stage 12, 2026-11-06): such a frame is
  back to before stage 12 within 0.6% ([Performance](performance.md#the-tunnel)).
- [x] Shadows of area lights without ray tracing (stage 12's remaining work; 2026-11-07, 0.11.0, on the Mac):
  with `RenderSettings::localShadowMapSize` (off by default) an area light takes a cube of shadow maps in its own
  frame (five for a one-sided rect or disk), and its penumbra follows the shape (percentage-closer soft shadows with
  the shape's points as the kernel, each weighted by its light at the receiver). Read in a screen-space pass at half
  resolution with a depth-aware blur in frames that have them; the tunnel's four nearest lamps (21 maps at 512) cost
  the M4 Pro 0.92 ms at the section's 0.67 render scale and 1.7 ms at 1080p
  ([Render module](render.md#local-light-shadow-maps), [Performance](performance.md#area-light-shadow-maps)). The
  demo's tunnel has "Lamp shadow maps" in its panel without ray tracing, a part of the batches with golden captures
  (SDL GPU's Metal driver, Vulkan through MoltenVK) and a check mode item (42 in all). Open: the cost on a phone and
  a look in motion.
- [ ] Look at the tunnel in motion and on the iPhone's screen (the lamps' shading and shadows, the brushed
  aluminium, the puddle): by the user (the demo's check mode).
- [ ] The tunnel on the iPhone 18 Pro Max.

## Stage 13: weather (parts 1 and 2, clouds and rain, built 2026-11-07; parts 3 and 4, snow and wind, 2026-11-08; version 0.11.0)

Requested by the user on 2026-11-07, to come after the queue in "What is next": rain, snow, sun and wind, with
raindrop ripples on puddles (14:16); light that changes with the clouds, and volumetric clouds that morph (14:18); rain
with sun, a single cloud pouring while the sky beyond it is blue, and cumulus clouds (14:23); rain sounds that game
makers can change (14:26). The design below was agreed in the reply to those requests. Part 1 (the weather map, the
clouds, their light and shadows, the sky cube), part 2 (rain, wetness, puddles, ripples and the rain's sound) and
part 3 (snow: flakes, the snow cover building and melting, its shafts, its quiet) and part 4 (wind: gusts and
eddies, plants swaying, the wind's drag on chosen bodies, lightning and thunder, the wind's sound) are built
([Weather](weather.md), which says where they differ from the design below). The user looked at them in motion and
listened to them on the Mac and the iPhone 17 on 2026-11-08 ("yes, everything is fine"); what is left is the costs on
a phone and the iPhone 18 Pro Max. Out of scope unless asked: snow footprints. Released with 0.11.0
([docs/releases/v0.11.0.md](releases/v0.11.0.md)).

**Goal.** Weather that a game turns on and drives: clouds that form, drift and change shape, light that follows
them, rain and snow only where clouds drop them, one wind that moves all of it, and sound from the same data. For any
genre (a driving game's sky, a top-down game's rain): no game's levels or rules in it.

**Scope.** A weather map; volumetric clouds of four types; cloud lighting and cloud shadows; the sky with its clouds
as the environment of reflections and indirect light; rain (near and far), wetness, puddles and ripples; snow; a
wind field; weather sounds; a demo section with its checks. Order inside the stage: clouds and their light; rain,
wetness and puddles; snow; wind (the sounds come with the part they belong to).

**Design.**

- **Weather is spatial, not a global switch.** A weather map (top-down, world-sized; channels: cloud coverage, cloud
  type, precipitation) moves with the wind and evolves over time; a game sets it, edits it (a rain cell, a front) or
  lets it evolve from a seed. Rain falls only under raining clouds, so one cloud can pour while the sky beyond it is
  blue; wetness and puddle ripples appear only where it rained or rains (a wetness map that fills under rain and
  dries after it). The map, its evolution, the wind field and the queries on them (rain intensity and wind at a
  point, distance to the nearest rain) are headless, so they run in CTest and under Node.js and games and the audio
  read them without the GPU; the renderer reads the same data as textures.
- **Volumetric clouds**, raymarched in a layer between two altitudes, after Guerrilla's Nubis (Horizon Zero Dawn):
  density from the weather map's coverage and type, a height profile per type and 3D noise (`TextureType::Texture3D`)
  that evolves with time, so clouds morph instead of only scrolling. Types: fair-weather cumulus, towering cumulus
  and cumulonimbus, stratus overcast, and a high cirrus layer.
- **Cloud lighting:** dark bases and a silver lining (a light march toward the sun, a forward-scattering phase
  function), sunset colours from the existing atmosphere (`Sky.hlsli`, `daylightFor`); clouds composited with the
  sky and fog. Cloud shadows on the ground from a top-down map of the clouds' transmittance toward the sun, read by
  the surface shading with the sun's shadow; under overcast the sun dims and the sky light turns grey.
- **The sky as an environment:** the sky with its clouds baked into a cube map (`TextureType::Cube`), updated in turns
  (some faces per frame). Today the sky model itself is the environment ([Render module](render.md#limitations)); the
  cube map serves the sky reflection, the misses of ray-traced reflections and SSR, and the probe grid's sky rays, so
  the probes pick up the change.
- **Rain from afar:** rain shafts under raining cloud bases, sunlit rain against a dark cloud, and as an option a
  rainbow where the sun is behind the viewer.
- **Rain near the camera:** GPU particles in a volume around the camera (compute), drawn as streaks and splashes; a
  rain occlusion map from above (a top-down depth of the scene around the camera), so no rain, splashes or wetness
  under roofs.
- **Wet surfaces and puddles:** wet materials darker and glossier, puddles that fill and dry, and ripples by rain
  intensity in the puddles' normals, so they also show in their reflections (the sky reflection, SSR or traced).
- **Snow:** flakes with flutter and wind; accumulation on upward-facing surfaces, none under cover (the same
  occlusion map).
- **Wind:** one wind field (direction, speed, gusts) for the particles, the clouds, vegetation sway (a surface
  shader's `QUENCH_SURFACE_VERTEX`), forces on physics bodies (opt-in) and the sound.
- **Sound:** weather sounds are a game-replaceable set of sound assets (rain layers light and heavy, near and far,
  per surface: roof, leaves, puddles, ground; wind; thunder) with engine defaults that are procedural or CC0. A game
  can switch the engine's weather audio off and drive its own from the weather data (rain intensity at the listener,
  distance to the nearest rain, wind speed, the surface above the listener). They hot reload like any sound asset.

**Fallbacks by `gpu::Caps`** (effects as slots, never by platform `#ifdef`):

- The clouds' slot: volumetric clouds, or a 2D cloud layer drawn from the same weather map, for devices that cannot
  hold the volumetric clouds' cost (a setting; the demo picks it in its phone defaults, as the ray tracing section's
  defaults are picked). Both light the ground through the same cloud shadow map.
- With `Caps::rayTracing` the traced reflections and the probe grid see the clouds through the cube map (no cloud
  volumes in the acceleration structures); without it the sky reflection and SSR read the same cube map.
- Rain particles drawn with an indirect draw where `Caps::indirectDraw` allows it, otherwise with a fixed count and
  the culled particles drawn degenerate (the iOS Simulator).
- The 3D noise and the cube map in formats chosen by `Device::supportsFormat`; the SDL GPU backends (Vulkan through
  MoltenVK today) run everything except the traced paths.

**Phone budget** (targets for the iPhone 17 at 60 Hz, the rate the demo's heavy sections run at on phones; not
measured): the volumetric clouds at a reduced resolution with temporal amortisation (a part of the pixels traced per
frame and reconstructed) within about 2 ms of GPU time, rain, splashes and ripples within about 1 ms, the cube map's
turns within about 0.5 ms, the whole weather within about 4 ms; the 2D layer within about 0.5 ms. Ten minutes at
60 Hz without missed intervals, with the thermal reaction ("What is next") on. On the Mac (M4 Pro, 1080p) the
volumetric clouds within about 2 ms at half resolution.

**Demo section** "Weather": probably the tunnel with an exit to open air: out of the tunnel into a landscape under a
weather map with a single cumulonimbus pouring in a blue sky, cumulus around it and an overcast front coming in;
controls for coverage, cloud type, precipitation (rain or snow), wind and the sun; a roof to stand under; puddles
with ripples. Phone defaults (the 2D layer or reduced volumetric clouds, 60 Hz). The user checks the motion by eye.

**Checks.** Headless tests of the weather map (deterministic evolution for a seed and a time, motion with the wind,
the queries, wetness filling and drying), also under Node.js; render tests with pixel checks (a cloud's shadow on
the ground and none beside it, no rain or wetness under a roof, the cube map following a change of the clouds, each
fallback on SDL GPU and Vulkan through MoltenVK); audio mix checks by measurement (rain layers following intensity
and distance, a game's replacement sound, the engine's weather audio off); the demo's parts with golden captures per
backend (the weather clock set by the script, so captures are deterministic); benchmark regions per effect on the Mac
and a phone scenario for the iPhone 17; check mode items for a person (clouds morphing, rain shafts, ripples in
reflections, snow, wind, the sounds by ear, on the phone's screen).

TODO for stage 13, in this order:

- [x] The weather map and its evolution (headless, `quench_weather`), with tests, also under Node.js (2026-11-07). The
  wind is one direction and speed with a logarithmic profile near the ground; the wind field with gusts is part 4.
- [x] Volumetric clouds of the four types and cirrus, their lighting, the cloud shadow map (with shadow maps and
  traced sun shadows), the sun and sky light under overcast; the 2D cloud layer as the fallback (2026-11-07).
- [x] The sky with clouds in a cube map for the sky reflection and SSR's misses (2026-11-07). Traced reflections'
  misses, the probe grid and the path tracer see the sky blended toward the overcast grey by the cover, not the cube
  (open: the cube in the traced effects).
- [x] Rain: shafts from afar, sunlit rain, the rainbow option; streaks and splashes (procedural instances, not compute
  particles), the rain occlusion map; rain sounds (2026-11-07).
- [x] Wet surfaces, puddles and ripples in the puddles' normals; the wetness the weather remembers (2026-11-07).
- [x] Snow: flakes, accumulation, none under cover; rain or snow by the temperature and a cell's own share, melting
  into wet ground and puddles, the snow's shafts, quiet in the sound (2026-11-08).
- [x] Wind: gusts and eddies in the weather's field for the particles, the clouds' drift (the mean wind),
  vegetation sway (`quench/Wind.hlsli`), physics forces (`WindDrag`, opt-in per body); the wind's sound and thunder
  after lightning (`Weather::strikes`, `RenderSettings::lightning`) (2026-11-08). Not built: slowdowns behind terrain.
- [x] Weather sounds as a game-replaceable set with engine defaults, and the engine's weather audio off for games
  that drive their own: the rain (2026-11-07), the snow's quiet, the wind and the thunder (2026-11-08); open: layers
  per surface (roof, leaves, puddles).
- [ ] Demo section "Weather" with its checks, golden captures and phone defaults; costs on the Mac and the iPhone 17.
  Built for part 1 (2026-11-07): the section (14), its batch part with three golden captures per backend, the check
  mode item, phone defaults estimated from the Mac's costs at a phone's size; for part 2 (2026-11-07): the rain on
  the ground with a shelter, puddles, a pond, a passing shower and the sound, its batch part with three golden
  captures per backend, two check mode items, phone defaults (Low without shafts) estimated the same way; for part 3
  (2026-11-08): presets Snowfall, Thaw and Snow showers, a view over the shelter, the temperature, its batch part
  with four golden captures per backend, a check mode item, phone defaults (Low flakes without shafts) estimated the
  same way; for part 4 (2026-11-08): a meadow of swaying plants, the Windy storm preset, gusts, turbulence and
  lightning, its batch part with four golden captures per backend, the Physics section's wind and its part, two check
  mode items; open: the costs on the iPhone 17.
- [x] Look at it in motion and listen to it, on the Mac and the iPhone (by the user): on the Mac and the iPhone 17,
  2026-11-08, "yes, everything is fine" (the clouds, the rain, the snow, the wind; the rain's, the wind's and the
  thunder's sound). Not on the iPhone 18 Pro Max.

## Stage 14: particles and trails (built 2026-11-08 except the runs on a phone and the checks by eye; version 0.12.0)

Requested by the user on 2026-11-08, after a picture of light painting (long thin glowing ribbons across a blue sky,
bright heads, tapered fading tails, shed sparkles, a dense field of twinkling points, soft bloom), for the first game
on the engine: a general particle and trail system for any game, with a demo section, then the game's light trail,
streams of light in its sky and a sparkle field over its meadow. Built in `quench_particles` (headless) and
`quench_render` ([Particles](particles.md)). Released with 0.12.0
([docs/releases/v0.12.0.md](releases/v0.12.0.md)).

**Goal.** Effects a game registers once and moves: sparks, smoke, dust, magic, fireflies, glowing points, ribbons
behind moving things. For any genre: no game's effects or rules in it.

**Design.** Systems and trails in the retained scene by handle; spawns on the CPU, frame-rate independent and
deterministic; the step on the GPU by compute where `gpu::Caps` allow it, the same functions on the CPU otherwise
(one shared header for C++ and HLSL); drawn after TAA and upscaling so they glow through bloom and leave no history;
budgets per system and per scene; no per-frame allocation once a scene's particles have been seen.

- [x] Systems and emitters in the scene by handle; rate (per second and per metre), bursts, particles placed by the
  game; shapes point, sphere, box, disc and path (2026-11-08).
- [x] Motion: lifetime, start velocity in a cone, gravity, drag, curl noise, the weather's wind with its gusts
  (2026-11-08).
- [x] Look: size and HDR color over the life, twinkle, additive and alpha blending (lit puffs), soft depth fade,
  camera-facing and velocity-stretched quads, procedural sprites (2026-11-08).
- [x] The step by compute on SDL GPU and the native Metal backend, the CPU simulation as the fallback by caps; SPIR-V
  and MSL built and run on the Mac, DXIL on Windows hosts only as for every shader (2026-11-08).
- [x] Trails: width and color over the age and the length, a glow at the head, a fading tail, sparkles shed into a
  system, camera-facing on a centripetal Catmull-Rom curve, frame-rate independent; paths for emitters and games
  (2026-11-08).
- [x] With bloom, reversed depth, TAA (no history), fog and the render scale; not in the ray tracing structures, off in
  the path tracer's frames (2026-11-08).
- [x] Budgets (65536 slots per system, 262144 per scene), profiling zones and GPU timed ranges; costs on the Mac
  ([Performance](performance.md#particles)) (2026-11-08).
- [x] Tests: 15 headless (also under Node.js), 10 render cases on SDL GPU's Metal driver, the native backend and
  Vulkan through MoltenVK (2026-11-08).
- [x] Demo section 15 "Particles" with its batch part, two golden captures per backend, a check mode item and a
  benchmark entry (2026-11-08).
- [ ] Runs and costs on a phone; looked at in motion by a person. Not built: sorting within a system, collisions,
  particles in the ray tracing structures, lights cast by particles, GPU-driven trails.

## Stage 15: Windows (part 1, the build on SDL GPU, 2026-11-09; parts 2 to 4 not started)

Requested by the user on 2026-11-09: the engine and its demo on Windows, built on GitHub Actions in the branch
`windows-build` (merged into `main` once it builds); Direct3D 12 and Vulkan both; hardware ray tracing on Windows is
required. The user runs the results on their Windows PC (an NVIDIA RTX GPU). The default backend on Windows is chosen
later from measurements on that PC; SDL GPU stays as the fallback. Status and findings:
[Platforms](platforms.md#windows-and-linux).

Part 1: the build on SDL GPU (Direct3D 12 by default, Vulkan through `--gpu-driver vulkan`; the ray tracing effects
on their fallbacks).

- [x] MSVC (`/W4 /WX`), the `windows-release` preset, `.github/workflows/windows.yml`: the build, the headless tests,
  the GPU, app and demo tests, a part of the demo's batch and the packaged demo's smoke run on the runner's software
  adapter, the demo as an artifact (2026-11-09).
- [x] On GitHub's runner, WARP (2026-11-09, `c8fb061`): headless 228 of 228; GPU, app and demo 180 with 33 skipped,
  0 failed; the demo's weather, particles, navigation and mix checks 211 of 211; the smoke run 22 of 22; no error
  from the Direct3D 12 debug layer. Fixed on the way: SDL GPU's blit overwriting the engine's fragment uniforms, mip
  levels of size 0 in SDL GPU (`SdlLevelSize.cmake`), the demo's random numbers in MSVC's argument order.
- [ ] On the user's PC: the demo on Direct3D 12 and on Vulkan, looked at by the user, with its frame rates.
- [x] Ray queries through SDL GPU's own drivers, on by default on discrete cards, measured with Cruiser: Saltbay on a
  rented NVIDIA L4 (2026-12-24, [Windows ray queries](windows-ray-queries.md)). Parts 2 and 3 are open: what native
  backends would still add is to be measured against it.

Part 2: a native Vulkan backend with ray queries (next, the user's order).

- [ ] A Vulkan backend of `quench::gpu` beside SDL GPU and native Metal, with GPU timestamps; its pixels compared with
  SDL GPU's. Developed on the Mac through MoltenVK, which has no ray query or acceleration structure extensions.
- [ ] Acceleration structures (`VK_KHR_acceleration_structure`) and ray queries (`VK_KHR_ray_query`) from the
  retained scene; the stage 11 and 12 effects on it (the ray query shaders are SPIR-V already). MetalFX has no
  counterpart there: the engine's temporal denoiser and bilinear upscaling.
- [ ] Chosen with `--gpu-backend vulkan` and `QUENCH_GPU_BACKEND=vulkan`; SDL GPU stays the default on Windows until
  part 4. Where the backend fails to start it falls back to SDL GPU with one log line, as the native Metal backend
  does; on a GPU or driver without the two extensions it runs with `Caps::rayTracing` off and the effects on their
  fallbacks.
- [ ] The demo on it: the ray tracing section and the tunnel trace with desktop defaults that need no MetalFX; the
  panels' notes and the relaunch buttons name the platform's backends (today they know `--gpu-backend metal` and
  Apple GPUs only).
- [ ] What the user's run needs, in the Windows workflow's artifact: the demo, the GPU and render test executables
  and one script that runs them and the ray tracing benchmark and collects the logs, the captures and
  `benchmark.json` into a folder to send back. The user's PC is the first place the traced effects run on Vulkan
  (MoltenVK has no ray queries): expect rounds of a push, the artifact, the user's run and its report. Whether a
  software Vulkan driver on GitHub's runner can run ray queries is to be found out.
- [ ] Verified on the user's PC: the GPU tests, the demo's ray tracing section and its benchmark.

Part 3: a native Direct3D 12 backend with DXR (inline ray tracing, `RayQuery` in DXIL).

- [ ] The backend, acceleration structures and the same effects; whether WARP's ray tracing support is enough to check
  them on GitHub's runner is to be found out.
- [ ] Chosen with `--gpu-backend d3d12`, with the same fallbacks, demo changes and artifact as part 2.
- [ ] Verified on the user's PC; the default backend on Windows from the measurements of parts 1 to 3.

Part 4: ray tracing on Windows without a flag (added 2026-11-10, the user: once it is built it should work there by
itself).

- [ ] `gpu::defaultBackend()` on Windows returns the native backend the measurements chose, with SDL GPU as the
  fallback where it fails to start (as on Apple platforms since 2026-11-07). The demo started without arguments on a
  GPU with ray tracing then traces in its ray tracing section and the tunnel, and says why not on another GPU.
- [ ] Games: nothing platform-specific. The traced effects stay settings a game turns on (the renderer's default
  stays shadow maps, as on Apple platforms); a game that has turned them on gets them on Windows through
  `gpu::Caps`, with the fallbacks elsewhere. The quench-game skill says so.
- [ ] Looked at by the user on the PC on both native backends, with frame rates; the result in the release notes.

## Stage 16: water (parts 1 to 3 and most of part 4 built 2026-12-03 and released with 0.21.0, except the checks by eye and its runs off the Mac; rivers, several waters and the water in ray tracing not built)

Requested by the user on 2026-12-03, after reference pictures of water in a large open-world game (a clear turquoise
shallow with the seabed and its plants showing through, boats with wakes and foam, a coast from the air with the
shoals' colors, an open sea with whitecaps): realistic water, a sea and rivers, drawn by shaders. Agreed in the reply:
the technique is within reach (it is published: Tessendorf's FFT waves, the spectra of Horvath's survey, the shading
of the water talks named below), a picture like the references also needs content (a city, boats, a seabed) that is
not the engine's, and breaking surf and a full fluid simulation are out of scope. Built in `quench_water` (headless)
and `quench_render` ([Water](water.md), which says where it differs from the design below).

**Goal.** Water a game places and sails on: a sea whose waves follow the wind, whose colour comes from its depth and
from what is under it, that reflects the sky and the scene and is the same surface for the eye and for the physics.
For any genre (a driving game's coast, a top-down game's lake): no game's boats or rules in it.

**Scope.** A wave field (an ocean spectrum in cascades, evaluated by FFT on the GPU and, for queries and as the
fallback, on the CPU); the water's surface drawn with level of detail to the horizon; its shading (reflection,
refraction, absorption and scattering by depth, the sun's glint, light through wave crests); foam (crests, shores,
wakes); buoyancy and wakes of bodies; rivers and lakes; caustics; the view from under water; a demo section with its
checks. Order inside the stage: the sea's surface and its light; foam and shores; bodies in the water; rivers,
caustics and the underwater view.

**Design.**

- **One wave field for the eye and the physics.** A sea state (wind speed and direction, fetch, depth, swell,
  choppiness, a seed) gives a directional spectrum (JONSWAP with the TMA depth correction and a directional
  spreading, after Horvath 2015) sampled in up to four cascades of different patch sizes (each takes its band of
  wavelengths, so none is counted twice and their tiling does not line up). The field is a pure function of the sea
  state and the time: the renderer evaluates it on the GPU every frame, `quench_water` evaluates the same spectrum
  on the CPU (the long cascades, at a lower resolution) for height, normal and velocity queries, headless, so
  buoyancy and a game's rules see the surface that is drawn. Frequencies are whole multiples of a base frequency
  (Tessendorf), so the field repeats after its period and the clock wraps without losing precision.
- **On the GPU:** the spectrum of the frame's time and its inverse FFT in compute passes over storage buffers (the
  GPU layer's compute passes write buffers, not textures), then one pass per cascade into two texture arrays with
  mips: the displacement with the foam, and the slopes with the horizontal stretch. A device without compute
  shaders (`gpu::Caps::computeShaders`) takes the CPU's cascades as textures.
- **The surface:** nested square rings of one grid around the camera, each twice as coarse as the one inside it,
  snapped to its own cells and morphed into the next ring toward its edge (no cracks, no popping), out to the
  horizon; vertices take the displacement filtered to their spacing, pixels the slopes with their mips.
- **Its place in the frame:** after the opaque surfaces and the sky, before the transparent ones: the HDR pass is
  cut there (as for the clouds in front of the scene), the image and the depth are copied, and the water is drawn
  with depth test and write, reading the copies. Water is not a material of the standard surface: one engine shader,
  with a description of how the water looks (absorption, scattering, foam) that a game sets.
- **Its light:** Fresnel reflection of the sky (the sky cube with its clouds where there is one), of the scene by a
  march through the copied depth, and of the sun as a glint whose width grows with the slopes the pixel no longer
  resolves (the variance of the waves below a mip, from the spectrum); under the surface the scene behind it,
  refracted, dimmed per colour by the path through the water, plus the water's own scattered light; sunlight
  through thin crests; the sun's shadow maps and the clouds' shadow on all of it; the scene's fog.
- **Foam** where waves fold (the Jacobian of the horizontal displacement), kept and faded over time; in part 2 at
  shores by the water's depth and behind bodies.
- **Weather:** a game may take the sea state's wind from the weather (`weather::Weather`), the rain's rings fall on
  the water, the clouds shade it. The water does not change the weather.

**Fallbacks by `gpu::Caps`** (effects as slots, never by platform `#ifdef`): the GPU's FFT or the CPU's cascades;
quality levels (cascade count and resolution, rings and their cells, the scene's reflection march on or off) that a
game picks for a device, as the rain's levels; no water without a depth texture to sample (logged, as the particles).
With `Caps::rayTracing` the traced effects do not see the water in part 1 (it is not in the acceleration structures).

**Checks.** Headless tests of the wave field (the significant wave height against the spectrum's integral, the
dispersion relation, determinism for a seed and a time, the height query against the displaced surface), also under
Node.js; render tests with pixel checks (the GPU's displacement against the CPU's for the same sea state, the
seabed's colour through shallow and deep water, a body above the water not refracted into it, every backend
variant); the demo's part with golden captures per backend (the clock set by the script); costs per quality level
on the Mac; a check mode item for a person: water is mostly motion, which still captures do not show.

Sources: Tessendorf, "Simulating Ocean Water" (2001); Horvath, "Empirical directional wave spectra for computer
graphics" (2015); Mihelich and Tcheblokov, "Wakes, Explosions and Lighting: Interactive Water Simulation in Atlas"
(GDC 2019); Bruneton, Neyret and Holzschuch, "Real-time Realistic Ocean Lighting using Seamless Transitions from
Geometry to BRDF" (2010). No code is taken from them.

Part 1: the sea's surface and its light (built 2026-12-03; released with 0.21.0, as parts 2 to 4 below).

- [x] `quench_water`: the sea state, the spectrum in cascades, the CPU evaluation and its queries (height, normal,
  displacement, rest position; no velocity yet); 9 test cases, also under Node.js.
- [x] The GPU's wave field: the time's spectrum and the FFT by compute, the displacement, derivative and foam
  arrays (three, not the design's two: the foam mark keeps its own history).
- [x] The surface's rings and their morph; the water's pass in the frame with the copies of the image and the depth.
- [x] The shading: sky and sun reflection with the unresolved slopes' roughness, refraction, absorption and
  scattering by depth, light through crests, crest foam, shadows, fog.
- [x] `Scene::setWater`, `RenderSettings::water`, statistics, timed ranges; render tests on the Mac's three
  backends (Vulkan through MoltenVK).
- [x] Demo section "Water" (20) with its batch part, golden captures and a check mode item; costs on the Mac
  ([Performance](performance.md#water)): `Medium` 1.3 to 1.8 ms of GPU time at 1080p on the M4 Pro, `High` about 5.
- [x] The CPU's cascades as textures where there are no compute shaders (64 modes at most).
- [x] The scene's point and spot lights on the water (2026-12-03, asked by the user after a picture of a boat in a
  storm at night over water lit green from below): a glint, their light on the foam, and the light the water
  scatters toward the viewer, so a lamp under the water glows in the water's colour; no shadows. A render test on
  the Mac's three backends; in the demo's section a night with a moon, lamps on the pier, on the boat and under the
  water, a Storm sea (28 m/s) and a camera that follows the boat. Also in the iOS Simulator's tests and, through
  `step web`, in headless Chrome on the Mac. 12
  lamps in view add 1.6 to 1.8 ms to the water's GPU time at 1080p on the M4 Pro ([Water](water.md#cost)).
- [ ] Looked at in motion by a person (the check item `water.motion`); so far only offscreen clips, shown to the
  user on 2026-12-03.
- [x] In a browser: `tools/check.sh step web` in headless Chrome on the Mac (the WGSL shaders, the demo's water
  part with its captures against the Metal golden images); in the iOS Simulator's tests.
- [ ] Its runs on an iPhone and on Windows; a phone's cost and defaults.
- [ ] The look into a low sun (the glitter saturates, the foam turns brown against it); the cost of `High`.

Part 2: foam and shores (built 2026-12-03, [Water](water.md#shores)).

- [x] The scene's reflection in the water by a march through the copied depth (12 steps at `Medium`, 24 at `High`;
  the screen's only, and smooth for thin things with TAA only).
- [x] Shore foam and the waves' fading by the water's depth (a top-down depth map around the camera, two squares of
  256 m and 2048 m over the instances a scene marks as the water's bed); a soft waterline. The waves only lose their
  height: they do not slow, steepen or roll over.
- [x] The rain's rings and the wind's gusts on the water (with a scene's weather; the rings near the camera).

- [x] The lee of headlands, islands, breakwaters and quays (2027-01-01, [Shelter](water.md#shelter)): a field of shares per
  cascade for the picture and the queries, worked out in the background, with finer squares over harbours.
- [x] Surf on rocks, mounds of rubble and quay walls (2027-01-01, [Surf on rocks and walls](water.md#surf-on-rocks-and-walls)):
  white water, wet stone, thrown water, and the blows for a game's sound (`water::Surf`).
- [ ] Waves that turn in a lee and over shoals. The shares change the height alone.

Part 3: bodies in the water (built 2026-12-03, [Water](water.md#wakes)).

- [x] Buoyancy and drag on the bodies a game adds (`quench::Buoyancy` in `quench_physics`, on Jolt's buoyancy
  impulse), from the water a game hands it: the CPU's wave field, a current.
- [x] Wakes and their foam behind moving bodies (a simulated map of 128 m around the camera that up to 16 bodies
  write into). Spray is a game's particles: the demo's boat throws them from its bow.
- [x] The demo's boat: cast off, a body that floats, with a throttle and a rudder.

Part 4: rivers, caustics, under water (built 2026-12-03 except the rivers and the acceleration structures).

- [x] Bounded water: a pond or a lake in a rectangle (`WaterDesc::centre`, `halfExtent`), drawn by its own pipeline.
- [ ] Rivers along a path with a flow map; a current in the picture. Not started.
- [ ] More than one water in a scene (a sea and a lake, lakes at different levels). Not started: `Scene::setWater`
  holds one.
- [x] Caustics on what lies under the water (an estimate from the surface's curvature, the sun's only).
- [x] The camera under the surface: the waterline, the fog of the water, the sky through Snell's window, the
  mirror outside it. No shafts of light, bubbles or sound.
- [ ] The water in the acceleration structures for the traced reflections. Not started.

Parts 2 to 4 ran where part 1 did (offscreen on the Mac's three backends, the iOS Simulator's tests, headless Chrome
on the Mac, the headless parts under Node.js; [Water](water.md#platforms)), and cost about as much again as part 1 at
`Medium` over a shore ([Water](water.md#cost)).

- [ ] Parts 2 to 4 looked at in motion by a person: the surf, the mirrored image, the wake and the spray, the dive.
- [ ] The reflection march where it finds nothing (0.8 ms of an open sea's frame at `Medium` on the M4 Pro).

## What is next

Asked by the user on 2026-12-03: water, stage 16 above. Parts 1 to 3 and most of part 4 are built, run
offscreen on the Mac's three backends ([Water](water.md)) and released with 0.21.0
([its notes](releases/v0.21.0.md)); next the user's look at it in a window, then what is
left of part 4: rivers along a path with a flow map, more than one water in a scene, and the water in the ray
tracing structures; then its runs and costs on an iPhone.

The plan the user left (stages 6 to 10) has been worked through with version 0.8.0, stage 11 with 0.9.0, stage 12
(area lights, anisotropy, the tunnel) with most of the earlier stages' remaining work with 0.10.0, and the user's
queue below with stage 13 (weather) with 0.11.0, and stage 14 (particles and trails), asked for the first game on
2026-11-08, with 0.12.0.

Asked by the user on 2026-11-09: Windows, stage 15 above. Part 1, the build on SDL GPU, is built and runs on GitHub's
runner (WARP); next the user's run on their PC, then part 2 (a native Vulkan backend with ray queries), then part 3
(a native Direct3D 12 backend with DXR), then part 4 (the native backend as the default there, so that ray tracing
runs without a flag; added 2026-11-10).

Asked by the user on 2026-11-13, for an in-game AI assistant (a player's own API key for an OpenAI-compatible API:
chat completions with tool calls, speech-to-text, text-to-speech): its transport first, built the same day and released
with 0.18.0 ([its notes](releases/v0.18.0.md)): `quench_net`, asynchronous HTTPS requests with streamed bodies on
NSURLSession (macOS and iOS) and the browser's fetch, a fake for tests, none elsewhere yet ([Network](net.md)). Checked
on the Mac against a local server, in headless Chrome on the Mac, in the iOS Simulator's tests (the fake network) and
against OpenRouter through the assistant; not on an iPhone. Open for the transport: a backend for Windows and Linux
(WinHTTP or libcurl), its run on an iPhone. The assistant module on it, the same day and in the same release:
`quench_assistant` ([Assistant](assistant.md)): provider settings with presets for OpenRouter, OpenAI and a local
server; tools in MCP's shape with a schema check; the chat client with its incremental stream parser and errors; the
turn (rounds of tool calls, a round limit, cancel, one at a time, a bounded history, counters); speech-to-text and
text-to-speech; the voice turn in one call. Checked with a fake network on the Mac and under Node.js, and by its manual
check against OpenRouter on the Mac (a typed turn of three rounds, speech, the speech transcribed back, a voice turn).
The game's side is in Outpost (its tools, prompt, settings with the player's key, typed turns through its HUD). Open:
the web build against a real provider, OpenAI's own API, a local server, iOS; an MCP transport; a live speech-to-speech
backend; OAuth sign-in and keeping the key. Its recording side, the same day: microphone capture in `quench_audio` and
`quench_audio_device` ([Audio](audio.md#microphone)): `App::microphone()`, the permission per platform (AVFoundation on
macOS and iOS, `getUserMedia` in a browser), short mono recordings resampled to 16 kHz with a length limit and a level
meter, 16-bit WAV in memory, `quench_add_game(... MICROPHONE "reason")`, a fake source for scripted checks. Checked with
the fake source, on miniaudio's null backend and in headless Chrome with Chrome's fake media device; a real microphone
only by the user's manual check on a Mac (`hello --mic-check 5`); iOS written from the documentation, its null-backend
case run in the iOS Simulator, the permission and the session's switch not run. Open: device selection, echo
cancellation and voice activity detection, a headset's microphone over Bluetooth on iOS (the session keeps Bluetooth
output in A2DP, so the phone's microphone records), the iOS run.

Asked by the user on 2026-11-14: a live, full-duplex spoken conversation with OpenAI's GPT-Live ("the very latest"),
so that the player simply talks to the station: built the same day and released with 0.19.0 ([its notes](releases/v0.19.0.md); [Live session](live.md)): a
WebSocket client in `quench_net` (NSURLSessionWebSocketTask on Apple platforms, a fake server, none elsewhere), the
microphone's streaming mode, `audio::VoiceStream` (streamed playback with a jitter buffer), and
`assistant::LiveSession` (Responses delegation with the game's `ToolRegistry`, transcripts, context appends, the
uplink gate, the idle close, the reconnect with the history, usage and cost). Checked with the fakes on the Mac, the
WebSocket against a local server, and four short sessions against the real service on the Mac (English, Russian, two
barge-ins; 93 s billed). Open: the browser's path (WebRTC), echo cancellation for barge-in on loudspeakers (Apple's
voice-processing I/O unit), a real microphone into a session, iOS, long sessions, the game's side in Outpost.
The 0.19.1 patch (2026-11-14, [its notes](releases/v0.19.1.md)) fixes two defects Outpost found against the real
providers: a refused key's masked echo in the log and the errors (now every provider text is scrubbed by one
function), and the OpenAI preset's chat request (`max_completion_tokens`, `reasoning_effort: "none"`, so that
`gpt-6-luna` takes the tools).

Asked by the user on 2026-11-10 (evening, after 0.14.0): phones in a browser, after the Outpost micro game ran at
30 to 40 frames per second on an iPhone and warmed it. Built the same evening and released with 0.15.0 ([its notes](releases/v0.15.0.md)):
`App::mobile()` in a phone's browser and `--mobile`, a frame rate limit that stays on the browser's animation
frames, and the opt-in reaction to late frames ([App shell](app.md#frame-load)); the game got a low detail for
phones from a measurement of its frame ([Performance](performance.md#a-games-frame-at-a-phones-size)). Open: the
user's run on the iPhone (the frame rate, the heat), on which the reaction's thresholds wait; then, if the web
build is to carry larger games, what a browser lacks in the engine (threads behind cross-origin isolation, SIMD,
Basis Universal textures for phones, a narrower Asyncify), none of which this game's frame needs.

The queue the user set on 2026-11-07, in this order:

1. The native Metal backend as the default on Apple platforms (done 2026-11-07).
2. A game-level reaction to the thermal state (built 2026-11-07, item 2 below; its phone run is open).
3. The stages' remaining work (item 3 below).
4. Navigation (built 2026-11-07, [Navigation](navigation.md)) and Tracy profiling (built 2026-11-07:
   `QUENCH_TRACY`, the `profile` preset, captures without the GUI; [Performance](performance.md#profiling-with-tracy);
   its run on an iPhone is open, with the user); what is left of them in
   [Other modules](#other-modules-when-a-game-needs-them).
5. Stage 13, weather (above): part 1, the clouds and their light, and part 2, rain, wetness, puddles, ripples and
   the rain's sound, built 2026-11-07, part 3, snow, and part 4, wind, 2026-11-08 ([Weather](weather.md)); looked
   at and listened to by the user on the Mac and the iPhone 17 (2026-11-08: fine); its costs on a phone and the
   iPhone 18 Pro Max are open.

What else stays open, in the order it is useful (not scheduled; the user decides):

1. **The checks that need a person**, mostly on the iPhone: the demo's check mode on both GPU backends (52 items: the
   cut-out and tinted shadows, the cascades, the sky and fog, anti-aliasing, HDR on an HDR display, physics, the input
   devices, loading and streaming, the Basis Universal tiles, the audio by ear, animation in motion, ray tracing noise,
   MetalFX ghosting and the fallbacks, the stage 11 reflections, bounced light, lamp shadows, MetalFX denoising and the
   path tracer, the probe cascades, the tunnel's lamps, brushed aluminium and puddle, the tunnel in motion, its lamp
   shadow maps on SDL GPU, the tunnel for 10 minutes with Adapt to heat, the navigation crowd in motion, the clouds,
   the rain, the snow and the plants in the wind in motion, the rain, the wind and the thunder by ear, the particles
   and trails in motion, the frame
   rate and the layout on the phone; the user looked at the Navigation and Weather sections and listened to the
   weather on the Mac and the iPhone 17 on 2026-11-08, fine, as a whole;
   [Engine demo](demo.md#check-mode-on-the-iphone)), the device test app on both backends with the 0.12.0 code (on the
   iPhone 17 last on 2026-11-07 with the native default's code, not with the weather), on the iPhone 18 Pro Max the
   stage 11 and 12 runs (done on the iPhone 17), Core Audio output on the Mac, the audio session on the iPhone
   (silent switch, interruptions, routes, background).
2. **Defaults from those runs:** the ray tracing section's phone defaults are chosen (stage 11, on the iPhone 17);
   the native Metal backend is the default on Apple platforms since 2026-11-07 (the user's decision; it ran the
   device tests and the benchmarks on both iPhones on 2026-11-06 as an option; open: the device test app, the
   demo and hello on an iPhone with it as the default, the hello benchmark on the Mac's screen on both backends, and
   the user's look at it on the phone). Open: ray-traced shadows or shadow maps in the other sections. Built
   2026-11-07: a game-level reaction to the thermal state (`App::thermalGovernor()`, opt-in: by default 60 Hz and 0.8
   of the render scale from serious on, 30 Hz, 0.6 and fewer effects at critical, lifted after 60 s lower, never
   above the player's frame rate; `--thermal-state` and the scenario command `thermal_state` to check it; the demo's
   Adapt to heat, off; [App shell](app.md#thermal-state)); the engine reports the state and limits the frame rate on
   request, and does not change settings on its own. Open: its defaults on a hot phone (the iPhone 17 missed
   intervals at fair, a minute before serious; check mode item `tunnel.heat`). The probe grid on phones:
   traced in turns since 2026-11-07 (`probeUpdatePeriod`, measured on the Mac only); its phone default waits for
   `scenarios/raytracing_phone_probes.txt` on the iPhone 17 (proposed: 4 turns with classification at half size,
   60 Hz). Proposed 2026-11-07, not changed: the ray tracing section's render scale on the Mac by the window's pixel
   count, from 0.67 down to 0.5 (about a million pixels traced up to 2560 x 1440; 0.5 there: 7.9 instead of 11.4 ms
   a frame, at 3456 x 2160 14.5 instead of 21.6; [Performance](performance.md#the-ray-tracing-section-by-frame-size)).
3. **Remaining work of the stages:** browser audio (stage 7): the output is built with the web build of 2026-11-10
   (miniaudio's Web Audio backend) and opens in Chrome; nobody has listened to it.
4. **Games on the engine** (stage 4): moving a game's pin to a release, more of a game's code onto the engine's
   modules, the second game's migration; only when the user asks, with each game's own gates.
5. **Known open questions:** per-frame call counts and profiles: answered on the Mac by Tracy since 2026-11-07
   (recorded offscreen by `tools/tracy_capture.py`, zones with their counts and times per frame, no GUI); on the
   iPhone not yet (a run with the user). The Xcode build's late asset copies and re-cooks were not reproduced after
   stage 12 (2026-11-06: a change reached the bundle in the same build, a build without changes did nothing;
   [App shell](app.md#ios-runs)); what left the licence files out of one stage 10 build is not known.
6. Other modules when a game needs them and the later platforms when the user asks (below).

## Other modules (when a game needs them)

Navigation is built (2026-11-07, Recast & Detour: [Navigation](navigation.md)). Its remaining work: crossings of
off-mesh links that a game drives (Detour moves agents along a straight line), navmesh tiles streamed by distance,
compressed layers, the crowd's update on jobs, a cooked level in the demo, and its tests and costs on an iPhone (the
user looked at the demo's section in motion on the Mac and the iPhone 17 on 2026-11-08: fine). Flecs as an optional
ECS module. Tracy profiling, listed here before, was built on 2026-11-07
([Performance](performance.md#profiling-with-tracy)).

## Later platforms

Not scheduled; started only when the user asks. Windows: stage 15 since 2026-11-09. Linux (SDL GPU Vulkan; needs
hardware or CI),
Android (Vulkan, ASTC / ETC2 textures through Basis Universal (built; ETC2 needs a backend that offers it), APK
assets). The web: an experimental build since 2026-11-10 (the user's request: the engine's own WebGPU backend, WGSL
shaders through Tint, single-thread jobs; the demo's scripted checks pass in Chrome on the Mac, headless). Open
there: other browsers and phones, a person's look and play, sound by ear, threads, download size, hosting. The
user directory is kept in IndexedDB since 2026-11-13, released with 0.16.0 ([its notes](releases/v0.16.0.md);
checked in headless Chrome on the Mac only). Deferred assets (files a page fetches while it runs, so large ones such
as music do not hold back the first frame) since 2026-11-13, released with 0.17.0 ([its notes](releases/v0.17.0.md);
checked in headless Chrome on the Mac only).
See [Platforms](platforms.md#web-webassembly).

## Requested features

Priorities from the user's request of 2026-11-05.

| Feature | Priority | Stage |
|---|---|---|
| Asynchronous loading | P0 | 6 (done) |
| Asset manager and cache | P0 | 6 (done) |
| Asset pipeline (glTF / GLB, PNG, JPEG, KTX2 -> cooked formats) | P0 | 6 (done) |
| Mipmaps and compression | P1 | 2 (GPU mipmaps), 6 (cooked, BC7; done) |
| Hot reload | P1 | 6 (assets on the Mac and on a device, shaders on desktops: done) |
| Streaming by distance | P1 | 6 (done) |
| Audio: mixer, buses, music, 3D sound, device output (added 2026-11-05) | P0 | 7 (done; not yet run on the iPhone or listened to) |
| Skeletal animation and GPU skinning (ozz) | P0 | 8 (done; not yet looked at in motion or run on the iPhone) |
| Animation state machine | P0 | 8 (done) |
| Blending | P0 | 8 (done) |
| Animation events | P0 | 8 (done) |
| Partial and additive blending | P1 | 8 (done) |
| IK and foot placement | P1 | 8 (done) |
| Retargeting | P1 | 8 (not done) |
| Bone attachments | P1 | 8 (done) |
| Engine demo: interactive sections for every feature (added 2026-11-05) | after the stages | 10 (done; started in 5; not yet run on the iPhone in its finished form) |
| Full ray tracing: reflections, indirect light, local light shadows, denoising, a path tracer (added 2026-11-06) | after the stages | 11 (done; run on the iPhone 17, not yet looked at in motion) |
| Area lights, anisotropic GGX, a demo tunnel with lamps of every shape and metal, wet, rubber and plastic materials (added 2026-11-06) | after stage 11 | 12 (done; run on the iPhone 17, not yet looked at in motion or on the phone's screen) |
| Weather: rain, snow, sun and wind, volumetric clouds that morph and light that follows them, rain under a single cloud in a blue sky, puddle ripples, replaceable weather sounds (added 2026-11-07) | after the queue in "What is next" | 13 (parts 1 to 4, the clouds, their light, the rain and its sound, the snow, the wind and thunder, built; looked at and listened to by the user on the Mac and the iPhone 17; costs on a phone not measured) |
| Particles and trails for any game, light painting: ribbons with bright heads and fading tails, shed sparkles, twinkling fields (added 2026-11-08) | for the first game | 14 (done, 0.12.0; not yet run on a phone or looked at in motion) |

The request also asks to verify Metal, Vulkan and browser compatibility separately. Metal: Mac and iPhone. Vulkan:
MoltenVK on the Mac only (a test of the SPIR-V path, not of real Vulkan drivers). Browser: headless modules under
Node.js, and since 2026-11-10 the sample and the demo with their scripted checks in headless Chrome on the Mac
(the engine's WebGPU backend; experimental).
