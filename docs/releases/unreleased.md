# Changes for the next Quench release

## Looking out from the shade

In a dark room with a wide, sunlit doorway, the old meter could read the whole picture as bright enough.
Increasing adaptation strength had no effect. A game can now choose how much the brightest parts of the
picture count when the eye adjusts. The foreground becomes readable and the sunlit view beyond the door
looks brighter. The eye closes again as daylight fills the frame.

## Changes for games

The new `RenderSettings::eyeHighlightWeight` has a default of 1. Existing games keep the same exposure.
The meter only runs with `eyeAdaptation` above zero. In a backlit interior try strength .8 and a weight of
.25. Each stop above middle grey then contributes a quarter of a stop to the meter. Even at zero, a bright
opening still counts towards the area of the picture. Leave the weight at 1 for ordinary outdoor views and
turn the strength down in scenes that should stay dark at night.

The eye still opens more slowly than it closes. Keep `View::time` moving while crossing a threshold.
`View::cut` jumps to the new exposure immediately. The gain applies across the frame before tone mapping,
so some highlights can wash out. It has no effect on a HUD drawn as an overlay. This reuses the 24 × 14
samples and the GPU history texel. It adds no pass, readback or texture.

Keep the frame's scene lighting and the camera response separate. The weight changes the meter only.
It preserves the different brightnesses of a lamp, a window and a white hull. It cannot stop sunlight
leaking through a ceiling or supply a missing shadow. The change is optional. Rebuild consumers of
`RenderSettings` and their shaders together. Existing callers can leave the new member at its default.

See [Eye adaptation](../render.md#eye-adaptation) for the calculation, the gain limit, the timing and
a code example. [Cruiser: Saltbay](https://github.com/m-brtn/cruiser/blob/main/devlog/2026-12-27.md#saltwind-yard)
uses a continuous transition from the open quay to the covered working floor.

## What we checked

The same view in `renderer_eye_backlight` has a wall at a quarter of middle grey and a bright opening
over half the picture. The readings are green channel values in the 8-bit SDR output after tone mapping.
All three Mac paths gave the same values.

| Weight of stops above grey | Wall | Opening |
|---|---:|---:|
| 1 (default) | 33 | 205 |
| 0.5 | 39 | 216 |
| 0 | 55 | 231 |

With the weight at zero the extra exposure is one stop. A second render doubles the wall's radiance
with adaptation disabled to check this independently. The test also checks the first frames in both
directions, a camera cut, switching the meter off and values outside the allowed interval.
The existing adaptation test and this one passed on SDL GPU Metal, native Metal and Vulkan via
MoltenVK. The browser demo passed 1,321 assertions and 51 image comparisons with the existing
references. That demo exercises the default setting. The new weighting also needs a backlit scene
on each target display when choosing a game's values.

In the assembly hall in Cruiser: Saltbay, timing the exposure pass on an M4 Pro gave a median
of 0.029 ms with either shader in two runs each. This was an offscreen native Metal comparison
at 1280 × 720 with TAA and resident textures. See the [measurements](../../devlog/2026-12-27.md)
for the conditions and whole-frame timings.
