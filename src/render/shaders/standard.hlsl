// The standard surface of quench::render::Renderer (SurfaceId{} in MaterialDesc): base color, roughness, metallic and
// emissive from MaterialDesc and its textures 0 (base color) and 1 (metallic-roughness), lit by quenchShade.

// Preserve the lighting variants but allow early visibility rejection for
// opaque materials with no alpha test. No change to masked or custom surfaces.
#if defined(QUENCH_ENTRY_surface_solid_fs)
#define QUENCH_ENTRY_surface_fs 1
#define surface_fs surface_solid_fs
#elif defined(QUENCH_ENTRY_surface_solid_basic_fs)
#define QUENCH_ENTRY_surface_basic_fs 1
#define surface_basic_fs surface_solid_basic_fs
#elif defined(QUENCH_ENTRY_surface_solid_local_shadows_fs)
#define QUENCH_ENTRY_surface_local_shadows_fs 1
#define surface_local_shadows_fs surface_solid_local_shadows_fs
#endif
#if defined(QUENCH_ENTRY_surface_solid_fs) || defined(QUENCH_ENTRY_surface_solid_basic_fs) || defined(QUENCH_ENTRY_surface_solid_local_shadows_fs)
#define QUENCH_SOLID_SURFACE 1
#else
#define QUENCH_SURFACE_SOFT 1 // MaterialDesc::softness
#endif

#include "quench/SurfaceEntries.hlsli"
