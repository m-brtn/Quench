#ifndef QUENCH_RENDER_WATER_UNIFORMS_H
#define QUENCH_RENDER_WATER_UNIFORMS_H

// Uniform blocks of the water (src/render/shaders/water.hlsl), filled by src/render/Water.cpp.

#include "quench/Shared.h"
#include "quench/WaterOptics.h"

#include "ShelterUniforms.h"

// Mip levels in WaterDrawUniforms::slopes (a cascade of 512 modes has 10).
#define QUENCH_WATER_SLOPE_LEVELS 10
// Largest row held in workgroup memory by the GPU inverse transform.
#define QUENCH_WATER_FFT_LINE 256
// The bed map (shores): squares around the camera that hold the water's depth over the scene's bed instances, seen
// from straight above between QUENCH_WATER_BED_ABOVE m over the water's level and QUENCH_WATER_BED_RANGE m below
// that. A texel no bed covers reads as the deepest.
// The last layer is wide and coarse: it tells the water's colour by the depth, the waves do not read it.
#define QUENCH_WATER_BED_LAYERS 3
#define QUENCH_WATER_BED_SHORES 2
#define QUENCH_WATER_BED_ABOVE 256.0f
#define QUENCH_WATER_BED_RANGE 512.0f
// How far from a waterline the bed map measures the way to it (m), while the scene has surf (Scene::setWaterSurf).
#define QUENCH_WATER_SHORE_FAR 36.0f
// What the depth that the waves feel falls by away from deep water (1/m): a parabola, so that the slope of the shore
// itself follows from it at the waterline.
#define QUENCH_WATER_SHORE_FALL 0.06f
// The tangents of a shore's slope from which it counts as steep, and as quite steep (water::SurfDesc::steep).
#define QUENCH_WATER_SHORE_GENTLE 0.2f
#define QUENCH_WATER_SHORE_STEEP 0.5f
// Blows of the sea against the shore in one step of the surf map.
#define QUENCH_WATER_BLOWS 24
// The layer behind the four cascades in the derivatives' texture: the water close to the camera for the rays
// (water_near_fs).
#define QUENCH_WATER_NEAR_LAYER 4
// Bodies whose wakes are stamped into the wake map in one frame.
#define QUENCH_WATER_WAKES 16
#define QUENCH_WATER_JETS 4
// Blows on the water in one step of the wake map (Scene::strikeWater).
#define QUENCH_WATER_STRIKES 16
// Steps of a basin's fetch table (also quench/WaterField.h's; water::kFetchSteps).
#ifndef QUENCH_WATER_FETCH_STEPS
#define QUENCH_WATER_FETCH_STEPS 12
#endif

QUENCH_SHARED_BEGIN

// Uniform slot 0 of the waves' compute passes.
struct QUENCH_ALIGN16 WaterSimUniforms {
    float4 grid; // x: modes per side of a cascade, y: its log2, z: cascades, w: unused
    // water_spectrum_cs: x is the wave clock. water_fft_cs: y is 0 for rows, 1 for columns.
    float4 stage;
};

// Uniform slot 0 of the fragment shader that turns a cascade's transformed fields into its textures.
struct QUENCH_ALIGN16 WaterResolveUniforms {
    float4 grid; // x: modes per side, y: the cascade, z: the choppiness, w: 1 when the history is read
    float4 foam; // x: how far the folded water's mark recovers this frame (stretch), yzw: unused
};

