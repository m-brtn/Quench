# Water

Stage 16 of the [Roadmap](roadmap.md) (requested by the user on 2026-12-03, after pictures of water in a large
open-world game: a clear turquoise shallow with the seabed showing through, a coast from the air with the colours of
its shoals, an open sea with whitecaps). Parts 1 to 3 of it and most of part 4 are built: a sea whose waves follow
the wind, drawn to the horizon, coloured by its depth and by what is under it, with the sun's glitter and the foam
of breaking crests, and the same surface on the CPU for what floats on it (part 1); shores where the waves fade
and surf washes up, the scene mirrored in the water, the rain's rings and the wind's gusts on it (part 2); wakes
behind moving bodies and buoyancy for the bodies a game floats (part 3); caustics on the bed, the view from under
the surface and a water with an end, a pond or a lake (part 4). Rivers, more than one water in a scene and the water
in the ray tracing structures are not built ([Limitations](#limitations)). `quench_water` is headless (the sea
state, its waves, where the surface is at a time); `quench_render` evaluates the waves on the GPU every frame and
draws the surface; `quench_physics` has the buoyancy. Written for the engine, not moved from a game. The scene's
point and spot lights light it too: a lamp under the water makes the water around it glow in its own colour. It
ran on the Mac only (SDL GPU's Metal driver, the native Metal backend and Vulkan through MoltenVK, offscreen), in
the iOS Simulator's tests and in headless Chrome on the Mac, the headless parts also as WebAssembly under Node.js
([Platforms](#platforms)); nobody has looked at it in motion on a screen, and it has not run on a phone or on
Windows. What it does not do yet is under [Limitations](#limitations). All documentation: [index](README.md).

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

// A shore: the ground under the water is its bed. The waves fade over its shallows and surf washes up it.
scene.addInstance({.mesh = island, .material = sand, .transform = place, .waterBed = true});

// A wake behind a hull: every frame, where the hull is, where it heads and how fast it goes through the water.
const render::WakeId wake = scene.addWake({.halfLength = 2.4f, .halfWidth = 0.8f, .draft = 0.25f});
scene.setWake(wake, hullPosition, hullForwardXz, speed);

// A pond instead of a sea: the water only inside a rectangle, a basin whose wind raises its own waves over it.
sea.centre = {40.0f, -10.0f};
sea.halfExtent = {25.0f, 12.0f};
sea.wallReflection = 0.9f; // upright walls send most of the waves back (0, the default: banks that take them)
sea.lee = 1.5f;            // the wind comes down to the water 1.5 m past the edge it crosses
```

What floats by the physics is under [Buoyancy](#buoyancy).

`quench_water` is linked with `quench_render`, so a game that renders needs no new target. Nothing else is needed:
no asset, no texture.

## The sea state

`water::SeaState` says what the wind has made of the sea; the waves are a pure function of it and the time.

| Field | Meaning |
|---|---|
| `windSpeed`, `windDirection` | the wind 10 m above the water (m/s) and the way it blows; 0: no wind sea |
| `fetch` | distance the wind has travelled over open water in metres (default 150 km, minimum 1 m). Use the distance across the basin in the wind direction for a pool. |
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

Hasselmann's exponent for the spreading above the peak falls with the sea's inverse age, the wind's speed over the
peak waves' (`U omega_p / g`: 0.86 for a developed sea, up to about 1.8 for the demo's seas). For a basin's young
chop it is about 25, where the exponent spreads every wave a little shorter than the peak's over every direction,
an even grain without crests; the inverse age in it is held at 2.5 (`kYoungestSea` in `src/water/Waves.cpp`, since
2026-12-09), so a young sea's short waves keep a direction (young seas are, if anything, narrower: Donelan, Hamilton
and Hui 1985). Seas older than that are unchanged. A young sea's peak is also sharper: its enhancement is
`1.7 + 6 log10(U omega_p / g)` (the same paper), JONSWAP's 3.3 up to an inverse age of 1.85 and at most 5.9
(`kYoungestGamma`), which a basin's chop has, so its dominant waves stand out of the shorter ones as crests; with
the same Phillips constant it is also about a sixth higher (Serein Baths' pool at 13.5 m/s: 2.2 cm, 1.9 with 3.3).

`WaterLook` says what the water does to the light that enters it: `absorption` and `scattering` per colour (1/m; the
defaults are clear sea water, where red goes within a few metres and blue last), and the foam (`foam`: how much,
`foamDecay`, `foamColor`, `whitecaps`). `WaterDesc` is the two with the water's `level`.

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
   compute pass turns the spectrum into the fields at the frame's time and two passes transform the rows and columns.
   Each workgroup completes one radix-2 inverse FFT in shared memory. Without compute shaders `water::Surface` evaluates them on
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
  and the water's own scattered light: turquoise over pale sand, blue where no bed shows (a water with an end
  follows the line of sight bent at the surface down to its floor instead: [Seen to the floor](#seen-to-the-floor));
- the sun through a crest between it and the viewer;
- the scene's point and spot lights (the frame's local lights and the screen tiles they reach, as the surfaces have
  them; since the afternoon of 2026-12-03). On the surface, for a light on its outer side: a glint with the same
  roughness, and its light on the foam. A lamp that shows as its image (`LightDesc::highlightRange`; since
  2026-12-10) has the glint of its glowing sphere instead, as far as the image reaches, and the reflection of the
  scene passes the lamp's globe, which a pool's chop broke into dots (`docs/render.md`, "Lamps' images in smooth
  surfaces", "On the water"). In the water: **the light the water scatters toward the viewer** along the
  line to what is behind it, so a lamp under the water glows in the water's colour for some metres around it (green
  in a coastal sea, whose water takes the red and some of the blue; bluer and wider in clear water, which takes
  less of the light on its way), and a lamp over the water lights the water under it. A point's light falls with the square of the
  distance, so the part of the line inside the light's range is sampled at five places at equal angles as seen from
  the light (equi-angular sampling: Kulla and Fajardo, "Importance sampling techniques for path tracing in
  participating media", 2012), where the samples weigh the same and the picture has no noise; the water takes its
  share on the way from the lamp and on the way to the surface. The share of the lamp's way that is in the water is
  taken with the surface's height where the line enters the water: all of it for a lamp under that height, else the
  part under it. (Until the evening of 2026-12-03 it was taken with the water's rest level: in a storm, where a boat
  and the lamp under its keel ride metres over that level on a crest, the glow was cut into steps along the waves'
  level lines, one per sample.) `WaterLook::scattering` is taken as what a metre of water sends back, spread over the back
  hemisphere. Foam over water that glows is lit from below; a lamp's light on the foam from outside is wrapped as
  the sun's is, the wrapped part fading out toward the surface's plane (no step where a lamp passes under that
  plane). No shadows, no area lights
  ([Limitations](#limitations));
- the foam: where the surface is folded (the Jacobian of the horizontal motion) a mark is kept in the third texture
  and recovers over time (`WaterLook::foamDecay`), drawn as foam that travels with the water, with paler, aerated
  water around it; where a pixel no longer resolves the breaking waves, the share of the sea they whiten on
  average. How foam of a cover lies on the water (the whitecaps', the surf's, a wake's, what a wash leaves): closed
  where the cover is full; as it thins, round bubbles of unlike sizes open in it, large ones (about 0.6 m) with a
  froth of small ones (about 0.13 m) and, from close by, pinholes, their rims bent out of round, and where two
  bubbles overlap the foam between them is gone. What is left are soft flakes and torn, bent strands, in patches a
  metre and more across, that fade before they go. (Until 2026-12-03 it was the walls between the cells of
  scattered points: a net of thin straight lines, which the user found to look like cracked ice.);
- a soft edge over the first centimetres of depth at a shore, and the scene's fog.

Nothing here is taken from a texture file: the foam and its bubbles are procedural.

## Shores

A scene says which of its instances are ground under the water: `InstanceDesc::waterBed` (or `Scene::setWaterBed`)
for a seabed, an island, a beach, rocks. From them the renderer keeps the **bed map**: the water's depth over the
highest such surface at a place, seen from straight above, in two squares around the camera (256 m and 2048 m a
side, 256, 512 or 1024 texels by the quality level), each snapped to an eighth of its side and drawn again only when
it moves or a bed instance changes (the timed range `water_bed`; `RenderStats::waterBedInstances`,
`waterBedLayers`, `waterBedDraws`). It holds beds from 512 m under the level to 256 m over it; beyond the larger
square, and in a scene without a marked instance, the sea is deep everywhere and nothing below is drawn or costs
anything. What stands over the water (a pier, a boat) is not marked. A water with an end has its finer square over
itself instead (its longer half side times 1.25, plus a metre, at most 256 m; it stays in place), so that a pool's
steps and walls are a few texels each: Serein Baths' 12 by 20 m pool, 27 m, 2.6 cm a texel at `High` (it was 25 cm,
and the bent view below drew the steps' edges as blocks).

Over a bed:

- **The waves fade, the long ones first.** A wave is no higher than about 0.8 of the water's depth (it breaks), and
  the short waves the wind raises on the spot ride on what is left of the long ones. So each cascade's waves are
  whole where the water is deeper than 1.25 times the significant height of the sea that they and every shorter
  wave make, plus 0.25 m (`Waves::wholeDepth(cascade)`, from `Waves::heightFrom(cascade)`), and gone at the
  waterline, a smooth step between (`quenchWaterShoal` in `shaders/quench/WaterField.h`): the vertices'
  displacement, the pixels' slopes, the folds' foam, the caustics and the roughness of the waves a pixel does not
  resolve, each cascade by its own share. The first cascade's depth is the whole sea's; the demo's storm (8.05 m)
  is whole over 10.3 m of water, the sea from its second cascade on (2.06 m) over 2.8 m, from its third (0.44 m)
  over 0.8 m and from its last (0.09 m) over 0.36 m, so over a lagoon 2 m deep a tenth of its long waves is left,
  0.8 of the second cascade's and all of the short ones: 1.8 m of steep short waves where the open sea has 8 m.
  The heights are the spectrum's, so the fade is the same at every quality level and for every number of cascades.
  `Waves::shoals(depth)` gives a game the shares (a `water::BandShares`, a number per cascade), and
  `water::Surface`'s `height`, `normal`, `displacement` and `restPosition` take them, for what it floats near a
  shore; `Waves::shoal(depth)` is the share of the longest waves. How waves slow, steepen and turn toward a beach
  is not modelled: they only lose their height. Until 0.21.1 one share faded every wave, by the whole sea's height:
  the higher the sea, the farther out from a shore all of the water lay flat, a mirror over the demo's lagoon in
  its storm (the user's look at the section in a window, 2026-12-04).
- **Surf.** A crest cannot stand in water much shallower than it is high: where the open sea's wave at a place
  stands higher than about 0.4 of the depth it carries foam, patchy along the crest, denser along its top, flakes
  with water showing through over the rest of it, and spent before the waterline. In the shallower part of the surf
  zone (as deep as the significant height plus 0.25 m) lines of foam travel toward the shore one after the other in
  the rhythm of the sea's peak period (3 to 9 s): not along the depth's contours (the depth they follow is bent from
  place to place) and in pieces, their foam thickest right behind each front, patches of old foam between them. The
  lines count the washes' turns: one reaches the waterline as its wash starts up the shore, and there the surf's
  foam ends (from the waterline on the foam is the wash's). All of it is a function of the depth, the place and the
  time: nothing is simulated, and no wave rolls over.
- **The wash** (2026-12-03, after the user found the shoreline too sharp and geometric). The sea's waves end at the
  waterline, where the water runs up the shore as a thin sheet and drains back. The surface's mesh stands
  `RenderStats::waterWash` m over the level wherever the bed is shallower than that (the washes' reach: 0.3 of the
  spectrum's height plus 0.06 m, between 0.06 and 0.45 m: a calm sea laps a few centimetres), and each pixel takes
  from it the water that is there at the moment, at the place on the ground behind the pixel, so the edge stays on
  the ground when the camera moves. One wash a turn (the sea's peak period, 3 to 9 s), each of its own height: its
  edge goes up the shore for 0.38 of the turn, fast at first and slowing to a stop as a thing thrown up a slope
  does, and back down until 1.12 of it, slowly at first. So a wash sets out while the last of the one before still
  drains low on the shore (the level's lowest is about a fifth of a wash's height), and the water's edge is the
  higher of the two. Along a shore the washes are out of step and reach unlike heights (0.45 to 0.75 of the reach,
  and lobes of a metre or two along each front, other ones for every wash), the step only over tens of metres: the
  water's level then slopes far less than a beach does and its edge stays one line (a level that changed within
  metres left pools and islands on a flat beach). The sand's own small relief, a noise of a centimetre, bends the
  edge by a hand to an arm's length.
- **The wash's foam.** From the moment a front leaves the waterline it carries a dense line of foam and a ragged
  band behind it, and a thinner sheet of flakes lies on the water behind that. Where the front comes to rest its
  foam is left on the ground and dries (a third of it is left after a tenth of a turn); the sheet's foam thins as
  the water drains.
  The flakes travel with the water: they are placed by coordinates carried 0.7 of the edge's way along the bed's
  slope (from two more samples of the bed map, 0.6 m apart), up the shore behind the front and back down with the
  water that drains; on a bed without a slope they stay where they are. (As released with 0.21.0 the wash was two
  trains of a level half a period apart, and the foam's strength followed which of the two stood higher: when one
  overtook the other, twice a turn, all the thin water of a stretch of shore turned white within about 0.08 s, and
  that moment ran along the shore with the washes' step. The user saw it as a lightning-fast wave of foam filling
  the shore. It was found in space-time images: the same column of pixels across the shore, taken from every frame
  of a 60 Hz recording from over the beach and laid side by side. There the old foam appears in all of the
  column's rows within five frames, in a pattern that stands still on the ground; the new front is a slanted band
  that bends over toward its top, and its foam stays there and fades.)
- **Wet ground.** Up to the line the washes reach at a place, and fading over a quarter of the reach above it, the
  ground is darker (0.58 of its colour: the water between the grains keeps light in); right behind a wash that
  drains a film still lies on it and mirrors the sky, by the time since the wash's edge went back past the place
  (a third of it is left after three tenths of a turn). The ground under the first of a wash's water is darkened the
  same, so there is no line between wet ground and ground under water; deeper down it is what the game drew (a game
  draws its beds as they look under water). This is the engine's default for any ground: a game that knows its
  ground adds its own (the demo's sand, below).
- **The waterline is soft**: the water fades in over the first 8 cm of depth along the view.

Above the reach of the washes nothing changes: a pixel there is the picture without water, to the level
(`renderer_water_washes_up_a_shore`, which follows a slope through one turn in 64 steps: the edge comes 0.201 m over
the level on average in 92 columns and 0.228 at most with a reach of 0.45 m, moves 12.6 rows, stands at 0.024 to
0.149 m in one picture, and 1748 pixels are wet). That case also bounds how much of a column a wash's foam comes to
in one step (0.29 of its rows at most, 0.17 on average; the bounds are 0.5 and 0.3), but in the case's small scene
the wash as released reads 0.40 and 0.17 there, so this number would not have caught the defect above: what shows
it are the recordings of the demo's beach. The wash is the picture's only: `water::Surface` and `Buoyancy` do not
know it.

## The scene's reflection

At `Medium` and `High` (`RenderSettings::waterReflections`, on by default) the water mirrors what stands over it, not
only the sky: from each pixel a march along the reflected direction through the depth of what was drawn before the
water (12 steps at `Medium`, 24 at `High`, growing with the distance, up to twice the pixel's distance plus 30 m,
then five halvings to the place where the ray goes behind something), and the copy of the image there in place of
the sky's reflection. It shows only what the image shows: nothing off the screen, nothing hidden behind something
else, no water in the water (it is drawn after the copy), fading out toward the screen's edges. Where the march
finds nothing, the sky cube's reflection stays. `RenderStats::waterReflectionSteps` is 0 when it is off, and in a
frame in which no opaque instance in view reaches over the water's level (nothing to mirror; not while the camera is
at or under the surface, where the march also draws the mirror under the water). A pixel whose reflectance is under
3% (a steep look down) does not march.

The steps are far apart, so something thin (a pier's deck seen edge-on, a mast) is met by some pixels' marches and
missed by their neighbours'. With TAA each pixel's march starts at a different place in its first step from frame
to frame (a cycle of 16 frames) and the accumulation resolves that into a soft image; with FXAA or without
anti-aliasing the starts are fixed and such an image is stippled.

A water with an end mirrors the scene only where it is a mirror (since 2026-12-11). One ray a pixel stands for the
whole reflection of the pixel: where the waves a pixel does not resolve spread it widely, or the waves it does
resolve turn the ray by much from one pixel to the next (a storm's chop a few pixels long), each pixel's ray meets
a palm or misses it by chance, and the image broke into a grain all over Serein Baths' pool in its squall, new in
every frame. The scene's image is taken by `1 - smoothstep(0.03, 0.10, v)`, where v is the variance of the
unresolved slopes plus the squared change of the resolved slope from pixel to pixel, and the sky's light, which is
filtered by the roughness, shows in its place; where that is 0 the march is not made. A calm or rippled pool
mirrors its court as before (Serein Baths' clear day, rain and overcast); its squall's and thunderstorm's chop
shows the sky. A sea is drawn as before.

## Caustics

At `Medium` and `High` (`RenderSettings::waterCaustics`, on by default; `RenderStats::waterCaustics`) the waves
gather the sun's light on what lies under the water into bright lines with darker water between. No light is
traced: a ray that enters the water where the surface's slope is s lands on the bed g s to the side of where it
would under flat water (g: its way down times 1 - 1 / 1.333), so the light of a patch of the surface falls on a
patch of the bed det(1 + g H) as large (H: how the slope changes from place to place, from the cascades' derivative
textures), and its brightness is one over that, between 0 and 5. It is taken straight up the sun's ray from the bed,
from the waves about a twentieth of the depth long and longer (shorter ones' light has crossed and run together
above the bed), and applied by the sun's share of the light at the surface over the bed: under a shadow on the
water, and under a low sun, there are none. On the mean the bed keeps its light (171.7 of 255 with them against
174.1 without in the render test, the spread 21.9 against 8.6). The shadow that counts is the one on the surface,
not the bed's own, and what stands in the water casts no caustic shadow of its own. A sea's first cascade holds waves
of tens of metres and more, too gently curved to matter, and is left out; a basin's holds its own short waves and is
taken. A calm basin has no waves that gather the light at its floor (a pool's chop on a calm day is millimetres
long, and its light has crossed and run together a few centimetres down) unless it has a stir
([Basins](#basins)); Serein Baths' pool, whose game had turned the caustics off, has one since 2026-12-10.

### Wave slopes for custom materials

A raster material with `MaterialDesc::waterSlopes` reserves texture 3 and `params[3]`.
Leave the texture unset and the standard emissive colour zero. With an open sea and
caustics active, the renderer copies one derivative band to a repeating 2D texture
once per frame with a visible request. It uses the second shortest band and limits the
copy to 128 by 128 RGBA16F texels. All requesting materials share it.

In the colour pass read `float4 m = quenchMaterial.params[3]`. When `m.x > 0`, sample
`quenchTexture3.SampleLevel(quenchSampler3, worldXZ * m.x + m.z, 0).xy` for the
height slopes along X and Z. The four components give inverse patch length, texel size
in metres, the UV offset to a sample centre and mean water level. Early passes and
frames without this field return zero in `m.x`. Ray hits have no slope binding.
The band excludes wakes and shore attenuation. A game chooses how to use it.

## Rain and gusts

With a `weather::Weather` in the scene:

- **Rain**: where it rains on the water (the weather's precipitation at the place, nothing over it in the rain
  occlusion map: no rings under a pier's roof) the drops' rings tilt the surface near the camera, as they do in the
  puddles of a wet surface but larger; farther away, where they are finer than the pixels, they add roughness.
  On open water each drop also leaves a splash where it fell (`quenchRipplesAt` in `quench/Rain.hlsli`): white water for 0.14 s,
  the crown's rim widening from about 1 to 3 cm and breaking up, then the jet in its middle, lit as the foam is
  (the sun, the sky, the lamps), so that rain shows on the water as a scatter of white specks near the camera,
  also at night in a lamp's light. A rim thinner than a pixel is drawn a pixel wide and fainter by as much; with
  the rings it fades out by the distance. It is a mark on the surface, not the upright crown the rain draws on
  solid ground.
- **Rain on bounded water.** On a pool or pond, larger drops send out short trains of concentric waves from
  independently timed impacts, at most one every 0.42 to 0.72 s in each 20 cm of the water (about 45 a second on
  a square metre in the heaviest rain). Each wave front travels at 0.24 m/s. Crests near the leading edge are 1.7
  to 3.1 cm apart, depending on drop size, with a wider spacing in their wake. They lose energy as they spread and
  die out in 0.4 to 0.8 s, 11 to 19 cm from where the drop fell: rings of two to four decimetres, fewer than
  before (since 2026-12-11, after the user's reference of a pool in a storm; from 2026-12-09 until then one in
  each 13 cm that died within 0.3 to 0.5 s and 7 to 12 cm, which read as a scatter of dots from a deck; before
  that trains that lived a second and reached half a metre read as rings a metre wide, the user's report). These slopes travel
  with the moving water and bend both the reflected scene and the view of
  the bed. Overlapping trains add their slopes. The shader filters each arc by its projected wavelength, so an arc
  seen edge-on can fade while the sides remain visible. The fresh impact has an aerated crown and a short jet for
  up to 0.16 s. Rain exposure uses the same weather and overhead cover as on open water.
- **Gusts**: the weather's gusts and lulls a couple of metres over the water roughen and smooth the short waves a
  pixel does not resolve (per vertex: gusts are tens of metres wide), so darker patches cross the water with the
  wind. In an open wind sea the same sample modulates the slopes of the fine bands (grid spacing under
  half a metre) and how strongly a breaking crest whitens. This is shading only. The swell, displacements
  and buoyancy queries keep following the sea state. In a basin the wind's own chop also rises and falls
  with the gusts ("Basins", gusts).

Snow does not lie on the water or change it.

## Wakes

A fast hull can set `WakeDesc::planing` from 0 (default) to 1. It takes effect between 1 and 5 m/s going
forward. Two crests part from the stem and widen toward the chines. In the wake map each step
adds the change in a moving transverse profile, with two narrow shoulders and a broad trough.
The profile has zero net area before grid sampling. The same field changes height, surface normal,
foam and outward current. The last argument of `Scene::setWakeWithBowContact`, `bowContact`
(0..1), attenuates this extra bow wave independently of the stern wash. `Scene::setWake` assumes
full contact. The cruiser samples immersion 5.55 m
ahead and 0.65 m down from its design waterline. The effect requires forward motion.

Use `Scene::setWakeWithLoads(wake, position, forward, speed, bowContact, {port, starboard})`
to vary the two sides independently. Each load is clamped to 0..1.5. Starboard is
`(-forward.y, forward.x)` in the horizontal plane. The other setters reset both loads to 1.
The loads change the spread and strength of newly deposited planing foam. They leave the
displacement, stern wash and earlier track alone. In the demo the cruiser filters lateral
acceleration from heading changes and speed. Each chine also responds to immersion and
wave impact on its own side.

Two sheets of foam spread out from the chines. The narrow propeller jet spreads by diffusion.
The outward flow starts on either side of the jet, leaving two lanes of clearer water.
Metre-scale patches in world space vary the landing width and the speed of that flow.
The wake map carries both foam and entrained air outward and dilutes them as the sheets stretch. As the current
slows, the outer bands thin in patches. Their age is estimated from distance behind the bow and
forward speed. The loss accumulates in the map so the track remains in the water through turns.
Fresh foam raises the rendered surface by up to 17 cm, scaled by the square of
its cover and fading out on coarser rings. The shading normal includes the same slope. Two scales of
noise break the froth into filaments with openings onto the aerated water. This is a surface effect. It applies no lift to a physics body. Set
`WaterLook::whitecaps` (default 1) to tune crest foam independently of wakes and surf. The overall foam
control still scales all three.

A game names the bodies that move through the water: `Scene::addWake(WakeDesc)` (the part in the water as an ellipse
along the heading: `halfLength`, `halfWidth`, `draft`, and `foam`, a scale for what it churns up) and every frame
`Scene::setWake(wake, position, forward, speed)`. The renderer simulates their waves and foam in the **wake map** (the
timed range `water_wakes`): a square of 128 m (256, 512 or 1024 texels a side). By default its centre lies
32 m ahead of the camera. For a single moving hull with planing enabled, the centre shifts toward a
point 18 m astern between 1 and 4 m/s forward speed. This keeps the wake in view on a fly-in.
The map returns to camera tracking between 200 and 320 m horizontal distance from the hull.
Two 16-bit float targets take turns at 60 Hz (three steps a frame at most). Waves travel at
1.6 m/s and are absorbed at the rim. Each step diffuses vertical velocity across the four
neighbouring cells (0.032 m²/s) and applies drag (86% of velocity retained per second).
This makes narrow crests lose energy faster than broad waves, so the two flanks stop
breaking into fresh foam as they travel. The damping continues after the boat turns or stops.
A hull pushes the water aside at its
bow and lets it back at its stern, by its draught times its speed: a body at rest (slower than 0.05 m/s) writes
nothing. Behind its stern, in an ellipse that narrows from 1.25 times the hull width at zero planing
to 0.34 times at full planing, a body churns up foam and beats air into the
water from 0.6 m/s on (all of it from 3 m/s), at a rate that goes with its speed over its length, so the stern leaves
the same cover at every speed: the foam unevenly from place to place (a noise of the place in the world: clumps, not
a band), the air evenly. Foam also rises where the wake's own waves stand higher than 6 cm (the bow wave's two
lines), as unevenly. Both spread by an area a second, the same on a map of any size (the foam 0.04 m2/s, the air
0.12), and fade, the foam by 15% a second and the air by 12%; the air is the map's fourth channel. The surface reads
the map: the waves lift the vertices where the grid is fine enough to show them and tilt the normal; the foam is
drawn as the crests' is, in clumps and over at most 0.9 of the water; and where air is in the water it is paler,
milkier and smoother (half the short waves' roughness at full cover). Below 45% air cover the
shading contribution eases down to zero. This leaves a pale track that outlives the
foam on it. (As released with 0.21.0 the foam came from a narrow stamp behind the middle of the hull and from the
ridge the wave equation leaves behind a stern: one thin, sharp white line behind a boat, which the user found to
look like a drawn stripe.) The 16 bodies nearest the camera write into it; the map is made when the first one moves
inside its reach and released 30 s after the last one did (`RenderStats::waterWakes`, `waterWakeSteps`, `waterWakeMap`;
`RenderSettings::waterWakes` off: none).

The map's waves all travel at one speed, so a wake is a wedge like a ship's at a boat's speeds but not Kelvin's
pattern, and they do not lift what floats (the physics does not read the map). Displacement, surface slope,
foam and aeration fade together over the last 24 m at each map edge. The renderer discards the track
outside the square and releases the whole map after half a minute without motion. The demo uses its own
particles for spray and emits them by distance moved at the bow above 2.2 m/s.

## Buoyancy

`quench::Buoyancy` (`quench/physics/Buoyancy.h`, in `quench_physics`, as `WindDrag` is for the wind) pushes the
bodies a game adds up by the part of their shape that is under the water and slows them with the water's drag
(Jolt's `Body::ApplyBuoyancyImpulse`). The module does not know the water: the game answers where the surface is.

```cpp
#include <quench/physics/Buoyancy.h>

Buoyancy buoyancy;
buoyancy.add(hull, {.linearDrag = 0.25f, .angularDrag = 0.3f, .footprint = 1.8f});

// Before every PhysicsWorld::step, on the thread that steps:
surface.evaluate(waves, time);
buoyancy.apply(world, [&](glm::vec3 p) {
    const glm::vec2 xz(p.x, p.z);
    // What a shore's bed leaves of each cascade's waves there (all of them over deep water).
    const water::BandShares left = waves.shoals(sea.level - groundHeight(xz));
    return Buoyancy::Water{.height = sea.level + surface.height(xz, left), .normal = surface.normal(xz, left)};
}, step);
world.step(step);
```

- `BodyDesc::buoyancy`: the water's density over the body's mean density (2 floats half under); 0, the default,
  takes it from the shape's volume and the body's mass, so a body floats as deep as its mass says.
- `footprint`: with it the surface under the body is a plane through five samples (the centre and four points that
  far from it), so waves shorter than a hull do not toss it; without it, one sample and its normal.
- `linearDrag`, `angularDrag`: Jolt's factors. The drag is quadratic and leaves a slow bobbing for long: some linear
  and angular damping of the body's own calms it.
- `Buoyancy::Water::velocity`: a current, which the drag pulls a body along with.
- `submerged(body)`: the share of the body's volume under water at the last `apply`.
- A sleeping body wakes when the water has risen or fallen around it (its lift changed by more than 1% of its
  weight).

Boxes, spheres, convex hulls and compounds of them are cut at the surface exactly; other convex shapes by the share
of their bounding box. The surface under a body is one plane, the whole shape displaces water (a hull is not filled
by a wave that goes over it), and the buoyancy pushes straight up. A boat's engine, keel and rudder are a game's
forces (the demo's: a thrust along the hull, a force against sideways motion, a yaw rate from the rudder and the
speed).

## Under the water

When the camera's lens can reach the water (within the significant wave height, four near planes and 0.3 m of the
level, inside the water's bounds) the frame draws the view from under it (`RenderStats::waterUnder`):

- **The surface from below.** The surface's grid is drawn without culling. Light from the sky enters the water bent
  toward the normal, so from below the whole sky stands in a disc of 48.6 degrees around the zenith (Snell's
  window): there the pixel shows the sky cube along the refracted line, the sun's glow through the waves and what
  stands over the water, from the copy of the image. Outside the window the surface is a mirror (total internal
  reflection): it shows the water's own light from below or, where the reflection march finds it (`Medium` and
  `High` with the reflections on), the bed.
- **The water between.** A fullscreen pass before the surface's rings takes every pixel whose point on the near
  plane is under the surface (the surface there from the displacement textures): what the pixel showed is dimmed per
  colour by the water on the way to it, and the light the water scatters toward the eye on that way is added, in
  closed form for sunlight and skylight that fall off with the depth: bright toward the surface, dark toward the
  deep, brighter toward where the sun stands. What lies in the water was lit as in air: the pass also takes the
  water over it out of the sun's light and puts the caustics on it.
- **The waterline on the lens**: pixels above the line are drawn as in air, those below as in water, with a dark
  rim three pixels wide between them.
- The rain's streaks, splashes and shafts and the snow's flakes are not drawn while the camera is under the level.

The underside is told from the top side by the triangle's facing (`SV_IsFrontFace`); it is the back face on every
backend that has run it (below). Not built: shafts of light under water, bubbles, a change of the sound, any
change of the sun's shadows (they are the scene's shadow maps, without the surface's waves), particles and
transparent surfaces dimmed by the water (they are drawn after it, as in air), and the sky cube in Snell's window
is not bent by the waves beyond the surface's normal.

## Bounded water

`WaterDesc::centre` and `halfExtent` give the water an end: it is drawn only inside that rectangle of world xz
(`bounded()`, `contains(xz)`; a half extent of 0, the default, is a sea without end), and a camera outside it is not
under water however low it is. The rectangle's edge is a straight cut: it should lie in the ground, in the basin's
banks or under a pool's coping. A pool of another shape lies in the rectangle around it, with what is outside its
walls under the deck (Serein Baths' round end, since 2026-12-10); its waves still come back from the rectangle's
sides, not from its curved walls. Banks can also be its bed (`waterBed`), so the waves fade toward them. There is one
water in a scene: a lake and a sea together, a river with a slope and a current are not built.

### Basins

A water with an end is a basin (since 2026-12-09, the user's request: a pool's water rocked like a piece of the sea).
Its wind raises only the waves that its own water lets it raise:

- **Fetch.** The wind's waves grow with how far it has blown over the water. `water::Basin::fetch(xz)` is the run
  back against the wind to the rectangle's edge, less `WaterDesc::lee` (the strip behind a bank, a coping or a hedge
  where the wind has not come down to the water yet, about five to ten times their height). The waves are made for
  the longest run (the rectangle's length along the wind less the lee, or `SeaState::fetch` if that is shorter; at
  least 1 m), so the spectrum's peak and height are a fetch-limited sea's (JONSWAP: the height grows as the root of
  the fetch, the peak frequency as its cube root). A swell the sea state sets comes from outside the basin and is
  everywhere in it, whatever the fetch: leave it at 0 for a pool or a pond. Each place takes a share of
  every cascade's waves by its own fetch: `Basin::fetchShares`, a table of 12 steps from none to the longest (the
  root of the share of the cascade's variance that a sea of that fetch has; uniform `WaterDrawUniforms::fetchShares`),
  so the water lies calm along the wall the wind comes over and the chop grows across the basin. In the CPU's
  queries and in the shaders the same function (`quenchWaterFetch` in `shaders/quench/WaterField.h`) gives the run.
- **Walls.** `WaterDesc::wallReflection` (0..1; 0.9 for a pool's upright tiled walls, a few tenths for a rough
  gutter, 0 for banks) is how much of the waves that run into a wall it sends back. Each wall's share per cascade
  (`Basin::walls`, in the order +x, -x, +z, -z) is that times the root of the share of the cascade's energy that
  travels toward it, so the wall the wind blows at sends back most and the one it blows away from little. The waves a
  wall sends back are the waves at the place's mirror image behind it, mirrored (the method of images): at a wall
  that sends back all of them the water's slope across the wall and its motion through it cancel and the surface
  rises and falls twice as high there, the crests of standing waves. Each place takes the images in its nearest two
  walls and their corner; what a wall sent back fades as it travels away by the waves' damping over their group speed
  (`Basin::echo`: a viscous surface film, `2 nu k^2 + k sqrt(nu omega / 8)` per second, Lamb's estimate for an
  inextensible film), a few metres for the short waves of a pool, tens of metres for the longest. A wall's waves
  also fade out over the second half of the way to the basin's middle line (`quenchWaterWalls`, `sides.zw`), where
  the opposite wall takes over: waves long enough to cross the basin would else show a seam along the middle lines,
  where the nearest wall changes.
- **The slosh.** The wind's chop alone starts from nothing at the wall the wind comes over, so half of a pool lay
  flat in a squall (the user, 2026-12-09: a flat sheet with ripples, against a photograph of a pool in a storm whose
  whole surface heaves). What rocks all of a basin is the gusts' pressure, which does not need a fetch.
  `WaterDesc::gustiness` is the root mean square of the gusts over the wind's mean speed (about 0.1 over open flat
  ground, 0.3 and more in a court among walls and trees; 0, the default: no slosh). The pressure of a gust on the
  water is about `rho_air U u'`, as a head of water `(rho_air / rho_water) U^2 I / g`, 1.6 cm at 21 m/s with gusts
  of 0.3. The slosh's root mean square height is that head times a half (the part of the pressure whose eddies
  travel at a wave's speed drives that wave: Phillips 1957) times what walls that send the waves back let build up,
  the root of `1 / (1 - R^2)`, at most 3; its significant height is four times that (`Basin::sloshHeight`). Its
  dominant waves are a fifth of the basin's shorter side long (`Basin::sloshLength`; a court's eddies are metres
  wide), with a Pierson and Moskowitz shape cut off above 2.2 times the peak's frequency, and they run every way
  alike, so that between walls they stand and slap rather than march. With a slosh the first patch holds eight of
  its dominant waves and the wind's chop lies in the next cascade. In the fetch's shares the slosh counts as a
  swell does: it is everywhere. This is an estimate of the order made to give the look of a real pool in a storm,
  not a measured law: the constants are in `src/water/Waves.cpp` (`kSloshResonance` and those with it).
- **The build-up** (since 2026-12-11: the user's reference of a pool in a storm, whose chop stands in crests half
  a metre and more long, against Serein Baths' squall, an even ripple of a quarter of a metre). The fetch's law is a
  sea's, whose waves leave downwind and are gone. A basin's do not: its walls send them back (the echoes above draw
  that once), the wind drives them again, and with walls that send back R of their height the water holds about
  `1 / (1 - R^2)` times the energy one run of the wind gives it, as far as the film on the water lets the waves
  live that long (decimetre waves carry tens of metres, a breeze's ripples a few); the gusts that fall into a court
  in a storm push harder than a steady wind as well. `WaterDesc::buildUp` (1, the default: the fetch's law) draws
  the chop as the sea of a fetch that many times longer, at every place by its own run times it
  (`Basin::buildUp`; `Basin::longestFetch` and `quenchWaterFetch` stay the rectangle's): higher by about the root
  of it, its dominant waves longer by about its power 2/3, the lee still calm. A game chooses it: this is an
  allowance for what the model leaves out (waves that bounce more than once, the gusts' forcing), chosen for the
  look, not a law. Serein Baths takes `1 + 3 smoothstep(6, 18, wind)`: 1 up to its rain's 7 m/s, 4 in its squall,
  whose chop is then 7 cm high with a peak 0.62 m long and 0.63 s, against 3 cm and 0.25 m (the whole sea with the
  slosh 10.2 cm against 8.2).
- **The stir** (since 2026-12-10: the user asked why the pool's floor had no light of the waves, as the demo's sea
  has). A real pool's floor carries the moving net of sunlight on any sunny day; what draws it are waves of one to
  a few decimetres and a millimetre or two high, which its pumps' returns, the eddies of the air over its walls and
  the people in it keep up. A calm day's wind raises none: over Serein Baths' pool at 2 m/s its sea is 4 mm high and
  its peak 5 cm long, and its waves longer than 18 cm bend the surface by 0.001 per metre (a pool 1.76 m deep needs
  about 2 for a sharp line). `WaterDesc::stir` is the significant height of such waves (m; 0, the default: none):
  dominant waves 0.3 m long (`Basin::stirLength`), the slosh's shape cut off above 2.2 times their frequency, every
  way alike, everywhere on the water, not following the gusts (in the fetch's shares it counts as a swell does). The
  first patch holds 16 of its dominant waves too, so they do not lie in a patch of a few whose repeats would show.
  Like the slosh this is a model of the order, chosen for the look: Serein Baths takes 8 mm, where 5 mm left the
  floor's light faint and 1.6 cm made a calm day's pool look windy and broke the palms' reflection
  (`water_basin_stir`: with 8 mm at 2 m/s the water is 9.0 mm high, against 4.0 without, its waves over 18 cm bend it
  by 1.02 per metre, and 30 cm from the upwind wall its root mean square height is 1.9 mm, against 0.02 without).
- **Gusts.** A basin's chop is young: it grows and fades with the wind within seconds, and a fetch-limited sea's
  height goes with the wind's speed. So each cascade's waves follow the weather's gust at the place (the gust along
  the mean wind as a share of its speed, per vertex) by the share of their height that the wind over the basin
  raised (`Basin::gusts`, the uniform `WaterDrawUniforms::gusts`): their height and slopes are times
  `1 + share (clamp(1 + gust, 0.35, 1.9) - 1)`. A gust crosses the pool as a rougher patch of higher crests, a lull
  as a smoother one; the slosh and a swell do not follow. In the picture only: `water::Surface`'s queries are the
  mean wind's.
- **Cat's paws** (since 2026-12-11, from the same reference: rough patches beside smooth lanes that cross the pool
  within a second). The weather's gusts are tens of metres wide and its eddies ten: over a pool they change the
  whole water at once. The air that falls into a court breaks into eddies of metres, and each lays a patch of
  ripples on the water as it comes down, with smooth lanes between them. With `WaterDesc::gustiness` and a scene's
  weather a basin has them: patches about 0.3 of its shorter side wide (`Basin::pawSize`), drawn out along the wind
  by 1 / 0.6, that travel at 0.3 of the wind's speed (`Basin::pawTravel`: the air right over a court's water, half
  the pace of the weather's gusts above it, at which a patch crossed a 12 m pool in under a second in a squall)
  and change within a second or two (two noises of the weather's kind, the finer one fraying their edges;
  `waterPawAt` in the vertex shader),
  as far from the mean as three times the gustiness, at most wholly (`Basin::pawStrength`). A wave follows a paw by
  how far the wind grows it while the paw passes: its growth rate is about `0.04 (u* / c)^2 omega` (Plant 1982)
  with a friction velocity of a 25th of the wind's speed, so the ripples of centimetres follow wholly and the
  chop's dominant waves a little (`Basin::paws`, per cascade, times its share of the wind's waves; in Serein Baths'
  squall the four cascades follow by 0.03, 0.37, 1 and 1, which `water_basin_build_up` prints). In a paw the waves that follow
  stand up to 1.6 times as high, in a lane down to a quarter (ripples grow in tenths of a second and fade more
  slowly), and the roughness of those a pixel does not resolve goes with the square of that: the lanes are smooth
  and mirror the sky and the court, the paws are rough and show the water's own colour, as cat's paws are dark on
  a pale water under an overcast sky. In the picture only, like the gusts. An estimate of the order, chosen for the
  look; the constants are in `src/water/Waves.cpp` (`kPawOfSide` and those with it).
- **The mesh.** A basin's nearest cells are an eighth of its chop's dominant wave (at most the quality level's
  cell, at least an eighth of it), so that the crests are in the geometry and not only in the normals: 3 cm for
  Serein Baths' pool. It costs 1.5 to 2 ms there (below).
- **Patches.** A basin's waves are short and even, so its first patch is sized by them: 16 of the dominant waves
  across (at most twice the rectangle's longer side) rather than 10 and at least 250 m, which put a pool's peak in a
  patch of 1.7 m whose repeats showed (the user, 2026-12-09: the ripple tiled). And a patch's repeats are hidden: a
  basin's field at a place is three reads of each cascade's patch, shifted by random parts of it from the corners of
  the triangle of an even triangular grid (edges of half the patch, one grid per cascade) the place lies in, weighted
  by how near the place is to each corner, the weights scaled so that their squares sum to 1 (variance-preserving
  blending of Gaussian textures, Heitz and Neyret 2018; `quenchWaterTaps` in `shaders/quench/WaterField.h`, which the
  shaders and `water::Surface` share). The waves' height and slopes are the spectrum's everywhere, and the water a
  patch away is other water. A read fades out where its corner's weight falls to a quarter, so a place near a corner
  takes one read, between two corners two and only around a triangle's middle three (about 1.7 on average). A
  basin's last cascades whose waves add under half a percent to the variance of its slopes are not drawn or queried
  (`Waves::drawnCascades`; Serein Baths' fourth, of waves under 5 mm, has 0.1 % of them). A sea's patches are read
  once, as before, and all of its cascades drawn.
- **What is left out.** Each wall sends back once (no waves bounce from wall to wall), and the images are of the
  basin's own fetch, not of the far side's. Seiches, the basin's own slow modes (`cos(m pi x / L)` along each side,
  periods of seconds to minutes), are not drawn: the slosh is a random field of shorter waves, not the basin's
  modes. The caustics take the fetch's shares but not the walls' images. `water::Surface`'s queries (height,
  normal, displacement, rest position) are the same as the picture's except for the gusts. A basin's foam is the
  sea's (crests that fold over): a pool's chop is too small to leave any, and a game sets `WaterLook::foam` to 0
  for it (Serein Baths does; with foam on, a squall's steep chop covered its pool with white lace, the user's
  report of 2026-12-09).

Over the 12.1 by 20.1 m pool of Serein Baths in a 13.5 m/s wind blowing mostly across it (`water_basin_fetch`):
the longest fetch is 12.87 m, the significant height 2.2 cm and the peak 0.19 m long, 0.35 s; the patches are 3.02 m
to 2.6 cm; the waves' root mean square height grows from 0.4 mm 10 cm downwind of the wall to 4.1 mm 12.2 m
downwind. Against a wind straight at a wall that sends back all of the waves (`water_basin_walls`), the water at
that wall rises 2.02 times as high as the open water's (the side walls' waves, which the dominant ones carry about
4 m before they fade to a third, add a little), its slope across the wall is 0.03 of the open water's and its motion
through the wall 0.001; 5 m from the wall the slopes are back to 1.01 of the open water's. The heights a patch apart
(`water_basin_does_not_repeat`, over 2.8 by 2.8 m in the middle of the pool) correlate by -0.009 and are 1.017 times
as high; a sea's, by 0.997. With a gustiness of 0.3 at 21 m/s and walls that send back 0.9 (`water_basin_slosh`)
the slosh is 7.4 cm high and its waves 2.42 m long, the sea 8.1 cm with it and 3.2 cm without, the patches 19.4 m
to 17 cm; gusts take none of the first cascade and 0.91 of the second; 30 cm from the wall the wind comes over the
water's root mean square height is 2.2 cm (nothing without the slosh), 1.5 m from the far wall 2.6 cm. The three reads cost the water 1.6 ms of GPU time in a 1920 by 1080 frame of Serein
Baths on the native Metal backend at its Ultra level (the water's range 4.9 ms with one read, 6.5 with the reads;
the frame 43.2 and 47.0 to 48.1 ms, offscreen; three reads everywhere took 8.0). With the slosh, whose pool draws
all four cascades again, and the basin's finer mesh the range is 9.3 to 9.6 ms (the frame 51.5 to 55.7 ms): 7.5 to
7.8 ms with the quality level's own cells and 8.9 to 9.2 with cells a quarter of the dominant wave, so the mesh
costs 1.5 to 2 ms and the slosh's cascade about 1.2. The fine cells stay: with the level's cells of 12.5 cm the
chop's crests are in the normals only and the water reads as a flat sheet with glints from a low eye. The render case `renderer_water_basin_is_calm_in_the_lee` looks down through such a pool
at stripes on its floor: none of them bent in the lee, 1868 pixels bent 1.6 to 2 m before the far wall, and in the
last 80 cm before it 4482 with a far wall that sends back 0.9 against 3935 without.

### Seen to the floor

The sea shows what is behind it at a place of the copied image moved a little by the surface's slope: the line of
sight goes on straight. Across clear water with a floor that is wrong by metres (the user, 2026-12-10: Serein Baths'
water was clear by the wall they stood at and not toward the middle, with a line across the pool between the two).
From an eye 1.9 m over the water looking 15 degrees down, the straight line would reach a floor 1.76 m under the
surface 13.8 m away; bent at the surface (46 degrees from the vertical under it) it reaches it 9.1 m away. So the
straight picture showed the floor only up to about the pool's middle and, beyond a line across it, the foot of the
far wall through metres of water, darker. At `Medium` and `High` a water with an end follows the refracted line (its
own fragment entry: a sea is drawn as before), with or without the scene's reflection
(`RenderSettings::waterReflections`; until 2026-12-11 the bend was taken only where the scene's reflection was
marched, so with it off a pool's steps lay where they would with no water in it, as a screenshot of Serein Baths,
whose menu has that switch since then, showed them):

- through the copy of the depth, 14 even steps up to the straight line's length to what is behind the pixel (at
  most 16 m), then five halvings (`waterRefractScene`);
- where that loses the line (off the screen, or behind a float or a ladder that stands over the water), through the
  bed map (16 steps and five halvings: where the line is as deep as the bed there; without a bed map, the depth of
  what is straight behind the pixel; `waterRefractBed`);
- what the line meets near the camera lies off the bottom of the screen, where the image holds nothing. There the
  bend is taken only so far that what the pixel shows stays on the screen: its share falls toward the edge at 1 /
  2.5 of the pixels' own pace, so that neighbouring pixels never swap what they show and every place of the floor
  shows once (taking the image's nearest place or its last rows instead drew a float's shadow a second time under
  the near water, or streaks); the share not taken keeps the sea's small shift by the slope, so the floor wavers
  there too;
- what the line meets may be hidden from the camera by something out of the water: seen low across a pool from its
  deck, the near wall's coping hides the floor and the steps beyond it that the bent line reaches. There the image
  ends as it ends at the screen's edge, and the bend is taken in the same way: toward the last place on the way
  back from the full bend that the image shows 10 cm or more under the level (eight steps back and four halvings),
  at 1 / 2.5 of the pixels' pace (since 2026-12-11; before, the pixel stepped back toward its own place in four
  jumps, and neighbouring pixels showed different rows of the image: the user found Serein Baths' step nosings
  broken into dashes, seen from the west deck about 15 m away). In that view it adds about 0.1 ms to the water's
  8.8 ms of GPU time at 1080p (Ultra, the native Metal backend, offscreen);
- behind something over the water the pixel shows the first place on the way back to its own that the image shows
  10 cm or more under the level;
- the water's way to what is shown, its colour and the caustics are taken at the place that is shown.

A basin has no wash (`WaterRenderer::washReach` is 0 there): its walls and steps stand in the water, and its own
waves rise and fall at them. Before (until 2026-12-10, found by the user on Serein Baths' round end: white teeth
along the wall's foot over the top step), the wash's least reach of 6 cm lifted the surface's mesh over every bed
shallower than about 20 cm and within a texel of the wall, and where a vertex was lifted the fragment took the
wash's straight view without the bend: the edge between the two followed the triangles of the water's grid.

In Serein Baths' view across its pool on a clear day (the eye at the west wall, 1280 by 720, Ultra) the middle
column of the water was 98 to 109 of 255 beyond the line and stepped to 117 at it; with the bent line it is 125 to 131
there and falls smoothly toward the camera, and the floor shows to the far wall's foot (offscreen stills on the Mac's
native Metal backend; nobody has looked at it in a window).

### The floor by rays

Seen low across a pool from its deck, most of what the bent line of sight reaches by the near wall is not in the
frame's image: the wall's coping hides it, or it lies off the screen. The screen-space way above can only show the
image's nearest part there, and under waves its choice changes from pixel to pixel (the user, 2026-12-11, four
screenshots of Serein Baths' round end from the west deck: the steps' nosing lines in dashes by the near wall,
streaks down the picture, "I don't think our refraction works right"). With
`RenderSettings::waterRefraction = WaterRefraction::RayTraced` (default `Screen`) a frame traces the floor instead,
on a device that traces rays (`gpu::Caps::rayTracing` and the ray lighting shaders: the native Metal backend), for a
water with an end at `Medium` and `High`, the camera over the level, not in the path tracer's frame:

- **The pass** (`rt_water_fs` in `raylight.hlsl`, timed range `water_rays`, after the indirect light): for every
  pixel whose view ray meets the level in the water's rectangle (or within 0.75 m of it, for fragments the waves
  move; the ray then starts 4 mm inside), one ray bent by flat water at the level (n = 1.333) is traced through the
  scene's acceleration structures, at most 64 m. Its hit is shaded as a reflection ray's is (the sun with a shadow
  ray, the local lights, the probe grid or the sky's light; a surface's own hit function where the game has a
  `quench_add_ray_hits()` set, which now also holds this entry), with its textures read at the mip level of the
  ray's footprint (the hit texture arrays have mip levels since then; every other ray reads level 0 as before).
  The target (`Rgba16Float`, the frame's size, 6 mip levels made after the pass) holds the light from there and the
  way through the water; 0 where the ray met nothing, and such a pixel takes the screen-space way.
- **The water's fragment** (`water_bounded_fs`, texture 9, `WaterDrawUniforms::shore.x` 2) follows the line bent
  by its own waves to the place F on the floor, and reads the pixel whose flat-water ray lands at F: F carried back
  up to the level along that pixel's ray, twice (the depth found at the first place corrects the second). The
  water's colour by the way through it, the caustics and the rest are taken at that place as before. The water is
  not in the acceleration structures, so nothing of it is in the traced picture.
- **Waves the screen resolves bend the view, finer ones blur it.** A cascade whose waves take a dozen pixels or
  more each bends the line (its slope at the fragment); one whose waves take four or fewer would move the floor's
  picture by many pixels from one pixel to the next and tear a line on the floor into dashes, so it widens what is
  read instead: the spread of the place seen on the floor (how far a tilt of the surface moves it, a quarter of the
  depth from straight above and about the depth at 60 degrees from the vertical, times the root of the cascade's
  mean square slope) chooses the target's mip level. Of that spread 0.4 is taken, a value chosen by eye: with all of
  it the nosings of Serein Baths' steps, under 0.3 m of water, were gone from 4 m away on a day of 2 m/s, which
  pools do not show. (The pool's waves that day: the cascades of 3 to 14 cm and of 0.6 to 3 cm hold nearly all of
  a mean square slope of 0.029, an rms slope of 0.17; with every slope bending the view the nosings were torn, the
  first version here.)
- **Fallbacks**: without ray tracing (SDL GPU, Vulkan, a browser) or at `Low` the screen-space way, named once in
  `Renderer::fallbacks` ("ray-traced water floor: ...; the frame's image"). `RenderStats::waterFloorTraced` says
  whether a frame traced it. A frame that traces only this builds the acceleration structures for it; the lamps'
  images get their shadow rays only in a frame that traces rays for its light.

Serein Baths has it as "Pool floor through the water" in its Details (`water-refraction=screen|traced`; traced at
Ultra and High). Offscreen stills at 1080p on the Mac's native Metal backend, Ultra, a clear day, four views from the
west deck 4 to 12 m from the round end, both ways in the same run: with the rays the four nosings run as whole arcs
round to the near wall and waver with the ripples; with the screen's image they end, break into dashes and smear
toward the camera there. Also looked at: a squall (the steps keep their lines under the chop), night (the pool's
lamps and the dark floor agree with the image), viewpoints 1 and 2 and a view from 6 m above (no difference to the
eye where the image holds the floor). Nobody has seen it in a window or in motion.

Its cost at 1080p in two of those views (the deck 5 m from the steps / viewpoint 2), offscreen on the native Metal
backend, traced and screen in turns twice in one process, while the game's own window was open on the same GPU (so
every frame time here is about twice a quiet run's; `taa` read within 0.1 ms in each pair but one): at `High`, where nothing else
traces, the frame's p50 was 47.2 and 47.6 ms against 42.5 and 43.7 (the deck) and 55.2 and 53.0 against 51.4 and
52.1 (viewpoint 2): 0.9 to 4.7 ms more, with `water_rays` 5.6 to 5.8 / 3.4 to 3.5 ms, `accel` 0.8 to 1.0 ms for the
structures that level does not otherwise build, and `water` 1.7 to 2.9 ms less (no march through the image). At
`Ultra` 96.5 and 90.1 ms against 86.6 and 82.0 (the deck) and 98.1 and 94.3 against 99.3 and 87.6 (viewpoint 2):
between nothing and 10 ms more, `water_rays` 6.0 to 8.1 / 3.2 to 4.0 ms. Not measured on a quiet GPU.

A hit of these rays is shaded as one seen through the water (`rtShadeUnderWater`): it sends back no image of the
sky. A glaze in water mirrors about a tenth of what it does in air, and what it would mirror is the basin; shaded as
in air, a tiled wall seen steeply from above showed the sky's colour along its length, a pale band in the water by
the wall at dusk.

The ray starts in open water. A pixel whose line of sight meets the level beyond the rectangle takes the edge's ray,
and where the scene stands in front of that place (a far wall over the level that a wave covers, a ladder's rail, a
float, the near coping), the start is chosen by what is over it: if the place is roofed within 0.5 m (inside a wall,
or under the deck behind it) and the foot of what the pixel shows is over the water, the ray starts at the level
right before that foot (the far wall's face); otherwise it starts where the line of sight meets the level, behind
the rail or the float, or at the rectangle's near edge for a pixel of the near coping. A ray that starts inside a
wall (a rectangle that reaches under the coping, as Serein Baths' does by 5 cm) passes the back of the closed mesh it
is in, up to twice within 0.5 m. Until 0.23.4 every such pixel took the ray from the foot of what it shows: every
pixel of a rail took the steel at its waterline, and the near coping's rays started under the deck behind the wall,
whose back the pool's lamps light without shadows. The waves, which choose the pixel a fragment reads, moved those
bright patches about in the water around a ladder beside a lamp. The roof is a heuristic: inside a solid taller
than 0.5 m over the level (a pillar in the water) the ray still starts inside it.

These hits are lit by every light of the frame (up to 64), not by the 16 nearest the camera that other rays' hits
take: a basin's lamps are in the basin, behind the lamps of the deck the viewer stands on. With the nearest 16 a
pool lamp was in or out of the set by where the court's swinging bulbs were that frame, and its patch of the floor
went dark and came back. The cost of the longer loop was not measured.

## Quality levels and fallbacks

| `RenderSettings::water` | Modes per side of a cascade | Cells per side of a ring | The nearest cells | The bed map and the wake map, texels per side | The scene's reflection | Caustics |
|---|---|---|---|---|---|---|
| `Low` | 64 | 64 | 0.5 m | 256 | none | none |
| `Medium` (the default) | 128 | 128 | 0.25 m | 512 | 12 steps | yes |
| `High` | 256 | 256 | 0.125 m | 1024 | 24 steps | yes |

The levels change how short the shortest waves in the textures are; the roughness of the rest keeps the light the
same on average. The foam follows the folds the textures show, so a lower level has somewhat less of it.

By device (`gpu::Caps`, `RendererEffects::water` and `waterCompute`, each fallback logged once):

- no compute shaders, or `RenderSettings::waterCompute` off: the waves on the CPU, 64 modes per side at most;
- no depth texture to sample, no 16-bit float texture arrays or R32Float target to render to, or a pipeline that
  failed: no water;
- in the path tracer's frame: no water.

`RenderSettings::waterReflections`, `waterCaustics` and `waterWakes` (all on by default) turn those parts off; the
bed map is there when an instance is marked, the view from under the water when the camera is there.
`RenderSettings::waterRefraction` (`Screen` by default, `RayTraced`) chooses how a water with an end shows its floor
([The floor by rays](#the-floor-by-rays)). A pipeline of
one of them that fails to build takes that part away, with a log line, and leaves the rest.

`RenderStats` has what was drawn: `water`, `waterCompute`, `waterModes`, `waterRings`, `waterTriangles`,
`waterHeight` (the significant wave height, m), `waterLights` (the frame's point and spot lights, which light the
water where they reach), `waterBedInstances`, `waterBedLayers`, `waterBedDraws`, `waterWash` (how high the washes
run up a shore, m), `waterReflectionSteps`, `waterCaustics`, `waterWakes`, `waterWakeSteps`, `waterWakeMap`, `waterUnder` and
`waterFloorTraced`.

## Cost

The numbers as released are in the second table, "As released with 0.21.0"; the first is the state before the
wash, the foam as flakes and the demo's sand surface.

2026-12-03 17:02, the M4 Pro, offscreen on the native Metal backend at 1920 x 1080
(`examples/demo/scenarios/water_cost.txt`: the demo's Water section with its clouds off, 3 s per setting after 1 s to
settle, two runs; GPU busy time p50 in ms, `water_waves`: the spectrum, the transform and the cascades' textures with
their mips; `water`: the copies of the image and the depth and the surface's draw, a part of `hdr`). The lagoon's rows
are with its shore: the bed map and the surf at every level, the scene's reflection and caustics at `Medium` and
`High`. The table of the morning, before parts 2 to 4 (`water` 0.87, 1.18 and 2.19 ms over the lagoon), is in
[Performance](performance.md#water).

| Setting | Triangles | `water_waves` | `water` | The whole frame (`game`) with it, without it |
|---|---|---|---|---|
| The lagoon in a breeze, `Low` | 65,736 | 0.82 | 1.43 | 4.36 to 4.37, 2.36 to 2.38 |
| `Medium` | 258,504 | 1.20 to 1.29 | 2.86 | 6.78 to 6.85 |
| `High` | 1,024,968 | 1.87 | 5.20 to 5.21 | 10.08 to 10.09 |
| `Low`, the waves on the CPU | 65,736 | 0.30 to 0.34 | 1.43 to 1.44 | 3.86 to 3.92 |
| `Medium`, the waves on the CPU (64 modes) | 258,504 | 0.50 to 0.52 | 2.64 to 2.69 | 5.72 to 5.83 |
| The open sea in a fresh wind, `Low` | 65,736 | 0.43 to 0.44 | 0.99 to 1.05 | 2.95 to 3.10, 1.58 to 1.72 |
| `Medium` | 258,504 | 0.56 to 0.64 | 2.12 to 2.28 | 4.72 to 5.06 |
| `High` | 1,024,968 | 1.30 to 1.32 | 4.35 to 4.71 | 8.03 to 8.53 |

With its shore `Medium` adds 4.4 to 4.5 ms of GPU time to a 1080p frame over the lagoon and 3.1 to 3.3 ms on the open
sea, `High` 7.7 and 6.5 to 6.8 ms, `Low` 2.0 and 1.4 ms: about twice what the surface alone took in the morning
(1.3 to 1.8 ms at `Medium`). The frame's CPU time p50 over the lagoon is 0.88 to 1.25 ms without the water, 1.92 to
1.95 at `Low`, 2.20 to 2.22 at `Medium` and 2.58 to 2.63 at `High` (1.72 to 1.73 at `Medium` in the morning; not split
between the renderer's new work, the bed's instances and the wakes' list, and the section's own). Offscreen frames
are not presented and the GPU's clock is not held up by a display, so these are costs of the work, not frame rates.
Not run in a window, on a phone, on SDL GPU's backends (no GPU timing there) or anywhere but this Mac.

**The parts**, over the lagoon at `Medium` (the same runs; `water` in ms, the first run and the second, which was
slower throughout):

| | `water` | Less than with all of them |
|---|---|---|
| All of them | 2.86, 3.18 | |
| Without the bed map and its surf (`set shores 0`) | 2.52, 2.66 | 0.3 to 0.5 |
| Without the scene's reflection | 1.96, 2.29 | 0.9 |
| Without caustics | 2.65, 2.91 | 0.2 to 0.3 |
| Without the three | 1.33, 1.56 | 1.5 to 1.6 |

**As released with 0.21.0** (2026-12-03 20:13 to 20:17, after the release gate; the same scenario, two runs, both
given where they differ), with the wash, the foam as flakes and the demo's sand surface:

| Setting | `water_waves` | `water` | The whole frame (`game`) with it | Added to the frame |
|---|---|---|---|---|
| The lagoon in a breeze, `Low` | 1.52, 1.71 | 2.08 | 6.64, 6.65 | 3.2 |
| `Medium` | 2.09, 2.14 | 3.61, 3.60 | 9.40, 9.37 | 5.9 to 6.0 |
| `High` | 2.71, 2.72 | 6.06, 6.07 | 12.89, 12.92 | 9.5 |
| `Low`, the waves on the CPU | 0.57, 0.55 | 2.08 | 5.72, 5.67 | 2.2 to 2.3 |
| `Medium`, the waves on the CPU (64 modes) | 0.80, 0.82 | 3.38 | 7.71, 7.70 | 4.3 |
| The open sea in a fresh wind, `Low` | 1.31, 1.19 | 1.16 | 4.36, 4.34 | 2.0 |
| `Medium` | 1.42, 1.33 | 2.37 | 6.26, 6.22 | 3.9 |
| `High` | 1.89, 1.98 | 4.76 | 9.61, 9.62 | 7.3 |

The frame without a water takes 3.44 ms over the lagoon and 2.35 ms on the open sea (2.36 to 2.38 and 1.58 to 1.72
at 17:02): the island's sand surface, which is the section's and not the engine's, takes 0.9 ms more of `hdr` over
the lagoon (2.02 against 1.12) and 0.6 more where only the seabed is in view. So as released `Medium` adds 5.9 to
6.0 ms of GPU time to a 1080p frame over the lagoon and 3.9 ms on the open sea, `High` 9.5 and 7.3, `Low` 3.2 and
2.0: 1.5 ms more than at 17:02 at `Medium` over the lagoon, 0.6 to 0.8 more on the open sea. Of that, `water`
itself reads 0.75 ms more over the lagoon (the wash, its foam, the wet ground and the film: its shore's part is
0.85 ms where it was 0.3 to 0.5) and 0.1 to 0.25 more on the open sea (the foam). The rest shows in ranges whose
own work did not change: `water_waves` (2.09 to 2.14 ms against 1.20 to 1.29) and `shadows` (1.32 ms with the water
at `Medium`, 0.66 without it). Not looked into: in a run that is not paced by a display a range's time includes
its wait behind work the GPU still has, so the split between the ranges is less sure than the frame's total. The
ranges that nothing touched read as in the morning (`taa` 0.40, `bloom` 0.20, `tonemap` 0.11), so the machine was
as fast as then; the runs of 19:50 gave these same numbers, and the note made then that the machine was slower was
wrong.

The parts over the lagoon at `Medium` (`water`, both runs): all of them 3.62; without the bed map, its surf and the
wash 2.78, 2.77 (0.85 less); without the scene's reflection 2.71, 2.72 (0.9 less); without caustics 3.42, 3.47
(0.15 to 0.2 less); without the three 1.59, 1.69. At night with 12 lamps over the water in view `water` is 4.46 to
4.66 ms at `Medium` against 2.85 to 3.17 without them. The second run read 5 to 15 % more than the first in the
scenario's later settings (the wake, the view from under the water, the night); the settings above agree within
0.05 ms except `water_waves`.

**With 0.21.1, after the wash and the wake were changed** (2026-12-03 21:55 to 22:00; the same scenario, the
build of 0.21.0 and the new one in turns, two runs of each, `water` in ms): over the lagoon `Low` 2.08, 2.34 before
and 2.39, 2.62 after, `Medium` 3.60, 3.88 and 3.94, 4.12, `High` 6.03, 7.28 and 6.45, 6.74; the whole frame (`game`)
at `Medium` 9.44, 10.15 and 9.92, 10.41. On the open sea, where no shore is in view, `Low` 1.16, 1.25 and 1.19,
1.21, `Medium` 2.37, 2.57 and 2.42, 2.50, `High` 4.75, 5.01 and 4.87, 5.28. So the new wash costs about 0.3 ms of
GPU time at 1080p where a shore fills the lower part of the picture (two more samples of the bed map and up to two
more evaluations of the foam's lace where a wash's foam lies, and more noise in the surf's lines) and nothing that
these runs can tell on the open sea. The runs differ by as much between themselves (the second of each read 5 to
20% more), and the ranges nobody touched agree between the builds in these settings (`taa`, `bloom` and `tonemap`
together 0.71 to 0.80 ms in all four). With the boat's wake in view `water` reads 3.55, 3.72 before and 4.24, 3.90
after, but the first run of the new build drifted in its later settings (its untouched ranges read 0.77 to 0.86 ms
there against 0.69 to 0.76), so only the second pair counts: about 0.2 ms more. The wake map's own step was not
timed apart (see below).

**With the waves over the shallows as well** (2026-12-04 00:50 to 00:56; the same scenario, the package of 0.21.0
and the build released as 0.21.1 in turns, two runs of each, `water` in ms): over the lagoon `Low` 2.08, 2.44
before and 2.67, 2.83 after, `Medium` 3.62, 5.09 and 4.40, 4.73, `High` 6.08, 8.38 and 7.54, 7.78; the whole frame
at `Medium` 9.54, 12.78 and 10.86, 11.58. The second run of 0.21.0 drifted (its untouched ranges read up to 1.01 ms
where its first read 0.72 to 0.76), and its first run reads what the evening's did (`Medium` 3.60 then, 3.62 now),
so the first runs are compared across the two sessions: where the build with the wash alone read 2.39, 3.94 and
6.45, the one with the waves over the lagoon reads 2.67, 4.40 and 7.54, about 0.3, 0.5 and 1.1 ms more at the three
levels. The lagoon is no longer flat water in this view: a sea of short waves stands on it. The surface's samples
per pixel are what they were, so the cost is probably the waves' faces that hide one another, each shaded in full
(the water has no depth pre-pass), and more folded water with foam on it; this was not measured apart. With the
shores off (no bed map, every cascade whole) the two builds agree within the runs' drift (`water_parts_no_shores`
2.77, 3.17 and 3.29, 3.01; `water_parts_none` 1.59, 1.88 and 2.15, 1.78), as they do on the open sea (`Medium`
2.37, 2.75 and 2.81, 2.62). The ranges nobody touched (`taa`, `bloom` and `tonemap` together) read 0.79 to 0.89 ms
in the new build's lagoon settings against 0.72 to 0.76 in the first run of 0.21.0: they read more when a frame's
other draws are heavier, as noted above for 0.21.0. So 0.21.1 as released adds about 0.6, 0.8 and 1.5 ms to
0.21.0's water over the demo's lagoon at `Low`, `Medium` and `High` at 1080p, and nothing these runs can tell
where no marked bed is in view.

- **The reflection's march costs where it finds nothing too**: on the open sea in the demo 0.83 ms at `Medium` (`water`
  2.14 ms with it, 1.31 without, one run). The renderer leaves the march out of a frame in which no opaque instance
  in view reaches over the water's level, but the demo's island and seabed are one mesh that is in view from
  everywhere. A game on the open sea turns `waterReflections` off. A pixel that looks steeply down (a reflectance
  under 3%) does not march.
- **A water with an end** is drawn by a fragment shader that discards what lies outside it, which costs a tile-based
  GPU its hidden surface removal: 0.2 to 0.6 ms more than the sea's own shader in the same views (1.61 against 1.43
  ms at `Low`, 3.45 against 2.85 at `Medium` over the lagoon, 2.49 against 2.11 on the open sea, measured with the
  discard in the sea's shader before the two were split).
- **The bed map**: `water_bed` reads 0.65 to 2.5 ms in a frame in which a square moves (the camera following the
  boat), nothing in the others. The demo's ground is one large mesh, drawn into both squares.
- **The wake map**: with the boat circling in the lagoon under a fixed camera, the frame's GPU time with the map and
  without it, in turns, was 6.84, 6.55, 6.40 and 6.97 ms at `Medium` and 9.69 and 10.32 at `High`: no difference
  outside the spread of these runs (about 0.5 ms). The `water_wakes` range itself reads 2.3 to 2.4 ms at `Medium`
  and 4.0 at `High`, while `shadows` reads 0.6 ms less in the same frames: the ranges' intervals overlap on this
  GPU, and that number is not the map's cost.
- **From under the water** beside the pier: `water` 1.94 to 2.25 ms at `Medium` and 3.49 to 3.79 at `High`, the frame
  4.84 to 5.68 and 7.62 to 8.43 ms.
- **Buoyancy** on the CPU: not measured (one hull in the demo; a surface plane of five `water::Surface` queries and
  Jolt's impulse per body and step).

The local lights on the water (the same runs: the pier at night in a breeze, the original scene's 13 lamps off and on, 12 of
them in the frame, their reaches of 10 to 45 m over most of the water in view): `water` takes 2.22 to 2.63 ms without
the lamps and 3.76 to 4.14 ms with them at `Medium`, 4.02 to 4.42 and 5.66 to 6.95 ms at `High`, so 1.5 ms for 12 lamps
at `Medium` and 1.6 to 2.5 at `High` (1.6 to 1.8 in the morning's runs, when `water` was 1.09 to 1.11 and 2.69 ms
there). A frame without local lights skips the loop. The cost grows with the lights in a pixel's tile (5 samples
each); nothing bounds it but the frame's 64 lights.

On the CPU (`water.water_costs`, Release, one thread of the M4 Pro, three runs): making the `Waves` of a sea state
takes 11 to 17 ms for 4 cascades of 256 modes and 2.7 to 4.0 ms for 2 of 64; `Surface::evaluate` of 2 cascades of
64 modes takes 0.30 to 0.38 ms. The renderer makes the waves of its level when the sea state changes (on the thread
that renders), so a sea state that changes every frame costs that every frame.

## Demo and tests

Run `build/release/examples/demo/quench-demo --helm` for a daylight start just off the town with the cruiser
at rest. This skips saved settings and hides the demo panels (H shows them again). In **Water**, **Drive cruiser**
or `set helm 1` starts the same ride. Hold W for power or S for reverse, steer with A and D. Release to coast.
The FPS counter beside the pause button shows the average over the last half-second of play.
Scripted captures hide it. The chase camera lags behind the turn, looks ahead into the bend
and widens the view as speed builds.
Drag to look around, scroll to zoom or press C to return behind the stern. Under way the camera returns
automatically after 1.6 seconds without orbit input. At rest it holds the chosen angle.
R restarts the current ride. F starts the next one (day, morning mist, storm offshore, night beside the yachts). **Release helm** or
`set helm 0` hands the throttle and rudder back to the panel. The helm needs scene focus.

On mobile, hold the arrows on the left to steer and those on the right for forward or reverse. Drag the
open view to orbit or pinch to zoom. The camera button restores the chase view. Tap pause at the top left
or press P or Escape for Resume, Graphics, Time of day, Weather, Next cruise and Restart cruise. Use the arrow keys and Enter
or tap the rows. Graphics has three presets and separate resolution, water, shadow, cloud and reflection
controls. Changes take effect on resume. The demo saves them separately in `cruiser-graphics-v1.txt`
in the user directory outside scripted runs. Scene reflections on the sea require Medium or High water.
Configure a separate build directory with `-DQUENCH_DEMO_CRUISER=ON` to build the demo target as
**Cruiser** (`org.quench.demo.cruiser` before any signing suffix). With no game arguments the icon starts the ride.

The preset buttons in **Water** set up seven views. The wind, camera and boat controls remain live.

| Button | Scenario command | View |
|---|---|---|
| Storm at sea | `set storm sea` | Open ocean under the [storm deck](weather.md#storms-seen-from-below), wind 19 m/s, swell 2.5 m, spindrift from high, steep crests |
| Storm cruise | `set storm boat` | The same sea following a sport cruiser with navigation lights, deck lights and bow spray |
| Island town | `set cruise town` | The waterfront in a light breeze under the Trade winds sky |
| Bowrider at pier | `set cruise bow` | A close view of the small open boat moored at the main pier |
| Day cruise | `set cruise day` | A high view of the cruiser under way in the shallows |
| Morning cruise | `set cruise morning` | A low view of the cruiser passing the island in sea mist under a nearly clear sky |
| Yacht at night | `set cruise night` | A broadside view of the anchored yacht at midnight |

**Time of day** sets the sun or moon and switches the lamps on below nine degrees of solar
elevation. The slider covers 00:00 through 23:59. **Weather** changes the sky independently.
Both controls also work from the helm pause menu. In a scenario use decimal hours
(`set time_of_day 17.75` for 17:45) and a sky name such as `set sky rain`.

**Coastal grade** defaults to 0.5 (`set coastal_grade 0.5`, range 0 to 1). It warms daylight, cools the shadows,
softens saturation and adjusts exposure and haze in the coastal views, in the cruiser and
with the Reef and Strait looks. Those two looks also shift the water toward jade through
absorption and scattering. Set the slider to zero for the original colours. The effect fades
in between 3 and 19 degrees of solar elevation and switches off at night and in the Sea mist
and Moonlit storm presets. The scenario value `coastal_grade` reports the slider setting.

**Morning cruise** starts at 44% throttle with the lamps on, a 3 m/s breeze and 0.12 m swell.
The sun sits 5.5 degrees above the horizon at a bearing of 96 degrees. Fog density falls by a factor
of e every 6.45 m above sea level, so the palms emerge above the mist. To try the mist and sparse
clouds alone, use **Sea mist** (`set sky mist`). The camera, sun and boat keep their settings.

For a view over the eastern inlet, start with **Island town** and select **Sand spit**
(`set view spit`). The ridge curves around a channel cut into the same seabed used for
shoaling and grounding. The scenario values `spit_height` and `inlet_depth` measure the
exposed ridge above and the channel below still water in metres at two fixed samples.
Below the lighthouse, the limestone shelves participate in the rendered bed. Like the
other outcrops, they have no individual hull collision shapes.

The two coastal strips use three subdivisions per ground cell along each axis.
The outer vertices follow the old grid at the seam. At scene creation
`examples/demo/sections/Coast.h` projects the chipped shelves into a height
field with 25 cm samples. It estimates how much sky the ground and rock can
see and gives the scrub a surface to take root on. The sea oats thin out
towards the water. Their blades and the shrubs' shoots bend in the island's
wind. The two broken lines of weed on the sand mark earlier high water and
stay in place as individual waves pass.

In **Island town**, use **Over the keys** (`set view keys`) to see the western
passage and the shallower eastern flat. **Patch reefs** (`set view reef`) looks
down on the sand channels. Both banks slope away over a distance that varies
along the coast. The ridges rise from that bed wherever the local depth allows
coral growth. Their crests stay submerged. Vertex alpha carries the fraction of
uncovered sand to the material, which adds fine detail before the renderer
applies caustics, refraction and absorption. The `reef_cover` scenario query
averages the growth mask over 256 samples off the west shore. The `flat_depth`
and `passage_depth` queries measure depth in metres at equal offsets from the
island's axis.

On the submerged flats, depth and slope limit the seagrass. Large beds break into clumps
and thin out on hard ground. Five beds have individual leaves near the camera. The leaves
follow a fixed bend along the local current. The same cover mask colours the silt at a distance.
Select **Bowrider at pier**, then **Eelgrass** (`set view eelgrass`) and **Seagrass bay**
(`set look bay`) for green water with a short sight line. Set Murkiness to 1 for the base look.
Below 20 cm the shader skips the dry shore and street detail.
Below 14 m it uses the base material alone. `Reef.h` plants fluted mounds and broad plates
on the rendered triangles of the hard patches. These are visual detail without separate
collision bodies or shadow casters. `coral_colonies` counts the main heads, excluding their
smaller neighbours. `reef_patches` counts active 96 m coral cells and nearby eelgrass patches. Their range scales with field
of view and render scale, with a 15% margin before they switch off. The bed colour and
ridges remain at every distance.

**At the pier** the tyres hang from lashings outside the piles, with their lower tread in the
water. The dock has replacement planks, drums with coiled lines, a hose, chairs and diving
equipment. **Outer palms** (`set view palms`) looks across the water at the outer islands.

**Eastern sound** (`set view sound`) looks between the channel marks toward a rising
sixteen-span crossing. `OutKeys.h` builds 26 islands on local grids with submerged
skirts. Their profiles feed the water bed and the boat's grounding and wave queries.
The outer groves share sixteen trees in four growth habits. Low, spreading crowns
line the shore and taller trees grow inland. Each stem reserves space according
to its width and sits on the triangulated ground. A shared mask leaves
open stretches of pale sand between the groves and rocky outcrops.
`mangroves` counts the low branching trees. `sound_depth` measures the channel
and `key_height` the second bank, in metres relative to sea level. The bridge and
markers are scenery without collision bodies or traffic.

**Coral beach** (`set view cay`) looks across the sand at the inlet. Natural
palm sites require at least 0.88 m of elevation at the root and 0.37 m at
samples 2.5 and 5 m around it. The hard waterfront has its own planting plan.
On the east dune, wind bends clumps of salt grass and scattered shoots
(`dune_shoots`) down to the edge of the bare sand. Strands of wrack mark
the high water line and stay in place as waves recede.

The six channel marks on the approach to the bridge have paired numbered faces on
bolted crossbars. Their timber piles use the landing stage finish and tidal staining.
They are scenery and have no collision bodies.

**Coral Key lane** (`set cruise town`, then `set view street`) faces the
turnoff at the arched stone sign. Follow the worn double yellow lines
and raised reflectors along the through street. The lane has low hedges,
pale edging stones and a timber pole with a curved lamp arm. The corner
houses have window frames, shutters and downpipes.

**Quay road** (`set view quay`) looks east along the road behind the marina at pedestrian height.
The curb slopes down at the two crossings and the five driveways. The asphalt and worn paint
share a surface, with raised reflectors between the yellow lines. The gutter has grates, leaf
litter and silt. Look up for the insulators and communications cables on the tapered poles.
The hydrants, sign and street fittings are scenery without collision bodies.

Around the marina, the curb mesh follows a chipped lip and a recessed joint. Sand, loose
stone and grass run along the back of the walk. The road surface uses a 1024 × 1024
linear texture generated once when the town loads (`roadMix`). The red and green channels
hold the slopes of the crushed stone, blue holds its brightness and alpha holds a field of
branching cracks. The shader samples the stone at two scales and bends the fracture field
over a wider area. The fine detail uses mipmaps. Cracks change shading without changing
the driving surface. A transverse split near the double yellow line crosses both paint
and asphalt. At the storm inlet west of the hydrant the curb loses pieces of its mesh.
The positions of the chips also guide where fragments collect in the gutter.

The middle driveway leads to the marina service yard (`BoatYard.h`). Two parked
bowriders share the launch meshes and take their transforms from their trailer stands.
The wire fence uses one repeating diamond pattern with mipmaps. The trailers, canopy,
fence and sign are static scenery. To inspect the entrance, use `set view street`
then `camera -75 4 9 -10.3 2.82 -78.3` in a scenario.

Across the road, the houses have doors aligned with their garden paths.
At the quay, a glass pane stands in front of two folded curtains. A separate
backing picks up the evening light. Farther up the island, low houses have
the same entrance, light and windows at street level. Upper and side windows
use the facade shader behind projecting timber casings and stone sills.

The plaster, limestone and wood finishes use Serein Baths' colour, packed
material and normal maps. The house mesh sets the grain along the long axis
of each piece of joinery before the lot rotates. A separate tag marks cut
ends. The balcony and its returns share corner posts. The rail carries
slatted boxes on metal straps. In `BalconyGarden.h` seven shared hibiscus
meshes adapt the Serein Baths flower profile to a low shrub. Each blade
follows its twig, and the five rolled petals and pollen column move
together. The instance supplies the flower tint. To see the boxes up close,
use `set view street` then `camera -147 14 2.5 -23.47 6.05 -67.2`.

The corner building has a café on its west return (`QuayCafe.h`). A recess behind the glazing
holds the counter and shelves. Their warm fill is local to the material. The two
lights under the awning and the lettering switch on with the street lamps. The
mural uses a single set of coordinates across the joints in the plaster. These
buildings are scenery. For a view of the terrace and mural use `set view street`
then `camera -119 -5 11 -5.3 4.05 -64.84`.

In the moonlit storm, gusts strip spray from high convex crests. Each patch scatters
droplets across the wind and samples the moving surface again at each origin. Short
streaks follow their projected velocities and narrow as the droplets fall.

**Island town** looks across the seawall toward the residential streets. Use `set view island` to
move just the camera or `set sky trades` for the [marine cloud profile](weather.md#marine-clouds) alone.
`Waterfront.h` generates the lots, terraces, jetties and distant blocks. The curved seawalls,
their gardens and the rubble at their feet follow the same contour. The camera and each shadow
cascade can cull blocks of masonry (112 m), facades and windows (192 m) separately. Each
triangle stays whole, with bounds taken from its vertices. `town_batches` counts these groups
and the pool surfaces before culling. A plan of buildings and
crowns attenuates ambient light at three heights. In `StreetPlan.h` a through street meets
the quay road behind the villas. A loop and short lanes with turning heads split the longer
blocks. Straight runs meet at rounded bends. The outer contour of the combined pavement sets
the curb, leaving the junctions open. Several houses can share a frontage. Each turns as a
unit to face its street, with space for the roof and porch checked against roads and neighbours.
The scenario reports the number of turning heads as `turnarounds` and the longest straight
segment in metres as `street_run`. The inland roads follow the bend of the key.

On the west side between Z = 212 and 308 m, the lane climbs a low bank.
Its cross sections give the crown, wheel paths,
broken asphalt lip and grassy slope their shape. The same sections place
loose stones, grass and the poles. The distance from the lip controls the
transition from tar to crushed stone in `sand.hlsl`. At each house a gravel
path extends to the end of the front walk. This is scenery without a driving
surface in the physics world. To see the lane from the road, use
`set view street` then `camera 23 3 8 -23 3.63 282`.

At inland junctions the straight runs end at common sections on either side of the
cross street. The corners use 2.4 m kerb radii. Slab coordinates follow distance
along the straight and around the arc. On the bank, selected larger hardwoods
use finer twigs and individual leaves from six shared meshes.

Along the two western rows of lots, low houses in rows 1 through 10 have window
openings with recessed panes, linen and articulated blinds. Their entrance doors
have separate rails, panels and glazing. The masonry arcades have splayed edges
and stepped capitals. The timber houses have folded metal roofs with dormers.
Each sheet uses coordinates in the roof frame so its material follows the raised
seams when the house turns. In street view, try `camera 70 3 3.36 -46.7 3.12 227.72`
for the entrance at 208 and `camera 130 11 12 -46 4.3 260` for the roof at 210.
The numbered entrances are scenery. The glass looks into a shallow recess.

The houses have recessed balconies, side wings, garden walls and gates. Some of the
waterside lots step down to rock slopes. Others have a timber deck or an exterior
staircase from a terrace to the pool. Worn paths cross the grass from the piers on
both sides of the long key. The upper floors and roof equipment break up the skyline. Distant window coverage
is filtered by the footprint of a pixel. At dusk, use `set lamps 1` to light the waterfront.
The two sloped banks use four sizes of tightly packed limestone over a broken rock surface.
The `bank_rocks` query counts the placed stones on these slopes. Each jetty has a deck of
weathered boards and a landing with fenders, ropes and a life ring. Material tags on the town
mesh distinguish timber, metal roof panels, siding, fabric, the tidal wall and fittings. Stains
run along the slope of a panel, salt and algae follow the waterline. The blue-roof house has
flower boxes and an inflatable flamingo in its garden pool. In `Flamingo.h` a continuous
surface follows the neck through the head and bill. The seams and wrinkles affect the
normals and a single print wraps both cheeks. The float drifts and rolls on the section clock.
The 13, 15 and 21 mm lines sag between neighbouring poles. A pressed housing
and a ribbed glass lens surround each street lamp. The poles unwrap the Fine Grained Wood
colour, roughness and normal scans around each taper, with the grain along its length.
The two houses with shutters have furnished rooms behind the sliding doors and
a gallery overlooking the channel. The western one has a projecting gable with
a louvred vent and a cedar shake roof. Each roof course has its own joints.
Runoff crosses several courses. At noon a blue height haze separates the far
keys from the waterfront, using the same atmosphere over land and water.

On the island's submerged sand, `lagoonShadow` filters the sun's shadow map at the waterline.
Twelve samples spread with depth, some towards the refracted sun, others closer to vertical.
This approximates soft shade below a boat or jetty. It fades back to the original shadow at
6–9 m depth and 66–105 m from the camera. It does not filter ray-traced shadows. Hull paint
picks up a diffuse wash from the water's scattering relative to extinction, the sky and sun.
This material approximation follows each boat's height and fades toward the gunwale. Both
effects switch off with the water. The light through leaves uses the backlighting option
in [Surface shaders](render.md#surface-shaders).

The pier and terrace lights are local sources. The inland windows, strips, pool lighting and
pools of light below the utility poles are material effects. The sky visibility map’s alpha
channel stores the inverse lamp footprint at the actual arm positions. The pool surfaces ripple over their own
outlines. The stepped villa has seven furnished bays with folded curtains and transparent doors.
The warm pool of light below a pendant is an approximation in room coordinates. The other windows
approximate recessed curtains with a view-dependent offset.
Only the main pier has a collision body.

**Lighthouse** looks over the keeper’s house toward the lantern room. Start with `set cruise town`
and then `set view lighthouse`. For the evening sweep, set `lamps` to 1 and either lower
`sun_elevation` below 11 degrees or set `night` to 1. The spot, bright face of the stepped
optic and translucent beam share a twelve-second rotation. `set freeze 1` holds the sweep
along with the waves. At `set clock 0` it points along +X, at 3 seconds along −Z.
The scenario value `beacon_x` is the direction’s X component. The beam approximates the
scatter in the air with a fading shell. It does not trace the air or the lens.

`LightStation.h` builds recessed openings in the tower, individual panes, the gallery,
braces and copper cap. Runoff follows the brackets down the limewash. `KeeperHouse.h`
builds the elevated board house, its electrical service and shaded undercroft. Two flights run
along its west wall with a level landing between them. The foot of the stairs sets the position
of the worn path in the ground material.
The cloth and service wires hang in fixed folds. The grass below moves with the wind.

`Island.h` builds the palms and grasses. Each palm frond carries its crosswise
direction in the tangent and its distance along the rib in the second texture coordinate.
On nearby coconut palms, date palms and low rosettes, `Palm.h` grows each pinna separately from a
tapered rib. The first texture coordinate encodes its bank (2 or 4) or the rib (6)
plus the distance along the blade. The tangent's fourth component locates the
vertex across the scan. The vertex shader unpacks these before interpolation.
To edit the four pinna profiles, old leaf base, fan segment, three broadleaf
shapes, main branch or prop root, run
[`make_demo_palm.py`](../tools/assets/make_demo_palm.py) in a separate background
Blender process as described in its header. Change the guide curves in
`build/IslandProfiles.blend`, keep the five points per curve and bake again.
The compiled demo uses only `PalmProfiles.h` and needs no Blender installation.
The palm shader reads relative frond age from vertex alpha and restores opacity. The
older ranks droop, turn straw yellow and brown, and lose parts of the rib. The five
front lots grow their large specimens individually (`waterfront_specimens`). Inland
plantings share thirty broadleaf meshes in six growth habits, twelve coconut palms,
three fan palms and four shorter date palms. Date palms have flared bases and staggered
rows of cut leaf scars. Cordylines with green, bronze and burgundy leaves fill the beds
behind the quay walls.

`Hardwood.h` grows the main limbs at different heights. For close views,
`TreeFork.h` blends the distance fields of the root flares, trunk and first
forks and extracts one surface with surface nets. The smaller branches use
tapered sweeps. The bark colour and normal maps come from the same periodic
height field. The shader blends three planes of bark across the forks.
Ordinary shoots carry 9 to 14 individually bent leaves with a folded
midrib. The fine street crowns have shorter side shoots with 6 to 9 leaves.
Mangroves carry paired blades with rounder tips. Their large prop roots branch
above the ground and the collars blend into the trunk skin. The distant version
keeps the main arches and uses a folded cutout per branch tip. A separate
random stream for each shoot group preserves the branching between levels.
The outer banks have grass and saplings in the close meshes. Their shader
uses the cover at the vertices to blend granular sand, turf and fallen leaves.

`TreeClearance.h` bounds runs of triangles in both tree meshes. At planting time the
town checks the swept bounds against the house volumes, stepped roof envelopes, poles,
lamp arms and each span of hanging cable. It tries other bearings, shelter from the
wind and smaller specimens before omitting a tree. The check covers standing trees,
excluding the low rosettes and small ground cover. These are conservative planting
constraints, without physical contact or a per-frame collision pass.

The garden trees have two levels of detail. A second pass over the same seed keeps the
shape and leaf age while omitting fine twigs and reducing the number of segments.
The fan web folds along 32 rays with free ends and a curved stalk. Its distant
version has 12 rays. A coconut frond uses 256 triangles for its rib and 12 per
pinna, up to 110 pinnae. The small rosettes use a lighter rib and fewer pinnae.
Each distant pinnate frond uses a 20-triangle cutout. Trunks and leaves switch together according to
distance, field of view, specimen size and render scale. At 50 degrees and full scale the
nominal distance for a unit pinnate palm is 67 m and for a unit fan palm or street tree 167 m.
Neighbourhood plantings stagger the thresholds by up to 9% and the
return threshold is 12% closer. The switch is discrete. Both meshes stay resident.
Distant palms keep the trunk motion and 44% of the filtered frond load. Distant broadleaf
trees keep a simplified branching structure and a single wider leaf spray per tip.
They retain the main wind bend without individual leaf flutter.
The [fixed tree views](../examples/demo/scenarios/water_trees.txt) cover the street,
outer keys and waterfront in still air and at wind speeds of 7 and 17 m/s.

The demo cooks seven [Serein Baths maps](../examples/squall/materials/CREDITS.md)
for plants, plus three each for wood, plaster and limestone. The palm trunks read colour, roughness, occlusion and normals along
the stipe. The cutouts store coordinates along and across each blade in red and green,
local brightness in blue and coverage in alpha. The fronds use the coconut scan.
The scrub uses the first leaflet of the Pachira atlas. The surface fades the scanned
colour and normal detail as the blades shrink below a pixel. The scenario value
`plant_maps` counts the seven resident plant scans.

Look up through the crown towards the sun to see the light through individual leaflets.
In `plants.hlsl` each leaflet folds across its midrib. The two sides share the fold, so
the glint moves as the frond twists. The rib transmits less light than the margins.
Sunlight through green leaves takes on a warmer tint than their reflected light.
Dry palm tips keep more of their straw colour. Cloud and branch shadows still mask the
direct light. The sky lights the undersides through the same shelter map as the tops.
The [surface shader](render.md) enables backlighting by material. Bark has none.

The short turf uses two rotated scales of a filtered 512 by 512 blade texture. The
two headlands also have windblown blades rooted on the triangles of the beach
(`slope_blades`). On the east dune, `dune_shoots` counts the tufts spreading over
the sand. Small pieces of wrack lie in broken bands across the wash.

Tree trunks bend gently along the prevailing wind. Broadleaf branches yield more
the farther they reach from the trunk. Each leaf flexes from its petiole to its tip.
The mesh stores one plus the blade length in the positive tangent sign and the
distance along the blade in UV.x. The shader uses these to vary the phase and
amplitude of the flutter and turn the leaf normal with the blade.

Each palm filters horizontal speed with the two response rates from Serein Baths
(1.25 per second for the trunk and 6.7 for the fronds). Gusts roll the fronds.
The leaflets on either side of a rib flutter separately, with the strongest
motion at their free ends. Fan segments flex out from their shared hub.
Distant palms share a speed sample per 24 m grove, staggered at intervals of 95 to
137 ms of weather time. Between 80 and 140 m from the camera the shader fades out
local eddies and individual leaf flutter in both the main and shadow passes.
The scenario values
`stem_load` and `leaf_load` report the first palm's two filtered speeds in m/s. Set `wind` to zero for still air or try 4 and 17 m/s from the same view.
The scenario value `crown_wind` samples the wind magnitude at 13 m above sea level over the
waterfront. The demo converts the sea's ten-metre speed to the speed at cloud base with
`quenchWindProfile` whenever the sky or sea changes. `wind_error` is the magnitude in m/s of
the difference between the two mean wind vectors at 10 m. Spindrift emission samples the local
wind at 2 m over the sea and varies the width of the spray along each crest.

The channel outcrops and the broken stones along the shore use the same family of clipped
shapes at different resolutions. `sand.hlsl` adds pores, fissures and a damp band near sea level.
On the three floating channel markers the paint wear, rust and marine growth use local coordinates
so they stay on the surface as the buoys tilt.

**Bowrider** (`set cruiser 0`) is the 6.4 m open boat. `Bowrider.h` follows the hull mould into a recessed
bow lounge and the cockpit. The two sides of the windscreen leave a central passage. The launches
at private jetties share the hull and carry the outboard and helm as fixed fittings. Each follows
the waves at its berth. On the player boat the wheel and outboard turn with the rudder. The throttle
moves the lever and drives the tachometer animation. The speedometer follows boat speed. Both player boats
throw short velocity-aligned drops. The cruiser lifts one curved crest per chine. Its forward
part spreads farther outboard. The mesh and the drop sources use the same arc and sea slope.
The demo samples the height at the two chines separately. A rising bow shifts the root aft and the
spray fades out as contact falls away. Each landing follows the sampled slope to the side and astern.
In `breaker.hlsl` the crests and their opacity use the same moving coordinates. The drops break off
along the rising face and fly in world space. A fast entry raises and widens the fan on that side,
with a 37 ms rise and 125 ms decay. Drops take 21% of forward speed capped at 16 m/s before scaling,
plus an outward throw and random scatter. Each side reserves 3072 particles for drops and 1024
for fine spray. Every four drops release one soft parcel with stronger drag and wind response.
Motion of the contact point itself contributes no velocity. A jump resets both sides.
Independently the planing wake feeds two bands of foam into the map below, a dense root and a
broken falling edge. This approximates the throw visually. The drops do not feed a fluid solver.
`bow_sheets` counts the visible sheets (0 to 2). Disabling wakes or water stops new cruiser spray.

**Stern view** (`set view stern`) moves the camera just off the port quarter of the current boat. It follows
the boat's position and leaves the orbit controls live. Use it after **Day cruise** for a close view of the
swim platform, the stepped transom and the cockpit through the open back of the hardtop.

**Sport cruiser** (`set cruiser 1`) switches hulls independently. The 14 m cruiser in
`examples/demo/sections/Cruiser.h` uses swept hull sections, curved tinted glazing, a teak deck, upholstered
bucket seats and an open hatch above the helm. One 4.30 m opening follows each side of the hull.
A graphite lip and seal step down 11 mm to the glass. Most parts are batched by finish. The scanner turns on its
pedestal at 24 rpm in scene time. The wheel follows rudder input. From left to right the dials show speed
magnitude, throttle magnitude, pitch and roll. The teak has cut planks, dark caulking and a margin plank.
The cruiser uses two variants of the demo surface for wood grain and gelcoat. Both shade small convex beads
in local UVs with more coverage under way and in bad weather. They fade below pixel size. At Medium and High
the demo adds screen-space ambient occlusion.
The panoramic glazing becomes more reflective at grazing angles. A 320 by 683 map of the
static shore stores colour and height every two metres. The glass samples it along the
reflected direction to approximate nearby buildings and tree crowns without a second
camera pass. It omits moving objects and fine gaps. Under Trade winds and the mist sky,
two faces of the cloud reflection cube refresh per frame. A camera cut or sky change
refreshes all six.

Its buoyancy and collisions use an 11.02 by 3.40 by 1.24 m box at 19,970 kg, excluding the overhangs.
Five transverse pairs of surface heights follow the heading. The waterplane fit weights them by local width,
so the narrow bow contributes less than the broad stern. At speed the hull responds less to the fitted slope.
The body receives a speed-dependent upward force forward of centre and separate damping forces and torques
for heave, pitch and roll, all scaled by water contact. Forward speed times yaw rate drives a roll torque
into a turn. This is a reduced model. An individual crest can still
wash over the deck. Scenario values include `boat_pitch` (degrees bow up), `boat_roll` (degrees starboard up),
`stern_clearance` (metres from the sampled surface to the centre of the aft teak edge) and `radar_angle` (degrees).

Switching boats under way rebuilds the body with the new inertia, thrust, turn radius and sampling footprint,
keeping orientation, velocity, throttle and rudder. The cruiser has its own planing wake and spray emitters
at the chines. At the pier its centre is 1.1 m farther out to clear the piles.

For a closer look, select **Bowrider at pier** and **High**. At the pier the last sun shadow cascade
ends at 60 m to keep small shadows sharp. The finish on the hull and the upholstery uses tiled maps
in the boat's own coordinates. With **Trade winds** and **High**, the island camera and the cruiser
use screen-space reflections and four ambient occlusion slices with a radius of 54 cm.
The renderer falls back to the sky for reflections it cannot resolve on screen.

**Moonlit storm** (`set sky tempest`) selects the weather separately. The demo leaves the local rain streaks off
in this preset. Low, Medium and High march the deck at 36%, 55% and 75% of each render dimension with 32, 52
and 64 steps. One cube face updates each frame after the initial six. The sky stays live while the boat moves.
The [storm deck](weather.md#storms-seen-from-below) gives the distant rain and the light below the clouds.
The cruiser uses separate surface finishes for the teak boards, enamel and upholstery. Two spotlights
under the aft cushions light the swim platform. They move with the hull and switch with **Lamps**.

To inspect a particular stroke, use the same weather clock and viewpoint in a scripted run. For example, at
1440 by 810 and the default 120 Hz script step this looks through a low bank toward a multiple discharge.

```text
section water
windows off
set quality high
set storm sea
set clock 48.8
camera 39 -8 19 -300 5.2 -1500
wait 1.51
capture lightning.png
quit
```

The demo's **Water** section (`examples/demo/sections/WaterSection.cpp`, section 20, id `water`): an island town with
a lagoon, a reef and rocks around it, a pier, a boat and three buoys that ride the waves (`water::Surface`, two
cascades of 64 modes, four points under each), and a lighthouse, all procedural. Sea presets Calm (3 m/s), Breeze
(6.5), Fresh wind (11), Gale (17) and Storm (28, with a swell of 4.5 m: waves about 8 m high), each with a swell;
looks Clear, Coastal, Silty, Strait, Sound, Reef and Seagrass bay; views Over the lagoon, On the beach, From the air, At the pier, Open sea, Into the
sun, Island town, Lighthouse and Under the water (two metres under the lagoon beside the pier: its posts, the hull from below, the sun's
lines on the sand); sliders for the wind, the swell, the choppiness, the alignment, the murk, the foam and the sun;
Hold the waves; the quality level and the waves on the GPU or the CPU. The section's camera can go under the
surface in any view (its pitch reaches 80 degrees below the horizon).

**The shore** (part 2): the island, the seabed and the rocks are the water's bed, so the waves fade over the shallows,
surf washes up the beach and breaks over the reef, the pier, the rocks and the boat are mirrored in the lagoon and
the sun's lines lie on the sand. **Shores**, **Reflections of the scene**, **Caustics** and **Wakes** turn each off.
The boat and the buoys take the same water near the shore, cascade by cascade (`water::Waves::shoals`).

**The beach** (2026-12-03): the island's coast runs in lobes and, along the beach, in cusps and small coves (a noise
of 31 m and one of 11 m move the coast by up to 7 m), and its foreshore rises 6 to 8 cm a metre, so a wash runs
metres up it. The ground is drawn by a surface shader of the demo's, `examples/demo/shaders/sand.hlsl`
(`Context::sand`): the colour texture (1.25 m a texel) holds the sand and the bed's colours and, in its alpha, how
much grass grows at a place; the shader adds the sand's grain and mottle, shells, ripple marks 0.4 m apart from a
little above the water down into the shallows (they show through the water), the band the tide left damp (darker
and smoother, up to a ragged line about 0.3 m over the level, bits of wrack along it) and the grass's ragged edge,
each fading out where it is smaller than a pixel. Without the surface the island is the texture alone, the grass
blended into it.

**Cast off** (part 3) makes the bowrider a dynamic body with a box of 2 x 0.9 x 5.8 m and 4160 kg in a
`PhysicsWorld` of the section's own, floated by `quench::Buoyancy` on the section's `water::Surface` (a footprint of
1.8 m, a third to a half of the box under water as the waves pass), stepped at 120 Hz on the section's clock and
drawn between its last two steps. **Throttle** is a thrust of up to 9 kN along the hull (about 4.5 m/s after five
seconds at full), **Rudder** a yaw rate from the speed (a turning circle of 9 m at full), a keel force holds it
against sideways motion, three springs keep its bottom off the bed and a box stands in for the pier. Its wake is a
`Scene::addWake` body moved with the hull, and above 2.2 m/s a particle system throws spray from the bow. Moored
(the default), the boat is placed on the waves by four heights as before, and a script can put it anywhere
(`boat_x`, `boat_z`, `boat_yaw`). **Follow the boat** keeps the camera's target on it.

Weather over the sea: Fair (the default), Clear, Cloudy, Overcast, Rain, Thunderstorm and Snow, presets of the
section's `weather::Weather` (cover, cloud type, precipitation, temperature, gusts, lightning) with the engine's rain
or snow drawn at the water's quality level and the lightning's light in the storm. The sky's reflection, the dimmed
sun and the grey light under a cover come from the frame as for any scene; the rain falls through the air, on the
island (wet sand) and on the water (its rings near the camera), the gusts cross the water as darker patches, and
snow lies on the island only. **Night** puts the moon where the sun's sliders point (the scene's sun with a moon's
dim, bluish light and a pale disc, over the daylight palette of a sun far under the horizon). **Lamps** switches
the shore fixtures and the lights on the selected boat. Night and the storm presets turn the lamps on.
Moving the sun below 9 degrees switches the lamps on and crossing back up switches them off in daylight.
The manual switch still works between crossings.

The main pier and village landings share the timber construction in `Pier.h`. Separate boards sit
over bearers and piles. Ladders, fenders and rescue rings mark the accessible edges. The fixtures
light the boards from the posts. The bowrider carries a short underwater beam on its transom.
There are no fixed lights on the lagoon floor.

**Anchored boats** (`HarbourBoat.h`, `HarbourBoat.cpp`). Three red flybridge boats, three turquoise
centre consoles and two 40 m yachts lie offshore. Each model shares an opaque mesh and separate
alpha-blended glazing across its instances. The cabin openings on the launches look through to
the seats and instruments. Each red pilot boat has a different registration on its aft
quarters. Round ports have flat dark panes in bolted flanges. The smaller outlets aft
use an unglazed finish. A steel access hatch covers the inboard drive. The shaft, four
blades and rudder below the keel are fixed to the hull.

The yacht has a glazed bridge, a foredeck spa, two aft terraces and
twin stairs to a swim platform. On the sun deck, three curved steps lead from the dining
table up to the bar. Both yachts share a detail mesh for the woven cords, upholstery piping,
tray and bottles. It appears within 54 m of the aft decks and stays visible out to 64 m.
The bridge has broad corner posts, a single arched window head and a level teak landing.
Nine small flat panes sit in shallow recesses along each bow. The salon glazing has a
level sill above a curved dark inset.
Behind it are shallow bays with joinery and shaded back panels. The aft doors look into a
furnished salon with its own light. The ceiling and stair treads approximate the light from
nearby fittings in local coordinates. The anchor sits inside a rolled lip above a fluted
wear plate. An opening through each aft bulwark carries two rollers. With **Caustics** on, the
paint on the fleet and the player boat picks up daylight reflected by the sea. The shader
samples the slope at the flat-water reflection point to correct the sampling position.
At grazing incidence it favours the hull normal. It compares four nearby directions from the
[wave slope field](#wave-slopes-for-custom-materials) to estimate the concentration of
light at the hull. The pattern fades between 48 and 81 m. The estimate omits occlusion of
the reflected ray and horizontal wave displacement. Nearby glazing also samples the
coastline along the reflected direction. The spa uses an animated surface without a separate wave simulation.
These background boats hold their
position and heading, tilting with four surface samples. They have no traffic logic or collision
bodies. At night, navigation lights, warm deck lighting and submerged lamps
follow the boats. Each yacht has four lamps on each side and four across the stern,
roughly 0.55 to 0.61 m below the resting waterline. Their light fades from 145 to 210 m.
The hull shader estimates the light reflected from each nearby lit patch of water and
uses the wave slopes to modulate it. **Lamps** can turn the lights off. Below 9 degrees of sun elevation or at night,
within 58 m of a yacht’s aft decks, up to four narrow spotlights cast shadows from the
furniture and fittings. Each uses one 512 by 512 map on High or 256 by 256 on Medium.
Low leaves the lights unshadowed.

`set view|sea|look|sky|quality|compute|shores|reflections|caustics|wakes|clouds|freeze|clock|sun_elevation|`
`sun_azimuth|time_of_day|coastal_grade|night|lamps|follow|sail|throttle|rudder|boat_x|boat_z|boat_yaw|wind|wind_from|swell|swell_period|`
`swell_from|choppiness|alignment|murk|foam` (views `lagoon`, `beach`, `air`, `pier`, `sea`, `low`, `under`); values
`water`, `water_compute`, `water_modes`, `water_rings`, `water_triangles`, `wave_height`, `significant_height`,
`peak_period`, `wind`, `wind_error`, `crown_wind`, `boat_height`, `boat_tilt`, `boat_x`, `boat_z`, `boat_yaw`, `boat_speed`, `boat_submerged`,
`sail`, `spray` (its particles alive), `buoy_height`, `clock`, `still_frames`, `view`, `sky`, `rain`, `snow`,
`coverage`, `next_flash` (seconds to the next flash within 8 km, -1: none), `night`, `lamps`, `lights`,
`water_lights` (the frame's lights, and those of them that light the water), `shores`, `water_bed_instances`,
`water_bed_layers`, `water_bed_draws`, `water_wash`, `water_reflection_steps`, `water_caustics`, `water_wakes`,
`water_wake_steps`, `water_wake_map` and `water_under`.

Its part of the batches (`examples/demo/scenarios/water.txt`, ctest `demo_water_<backend>`): 86 checks and two
captures, `demo_water.png` (the lagoon in a breeze, with its surf, the mirrored rocks and the caustics) and
`demo_water_sea.png` (the open sea in a fresh wind). The checks: the level, the modes of each level, the rings and
triangles, the wave heights, the boat and a buoy near the level, the waves on the CPU, off; the rain, the snow and
the storm's lightning of the weather presets; the lamps that light the water at night, the Storm sea's height and
the boat placed in it; the shore (13 bed instances in both layers of the bed map, 12 reflection steps at `Medium`,
24 at `High`, none at `Low`, each part off and on); the boat cast off (0.2 to 0.75 of its box under water, within
0.5 m of the level, faster than 3 m/s within 8 s of full throttle, one body in the wake map, the map stepped, more
than 40 particles of spray, turned by more than 10 degrees after 2 s of rudder, no map with the wakes off, back at
its mooring); the view from under the water and back. The waves are a function of the section's clock, which the
script sets; before each capture it holds the waves, sets the clock once more, cuts to the view and waits 48 frames,
because a `wait` in seconds ends a frame sooner or later depending on the time the run has behind it. The captures
are identical on SDL GPU's Metal driver and the native Metal backend and within one level on Vulkan through MoltenVK
(2026-12-03). The lagoon's golden image was renewed with part 2 (4.00 levels from part 1's on average, 10.1% of its
pixels more than 16 apart: the surf, the caustics, the rocks' images); the open sea's is part 1's (0.0001 levels
apart). Both were renewed for the release's foam and wash, and the lagoon's once more with the wash as one wash a
turn (the evening of 2026-12-03: 0.4812 levels from the released one on average, the largest difference 130, 0.79%
of its pixels more than 16 apart, on the beach and in its shallows; the open sea's did not change, 0.0000).

Tests:

- `water.*` (`tests/water/WaterTests.cpp`, 10 cases, headless, also under Node.js): the sampled waves' significant
  height against the spectrum's integral (2.686 m for 2.680 m), a calm sea and a swell alone (1.501 m for 1.500 m),
  the same waves for the same seed and after one period, the two long cascades alone as the long waves, waves
  travelling downwind (a correlation of 0.97 a moment later downwind against 0.19 upwind), sharper crests with the
  choppiness, the queries on the moved surface (the normal within 0.8 degrees of the height's slope), the
  unresolved slopes per mip level, the shoaling (a sea of 2.68 m is whole over 3.60 m of water and 0.189 of its
  long waves is left over 1 m; of the demo's storm over 2 m of water 0.098, 0.795, 1 and 1 of its four cascades,
  1.82 m of waves, and never more than the water is deep: 0.52 to 0.91 of the depth from 0.25 to 8 m; the same
  depths with 2 cascades of 64 modes; the surface with every cascade's share is the open sea's, with none flat
  water, and its cascades add up) with a water's bounds, and the costs below.
- `render.renderer_water_*`, `render.effects_water_falls_back` (`tests/render/WaterRenderTests.cpp`, 17 cases): the
  waves evaluated on the GPU and on the CPU give the same picture (0.000 levels apart on average, no pixel of 9216
  more than 12 apart); a pale bed under 0.5 m of calm water is turquoise and under 8 m blue (186 186 186 bare, 157 181
  183 and 6 113 161); a box above the water is not bent into it (none of its 786 pixels changed, no red in 2208 water
  pixels); a lamp 2 m under a calm coastal sea with nothing else in the picture makes the water glow green (25 122 100
  of 255 at 1.2 m beside it, 10 61 49 at 2.2 m, 6 35 28 at 3.2 m; 0 0 0 with the lamp off), and the same lamp 2 m over
  the water lights the water under it less (16 46 37); a bed 10 cm under a sea of 0.69 m stands dry in 3073 of 9216
  pixels unmarked and in none as the water's bed, and its bed map is drawn once; over a shelf 2 m under the demo's
  storm 5238 of 9216 pixels change by more than 8 levels in 0.4 s and none is dry (669 with every cascade faded as
  the first, the rule until 0.21.1); a lit red box of 862 pixels over
  still water has 438 pixels of image in the water at `Medium`, none with the reflections off or at `Low`; caustics
  spread a bed's light (171.7 +- 21.9 against 174.1 +- 8.6 without); a body at 4 m/s leaves foam behind it (185 188
  191 with the stern's wash of 2026-12-03, 138 143 151 before it, where still water is 34 45 73) and none ahead,
  the map stepped 181 times in 91 frames of 1/30 s, no map for a body 600 m away, at rest or with the wakes off; from 2 m under still water the sky stands in Snell's window (68 164
  215 at the zenith, 5 29 82 outside the window) and a red box 6 m away has lost its red (195 45 50 in air, 22 37 57);
  a pond of 8 m by 8 m is water in all of its 1980 pixels and in none of the 5852 outside it; the fallbacks by device;
  since 2026-12-11 `renderer_water_traces_its_floor`: a pool behind a deck, seen from 6 m away and 1.6 m up, whose
  floor has a dark strip by the near wall that the deck hides from the camera: the water by the wall shows the pale
  floor farther out with the frame's image (22 130 153) and the strip with the rays (9 20 23), and 9 m out both
  show the same (45 110 121 and 44 109 120; the native Metal backend; elsewhere the fallback is named and the
  picture does not change).
  The same numbers on SDL GPU's Metal driver and the native Metal backend (both with the Metal validation layer) and
  on Vulkan through MoltenVK with the Khronos validation layer (`render_metal_native.*`, `render_vulkan.*`;
  2026-12-03).
- `physics.physics_buoyancy_*` (`tests/physics/BuoyancyTests.cpp`, 8 cases, headless): a raft of half the water's
  density comes to rest half under (its centre within 0.1 mm of the surface after 8 s); a heavy one sinks at g / 2
  without drag and slower with it, a light one comes up; a surface raised by 1 m lifts a raft by 0.989 m and wakes
  it; with a footprint a box turns into the plane of water tilted by 10 degrees (0.16 degrees left), without one
  it stays level; only added bodies feel the water; the buoyancy from the mass (0.683 of a raft of 700 kg/m^3 under
  sea water, 0.700 under fresh water); a current of 1 m/s carries a raft to 0.506 m/s in 4 s (0.500 by the
  formula); a sleeping raft sleeps on when the water rises by 2 mm and wakes at 2 cm.
- A check mode item for a person, `water.motion` ("The sea in motion"): the waves, the colours, the foam and the
  floating things in motion, which captures do not show.

## Platforms

The gate of version 0.21.0 (2026-12-03 19:57 to 20:13, [its notes](releases/v0.21.0.md)) ran all of the water as
released, the wash and the foam included: the 13 water render cases on the Mac's three backends, in Release, Debug
and the sanitizer builds and in the iOS Simulator (both Metal backends there), the headless cases there and under
Node.js, the demo's water part with its 89 checks and two captures on the three backends, and the same part in
headless Chrome on the Mac. The wash as one wash a turn and the wake's churned water (the evening of 2026-12-03)
were released with 0.21.1, whose gate ([its notes](releases/v0.21.1.md)) ran them as that of 0.21.0 did. Before
it, that evening, they ran on the Mac's three backends in Release: `ctest -L "render|water|demo|physics|weather"`,
526 tests, none failed in three runs after `demo_water.png` was renewed on purpose (one earlier run of the same set
counted a fourth failure beside the three expected ones; its name was not kept, and it did not come back); in the
Debug build `ctest -L "water|render|physics"` (348 tests, none failed) and the demo's smoke runs; and `step web` in
headless Chrome on the Mac (the demo's batch 1168 passed, 0 failed, 49 captures within the thresholds). Not in the
sanitizer builds or the iOS Simulator until that gate. The fade by cascade over a bed (2026-12-04, also released
with 0.21.1) ran in that gate as well, with its render case and `demo_water.png` renewed once more. The user
looked at the Water section in a window on the Mac on 2026-12-04, before that last change (and found the flat
water it mends); nobody has seen the waves over the shallows in a window. What follows is the state after parts 2
to 4, in the afternoon of 2026-12-03:

- **macOS**: run offscreen on the M4 Pro on SDL GPU's Metal driver, the native Metal backend and Vulkan through
  MoltenVK, a translation layer over Metal (not a real Vulkan driver): the demo's part with its 86 checks and two
  captures and the 11 water render cases on all three, in Release; the render cases, the headless water cases and
  the buoyancy cases also in Debug, with AddressSanitizer and with ThreadSanitizer, and the demo's water part in the
  Debug build on both Metal backends (86 passed, no assertion). The surface's underside is its triangles' back face
  on all three (the Snell's window case would fail otherwise). Nobody had looked at it in a window then.
- **Under Node.js** (`wasm-node`): the headless `quench_water` cases and the buoyancy cases of `quench_physics`.
- **The iOS Simulator**: the `quench_water` cases, the buoyancy cases and the 11 water render cases, on SDL GPU's
  Metal driver and on the native Metal backend there. Not on an iPhone.
- **The web** (`tools/check.sh step web`): in headless Chrome on the Mac (WebGPU over Metal) the demo's batch runs
  the water part (the shore, the boat cast off with its wake, the view from under the water, the lamps at night)
  with the waves by compute and from the CPU, the new entries translated to WGSL; its two captures are within the
  thresholds of the Mac's Metal golden images (0.027 and 0.064 levels on average, no pixel more than 10 apart). No
  other browser, system or phone; nobody has looked at the page.
- **An iPhone, Windows**: not built or run with the water (its DXIL output has not been built). A phone's cost is
  unknown, and parts 2 to 4 about double the water's GPU time on the Mac; the demo starts phones at `Water::Low`
  with the clouds off, a guess.

## Limitations

Not built (the rest of part 4 of the [Roadmap](roadmap.md), and what the parts left out):

- **No rivers, no flow.** The water lies at one level; nothing runs downhill, along a path or with a current, and
  there is no flow map. `Buoyancy::Water::velocity` takes a current a game makes up, which the picture does not show.
- **One water in a scene**: a sea, or a pond or lake in its rectangle, not both, and not two lakes at two levels. A
  bounded water's edge is a straight cut, and its basin's walls are the rectangle's (a round or free-form pool sends
  its waves back from the rectangle around it). Its basin sends the waves back once from each wall and has no seiches
  ([Basins](#basins)).
- **Not in ray tracing**: the water is in no acceleration structure, so traced reflections, shadows and indirect
  light do not see it, and where the sun's shadows are traced the water itself is unshadowed. None in the path
  tracer's frame.
- **The waves only fade at a shore**, the long ones first. They do not slow, steepen, turn toward a beach or roll
  over: the surf is foam drawn by the depth, the place and the time, and what a long wave loses over a shelf does
  not become a bore of white water. The waves left over a shallow bed are higher than a real sea's there (up to
  0.91 of the depth in the demo's storm, where an irregular sea breaks down to about 0.6 of it). One
  `SeaState::depth` for the spectrum of the whole sea.
- **The wash is a level, not a flow**: the water's edge goes up and down a shore by the place and the time; it does
  not run around a rock, into a hollow or back down a channel, and it is no wave that arrives from the sea (a line
  of the surf's foam reaches the waterline as its wash starts, but no water is carried from the one into the other).
  A wash takes the sea's peak period whatever the beach: on a real one the time goes with the run-up's height and
  the slope, so on a flat beach under a high sea the front is fast (the largest reach of 0.45 m on a slope of 6 cm a
  metre is 7.5 m of ground in 0.38 of a turn). Its foam's travel follows the bed's slope at the pixel, not a flow.
  The lifted mesh shows the water's surface up to
  0.45 m higher than it stands, so what the shallows mirror and refract is shifted a little near a shore. By the
  numbers a wash of the largest reach tilts the level by up to about 6 cm a metre while it runs up, so a shore
  flatter than that can still show pools in a high sea (not measured). Not in `water::Surface`, the
  physics or the view from under the water.
- **The scene's reflection is the screen's**: nothing off the screen or hidden in the image is mirrored, the march
  costs its time where it finds nothing, and without TAA thin things are mirrored as a stipple. So is what a basin
  shows of its floor ([Seen to the floor](#seen-to-the-floor)): near the bottom of the screen the floor is bent less
  than it would be, and what a float or a ladder hides in the image is shown by the floor next to it (not where
  the frame traces the floor: [The floor by rays](#the-floor-by-rays)). The traced floor has its own limits: the
  rain's rings and a wake do not bend it, a place on the floor that no pixel's flat-water ray reaches (beside the
  screen) shows as the nearest that one does, the blur of the short waves is a mip level (a box, the same along and
  across the sight), and the floor's light is the rays' (local lights without shadows, as in reflections), not the
  raster's.
- **Caustics are an estimate from the surface's curvature**, not traced light: no caustic shadows of what stands in
  the water, none from local lights. The water pass only lights submerged surfaces.
  Above water a custom material can use the [wave slopes](#wave-slopes-for-custom-materials).
- **Wakes**: one wave speed (no Kelvin pattern), one shared 128 m square with finite history; they do not
  move what floats, and there is no splash when a body falls into the water or leaves it. Spray is a game's
  particles.
- **Buoyancy**: the surface under a body is a plane and the whole shape displaces water: no swamping, no planing, no
  added mass, no slamming; the wake map and the surf do not reach the physics. No velocity query on
  `water::Surface` (a game that needs the water's orbital motion takes two heights a moment apart).
- **Under water**: no shafts of light, no bubbles, no change of the sound; particles and transparent surfaces are
  drawn after the water and are not dimmed by it; the scene's shadows are not bent or rippled; the waterline on the
  lens is a rim of three pixels, not a meniscus with drops.
- **Rain and snow**: the rings are near the camera only; snow does not lie on the water, and no ice.
- **Local lights without shadows, and point and spot lights only**: a hull does not shadow a lamp's glow or glint
  (the glint of a lamp that shows as its image is hidden by what the water's mirrored ray met on the screen);
  area lights and directional lights other than the sun do not light the water. A lamp's light on the bed is the
  opaque pass's, drawn before the water and without it, and is then dimmed like the sun's (through all the water
  above the bed), so a lamp close to the bed lights it too little. A lamp's light is not bent at the surface, and
  its glow in the water does not show in what the water reflects.

Known weaknesses of what is built:

- **Nobody has seen it in motion on a screen.** Stills and offscreen recordings were looked at; shimmer, the
  foam's life, the surf's rhythm, the wake behind the boat, the crawl of the mirrored image and the repetition of
  the patches in motion are a person's to judge.
- **It costs about twice what part 1 did** where the shore's parts are on ([Cost](#cost)); nothing of it has run on
  a phone.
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
- **The bed map is drawn again whenever one of its squares moves** (every 32 m and 256 m of the camera's way), all
  of the bed's instances in reach, in that frame.
