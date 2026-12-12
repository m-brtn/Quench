# Serein Baths

A tropical pool court in an evening squall. The free camera starts at eye level on the west side of the pool deck,
looking across the pool to the bar pavilion.

```sh
cmake --preset release
cmake --build --preset release --target quench_squall
build/release/examples/squall/quench-squall
```

| Control | Action |
| --- | --- |
| W, A, S, D | Move the camera horizontally |
| Drag with the left mouse button or one finger | Look around |
| 1 | The pool deck's west side, toward the bar pavilion |
| 2 | Across the pool toward the pavilion |
| 3 | Palm crowns |
| 4 | The waterline and overflow channel |
| 5 | The planted bed on the west terrace |
| 6 | The bar from its terrace, past the high tables |
| 7 | Underwater lamps seen through the waves from the south deck |
| 8 | Limestone and bronze lettering under the pavilion eave |
| Space | Next viewpoint |
| Tab or the Settings button | Settings: graphics, the GPU backend, weather, time of day |
| Esc | Quit |

The court has three levels: the pool deck, the bar terrace 0.39 m above it at the south end and the north terrace
0.65 m above it. The camera walks 1.7 m over the floor it stands on and changes level on the flights of steps; it
stays inside the court's outline, out of the planters and in front of the bar's counter.

The levels meet on flights of steps: three curved steps around the pool's round end up to the bar terrace, two
straight flights to its west and east parts, and five steps up to the north terrace under a timber pergola, each
flight's head marked by limestone piers with lanterns. Planters of white render with a limestone coping line the
court and its levels (`Court.h` lays them out, `Architecture.cpp` builds them). Clipped hedges about 2 m high stand
along the court's walls and lower ones behind the pergola and the terraces (`Vegetation.cpp`: modules of a painted
hull with real leaves and shoots, the leaves fluttering in the wind); the planters and terracotta pots hold
hibiscus in red, magenta and white, bananas, agapanthus and bromeliads. The bar has shelves of bottles, a rack of
wine glasses, a tap tower and the bartender's tools, high tables with stools in front (`BarFit.cpp`); the bar
terrace's west part has four café tables of limestone on bronze pedestals with teak armchairs and a hurricane candle
each (`TerraceSets.cpp`); the pool has a handrail on its entry steps, skimmer lids, depth tiles, a lifebuoy and an
outdoor shower, the bar terrace a towel shelf (`CourtProps.cpp`). The lanterns and the candles burn from dusk to
dawn, as the pool's lamps do. The loungers, side tables, parasols and daybeds of the first court stand in groups on
the new levels.