// Uniform slot 1 of the water's draw, vertex and fragment (slot 0 holds FrameUniforms).
struct QUENCH_ALIGN16 WaterDrawUniforms {
    // The ring being drawn: xy: its centre (world xz, m; a multiple of two cells), z: its cell (m), w: cells per
    // side.
    float4 ring;
    // x: the distance from the camera (the larger of |x| and |z|, and of the camera's height term) where the ring's
    // vertices start to move onto the next ring's grid, y: 1 / the distance over which they do, z: the camera's
    // height term (m), w: 0 a ring, 1 the last ring (the waves fade toward its rim), 2 the skirt to the horizon
    float4 morph;
    float4 place;   // x: the water's level (world y, m), y: cascades, z: modes per side, w: the textures' last mip
    float4 patches; // per cascade: 1 / its patch's length (1/m; 0: none)
    // lens.w: 0 maps only, -1 traced sky with maps, 1 hard traced sun and sky, 2 soft traced sun and sky
    float4 lens; // xy: half the projection's scale (uv per unit of x / depth, y / depth), z: the near plane (m)
    QuenchWaterMap optics;
    float4 foam; // rgb: the foam's colour, w: its amount (WaterLook::foam)
    // x: the mean square slope of the waves shorter than any texture shows, y: the significant wave height (m),
    // z: the share of the sea the breaking waves whiten on average (0..1), w: how high over the level the water runs
    // up a shore, the wash's reach (m; 0 without a bed map)
    float4 waves;
    // Per mip level, per cascade: the mean square slope of the waves that level of the cascade's textures cannot
    // show (water::Waves::unresolvedSlopes).
    float4 slopes[QUENCH_WATER_SLOPE_LEVELS];
    // The bed map's layers, the finest first: xy: the centre (world xz, m), z: 1 / the side (1/m; 0: no layer).
    float4 bed[QUENCH_WATER_BED_LAYERS];
    // The shore: x: 1 when a water with an end follows the line of sight bent at its surface down to its floor
    // (Medium and High, with or without the scene's reflection), 2 when the frame also traced that floor
    // (RayTracing::waterFloor(); the frame's image where a ray met nothing), y: the depth of the surf zone (m), z: the
    // time between two washes up the shore (s), w: 1 when the bed map is read
    float4 shore;
    // Per cascade: 1 / the depth (m) from which its waves are whole over a bed (water::Waves::wholeDepth); they fade
    // to nothing at the waterline, the long waves from far out, the short ones over the last of the way
    float4 shoal;
    // x: steps of the march for the scene's reflection (0: the sky's only), y: the caustics' strength (0: none),
    // z: 1 when the rain's rings are drawn, w: 1 when the wind's gusts roughen the water
    float4 effects;
    // The wake map: xy: its centre (world xz, m), z: 1 / its side (1/m; 0: none), w: its texel (m)
    float4 wake;
    float4 wakeTravel; // xy: displacement of wake foam detail in world xz (m), z: jet count, w: far limit (m)
    float4 jetStart[QUENCH_WATER_JETS]; // xyz: world position of the screw, w: radius at emergence
    float4 jetFlow[QUENCH_WATER_JETS];  // xy: run along xz to the boil, z: air load, w: unused
    // x: 1 when the camera may be under the surface (both sides of it are shaded), y: 1 when the surface's underside
    // is its triangles' front face, z: -1 to write reflection rays, 1 to read their hits,
    // w: top of the filtered scene above sea level (m), 0 in a basin or without filtering
    float4 under;
    float4 mirror; // x: 1 when the sea has a second image, without what is near the camera
    // A water with an end: xy: its rectangle's centre (world xz), zw: its half extents (m; 0: a sea without end)
    float4 bounds;
    // Its basin (water::Basin): x: its lee (m; negative: no basin), yz: the wind's direction over it (unit, world
    // xz; also over a sea without end), w: 1 / the longest fetch over it (1/m)
    float4 basin;
    // Per step of the fetch (quenchWaterFetchStep), per cascade: what the wind's run leaves of its waves
    float4 fetchShares[QUENCH_WATER_FETCH_STEPS];
    // Per wall (+x, -x, +z, -z), per cascade: how much of the waves that run into it the wall sends back
    float4 walls[4];
    // Per cascade: 1 / the distance (m) over which the waves a wall sent back fade
    float4 echo;
    // A basin: per cascade, how much of a gust its waves follow (water::Basin::gusts; 0: none, as a sea's)
    float4 gusts;
    // Its cat's paws (water::Basin::pawSize, pawStrength): x: 1 / how wide they are (1/m; 0: none), y: how far they
    // go from the mean (0..1), z: how much narrower they are across the wind than along it, w: how fast they travel (of
    // the wind's speed)
    float4 paws;
    // DryHull: world centre, axes, half widths at the four stations after the bow.
    float4 hullCentre; // w: half length (0: no hull)
    float4 hullRight;  // w: half width at the bow
    float4 hullUp;     // w: half height
    float4 hullAft;    // w: reciprocal spacing of stations
    float4 hullWidths;
    // x: half width of the bottom at the bow, y: 1 / the height over which the sides draw in (1/m),
    // z: length bound from the centre including shelves, w: outermost shelf (0 without shelves)
    float4 hullVee;
    float4 hullKeel; // half widths of the bottom at the four stations after the bow
    // One lane per pair of shelves in the same frame as the hull. The inner edge can slope out towards the stern.
    float4 shelfInner;
    float4 shelfSlope;
    float4 shelfOuter;
    float4 shelfBottom;
    float4 shelfBow;
    float4 shelfStern;
    // Per cascade: how much of a cat's paw its waves follow (water::Basin::paws)
    float4 pawShares;
    // The open sea's filter and wind: x: the anisotropy of the waves' sampler, y: the pixel's size on the water that
    // picks their mips, relative to its real one (below 1 under a temporal upscaler), z: how much the wind's patches
    // roughen and calm the water (0..1), w: 1 / how wide they are (1/m)
    float4 surface;
    // The sheet of water behind the dry transom nearest to the camera (Scene::setWakeTransom): xy: the middle of the
    // transom's lower edge (world xz, m), zw: the hull's heading
    float4 sheetEdge;
    // x: 1 / half its width (1/m), y: 1 / the length of the hollow behind it (1/m), z: how dry the transom stands (0:
    // the sheet is not drawn), w: the way the hull has made (m, wraps)
    float4 sheet;
    // The trail map (what the wakes leave behind beyond the wake map): xy: its centre (world xz, m), z: 1 / its side
    // (1/m; 0: none), w: how much of the wake map is still drawn (1; falls to 0 before it is given up)
    float4 trail;
    WaterShelterUniforms shelter; // the open sea's
    // Surf on steep shores (Scene::setWaterSurf). x: 1 when the bed map holds what a shore is like (waterShoreAt), and
    // 2 for the wet stone when the prepass's normals are bound too, y: the share of a wave that a steep shore sends
    // back, z: how strong the surf is drawn, w: the texels on a side of the bed map
    float4 surf;
    // The surf map (WaterSurfUniforms): xy: its centre (world xz, m), z: 1 / its side (1/m; 0: none), w: its texel (m)
    float4 surfMap;
};

