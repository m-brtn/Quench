<p align="center">
  <img src="examples/demo/icon/icon.png" alt="Quench" width="128" height="128">
</p>

<h1 align="center">Quench</h1>

<p align="center">
  A game engine designed for making games entirely with AI coding agents.<br>
  Version 0.45.1 · Windows, macOS and iOS · MIT
</p>

<p align="center">
  <a href="https://m-brtn.github.io/Quench/"><b>Try the demo in your browser</b></a> ·
  <a href="https://m-brtn.github.io/Quench/?--helm"><b>Drive the Cruiser</b></a> ·
  <a href="https://m-brtn.github.io/Quench/games/outpost/"><b>Play Outpost, a micro game made on it</b></a><br>
  Experimental: needs WebGPU; run in Chrome and Safari on a Mac so far.
</p>

<p align="center">
  <a href="https://github.com/m-brtn/Quench/releases/download/v0.24.4/Quench-Vice-City-Dawn-Twilight-60s.mp4"><b>▶ Vice City Dawn</b></a> · 60 seconds · 1080p ·
  <a href="https://github.com/m-brtn/Quench/releases/tag/v0.24.3">Previous film · Soundside</a>
</p>

<p align="center">
  <img src="docs/images/dawn_sunrise.jpg" alt="Cruiser in the morning mist" width="49%">
  <img src="docs/images/dawn_boats.jpg" alt="The cruiser passes a red pilot boat" width="49%">
  <br>
  <img src="docs/images/dawn_pass.jpg" alt="The cruiser draws alongside a motor yacht in the lagoon" width="49%">
  <img src="docs/images/dawn_storm.jpg" alt="The cruiser climbs a wave under a curtain of rain" width="49%">
</p>

<p align="center">
  Filmed in the Water demo on Mac with a separate soundtrack and a custom twilight sky for the yacht shot.
  <a href="docs/water.md#demo-and-tests">Controls and camera views</a>
</p>

## Drive the Cruiser