The settings menu offers four graphics levels (Ultra, the desktop default, traces ambient occlusion, reflections and
diffuse probes where the GPU can; High uses their screen-space versions; Medium, the phone default, also lowers the
clouds, rain, water and plants; Low draws a flat cloud layer), a render scale from 25 to 100 % with an upscaler
(bilinear, or MetalFX's spatial, temporal or denoising upscaler where the device has it), and under Details each of a
level's parts on its own: shadows, ambient occlusion, indirect light, reflections, the water, the water's reflection
of the court, caustics, clouds, rain and palms and trees. A change there turns the level into Custom; a choice the
device cannot run is greyed out. Palms and trees (Full, High, Medium, Low) choose for each plant one of three meshes
by how long its leaves look on the screen: the whole plant, a lighter one (a palm's fronds with one wider leaflet in
place of each group of two or three, trees with three fifths of their leaves, those that see most of the sky, a
quarter longer) or the lightest (fewer stations along each leaflet and fewer rings, two fifths of a tree's leaves);
Full keeps every plant whole (12.3 million triangles), High, Ultra's choice, draws 5 to 8 million in the court's
views at 1080p and Low 3 to 4. A
window of far more pixels than a 1080p frame (a Retina screen's) starts at the render scale that gives about as many
pixels as 1080p, with MetalFX's temporal upscaling, where the device has it and no render scale was given. Six weather presets (the
evening squall, a thunderstorm with lightning and thunder, about one flash in 12 s within 15 km, rain, overcast,
fair and clear) and four times of day
(dawn, day, dusk and night under the moon). The wind over the pool is the weather's (21 m/s in the squall, 2 m/s
under a clear sky). Under a closed deck the sun is dimmed to a twentieth and the camera opens up for the deck's
light. The paving keeps the rain's wetness when the sky clears and dries over the next minutes.

Where a build has both GPU backends (Apple platforms) the menu also chooses between the native Metal backend, which
traces rays, and SDL GPU, which does not (Ultra then draws its screen-space effects). The backend is chosen when the
app starts, so the other one starts the game again on a desktop, with the menu's choices on its command line:
`--quality low|medium|high|ultra`, `--render-scale 0.25..1`, `--graphics KEY=VALUE,...` (the Details, after the
level: `upscaling=bilinear|spatial|temporal|denoised`, `shadows=low|medium|high`, `occlusion=off|screen|traced`,
`indirect=sky|probes`, `reflections=sky|screen|traced`, `water=low|medium|high`, `water-reflections=off|on`,
`water-refraction=screen|traced` (the pool's floor through the water: from the frame's image, or by rays where the
backend traces them, which shows the steps whole from the deck; traced at Ultra and High), `caustics=off|on`, `clouds=low|medium|high`, `rain=low|medium|high`, `foliage=low|medium|high|full`),
`--weather <preset>`, `--time dawn|day|dusk|night`, `--shot 1..8` and `--menu` (the menu open), which the game also
takes by hand. The free camera returns to its
viewpoint, and the weather starts again. On a phone the choice is shown and cannot be changed.

Two strings of opal lamps swing in the crosswind. Their light moves across the umbrellas and wet stone, and each
lamp shows in the soaked court as a streak toward the viewer, as the bar's three pendants do
(`LightDesc::highlightRange`: the engine draws a lamp's image itself, where reflection rays would give dots). A
streak is as bright as its lamp glows (`highlightRadiance`, the globes' emission), never brighter than the lamp
beside it; the globes glow brightly enough to bloom at night. At Ultra (ray tracing) a planter, a lounger or a
column hides the lamps behind it from the floor before it; at High and below a streak has ambient occlusion only.
In the pool the lamps show as a soft warm sheen over the chop, not as dots. The rain's film on the stone has one
roughness on every slab (0.20) and levels most of the stone's relief.

The court is not new. Where something stands on the paving (the bar's steps, the cabana, a planting bed, a palm's
well) dust has gathered in the joint: mostly a thin, broken line, in some stretches a film beside it, and long
stretches are nearly clean. By the beds and the wells it is soil washed out with the watering, the damp stone has a
faint green cast, rain has splashed soil up the foot of the beds' walls, and here and there a dark run comes down
from under their caps. The game bakes a map of those joints from its architecture when it starts.

A nearly empty drink can stands on a side table south of the pool. A breeze and the rain leave it there; the
squall's gusts knock it over and roll it away across the deck, and a change of the weather stands it up again.

The pool is 12 m wide with a round south end, a half circle whose entry steps follow the curve: white render, each
nose and each end wrapped in a row of cobalt tiles, as in Roman-end pools. The coping, its gutter grating and the deck's stones are
cut to the curve. The water is about as clear as pure water, so the floor and the steps show across the pool (the
chop still scrambles the mosaic's fine grid seen at a low angle). The water itself is the engine's rectangle: its
round end's corners lie under the deck, and its waves come back from the rectangle's south side, not from the curve.
A classic air mattress of translucent lemon vinyl (1.83 x 0.69 m: five wide flat tubes, a puffy pillow with a soft
dip and a thin welded flange; its shadow tinted yellow) and a donut swim ring (pink icing with drips, white drizzle
and sprinkles, painted at startup by `DonutPrint.cpp`) of glossy vinyl that the light shines through
(`shaders/vinyl.hlsl`) drift on the pool (`Floats.cpp`): they ride its waves longer than about a metre and a quarter
(the same waves the renderer draws, evaluated on the CPU) while the shorter chop laps at them, the water damps their
bobbing and tilting, the wind pushes them at about a twentieth of its speed, and the pool's walls and ladders stop
them. The wind also lifts them as flat plates: in the squall's gusts (about 7 m/s half a metre up) the ring is torn
out of the water and flies onto the deck, and a float the wind presses against the downwind wall is lifted over the
coping by the air climbing the wall and tips onto the deck (in the squall and the thunderstorm within a second or two
of reaching it; in rain and calm weather they stay in the pool); the court's furniture,
planters, palms and an invisible fence at its edge stop them there. A float that leaves the court goes back to where
it was put in, and so does every float out of the pool when the weather changes. Each frame draws them between their
last two physics steps. In clear weather they creep across in minutes.
The pool wall fixtures light the submerged mosaic from dusk to dawn (they are off at dawn and by day, as a
resort's timer has them). The overhanging roof and slatted screens shelter the
pavilion. Stone on the steps and sign retains moisture from rain blown through the arcade earlier in the shower.

The same weather field drives canopy motion, airborne leaves and rain. Each palm filters the gust at its crown
separately for the trunk and fronds. Upwind leaves lift and crosswind leaves turn. The folded leaflets receive less
light from the sky deep in the crown. The trunk widens toward the soil and carries a small collar below the fronds.
Gusts lift the parasol fabric between its ribs and turn the loose hem. The pool is a basin with two kinds of waves.
The gusts' pressure rocks all of it: waves of a metre or two that run every way between the walls, about 7 cm high
in the squall and 1 cm in the rain preset (the court's gustiness is taken as 0.32 of the weather's gusts). Over them
lies the wind's own chop, which starts from nothing behind the west coping and grows toward the east wall, higher
under a gust and lower in a lull; the walls send most of both back. Up to the rain preset's 7 m/s it is the ripple
that one run of the wind over 12 m raises (about 1 cm and 12 cm long there). In a storm the pool keeps its chop
(its waves cross it, come back from the tiled walls and are driven again): in the squall it stands about 7 cm high
in crests 0.6 m apart, four times the energy of the wind's one run (`WaterDesc::buildUp`). The court's eddies cross
the water as cat's paws: patches of ripples a few metres wide with smooth lanes between them, which travel
downwind at about a third of the wind's speed and change within a second or two. Water that rough does not mirror
the court: it shows the sky's light, and the palms' images come back when the wind drops. In any weather a stir of ripples of about 30 cm and 8 mm (the pumps' returns, the eddies over the coping)
lays a moving net of sunlight on the floor; seen from the deck the view bends at the surface, so the floor shows
across the whole pool to the far wall's foot. The pool leaves no foam: its white in a storm is the sky's glint on
steep faces. Raindrop impacts ring
the surface with trains that spread to two to four decimetres.

Beyond the court lies a garden of coastal trees in groves: tropical almonds with their foliage in nearly level tiers
and a few red leaves, Alexandrian laurels leaning out on low crooked limbs under a dark dome, and sea grape trees,
with sea grape shrubs in front. Each of the 15 tree meshes grows from its own seed: its foliage is planned first in
clumps, and its limbs divide toward them, as thick as the leaves beyond them need. The leaves are the scanned leaflets
of the deck's planting, each darkened by how little sky it sees through the leaves around it; every tree has its own
shade of green, and its bark is furrowed. The court uses photographed
materials for cut stone, timber, bark, linen, mulch, plaster and tropical leaves. Desktop Metal lights the court with
diffuse probes, ray-traced ambient occlusion and reflections. The pool traces its reflection and refraction in screen space.
[Material credits](materials/CREDITS.md)

Run the scripted checks from the repository root with `ctest --preset release -L squall --output-on-failure`
(`squall_storm`: the court; `squall_settings`: the menu's presets and details; `squall_options`: the start options,
on SDL GPU). Besides the engine's scenario commands its
scenarios take `quality low|medium|high|ultra`, `render_scale 0.25..1`, `graphics KEY VALUE` (a Details option, as
`--graphics` has it), `weather squall|thunderstorm|rain|overcast|fair|clear`,
`time_of_day dawn|day|dusk|night`, `menu on|off|details` (details: with the Details open), `look EX EY EZ TX TY TZ` (the camera at an eye, looking at a
point, in metres) and `backend metal|sdl` (starts the game again on that backend with the same script, as the menu
does; nothing on the backend it runs on: not for CTest, whose test would end with the first process).