// Uniform slot 1 of the passes that measure a layer of the bed map's shore.
struct QUENCH_ALIGN16 WaterShoreUniforms {
    float4 step; // xy: a texel along the pass's way (uv), z: its size (m), w: unused
};

// Uniform slot 2 of the surf map's step. The map holds, at the water's places at rest: r: the foam (0..1), g: the air
// under it (0..1), b: how high the sheet of water on the stone reaches over the level (m), a: how high the stone is wet
// (m).
struct QUENCH_ALIGN16 WaterSurfUniforms {
    // xy: how far the map's centre moved since the last step (uv of the map, whole texels), z: the step (s), w: 1 when
    // the map before is read (0: it starts as the sea would have left it)
    float4 step;
    float4 drift; // xy: the wind's pull on the foam (m/s), z: the time (s, wraps), w: blows
    // What the step leaves of x: the foam and y: the air, z: 1 / the time in which wet stone dries (1/s), w: unused
    float4 keep;
    float4 blowAt[QUENCH_WATER_BLOWS];  // xy: its middle (world xz, m), z: half its length (m), w: its age (s)
    float4 blowHow[QUENCH_WATER_BLOWS]; // xy: away from the shore (unit), z: its speed (m/s), w: its water (m^3 per m)
};

// Uniform slot 1 of both stages of the passes that throw the waves' light (water_light_vs, water_light_fs): a tile
// and a channel of the map of quench/WaterLight.hlsli each.
struct QUENCH_ALIGN16 WaterLightUniforms {
    float4 way;     // xyz: the way to the light (quenchWaterLightWay), w: how far along its reflection (m)
    float4 patch;   // x: the patch's side (m), y: its cascade, z: 1 / the modes per side, w: the texture's mip level
    float4 grid;    // x: cells per side, y: the part of the patch the grid goes beyond each edge, z: the tile (0, 1)
    float4 channel; // the channel written
};

