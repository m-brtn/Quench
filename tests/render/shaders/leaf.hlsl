// A leaf for the render tests: the material's values, light from both sides (QUENCH_SURFACE_BACKLIGHT) and cut out by
// its texture, with a G-buffer entry and a function for the ray hits.

#define QUENCH_SURFACE_BACKLIGHT 0.8
#include "quench/Surface.hlsli"

#if defined(QUENCH_STAGE_FRAGMENT)
QuenchSurface leaf(QuenchSurfaceInput i) { return quenchStandardSurface(i); }
#endif

#define QUENCH_SURFACE leaf
#include "quench/SurfaceEntries.hlsli"
