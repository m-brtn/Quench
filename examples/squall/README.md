# Serein Baths

A tropical pool court in an evening squall. The free camera starts at eye level beside the west terrace.

```sh
cmake --preset release
cmake --build --preset release --target quench_squall
build/release/examples/squall/quench-squall
```

| Control | Action |
| --- | --- |
| W, A, S, D | Move the camera horizontally |
| Drag with the left mouse button or one finger | Look around |
| 1 | West terrace |
| 2 | Across the pool toward the pavilion |
| 3 | Palm crowns |
| 4 | The waterline and overflow channel |
| 5 | The planted bed on the west terrace |
| 6 | A palm frond at crown height |
| 7 | Underwater lamps seen through the waves from the south deck |
| 8 | Limestone and bronze lettering under the pavilion eave |
| Space | Next viewpoint |
| Esc | Quit |

Two strings of opal lamps swing in the crosswind. Their light moves across the umbrellas and wet stone.
The pool wall fixtures light the submerged mosaic. The overhanging roof and slatted screens shelter the
pavilion. Stone on the steps and sign retains moisture from rain blown through the arcade earlier in the shower.

The same weather field drives canopy motion, airborne leaves and rain. Each palm filters the gust at its crown
separately for the trunk and fronds. Upwind leaves lift and crosswind leaves turn. The folded leaflets receive less
light from the sky deep in the crown. The trunk widens toward the soil and carries a small collar below the fronds.
Gusts lift the parasol fabric between its ribs and turn the loose hem. The pool combines short wind-driven waves, a crossing swell and raindrop impacts. The court uses photographed
materials for cut stone, timber, bark, linen, mulch, plaster and tropical leaves. Desktop Metal lights the court with
diffuse probes, ray-traced ambient occlusion and reflections. The pool traces its reflection and refraction in screen space.
[Material credits](materials/CREDITS.md)

Run the scripted check from the repository root with `ctest --preset release -R '^squall_storm$' --output-on-failure`.
