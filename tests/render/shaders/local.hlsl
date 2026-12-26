// A surface that paints where a pixel lies in the mesh's own frame (QUENCH_SURFACE_LOCAL), for the render tests.
#define QUENCH_SURFACE_LOCAL
#include "quench/Surface.hlsli"

#if defined(QUENCH_STAGE_FRAGMENT)
QuenchSurface where(QuenchSurfaceInput i) {
    QuenchSurface s = quenchStandardSurface(i);
    s.albedo = 0.0;
    s.roughness = 1.0;
    s.metallic = 0.0;
    s.emissive = 4.0 * float3(i.local.x > 0.0, i.local.y > 0.0, i.localNormal.z > 0.9);
    return s;
}
#endif

#define QUENCH_SURFACE where
#include "quench/SurfaceEntries.hlsli"
