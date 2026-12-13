# README screenshots

## Vice City Dawn

These five views come from the Water demo on native Metal, captured at 2560 × 1440.
The cover comes from the twilight take before encoding. The camera looks past the
stern at 05:53 in the demo. A capture-only shader integrates atmospheric scattering
above the Earth's shadow for the sky and its reflection. The sun is below the horizon.

| Image | Scene | Source frame (zero-based) |
| --- | --- | --- |
| dawn_twilight.jpg | Yacht at first light | 55 of the twilight take |
| dawn_sunrise.jpg | Approach in morning mist | 202 |
| dawn_boats.jpg | Passing the pilot boat | 816 |
| dawn_pass.jpg | Alongside the yacht | 1935 |
| dawn_storm.jpg | Crossing a squall | 4249 |

The four gallery images use the 1440p film's SDR grade. All five JPEGs are
1600 × 900. The geometry and foliage credits below apply to these shots too.

## Soundside and earlier Water captures

The Soundside frame comes from development of 0.24.3 on 13 December 2026.
The three earlier frames come from the Water section of Quench 0.24.0 during development on 13 December 2026.
The demo rendered them on native Metal at 2560 by 1440 with High water and the interface hidden.
The JPEGs are 1600 by 900, resized with Lanczos filtering. No compositing or colour retouching.

| Image | Scene | Camera (yaw, pitch, distance) |
| --- | --- | --- |
| soundside.jpg | Cruiser passing the yacht by the outer islands | 30.844, 12.975, 45.975 |
| cruiser_bridge.jpg | Day cruise heading toward the crossing, sun azimuth 67 degrees | -83, 5, 15.6 |
| cruiser_storm.jpg | Storm cruise with lightning on the horizon | 19, 6, 17 |
| cruiser_coast.jpg | Day cruise passing the town | -132, 20, 34 |

The geometry and shaders are part of the MIT-licensed demo. The foliage uses
[CC0 scans credited in Serein Baths](../../examples/squall/materials/CREDITS.md).

## Earlier screenshots

| File | Source | Rights |
| --- | --- | --- |
| `water_sunset.jpg` | The engine demo's Water section: a fresh sea with the sun low over it and the island on the horizon; captured by the demo itself on 2026-12-03 | The engine's own procedural scene and shaders, MIT like the engine |
| `water_beach.jpg` | The engine demo's Water section: the surf at the island's beach under fair-weather clouds, a wash running up the sand, with the pier; captured by the demo itself on 2026-12-04 | The engine's own procedural scene and shaders, MIT like the engine |

Both are frames the demo rendered without a window on a Mac with an Apple M4 Pro (the native Metal backend,
1920 x 1080, the water at `High`): the sunset from the working tree that became version 0.21.0, the beach from
the one that became 0.21.1 (the wash as a front that runs up the sand, waves over the shallows). They were resized to
1600 x 900 with Lanczos filtering and saved as JPEG; there is no cropping, colour retouching or compositing.

What each one shows, as scenario commands of the demo (`docs/demo.md`), after `section water`, `set quality high`
and with the demo's windows off; the boat was moved out of the picture (`set boat_x 4000`, `set boat_z 4000`):

- `water_sunset.jpg`: `set sea fresh`, `set sky fair`, `set sun_azimuth 200`, `set sun_elevation 4.5`,
  `camera 172 5 36 -300 3 -1500`, the clock at 126 s.
- `water_beach.jpg`: `set sea breeze`, `set sky fair`, `camera -30 4 21 -6 0.8 -140`, the clock at 61 s.

These screenshots make no performance, phone or display claim.