[Take the helm in a WebGPU browser](https://m-brtn.github.io/Quench/?--helm).
Hold **W** from rest and watch the bow rise, then settle as the cruiser picks up speed.
Steer with **A/D** and look at the breaking wave on the outside of the turn.
Press **B** to compare the single outboard, twin stern drives and the yacht's fixed shafts.
**C** changes the camera, **R** resets the run and **P** pauses it.

Try a hard turn at speed. The cruiser banks into the turn and takes a wider
arc as its speed climbs. If the hull overturns, it loses power and starts to
sink. Press **R** to get back on the water.

For your own boats, [combine hulls, sails, rudders and drives](docs/water.md#boat-dynamics)
and [add spray and propeller wash](docs/water.md#bow-spray). One boat can sail,
use a motor or do both at once.

[Quench 0.35.0](docs/releases/v0.35.0.md) lets light come through leaves,
puts lacquer and mirroring glass on your boats and leaves white water behind
them that stays and thins into lace. See
[light in woods and cabins](docs/render.md#ray-traced-lighting),
[paint and glass](docs/render.md#clear-coat) and [wakes](docs/water.md#wakes).

## Make your game with AI agents

You describe the game; an AI coding agent builds it on Quench, runs it, looks at the result and checks it. You play,
look and listen.

- **A new game in one command.** `tools/new_game.py` sets up a game project that builds and runs right away.
- **A skill for the agent.** Every game comes with the [quench-game](.agents/skills/quench-game/SKILL.md) skill: how
  to build a game on Quench, module by module, with working code.
- **Rules for the agent.** Every game has its own `AGENTS.md` and a devlog: how the agent works on the game, and a
  record of what it did.
- **The agent sees its own game.** Scripted scenarios run the game without a window, take screenshots the agent looks
  at and compares with reference images, and measure frame times.

## Made with Quench

[**Cloudsong**](https://github.com/m-brtn/cloudsong) is a calm exploration game among floating islands. Follow
flower-lined paths, discover old ruins and glide above the clouds, with animated characters and flowing cloth.

## What it can do

- **Graphics:** physically based materials, cascaded sun shadows, sky and atmosphere, fog, bloom, ACES and AgX tone
  mapping, TAA, HDR displays; your own render passes and surface shaders in HLSL.
- **Ray tracing** on Apple GPUs and on NVIDIA cards under Windows: shadows, ambient occlusion, reflections, global
  illumination, a path tracer and denoisers. MetalFX upscaling on Apple devices.
- **Lights and materials:** up to 64 lamps lighting a frame, rect, disk and tube area lights with soft shadows,
  brushed metal, glass with tinted shadows, cut-outs; decals for scorches, splats and painted marks on floors and
  walls.
- **Weather:** volumetric clouds that drift with the wind and change shape, from fair-weather cumulus to storm
  clouds and overcast, a single shower in a blue sky, cloud shadows on the ground, light that dims and greys under
  them, sunsets; rain that falls only under raining clouds, dry under roofs, shafts of rain in the distance and a
  rainbow, ground that gets wet and dries again, puddles with rings of drops, and a rain sound you can replace;
  snow when the air is cold, with fluttering flakes, a white cover on open ground that builds up and melts away,
  and white snow showers in the distance; wind with gusts that sweep through the rain and snow, grass and trees
  that sway in it and a wind sound; thunderstorms with lightning that lights up the clouds and thunder that rolls in
  later the farther it struck.
- **Water:** a sea with waves from the wind you set, from a calm lagoon to a storm, and a swell from afar; light
  through the crests, foam, the sky's and the scene's reflection, depth you can see into, caustics on the sand;
  shores with surf and washes that run up the sand and leave it wet; rain rings and gusts on it; bow spray and wakes
  driven by individual propellers, floating bodies and an underwater view. Lamps reflect on the surface and
  light the water from below at night.
- **Particles and trails:** sparks, smoke, dust, fireflies and twinkling fields of light that drift in the wind and
  glow, and glowing ribbons behind moving things that fade toward the tail and shed sparkles.
- **Physics:** Jolt Physics, multithreaded on the engine's job system; wind that pushes the bodies you choose.
- **Sound:** [procedural engines and water](docs/audio.md#procedural-engines), 3D sound with HRTF for headphones,
  reverb, buses and mixing, streamed music with crossfades, WAV, FLAC, MP3 and Ogg Vorbis.
- **Animation:** blend trees and blend spaces, state machines, layers, IK and foot placement, look-at, root motion,
  retargeting, blend shapes, GPU skinning.
- **Navigation:** Recast & Detour navmeshes built in the background or cooked ahead, costly areas, jumps and ladders,
  moving obstacles, crowds that walk around each other.
- **Assets:** a build-time cooker for glTF models and images (BC7 on Windows and the Mac, ASTC on the iPhone,
  or Basis Universal for every device, transcoded at load time), loading in the background, streaming, hot reload.
- **Input and UI:** keyboard, mouse, gamepad and touch through named actions; a game interface kit with your own
  fonts, comic speech bubbles and stickers, buttons, an inventory with drag and drop, and a stick and buttons for
  touch screens; Dear ImGui for tools.
- **Entities:** an optional entity component system (Flecs) for games with many kinds of objects.
- **Testing:** scripted scenarios, runs without a window, screenshot comparison, frame time and memory measurements.
- **Profiling:** Tracy zones on the CPU and the GPU for the engine and your game, recorded from a scripted run into
  a table of where the frame's time goes.
- **Platforms:** Windows on Direct3D 12 or Vulkan, with ray tracing on NVIDIA cards; macOS and iOS on Metal, where a
  game can lower its frame rate and resolution as the phone heats up; an experimental browser build on WebGPU
  ([the demo on the web](https://m-brtn.github.io/Quench/)), tried in Chrome and Safari on a Mac only. Linux and
  Android are planned. [What ran where](docs/platforms.md#status).

## Getting started

Quench and its games are C++20 and build on Windows and on a Mac. Both need CMake 3.28 or newer, Ninja and Python 3.
The first configure downloads the dependencies (a few minutes).

### On a Mac

Install Xcode, then make a new game:

```sh
git clone https://github.com/m-brtn/Quench.git && cd Quench
python3 tools/new_game.py "My Game" ../my-game    # a new game, built and started once
```

Then open `../my-game` in your AI coding agent and describe the game you want.

To see what the engine can do, build and run the demo:

```sh
cmake --preset release && cmake --build --preset release
build/release/examples/demo/quench-demo
```

### On Windows

Install Visual Studio 2022 with its C++ tools and open its **x64 Native Tools** command prompt. Build and run the demo:

```bat
git clone https://github.com/m-brtn/Quench.git && cd Quench
cmake --preset windows-release
cmake --build --preset windows-release --target quench_demo
build\windows-release\examples\demo\quench-demo.exe
```

It runs on Direct3D 12. Add `--gpu-driver vulkan` for Vulkan. Ray tracing is available by itself on a graphics card
that [has what it needs](docs/windows-ray-queries.md). [Cruiser: Saltbay](https://github.com/m-brtn/cruiser#play-on-windows)
is a whole game that builds and plays there. `tools/new_game.py` has only been run on a Mac so far.

### More

[Serein Baths](examples/squall/README.md) is a standalone scene of a tropical pool court in driving rain.
Walk along the wet terrace, look up into the palms or watch the raindrops disturb the pool.

iPhone builds (they need a Mac), the architecture and every module are in the [documentation](docs/README.md); what
comes next is on the [roadmap](docs/roadmap.md#what-is-next).

Built on SDL3, Metal, Direct3D 12, Vulkan, Jolt Physics, Dear ImGui, GLM, enkiTS, meshoptimizer, Basis Universal,
miniaudio, ozz-animation, Recast & Detour and, for profiling, Tracy ([dependencies](docs/dependencies.md)).

## Licence

Quench is MIT licensed, see [LICENSE](LICENSE). Third-party libraries and data keep their own licences, collected in
[THIRD_PARTY_LICENSES](THIRD_PARTY_LICENSES).
