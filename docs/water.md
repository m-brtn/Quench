# Water

Stage 16 of the [Roadmap](roadmap.md) (requested by the user on 2026-12-03, after pictures of water in a large
open-world game: a clear turquoise shallow with the seabed showing through, a coast from the air with the colours of
its shoals, an open sea with whitecaps). Parts 1 to 3 of it and most of part 4 are built: a sea whose waves follow
the wind, drawn to the horizon, coloured by its depth and by what is under it, with the sun's glitter and the foam
of breaking crests, and the same surface on the CPU for what floats on it (part 1); shores where the waves fade
and surf washes up, the scene mirrored in the water, the rain's rings and the wind's gusts on it (part 2); wakes
behind moving bodies and buoyancy for the bodies a game floats (part 3); caustics on the bed, the view from under
the surface and a water with an end, a pond or a lake (part 4). Since 2027-01-01 headlands, islands and breakwaters
shelter the water behind them ([Shelter](#shelter)), and the sea breaks on rock, rubble and quay walls
([Surf on rocks and walls](#surf-on-rocks-and-walls)). Rivers, more than one water in a scene and the water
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

What floats by the physics is under [Buoyancy](#buoyancy), calm water behind a coast or a breakwater under
[Shelter](#shelter), breaking waves at rock and walls under [Surf on rocks and walls](#surf-on-rocks-and-walls).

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

### Local colour and visibility

A single sea can hold up to six overlapping patches of suspended matter. Give each
`WaterPatch` a centre in world xz, two radii along the axes in metres and the extra
absorption and backscatter per metre at its centre. A negative value takes matter away, for water clearer than
around it, down to none.
Leave either radius at zero to disable the patch. For example, for a green inlet:

```cpp
water::WaterDesc sea;
sea.look.patches[0] = {{120, -40}, {350, 240}, {.05f, .01f, .06f}, {.01f, .02f, .005f}};
scene.setWater(sea);
const auto inlet = sea.look.at({120, -40});
```

With x and z measured from the centre in units of their respective radii, the weight is
`max(0, 1 - x*x - z*z)²`. It meets the surrounding water with zero slope. Contributions
add where patches overlap. The first three components of `at(xz).absorption` and
`at(xz).scattering` give the local totals for game effects. The CPU and shaders share
[the evaluation](../shaders/quench/WaterOptics.h). No patch changes waves, currents or buoyancy.

Use broad patches compared with the sight distance in water. The renderer approximates
a column by its surface sample. Submerged viewing rays use the midpoint of the first
20 m or the midpoint of the ray if shorter. Traced reflections sample the surface hit.
The distant sea in the sky pass has the look over a deep bed, the precipitation pass the base look.
This static field has no sediment transport. The tests `water_optics_in_world_space` and
`renderer_water_patch_stays_on_the_bed` cover overlaps and two views of the same bank.

### Colour by depth

Waves stir the bed of a shallow, so water is as a rule murkiest near a shore and clears offshore. With one set of
coefficients a murky sea has one flat colour wherever its bed is out of sight, over 8 m as over 150.
`WaterLook::deepAbsorption` and `deepScattering` say per colour how much of the absorption and scattering is left over a deep
bed. The change runs from `clearDepths.x` to `clearDepths.y` metres of depth. Both are 1 by default: the same water everywhere.

```cpp
sea.look.deepAbsorption = {1.f, .62f, .50f}; // a green coastal water that turns blue offshore
sea.look.deepScattering = {.16f, .22f, .36f};
sea.look.clearDepths = {4.f, 26.f};
```

The depth comes from the bed map (see [Shores](#shores)). For this it gets a third square, 12288 m a side, which the waves do not
read. It is drawn only while the look clears. Beyond it, and where no bed is marked, the water counts as deep. What a patch adds
stays over any depth, what it takes away is a share of what is there. `at(xz, depth)` gives a game the coefficients over a bed that deep.
Like the other squares it is drawn again whenever a bed instance changes. A game that swaps terrain tiles on the move pays for that,
which has not been measured. The test `renderer_water_clears_over_a_deep_bed` covers both ends from 60 and 4200 m.
In Cruiser: Saltbay the water pass took about 0.5 ms more of GPU time at 1920 x 1080 and 60 % on an M4 Pro.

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

- the normal from the cascades' derivative textures (anisotropic filtering, 8 taps or as many as
  `RenderSettings::textureAnisotropy` asks for if that is more, with the texture filter's mip bias on every device; the mips hide the waves a pixel does
  not resolve), and those waves' mean square slope as the roughness of what is drawn there (GGX), from
  `Waves::unresolvedSlopes`;
- the sun's glitter with that roughness, under the scene's sun shadows and the clouds' shadow;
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
- a soft edge over the first centimetres of depth at a shore. Wet sand
  darkens beneath the scene's fog. The reflection from the draining
  film fades into the same haze as the surrounding water.

Nothing here is taken from a texture file: the foam and its bubbles are procedural.

### Ray-traced sun shadows

Set `RenderSettings::sunShadows` to `SunShadows::RayTraced` and keep `shadowCascades` above zero.
The sea and bounded water follow the active sun shadow mode at every water quality. Devices without
ray queries keep using shadow maps. `RenderStats::waterSunTraced` reports a traced surface this frame.
The independent `waterRefraction` setting controls the floor of a basin.

The opaque depth prepass sees the bed or open sky through the water. After copying the colour and depth
for refraction, `water_sun_rays` draws the water grid with the same wave and wake displacement, basin
boundary and dry hull as the colour pass. Each surviving point sends `shadowRays` rays toward the sun
using the same angular radius, softness, cut-out tests and translucent tints as opaque receivers.
The nearest wave writes depth and RGB visibility into the renderer's existing depth and scratch mask.
The mask's alpha holds logarithmic view depth. A soft sun uses a 3 × 3 filter that excludes missing
samples and large changes in depth. A hard sun uses just the centre. The water reads this visibility
on both sides of the surface, before applying direct sunlight to the glitter, foam and scattered light.
Refraction continues to read the depth copied before the visibility pass.

Traced sun shadows and active Gather lighting also test how much sky reaches the water. In the
latter case the sun can still use maps. With traced shadows the test runs even without a sun,
provided the sky gives light. `waterSunTraced` continues to report just the sun. The same pass
casts one short upward ray per pixel, with nine directions over a 3 × 3 neighbourhood. The
distance to a hull, deck or overhang gives a share of sky. The estimate fades to open sky for
blockers 8 m away and for view depths of 60–80 m. Each sun channel lends one bit to that share.
It affects scattered skylight, foam and the fallback image of the sky on both sides of the
surface. Reflections that found a surface, local lights and direct sunlight keep their own visibility.

On a secondary hit on the sea, the reflected direction tests whether the sky is visible within
8 m. A diffuse gather averages many such directions and uses their visibility for scattered
skylight too. A single mirror ray tests the image alone, since a small mirror directly above
the sea reflects itself while most of the hemisphere remains clear.

### A dry cockpit

A boat can sit below a crest or bank into it. Set `WaterDesc::dryHull` from the hull pose used to draw
that frame, including interpolation, pitch and roll. The transform is rigid, centred on the dry space,
with local X across, Y up and Z aft. Give its half length and half height in metres. The five half widths
run at equal intervals from bow to stern. Keep this volume inside the hull skin and stop it before any
exposed boarding platform. Reset it to `{}` when switching away from the boat.

The sides stand upright. A hull with a vee and soles under the waterline needs more: a box as wide as
the soles shows as a hole beside the keel. Give it `keelWidths`, the five half widths at the bottom of
the volume, and `veeHeight`, the height in metres over which the sides open from there to `halfWidths`.
The cut is made at the height of each drawn point, so it also fits the waves of the wake, which the
CPU's queries do not know.

For a deck wider than the vee or steps on either side of an engine well, add up to four pairs of
`DryHull::Shelf` in `shelves`. Each uses the same local coordinates in metres from the centre of the
volume. Between `bow` and `stern` the pair keeps both sides dry from `bottom` to the hull cut's top.
It can extend beyond the transom. Leave `outer` at zero to disable a pair. With a positive `outer`,
the dry strip runs from `inner` to `outer` on each side. Set `inner` to zero for a continuous deck.
For a widening gap, `innerSlope` moves the inner edge outwards by that many metres per metre aft of
`bow`. Keep the underside of each cut within the solid part of the hull and check both steps, the
water beneath them and the gap in between while turning.

The renderer clips displaced surface points and the underwater lens against one such volume per scene.
This leaves buoyancy, wakes, CPU height queries and `contains()` unchanged. The open sea uses
`water_hull_fs` while the volume is enabled. Its discard can cost early depth rejection on tile GPUs.
With no volume the sea keeps its original shader. A crest high enough to pass over the volume remains visible.

## Shores

A scene says which of its instances are ground under the water: `InstanceDesc::waterBed` (or `Scene::setWaterBed`)
for a seabed, an island, a beach, rocks. From them the renderer keeps the **bed map**: the water's depth over the
highest such surface at a place, seen from straight above, in two squares around the camera (256 m and 2048 m a
side, 256, 512 or 1024 texels by the quality level), each snapped to an eighth of its side and drawn again only when
it moves or a bed instance changes (the timed range `water_bed`; `RenderStats::waterBedInstances`,
`waterBedLayers`, `waterBedDraws`). It holds beds from 512 m under the level to 256 m over it; beyond the larger
square, and in a scene without a marked instance, the sea is deep everywhere and nothing below is drawn or costs
anything. A water that [clears over a deep bed](#colour-by-depth) reads a third, wide square for its colour only. What stands over the water (a pier, a boat) is not marked. A water with an end has its finer square over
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

## Shelter

Without more, a sea is the same everywhere: a pier head, a breakwater or an island changes nothing for the waves behind
it, and a harbour has the waves of the open water. `quench::water::Shelter` works out the lee. A game describes the
depths on a few squares of world xz and what stands in them, and gets a **field of shares**: for every place how much of
the height of each cascade's waves arrives there. The queries of `water::Surface` and the renderer take the same field,
so a boat floats on the calm water that the picture shows.

Behind a breakwater the short chop may be the only band left. Its repeated square is then visible even
from the pier. For patches shorter than 16 m in a lee below 35% of the open wave height, the eye and reflected
rays blend in the slopes from three shifted readings on the basin's triangular grid (`quenchWaterTaps`).
The weights preserve the variance of the slopes. This reaches full strength at 9 m and 6% height. Wave positions,
breaking, foam and the height felt by the hull still come from the original simulation. Bounded basins already
shift the whole wave and do not need a second blend.

```cpp
#include <quench/water/Shelter.h>

// Once: the bay with its open sea around it, and a finer square over the harbour. The function gives the depth under
// the water's level at a world xz (m, negative: land). It is called resolution x resolution times per square.
water::ShelterDesc coast;
coast.addSquare({0, 0}, 12000, [&](glm::vec2 p) { return sea.level - groundHeight(p); });       // cells of 23 m
coast.addSquare(harbour, 768, [&](glm::vec2 p) { return sea.level - groundHeight(p); });        // cells of 1.5 m
coast.barriers.push_back({.from = a, .to = b, .width = 12, .lets = 0.1f, .reflects = 0.4f});    // a mound of rubble
coast.barriers.push_back({.from = c, .to = d, .width = 6, .lets = 0, .reflects = 0.9f});        // a quay's upright face
coast.barriers.push_back({.from = e, .to = f, .width = 3, .lets = 0.9f});                       // a pier on piles
coast.openFetch = 4000;                       // the sea stands again after 4 km
water::Shelter shelter(std::move(coast));

// Every frame, before anything asks the surface:
shelter.update(waves, dt, app.jobs());        // the game's own Waves; solves in the background when the sea changes
surface.evaluate(waves, gameTime);
surface.setShelter(shelter.field());          // height, normal, displacement, restPosition
scene.setWaterShelter(shelter.field());       // the picture
```

`surface.height(xz)` then has the lee in it, and `surface.height(xz, waves.shoals(depth))` the lee and the shallows
together. A game that keeps two surfaces (this frame's and the last one's) hands the field to both. `field().at(xz)`
gives the shares themselves and `waves.heightFrom(0, field.at(xz))` the significant height at a place (m), for the
sound of the sea, spray and the like. Call `solve(waves)` instead of `update` where the field has to be there at once:
on a loading screen or in a test.

### Describing a coast

- **Squares.** The first is the widest and needs open sea around the coast: at its edge the waves are the open sea's.
  The others lie in it, at most four squares together (`QUENCH_WATER_SHELTER_MAPS`). All have
  `ShelterDesc::resolution` cells a side (512). A finer square starts from what the wider one brings to its edge and
  takes over within its outer sixteenth, so no seam shows. Give a harbour cells of 1 to 2 m, so that its moles and its
  entrance are some cells wide.
- **Barriers** are for what is too narrow for the grid, or is not in the ground that the depth function knows. They are
  lines with a width, and a line closes also when it runs aslant through the cells or is narrower than one. `lets` is the
  share of the height that gets through: 0 for a wall, 0.7 to 0.95 for a pier on piles. `moundTransmission` gives it for
  a mound of rubble from its crest, by the formula of
  [d'Angremond, van der Meer and de Jong (1996)](https://doi.org/10.1061/9780784402429.187). Up to 0.5 a barrier is such
  a mound: the same share gets through at every angle
  ([van der Meer et al. 2005](https://doi.org/10.1016/j.coastaleng.2005.09.005)), and the waves on its two sides spread
  by themselves. Above it is a screen of piles, which takes more from waves that run through it at a slant. Give a bent
  mole as pieces that share their ends. It takes from a wave what one in a single piece takes.
- **Walls that send waves back.** `reflects` raises the chop in front of a face, by up to `sqrt(1 + R^2)` right at it, and
  lets it ease out within a few wavelengths. This adds energy and no second set of crests, so no standing pattern shows.
- **Dry ground.** Water no deeper than `dryDepth` (0.3 m) stops the waves. What the shallows take on top is the
  [bed map's](#shores), and the two multiply.
- **`openFetch`** is the distance over open water after which the sea is whole again, the swell as well. A real lee behind
  a large island reaches much farther. This is a game's switch for how far calm water may reach into its sea. With 0
  only the wind raises its waves again, by the growth of the sea's own spectrum with the fetch, and a swell that is gone
  stays away. One number seldom suits a whole coast: where it keeps the sea in the mouth of a bay it also fills a harbour
  behind its moles. `ShelterSquare::openFetch`, or a second function for `addSquare`, gives the distance by place. Each
  metre of the waves' way then counts by the number at its place, so a sea that stands again in the open part of a bay
  runs on into the arm beyond. Change it gently, over hundreds of metres, and by the same function in every square. A
  barrier takes its share of a sea that is on its way back as well. Behind a mound that way starts anew, behind piles the
  sea goes on rising from what they left.
- **Changes.** `setDesc` takes a new description, for a breakwater that is built or a fine square that follows the player
  to the next harbour. A new description or another wind, fetch or swell starts a new solution, at most one in
  `fadeTime` (4 s), and the field crosses over to it in that time. The old field stays until then.

### How it is worked out

The energy of each cascade is split into 48 directions of the wind sea and 16 of the swell, by the spectrum's own
spreading. Each of these beams marches over a square from its upwind edge, along the nearer axis of the grid, in
coordinates that are sheared to its direction. The first two cascades' waves are marched as waves as long as
they span 1.3 cells: the parabolic approximation of the wave equation, solved for an envelope a row at a time
(Crank and Nicolson). So a long wave turns round a pier head and a short one hardly does. Shorter waves are energy that
spreads to the side at the rate that diffraction gives it. The beams have unlike wavelengths, up to 30% longer or shorter
than their cascade's mean, which wipes out the fringes of a single one. Behind an obstacle the wind raises its sea again,
the short waves first, by a table of the spectrum's growth over the distance. Land takes the shares of the water beside it for eight
cells, so the water's edge has no dark seam.

The energy is added up in whole numbers, and the field is the same to the byte for any number of threads.

Errors against published solutions, as shares of the wave height (`tests/water/ShelterTests.cpp`):

| Case | Root mean square | Worst |
|---|---|---|
| A long breakwater, one swell, against Sommerfeld's solution, cells of a quarter of the wave, swell at 0, 20 and 65 degrees | 0.020, 0.015, 0.024 | 0.061, 0.036, 0.058 |
| The same with cells of an eighth | 0.013, 0.012, 0.022 | 0.033, 0.031, 0.059 |
| A long breakwater, random waves: a wind sea, a swell | 0.021, 0.051 | 0.043, 0.080 |
| A gap of one wavelength: a wind sea, a swell | 0.028, 0.032 | 0.045, 0.060 |
| A gap of four wavelengths: a wind sea, a swell | 0.046, 0.026 | 0.051, 0.048 |
| A square of fine cells beside the wide one in open water | 0.002 | 0.006 |

The random waves are compared with values read off the diagrams of
[Goda, Takayama and Suzuki (1978)](https://icce-ojs-tamu.tdl.org/icce/article/download/3297/2965/14059), figures 6, 11 and
13, for their wind waves (`Smax` 10) and swell (25 and 75). Reading them is good to about 0.02. The table for a long
breakwater is in [Silvester and Lim (1980)](https://icce-ojs-tamu.tdl.org/icce/article/download/2517/2183/10924).

### In the picture

The field is one array texture of RGBA8 texels with linear filtering, which every backend and phone has: a channel per
cascade, a layer per square and as many again for the field that it crosses over from. It is uploaded only when a solution
comes in. It scales, per cascade and together with the bed's share, the vertices' displacement, the slopes, the folds and
their foam, the far whitecaps, the surf and the washes at a shore, the caustics, and the roughness that stands for waves
finer than a pixel. So the lee is smoother and darker from the air too. Rays, the path tracer and the map of the water
close to the camera read it as well. All quality levels have it.

**Without a field nothing changes**: no texture is made, no shader samples one, and the picture is the same to the bit.

To look at the field, `shelter.setPaint(1..4)` paints the water by what is left of a cascade's waves, from the longest to
the shortest: dark blue for none, turquoise, yellow, red for all, white where walls raise more. 5 shows the first three
cascades as red, green and blue. The demo's Water section has it beside its **Shelter** switch.
`RenderStats::waterShelter` counts the squares in the picture.

### What it costs

| | |
|---|---|
| A solution of one square of 512 x 512 | 190 to 230 ms of work, there after 101, 48 and 30 ms with 2, 5 and 11 workers |
| Of three such squares | 830 to 990 ms of work, there after 430, 193 and 114 ms |
| Of three squares of 256 x 256 | 230 to 260 ms of work, there after 121, 54 and 34 ms |
| `Shelter::update` on the calling thread | under 0.1 ms |
| `Surface::height` | 0.13 to 0.14 us without a field, 0.17 to 0.19 with one |
| The GPU at 1920 x 1080, `High`, three views of a harbour in a 13 m/s wind | not to be told from the spread of the runs: `water` (6.4 to 9.6 ms) changed by -0.44, -0.09, 0.00, +0.15 and +0.19 ms with the field in five pairs of one process each |
| Memory | 1 MB a square for the CPU, 2 MB a square on the GPU |

The times are from the M4 Pro with nothing else in the job system. A busy game's background work goes slower, and a solution
may take the whole of `fadeTime` without anyone seeing it. Without worker threads (a browser without threads) the jobs run
in `JobSystem::runFor` and take their time from the frames, so prefer 256 cells there.

### What it leaves out

- The shares change the height alone. Waves in a lee keep the direction of the open sea, where real ones fan out from
  the breakwater's head, and they do not bend toward a coast over shoals.
- Each wave is marched ahead. Up to 60 degrees off its way into the shadow of a breakwater the field is good, at 75 degrees
  it has 0.02 to 0.07 of a swell where the theory has 0.10 to 0.13 (one and two wavelengths from the head).
- A bar or a reef that lies deeper than `dryDepth` stops nothing. Put a barrier on it with its `lets`.
- A wall narrower than a cell of the wide square closes there, but the calm water behind it starts up to a cell late.
  Put harbours in a fine square.
- The normal does not know the slope of the shares themselves, which is small: they change over tens of metres.
- The water of a basin ([Bounded water](#bounded-water)) has its own fetch and walls and ignores the field.
- The light that waves throw on hulls, `MaterialDesc::waterSlopes` and the far sea in the sky's cube keep the open
  sea's waves.
- Rays that are traced before the water is drawn read the field of the last frame.

## Surf on rocks and walls

The [surf of a beach](#shores) is foam drawn by the depth, and the waves fade before they reach the waterline. At steep
stone the sea does something else: the waves arrive as they are, climb the face, break on it, throw their water up and run
back off it in streaks. `Scene::setWaterSurf` draws that at every steep shore among the scene's water bed: rock, mounds of
rubble, breakwaters and quay walls. `quench::water::Surf` finds the same shores on the CPU and tells the game of every
crest that strikes one, how high the water stands on the stone and how high the stone is wet.

```cpp
#include <quench/water/Surf.h>

// Once. The depths of the game's own ground, and the walls and mounds that are not in it (the shelter's list).
water::SurfDesc steep;
steep.depth = [&](glm::vec2 p) { return sea.level - groundHeight(p); }; // m, negative: land
steep.barriers = coast.barriers;                                        // the water::ShelterDesc of above
steep.level = sea.level;
water::Surf surf(std::move(steep));

// Every frame, after the surface has the frame's waves and their lee:
surface.evaluate(waves, gameTime);
surface.setShelter(shelter.field());          // for a game with a shelter
scene.setWaterShelter(shelter.field());
surf.update(waves, surface, cameraPosition);
scene.setWaterSurf(surf);                     // the picture, with the water of every new blow

// What a game hangs on it:
for (const water::SurfBlow& blow : surf.blows())                 // the crests that struck in this update
    playBlow(blow.position, blow.speed, blow.volume);
const float wet = surf.wetAt({at.x, at.z});                      // the stone there is wet up to here (m over the level)
```

The picture takes the stone from the [bed map](#shores), so what the sea breaks on needs `InstanceDesc::waterBed`. The finder
takes it from `SurfDesc::depth` and `barriers`. Give both the same ground. `SurfDesc::of(coast)` makes the description from a
shelter's. Its squares are as coarse as their cells, so prefer the ground itself where the game has a function for it.
What neither of them shows, such as a ship that lies before the quay or a deck on piles, goes into `SurfDesc::lets`: the
share of the waves' height that gets to a place. Where it says 0 nothing strikes. An instance that stops being ground leaves
the bed map with `Scene::setWaterBed` or `SceneAssets::setWaterBed`.

Without a steep shore in reach `setWaterSurf` changes nothing, and the sea is the same to the bit. The surf ends by itself
when the last steep shore has gone out of reach: after 5 s its white water fades for 2 s, by the surface's clock. So a shore
at the edge of the reach does not blink. `clearWaterSurf` ends it at once, and a player's setting is
`RenderSettings::waterSurf` (on by default), which also covers the bursts below.

### Where a crest strikes

A shore counts as steep from a slope of 0.2 on and fully from 0.5 (`SurfDesc::steep`). Flatter ones are beaches. `Surf`
follows the steep ones around the camera in pieces of 3 m, beyond 90 m of 6 m and beyond 240 m of 12 m, out to `reach`
(640 m). It looks up the ground only where the camera comes to new places, and a barrier that lets more than half of the
waves through (a pier on piles) has no face.

Nothing runs on a timer. Each piece follows the game's `water::Surface` in front of it, with the lee and with what the
ground leaves of the waves. A crest strikes where the surface has come up fast from a trough, its water runs at the stone
and its rise slows down. So a sea that leaves the shore gives no blow, a lee gives none, a clock that stands still gives
none, and the same steps of time give the same blows. A sea that is swapped for another between two frames, or a lee that
comes or goes at once, moves the whole surface. That is no wave, and the look at the crest starts anew. Where the sea is
another in every frame, only a surface that jumps does that.

| `water::SurfBlow` | |
|---|---|
| `time`, `position`, `out` | when and where it struck: the middle of the struck line on the water, and the way from the stone to the sea |
| `speed`, `way` | the fastest water (m/s, it rises `speed² / 2 g`) and where the middle of it flies: up a wall, over a slope |
| `halfLength`, `volume` | of the struck line (m) and of the water thrown (m³) |
| `wave`, `upright`, `distance`, `serial` | the wave's height (m), 0 for a slope and 1 for a wall, metres from the camera, and a number that counts up |

| `water::SurfPlace` (`places()`) | |
|---|---|
| `position`, `out`, `length`, `depth` | a piece of the shore, and the water at its foot |
| `steep`, `upright`, `hollow` | its shape: a head that stands out has `hollow` below 0, a gully above |
| `climbs` | how many times its own height, from trough to crest, a wave runs up the stone |
| `wave` | the significant height of the sea that gets there (m) |
| `runup`, `wet` | how high the water stands on the stone now, and up to where the stone is wet (m over the level at rest) |
| `white` | how much white water lies in front of it (0 to 1), for the hiss of the surf |

The speed grows with the square root of the wave's height, in units of `sqrt(g H)` from 0.8 for a long low swell to 1.55 for a
steep front before deep water and 2.35 where the wave breaks on the stone. That begins with water at the foot five times as
deep as the wave is high and is complete at two. The speed is a little higher at a wall and in a gully, lower where the sea
runs along the shore, and ends at 21 m/s. The factors are fitted to the height of spray in the field, by the significant
height of the sea:

| The highest drops of two waves in a hundred, in heights of the sea | Here, seas of 1 to 5 m | Measured |
|---|---|---|
| a wall or a cliff in 10 m of water | 2.6 to 3.9 | 2.7 to 3.5 at 1 to 2 m, up to 5 at 3 m |
| a wall in 4 m | 3.2 to 4.4 | 5 |
| rubble in 3 m, in 6 m | 2.3 to 3.7, 2.3 to 3.5 | 5, 2.7 |

"Measured" puts together [EurOtop 2018](https://overtopping-manual.com/assets/downloads/EurOtop_II_2018_Final_version.pdf)
(run-up and the limit of impacts) with films of Japanese breakwaters (Kimura 1998 and 2002, Mori 2007, Yamashiro 2007), whose
single bursts scatter by a factor of two. The table goes by the speed of the blow. In the picture the water stays at about half of that. Waves under 0.35 m only slop against the
stone, and up to 0.9 m they strike more softly. `blowsPerSecond` (14) is the budget, the near and the hard ones first. What
strikes close beside another within 0.45 s belongs to it and adds half of its water.

Between the blows the sea slops up all along the stone. `spills()` has that small water of the last update, within 220 m of the
camera: what rises between the stones as long as the sea comes up against them, and the crests that struck beside a blow or
over the budget. `setWaterSurf` draws them with the blows, so that the water flies along the whole shore and not in single
heaps. Hang no sound on them. One voice for each makes all waves alike.

The **run-up** is the height of the wave times `climbs`: 1.25 on rubble that lets water in, 1.7 on bare steep rock, 1.3 at a
wall and less on ground that hardly counts as steep. `SurfDesc::reflects` and `ShelterBarrier::reflects` tell rubble (0.35 and
less) from rock (0.5 and more). What a [shelter](#shelter)'s field adds before a wall that sends waves back does not count.
The water then drains more slowly than the wave falls. The numbers come from
[EurOtop 2018](https://overtopping-manual.com/assets/downloads/EurOtop_II_2018_Final_version.pdf) (equations 6.1, 5.6 and
7.24), which has the run-up that two waves in a hundred pass. For the run-up of a single wave it is divided here by the height
that two waves in a hundred pass, 1.4 times the significant one.

| Two waves in a hundred climb over (`water_surf_climbs_as_measured`) | Rubble, 1 : 1.5 | Bare rock, 1 : 1 | A wall |
|---|---|---|---|
| by the height of such a wave: EurOtop | 1.25 | 1.7 | 1.3 |
| a wind sea of 3.2 m, a swell with some wind of 2.9 m | 1.29, 1.26 | 1.72, 1.67 | 1.34, 1.30 |
| by the significant height of the sea: EurOtop | 1.75 | 2.4 | 1.8 |
| the same two seas | 1.48, 1.82 | 1.98, 2.43 | 1.54, 1.89 |

In the short-crested wind sea two waves in a hundred pass less than 1.4 times the significant height, so the run-up lies below
the flume's there.

### In the picture

- **The waves come up to the stone.** With surf the bed map also holds the depth of the water close by, the way to the
  waterline and the steepness, worked out in two passes when a square moves. A wave at a steep foot is the one of the deep
  water before it. It stands up at the face by what the face sends back (0.45 of it), and ends within a few metres behind
  the edge, so a low rock is washed over and a quay's far side stays dry.
- **The surf map** is a square of 192 m around the camera, stepped 30 times a second: the foam, the air under it, how high
  the sheet of water stands on the stone and how high the stone is wet. Foam comes where a wave rises against the stone, in a
  collar of uneven width with gaps, and where a blow beats the water white or falls back into it. It runs back off the stone
  while the sheet drains, turns in eddies, goes with the wind and is gone within tens of seconds. It is drawn as
  [wakes](#wakes) are. Beyond the map the collar stands for its average, and the way a shore faces is read over a whole texel of the bed map.
- **Wet stone.** A pass over the image darkens the stone of the water bed as high as it is wet and gives it a broken shine, with
  white water where the sea beats against it. As soon as the wave drops away the water on the stone is clear: it runs down in
  low, long folds that glitter. Where the normals of the rock turn from pixel to pixel the film lies over them, smoother and
  duller than they are, and on a sheer face it has the shape that the bed map knows: each facet with a mirror of its own
  glittered like crumpled foil. It works on what has been drawn, whatever shader drew it, and leaves alone what is not the
  bed (`InstanceDesc::waterBed`): a hull at the quay, a bollard, people. Stone that the bed map does not know stays dry. It
  dries over minutes.
- **The surface has motion vectors** (open seas, with temporal anti-aliasing or upscaling): each pixel of the water follows its
  waves, so the foam on a wave that rises is not drawn out into strokes.
- **What a blow throws up** is drawn after temporal anti-aliasing and upscaling, so nothing smears it. The water goes up in
  tongues. Each leaves from a piece of the line with its own way, speed and width. One stands highest and the others fall off to
  both sides of it. Between them the crest only slops. A tongue is one card that turns to the eye, 8 to 30 of them a burst.
  A tile of a sheet that is made once tells where a tongue has water and how it is lit, six tongues in all, also mirrored.
  Games do this with the frames of a simulation ([Wukong's water](https://80.lv/articles/wukong-s-spinning-staff-water-vfx-powered-by-ue5-s-niagara-liquigen),
  [splashes made ahead in Killzone 3](https://www.sidefx.com/community/guerrilla-games-killzone-3/)). Here the sheet has no frames.
  A tile holds the **velocities** of the water. Under one drag and one gravity a drop has flown its velocity times one way that
  is the same for all, less one fall that is the same for all. So the card that grows by the one and sinks by the other
  moves every place on it along the true path of its water, at any frame rate and without a step between two frames.
  **No picture grows with the tongue.** A picture that is drawn larger loses its detail and becomes a blurred little cloud.
  What one sees are single drops, worked out at each pixel in three grids of cells that the card carries along. A drop's width is given in
  metres and stays, and its edge is as sharp as a pixel at every distance. From afar there are fewer and wider ones, never under
  about 0.8 of a pixel in radius. At the stone they lie so close that they are one white body, with lumps that have a light and
  a shaded side. As the tongue grows the body tears from its rim in lumps, the drops part and fly in flocks, and late in the
  flight they shrink, until the sea or a stone hides them. Nothing appears in the air. What hardly rises has no body, only drops.
  The water takes the sun and its shadows, the clouds' shadow, the sky's light and the haze. Against the sun its thin places glow
  and the thick ones are dark. Before a wall the air stands, so the wind carries it only a little.
  The highest tongue of a burst reaches about half of `speed² / 2 g`, from a third to two thirds of it. The air holds it back, and hardly
  any tongue leaves with the full speed. With higher ones the bursts were too massive for the waves that made them. Far scenery that `DistanceDetail::blur` softens leaves the thrown water before it crisp.
  Until 2027-01-02 a burst was made of soft round puffs, which looked like steam from nearby and like blurred balls from afar.
- **White water before the stone stands in heaps.** Water that has just been thrown about boils in domes of some metres with
  lumps on them, which change within seconds: the surface rises and sinks there by up to some decimetres with the height of the
  sea, and its foam takes the light by them. The pattern of that foam is filtered by the width of a pixel rather than by its
  length, which from a boat is many times as long. By the length it was one smooth sheet.
- **The path tracer** shows bursts in its live frame only. A mean that converges stays free of them, as of rain and particles.

A game can throw up water of its own, for a hull that lands or a rock that falls:

```cpp
scene.burstWater({.position = {at.x, sea.level, at.z}, // the middle of the struck line, on the water
                  .out = {side.x, side.z},             // across it, away from what was struck
                  .way = {0.2f, 1.0f, 0.0f},           // where the middle flies
                  .halfLength = 2.0f, .speed = 7.0f, .volume = 0.6f,
                  .spread = 0.42f});                   // rad, how far it flies to either side of `way`
```

`time` is the moment of the blow on `View::time`'s clock, by default the next frame's. The looks follow from these numbers, the
`seed` and the age alone. Of more than 192 in the air the oldest are forgotten. It needs no steep shore and no `Surf`.

The sheet (768 x 256 texels with four smaller levels, 1 MB) is made in small pieces, one a frame, from the first
frame with a steep shore in reach on. Water that flies before it is ready (a burst without any shore) has the rest made at
once.

| `RenderSettings::water` | The surf map, texels per side | Bursts in a frame |
|---|---|---|
| `Low` | 256 | 32 |
| `Medium` | 512 | 64 |
| `High` | 768 | 128 |

`RenderStats::waterSurf` and `waterBursts` say what was drawn.

### What surf costs

Graphics time on an M4 Pro at 1920 x 1080 with `Water::High`, in a game's bay of 4 km (`RenderStats` names the passes so). Each
view was measured with the surf and without it in turns, and each number is a median of four or five turns:

| | A mole from 15 m, 1.5 m of sea | The same from 55 m | A cliff from 35 m in a storm | A cliff from 40 m, a usual day |
|---|---|---|---|---|
| `water_surf`, the map | 0.29 ms | 0.27 ms | 0.27 ms | 0.33 ms |
| `water_stone`, the wet stone | 1.28 ms | 0.39 ms | 0.94 ms | 0.55 ms |
| what it adds to `water` | 1.3 ms | 1.3 ms | 4.2 ms | 0.2 ms |

The thrown water, measured on 2027-01-02 in two other views of that bay, the old and the new way in turns, each a median of three runs:

| `water_bursts` | A mole in a fresh sea | A cliff in a storm |
|---|---|---|
| soft puffs, until 2027-01-02 | 1.27 ms | 0.54 ms |
| tongues | 0.18 ms | 0.19 ms |

The heaps of white water, which came with the tongues, add 0.3 ms to `water` in both views.

The wet stone costs by what it covers of the image, and the sea itself by the foam that it shades. The bed map works out its shores again where its squares move, and when a
part of the bed changes its level of detail.

### What surf leaves out

- **Nobody has judged the bursts of tongues and the heaps in a window yet.** They were looked at in offscreen stills and films
  beside photographs, in daylight and in a storm, not at night.
- A tongue is flat. A camera that flies round it close by sees the card turn.
- **The depth at the foot decides how high a blow throws, not whether there is one.** In deep water before a wall a real sea
  mostly rises and sinks without a burst (EurOtop: below `h² / (Hs L)` of 0.23 some waves hit). Here the steepness of the front
  alone decides.
- `water::Surface` does not know surf. It fades the waves over a steep foot as over a beach and has none of the reflected
  height, so a body that floats at a quay's face moves less than the picture there. `Surf` corrects its own places.
- The waves that the stone sends back add to the height and bring no second set of crests.
- The view from under the water and the sea that rays meet read the plain depth of the bed.
- In a bounded water there is no surf, and its surface has no motion vectors.
- The heaps of the white water are in the picture only: `water::Surface` does not know them.
- The collar of shores farther off than `reach` ends with the surf. Raise `reach` where a camera looks at far rocks from the
  open sea.
- The speed, the volume and the foam's life are estimates.

## The scene's reflection

At `Medium` and `High` (`RenderSettings::waterReflections`, on by default) the water mirrors what stands over it, not
only the sky: from each pixel a march along the reflected direction through the depth of what was drawn before the
water (12 steps at `Medium`, 24 at `High`, growing with the distance, up to twice the pixel's distance plus 30 m, up to
eight long steps after them, each 1.8 times as far out as the last and 6 km at most, then five halvings to the place
where the ray goes behind something), and the copy of the image there in place of the sky's reflection. The long steps
are for shores and mountains, which are wide and deep (five steps and 900 m until 2026-12-24). Until 2026-12-22 the march ended without them, and with it the image of an
island 200 m away: on a line across the water, a dark pool of trees before the beach and plain sky in front of it. This screen-space march shows only what the image shows: nothing off the screen, nothing hidden behind something
else, no water in the water (it is drawn after the copy), fading out toward the screen's edges. At the left and the
right edge that holds for what stands within some 40 m only. A shore farther off runs on past the side of the screen:
a ray that the tilt of a wave takes over the side meets the outermost column of the image (`kWaterBeside`: up to 0.3 of
the screen's width away). Until 2026-12-24 it faded there too, and before a dark hill the water ended in two upright
bands of bright sky, a twelfth of the screen wide each. Where the march
finds nothing, the sky cube's reflection stays. A bank whose foot on the screen lies behind something near (the wing
of a seaplane, a rail) is looked for up the image: the first place that shows something farther than the point where
the march lost sight of its ray stands in for it, unless the sky comes first. Where the near thing covers the whole
spread of the waves' tilts, the search goes on up to its edge. Both searches end at the same 6 km: until 2026-12-24
only the march had an end, and mountains 2 km off were mirrored under the wing of an aircraft and nowhere else. (Until 2026-12-23 the sky's light stood
there: a bright patch of sea under a wing, before a wood.) `RenderStats::waterReflectionSteps` is 0 when it is off, and in a
frame in which no opaque instance in view reaches over the water's level (nothing to mirror; not while the camera is
at or under the surface, where the march also draws the mirror under the water). A pixel whose reflectance is under
3% (a steep look down) does not march.

The steps are far apart, so something thin (a pier's deck seen edge-on, a mast) is met by some pixels' marches and
missed by their neighbours'. With TAA each pixel's march starts at a different place in its first step from frame
to frame (a cycle of 16 frames) and the accumulation resolves that into a soft image; with FXAA or without
anti-aliasing the starts are fixed and such an image is stippled.

For an open sea, enable `RenderSettings::waterReflectionFilter` to keep the image of a hull or a low
shoreline together in short waves. The switch defaults to false. It applies to Medium and High with
scene reflections enabled. It reuses the four wave samples to form a second slope for the reflected
scene. The shortest waves lose influence with distance and the size of a pixel on the water. Swell,
wakes and rain still move the reflection. The sky, sun glints, refraction and wave displacement keep
their existing detail. The scene ray follows the long-wave normal and leans towards the viewer as the sky
lobe does, by the 0.62 of the slopes' spread that the image takes (`kWaterImageSpread`): of the waves that a pixel
does not resolve, the eye sees more of those that face it. Until 2026-12-30 the ray had no lean. The crests then
mirrored the foot of a shore as bright threads, with torn scraps of its image between them. On still water the
lean vanishes and the image is unchanged.

Pixels inside and outside the reflected silhouette share the full wave normal for Fresnel. The
scene ray keeps more of the short slopes near the camera. The slope left out of the ray softens its
contribution towards the sky, particularly along the view direction and away from contact with the
water. The same weight applies to a screen hit and a traced hit. This keeps fine ripples visible
across a broad hull image without marching a second ray.

What is near the camera hides the shore behind it from the image, so the sea has nothing to mirror there: a wing
changed the water under it, and so can a mast, a cabin or a pile. The search up the image above can only guess. With
`RenderSettings::waterNearReach` over 0 (metres, 0 by default) the open sea keeps a second image and depth. The solid
instances that lie wholly within that distance of the camera are drawn last: the sea copies the frame before them and
once more after them. The march reads both. It meets the near thing in the first image, so a hull keeps its own
reflection, and where the ray passes behind that thing it goes on in the second. It needs `waterReflectionFilter`,
`Medium` or `High` and a camera over the level. Instances with `waterBed`, plants, transparent surfaces and what
native lists draw (cluster pages) are never taken as near. `RenderStats::waterNearInstances` counts what was, 0 when
the frame has one image.

The second image costs two more full-size copies, and the main pass no longer starts from the depth of the ray tracing
prepass. In Cruiser at 2560 x 1440 with a render scale of 50% the frame took 0.2 to 0.4 ms more (p50, native Metal on
an M4 Pro, offscreen, 2026-12-24). Two limits: it still shows only what is on the screen, and geometry that occlusion
culling dropped because the near thing covers it is missing from the second image too.

The filtered screen march starts with a small variation fixed to the water's rest coordinates. It projects
the ray origin and direction once and can finish above the highest visible opaque bound with a metre to
spare. This keeps the original spacing and the first step past the bound for intersection refinement.
A hit near the waterline can use a single bilinear sample. As the reflected footprint grows, Medium
takes two samples and High takes four within 2.4 pixels of the hit. The nearby ray-query path uses
the same scene direction. A miss still falls back to the screen march and then the sky. Thin objects,
disocclusions and geometry beyond the edge of the screen can still interrupt an image.

With the filter on, two more things shape the image on the open sea:

- **Ripples near the eye.** The last cascade ends at waves of decimetres, and what is shorter was roughness alone, so
  water beside a quay was as smooth as glass between its waves. Within some tens of metres the shortest cascade's own
  slopes are read twice more, about 4.2 and 6.7 times shorter and turned to both sides of the wind. They take their
  share out of the roughness, so the light on the mean stays. They bend the mirror image, the sky and the view into
  the water.
- **An image drawn out by the waves.** Waves finer than a pixel spread the reflected directions up and down much more
  than sideways. That makes the long streaks under a mast, a quay or a low island. The march follows the lowest ray of
  that spread to find what stands there, then takes the mean of several places up its front. What of the spread meets
  nothing sees the sky.

A water with an end mirrors the scene only where it is a mirror (since 2026-12-11). One ray a pixel stands for the
whole reflection of the pixel: where the waves a pixel does not resolve spread it widely, or the waves it does
resolve turn the ray by much from one pixel to the next (a storm's chop a few pixels long), each pixel's ray meets
a palm or misses it by chance, and the image broke into a grain all over Serein Baths' pool in its squall, new in
every frame. The scene's image is taken by `1 - smoothstep(0.03, 0.10, v)`, where v is the variance of the
unresolved slopes plus the squared change of the resolved slope from pixel to pixel, and the sky's light, which is
filtered by the roughness, shows in its place; where that is 0 the march is not made. A calm or rippled pool
mirrors its court as before (Serein Baths' clear day, rain and overcast); its squall's and thunderstorm's chop
shows the sky. This variance gate is specific to bounded water.

### Ray-traced reflections on nearby water

Enable `RenderSettings::waterRayReflections` alongside `waterReflections` at Medium or High.
It defaults to false. The feature needs ray queries and the hit shading pipelines. It works with
either shadow mode and either floor mode. Check `renderer.effects().waterRayReflections` for
support with the current settings and `renderer.stats().waterReflectionsTraced` for the actual pass.
The GPU range is `water_reflections`.

The displaced grid supplies a direction and eye distance per visible water pixel. The direction
includes the same slopes, ripples and wakes as the final draw. A ray can reach geometry hidden
from the camera or beyond the screen edge if the instance is in the acceleration structure.
The traced image fades to the screen-space result between 44 and 64 m using the longer of the
eye-to-wave and wave-to-hit distances. Beyond 16 m the pass skips waves reflecting 3% or less.
Misses use the usual screen-space and sky paths. Rough water breaks up the reflected image.
Underwater views retain the existing view through the surface.

The pass uses two full-resolution RGBA16F targets (about 32 MiB at 1920 × 1080) plus the
ray scene and its hit materials. Check GPU time and memory on the target device before enabling
it by default. The rays see scene geometry only. There are no recursive water reflections.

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

### The light the waves throw back

The sun that a sea reflects lights what stands over it: the moving net of bright threads on a hull's shaded side, a
quay wall, the underside of a bridge. Set `MaterialDesc::waterLight` on materials near the water:

```cpp
render::MaterialDesc hull;
hull.waterLight = true; // reserves texture 3 and params[3]
```

It runs with an open sea, a sun over the horizon and `RenderSettings::waterCaustics`, in a frame in which such a
material is in view. The renderer throws the light of a grid of 128 x 128 facets of the frame's own waves along their
reflected rays and adds up where they land. The result is one RGBA16F map (520 x 260) with a tile each for the waves of
some metres and of some decimetres. Its four channels hold the net after 0.3 m of the way up and 2.7, 7.4 and
20 times as far, so it is fine and sharp by the waterline and wide and soft at the sheer. All materials share the map.
It is drawn in the timed range `water_waves` (8 draws a frame).

The light has its own share by the surface's side and the sun's height: the most where the reflected rays strike the
surface, less on the sides that face the sun already, little on a deck. A low sun counts as 22 degrees high for the
rays' way, or the net would have dissolved before it met anything. It fades out from 3 to 6.5 m over the water.
A gain of 2.6 makes up for an exposure that is set for daylight.

- Leave texture 3 unset. Do not combine it with `waterSlopes` or an emissive colour, which use the same places.
- A custom surface gets it through `quenchShade`. `quench/WaterLight.hlsli` has the functions for one that wants the
  net itself, while `quenchMaterial.coat.w` is over 0.5.
- The water that the light came from has to lie in the sun by the clouds' shadow and the shadow maps, so a pier's
  shade sends no net. With `IndirectLight::Gather` the screen's probes answer instead: how much of the way down to
  sunlit water is free. A hull gets no net inside then, and none on the side that shades its own water.
- Ray-traced sun shadows without the screen's probes have nothing to ask and leave this light out. Basins, ray hits
  and the path tracer do without it too.

### The water as rays meet it

Hulls, glass and the diffuse light of the screen's probes see the sea through rays ([Rendering](render.md)). The water's
grid is not in the ray tracing structures. A ray that comes down to the water ends there, and `RaySea.hlsli` works out
what it finds: the sky's image on the waves of the water's own textures, the sun's glitter, what the water and its bed
send back, the foam and the milky water of a wake.

Close to the camera the rays know the water as it stands (since 2026-12-23). `water_near_fs` draws a map of its height
over the level with the wakes in it, of the foam on it and of the air that a hull has beaten into it: a square of 48, 64
or 96 m at `Low`, `Medium` and `High`, 0.75 to 0.375 m to a texel. It is the fifth layer of the waves' slopes and is drawn
with them (`water_waves`), only in frames whose rays shade what they hit, and not for a water with an end.
Beyond the map secondary rays use the level of the water. On the open sea the [path tracer](render.md#path-tracer)
refines the camera ray with two samples of the displacement field. The first estimates where the wave
crosses the ray and the second accounts for horizontal motion. The correction takes over gradually at
the map edge and fades as the pixel width grows from four to ten significant wave heights. It is
bounded to one significant height vertically and a quarter of the distance along the ray. Both path
modes use the same wind patches as the ordinary water for short waves and roughness.

- Before this the level stood for the water everywhere. A hull in the trough of a wave then lay under it, and its rays went
  on through the water to the bed: cloudy patches in the light and in the image on its sides, which changed with the waves.
- The rays of a mirror's picture end in the first face of a wave that turns to them, as the eye's do, so waves hide each
  other in a window. They look for it in ten steps between the height of the crests and the depth of the troughs. The rays
  of the diffuse light take the height of the place where they come down.
- A wake's foam and its milky water show in the hull beside them and light it.
- Test: `renderer_mirrors_meet_the_waves`.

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
- **Wind patches** (`WaterLook::windPatches`, 0 to 1, off by default; `windPatchSize`, 160 m). From high up single waves are smaller than a
  pixel, and an even roughness makes the sea one smooth gradient. With this the open sea has fields of wind and lulls of
  about 40 m to 500 m, longer along the wind, that drift with it and change shape. They calm or roughen the short waves
  per pixel, each size only while the pixel resolves it. The light that the water scatters back also follows the
  slopes of the waves and, a little, the patches, for the view from straight above. The sizes and strengths are chosen by eye.
  Shading only, as the gusts. It needs no weather, and a water with an end has none.
- **The white of a gale**. The marks of folded water count every wave. In a strong wind the short ones fold all the
  time and everywhere, so foam by those marks was an even scatter of white spots that flickered from afar. From 13.5
  to 19 m/s of weather wind at 10 m open water changes over to foam of its own (`waterGaleFoam`). It breaks where the waves
  of some metres and more press the water together now: in ragged fronts on their crests, in groups, with dark sea
  between them. Where they did so in the last seconds thin strands are left along the wind, over water that the
  bubbles make paler. A sea lower than half a metre and basins keep the foam of the marks. Over shallows only what the bed
  leaves of these waves breaks, the rows fade out with the longest of them, and the surf adds its own foam. Old foam lies
  in long rows downwind over crest and trough alike, and from the air these show where the wind blows. Each of the
  patterns fades to its average as its lines get narrower than a pixel. Near the camera the foam is the froth of the
  wakes. The pattern drifts with the wind. It approximates the appearance of foam and does not transport it. Wake advection and boat physics are unchanged. The photographs of forces 8 to 10 in the
  [Beaufort scale](https://en.wikipedia.org/wiki/Beaufort_scale) show the fronts and the strands from a ship. See also
  [Holthuijsen et al., figure 1](https://doi.org/10.1029/2012JC007983) and
  [Callaghan et al.](https://doi.org/10.1029/2012JC008147) for observations.

Snow does not lie on the water or change it.

## Water current

Set `water::WaterDesc::current` before calling `Scene::setWater`. The current is a uniform horizontal
velocity in world XZ, in metres per second. It is independent of the wind. Its default speed is zero.

```cpp
water::WaterDesc sea;
sea.current = {.velocity = {0.5f, 0.0f}, .turbulence = 0.25f,
               .affectsWakes = true, .affectsParticles = true, .affectsBodies = false};
scene.setWater(sea);
```

- **Wake transport.** The renderer uses `wakeVelocity()` to carry existing crests, foam and entrained
  air. Fresh stamps stay at the hull. Turning off `affectsWakes` stops transport while wake formation
  and decay continue. `turbulence` (0 to 1) adds local swirls to foam and entrained air only.
- **Particle transport.** Add `particleVelocity()` to the emission velocity of selected froth and
  bubbles. For a custom stream, integrate it over each elapsed step. It returns zero when
  `affectsParticles` is false. Other emitters, including rain, keep their own motion.
- **Hull response.** With `affectsBodies` enabled, use `bodyVelocity()` for `Buoyancy::Water::velocity`
  and subtract it from the body's velocity for keel drag, steering and wake speed. Ground contacts
  still use world speed. A game can ignore the current for individual bodies or keep this switch
  off for an entire strategy map.

The wake grid accumulates displacement at each simulation step and scrolls by whole texels.
The fractional displacement moves its world origin. This avoids resampling the previous texture
for every small movement. A paused clock adds no displacement. The existing wake map boundaries
and step limit apply. Swell, whitecaps and shore foam remain driven by waves and depth.
There is no bathymetric flow solver or automatic coupling to every physics body.

## Wakes

A fast hull can set `WakeDesc::planing` from 0 (default) to 1. Going forward it takes effect as the hull climbs out of
the water: from a Froude number (its speed over the root of gravity times its length) of 0.45 on, all of it from 1. For
a hull 4.8 m long that is between 3.1 and 6.9 m/s. Up to 0.42.0 it began at 1 m/s and was complete at 5 m/s for every
length, and a boat that coasted to a jetty drew the wake of one on the plane. Two crests part from the stem and widen
toward the chines. In the wake map each step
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
displacement, stern wash and earlier track alone. The Water demo uses the loads from [BowSpray](#bow-spray) for
all three hulls. Each chine responds to immersion, wave impact and turning acceleration.

The optional last argument of `Scene::setWakeWithLoads`, `WakePropellers`, lets a boat supply
one or two jets independently of the bow and of hull speed. Give the surface outlets in world
xz metres, a shared horizontal direction pointing downstream, the port and starboard thrusts
(0..1, reduced for screws clear of the water) and the plume radius in metres. For a single
outboard use the port outlet and zero starboard thrust. Reverse the direction for astern thrust.
Omitting the argument or using a zero radius restores the generic stern wash.

For submerged drives set `port` and `starboard` to the downstream rotors' XZ positions,
`rotorY` to their world heights and `run` to the horizontal distance to the boil.
A positive run moves the surface source downstream. Up close, the water shader follows
the sightline used to show the screws and shades the rising stream before reflection.
It draws up to four submerged streams within 42 m. The surface map continues beyond
that distance. The default zero run keeps the supplied positions as surface outlets.

Each active jet raises a widening, pulsing crest between shallow return troughs in the same
wave map as the bow. At each step the shader deposits the change in this profile. It also
pushes foam and entrained air down the core and out towards the edges. Earlier crests travel
and disperse with the map after a turn or throttle cut. Both screws share the hull's stamp.
A running propeller can churn water even at zero hull speed.

On the plane a drive with little surface lift leaves most of its air below the surface.
The map adds this air at the moving outlet. It stays on the curve described by the drive
when the helm goes the other way. The estimated share of the shallow sheet's outward
velocity carried by the air falls from 55% to 7% between 0.36 and 0.95 seconds after the
bow passes. The water current still carries the whole track. Cutting power ends new input
at that drive while the old track keeps moving and fading.

`WakePropellers::lift` (0..1, default 1) says how much of that crest stands over the sea. Lower it for a jet that a
game draws as a body of its own, such as the stream of a pump: its foam stays in the map, and no mound covers it.

`WakePropellers::foam` (default 1) says how white the wash is. 1 suits a screw deep under a hull. From about 2.5 the
track is one band without gaps: a pump's jet, which is all froth where it strikes the sea (about 2.6), or a small
outboard that blows its exhaust out through the hub behind a slow boat (about 4). The band lies where it was left, so
it falls behind at the boat's speed and thins into threads after some lengths. Eddies of metres wind only the wash of
drives with a `radius` over about 0.3 m. A narrower one follows the drive's course more closely.

Water that leaves the lower edge of a planing hull's transom fast enough does not close against it. Tell the scene
where that edge is with `Scene::setWakeTransom(wake, {edge, halfWidth, depth})` every frame (`edge` in world xz,
`depth` under the sea around the hull in metres, 0 while the stern flies). From about 1.6 to 3.2 times the square root
of gravity times the depth the transom comes out dry, and the drawn surface dips to the edge. The bottom is taken as a
V, deepest at the keel and at the sea's level at the ends of the edge. Gravity closes the hollow in 0.61 times the root
of the beam over gravity, as measured behind a model on the plane
([Gray-Stephens, Tezdogan and Day 2020](https://www.mdpi.com/2077-1312/8/7/516), figures A2 to A4): 3.5 m astern of an
edge 2.24 m wide at 12 m/s. In the
hollow the water is a clear sheet, smoother than the sea around it. Its sides are ruffled. Bubbles from the hull's
bottom hang in it as a pale veil, and froth as fine as sand lies on it, dense beside the drives' wash and sparse
farther out, as on photographs of motor yachts under way. The froth and the veil are drawn for the nearest dry transom
within 60 m of the camera, and fade where a pixel no longer resolves them. `Scene::wakeHollow(xz)` gives the depth of
the hollows at a place for what a game puts on the drawn water. Physics does not read them.

The wake map lets go of each cross section of that water once, as the edge passes over it: the V as deep as the edge,
and beside it on either side a shoulder. The two shoulders hold three quarters of the water that is missing in the V.
The rest has flown off as spray. The load on each chine scales its shoulder by up to half, and a ruffled lip makes it
uneven along the track. On the plane the water already runs together as it leaves the edge, at 0.9 times the edge's
depth times the root of gravity over the beam. That speed was fitted to the heights measured in the same paper.

From there on the waves of the map do the rest. Gravity closes the hollow, and the water heaps up into one ridge where
its sides meet. It stands highest 1.6 to 1.8 times the root of the half width over gravity after the edge has passed,
about six tenths of the edge's depth over the sea. The ridge parts into two crests that run outwards and leave shallow
troughs beside the track. Behind the model the ridge stood 1.0 to 1.9 times as high as the edge was deep, so the drawn
one is **about half as high as the measured one**. The hollow shortens with the speed: behind a runabout at nine knots
the water is level again after about a metre and a half.

Farther out, the load on each chine also controls how much spray lands in the water on that side.
Short impacts leave separate fans along the track. The spreading crests and the fans share the
same map, so both can cross an older wake.

```cpp
const glm::vec3 edge = pose * glm::vec4(0.f, keelAtTransom, halfLength, 1.f); // local -Z is forward
scene.setWakeTransom(wake, {.edge = {edge.x, edge.z}, .halfWidth = 1.f, .depth = std::max(0.f, seaLevel - edge.y)});
```

Two sheets of foam spread out from the chines, in fingers of uneven length with gaps between them towards their lip.
The generic stern wash spreads by diffusion.
The outward flow starts on either side of the jet, leaving two lanes of clearer water.
Metre-scale patches in world space vary the landing width and the speed of that flow.
The wake map carries both foam and entrained air outward and dilutes them as the sheets stretch. As the current
slows, the outer bands thin in patches. Their age is estimated from distance behind the bow and
forward speed. The loss accumulates in the map so the track remains in the water through turns.
Fresh foam raises the rendered surface by up to 17 cm, scaled by the square of
its cover and fading out on coarser rings. The shading normal includes the same slope. This is a surface effect. It applies no lift to a physics body. Set
`WaterLook::whitecaps` (default 1) to tune crest foam independently of wakes and surf. The overall foam
control still scales all three.

A game names the bodies that move through the water: `Scene::addWake(WakeDesc)` (the part in the water as an ellipse
along the heading: `halfLength`, `halfWidth`, `draft`, and `foam`, a scale for what it churns up) and every frame
`Scene::setWake(wake, position, forward, speed)`. The renderer simulates their waves and foam in the **wake map** (the
timed range `water_wakes`): a square of 128 m (256, 512 or 1024 texels a side). By default its centre lies
32 m ahead of the camera. For a single moving hull with planing enabled, the centre shifts toward a
point 12 to 32 m astern (the shorter the hull, the farther) between 1 and 4 m/s forward speed. This keeps
the wake in view on a fly-in.
The map returns to camera tracking between 200 and 320 m horizontal distance from the hull.
Two 16-bit float targets take turns at 60 Hz (three steps a frame at most).

**The waves.** Long waves outrun short ones: over deep water the square of a wave's frequency is gravity times its wave
number. So the waves of a hull fan out behind it instead of keeping the shape they were made with. Each step
pulls the water back by its height times its wave number, which the shader reads from 40 texels around it, up to 20
texels away, after the idea of Tessendorf's
[iWave](https://jtessen.people.clemson.edu/reports/papers_files/Interactive_Water_Surfaces.pdf). The weights of these
texels follow that law within a tenth on average for waves from two to a hundred texels long (0.5 to 25 m at `Medium`).
Longer ones run too slowly. The waves are absorbed at the rim. Calm water keeps 93% of its vertical velocity per second
and wears the short waves down by 0.02 m²/s. Water full of bubbles churns, and its eddies wear them down by up to
0.40 m²/s more. A crest whose height times its wave number passes about 0.44 cannot stand: from 0.25 on its rise is
braked.
The damping, the breaking and the eddies are estimates.

Up to 0.42.0 every wave travelled at 1.6 m/s. The section of water set down behind a stern then kept its shape, and the
trough in it ran along with the boat as a trench, at nine knots as well. Foam was taken out of the troughs, which drew
them as dark grooves.

**The hull.** A hull presses the water down with its weight: in the middle of its ellipse by 1.5 times its draught,
easing to nothing at the rim. That moves as much water as a V bottom of the same draught which fills four tenths of the
box around it. The water rises where the hull arrives and comes back where it leaves. A slow stern drags dead water
along: there the pressure reaches astern as if the hull went on for half its length (an estimate). Without this tail the
water would close as an ideal fluid does and heap up against the transom. On the plane the tail is gone, and water that
has left a dry transom is no longer pressed. A body at rest (slower than 0.05 m/s)
with idle propellers writes nothing.

**The foam.** Behind its stern, in an ellipse that narrows from 1.25 times the hull width at zero planing
to 0.34 times at full planing, a body churns up foam and beats air into the
water from 0.6 m/s on (all of it from 3 m/s), at a rate that goes with its speed over its length, so the stern leaves
the same cover at every speed: the foam unevenly from place to place (a noise of the place in the world: clumps, not
a band), the air evenly. Foam also rises on the crests that are too steep to stand (from 0.21 of the height times the wave
number on), as unevenly, behind a hull that goes fast for its
length: from a Froude number of 0.26 on, all of it from 0.55. A 6.6 m sailing boat reaches those at four and at nine
knots, so at three knots she leaves a smooth wake and the thread of froth of her outboard. Troughs do not foam, and no
crest breaks under the hull. Both spread by an area a second, the same on a map of any size (the foam 0.06 m2/s, the air
0.25), and fade, the foam by 4.5% a second and the air by 2.5%; the air is the map's fourth channel. Water with air in it
keeps turning over: eddies of one to two metres carry both along, which tears the edges of a jet's track and mixes
the lanes between the sheets and the track. A drive's white water strays from its axis and lands in bursts. Behind a
dry transom the hollow closes from its sides, and the water that falls in there churns. The surface reads
the map: the waves lift the vertices where the grid is fine enough to show them and tilt the normal. **White water**
that a hull or a drive has just thrown up is thick: heaps of half a metre and less with round outer edges, each with
its lit side and its shaded one, the creases between them darker. From some metres away the heaps are rough with clots
of about 4 cm, no two of a size, and the water shows through the pits between them. At arm's length (a pixel under
about 3 mm) the clots flatten and the bubbles themselves show, a centimetre across and less. On the steep side of a
wave these last two fade: they lie on the map and would be drawn out into fur. Out of the sun (after sunset, under a
heavy sky, in a hull's shadow) the sky's cube shapes the heaps: the side that faces the glow over the horizon takes its
light. As it thins, bubbles of three sizes (about 0.8, 0.3
and 0.12 m) open in it, the small ones first, and eddies wind what is left: a net, then threads and flecks. Between
the threads lies silk, soft strands that the water shines through. It travels with the water. **Air in the water**
lies under the foam as a veil. The path through the water is estimated at 1.5 to 2.8 m
looking straight down, longer at low angles according to the refracted direction.
It gives the bubbles the colour of the surrounding water (milky turquoise over the clear sea).
The air also smooths the short waves (half their roughness
at full cover). Bubbles scatter the light returning through the water before the sky and sun reflect
at the interface. Only the foam on top covers those reflections. It gathers a little on high crests and thins a little
in the troughs: foam floats up and down with the waves. Reflected views use the same scattering and the mean cover of the foam.
This leaves a pale track that outlives the foam on it. (Until 2026-12-23 the veil was mixed from the
scattering tint and cut into puffs, and thin foam vanished instead of opening. The user found the track murky beside
the version before. As released with 0.21.0 the foam came from a narrow stamp behind the middle of the hull and from the
ridge the wave equation leaves behind a stern: one thin, sharp white line behind a boat, which the user found to
look like a drawn stripe.) The 16 bodies nearest the camera write into it; the map is made when the first one moves
inside its reach and released 30 s after the last one did, its waves eased out over the last 6 s of them
(`RenderStats::waterWakes`, `waterWakeSteps`, `waterWakeMap`; `RenderSettings::waterWakes` off: none).

**The track.** Around the wake map a second one, the **trail map**, keeps the foam and the air of the tracks in a square
of 768 m (512, 768 or 1024 texels a side, two targets of 4.7 MB together at `Medium`), without waves. It is
stepped ten times a second, in the same timed range. Where the two overlap it takes over what the wake map holds. It
keeps that when the wake map moves on with the boat, and hands it back to water that comes into the wake map again.
Its centre lies 192 m astern of a single planing hull under way, otherwise 154 m ahead of the camera, and
follows within some seconds. Foam and air fade as in the wake map: the foam is down to a tenth after 50 s and the air
after 91 s. A boat outside the wake map draws a plain track straight into the trail map. It is released 150 s after the
last body within 384 m of the camera has stopped. Bounded waters do not read it.

Displacement and surface slope fade over the last 24 m at each edge of the wake map. There the foam and the air cross
over to the trail map. The track beyond lies on the sea's own waves.
Buoyancy reads the underlying sea, so none of these waves lift what floats.

### A blow on the water

`Scene::strikeWater` strikes the sea once: a hull that lands after a jump, or anything that falls in. It needs no wake
and no body.

```cpp
scene.strikeWater({.position = {at.x, at.z}, .along = {bow.x, bow.z}, .halfLength = 3.f, .halfWidth = 1.f,
                   .depth = .25f, .foam = .7f});
```

The water gives way in an ellipse and stands up in a ring around it, so that nothing is added to the sea. The waves of
the wake map carry the ring outwards. `foam` whitens the ellipse, torn towards its rim, and leaves some air under it. The white
water comes up over `rise` seconds (0.35), from the middle outwards: whole patches that stood there from one frame to the next
caught the eye. Take longer for water that falls back over a while, and 0 to have all of it at once. With
`depth` 0 the blow leaves foam alone, for thrown water that falls back. The blow goes into the map with the next frame
that steps it. Up to 16 can wait or come up at a time, the oldest are forgotten for more. `RenderStats::waterStrikes` counts
the new ones of a frame. A blow
outside the wake map (64 m to each side of its centre) is not seen. It needs `RenderSettings::waterWakes`. Buoyancy does
not read these waves.

[`quench::HullSlam`](../include/quench/physics/HullSlam.h) in `quench_physics` says when and how hard a hull strikes.
It is headless and applies no force: the hull's own model already has it. Step it once per physics tick with the hull's
length, beam, draft and deadrise, the `BoatDynamics::Motion` of the body and the function that gives the water at a
point. The bottom is a V at four stations, each side by itself. While a section goes in, from the touch of its keel
until its chine is under, the wetted width sinks through the water and pushes it aside
(H. Wagner's entry of a wedge, 1932, compared with measured
[wedge-slamming pressures](https://arxiv.org/abs/2011.10378)).

| `HullSlam::Impact` | |
| --- | --- |
| `count` | the blows of this side so far. A new number is a new blow |
| `running`, `age` | the bottom is still going in, and since when. The fields below grow until it ends |
| `speed` | m/s at which bottom and water met |
| `volume` | m³ pushed aside |
| `place`, `halfLength` | the middle of the struck line at the chine, on the water, and half its length |

Below 1.6 m/s (`quiet`) bottom and water part softly and nothing is reported, and from 2.6 m/s (`hard`) every litre
counts. A boat that runs in calm water or heaves slowly gives no blow. Call `reset()` after moving the body to
another place. The volume follows from the geometry of the V and holds for a hull that goes in with nothing under it to
slow it. It leaves out the water that piles up beside the section, which Wagner's theory adds.

The engine draws the pit, the ring and the foam. The water in the air is the game's: launch it in proportion to `speed`
and as much of it as `volume` says.

### Bow spray

[`render::BowSpray`](../include/quench/render/BowSpray.h) in `quench_render` draws a
breaking sheet and small ballistic drops at each shoulder. The wake map carries the foam
that spreads on the surface. Both layers respond to the same port and starboard loads.
A boat throws a cloud of drops. The sheet is dense where it leaves the hull and thins out to
single drops towards its lip and over its crests, so nothing of it hangs in the air as a ribbon
or a net. The drops keep their size and fly on with the water while the sheet grows and shrinks.
Drops finer than a pixel turn into a veil of the same cover. A hull of the `Displacement` profile
pushes a lower, shorter roller of dense white water instead, whose lip comes apart in tufts.
Both were drawn after photographs of [boats at speed](https://unsplash.com/s/photos/speedboat-splash)
and of [large yachts](https://unsplash.com/s/photos/superyacht-bow-wave).
The sky lights the sheet as it lights the foam on the sea, so the one runs into the other without
a step in brightness. Where the sheet falls back into a wave it fades out over some decimetres
([soft edges](render.md#soft-edges)), and so do its folds where they are seen from the side.

Call `BowSpray::addSurface(renderer)` once per renderer and pass the resulting surface
to `spray.create(scene, surface)` once per hull. Check both results. A null surface
selects drops alone. The optional third argument caps drops per side (3072 by default).
Use the same profile and scale for the wake and the spray. The default scale is one
on each axis. Set X for beam, Y for height and Z for length relative to the reference hull.

| BowSprayProfile | Reference | Spray onset to full strength |
| --- | --- | --- |
| `Runabout` | 6.4 m open boat | 1.6–7.0 m/s |
| `Planing` | 14.6 m sport cruiser | 1.8–8.6 m/s |
| `Displacement` | 40 m yacht | 1.3–6.8 m/s |

```cpp
// Once at creation, with a matching render::BowSpray spray for this hull.
const auto profile = render::BowSprayProfile::Runabout;
const auto wake = scene.addWake(render::BowSpray::wakeDesc(profile));

// Once per frame. sampleHeight(xz) returns absolute world Y, including sea level.
const auto loads = spray.update(scene, {.profile = profile, .hull = pose, .speed = speed,
                                        .dt = dt, .density = settings.particleDensity,
                                        .enabled = settings.waterWakes && settings.water != render::Water::Off,
                                        .jumped = teleported}, sampleHeight);
scene.setWakeWithLoads(wake, position, forwardXz, speed, bowContact, loads);
// After moving the camera, before rendering the scene.
spray.finishFrame(scene, eye.y < sampleHeight({eye.x, eye.z}));
```

Supply a rigid waterline pose with local −Z forward and +Y up, signed through-water
speed in m/s and simulation seconds. A lifting bow moves the roots aft. The outer
side of a turn carries more spray. At rest or in reverse the sheets disappear and
the last drops fall back. The visual `WakeDesc::planing` weight controls foam and
slope in the map even on a displacement hull. It has no effect on buoyancy or trim.
Call `reset(scene)` when reusing the effect for another boat, and `remove(scene)`
if retiring it before its scene. The wake has its own lifetime.

### Propeller wash in the Water demo

The bowrider's outboard produces froth on the surface and a stream of bubbles underwater
as soon as the player opens the throttle. The stream turns with the motor, changes direction in
reverse and fades as the propeller leaves the water. Each underwater parcel keeps its exit
direction as it spreads, slows down and rises. The [wash shader](../examples/demo/shaders/propwash.hlsl)
samples the density of air at three points along each viewing ray through the parcel.
Turning off wakes disables both effects. Crossing the surface restarts the layers for the new view.
[The outboard scenario](../examples/demo/scenarios/water_outboard.txt) exercises these transitions.

The [twin drives](../examples/demo/sections/TwinDrive.h) use the same local hub transforms for
the propellers and their jets. The sport cruiser steers both stern drives, each carrying two
counter-rotating propellers. The 40 m yacht has two inclined shafts with five-blade propellers.
Its rudders turn independently of the shafts. In forward gear, each jet bends once it reaches
the rudder. The hull uses one throttle, combined thrust and assisted yaw. The two streams
are visual effects and apply no additional force.

Each jet keeps up to 40 parcels at 20 ms intervals. On the Sport Cruiser, the two
streams begin at the downstream rotors. The water shader traces their first 1.3 m
below the surface and the wake map carries the foam downstream. The same parcels
survive a dive through the surface. The Bowrider and yacht sample parcels in the
underwater view and add short bursts of froth at the surface. Switching boats
clears the old wash.
[The twin-drive scenario](../examples/demo/scenarios/water_drives.txt) checks idle, rotation,
both jets, surface foam, reverse and the wakes switch.

### Running trim in the demo

The [standing start scenario](../examples/demo/scenarios/water_planing.txt)
measures hull pitch and height in calm water. On the two smaller boats
the shaft line sits below the centre of mass, so thrust pitches the boat up
even before it has gathered speed. As forward speed increases, the demo uses
speed divided by the square root of gravity times beam to vary lift, drag and
pitching moment. The curves are tuned to these hulls. They release as the
boat leaves the water and supply no planing lift in reverse. The yacht keeps
its displacement model. The visual spray profile is independent of these forces.

In a turn the Sport Cruiser uses speed and yaw rate to choose a target
bank. Roll torque follows the error in heel and damps the roll rate.
The minimum turn radius grows with speed squared. On all three boats,
an inverted deck cuts power and disables the helm. The demo reduces the
buoyancy factor over six seconds, keeping water drag and seabed contact.
Press **R** to relaunch. The [capsize scenario](../examples/demo/scenarios/water_capsize.txt)
checks hard turns, inverts the hull with the keys held and verifies sinking
and recovery. These flooding rules belong to the demo.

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

## Boat dynamics

`quench::BoatDynamics` in `quench/physics/BoatDynamics.h` supplies force and
torque for a rigid body. Create one persistent instance per craft. The host
steps gravity and collision response. Apply the returned world force at the
centre of mass and the world torque once before each fixed physics tick.
Skip `Buoyancy::apply` on that body while using the hull stations.

Give the component the body's mass in kg. Positions are metres from its
centre of mass with positive X to starboard, Y up and negative Z forward.
Use the orientation from local to world, world velocity in m/s and angular
velocity in radians per second. Return water height in world coordinates
and current velocity for each sample. Wind points downwind in world space.

Return in `velocity.y` how fast the surface rises at that fixed place: with
`water::Surface`, the height now less the height on the last frame, over the
time between them. Heave and pitch are damped against the surface under the
hull, which comes up as the waves pass and as the hull runs up their slopes.
Damping against still water would hold a fast hull down until it cuts through
the crest. The water also pushes square to its surface along the hull, so a
climb costs way. Roll stays damped against still water. When a frame takes
several physics ticks, move the height between the two frames' surfaces as
well: a sea that stands still for a frame and then jumps throws light boats.

- A hull carries a relative share of total displacement across six samples.
  Set `centre` on its equilibrium waterline and `draft` to the design immersion
  of the hull. A catamaran has two offset hulls, each sampling its own wave
  heights. A dry station loses both lift and drag. A positive `planingSpeed`
  enables speed-dependent lift. Use zero for a displacement hull.
- Afloat, a hull resists a drift and a turn in proportion to its way through
  the water, and hardly at all at rest, where only the drag of the flow across
  it is left. So the size of a turn at a given helm changes little with speed.
  A drift ahead also swings the bow further across the flow. From a third of
  `planingSpeed` up to that speed this gives way to the hold of the chines,
  which does not depend on the speed ahead. Leave the angular damping of the
  physics body out of the yaw at low speed: a constant share a second is
  several times what the water does to a slow boat.
- A foil at a fixed angle resists leeway. A positive steering lock makes it
  a rudder. A hull without any foil may wander at a crawl or keep turning after
  the helm is centred, as jet boats do. A foil of a few hundredths of a square
  metre or less under the stern stands for its strakes and ride plate and holds it.
- Each sail sees the apparent wind at its moving centre of effort,
  including rotation of the hull. The lift and drag approximation loses drive
  head to wind. Automatic trim is limited by the sheets, with a dead band
  around a dead run. `canvas` scales area independently of the drives.
- Each drive has its own signed demand. A propeller loses thrust as its disc
  leaves the water. A jet needs a wet intake. Its nozzle steers the discharge
  and a reversing bucket redirects it while the pump keeps spinning forward.
  At full power, the static value `jetSpeed` sets hydraulic power equal to
  half the product of water density, nozzle area and the cube of that speed.
  The solver subtracts the incoming momentum at the intake. On each step,
  `Drive::exitSpeed` (m/s) and `Drive::massFlow` (kg/s) give the discharge
  before the bucket diverts it. Use them for a nozzle jet, including the
  interval where the bucket brings net thrust close to zero. A dry intake
  or a propeller reports zero for both fields.
- `Drive::idle` keeps a waterjet's pump turning without demand, as a share of
  full shaft speed (about .16 for an engine that idles at 1300 rpm). The bucket
  then hangs where it cancels the thrust, and the nozzle still steers, at rest
  only without `gateSteers`. At zero, the default, a jet boat cannot steer with the throttle released.
  `Drive::rpm` remains the shaft speed on demand.
- `Drive::gateSteers` says that the reverse bucket rides on the steering nozzle
  and turns with it. Astern the stern then follows the helm, as with an outboard
  or a car, and at rest in neutral the helm does nothing. Without it, the
  default, the bucket stays with the hull and the bow follows the helm ahead and
  astern. Owners describe [Yamaha's boats as the first kind and Sea-Doo's as the
  second](https://jetboaters.net/threads/reverse-steering-yamaha-vs-seadoo.36859/).
- A planing hull pushes its flat transom through the water when it goes astern.
  Its drag there is that of a plate of .6 of the beam times the draft, an estimate.
- `Control::balance` shifts the weight relative to the buoyant support, in
  metres towards starboard. Use the crew's transverse displacement times
  their share of total mass. This changes the righting moment while the
  hull is in contact with water. It applies no airborne correction.
- The total includes `Loads::air` and `Loads::propulsion`. Those fields are
  diagnostics. Use the signed load of each drive for wake effects. Reset
  sheet angles, shaft speeds and bucket states when replacing a boat.

The model uses approximate polars, uncoupled sails and sample-based hydrostatics.
It omits sail shadow, elastic cloth, cavitation curves, flooded compartments and
the true submerged hull mesh. Games provide grounding, damage and capsize policy.
The parameters need tuning for the intended hull and loading.
The side loads of a hull afloat come from a regression over ships (Clarke, Gedling
and Hine, 1983), which are longer for their beam than motorboats, and have not
been compared with a measured boat.

The [ORC VPP documentation](https://orc.org/uploads/files/Rules-Regulations/2026/ORC-VPP-Documentation-2026.pdf#page=37)
informs the treatment of individual sails. The [dynamic sailboat model](https://tuprints.ulb.tu-darmstadt.de/8471/7/sailboat_model_irsc.pdf#page=4)
describes the local flow at each foil. The [ITTC waterjet procedure](https://www.ittc.info/media/9667/75-02-05-031.pdf#page=7)
describes the momentum balance. The [HamiltonJet design manual](https://propulsionhydrojet.com/wp-content/uploads/2019/03/HJ-Designers-Manual-Eng-2013-HQ-Print-1.pdf?x46517=#page=5)
illustrates steering and reversing. No measured performance curves are shipped.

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
backend that has run it (below). Not built: shafts of light under water, bubbles, a change of the sound, the bending
of shadow rays through waves, particles and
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

| `RenderSettings::water` | Modes per side of a cascade | Cells per side of a ring | The nearest cells | The bed map and the wake map, texels per side | The trail map | The scene's reflection | Caustics |
|---|---|---|---|---|---|---|---|
| `Low` | 128 | 96 | 0.5 m | 256 | 512 | none | none |
| `Medium` (the default) | 128 | 128 | 0.25 m | 512 | 768 | 12 steps | yes |
| `High` | 256 | 256 | 0.125 m | 1024 | 1024 | 24 steps | yes |

Every level shows the waves that a boat has to cross: `Low` has the modes of `Medium` and saves on the maps and on what
the light does in the water. Up to 0.47.2 it had 64 modes and 64 cells. All the waves were in its textures, but the
shorter ones of each cascade with little more than two texels to a wave, which the filter halves, and on cells too large
for them: seen from a boat in a storm the crests close by were lower and the middle distance was nearly flat
(`renderer_water_low_keeps_the_waves`). The levels still change how short the shortest ripples are; the roughness of the
rest keeps the light the same on average. The foam follows the folds the textures show, so a lower level has somewhat
less of it. Without compute shaders every level has 64 modes.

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
`waterFloorTraced`, `waterShelter`, the squares of a [shelter](#shelter) in it, and `waterSurf` and `waterBursts` of the
[surf](#surf-on-rocks-and-walls).

## Cost

The numbers as released are in the second table, "As released with 0.21.0"; the first is the state before the
wash, the foam as flakes and the demo's sand surface.

2026-12-03 17:02, the M4 Pro, offscreen on the native Metal backend at 1920 x 1080
(`examples/demo/scenarios/water_cost.txt`: the demo's Water section with its clouds off, 3 s per setting after 1 s to
settle, two runs; GPU busy time p50 in ms, `water_waves`: the spectrum, the transform and the cascades' textures with
their mips; `water`: the copies of the image and the depth and the surface's draw, a part of `hdr`). The lagoon's rows
are with its shore: the bed map and the surf at every level, the scene's reflection and caustics at `Medium` and
`High`. The table of the morning, before parts 2 to 4 (`water` 0.87, 1.18 and 2.19 ms over the lagoon), is in
[Performance](performance.md#water). The rows of `Low` in this section are from before it had the modes of `Medium`. In a storm in
the bay of Cruiser: Saltbay that took 0.3 ms more for `water_waves` and 0.5 ms more for `water` at 960 x 540 (2027-01-02).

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
  GPU, and that number is not the map's cost. These runs are from 2026-12-03. Since 0.43.0 a step reads 41 texels of the
  map instead of five, and the trail map is stepped ten times a second. **That was not measured.**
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

Run `build/release/examples/demo/quench-demo --section water` to explore Sand Cay. Launch with
`--helm` for direct control. WASD controls throttle and rudder, C changes the camera, R restarts
the run and F cycles the weather and route presets. B cycles the boats at the helm. The **Boat model**
selector in the panel also switches between the bowrider, sport cruiser and motor yacht.
Scenarios can use `set model bowrider`, `set model cruiser` or `set model yacht`.
Changing hulls under way preserves the controls and motion and replaces the displacement and wake profile.
The yacht returns to anchor when another model is selected.

In [Drive the Cruiser](https://m-brtn.github.io/Quench/?--helm), start with **R** and
hold **W**. The Sport Cruiser and Bowrider lift their bows under thrust. As speed
builds the hull rides higher and the bow settles. The 40 m yacht remains in
displacement. Release **W** to coast. Follow the [bow spray](#bow-spray) and
[wash from each drive](#propeller-wash-in-the-water-demo) as the boat slows.

The helm uses one motor voice per
drive and two water voices for the bow. At idle the Bowrider has three voices, the
Sport Cruiser and the yacht four each. Press P to pause. Switching boats fades the
previous sources out. To compare engine load and boat speed independently, use
[Audio → Listen](audio.md#procedural-engines).

In **Weather**, choose **Sunrise**, **Sunset**, **Moonlight** or **Thunderstorm** to change
the lighting and sky in the current view. The preset sets the clock once. Adjust **Time of day**
afterwards to move the light. The moon uses the night gradient so the daytime atmosphere
does not redden the horizon. For the full cloud bank use volumetric clouds at the helm.
**Rain & lightning** keeps the current time. **Storm cruise** also changes the sea and launches
the boat. The corresponding sky commands are `set sky sunrise`, `set sky sunset`,
`set sky moonlight`, `set sky tempest` and `set sky storm` for rain with lightning.
The `water_skies.txt` scenario visits all five settings.

| View | What to look for |
| --- | --- |
| Across the channel | A close palm on Sand Cay and the wooded eastern cay beyond the channel |
| Lagoon and Air | The shallow bank, sand hook and channel by the red buoy |
| Reef | Broken coral ridges, seagrass and channels that deepen into open water |
| Beach and Strand | Wind in the canopy and the wash across shells, twigs and wet sand |
| Lighthouse | A rotating lens and beam when Lamps is on at night or near sunset |
| Buoy | The marker rising and tipping with the CPU wave samples |
| Boat and Yacht | The player vessel and the motor yacht |
| Open sea, Into the sun and Under the water | Changing sea states, reflections and attenuation |

Choose **Across the channel** to enable the [distance controls](render.md#distant-detail).
The nearby palm frames the opposite shore. Toggle **Distant blur**, **Reduce distant trees**
and **Rest distant palms** independently, then adjust **Sharp to** and **Far at** in metres.
With **Reduce distant trees** enabled, palms and hardwoods pass through an intermediate
Saltwind mesh before switching to the far crown. Mobile uses this mesh sooner.
At 75% render scale and above, the far crown starts 85% farther out for feather palms
and 24% farther out for fan palms and hardwoods, relative to the old two-level distances.
The extension tapers to zero at 50%. The distance bias still multiplies the thresholds
by 0.9 at the far end. Switching the option off skips the intermediate mesh and keeps
the full model out to the unbiased far threshold. Scrub keeps its two crowns.
Scenarios can query `middle_trees` and `reduced_trees` separately.
The controls remain active when you move the camera. The [distance scenario](../examples/demo/scenarios/water_distance.txt)
captures the comparison, approaches the second shore and checks that the palms resume moving.
The [timing scenario](../examples/demo/scenarios/water_distance_cost.txt) measures the same
camera at high water quality with clouds off. Compare the frame median and the GPU's
`tonemap` range with and without blur. Compare `hdr` and `shadows` with reduced trees.

Open **Rendering optimizations** for [terrain groups, sun shadows and shared wind](render.md#reducing-raster-work).
Water always starts with sun caster culling enabled. The **Cull unused sun shadows** checkbox
is available in Debug builds only. Water leaves 18 m for wind and the underwater
sand shader's displaced lookups. Use `set shadow_culling 0` and `set shadow_culling 1` to compare
`sun_triangles` at fixed detail. The separate shadow simplification option stays off by default.
The [visibility scenario](../examples/demo/scenarios/water_visibility.txt) checks the counters in a fixed view
and captures the original, culled, CPU and GPU paths. It requires compute and indexed indirect draws.

**Simulation LOD** in the same panel controls [offscreen updates](render.md#simulation-lod).
It protects 18 m around the camera, adds 0.18 radians at the edges and tests a straight shadow
and a flat-water mirror as approximations. It can hold palm wind inputs, sample distant buoy
motion at up to 6 Hz, and omit spray probes beyond a 24 m drift allowance. The player hull
and stateful yacht ride keep their normal updates. Existing spray lives out its lifetime.
The [turn scenario](../examples/demo/scenarios/water_simulation_lod.txt) checks re-entry and
disabling the policy.

The eastern cay lies about 177 m from Sand Cay, centre to centre. Its own 241 × 401
half-metre height grid supplies the terrain, wave attenuation and grounding. The two
islands share plant meshes and sand and limestone scans. The populated islands and
the larger fleet live in the separate game.
The earlier timing tables above describe the scenes used for those runs.

### Water tree models

Both Water and Drive the Cruiser use the same Saltwind export. Five coconut palms,
three fan palms and seven broadleaf models each carry LOD 1, 2 and 3. The meshes
share a ground pivot. Each crown uses the matching material and opacity texture
at its selected level. The wind shader applies motion to the authored pose.

To refresh the [tree pack](../examples/demo/assets_src/vegetation/CREDITS.md)
from a local Saltwind catalog, run these commands from the engine root.

```sh
python3 -B tools/assets/import_water_trees.py ../saltmarsh/Library
python3 -B tools/assets/import_water_trees.py ../saltmarsh/Library --check
```

The demo builds from the checked-in GLB. The Water distance scenario captures
the whole skyline in `canopy.png` and nearby trunks and leaves in `landfall.png`.

### Editing Sand Cay

From the repository root run `blender -b --factory-startup -P tools/assets/make_demo_cay.py` to regenerate
the editable scene in `build/SandCay.blend`, the terrain grid and the outcrop model. The script starts a
new scene. Run it in a separate Blender process. To export edits to a saved copy, run
`blender -b path/to/edited.blend -P tools/assets/make_demo_cay.py -- bake`.
Sculpt the **Sand Cay** grid vertically in Edit Mode. Keep the vertex order, horizontal coordinates
and object transform fixed. Place or edit rock meshes in the **Limestone** collection.
The light, plants, coral colonies and strand debris are placed in the demo.

The grid in `examples/demo/assets/sand-cay.r16` stores 449 × 353 little-endian unsigned heights
at half-metre intervals from north to south. Height in metres is the stored value times 0.002 minus 64.
The CPU uses the same triangle diagonal as the rendered terrain for grounding, wave attenuation and
placement. Both the terrain and rocks enter the renderer's bed map. CPU grounding only samples terrain.
The [source scans](../examples/demo/assets_src/cay/CREDITS.md) include 4096 × 4096 colour and normal
maps for sand and rock and a 2048 × 2048 packed map for the rock's occlusion and roughness.
CMake cooks the textures with mipmaps.

The outcrop export bakes local exposure from 16 short rays per vertex against the rocks and terrain.
The red vertex channel carries exposure, green selects a patch of the scan and blue varies the tint.
Pebbles under 0.48 m in maximum scale skip this bake. The editable file keeps the meshes linked.
The shader projects the scan onto three world planes and reduces the weight of projections nearly
parallel to a triangle's normal. Damp stone darkens and reflects more sharply near sea level.
This band follows mean water level and does not track individual waves.

The terrain carries the distance to the grass line in UV.x and the local drying pattern in UV.y.
The sand shader projects the scan in world space. A tiling blade texture breaks up the boundary
between sand, exposed soil and turf. Low grass grows on individual terrain triangles. Scrub uses a
single woody frame with a folded leaf mesh up close and a lighter crown at a distance. Both sets of
leaves share the same attachment points. The demo builds these plants at runtime.

The [Water scenario](../examples/demo/scenarios/water.txt) exercises the water controls, lighting,
buoyancy, hull changes and wake. [Water trees](../examples/demo/scenarios/water_trees.txt)
checks wind, beacon rotation and boat switching and captures the shore, reef and limestone close up.

The **Shelter** switch in the section's panel (`set shelter 1`, `set shelter_paint 0` to `5`) calms the sea behind the two
islands. The [shelter scenario](../examples/demo/scenarios/water_shelter.txt) compares the same views without and with it
in a fresh wind and a storm, paints the field and turns the wind. It is off by default and not a part of the batches.

Tests:

- `water.water_shelter_*` (`tests/water/ShelterTests.cpp`, 11 cases, headless): the errors against published diffraction
  ([Shelter](#how-it-is-worked-out)), an open sea that stays whole, walls that do not leak at any angle, the sea that
  stands again after `openFetch` and by place, a fine square in a wide one, the same field for any number of threads, the crossover,
  the queries of `Surface`, a mound's transmission and the costs.
  `render.renderer_water_is_low_in_a_lee`, `renderer_water_paints_its_shelter` and
  `renderer_path_tracer_water_in_a_lee`: the drawn surface stands where `water::Surface` has it, and a field of whole shares
  and no field give the same picture.
- `water.water_surf_*` (`tests/water/SurfTests.cpp`, headless): blows where a crest comes and nowhere else, the run-up against
  EurOtop, other seas and lees from one frame to the next, a wind that freshens in every frame, `SurfDesc::lets`, faces
  inside other walls, the same blows at three frame rates and the costs. `render.renderer_water_surf_*`, `renderer_water_burst_*`,
  `renderer_path_tracer_water_bursts` and `renderer_water_motion_follows_the_waves` (`tests/render/SurfRenderTests.cpp`): what
  switches the surf on and off, the foam at a wall, the wet stone, the thrown water, the frame of the first burst, the bed map that
  an instance leaves, a wake beside a quay, and the surface's motion vectors against the waves on the processor.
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
- The wakes of 0.43.0 have cases of their own in the same file. `renderer_slow_boats_dig_no_ditch`: behind a hull at
  4.8 m/s, whose edge lies 0.3 m deep, a plate 15 cm under the sea shows in 135 pixels within the first metres and in
  none farther than 5 m astern. `renderer_stern_waves_travel_after_the_hull_leaves`: the ridge covers a plate over the
  track, and its two crests run on outwards after the hull has gone. `renderer_water_opens_behind_a_transom`: the
  hollow is as deep as the edge. `renderer_fast_boats_leave_a_long_track`: the sea is 70, 54 and 46 levels brighter in
  the track than beside it, 40, 130 and 230 m astern. What ran of them, and when, is in
  [the release notes](releases/v0.43.0.md#what-was-run).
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
- **Ray visibility**. The water receives [traced sun shadows](#ray-traced-sun-shadows), and the rays of reflections and
  of diffuse light end on the open sea ([The water as rays meet it](#the-water-as-rays-meet-it)). The waves remain
  outside the acceleration structures, so the water cannot cast ray-traced shadows or appear in the reference path
  tracer.
- **A lee is calmer, and its waves keep the sea's direction** ([Shelter](#what-it-leaves-out)).
- **The waves only fade at a beach**, the long ones first. At steep stone they arrive whole with
  [surf](#surf-on-rocks-and-walls). They do not slow, steepen, turn toward a beach or roll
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
  Above the water of an open sea a material can take [the light the waves throw back](#the-light-the-waves-throw-back).
- **Wakes** have waves in one shared 128 m square only. The track beyond it is foam and pale water. Waves longer than a
  hundred texels of the map run too slowly, so the long transverse waves of a fast boat are missing. The ridge behind a
  transom is about half as high as measured behind a model. The tail of dead water behind a slow stern and the strength
  of the eddies in churned water are estimates. Wakes do not
  move what floats, and there is no splash when a body falls into the water or leaves it.
  [BowSpray](#bow-spray) draws a breaking sheet and emits drops for a moving hull.
- **Buoyancy** approximates the surface under a body with a plane. The whole shape displaces water.
  Swamping, planing, added mass and slamming are outside the base model.
  The Water demo supplies its own [lift and trim forces](#running-trim-in-the-demo).
  The wake map and the surf do not reach the physics. No velocity query on
  `water::Surface` (a game that needs the water's orbital motion takes two heights a moment apart).
- **Underwater views** lack light shafts and automatic audio filtering. The [propeller wash](#propeller-wash-in-the-water-demo)
  in the demo supplies its own bubbles. Particles and transparent surfaces draw after the water and receive
  no water attenuation. Shadows stay straight and the lens waterline is a three-pixel rim.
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
- **Only an open sea has motion vectors** of its surface ([In the picture](#in-the-picture-1)), and those leave out waves of less
  than some decimetres, the wakes and the washes. TAA and temporal upscaling reproject a bounded water as if it stood still.
- **The first patch repeats**: from high up, its period (hundreds of metres to kilometres) can show in the swell.
- **The bed map is drawn again whenever one of its squares moves** (every 32 m and 256 m of the camera's way, and
  every 1536 m the wide one of a water that clears over a deep bed), all of the bed's instances in reach, in that frame.
