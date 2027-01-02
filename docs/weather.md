# Weather

Stage 13 of the [Roadmap](roadmap.md) (requested by the user on 2026-11-07): rain, snow, sun and wind, clouds that
form, drift and change shape, light that follows them, rain under a single cloud in a blue sky, ripples in puddles
and weather sounds a game can replace. This page is the design of the whole stage and the description of what is
built. **Part 1, the weather map, the clouds and their light, is built** (2026-11-07): `quench_weather`, a headless
module, and the clouds in `quench_render`, with the demo's "Weather" section. **Part 2, rain, is built**
(2026-11-07): the wetness the weather remembers, the rain in `quench_render` (streaks, splashes, shafts, a rainbow,
the rain occlusion map, wet surfaces, puddles and ripples) and the rain's sound (`audio::WeatherAudio`). **Part 3,
snow, is built** (2026-11-08): the weather's temperature and snow share, the snow cover it remembers beside the
wetness, and in `quench_render` the flakes, the cover on surfaces and the snow's shafts; the rain's sound keeps quiet
where it snows. **Part 4, wind, is built** (2026-11-08): gusts and eddies in the weather's wind field that the rain,
the snow and a game's queries share, plants that sway with it (`quench/Wind.hlsli`), the wind's drag on chosen
physics bodies (`WindDrag`), lightning in storms that lights the clouds and the scene, and the wind's and the
thunder's sounds ([Wind](#wind)). Written for the engine, not moved from a game; neither game uses it. It ran on the
Mac (Metal, the native Metal backend and Vulkan through MoltenVK), in the iOS Simulator (the test executables) and
as WebAssembly under Node.js (the headless tests). The user looked at the clouds, the rain, the snow and the wind in
motion and listened to the rain, the wind and the thunder in the demo on the Mac and on the iPhone 17 on 2026-11-08
and reported them fine; the tests and the costs have not run on an iPhone, and the iPhone 18 Pro Max has run
nothing of it. All documentation: [index](README.md).

## Use

```cpp
#include <quench/render/Renderer.h>
#include <quench/render/Scene.h>
#include <quench/weather/Weather.h>

namespace wx = quench::weather;

wx::Settings s;
s.seed = 7;
s.coverage = 0.32f;                       // the share of the sky the clouds cover, 0 clear .. 1 overcast
s.type = wx::CloudType::Cumulus;          // Stratus, Cumulus, Towering, Cumulonimbus
s.wind = {.direction = {0, 1}, .speed = 12, .gusts = 0.5f, .turbulence = 0.3f};
s.temperature = 15.0f;                    // degrees C at the ground: rain (below about 1 degree, snow)
wx::Weather weather(s);
weather.setTime(1200.0);                  // where the weather's clock starts (s)
// One raining cumulonimbus in a blue sky, drifting with the wind
wx::CellId shower = weather.addCell({.position = {2600, -10500}, .radius = 3200,
                                     .type = wx::CloudType::Cumulonimbus, .precipitation = 1});

quench::render::RenderSettings rs;        // clouds and rain are off by default
rs.clouds = quench::render::Clouds::Volumetric;
rs.cloudResolution = 0.5f;                // half size, accumulated over frames (cloudTemporal)
rs.rain = quench::render::Rain::Medium;   // streaks, splashes, wet surfaces; shafts with the clouds
rs.snow = quench::render::Snow::Medium;   // flakes, the snow cover on surfaces; where the weather is cold enough
rs.lightning = true;                      // storms' flashes light the clouds and the scene
renderer.setSettings(rs);
// What gets wet: every material by default (wetness 1); puddles where a material asks for them
MaterialId paving = scene.addMaterial({.baseColor = {0.4f, 0.4f, 0.42f, 1}, .roughness = 0.7f, .puddles = 1});
MaterialId lake = scene.addMaterial({.baseColor = {0.02f, 0.05f, 0.06f, 1}, .roughness = 0.03f, .water = true});

quench::audio::WeatherAudio rainSound(app.audio()); // the engine's default rain sounds (quench_weather_sounds)

// Every frame
weather.update(dt);
weather.setWetnessFocus({camera.x, camera.z}); // where the remembered wetness follows the rain that fell
scene.setWeather(weather);                // a copy: set it again after each update
float rain = weather.precipitation(listenerPosition);           // 0..1 falling here
float nearest = weather.distanceToPrecipitation({x, z});        // m to the nearest rain
float overcast = weather.cover({x, z}, 6000.0f);                // mean coverage around a point
float overhead = weather.coverAbove(camera, 6000.0f);           // the same, only the clouds above the point
glm::vec3 wind = weather.windAt(position);                      // m/s, with its gusts and eddies
weather::Wetness wet = weather.wetness({x, z});                 // ground, standing water, snow 0..1
float snowShare = weather.snowShare(listenerPosition);          // 0 rain .. 1 snow (by the temperature there)
float rainAway = weather.distanceToPrecipitation({x, z}, 0.1f, 8000.0f, weather::Precipitation::Rain);
float underRoof = renderer.stats().rainCover;                   // 0 open .. 1 covered (-1: not known yet)
rainSound.update({.precipitation = rain, .distanceToRain = rainAway, .cover = std::max(underRoof, 0.0f),
                  .snow = snowShare, .wind = glm::length(weather.windAt(listenerPosition))}, dt);
// Thunder: each flash once, when it appears; heard later by its distance
weather.strikes({x, z}, 25000.0f, lastTime, weather.time(), flashes);
for (const weather::Strike& f : flashes) rainSound.strike(glm::distance(f.position, {x, z}), f.brightness);
// The wind on chosen bodies (quench_physics), before each step
drag.apply(physics, [&](glm::vec3 p) { return weather.windAt(p); });
```

`Scene::clearWeather()` removes it (no clouds, no rain). A game links `quench_weather` for the queries alone
(headless, no GPU); `quench_render` links it publicly.

## Where the weather lives

`quench_weather` is a module of its own, beside `quench_navigation` and `quench_animation`, and headless: it is
built and tested in every preset, `headless`, `asan`, `tsan` and `wasm-node` included. Reasons:

- **A game asks the weather without the GPU.** Rain at the listener, the distance to the nearest rain, how overcast
  it is and the wind are game logic, audio and physics inputs; a server, a test or a headless tool needs them too.
  In `quench_render` they would need a renderer; in `quench_core` they would put a world model into the foundation
  every module links.
- **One source for the CPU and the GPU.** The field is one function in `shaders/quench/WeatherField.h`, compiled as
  C++ by `quench_weather` and as HLSL by the render module's weather pass: integer hashes (exact on both sides), value
  noise and smoothsteps in 32-bit float. A query and the clouds on the screen agree (they differ by rounding, about
  1e-6). Only the field is shared; the clouds' 3D shapes are the renderer's (below).
- **Deterministic.** The weather is a pure function of its settings, its cells and its clock: the same seed,
  settings, cells and time give the same weather in every run and on every platform. `setTime(t)` gives the weather
  at `t` as if the current settings had always held, so a scripted check, a replay or a saved game gets the same
  sky however it got there.
- **Threads:** not thread-safe for changes (one thread changes it); const queries may run on several threads at once
  while nothing changes it (`weather_queries_in_parallel` on the job system).

## The weather map

A top-down field over the whole world, `Sample{coverage, type, precipitation, cirrus}` at any world xz, each 0..1:

- **Coverage** (the share of the column that holds cloud): the logit of `Settings::coverage` moved by four octaves
  of value noise at `featureSize` (6 km: groups of clouds and clear gaps between them). The field's mean follows the
  setting (measured: 0.195, 0.348, 0.497, 0.647, 0.802 for 0.2 to 0.8); from 0.85 on it closes into an overcast
  deck, at 1 everywhere. The renderer places the single clouds of a group, which cover about this share of the sky
  there.
- **Type** on one continuous scale: stratus 0 (a grey deck 500 m thick), cumulus 1/3 (1.5 km), towering cumulus 2/3
  (5 km), cumulonimbus 1 (up to `cloudTop`, 9 km by default, with ice around it). The setting's type, varied over larger
  patches by `typeVariation`; the thickest parts of a field grow taller. Bases at `cloudBase` (1.5 km).
- **Precipitation** from the thick parts (coverage above about 0.55), more from taller clouds, times
  `Settings::precipitation`. Whether it falls as rain or snow is the temperature's ([Snow](#snow)).
- **Cirrus** (`Settings::cirrus`): high ice cloud at `cirrusHeight` (8 km), in patches stretched along the wind.
- **Wind and evolution:** the field is sampled in the air's coordinates, so it drifts with `Settings::wind` (the
  air's offset integrates the wind, so a new wind moves the air from where it is), and its noise moves through
  time: at `evolution` 1 a field of clouds has re-formed after about 10 minutes (`kEvolutionPeriod` 600 s; the mean
  coverage change between two times one period apart: 0.186). 0 freezes the shapes; the wind still moves them.
- **Cells** (at most 16): round clouds a game places on top of the field, with lobes that change over time and a
  phase of their own: a single cumulonimbus raining in a blue sky (coverage 0 elsewhere), an overcast region over
  mountains. A cell drifts with the wind or stays over its position (`drifts = false`). Its precipitation reaches
  as far as `reach` of its radius (0.45 to 1, 0.55 by default): in full up to 0.45 of the radius less than that, thinner
  from there on. A shower that rains from nearly its
  whole base has 0.85. What stands over a cell is left to the field: its marched clouds come and go by themselves, and
  now and then only scraps of them hang over a shower. With `shape` above 0 a cell with towering clouds has one great
  heap of its own as well, 0.6 of its radius wide and at most 3 km, that grows and shrinks with its coverage. The small
  clouds beside it are kept down, as in the air that sinks around a real one. Each number up to 1023 gives it another
  shape, together with the cell's id. Change it while the cell has no coverage. The closed bank of `stormSky` draws none.

