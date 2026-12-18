# Cruiser island vegetation

Geometry and procedural textures come from the Cruiser water scene, including Island.h, Palm.h, PalmProfiles.h, Hardwood.h, TreeFork.h, Geometry.cpp, WaterSection.cpp and plants.hlsl. The library stores static, metre-scale plants. Branches, frond folds, stem UVs and vertex pigment come from the game. Scans are shared inside the pack and embedded in each download.

- [Palm Tree Bark](https://polyhaven.com/a/palm_tree_bark) by Dimitrios Savva and Rico Cilliers, [CC0](https://polyhaven.com/license). 1024 px sRGB color, linear OpenGL tangent normals and linear occlusion/roughness with the Cruiser roughness remap. Trunk V repeats 0.65 times per metre on the feather palms.
- [Coconut leaf.JPG](https://commons.wikimedia.org/wiki/File:Coconut_leaf.JPG) by Closed book, [CC0](https://creativecommons.org/publicdomain/zero/1.0/). The straightened blade supplies color and derived relief. The normalized sRGB pigment map spans one leaflet. Blade color multiplies its linear vertex tint.
- [Pachira Aquatica 01](https://polyhaven.com/a/pachira_aquatica_01) by Rob Tuytel and Rico Cilliers, [CC0](https://polyhaven.com/license). The first print from the 1536 px atlas is resampled along the blade and across the vein, with normalized pigment and tangent normals.
- Cruiser generates hardwood color and relief at 512 px and maps the bark by branch length and circumference. Root forks use local planar projections. Palm leaflets use grouped cutouts at a distance. Hardwood blades and distant shrub leaves use a shared contour mask derived from the Pachira print. Shrub stems reuse the hardwood maps. Each hardwood has a generated atlas of terminal shoots with local UVs per shoot. Both use sRGB pigment and linear coverage in alpha. Sea oats reuse the coconut blade color and relief along each curved blade. No third-party model is required.

MIT License

Copyright (c) 2026 m-brtn

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