// Uniform slot 1 of the fragment shader that steps the wake map (water_wake_fs).
struct QUENCH_ALIGN16 WaterWakeUniforms {
    // xy: how far the map's centre moved since the last step (uv of the map, whole texels), z: the step (s; 0: the
    // map only moves), w: 1 when the map before is read (0: it starts empty)
    float4 step;
    // x: gravity (m/s^2), y: what is left of the water's motion after the step, z: what is
    // left of the foam, w: stamps
    float4 wave;
    // xy: the map's centre (world xz, m), z: its side (m), w: 1 / its size (texels)
    float4 place;
    // Per stamp: xy: the middle of the body's part in the water (world xz, m), zw: its heading (unit)
    float4 from[QUENCH_WATER_WAKES];
    // Per stamp: x: half its length, y: half its width (m), z: how deep it presses the water down in its
    // middle (m; what left a dry transom does not press), w: the foam it churns up (cover per second)
    float4 shape[QUENCH_WATER_WAKES];
    // x: planing share, y: outward speed in texels/s, z: forward speed (m/s), w: bow contact (0..1)
    float4 wash[QUENCH_WATER_WAKES];
    // xy: port and starboard foam loads, z: propeller plume radius in m (0: generic stern), w: jet foam scale
    float4 chines[QUENCH_WATER_WAKES];
    float4 outlets[QUENCH_WATER_WAKES]; // xy, zw: port and starboard surface outlets, world xz
    float4 jets[QUENCH_WATER_WAKES];    // xy: jet direction, zw: port and starboard thrust
    // The transom: xy: the middle of its lower edge (world xz, m), z: half its width (m), w: the edge's depth (m; 0:
    // no hollow behind it)
    float4 transoms[QUENCH_WATER_WAKES];
    // x: how much of the drives' boil stands over the sea (0..1), y: how white their wash is (1: a screw deep under a
    // hull), z: the hull's draught (m), w: unused
    float4 boils[QUENCH_WATER_WAKES];
    // x: time at this step (s, wraps at 128), y: seconds before the current hull pose, z: blows in this step
    float4 pulse;
    // x: what is left after the step of the air a body has beaten into the water, y: the share of its foam and
    // z: of that air a texel takes from its four neighbours in a step, w: four times the water's viscosity (m^2/s)
    float4 churned;
    float4 flow; // xy: accumulated displacement (m), z: eddy speed (texels/s)
    // The trail map as it stands: xy: its centre (world xz, m), z: 1 / its side (1/m; 0: none). Water that comes into
    // the wake map brings what it holds of it.
    float4 trail;
    // Per blow: xy: its middle (world xz, m), zw: the way its long axis points (unit)
    float4 strikeAt[QUENCH_WATER_STRIKES];
    // Per blow: xy: half its length and width (m), z: how fast it drives the middle down (m/s; 0 after its first step),
    // w: the foam it leaves
    float4 strikeHow[QUENCH_WATER_STRIKES];
    // Per blow: x, y: how much of its foam has come up before and after this step (0..1)
    float4 strikeWhen[QUENCH_WATER_STRIKES];
};

// Uniform slot 1 of the trail map's step.
struct QUENCH_ALIGN16 WaterTrailUniforms {
    // xy: how far the map's centre moved since the last step (uv of the map, whole texels), z: the step (s), w: 1 when
    // the map before is read (0: it starts empty)
    float4 step;
    float4 place; // xy: the map's centre (world xz, m), z: its side (m), w: 1 / its size (texels)
    // What is left after the step of x: the foam and y: the air, the share of z: the foam and w: the air a texel takes
    // from its four neighbours
    float4 fade;
    float4 wake; // the wake map: xy: its centre (world xz, m), z: 1 / its side (1/m; 0: none), w: bodies
    // Per body: xy: its stern (world xz, m), zw: the way it has made in the step (m)
    float4 from[QUENCH_WATER_WAKES];
    float4 shape[QUENCH_WATER_WAKES]; // x: half the width of its track (m), y: how white it leaves it (0..1)
};

QUENCH_SHARED_END

#endif
