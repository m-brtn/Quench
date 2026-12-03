# README screenshots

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
