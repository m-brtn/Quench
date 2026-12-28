# App shell

How a game runs on Quench (`quench_app`, stage 3): the game interface, the command line flags every game understands,
verification scenarios, captures and golden images, and how games are built and run on macOS and iOS. All
documentation: [index](README.md).

## Game interface

The engine owns `main` (`src/app/Main.cpp`, SDL main callbacks: no blocking loop, as browsers and mobile lifecycles
require). A game links `quench_main` through `quench_add_game()` and defines one function:

```cpp
Result<std::unique_ptr<quench::app::Game>> quench::app::createGame(AppDesc& desc,
                                                                   std::span<const std::string_view> args);
```

It runs before SDL is initialized, with the arguments the engine did not consume. The game fills `AppDesc` (name,
organization, version, asset directory, window size, fixed step, present mode) and returns its `Game`, or an error
for an argument it does not know (the process then exits with 1). A null `Game` without an error ends the program
with 0, for game flags that only print (TrailForge's `--paths`). `quench_add_game()` defines `QUENCH_GAME_NAME` and
`QUENCH_GAME_VERSION` for the game's sources.

`Game` (`include/quench/app/App.h`) has `init`, `fixedStep`, `update`, `ui`, `render`, `event`, `shutdown`, and
`scenarioValue` / `scenarioCommand` / `perfDetails` for scripts. Per frame:

1. SDL events: ImGui, then `Input`, then `Game::event`.
2. Input actions are updated; a running scenario executes its commands.
3. Fixed simulation ticks (`AppDesc::fixedStep`, default 1/120 s): none, one or several `fixedStep` calls.
   `App::alpha()` is the fraction of a tick since the last one, for interpolation in `render`.
4. `update` once, then the audio system's `update` (the frame's sound changes go to the mixer; without a device the
   frame's audio is mixed offline here), `ui` (ImGui windows), then `render` records the game's passes into
   `Frame::commands` and `Frame::target`; the engine draws ImGui on top and presents.

On iOS the app stops rendering between `SDL_EVENT_WILL_ENTER_BACKGROUND` and `SDL_EVENT_DID_ENTER_FOREGROUND`, and the
clock is reset on return, so no ticks pile up; the audio device is stopped in between and started again on return. A
minimized desktop window also skips rendering (its sound keeps playing).

`App` gives the device, the engine's job system (`jobs()`, one pool for the engine and the game) and asset manager
(`assets()`, updated every frame before `Game::update`; both created before `Game::init` and destroyed after the
game, [Jobs, assets and the cook](assets.md)), the audio system (`audio()`, created after the asset manager with
`AppDesc::audio`, its output from `AppDesc::audioDevice`; `audioDevice()` is null while the mix runs offline;
[Audio](audio.md)), the microphone (`microphone()`, updated every frame before `Game::update`: the system's input,
or the fake source in automated runs and with `--microphone fake`; [Audio](audio.md#microphone)), the window, `Input`, sizes in points and pixels, the safe area
(notches, rounded corners),
time, frame and tick counters, frame statistics (`FrameStats`: frame time, CPU time until the submit without the wait
for a swapchain texture, GPU time where `gpu::Caps::gpuTiming`, and GPU time per timed range where
`gpu::Caps::gpuPassTiming`: the app times `game` around `Game::render`, `ui` and `blit`, the renderer its passes inside
`game`; [Performance](performance.md#gpu-time-per-pass); recorded only in frames that need them: a frame panel calls
`requestPassTiming()` each frame it shows them, and a scenario's perf region and `--gpu-pass-timing` turn them on, so
the ranges arrive a few frames later), the display output (`output()`, `hdrMode()`,
`hdrSupported()`, `displayHeadroom()`, `displayPotentialHeadroom()`), and actions: `requestCapture`,
`setPresentMode`, `setHdrMode`, text input,
`quit(exitCode)`. For tools inside a game: `beginPerf(label)` .. `endPerf()` measure a region as a scenario's
`perf_begin` .. `perf_end` does (real time, the same `perf:` line and `perf_*` values) and return its numbers as a
`PerfReport` (a game's benchmark mode); `arguments()` is the command line the app was started with, and
`relaunch(args)` starts the program again with other arguments and quits (`canRelaunch()`: desktops only; not phones,
tablets or the web), for example with another `--gpu-backend`; `mobile()` says the app runs on a phone or tablet
(iOS, also in the Simulator, and Android; in a web build a browser on one, by its user agent or a touch-only
pointer; `--mobile` on any device), for lighter quality defaults where sustained GPU load lowers the clocks
(the demo's ray tracing section; effects still fall back by `gpu::Caps`); `memoryFootprint()` is the memory the system charges
the process (Apple platforms; nullopt elsewhere); `setMaxFrameRate(hz)` limits the frame rate, and
`thermalGovernor()` is the opt-in reaction to the device's heat, whose frame rate limit applies on top of it
(`frameRateLimit()` is the result; [Thermal state](#thermal-state)); `loadGovernor()` is the opt-in reaction to
frames that come late, a factor for the render scale ([Frame load](#frame-load)). `Frame::output` says what the values written to `Frame::target` mean (SDR, or HDR with its
headroom); the renderer takes it as is ([HDR output](#hdr-output)).

The app has no animation system: a game that animates creates its own `animation::AnimationSystem` on
`assets()` and `jobs()` (it registers its asset types there; [Animation](animation.md)) and calls its `update(dt)`
in `Game::update`, after setting its parameters and before handing the palettes to the scene.

## Input

`quench::app::Input` reads SDL events: keyboard, mouse, the first connected gamepad and touch fingers. Games define
named actions bound to physical controls:

```cpp
const ActionId jump = input.addAction("jump", {*Binding::key("Space"), Binding::gamepad(GamepadButton::South)});
const ActionId left = input.addAction("left", {*Binding::key("A"), Binding::gamepadAxis(GamepadAxis::LeftX, false)});
```

- `value(action)` is 0..1 (keys and buttons 0 or 1, axis directions after the dead zone); `down`, `pressed`,
  `released`; `axis(negative, positive)` is -1..1.
- `deadZone` (0.15): radial for sticks, linear for triggers; the rest is rescaled to 0..1.
- While ImGui wants the keyboard or the mouse, key and mouse bindings read as up (the raw state stays readable).
- Fingers are in window points with a per-frame delta. SDL also synthesizes mouse events from fingers;
  `mouseFromTouch()` tells them apart. A Mac trackpad's touches are not fingers (SDL sends them with
  `SDL_MOUSE_TOUCHID`, at positions on the pad, while they already move the mouse): `Input` ignores them.
- Key names are SDL scancode names (`"W"`, `"Space"`, `"Left Ctrl"`); gamepad buttons follow SDL's order (South is A
  on Xbox, Cross on PlayStation).

## ImGui

Dear ImGui 1.92.9b with the engine's own renderer on `quench::gpu` (`src/app/ImGuiRenderer.cpp`): dynamic font
textures (`ImGuiBackendFlags_RendererHasTextures`), any swapchain format (sRGB-aware), clip rectangles in pixels. The
font and the style scale with the display's content scale, 1.5 times larger on iOS and Android. `imgui.ini` is not
written. `quench::app::imguiTexture(texture)` gives an id for `ImGui::Image`. The renderer is public
(`quench/app/ImGuiRenderer.h`), so a program with its own window and loop (a game on its way to the app shell) can
draw ImGui through `quench::gpu` without `App`: it creates the ImGui context and the SDL3 platform backend itself.

Two items with the same ID in one frame (the same label in one window) are a bug that ImGui reports only while the
mouse is over one of them. `quench_imgui` is built with `IMGUI_ENABLE_TEST_ENGINE` and the engine's hooks
(`src/app/ImGuiIdCheck.cpp`; ImGui's test engine itself is not used), which the app turns on in scripted runs and in
builds with assertions: they look at every item of every frame, and each ID two items share is logged once as an
error with its label and window and counted in the scenario value `imgui_id_conflicts`.

## Command line flags

`--help` prints them; arguments the engine does not know go to `createGame`.

| Flag | Meaning |
|---|---|
| `--quit-after S` | quit after S seconds of app time |
| `--capture FILE.png` | save one frame (with ImGui) as PNG; relative paths go to the user directory, absolute ones are used as given |
| `--capture-at S` | app time of the capture (default 3) |
| `--script FILE` | run a verification scenario; the exit code is 1 if a check failed. A host path; a relative path not found there is read from the user directory (on a device: copy the script there first); in a browser a path in the virtual file system, else a URL relative to the page ([Web runs](#web-runs)) |
| `--window WxH` | window size in points (desktop) |
| `--frame-size WxH` | render every frame offscreen at W x H pixels and scale it to the window, so captures do not depend on the display density |
| `--offscreen` | no window on the screen ([Offscreen runs](#offscreen-runs)); the default on desktops with `--script`, `--capture` or `--quit-after` |
| `--onscreen` | a visible window also with `--script`, `--capture` or `--quit-after`: to watch a scenario, and for benchmarks |
| `--gpu-backend NAME` | `sdl` (SDL GPU), `metal` (the native Metal backend, [Architecture](architecture.md#native-metal-backend); Apple platforms, elsewhere SDL GPU with a warning) or `webgpu` (web builds, which have no other); default `AppDesc::gpuBackend`, which reads the `QUENCH_GPU_BACKEND` environment variable, else takes SDL GPU for `--gpu-driver vulkan` or `direct3d12`, else the platform's default (since 2026-11-07: the native Metal backend on Apple platforms, SDL GPU elsewhere). A native device that fails to start falls back to SDL GPU with one warning |
| `--gpu-driver NAME` | SDL GPU's driver: `metal`, `vulkan` or `direct3d12` (the native backend has only `metal`) |
| `--gpu-debug` | GPU validation (the backend's debug mode) |
| `--gpu-pass-timing` | record the GPU time per pass in every frame (`gpu::Caps::gpuPassTiming`: the native Metal backend, Direct3D 12); without it only while the game asks (`App::requestPassTiming`) or a scenario's perf region runs, since recording costs CPU time ([Performance](performance.md#gpu-time-per-pass)) |
| `--present-mode MODE` | `vsync`, `immediate` or `mailbox`; falls back to vsync where the window does not support it |
| `--max-frame-rate HZ` | at most HZ frames per second on the screen, in whole display refreshes (60 on a 120 Hz display: every second one; `App::setMaxFrameRate`). iOS calls the app on every refresh of its display link and the app lets the early ones pass, and so does a browser (`requestAnimationFrame`); desktops pace SDL's main loop (`SDL_HINT_MAIN_CALLBACK_RATE`). Offscreen frames are not limited. 0: the display's rate (the default) |
| `--mobile` | `App::mobile()` says yes on any device, to try a game's defaults for phones and tablets on a desktop |
| `--thermal-state NAME` | `nominal`, `fair`, `serious`, `critical` or `unknown` in place of the system's thermal state for the whole run (`FrameStats::thermal`, logged as an override), to check a game's reaction to heat without a hot device ([Thermal state](#thermal-state)); the scenario command `thermal_state` changes it |
| `--hdr MODE` | HDR output: `off` (SDR), `on` (wherever the GPU backend can composite the window in HDR) or `auto` (while the display reports HDR range); default `AppDesc::hdr`, normally off ([HDR output](#hdr-output)) |
| `--hdr-headroom N` | peak of HDR output in multiples of paper white (1 to 1000) instead of the display's, for repeatable HDR runs |
| `--orientation NAME` | `portrait`, `landscape` or `any`: the screen orientations of the window on phones and tablets (`SDL_HINT_ORIENTATIONS`, within those of the app's Info.plist, `quench_add_game(... ORIENTATIONS)`; default: all of those); desktops ignore it |
| `--worker-threads N` | worker threads of the job system (0 to 64; default: hardware threads minus one); 0 runs jobs on the main thread, as in builds without threads |
| `--asset-latency S` | every asset load waits S seconds (0 to 60) before it starts, to see the placeholders |
| `--hot-reload` | load asset files again when they change on disk (the cooked files in the build tree on the Mac; on a device, files pushed into the asset overlay of a development build: [Hot reload on a device](assets.md#hot-reload-on-a-device)); on desktops also shaders when their sources change ([Shader hot reload](#shader-hot-reload)) |
| `--no-audio` | no audio device: the mix runs offline on the frame clock and is discarded |
| `--audio-device NAME` | `default`, `null` (miniaudio's null backend: a device thread without sound, for tests and benchmarks) or the first output whose name contains NAME; default `AppDesc::audioDevice` |
| `--audio-capture FILE.wav` | mix offline on the frame clock and write the whole mix as a 16-bit stereo WAV at exit (paths as for `--capture`); nothing is played |
| `--microphone device\|fake` | the source of `App::microphone()` ([Audio](audio.md#microphone)): `device`, the system's input (the default of runs a person plays), or `fake`, the fake source a game or a scenario feeds (the default of runs with `--script`, `--capture` or `--quit-after`). `device` is refused in an offscreen run on a desktop (a warning, then the fake source): no real input opens and no permission prompt appears there. A browser allows it (the microphone check of `tools/check.sh step web`) |
| `--user-dir DIR` | the user directory (settings, saves, relative captures) instead of the system's, created if missing: tests start from an empty one |
| `--version` | print the version and exit |

When the audio device cannot be opened, the app logs a warning and mixes offline as with `--no-audio`. Offline mixing
advances the mix by each frame's time step, so in a deterministic run (below) the mix follows app time exactly and
the same script gives the same WAV file on every run. Offscreen runs mix offline unless `--audio-device` names a
device.

With `--script` or `--capture` the run is **deterministic**: every frame advances the app time by exactly one fixed
step and runs one tick, whatever the display rate. On the screen such a frame never takes less than the step in real
time (the engine waits for the rest); when frames take longer (60 Hz vsync), app time runs slower than real time.
Offscreen frames run as fast as they render, except while asset loads are in flight or delayed by
`--asset-latency`: loads take real time, and scripts wait for them in app time, so those frames keep the step's pace.
A scenario's `perf_begin` .. `perf_end` region runs in real time instead, with as many ticks per frame as in normal
play, so it measures the real frame cost (`App::deterministic()` is false there); offscreen it warns that the frames
are not presented, so benchmarks run with `--onscreen`. Offscreen regions still time each frame on the GPU (since
2026-11-06 also when the GPU is the bottleneck, where the frame waits for the oldest one in flight): unpaced, they suit
an A/B of GPU costs. A frame's GPU time is read once, when its fence has signalled (a frame or two later), and counts
in the region the frame was in; the frames still in flight at `perf_end` are not counted (`perf_gpu_samples`,
`perf_gpu_lost`). Games should hide timings in deterministic runs, so captures
compare across runs. `App::scripted()` tells a game that a scenario runs, for example to start from default settings
and keep the user's files untouched.

The user directory is `SDL_GetPrefPath(organization, name)`: `~/Library/Application Support/<organization>/<name>/` on
macOS, `Library/Application Support/<organization>/<name>/` in the app's data container on iOS,
`/libsdl/<organization>/<name>/` kept in IndexedDB in a browser ([User files in a browser](#web-runs));
`--user-dir` replaces it.

### Offscreen runs

Automated runs (`--script`, `--capture`, `--quit-after`) are offscreen on desktops unless `--onscreen` is given, and
`--offscreen` makes any run so. Nothing of the app reaches the screen or the user's devices:

- **No window:** the SDL window is created hidden and never shown or claimed by the GPU device; frames render into
  an offscreen texture of the window's pixel size (`--window` in points at a density of 1, or `--frame-size`) with
  the format the swapchain would have, and captures read it. On macOS the process gets no Dock icon and takes no
  focus, also as a bundle, whose Info.plist makes it a regular app (the prohibited activation policy, set before
  `SDL_Init` creates the application, with `LSBackgroundOnly` in the process's copy of the Info.plist;
  `src/app/ActivationApple.m`). The log
  says `app: offscreen: no window on the screen, frames WxH, no input from real devices`. `resize` in a script
  changes the frame size as it would the window's.
- **No input from real devices:** keyboard, mouse, touch and gamepad events from the system are dropped before they
  reach ImGui, `Input` or the game; only the script's events (tagged by the scenario runner) and its virtual gamepad
  get through, and ImGui's gamepad navigation reads only the events it is given. With `--script` this also holds on
  the screen.
- **No sound:** the mix runs offline, as with `--no-audio`, unless `--audio-device` names a device (`null` for
  miniaudio's null device thread).
- **No microphone:** `App::microphone()` is the fake source (`mic_feed`, `mic_tone`, `mic_permission` below): no
  input device opens and no permission prompt appears, also with `--microphone device`.

What stays on the screen: the window tests of `quench_gpu_device_tests` (`window_present`,
`window_swapchain_compositions`) need a real window and a swapchain; they run only with `QUENCH_WINDOW_TESTS=1`, never
in a default run or in `tools/check.sh`; and the benchmarks, which run with `--onscreen` to measure the display's
pacing. Interactive runs (no automation flag) are unchanged.

From macOS 14 on, SDL no longer brings a program to the front that was started in the terminal of another app. The app
therefore raises its window itself when it opens. Now and then the window still comes up without the keyboard (reported on
2026-12-27, cause unknown). Start with `SDL_MAC_BACKGROUND_APP=0` in the environment then.

## Scenarios

A scenario (`--script FILE`) is a text file with one command per line; `#` starts a comment. Scripted input goes
through real SDL events, so it takes the same path as a player's. Example: `examples/hello/scenarios/input.txt`.

| Command | Meaning |
|---|---|
| `wait S` | wait S seconds of app time |
| `until VAR OP VALUE [TIMEOUT]` | wait for a condition (default timeout 10 s); a timeout is a failure |
| `expect VAR OP VALUE` | check now; `OP` is `<`, `<=`, `>`, `>=`, `==`, `!=` (`==` and `!=` with a tolerance of 1e-3 × max(1, abs(value))) |
| `mark VAR` | remember a value; `d_VAR` is then the change since the mark |
| `log TEXT` | print a line |
| `include FILE` | run another scenario file (relative to the including one; up to 8 levels) as a part: its `time` starts at 0, its `quit` ends only the part, and the runner logs `part FILE` at its start and `part FILE: N passed, M failed` at its end |
| `quit` | end the scenario; the app exits with 1 if a check failed |
| `down KEY`, `up KEY`, `tap KEY` | keys by SDL scancode name; a tap releases on the next frame |
| `text STRING` | text input |
| `mouse P`, `click P [left\|right\|middle]`, `wheel DY` | mouse at the point P (below) |
| `touch P [DX DY STEPS]` | a tap at P, or a finger dragged by DX, DY (points or percent) over STEPS frames; like SDL on a device, the finger also sends mouse events with `SDL_TOUCH_MOUSEID` (unless `SDL_HINT_TOUCH_MOUSE_EVENTS` is off), so ImGui sees it and `Input::mouseFromTouch()` is set |
| `gamepad attach\|detach` | a virtual gamepad (SDL's virtual joystick) |
| `gamepad button NAME down\|up\|tap`, `gamepad axis NAME VALUE` | SDL names: `a`, `b`, `x`, `y`, `start`, `dpup`, ...; `leftx`, `lefty`, `rightx`, `righty` (-1..1), `lefttrigger`, `righttrigger` (0..1) |
| `resize W H` | resize the window (points) |
| `capture PATH` | capture the next frame; the script goes on once the file is written |
| `hdr off\|on\|auto` | `App::setHdrMode`; the output changes at the start of the next frame |
| `perf_begin LABEL`, `perf_end` | measure the frames in between, in real time; `perf_end` logs a `perf:` line (with the game's `Game::perfDetails` at the end) and sets the `perf_*` values. A frame's time runs from its start to the next frame's start: the frame before the region (a capture's encoding, for example) is not in it |
| `max_frame_rate HZ` | `App::setMaxFrameRate` (0: the display's rate); value `max_frame_rate` |
| `thermal_state NAME` | a fake thermal state (`nominal`, `fair`, `serious`, `critical`, `unknown`) in place of the system's, read at once, so the thermal reaction follows in the same frame; `thermal_state system` gives the state back to the system ([Thermal state](#thermal-state)) |
| `frame_load FRAME_MS [CPU_MS [GPU_MS]]` | fake frames for the reaction to late frames ([Frame load](#frame-load)): from now on every frame counts as FRAME_MS long, with CPU_MS of main thread work (default 0) and GPU_MS on the GPU (default: unknown), against the game's frame rate or 60 Hz whatever the display; also offscreen, where no real frame counts. `frame_load system`: the measured frames again |
| `asset_request PATH [PRIORITY]` | `fs::requestAsset`: in a browser build a deferred asset is fetched ([Deferred assets](assets.md#deferred-assets)); elsewhere nothing happens |
| `mic_permission STATE` | the fake microphone's permission: `unknown`, `not_asked`, `granted`, `denied` or `unavailable` (fails with the device's microphone) |
| `mic_request` | `Microphone::requestPermission()`; the fake source answers granted in the next frame |
| `mic_start [MAX_SECONDS [RATE]]` | `Microphone::start()` (default 30 s, 16000 Hz); fails when the microphone refuses (the permission, no `MICROPHONE`, a recording under way) |
| `mic_stop`, `mic_cancel` | end the recording, keeping or dropping it |
| `mic_feed PATH` | queue a sound asset (WAV, FLAC, MP3, Ogg Vorbis) into the fake source, after what is queued; it plays into the input at the frames' pace while a recording runs |
| `mic_tone HZ SECONDS [AMPLITUDE]` | queue a sine (amplitude 0.5 by default; 0 Hz: silence) into the fake source |
| `mic_clear` | drop what the fake source has queued |
| `mic_take [FILE.wav]` | take the finished recording, measure it (the `mic_recorded*`, `mic_rms`, `mic_peak`, `mic_freq`, `mic_samples`, `mic_dropped` values; a log line) and write it as a 16-bit mono WAV (paths as for `capture`); fails without a finished recording |
| `audio_measure S [MIN_HZ MAX_HZ]` | measure the newest S seconds (at most 4) of the mix: RMS per channel and of both, peak, and the strongest frequency between MIN_HZ and MAX_HZ (default 20 to 20000; a Hann-windowed FFT with interpolation between bins); logs a line and sets the `audio_rms*`, `audio_peak`, `audio_freq*` and `audio_measured` values. A script with this command keeps the last 4 s of the mix for it |

A point P is `X Y` in window points (`480 420`), in percent of the window's width and height (`50% 75%`; the two
forms can be mixed), or `@NAME`, a point the game names through `Game::scenarioPoint` (a UI item, a world point
projected into the window; the demo has `@menu:<section>` and the physics section's `@floor`). Points are tied to
one window size, so a script meant for every window (a portrait phone, a landscape Mac window) uses percent or names;
an unknown name fails the command.

Values: `time`, `frame`, `ticks`, `fps`, `frame_ms`, `cpu_ms`, `gpu_ms`, `window_w`, `window_h`, `pixel_w`, `pixel_h`,
`gamepad` (1 when connected), `fingers`, `action:NAME` (an action's value), `hdr` (1 while the output is HDR),
`hdr_supported`, `hdr_headroom` (of the output; 1 in SDR), `display_headroom`, `display_headroom_potential`,
`capture_peak` (of the last capture,
in multiples of paper white; -1 before one), `imgui_id_conflicts` (IDs that two ImGui items of one frame shared so
far, the same label in one window without `##` or `PushID`: ImGui shows its "conflicting ID" error only while the
mouse is over one of them, so the app looks at every item of every frame through ImGui's test engine hooks, in
scripted runs and builds with assertions, and logs an error with the label once per ID), after `perf_end` `perf_frames`,
`perf_frame_avg`, `perf_frame_p10`, `perf_frame_p50`, `perf_frame_p95`, `perf_frame_p99`, `perf_frame_max`,
`perf_cpu_avg`, `perf_cpu_p50`, `perf_cpu_p95`, `perf_cpu_p99`, `perf_gpu_avg`, `perf_gpu_min`, `perf_gpu_p10`,
`perf_gpu_p50`, `perf_gpu_p95` (milliseconds; -1 when
there were no samples, for example GPU time without `gpu::Caps::gpuTiming`), `perf_gpu_samples` (frames with a GPU
time), `perf_gpu_lost` (frames timed by the device without a sample, less those still in flight at the end: 0 unless
a sample went missing; 0 without `gpuTiming`), `perf_process_cpu` (the process's CPU time per frame, all threads)
and `perf_cpu_performance_share` (the percentage of it on performance cores; both -1 where unknown, reported on
Apple platforms; [Performance](performance.md#cpu-time-and-the-cores)), `perf_wait_p50` and `perf_wait_p95` (the
frame's wait for its swapchain texture, offscreen for the oldest frame in flight; not in the CPU time),
`perf_present_mode` (the mode in use: 0 vsync, 1 immediate, 2 mailbox; -1 offscreen) and `perf_display_hz` (the
window's display; 0 when unknown), with `gpu::Caps::gpuPassTiming` also
`perf_pass_<range>_p50` per timed range, `perf_pass_sum_p50`, `perf_pass_span_p50` and `perf_pass_share_p50`
([Performance](performance.md#gpu-time-per-pass)), and `perf_thermal_start`, `perf_thermal_end`, `perf_thermal_max`
(as `thermal_state`) and `perf_thermal_reaction_start`, `perf_thermal_reaction_end`, `perf_thermal_reaction_max`
(as `thermal_reaction`); after `audio_measure` `audio_rms`,
`audio_rms_l`, `audio_rms_r`, `audio_peak` (linear, 1 is full scale), `audio_freq` (Hz), `audio_freq_level` (about 1
for a full-scale sine) and `audio_measured` (seconds actually measured); at any time `audio_voices`,
`audio_hrtf_voices`, `audio_sounds`,
`audio_pending`, `audio_streams`, `audio_played`, `audio_stolen`, `audio_rejected`, `audio_failed`,
`audio_underruns`, `audio_clipped` (the `AudioStats` counters) and `audio_device` (1 with a device, 0 offline);
the microphone's `mic_state` (0 idle, 1 opening, 2 recording, 3 finished, 4 failed), `mic_permission` (0 unknown,
1 not asked, 2 asking, 3 granted, 4 denied, 5 unavailable), `mic_level` (0 to 1), `mic_level_max` (the highest
level since the last recording began), `mic_seconds`, `mic_limit` (1 when the limit ended it), `mic_fake`,
`mic_queued` (seconds the fake source has queued), `mic_device_rate` (the input's rate), `mic_error` (1 when
`Microphone::error()` says something) and, after `mic_take`, `mic_recorded` (seconds), `mic_recorded_rate`,
`mic_recorded_limit`, `mic_samples`, `mic_rms`, `mic_peak`, `mic_freq` (the strongest frequency, Hz) and
`mic_dropped` (input frames lost);
`asset_state:PATH` (`fs::assetState`: 0 missing, 1 present, 2 deferred, 3 fetching, 4 failed) and
`asset_size:PATH` (the bytes `fs::readAsset` reads; -1 when it cannot); `memory_mb` (`App::memoryFootprint` in
MiB; -1 where unknown), `memory_cpu_mb` (the footprint without the GPU's share, which is the task's graphics ledger
on Apple platforms: the memory of the process itself, of a driver and of a validation layer; -1 where either is
unknown), `memory_unpooled_mb` (`memory_mb` where the GPU driver gives GPU memory back as its resources go; -1 where
the driver keeps it in blocks of its own, so that a check on its change passes there without saying anything: SDL
GPU's Vulkan driver, whose 64 MiB blocks come and go as they fragment and move the footprint by hundreds of MB
without a leak), `memory_heap_mb` (MiB allocated and not freed in the process's malloc zones, without the free pages
that the allocator keeps, which move the footprint by tens of MB: the value for a check on leaks; -1 off Apple platforms
and on SDL GPU's Vulkan driver, whose validation layer keeps its books in the same heap) and `gpu_resources` (`gpu::Device::liveResources`:
textures, buffers, samplers, pipelines, transfer buffers and fences alive; fences and transfer buffers come and go
with the frames and uploads in flight), for leak checks with `mark`; `shader_reloads`, `shader_reload_failures` and
`shader_reload_pipelines` (`gpu::Device::shaderReloadStatus`: [Shader hot reload](#shader-hot-reload));
`thermal_state` (`FrameStats::thermal`: -1
unknown, 0 nominal, 1 fair, 2 serious, 3 critical; `until thermal_state <= 0 600` waits for a cool device),
`thermal_reaction` (`ThermalGovernor::level()`, -1 while the reaction is off), `thermal_frame_rate_cap`,
`thermal_render_scale`, `thermal_reduce_effects` (its limits; 0, 1 and 0 when none) and `thermal_reaction_changes`,
`frame_rate_limit` (`App::frameRateLimit`), `load_scale` (`LoadGovernor::renderScaleFactor()`, 1 while the
reaction to late frames is off), `load_changes`, `load_raise_seconds` and, after `perf_end`, `perf_load_scale`
([Frame load](#frame-load)), `mobile` (`App::mobile`); then the game's (`Game::scenarioValue`). Unknown commands are offered
to `Game::scenarioCommand`; a command nobody knows fails. Each check logs `ok` or `FAIL line N of FILE: ...`, and the
run ends with `N passed, M failed`; tests match `FAIL line`. Scripts are read from host paths; on a device a relative
path is read from the user directory, and an `include` there needs its file next to the including one.

## Thermal state

Phones and tablets cool passively: under sustained GPU load the system lowers the clocks, and frames that fit their
interval for minutes stop fitting ([Performance](performance.md#thermal-state); on the iPhone 17 the tunnel's phone
defaults at 60 Hz missed intervals after about 8 minutes, the state read serious after about 9). The app reads the
system's thermal state every 0.5 s (`FrameStats::thermal`: `NSProcessInfo` on Apple platforms, unknown elsewhere),
logs each change and puts it in the perf lines. It changes no setting by itself.

A game that wants to react opts in with `App::thermalGovernor()` (`include/quench/app/ThermalGovernor.h`), off by
default; it should be a player's setting (the demo's Adapt to heat, the template's `adapt_to_heat`):

```cpp
app.thermalGovernor().enable(); // the defaults below; ThermalGovernorDesc sets the limits per state
app.thermalGovernor().disable(); // every limit lifted at once
```

- **Limits per state** (`ThermalGovernorDesc::fair`, `serious`, `critical`; `ThermalLimits`): a frame rate limit, a
  factor for the render scale, and `reduceEffects`, which the game reads to turn its own expensive effects down. A
  state keeps the limits of the states below it, the strictest of each. The defaults: nothing at fair (phones hold
  their frames there for minutes); at most 60 Hz and 0.8 of the render scale from serious on; 30 Hz, 0.6 and
  `reduceEffects` at critical. They are a starting point, not measured on a hot phone yet.
- **Hysteresis.** A higher state applies at once. A lower one must last `recoverSeconds` of app time (default 60 s)
  before the limits are lifted, then to the highest state reported in that time, so a state that drops and comes back
  does not toggle the limits; a further step down needs a hold of its own. An unknown state counts as nominal, so on
  platforms without a query the reaction stays at nominal.
- **The player's choice first.** The App applies the frame rate limit on top of `setMaxFrameRate` and never above it:
  `frameRateLimit()` is the lower of the two (a player's 30 Hz stays 30 Hz), and the player's value comes back when the
  limit is lifted. The game applies `renderScale(playerScale)` and `reduceEffects()` to what the renderer gets, not to
  the player's settings, so nothing has to be restored.
- **Reports.** A log line per change (`app: thermal reaction nominal -> serious: at most 60 Hz, render scale x0.80`,
  `... critical -> nominal after 60 s lower: nothing`), `onChange` for the game, the perf line's
  `thermal reaction serious (at most 60 Hz, render scale x0.80 now)` while it is on, `PerfReport::reactionStart`,
  `reactionEnd`, `reactionMax` and the scenario values above.
- **Checks without a hot device.** `--thermal-state serious` for a whole run, or the scenario command
  `thermal_state serious` and later `thermal_state system`; offscreen runs do not limit their frames, so a script
  checks `frame_rate_limit` and the game's values rather than the frame rate. The policy has its own unit tests
  (`tests/app/ThermalGovernorTests.cpp`), the demo a part of its batches (`heat.txt`, [Engine demo](demo.md#checks)).

## Frame load

A game cannot know how fast the device it runs on is, least of all in a browser, and a phone that heats up gets
slower with nothing to say so: a browser reports no thermal state, so the [thermal reaction](#thermal-state) stays at
nominal there. What every platform has is the frames' own times. `App::loadGovernor()`
(`include/quench/app/LoadGovernor.h`) reacts to frames that come late, off by default:

```cpp
app.loadGovernor().enable();                    // LoadGovernorDesc: the frame rate to hold, the lowest factor, ...
settings.renderScale = app.loadGovernor().renderScale(playerScale); // every frame: the player's scale times the factor
app.loadGovernor().disable();                   // the factor lifted at once
```

- **What it decides.** One factor for the render scale, from 1 down to `minScale` (0.5) in steps of `step` (0.85,
  which is 0.72 of the pixels). The game applies it to what the renderer gets (`RenderSettings::renderScale`
  renders the scene, its anti-aliasing and bloom at that size and scales the result up; [Render module](render.md)),
  not to the player's setting. The engine changes no setting by itself.
- **Late frames.** The App feeds it every frame on the screen that runs in real time: its time from start to start,
  the main thread's time, the GPU's where `gpu::Caps::gpuTiming` has it. A frame is late when it took more than
  1.25 intervals of the frame rate to hold: `LoadGovernorDesc::frameRate`, else the App's frame rate limit in
  effect, else the display's rate, in whole refreshes of the display (60 Hz on a 144 Hz display is every third
  refresh, 20.8 ms). Frames are judged a window of a second at a time; a window with at least a quarter of its
  frames late takes one step down, two when its mean frame took more than 1.75 intervals. Single hitches (a load, a
  new pipeline) do not count, a frame of more than half a second is a pause, and the first 2 s after `enable()` are
  ignored. `resetWindow()` forgets the open window after a game's own loading screen.
- **Only where pixels are the cause.** While the main thread alone takes more than 0.8 of the interval the factor
  holds: fewer pixels would not help.
- **Back up.** After `raiseSeconds` (10 s) without a late window the factor takes one step up. Where the GPU's time
  is known the step is taken only when the frame would still fit after it (GPU time grows at most with the pixels;
  0.85 of the interval). Elsewhere it is a try: one that brings late frames back is taken back and doubles the wait
  for the next, up to `maxRaiseSeconds` (160 s); one that lasts `raiseSeconds` gives the plain wait again. So a
  device at its limit shows a second of late frames every few minutes, not every 10 s.
- **A browser's display.** A browser tells no refresh rate. There the rate to hold is the game's, the limit's or
  60 Hz, in whole refreshes of what the cadence of the browser's frames shows (the highest rate of callbacks in the
  last ten seconds, at least 60 Hz, a common rate within 4%; logged when it changes).
- **Reports.** A log line per change
  (`app: load reaction: render scale x1.00 -> x0.85 (late frames: 100% of the frames late, 25.0 ms a frame for 16.7 ms)`),
  `onChange` for the game, `; load reaction x0.85` in the perf line while it is on, and the scenario values
  `load_scale`, `load_changes` and `load_raise_seconds`.
- **Checks without a slow device.** Offscreen runs and the deterministic frames of a scripted run feed it nothing
  (their frames take what the machine gives). The scenario command `frame_load 25` makes every frame count as
  25 ms, `frame_load 40 36` as 40 ms with 36 ms on the main thread, `frame_load 12 1 11` with 11 ms on the GPU,
  `frame_load system` ends it; the reaction's clock is then the sum of those frames, not the app time. The policy
  has its own unit tests (`tests/app/LoadGovernorTests.cpp`, `RefreshEstimateTests.cpp`), the demo a part of its
  batches (`load.txt`, [Engine demo](demo.md#checks)).

It was checked with fake frames and in runs on the Mac whose frames are never late. Not yet on a device that is too
slow or gets hot: the thresholds above are a starting point.

With both reactions on, a game multiplies the factors (`loadGovernor().renderScale(thermalGovernor().renderScale(
playerScale))`, as the demo does).

## HDR output

The display output is SDR unless the game (`AppDesc::hdr`, `App::setHdrMode`) or `--hdr` asks for HDR. HDR is the
swapchain composition `gpu::SwapchainComposition::HdrExtendedLinear` (EDR on Apple platforms): an `Rgba16Float`
swapchain with linear BT.709 values, paper white at SDL's SDR white level (1.0 on Apple platforms), brighter values
up to the display's headroom. `on` uses it wherever the GPU backend can composite the window so, also on a display
without HDR range (values above paper white are then clipped by the display); `auto` only while the display can show
HDR range (a potential headroom above 1). Where the backend cannot (`gpu::Device::supportsComposition`), the output
stays SDR with one warning naming the driver.

- **Headroom:** two values per display. The current headroom is what the display shows now: values above it are
  clipped, and it changes with the brightness and while HDR content is on screen. The potential headroom is the most
  it can show. The output's headroom, the peak of the HDR tone curve, is the current one, following Apple's
  guidance ("Performing your own tone mapping", Metal documentation: the upper bound "may vary from moment to
  moment"; read the current maximum while processing a frame and map all values between 0 and it); `auto` decides
  by the potential one. On Apple platforms the app reads both every frame from the window's screen
  (`src/app/DisplayHeadroomApple.m`: iOS 16+ `UIScreen.currentEDRHeadroom` / `potentialEDRHeadroom`, macOS
  `NSScreen.maximumExtendedDynamicRangeColorComponentValue` /
  `maximumPotentialExtendedDynamicRangeColorComponentValue`), because SDL's `SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT` is
  re-read only on `SDL_EVENT_WINDOW_HDR_STATE_CHANGED` and `SDL_EVENT_WINDOW_DISPLAY_CHANGED`, and on iOS SDL 3.4.18
  reads it once, when it adds the display (`SDL_uikitmodes.m`). Elsewhere SDL's property is used for both values, on
  those events. `--hdr-headroom N` replaces the current headroom in the output. A change of the output's composition
  or paper white is logged at once: `app: display output: HDR extended linear (on), headroom 4.00, paper white 1.00,
  swapchain Rgba16Float; display headroom 1.00 (potential 1.00), HDR supported`; a change of the headroom alone
  (a brightness ramp changes it over many frames) at most once a second, with the value it settles on. On the
  iPhone 18 Pro Max the demo starts HDR at `display headroom 1.20 (potential 8.00)`, and 1.7 s later iOS has raised
  it: `app: display headroom 3.16 (potential 8.00); output headroom 3.16`.
- **The frame:** in HDR the game renders into an offscreen `Rgba16Float` frame (`Frame::format`), ImGui is drawn into
  an 8-bit layer, and one full-screen pass composites the layer over the frame into the swapchain
  (`src/app/UiComposite.*`): the UI is blended on display values as in SDR and shown at paper white, and frame values
  above paper white stay, dimmed under the UI by its coverage. The SDR path is unchanged.
- **Captures** stay SDR PNGs: an HDR frame is divided by paper white, clipped at 1 and encoded with gamma 2.2, so the
  PNG shows what an SDR display would show of the HDR signal (everything above paper white is white). The capture log
  line and the scenario value `capture_peak` give the brightest value before clipping, in multiples of paper white.
  With `--hdr on --hdr-headroom 1` the capture matches the SDR one (renderer test: at most 2 levels apart), so golden
  images stay SDR; the demo's `demo_hdr_on_*` tests check the peak of a headroom-4 frame. What HDR looks like above
  paper white can only be judged on an HDR display, by eye.
- **Per platform** (what was run: [Platforms](platforms.md)): Metal on macOS and iOS supports extended linear and, on
  macOS only, `Hdr10` (PQ); SDL's Vulkan backend needs `VK_EXT_swapchain_colorspace`. The renderer writes no PQ, so
  `Hdr10` output gets SDR values ([Render module](render.md#tone-mapping-and-hdr-output)).

## Captures and golden images

A capture renders the frame into an offscreen texture (or uses the `--frame-size` target), draws ImGui, downloads it
and writes an RGBA PNG with opaque alpha (HDR frames: [HDR output](#hdr-output)). Golden images live in `tests/golden/<backend>/<device>/<name>.png`, where
`<device>` is the Mac's CPU brand in lower case with dashes (`apple-m4-pro`; CMake cache `QUENCH_GOLDEN_DEVICE`).

The apps' checks run in **batches** (`tests/CMakeLists.txt`, `quench_add_batch`): one offscreen app process per GPU
backend runs a scenario that `include`s every check as a part, with a fresh `--user-dir` that collects the parts'
captures (`build/<preset>/tests/captures/<batch>/`, the log next to it as `<batch>.log`). The batch is a CTest fixture
(`<app>_batch_<backend>`, `tests/RunBatch.cmake`: it fails when the app crashes, the log has no result line or the
app ran on another backend or driver than the batch names, a fallback included: `GPU <backend>:<driver>` in
`quench_add_batch`, checked against the log's `gpu: backend ...` line), and each part is a test of its own
(`<app>_<part>_<backend>`, `tests/CheckPart.cmake`): the part's checks passed, and its capture matches the golden
image (a part may have several: `PARTS <file>:<golden>:<golden>`). Running one part's test runs its batch first. Every batch names its backend explicitly, so none moves with
the default: `*_metal` runs SDL GPU's Metal driver (`--gpu-backend sdl`), `*_metal_native` the native Metal backend
(`--gpu-backend metal`), `*_vulkan` SDL GPU's Vulkan driver through MoltenVK (`--gpu-driver vulkan`, which selects
SDL GPU). For hello, `hello_batch_metal`, `hello_batch_metal_native` and `hello_batch_vulkan` run
`examples/hello/scenarios/check.txt` (`hello --window 640x360 --frame-size 1280x720 --gpu-debug`): `hello_frame_*`
compares the frame at 1 s with `hello.png`, `hello_input_*` runs the scripted input. The demo's batches:
[Engine demo](demo.md#checks). Batches are registered where the captures are compared: `QUENCH_TEST_CAPTURES`, on in
Release builds; other builds run the demo's smoke runs only (on Apple platforms one per backend).

Captures are compared with `quench_image_compare` (`tools/imagecompare`): a pixel differs when a channel differs by
more than 16; the test fails when the mean difference exceeds 0.5 or more than 0.1% of the pixels differ. On failure
`<name>_diff.png` (differences amplified four times) is left next to the capture. Without a golden image for this
device the test is skipped.

Updating a golden image: run the test, look at the capture (never commit one unseen), copy it to `tests/golden/...`,
and say in the devlog why it changed. Two runs of the same binary on Metal are identical (0 pixels differ); Metal and
Vulkan differ in the driver name the sample prints, so each backend has its own image.

The native Metal backend's batches (`*_metal_native`) compare with the same `metal` golden images as SDL GPU's Metal
driver: the native backend renders the same pixels (in Release identical, 2026-11-06), so it has no images of its
own, except where ray tracing runs (`demo_raytracing_native.png`).

## Building games: `quench_add_game()`

```cmake
quench_add_game(<target> NAME <display name> SOURCES <file>...
                [OUTPUT_NAME <file name>] [BUNDLE_ID <reverse dns>] [VERSION <x.y.z>]
                [ASSETS <dir>] [COOKED_ASSETS <quench_cook_assets name>...] [DEFERRED_ASSETS <pattern>...]
                [ICON <square png, 1024 px or larger>] [ORIENTATIONS landscape|portrait|all] [CUSTOM_MAIN])
quench_add_shaders(<target> NAME <set> SOURCE <file.hlsl> ENTRIES <entry>:vertex <entry>:fragment <entry>:compute ...)
quench_cook_assets(<name> SOURCE_DIR <dir> [TEXTURES <file>...] [MODELS <file>...] [SOUNDS <file>...]
                   [SKELETONS <file>...] [ANIMATIONS <file>...] [SKELETON <file>] [RETARGET <file>] ...)
```

`ASSETS` is copied as it is; `COOKED_ASSETS` names `quench_cook_assets()` targets, whose output (KTX2 textures and
`.qmodel` models from glTF, GLB, PNG, JPEG and KTX2 sources; `.qskel` skeletons and `.qanim` clip sets from glTF
and GLB; WAV, FLAC and MP3 sounds, checked and copied) is merged
into the same `assets/`. The cook runs at build
time, per file and only when a source changed ([Jobs, assets and the cook](assets.md#quench_cook)).

- **macOS**: a plain executable; `ASSETS` and the cooked assets are copied to `assets/` next to it. Run it from the
  build tree.
- **iOS with Ninja** (`ios-sim-release`, `ios-device-release`): `<OUTPUT_NAME>.app` with an Info.plist from
  `cmake/Info.ios.plist.in`, the icon compiled by `actool`, the assets at `assets/` in the bundle, signed with
  `QUENCH_IOS_SIGN_IDENTITY` (`-`, ad-hoc: enough for the Simulator).
- **iOS with Xcode** (`ios-xcode`): an Xcode project with Automatic signing (`QUENCH_IOS_TEAM`); bundle ids get
  `QUENCH_IOS_BUNDLE_ID_SUFFIX` (default `.<login name>`), because bundle ids are global across Apple accounts and a
  free team cannot register one another account uses. A paid team signs any id with its wildcard profile, so
  `-DQUENCH_IOS_BUNDLE_ID_SUFFIX=` (empty) gives the plain ids (`org.quench.hello`) ([iOS runs](#ios-runs)).
- Info.plist: SDL's scene delegate, game controller keys, `CADisableMinimumFrameDurationOnPhone` (without it iOS caps
  phones at 60 Hz; with it the iPhone 18 Pro Max runs hello at 120 Hz). `ORIENTATIONS all` allows all four
  orientations on iPad; a fixed orientation sets `UIRequiresFullScreen`, deprecated since iOS 26 but still the only
  way to keep one orientation on an iPad.
- **The web** (the `web` preset, experimental): `<OUTPUT_NAME>.html` from `cmake/shell.web.html` with `.js`,
  `.wasm` and, with assets, `.data` (the assets preloaded at `assets/` in the virtual file system) next to it
  ([Web runs](#web-runs)). No icon, bundle id or orientations there. `DEFERRED_ASSETS` (paths, directories or
  globs relative to the asset root, `music/*.mp3`) are left out of the `.data` and copied beside the page in
  `<OUTPUT_NAME>.assets/`, fetched while the program runs (`fs::requestAsset`;
  [Deferred assets](assets.md#deferred-assets)); every other platform bundles them as usual. `WEB_PAGE` names a page
  with a loading screen of the game's own ([The loading screen](#web-runs)).
- `CUSTOM_MAIN`: the target defines `main` itself (the device test app).

New games start from `templates/game`: `python3 tools/new_game.py "My Game" <directory>` copies it, renames it, pins
the engine to a commit of this checkout and checks that the game builds and starts (see the script's `--help`). It
also copies the agent skill `.agents/skills/quench-game/` into the game: how to build a game on the engine (the
modules, cooked assets, scenarios, captures and golden images, iOS builds, pitfalls), for coding agents in the
game's repository.

### Checking the game skill

Run `tools/check.sh step skill` from the engine before a shortened release. The full and release
commands run this check first. It reads both Markdown files, validates the names and paths in them,
and compares common public C++ declarations, app options and scenario commands against the latest
reachable version tag. The comparison includes working tree changes and new headers. Use a checkout
with version tags. To check several releases at once, run `python3 tools/check_skill.py --base v0.24.3`.

When Cruiser is checked out beside the engine as `../cruiser`, the gate also compares both skill
files with its copy. Set `QUENCH_SKILL_COPY` to a different skill directory to check that copy instead.
An engine checkout without the game can run the gate independently. To compare several copies,
pass `--copy PATH` once per directory to `python3 tools/check_skill.py --release`.

Document new names in inline code or examples. The checker recognises common declarations in Quench's
header style. It cannot verify overloads, changed behaviour or the meaning of examples. Review these
alongside the selected engine revision. Keep references to features newer than a game pin conditional.
The check never writes files, advances a game pin or publishes anything.

## Shader hot reload

With `--hot-reload` on a desktop, the app calls `gpu::Device::enableShaderHotReload()` and polls it every frame:
an edit of an HLSL source, or of a file it includes, is compiled again while the game runs, and the pipelines that
use the set are created again behind the same handles, the engine's (the renderer's sets) and the game's alike.
Nothing changes in the game's code.

- **The manifest.** `quench_add_shaders()` writes `quench_shaders/<set>/manifest.json` in the build tree: the source,
  the build's depfiles (the included files) and the build's own compile commands, with `{source}` and `{output}` for
  the paths. Each embedded blob names it relative to the build directory (`ShaderBlob::manifest`), so the binary holds
  no absolute paths. The app looks for the build directory (`CMakeCache.txt`) at or above the executable's
  directory. A packaged app has none and logs "no shader hot reload". Cross builds (iOS) and multi-configuration
  generators write no manifests.
- **Watching and compiling.** Every 0.5 s the times of the watched files are compared. A changed set is compiled
  entry by entry (up to 4 processes at a time, through `SDL_CreateProcess`): `quench_shaderc` for SPIR-V, MSL and
  the reflection, then `xcrun metal` and `metallib` where the device uses metallibs. The frame never waits for them.
  The outputs go to `quench_shaders/<set>/reload/`, not over the build's.
- **Swapping.** When every entry of the set compiled, its blobs are replaced, and every live pipeline that uses one
  of them is created again. Pipelines created afterwards get the new code too. The log says "'<set>' reloaded,
  N pipelines created again".
- **Errors.** A failed compile logs the compiler's first lines ("the old code of '<set>' stays: ...") and keeps
  every pipeline as it was. `ShaderReloadStatus::lastError` has the command and its whole output. A pipeline that
  cannot be created from the new code keeps its old one (logged).
- **Limits.** Edits that change a shader's resources (a new texture or uniform block) need the C++ side that binds
  them, so a rebuild. New entries or sets need a configure. The engine's own sets reload like a game's: an edit of
  `shaders/quench/Brdf.hlsli` recompiles every set that includes it, one set after another. Compiling the
  renderer's `render_frame` (15 entries) took 3.7 to 4.2 s on the M4 Pro.

Checked by `gpu_device.shader_hot_reload` on the Mac's three backends (SDL GPU on Metal, Vulkan through MoltenVK,
the native Metal backend). It edits copies of a test set's source and include: red, then blue after the source
edit, green after the include edit, still green after a syntax error. The scenario values are `shader_reloads`,
`shader_reload_failures` and `shader_reload_pipelines`.

## iOS runs

Simulator (host paths work there, so `--capture` and `--script` take Mac paths):

```sh
cmake --preset host-tools && cmake --build --preset host-tools
cmake --preset ios-sim-release && cmake --build --preset ios-sim-release
xcrun simctl install booted build/ios-sim-release/examples/hello/hello.app
xcrun simctl launch --console --terminate-running-process booted org.quench.hello --capture /tmp/hello.png --quit-after 3.5
```

Device: an Apple ID signed in to Xcode (Settings, Accounts) with a team. A paid Apple Developer Program team is
recommended; the engine's device runs use one since 2026-11-05 (an Individual team). Xcode's Automatic signing then
uses the team's wildcard profile ("iOS Team Provisioning Profile: *", valid for a year), so no App ID has to be
registered. A free Personal Team also works, with two limits: its profiles last 7 days, and at most three apps with
a free developer profile can be on a device at a time.

```sh
cmake --preset ios-xcode -DQUENCH_IOS_TEAM=<team id> -DQUENCH_IOS_BUNDLE_ID_SUFFIX=  # empty suffix: paid team only
xcodebuild -project build/ios-xcode/Quench.xcodeproj -scheme quench_hello -configuration Release \
    -destination id=<device udid> -allowProvisioningUpdates -allowProvisioningDeviceRegistration build
DEVICECTL=/Library/Developer/PrivateFrameworks/CoreDevice.framework/Versions/A/Resources/bin/devicectl
$DEVICECTL device install app --device <udid> build/ios-xcode/examples/hello/Release-iphoneos/hello.app
$DEVICECTL device process launch --device <udid> --console --terminate-existing \
    --environment-variables '{"MTL_DEBUG_LAYER":"1"}' org.quench.hello --gpu-debug --capture hello.png
$DEVICECTL device copy from --device <udid> --domain-type appDataContainer --domain-identifier org.quench.hello \
    --source "Library/Application Support/Quench/Quench Hello/hello.png" --destination /tmp/hello.png
```

In the Xcode build a game's plain and cooked assets are merged into one folder (`<target>_assets`,
`cmake/StageAssets.cmake`), and a script phase after the app target's other phases (`CMake PostBuild Rules`, on
every build) copies the files that changed into the bundle's `assets/`, at the path Xcode passes to the phase
(`TARGET_BUILD_DIR`), and signs the bundle again when it copied something, with Xcode's identity and entitlements
(Xcode signs only when a file it copied or linked changed, so changed assets alone broke the signature: "a sealed
resource is missing or invalid"). Until 2026-11-07 the merged folder was a folder reference that Xcode copied
itself, and Xcode looks at such a folder before the build that changes it: on 2026-11-07 the demo's textures,
cooked again as ASTC, were in the merged folder after a build but reached the bundle only in the next one (Xcode
27.2, CMake 4.4.4). Checked on 2026-11-07 with the script phase: a texture source changed and changed back reached
the bundle as the cooked file in the build that cooked it, twice, with a valid signature
(`codesign --verify --deep --strict`) and the entitlements in it. A build in which CMake regenerates the project (a
changed `CMakeLists.txt`) still runs the old commands, so its app can be stale (a shader entry added in CMake was
missing from it on 2026-11-06, and the app crashed at its first pipeline); the next build runs the new ones. After a
CMake change, run `cmake --preset ios-xcode` before `xcodebuild` (`tools/package_demo.sh` does) or build twice.
`tools/package_demo.sh` compares the bundle's `assets/` with the merged folder after its build.

The gates generate this project without building it: `tools/check.sh step xcode` (a step of `full`) builds
`host-tools` (the preset takes `quench_shaderc` and `quench_cook` from it) and configures `ios-xcode` into
`build/ios-xcode-check` with `QUENCH_IOS_TEAM` empty: the preset configures without a team, and nothing is built or
signed. The Xcode generator refuses things the Ninja builds accept: the 0.10.0 iOS package failed because the demo's
project no longer generated (a custom command's output attached to two targets, neither depending on the other;
fixed in `81fe747`), and with that fix taken out the step fails with the same "CMake Error" (2026-11-07). The log
is `build/ios-xcode-check/configure.log`. On the M4 Pro the step takes about 11 to 13 s with the directory in
place, about 4 minutes the first time (254.5 s: the configure downloads the pinned dependencies into it).
`tools/check.sh quick` names the step when the changed files include CMake files.

The bundle ids are the `BUNDLE_ID` of each target plus `QUENCH_IOS_BUNDLE_ID_SUFFIX`: with the default suffix,
`org.quench.hello.<login name>`. Team ids are listed in Xcode's accounts, or with
`defaults read com.apple.dt.Xcode IDEProvisioningTeamByIdentifier` (`isFreeProvisioningTeam = 1` marks a Personal
Team). `codesign -dvv <app>` shows the team an app was signed by (`TeamIdentifier`). Another suffix means other
bundle ids: the apps installed under the old ids stay on the phone until they are uninstalled.

CoreDevice's own `devicectl` is used because `xcrun devicectl` hung in `xcodebuild -runFirstLaunch` on the
development Mac (seen on 2026-11-02). With a free Personal Team a fourth install fails with `CoreDeviceError 3002`
("This device has reached the maximum number of installed apps using a free developer profile", listing the
installed ones), and a launch of the app that was not installed then fails with `10002` ("is not installed").
`10002` also comes from a locked phone ("Unable to launch ... because the device was not, or could not be,
unlocked"): the error's reason tells them apart. Uninstall one of the engine's own apps first
(`devicectl device uninstall app --device <udid> <bundle id>`; that deletes its data container); never a game that
holds the user's data. Scripts go the other way with `device copy to` into the same directory, then
`--script <relative path>`.

**Device tests**: in the `ios-xcode` preset the tests build as one app, `quench_device_tests` (`QuenchTests.app`):
every case that does not need the build tree (core, physics, audio and the audio device, app, GPU device), run in one
process as `SDL_main`, so windows work. The audio device cases there are the null backend and the audio session
category; the one that plays through the speaker runs only with `QUENCH_TEST_AUDIO_DEVICE=1` in the environment
(not run on the iPhone yet). Launch it with `--console` and the environment `{"MTL_DEBUG_LAYER":"1","QUENCH_TEST_GPU_DRIVER":"metal"}`;
the last line is `N cases: P passed, F failed, S skipped` and the exit code is 0 only without failures. Agents cannot
see the device screen: what is visible on it (rendering, touch, rotation) is checked by the user and recorded as a
user report in the devlog.

## Web runs

Experimental (2026-11-10; what ran and what did not: [Platforms](platforms.md#web-webassembly)). A web build is
WebAssembly on the browser's WebGPU, single-threaded, with the engine's WebGPU backend:

```sh
cmake --preset host-tools && cmake --build --preset host-tools   # quench_shaderc and quench_cook for the Mac
emcmake cmake --preset web && cmake --build --preset web         # Homebrew's emscripten; the first configure also
                                                                 # builds Tint into the tool cache
python3 -m http.server 8000 --bind 127.0.0.1 --directory build/web
# then open http://127.0.0.1:8000/examples/demo/quench-demo.html in a browser with WebGPU
```

The page needs HTTP (`file://` cannot fetch the `.wasm` and `.data` files) and a secure context for WebGPU, which
`127.0.0.1` and `localhost` are. Program arguments come from the query string, separated by `&`:
`quench-demo.html?--section&weather`, `hello.html?--frame-size&1280x720`.

- The window is the page's canvas and fills the page: the app gives the canvas a CSS size of the whole page before
  it creates the window (offscreen: the `--window` size; the scenario command `resize` sets it too), and SDL takes
  the size from the page (SDL's fill-document window is not used: under a page zoom SDL measured the canvas as
  0 x 0). The frame size follows the page and its device pixel ratio.
- `quench::fs` reads the preloaded assets. Deferred assets (`quench_add_game(... DEFERRED_ASSETS ...)`) wait
  beside the page in `<OUTPUT_NAME>.assets/` and are downloaded into the virtual file system when the program asks
  for them (`fs::requestAsset`, `fs::assetState`), at most two at a time, without blocking a frame
  ([Deferred assets](assets.md#deferred-assets)). The default user directory, SDL's `/libsdl/<organization>/<name>/`, is
  kept in the browser's IndexedDB (since 2026-11-13; "User files in a browser" below); what
  `--user-dir` names stays in memory and is empty again after a reload (the scripted checks use `/user`).
- Sound starts with the first click, key or touch (the browser's rule). `--audio-device null` does not exist there;
  `--no-audio` does.
- The microphone is `getUserMedia` ([Audio](audio.md#microphone)): the page must be https or on localhost (else
  its permission is unavailable), the browser shows its own prompt, and its input starts after a user gesture.
- The page (`cmake/page.web.js` in it) keeps the program's log lines and the browser's warnings and errors in `quenchLog` (an array of strings,
  at most 20000) and sets `window.quenchExit` to the exit code when the program ends; `Module.FS` is exported, so
  a script on the page can read files the program wrote.
- `App::mobile()` is true in a phone's or tablet's browser: the user agent names Android, iPhone, iPad or iPod
  (or `navigator.userAgentData.mobile`), a Mac's user agent comes with a touch screen (iPadOS), or the page's main
  pointer is a finger (`(hover: none) and (pointer: coarse)`). Checked in headless Chrome on the Mac with an
  iPhone's user agent only.
- A frame rate limit (`App::setMaxFrameRate`, the thermal reaction's) keeps the frames on the display's refreshes
  (`requestAnimationFrame`): the app lets the early ones pass without a frame, as on iOS. (Up to and including 0.14.0 the limit
  moved SDL's callbacks onto a timer, which paces frames poorly in a browser.)
- No HDR output (the backend's surface is SDR only), GPU timing or ray tracing there; `--gpu-driver` has no meaning;
  `--hot-reload` and the relaunch were not tried.

**The loading screen.** The page shows the download, then the pipelines the browser compiles ("Compiling shaders
41 / 121"), and goes with the first frame. On a first visit the compiling takes seconds. It runs beside the
page, so nothing freezes, and a frame waits for the pipelines it draws with, so nothing is missing from it
([Architecture](architecture.md)).

- A game whose first frames still lack models holds the screen: `app.setLoading(true)` in `init`,
  `app.setLoading(false)` once they are there. The screen goes after the next frame. Other platforms ignore it.
- A game with a loading screen of its own names a page: `quench_add_game(... WEB_PAGE web/page.html)`. Start from a
  copy of `cmake/shell.web.html`. The page needs a canvas with the id `canvas`, a script element with
  `@QUENCH_WEB_SCRIPT@` in it (CMake puts `cmake/page.web.js` there) and `{{{ SCRIPT }}}` at the end of the body.
  `@QUENCH_GAME_NAME@` is the game's name.
- The page draws, the engine's script does the rest. Before that script the page defines `quenchPage`, every member
  optional:

| Member | Called with |
|---|---|
| `loading(stage, done, total)` | `'download'` and bytes, `'shaders'` and pipelines, `'start'` when all that were asked for are built |
| `ready()` | nothing, after the first frame |
| `stopped(reason, detail)` | `'webgpu'` (the browser has none), `'download'` or `'error'` and the message, `'ended'` and the exit code |
| `pipelines` | a number, not a function: about how many come before the first frame. Without it the total grows while the first frames are drawn. The page's log has the real one: "page ready after 121 pipelines" |

- Keep fixed elements off the edges of a loading screen (use `position: absolute`). Safari takes the colour of its
  bars from such an element and keeps it when the element has gone. `<meta name="theme-color">` sets the colour, and a
  script may change it.

**User files in a browser.** Every game built with `quench_add_game()` keeps its default user directory (settings,
saves, relative captures) between visits of its page, with no code of its own (`src/app/SdlFileSystem.cpp`):

- **Where.** Emscripten's IDBFS is mounted at the user directory itself, so the IndexedDB database is named after
  it: `/libsdl/<organization>/<name>` (`AppDesc::organization`, `AppDesc::name`), one object store `FILE_DATA` with
  a record per file and directory (IDBFS names the database after its mount point; read in Emscripten 6.0.13's
  `src/lib/libidbfs.js`). IndexedDB belongs to the page's origin, which all the pages of one GitHub Pages account
  share: one database per app keeps the demo's files and a game's apart.
- **Loaded before the first read.** When the file system is created (in `SDL_AppInit`, before the game's `init`),
  the app waits for the stored files (Asyncify) at most **5 seconds** (`kUserFilesLoadTimeoutMs`). The log says
  "user files: kept in this browser (IndexedDB database ..., N entries loaded in M ms)".
- **Stored after each write.** After every successful `fs::writeUser` the whole directory is compared with the
  database and the changed files are written to it (`IDBFS.syncfs`), in the background: one store at a time, and a
  write during a store starts one more when it ends. The write itself does not wait.
- **Without IndexedDB** (none in the context, storage disabled, an error, or no answer within the 5 s) the program
  starts with the directory in memory, as before 2026-11-13, and the log says once why: "user files: in memory
  only, lost when the page closes: ...". A failed store later is a warning (once until a store succeeds again);
  the write has succeeded and the file is there until the page closes.
- **Not kept.** Files written in the moment before the tab closes (their store had not ended); what another
  browser, profile or device has; a private window's files after it closes; anything after the site's data is
  cleared or the browser evicts it (IndexedDB is best-effort storage unless the page asks for persistent storage,
  which the engine does not). Two tabs of the same app share one database and each stores its own directory, so
  a store of one can overwrite or remove the other's files.
- **State for scripts.** `Module.quenchUserFiles` is `{dir, kept, busy, again, failed, entries, ms, error}`;
  `tools/web_check.mjs` waits until `busy` and `again` are false before it loads the page again.

**Scripted runs.** `--script` takes a URL when the path is not in the virtual file system, and the files it
includes are read the same way; `--offscreen` (not the default in a browser) keeps the `--window` size instead of filling the
page, renders offscreen frames and steps them from the browser's timers instead of the display's refresh, so a
hidden or headless page runs at full speed. Captures go to the user directory. A capture or a wait in a frame *on
the screen* costs that frame its swapchain texture ([Platforms](platforms.md#web-webassembly)): script captures
offscreen.

`tools/web_check.mjs` runs a page this way without a window: it serves the build directory (and the repository at
`/repo/`) on `127.0.0.1`, starts headless Google Chrome (`QUENCH_CHROME` or `--chrome` names another Chromium)
with a temporary profile, drives it through the DevTools protocol, prints the log, saves it and the PNG files of
the user directory to `--out`, and with `--golden DIR --compare <quench_image_compare>` compares each capture with
the golden image of the same name. It exits with 1 when the program's exit code is not 0, a WebGPU error was
logged or a comparison failed. `--onscreen` leaves `--offscreen` out: the page runs as one a person opened (the
canvas fills the page, frames at the display's rate, the sound output opened), still in headless Chrome, until its
`--quit-after`. A game runs it on its own build: `--build build/web --repo .` (the game's directory at `/repo/`).
Node.js 22 or newer. Several argument lists separated by `--` load the page once each in the same browser profile
(the captures and the exit code are the last load's, every load must end with 0); `--system-user-dir` leaves out
the `--user-dir /user` it adds otherwise, and `--databases N,N,...` is the number of IndexedDB databases the
origin must have after each load (the script waits for the program's stores first). The persistence check of
`step web` loads the demo three times this way: with `--user-dir /user` and `settings_save.txt` (no database
afterwards), without it and `settings_save.txt` (`settings_loaded == 0`: nothing left behind; one database), then
`settings_load.txt` (the settings read back through `quench::fs`; still one database). Files beside the page (a
game's `<OUTPUT_NAME>.assets/`) are served like the page; `--not-found PATH` (relative to the build directory, may
be repeated) answers that file with 404, and the script says how many requests it answered so: the check of a
deferred asset whose download fails.

```sh
node tools/web_check.mjs --page examples/demo/quench-demo.html --out build/web/check/demo \
    --golden tests/golden/metal/apple-m4-pro --compare build/release/tests/quench_image_compare \
    -- --window 960x540 --hdr-headroom 4 --script /repo/examples/demo/scenarios/batch.txt
tools/check.sh step web   # host-tools, the web build, hello's check scenario, hello's page packed by package_web.py, its deferred assets (one
                          # fetched and read, one answered with 404: failed after two tries), the demo's batch, its
                          # music on demand (a track fetched, played and crossed, one answered with 404), the
                          # user files across three loads of the demo and a few seconds of each page with
                          # --onscreen (about 2 minutes after the first build); not in `full`
```

The web captures are compared with the Mac's Metal golden images (there are no web ones): the demo's 41 are within
the thresholds on Chrome 157 on the Mac. `hello`'s capture is not compared: its text names the backend.

**Publishing.** A web build is static files, served over HTTPS by any host. `tools/package_web.py` packs them:

```sh
python3 tools/package_web.py --build build/web --name my_game --out dist/web   # --page index.html, --part-mib 80
```

It writes the page, the script, `<name>.code` (the WebAssembly) and `<name>.pack` (the assets), and copies the folder
`<name>.assets/` of the deferred assets. The two large files are gzip data that the page unpacks itself, since static
hosts seldom compress them, and the page shows one progress for both. A file above 80 MiB is cut into parts for hosts
with a limit per file. The files carry the build's hash in their address, so a browser never mixes two versions.
The unpacked files of `build/web` can be published as they are too.

`tools/publish_web.sh` does it for the engine's demo and sample: it assembles `dist/web`
(`index.html` is the demo's page, `hello.html` the sample, the licences, `version.txt`), checks it in headless Chrome
(the demo's smoke scenario with `--onscreen`) and, with `--push` and a clean working tree, commits it to the
`gh-pages` branch that GitHub Pages serves (<https://m-brtn.github.io/Quench/>; a normal push, so the branch keeps
every publication; it replaces the site except `games/`, where a game's own script publishes its page, today
`games/outpost/`). Every engine release is deployed this way from its tagged commit ([AGENTS.md](../AGENTS.md),
"Versioning and releases"). A game's site needs the same files and the licence texts of what it ships
(`THIRD_PARTY_LICENSES`, Emscripten's `LICENSE` and those in its `system/lib`).