Queries: `sample(xz)`; `precipitation(point)` (the map's below the cloud base, 0 above; no roofs: the renderer's
rain occlusion map handles cover, [Rain](#rain)); `snowShare(point)` and `temperature(point)` ([Snow](#snow));
`distanceToPrecipitation(xz, threshold, maxDistance, kind)` (`Precipitation::Any`, `Rain` or `Snow`: the
precipitation times the share of that kind; rings of 32 directions with a
bisection, at most 48 rings: 0.03 ms on the M4 Pro with rain 3.7 km away, about 0.3 ms when there is none; a few
times a second, not per object per frame); `cover(xz, radius)` (19 samples); `windAt(point)` (the setting's wind
at the cloud base, a logarithmic profile below it: about 0.3 of it at 2 m; with its gusts and eddies, [Wind](#wind));
`strikes(...)` (lightning, [Wind](#wind)); `cloudTop(type)`; `highestType()` (an
upper bound over the map; the heads of the drawn clouds can stand some hundred metres above its `cloudTop`);
`fill(origin, size, resolution, out)` (a grid). A
sample costs about 0.2 µs with 16 cells (M4 Pro, Release).

## Clouds

`RenderSettings::clouds` (`Off` by default) draws the clouds of the scene's weather, with `sky` on:

| Setting | |
|---|---|
| `clouds` | `Off`, `Layer` (a 2D layer 400 m over the cloud base: the fallback and the cheapest setting), `Relief` ([the marched clouds in relief](#clouds-in-relief), for less), `Volumetric` (raymarched) |
| `marineClouds` | Clouds in streets drawn out by the wind, with stronger aerial perspective and a warm light from the horizon under a low sun (`Volumetric` and `Relief`, off by default) |
| `stormSky` | A storm: from below a wind-driven deck, from the cloud base up a closed bank with towers (both in `Volumetric` and `Relief`). It also closes the gaps of the 2D layer and greys its light (off by default) |
| `cloudResolution` | Volumetric: the march's share of the render size per side, 0.25 to 1 (0.5 by default) |
| `cloudTemporal` | Volumetric: each frame's march blended into the previous ones', reprojected (on by default) |
| `cloudSteps` | Volumetric: how fine the steps along a view ray are, 8 to 256 (64); a ray takes up to about four times as many. `Relief` marches at 24 near the camera and 40 far off at most |
| `cloudShadows` | the clouds shade the sun's light on surfaces (on) |
| `cloudAdaptation` | how far the exposure follows a closed cover, 0 to 1 (0.35; [Light under the clouds](#light-under-the-clouds)) |
| `cloudsOverScene` | Composite clouds between the camera and surfaces (on). Turn off for tactical views while keeping clouds in the sky and reflections, and their lighting. |
| `cloudShadowHeight` | the height of the plane the cloud shadow map lies on (0 m): only the clouds above it shade, so a game over a sea of clouds sets it to its ground's height |
| `skyCubeSize`, `skyCubeFacesPerFrame` | the sky cube with the clouds that surfaces reflect: texels per side (64; 0: none, surfaces reflect the sky without its clouds; 256 with one face per frame where glass and lacquer are close) and faces drawn again per frame (6) |

`Renderer::effects().clouds` and `.skyCube` say what runs after the fallbacks by the device; `RenderStats::clouds` (also
after those for lack of memory), `cloudWidth`,
`cloudHeight`, `cloudCover`, `skyCubeFaces` and `cloudsOverScene` (the clouds were also drawn over the scene's
surfaces, [below](#clouds-in-front-of-the-scene)) what a frame drew.

**Fallbacks by `gpu::Caps` and formats**, never by platform: `Volumetric` needs sampled Rgb10a2Unorm and R16Float 3D
textures (drawn into 2D targets and copied in: MoltenVK's portability subset has no 2D views of a 3D image), renderable
Rgb10a2Unorm 2D arrays, R16Float and Rgba16Float targets, and so does `Relief`, else `Layer` with a line in
`Renderer::fallbacks()`. Where there is no memory for the clouds' two volumes, `Volumetric` is drawn as `Relief`. The
sky cube needs a renderable Rgba16Float cube, else surfaces reflect the sky's gradient. Every backend has them
today (SDL GPU's Metal and Vulkan through MoltenVK, the native Metal backend, the iOS Simulator).

**The passes**, every frame with a weather, before the HDR pass (timed ranges `weather`, `clouds`, `sky_cube`;
`cloud_noise` once):

1. **Noise** (drawn once, in the first frame with volumetric clouds), procedural, in the shaders (`cloudnoise.hlsl`): a
   128³ texture of the large shapes (Perlin-Worley, the closed cells of a deck, broad swells), each about normal and
   stored in deviations from its mean, so that a cover c holds cloud above the normal's quantile of 1 - c and a flank
   rises at the same rate whatever the cover; a 128³ texture of how deep the air cuts into a cloud (round puffs on
   puffs, in two sizes, and torn wisps); a 256² tiling 2D noise for the layer; and a 1024² one with mips for the upper
   air (where ice forms, patches, the cells of altocumulus). Both 3D textures have 10 bits a channel: with 8 the steps
   of metres showed as fine lines around steep flanks. No octave has cells under 8 texels in the shapes: finer ones are
   noise in a texture of this size.
2. **The heaps** (heaped clouds), in the coordinates of the air, so that they drift without being drawn again:
   - *In three dimensions* (`cloud_heap_solid_fs`): two R16Float volumes of how far inside a heap's surface a place is.
     The near one has 256² texels of 35 m over 9 km around the camera, the wide one 512² texels of 117 m over 60 km.
     Both have 64 levels up to at most 4800 m over the clouds' base (6600 m in a storm), closer together by the base.
     Together they take 42 MB.
   - *From above* (`cloud_heaps_fs`): a 1024² Rgba16Float map over 132 km. A texel holds how high the clouds' upper
     surface stands there, how steep it is, how far the cloud has come in its life, and where its underside hangs. It
     serves the clouds beyond the wide volume, some 25 km away, and those of the first frames.
   - *Upkeep.* Clouds grow within minutes. All three are drawn in turns, a strip now and then, as fast as the weather
     evolves and the camera moves over the air, what they have grown at up to 132 000 texels a frame: they lag behind a
     weather that runs ten times as fast and catch up when it slows down. What the camera's way over the air and a
     gradual change of the weather make due does not wait. Another weather needs all 21 million texels of the volumes
     anew, a tenth of a second of GPU time at once: 2^19 of them a frame are drawn, three quarters of those in the near
     volume until it is whole (11 frames) and then all in the wide one (some 30 frames). The map from above is drawn at
     once, in the frame before them. Until a volume is whole its clouds have the shape that the map from above gives
     them, and then it comes in over 10 frames. Rain alone and a change of the light do not draw them again.
3. **The weather map:** the field drawn by the GPU into a 512² Rgba8Unorm texture, 250 m texels over 128 km around the
   camera (on its texel grid, so it does not swim), with mips. **The cloud shadow map:** a 512² map over 24 km (47 m
   texels): the clouds' transmittance along the sun's direction above the plane y = `cloudShadowHeight` (16 steps, up to
   40 under a low sun, closer together by the base, with clear air skipped), or the layer's where the layer is above it,
   and, since 0.14.0, the height of those clouds (their mean height and its deviation, weighed by what each step takes),
   so that a surface among or above them is shaded by the share over it only. The two maps change slowly: each is drawn
   every other frame, in turns, and at once when it moved with the camera, after a cut or a change of mode; the weather
   map also for another weather.
4. **The march** (Volumetric) at `cloudResolution` into an Rgba16Float target (premultiplied radiance and transmittance)
   and a second one that says where along the ray its clouds are (their mean distance and its deviation, weighed by what
   each step takes and stored premultiplied by that weight). The layer is a shell on a sphere of the planet's radius
   (6360 km), so the clouds meet the horizon. The march ends at the highest heads on the map, at most 92 km away, where
   the weather map's corners are.
   - *Steps.* In a cloud they are about as long as light gets before it scatters, and a small constant share of the
     distance farther out (0.56 % at 64 steps: 56 m at 10 km). All of them are one row from the camera on, so two
     neighbouring rays read a cloud at the same distances. Clear air is crossed in strides, as long as the way to the
     next surface allows, up to 1 km. A stride that lands in a cloud goes back and on in fine steps. The march stops
     when the ray is opaque.
   - *The light* is worked out after the march, at up to four places on the ray: where the ray has met a cloud, left it
     and met another, each has its own. Following the way to the sun at each step instead would multiply the cost of the
     march.
   - *Jitter.* The whole row of steps moves along the ray, by a place of its own for every pixel and frame: white noise
     over the pixels, even spacing over the rays through one place of a pixel. An ordered pattern would repeat along a
     turning view's reprojection and show as moving stripes. The light's steps take a noise of their own. Tied to the
     march's they left the steps' shells as level lines over the clouds.
   - *Edges.* Over the outer eighth of the weather map's half width what is drawn thins out. Nothing is read past the
     map. Over a closed cover seen from above the deck goes on past the map, in the light of its tops, down to the
     horizon. Without that a sliver of bare sea lay between the clouds and the sky.

   **The accumulation** (`cloudTemporal`) runs at two to four times the march's size: each frame's rays pass through
   another of 24 places in their pixels, and every pixel of the result takes the rays that come near its centre, up to 7
   of them alike. The history is read where the clouds were in the last frame (at the mean distance of the clouds
   around, and back by the air's drift), Catmull-Rom filtered so that it stays sharp, and kept within the range of this
   frame's rays around; what lay far outside it counts less. In that range and that distance a ray counts the less the
   farther it passes from the pixel. Counted alike, one outlier drew the square of its nine neighbours at the edge of
   thin vapour. Vapour around the camera hardly moves the picture: it has no shape, and with the picture following it, a
   cloud broke into streaks and squares on the way out. A cut, a change of mode or a jump of the air by 100 m or more
   from one frame to the next starts it again. Over a sea (`Environment::hazeDensity`) thin vapour nearer than 1.5 km
   takes a wider and softer filter: up to 14 rays alike, and a history without limits, for its lone rays showed as grain.
   The first 10 frames are marched at the full `cloudResolution`, after that
   half of it a side is enough to keep the picture.
5. **The sky cube** (with `skyCubeSize`): the sky with its clouds (24 steps, four light steps) into an Rgba16Float cube,
   `skyCubeFacesPerFrame` faces per frame in turns (all six on the first frame, a cut or a change of mode), with mips
   for rough reflections. A face that is drawn again starts its steps elsewhere in every texel and takes a share of the
   new picture (the mean of all rounds so far, then a fifth), which hides how few the steps are. In the middle of a face
   a texel is 1.8 degrees wide at 64 a side, a blur in a pane close by, and 0.45 at 256.
6. **In the HDR pass** the sky with the clouds over it replaces the plain sky: the march's result upsampled (or the
   layer drawn per pixel), haze toward the horizon. The high clouds behind the low ones are a part of the march and its
   accumulation. With the 2D layer they are drawn per pixel in this pass.
7. **Over the scene's surfaces** when the camera or the scene reaches the clouds: the next section.

### Marine clouds

Set `RenderSettings::marineClouds` with `Clouds::Volumetric` or `Clouds::Relief` for broken banks over warm water.
The weather map still supplies the coverage and cloud type. A broad noise field breaks the cover into
streets. The wind stretches them and shears their tops. The march, the sky cube and the ground shadow map
all use the same deformation. 
Switching profiles refreshes the maps, discards the previous march and redraws all six cube faces.
With `stormSky` also set the storm takes precedence, above its base too. The 2D fallback keeps its regular profile.

Try `set sky trades` in the [Water demo](water.md#demo-and-tests). Its cloud base is 910 m and its
upper limit 3800 m. The weather model still controls precipitation and wind independently.

With shallow height fog the visible sky and the reflection cube integrate the fog along each view
direction out to 5 km. This brings the sky down to the same haze as distant water. The contribution
fades in as the cloud base rises from three to five fog scale heights above the fog base.
Try `set sky mist` for small, sparse clouds with a 2850 m base and no cirrus over low sea mist.

At dawn and dusk, a warm horizon supplies diffuse light to the underside of marine
clouds. The cloud layer can still see the sun after it drops below the waterline.
The renderer estimates the dip of the horizon at the middle of the layer and uses
the sky colour and directional glow in both the visible sky and the reflection cube.
Cover attenuates this light. The Water demo uses the night gradient when the moon
takes the directional light slot. Try `set sky trades` and `set time_of_day 18.07`.
An environment with a [twilight](render.md#twilight) lights them by that instead.

### Clouds in relief

`Clouds::Relief` draws the same clouds for less. The march is as coarse as with 24 `cloudSteps` near the camera and 40 far
off, up to 112 steps along a ray. It reads the clouds from their map from above alone, without the two volumes (42 MB
less), and is not accumulated at twice its size. The clouds have tops, sides, bases and shades and stand in the air, so a
camera can fly between them and through them. Their flanks are smoother than with `Clouds::Volumetric`. It needs what
that needs and falls back to `Clouds::Layer`, the flat sheet, which is cheaper still. The costs are in [Cost](#cost).

### Storms seen from below

For a low camera looking across open water, set `RenderSettings::clouds` to `Clouds::Volumetric` or
`Clouds::Relief` and `stormSky = true`. The scene needs weather and a directional light. For moonlight, give the light a cool colour
and a low elevation. The [Water demo](water.md#demo-and-tests) uses 16 degrees. The wind moves the cloud field
past the camera. The light direction affects scattering and leaves the shape of the gaps alone.

The renderer marches through a low bank around the weather's cloud base. It samples two 3D noise textures at
several scales and integrates the light reaching each sample through the bank. Thin edges transmit more light.
A higher veil shows through the gaps. The sky cube takes a cheaper march through the same field. The sky
and cube sample distant rain along the view ray at 2.2, 4.35 and 7.4 km. The density of the low bank
above each sample sets the extent of the shower. For a falling drop, the air below the
base is moving more slowly than the bank. In coordinates moving with the cloud, the source lies
downwind of the falling drop. The tilt grows with wind speed and has a cap. The storm
uses the same tilt in the sky and its reflection. The shower travels with the bank, while
finer variations descend at 8 m/s at the default weather evolution rate. Rain reduces contrast under
the clouds and blends into the fog near the horizon. This approximation is independent of the local rain rate.
The storm deck preserves the scene's fog colour even when the weather map shows complete cover,
so moonlit mist keeps its cool tint across the horizon.

On screen, 18 points along the view ray sample the mist below the cloud base. Each projects onto the base
along the same directional light. The accumulated cloud transmittance there estimates how much light reaches
that point. The weight falls with distance and fades at the edges of the view. Gaps outside the image cannot
contribute shafts. Switching decks clears the march history and refreshes all six faces of the cube.

This is a continuous storm front with its own density. The weather map still controls precipitation, ambient light,
lightning and cloud shadows. Those shadows can disagree with the gaps, so the demo turns them off here. Use the ordinary
clouds for a flight through the cloud base. With the two-dimensional fallback the layer is drawn with its gaps closed
and in a grey light, and the light comes back from 350 to 700 m over the base. From the cloud base up the storm's
marched clouds take over ([next section](#storms-seen-from-above)).

With `lightning` enabled, the brightest active weather strike lights the bank from within (`stormFlash`): the cloud
around it glows, its thin edges the most, and the folds of its dark side show. Clear gaps stay dark, for there is
nothing in them to light. The air under it has a lit column only where a stroke comes down. A flash that
reaches the ground shows one channel at a time (`Weather::stroke`). A seed from its time gives the channel its slant and
bends, and return strokes retrace it. Its side branches light up with the first stroke and are gone 0.1 s later. Where a
later stroke opens a channel of its own beside the first, the first has gone dark. The white core is filtered at the
render resolution. Two wider falloffs model the light scattered near it. An opaque shelf can hide part of a discharge below the lit cloud top. The channels
project down to the horizon with approximate occlusion by the cloud layer. They are sky shading, with no
ground intersection. The water reflects a broadened column in the direction of the flash, and of one that stays in the
cloud a wide, faint glow. Both evaluate the
flash each frame outside the clouds' history and the sky cube.

### Storms seen from above

With `stormSky` the volumetric march takes over from the bank as soon as the camera is over the weather's cloud base.
Its clouds close over each other there:

- **A bank** fills the way between the towers, on average 1 km over the base: long swells with round heads a kilometre
  wide and calm valleys between. Billows of one size all over it would be a field of cobbles.
- **Few towers** stand out of it, in groups with wide stretches of the bank between, and lower domes lie on it. A tower
  is one great upright turret of up to eight heads with lower ones close around it, each with a head of its own. Six
  thermals side by side, their heights falling to the ends, had made one smooth ramp: from the air it was a mountain
  under snow. Its heads are no more than some 750 m in radius, and it has its width in the lower ones. They join the
  bank with a wide round valley, or a tower would lie on it as a cut-out. The puffs on a turret are many, at most 550 m
  in radius, sit deep in it and are never smaller than two levels of the volume. Left out for being too small, they left
  pits.
- **A tower goes with the air as a whole.** Bent place by place, its head was drawn out to a ridge of five kilometres,
  and from the side it was a table. Beyond the wide volume, where the map has one height per column, the air folds it
  otherwise at every height. Without that it was a smooth pillar before the evening sky.
- **Smaller billows** cover the towers as far as 45 km away, fading out from 20 km on, or they look like melting snow.
  Between 3 and 8 km from the camera they fall to half: at full strength they were sharp crumbs in a low sun. On the
  bank they end at 16 km.
- **Ice** covers all of the sky above when a tower is tall enough (a type above 0.94). Without `stormSky` ice drifts
  from the tall towers on the map alone, or one shower would veil the whole sky.
- **Light.** The clouds are dark while the camera is at their base and grow light over the next 1800 m, where the bank
  closes. Over it the white all around lights the shade: by day it is pale and nearly grey, half to two thirds of the
  brightest, as in photographs from aeroplanes. Darker and bluer it turned the towers into snow. What stands between
  them is a thin mist in the light of the sky behind it.

A game that dims its sun and sky in a storm has to give them back on the way up, or it stays overcast over the clouds.
Mix the environment by the camera's height, as Cruiser does.

### Clouds in front of the scene

Since 0.14.0 (2026-11-10) the clouds are also drawn in front of surfaces: a mountain stands in the clouds, a camera
above them sees the ground through their gaps only. Before, they were a part of the sky, behind everything.

- **When:** in a frame whose camera or whose highest surface in view, opaque or blended but for those that lie on
  another (`onSurface`), is at or above the cloud base (`RenderStats::cloudsOverScene`; rigid meshes count by their box,
  skinned ones by their sphere), where the depth can be sampled, not in the path tracer's frames. Other frames are drawn
  as before, at the same cost.
- **Where in the frame:** the HDR pass is cut in two. The opaque surfaces, the sky and the water first, and with them
  the blended materials that lie on a surface ([`MaterialDesc::onSurface`](render.md#decals): marks, foam, a baked
  shade); then a fullscreen pass blends the clouds over all of it (`clouds_over_fs`; above the horizon the sky's pixels
  are left alone, below it the clouds over a sea are drawn here); then, if there are any, the other transparent surfaces
  and the game's Transparent-stage passes in a second half that loads the image and the depth (the frame's bindings are
  bound again for it).
- **What is blended after them** takes the clouds in front of it by its own distance: every blended surface, the shafts
  of rain and snow, particles and trails. A blended surface or a particle loses the share of its light that the clouds
  before it take. A smoke that hides a cloud puts the cloud's light back for the part in front of it. This holds from
  the ground too, for smoke or fireworks that rise into the clouds. Before, foam, decals and shade on the ground were
  drawn over the clouds: a pale outline of the island showed through each of them. A Transparent-stage pass of a game
  can do the same with `quenchCloudsTaken` (`quench/Clouds.hlsli`). The map of where the clouds are is bound at fragment
  sampler 9, and it holds as long as bit 1024 is set in `options.w` of the frame's uniforms that are bound.
  `PassContext::frame` has not got that bit: a pass that pushes it again has to do without the map.
- **How much of a ray's clouds a surface is behind:** the march does not know the scene (its accumulated result never
  has to follow a moving silhouette, and the sky's pixels are what they were). It says where its clouds are along each
  ray: a mean distance and a deviation. A surface at the distance z
  takes the share `saturate((z - from) / (mean + 1.73 dev - from))` with `from = max(mean - 1.73 dev, 0)` of the ray's
  light and of what it hides (the clouds taken as spread evenly over mean +- 1.73 deviations, from the eye on at the
  nearest). **A simplification:** a thin cloud in front of a ridge that shares its ray with a
  thick one far behind the ridge is drawn thinner than it is, and the edge of a surface inside a cloud is as soft as the
  march's size allows (half size by default).
- **Fog and haze:** a cloud has the fog in front of it that a surface at its distance would have, and a thick one hides
  all of the fog behind it. The moist air over a sea thins its colours by the same law as those of far land.
- **The 2D layer** has one distance per ray: a surface beyond it gets the layer over it (`clouds_over_layer_fs`, over
  200 m), also from above, where the layer was not drawn at all before. Blended surfaces and particles find it in frames
  that draw the clouds over the scene only: from the ground a firework over the layer still shines through it.
- **Shadows by height:** `quenchCloudShadow` takes the height of the surface: under the clouds of its column it reads
  the map as before, above them it is in the sun, in between it takes the share over it (the transmittance to the power
  of that share). A summit over a closed deck is sunlit with `cloudShadowHeight` left at 0.
- **Rain and snow end at the cloud base:** see [Rain](#rain).

### What the clouds are made of

**Shapes.** The weather map gives the cover and the type at a place. Heaped clouds and decks have shapes of their own,
with a mix of both between the types.

- **A heaped cloud is a thing with a place, a size and a life.** Real ones are not a noise above some level: warm air
  rises in a few thermals side by side, each a chain of round heads, and wears away again. So each is built like that,
  after Bouthors and Neyret (["Modeling clouds
  shape"](https://evasion.inrialpes.fr/Publications/2004/BN04/BN04_clouds.pdf), 2004): a low plinth, three to six
  thermals on it, up to five heads in each, and 3 to 13 puffs that stand half out of every head. Heads and puffs join
  with round valleys. A noise cut at some level runs together into winding bands instead, and one dome over a level base
  is a cap.
- *Uneven on purpose.* The heads are drawn out to one side and upward by different amounts, many are small and few
  large, the cloud rises to one summit and leans downwind. The base of each lies some tens of metres higher or lower
  than its neighbour's. The air bends every outline in all three directions, otherwise from height to height: bent alike
  at all heights, the flanks stood up as walls.
- *Four sizes*, from 95 m to 2.25 km in radius, the largest only where the type is a tower. Each grows, stands for a
  while and dissolves, and the next one comes up elsewhere. Small ones stand in groups with open lanes between them. A
  cloud as small as the billows of the noise (270 m) would stay a ball: it is torn by a finer reading and holds a third
  of the water.
- *No jumps.* A volume is drawn strip by strip, and what a cloud has grown between two rounds shows at once. So the near
  volume and the middle of the wide one, 22.5 km across, are drawn anew every 3 s, the rest every 12 s. The heads of a
  thermal hang from the one on top: shared out anew over its height, all of them moved whenever it grew.
- *Kept as a distance to the surface* in two volumes around the camera, as in Schneider's ["Nubis
  Cubed"](https://advances.realtimerendering.com/s2023/Nubis%20Cubed%20(Advances%202023).pdf) (2023). A height map has
  one surface per column: no head can lean out over the rim, and a flank has no lobes. The distance also says how long a
  stride through clear air may be, which pays for most of the volumes.
- **A deck** comes from one noise at 6 km per tile, after Schneider (["The real-time volumetric cloudscapes of Horizon
  Zero Dawn"](https://advances.realtimerendering.com/s2015/), 2015). Stratocumulus is a field of closed cells and rolls,
  a kilometre or two across with smaller ones among them, thick in their middles and thin along the seams. From a cover
  of 0.8 on its gaps close. A closed deck ends upward in swells of a kilometre and more, never at one height.
  In steady precipitation over the sea those bright seams fade. A slanted slice of the moving shape noise lowers
  the base in patches. Broad banks filter the light. Nearby the folds below come mostly from a finer slice
  of the shape noise. From 3.35 to 6.2 km they give way to the wisps of the detail volume.
  The blend follows the column even when an aircraft crosses the freezing
  level. Dry rolls, individual showers under heaps and the storm bank keep their own shapes.
- **The air cuts into the flanks**, as deep as a hundred metres and more: round billows with shallow creases between
  them on a growing cloud, torn wisps under its base and all over a dissolving one. Smaller billows sit on the crowns of
  the larger ones, and the hollows between stay calm. A finer reading adds still smaller billows, a third of them torn,
  as far as 16 km away, and within 2.4 km another adds wisps of a few metres. The
  outline before the cuts lies as far out as they take back on the mean, so the cover stays what the map asks for.
- **Vapour, not a solid.** Under its surface a cloud's density grows from nothing over tens of metres, on flanks and
  underneath more slowly than on a top that grows. The base is loose: water condenses from nothing at that height, so
  one looks 60 to 100 m into it, and it has no edge even when seen from its own height.
- **Under a closing cover** (0.86 to 1) the gaps between the heaps fill up with a low bank that ends in a slope, and
  their heads still stand out of it. Closed off at one height, a town of them shared one smooth slanted roof.

The thermals rise and sink and the noises move through the field's evolution time: the clouds boil, grow and dissolve
instead of only scrolling.

**What is weak.** From close by the smallest scraps have a grain at their edges. Beyond the wide volume a cloud has one
surface per column. In a storm seen from 4 km and more, the domes on the bank are of about one size.

**Light.** Droplets absorb nothing, so a cloud only passes light on. How often it has turned decides what it shows. All
numbers are in the scene's units (what a white surface sends back); the extinction that is seen has a mean free path of
18 m at full density.

*A heap* (after Bouthors et al., ["Interactive multiple anisotropic scattering in
clouds"](https://evasion.inrialpes.fr/Publications/2008/BNMBC08/clouds.pdf), 2008, and Kallweit et al., ["Deep
scattering"](https://arxiv.org/pdf/1709.05418), 2017):

- *Light that has turned once* knows every billow. It gives the bright rims toward the sun and little else. Its angle is
  that of droplets of 20 µm, after Jendersie and d'Eon (["An approximate Mie scattering
  function"](https://research.nvidia.com/labs/rtr/approximate-mie/), 2023). Half of what a droplet scatters goes on
  within a degree or two: that half is taken for no loss, and the sky and the sun show through a thin cloud by it.
- *Light that has turned a few times and many times* has lost its way within a hundred metres or two. It comes from the
  cloud's body, by how much of that lies toward the sun along 4 to 6 steps over 1.4 km, and lights a crease between two
  billows as much as the billows. With each billow lit and shaded for itself, and the creases dark, a cloud looks like a
  rock. Light goes round a thin body as well as through it, or the hollows between two billows would be small dark pits.
- *The sky's light and the ground's* fill the rest between them: together they are always one, more of the sky's near
  the top and more of the ground's near the base. They keep a bluish shade by day, a greyer and paler one under a low
  sun, whose wide glow lights the flanks.
- *Thin edges.* A cloud that lets 45 % of the view through sends back only a quarter of a thick one's light, so its rim
  takes the colour of what is behind it: sky, or sea when seen from above. Lit like the body, every edge would be a
  white line.
- *Small clouds are greyer than great ones*, which light leaves through their sides. Around a camera
  inside a cloud the light has come from all sides: a pale grey fog.

The constants were fitted to a small path tracer in clouds of these shapes. What has turned a few times and many times
was then set by photographs: in cumulus from the ground and from the air the darkest tenth has 0.28 to 0.54 of the light
of the brightest, the lit side 2 to 3.5 times that of the shaded, and the brightest place lies at 55 to 85 % of the
height. The devlog of [2026-12-27](../devlog/2026-12-27.md) links them.

*A deck* (Hillaire, "Physically based sky, atmosphere and cloud rendering in Frostbite", 2016; Wrenninge, "Oz: the great
and volumetric", 2013) takes three kinds of light:

- *The first orders of the sun's light* by the same steps toward the sun and four octaves of multiple scattering, with
  two Henyey-Greenstein lobes and a powder term for the thin rims away from the sun. A long step reads one place for
  hundreds of metres, so it reads the clouds with wide edges and lets through one minus the share of it that is in a
  cloud. Where the last step is in a cloud, the cloud is taken to go on to its top.
- *The sun's light that has scattered on through the cloud.* It falls off slowly: at an optical depth tau 1 / (1 + 0.27
  tau) is left, the two-stream law of a layer that scatters without loss. Under a closed cover it comes down through the
  deck, and the base is as bright as the light it lets through to the ground.
- *The sky's light* by the cloud above and *what the ground sends up* (grass and earth 0.15 of its light, snow 0.8).

The sun's color and the sky's light come from the scene's own sky (`FrameUniforms`), so sunsets tint the clouds. The
light from above is mostly the dome's blue rather than the palette's ambient color, which at a low sun is the warm glow
at the horizon and turned the shadow sides brown. Distant clouds fade into the sky behind them (`cloudAerial`; seen from
over the clouds the farthest melt into it, `cloudsSeen`), under overcast toward the deck's grey. Within about 3 degrees
of the horizon, where the map's clouds end, the sky behind them is the deck's grey as far as the cover is closed
(`cloudBackdrop` in `clouds.hlsl`).

**After sunset** (`Environment::twilight`, [Twilight](render.md#twilight)) every cloud takes the sun by its own height:
a cloud at 900 m sees it until it is 1 degree below the horizon, cirrus at 8 km until 2.9 degrees, and the light goes
over orange into red before it leaves. The high clouds glow when the low ones are dark. A cloud in the shadow of the
earth is one soft dark body: the sky is then as bright near the horizon as overhead and lights it from the sides too.
Without a twilight all of them take the scene's sun.

**The upper air** by the weather map's cirrus amount, volumetric as the low clouds are, behind them in the same march:

- *Cirrus.* Ice forms in small cells 750 m over `cirrusHeight` and falls up to 1500 m into slower air, so every cell
  draws a tail behind it: steep under the cell, then more and more level, some 5 to 20 km long. A camera higher than 750
  m under `cirrusHeight` sees no cirrus. A ray adds up the tails of all the cells whose ice has drifted across it, in 20
  steps. Seen from the side that gives hooks with long hair, from below fans, toward the horizon streaks. The wind's
  shear and the tails' bend change slowly from place to place, so no two flocks look alike. Ice scatters far forward,
  with a faint ring 22 degrees from the sun under a full veil.
- *Altocumulus*, from an amount of 0.3 on, 42 % of the way up from the cloud base: fields of small rounded heaps in
  bending rows, a few hundred metres thick, marched in 10 steps with their own light. Toward the edges of a field the
  heaps shrink and stand farther apart.

**The 2D layer**: the same coverage with a fraying noise, 400 m over the cloud base, lit by the sun and the sky; flat,
but its clouds and their shadows are where the volumetric ones would be. Its altocumulus is a sheet from the 2D noise.

## Light under the clouds

- **Cloud shadows:** surfaces read the cloud shadow map (surface sampler 14, `quench/Clouds.hlsli`:
  `quenchCloudShadow`) where the sun's ray through them meets the plane y = `cloudShadowHeight` (0 by default; the
  clouds below the plane cast no shadow, since 2026-11-08), and multiply the sun's light by it,
  with shadow maps and with ray-traced sun shadows alike; a surface above a part of its column's clouds is shaded
  by the part over it only (since 0.14.0, [above](#clouds-in-front-of-the-scene)). A surface reads it through a cubic
  B-spline: from high up, over calm water, its 47 m texels showed as stairs along the edge of every shadow. Over the
  outer twentieth of its 24 km it goes over into the share of the sun that the cover around the camera lets through.
- **How overcast it is:** `Weather::coverAbove` within 6 km of the camera (`RenderStats::cloudCover`): the cover of the
  clouds above it, all of it under the cloud base and none over the tops, so a camera flying over a sea of clouds sees
  the sun and the clear sky (since 2026-11-08; before, the clouds below dimmed them too). As the cover closes the sky's
  ambient light moves toward the light a deck lets through (`FrameUniforms::overcast`): the share the clouds' own
  diffuse light gives the base of the clouds over the camera, by their thickness there (0.31 of the light above a 500 m
  stratus deck, 0.10 under 2 km and more of a storm; a fixed third until 2026-11-10), grey with a quarter of the sun's
  hue. In the scene's units that light on the ground is also the radiance of the deck's base. The ground's ambient light
  falls to the same share of its own, and the fog turns grey; a closed deck shades the sun through the shadow map. Where
  snow lies and is drawn, the ground's ambient light is 0.8 of the light on the ground (snow lights the undersides of
  things, the falling flakes and the clouds' bases from below).
- **Exposure:** an eye gets used to a grey day in part. `RenderSettings::cloudAdaptation` (0.35 by default) raises
  the exposure by the inverse of the light's share under the cover to that power: 0 leaves the ground as much darker
  as the light is (0.31 of a clear day under stratus), 1 keeps it as bright. At 0.35 the picture under a closed
  stratus deck is about 1.4 times, at 0.6 about 1.7 times as bright as at 0. Snow under a closed cover wants about
  0.6 to stay white, a thunderstorm 0.1 or less to stay dark. A night scene halves it.
- **Reflections:** the sky cube (surface sampler 15, `quenchSkyReflection`) holds the sky with its clouds; surfaces
  reflect it in place of the sky's radiance (the lake in the demo, SSR's misses too), blurred by its mips as wide as
  the roughness spreads the image (with its square, whatever the cube's size).
- **The traced effects** (ray-traced reflections' misses, the probe grid's sky rays, the path tracer) see the sky
  blended toward the deck's radiance by the cover (`quenchCloudySky`), not the clouds themselves, and their hits get
  the sun's light dimmed by the mean cover (`quenchOvercastSun`), not the shadow map. A simplification: the probes
  follow a change of the cover, not single clouds (the cube in their misses is open work).
- `FrameUniforms` has three members for it: `cloudShadow`, `skyCube` and `overcast` (0 without clouds, but for
  `skyCube`, which then says that surfaces read the clear sky's cube); a game
  shader built on `quench/Surface.hlsli` gets all of this without a change.

## Rain

`RenderSettings::rain` (`Off` by default) draws the rain of the scene's weather where its precipitation falls, so a
single raining cloud rains on its own patch of ground and the sun shines beside it:

| Setting | |
|---|---|
| `rain` | `Off`, `Low`, `Medium`, `High` (below) |
| `rainShafts` | the shafts of rain under raining clouds seen from afar (on; they need clouds: they read the clouds' weather map) |
| `rainShaftDensity` | Optical density multiplier for distant rain and snow (default 1, minimum 0). Local drops, flakes and wetness keep their intensity. |
| `rainbow` | a rainbow in the shafts where the sun is behind the viewer (off) |

| Level | Streaks | Box around the camera | Splashes | Within | Shaft steps | Shafts marched at |
|---|---|---|---|---|---|---|
| `Low` | 8192 | 18 m | none | | 12 | a quarter of the render size per side |
| `Medium` | 24576 | 24 m | 1536 | 10 m | 17 | half |
| `High` | 49152 | 30 m | 4096 | 15 m | 28 | half |

`Renderer::effects().rain` and `.rainShafts` say what runs after the fallbacks; `RenderStats::rain`, `rainAtCamera`,
`rainStreaks`, `rainSplashes`, `rainOccluders`, `rainShafts`, `rainbow` and `rainCover` what a frame drew.
**Fallbacks by formats**, never by platform: the rain needs Rgba16Float targets it can sample and a depth format it
can sample (the shadow cascades'), else `Off` with a line in `Renderer::fallbacks()`; the shafts need clouds, else
off with a line; the path tracer's frame has no rain (a line). Every backend has the formats today.

**The passes** (timed ranges `rain_map`, `rain_shafts` and `rain`):

1. **The rain occlusion map**, before every pass that runs the surfaces: the shadow casters drawn into a 512² depth
   map over 128 m around the camera, an orthographic view along `Weather::rainVelocity` at the camera (the wind
   slants it), 200 m deep from 100 m above the camera, on its texel grid, without the cascades' slope bias (which
   sank its depth by decimetres under slanted rain and hid the splashes under the ground). A point is under cover
   where the highest surface along the rain is more than 0.4 m above it. Outside the map in any of the three
   dimensions, both immediate and remembered exposure assume open air. This includes ground beyond the far
   plane when the camera is high above it. **What the rain has reached lately** (since
   2026-12-10; `rain_memory_fs`): a second 512² map (R32Float, two kept in turn) holds the lowest surface the rain
   has reached at each texel in the last minutes. Each frame it takes the lower of this frame's highest surface and
   the last frame's memory, read where that point was in the last frame's map (so it holds while the map moves with
   the camera and turns with the wind), and the memory rises back toward this frame's surface with a time constant
   of a third of `WeatherSettings::dryingTime` (300 s by default) of weather time. Wetness, puddles and the snow
   cover take it ([Wetness and puddles](#wetness-and-puddles)): ground that a swaying palm or parasol, or a gust that
   slants the rain, covers for a moment stays as wet as the ground around it, and a roof that moves over wet ground
   leaves it to dry as soaked ground dries; ground the rain never reached stays dry. It starts again with another
   scene (`Scene`'s identity). What falls this frame (the streaks, the splashes, the rings on water and puddles)
   still takes this frame's surface. **The cover over the camera** (`RenderStats::rainCover`,
   what the rain's sound takes): the texels within 0.75 m of the camera in the frame's map, copied in the frame's
   command buffer and read a few frames later without waiting (`CommandBuffer::completionFence`); the share whose surface is more than 0.5 m
   above the camera. **A dry spell** (since 2026-12-11; `RainRenderer::idle`): where nothing falls in the wetness
   grid's cells within 96 m of the camera (and the cells next to them) and nothing there is wet or under snow (above
   0.001), the map is cleared without drawing its casters (`RenderStats::rainOccluders` 0), and the memory starts
   again from the map once something falls or lies there. Serein Baths on a clear day drew its whole garden into
   the map every frame (6 to 13 ms of the `rain_map` range's busy time; 1 to 3 ms of a 1080p frame at its `High`
   and `Ultra`, measured by the frame interval).
2. **The weather maps** (surface sampler 14): one Rgba16Float texture of 512 x 1040 texels in three regions
   (`QUENCH_WEATHER_MAPS_*` in `quench/SceneUniforms.h`): the clouds' shadow (rows 0 to 511), the occlusion map (512
   to 1023; red this frame's highest surface, green its memory) and the weather's wetness grid (the last rows' first 16 x 16 texels: ground wetness, standing water,
   precipitation, its rain share; the next 16 x 16 the snow cover), uploaded when `Weather::wetnessVersion()`
   changes.
3. **Wet surfaces** in the HDR pass and the G-buffer ([Wetness and puddles](#wetness-and-puddles)).
4. **The shafts** (with clouds), after the HDR pass and before TAA: marched at a quarter or half of the render size
   from 20 m to the scene, the cloud base or 30 km, in steps that grow with the square of their number; a ray that
   misses the scene below the horizon ends on the weather's ground (y = 0), as the sky draws ground there, so the
   veil past the scene's far edge grows on from the edge's instead of jumping to 30 km. Each step reads the
   precipitation of the clouds' weather map at a mip as long as the step (a far step does not miss a shaft).
   Within the shower, wind carries the rain bands and finer streaks fall with the weather's evolution.
   The snow density keeps its own broad pattern. Rain uses value noise at 220 and 70 m. Each
   scale fades to its mean on long steps to avoid pixel noise in the distance. The veil thins
   in the 150 m below the cloud base. At precipitation 1, extinction is 0.0012 per metre
   (visibility about 2.5 km). The renderer computes single scattering of the sky's and the ground's light
   (the sky's ambient light, which under a closed cover is the light of the clouds' bases, `FrameUniforms::overcast`; dimmed where more cloud is above the step than above the
   camera; a march that stops as opaque gives its last half percent the light of its last step, since 2026-11-10:
   left open it drew faint level lines across an even veil) and of the sun's through the cloud shadow on steps up to 300 m, fading to the share the weather's cover
   lets through by 1200 m (a long step catches a sunlit gap in one pixel and misses it in the next: dotted rays) and
   past the shadow map's 24 km (whose edge texels, drawn out, would show as stripes), with the rainbow. Its primary bow
   has red outside at 42.4 degrees from the antisolar point and blue inside at 40.7, the secondary at a fifth of its
   light is reversed, red at 50.3 and blue at 53.4. Between the two the drops send nothing back, inside the primary a
   little. Jittered per pixel by interleaved gradient noise read at a place of its own every frame (TAA
   blends the steps); smoothed at the reduced size by a 3x3 tent weighed by depth (in motion TAA keeps less history,
   and the jitter, upsampled into blocks, read as a screen-door over the rays); blended into the HDR image by a
   depth-aware upsample (the four nearest texels' bilinear weights divided by how far their depth is from the
   pixel's), so a near edge does not take the veil of the distance behind it. Over a sea there is more to them, see
   [Showers over a sea](#showers-over-a-sea). For a camera at or above the cloud
   base the shafts lie under the clouds it looks down on: they are dimmed by the march's transmittance there (since
   0.14.0; before, they veiled the ground under an opaque deck but not a summit standing out of it).
5. **The streaks and splashes**, after TAA and upscaling in the output-size image (TAA would smear them), tested
   against the scene's depth in the shader. Procedural: a fixed set of drops in a box around the camera, each falling
   with the rain's velocity from a place of its own and wrapped around the box, so nothing is simulated or stored; a
   drop is drawn where the precipitation there is above its own threshold and the occlusion map lets the rain reach
   it. A streak follows the drop's velocity and the local gust over a sixtieth of a second (12.5 cm at 7.5 m/s), less
   the camera's own velocity since 0.46.1: from an aircraft the drops and the flakes come at the lens and fan out from
   where it flies to. The velocity comes from the camera's place in the last frame; a cut counts as standing still.
   Its width combines the drop's diameter (1–2.5 mm depending on the rain) and a lens blur (6 mm aperture focused
   at 6 m), with a minimum of 1.5 pixels. Its opacity accounts for the fraction of the exposure spent crossing a
   pixel, so fast motion spreads the drop's light along its trail. Half of the streaks fall in a box 0.4 times the
   size of the others' around the camera (the rain grows denser toward the camera there), faded
   toward the boxes' edges and within 1.5 m of the camera. Lit by the sky's and the ground's light it refracts
   (under a closing cover the bases' light, 1.6 times the cover's mean for the sky above the horizon a drop sees)
   and the sun's it scatters forward (Henyey-Greenstein, g 0.7): about as bright as what lies around it,
   so rain shows as faint lines against a dark wall and toward the sun and hardly against the sky. A drop is clear
   water, which bends the light from behind and around it toward the camera: where what is behind it is much
   brighter than the light around (a lamp's glow in the water at night, a lit window, the sun's glitter), most of
   what it gathers is that light, so a streak or a splash takes from what is behind it at most as much light as it
   sends itself (the fragment shaders read the image behind them from a copy of it, one copy of the output-size
   image a frame while drops are near; since the evening of 2026-12-03: before, streaks lit by a dark night's sky
   alone drew dark lines over a lamp's glow in the water). By day, where the sky behind a drop is less than twice
   as bright as the drop, nothing changes. The frame's point and spot lights light the drops too (the vertex
   entries get the frame's `LightUniforms`): a lamp's irradiance at the drop in the same forward lobe as the sun's,
   and 0.012 of it to every side, in the lamp's colour, with its range's window and a spot's cone, without shadows
   (a lamp behind a wall lights the rain in front of it); a lamp under a sea's level lights the drops over it
   through the water, which takes its share on the part of the straight way under the level. So at night rain
   shows where a lamp's light falls through it, brightest in a ring of streaks around the lamp as seen from the
   camera, and hardly anywhere else. Each hard-surface impact spreads a thin, irregular film across a patch up to
   6.6 cm wide for 45–64 ms. Some
   briefly throw up a narrow jet or a millimetre-scale droplet that falls under gravity. The film displaces the
   underlying scene colour in screen space and picks up the sky and local lights. At a silhouette the impact uses
   a real surface sample from
   the rain map. Across continuous ground it interpolates within that texel. The water shader draws the splashes
   on the scene's water ([Water](water.md#rain-and-gusts)). Streaks and impacts each issue one instanced draw.
   The impact pass culls absent or expired parts before reading the rain map.

Where the build differs from the agreed plan: the drops are procedural instances instead of compute particles with
an indirect draw (the same look without state, on every backend and in the iOS Simulator); the shafts are a pass of
their own after the HDR pass instead of a part of the cloud march (they veil the scene in front of geometry, which
the clouds, drawn behind it, do not).

### Showers over a sea

Over a sea (`Environment::hazeDensity`) a shower is seen from outside and as a whole, kilometres away and before a bright
sky. The shafts pass draws it by the same weather map, with these differences:

- **Where it falls.** Out of the deep parts of its cloud and nowhere else: the clouds' map from above gates it, so no
  rain stands under a gap. That holds where the field itself is dry and a cell rains. It is one broad, nearly even body.
  Only its outskirts are uneven, and there light rain dries up on its way down and hangs as a fringe. In photographs a
  [rain shaft](https://en.wikipedia.org/wiki/Rain_shaft) has neither feathers nor a hard edge.
- **Its base.** The cloud over it reaches down in rags, so that no straight cut shows between the two.
- **Its light.** Drops throw most of the light on ahead. The curtain shows the air behind and beside it, dimmed by the cloud
  over it, and is nearly grey. The moist air in front of it is that of the land at the same distance. Beams through its
  gaps are blurred by some 260 m to each side, for the rain hands the light on. For a camera in the rain it also dims the
  sun on the water and the land around (`quenchRainOnSun`): a low sun shines in under the cloud, and would have laid its
  glitter on the sea in the middle of a downpour.
- **The water under it.** The drops beat it to a pale, matt grey, from 20 to 300 m on, by the height of what the ray meets.
  Land less than 3 m over the sea takes some of that too.
- **Its steps.** The ray first looks for the rain (14 looks) and then spends 1.6 times the steps inside it. The result is
  smoothed over 5x5 texels instead of 3x3, for grain shows in an even veil.
- **Its bow.** 1.2 times as bright as over land, and the curtain's grey does not take its colours. Where the shower's own cloud shades the drops, 65 % of the bow is
  kept, or the arc would break off at the cloud's underside as if that stood in front of it. This is a simplification:
  shaded drops send no bow back. From half a cover on less of it is kept, and none from 80 % on. Looking down there is no
  bow.

Snow over a sea falls as over land.

## Wetness and puddles

- **The weather remembers how wet the ground is** (`quench_weather`, headless): `Weather::wetness(xz)` gives
  `Wetness{ground, water}`, each 0..1, for open ground. A grid of 16 x 16 cells of 64 m around a focus
  (`setWetnessFocus`: a game's camera or player; the grid moves in whole cells) wets and dries by the precipitation in
  each cell in steps of 0.25 s of weather time: the ground soaks in `Settings::wettingTime` (120 s of precipitation
  1, twice as long at 0.5) and dries in `dryingTime` (900 s); standing water fills in `puddleFillTime` (900 s) and
  drains in `puddleDryTime` (2400 s), so puddles outlast the wet ground. Precipitation below `kWettingThreshold`
  (0.02) neither wets nor keeps the ground from drying. Outside the grid, for the cells a move brings in and after
  `setTime`, an estimate from the last hours of the weather (48 samples, about 0.01 ms). Deterministic: the same
  calls in the same order give the same grid; `wetnessGrid()`, `wetnessOrigin()` and `wetnessVersion()` are what
  the renderer uploads.
- **On surfaces** (`quenchApplyRain` in `quench/Surface.hlsli`; the surface entries call it after the surface
  function, also for the G-buffer, so traced and screen-space reflections see the wet surface; not in ray hits):
  where the rain has reached lately (the occlusion map's memory, read 0.3 m off the surface along its normal: walls
  see the open ground beside them, floors their roof; `quenchRainExposureLately`; before 2026-12-10 where it fell
  that frame, so the moving shadow of a palm in the wind made dry patches that came and went), the ground's wetness times `MaterialDesc::wetness` (1 by default, 0: never wet),
  less on steep faces, darkens the albedo (to 0.55 when soaked, less where metallic) and lowers the roughness toward
  `max(0.12, 0.4 r)`. Up-facing parts of a material with `puddles` collect standing water in the hollows of a relief
  (`quenchPuddleHeight`: value noise at 6 and 1.5 m) up to 0.42 of it at full water, about a third of a flat surface:
  a dark mirror there (roughness 0.02, not metallic, the geometric normal). On standing water and on materials with
  `water` (a lake) the rings of the drops falling now, where the rain falls this frame (`quenchRipples` and
  `quenchRainExposure` in `quench/Rain.hlsli`), bend the normal, so
  they show in SSR's and traced reflections. A drop leaves a short packet of capillary waves (since 2026-11-10;
  before, a target of wide rings 6 to 14 cm apart that spread for 0.8 s over a 0.4 m cell): two or three crests
  about 2 cm apart, the short ones leading, running out at about 0.3 m/s, weaker as their circle grows, gone after
  0.55 s some 10 to 25 cm from where the drop fell, the water inside calm again. Two offset grids of 0.22 m cells,
  a drop every 0.9 s (light rain) to 0.5 s (heavy) in a share of the cells that grows with the rain. Each drop has
  a size of its own (its waves' length, speed and strength, 0.65 to 1.35), and drops fall more densely and strike
  harder in some puddles than in others (value noise at 3 m: 0.6 to 1.5 times the density, 0.7 to 1.3 times the
  strength). The waves are finer than a pixel from a few metres on: they fade out between 5 and 14 m from the
  camera at 1080 lines (`quenchRippleReach`; in proportion at other render heights), and the water beyond is a
  duller mirror instead (`quenchRippleRoughness`: roughness 0.05 to 0.15 with the rain).
- **Opt-out:** a surface file that defines `QUENCH_SURFACE_NO_RAIN` before including `quench/SurfaceEntries.hlsli`
  keeps its surface as its function makes it, or calls `quenchApplyRain` itself and changes what it gets; a material
  with wetness 0, no puddles and not water costs a branch. A surface that wets itself reads `quenchRainExposureLately`
  for its wetness and `quenchRainExposure` for what falls on it now (`quenchRainMapAt` gives both depths), as Serein
  Baths' paving and cloth do.
- `FrameUniforms` has three members for it (`rainViewProj`; `rain`: the maps on, the occlusion map's depth range, the
  precipitation at the camera, the ripples; `rainGrid`: the wetness grid's place and, in w, the cloud base) and
  `MaterialUniforms` one (`weather`).
- **Nothing falls above the clouds** (since 0.14.0): at or above the cloud base, as in
  `Weather::precipitation(point)`, there are no streaks, splashes or flakes, and surfaces neither get wet nor
  whiten there, fading in over the 100 m below it (`quenchFallReach` in `quench/Rain.hlsli`). A summit above a
  raining deck stays dry and bare; a camera that climbs through the base leaves the rain behind.

## The rain's sound

`audio::WeatherAudio` (in `quench_audio`, headless; [Audio](audio.md#weather-sounds)) mixes looping layers of rain
from what the weather does at the listener: light and heavy rain crossfaded at equal power by the precipitation,
distant rain as the nearest rain comes within 4 km (`distanceToPrecipitation`, a few times a second), and rain
drumming on a roof by the cover over the listener (`RenderStats::rainCover`, or a game's own test along
`rainVelocity`). The engine's defaults are procedural (`tools/assets/make_weather_sounds.py`, cooked by the CMake
function `quench_weather_sounds()`); a game names its own sound for any layer, or turns the object off and plays its
own sounds from the same numbers (`WeatherAudio::targetGains` gives the engine's mix rules). Snow is quiet
([Snow](#snow)); the wind and the thunder are layers of the same object ([Wind](#wind)).

## Snow

- **Rain or snow** (`quench_weather`): `Settings::temperature` (15 degrees C at the ground by default, the standard
  atmosphere's) falls by `lapseRate` (0.0065 per metre) with height; precipitation falls as snow at or below 0
  degrees (`QUENCH_SNOW_BELOW`), as rain from 2.5 (`QUENCH_RAIN_ABOVE`), as sleet, a mix, between. A cell's own
  `Cell::snow` (0..1; -1, the default: by the temperature) holds within about a third of its radius and blends out
  to its edge: a snow shower on a mild day. `snowShare(point)` is the share at a point (the shaders'
  `quenchWeatherSnow`, the same function in `WeatherField.h`), `temperature(point)` the temperature,
  `snowVelocity(point)` the flakes' velocity (the wind's, falling at `kSnowFallSpeed`, 1 m/s). With the default
  settings nothing below the default cloud base (1.5 km, 5.25 degrees there) is snow, so a scene that sets no
  temperature keeps part 2's rain (the snow's terms in the shaders reduce to it exactly).
- **The snow cover** (`Wetness::snow`, 0..1, in the wetness grid with its focus, estimate and determinism): it builds
  by the snowfall (the precipitation times its snow share) in `Settings::snowTime` (600 s of snowfall 1 to a full
  cover) and melts above 0 degrees in `meltTime` x 5 / (degrees above 0) (900 s at 5 degrees), its water wetting
  the ground (twice the snow melted) and filling the puddles (half of it); the ground does not dry while snow melts
  on it, and only rain wets it. Measured (`weather_snow_cover_builds_and_melts`): 300 s of snowfall 1 at -3
  degrees, cover 0.500; then 225 s at 5 degrees, cover 0.250, ground 0.500, standing water 0.125.
- **On surfaces** (`quenchApplySnow` in `quench/Surface.hlsli`, after `quenchApplyRain`, also for the G-buffer; not
  in ray hits): the cover (the grid's, sampled as the wetness is) times `MaterialDesc::snow` (1 by default; 0: never
  covered; water takes none), only where the snow has reached lately (the occlusion map's memory, read 0.3 m off the
  surface: none under a roof) and on faces looking up (none on walls, less on slopes: `smoothstep(0.3, 0.8, N.y)`). A thin cover lies
  as a dusting with patches (value noise at 0.8 and 0.2 m) that close as it deepens; from 20 to 100 m away the
  patches give way to the share of the ground they cover. Where it lies the albedo turns to snow's (0.82, 0.85,
  0.9), the roughness to 0.7, the metal and the normal map go, emission and anisotropy fade. **Opt-out:**
  `QUENCH_SURFACE_NO_SNOW` before including `quench/SurfaceEntries.hlsli` (as `QUENCH_SURFACE_NO_RAIN`), or a
  material's `snow = 0`.
- **The flakes** (`RenderSettings::snow`: `Off` by default, `Low`, `Medium`, `High`), drawn after the streaks in the
  output-size image, are the rain's procedural instances with another motion and shape: each falls at the snow's
  velocity at the camera (its fall give or take 30 %), flutters on a loop of its own (8 to 30 cm, 1.2 to 2.6
  radians per second) and is a soft disc 2 cm across (give or take 40 %; at least 1.5 pixels, fainter below that)
  drawn out along its motion over 12 ms; lit as a white diffuse scatterer (0.85 of the sky's and the ground's
  light) and by 0.15 of the sun's irradiance through the cloud shadow and of the point and spot lights' (as the
  drops: no shadows), so snow shows in a lamp's light at night; drawn where the snowfall there is above its
  own threshold and the occlusion map lets the snow reach it. `Low` 6144 flakes in a box 9 m across, `Medium`
  16384 in 12 m, `High` 32768 in 14 m. `RenderStats::snow`, `snowAtCamera`, `snowShareAtCamera` (both 0 while the
  snow is not drawn) and `snowFlakes`; the timed range `snow`.
- **The occlusion map under snow** looks along the snow's direction (mixed with the rain's by the share at the
  camera), at most 0.3 (horizontal over vertical, about 17 degrees) from the vertical: flakes drift almost sideways
  in a wind, which would leave a bare strip of metres behind every wall.
- **The snow's shafts** (`rainShafts`, the same pass): where the snow share at a step (by the temperature at its
  height) is above 0, its precipitation hides 3 to 5 times as much as rain's (in wide, smooth curtains, value noise
  at 220 m: a heavy snowfall's visibility is about 800 m) and sends 1.5 times as much of the sun's light toward the
  camera; under a snowfall they begin where the flakes end. With rain off and snow on (or the reverse) the other
  kind's share is left out.
- **The sound:** snow is quiet. `WeatherSoundState::snow` (the share at the listener) takes the snowfall out of the
  light and heavy rain and the roof (sleet at share 0.5 and precipitation 0.6 sounds as rain at 0.3), and a
  snowfall at the listener muffles the distant rain (down to 0.4 of it); `distanceToRain` should be the distance
  to rain only (`Precipitation::Rain`). No sound of its own: falling snow is close to silence (the wind's layers
  play in a snowfall as anywhere, [Wind](#wind)).
- **The grid follows the settings:** the precipitation and snow share the grid holds per cell (what the drops and
  flakes read) are sampled again at the next `update()`, also one of 0 s while the clock is stopped, after
  `setSettings` or a change of the cells; before 2026-11-08 they waited for the grid's next quarter second of weather
  time, so a scene that set a cold temperature with the clock stopped drew rain where the weather said snow.

Where the build differs from the agreed plan: the occlusion direction is clamped (above); the cover melts by the
temperature at y = 0 (the grid knows no terrain heights); the estimate after `setTime` assumes the present
temperature held in the past.

## Wind

**The field** (`quench_weather`, `shaders/quench/WeatherField.h`: `quenchWeatherWind`, the same function in C++ and
HLSL). `Settings::wind` holds the direction and the speed at the cloud base, with a logarithmic profile below it
(a roughness length of 0.1 m: open ground, grass; about 0.3 of it at 2 m, 0.48 at 10 m under a base at 1.5 km), and
two shares, 0 by default (a steady wind, as in parts 1 to 3):

- **Gusts** (`Wind::gusts`, 0..1): bands of faster and slower air across the wind, about 40 m along it and 120 m
  across, that change over about 8 s. At 1 the speed along the wind deviates by about 0.45 of the mean (measured
  over time at a point 0.459, over space at a moment 0.443).
- **Turbulence** (`Wind::turbulence`, 0..1): eddies about 10 m across that change over about 2 s and turn the wind
  every way. At 1 the speed along and across deviates by about 0.3 of the mean, upward by about 0.12 (measured
  0.287, 0.292 and 0.120).

Both travel with the air at 0.6 of the cloud base's wind (gusts of tens of metres near the ground move about that
fast) and scale with the mean wind at the point, so a calm stays calm at every height. The field gives three parts:
the mean wind, what the gusts and eddies add to it now (`windAt` is the sum) and how far they have moved the air
from where the mean wind alone would have taken it (`windOffset`, m; the rate of change of the offset is the gust,
within 0.0012 m/s of the numerical derivative where gusts reach 4.1 m/s). The offset is what a particle carried by
the wind adds to its mean path, so the renderer's drops and flakes need no state. The noise is value noise on
integer hashes (the eddies' three axes from one hash per lattice corner, split into three 10-bit values: a third of
the hashing); its time runs modulo 4096 s, over which it repeats, so that 32-bit floats keep it as exact after
hours as at the start (over 0.01 s the wind at 5 m changes by 0.027 m/s across the seam, by 0.037 elsewhere). The
field's place is the point less the distance the air has travelled, also a 32-bit float that grows with the wind
(the clouds' drift since part 1): at 3 km it rounds to about 0.1 mm, after an hour at 20 m/s (72 km) to about
4 mm, nothing to see, but a rate taken over one frame from two such evaluations is off by a few hundredths of a m/s.
`windAt` costs about 40 ns on the M4 Pro. `meanWindAt` is the profile alone; `rainVelocity` and `snowVelocity` (the
occlusion map's direction) carry the mean wind, not the gusts.

**Where it acts:**

- **The rain and the snow** (`quench_render`): each drop and flake is carried off its mean path by the offset at
  its place and its streak or blur turned by the gust there, so gusts sweep through the rain and eddies swirl the
  snow.
- **The clouds** drift with the mean wind at the cloud base, as before; gusts of tens of metres do not move them.
- **Plants** (`shaders/quench/Wind.hlsli`): `quenchWindAt(p)` is the field in a shader, from the frame uniforms
  (`FrameUniforms::windAir`, `windSpeed`, `windTime`; 0 without a weather). `quenchWindSway(p, n, instance, height,
  stiffness, flutter)` bends a vertex (object space) and its normal for a surface shader's `QUENCH_SURFACE_VERTEX`
  function: the plant's root is its object's origin, its stem the world's up; a vertex turns about the root by an
  angle that grows with its height above it, downwind as far as the wind at the plant's top pushes it (about
  0.08 radians per m/s at stiffness 1, grass; divided by the stiffness, about 3 for a bush and 8 or more for a
  tree's crown; at most 1.3 radians); gusts bend it further and cross a field as waves, eddies shake it, and its
  leaves shiver by `flutter` metres in a 10 m/s wind. `quenchWindSwayAbout` takes the root per vertex instead:
  a patch of grass in one instance, each blade turning about the ground below its vertex (`float3(p.x, 0, p.z)`).
  Tree motion blends in between stiffness 6 and 8. Above 9 m/s at the crown the outer branches
  start to move independently of the trunk. At stiffness 8 and above the stem bends at most
  0.32 radians. The root stays fixed. This works with any weather preset.

  **Custom tree surfaces.** Include `<quench/weather/TreeWind.h>` and construct a
  `weather::TreeWindResponse` from the weather and the step length in seconds. Keep one
  `weather::TreeWind` per tree across changes in detail. Sample wind at the crown in world metres.

  ```cpp
  const weather::TreeWindResponse response(weatherField, dt);
  const auto wind = weatherField.windAt(crown);
  state = response.step(state, glm::length(glm::vec2(wind.x, wind.z)), weather::TreeKind::Broadleaf,
                        phaseRadians, detail);
  ```

  Choose `Palm`, `Broadleaf` or `Mangrove` in order of increasing resistance to strong wind. The
  response blends from a breeze to a gale as the mean wind at ten metres rises from 9 to 20 m/s.
  Use a stable per-tree phase and a detail weight from 0 to 1. A zero wind sample clears the load.
  For palms with independent frond controls, `filterLoads` takes the previous two speeds in m/s.
  Convert the first filtered speed to radians with `palmBend` and use the second for the fronds.

  Pass the same `state.bend` (radians) and `state.crownSpeed` (m/s) to the stem and crown instances.
  In `quench/Wind.hlsli`, call `quenchTreeStem(offset, normal, direction, height, stateBend)`
  with a world-space offset from the root, a world-space normal and a unit XZ wind direction.
  Then call `quenchTreeBranches(offset, direction, height, crownSpeed, phase, motion)` with
  motion from 0 to 1. Its return value is the phase for leaf flutter. For a stateless hardwood
  use `quenchTreeBend(speed, stiffness, gust)` with a signed gust from -1 to 1 in place of
  the filtered stem angle. See `examples/demo/shaders/plants.hlsl` for the object-space conversion.

  Built with `surface_shadow_vs` too, the shadows sway. **The motion vectors, the traced effects' acceleration
  structures and the rays see the plants unbent** (the sway is a vertex function of the surface entries, not a
  deformation of the mesh): TAA reprojects a swaying leaf as if it stood still (in the demo's gale it looks
  steady; a fast flutter could smear), and ray-traced shadows and reflections show the plant upright. A ray from
  the lee side of a swaying trunk starts inside the upright one: the rays pass the back of the single-sided
  instances of such a surface (`docs/render.md`, "Surface shaders"; since 2026-12-11, before it that side was black
  under ray-traced occlusion). Without a
  weather, in a calm or with no wind uniforms the vertex is returned as it is.
- **Physics** (`quench_physics`, `include/quench/physics/WindDrag.h`): `WindDrag` pushes the bodies a game adds to
  it, each with its area facing the wind (m²) and its drag coefficient: F = 1/2 ρ C_d A |w - v| (w - v), with w
  the wind at the body's centre of mass (a function the game passes: `Weather::windAt` for the weather's, gusts
  included) and v the body's velocity, as a force before each step. No torque, no lift, no shelter behind other
  bodies; off unless used (a body not added feels nothing). A sleeping body wakes when its drag is above 1 % of its
  weight. Measured (`physics.physics_wind_drag`): a 1 kg ball (0.1 m², C_d 1) at rest in a steady 10 m/s wind
  without gravity reaches 5.514 m/s after 2 s against the analytic 5.506; a ball not added stays; a body that left
  the world is skipped.
- **Lightning** (`Settings::lightning`, 1 by default; 0 none): `Weather::strikes(xz, radius, from, to, out)` lists
  the flashes within a radius over a span of weather time (at most a minute back). Only storms flash: a
  cumulonimbus raining heavily, in the field or as a cell. Candidates on a lattice of 2 km squares in the air's
  coordinates (the flashes drift with their storms) and whole seconds, each with a chance of 0.04 times the rate,
  kept by how stormy the weather is there and then; so a flash is a pure function of the weather and its time, and
  every query of a span gives the same flashes, however the span is cut. Two flashes within `kFlashNear` (20 km) of
  each other are at least `kFlashApart` (1.5 s) apart, so that one is over before the next begins: of two candidates
  that are closer the one with the lower rank of its own goes ahead. `Weather::stroke(strike, time)` is what a flash
  shows at a moment: its light (one to five return strokes, each fading in 30 ms, and the channel's glow, dark again
  after 1.2 s; `Weather::flash` is this alone), where the channel that glows now meets the ground, its number and how
  much its side branches glow. Half of the flashes reach the ground (`Strike::ground`), the others light the cloud from
  inside. In nature five to ten times as many stay in the cloud as come down
  ([NSSL](https://www.nssl.noaa.gov/education/svrwx101/lightning/types/)): a simplification.

  The strokes follow measurements of 1174 flashes
  ([Poelman et al. 2021](https://nhess.copernicus.org/articles/21/1909/2021/)). A third of them have a single stroke, the
  others three or four with 85 ms between them on average, and the whole flash takes 0.37 s. In more than half of these
  a stroke, mostly the second, strikes a new place, after a pause somewhat longer than between the strokes of one
  channel. Here a third of the flashes with several strokes do so, a quarter of all that come down, 1.2 to 3.2 km from
  the first place (the distance is an estimate), and the pause is 0.22 to 0.38 s: at the usual one the eye takes the two for one flash with two
  channels. Until 0.44.0 a flash drew up to three channels at the same moment.
  The rate is per storm area: a field that is a storm everywhere flashed all over it, about 700 times a minute
  within 25 km at rate 1 (Serein Baths' thunderstorm preset, 2026-12-09: 344 in 30 s, 708 in 60 s; the user: "like
  a strobe at a disco"). `kFlashApart` now caps that at some thirty a minute there. A game with such a sky lowers the rate: Serein Baths'
  0.016 gives 17 flashes in 5 minutes within 15 km (counted over two hours, 2026-12-28).
- **The lightning's light** (`RenderSettings::lightning`, off by default, with clouds): the flashes within 30 km
  light the scene's ambient light from the sky (and a third of it from the ground), halving at 2 km, and glow in
  the clouds around the brightest of them, halving at 6 km, 800 m above the cloud base. Only [the storm deck](#storms-seen-from-below)
  draws channels. The sky cube's faces, drawn in turns, do not flash. `RenderStats::lightning` (the light at the camera, about 1.3 at the
  peak of a bright flash within a kilometre) and `lightningFlashes`. Measured
  (`render.renderer_lightning_lights_the_storm`, a flash 985 m away): the ground from 0.024 to 0.313, a cloud
  overhead from 0.146 to 1.331.
- **The sound** (`audio::WeatherAudio`, [Audio](audio.md#weather-sounds)): two wind layers, a light wind (a soft
  rush) and a strong one (a roar with a howl), from `WeatherSoundState::wind` (the speed at the listener,
  `|windAt|`, so gusts swell them): they rise with the square root of the speed from 1 to 20 m/s, crossfade at
  equal power from light to strong between 6 and 16 m/s and are halved under cover. Thunder:
  `WeatherAudio::strike(distance, brightness)` for each flash a game passes on once; it plays distance / 343 m/s
  later by `update()`'s clock, its gain 1 / (1 + distance / 1.5 km) times the brightness and 1 - 0.3 cover, the near
  clap (with its crack) giving way to the far rumble at equal power from 1 to 5 km, nothing beyond
  `WeatherSoundDesc::thunderReach` (25 km); at most 16 wait, the farthest dropped. The defaults are procedural
  (`tools/assets/make_weather_sounds.py`): `wind_light.wav` (RMS 0.05), `wind_strong.wav` (0.11), `thunder_near.wav`
  (0.10, 6 s) and `thunder_far.wav` (0.08, 8 s); the heavy rain's loop went from 0.2 to 0.13 so that heavy rain, a
  gale and near thunder together stay below full scale (the demo's windy storm clipped once at 0.2).

Where the build differs from the agreed plan: no slowdowns behind terrain or buildings (the field knows no
geometry; a game lowers the wind it passes on, as the sound's cover halves it); the plants' bend is a rigid turn
about the root with a height falloff, not a simulated stem; the gusts do not move the clouds.

## Phones and fallbacks

The demo's phone defaults (`App::mobile()`): volumetric at half size with the accumulation, 48 steps, one sky cube
face per frame, 60 frames per second. They come from the costs on the M4 Pro at a phone's size (below) and the
stage 11 ratio of about 3 between the iPhone 17 and the M4 Pro: about 4 ms on the iPhone 17, an estimate, over the
2 ms the roadmap set for the clouds; the 2D layer (about 1 ms by the same ratio) is the cheap setting. The rain on a
phone: `Low` without the shafts (so without the rainbow), 0.25 ms on the M4 Pro at the iPhone 17's size, about
0.7 ms on the phone by the same ratio, within the 1 ms set for the rain; `Low` with the shafts would be about 1.5 ms.
The snow on a phone: `Low` flakes beside that rain, without the shafts, 0.34 ms for a snowfall on the M4 Pro at
the iPhone 17's size, about 1 ms on the phone by the same ratio. The wind on a phone: the same levels with gusts
and eddies (0.16 ms for the `Low` drops in the windy storm at the iPhone 17's size, about 0.5 ms by the ratio); the
plants' sway costs nothing measurable on the Mac. Not measured on a phone yet (the user looked at the section on the
iPhone 17 on 2026-11-08 and reported it fine): the defaults wait for a measured run.

## Cost

GPU busy time per range on the M4 Pro, native Metal backend, offscreen (`scenarios/weather_cost.txt`: the demo's
fair weather and storm presets with the weather moving at 10 times its speed, 3 s per setting, the median of each
range; 2026-11-07). "Added" is the weather, clouds and sky cube ranges and the HDR pass's growth over clouds off
(the HDR pass alone 0.46 ms at 1920 x 1080 and 0.74 ms at 1206 x 2622):

| Setting | 1920 x 1080: weather, clouds, sky cube | added | 1206 x 2622: weather, clouds, sky cube | added |
|---|---|---|---|---|
| 2D layer | 0.22, -, 0.07 | 0.38 | 0.23, -, 0.07 | 0.38 |
| Volumetric, half size, 64 steps, 2 faces | 0.22, 1.47, 0.28 | 1.97 | 0.18, 1.57, 0.29 | 2.01 |
| Volumetric, full size, 64 steps, 2 faces | 0.19, 3.79, 0.31 | 4.29 | 0.23, 4.60, 0.32 | 5.14 |
| Storm, half size | 0.22, 1.07, 0.19 | 1.48 | 0.22, 1.05, 0.19 | 1.46 |
| Storm, full size | 0.22, 2.80, 0.21 | 3.23 | 0.22, 3.11, 0.21 | 3.55 |
| Phone defaults: half size, 48 steps, 1 face | 0.22, 1.11, 0.15 | 1.48 | 0.22, 1.07, 0.15 | 1.44 |

**Since 0.35.0** the clouds have more shape, the upper air is volumetric, and at the same settings they cost about
twice as much, in a storm three times. The same scenario on the M4 Pro at 1920 x 1080, 0.34.0 and the clouds of the
morning of 2026-12-22 in turns, two runs each: weather, clouds, sky cube and the HDR pass, ms. The heaps' maps came that
evening and were not measured with this scenario.

| Setting | 0.34.0 | 2026-12-22, morning |
|---|---|---|
| Clouds off | -, -, -, 0.44 | -, -, -, 0.57 |
| 2D layer | 0.21, -, 0.07, 0.54 | 0.21, -, 0.17, 1.00 |
| Volumetric, half size, 64 steps, 2 faces | 0.21, 1.55, 0.32, 0.50 | 0.22, 3.15, 0.71, 0.55 |
| Volumetric, full size, 64 steps, 2 faces | 0.21, 4.23, 0.34, 0.49 | 0.22, 7.28, 0.72, 0.55 |
| Storm, half size | 0.20, 1.06, 0.19, 0.45 | 0.34, 3.35, 0.35, 0.55 |
| Storm, full size | 0.20, 2.90, 0.20, 0.45 | 0.34, 7.38, 0.36, 0.54 |
| Phone defaults: half size, 48 steps, 1 face | 0.19, 1.14, 0.17, 0.47 | 0.22, 2.51, 0.36, 0.53 |

A phone gets the march back to 1.88 ms on the same Mac with `cloudSteps = 32` (one run), and by less with every step
down in `cloudResolution`. In Cruiser, with the heaps' maps, the clouds range went from 2.9 to 3.7 ms among trade
cumulus, from 1.6 to 1.1 under a closed deck and from 25.2 to 4.3 in its storm seen from the water (`stormSky`).

**Since 2026-12-27** a cloud is a distance in volumes, and those are kept up by the weather's clock: some 60 000 of
their texels in a frame of 17 ms, and at most 132 000 (`kRoundTexelsPerFrame`) as long as less than 3 s of the weather's
evolution pass in a frame. Beyond that the near volume is begun anew in every frame, at 2^19 texels, and the wide one
stands in for it. Another weather draws all 21 million of them within some 40 frames. In Cruiser at 1920 x 1080 (M4 Pro,
native Metal, offscreen, half size, 64 steps), the clouds of 0.44.0 and these in turns, ms:

| View | clouds | weather | sky cube |
|---|---|---|---|
| Trade cumulus from the sea | 3.70 -> 4.45 | 0.41 -> 0.66 | 0.40 -> 0.29 |
| The same among the clouds | 3.76 -> 3.68 | 0.44 -> 0.76 | 0.26 -> 0.27 |
| Towering cumulus from the sea | 3.46 -> 3.95 | 0.57 -> 0.96 | 0.30 -> 0.35 |
| The same among the clouds | 4.56 -> 4.09 | 0.58 -> 0.70 | 0.21 -> 0.29 |
| Overcast from the sea | 1.12 -> 1.51 | 0.53 -> 0.73 | 0.09 -> 0.11 |
| A storm from above | 1.92 -> 2.18 | 0.46 -> 0.76 | 0.38 -> 0.35 |

The lowest tenth of 26 short regions each, since other programs used the GPU now and then. In the demo's weather at ten
times its speed (`scenarios/weather_cost.txt`, two runs of the new clouds, one of the old) the clouds went from 4.2 to
5.5 ms in fair weather and from 1.3 to 4.7 in its storm, whose base is now as loose as that of any cloud. At the full
render size they went from 11.8 to 15.4 and from 2.5 to 13.4. The weather range went from between 0.9 and 1.4 to between
2.5 and 4.8. On another weather the longest frame took 34 to 36 ms in the median and 50 at most, 26 to 28 and 44 in
0.44.0 (twenty changes in each of two runs). Not measured on a phone.

**Since 2026-12-28** `Clouds::Relief` is the marched sky for less. In Cruiser as above, ms, the clouds, weather and sky
cube ranges together. "Before" is the build of 2026-12-27. Its `Clouds::Layer`, the flat sheet, takes 0.1 to 0.2 ms.

| View | Volumetric, before -> now | Relief: clouds, weather, sky cube | Relief together |
|---|---|---|---|
| Trade cumulus from the sea | 5.4 -> 5.5 | 2.4 to 2.7, 0.4, 0.2 to 0.3 | 3.0 to 3.3 |
| The same among the clouds | 4.8 -> 4.9 to 5.4 | 2.1, 0.2, 0.1 to 0.4 | 2.4 to 2.8 |
| Towering cumulus from the sea | 5.3 -> 5.6 | 2.4 to 2.7, 0.2 to 0.6, 0.3 to 0.5 | 2.9 to 3.8 |
| The same among the clouds | 5.3 -> 5.5 | 2.8 to 3.0, 0.4 to 0.6, 0.3 to 0.4 | 3.6 to 4.0 |
| Overcast from the sea | 2.4 -> 2.4 to 2.5 | 1.0, 0.3 to 0.4, 0.1 | 1.4 to 1.5 |
| A storm from above | 3.3 -> 3.4 to 4.0 | 2.1, 0.3 to 0.5, 0.3 to 0.4 | 2.7 to 2.9 |

Two runs each, the lowest quarter of some sixteen short regions, with another program on the GPU part of the time. The
shafts of a shower over a sea (`rain_shafts`) went from 1.45 to 3.4 ms within the rain and from 0.5 to 2.2 at 4 km, where
the wider curtain now fills most of the picture. With the camera turned away from it they take 0.6. The foam of a gale adds 1.0 ms to the water
from 6 m over it and 0.4 from 260 m.

The rest of this chapter describes the clouds before that.

The march's cost follows its steps more than its pixels (half size has a quarter of the pixels and costs 0.4 of
full size); a storm costs less than fair weather because its rays turn opaque sooner. The noise is drawn once,
outside these numbers. Drawing the weather and shadow maps in turns took the weather range from
0.36 to 0.22 ms, and the sky cube without detail and with 24 instead of 32 steps from 0.41 to 0.28 ms (two faces per
frame). Measured offscreen only, never on the screen or on a phone. The accumulation's changes against the hatching
in motion (2026-11-08, [Clouds](#clouds)) cost 2 to 4 % of the clouds range at 1080p in one session before and
after (half size 1.47 and 1.51 ms, full size 3.79 and 3.90, the storm 1.07 and 1.09 and 2.80 and 2.90, the phone
defaults 1.11 and 1.13). The light's changes of 2026-11-10 (the diffuse light, the light steps' reach, the edge of
the map) cost 7 to 11 % of the clouds range at 1080p in one session before and after: half size 1.51 and 1.63 ms,
full size 3.92 to 4.07 and 4.28 to 4.36, the storm 1.10 and 1.22 and 2.90 and 3.23, the phone defaults 1.14 and
1.24; the sky cube 0.29 and 0.30. The shapes' and the light's changes of the same evening (the detail that
moves the surface, read in a band around it, the 64³ detail texture, the long light steps) cost again, in one
session before and after, two and three runs: half size 1.70 to 1.77 and 1.84 to 2.01 ms, full size 4.75 to 4.84
and 5.56 to 5.79, the storm 1.26 to 1.27 and 1.22 to 1.30 and 3.46 to 3.48 and 3.52 to 3.73, the phone defaults
1.27 and 1.35 to 1.48: about a tenth more in fair weather at half size, a sixth at full size, next to nothing in
a storm. The table above is from before both.

**The clouds in front of the scene** (0.14.0, 2026-11-10; two runs each, 1920 x 1080, the fair preset): a frame
that does not need them is drawn as before; `weather_cost.txt` after the change gave clouds 1.72 ms at half size
and 4.83 to 4.84 at full size, the storm 1.19 and 3.30 to 3.31, the phone defaults 1.27, the HDR pass 0.55 to 0.56
(with the cirrus now drawn in it per pixel), against 1.87, 5.80, 1.25, 3.63 and 1.36 an hour earlier the same
evening in another session (not a same-session comparison; the march no longer writes a depth and no longer draws
the cirrus). With them, the view over the clouds toward the demo's mountain against the view from the plain: the
HDR range 0.64 against 0.55 ms at half size (0.68 against 0.61 with the 2D layer), which also holds the mountain's
pixels in other places, so the fullscreen pass and the cut of the pass cost at most about 0.1 ms; the march itself
1.68 against 1.72 ms at half size and 5.94 against 4.83 at full size (another view of the clouds, not the pass).
Not measured on a phone.

**The rain** (`scenarios/rain_cost.txt`, the same way: the Rain here preset from the ground and the storm preset
from the air, half-size clouds, the snow off, 3 s per setting; 2026-11-08 00:57, with the splashes of part 3's
polish): `rain_map`, `rain_shafts` and `rain`, and the HDR pass's growth over rain off (the wet surfaces); "added" is
their sum, ms.

| Setting | 1920 x 1080: map, shafts, drops, HDR | added | 1206 x 2622: map, shafts, drops, HDR | added |
|---|---|---|---|---|
| Ground, Low | 0.02, 0.19, 0.09, 0.09 | 0.38 | 0.02, 0.27, 0.12, 0.11 | 0.53 |
| Ground, Medium | 0.02, 0.49, 0.15, 0.09 | 0.75 | 0.02, 0.66, 0.19, 0.11 | 0.98 |
| Ground, High | 0.02, 0.69, 0.49, 0.11 | 1.30 | 0.02, 0.92, 0.52, 0.14 | 1.60 |
| Ground, Low without shafts (phone defaults) | 0.02, -, 0.09, 0.09 | 0.20 | 0.02, -, 0.12, 0.11 | 0.25 |
| Storm from the air, Low | 0.02, 0.24, 0.09, 0.06 | 0.41 | 0.02, 0.36, 0.13, 0.06 | 0.58 |
| Storm from the air, Medium | 0.02, 0.87, 0.15, 0.06 | 1.10 | 0.02, 1.36, 0.20, 0.06 | 1.64 |
| Storm from the air, High | 0.02, 1.30, 0.48, 0.09 | 1.88 | 0.02, 2.04, 0.50, 0.09 | 2.65 |

The first measurement (2026-11-07 23:10, part 2's 1024 and 3072 splashes) gave 0.35, 0.68 and 1.17 ms from the
ground and 0.37, 1.04 and 1.73 ms from the air at 1080p: the drops cost 0.01 to 0.03 ms more with the splashes'
counts, and the shafts and the HDR pass 3 to 8 % more in this session (not compared in one session). The shafts cost
the most where rain fills the view (a storm seen from the air); at full size they took 1.6, 2.7 and 4.4 ms there at
1080p (part 2's first runs), hence the reduced size. Their upsample is most of `Low`'s shaft time. The drops cost by
their count where rain falls near the camera (every instance runs) and nothing where none does.

The shafts' smoothing and the march's changes of 2026-11-08 afternoon (the dotted rays and the horizon's band,
[Rain](#rain)), with 17 and 28 steps at `Medium` and `High` instead of 20 and 32, measured in one session before and
after (17:08-17:15, the lower median of two alternated runs, other GPU work on the Mac): the shafts from the ground
0.19, 0.48 and 0.68 ms before, 0.22, 0.53 and 0.74 after at 1080p (0.28, 0.69, 0.94 and 0.31, 0.73, 1.00 at
1206 x 2622), from the air 0.24, 0.87, 1.29 and 0.26, 0.80, 1.25 (0.36, 1.35, 2.03 and 0.41, 1.34, 2.08). The
smoothing pass is about 0.02 ms of it at `Low` and 0.05 ms at `Medium` and `High` at 1080p; the drops with the new
streaks and splashes 0.08, 0.14 and 0.45 ms, as before.

**The snow** (`scenarios/snow_cost.txt`, 2026-11-08 01:03, the same way with the weather's clock stopped: the
Snowfall preset from the ground and the Snow showers preset from the sky view, one shower over the camera; the
rain's drawing off but for the phone defaults): `rain_map`, `rain_shafts`, the drops' range (`rain`: with no rain
near, the copy of the image the flakes are drawn over), `snow` and the HDR pass's growth over snow off (the covered
surfaces); "added" is their sum, ms. The HDR pass alone 0.69 (ground) and 0.46 ms (sky) at 1920 x 1080, 0.85 and
0.72 ms at 1206 x 2622.

| Setting | 1920 x 1080: map, shafts, drops, flakes, HDR | added | 1206 x 2622: map, shafts, drops, flakes, HDR | added |
|---|---|---|---|---|
| Ground, Low | 0.02, 0.20, 0.04, 0.04, 0.06 | 0.35 | 0.02, 0.27, 0.06, 0.04, 0.10 | 0.48 |
| Ground, Medium | 0.02, 0.58, 0.04, 0.07, 0.06 | 0.76 | 0.02, 0.71, 0.06, 0.07, 0.10 | 0.96 |
| Ground, High | 0.02, 0.78, 0.04, 0.11, 0.07 | 1.02 | 0.02, 0.98, 0.06, 0.12, 0.11 | 1.28 |
| Ground, Low without shafts (phone defaults) | 0.02, -, 0.04, 0.04, 0.14 | 0.23 | 0.02, -, 0.07, 0.04, 0.22 | 0.34 |
| Snow showers from the sky view, Low | 0.02, 0.19, 0.04, 0.04, 0.04 | 0.33 | 0.02, 0.30, 0.07, 0.04, 0.08 | 0.51 |
| Snow showers from the sky view, Medium | 0.02, 0.54, 0.04, 0.07, 0.04 | 0.71 | 0.02, 0.94, 0.07, 0.07, 0.08 | 1.18 |
| Snow showers from the sky view, High | 0.02, 0.76, 0.04, 0.11, 0.04 | 0.97 | 0.02, 1.36, 0.07, 0.12, 0.08 | 1.66 |

The snow's shafts cost more than the rain's under a snowfall (they begin nearer, where the flakes end). Their first
version took 2.21 ms at `Medium` and 3.71 at `High` from the ground at 1080p: the step's snow share took the
weather field's uniform block as a function argument, and the shader compilers copied the whole block at every
step; reading it in place took them to 0.58 ms. The flakes cost by their count (0.04 to 0.12 ms) where snow falls
near the camera, nothing where none does (nor the copy of the image). With the shafts' changes of 2026-11-08
afternoon (measured as the rain's above): from the ground 0.20, 0.57 and 0.77 ms before, 0.24, 0.64 and 0.87 after
at 1080p (0.26, 0.70, 0.96 and 0.32, 0.81, 1.10 at 1206 x 2622), the snow showers from the sky view 0.30, 0.93 and
1.34 before, 0.35, 1.03 and 1.48 after at 1206 x 2622: 10 to 15 % more, mostly the smoothing pass.

**The wind** (`scenarios/wind_cost.txt`, 2026-11-08 02:30, the same way with the weather's clock stopped: the
meadow in the windy storm, 79 swaying instances of about 2300 tufts of grass, 12 bushes and 3 trees; the rain and
snow at `Medium`), ms:

| Range | 1920 x 1080 | 1206 x 2622 |
|---|---|---|
| HDR pass, the plants still (no wind) | 1.52 | 1.42 |
| HDR pass, the plants swaying in the gale | 1.52 | 1.46 |
| Drops (`rain`), steady wind / with gusts and eddies | 0.18 / 0.38 | 0.22 / 0.51 |
| Flakes (`snow`), steady wind / with gusts and eddies | 0.09 / 0.14 | 0.10 / 0.14 |
| Drops at `Low` with gusts (phone defaults) | 0.13 | 0.16 |

The sway costs nothing measurable (a run's noise in the shadows range is 0.1 ms). The gusts cost in the drops and
flakes, every instance evaluating the field at its place: 0.2 ms for 24576 drops at 1080p. The eddies' first noise
(three separate value noises per instance) took the drops with gusts to 0.61 ms and the flakes to 0.23; one hash
split into three values took them to 0.44 and 0.15. The lightning costs nothing on the GPU (a branch in the sky)
and 0.001 to 0.002 ms on the CPU for its query. The meadow's first build, one instance per tuft (2131 instances),
cost about 0.2 ms of frame CPU time in every view of the section (mean CPU median over the rain cost's nine
regions 1.17 ms against 0.97 without the meadow); as 64 patches of grass it costs nothing measurable (0.95 ms).

## Demo and tests

The demo's "Weather" section (14; [Engine demo](demo.md)): a plain 20 km wide with hills, towers and a lake seen
from a few hundred metres up; presets (fair weather, sun shower, towering, storm, overcast, cirrus, rain here,
downpour, passing shower, snowfall, thaw, snow showers, windy storm), coverage, type, variation, precipitation,
cirrus, a raining cumulonimbus as a cell, wind speed and direction, gusts, turbulence, change of shape, the
weather's speed, the temperature, the sun (the Rain here and Passing shower presets place it for their picture;
the next preset without a sun of its own puts it back where it was, unless the person has moved it since
2026-11-10: before, a snowfall chosen after the sun shower kept its low sun), Run day and Sunset, the quality (full
size, half size, 2D layer, off),
steps, cloud shadows, the sky cube and its faces per frame, 60 Hz; the rain's and the snow's levels, shafts,
rainbow, lightning and its rate, sound and its volume; views from the air, from the ground, toward the cloud, from
the shelter, over the shelter, in the meadow, toward the mountain and over the clouds (since 0.14.0: a 3.4 km
mountain 13 km from the place, a cone under ridged noise with a snow cap, its summit above the cumulus; the view
over the clouds looks at it from 2.9 km up). On the ground: wet paving with puddles, a pond, a shelter with a
crate under it and one in the open, a dark block that the rain shows against; beside it a meadow of grass, bushes
and trees on the demo's plant surface (`examples/demo/shaders/plants.hlsl`, `quenchWindSway` and
`quenchWindSwayAbout`). The windy storm: a gale of 22 m/s from the west-southwest (about 10.5 m/s at 10 m) with
gusts 0.6 and turbulence 0.4 under a thunderstorm cell over the meadow, its lightning four times as frequent, the
lightning on. The Physics section's wind (a slider and gusts) blows the light balls it drops with `WindDrag`. Its batch
parts: `weather` checks the cell's rain, the distance to it and the cover, the march's
size and the fallback to the layer, with three golden captures per backend (`demo_weather.png`,
`demo_weather_sunset.png`, `demo_weather_layer.png`, which show the shafts since part 2); `rain` checks the rain at
the camera, the streaks and splashes, the cover under the shelter, the wetness, the sound's layers and level, a
passing shower drying and its distant rain, and the rain off, with three captures (`demo_rain.png`: the streaks,
puddles and rings, the dry floor under the shelter; `demo_rain_rainbow.png`: toward the cloud with the rainbow;
`demo_rain_shelter.png`: from under the roof); `snow` checks the snowfall's share, the flakes, the full cover with
no wetness, the shelter's cover and the silence, the cover building over the shelter from bare ground (0.26 after
5 s at 60 times the weather's speed) with the floor under the roof bare, its thaw into wet ground and puddles (cover
0.18, wetness 0.16, standing water 0.04) and the snow showers' shafts, with four captures (`demo_snow.png`: flakes
and the white ground, the shelter's floor bare; `demo_snow_building.png`: from over the shelter, the first patches
on the ground, the roof and the crates; `demo_snow_thaw.png`: patches left on wet paving; `demo_snow_sky.png`:
the snow showers' white curtains); `wind` checks the meadow's plants, the calm's silence, the windy storm's mean
and gusting wind at 10 m and its sound layers, a flash's light and its thunder heard after the sound's delay,
thunder after thunder without clipping with the lightning as frequent as it can be, and the lightning off, with four
captures (`demo_wind_calm.png`: the meadow upright under a low sun; `demo_wind.png` and `demo_wind_gust.png`: the
grass and the crowns bent downwind in a lull and two seconds later, the rain slanting; `demo_wind_flash.png`: five
milliseconds after a flash within 3 km); `physics_wind` checks the wind near the floor (4.8 m/s at a 20 m/s
setting) and three light balls blown 2.7 m downwind in 3 s. Check mode items `weather.clouds`, `weather.rain`,
`weather.snow`, `weather.wind` (in motion), `weather.rain_sound` and `weather.wind_sound` (by ear) are for a
person; the user looked at the section and listened to it on the Mac and the iPhone 17 on 2026-11-08 and reported it
fine.

Tests: `weather.*` (21 cases: the coverage's mean by setting, determinism, drift, evolution, seeds, type and
precipitation, a cell in a clear sky and the distance to it, cells that drift and stay, wind and cloud tops, the
grid against single samples, queries on the job system's threads, a sample's cost; the wetness building and drying,
under a passing shower, and the grid following its focus; rain or snow by the temperature and a cell's own share,
the snow cover building and melting, the distance to rain or to snow; the gusts' and the turbulence's deviations,
the offset against the gusts and the period's seam, lightning only in storms and the same however a span is cut),
also under Node.js and with the sanitizers; `physics.physics_wind_drag`; `audio.weather_audio_gains` (the wind's
layers and the thunder's rule too), `weather_audio_mix` (the layers by the strongest frequency of an offline mix,
the wind's layers, thunder after its delay and the farthest dropped, a game's sound, a hot reload, the bus, silence
and off) and `weather_default_sounds` (the default loops and the thunder: levels, seams, where their energy is); `gpu_device.texture_3d_from_layers` and `cube_faces` on every backend variant (a 3D texture
filled from the layers of a 2D array; a cube's faces drawn with `quench/Cube.hlsli`'s directions and sampled back,
with its mips); on every backend variant `render.renderer_clouds_shadow_the_ground` (off by default changes
nothing; a raining cell's shadow on the ground, 0.024 under it against 0.775 in the sun, in both modes (0.073
until 2026-11-10); the sky
cube's faces; no clouds after `clearWeather`), `renderer_rain_wets_the_open_ground` (open ground 0.521 dry, 0.288
wet; under a roof 0.521 both; the cover 0 in the open and above 0.9 under the roof; the streaks; the puddles' rings
moving; no rain with the path tracer or without a weather), `renderer_rain_shafts_from_afar` (none without
clouds; with them a shaft over 737 of 4096 pixels), `renderer_snow_covers_the_open_ground` (open ground 0.318 bare,
0.875 under snow; under a roof 0.318 both; a material with `snow = 0` bare; flakes over 451 of 4096 pixels; no
streaks where it snows), `renderer_snow_shafts_from_afar` (the mean change by a shaft: rain 6.4, snow 14.6,
snow with only the rain drawn 0.16), `renderer_wind_sways_plants` (a stem upright without a weather and in a calm,
bent downwind either way the wind blows, and bent about its own foot when rooted below each vertex) and
`renderer_lightning_lights_the_storm` (above).

## Later parts

All four parts are built (above); where they differ from their plans is said in [Rain](#rain), [Snow](#snow) and
[Wind](#wind). Footprints in the snow are out of scope unless asked. The user looked at it and listened to it on
the Mac and the iPhone 17 on 2026-11-08 (fine); what waits is the costs on a phone and the iPhone 18 Pro Max
([Limitations](#limitations)).


### Phone budget for the whole stage

Targets for the iPhone 17 at 60 Hz (not measured): the clouds within about 2 ms, rain, splashes and ripples within
about 1 ms, the sky cube's turns within about 0.5 ms, the whole weather within about 4 ms; ten minutes at 60 Hz
without missed intervals with the thermal reaction on.

## Platforms

| Where | What ran |
|---|---|
| Mac, SDL GPU's Metal driver | every test, the demo's batch with its captures |
| Mac, native Metal backend | every test, the demo's batch (captures identical to SDL GPU's), the costs above |
| Mac, Vulkan through MoltenVK | every test with the Khronos validation layer, the demo's batch (captures within a mean of 0.04 of Metal's); needs the engine's SDL patch (`cmake/patches/SdlVulkan3d.cmake`: 3D textures 2D-array compatible only as color targets) |
| iOS Simulator | the test executables (`ios-sim-tests`) |
| WebAssembly under Node.js | `weather.*` (the headless module, the snow's and the wind's cases too), `audio.weather_audio_*` and `physics.physics_wind_drag` |
| iPhone 17 | the demo's Weather section by hand (the user, 2026-11-08, the demo build of `b91aff0`): looked at in motion and listened to, "yes, everything is fine"; no tests, no costs measured |
| iPhone 18 Pro Max | not run |

## Limitations

- Looked at and listened to once, as a whole: the user looked at the clouds, the rain, the snow and the wind in
  motion and listened to the rain, the wind and the thunder on the Mac and on the iPhone 17 on 2026-11-08 ("yes,
  everything is fine"), a report on the section as a whole, not item by item (check mode items `weather.clouds`,
  `weather.rain`, `weather.snow`, `weather.wind`, `weather.rain_sound`, `weather.wind_sound`); the captures were
  looked at still, the sound measured. The Physics section's wind was not named in the report. A later report
  (2026-11-08 14:39, the Mac, in motion: the rain unrealistic, a rippling hatch on the clouds while the view moves,
  dotted sun shafts and a hard dotted band at the horizon, an ImGui ID conflict in the panel) was fixed the same
  day (the streaks, the splashes, the clouds' accumulation, the shafts' sampling and smoothing above); the fixes
  were checked in offscreen captures, still and over runs of moving frames, not yet looked at by the user. From
  afar a snow shower's shaft still reads as a band with a flat top (its column has vertical sides and ends at the
  flat cloud base), and in a dark storm the streaks are hard to see, as real rain is.
- The wind: the plants sway in their vertex shader only (motion vectors, acceleration structures and rays see them
  upright); no slowdowns behind terrain or buildings; bolts only under the storm deck, no flash in the sky cube; a flash
  that starts beyond 20 km from another can still fall on the same moment; thunder is
  one sound per flash, not echoes from the terrain; `WindDrag` has no torque, lift or shelter.
- The traced effects see an overcast amount, not the clouds (above); the probe grid does not pick up single clouds.
- Cloud shadows are a 24 km map on one plane (`cloudShadowHeight`, 0 by default): a surface far above or below it
  reads the shadow of the column its sun ray crosses at that height, so ground at very different heights (a valley
  and a mountain top, isles at several heights) shares one plane; since 0.14.0 the map also holds one mean height
  and deviation of each column's clouds, by which a surface above them is left in the sun (two decks over each
  other count as one thick one); over the outer twentieth of the map and beyond
  it (since 2026-11-08) a point takes the share of the sun the cover around the camera lets through (the shafts:
  the cover over the step), not the shadow of its clouds.
- The storm's bases are somewhat smooth and sheet-like. Inside a storm's rain (the Storm preset from the air) the
  view is an even veil of heavy rain with its streaks, about a kilometre of visibility, without curtains or gaps at
  that range, a middle grey since 2026-11-10 (the veil and the bases above it take the same light, a tenth of the
  light above the storm).
- The clouds as they are since 2026-12-27 were looked at in offscreen stills of ten skies by day, at dusk and at night,
  from the sea, from the air, from within and from above, beside photographs of real skies, and in series of frames from
  a moving plane, on the Mac's native Metal backend. Nobody has seen them on a phone. A view from inside a cloud is an
  even pale veil. The shafts of the 2D layer's clouds look like smoky blobs more than rain.
- Clouds end at 92 km of path and thin out over the outer eighth of the weather map's half width, so a tower beyond
  that is missing. A camera above the cloud base (since 2026-11-08): its
  light counts only the clouds above it (`Weather::coverAbove`) and the volumetric clouds below the horizon are
  drawn (a sea of clouds under the camera); the 2D layer is still drawn only above the horizon. The clouds' shadow
  map lies on the plane y = 0 unless the game sets `cloudShadowHeight` (since 2026-11-08); since 0.14.0 a surface
  above the clouds is in the sun whatever the plane, and the 2D layer is drawn over the ground from above.
- Clouds in front of the scene (0.14.0): one mean distance and deviation per ray, so two clouds on a ray with a
  surface between them are split by that estimate, not exactly (above); at the march's size, so a ridge inside a
  cloud has a soft edge; the traced effects, the sky cube and the path tracer do not know of it. Over the 2D layer
  smoke and fireworks seen from the ground are not hidden. Looked at in still offscreen captures only (the demo's mountain on the Mac: native
  Metal; one view on SDL GPU's Metal driver and on Vulkan through MoltenVK with their validation layers), never in
  motion: how the clouds' edge on a ridge behaves while the camera moves, nobody has seen.
- Phone costs are estimates from the Mac; the phone defaults wait for a measured run on the iPhone 17.
- The rain: no roofs beyond 64 m of the camera (the occlusion map's reach: farther surfaces count as open) and
  nothing above 100 m over the camera counts as a roof; the wetness grid covers 1 km around its focus (beyond it an
  estimate without the rain's history); wetness knows no roofs (`Weather::wetness` is open ground; the renderer
  applies the occlusion map, a game asks its own physics); the cover is the camera's only (`RenderStats::rainCover`),
  a few frames late. The streaks do not refract the scene behind them (they only take little from what is much brighter
  than they are). The lamps' light on the drops and the flakes has no shadows, area lights do not light them, and
  a lamp under a sea lights them through a flat sea at its rest level (its light is not bent at the surface, and on
  high waves the share of the way in the water is off by the waves' height). The ripples are rings of a procedural rain,
  not a simulation; no drips from roofs, no runoff, no wet footprints. Ray hits do not wet their
  surfaces (traced reflections and the probe grid see them dry, in the sun that the rain over a sea leaves), the streaks
  are not in any reflection, and the path tracer's frame has no rain.
- The snow: the cover is the weather's open ground, as the wetness is, a whitening of the surface, not geometry (no
  depth, no drifts against walls, no footprints); beyond 64 m of the camera floors under roofs whiten too (the
  occlusion map's reach); the occlusion map looks at most 17 degrees off the vertical, so slanted snow reaches less
  far under the edges of roofs than it would; the grid melts by the temperature at y = 0 and its estimate after
  `setTime` assumes the present temperature held. Ray hits and the path tracer see no snow (as with the rain).
  Sleet is a mix of the rain's and the snow's drawing, not a particle of its own. A sunbeam through a gap in the
  clouds shows in the snow's shafts as a bright line.
- The sound: one set of layers for the listener, not per surface (leaves, puddles, metal); the defaults are
  procedural noise, measured, and listened to by the user on the Mac and the iPhone 17 (2026-11-08: fine).
