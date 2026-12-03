# Water

Stage 16 of the [Roadmap](roadmap.md) (requested by the user on 2026-12-03, after pictures of water in a large
open-world game: a clear turquoise shallow with the seabed showing through, a coast from the air with the colours of
its shoals, an open sea with whitecaps). Part 1 of it is built: a sea whose waves follow the wind, drawn to the
horizon, coloured by its depth and by what is under it, with the sun's glitter and the foam of breaking crests, and
the same surface on the CPU for what floats on it. `quench_water` is headless (the sea state, its waves, where the
surface is at a time); `quench_render` evaluates the waves on the GPU every frame and draws the surface. Written
for the engine, not moved from a game. The scene's point and spot lights light it too: a lamp under the water makes
the water around it glow in its own colour. It ran on the Mac only (SDL GPU's Metal driver, the native Metal backend
and Vulkan through MoltenVK, offscreen), in the iOS Simulator's tests and in headless Chrome on the Mac, the headless
part also as WebAssembly under Node.js ([Platforms](#platforms)); nobody has looked at it in motion on a screen, and
it has not run on a phone or on Windows. What it does not do yet is under [Limitations](#limitations). All
documentation: [index](README.md).

## Use

```cpp
#include <quench/render/Renderer.h>
#include <quench/render/Scene.h>
#include <quench/water/Water.h>

using namespace quench;

// A sea at y = 0 in a fresh breeze from the west, with a swell from the south-west.
water::WaterDesc sea;
sea.level = 0.0f;
sea.sea.windSpeed = 9.0f;                       // m/s
sea.sea.windDirection = {1.0f, 0.0f};           // the way the air moves (world xz)
sea.sea.swellHeight = 0.6f;                     // m, significant
sea.sea.swellPeriod = 11.0f;                    // s
sea.sea.swellDirection = glm::normalize(glm::vec2(1.0f, -0.6f));
scene.setWater(sea);                            // drawn from the next frame on (RenderSettings::water)

// Every frame: View::time is the waves' clock.
renderer.render(scene, {.view = view, .fovY = fov, .time = gameTime}, commands, target);

// Where the surface is, for a boat: the same sea state, the same time.
water::Waves waves(sea.sea, {.cascades = 2, .resolution = 64}); // once per sea state
water::Surface surface;
surface.evaluate(waves, gameTime);                              // once per frame or fixed step
const float y = sea.level + surface.height({boat.x, boat.z});
const glm::vec3 n = surface.normal({boat.x, boat.z});
```

`quench_water` is linked with `quench_render`, so a game that renders needs no new target. Nothing else is needed:
no asset, no texture.

## The sea state

`water::SeaState` says what the wind has made of the sea; the waves are a pure function of it and the time.

| Field | Meaning |
|---|---|
| `windSpeed`, `windDirection` | the wind 10 m above the water (m/s) and the way it blows; 0: no wind sea |
| `fetch` | how far the wind has blown over open water (m, default 150 km): a short fetch gives short, steep waves |
| `depth` | the water's depth for the waves (m): shallow water slows the long waves and takes them out. One number for the whole sea |
| `alignment` | 0..1: 0 a wind sea's short crests in many directions, toward 1 long crests lined up with the wind |
| `swellHeight`, `swellPeriod`, `swellDirection` | long, even waves from a storm elsewhere on top of the wind sea (significant height in m; 0: none) |
| `choppiness` | the water's horizontal motion toward the crests, which makes them sharp (1: as the theory has it; above about 1.2 steep waves fold over themselves) |
| `amplitude` | scales every wave's height |
| `seed` | the waves' phases |

The wind sea is a JONSWAP spectrum with the TMA correction for the depth and Hasselmann's directional spreading, as
Horvath's survey gives them ("Empirical directional wave spectra for computer graphics", 2015); the swell a narrow
peak of its own (JONSWAP's shape with a peak enhancement of 8, in a narrow fan of directions). The peak never falls below the fully developed sea's for the wind (Pierson and Moskowitz),
but its enhancement stays JONSWAP's 3.3 there, so a long fetch gives waves about a third higher than a fully
developed sea's: 1.2 m significant height at 6.5 m/s with a 0.3 m swell (the demo's Breeze), where the Pierson and
Moskowitz height for the wind alone is 0.9 m.

`WaterLook` says what the water does to the light that enters it: `absorption` and `scattering` per colour (1/m; the
defaults are clear sea water, where red goes within a few metres and blue last), and the foam (`foam`: how much,
`foamDecay`, `foamColor`). `WaterDesc` is the two with the water's `level`.

A change of the sea state makes the waves anew (see [Cost](#cost)): a game changes it in steps, as the weather turns,
not every frame.

## The waves

The field is a sum of plane waves in four cascades: square patches that repeat over the plane, each 4.87 times
shorter than the one before. A cascade holds the waves of which at least six fit into its patch and fewer than six
into the next one, so no wave is counted twice and the patches' repetition does not line up. The first patch is ten
of the wind sea's dominant waves long, or four of the swell's where that is longer (between 250 m and 6 km); its
few longest modes take the mean of the spectrum over their cell, so a swell much longer than the wind sea keeps its
height (1.501 m sampled for 1.500 m asked). Every frequency is a whole multiple of 2 pi / 1024 s (Tessendorf's
trick): the clock wraps after `water::kPeriod` and the waves repeat without a jump, and a `float` holds the time.

`water::Waves` holds the cascades' spectra for a sea state: `significantHeight()` (what its modes add up to),
`spectrumHeight()` (the spectrum's own integral), the wind sea's `peakLength()` and `peakPeriod()`, the patches'
lengths, and the slopes a renderer needs for the waves it cannot show: `unresolvedSlopes(cascade, mip)` (the mean
square slope of the modes shorter than two texels of a mip level) and `subgridSlopes()` (of the spectrum beyond the
last cascade). The modes and their motion are shared with the shaders in `shaders/quench/WaterField.h`, so the CPU
and the GPU evaluate the same field.

`water::Surface::evaluate(waves, time, cascades, resolution)` transforms the first cascades on the CPU (an inverse
FFT of four fields per cascade) and answers:

- `height(position)`: the surface above a world xz position. The waves move the water sideways too, so this looks
  for the water point that is above the position now (`restPosition`);
- `normal(position)`;
- `displacement(rest)`: where the water point that rests at a place is now.

Two cascades of 64 modes hold every wave longer than about a fiftieth of the first patch: what moves a boat. The
shorter waves the renderer draws are left out of it. There is no velocity query yet.

## In the frame

With `RenderSettings::water` (on by default at `Water::Medium`; nothing happens in a scene without water):

1. **The waves** (the timed range `water_waves`), outside the passes: where the device has compute shaders, one
   compute pass turns the spectrum into the fields at the frame's time and `2 log2(modes)` passes transform them
   (a radix-2 inverse FFT between two storage buffers, rows then columns); else `water::Surface` evaluates them on
   the CPU with 64 modes at most and uploads them. One render pass per cascade then writes three array textures
   with mips: the displacement, its derivatives, and the fold of the surface with the mark it leaves.
2. **The surface** (the range `water`, inside `hdr`): after the opaque surfaces and the sky, the HDR pass is cut (as for the
   clouds in front of the scene), the image and the depth are copied, and the surface is drawn with depth test and
   write, reading the copies. Transparent surfaces, the clouds over the scene, TAA and the particles come after it
   and see the water.

**The surface's grid.** Ten square rings around the camera, each with cells twice the size of the one inside it and
snapped to its own grid, then a skirt to the horizon. Toward its rim a ring's vertices move onto the next ring's
grid, so there are no cracks and nothing pops as the camera moves. From high up the fine rings are left out. A
vertex takes the displacement filtered to its spacing.

**The light.** Per pixel:

- the normal from the cascades' derivative textures (anisotropic filtering; the mips hide the waves a pixel does
  not resolve), and those waves' mean square slope as the roughness of what is drawn there (GGX), from
  `Waves::unresolvedSlopes`;
- the sun's glitter with that roughness, under the scene's shadow maps and the clouds' shadow;
- the sky's reflection (the sky cube with its clouds where there is one) with the mean Fresnel reflectance of a
  surface that rough (the fit of Bruneton, Neyret and Holzschuch, "Real-time realistic ocean lighting using seamless
  transitions from geometry to BRDF", 2010): a rough sea reflects much less at the horizon than a mirror would. Of
  the waves a pixel does not resolve the viewer sees more of the slopes that face them, so the reflection is taken
  from higher up than a mirror's would be;
- what is behind the water, from the copy of the image at a place moved against the surface's slope, dimmed per
  colour by the path through the water (to the bed along the sun's refracted direction and back along the view),
  and the water's own scattered light: turquoise over pale sand, blue where no bed shows;
- the sun through a crest between it and the viewer;
- the scene's point and spot lights (the frame's local lights and the screen tiles they reach, as the surfaces have
  them; since the afternoon of 2026-12-03). On the surface, for a light on its outer side: a glint with the same
  roughness, and its light on the foam. In the water: **the light the water scatters toward the viewer** along the
  line to what is behind it, so a lamp under the water glows in the water's colour for some metres around it (green
  in a coastal sea, whose water takes the red and some of the blue; bluer and wider in clear water, which takes
  less of the light on its way), and a lamp over the water lights the water under it. A point's light falls with the square of the
  distance, so the part of the line inside the light's range is sampled at five places at equal angles as seen from
  the light (equi-angular sampling: Kulla and Fajardo, "Importance sampling techniques for path tracing in
  participating media", 2012), where the samples weigh the same and the picture has no noise; the water takes its
  share on the way from the lamp (for a lamp over the water: on the part of the way under the level) and on the way
  to the surface. `WaterLook::scattering` is taken as what a metre of water sends back, spread over the back
  hemisphere. Foam over water that glows is lit from below. No shadows, no area lights
  ([Limitations](#limitations));
- the foam: where the surface is folded (the Jacobian of the horizontal motion) a mark is kept in the third texture
  and recovers over time (`WaterLook::foamDecay`), drawn as a lace of bubbles that travels with the water, with
  paler, aerated water around it; where a pixel no longer resolves the breaking waves, the share of the sea they
  whiten on average;
- a soft edge over the first centimetres of depth at a shore, and the scene's fog.

Nothing here is taken from a texture file: the foam's lace and the bubbles are procedural.

## Quality levels and fallbacks

| `RenderSettings::water` | Modes per side of a cascade | Cells per side of a ring | The nearest cells |
|---|---|---|---|
| `Low` | 64 | 64 | 0.5 m |
| `Medium` (the default) | 128 | 128 | 0.25 m |
| `High` | 256 | 256 | 0.125 m |

The levels change how short the shortest waves in the textures are; the roughness of the rest keeps the light the
same on average. The foam follows the folds the textures show, so a lower level has somewhat less of it.

By device (`gpu::Caps`, `RendererEffects::water` and `waterCompute`, each fallback logged once):

- no compute shaders, or `RenderSettings::waterCompute` off: the waves on the CPU, 64 modes per side at most;
- no depth texture to sample, no 16-bit float texture arrays or R32Float target to render to, or a pipeline that
  failed: no water;
- in the path tracer's frame: no water.

`RenderStats` has what was drawn: `water`, `waterCompute`, `waterModes`, `waterRings`, `waterTriangles`,
`waterHeight` (the significant wave height, m) and `waterLights` (the frame's point and spot lights, which light the
water where they reach).

## Cost

2026-12-03, the M4 Pro, offscreen on the native Metal backend at 1920 x 1080 (`examples/demo/scenarios/water_cost.txt`:
the demo's Water section with its clouds off, 3 s per setting after 1 s to settle, two runs; GPU busy time p50 in ms,
`water_waves`: the spectrum, the transform and the cascades' textures with their mips; `water`: the copies of the
image and the depth and the surface's draw, a part of `hdr`).

| Setting | Triangles | `water_waves` | `water` | The whole frame (`game`) with it, without it |
|---|---|---|---|---|
| The lagoon in a breeze, `Low` | 65,736 | 0.92 to 1.03 | 0.87 | 3.5 to 3.6, 2.33 |
| `Medium` | 258,504 | 1.22 to 1.38 | 1.18 | 4.0 to 4.1 |
| `High` | 1,024,968 | 3.65 to 3.68 | 2.19 | 7.4 |
| `Low`, the waves on the CPU | 65,736 | 0.49 | 0.87 | 3.2 |
| `Medium`, the waves on the CPU (64 modes) | 258,504 | 0.49 | 1.05 | 3.3 |
| The open sea in a fresh wind, `Low` | 65,736 | 0.45 | 0.78 | 2.5, 1.55 |
| `Medium` | 258,504 | 0.64 to 0.81 | 0.98 | 2.8 to 2.9 |
| `High` | 1,024,968 | 3.04 to 3.07 | 1.95 | 6.2 |

`Medium` adds about 1.3 to 1.8 ms of GPU time to a 1080p frame there, `High` about 4.6 to 5.0 ms (a million
triangles, and four cascades of 256 x 256 modes transformed in 16 compute passes). The frame's CPU time p50
rises from 1.18 ms without the water to 1.63 to 1.73 ms at `Low`, 1.72 to 1.73 at `Medium` and 2.03 at `High`, and to
1.89 to 1.93 ms with the waves on the CPU; the demo's own `water::Surface::evaluate` for its boat and buoys is in
every one of these. Offscreen frames are not presented and the GPU's clock is not held up by a display, so these
are costs of the work, not frame rates. Not run in a window, on a phone, on SDL GPU's backends (no GPU timing
there) or anywhere but this Mac. The ranges of both runs: [Performance](performance.md#water).

The local lights on the water (15:35, the same scenario and runs: the pier at night in a breeze, the section's 13
lamps off and on, 12 of them in the frame, their reaches of 10 to 45 m over most of the water in view): `water`
takes 1.09 to 1.11 ms without the lamps and 2.69 ms with them at `Medium`, 2.10 to 2.12 and 3.86 to 3.87 ms at
`High`, so 1.6 to 1.8 ms for 12 lamps there; `hdr`, which also has their light on the pier and the boat, goes from
2.3 to 4.5 ms and from 3.1 to 5.4 ms. The time from one frame to the next in these unpaced runs goes from 3.0 to
5.2 ms at `Medium` and from 4.0 to 6.4 to 6.5 ms at `High`. A frame without local lights costs what it did (`water`
within 0.03 ms of the morning's table: the loop is skipped). The cost grows with the lights in a pixel's tile (5
samples each); nothing bounds it but the frame's 64 lights.

On the CPU (`water.water_costs`, Release, one thread of the M4 Pro, three runs): making the `Waves` of a sea state
takes 11 to 17 ms for 4 cascades of 256 modes and 2.7 to 4.0 ms for 2 of 64; `Surface::evaluate` of 2 cascades of
64 modes takes 0.30 to 0.38 ms. The renderer makes the waves of its level when the sea state changes (on the thread
that renders), so a sea state that changes every frame costs that every frame.

## Demo and tests

The demo's **Water** section (`examples/demo/sections/WaterSection.cpp`, section 20, id `water`): a sandy island with
a lagoon, a reef and rocks around it, a pier, a boat and three buoys that ride the waves (`water::Surface`, two
cascades of 64 modes, four points under each), and a lighthouse, all procedural. Sea presets Calm (3 m/s), Breeze
(6.5), Fresh wind (11), Gale (17) and Storm (28, with a swell of 4.5 m: waves about 8 m high), each with a swell;
looks Clear, Coastal and Silty; views Over the lagoon, On
the beach, From the air, At the pier, Open sea and Into the sun; sliders for the wind, the swell, the choppiness,
the alignment, the murk, the foam and the sun; Hold the waves; the quality level and the waves on the GPU or the
CPU. Weather over the sea (since the afternoon of 2026-12-03): Fair (the default), Clear, Cloudy, Overcast, Rain,
Thunderstorm and Snow, presets of the section's `weather::Weather` (cover, cloud type, precipitation, temperature,
gusts, lightning) with the engine's rain or snow drawn at the water's quality level and the lightning's light in the
storm. The sky's reflection, the dimmed sun and the grey light under a cover come from the frame as for any scene;
the rain and the snow fall through the air and on the island (wet sand, a snow cover), but the water itself does
not know them: no rings, no flakes lying on it (part 2). **Night** puts the moon where the sun's sliders point
(the scene's sun with a moon's dim, bluish light and a pale disc, over the daylight palette of a sun far under the
horizon). **Lamps** lights 13 lamps, each a point or spot light with a glowing bulb: low lanterns on three of the
pier's posts, three lamps on the bed beside the pier and four out in the lagoon, and on the boat a lantern on the
cabin's roof, a spot that shines ahead over the bow and a lamp that hangs 1.4 m under the keel; those under the
water make it glow. **Follow the boat** keeps the camera's target on the boat as it rides the waves, and a script
can take the boat out to sea (`boat_x`, `boat_z`, `boat_yaw`): it is placed where it is told every frame, it does
not sail by itself and leaves no wake. `set view|sea|look|sky|quality|compute|clouds|freeze|clock|sun_elevation|`
`sun_azimuth|night|lamps|follow|boat_x|boat_z|boat_yaw|wind|wind_from|swell|swell_period|swell_from|choppiness|`
`alignment|murk|foam`; values `water`, `water_compute`, `water_modes`, `water_rings`, `water_triangles`,
`wave_height`, `significant_height`, `peak_period`, `wind`, `boat_height`, `boat_tilt`, `boat_x`, `boat_z`,
`buoy_height`, `clock`, `still_frames`, `view`, `sky`, `rain`, `snow`, `coverage`, `next_flash` (seconds to the next
flash within 8 km, -1: none), `night`, `lamps`, `lights` and `water_lights` (the frame's lights, and those of them
that light the water).

Its part of the batches (`examples/demo/scenarios/water.txt`, ctest `demo_water_<backend>`): 44 checks (the level, the
modes of each level, the rings and triangles, the wave heights, the boat and a buoy near the level, the waves on the
CPU, off, the rain, the snow and the storm's lightning of the weather presets, the lamps that light the water at
night, the Storm sea's height and the boat placed in it) and two captures, `demo_water.png` (the
lagoon in a breeze) and `demo_water_sea.png` (the open sea in a fresh wind). The waves are a function of the section's
clock, which the script sets; before each capture it holds the waves, sets the clock once more, cuts to the view and
waits 48 frames, because a `wait` in seconds ends a frame sooner or later depending on the time the run has behind it.
The captures are identical on SDL GPU's Metal driver and the native Metal backend and within one level on Vulkan
through MoltenVK (2026-12-03), and the same within 0.03 levels on average after 100 s of another section or an earlier
visit of this one.

Tests:

- `water.*` (`tests/water/WaterTests.cpp`, 9 cases, headless, also under Node.js): the sampled waves' significant
  height against the spectrum's integral (2.686 m for 2.680 m), a calm sea and a swell alone (1.501 m for 1.500 m),
  the same waves for the same seed and after one period, the two long cascades alone as the long waves, waves
  travelling downwind (a correlation of 0.97 a moment later downwind against 0.19 upwind), sharper crests with the
  choppiness, the queries on the moved surface (the normal within 0.8 degrees of the height's slope), the
  unresolved slopes per mip level, and the costs below.
- `render.renderer_water_*`, `render.effects_water_falls_back` (`tests/render/WaterRenderTests.cpp`): the waves
  evaluated on the GPU and on the CPU give the same picture (0.000 levels apart on average, no pixel of 9216 more
  than 12 apart); a pale bed under 0.5 m of calm water is turquoise and under 8 m blue (186 186 186 bare,
  157 181 183 and 6 113 161); a box above the water is not bent into it (none of its 786 pixels changed, no red in
  2208 water pixels); a lamp 2 m under a calm coastal sea with nothing else in the picture makes the water glow
  green (25 122 100 of 255 at 1.2 m beside it, 10 61 49 at 2.2 m, 6 35 28 at 3.2 m; 0 0 0 with the lamp off), and
  the same lamp 2 m over the water lights the water under it less (16 46 37); the fallbacks by device. The same
  numbers on SDL GPU's Metal driver and the native Metal
  backend (both with the Metal validation layer) and on Vulkan through MoltenVK with the Khronos validation layer
  (`render_metal_native.*`, `render_vulkan.*`; 2026-12-03).
- A check mode item for a person, `water.motion` ("The sea in motion"): the waves, the colours, the foam and the
  floating things in motion, which captures do not show.

## Platforms

- **macOS**: run offscreen on the M4 Pro on SDL GPU's Metal driver, the native Metal backend and Vulkan through
  MoltenVK, a translation layer over Metal (the demo's part with its captures and the render tests on all three).
  Nobody has looked at it in a window.
- **Under Node.js** (`wasm-node`): the headless `quench_water` tests.
- **The iOS Simulator** (2026-12-03): the `quench_water` tests and the five water render cases (the lamp's glow
  among them), on SDL GPU's Metal driver and on the native Metal backend there. Not on an iPhone.
- **The web** (2026-12-03, `tools/check.sh step web`): in headless Chrome on the Mac (WebGPU over Metal) the demo's
  batch runs the water part (the lamps at night included) with the waves by compute and from the CPU; its two
  captures are within the thresholds
  of the Mac's Metal golden images (0.026 and 0.064 levels on average, no pixel more than 11 apart). No other
  browser, system or phone; nobody has looked at the page.
- **An iPhone, Windows**: not built or run with the water (its DXIL output has not been built). A phone's cost is
  unknown; the demo starts phones at `Water::Low` with the clouds off, a guess.

## Limitations

Part 1 is the open sea's surface and its light. Not built yet (parts 2 to 4 of the [Roadmap](roadmap.md)):

- **The waves do not know the shore.** They run at full height through a beach and through rocks; nothing breaks
  on a shore, and there is no shore foam. One depth for the whole sea.
- **The water reflects the sky only**, not the scene: an island, a boat or a pier has no mirror image.
- **No wakes, no splashes**, and nothing that floats disturbs the water. Buoyancy is a game's own code on
  `water::Surface` (the demo places its boat by four heights); `quench_physics` has nothing for it yet.
- **No view from under water**: a camera below the surface sees it from the wrong side.
- **A sea only**: endless in x and z at one level; no lakes with a shore of their own, no rivers, no flow.
- **No caustics** on the bed.
- **Not in ray tracing**: the water is in no acceleration structure, so traced reflections, shadows and indirect
  light do not see it, and where the sun's shadows are traced the water itself is unshadowed. None in the path
  tracer's frame.
- **The weather does not touch it**: no rain rings, no gusts on the surface. A game copies the weather's wind into
  the sea state itself.
- **Local lights without shadows, and point and spot lights only**: a hull does not shadow a lamp's glow or glint;
  area lights and directional lights other than the sun do not light the water. A lamp's light on the bed is the
  opaque pass's, drawn before the water and without it, and is then dimmed like the sun's (through all the water
  above the bed), so a lamp close to the bed lights it too little. A lamp's light is not bent at the surface, and
  its glow in the water does not show in what the water reflects.

Known weaknesses of what is built:

- **Nobody has seen it in motion on a screen.** Stills and offscreen recordings were looked at; shimmer, the
  foam's life and the repetition of the patches in motion are a person's to judge.
- **Into a low sun the look is not tuned**: the glitter saturates into a white field, and foam lit by a low sun
  turns brown against it.
- **A change of the sea state is a hitch**: the waves are made anew on the calling thread (see [Cost](#cost)), and
  the surface jumps to the new sea instead of growing into it.
- **The foam depends on the quality level** (the folds the textures show) and on its own history: after a jump of
  the clock by more than a second the marks start anew.
- **A long fetch overshoots a fully developed sea** by about a third in height (above).
- **Every frame generates the mips** of the three array textures, whether the camera needs them or not.
- **The surface has no motion vectors of its own**: TAA and temporal upscaling reproject it as if it stood still.
- **The first patch repeats**: from high up, its period (hundreds of metres to kilometres) can show in the swell.
